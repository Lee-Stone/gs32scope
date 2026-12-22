#include "ViewerDataHandler.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <unordered_set>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

namespace
{
constexpr uint32_t kMaxPointsPerBuffer = 200000;
constexpr uint32_t kMinPointsPerBuffer = 100;

struct SamplingTimingGuard
{
	bool active = false;
	void enable()
	{
		if (active)
			return;
#ifdef _WIN32
		timeBeginPeriod(1);
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
		active = true;
	}
	void disable()
	{
		if (!active)
			return;
#ifdef _WIN32
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
		timeEndPeriod(1);
#endif
		active = false;
	}
	~SamplingTimingGuard() { disable(); }
};

inline void cpuRelax()
{
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
	_mm_pause();
#else
	std::this_thread::yield();
#endif
}

bool isReadableVariable(const Variable* variable)
{
	return variable && variable->getType() != Variable::Type::UNKNOWN && variable->getIsFound();
}
} // namespace

ViewerDataHandler::ViewerDataHandler(PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, PlotHandler* plotHandler, std::atomic<bool>& done, std::mutex* mtx, spdlog::logger* logger) : DataHandlerBase(plotGroupHandler, variableHandler, plotHandler, done, mtx, logger)
{
	dataHandle = std::thread(&ViewerDataHandler::dataHandler, this);
}
ViewerDataHandler::~ViewerDataHandler()
{
	if (debugProbe)
		debugProbe->cancelIo();
	if (dataHandle.joinable())
		dataHandle.join();
}

bool ViewerDataHandler::writeSeriesValue(Variable& var, double value)
{
	if (!var.isWriteValueAllowed(value))
	{
		if (logger)
			logger->warn("Write rejected for {}: {}", var.getName(), var.getWriteRejectionReason(value));
		return false;
	}
	std::lock_guard<std::mutex> lock(*mtx);
	uint32_t rawValue = var.getRawFromDouble(value);
	return debugProbe->writeMemory(var.getAddress(), (uint8_t*)&rawValue, var.getSize());
}

std::string ViewerDataHandler::getLastReaderError() const
{
	switch (readerError_.load())
	{
		case ReaderError::None:
			return {};
		case ReaderError::EmptySampleList:
			return "采样列表为空。请将变量添加到可见组件，确认变量能在 ELF 文件中找到且类型已知。";
		case ReaderError::ConnectionFailed:
			if (probeSettings.debugProbe == IDebugProbe::Serial && debugProbe)
				return debugProbe->getLastErrorMsg();
			return "无法连接调试器。请检查调试器连接和目标板供电，并在采集设置中确认所选设备。";
		case ReaderError::ReadFailed:
			if (probeSettings.debugProbe == IDebugProbe::Serial && debugProbe)
				return debugProbe->getLastErrorMsg();
			return "读取采样数据失败。请检查调试器和目标板连接，以及变量地址是否有效。";
		case ReaderError::ArrayTooLarge:
			return "数组超出采样内存上限或地址范围，请检查数组长度和采样内存设置。";
	}
	return {};
}

void ViewerDataHandler::setDebugProbe(std::shared_ptr<IDebugProbe> probe)
{
	debugProbe = probe;
}

IDebugProbe::DebugProbeSettings ViewerDataHandler::getProbeSettings() const
{
	return probeSettings;
}

void ViewerDataHandler::setProbeSettings(const IDebugProbe::DebugProbeSettings& settings)
{
	probeSettings = settings;
}

ViewerDataHandler::Settings ViewerDataHandler::getSettings() const
{
	return settings;
}

void ViewerDataHandler::setSettings(const Settings& newSettings)
{
	settings = newSettings;
	if (viewerState != State::RUN)
		applySampleMemoryLimit();
}

uint32_t ViewerDataHandler::getEffectiveSamplingFrequencyHz() const
{
	uint32_t hz = settings.sampleFrequencyHz;
	auto group = plotGroupHandler->getActiveGroup();
	if (group && group->getOverrideAcquisition() && group->getOverrideSamplingFrequencyHz() > 0)
		hz = group->getOverrideSamplingFrequencyHz();
	return std::clamp<uint32_t>(hz ? hz : 100, minSamplinFrequencyHz, maxSamplinFrequencyHz);
}

double ViewerDataHandler::getEffectiveViewportWidthMs() const
{
	double ms = settings.viewportWidthMs > 0 ? static_cast<double>(settings.viewportWidthMs) : 1000.0;
	auto group = plotGroupHandler->getActiveGroup();
	if (group && group->getOverrideAcquisition() && group->getOverrideViewportWidthMs() > 0.0)
		ms = group->getOverrideViewportWidthMs();
	return std::clamp(ms, 1.0, 3600000.0);
}

void ViewerDataHandler::applySampleMemoryLimit()
{
	uint64_t limitBytes = uint64_t(settings.sampleMemoryLimitMB) * 1024ull * 1024ull;
	uint32_t buffers = plotHandler->getBufferCount();
	uint32_t maxPoints = kMaxPointsPerBuffer;
	if (limitBytes > 0 && buffers > 0)
	{
		uint64_t perBuffer = limitBytes / (uint64_t(buffers) * sizeof(double));
		maxPoints = static_cast<uint32_t>(std::clamp<uint64_t>(perBuffer, kMinPointsPerBuffer, kMaxPointsPerBuffer));
	}
	plotHandler->setMaxPoints(maxPoints);
}

uint64_t ViewerDataHandler::getSampleMemoryLimitBytes() const
{
	return uint64_t(settings.sampleMemoryLimitMB) * 1024ull * 1024ull;
}

uint64_t ViewerDataHandler::getSampleMemoryUsedBytes() const
{
	return plotHandler->getUsedSampleBytes();
}

bool ViewerDataHandler::getLastTriggerTime(double& time) const
{
	std::lock_guard<std::mutex> lock(triggerInfoMtx_);
	if (!hasLastTrigger_)
		return false;
	time = lastTriggerTime_;
	return true;
}

void ViewerDataHandler::resetTriggerState()
{
	waitingForTrigger_.store(false);
	capturingTrigger_.store(false);
	triggerCount_.store(0);
	triggerRuntimes_.clear();
	plotTickCounters_.clear();
	holdoffUntil_ = 0.0;
	triggerWindowEnd_ = 0.0;
	std::lock_guard<std::mutex> lock(triggerInfoMtx_);
	lastTriggerTime_ = 0.0;
	hasLastTrigger_ = false;
}

void ViewerDataHandler::clearPlotTriggerView()
{
	std::lock_guard<std::mutex> lock(*mtx);
	for (auto plot : *plotHandler)
		plot->clearTriggerView();
}

Variable* ViewerDataHandler::getTriggerSource(const Trigger::Settings& trigger) const
{
	if (!trigger.enabled || !variableHandler->contains(trigger.source))
		return nullptr;
	auto* variable = variableHandler->getVariable(trigger.source).get();
	return isReadableVariable(variable) ? variable : nullptr;
}

void ViewerDataHandler::handleTrigger(double timestamp)
{
	auto group = plotGroupHandler->getActiveGroup();
	if (!group)
	{
		waitingForTrigger_.store(false);
		capturingTrigger_.store(false);
		return;
	}

	Trigger::Settings trig = group->getTrigger();
	const auto* source = getTriggerSource(trig);
	if (!source)
	{
		waitingForTrigger_.store(false);
		capturingTrigger_.store(false);
		return;
	}

	Trigger::Runtime& runtime = triggerRuntimes_[group->getName()];
	const double sourceValue = source->getValue();
	const bool fired = Trigger::evaluate(trig, runtime, sourceValue, timestamp);

	if (waitingForTrigger_.load())
	{
		if (!fired || timestamp < holdoffUntil_)
			return;

		const double viewportMs = getEffectiveViewportWidthMs();
		const double preMs = viewportMs * std::clamp(trig.positionPercent, 0.0, 100.0) / 100.0;
		const double postMs = viewportMs - preMs;
		const double holdoffMs = std::max(0.0, trig.holdoffMs);

		capturingTrigger_.store(true);
		waitingForTrigger_.store(false);
		triggerCount_.fetch_add(1);
		triggerWindowEnd_ = timestamp + postMs / 1000.0;
		holdoffUntil_ = timestamp + (postMs + holdoffMs) / 1000.0;
		{
			std::lock_guard<std::mutex> infoLock(triggerInfoMtx_);
			lastTriggerTime_ = timestamp;
			hasLastTrigger_ = true;
		}
		{
			std::lock_guard<std::mutex> lock(*mtx);
			for (auto& [name, plotElem] : *group)
			{
				if (!plotElem.visibility)
					continue;
				plotElem.plot->hasTriggerTime = true;
				plotElem.plot->triggerTime = timestamp;
			}
		}
		if (logger)
			logger->info("Trigger fired at {:.6f} s (source {}, value {})", timestamp, trig.source, sourceValue);
		return;
	}

	if (capturingTrigger_.load() && timestamp >= triggerWindowEnd_)
	{
		capturingTrigger_.store(false);

		double triggerTime = 0.0;
		{
			std::lock_guard<std::mutex> infoLock(triggerInfoMtx_);
			triggerTime = lastTriggerTime_;
		}
		const double viewportMs = getEffectiveViewportWidthMs();
		const double preMs = viewportMs * std::clamp(trig.positionPercent, 0.0, 100.0) / 100.0;
		const double postMs = viewportMs - preMs;
		{
			std::lock_guard<std::mutex> lock(*mtx);
			for (auto& [name, plotElem] : *group)
			{
				if (!plotElem.visibility)
					continue;
				plotElem.plot->hasTriggerTime = true;
				plotElem.plot->triggerTime = triggerTime;
				plotElem.plot->pendingTriggerView = true;
				plotElem.plot->triggerViewStart = triggerTime - preMs / 1000.0;
				plotElem.plot->triggerViewEnd = triggerTime + postMs / 1000.0;
			}
		}

		if (singleShot.exchange(false))
		{
			if (logger)
				logger->info("Single capture complete, trigger window shown.");
			setState(State::STOP);
		}
		else
		{
			waitingForTrigger_.store(true);
			Trigger::resetRuntime(runtime);
		}
	}
}

void ViewerDataHandler::updateVariables(double timestamp, const std::unordered_map<uint32_t, double>& values)
{
	const bool shouldLog = settings.shouldLog;
	const uint32_t effectiveHz = getEffectiveSamplingFrequencyHz();
	{
		std::lock_guard<std::mutex> lock(*mtx);
		for (const std::shared_ptr<Variable>& var : *variableHandler)
		{
			if (const auto raw = values.find(var->getAddress()); raw != values.end())
			{
				var->setRawValue(raw->second);
				const double value = var->transformToDouble();
				if (shouldLog)
					csvEntry[var->getName()] = value;
			}
		}

		auto updatePlot = [&](const std::shared_ptr<Plot>& plot)
		{
			if (!plot || plot->getArrayDisplay())
				return;
			bool due = true;
			uint32_t& counter = plotTickCounters_[plot.get()];
			if (plot->samplingRateLimit > 0 && plot->samplingRateLimit < effectiveHz)
			{
				const uint32_t divisor = std::max(1u, static_cast<uint32_t>(std::lround(double(effectiveHz) / double(plot->samplingRateLimit))));
				due = (counter % divisor) == 0;
			}
			counter++;
			if (!due)
				return;

			plot->updateSeries();
			plot->addTimePoint(timestamp);
		};

		if (auto activeGroup = plotGroupHandler->getActiveGroup())
		{
			for (auto& [name, plotElem] : *activeGroup)
				if (plotElem.visibility)
					updatePlot(plotElem.plot);
		}
		else
		{
			for (auto plot : *plotHandler)
				updatePlot(plot);
		}
	}

	if (shouldLog)
		csvStreamer->writeLine(timestamp, csvEntry);
}

void ViewerDataHandler::dataHandler()
{
	using Clock = std::chrono::steady_clock;
	Clock::time_point start, nextSampleAt;
	double lastT = 0.0;
	bool haveSample = false;
	bool acquisitionStarted = false;
	std::vector<ArrayCapture> pendingArrays;
	std::unordered_map<uint32_t, double> rawValues;
	SamplingTimingGuard timingGuard;

	while (!done)
	{
		if (!stateChangeOrdered && viewerState == State::RUN && acquisitionStarted)
		{
			if (!pendingArrays.empty())
			{
				const auto error = captureArrays(pendingArrays);
				pendingArrays.clear();
				if (error != ReaderError::None)
				{
					readerError_ = error;
					setState(State::STOP);
				}
				else if (sampleList.empty() && singleShot.exchange(false))
					setState(State::STOP);
				start = nextSampleAt = Clock::now();
				continue;
			}
			if (sampleList.empty())
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
				continue;
			}
			if (probeSettings.mode == IDebugProbe::Mode::HSS)
			{
				if (!debugProbe->isValid())
				{
					readerError_ = ReaderError::ReadFailed;
					setState(State::STOP);
					continue;
				}

				auto maybeEntry = debugProbe->readSingleEntry();

				if (!maybeEntry.has_value())
					continue;

				auto [timestamp, rawValues] = maybeEntry.value();

				updateVariables(timestamp, rawValues);
				if (singleShot.exchange(false))
					setState(State::STOP);

				/* filter sampling frequency */
				const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
				if (haveSample)
					averageSamplingPeriod = samplingPeriodFilter.filter(elapsed - lastT);
				lastT = elapsed;
				haveSample = true;
			}

			else if (const auto readStarted = Clock::now(); readStarted >= nextSampleAt)
			{
				const auto interval = std::chrono::duration_cast<Clock::duration>(
					std::chrono::duration<double>(1.0 / getEffectiveSamplingFrequencyHz()));
				nextSampleAt += interval;
				// After a major transfer or scheduler stall, avoid catch-up bursts while preserving the grid on minor jitter.
				if (nextSampleAt - readStarted < interval / 4)
					nextSampleAt = readStarted + interval;

				/* sample by address in one probe transaction when supported */
				if (!debugProbe->readMemoryBatch(sampleList, rawValues))
				{
					if (logger)
						logger->error("Sample read failed: {}", debugProbe->getLastErrorMsg());
					readerError_ = ReaderError::ReadFailed;
					setState(State::STOP);
					continue;
				}
				const auto readFinished = Clock::now();
				if (!haveSample)
				{
					// The driver's first read can include probe diagnostics.
					start = readFinished;
					nextSampleAt = start + interval;
				}
				const auto sampleTime = haveSample ? readStarted + (readFinished - readStarted) / 2 : start;
				const double timestamp = std::chrono::duration<double>(sampleTime - start).count();
				updateVariables(timestamp, rawValues);

				bool triggerActive = false;
				if (auto group = plotGroupHandler->getActiveGroup())
					triggerActive = getTriggerSource(group->getTrigger()) != nullptr;
				handleTrigger(timestamp);
				if (viewerState == State::RUN && !triggerActive && singleShot.exchange(false))
					setState(State::STOP);

				/* filter sampling frequency */
				if (haveSample)
					averageSamplingPeriod = samplingPeriodFilter.filter(timestamp - lastT);
				lastT = timestamp;
				haveSample = true;
			}
			else
			{
				const auto remaining = nextSampleAt - readStarted;
				if (remaining > std::chrono::milliseconds(2))
					std::this_thread::sleep_for(remaining - std::chrono::microseconds(1500));
				else if (remaining > std::chrono::microseconds(150))
					std::this_thread::yield();
				else
					cpuRelax();
			}
		}
		else if (!stateChangeOrdered)
			std::this_thread::sleep_for(std::chrono::milliseconds(20));

		if (stateChangeOrdered)
		{
			if (viewerState == State::RUN)
			{
				acquisitionStarted = false;
				readerError_ = ReaderError::None;
				{
					std::lock_guard<std::mutex> lock(*mtx);
					createSampleList();
					pendingArrays = collectArrays();
				}
				resetTriggerState();

				if (sampleList.empty() && pendingArrays.empty())
					readerError_ = ReaderError::EmptySampleList;
				else if (!debugProbe || !debugProbe->startAcqusition(probeSettings, sampleList, getEffectiveSamplingFrequencyHz()))
					readerError_ = ReaderError::ConnectionFailed;
				else
				{
					acquisitionStarted = true;
					timingGuard.enable();
					applySampleMemoryLimit();
					if (!sampleList.empty())
						prepareCSVFile();
					lastT = 0.0;
					haveSample = false;
					rawValues.clear();
					rawValues.reserve(sampleList.size());
					samplingPeriodFilter = MovingAverage{1000};
					averageSamplingPeriod = 0.0;
					start = nextSampleAt = Clock::now();
					if (auto group = plotGroupHandler->getActiveGroup())
						waitingForTrigger_.store(getTriggerSource(group->getTrigger()) != nullptr);
				}
				if (!acquisitionStarted)
				{
					if (logger)
						logger->warn("{}", getLastReaderError());
					for (auto variable : *variableHandler)
						variable->setIsCurrentlySampled(false);
					singleShot.store(false);
					averageSamplingPeriod = 0.0;
					viewerState = State::STOP;
				}
			}
			else
			{
				if (acquisitionStarted && debugProbe)
					debugProbe->stopAcqusition();
				timingGuard.disable();
				acquisitionStarted = false;
				pendingArrays.clear();
				waitingForTrigger_.store(false);
				capturingTrigger_.store(false);
				csvStreamer->finishLogging();
			}
			stateChangeOrdered = false;
		}
	}

	if (acquisitionStarted && debugProbe)
		debugProbe->stopAcqusition();
	timingGuard.disable();
	acquisitionStarted = false;
	csvStreamer->finishLogging();
}

void ViewerDataHandler::createSampleList()
{
	sampleList.clear();
	std::unordered_set<Variable*> includedVariables;
	auto addSample = [&](Variable* variable)
	{
		while (isReadableVariable(variable) && includedVariables.insert(variable).second)
		{
			const auto region = std::pair{variable->getAddress(), variable->getSize()};
			if (std::find(sampleList.begin(), sampleList.end(), region) == sampleList.end())
				sampleList.push_back(region);
			variable = variable->isFractional() ? variable->getFractional().baseVariable : nullptr;
		}
	};

	if (plotGroupHandler->getGroupCount() > 0)
	{
		const auto group = plotGroupHandler->getActiveGroup();
		for (const auto& [name, entry] : *group)
		{
			if (!entry.visibility || !entry.plot || entry.plot->getArrayDisplay())
				continue;
			for (const auto& [name, series] : entry.plot->getSeriesMap())
			{
				if (!series->visible || !isReadableVariable(series->var))
					continue;
				addSample(series->var);
				if (entry.plot->getType() == Plot::Type::XY)
					addSample(entry.plot->getXAxisVariable());
			}
		}
		// A trigger may depend on a variable in a hidden component.
		addSample(getTriggerSource(group->getTrigger()));
	}

	for (auto variable : *variableHandler)
	{
		const auto region = std::pair{variable->getAddress(), variable->getSize()};
		variable->setIsCurrentlySampled(isReadableVariable(variable.get()) &&
									   std::find(sampleList.begin(), sampleList.end(), region) != sampleList.end());
	}
}

std::vector<ViewerDataHandler::ArrayCapture> ViewerDataHandler::collectArrays() const
{
	std::vector<ArrayCapture> arrays;
	if (plotGroupHandler->getGroupCount() == 0)
		return arrays;
	for (const auto& [name, entry] : *plotGroupHandler->getActiveGroup())
	{
		if (!entry.visibility || !entry.plot || !entry.plot->getArrayDisplay())
			continue;
		for (const auto& [name, series] : entry.plot->getSeriesMap())
		{
			const auto* variable = series->var;
			if (series->visible && isReadableVariable(variable) && variable->getArrayLength() > 0)
				arrays.push_back({series, variable->getType(), variable->getAddress(), variable->getArrayLength()});
		}
	}
	return arrays;
}

ViewerDataHandler::ReaderError ViewerDataHandler::captureArrays(const std::vector<ArrayCapture>& arrays)
{
	constexpr uint64_t addressSpaceSize = uint64_t{1} << 32;
	const uint64_t limit = getSampleMemoryLimitBytes();
	uint64_t snapshotBytes = 0;
	std::array<uint8_t, 4096> bytes{};
	std::vector<std::shared_ptr<const std::vector<double>>> snapshots;
	try
	{
		for (const auto& array : arrays)
		{
			Variable element("", array.type, 0.0);
			const uint32_t elementSize = element.getSize();
			snapshotBytes += uint64_t(array.length) * sizeof(double);
			if (array.length > std::numeric_limits<int>::max() ||
				uint64_t(array.address) + uint64_t(array.length) * elementSize > addressSpaceSize ||
				(limit != 0 && snapshotBytes > limit))
				return ReaderError::ArrayTooLarge;

			auto values = std::make_shared<std::vector<double>>();
			values->reserve(array.length);
			for (uint32_t index = 0; index < array.length;)
			{
				if (viewerState != State::RUN || done)
					return ReaderError::None;
				const auto count = std::min(array.length - index, uint32_t(bytes.size() / elementSize));
				if (!debugProbe->readMemory(uint32_t(array.address + uint64_t(index) * elementSize), bytes.data(), count * elementSize))
				{
					if (logger)
						logger->error("Array snapshot read failed: {}", debugProbe->getLastErrorMsg());
					return ReaderError::ReadFailed;
				}
				for (uint32_t i = 0; i < count; ++i)
				{
					uint32_t raw = 0;
					std::memcpy(&raw, bytes.data() + i * elementSize, elementSize);
					element.setRawValue(raw);
					values->push_back(element.transformToDouble());
				}
				index += count;
			}
			snapshots.push_back(std::move(values));
		}
	}
	catch (const std::bad_alloc&)
	{
		return ReaderError::ArrayTooLarge;
	}
	if (viewerState == State::RUN && !done)
		for (size_t i = 0; i < arrays.size(); ++i)
			arrays[i].series->arrayValues.store(std::move(snapshots[i]));
	return ReaderError::None;
}

void ViewerDataHandler::prepareCSVFile()
{
	if (!settings.shouldLog)
		return;

	std::vector<std::string> headerNames;

	for (auto& [name, plotElem] : *plotGroupHandler->getActiveGroup())
	{
		auto plot = plotElem.plot;

		if (!plotElem.visibility || plot->getArrayDisplay())
			continue;
		if (plot->samplingRateLimit > 0)
			continue; /* rate-limited variables are not written to the log */

		for (auto& [name, ser] : plot->getSeriesMap())
			headerNames.push_back(name);
	}
	csvStreamer->prepareFile(settings.logFilePath);
	csvStreamer->createHeader(headerNames);
}
