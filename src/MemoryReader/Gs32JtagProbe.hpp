#ifndef _GS32JTAGPROBE_HPP
#define _GS32JTAGPROBE_HPP

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "IDebugProbe.hpp"
#include "spdlog/spdlog.h"

/*
 * GS32 JTAG probe: the only debug transport kept in this rewrite.
 * It wraps gs32link_gslink.dll (FTDI MPSSE + JTAG + RISC-V SBA) behind
 * the IDebugProbe interface used by the GS32Scope variable viewer.
 */
class Gs32JtagProbe : public IDebugProbe
{
   public:
	explicit Gs32JtagProbe(spdlog::logger* logger = nullptr);
	~Gs32JtagProbe() override;

	bool startAcqusition(const DebugProbeSettings& probeSettings,
						 std::vector<std::pair<uint32_t, uint8_t>>& addressSizeVector,
						 uint32_t samplingFreqency) override;
	bool stopAcqusition() override;
	bool isValid() const override;
	std::string getTargetName() override;
	std::optional<varEntryType> readSingleEntry() override { return std::nullopt; }
	bool readMemory(uint32_t address, uint8_t* buf, uint32_t size) override;
	bool readMemoryBatch(const std::vector<std::pair<uint32_t, uint8_t>>& entries,
						 std::unordered_map<uint32_t, double>& out) override;
	bool writeMemory(uint32_t address, uint8_t* buf, uint32_t size) override;
	std::string getLastErrorMsg() const override;
	std::vector<std::string> getConnectedDevices() override;

   private:
	bool loadLibrary();
	void unloadLibrary();
	void setError(const std::string& text);

	void* handle_ = nullptr;
	void* module_ = nullptr;
	std::atomic<bool> valid_{false};
	mutable std::mutex stateMtx_;
	std::string lastError_;
	spdlog::logger* logger_ = nullptr;
	std::vector<uint8_t> batchBuf_;
};

#endif
