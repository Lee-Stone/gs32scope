#include "Gs32JtagProbe.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string_view>
#include "nlohmann/json.hpp"
#include <windows.h>

#include "gs32link.h"
#include "spdlog/spdlog.h"

namespace
{
using FnOpen = int (*)(const gs32_config_t*, gs32_handle_t*);
using FnClose = int (*)(gs32_handle_t);
using FnRead = int (*)(gs32_handle_t, const gs32_mem_region_t*, uint32_t, uint8_t*, uint32_t, uint32_t);
using FnWrite = int (*)(gs32_handle_t, const gs32_mem_region_t*, uint32_t, const uint8_t*, uint32_t, uint32_t);
using FnLastError = const char* (*)(gs32_handle_t);

using FnListJtagDevices = int (*)(char*, uint32_t);

struct Api
{
	FnListJtagDevices listJtagDevices = nullptr;
	HMODULE mod = nullptr;
	FnOpen open = nullptr;
	FnClose close = nullptr;
	FnRead read = nullptr;
	FnWrite write = nullptr;
	FnLastError lastError = nullptr;
};

Api& api()
{
	static Api a;
	return a;
}

std::filesystem::path moduleDirectory()
{
	wchar_t buf[MAX_PATH] = {};
	GetModuleFileNameW(nullptr, buf, MAX_PATH);
	return std::filesystem::path(buf).parent_path();
}

uint32_t bytesToU32(const uint8_t* p, uint32_t size)
{
	uint32_t v = 0;
	std::memcpy(&v, p, std::min<uint32_t>(size, sizeof(v)));
	return v;
}
} // namespace

Gs32JtagProbe::Gs32JtagProbe(spdlog::logger* logger) : logger_(logger) {}

Gs32JtagProbe::~Gs32JtagProbe()
{
	stopAcqusition();
	/* Keep gs32link_gslink.dll (and its FTDI D2XX dependency) loaded for process lifetime
	 * so process exit never triggers FreeLibrary deadlocks on ftd2xx.dll. */
}

bool Gs32JtagProbe::loadLibrary()
{
	Api& a = api();
	if (a.mod)
		return true;

	const std::filesystem::path exeDir = moduleDirectory();
	const std::filesystem::path candidates[] = {
		exeDir / "drivers" / "gs32link_gslink.dll",
		exeDir / "gs32link_gslink.dll",
		std::filesystem::path("drivers") / "gs32link_gslink.dll",
		std::filesystem::path("gs32link_gslink.dll"),
	};
	for (const auto& p : candidates)
	{
		a.mod = LoadLibraryW(p.wstring().c_str());
		if (a.mod)
			break;
	}
	if (!a.mod)
	{
		setError("无法加载 gs32link_gslink.dll");
		return false;
	}
	a.listJtagDevices = reinterpret_cast<FnListJtagDevices>(GetProcAddress(a.mod, "gs32_list_jtag_devices"));
	a.open = reinterpret_cast<FnOpen>(GetProcAddress(a.mod, "gs32_open"));
	a.close = reinterpret_cast<FnClose>(GetProcAddress(a.mod, "gs32_close"));
	a.read = reinterpret_cast<FnRead>(GetProcAddress(a.mod, "gs32_read"));
	a.write = reinterpret_cast<FnWrite>(GetProcAddress(a.mod, "gs32_write"));
	a.lastError = reinterpret_cast<FnLastError>(GetProcAddress(a.mod, "gs32_last_error"));
	if (!a.open || !a.close || !a.read || !a.write || !a.lastError)
	{
		FreeLibrary(a.mod);
		a.mod = nullptr;
		setError("gs32link_gslink.dll 缺少所需接口");
		return false;
	}
	return true;
}

void Gs32JtagProbe::unloadLibrary()
{
	Api& a = api();
	if (a.mod)
	{
		FreeLibrary(a.mod);
		a.mod = nullptr;
		a.open = nullptr;
		a.listJtagDevices = nullptr;
		a.close = nullptr;
		a.read = nullptr;
		a.write = nullptr;
		a.lastError = nullptr;
	}
}

void Gs32JtagProbe::setError(const std::string& text)
{
	std::lock_guard<std::mutex> lk(stateMtx_);
	lastError_ = text;
}

bool Gs32JtagProbe::startAcqusition(const DebugProbeSettings& probeSettings,
									std::vector<std::pair<uint32_t, uint8_t>>& addressSizeVector,
									uint32_t samplingFreqency)
{
	(void)addressSizeVector;
	(void)samplingFreqency;
	stopAcqusition();
	if (!loadLibrary())
		return false;

	Api& a = api();
	gs32_config_t cfg{};
	cfg.backend = "gslink";
	cfg.device = "riscv32";
	cfg.interface = "jtag";
	cfg.speed_khz = probeSettings.speedkHz ? probeSettings.speedkHz : 4000;
	const auto& deviceId = probeSettings.serialNumber;
	const bool explicitDevice = deviceId.starts_with("d2xx-") || deviceId.starts_with("usb-serial:");
	if (explicitDevice && !a.listJtagDevices)
	{
		setError("当前驱动无法按编号连接 JTAG 调试器");
		return false;
	}
	const std::string extra = explicitDevice ? nlohmann::json{{"port", deviceId}}.dump() : "";
	cfg.extra = extra.empty() ? nullptr : extra.c_str();

	gs32_handle_t h = nullptr;
	const int rc = a.open(&cfg, &h);
	if (rc != GS32_OK || !h)
	{
		const char* e = a.lastError(nullptr);
		setError(e && *e ? e : "JTAG 连接失败");
		if (logger_)
			logger_->error("JTAG open failed: {}", getLastErrorMsg());
		return false;
	}
	{
		std::lock_guard<std::mutex> lk(stateMtx_);
		handle_ = h;
		lastError_.clear();
	}
	valid_.store(true);
	isRunning.store(true);
	if (logger_)
		logger_->info("JTAG connected (RISC-V, {} kHz)", cfg.speed_khz);
	return true;
}

bool Gs32JtagProbe::stopAcqusition()
{
	isRunning.store(false);
	Api& a = api();
	void* h = nullptr;
	{
		std::lock_guard<std::mutex> lk(stateMtx_);
		h = handle_;
		handle_ = nullptr;
	}
	if (h && a.close)
		a.close(h);
	valid_.store(false);
	return true;
}

bool Gs32JtagProbe::isValid() const
{
	return valid_.load();
}

std::string Gs32JtagProbe::getTargetName()
{
	return "RISC-V";
}

bool Gs32JtagProbe::readMemory(uint32_t address, uint8_t* buf, uint32_t size)
{
	if (!buf || !size)
		return false;
	Api& a = api();
	void* h = nullptr;
	{
		std::lock_guard<std::mutex> lk(stateMtx_);
		h = handle_;
	}
	if (!h || !a.read)
	{
		setError("JTAG 未连接");
		return false;
	}
	gs32_mem_region_t region{address, size};
	const int rc = a.read(h, &region, 1, buf, size, 0);
	if (rc != GS32_OK)
	{
		const char* e = a.lastError(h);
		setError(e && *e ? e : "JTAG 读取失败");
		return false;
	}
	return true;
}

bool Gs32JtagProbe::readMemoryBatch(const std::vector<std::pair<uint32_t, uint8_t>>& entries,
									std::unordered_map<uint32_t, double>& out)
{
	if (entries.empty())
		return true;
	Api& a = api();
	void* h = nullptr;
	{
		std::lock_guard<std::mutex> lk(stateMtx_);
		h = handle_;
	}
	if (!h || !a.read)
	{
		setError("JTAG 未连接");
		return false;
	}

	std::vector<gs32_mem_region_t> regions;
	regions.reserve(entries.size());
	uint32_t total = 0;
	for (const auto& [addr, size] : entries)
	{
		regions.push_back({addr, size});
		total += size;
	}
	batchBuf_.resize(total);
	const int rc = a.read(h, regions.data(), uint32_t(regions.size()),
						  batchBuf_.data(), total, 0);
	if (rc != GS32_OK)
	{
		const char* e = a.lastError(h);
		setError(e && *e ? e : "JTAG 批量读取失败");
		return false;
	}
	uint32_t off = 0;
	for (const auto& [addr, size] : entries)
	{
		out[addr] = double(bytesToU32(batchBuf_.data() + off, size));
		off += size;
	}
	return true;
}

bool Gs32JtagProbe::writeMemory(uint32_t address, uint8_t* buf, uint32_t size)
{
	if (!buf || !size)
		return false;
	Api& a = api();
	void* h = nullptr;
	{
		std::lock_guard<std::mutex> lk(stateMtx_);
		h = handle_;
	}
	if (!h || !a.write)
	{
		setError("JTAG 未连接");
		return false;
	}
	gs32_mem_region_t region{address, size};
	const int rc = a.write(h, &region, 1, buf, size, 0);
	if (rc != GS32_OK)
	{
		const char* e = a.lastError(h);
		setError(e && *e ? e : "JTAG 写入失败");
		return false;
	}
	return true;
}

std::string Gs32JtagProbe::getLastErrorMsg() const
{
	std::lock_guard<std::mutex> lk(stateMtx_);
	return lastError_;
}

std::vector<std::string> Gs32JtagProbe::getConnectedDevices()
{
	if (!loadLibrary())
		return {};
	Api& a = api();
	if (a.listJtagDevices)
	{
		std::vector<char> buffer(4096);
		int bytes = a.listJtagDevices(buffer.data(), static_cast<uint32_t>(buffer.size()));
		if (bytes > static_cast<int>(buffer.size()))
		{
			buffer.resize(bytes);
			bytes = a.listJtagDevices(buffer.data(), static_cast<uint32_t>(buffer.size()));
		}
		std::vector<std::string> ids;
		if (bytes <= 0 || bytes > static_cast<int>(buffer.size()))
			return ids;
		std::string_view list(buffer.data(), bytes - 1);
		for (size_t end; (end = list.find('\0')) != std::string_view::npos; list.remove_prefix(end + 1))
			if (end != 0)
				ids.emplace_back(list.substr(0, end));
		return ids;
	}
	if (valid_.load())
		return {"auto"};

	gs32_config_t cfg{};
	cfg.backend = "gslink";
	cfg.device = "riscv32";
	cfg.interface = "jtag";
	cfg.speed_khz = 4000;
	cfg.extra = nullptr;
	gs32_handle_t h = nullptr;
	const int rc = a.open(&cfg, &h);
	if (rc == GS32_OK && h)
	{
		a.close(h);
		return {"auto"};
	}
	return {};
}
