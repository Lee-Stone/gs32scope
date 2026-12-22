#ifndef _IVARIABLEREADER_HPP
#define _IVARIABLEREADER_HPP

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "RingBuffer.hpp"

class IDebugProbe
{
   public:
	enum Mode
	{
		NORMAL = 0,
		HSS = 1,
	};
	enum Type : uint32_t { Jtag = 0, Serial = 1 };

	typedef struct
	{
		uint32_t debugProbe = 0;
		std::string serialNumber = "";
		std::string device = "";
		Mode mode = Mode::NORMAL;
		uint32_t speedkHz = 4000;
		std::string serialPort;
		uint32_t serialBaud = 115200;

	} DebugProbeSettings;

	/* timestamp (first) and a map of <address-value> entries (second) only fo HSS mode */
	using varEntryType = std::pair<double, std::unordered_map<uint32_t, double>>;

	virtual ~IDebugProbe() = default;
	virtual bool startAcqusition(const DebugProbeSettings& probeSettings, std::vector<std::pair<uint32_t, uint8_t>>& addressSizeVector, uint32_t samplingFreqency) = 0;
	virtual bool stopAcqusition() = 0;
	virtual void cancelIo() {}
	virtual bool isValid() const = 0;
	virtual std::string getTargetName() = 0;

	/* only HSS mode */
	virtual std::optional<varEntryType> readSingleEntry() = 0;

	/* NORMAL mode */
	virtual bool readMemory(uint32_t address, uint8_t* buf, uint32_t size) = 0;
	/* Batch read: probe may override with a single bus transaction. */
	virtual bool readMemoryBatch(const std::vector<std::pair<uint32_t, uint8_t>>& entries, std::unordered_map<uint32_t, double>& out)
	{
		for (const auto& [address, size] : entries)
		{
			uint32_t value = 0;
			if (!readMemory(address, reinterpret_cast<uint8_t*>(&value), size))
				return false;
			out[address] = value;
		}
		return true;
	}
	virtual bool writeMemory(uint32_t address, uint8_t* buf, uint32_t size) = 0;

	virtual std::string getLastErrorMsg() const = 0;

	virtual std::vector<std::string> getConnectedDevices() = 0;

   protected:
	std::atomic<bool> isRunning = false;
	std::string lastErrorMsg = "";
	mutable std::mutex mtx;
};

#endif
