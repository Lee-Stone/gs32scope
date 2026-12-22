#include "SerialDebugProbe.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <string_view>

#include "GdbParser.hpp"
#include "SerialProtocol.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
int portNumber(std::string_view name)
{
	if (!name.starts_with("COM"))
		return 0;
	int number = 0;
	const auto result = std::from_chars(name.data() + 3, name.data() + name.size(), number);
	return result.ec == std::errc{} && result.ptr == name.data() + name.size() && number > 0 ? number : 0;
}

bool scalarWidth(uint32_t size)
{
	return size == 1 || size == 2 || size == 4;
}

bool fitsAddressSpace(uint32_t address, uint32_t size)
{
	return size != 0 && size - 1 <= std::numeric_limits<uint32_t>::max() - address;
}

#ifdef _WIN32
struct FtdiUart
{
	using Status = ULONG;
	using Transfer = Status (WINAPI*)(HANDLE, void*, DWORD, DWORD*);
	using InfoDetail = Status (WINAPI*)(DWORD, DWORD*, DWORD*, DWORD*, DWORD*, char*, char*, HANDLE*);

	template <typename Fn> Fn load(const char* name) const
	{
		return module ? reinterpret_cast<Fn>(GetProcAddress(module, name)) : nullptr;
	}

	HMODULE module = LoadLibraryExW(L"ftd2xx.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	Status (WINAPI* list)(DWORD*) = load<decltype(list)>("FT_CreateDeviceInfoList");
	InfoDetail detail = load<InfoDetail>("FT_GetDeviceInfoDetail");
	Status (WINAPI* open)(int, HANDLE*) = load<decltype(open)>("FT_Open");
	Status (WINAPI* close)(HANDLE) = load<decltype(close)>("FT_Close");
	Status (WINAPI* comNumber)(HANDLE, LONG*) = load<decltype(comNumber)>("FT_GetComPortNumber");
	Status (WINAPI* baud)(HANDLE, ULONG) = load<decltype(baud)>("FT_SetBaudRate");
	Status (WINAPI* format)(HANDLE, UCHAR, UCHAR, UCHAR) = load<decltype(format)>("FT_SetDataCharacteristics");
	Status (WINAPI* flow)(HANDLE, USHORT, UCHAR, UCHAR) = load<decltype(flow)>("FT_SetFlowControl");
	Status (WINAPI* timeouts)(HANDLE, ULONG, ULONG) = load<decltype(timeouts)>("FT_SetTimeouts");
	Status (WINAPI* purge)(HANDLE, ULONG) = load<decltype(purge)>("FT_Purge");
	Status (WINAPI* getLatency)(HANDLE, UCHAR*) = load<decltype(getLatency)>("FT_GetLatencyTimer");
	Status (WINAPI* setLatency)(HANDLE, UCHAR) = load<decltype(setLatency)>("FT_SetLatencyTimer");
	Transfer read = load<Transfer>("FT_Read");
	Transfer write = load<Transfer>("FT_Write");

	/* Do not call FreeLibrary(ftd2xx.dll) during static process teardown:
	 * unloading FTDI D2XX inside atexit can deadlock ftdibus.sys / loader lock
	 * and leave a zombie process holding the COM port. */
	~FtdiUart() = default;

	HANDLE connect(int requested, uint32_t speed, uint8_t& savedLatency) const
	{
		DWORD count = 0;
		if (!module || !list || !open || !close || !comNumber || !baud || !format || !flow ||
			!timeouts || !purge || !getLatency || !setLatency || !read || !write || list(&count) != 0)
			return nullptr;
		for (DWORD index = 0; index < count; ++index)
		{
			if (detail)
			{
				DWORD flags = 0, type = 0, id = 0, location = 0;
				char serial[16] = {}, description[64] = {};
				HANDLE existing = nullptr;
				if (detail(index, &flags, &type, &id, &location, serial, description, &existing) == 0 && (flags & 1u) != 0)
					continue;
			}
			HANDLE device = nullptr;
			if (open(static_cast<int>(index), &device) != 0)
				continue;
			LONG com = -1;
			if (comNumber(device, &com) == 0 && com == requested)
			{
				const auto timeout = 150u + (255u * 10000u) / speed;
				if (baud(device, speed) == 0 && format(device, 8, 0, 0) == 0 &&
					flow(device, 0, 0, 0) == 0 && timeouts(device, timeout, timeout) == 0 &&
					purge(device, 3) == 0 && getLatency(device, &savedLatency) == 0 &&
					(setLatency(device, 1) == 0 || setLatency(device, 2) == 0))
					return device;
				purge(device, 3);
				close(device);
				break;
			}
			close(device);
		}
		return nullptr;
	}
};

const FtdiUart& ftdiUart()
{
	static const FtdiUart driver;
	return driver;
}
#endif
}

SerialDebugProbe::~SerialDebugProbe()
{
	stopAcqusition();
}

void SerialDebugProbe::setElfFile(const std::string& path, const std::string& gdb)
{
	std::lock_guard lock(mtx);
	elfPath_ = path;
	gdb_ = gdb;
}

std::vector<std::string> SerialDebugProbe::getConnectedDevices()
{
	std::vector<std::string> ports;
#ifdef _WIN32
	std::vector<char> devices(32768);
	while (!QueryDosDeviceA(nullptr, devices.data(), static_cast<DWORD>(devices.size())))
	{
		if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || devices.size() >= 1024 * 1024)
			return ports;
		devices.resize(devices.size() * 2);
	}
	for (const char* name = devices.data(); *name != '\0'; name += std::char_traits<char>::length(name) + 1)
		if (portNumber(name) > 0)
			ports.emplace_back(name);
	std::sort(ports.begin(), ports.end(), [](const std::string& a, const std::string& b)
	{
		return portNumber(a) < portNumber(b);
	});
#endif
	return ports;
}

bool SerialDebugProbe::open(const DebugProbeSettings& settings)
{
	abortRequested_.store(false);
	lastIoError_ = false;
	if (!portNumber(settings.serialPort) || settings.serialBaud == 0)
	{
		lastErrorMsg = "请选择串口并设置波特率。";
		return false;
	}
#ifdef _WIN32
	port_ = ftdiUart().connect(portNumber(settings.serialPort), settings.serialBaud, previousLatency_);
	if (port_)
	{
		ftdi_ = true;
		activeWinHandle_.store(nullptr);
		return true;
	}
	const auto name = "\\\\.\\" + settings.serialPort;
	HANDLE handle = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
	if (handle == INVALID_HANDLE_VALUE)
	{
		lastErrorMsg = GetLastError() == ERROR_ACCESS_DENIED ? "串口已被占用或无法访问。" : "无法打开所选串口。";
		return false;
	}
	port_ = handle;
	activeWinHandle_.store(handle);
	SetupComm(handle, 4096, 4096);
	DCB dcb = {};
	dcb.DCBlength = sizeof(dcb);
	if (!GetCommState(handle, &dcb))
	{
		close();
		lastErrorMsg = "无法读取串口参数。";
		return false;
	}
	dcb.BaudRate = settings.serialBaud;
	dcb.ByteSize = 8;
	dcb.Parity = NOPARITY;
	dcb.StopBits = ONESTOPBIT;
	dcb.fBinary = TRUE;
	dcb.fParity = dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fDsrSensitivity = dcb.fOutX = dcb.fInX = FALSE;
	dcb.fErrorChar = dcb.fNull = dcb.fAbortOnError = FALSE;
	dcb.fDtrControl = DTR_CONTROL_DISABLE;
	dcb.fRtsControl = RTS_CONTROL_DISABLE;
	COMMTIMEOUTS timeouts = {};
	timeouts.ReadIntervalTimeout = 20;
	timeouts.ReadTotalTimeoutMultiplier = 10000 / settings.serialBaud;
	timeouts.ReadTotalTimeoutConstant = 150;
	timeouts.WriteTotalTimeoutMultiplier = timeouts.ReadTotalTimeoutMultiplier;
	timeouts.WriteTotalTimeoutConstant = 150;
	if (!SetCommState(handle, &dcb) || !SetCommTimeouts(handle, &timeouts) ||
		!PurgeComm(handle, PURGE_RXCLEAR | PURGE_TXCLEAR))
	{
		close();
		lastErrorMsg = "无法应用串口参数，请检查调试器和波特率。";
		return false;
	}
	return true;
#else
	lastErrorMsg = "当前系统不支持此串口驱动。";
	return false;
#endif
}

void SerialDebugProbe::close()
{
#ifdef _WIN32
	activeWinHandle_.store(nullptr);
	if (port_)
	{
		if (ftdi_)
		{
			ftdiUart().purge(port_, 3);
			if (!lastIoError_ && previousLatency_ > 0)
				ftdiUart().setLatency(port_, previousLatency_);
			ftdiUart().close(port_);
		}
		else
		{
			CancelIoEx(port_, nullptr);
			PurgeComm(port_, PURGE_RXABORT | PURGE_TXABORT | PURGE_RXCLEAR | PURGE_TXCLEAR);
			CloseHandle(port_);
		}
	}
#endif
	port_ = nullptr;
	ftdi_ = false;
	lastIoError_ = false;
	isRunning.store(false);
}

void SerialDebugProbe::beginRequest(uint8_t command, uint8_t length)
{
	request_.assign({SerialProtocol::kSofFirst, SerialProtocol::kSofSecond, command, length});
}

void SerialDebugProbe::appendAddress(uint32_t address)
{
	const auto start = request_.size();
	request_.resize(start + 4);
	SerialProtocol::storeLE(request_.data() + start, 4, address);
}

bool SerialDebugProbe::exchange(std::span<uint8_t> response)
{
#ifdef _WIN32
	if (!port_ || abortRequested_.load())
	{
		lastErrorMsg = "串口未连接。";
		return false;
	}
	const auto requestSize = request_.size();
	const auto crc = SerialProtocol::crc16(request_.data(), requestSize);
	request_.resize(requestSize + 2);
	SerialProtocol::storeLE(request_.data() + requestSize, 2, crc);
	DWORD written = 0;
	const DWORD sendSize = static_cast<DWORD>(request_.size());
	const bool sent = ftdi_ ? ftdiUart().write(port_, request_.data(), sendSize, &written) == 0 :
		WriteFile(port_, request_.data(), sendSize, &written, nullptr) != FALSE;
	if (!sent || written != sendSize)
	{
		lastIoError_ = true;
		lastErrorMsg = "串口发送失败，请检查连接。";
		return false;
	}
	DWORD received = 0;
	const DWORD replySize = static_cast<DWORD>(response.size());
	const bool read = ftdi_ ? ftdiUart().read(port_, response.data(), replySize, &received) == 0 :
		ReadFile(port_, response.data(), replySize, &received, nullptr) != FALSE;
	if (!read || received != replySize)
	{
		lastIoError_ = true;
		lastErrorMsg = received ? "串口返回的数据不完整。" : "串口未收到目标响应，请检查接线、波特率和板端程序。";
		return false;
	}
	return true;
#else
	(void)response;
	return false;
#endif
}

bool SerialDebugProbe::readVariables(std::span<const Entry> entries)
{
	if (entries.empty() || entries.size() > 255)
		return false;
	beginRequest(SerialProtocol::kCmdReadVariables, static_cast<uint8_t>(entries.size()));
	size_t dataSize = 0;
	for (const auto& [address, width] : entries)
	{
		if (!scalarWidth(width) || !fitsAddressSpace(address, width))
		{
			lastErrorMsg = "串口采样只支持有效地址的 1、2 或 4 字节变量。";
			return false;
		}
		appendAddress(address);
		request_.push_back(width);
		dataSize += width;
	}
	response_.resize(dataSize + 2);
	if (!exchange(response_))
		return false;
	if (SerialProtocol::crc16(response_.data(), dataSize) != SerialProtocol::loadLE(response_.data() + dataSize, 2))
	{
		lastErrorMsg = "串口采样校验失败，请检查接线和波特率。";
		return false;
	}
	return true;
}

std::optional<SerialDebugProbe::DriverInfo> SerialDebugProbe::identify(const DebugProbeSettings& settings)
{
	lastErrorMsg.clear();
	const auto address = GdbParser::findSerialDriverAddress(elfPath_, gdb_);
	if (!address || !fitsAddressSpace(*address, 12))
	{
		lastErrorMsg = "ELF 中未找到串口驱动，请加入板端驱动并选择对应的 ELF。";
		return std::nullopt;
	}
	if (!open(settings))
		return std::nullopt;

	std::array<uint32_t, 3> info = {};
	for (uint32_t i = 0; i < info.size(); ++i)
	{
		const Entry field{*address + i * 4, 4};
		bool ok = readVariables(std::span(&field, 1));
		if (!ok && i == 0 && !abortRequested_.load())
		{
			/* Retry once after purging in case a glitch byte occurred when opening the port. */
#ifdef _WIN32
			if (ftdi_)
				ftdiUart().purge(port_, 3);
			else
				PurgeComm(port_, PURGE_RXCLEAR | PURGE_TXCLEAR);
			Sleep(10);
#endif
			lastIoError_ = false;
			ok = readVariables(std::span(&field, 1));
		}
		if (!ok)
		{
			close();
			return std::nullopt;
		}
		info[i] = SerialProtocol::loadLE(response_.data(), 4);
	}
	if (info[0] != 1 || info[2] == 0)
	{
		lastErrorMsg = "目标返回的串口驱动版本或变量容量无效，请确认固件和 ELF 相符。";
		close();
		return std::nullopt;
	}
	return DriverInfo{info[0], info[1], info[2]};
}

std::optional<SerialDebugProbe::DriverInfo> SerialDebugProbe::detect(const DebugProbeSettings& settings)
{
	std::lock_guard lock(mtx);
	if (isRunning)
		return driverInfo_;
	auto result = identify(settings);
	close();
	return result;
}

bool SerialDebugProbe::startAcqusition(const DebugProbeSettings& settings, std::vector<Entry>& entries, uint32_t)
{
	std::lock_guard lock(mtx);
	close();
	const auto info = identify(settings);
	if (!info)
		return false;
	if (entries.size() > std::min(info->maxVariables, 255u))
	{
		lastErrorMsg = "采样变量数超过板端串口驱动的上限。";
		close();
		return false;
	}
	driverInfo_ = *info;
	isRunning.store(true);
	return true;
}

void SerialDebugProbe::cancelIo()
{
	abortRequested_.store(true);
#ifdef _WIN32
	if (void* winHandle = activeWinHandle_.load())
		CancelIoEx(winHandle, nullptr);
#endif
}

bool SerialDebugProbe::stopAcqusition()
{
	cancelIo();
	std::lock_guard lock(mtx);
	close();
	return true;
}

bool SerialDebugProbe::readMemory(uint32_t address, uint8_t* buffer, uint32_t size)
{
	std::lock_guard lock(mtx);
	if (!buffer || !fitsAddressSpace(address, size))
		return false;
	while (size)
	{
		const auto length = static_cast<uint8_t>(std::min(size, 255u));
		beginRequest(SerialProtocol::kCmdReadBuffer, length);
		appendAddress(address);
		if (!exchange(std::span(buffer, length)))
			return false;
		address += length;
		buffer += length;
		size -= length;
	}
	return true;
}

bool SerialDebugProbe::readMemoryBatch(const std::vector<Entry>& entries, std::unordered_map<uint32_t, double>& output)
{
	std::lock_guard lock(mtx);
	if (!readVariables(entries))
		return false;
	size_t offset = 0;
	for (const auto& [address, size] : entries)
	{
		output[address] = SerialProtocol::loadLE(response_.data() + offset, size);
		offset += size;
	}
	return true;
}

bool SerialDebugProbe::writeMemory(uint32_t address, uint8_t* buffer, uint32_t size)
{
	std::lock_guard lock(mtx);
	if (!buffer || !scalarWidth(size) || !fitsAddressSpace(address, size))
		return false;
	beginRequest(SerialProtocol::kCmdWriteVariable, static_cast<uint8_t>(size));
	appendAddress(address);
	request_.insert(request_.end(), buffer, buffer + size);
	uint8_t acknowledged = 0;
	if (!exchange(std::span(&acknowledged, 1)))
		return false;
	if (acknowledged == SerialProtocol::kRspAck)
		return true;
	lastErrorMsg = "目标拒绝写入，请检查板端变量的访问权限。";
	return false;
}

std::string SerialDebugProbe::getLastErrorMsg() const
{
	std::lock_guard lock(mtx);
	return lastErrorMsg;
}
