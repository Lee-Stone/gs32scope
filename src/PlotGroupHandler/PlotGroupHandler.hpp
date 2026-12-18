#pragma once

#include <algorithm>
#include <map>
#include <string>

#include "Plot.hpp"
#include "Trigger.hpp"

class PlotGroup
{
   public:
	struct PlotEntry
	{
		bool visibility = true;
		std::shared_ptr<Plot> plot;
	};

	enum class AcquisitionType
	{
		SAMPLING = 0,
		RECORDER = 1
	};

	PlotGroup(const std::string& name) : name(name)
	{
	}

	void addPlot(std::shared_ptr<Plot> plot, bool visibility = true)
	{
		group[plot->getName()] = {visibility, plot};
	}

	void removePlot(const std::string& name)
	{
		group.erase(name);
	}

	void setVisibility(const std::string& name, bool visible)
	{
		group.at(name).visibility = visible;
	}

	bool getVisibility(const std::string& name) const
	{
		return group.at(name).visibility;
	}

	void setName(const std::string& name)
	{
		this->name = name;
	}

	std::string getName() const
	{
		return name;
	}

	bool renamePlot(const std::string& oldName, const std::string& newName)
	{
		if (!group.contains(oldName))
			return false;

		auto groupElement = group.extract(oldName);
		groupElement.key() = newName;
		group.insert(std::move(groupElement));
		return true;
	}

	std::map<std::string, PlotEntry>::const_iterator begin() const
	{
		return group.cbegin();
	}

	std::map<std::string, PlotEntry>::const_iterator end() const
	{
		return group.cend();
	}

	uint32_t getVisiblePlotsCount() const
	{
		return std::count_if(group.begin(), group.end(), [](const auto& pair)
							 { return pair.second.visibility; });
	}

	AcquisitionType getAcquisitionType() const { return acquisitionType; }
	void setAcquisitionType(AcquisitionType type) { acquisitionType = type; }
	bool isRecorderGroup() const { return acquisitionType == AcquisitionType::RECORDER; }

	Trigger::Settings& getTrigger() { return trigger; }
	const Trigger::Settings& getTrigger() const { return trigger; }
	void setTrigger(const Trigger::Settings& settings) { trigger = settings; }

	bool getOverrideAcquisition() const { return overrideAcquisition; }
	void setOverrideAcquisition(bool enabled) { overrideAcquisition = enabled; }
	uint32_t getOverrideSamplingFrequencyHz() const { return overrideSamplingFrequencyHz; }
	void setOverrideSamplingFrequencyHz(uint32_t hz) { overrideSamplingFrequencyHz = hz; }
	double getOverrideViewportWidthMs() const { return overrideViewportWidthMs; }
	void setOverrideViewportWidthMs(double ms) { overrideViewportWidthMs = ms; }

	bool hasPlot(const std::string& plotName) const { return group.contains(plotName); }

   private:
	std::string name;
	std::map<std::string, PlotEntry> group;
	AcquisitionType acquisitionType = AcquisitionType::SAMPLING;
	Trigger::Settings trigger{};
	bool overrideAcquisition = false;
	uint32_t overrideSamplingFrequencyHz = 100;
	double overrideViewportWidthMs = 1000.0;
};

class PlotGroupHandler
{
   public:
	std::shared_ptr<PlotGroup> addGroup(const std::string& name)
	{
		groupMap[name] = std::make_shared<PlotGroup>(name);
		return groupMap[name];
	}

	std::string nextGroupName() const
	{
		for (uint32_t index = 1;; ++index)
		{
			auto name = "采样组" + std::to_string(index);
			if (!checkIfGroupExists(name))
				return name;
		}
	}

	std::shared_ptr<PlotGroup> addDefaultGroup()
	{
		return addGroup(nextGroupName());
	}

	void renameGroup(const std::string& oldName, const std::string& newName)
	{
		auto group = groupMap.extract(oldName);
		group.key() = newName;
		groupMap.insert(std::move(group));
		groupMap[newName]->setName(newName);
		if (activeGroup == oldName)
			activeGroup = newName;
	}

	void removeGroup(const std::string& name)
	{
		groupMap.erase(name);

		if (groupMap.size() == 0)
			addDefaultGroup();

		activeGroup = groupMap.begin()->first;
	}

	void removeAllGroups()
	{
		groupMap.clear();
	}

	bool renamePlotInAllGroups(const std::string& oldName, const std::string& newName)
	{
		for (auto& [name, group] : groupMap)
		{
			group->renamePlot(oldName, newName);
		}
		return true;
	}

	size_t getGroupCount()
	{
		return groupMap.size();
	}

	std::shared_ptr<PlotGroup> getGroup(const std::string& name)
	{
		return groupMap.at(name);
	}

	std::map<std::string, std::shared_ptr<PlotGroup>>::const_iterator begin() const
	{
		return groupMap.cbegin();
	}

	std::map<std::string, std::shared_ptr<PlotGroup>>::const_iterator end() const
	{
		return groupMap.cend();
	}

	void setActiveGroup(const std::string& name)
	{
		activeGroup = name;
	}

	std::shared_ptr<PlotGroup> getActiveGroup()
	{
		if (!groupMap.contains(activeGroup))
			activeGroup = groupMap.begin()->first;
		return groupMap.at(activeGroup);
	}

	bool checkIfGroupExists(const std::string& name) const
	{
		return groupMap.find(name) != groupMap.end();
	}

   private:
	std::string activeGroup = "";
	std::map<std::string, std::shared_ptr<PlotGroup>> groupMap;
};
