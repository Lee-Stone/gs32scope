#include "GS32Scope.h"

#if (GS32SCOPE_MAX_VARIABLES < 3) || (GS32SCOPE_MAX_VARIABLES > 255)
#error "GS32SCOPE_MAX_VARIABLES must be between 3 and 255"
#endif

/* Serial protocol 1.2 frame constants */
enum
{
	SOF_0 = 0xAAu,
	SOF_1 = 0x55u,
	CMD_READ_VARS = 1u,
	CMD_WRITE_VAR = 2u,
	CMD_READ_BUF = 3u,
	RSP_ACK = 0u,
	RSP_REJECTED = 1u
};

/* Host discovers driver version and capacity via ____serialDriverSettings */
typedef struct
{
	uint32_t version;
	uint32_t revision;
	uint32_t maxVariables;
} GS32Scope_DriverInfo;

volatile const GS32Scope_DriverInfo ____serialDriverSettings = {1u, 2u, GS32SCOPE_MAX_VARIABLES};

static const GS32Scope_Region *s_regions;
static size_t s_regionCount;
static uint8_t s_rxBuf[6u + GS32SCOPE_MAX_VARIABLES * 5u];
static uint8_t s_txBuf[(GS32SCOPE_MAX_VARIABLES * 4u + 2u > 255u) ? (GS32SCOPE_MAX_VARIABLES * 4u + 2u) : 255u];
static size_t s_rxLen;
static size_t s_rxExpected;

/* Weak hook overridden by GS32ScopeRecorder.c on ELF GCC targets to allow recorder access */
#if defined(__GNUC__) && defined(__ELF__)
__attribute__((weak)) bool GS32Scope_recorderPermit(uintptr_t addr, size_t size, bool write)
{
	(void)addr;
	(void)size;
	(void)write;
	return false;
}
#endif

static uint16_t crc16(const uint8_t *data, size_t size)
{
	static const uint16_t lut[16] = {
		0x0000u, 0xC0C1u, 0xC181u, 0x0140u, 0xC301u, 0x03C0u, 0x0280u, 0xC241u,
		0xC601u, 0x06C0u, 0x0780u, 0xC741u, 0x0500u, 0xC5C1u, 0xC481u, 0x0440u,
	};
	uint16_t crc = 0xFFFFu;
	for (size_t i = 0u; i < size; ++i)
	{
		const uint16_t b = data[i];
		const uint16_t lo = (uint16_t)((crc >> 4u) ^ lut[(crc ^ b) & 0x0Fu]);
		crc = (uint16_t)((lo >> 4u) ^ lut[(lo ^ (b >> 4u)) & 0x0Fu]);
	}
	return crc;
}

static uint32_t loadLE(const uint8_t *p, size_t n)
{
	uint32_t v = 0u;
	for (size_t i = 0u; i < n; ++i)
		v |= (uint32_t)p[i] << (8u * i);
	return v;
}

static void storeLE(uint8_t *p, size_t n, uint32_t v)
{
	for (size_t i = 0u; i < n; ++i)
	{
		p[i] = (uint8_t)v;
		v >>= 8u;
	}
}

static bool inRange(uintptr_t addr, size_t size, uintptr_t base, size_t len)
{
	return size != 0u && addr >= base && size <= len && (addr - base) <= (len - size);
}

static bool isPermitted(uintptr_t addr, size_t size, bool write)
{
	if (!write && inRange(addr, size, (uintptr_t)&____serialDriverSettings, sizeof(____serialDriverSettings)))
		return true;
#if defined(__GNUC__) && defined(__ELF__)
	if (GS32Scope_recorderPermit(addr, size, write))
		return true;
#endif
	for (size_t i = 0u; i < s_regionCount; ++i)
	{
		if ((!write || s_regions[i].writable) && inRange(addr, size, (uintptr_t)s_regions[i].address, s_regions[i].size))
			return true;
	}
	return false;
}

static void readVar(uint8_t *dst, uintptr_t addr, size_t size)
{
#if defined(__GNUC__)
	typedef uint32_t U32Alias __attribute__((__may_alias__));
	typedef uint16_t U16Alias __attribute__((__may_alias__));
	if (size == 4u && (addr & 3u) == 0u)
	{
		storeLE(dst, 4u, *(const volatile U32Alias *)addr);
		return;
	}
	if (size == 2u && (addr & 1u) == 0u)
	{
		storeLE(dst, 2u, *(const volatile U16Alias *)addr);
		return;
	}
#endif
	const volatile uint8_t *src = (const volatile uint8_t *)addr;
	for (size_t i = 0u; i < size; ++i)
		dst[i] = src[i];
}

static void writeVar(uintptr_t addr, const uint8_t *src, size_t size)
{
#if defined(__GNUC__)
	typedef uint32_t U32Alias __attribute__((__may_alias__));
	typedef uint16_t U16Alias __attribute__((__may_alias__));
	if (size == 4u && (addr & 3u) == 0u)
	{
		*(volatile U32Alias *)addr = loadLE(src, 4u);
		return;
	}
	if (size == 2u && (addr & 1u) == 0u)
	{
		*(volatile U16Alias *)addr = (uint16_t)loadLE(src, 2u);
		return;
	}
#endif
	volatile uint8_t *dst = (volatile uint8_t *)addr;
	for (size_t i = 0u; i < size; ++i)
		dst[i] = src[i];
}

static void handlePacket(void)
{
	const uint8_t cmd = s_rxBuf[2];
	const size_t count = s_rxBuf[3];

	if (cmd == CMD_READ_VARS)
	{
		size_t out = 0u;
		for (size_t i = 0u; i < count; ++i)
		{
			const uint8_t *item = &s_rxBuf[4u + 5u * i];
			const uintptr_t addr = loadLE(item, 4u);
			const size_t size = item[4];
			if ((size != 1u && size != 2u && size != 4u) || !isPermitted(addr, size, false))
				return;
			readVar(s_txBuf + out, addr, size);
			out += size;
		}
		storeLE(s_txBuf + out, 2u, crc16(s_txBuf, out));
		GS32Scope_send(s_txBuf, out + 2u);
		return;
	}

	const uintptr_t addr = loadLE(s_rxBuf + 4u, 4u);
	if (cmd == CMD_READ_BUF)
	{
		if (isPermitted(addr, count, false))
		{
			const volatile uint8_t *src = (const volatile uint8_t *)addr;
			for (size_t i = 0u; i < count; ++i)
				s_txBuf[i] = src[i];
			GS32Scope_send(s_txBuf, count);
		}
		return;
	}

	s_txBuf[0] = RSP_REJECTED;
	if (isPermitted(addr, count, true))
	{
		writeVar(addr, s_rxBuf + 8u, count);
		s_txBuf[0] = RSP_ACK;
	}
	GS32Scope_send(s_txBuf, 1u);
}

void GS32Scope_resetReceiver(void)
{
	s_rxLen = 0u;
	s_rxExpected = 0u;
}

void GS32Scope_init(const GS32Scope_Region *regions, size_t count)
{
	s_regions = regions;
	s_regionCount = regions ? count : 0u;
	GS32Scope_resetReceiver();
}

void GS32Scope_receiveByte(uint8_t byte)
{
	if (s_rxLen == 0u && byte != SOF_0)
		return;
	if (s_rxLen == 1u && byte != SOF_1)
	{
		s_rxLen = (byte == SOF_0) ? 1u : 0u;
		return;
	}

	s_rxBuf[s_rxLen++] = byte;
	if (s_rxLen == 4u)
	{
		const uint8_t cmd = s_rxBuf[2];
		const size_t count = s_rxBuf[3];
		if (cmd == CMD_READ_VARS && count > 0u && count <= GS32SCOPE_MAX_VARIABLES)
			s_rxExpected = 6u + 5u * count;
		else if (cmd == CMD_READ_BUF && count > 0u)
			s_rxExpected = 10u;
		else if (cmd == CMD_WRITE_VAR && (count == 1u || count == 2u || count == 4u))
			s_rxExpected = 10u + count;
		else
			GS32Scope_resetReceiver();
	}

	if (s_rxExpected != 0u && s_rxLen == s_rxExpected)
	{
		const size_t payload = s_rxExpected - 2u;
		if (crc16(s_rxBuf, payload) == loadLE(s_rxBuf + payload, 2u))
			handlePacket();
		GS32Scope_resetReceiver();
	}
}
