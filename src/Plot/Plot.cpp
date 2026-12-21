#include "Plot.hpp"
#include <iomanip>
#include <cmath>
#include <sstream>

#include <unistd.h>

#include <bitset>
#include <limits>
#include <string>
#include <vector>

#include "implot.h"

Plot::Plot(const std::string& name) : name(name)
{
	xAxisSeries.buffer = std::make_unique<ScrollingBuffer<double>>();
}

const char* Plot::typeLabel(Type type)
{
	switch (type)
	{
		case Type::CURVE: return "曲线";
		case Type::BAR: return "柱状图";
		case Type::TABLE: return "表格";
		case Type::XY: return "XY 图";
	}
	return "";
}

void Plot::setName(const std::string& newName)
{
	name = newName;
}

std::string Plot::getName() const
{
	return name;
}

std::string& Plot::getNameVar()
{
	return name;
}

void Plot::setAlias(const std::string& newAlias)
{
	alias = newAlias;
}

std::string Plot::getAlias() const
{
	return alias;
}

bool Plot::addSeries(Variable* var)
{
	if (!var || !acceptsSeries(*var) || seriesMap.contains(var->getName()))
		return false;
	std::string name = var->getName();
	seriesMap[name] = std::make_shared<Series>();
	seriesMap[name]->buffer = std::make_unique<ScrollingBuffer<double>>();
	seriesMap[name]->var = var;
	return true;
}

bool Plot::acceptsSeries(const Variable& var) const
{
	return !arrayDisplay || var.getArrayLength() > 0;
}

void Plot::setArrayDisplay(bool enabled)
{
	enabled = enabled && type == Type::XY;
	if (arrayDisplay == enabled)
		return;
	erase();
	removeAllVariables();
	xAxisSeries.var = nullptr;
	arrayDisplay = enabled;
	xyHasFitData = false;
}

std::shared_ptr<Plot::Series> Plot::getSeries(const std::string& name)
{
	return seriesMap[name];
}

std::map<std::string, std::shared_ptr<Plot::Series>>& Plot::getSeriesMap()
{
	return seriesMap;
}

ScrollingBuffer<double>* Plot::getXAxisSeries()
{
	if (type == Type::XY)
	{
		if (xAxisSeries.var != nullptr)
			return xAxisSeries.buffer.get();
	}
	return &time;
}

bool Plot::removeSeries(const std::string& name)
{
	if (seriesMap.find(name) == seriesMap.end())
		return false;

	seriesMap.erase(name);
	return true;
}

bool Plot::removeAllVariables()
{
	seriesMap.clear();
	return true;
}

void Plot::renameSeries(const std::string& oldName, const std::string newName)
{
	if (!seriesMap.contains(oldName))
		return;

	auto temp = seriesMap.extract(oldName);
	temp.key() = std::string(newName);
	seriesMap.insert(std::move(temp));
}

std::vector<uint32_t> Plot::getVariableAddesses() const
{
	std::vector<uint32_t> addresses;
	for (auto& [name, ser] : seriesMap)
		addresses.push_back(ser->var->getAddress());

	return addresses;
}

std::vector<Variable::Type> Plot::getVariableTypes() const
{
	std::vector<Variable::Type> types;
	for (auto& [name, ser] : seriesMap)
		types.push_back(ser->var->getType());

	return types;
}

bool Plot::addPoint(const std::string& varName, double value)
{
	seriesMap[varName]->var->setValue(value);
	seriesMap[varName]->buffer->addPoint(value);
	return true;
}

void Plot::updateSeries()
{
	for (auto& [name, ser] : seriesMap)
		ser->addPointFromVar();

	if (xAxisSeries.var != nullptr)
		xAxisSeries.addPointFromVar();
}

bool Plot::addTimePoint(double t)
{
	time.addPoint(t);
	return true;
}

void Plot::erase()
{
	followTime = true;
	cursorX = {};
	cursorY = {};
	cursorViewportStart.reset();
	time.erase();
	if (xAxisSeries.buffer)
		xAxisSeries.buffer->erase();

	for (auto& [name, ser] : seriesMap)
		ser->buffer->erase();

	hasTriggerTime = false;
	triggerTime = 0.0;
	pendingTriggerView = false;
	if (yAutoFitOnce)
		pendingYFitOnce = true;
}

void Plot::clearTriggerView()
{
	hasTriggerTime = false;
	triggerTime = 0.0;
	pendingTriggerView = false;
}

bool Plot::isValueHighlighted(double value) const
{
	if (!highlightEnabled)
		return false;
	const double threshold = highlightThreshold;
	const double eps = 1e-9;
	switch (highlightCondition)
	{
		case HighlightCondition::ABOVE:
			return value > threshold;
		case HighlightCondition::BELOW:
			return value < threshold;
		case HighlightCondition::EQUAL:
			return std::fabs(value - threshold) <= eps;
		case HighlightCondition::NOT_EQUAL:
			return std::fabs(value - threshold) > eps;
		case HighlightCondition::ABOVE_OR_EQUAL:
			return value >= threshold;
		case HighlightCondition::BELOW_OR_EQUAL:
			return value <= threshold;
	}
	return false;
}

void Plot::setVisibility(bool state)
{
	visibility = state;
}
bool Plot::getVisibility() const
{
	return visibility;
}
bool& Plot::getVisibilityVar()
{
	return visibility;
}

void Plot::setType(Type newType)
{
	if (newType != type)
		xyHasFitData = false;
	if (newType != Type::XY)
		setArrayDisplay(false);
	type = newType;
}
Plot::Type Plot::getType() const
{
	return type;
}

void Plot::setDomain(Domain newDomain)
{
	domain = newDomain;
}

Plot::Domain Plot::getDomain() const
{
	return domain;
}

void Plot::setTraceVarType(TraceVarType newTraceVarType)
{
	traceVarType = newTraceVarType;
}

Plot::TraceVarType Plot::getTraceVarType() const
{
	return traceVarType;
}

Plot::displayFormat Plot::getSeriesDisplayFormat(const std::string& name) const
{
	return seriesMap.at(name)->format;
}
void Plot::setSeriesDisplayFormat(const std::string& name, displayFormat format)
{
	seriesMap.at(name)->format = format;
}

std::string Plot::getSeriesValueString(const std::string& name, double value)
{
	const auto& series = *seriesMap.at(name);
	auto* var = series.var;
	if (!var->getIsCurrentlySampled())
		return "-";

	const bool floatingPoint = var->getType() == Variable::Type::F32;
	const bool fractional = var->isFractional();
	if ((floatingPoint || fractional) && (type != Type::TABLE || series.format == displayFormat::DEC))
	{
		std::ostringstream ss;
		ss << std::fixed << std::setprecision(floatPrecision) << value;
		return ss.str();
	}

	if (series.format == displayFormat::DEC)
		return std::to_string(static_cast<int64_t>(value));

	const unsigned bits = var->getSize() * 8u;
	const uint32_t mask = std::numeric_limits<uint32_t>::max() >> (32u - bits);
	const uint32_t encoded = (floatingPoint || fractional ? var->getRawValue() : static_cast<uint32_t>(static_cast<int64_t>(value))) & mask;

	if (series.format == displayFormat::HEX)
	{
		std::ostringstream ss;
		ss << "0x" << std::hex;
		if (floatingPoint)
			ss << std::setw(bits / 4) << std::setfill('0');
		ss << encoded;
		return ss.str();
	}

	return "0b" + std::bitset<32>(encoded).to_string().substr(32u - bits);
}

void Plot::setIsHovered(bool isHovered)
{
	this->isHoveredOver = isHovered;
}

bool Plot::isHovered() const
{
	return isHoveredOver;
}

Variable* Plot::getXAxisVariable()
{
	return xAxisSeries.var;
}

void Plot::setXAxisVariable(Variable* var)
{
	xAxisSeries.var = arrayDisplay ? nullptr : var;
}

bool Plot::supportsCursors() const
{
	return type == Type::CURVE || type == Type::XY;
}
