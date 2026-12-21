#include "GS32Scope.h"
#include "GS32ScopeProtocol.h"

_Static_assert(GS32SCOPE_MAX_VARIABLES >= 3 && GS32SCOPE_MAX_VARIABLES <= 255,
			   "SERIAL supports 3 through 255 variables");

typedef struct
{
	uint32_t version;
	uint32_t revision;
	uint32_t maxVariables;
} GS32Scope_DriverInfo;

/* The ELF symbol and its layout are part of the detection interface. */
volatile const GS32Scope_DriverInfo ____serialDriverSettings = {1u, 2u, GS32SCOPE_MAX_VARIABLES};

static const GS32Scope_Region *allowedRegions;
static size_t allowedRegionCount;
static uint8_t request[6u + GS32SCOPE_MAX_VARIABLES * 5u];
static uint8_t reply[(GS32SCOPE_MAX_VARIABLES * 4u + 2u > 255u) ?
					 (GS32SCOPE_MAX_VARIABLES * 4u + 2u) : 255u];
static size_t received;
static size_t expected;

void GS32Scope_resetReceiver(void)
{
	received = 0;
	expected = 0;
}

void GS32Scope_init(const GS32Scope_Region *regions, size_t count)
{
	allowedRegions = regions;
	allowedRegionCount = regions ? count : 0;
	GS32Scope_resetReceiver();
}

static bool contains(uintptr_t address, size_t size, uintptr_t base, size_t length)
{
	return size != 0 && address >= base && size <= length && address - base <= length - size;
}

static bool permitted(uintptr_t address, size_t size, bool write)
{
	if (!write && contains(address, size, (uintptr_t)&____serialDriverSettings, sizeof(____serialDriverSettings)))
		return true;
	for (size_t i = 0; i < allowedRegionCount; ++i)
	{
		const GS32Scope_Region *region = &allowedRegions[i];
		if ((!write || region->writable) && contains(address, size, (uintptr_t)region->address, region->size))
			return true;
	}
	return false;
}

static void readBytes(uint8_t *dest, uintptr_t address, size_t count)
{
	const volatile uint8_t *source = (const volatile uint8_t *)address;
	for (size_t i = 0; i < count; ++i)
		dest[i] = source[i];
}

static void readVariable(uint8_t *dest, uintptr_t address, size_t size)
{
#if defined(__GNUC__)
	typedef uint32_t Word __attribute__((__may_alias__));
	typedef uint16_t HalfWord __attribute__((__may_alias__));
	/* Avoid splitting a naturally aligned sample into separate bus reads. */
	if (size == 4 && address % 4 == 0)
	{
		GS32Scope_storeLE(dest, 4, *(const volatile Word *)address);
		return;
	}
	if (size == 2 && address % 2 == 0)
	{
		GS32Scope_storeLE(dest, 2, *(const volatile HalfWord *)address);
		return;
	}
#endif
	readBytes(dest, address, size);
}

static void writeVariable(uintptr_t address, const uint8_t *source, size_t size)
{
#if defined(__GNUC__)
	typedef uint32_t Word __attribute__((__may_alias__));
	typedef uint16_t HalfWord __attribute__((__may_alias__));
	if (size == 4 && address % 4 == 0)
	{
		*(volatile Word *)address = GS32Scope_loadLE(source, 4);
		return;
	}
	if (size == 2 && address % 2 == 0)
	{
		*(volatile HalfWord *)address = (uint16_t)GS32Scope_loadLE(source, 2);
		return;
	}
#endif
	volatile uint8_t *destination = (volatile uint8_t *)address;
	for (size_t i = 0; i < size; ++i)
		destination[i] = source[i];
}

static void respond(void)
{
	const uint8_t command = request[2];
	const size_t count = request[3];
	if (command == GS32SCOPE_READ_VARIABLES)
	{
		size_t out = 0;
		for (size_t i = 0; i < count; ++i)
		{
			const uint8_t *entry = &request[4u + 5u * i];
			const uintptr_t address = GS32Scope_loadLE(entry, 4);
			const size_t size = entry[4];
			if ((size != 1 && size != 2 && size != 4) || !permitted(address, size, false))
				return;
			readVariable(reply + out, address, size);
			out += size;
		}
		GS32Scope_storeLE(reply + out, 2, GS32Scope_crc(reply, out));
		GS32Scope_send(reply, out + 2);
		return;
	}

	const uintptr_t address = GS32Scope_loadLE(request + 4, 4);
	if (command == GS32SCOPE_READ_BUFFER)
	{
		if (permitted(address, count, false))
		{
			readBytes(reply, address, count);
			GS32Scope_send(reply, count);
		}
		return;
	}

	reply[0] = GS32SCOPE_REJECTED;
	if (permitted(address, count, true))
	{
		writeVariable(address, request + 8, count);
		reply[0] = GS32SCOPE_ACK;
	}
	GS32Scope_send(reply, 1);
}

void GS32Scope_receiveByte(uint8_t byte)
{
	if (received == 0 && byte != GS32SCOPE_SOF_FIRST)
		return;
	if (received == 1 && byte != GS32SCOPE_SOF_SECOND)
	{
		received = byte == GS32SCOPE_SOF_FIRST ? 1 : 0;
		return;
	}

	request[received++] = byte;
	if (received == 4)
	{
		const uint8_t command = request[2];
		const size_t count = request[3];
		if (command == GS32SCOPE_READ_VARIABLES && count > 0 && count <= GS32SCOPE_MAX_VARIABLES)
			expected = 6u + 5u * count;
		else if (command == GS32SCOPE_READ_BUFFER && count > 0)
			expected = 10;
		else if (command == GS32SCOPE_WRITE_VARIABLE && (count == 1 || count == 2 || count == 4))
			expected = 10u + count;
		else
			GS32Scope_resetReceiver();
	}

	if (expected && received == expected)
	{
		const size_t dataSize = expected - 2;
		if (GS32Scope_crc(request, dataSize) == GS32Scope_loadLE(request + dataSize, 2))
			respond();
		GS32Scope_resetReceiver();
	}
}
