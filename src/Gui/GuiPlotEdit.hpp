#ifndef _GUI_PLOTEDIT_HPP
#define _GUI_PLOTEDIT_HPP

#include "GuiHelper.hpp"
#include "GuiSelectVariable.hpp"
#include "Plot.hpp"
#include "PlotGroupHandler.hpp"
#include "Popup.hpp"
#include "imgui.h"

class PlotEditWindow
{
   public:
	PlotEditWindow(PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler) : plotHandler(plotHandler), plotGroupHandler(plotGroupHandler), variableHandler(variableHandler)
	{
		selectVariableWindow = std::make_unique<SelectVariableWindow>(variableHandler, &selection, 1);
	}

	void draw()
	{
		if (showPlotEditWindow)
			ImGui::OpenPopup("编辑图表");

		const float scale = GuiHelper::contentScale;
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(720 * scale, 680 * scale));
		if (ImGui::BeginPopupModal("编辑图表", &showPlotEditWindow, 0))
		{
			const float buttonHeight = ImGui::GetFrameHeight();
			if (ImGui::BeginChild("##plotEditScroll", ImVec2(-FLT_MIN, ImGui::GetContentRegionAvail().y - buttonHeight - ImGui::GetStyle().ItemSpacing.y * 2.0f), false))
			{
				drawPlotEditSettings();
			}
			ImGui::EndChild();

			ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, ImGui::GetWindowSize().y - buttonHeight - ImGui::GetStyle().WindowPadding.y));
			if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				showPlotEditWindow = false;
				ImGui::CloseCurrentPopup();
			}

			popup.handle();
			selectVariableWindow->draw();
			ImGui::EndPopup();
		}
	}

	void setPlotToEdit(std::shared_ptr<Plot> plot)
	{
		editedPlot = plot;
	}

	void setShowPlotEditWindowState(bool state)
	{
		if (showPlotEditWindow != state)
			stateChanged = true;
		showPlotEditWindow = state;
	}

	void drawPlotEditSettings()
	{
		if (editedPlot == nullptr)
			return;

		const float scale = GuiHelper::contentScale;
		std::string name = editedPlot->getName();

		GuiHelper::sectionHeader("图表");
		if (GuiHelper::beginForm("##plotForm", 140.0f))
		{
			GuiHelper::formRow("名称:");
			if (stateChanged)
			{
				ImGui::SetKeyboardFocusHere(0);
				stateChanged = false;
			}
			ImGui::SetNextItemWidth(320 * scale);
			ImGui::InputText("##name", &name, ImGuiInputTextFlags_None, NULL, NULL);
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				if (!name.empty() && !plotHandler->checkIfPlotExists(name))
				{
					std::string oldName = editedPlot->getName();
					plotHandler->renamePlot(oldName, name);
					plotGroupHandler->renamePlotInAllGroups(oldName, name);
				}
				else
					popup.show("错误", name.empty() ? "名称不能为空！" : "图表已存在！", 1.5f);
			}

			const char* plotTypes[] = {"曲线", "柱状图", "表格", "XY 图"};
			int32_t typeCombo = static_cast<int32_t>(editedPlot->getType());
			GuiHelper::formRow("类型:");
			ImGui::SetNextItemWidth(180 * scale);
			if (ImGui::Combo("##combo", &typeCombo, plotTypes, IM_ARRAYSIZE(plotTypes)))
				editedPlot->setType(static_cast<Plot::Type>(typeCombo));

			if (editedPlot->getType() == Plot::Type::XY)
			{
				GuiHelper::formRow("X 轴变量:");
				std::string selectedVariable = "";
				if (selection.empty())
					selectedVariable = editedPlot->getXAxisVariable() ? editedPlot->getXAxisVariable()->getName() : "";
				else
					selectedVariable = *selection.begin();

				const float btnW = 78 * scale;
				const float spacing = ImGui::GetStyle().ItemSpacing.x;
				ImGui::SetNextItemWidth(std::max(120 * scale, ImGui::GetContentRegionAvail().x - btnW - spacing));
				ImGui::InputText("##xAxisVar", &selectedVariable, 0, NULL, NULL);
				if (variableHandler->contains(selectedVariable))
					editedPlot->setXAxisVariable(variableHandler->getVariable(selectedVariable).get());
				ImGui::SameLine();
				if (ImGui::Button("选择…##xAxis", ImVec2(btnW, 0)))
					selectVariableWindow->setShowState(true);
				if (!selectedVariable.empty() && !variableHandler->contains(selectedVariable))
					ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "未找到变量");

				GuiHelper::formRow("连接数据点:");
				ImGui::Checkbox("##connectPoints", &editedPlot->connectPoints);
				ImGui::SameLine();
				ImGui::TextDisabled("取消勾选则只绘制散点");
			}

			endFormSafely();
		}

		if (editedPlot->getType() == Plot::Type::TABLE)
		{
			GuiHelper::sectionHeader("表格选项");
			if (GuiHelper::beginForm("##plotTableForm", 140.0f))
			{
				GuiHelper::formRow("备用写入列:");
				ImGui::Checkbox("##secondaryWriteEnabled", &editedPlot->secondaryWriteEnabled);
				ImGui::SameLine();
				ImGui::HelpMarker("显示第二列写入输入框，便于在两个值之间快速切换，例如调参时使用。");

				GuiHelper::formRow("显示地址列:");
				ImGui::Checkbox("##addressColumnEnabled", &editedPlot->addressColumnEnabled);
				ImGui::SameLine();
				ImGui::HelpMarker("在表格中显示变量地址列。");

				GuiHelper::endForm();
			}
		}

		GuiHelper::sectionHeader("刷新与高亮");
		if (GuiHelper::beginForm("##plotRefreshForm", 140.0f))
		{
			GuiHelper::formRow("采样率限制:");
			const char* rateLimits[] = {"最大", "1 Hz", "10 Hz", "100 Hz", "1 kHz"};
			const uint32_t rateValues[] = {0, 1, 10, 100, 1000};
			int rateIndex = 0;
			for (int i = 0; i < IM_ARRAYSIZE(rateValues); i++)
				if (editedPlot->samplingRateLimit == rateValues[i])
					rateIndex = i;
			ImGui::SetNextItemWidth(160 * scale);
			if (ImGui::Combo("##samplingRateLimit", &rateIndex, rateLimits, IM_ARRAYSIZE(rateLimits)))
				editedPlot->samplingRateLimit = rateValues[rateIndex];
			ImGui::SameLine();
			ImGui::HelpMarker("限制该图表变量的采样率（与最大采样率同步）。非“最大”采样的变量不会写入日志。");

			if (editedPlot->getType() == Plot::Type::TABLE)
			{
				GuiHelper::formRow("条件高亮:");
				ImGui::Checkbox("##highlightEnabled", &editedPlot->highlightEnabled);
				ImGui::SameLine();
				ImGui::TextDisabled("读取值满足条件时高亮为红色");

				ImGui::BeginDisabled(!editedPlot->highlightEnabled);
				const char* conditions[] = {"大于", "小于", "等于", "不等于", "大于等于", "小于等于"};
				int conditionIndex = static_cast<int>(editedPlot->highlightCondition);
				GuiHelper::formRow("条件:");
				ImGui::SetNextItemWidth(160 * scale);
				if (ImGui::Combo("##highlightCondition", &conditionIndex, conditions, IM_ARRAYSIZE(conditions)))
					editedPlot->highlightCondition = static_cast<Plot::HighlightCondition>(conditionIndex);

				GuiHelper::formRow("阈值:");
				ImGui::SetNextItemWidth(160 * scale);
				ImGui::InputDouble("##highlightThreshold", &editedPlot->highlightThreshold, 0.0, 0.0, "%.6g");
				ImGui::EndDisabled();
			}
			GuiHelper::endForm();
		}

		GuiHelper::sectionHeader("坐标轴与游标");
		if (GuiHelper::beginForm("##plotAxisForm", 140.0f))
		{
			GuiHelper::formRow("X 轴自动跟随:");
			ImGui::Checkbox("##xAutoFollow", &editedPlot->xAutoFollow);
			ImGui::SameLine();
			ImGui::TextDisabled("取消后可在采样中自由缩放/平移");

			GuiHelper::formRow("显示 X 轴标签:");
			ImGui::Checkbox("##xShowLabel", &editedPlot->xShowLabel);

			GuiHelper::formRow("Y 轴自动适应:");
			ImGui::Checkbox("##yAutoFit", &editedPlot->yAutoFit);

			GuiHelper::formRow("手动 Y 范围:");
			ImGui::Checkbox("##yManualLimits", &editedPlot->yManualLimits);

			ImGui::BeginDisabled(!editedPlot->yManualLimits);
			GuiHelper::formRow("Y 最小值:");
			ImGui::SetNextItemWidth(160 * scale);
			ImGui::InputDouble("##yMin", &editedPlot->yManualMin, 0.0, 0.0, "%.6g");
			GuiHelper::formRow("Y 最大值:");
			ImGui::SetNextItemWidth(160 * scale);
			ImGui::InputDouble("##yMax", &editedPlot->yManualMax, 0.0, 0.0, "%.6g");
			ImGui::EndDisabled();

			GuiHelper::formRow("游标模式:");
			const char* cursorModes[] = {"X 游标", "Y 游标", "X + Y 游标"};
			int cursorMode = static_cast<int>(editedPlot->cursorMode);
			ImGui::SetNextItemWidth(160 * scale);
			if (ImGui::Combo("##cursorMode", &cursorMode, cursorModes, IM_ARRAYSIZE(cursorModes)))
				editedPlot->cursorMode = static_cast<Plot::CursorMode>(cursorMode);

			GuiHelper::formRow("吸附采样点:");
			ImGui::Checkbox("##snapToSample", &editedPlot->snapToSample);
			ImGui::SameLine();
			ImGui::TextDisabled("X 游标只落在采样时间点上");

			GuiHelper::endForm();
		}
	}

   private:
	void endFormSafely() { GuiHelper::endForm(); }

	bool showPlotEditWindow = false;
	bool stateChanged = false;

	std::shared_ptr<Plot> editedPlot = nullptr;

	PlotHandler* plotHandler;
	PlotGroupHandler* plotGroupHandler;
	VariableHandler* variableHandler;

	Popup popup;

	std::set<std::string> selection;
	std::unique_ptr<SelectVariableWindow> selectVariableWindow;
};

#endif
