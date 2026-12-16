#ifndef _TRIGGER_HPP
#define _TRIGGER_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace Trigger
{
enum class Type : uint8_t
{
	EDGE = 0,
	WINDOW = 1,
	VALUE = 2,
	PULSE = 3,
	PERIOD = 4,
	FREQUENCY = 5,
	TIMEOUT = 6
};

enum class Edge : uint8_t
{
	RISING = 0,
	FALLING = 1,
	EITHER = 2
};

enum class WindowMode : uint8_t
{
	ENTERS = 0,
	LEAVES = 1
};

enum class ValueMode : uint8_t
{
	BECOMES = 0,
	LEAVES = 1,
	CHANGES = 2
};

enum class Polarity : uint8_t
{
	HIGH = 0,
	LOW = 1
};

enum class PulseMode : uint8_t
{
	LONGER = 0,
	SHORTER = 1
};

enum class Compare : uint8_t
{
	GREATER = 0,
	LESS = 1
};

struct Settings
{
	bool enabled = false;
	std::string source{};
	Type type = Type::EDGE;
	Edge edge = Edge::RISING;
	double level = 0.0;
	double hysteresis = 0.0;
	double upper = 1.0;
	double lower = 0.0;
	WindowMode windowMode = WindowMode::ENTERS;
	ValueMode valueMode = ValueMode::BECOMES;
	double value = 0.0;
	Polarity polarity = Polarity::HIGH;
	PulseMode pulseMode = PulseMode::LONGER;
	double pulseWidthMs = 10.0;
	Compare periodCompare = Compare::GREATER;
	double periodMs = 100.0;
	Compare frequencyCompare = Compare::GREATER;
	double frequencyHz = 10.0;
	double timeoutMs = 1000.0;
	double holdoffMs = 0.0;
	double positionPercent = 50.0;
};

struct Runtime
{
	bool initialized = false;
	bool hasPrev = false;
	double prev = 0.0;
	double prev2 = 0.0;

	bool risingArmed = true;
	bool fallingArmed = true;
	bool inWindow = false;
	bool inValue = false;

	bool pulseActive = false;
	double pulseStart = 0.0;

	bool haveCrossing = false;
	double lastCrossing = 0.0;
	double lastChange = 0.0;
	bool timeoutFired = false;
};

inline void resetRuntime(Runtime& rt)
{
	rt = Runtime{};
}

inline bool evaluate(const Settings& cfg, Runtime& rt, double v, double t)
{
	if (!cfg.enabled)
		return false;

	if (!rt.initialized)
	{
		rt.initialized = true;
		rt.hasPrev = true;
		rt.prev = v;
		rt.risingArmed = v < cfg.level;
		rt.fallingArmed = v > cfg.level;
		rt.inWindow = (v >= cfg.lower && v <= cfg.upper);
		rt.inValue = (std::fabs(v - cfg.value) <= 1e-9);
		rt.pulseActive = (cfg.polarity == Polarity::HIGH) ? (v >= cfg.level) : (v <= cfg.level);
		rt.pulseStart = t;
		rt.lastCrossing = t;
		rt.haveCrossing = false;
		rt.lastChange = t;
		rt.timeoutFired = false;
		rt.prev2 = v;
		return false;
	}

	const double prev = rt.prev;
	const double h = std::max(0.0, cfg.hysteresis);
	bool triggered = false;

	switch (cfg.type)
	{
		case Type::EDGE:
		{
			if (cfg.edge == Edge::RISING || cfg.edge == Edge::EITHER)
			{
				if (v <= cfg.level - h)
					rt.risingArmed = true;
				if (rt.risingArmed && prev < cfg.level && v >= cfg.level)
				{
					rt.risingArmed = false;
					if (cfg.edge == Edge::RISING)
						triggered = true;
				}
				if (cfg.edge == Edge::EITHER && prev < cfg.level && v >= cfg.level)
					triggered = true;
			}
			if (cfg.edge == Edge::FALLING || cfg.edge == Edge::EITHER)
			{
				if (v >= cfg.level + h)
					rt.fallingArmed = true;
				if (rt.fallingArmed && prev > cfg.level && v <= cfg.level)
				{
					rt.fallingArmed = false;
					if (cfg.edge == Edge::FALLING)
						triggered = true;
				}
				if (cfg.edge == Edge::EITHER && prev > cfg.level && v <= cfg.level)
					triggered = true;
			}
			break;
		}
		case Type::WINDOW:
		{
			const bool nowIn = (v >= cfg.lower && v <= cfg.upper);
			if (cfg.windowMode == WindowMode::ENTERS)
				triggered = (!rt.inWindow && nowIn);
			else
				triggered = (rt.inWindow && !nowIn);
			rt.inWindow = nowIn;
			break;
		}
		case Type::VALUE:
		{
			const bool nowEq = (std::fabs(v - cfg.value) <= 1e-9);
			const bool changed = (std::fabs(v - prev) > 1e-9);
			if (cfg.valueMode == ValueMode::BECOMES)
				triggered = (!rt.inValue && nowEq);
			else if (cfg.valueMode == ValueMode::LEAVES)
				triggered = (rt.inValue && !nowEq);
			else
				triggered = changed;
			rt.inValue = nowEq;
			break;
		}
		case Type::PULSE:
		{
			const bool active = (cfg.polarity == Polarity::HIGH) ? (v >= cfg.level) : (v <= cfg.level);
			if (!rt.pulseActive && active)
			{
				rt.pulseActive = true;
				rt.pulseStart = t;
			}
			else if (rt.pulseActive && !active)
			{
				const double widthMs = (t - rt.pulseStart) * 1000.0;
				if (cfg.pulseMode == PulseMode::LONGER)
					triggered = widthMs >= cfg.pulseWidthMs;
				else
					triggered = widthMs <= cfg.pulseWidthMs;
				rt.pulseActive = false;
			}
			break;
		}
		case Type::PERIOD:
		case Type::FREQUENCY:
		{
			const bool rising = (prev < cfg.level && v >= cfg.level);
			if (rising)
			{
				if (rt.haveCrossing)
				{
					const double periodMs = (t - rt.lastCrossing) * 1000.0;
					if (cfg.type == Type::PERIOD)
					{
						if (cfg.periodCompare == Compare::GREATER)
							triggered = periodMs > cfg.periodMs;
						else
							triggered = periodMs < cfg.periodMs;
					}
					else
					{
						const double freq = (periodMs > 0.0) ? 1000.0 / periodMs : 0.0;
						if (cfg.frequencyCompare == Compare::GREATER)
							triggered = freq > cfg.frequencyHz;
						else
							triggered = freq < cfg.frequencyHz;
					}
				}
				rt.haveCrossing = true;
				rt.lastCrossing = t;
			}
			break;
		}
		case Type::TIMEOUT:
		{
			if (std::fabs(v - prev) > 1e-9)
			{
				rt.lastChange = t;
				rt.timeoutFired = false;
			}
			if (!rt.timeoutFired && (t - rt.lastChange) * 1000.0 >= cfg.timeoutMs)
			{
				triggered = true;
				rt.timeoutFired = true;
			}
			break;
		}
	}

	rt.prev2 = rt.prev;
	rt.prev = v;
	rt.hasPrev = true;
	return triggered;
}

} // namespace Trigger

#endif
