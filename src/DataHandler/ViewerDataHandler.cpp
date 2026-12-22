#include "ViewerDataHandler.hpp"

#include "GdbParser.hpp"
#include "RecorderProtocol.hpp"
#include "SerialProtocol.hpp"

#include <filesystem>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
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
		case ReaderError::RecorderError:
		{
			std::lock_guard<std::mutex> lock(errorMsgMtx_);
			return recorderErrorMsg_.empty() ? "板端高速采样驱动检测或启动失败。" : recorderErrorMsg_;
		}
	}
	return {};
}

void ViewerDataHandler::setRecorderError(const std::string& msg)
{
	std::lock_guard<std::mutex> lock(errorMsgMtx_);
	recorderErrorMsg_ = msg;
}

void ViewerDataHandler::setDebugProbe(std::shared_ptr<IDebugProbe> probe)
{
	debugProbe = probe;
}

void ViewerDataHandler::setElfPath(const std::string& path)
{
	std::lock_guard<std::mutex> lock(elfPathMtx_);
	elfPath_ = path;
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
	RecorderSession recorderSession;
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
				else if (!recorderSession.active && sampleList.empty() && singleShot.exchange(false))
					setState(State::STOP);
				start = nextSampleAt = Clock::now();
				continue;
			}
			if (recorderSession.active)
			{
				const auto error = pollRecorderSession(recorderSession);
				if (error != ReaderError::None)
				{
					readerError_ = error;
					setState(State::STOP);
				}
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
				recorderSession = {};
				frameCaptureActive_.store(false);
				frameCount_.store(0);
				framePeriodNs_.store(0);
				readerError_ = ReaderError::None;
				setRecorderError({});
				const bool useRecorder = settings.recorderEnabled;
				{
					std::lock_guard<std::mutex> lock(*mtx);
					createSampleList();
					pendingArrays = collectArrays();
				}
				resetTriggerState();

				if (sampleList.empty() && pendingArrays.empty())
					readerError_ = ReaderError::EmptySampleList;
				else if (!debugProbe)
					readerError_ = ReaderError::ConnectionFailed;
				else if (useRecorder && !sampleList.empty())
				{
					SampleListType emptyList;
					if (!debugProbe->startAcqusition(probeSettings, emptyList, getEffectiveSamplingFrequencyHz()))
						readerError_ = ReaderError::ConnectionFailed;
					else
					{
						const auto err = startRecorderSession(recorderSession);
						if (err != ReaderError::None)
						{
							readerError_ = err;
							debugProbe->stopAcqusition();
						}
						else
						{
							acquisitionStarted = true;
							frameCaptureActive_.store(true);
							const uint32_t effPeriodNs = recorderSession.timebaseNs * (recorderSession.samplesToSkip + 1u);
							framePeriodNs_.store(effPeriodNs);
							averageSamplingPeriod = double(effPeriodNs) * 1e-9;
							waitingForTrigger_.store(recorderSession.triggerEnabled);
							timingGuard.enable();
							applySampleMemoryLimit();
							prepareCSVFile();
						}
					}
				}
				else if (!debugProbe->startAcqusition(probeSettings, sampleList, getEffectiveSamplingFrequencyHz()))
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
				if (recorderSession.active)
					stopRecorderSession(recorderSession);
				if (acquisitionStarted && debugProbe)
					debugProbe->stopAcqusition();
				timingGuard.disable();
				acquisitionStarted = false;
				frameCaptureActive_.store(false);
				pendingArrays.clear();
				waitingForTrigger_.store(false);
				capturingTrigger_.store(false);
				csvStreamer->finishLogging();
			}
			stateChangeOrdered = false;
		}
	}

	if (recorderSession.active)
		stopRecorderSession(recorderSession);
	if (acquisitionStarted && debugProbe)
		debugProbe->stopAcqusition();
	timingGuard.disable();
	acquisitionStarted = false;
	frameCaptureActive_.store(false);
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

std::optional<ViewerDataHandler::RecorderInfo> ViewerDataHandler::readRecorderInfoOnOpenProbe(std::string& errorMsg)
{
	std::string elf;
	{
		std::lock_guard<std::mutex> lock(elfPathMtx_);
		elf = elfPath_;
	}
	std::error_code ec;
	if (elf.empty() || !std::filesystem::is_regular_file(elf, ec))
	{
		errorMsg = "请先在采集设置中选择有效的 *.elf 文件。";
		return std::nullopt;
	}
	const auto addrs = GdbParser::findRecorderAddresses(elf, settings.gdbCommand);
	if (!addrs)
	{
		errorMsg = "ELF 中未找到高速采样驱动，请将 GS32ScopeRecorder.c/.h 加入固件工程并选择对应的 ELF。";
		return std::nullopt;
	}

	uint8_t raw[sizeof(RecorderProtocol::SettingsLayout)] = {};
	if (!debugProbe->readMemory(addrs->first, raw, static_cast<uint32_t>(sizeof(raw))))
	{
		if (probeSettings.debugProbe == IDebugProbe::Serial)
			errorMsg = debugProbe->getLastErrorMsg();
		if (errorMsg.empty())
			errorMsg = "读取板端高速采样元数据失败，请检查调试器连接与固件是否匹配。";
		return std::nullopt;
	}

	const uint32_t magic = SerialProtocol::loadLE(raw + 0, 4);
	const uint32_t version = SerialProtocol::loadLE(raw + 4, 4);
	const uint32_t revision = SerialProtocol::loadLE(raw + 8, 4);
	const uint32_t timebaseNs = SerialProtocol::loadLE(raw + 12, 4);
	const uint32_t maxBufferSize = SerialProtocol::loadLE(raw + 16, 4);
	const uint32_t maxVariables = SerialProtocol::loadLE(raw + 20, 4);
	const uint32_t floatSupport = SerialProtocol::loadLE(raw + 24, 4);

	if (magic != RecorderProtocol::kMagic)
	{
		errorMsg = "未读取到有效的高速采样标识，请确认目标板已烧录与 ELF 匹配的固件。";
		return std::nullopt;
	}
	if (version != RecorderProtocol::kSupportedVersion)
	{
		errorMsg = "板端高速采样驱动版本不兼容（读取版本 " + std::to_string(version) + "." +
			std::to_string(revision) + "，支持 1.x）。";
		return std::nullopt;
	}
	if (timebaseNs == 0u || maxBufferSize < 16u || maxVariables == 0u || maxVariables > RecorderProtocol::kMaxSupportedVars)
	{
		errorMsg = "板端高速采样参数超出有效范围，请检查 GS32ScopeRecorder.h 中的宏定义。";
		return std::nullopt;
	}

	return RecorderInfo{version, revision, timebaseNs, maxBufferSize, maxVariables,
						floatSupport != 0u, addrs->first, addrs->second};
}

std::optional<ViewerDataHandler::RecorderInfo> ViewerDataHandler::detectRecorder(std::string& errorMsg)
{
	errorMsg.clear();
	std::lock_guard<std::mutex> detectLock(recorderDetectMtx_);
	if (viewerState != State::STOP)
	{
		errorMsg = "请先停止采样后再检测高速采样驱动。";
		return std::nullopt;
	}
	if (!debugProbe)
	{
		errorMsg = "未初始化调试器接口。";
		return std::nullopt;
	}

	/* Check ELF symbols before opening the hardware probe so missing driver fails fast. */
	std::string elf;
	{
		std::lock_guard<std::mutex> lock(elfPathMtx_);
		elf = elfPath_;
	}
	std::error_code ec;
	if (elf.empty() || !std::filesystem::is_regular_file(elf, ec))
	{
		errorMsg = "请先在上方选择有效的 *.elf 文件。";
		return std::nullopt;
	}
	if (!GdbParser::findRecorderAddresses(elf, settings.gdbCommand))
	{
		errorMsg = "ELF 中未找到高速采样驱动，请加入 GS32ScopeRecorder.c/.h 并选择对应的 ELF。";
		return std::nullopt;
	}

	SampleListType emptyList;
	if (!debugProbe->startAcqusition(probeSettings, emptyList, 100u))
	{
		errorMsg = probeSettings.debugProbe == IDebugProbe::Serial ? debugProbe->getLastErrorMsg()
																   : "无法连接调试器，请检查设备连接与目标板供电。";
		return std::nullopt;
	}
	auto info = readRecorderInfoOnOpenProbe(errorMsg);
	debugProbe->stopAcqusition();
	return info;
}

ViewerDataHandler::ReaderError ViewerDataHandler::startRecorderSession(RecorderSession& session)
{
	auto writeU32 = [&](uint32_t addr, uint32_t value) -> bool
	{
		uint8_t le[4];
		SerialProtocol::storeLE(le, 4, value);
		return debugProbe->writeMemory(addr, le, 4);
	};

	std::string errMsg;
	const auto info = readRecorderInfoOnOpenProbe(errMsg);
	if (!info)
	{
		setRecorderError(errMsg);
		return ReaderError::RecorderError;
	}

	/* Collect unique visible scalar variables from active group (and trigger source). */
	std::vector<RecorderChannel> channels;
	uint32_t trigEdge = RecorderProtocol::kTrigNone;
	uint32_t trigSourceAddr = 0u;
	uint32_t trigVarType = 0u;
	uint32_t trigLevelBits = 0u;
	double trigPositionPercent = 50.0;
	bool tooManyVars = false;
	bool noFloatTrig = false;
	{
		std::lock_guard<std::mutex> lock(*mtx);
		auto group = plotGroupHandler->getActiveGroup();
		if (!group)
			return ReaderError::EmptySampleList;

		auto addVarChannel = [&](Variable* var)
		{
			if (!isReadableVariable(var))
				return;
			for (const auto& ch : channels)
				if (ch.address == var->getAddress() && ch.size == var->getSize())
					return;
			if (channels.size() >= info->maxVariables)
			{
				tooManyVars = true;
				return;
			}
			channels.push_back({var->getAddress(), var->getSize(), 0u, var->getType()});
		};

		for (const auto& [name, entry] : *group)
		{
			if (!entry.visibility || !entry.plot || entry.plot->getArrayDisplay())
				continue;
			for (const auto& [serName, ser] : entry.plot->getSeriesMap())
				if (ser->visible)
					addVarChannel(ser->var);
			if (entry.plot->getType() == Plot::Type::XY)
				addVarChannel(entry.plot->getXAxisVariable());
		}

		if (auto* trigVar = getTriggerSource(group->getTrigger()))
		{
			const auto& trig = group->getTrigger();
			if (trig.type == Trigger::Type::EDGE && (trig.edge == Trigger::Edge::RISING || trig.edge == Trigger::Edge::FALLING))
			{
				if (trigVar->getType() == Variable::Type::F32 && !info->floatSupport)
					noFloatTrig = true;
				else
				{
					addVarChannel(trigVar);
					trigSourceAddr = trigVar->getAddress();
					trigVarType = static_cast<uint32_t>(trigVar->getType());
					trigEdge = trig.edge == Trigger::Edge::FALLING ? RecorderProtocol::kTrigFalling : RecorderProtocol::kTrigRising;
					trigPositionPercent = std::clamp(trig.positionPercent, 0.0, 100.0);
					if (trigVar->getType() == Variable::Type::F32)
					{
						const float lvl = static_cast<float>(trig.level);
						std::memcpy(&trigLevelBits, &lvl, sizeof(uint32_t));
					}
					else if (trigVar->getType() == Variable::Type::I8 || trigVar->getType() == Variable::Type::I16 ||
							 trigVar->getType() == Variable::Type::I32)
					{
						const int32_t lvl = static_cast<int32_t>(std::llround(trig.level));
						trigLevelBits = static_cast<uint32_t>(lvl);
					}
					else
					{
						const long long lvl = std::clamp<long long>(std::llround(trig.level), 0LL, 0xFFFFFFFFLL);
						trigLevelBits = static_cast<uint32_t>(lvl);
					}
				}
			}
		}
	}

	if (noFloatTrig)
	{
		setRecorderError("板端高速采样未开启浮点触发支持（GS32SCOPE_REC_FLOAT_SUPPORT = 0），无法对浮点变量设置触发。");
		return ReaderError::RecorderError;
	}
	if (tooManyVars)
	{
		setRecorderError("高速采样变量数超过板端上限（最多 " + std::to_string(info->maxVariables) +
						 " 个），请减少可见变量或增大 GS32SCOPE_REC_MAX_VARS。");
		return ReaderError::RecorderError;
	}
	if (channels.empty())
		return ReaderError::EmptySampleList;

	uint32_t packSize = 0u;
	for (auto& ch : channels)
	{
		ch.packOffset = packSize;
		packSize += ch.size;
	}
	const uint32_t maxSamples = packSize ? (info->maxBufferSize / packSize) : 0u;
	if (maxSamples < 2u)
	{
		setRecorderError("板端高速采样缓冲区容量不足，请增大 GS32SCOPE_REC_BUFFER_SIZE 或减少变量。");
		return ReaderError::RecorderError;
	}

	const uint32_t preTriggerSamples = trigEdge != RecorderProtocol::kTrigNone
		? std::clamp(static_cast<uint32_t>(std::lround(double(maxSamples) * trigPositionPercent / 100.0)), 0u, maxSamples - 1u)
		: 0u;

	const uint32_t ctrl = info->ctrlAddr;
	using H = RecorderProtocol::HeaderLayout;
	using T = RecorderProtocol::TriggerLayout;
	if (!writeU32(ctrl + offsetof(H, state), RecorderProtocol::kStateIdle))
		return ReaderError::ReadFailed;

	if (!writeU32(ctrl + offsetof(H, variableCount), static_cast<uint32_t>(channels.size())) ||
		!writeU32(ctrl + offsetof(H, packSize), packSize) ||
		!writeU32(ctrl + offsetof(H, maxSamples), maxSamples) ||
		!writeU32(ctrl + offsetof(H, sampleCount), 0u) ||
		!writeU32(ctrl + offsetof(H, writeIndex), 0u) ||
		!writeU32(ctrl + offsetof(H, startIndex), 0u) ||
		!writeU32(ctrl + offsetof(H, trigSampleIndex), 0u) ||
		!writeU32(ctrl + offsetof(H, samplesToSkip), 0u) ||
		!writeU32(ctrl + offsetof(H, trigger) + offsetof(T, sourceAddress), trigSourceAddr) ||
		!writeU32(ctrl + offsetof(H, trigger) + offsetof(T, varType), trigVarType) ||
		!writeU32(ctrl + offsetof(H, trigger) + offsetof(T, edge), trigEdge) ||
		!writeU32(ctrl + offsetof(H, trigger) + offsetof(T, levelBits), trigLevelBits) ||
		!writeU32(ctrl + offsetof(H, trigger) + offsetof(T, preTriggerSamples), preTriggerSamples))
		return ReaderError::ReadFailed;

	const uint32_t listBase = ctrl + RecorderProtocol::sampleListOffset();
	for (uint32_t i = 0u; i < channels.size(); ++i)
	{
		if (!writeU32(listBase + i * 8u, channels[i].address) ||
			!writeU32(listBase + i * 8u + 4u, channels[i].size))
			return ReaderError::ReadFailed;
	}

	if (!writeU32(ctrl + offsetof(H, state), RecorderProtocol::kStateArmed))
		return ReaderError::ReadFailed;

	session.active = true;
	session.triggerEnabled = (trigEdge != RecorderProtocol::kTrigNone);
	session.ctrlAddr = ctrl;
	session.bufferAddr = ctrl + RecorderProtocol::bufferOffset(info->maxVariables);
	session.timebaseNs = info->timebaseNs;
	session.packSize = packSize;
	session.maxSamples = maxSamples;
	session.samplesToSkip = 0u;
	session.channels = std::move(channels);
	session.rawBytes.resize(size_t(maxSamples) * packSize);
	session.timeBuf.resize(maxSamples);

	if (logger)
		logger->info("High-speed recorder started: {} vars ({} B/pt) x {} pts @ {} ns ({:.1f} Hz), preTrig={}",
					 session.channels.size(), session.packSize, session.maxSamples, session.timebaseNs,
					 1e9 / double(session.timebaseNs), preTriggerSamples);
	return ReaderError::None;
}

ViewerDataHandler::ReaderError ViewerDataHandler::pollRecorderSession(RecorderSession& session)
{
	using H = RecorderProtocol::HeaderLayout;
	uint8_t statusBytes[32] = {};
	if (!debugProbe->readMemory(session.ctrlAddr, statusBytes, sizeof(statusBytes)))
		return ReaderError::ReadFailed;

	const uint32_t state = SerialProtocol::loadLE(statusBytes + offsetof(H, state), 4);
	if (state != RecorderProtocol::kStateReady)
	{
		if (state == RecorderProtocol::kStateIdle)
		{
			uint8_t armLe[4];
			SerialProtocol::storeLE(armLe, 4, RecorderProtocol::kStateArmed);
			if (!debugProbe->writeMemory(session.ctrlAddr + offsetof(H, state), armLe, 4))
				return ReaderError::ReadFailed;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return ReaderError::None;
	}

	waitingForTrigger_.store(false);
	const uint32_t sampleCount = std::clamp(SerialProtocol::loadLE(statusBytes + offsetof(H, sampleCount), 4), 1u, session.maxSamples);
	const uint32_t startIdx = SerialProtocol::loadLE(statusBytes + offsetof(H, startIndex), 4) % session.maxSamples;
	const uint32_t trigIdx = SerialProtocol::loadLE(statusBytes + offsetof(H, trigSampleIndex), 4);

	const uint32_t bytesToRead = (startIdx == 0u && sampleCount < session.maxSamples)
		? (sampleCount * session.packSize)
		: (session.maxSamples * session.packSize);
	if (!debugProbe->readMemory(session.bufferAddr, session.rawBytes.data(), bytesToRead))
		return ReaderError::ReadFailed;

	const double dt = double(session.timebaseNs) * 1e-9 * double(session.samplesToSkip + 1u);
	session.timeBuf.resize(sampleCount);
	for (uint32_t i = 0u; i < sampleCount; ++i)
		session.timeBuf[i] = double(i) * dt;

	const double triggerTime = double(std::min(trigIdx, sampleCount - 1u)) * dt;
	if (session.triggerEnabled)
	{
		triggerCount_.fetch_add(1);
		std::lock_guard<std::mutex> infoLock(triggerInfoMtx_);
		lastTriggerTime_ = triggerTime;
		hasLastTrigger_ = true;
	}

	{
		std::lock_guard<std::mutex> lock(*mtx);
		std::unordered_map<uint32_t, uint32_t> addrToCh;
		for (uint32_t ch = 0u; ch < session.channels.size(); ++ch)
			addrToCh[session.channels[ch].address] = ch;

		std::unordered_map<Variable*, std::vector<double>> decodedVars;
		auto decodeVar = [&](Variable* var) -> const std::vector<double>*
		{
			if (!var)
				return nullptr;
			if (auto it = decodedVars.find(var); it != decodedVars.end())
				return &it->second;
			auto chIt = addrToCh.find(var->getAddress());
			if (chIt == addrToCh.end())
				return nullptr;
			const auto& ch = session.channels[chIt->second];
			auto& vec = decodedVars[var];
			vec.resize(sampleCount);
			for (uint32_t i = 0u; i < sampleCount; ++i)
			{
				const uint32_t phys = (startIdx + i) % session.maxSamples;
				const uint32_t raw = SerialProtocol::loadLE(session.rawBytes.data() + size_t(phys) * session.packSize + ch.packOffset, ch.size);
				var->setRawValue(raw);
				vec[i] = var->transformToDouble();
			}
			return &vec;
		};

		if (auto group = plotGroupHandler->getActiveGroup())
		{
			for (auto& [plotName, plotElem] : *group)
			{
				if (!plotElem.visibility || !plotElem.plot || plotElem.plot->getArrayDisplay())
					continue;
				auto& plot = *plotElem.plot;
				if (plot.getType() == Plot::Type::CURVE)
				{
					plot.getXAxisSeries()->replaceAll(session.timeBuf);
					plot.hasTriggerTime = session.triggerEnabled;
					plot.triggerTime = triggerTime;
					for (auto& [serName, ser] : plot.getSeriesMap())
						if (ser->visible)
							if (const auto* vals = decodeVar(ser->var))
								ser->buffer->replaceAll(*vals);
				}
				else if (plot.getType() == Plot::Type::XY)
				{
					if (const auto* xVals = decodeVar(plot.getXAxisVariable()))
						plot.getXAxisSeries()->replaceAll(*xVals);
					for (auto& [serName, ser] : plot.getSeriesMap())
						if (ser->visible)
							if (const auto* yVals = decodeVar(ser->var))
								ser->buffer->replaceAll(*yVals);
				}
				else
				{
					for (auto& [serName, ser] : plot.getSeriesMap())
						if (ser->visible)
							if (const auto* vals = decodeVar(ser->var); vals && !vals->empty())
								ser->buffer->addPoint(vals->back());
				}
			}
		}
	}

	frameCount_.fetch_add(1);

	if (singleShot.exchange(false))
	{
		stopRecorderSession(session);
		setState(State::STOP);
		return ReaderError::None;
	}

	uint8_t armLe[4];
	SerialProtocol::storeLE(armLe, 4, RecorderProtocol::kStateArmed);
	if (!debugProbe->writeMemory(session.ctrlAddr + offsetof(H, state), armLe, 4))
		return ReaderError::ReadFailed;
	waitingForTrigger_.store(session.triggerEnabled);
	return ReaderError::None;
}

void ViewerDataHandler::stopRecorderSession(RecorderSession& session)
{
	if (!session.active)
		return;
	if (debugProbe)
	{
		uint8_t idleLe[4] = {0, 0, 0, 0};
		debugProbe->writeMemory(session.ctrlAddr + offsetof(RecorderProtocol::HeaderLayout, state), idleLe, 4);
	}
	session.active = false;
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
