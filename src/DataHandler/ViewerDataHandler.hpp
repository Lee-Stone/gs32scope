#pragma once

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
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

	struct RecorderInfo
	{
		uint32_t version = 0;
		uint32_t revision = 0;
		uint32_t timebaseNs = 0;
		uint32_t maxBufferSize = 0;
		uint32_t maxVariables = 0;
		bool floatSupport = false;
		uint32_t settingsAddr = 0;
		uint32_t ctrlAddr = 0;
	};

	typedef struct Settings
	{
		uint32_t sampleFrequencyHz = 100;
		uint32_t maxPoints = 10000;
		uint32_t maxViewportPoints = 5000;
		uint32_t viewportWidthMs = 1000;
		uint32_t sampleMemoryLimitMB = 1024;
		bool refreshAddressesOnElfChange = false;
		bool stopAcqusitionOnElfChange = false;
		bool recorderEnabled = false;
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
	void setElfPath(const std::string& path);

	Settings getSettings() const;
	void setSettings(const Settings& newSettings);
	void setSingleShot(bool single) { singleShot.store(single); }

	std::optional<RecorderInfo> detectRecorder(std::string& errorMsg);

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
	bool isFrameCaptureActive() const { return frameCaptureActive_.load(); }
	uint64_t getFrameCount() const { return frameCount_.load(); }
	uint32_t getFramePeriodNs() const { return framePeriodNs_.load(); }
	bool getLastTriggerTime(double& time) const;
	uint64_t getSampleMemoryLimitBytes() const;
	uint64_t getSampleMemoryUsedBytes() const;

   private:
	using SampleListType = std::vector<std::pair<uint32_t, uint8_t>>;
	enum class ReaderError { None, EmptySampleList, ConnectionFailed, ReadFailed, ArrayTooLarge, RecorderError };
	struct ArrayCapture
	{
		std::shared_ptr<Plot::Series> series;
		Variable::Type type;
		uint32_t address;
		uint32_t length;
	};
	struct RecorderChannel
	{
		uint32_t address = 0;
		uint32_t size = 4;
		uint32_t packOffset = 0;
		Variable::Type type = Variable::Type::F32;
	};
	struct RecorderSession
	{
		bool active = false;
		bool triggerEnabled = false;
		uint32_t ctrlAddr = 0;
		uint32_t bufferAddr = 0;
		uint32_t timebaseNs = 50000;
		uint32_t packSize = 0;
		uint32_t maxSamples = 0;
		uint32_t samplesToSkip = 0;
		std::vector<RecorderChannel> channels;
		std::vector<uint8_t> rawBytes;
		std::vector<double> timeBuf;
	};

	void updateVariables(double timestamp, const std::unordered_map<uint32_t, double>& values);
	void dataHandler();
	void prepareCSVFile();
	void createSampleList();
	std::vector<ArrayCapture> collectArrays() const;
	ReaderError captureArrays(const std::vector<ArrayCapture>& arrays);
	std::optional<RecorderInfo> readRecorderInfoOnOpenProbe(std::string& errorMsg);
	ReaderError startRecorderSession(RecorderSession& session);
	ReaderError pollRecorderSession(RecorderSession& session);
	void stopRecorderSession(RecorderSession& session);
	void setRecorderError(const std::string& msg);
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
	mutable std::mutex errorMsgMtx_;
	std::string recorderErrorMsg_;
	std::mutex recorderDetectMtx_;
	std::unordered_map<std::string, double> csvEntry;

	SampleListType sampleList;

	/* Trigger & high-speed recorder state shared between the acquisition thread and the UI. */
	std::atomic<bool> waitingForTrigger_{false};
	std::atomic<bool> capturingTrigger_{false};
	std::atomic<uint64_t> triggerCount_{0};
	std::atomic<bool> frameCaptureActive_{false};
	std::atomic<uint64_t> frameCount_{0};
	std::atomic<uint32_t> framePeriodNs_{0};
	mutable std::mutex elfPathMtx_;
	std::string elfPath_;
	mutable std::mutex triggerInfoMtx_;
	double lastTriggerTime_ = 0.0;
	bool hasLastTrigger_ = false;
	double triggerWindowEnd_ = 0.0;
	double holdoffUntil_ = 0.0;
	std::unordered_map<std::string, Trigger::Runtime> triggerRuntimes_;
	std::unordered_map<const Plot*, uint32_t> plotTickCounters_;
};
