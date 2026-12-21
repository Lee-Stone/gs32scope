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
#include "Popup.hpp"
#include "ViewerDataHandler.hpp"

class PlotsTree
{
   public:
	PlotsTree(ViewerDataHandler* viewerDataHandler, PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, std::shared_ptr<PlotEditWindow> plotEditWindow, IFileHandler* fileHandler, spdlog::logger* logger, Popup& popup) : viewerDataHandler(viewerDataHandler), plotHandler(plotHandler), plotGroupHandler(plotGroupHandler), variableHandler(variableHandler), plotEditWindow(plotEditWindow), fileHandler(fileHandler), logger(logger), popup(popup)
	{
		groupEditWindow = std::make_unique<GroupEditWindow>(plotGroupHandler);
	}

	void addDroppedVariables(Plot& plot, const ImGuiPayload& payload)
	{
		auto& selection = **static_cast<std::set<std::string>**>(payload.Data);
		bool rejected = false;
		for (const auto& name : selection)
		{
			if (!variableHandler->contains(name))
				continue;
			auto variable = variableHandler->getVariable(name);
			if (plot.acceptsSeries(*variable))
				plot.addSeries(variable.get());
			else
				rejected = true;
		}
		selection.clear();
		if (rejected)
			popup.show("提示", "请导入数组变量", 2.0f);
	}

	void draw(float totalHeight = -1.0f)
	{
		if (auto confirmed = plotEditWindow->takeConfirmedPlot())
			selectedPlot = confirmed->getName();
		if (plotGroupHandler->getGroupCount() == 0)
		{
			auto group = plotGroupHandler->addDefaultGroup();
			if (plotHandler->getPlotsCount() == 0)
				group->addPlot(plotHandler->addPlot(plotHandler->nextPlotName()));
		}

		const float scale = GuiHelper::contentScale;
		const float frameH = ImGui::GetFrameHeight();
		if (totalHeight <= 0.0f)
			totalHeight = ImGui::GetContentRegionAvail().y;
		const float availWidth = ImGui::GetContentRegionAvail().x;
		const bool compact = availWidth < 405.0f * scale;
		if (compact)
		{
			if (ImGui::RadioButton("采样组", !showPlotControls))
				showPlotControls = false;
			ImGui::SameLine();
			if (ImGui::RadioButton("组件设置", showPlotControls))
				showPlotControls = true;
			totalHeight = std::max(1.0f, totalHeight - ImGui::GetFrameHeightWithSpacing());
		}
		groupEditWindow->draw();
		drawTriggerSettingsModal();
		const float leftW = compact ? availWidth : std::min(availWidth * 0.455f, availWidth - 250.0f * scale);

		if (!compact || !showPlotControls)
		{
			ImGui::BeginChild("left pane", ImVec2(leftW, totalHeight), true);
			ImGuiTreeNodeFlags base_flags = ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_OpenOnDoubleClick |
											ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
			std::optional<std::string> groupNameToDelete;

			for (auto& [name, group] : *plotGroupHandler)
			{
				std::optional<std::string> plotNameToDelete;
				ImGuiTreeNodeFlags node_flags = base_flags;
				if (plotGroupHandler->getActiveGroup() == group)
					node_flags |= ImGuiTreeNodeFlags_Selected;

				ImGui::SetNextItemOpen(false, ImGuiCond_Once);
				bool state = ImGui::TreeNodeEx(group->getName().c_str(), node_flags);

				if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right))
					plotGroupHandler->setActiveGroup(name);

				drawMenuGroupPopup(name, group,
								   [&]()
								   { groupEditWindow->openNew(); },
								   [&](std::string name)
								   { groupNameToDelete = name; },
								   [&](std::string name)
								   { groupEditWindow->openEdit(plotGroupHandler->getGroup(name)); },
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
							const std::string selection(static_cast<const char*>(payload->Data));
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
							plotGroupHandler->setActiveGroup(group->getName());
							selectedPlot = name;
							if (ImGui::IsMouseDoubleClicked(0))
								plotEditWindow->openEdit(plot);
						}

						drawMenuPlotPopup(name, group,
										  [&](std::string name)
										  { plotNameToDelete = name; },
										  [&](std::string name)
										  { plotEditWindow->openEdit(plot); },
										  [&](std::string name)
										  { copyPlotToActiveGroup(plot); });

						if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
						{
							ImGui::SetDragDropPayload("PLOT", name.c_str(), name.size() + 1);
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
			ImGui::EndChild();
			if (compact)
				return;
			ImGui::SameLine();
		}

		auto active = plotGroupHandler->getActiveGroup();
		if (!active->hasPlot(selectedPlot))
		{
			if (active->begin() == active->end())
			{
				if (ImGui::Button("添加组件##emptyGroup"))
					ImGui::OpenPopup("##newPlotType");
				if (ImGui::BeginPopup("##newPlotType"))
				{
					drawNewPlotTypes(active);
					ImGui::EndPopup();
				}
				return;
			}
			selectedPlot = active->begin()->first;
		}
		std::shared_ptr<Plot> plt = plotHandler->getPlot(selectedPlot);
		ImGui::BeginChild("##plotControls", ImVec2(0, totalHeight), false);
		ImGui::PushID(plt->getName().c_str());
		const float rightStartY = ImGui::GetCursorPosY();

		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f * scale, 2.0f * scale));
		if (GuiHelper::beginForm("##plotPanelForm", 90.0f))
		{
			GuiHelper::formRow("游标:");
			const bool canUseCursors = plt->supportsCursors();
			bool cursorsEnabled = canUseCursors && plt->cursorsEnabled;
			ImGui::BeginDisabled(!canUseCursors);
			if (ImGui::Checkbox("##enableCursors", &cursorsEnabled))
			{
				plt->cursorsEnabled = cursorsEnabled;
				plt->cursorX = {};
				plt->cursorY = {};
				plt->cursorViewportStart.reset();
			}
			if (cursorsEnabled)
			{
				ImGui::SameLine();
				const float iconWidth = ImGui::GetFrameHeight();
				ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - iconWidth - ImGui::GetStyle().ItemSpacing.x));
				const char* modes[] = {"X", "Y", "X+Y"};
				int mode = static_cast<int>(plt->cursorMode);
				if (ImGui::Combo("##cursorMode", &mode, modes, IM_ARRAYSIZE(modes)))
				{
					plt->cursorMode = static_cast<Plot::CursorMode>(mode);
					// Initialize newly shown cursors in the current viewport.
					if (plt->cursorMode == Plot::CursorMode::X_ONLY)
						plt->cursorY = {};
					else if (plt->cursorMode == Plot::CursorMode::Y_ONLY)
						plt->cursorX = {};
				}
				ImGui::SameLine();
				const bool snap = plt->snapToSample;
				ImGui::BeginDisabled(plt->cursorMode == Plot::CursorMode::Y_ONLY);
				if (snap)
					ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrabActive));
				if (GuiHelper::iconButton("##snap", 0xf076))
					plt->snapToSample = !snap;
				if (snap)
					ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("吸附到最近的采样点");
				ImGui::EndDisabled();
			}
			ImGui::EndDisabled();
			GuiHelper::formRow("统计:");
			statisticsWindow.drawAnalog(plt);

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
				ImGui::BeginDisabled(!plt->getArrayDisplay() && !ser->var->getIsCurrentlySampled() && viewerDataHandler->getState() == DataHandlerBase::State::RUN);
				ImGui::PushID(name.c_str());
				ImGui::Checkbox("##seriesVisible", &ser->visible);
				ImGui::PopID();
				ImGui::SameLine();
				ImGui::PushID(name.c_str());
				ImGui::ColorEdit4("##seriesColor", &ser->var->getColor().r, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
				ImGui::SameLine();
				if (!ser->var->getIsFound())
					ImGui::PushStyleColor(ImGuiCol_Text, GuiHelper::errorTextColor());
				ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_SpanAvailWidth);
				if (!ser->var->getIsFound())
					ImGui::PopStyleColor();
				if (ImGui::BeginPopupContextItem("##seriesCtx"))
				{
					if (ImGui::MenuItem("删除"))
						seriesNameToDelete = name;
					if (ImGui::MenuItem("属性"))
						plotEditWindow->openEdit(plt);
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
				addDroppedVariables(*plt, *payload);
			ImGui::EndDragDropTarget();
		}
		ImGui::PopID();

		if (ImGui::Button("导出变量为 CSV", ImVec2(-FLT_MIN, exportH)))
			exportPlotToCSV(plt);

		ImGui::PopID();
		ImGui::EndChild();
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
		if (plt->getArrayDisplay())
		{
			std::vector<std::shared_ptr<const std::vector<double>>> arrays;
			size_t maximumLength = 0;
			csvFile << "index";
			for (const auto& [name, series] : plt->getSeriesMap())
			{
				auto snapshot = series->arrayValues.load();
				if (snapshot)
					maximumLength = std::max(maximumLength, snapshot->size());
				arrays.push_back(std::move(snapshot));
				csvFile << ',' << name;
			}
			csvFile << '\n';
			for (size_t index = 0; index < maximumLength; ++index)
			{
				csvFile << index;
				for (const auto& snapshot : arrays)
				{
					csvFile << ',';
					if (snapshot && index < snapshot->size())
						csvFile << (*snapshot)[index];
				}
				csvFile << '\n';
			}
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
		dst->setArrayDisplay(source->getArrayDisplay());
		dst->setXAxisVariable(source->getXAxisVariable());
		dst->connectPoints = source->connectPoints;
		dst->secondaryWriteEnabled = source->secondaryWriteEnabled;
		dst->addressColumnEnabled = source->addressColumnEnabled;
		dst->highlightEnabled = source->highlightEnabled;
		dst->highlightCondition = source->highlightCondition;
		dst->highlightThreshold = source->highlightThreshold;
		dst->samplingRateLimit = source->samplingRateLimit;
		dst->xAutoFollow = source->xAutoFollow;
		dst->xAutoFit = source->xAutoFit;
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
			if (!dst->addSeries(ser->var))
				continue;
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

		if (GuiHelper::beginSettingsDialog("触发设置", &showTriggerSettings, 520))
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
			const float controlWidth = -GuiHelper::formHintWidth();

			auto inputDouble = [&](const char* label, const char* id, double* value)
			{
				GuiHelper::formRow(label);
				ImGui::SetNextItemWidth(controlWidth);
				ImGui::InputDouble(id, value, 0.0, 0.0, "%.6g");
			};

			if (GuiHelper::beginForm("##triggerForm", 160.0f))
			{
				GuiHelper::formRow("启用触发:");
				ImGui::Checkbox("##triggerEnable", &trig.enabled);
				ImGui::SameLine();
				ImGui::HelpMarker("关闭时“开始”自由运行，“单次”捕获一帧。");

				GuiHelper::formRow("触发源:");
				const char* sourceLabel = sourceIndex >= 0 ? sources[sourceIndex].c_str() :
					(sources.empty() ? "没有可用变量" : "请选择触发源");
				ImGui::BeginDisabled(sources.empty());
				ImGui::SetNextItemWidth(controlWidth);
				if (ImGui::BeginCombo("##triggerSource", sourceLabel))
				{
					for (size_t i = 0; i < sources.size(); ++i)
					{
						const bool selected = static_cast<int>(i) == sourceIndex;
						if (ImGui::Selectable(sources[i].c_str(), selected))
							trig.source = sources[i];
						if (selected)
							ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::HelpMarker(sources.empty() ?
					"请先把变量添加到本组的可见曲线组件。" :
					"按变量后处理后的值判断触发，精确到一个采样点。");

				const char* triggerTypes[] = {"边沿", "窗口", "数值", "脉冲", "周期", "频率", "超时"};
				int triggerType = static_cast<int>(trig.type);
				GuiHelper::formRow("类型:");
				ImGui::SetNextItemWidth(controlWidth);
				if (ImGui::Combo("##triggerType", &triggerType, triggerTypes, IM_ARRAYSIZE(triggerTypes)))
					trig.type = static_cast<Trigger::Type>(triggerType);

				switch (trig.type)
				{
					case Trigger::Type::EDGE:
					{
						const char* edges[] = {"上升沿", "下降沿", "任意边沿"};
						int edge = static_cast<int>(trig.edge);
						GuiHelper::formRow("边沿:");
						ImGui::SetNextItemWidth(controlWidth);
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
						ImGui::SetNextItemWidth(controlWidth);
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
						ImGui::SetNextItemWidth(controlWidth);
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
						ImGui::SetNextItemWidth(controlWidth);
						if (ImGui::Combo("##triggerPolarity", &polarity, polarities, IM_ARRAYSIZE(polarities)))
							trig.polarity = static_cast<Trigger::Polarity>(polarity);
						GuiHelper::formRow("条件:");
						ImGui::SetNextItemWidth(controlWidth);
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
						ImGui::SetNextItemWidth(controlWidth);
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
						ImGui::SetNextItemWidth(controlWidth);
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
				ImGui::HelpMarker("启用后，本采样组使用独立的视口宽度。");

				double viewportMs = overrideViewport ? group->getOverrideViewportWidthMs() : double(viewerDataHandler->getSettings().viewportWidthMs);
				GuiHelper::formRow("视口宽度 [ms]:");
				ImGui::SetNextItemWidth(controlWidth);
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
				ImGui::HelpMarker("触发窗口宽度（毫秒）。");

				GuiHelper::formRow("触发位置 [%]:");
				float positionPercent = static_cast<float>(trig.positionPercent);
				ImGui::SetNextItemWidth(controlWidth);
				if (ImGui::SliderFloat("##triggerPosition", &positionPercent, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
					trig.positionPercent = positionPercent;
				ImGui::SameLine();
				ImGui::HelpMarker("视口中触发前所占比例。");

				inputDouble("保持时间 [ms]:", "##triggerHoldoffMs", &trig.holdoffMs);

				GuiHelper::endForm();
			}

			ImGui::Separator();
			if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				showTriggerSettings = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void drawNewPlotTypes(const std::shared_ptr<PlotGroup>& group)
	{
		for (const auto type : Plot::types)
			if (ImGui::MenuItem(Plot::typeLabel(type)))
				plotEditWindow->openNew(group, type);
	}

	void drawMenuGroupPopup(const std::string& name, const std::shared_ptr<PlotGroup>& group, std::function<void()> onNewGroup, std::function<void(const std::string&)> onDelete, std::function<void(const std::string&)> onProperties, std::function<void(const std::string&)> onTrigger, std::function<void(const std::string&)> onCopy)
	{
		ImGui::PushID(name.c_str());
		if (ImGui::BeginPopupContextItem(name.c_str()))
		{
			if (ImGui::MenuItem("新建采样组"))
				onNewGroup();

			if (ImGui::BeginMenu("新建组件"))
			{
				drawNewPlotTypes(group);
				ImGui::EndMenu();
			}

			if (ImGui::MenuItem("复制采样组"))
				onCopy(name);

			if (ImGui::MenuItem("触发设置"))
				onTrigger(name);

			if (ImGui::MenuItem("删除采样组"))
				onDelete(name);

			if (ImGui::MenuItem("属性"))
				onProperties(name);

			ImGui::EndPopup();
		}
		ImGui::PopID();
	}

	void drawMenuPlotPopup(const std::string& name, const std::shared_ptr<PlotGroup>& group, std::function<void(const std::string&)> onDelete, std::function<void(const std::string&)> onProperties, std::function<void(const std::string&)> onCopy)
	{
		ImGui::PushID(name.c_str());
		if (ImGui::BeginPopupContextItem(name.c_str()))
		{
			if (ImGui::BeginMenu("新建组件"))
			{
				drawNewPlotTypes(group);
				ImGui::EndMenu();
			}

			if (ImGui::MenuItem("复制组件"))
				onCopy(name);

			if (ImGui::MenuItem("删除组件"))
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
	std::string selectedPlot;
	std::shared_ptr<PlotGroup> triggerGroup;
	bool showTriggerSettings = false;
	bool showPlotControls = false;

	StatisticsWindow statisticsWindow;
	IFileHandler* fileHandler;
	spdlog::logger* logger;
	Popup& popup;
};
