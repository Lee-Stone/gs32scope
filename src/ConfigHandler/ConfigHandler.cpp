#include "ConfigHandler.hpp"

#include <charconv>
#include <memory>
#include <random>
#include <variant>
#include <nlohmann/json.hpp>

#include "IDebugProbe.hpp"

/* TODO refactor whole config and persistent storage handling */
ConfigHandler::ConfigHandler(const std::string& configFilePath, PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, ViewerDataHandler* viewerDataHandler, spdlog::logger* logger)
	: configFilePath(configFilePath),
	  plotHandler(plotHandler),
	  plotGroupHandler(plotGroupHandler),
	  variableHandler(variableHandler),
	  viewerDataHandler(viewerDataHandler),
	  logger(logger)
{
	ini = std::make_unique<mINI::INIStructure>();
	file = std::make_unique<mINI::INIFile>(configFilePath);
}

bool ConfigHandler::changeConfigFile(const std::string& newConfigFilePath)
{
	configFilePath = newConfigFilePath;
	file.reset();
	file = std::make_unique<mINI::INIFile>(configFilePath);
	return true;
}

void ConfigHandler::loadVariables()
{
	uint32_t varId = 0;
	std::string name = "xxx";

	/* needed for fractional varaibles postprocessing */
	std::unordered_map<std::string, std::string> fractionalBaseVariableNames;

	auto varFieldFromID = [](uint32_t id)
	{ return std::string("var" + std::to_string(id)); };

	auto parseU32 = [](const std::string& text, uint32_t fallback) -> uint32_t
	{
		uint32_t parsed = 0;
		const auto res = std::from_chars(text.data(), text.data() + text.size(), parsed);
		if (res.ec == std::errc{} && res.ptr == text.data() + text.size())
			return parsed;
		return fallback;
	};

	while (!name.empty())
	{
		name = ini->get(varFieldFromID(varId)).get("name");

		std::shared_ptr<Variable> newVar = std::make_shared<Variable>(name);
		std::string trackedName = ini->get(varFieldFromID(varId)).get("tracked_name");
		if (trackedName.empty())
			trackedName = name;
		newVar->setTrackedName(trackedName);

		if (trackedName != name)
			newVar->setIsTrackedNameDifferent(true);

		newVar->setAddress(parseU32(ini->get(varFieldFromID(varId)).get("address"), 0u));
		newVar->setType(static_cast<Variable::Type>(parseU32(ini->get(varFieldFromID(varId)).get("type"), 0u)));
		newVar->setArrayLength(parseU32(ini->get(varFieldFromID(varId)).get("array_length"), 0u));
		newVar->setColor(parseU32(ini->get(varFieldFromID(varId)).get("color"), 0xFFFFFFFFu));
		newVar->setShift(parseU32(ini->get(varFieldFromID(varId)).get("shift"), 0u));

		Variable::HighLevelType highLevelType = static_cast<Variable::HighLevelType>(parseU32(ini->get(varFieldFromID(varId)).get("high_level_type"), 0u));
		newVar->setHighLevelType(highLevelType);
		if (newVar->isFractional())
		{
			fractionalBaseVariableNames[name] = ini->get(varFieldFromID(varId)).get("base_variable");

			Variable::Fractional frac = {.fractionalBits = parseU32(ini->get(varFieldFromID(varId)).get("frac"), 15u),
										 .base = atof(ini->get(varFieldFromID(varId)).get("base").c_str()),
										 .baseVariable = nullptr};
			newVar->setFractional(frac);
		}
		uint32_t mask = parseU32(ini->get(varFieldFromID(varId)).get("mask"), 0xFFFFFFFFu);
		if (mask == 0)
			mask = 0xFFFFFFFFu;
		newVar->setMask(mask);

		std::string shouldUpdateFromElf = ini->get(varFieldFromID(varId)).get("should_update_from_elf");
		if (shouldUpdateFromElf.empty())
			shouldUpdateFromElf = "true";
		newVar->setShouldUpdateFromElf(shouldUpdateFromElf == "true" ? true : false);

		std::string writeEnabled = ini->get(varFieldFromID(varId)).get("write_enabled");
		newVar->setWriteEnabled(writeEnabled.empty() ? true : writeEnabled == "true");
		std::string writeLimitEnabled = ini->get(varFieldFromID(varId)).get("write_limit_enabled");
		newVar->setWriteLimitsEnabled(writeLimitEnabled == "true");
		try
		{
			std::string minStr = ini->get(varFieldFromID(varId)).get("write_limit_min");
			std::string maxStr = ini->get(varFieldFromID(varId)).get("write_limit_max");
			if (!minStr.empty() && !maxStr.empty())
				newVar->setWriteLimits(std::stod(minStr), std::stod(maxStr));
		}
		catch (...)
		{
		}
		const std::string enumJson = ini->get(varFieldFromID(varId)).get("custom_enum");
		if (!enumJson.empty())
		{
			try
			{
				auto parsed = nlohmann::json::parse(enumJson);
				if (parsed.is_array())
				{
					newVar->getCustomEnum().clear();
					for (const auto& item : parsed)
					{
						Variable::EnumEntry entry;
						entry.label = item.value("label", std::string(""));
						entry.value = item.value("value", int64_t(0));
						newVar->getCustomEnum().push_back(entry);
					}
				}
			}
			catch (...)
			{
			}
		}
		varId++;

		if (newVar->getAddress() % 4 != 0)
			logger->warn("--------- Unaligned variable address! ----------");

		if (!newVar->getName().empty())
		{
			variableHandler->addVariable(newVar);
			newVar->setIsFound(true);
			logger->info("Adding variable: {}", newVar->getName());
		}
	}

	/* varaible bases have to be handled after all variables are loaded */
	for (auto& [varName, baseVarName] : fractionalBaseVariableNames)
	{
		Variable* baseVariable = nullptr;
		auto variable = variableHandler->getVariable(varName);

		if (variableHandler->contains(baseVarName))
			baseVariable = variableHandler->getVariable(baseVarName).get();
		else
			logger->error("Fractional variable {} has no base variable {}", varName, baseVarName);

		Variable::Fractional frac = variable->getFractional();
		frac.baseVariable = baseVariable;
		variable->setFractional(frac);
	}
}

void ConfigHandler::loadPlots()
{
	uint32_t plotNumber = 0;
	std::string plotName("xxx");

	auto plotSeriesFieldFromID = [](uint32_t plotId, uint32_t seriesId)
	{ return std::string("plot" + std::to_string(plotId) + "-" + "series" + std::to_string(seriesId)); };

	while (!plotName.empty())
	{
		std::string sectionName("plot" + std::to_string(plotNumber));
		plotName = ini->get(sectionName).get("name");
		Plot::Type type = static_cast<Plot::Type>(atoi(ini->get(sectionName).get("type").c_str()));

		if (!plotName.empty())
		{
			plotHandler->addPlot(plotName);
			auto plot = plotHandler->getPlot(plotName);
			plot->setType(type);
			plot->setArrayDisplay(ini->get(sectionName).get("array_display") == "true");
			if (type == Plot::Type::XY && !plot->getArrayDisplay())
			{
				std::string xAxisVariable = ini->get(sectionName).get("x_axis_variable");
				if (variableHandler->contains(xAxisVariable))
					plot->setXAxisVariable(variableHandler->getVariable(xAxisVariable).get());
			}

			logger->info("Adding plot: {}", plotName);
			for (uint32_t seriesNumber = 0;; ++seriesNumber)
			{
				const auto seriesSection = plotSeriesFieldFromID(plotNumber, seriesNumber);
				const auto seriesName = ini->get(seriesSection).get("name");
				if (seriesName.empty())
					break;
				if (!variableHandler->contains(seriesName) || !plot->addSeries(variableHandler->getVariable(seriesName).get()))
					continue;
				plot->getSeries(seriesName)->visible = ini->get(seriesSection).get("visibility") == "true";
				std::string displayFormat = ini->get(seriesSection).get("format");
				if (displayFormat == "")
					displayFormat = "DEC";
				plot->getSeries(seriesName)->format = displayFormatMap.at(displayFormat);
				logger->info("Adding series: {}", seriesName);
			}

			auto getBool = [&](const char* key, bool defaultValue)
			{
				const std::string value = ini->get(sectionName).get(key);
				return value.empty() ? defaultValue : value == "true";
			};
			auto getDouble = [&](const char* key, double defaultValue)
			{
				const std::string value = ini->get(sectionName).get(key);
				if (value.empty())
					return defaultValue;
				try
				{
					return std::stod(value);
				}
				catch (...)
				{
					return defaultValue;
				}
			};
			auto getInt = [&](const char* key, int defaultValue)
			{
				const std::string value = ini->get(sectionName).get(key);
				if (value.empty())
					return defaultValue;
				try
				{
					return std::stoi(value);
				}
				catch (...)
				{
					return defaultValue;
				}
			};

			plot->connectPoints = getBool("connect_points", true);
			plot->secondaryWriteEnabled = getBool("secondary_write_enabled", false);
			plot->addressColumnEnabled = getBool("address_column_enabled", false);
			plot->highlightEnabled = getBool("highlight_enabled", false);
			plot->highlightCondition = static_cast<Plot::HighlightCondition>(std::clamp(getInt("highlight_condition", 0), 0, 5));
			plot->highlightThreshold = getDouble("highlight_threshold", 0.0);
			plot->samplingRateLimit = static_cast<uint32_t>(std::max(0, getInt("sampling_rate_limit", 0)));
			plot->xAutoFollow = getBool("x_auto_follow", false);
			plot->xAutoFit = getBool("x_auto_fit", false);
			plot->xShowLabel = getBool("x_show_label", true);
			plot->cursorMode = static_cast<Plot::CursorMode>(std::clamp(getInt("cursor_mode", 0), 0, 2));
			plot->snapToSample = getBool("snap_to_sample", false);
			plot->yAutoFit = getBool("y_auto_fit", false);
			plot->yAutoFitOnce = getBool("y_auto_fit_once", false);
			plot->yManualLimits = getBool("y_manual_limits", false);
			plot->yManualMin = getDouble("y_manual_min", -0.1);
			plot->yManualMax = getDouble("y_manual_max", 0.1);
		}
		plotNumber++;
	}
}
void ConfigHandler::loadPlotGroups()
{
	uint32_t groupNumber = 0;
	std::string groupName("xxx");

	auto plotGroupFieldFromID = [](uint32_t groupId, uint32_t plotId, const std::string& prefix = "")
	{ return std::string(prefix + "group" + std::to_string(groupId) + "-" + "plot" + std::to_string(plotId)); };

	plotGroupHandler->removeAllGroups();

	while (!groupName.empty())
	{
		std::string sectionName("group" + std::to_string(groupNumber));
		groupName = ini->get(sectionName).get("name");

		if (!groupName.empty())
		{
			auto group = plotGroupHandler->addGroup(groupName);
			logger->info("Adding group: {}", groupName);

			auto groupBool = [&](const char* key, bool defaultValue)
			{
				const std::string value = ini->get(sectionName).get(key);
				return value.empty() ? defaultValue : value == "true";
			};
			auto groupDouble = [&](const char* key, double defaultValue)
			{
				const std::string value = ini->get(sectionName).get(key);
				if (value.empty())
					return defaultValue;
				try
				{
					return std::stod(value);
				}
				catch (...)
				{
					return defaultValue;
				}
			};
			auto groupInt = [&](const char* key, int defaultValue)
			{
				const std::string value = ini->get(sectionName).get(key);
				if (value.empty())
					return defaultValue;
				try
				{
					return std::stoi(value);
				}
				catch (...)
				{
					return defaultValue;
				}
			};

			group->setAcquisitionType(static_cast<PlotGroup::AcquisitionType>(std::clamp(groupInt("acquisition_type", 0), 0, 1)));
			group->setOverrideAcquisition(groupBool("override_acquisition", false));
			group->setOverrideSamplingFrequencyHz(static_cast<uint32_t>(std::max(0, groupInt("override_sampling_frequency_hz", 100))));
			group->setOverrideViewportWidthMs(groupDouble("override_viewport_width_ms", 1000.0));

			Trigger::Settings trig = group->getTrigger();
			trig.enabled = groupBool("trigger_enabled", false);
			trig.source = ini->get(sectionName).get("trigger_source");
			trig.type = static_cast<Trigger::Type>(std::clamp(groupInt("trigger_type", 0), 0, 6));
			trig.edge = static_cast<Trigger::Edge>(std::clamp(groupInt("trigger_edge", 0), 0, 2));
			trig.level = groupDouble("trigger_level", 0.0);
			trig.hysteresis = groupDouble("trigger_hysteresis", 0.0);
			trig.upper = groupDouble("trigger_upper", 1.0);
			trig.lower = groupDouble("trigger_lower", 0.0);
			trig.windowMode = static_cast<Trigger::WindowMode>(std::clamp(groupInt("trigger_window_mode", 0), 0, 1));
			trig.valueMode = static_cast<Trigger::ValueMode>(std::clamp(groupInt("trigger_value_mode", 0), 0, 2));
			trig.value = groupDouble("trigger_value", 0.0);
			trig.polarity = static_cast<Trigger::Polarity>(std::clamp(groupInt("trigger_polarity", 0), 0, 1));
			trig.pulseMode = static_cast<Trigger::PulseMode>(std::clamp(groupInt("trigger_pulse_mode", 0), 0, 1));
			trig.pulseWidthMs = groupDouble("trigger_pulse_width_ms", 10.0);
			trig.periodCompare = static_cast<Trigger::Compare>(std::clamp(groupInt("trigger_period_compare", 0), 0, 1));
			trig.periodMs = groupDouble("trigger_period_ms", 100.0);
			trig.frequencyCompare = static_cast<Trigger::Compare>(std::clamp(groupInt("trigger_frequency_compare", 0), 0, 1));
			trig.frequencyHz = groupDouble("trigger_frequency_hz", 10.0);
			trig.timeoutMs = groupDouble("trigger_timeout_ms", 1000.0);
			trig.holdoffMs = groupDouble("trigger_holdoff_ms", 0.0);
			trig.positionPercent = groupDouble("trigger_position_percent", 50.0);
			group->setTrigger(trig);

			uint32_t plotNumber = 0;
			std::string plotName = ini->get(plotGroupFieldFromID(groupNumber, plotNumber)).get("name");
			std::string visibilityStr = ini->get(plotGroupFieldFromID(groupNumber, plotNumber)).get("visibility");
			bool visibility = (visibilityStr == "true" || visibilityStr.empty()) ? true : false;

			while (plotName != "")
			{
				group->addPlot(plotHandler->getPlot(plotName), visibility);
				logger->info("Adding plot {} to group {}", plotName, groupName);

				plotNumber++;
				plotName = ini->get(plotGroupFieldFromID(groupNumber, plotNumber)).get("name");
				visibilityStr = ini->get(plotGroupFieldFromID(groupNumber, plotNumber)).get("visibility");
				visibility = (visibilityStr == "true" || visibilityStr.empty()) ? true : false;
			}
		}
		groupNumber++;
	}
	/* Add all plots to the first group if there are no groups */
	if (plotGroupHandler->getGroupCount() == 0)
	{
		std::string groupName = "default group";
		auto group = plotGroupHandler->addGroup(groupName);
		plotGroupHandler->setActiveGroup(groupName);
		logger->info("Adding group: {}", groupName);

		for (std::shared_ptr<Plot> plot : *plotHandler)
			group->addPlot(plot);
	}
}

bool ConfigHandler::readConfigFile(std::string& elfPath)
{
	ViewerDataHandler::Settings viewerSettings{};
	IDebugProbe::DebugProbeSettings debugProbeSettings{};

	if (!file->read(*ini))
		return false;

	auto getValue = [&](std::string&& category, std::string&& field, auto&& result)
	{
		try
		{
			std::string value = ini->get(category).get(field);
			parseValue(value, result);
		}
		catch (const std::exception& ex)
		{
			logger->error("config parsing exception {}", ex.what());
		}
	};

	elfPath = ini->get("elf").get("file_path");

	getValue("settings", "version", globalSettings.version);
	getValue("settings", "sample_frequency_hz", viewerSettings.sampleFrequencyHz);
	getValue("settings", "max_points", viewerSettings.maxPoints);
	getValue("settings", "max_viewport_points", viewerSettings.maxViewportPoints);
	getValue("settings", "viewport_width_ms", viewerSettings.viewportWidthMs);
	getValue("settings", "sample_memory_limit_mb", viewerSettings.sampleMemoryLimitMB);
	getValue("settings", "stop_acq_on_elf_change", viewerSettings.stopAcqusitionOnElfChange);
	getValue("settings", "refresh_on_elf_change", viewerSettings.refreshAddressesOnElfChange);
	getValue("settings", "recorder_enabled", viewerSettings.recorderEnabled);
	getValue("settings", "probe_type", debugProbeSettings.debugProbe);
	debugProbeSettings.device = ini->get("settings").get("target_name");
	getValue("settings", "probe_mode", debugProbeSettings.mode);
	getValue("settings", "probe_speed_kHz", debugProbeSettings.speedkHz);
	debugProbeSettings.serialNumber = ini->get("settings").get("probe_SN");
	debugProbeSettings.serialPort = ini->get("settings").get("serial_port");
	if (ini->get("settings").has("serial_baud"))
		getValue("settings", "serial_baud", debugProbeSettings.serialBaud);
	if (!debugProbeSettings.serialBaud)
		debugProbeSettings.serialBaud = 115200;
	if (debugProbeSettings.debugProbe != IDebugProbe::Serial)
		debugProbeSettings.debugProbe = IDebugProbe::Jtag;
	else
		debugProbeSettings.mode = IDebugProbe::NORMAL;
	getValue("settings", "should_log", viewerSettings.shouldLog);
	viewerSettings.logFilePath = ini->get("settings").get("log_directory");
	viewerSettings.gdbCommand = ini->get("settings").get("gdb_command");

	if (viewerSettings.gdbCommand.empty())
		viewerSettings.gdbCommand = "gdb.exe";


	if (viewerSettings.sampleFrequencyHz == 0)
		viewerSettings.sampleFrequencyHz = 100;

	if (viewerSettings.maxPoints == 0)
		viewerSettings.maxPoints = 1000;

	if (viewerSettings.maxViewportPoints == 0)
		viewerSettings.maxViewportPoints = viewerSettings.maxPoints;

	if (debugProbeSettings.speedkHz == 0)
		debugProbeSettings.speedkHz = 4000;

	loadVariables();
	loadPlots();
	loadPlotGroups();

	viewerDataHandler->setSettings(viewerSettings);
	viewerDataHandler->setProbeSettings(debugProbeSettings);


	return true;
}

bool ConfigHandler::saveConfigFile(const std::string& elfPath, const std::string& newSavePath)
{
	*ini = prepareSaveConfigFile(elfPath);

	if (newSavePath != "")
	{
		file.reset();
		file = std::make_unique<mINI::INIFile>(newSavePath);
	}

	return file->generate(*ini, true);
}

mINI::INIStructure ConfigHandler::prepareSaveConfigFile(const std::string& elfPath)
{
	mINI::INIStructure configIni;

	ViewerDataHandler::Settings viewerSettings = viewerDataHandler->getSettings();
	IDebugProbe::DebugProbeSettings debugProbeSettings = viewerDataHandler->getProbeSettings();

	(configIni).clear();

	(configIni)["elf"]["file_path"] = elfPath;

	auto varFieldFromID = [](uint32_t id)
	{ return std::string("var" + std::to_string(id)); };

	auto plotFieldFromID = [](uint32_t id, const std::string& prefix = "")
	{ return std::string(prefix + "plot" + std::to_string(id)); };

	auto groupFieldFromID = [](uint32_t id, const std::string& prefix = "")
	{ return std::string(prefix + "group" + std::to_string(id)); };

	auto plotGroupFieldFromID = [](uint32_t groupId, uint32_t plotId, const std::string& prefix = "")
	{ return std::string(prefix + "group" + std::to_string(groupId) + "-" + "plot" + std::to_string(plotId)); };

	auto plotSeriesFieldFromID = [](uint32_t plotId, uint32_t seriesId, const std::string& prefix = "")
	{ return std::string(prefix + "plot" + std::to_string(plotId) + "-" + "series" + std::to_string(seriesId)); };

	(configIni)["settings"]["version"] = std::to_string(globalSettings.version);

	(configIni)["settings"]["sample_frequency_hz"] = std::to_string(viewerSettings.sampleFrequencyHz);
	(configIni)["settings"]["max_points"] = std::to_string(viewerSettings.maxPoints);
	(configIni)["settings"]["max_viewport_points"] = std::to_string(viewerSettings.maxViewportPoints);
	(configIni)["settings"]["viewport_width_ms"] = std::to_string(viewerSettings.viewportWidthMs);
	(configIni)["settings"]["sample_memory_limit_mb"] = std::to_string(viewerSettings.sampleMemoryLimitMB);
	(configIni)["settings"]["refresh_on_elf_change"] = viewerSettings.refreshAddressesOnElfChange ? std::string("true") : std::string("false");
	(configIni)["settings"]["stop_acq_on_elf_change"] = viewerSettings.stopAcqusitionOnElfChange ? std::string("true") : std::string("false");
	(configIni)["settings"]["recorder_enabled"] = viewerSettings.recorderEnabled ? std::string("true") : std::string("false");
	(configIni)["settings"]["probe_type"] = std::to_string(debugProbeSettings.debugProbe);
	(configIni)["settings"]["target_name"] = debugProbeSettings.device;
	(configIni)["settings"]["probe_mode"] = std::to_string(debugProbeSettings.mode);
	(configIni)["settings"]["probe_speed_kHz"] = std::to_string(debugProbeSettings.speedkHz);
	(configIni)["settings"]["probe_SN"] = debugProbeSettings.serialNumber;
	(configIni)["settings"]["serial_port"] = debugProbeSettings.serialPort;
	(configIni)["settings"]["serial_baud"] = std::to_string(debugProbeSettings.serialBaud);
	(configIni)["settings"]["should_log"] = viewerSettings.shouldLog ? std::string("true") : std::string("false");
	(configIni)["settings"]["log_directory"] = viewerSettings.logFilePath;
	(configIni)["settings"]["gdb_command"] = viewerSettings.gdbCommand;


	uint32_t varId = 0;
	for (std::shared_ptr<Variable> var : *variableHandler)
	{
		(configIni)[varFieldFromID(varId)]["name"] = var->getName();
		(configIni)[varFieldFromID(varId)]["tracked_name"] = var->getTrackedName();
		(configIni)[varFieldFromID(varId)]["address"] = std::to_string(var->getAddress());
		(configIni)[varFieldFromID(varId)]["type"] = std::to_string(static_cast<uint8_t>(var->getType()));
		if (var->getArrayLength() > 0)
			(configIni)[varFieldFromID(varId)]["array_length"] = std::to_string(var->getArrayLength());
		(configIni)[varFieldFromID(varId)]["color"] = std::to_string(static_cast<uint32_t>(var->getColorU32()));
		(configIni)[varFieldFromID(varId)]["should_update_from_elf"] = var->getShouldUpdateFromElf() ? "true" : "false";
		(configIni)[varFieldFromID(varId)]["shift"] = std::to_string(var->getShift());
		(configIni)[varFieldFromID(varId)]["mask"] = std::to_string(var->getMask());
		(configIni)[varFieldFromID(varId)]["high_level_type"] = std::to_string(static_cast<uint8_t>(var->getHighLevelType()));
		(configIni)[varFieldFromID(varId)]["write_enabled"] = var->getWriteEnabled() ? "true" : "false";
		(configIni)[varFieldFromID(varId)]["write_limit_enabled"] = var->getWriteLimitsEnabled() ? "true" : "false";
		(configIni)[varFieldFromID(varId)]["write_limit_min"] = std::to_string(var->getWriteLimitMin());
		(configIni)[varFieldFromID(varId)]["write_limit_max"] = std::to_string(var->getWriteLimitMax());
		if (var->hasCustomEnum())
		{
			nlohmann::json enumArray = nlohmann::json::array();
			for (const auto& entry : var->getCustomEnum())
				enumArray.push_back({{"label", entry.label}, {"value", entry.value}});
			(configIni)[varFieldFromID(varId)]["custom_enum"] = enumArray.dump();
		}

		if (var->isFractional())
		{
			auto fractional = var->getFractional();
			(configIni)[varFieldFromID(varId)]["frac"] = std::to_string(fractional.fractionalBits);
			(configIni)[varFieldFromID(varId)]["base"] = std::to_string(fractional.base);
			(configIni)[varFieldFromID(varId)]["base_variable"] = fractional.baseVariable != nullptr ? fractional.baseVariable->getName() : "";
		}

		varId++;
	}

	uint32_t plotId = 0;
	for (std::shared_ptr<Plot> plt : *plotHandler)
	{
		(configIni)[plotFieldFromID(plotId)]["name"] = plt->getName();
		(configIni)[plotFieldFromID(plotId)]["type"] = std::to_string(static_cast<uint8_t>(plt->getType()));

		if (plt->getType() == Plot::Type::XY)
		{
			(configIni)[plotFieldFromID(plotId)]["x_axis_variable"] = plt->getXAxisVariable() != nullptr ? plt->getXAxisVariable()->getName() : "";
			(configIni)[plotFieldFromID(plotId)]["array_display"] = plt->getArrayDisplay() ? "true" : "false";
		}

		(configIni)[plotFieldFromID(plotId)]["connect_points"] = plt->connectPoints ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["secondary_write_enabled"] = plt->secondaryWriteEnabled ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["address_column_enabled"] = plt->addressColumnEnabled ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["highlight_enabled"] = plt->highlightEnabled ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["highlight_condition"] = std::to_string(static_cast<int>(plt->highlightCondition));
		(configIni)[plotFieldFromID(plotId)]["highlight_threshold"] = std::to_string(plt->highlightThreshold);
		(configIni)[plotFieldFromID(plotId)]["sampling_rate_limit"] = std::to_string(plt->samplingRateLimit);
		(configIni)[plotFieldFromID(plotId)]["x_auto_follow"] = plt->xAutoFollow ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["x_auto_fit"] = plt->xAutoFit ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["x_show_label"] = plt->xShowLabel ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["cursor_mode"] = std::to_string(static_cast<int>(plt->cursorMode));
		(configIni)[plotFieldFromID(plotId)]["snap_to_sample"] = plt->snapToSample ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["y_auto_fit"] = plt->yAutoFit ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["y_auto_fit_once"] = plt->yAutoFitOnce ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["y_manual_limits"] = plt->yManualLimits ? "true" : "false";
		(configIni)[plotFieldFromID(plotId)]["y_manual_min"] = std::to_string(plt->yManualMin);
		(configIni)[plotFieldFromID(plotId)]["y_manual_max"] = std::to_string(plt->yManualMax);

		uint32_t serId = 0;

		for (auto& [key, ser] : plt->getSeriesMap())
		{
			(configIni)[plotSeriesFieldFromID(plotId, serId)]["name"] = ser->var->getName();
			(configIni)[plotSeriesFieldFromID(plotId, serId)]["visibility"] = ser->visible ? "true" : "false";

			std::string displayFormat = "DEC";
			for (auto [format, value] : displayFormatMap)
			{
				if (value == ser->format)
				{
					displayFormat = format;
					break;
				}
			}

			(configIni)[plotSeriesFieldFromID(plotId, serId)]["format"] = displayFormat;
			serId++;
		}

		plotId++;
	}

	uint32_t groupId = 0;
	for (auto& [name, group] : *plotGroupHandler)
	{
		(configIni)[groupFieldFromID(groupId)]["name"] = group->getName();
		(configIni)[groupFieldFromID(groupId)]["acquisition_type"] = std::to_string(static_cast<int>(group->getAcquisitionType()));
		(configIni)[groupFieldFromID(groupId)]["override_acquisition"] = group->getOverrideAcquisition() ? "true" : "false";
		(configIni)[groupFieldFromID(groupId)]["override_sampling_frequency_hz"] = std::to_string(group->getOverrideSamplingFrequencyHz());
		(configIni)[groupFieldFromID(groupId)]["override_viewport_width_ms"] = std::to_string(group->getOverrideViewportWidthMs());

		const Trigger::Settings& trig = group->getTrigger();
		(configIni)[groupFieldFromID(groupId)]["trigger_enabled"] = trig.enabled ? "true" : "false";
		(configIni)[groupFieldFromID(groupId)]["trigger_source"] = trig.source;
		(configIni)[groupFieldFromID(groupId)]["trigger_type"] = std::to_string(static_cast<int>(trig.type));
		(configIni)[groupFieldFromID(groupId)]["trigger_edge"] = std::to_string(static_cast<int>(trig.edge));
		(configIni)[groupFieldFromID(groupId)]["trigger_level"] = std::to_string(trig.level);
		(configIni)[groupFieldFromID(groupId)]["trigger_hysteresis"] = std::to_string(trig.hysteresis);
		(configIni)[groupFieldFromID(groupId)]["trigger_upper"] = std::to_string(trig.upper);
		(configIni)[groupFieldFromID(groupId)]["trigger_lower"] = std::to_string(trig.lower);
		(configIni)[groupFieldFromID(groupId)]["trigger_window_mode"] = std::to_string(static_cast<int>(trig.windowMode));
		(configIni)[groupFieldFromID(groupId)]["trigger_value_mode"] = std::to_string(static_cast<int>(trig.valueMode));
		(configIni)[groupFieldFromID(groupId)]["trigger_value"] = std::to_string(trig.value);
		(configIni)[groupFieldFromID(groupId)]["trigger_polarity"] = std::to_string(static_cast<int>(trig.polarity));
		(configIni)[groupFieldFromID(groupId)]["trigger_pulse_mode"] = std::to_string(static_cast<int>(trig.pulseMode));
		(configIni)[groupFieldFromID(groupId)]["trigger_pulse_width_ms"] = std::to_string(trig.pulseWidthMs);
		(configIni)[groupFieldFromID(groupId)]["trigger_period_compare"] = std::to_string(static_cast<int>(trig.periodCompare));
		(configIni)[groupFieldFromID(groupId)]["trigger_period_ms"] = std::to_string(trig.periodMs);
		(configIni)[groupFieldFromID(groupId)]["trigger_frequency_compare"] = std::to_string(static_cast<int>(trig.frequencyCompare));
		(configIni)[groupFieldFromID(groupId)]["trigger_frequency_hz"] = std::to_string(trig.frequencyHz);
		(configIni)[groupFieldFromID(groupId)]["trigger_timeout_ms"] = std::to_string(trig.timeoutMs);
		(configIni)[groupFieldFromID(groupId)]["trigger_holdoff_ms"] = std::to_string(trig.holdoffMs);
		(configIni)[groupFieldFromID(groupId)]["trigger_position_percent"] = std::to_string(trig.positionPercent);

		uint32_t plotId = 0;
		for (auto& [name, plotElem] : *group)
		{
			auto plot = plotElem.plot;
			bool visibility = plotElem.visibility;
			(configIni)[plotGroupFieldFromID(groupId, plotId)]["name"] = plot->getName();
			(configIni)[plotGroupFieldFromID(groupId, plotId)]["visibility"] = visibility ? "true" : "false";
			plotId++;
		}
		groupId++;
	}

	return configIni;
}

bool ConfigHandler::isSavingRequired(const std::string& elfPath)
{
	mINI::INIStructure configIniFromApp = prepareSaveConfigFile(elfPath);
	mINI::INIStructure configIniFromFile{};

	if (!file->read(configIniFromFile))
		return true;

	return !(configIniFromApp == configIniFromFile);
}
