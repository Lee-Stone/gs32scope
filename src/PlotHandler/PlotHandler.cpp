#include "PlotHandler.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>

std::string PlotHandler::nextPlotName(Plot::Type type) const
{
	const std::string prefix = Plot::typeLabel(type);
	for (uint32_t index = 1;; ++index)
	{
		auto name = prefix + std::to_string(index);
		if (!checkIfPlotExists(name))
			return name;
	}
}

std::shared_ptr<Plot> PlotHandler::addPlot(const std::string& name)
{
	plotsMap[name] = std::make_shared<Plot>(name);
	return plotsMap[name];
}

bool PlotHandler::removePlot(const std::string& name)
{
	plotsMap.erase(name);
	return true;
}

bool PlotHandler::renamePlot(const std::string& oldName, const std::string& newName)
{
	auto plt = plotsMap.extract(oldName);
	plt.key() = newName;
	plotsMap.insert(std::move(plt));
	plotsMap[newName]->setName(newName);
	return true;
}

bool PlotHandler::removeAllPlots()
{
	plotsMap.clear();
	return true;
}

std::shared_ptr<Plot> PlotHandler::getPlot(std::string name)
{
	return plotsMap.at(name);
}

bool PlotHandler::eraseAllPlotData()
{
	if (plotsMap.empty())
		return false;

	for (auto& plot : plotsMap)
		if (plot.second != nullptr)
			plot.second->erase();

	return true;
}

uint32_t PlotHandler::getVisiblePlotsCount() const
{
	return std::count_if(plotsMap.begin(), plotsMap.end(), [](const auto& pair)
						 { return pair.second->getVisibility(); });
}

uint32_t PlotHandler::getPlotsCount() const
{
	return plotsMap.size();
}

bool PlotHandler::checkIfPlotExists(const std::string& name) const
{
	return plotsMap.find(name) != plotsMap.end();
}

void PlotHandler::setMaxPoints(uint32_t maxPoints)
{
	if (maxPoints == 0)
		return;

	maxPoints = std::clamp<uint32_t>(maxPoints, 100, 1000000);
	for (auto& [name, plt] : plotsMap)
	{
		if (plt->getArrayDisplay())
			continue;
		for (auto& [serName, ser] : plt->getSeriesMap())
			if (ser->buffer)
				ser->buffer->setMaxSize(maxPoints);
		if (plt->getXAxisSeries())
			plt->getXAxisSeries()->setMaxSize(maxPoints);
	}
}

uint32_t PlotHandler::getBufferCount() const
{
	uint32_t buffers = 0;
	for (const auto& [name, plt] : plotsMap)
	{
		if (plt->getArrayDisplay())
			continue;
		/* time buffer, optional XY x-axis buffer and one buffer per series */
		buffers += 2;
		buffers += static_cast<uint32_t>(plt->getSeriesMap().size());
	}
	return std::max<uint32_t>(buffers, 1);
}

uint64_t PlotHandler::getUsedSampleBytes() const
{
	uint64_t bytes = 0;
	for (const auto& [name, plt] : plotsMap)
	{
		if (plt->getXAxisSeries())
			bytes += uint64_t(plt->getXAxisSeries()->getSize()) * sizeof(double);
		for (const auto& [serName, ser] : plt->getSeriesMap())
		{
			if (ser->buffer)
				bytes += uint64_t(ser->buffer->getSize()) * sizeof(double);
			if (const auto array = ser->arrayValues.load())
				bytes += array->size() * sizeof(double);
		}
	}
	return bytes;
}

uint64_t PlotHandler::getCapacityBytes() const
{
	uint64_t bytes = 0;
	for (const auto& [name, plt] : plotsMap)
	{
		if (plt->getXAxisSeries())
			bytes += uint64_t(plt->getXAxisSeries()->getMaxSize()) * sizeof(double);
		for (const auto& [serName, ser] : plt->getSeriesMap())
		{
			if (ser->buffer)
				bytes += uint64_t(ser->buffer->getMaxSize()) * sizeof(double);
			if (const auto array = ser->arrayValues.load())
				bytes += array->capacity() * sizeof(double);
		}
	}
	return bytes;
}

PlotHandler::iterator::iterator(std::map<std::string, std::shared_ptr<Plot>>::iterator iter)
	: m_iter(iter)
{
}

PlotHandler::iterator& PlotHandler::iterator::operator++()
{
	++m_iter;
	return *this;
}

PlotHandler::iterator PlotHandler::iterator::operator++(int)
{
	iterator tmp = *this;
	++(*this);
	return tmp;
}

bool PlotHandler::iterator::operator==(const iterator& other) const
{
	return m_iter == other.m_iter;
}

bool PlotHandler::iterator::operator!=(const iterator& other) const
{
	return !(*this == other);
}

std::shared_ptr<Plot> PlotHandler::iterator::operator*()
{
	return m_iter->second;
}

PlotHandler::iterator PlotHandler::begin()
{
	return iterator(plotsMap.begin());
}

PlotHandler::iterator PlotHandler::end()
{
	return iterator(plotsMap.end());
}
