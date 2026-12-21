#pragma once

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "DataHandlerBase.hpp"
#include "IDebugProbe.hpp"
#include "MovingAverage.hpp"
#include "Trigger.hpp"
#include "VariableHandler.hpp"

class ViewerDataHandler : public DataHandlerBase
{
   public:
	static constexpr uint32_t minSamplinFrequencyHz = 1;
	static constexpr uint32_t maxSamplinFrequencyHz = 1000000;

	typedef struct Settings
	{
		uint32_t sampleFrequencyHz = 100;
		uint32_t maxPoints = 10000;
		uint32_t maxViewportPoints = 5000;
		uint32_t viewportWidthMs = 1000;
		uint32_t sampleMemoryLimitMB = 1024;
		bool refreshAddressesOnElfChange = false;
		bool stopAcqusitionOnElfChange = false;
		bool shouldLog = false;
		std::string logFilePath = "";
		std::string gdbCommand = "gdb";
	} Settings;

	ViewerDataHandler(PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, PlotHandler* plotHandler, std::atomic<bool>& done, std::mutex* mtx, spdlog::logger* logger);
	virtual ~ViewerDataHandler();

	std::string getLastReaderError() const override;
	bool writeSeriesValue(Variable& var, double value);

	IDebugProbe::DebugProbeSettings getProbeSettings() const;
	void setProbeSettings(const IDebugProbe::DebugProbeSettings& settings);

	void setDebugProbe(std::shared_ptr<IDebugProbe> probe);

	Settings getSettings() const;
	void setSettings(const Settings& newSettings);
	void setSingleShot(bool single) { singleShot.store(single); }

	double getAverageSamplingFrequency() const
	{
		const double period = averageSamplingPeriod.load(std::memory_order_relaxed);
		return period > 0.0 ? 1.0 / period : 0.0;
	}

	/* Effective values after applying the active sampling group's overrides. */
	uint32_t getEffectiveSamplingFrequencyHz() const;
	double getEffectiveViewportWidthMs() const;
	void applySampleMemoryLimit();

	bool isWaitingForTrigger() const { return waitingForTrigger_.load(); }
	bool isCapturingTrigger() const { return capturingTrigger_.load(); }
	uint64_t getTriggerCount() const { return triggerCount_.load(); }
	bool getLastTriggerTime(double& time) const;
	uint64_t getSampleMemoryLimitBytes() const;
	uint64_t getSampleMemoryUsedBytes() const;

   private:
	using SampleListType = std::vector<std::pair<uint32_t, uint8_t>>;
	enum class ReaderError { None, EmptySampleList, ConnectionFailed, ReadFailed, ArrayTooLarge };
	struct ArrayCapture
	{
		std::shared_ptr<Plot::Series> series;
		Variable::Type type;
		uint32_t address;
		uint32_t length;
	};

	void updateVariables(double timestamp, const std::unordered_map<uint32_t, double>& values);
	void dataHandler();
	void prepareCSVFile();
	void createSampleList();
	std::vector<ArrayCapture> collectArrays() const;
	ReaderError captureArrays(const std::vector<ArrayCapture>& arrays);
	void resetTriggerState();
	void handleTrigger(double timestamp);
	Variable* getTriggerSource(const Trigger::Settings& trigger) const;
	void clearPlotTriggerView();

   private:
	static constexpr size_t maxVariablesOnSinglePlot = 100;
	std::shared_ptr<IDebugProbe> debugProbe;
	IDebugProbe::DebugProbeSettings probeSettings{};
	MovingAverage samplingPeriodFilter{1000};
	std::atomic<double> averageSamplingPeriod{0.0};
	Settings settings{};
	std::atomic<bool> singleShot{false};
	std::atomic<ReaderError> readerError_{ReaderError::None};
	std::unordered_map<std::string, double> csvEntry;

	SampleListType sampleList;

	/* Trigger state shared between the acquisition thread and the UI. */
	std::atomic<bool> waitingForTrigger_{false};
	std::atomic<bool> capturingTrigger_{false};
	std::atomic<uint64_t> triggerCount_{0};
	mutable std::mutex triggerInfoMtx_;
	double lastTriggerTime_ = 0.0;
	bool hasLastTrigger_ = false;
	double triggerWindowEnd_ = 0.0;
	double holdoffUntil_ = 0.0;
	std::unordered_map<std::string, Trigger::Runtime> triggerRuntimes_;
	std::unordered_map<const Plot*, uint32_t> plotTickCounters_;
};
