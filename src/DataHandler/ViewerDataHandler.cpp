#include "ViewerDataHandler.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>

namespace
{
constexpr uint32_t kMaxPointsPerBuffer = 200000;
constexpr uint32_t kMinPointsPerBuffer = 100;
} // namespace

ViewerDataHandler::ViewerDataHandler(PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, PlotHandler* plotHandler, std::atomic<bool>& done, std::mutex* mtx, spdlog::logger* logger) : DataHandlerBase(plotGroupHandler, variableHandler, plotHandler, done, mtx, logger)
{
	dataHandle = std::thread(&ViewerDataHandler::dataHandler, this);
}
ViewerDataHandler::~ViewerDataHandler()
{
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
	return debugProbe->getLastErrorMsg();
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
	const bool triggerAvailable = trig.enabled && !trig.source.empty() && variableHandler->contains(trig.source);
	if (!triggerAvailable)
	{
		waitingForTrigger_.store(false);
		capturingTrigger_.store(false);
		return;
	}

	Trigger::Runtime& runtime = triggerRuntimes_[group->getName()];
	const double sourceValue = variableHandler->getVariable(trig.source)->getValue();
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
	/* get raw values and put them into variables based on addresses */
	for (std::shared_ptr<Variable> var : *variableHandler)
	{
		uint32_t address = var->getAddress();
		if (values.contains(address))
			var->setRawValue(values.at(address));
	}

	for (std::shared_ptr<Variable> var : *variableHandler)
	{
		uint32_t address = var->getAddress();
		if (values.contains(address))
			csvEntry[var->getName()] = var->transformToDouble();
	}

	const uint32_t effectiveHz = getEffectiveSamplingFrequencyHz();
	for (auto plot : *plotHandler)
	{
		bool due = true;
		uint32_t& counter = plotTickCounters_[plot.get()];
		if (plot->samplingRateLimit > 0 && plot->samplingRateLimit < effectiveHz)
		{
			const uint32_t divisor = std::max(1u, static_cast<uint32_t>(std::lround(double(effectiveHz) / double(plot->samplingRateLimit))));
			due = (counter % divisor) == 0;
		}
		counter++;
		if (!due)
			continue;

		std::lock_guard<std::mutex> lock(*mtx);
		/* thread-safe part */
		plot->updateSeries();
		plot->addTimePoint(timestamp);
	}

	if (settings.shouldLog)
		csvStreamer->writeLine(timestamp, csvEntry);
}

void ViewerDataHandler::dataHandler()
{
	std::chrono::time_point<std::chrono::steady_clock> start;
	uint32_t timer = 0;
	double lastT = 0.0;

	while (!done)
	{
		if (viewerState == State::RUN)
		{
			double period = std::chrono::duration_cast<std::chrono::duration<double>>(std::chrono::steady_clock::now() - start).count();

			if (probeSettings.mode == IDebugProbe::Mode::HSS)
			{
				if (!debugProbe->isValid())
					setState(State::STOP);

				auto maybeEntry = debugProbe->readSingleEntry();

				if (!maybeEntry.has_value())
					continue;

				auto [timestamp, rawValues] = maybeEntry.value();

				updateVariables(timestamp, rawValues);
				if (singleShot.exchange(false))
					setState(State::STOP);

				/* filter sampling frequency */
				averageSamplingPeriod = samplingPeriodFilter.filter((period - lastT));
				lastT = period;
				timer++;
			}

			else if (period > ((1.0 / getEffectiveSamplingFrequencyHz()) * timer))
			{
				std::unordered_map<uint32_t, double> rawValues;

				/* sample by address in one probe transaction when supported */
				if (!debugProbe->readMemoryBatch(sampleList, rawValues))
					setState(State::STOP);
				double timestamp = std::chrono::duration_cast<std::chrono::duration<double>>(std::chrono::steady_clock::now() - start).count();
				updateVariables(timestamp, rawValues);

				bool triggerActive = false;
				if (auto group = plotGroupHandler->getActiveGroup())
				{
					const auto& trig = group->getTrigger();
					triggerActive = trig.enabled && !trig.source.empty() && variableHandler->contains(trig.source);
				}
				handleTrigger(timestamp);
				if (viewerState == State::RUN && !triggerActive && singleShot.exchange(false))
					setState(State::STOP);

				/* filter sampling frequency */
				averageSamplingPeriod = samplingPeriodFilter.filter((period - lastT));
				lastT = period;
				timer++;
			}
		}
		else
			std::this_thread::sleep_for(std::chrono::milliseconds(20));

		if (stateChangeOrdered)
		{
			if (viewerState == State::RUN)
			{
				createSampleList();
				applySampleMemoryLimit();
				prepareCSVFile();
				resetTriggerState();

				if (debugProbe->startAcqusition(probeSettings, sampleList, getEffectiveSamplingFrequencyHz()))
				{
					timer = 0;
					lastT = 0.0;
					start = std::chrono::steady_clock::now();
					if (auto group = plotGroupHandler->getActiveGroup())
					{
						const auto& trig = group->getTrigger();
						waitingForTrigger_.store(trig.enabled && !trig.source.empty() && variableHandler->contains(trig.source));
					}
				}
				else
					viewerState = State::STOP;
			}
			else
			{
				debugProbe->stopAcqusition();
				waitingForTrigger_.store(false);
				capturingTrigger_.store(false);
				if (settings.shouldLog)
					csvStreamer->finishLogging();
			}
			stateChangeOrdered = false;
		}
	}
}

void ViewerDataHandler::createSampleList()
{
	sampleList.clear();

	auto checkIfElementExists = [&](std::pair<uint32_t, uint8_t> newElement)
	{
		return std::find_if(sampleList.begin(), sampleList.end(), [&newElement](const std::pair<uint32_t, uint8_t>& element)
							{ return element == newElement; }) != sampleList.end();
	};

	for (auto& [name, plotElem] : *plotGroupHandler->getActiveGroup())
	{
		auto plot = plotElem.plot;

		if (!plotElem.visibility)
			continue;

		for (auto& [name, ser] : plot->getSeriesMap())
		{
			if (!ser->visible)
				continue;

			std::pair<uint32_t, uint8_t> newElement = {ser->var->getAddress(), ser->var->getSize()};

			if (!checkIfElementExists(newElement))
				sampleList.push_back(newElement);

			Variable* maybeXAxisVariable = plot->getXAxisVariable();
			if (plot->getType() == Plot::Type::XY && maybeXAxisVariable != nullptr)
			{
				newElement = {maybeXAxisVariable->getAddress(), maybeXAxisVariable->getSize()};
				if (!checkIfElementExists(newElement))
					sampleList.push_back(newElement);
			}
		}
	}

	/* Trigger sources are sampled even if the trigger is configured on a hidden plot. */
	if (auto activeGroup = plotGroupHandler->getActiveGroup())
	{
		const auto& trig = activeGroup->getTrigger();
		if (trig.enabled && !trig.source.empty() && variableHandler->contains(trig.source))
		{
			auto var = variableHandler->getVariable(trig.source);
			std::pair<uint32_t, uint8_t> newElement = {var->getAddress(), var->getSize()};
			if (!checkIfElementExists(newElement))
				sampleList.push_back(newElement);
		}
	}

	/* additionally scan for eventual bases of fractional variables that should be sampled */
	for (auto variable : *variableHandler)
	{
		if (variable->getFractional().baseVariable != nullptr)
		{
			auto var = variable->getFractional().baseVariable;
			std::pair<uint32_t, uint8_t> newElement = {var->getAddress(), var->getSize()};

			if (!checkIfElementExists(newElement))
				sampleList.push_back(newElement);
		}
	}

	/* mark actively sampled varaibles */
	for (auto variable : *variableHandler)
	{
		variable->setIsCurrentlySampled(false);
		if (std::find(sampleList.begin(), sampleList.end(), std::pair<uint32_t, uint8_t>(variable->getAddress(), variable->getSize())) != sampleList.end())
			variable->setIsCurrentlySampled(true);
	}
}

void ViewerDataHandler::prepareCSVFile()
{
	if (!settings.shouldLog)
		return;

	std::vector<std::string> headerNames;

	for (auto& [name, plotElem] : *plotGroupHandler->getActiveGroup())
	{
		auto plot = plotElem.plot;

		if (!plotElem.visibility)
			continue;
		if (plot->samplingRateLimit > 0)
			continue; /* rate-limited variables are not written to the log */

		for (auto& [name, ser] : plot->getSeriesMap())
			headerNames.push_back(name);
	}
	csvStreamer->prepareFile(settings.logFilePath);
	csvStreamer->createHeader(headerNames);
}
