#ifndef GS32SCOPE_PROTOCOL_H
#define GS32SCOPE_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

enum
{
	GS32SCOPE_SOF_FIRST = 0xaa,
	GS32SCOPE_SOF_SECOND = 0x55,
	GS32SCOPE_READ_VARIABLES = 1,
	GS32SCOPE_WRITE_VARIABLE = 2,
	GS32SCOPE_READ_BUFFER = 3,
	GS32SCOPE_ACK = 0,
	GS32SCOPE_REJECTED = 1
};

static inline uint16_t GS32Scope_crc(const uint8_t *data, size_t size)
{
	/* Protocol 1.2 uses eight polynomial steps to build each lookup entry,
	   but shifts the running checksum by four bits for each nibble. */
	static const uint16_t nibbleEffect[16] = {
		0x0000, 0xc0c1, 0xc181, 0x0140,
		0xc301, 0x03c0, 0x0280, 0xc241,
		0xc601, 0x06c0, 0x0780, 0xc741,
		0x0500, 0xc5c1, 0xc481, 0x0440,
	};
	uint16_t crc = UINT16_C(0xffff);
	for (size_t i = 0; i < size; ++i)
	{
		const uint16_t input = data[i];
		const uint16_t low = (uint16_t)((crc >> 4) ^ nibbleEffect[(crc ^ input) & 0xfu]);
		crc = (uint16_t)((low >> 4) ^ nibbleEffect[(low ^ (input >> 4)) & 0xfu]);
	}
	return crc;
}

static inline uint32_t GS32Scope_loadLE(const uint8_t *data, size_t size)
{
	uint32_t value = 0;
	for (size_t i = 0; i < size; ++i)
		value |= (uint32_t)data[i] << (8u * i);
	return value;
}

static inline void GS32Scope_storeLE(uint8_t *data, size_t size, uint32_t value)
{
	for (size_t i = 0; i < size; ++i)
	{
		data[i] = (uint8_t)value;
		value >>= 8;
	}
}

#endif
