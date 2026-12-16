#pragma once

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "GuiGroupEdit.hpp"
#include "GuiHelper.hpp"
#include "GuiPlotEdit.hpp"
#include "GuiStatisticsWindow.hpp"
#include "IFileHandler.hpp"
#include "Plot.hpp"
#include "PlotGroupHandler.hpp"
#include "ViewerDataHandler.hpp"

class PlotsTree
{
   public:
	PlotsTree(ViewerDataHandler* viewerDataHandler, PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, std::shared_ptr<PlotEditWindow> plotEditWindow, IFileHandler* fileHandler, spdlog::logger* logger) : viewerDataHandler(viewerDataHandler), plotHandler(plotHandler), plotGroupHandler(plotGroupHandler), variableHandler(variableHandler), plotEditWindow(plotEditWindow), fileHandler(fileHandler), logger(logger)
	{
		groupEditWindow = std::make_unique<GroupEditWindow>(plotGroupHandler, viewerDataHandler);
	}
	void draw(float totalHeight = -1.0f)
	{
		static std::string selectedGroup = "";
		static std::string selectedPlot = "";
		std::optional<std::string> plotNameToDelete = {};

		if (plotHandler->getPlotsCount() == 0 && plotGroupHandler->getGroupCount() == 0)
		{
			selectedGroup = "新采样组0";
			selectedPlot = "新图表0";
			auto group = plotGroupHandler->addGroup("新采样组0");
			auto plot = plotHandler->addPlot("新图表0");
			group->addPlot(plot);
		}

		if (!plotHandler->checkIfPlotExists(selectedPlot))
		{
			if (plotGroupHandler->getActiveGroup()->begin() != plotGroupHandler->getActiveGroup()->end())
				selectedPlot = plotGroupHandler->getActiveGroup()->begin()->second.plot->getName();
			else
			{
				auto plot = plotHandler->addPlot("新图表0");
				plotGroupHandler->getActiveGroup()->addPlot(plot);
				selectedPlot = plot->getName();
			}
		}

		if (!plotGroupHandler->checkIfGroupExists(selectedGroup))
			selectedGroup = plotGroupHandler->getActiveGroup()->getName();

		const float scale = GuiHelper::contentScale;
		const float frameH = ImGui::GetFrameHeight();
		if (totalHeight <= 0.0f)
			totalHeight = ImGui::GetContentRegionAvail().y;
		const float availWidth = ImGui::GetContentRegionAvail().x;
		const float leftW = std::clamp(availWidth * 0.40f, 160.0f * scale, 220.0f * scale);

		ImGui::BeginChild("left pane", ImVec2(leftW, totalHeight), true);
		{
			ImGuiTreeNodeFlags base_flags = ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_OpenOnDoubleClick |
											ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
			std::optional<std::string> groupNameToDelete;

			for (auto& [name, group] : *plotGroupHandler)
			{
				ImGuiTreeNodeFlags node_flags = base_flags;
				if (selectedGroup == name)
				{
					node_flags |= ImGuiTreeNodeFlags_Selected;
					plotGroupHandler->setActiveGroup(name);
				}

				bool state = ImGui::TreeNodeEx(group->getName().c_str(), node_flags);

				if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right))
					selectedGroup = name;

				drawMenuGroupPopup(name,
								   [&]()
								   { addNewGroup(); },
								   [&]()
								   { addNewPlot(); },
								   [&](std::string name)
								   { groupNameToDelete = name; },
								   [&](std::string name)
								   {
									   groupEditWindow->setGroupToEdit(plotGroupHandler->getGroup(name));
									   groupEditWindow->setShowGroupEditWindowState(true);
								   },
								   [&](std::string name)
								   { openTriggerSettings(plotGroupHandler->getGroup(name)); },
								   [&](std::string name)
								   { copyGroup(plotGroupHandler->getGroup(name)); });

				if (state)
				{
					if (ImGui::BeginDragDropTarget())
					{
						if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("PLOT"))
						{
							std::string selection = *(std::string*)payload->Data;
							group->addPlot(plotHandler->getPlot(selection));
						}
						ImGui::EndDragDropTarget();
					}

					for (auto& [name, plotElem] : *group)
					{
						auto plot = plotElem.plot;
						ImGui::PushID("plot");

						ImGui::Checkbox(std::string("##" + name).c_str(), (bool*)&plotElem.visibility);
						ImGui::SameLine();

						bool shouldSelect = (selectedPlot == name && plotGroupHandler->getActiveGroup() == group);
						if (ImGui::Selectable(name.c_str(), shouldSelect, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_SpanAvailWidth))
						{
							selectedPlot = name;
							if (ImGui::IsMouseDoubleClicked(0))
							{
								plotEditWindow->setPlotToEdit(plot);
								plotEditWindow->setShowPlotEditWindowState(true);
							}
						}

						drawMenuPlotPopup(name,
										  [&]()
										  { addNewPlot(); },
										  [&](std::string name)
										  { plotNameToDelete = name; },
										  [&](std::string name)
										  {
											  plotEditWindow->setPlotToEdit(plot);
											  plotEditWindow->setShowPlotEditWindowState(true);
										  },
										  [&](std::string name)
										  { copyPlotToActiveGroup(plot); });

						if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
						{
							ImGui::SetDragDropPayload("PLOT", &name, sizeof(name));
							ImGui::TextUnformatted(name.c_str());
							ImGui::EndDragDropSource();
						}

						if (plot->isHovered() && ImGui::IsMouseClicked(0))
							selectedPlot = plot->getName();

						ImGui::PopID();
					}
					ImGui::TreePop();
				}

				if (plotNameToDelete.has_value())
					group->removePlot(plotNameToDelete.value_or(""));
			}

			if (groupNameToDelete.has_value())
				plotGroupHandler->removeGroup(groupNameToDelete.value());
		}
		ImGui::EndChild();
		ImGui::SameLine();

		groupEditWindow->draw();
		drawTriggerSettingsModal();

		std::shared_ptr<Plot> plt = plotHandler->getPlot(selectedPlot);
		ImGui::BeginGroup();
		ImGui::PushID(plt->getName().c_str());
		const float rightStartY = ImGui::GetCursorPosY();

		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f * scale, 2.0f * scale));
		if (GuiHelper::beginForm("##plotPanelForm", 66.0f))
		{
			GuiHelper::formRow("游标:");
			{
				const char* cursorModes[] = {"X", "Y", "X+Y"};
				int cursorMode = static_cast<int>(plt->cursorMode);
				ImGui::SetNextItemWidth(80.0f * scale);
				ImGui::BeginDisabled(plt->getType() != Plot::Type::CURVE && plt->getType() != Plot::Type::XY);
				if (ImGui::Combo("##cursorMode", &cursorMode, cursorModes, IM_ARRAYSIZE(cursorModes)))
					plt->cursorMode = static_cast<Plot::CursorMode>(cursorMode);
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::BeginDisabled(plt->getType() != Plot::Type::CURVE && plt->getType() != Plot::Type::XY);
				bool snap = plt->snapToSample;
				if (ImGui::Checkbox("吸附##snap", &snap))
					plt->snapToSample = snap;
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("吸附采样点：X 游标只落在采样时间点上");
			}

			ImGui::BeginDisabled(plt->getType() != Plot::Type::CURVE && plt->getType() != Plot::Type::XY);
			if (plt->cursorMode != Plot::CursorMode::Y_ONLY)
			{
				GuiHelper::formRow("X 游标:");
				bool mx0 = plt->markerX0.getState();
				bool mx1 = plt->markerX1.getState();
				if (ImGui::Checkbox("X0##mx0", &mx0))
					plt->markerX0.setState(mx0);
				ImGui::SameLine();
				if (ImGui::Checkbox("X1##mx1", &mx1))
					plt->markerX1.setState(mx1);
			}
			if (plt->cursorMode != Plot::CursorMode::X_ONLY)
			{
				GuiHelper::formRow("Y 游标:");
				bool my0 = plt->markerY0.getState();
				bool my1 = plt->markerY1.getState();
				if (ImGui::Checkbox("Y0##my0", &my0))
					plt->markerY0.setState(my0);
				ImGui::SameLine();
				if (ImGui::Checkbox("Y1##my1", &my1))
					plt->markerY1.setState(my1);
			}
			ImGui::EndDisabled();

			GuiHelper::formRow("统计:");
			if (plt->getType() == Plot::Type::CURVE)
				statisticsWindow.drawAnalog(plt);
			else
			{
				plt->stats.setState(false);
				ImGui::TextDisabled("曲线图可用");
			}

			GuiHelper::formRow("触发:");
			auto activeGroup = plotGroupHandler->getActiveGroup();
			Trigger::Settings& trig = activeGroup->getTrigger();
			if (ImGui::Checkbox("启用##triggerEnabledQuick", &trig.enabled))
				;
			ImGui::SameLine();
			if (ImGui::Button("触发设置…", ImVec2(-FLT_MIN, 0)))
				openTriggerSettings(activeGroup);
			if (trig.enabled)
			{
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("触发源: %s", trig.source.empty() ? "未选择" : trig.source.c_str());
			}

			GuiHelper::endForm();
		}
		ImGui::PopStyleVar();

		const float exportH = frameH;
		const float usedHeight = ImGui::GetCursorPosY() - rightStartY;
		const float listH = std::max(46.0f * scale, totalHeight - usedHeight - exportH - ImGui::GetStyle().ItemSpacing.y * 2.0f);
		ImGui::PushID("list");
		if (ImGui::BeginListBox("##plotVariableList", ImVec2(-FLT_MIN, listH)))
		{
			std::optional<std::string> seriesNameToDelete = {};
			for (auto& [name, ser] : plt->getSeriesMap())
			{
				ImGui::BeginDisabled(!ser->var->getIsCurrentlySampled() && viewerDataHandler->getState() == DataHandlerBase::State::RUN);
				ImGui::PushID(name.c_str());
				ImGui::Checkbox("##seriesVisible", &ser->visible);
				ImGui::PopID();
				ImGui::SameLine();
				ImGui::PushID(name.c_str());
				ImGui::ColorEdit4("##seriesColor", &ser->var->getColor().r, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
				ImGui::SameLine();
				if (!ser->var->getIsFound())
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.32f, 0.32f, 1.0f));
				ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_SpanAvailWidth);
				if (!ser->var->getIsFound())
					ImGui::PopStyleColor();
				if (ImGui::BeginPopupContextItem("##seriesCtx"))
				{
					if (ImGui::MenuItem("删除"))
						seriesNameToDelete = name;
					if (ImGui::MenuItem("属性"))
					{
						plotEditWindow->setPlotToEdit(plt);
						plotEditWindow->setShowPlotEditWindowState(true);
					}
					ImGui::EndPopup();
				}
				ImGui::PopID();
				ImGui::EndDisabled();
			}
			plt->removeSeries(seriesNameToDelete.value_or(""));
			ImGui::EndListBox();
		}
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MY_DND"))
			{
				std::set<std::string>* selection = *(std::set<std::string>**)payload->Data;
				for (const auto& name : *selection)
					plt->addSeries(variableHandler->getVariable(name).get());
				selection->clear();
			}
			ImGui::EndDragDropTarget();
		}
		ImGui::PopID();

		const std::string exportLabel = "导出图表为 CSV";
		if (ImGui::Button(exportLabel.c_str(), ImVec2(-FLT_MIN, exportH)))
			exportPlotToCSV(plt);

		ImGui::PopID();
		ImGui::EndGroup();
	}

	void drawAddPlotButton()
	{
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const float width = std::max(70.0f * GuiHelper::contentScale, (ImGui::GetContentRegionAvail().x - gap) / 2.0f);
		if (ImGui::Button("添加图表", ImVec2(width, ImGui::GetFrameHeight())))
			addNewPlot();
		ImGui::SameLine();
		if (ImGui::Button("添加采样组", ImVec2(width, ImGui::GetFrameHeight())))
			addNewGroup();
	}

	void addNewPlot()
	{
		uint32_t num = 0;
		while (plotHandler->checkIfPlotExists(std::string("新图表") + std::to_string(num)))
			num++;

		std::string newName = std::string("新图表") + std::to_string(num);
		auto plot = plotHandler->addPlot(newName);
		plotGroupHandler->getActiveGroup()->addPlot(plot);
		plotEditWindow->setPlotToEdit(plot);
		plotEditWindow->setShowPlotEditWindowState(true);
	}

	void addNewGroup()
	{
		uint32_t num = 0;
		while (plotGroupHandler->checkIfGroupExists(std::string("新采样组") + std::to_string(num)))
			num++;

		std::string newName = std::string("新采样组") + std::to_string(num);
		auto group = plotGroupHandler->addGroup(newName);
		groupEditWindow->setGroupToEdit(group);
		groupEditWindow->setShowGroupEditWindowState(true);
	}

	void exportPlotToCSV(std::shared_ptr<Plot> plt)
	{
		std::string path = fileHandler->saveFile(std::pair<std::string, std::string>("CSV 文件", "csv"));
		if (path.empty())
			return;
		std::ofstream csvFile(path);
		if (!csvFile)
		{
			logger->info("Error opening the file: {}", path);
			return;
		}
		uint32_t dataSize = plt->getXAxisSeries()->getSize();
		csvFile << "time [s],";
		for (auto& [name, ser] : plt->getSeriesMap())
			csvFile << name << ",";
		csvFile << std::endl;
		for (size_t i = 0; i < dataSize; ++i)
		{
			uint32_t offset = plt->getXAxisSeries()->getOffset();
			uint32_t index = (offset + i < dataSize) ? offset + i : i - (dataSize - offset);
			csvFile << plt->getXAxisSeries()->getFirstElementCopy()[index] << ",";
			for (auto& [name, ser] : plt->getSeriesMap())
				csvFile << ser->buffer->getFirstElementCopy()[index] << ",";
			csvFile << std::endl;
		}
		csvFile.close();
	}

   private:
	std::shared_ptr<Plot> clonePlot(std::shared_ptr<Plot> source, const std::string& newName)
	{
		auto dst = plotHandler->addPlot(newName);
		dst->setType(source->getType());
		dst->setXAxisVariable(source->getXAxisVariable());
		dst->connectPoints = source->connectPoints;
		dst->secondaryWriteEnabled = source->secondaryWriteEnabled;
		dst->addressColumnEnabled = source->addressColumnEnabled;
		dst->highlightEnabled = source->highlightEnabled;
		dst->highlightCondition = source->highlightCondition;
		dst->highlightThreshold = source->highlightThreshold;
		dst->samplingRateLimit = source->samplingRateLimit;
		dst->xAutoFollow = source->xAutoFollow;
		dst->xShowLabel = source->xShowLabel;
		dst->cursorMode = source->cursorMode;
		dst->snapToSample = source->snapToSample;
		dst->yAutoFit = source->yAutoFit;
		dst->yAutoFitOnce = source->yAutoFitOnce;
		dst->yManualLimits = source->yManualLimits;
		dst->yManualMin = source->yManualMin;
		dst->yManualMax = source->yManualMax;
		for (auto& [name, ser] : source->getSeriesMap())
		{
			dst->addSeries(ser->var);
			auto newSer = dst->getSeries(name);
			if (newSer)
			{
				newSer->visible = ser->visible;
				newSer->format = ser->format;
			}
		}
		return dst;
	}

	void copyPlotToActiveGroup(std::shared_ptr<Plot> source)
	{
		uint32_t num = 0;
		std::string newName;
		do
			newName = source->getName() + " 副本" + (num == 0 ? "" : std::to_string(num));
		while (num++ < 10000 && plotHandler->checkIfPlotExists(newName));
		auto copy = clonePlot(source, newName);
		plotGroupHandler->getActiveGroup()->addPlot(copy);
	}

	void copyGroup(std::shared_ptr<PlotGroup> source)
	{
		uint32_t num = 0;
		std::string newName;
		do
			newName = source->getName() + " 副本" + (num == 0 ? "" : std::to_string(num));
		while (num++ < 10000 && plotGroupHandler->checkIfGroupExists(newName));
		auto dst = plotGroupHandler->addGroup(newName);
		dst->setAcquisitionType(source->getAcquisitionType());
		dst->setOverrideAcquisition(source->getOverrideAcquisition());
		dst->setOverrideSamplingFrequencyHz(source->getOverrideSamplingFrequencyHz());
		dst->setOverrideViewportWidthMs(source->getOverrideViewportWidthMs());
		dst->setTrigger(source->getTrigger());
		for (const auto& [plotName, elem] : *source)
		{
			uint32_t plotNum = 0;
			std::string copyName;
			do
				copyName = plotName + " 副本" + (plotNum == 0 ? "" : std::to_string(plotNum));
			while (plotNum++ < 10000 && plotHandler->checkIfPlotExists(copyName));
			auto plotCopy = clonePlot(elem.plot, copyName);
			dst->addPlot(plotCopy, elem.visibility);
		}
	}

	void openTriggerSettings(std::shared_ptr<PlotGroup> group)
	{
		triggerGroup = group;
		showTriggerSettings = true;
	}

	void drawTriggerSettingsModal()
	{
		if (showTriggerSettings)
			ImGui::OpenPopup("触发设置");

		const float scale = GuiHelper::contentScale;
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(640 * scale, 700 * scale));
		if (ImGui::BeginPopupModal("触发设置", &showTriggerSettings, 0))
		{
			std::shared_ptr<PlotGroup> group = triggerGroup ? triggerGroup : plotGroupHandler->getActiveGroup();
			if (!group)
			{
				ImGui::TextUnformatted("没有活动的采样组");
				ImGui::EndPopup();
				return;
			}
			Trigger::Settings& trig = group->getTrigger();

			const float buttonHeight = ImGui::GetFrameHeight();
			if (ImGui::BeginChild("##triggerScroll", ImVec2(-FLT_MIN, ImGui::GetContentRegionAvail().y - buttonHeight - ImGui::GetStyle().ItemSpacing.y * 2.0f), false))
			{
				GuiHelper::sectionHeader("触发配置");

				std::vector<std::string> sources;
				for (const auto& [plotName, elem] : *group)
				{
					if (!elem.visibility || !elem.plot || elem.plot->getType() != Plot::Type::CURVE)
						continue;
					for (const auto& [varName, ser] : elem.plot->getSeriesMap())
						if (std::find(sources.begin(), sources.end(), varName) == sources.end())
							sources.push_back(varName);
				}
				if (trig.source.empty() && !sources.empty())
					trig.source = sources.front();
				int sourceIndex = -1;
				for (size_t i = 0; i < sources.size(); i++)
					if (sources[i] == trig.source)
						sourceIndex = static_cast<int>(i);
				const float controlW = 220.0f * scale;

				auto inputDouble = [&](const char* label, const char* id, double* value)
				{
					GuiHelper::formRow(label);
					ImGui::SetNextItemWidth(controlW);
					ImGui::InputDouble(id, value, 0.0, 0.0, "%.6g");
				};

				if (GuiHelper::beginForm("##triggerForm", 160.0f))
				{
					GuiHelper::formRow("启用触发:");
					ImGui::Checkbox("##triggerEnable", &trig.enabled);
					ImGui::SameLine();
					ImGui::TextDisabled("关闭时开始自由运行，单次捕获一帧");

					GuiHelper::formRow("触发源:");
					if (sources.empty())
					{
						ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.25f, 1.0f), "请先把变量添加到本组的可见曲线图");
					}
					else
					{
						if (sourceIndex < 0)
							sourceIndex = 0;
						ImGui::SetNextItemWidth(controlW);
						if (ImGui::BeginCombo("##triggerSource", sources[sourceIndex].c_str()))
						{
							for (size_t i = 0; i < sources.size(); i++)
							{
								const bool selected = (static_cast<int>(i) == sourceIndex);
								if (ImGui::Selectable(sources[i].c_str(), selected))
									trig.source = sources[i];
								if (selected)
									ImGui::SetItemDefaultFocus();
							}
							ImGui::EndCombo();
						}
					}
					if (!trig.source.empty() && std::find(sources.begin(), sources.end(), trig.source) == sources.end())
						ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.25f, 1.0f), "当前触发源不在本组可见曲线图中");
					ImGui::TextDisabled("按变量后处理后的值在 PC 上判断，精确到一个采样点。");

					const char* triggerTypes[] = {"边沿", "窗口", "数值", "脉冲", "周期", "频率", "超时"};
					int triggerType = static_cast<int>(trig.type);
					GuiHelper::formRow("类型:");
					ImGui::SetNextItemWidth(controlW);
					if (ImGui::Combo("##triggerType", &triggerType, triggerTypes, IM_ARRAYSIZE(triggerTypes)))
						trig.type = static_cast<Trigger::Type>(triggerType);

					switch (trig.type)
					{
						case Trigger::Type::EDGE:
						{
							const char* edges[] = {"上升沿", "下降沿", "任意边沿"};
							int edge = static_cast<int>(trig.edge);
							GuiHelper::formRow("斜率:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerEdge", &edge, edges, IM_ARRAYSIZE(edges)))
								trig.edge = static_cast<Trigger::Edge>(edge);
							inputDouble("电平:", "##triggerLevel", &trig.level);
							inputDouble("迟滞:", "##triggerHysteresis", &trig.hysteresis);
							ImGui::SameLine();
							ImGui::HelpMarker("跨过后，触发源需要反向越过电平这么多才会重新计数下一次跨越。");
							break;
						}
						case Trigger::Type::WINDOW:
						{
							const char* modes[] = {"进入窗口", "离开窗口"};
							int mode = static_cast<int>(trig.windowMode);
							GuiHelper::formRow("模式:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerWindowMode", &mode, modes, IM_ARRAYSIZE(modes)))
								trig.windowMode = static_cast<Trigger::WindowMode>(mode);
							inputDouble("下限:", "##triggerLower", &trig.lower);
							inputDouble("上限:", "##triggerUpper", &trig.upper);
							break;
						}
						case Trigger::Type::VALUE:
						{
							const char* modes[] = {"变为", "离开", "发生变化"};
							int mode = static_cast<int>(trig.valueMode);
							GuiHelper::formRow("模式:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerValueMode", &mode, modes, IM_ARRAYSIZE(modes)))
								trig.valueMode = static_cast<Trigger::ValueMode>(mode);
							if (trig.valueMode != Trigger::ValueMode::CHANGES)
								inputDouble("数值:", "##triggerValue", &trig.value);
							break;
						}
						case Trigger::Type::PULSE:
						{
							const char* polarities[] = {"高脉冲", "低脉冲"};
							const char* modes[] = {"长于", "短于"};
							int polarity = static_cast<int>(trig.polarity);
							int mode = static_cast<int>(trig.pulseMode);
							GuiHelper::formRow("极性:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerPolarity", &polarity, polarities, IM_ARRAYSIZE(polarities)))
								trig.polarity = static_cast<Trigger::Polarity>(polarity);
							GuiHelper::formRow("条件:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerPulseMode", &mode, modes, IM_ARRAYSIZE(modes)))
								trig.pulseMode = static_cast<Trigger::PulseMode>(mode);
							inputDouble("电平:", "##triggerPulseLevel", &trig.level);
							inputDouble("宽度 [ms]:", "##triggerPulseWidth", &trig.pulseWidthMs);
							break;
						}
						case Trigger::Type::PERIOD:
						{
							const char* compares[] = {"大于", "小于"};
							int compare = static_cast<int>(trig.periodCompare);
							GuiHelper::formRow("条件:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerPeriodCompare", &compare, compares, IM_ARRAYSIZE(compares)))
								trig.periodCompare = static_cast<Trigger::Compare>(compare);
							inputDouble("电平:", "##triggerPeriodLevel", &trig.level);
							inputDouble("周期 [ms]:", "##triggerPeriodMs", &trig.periodMs);
							break;
						}
						case Trigger::Type::FREQUENCY:
						{
							const char* compares[] = {"大于", "小于"};
							int compare = static_cast<int>(trig.frequencyCompare);
							GuiHelper::formRow("条件:");
							ImGui::SetNextItemWidth(controlW);
							if (ImGui::Combo("##triggerFreqCompare", &compare, compares, IM_ARRAYSIZE(compares)))
								trig.frequencyCompare = static_cast<Trigger::Compare>(compare);
							inputDouble("电平:", "##triggerFreqLevel", &trig.level);
							inputDouble("频率 [Hz]:", "##triggerFreqHz", &trig.frequencyHz);
							break;
						}
						case Trigger::Type::TIMEOUT:
						{
							inputDouble("无跳变时间 [ms]:", "##triggerTimeoutMs", &trig.timeoutMs);
							break;
						}
					}

					GuiHelper::formRow("覆盖视口宽度:");
					bool overrideViewport = group->getOverrideAcquisition();
					if (ImGui::Checkbox("##triggerOverrideViewport", &overrideViewport))
						group->setOverrideAcquisition(overrideViewport);
					ImGui::SameLine();
					ImGui::TextDisabled("为本采样组使用独立视口宽度");

					double viewportMs = overrideViewport ? group->getOverrideViewportWidthMs() : double(viewerDataHandler->getSettings().viewportWidthMs);
					GuiHelper::formRow("视口宽度 [ms]:");
					ImGui::SetNextItemWidth(controlW);
					if (ImGui::InputDouble("##triggerViewportMs", &viewportMs, 0.0, 0.0, "%.0f"))
					{
						viewportMs = std::clamp(viewportMs, 1.0, 3600000.0);
						if (overrideViewport)
							group->setOverrideViewportWidthMs(viewportMs);
						else
						{
							auto settings = viewerDataHandler->getSettings();
							settings.viewportWidthMs = static_cast<uint32_t>(viewportMs);
							viewerDataHandler->setSettings(settings);
						}
					}
					ImGui::SameLine();
					ImGui::TextDisabled("触发窗口宽度");

					GuiHelper::formRow("触发位置 [%]:");
					float positionPercent = static_cast<float>(trig.positionPercent);
					ImGui::SetNextItemWidth(260 * scale);
					if (ImGui::SliderFloat("##triggerPosition", &positionPercent, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
						trig.positionPercent = positionPercent;
					ImGui::SameLine();
					ImGui::TextDisabled("视口中触发前所占比例");

					inputDouble("保持时间 [ms]:", "##triggerHoldoffMs", &trig.holdoffMs);

					GuiHelper::endForm();
				}
			}
			ImGui::EndChild();

			ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, ImGui::GetWindowSize().y - buttonHeight - ImGui::GetStyle().WindowPadding.y));
			if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				showTriggerSettings = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void drawMenuGroupPopup(const std::string& name, std::function<void()> onNewGroup, std::function<void()> onNewPlot, std::function<void(const std::string&)> onDelete, std::function<void(const std::string&)> onProperties, std::function<void(const std::string&)> onTrigger, std::function<void(const std::string&)> onCopy)
	{
		ImGui::PushID(name.c_str());
		if (ImGui::BeginPopupContextItem(name.c_str()))
		{
			if (ImGui::BeginMenu("新建"))
			{
				if (ImGui::MenuItem("采样组"))
					onNewGroup();

				if (ImGui::MenuItem("图表"))
					onNewPlot();

				ImGui::EndMenu();
			}

			if (ImGui::MenuItem("复制采样组"))
				onCopy(name);

			if (ImGui::MenuItem("触发设置…"))
				onTrigger(name);

			if (ImGui::MenuItem("删除采样组"))
				onDelete(name);

			if (ImGui::MenuItem("属性"))
				onProperties(name);

			ImGui::EndPopup();
		}
		ImGui::PopID();
	}

	void drawMenuPlotPopup(const std::string& name, std::function<void()> onNewPlot, std::function<void(const std::string&)> onDelete, std::function<void(const std::string&)> onProperties, std::function<void(const std::string&)> onCopy)
	{
		ImGui::PushID(name.c_str());
		if (ImGui::BeginPopupContextItem(name.c_str()))
		{
			if (ImGui::BeginMenu("新建"))
			{
				if (ImGui::MenuItem("图表"))
					onNewPlot();

				ImGui::EndMenu();
			}

			if (ImGui::MenuItem("复制图表"))
				onCopy(name);

			if (ImGui::MenuItem("删除图表"))
				onDelete(name);

			if (ImGui::MenuItem("属性"))
				onProperties(name);

			ImGui::EndPopup();
		}
		ImGui::PopID();
	}

   private:
	ViewerDataHandler* viewerDataHandler;
	PlotHandler* plotHandler;
	PlotGroupHandler* plotGroupHandler;
	VariableHandler* variableHandler;
	std::shared_ptr<PlotEditWindow> plotEditWindow;

	std::unique_ptr<GroupEditWindow> groupEditWindow;
	std::shared_ptr<PlotGroup> triggerGroup;
	bool showTriggerSettings = false;

	StatisticsWindow statisticsWindow;
	IFileHandler* fileHandler;
	spdlog::logger* logger;
};
