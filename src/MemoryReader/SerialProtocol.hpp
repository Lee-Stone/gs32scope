#pragma once

#include <cstddef>
#include <cstdint>

namespace SerialProtocol
{
constexpr uint8_t kSofFirst = 0xAAu;
constexpr uint8_t kSofSecond = 0x55u;
constexpr uint8_t kCmdReadVariables = 1u;
constexpr uint8_t kCmdWriteVariable = 2u;
constexpr uint8_t kCmdReadBuffer = 3u;
constexpr uint8_t kRspAck = 0u;
constexpr uint8_t kRspRejected = 1u;

inline uint16_t crc16(const uint8_t* data, size_t size)
{
	/* Protocol 1.2 lookup table: eight polynomial steps per nibble, shifting CRC by 4 bits. */
	static constexpr uint16_t kLut[16] = {
		0x0000u, 0xC0C1u, 0xC181u, 0x0140u, 0xC301u, 0x03C0u, 0x0280u, 0xC241u,
		0xC601u, 0x06C0u, 0x0780u, 0xC741u, 0x0500u, 0xC5C1u, 0xC481u, 0x0440u,
	};
	uint16_t crc = 0xFFFFu;
	for (size_t i = 0; i < size; ++i)
	{
		const uint16_t b = data[i];
		const uint16_t lo = static_cast<uint16_t>((crc >> 4u) ^ kLut[(crc ^ b) & 0x0Fu]);
		crc = static_cast<uint16_t>((lo >> 4u) ^ kLut[(lo ^ (b >> 4u)) & 0x0Fu]);
	}
	return crc;
}

inline uint32_t loadLE(const uint8_t* data, size_t size)
{
	uint32_t value = 0u;
	for (size_t i = 0; i < size; ++i)
		value |= static_cast<uint32_t>(data[i]) << (8u * i);
	return value;
}

inline void storeLE(uint8_t* data, size_t size, uint32_t value)
{
	for (size_t i = 0; i < size; ++i)
	{
		data[i] = static_cast<uint8_t>(value);
		value >>= 8u;
	}
}
} // namespace SerialProtocol
