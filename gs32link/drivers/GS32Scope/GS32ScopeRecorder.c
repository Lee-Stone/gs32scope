#include "GS32ScopeRecorder.h"

#include <stdbool.h>
#include <stddef.h>

#if (GS32SCOPE_REC_TIMEBASE_NS == 0)
#error "GS32SCOPE_REC_TIMEBASE_NS must be greater than 0"
#endif

#if (GS32SCOPE_REC_BUFFER_SIZE < 16)
#error "GS32SCOPE_REC_BUFFER_SIZE must be at least 16"
#endif

#if (GS32SCOPE_REC_MAX_VARS < 1) || (GS32SCOPE_REC_MAX_VARS > 16)
#error "GS32SCOPE_REC_MAX_VARS must be between 1 and 16"
#endif

enum
{
	REC_MAGIC = 0x52454331u, /* 'REC1' */
	REC_VERSION = 1u,
	REC_REVISION = 0u,

	REC_IDLE = 0u,
	REC_ARMED = 1u,
	REC_RUN = 2u,
	REC_READY = 3u,

	TRIG_NONE = 0u,
	TRIG_RISING = 1u,
	TRIG_FALLING = 2u
};

/* Static read-only metadata discovered by the host without runtime initialization */
typedef struct
{
	uint32_t magic;
	uint32_t version;
	uint32_t revision;
	uint32_t timebaseNs;
	uint32_t maxBufferSize;
	uint32_t maxVariables;
	uint32_t floatSupport;
} GS32Scope_RecSettings;

typedef struct
{
	uint32_t address;
	uint32_t size;
} GS32Scope_RecVar;

typedef struct
{
	uint32_t sourceAddress;
	uint32_t varType;           /* 1:u8 2:i8 3:u16 4:i16 5:u32 6:i32 7:f32 */
	uint32_t edge;              /* 0:none 1:rising 2:falling */
	uint32_t levelBits;         /* Integer threshold or IEEE-754 float bits */
	uint32_t preTriggerSamples; /* Number of samples retained before trigger */
} GS32Scope_RecTrigger;

typedef struct
{
	uint32_t state;
	uint32_t variableCount;
	uint32_t packSize;
	uint32_t maxSamples;
	uint32_t sampleCount;
	uint32_t writeIndex;
	uint32_t startIndex;
	uint32_t trigSampleIndex;
	uint32_t samplesToSkip;
	uint32_t frameSeq;
	GS32Scope_RecTrigger trigger;
	GS32Scope_RecVar sampleList[GS32SCOPE_REC_MAX_VARS];
	uint8_t buffer[GS32SCOPE_REC_BUFFER_SIZE];
} GS32Scope_Recorder;

/* Compile-time ABI layout checks compatible with C89/C99/C11 */
typedef char GS32Scope_CheckSampleListOffset[(offsetof(GS32Scope_Recorder, sampleList) == 60u) ? 1 : -1];
typedef char GS32Scope_CheckBufferOffset[(offsetof(GS32Scope_Recorder, buffer) == 60u + GS32SCOPE_REC_MAX_VARS * 8u) ? 1 : -1];

/* ELF symbols discovered automatically by GS32Scope */
#if defined(__GNUC__)
#define GS32SCOPE_USED __attribute__((used))
#else
#define GS32SCOPE_USED
#endif

GS32SCOPE_USED volatile const GS32Scope_RecSettings ____recorderSettings = {
	REC_MAGIC,
	REC_VERSION,
	REC_REVISION,
	GS32SCOPE_REC_TIMEBASE_NS,
	GS32SCOPE_REC_BUFFER_SIZE,
	GS32SCOPE_REC_MAX_VARS,
	GS32SCOPE_REC_FLOAT_SUPPORT ? 1u : 0u,
};

GS32SCOPE_USED volatile GS32Scope_Recorder ____recorder;

static uint32_t s_skipCnt;
static uint32_t s_postLeft;
static uint32_t s_prevTrigRaw;
static uint8_t s_triggered;
static uint8_t s_hasPrevTrig;

static uint32_t readRaw(uintptr_t addr, uint32_t size)
{
	if (addr == 0u)
		return 0u;
#if defined(__GNUC__)
	typedef uint32_t U32Alias __attribute__((__may_alias__));
	typedef uint16_t U16Alias __attribute__((__may_alias__));
	if (size == 4u && (addr & 3u) == 0u)
		return *(const volatile U32Alias *)addr;
	if (size == 2u && (addr & 1u) == 0u)
		return *(const volatile U16Alias *)addr;
#endif
	const volatile uint8_t *p = (const volatile uint8_t *)addr;
	uint32_t v = 0u;
	for (uint32_t i = 0u; i < size; ++i)
		v |= (uint32_t)p[i] << (8u * i);
	return v;
}

static uint32_t copyVar(uint8_t *dst, uintptr_t addr, uint32_t size)
{
	uint32_t v = readRaw(addr, size);
	for (uint32_t i = 0u; i < size; ++i)
	{
		dst[i] = (uint8_t)v;
		v >>= 8u;
	}
	return size;
}

static bool matchTriggerEdge(uint32_t prevRaw, uint32_t curRaw, uint32_t varType, uint32_t edge, uint32_t levelBits)
{
#if GS32SCOPE_REC_FLOAT_SUPPORT
	if (varType == 7u)
	{
		union { uint32_t u; float f; } p = {prevRaw}, c = {curRaw}, l = {levelBits};
		return (edge == TRIG_RISING) ? (p.f < l.f && c.f >= l.f) : (p.f > l.f && c.f <= l.f);
	}
#endif
	if (varType == 2u || varType == 4u || varType == 6u)
	{
		int32_t p = (varType == 2u) ? (int32_t)(int8_t)prevRaw
				  : (varType == 4u) ? (int32_t)(int16_t)prevRaw
									: (int32_t)prevRaw;
		int32_t c = (varType == 2u) ? (int32_t)(int8_t)curRaw
				  : (varType == 4u) ? (int32_t)(int16_t)curRaw
									: (int32_t)curRaw;
		int32_t l = (int32_t)levelBits;
		return (edge == TRIG_RISING) ? (p < l && c >= l) : (p > l && c <= l);
	}
	return (edge == TRIG_RISING) ? (prevRaw < levelBits && curRaw >= levelBits)
								 : (prevRaw > levelBits && curRaw <= levelBits);
}

static void finishFrame(uint32_t maxSamples)
{
	____recorder.startIndex = (____recorder.sampleCount < maxSamples) ? 0u : ____recorder.writeIndex;
	____recorder.frameSeq = ____recorder.frameSeq + 1u;
	____recorder.state = REC_READY;
}

void GS32Scope_recorderStep(void)
{
	const uint32_t state = ____recorder.state;
	if (state == REC_IDLE || state == REC_READY)
		return; /* Drop dead-time samples while idle or locked for host upload */

	const uint32_t varCount = ____recorder.variableCount;
	const uint32_t packSize = ____recorder.packSize;
	const uint32_t maxSamples = ____recorder.maxSamples;
	if (____recorderSettings.magic != REC_MAGIC ||
		varCount == 0u || varCount > GS32SCOPE_REC_MAX_VARS || packSize == 0u ||
		maxSamples < 2u || maxSamples > GS32SCOPE_REC_BUFFER_SIZE / packSize)
	{
		____recorder.state = REC_IDLE;
		return;
	}

	if (state == REC_ARMED)
	{
		____recorder.sampleCount = 0u;
		____recorder.writeIndex = 0u;
		____recorder.startIndex = 0u;
		____recorder.trigSampleIndex = 0u;
		s_skipCnt = 0u;
		s_hasPrevTrig = 0u;
		s_triggered = (____recorder.trigger.edge == TRIG_NONE || ____recorder.trigger.sourceAddress == 0u) ? 1u : 0u;
		s_postLeft = maxSamples;
		____recorder.state = REC_RUN;
	}

	if (____recorder.samplesToSkip > 0u)
	{
		if (s_skipCnt > 0u)
		{
			--s_skipCnt;
			return;
		}
		s_skipCnt = ____recorder.samplesToSkip;
	}

	uint8_t *dst = (uint8_t *)&____recorder.buffer[____recorder.writeIndex * packSize];
	for (uint32_t i = 0u; i < varCount; ++i)
		dst += copyVar(dst, (uintptr_t)____recorder.sampleList[i].address, ____recorder.sampleList[i].size);

	uint32_t nextWrite = ____recorder.writeIndex + 1u;
	if (nextWrite >= maxSamples)
		nextWrite = 0u;
	____recorder.writeIndex = nextWrite;
	if (____recorder.sampleCount < maxSamples)
		____recorder.sampleCount = ____recorder.sampleCount + 1u;

	if (!s_triggered)
	{
		const uint32_t type = ____recorder.trigger.varType;
		const uint32_t width = (type <= 2u) ? 1u : (type <= 4u) ? 2u : 4u;
		const uint32_t curRaw = readRaw((uintptr_t)____recorder.trigger.sourceAddress, width);
		uint32_t pre = ____recorder.trigger.preTriggerSamples;
		if (pre >= maxSamples)
			pre = maxSamples - 1u;

		if (s_hasPrevTrig && ____recorder.sampleCount > pre &&
			matchTriggerEdge(s_prevTrigRaw, curRaw, type, ____recorder.trigger.edge, ____recorder.trigger.levelBits))
		{
			s_triggered = 1u;
			____recorder.trigSampleIndex = pre;
			s_postLeft = maxSamples - pre - 1u;
			if (s_postLeft == 0u)
				finishFrame(maxSamples);
		}
		s_prevTrigRaw = curRaw;
		s_hasPrevTrig = 1u;
		return;
	}

	if (--s_postLeft == 0u)
		finishFrame(maxSamples);
}

/* Override weak hook in GS32Scope.c to permit serial access to recorder memory */
bool GS32Scope_recorderPermit(uintptr_t addr, size_t size, bool write)
{
	uintptr_t base = (uintptr_t)&____recorderSettings;
	size_t len = sizeof(____recorderSettings);
	if (!write && size != 0u && addr >= base && size <= len && (addr - base) <= (len - size))
		return true;
	base = (uintptr_t)&____recorder;
	len = sizeof(____recorder);
	return size != 0u && addr >= base && size <= len && (addr - base) <= (len - size);
}
