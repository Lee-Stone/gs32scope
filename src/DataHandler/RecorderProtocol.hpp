#pragma once

#include <cstddef>
#include <cstdint>

namespace RecorderProtocol
{
constexpr uint32_t kMagic = 0x52454331u; /* 'REC1' */
constexpr uint32_t kSupportedVersion = 1u;
constexpr uint32_t kMaxSupportedVars = 16u;

constexpr uint32_t kStateIdle = 0u;
constexpr uint32_t kStateArmed = 1u;
constexpr uint32_t kStateRun = 2u;
constexpr uint32_t kStateReady = 3u;

constexpr uint32_t kTrigNone = 0u;
constexpr uint32_t kTrigRising = 1u;
constexpr uint32_t kTrigFalling = 2u;

/* Mirrors ____recorderSettings in gs32link/drivers/GS32Scope/GS32ScopeRecorder.c */
struct SettingsLayout
{
	uint32_t magic;
	uint32_t version;
	uint32_t revision;
	uint32_t timebaseNs;
	uint32_t maxBufferSize;
	uint32_t maxVariables;
	uint32_t floatSupport;
};

struct TriggerLayout
{
	uint32_t sourceAddress;
	uint32_t varType;
	uint32_t edge;
	uint32_t levelBits;
	uint32_t preTriggerSamples;
};

/* Mirrors fixed-offset prefix of ____recorder before sampleList[maxVariables] and buffer[maxBufferSize] */
struct HeaderLayout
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
	TriggerLayout trigger;
};

struct VarLayout
{
	uint32_t address;
	uint32_t size;
};

static_assert(sizeof(SettingsLayout) == 28u, "Unexpected SettingsLayout size");
static_assert(sizeof(HeaderLayout) == 60u, "Unexpected HeaderLayout size");
static_assert(sizeof(VarLayout) == 8u, "Unexpected VarLayout size");

inline uint32_t sampleListOffset()
{
	return static_cast<uint32_t>(sizeof(HeaderLayout));
}

inline uint32_t bufferOffset(uint32_t maxVariables)
{
	return sampleListOffset() + maxVariables * static_cast<uint32_t>(sizeof(VarLayout));
}
} // namespace RecorderProtocol
