#pragma once

#include <span>
#include <string>
#include <vector>

#include "IDebugProbe.hpp"

class SerialDebugProbe : public IDebugProbe
{
  public:
	struct DriverInfo
	{
		uint32_t version = 0;
		uint32_t revision = 0;
		uint32_t maxVariables = 0;
	};

	~SerialDebugProbe() override;
	void setElfFile(const std::string& path, const std::string& gdb);
	std::optional<DriverInfo> detect(const DebugProbeSettings& settings);
	bool startAcqusition(const DebugProbeSettings& settings, std::vector<std::pair<uint32_t, uint8_t>>& entries,
						 uint32_t frequency) override;
	bool stopAcqusition() override;
	void cancelIo() override;
	bool isValid() const override { return isRunning.load(); }
	std::string getTargetName() override { return "RISC-V"; }
	std::optional<varEntryType> readSingleEntry() override { return std::nullopt; }
	bool readMemory(uint32_t address, uint8_t* buffer, uint32_t size) override;
	bool readMemoryBatch(const std::vector<std::pair<uint32_t, uint8_t>>& entries,
						 std::unordered_map<uint32_t, double>& output) override;
	bool writeMemory(uint32_t address, uint8_t* buffer, uint32_t size) override;
	std::string getLastErrorMsg() const override;
	std::vector<std::string> getConnectedDevices() override;

  private:
	using Entry = std::pair<uint32_t, uint8_t>;
	bool open(const DebugProbeSettings& settings);
	void close();
	std::optional<DriverInfo> identify(const DebugProbeSettings& settings);
	bool readVariables(std::span<const Entry> entries);
	bool exchange(std::span<uint8_t> response);
	void beginRequest(uint8_t command, uint8_t length);
	void appendAddress(uint32_t address);

	void* port_ = nullptr;
	std::atomic<void*> activeWinHandle_{nullptr};
	std::atomic<bool> abortRequested_{false};
	bool ftdi_ = false;
	bool lastIoError_ = false;
	uint8_t previousLatency_ = 0;
	std::string elfPath_;
	std::string gdb_;
	std::vector<uint8_t> request_;
	std::vector<uint8_t> response_;
	DriverInfo driverInfo_;
};
