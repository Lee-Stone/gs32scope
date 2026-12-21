#ifndef _GUI_PLOTEDIT_HPP
#define _GUI_PLOTEDIT_HPP

#include <algorithm>
#include <utility>

#include "GuiHelper.hpp"
#include "GuiSelectVariable.hpp"
#include "PlotGroupHandler.hpp"
#include "PlotHandler.hpp"
#include "imgui.h"

class PlotEditWindow
{
   public:
	PlotEditWindow(PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler, std::mutex& dataMutex)
		: plotHandler(plotHandler), plotGroupHandler(plotGroupHandler), variableHandler(variableHandler), dataMutex(dataMutex), variablePicker(variableHandler, &selection, 1)
	{
	}

	void openNew(const std::shared_ptr<PlotGroup>& group, Plot::Type type)
	{
		editedPlot.reset();
		targetGroup = group;
		draft = {};
		draft.type = type;
		draft.name = automaticName = plotHandler->nextPlotName(type);
		open();
	}

	void openEdit(std::shared_ptr<Plot> plot)
	{
		editedPlot = plot;
		targetGroup.reset();
		automaticName.clear();
		draft.name = plot->getName();
		draft.type = plot->getType();
		draft.samplingRateLimit = plot->samplingRateLimit;
		draft.highlightEnabled = plot->highlightEnabled;
		draft.highlightCondition = plot->highlightCondition;
		draft.highlightThreshold = plot->highlightThreshold;
		draft.secondaryWriteEnabled = plot->secondaryWriteEnabled;
		draft.addressColumnEnabled = plot->addressColumnEnabled;
		draft.connectPoints = plot->connectPoints;
		draft.arrayDisplay = plot->getArrayDisplay();
		draft.xAxisVariable = plot->getXAxisVariable() ? plot->getXAxisVariable()->getName() : "";
		open();
	}

	std::shared_ptr<Plot> takeConfirmedPlot()
	{
		return std::exchange(confirmedPlot, {});
	}

	void draw()
	{
		if (!visible)
			return;

		const char* title = editedPlot ? "编辑组件" : "新建组件";
		if (focusName)
			ImGui::OpenPopup(title);
		if (GuiHelper::beginSettingsDialog(title, &visible, 460))
		{
			if (!selection.empty())
			{
				draft.xAxisVariable = *selection.begin();
				selection.clear();
				error = nullptr;
			}
			drawSettings();

			if (error)
				ImGui::TextColored(GuiHelper::errorTextColor(), "%s", error);
			ImGui::Separator();
			const bool confirm = ImGui::Button("完成", ImVec2(-FLT_MIN, ImGui::GetFrameHeight()));
			const bool cancel = ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape);
			if (cancel || (confirm && commit()))
			{
				visible = false;
				ImGui::CloseCurrentPopup();
			}

			variablePicker.draw();
			ImGui::EndPopup();
		}
		if (!visible)
		{
			editedPlot.reset();
			targetGroup.reset();
		}
	}

   private:
	struct Settings
	{
		std::string name;
		Plot::Type type = Plot::Type::CURVE;
		uint32_t samplingRateLimit = 0;
		bool highlightEnabled = false;
		Plot::HighlightCondition highlightCondition = Plot::HighlightCondition::ABOVE;
		double highlightThreshold = 0.0;
		bool secondaryWriteEnabled = false;
		bool addressColumnEnabled = false;
		bool connectPoints = true;
		bool arrayDisplay = false;
		std::string xAxisVariable;
	};

	void open()
	{
		selection.clear();
		variablePicker.setShowState(false);
		error = nullptr;
		visible = focusName = true;
	}

	bool commit()
	{
		std::lock_guard lock(dataMutex);
		auto group = targetGroup.lock();
		auto plot = editedPlot;
		const std::string oldName = plot ? plot->getName() : "";
		if (plot && (!plotHandler->checkIfPlotExists(oldName) || plotHandler->getPlot(oldName) != plot))
			error = "组件已被删除";
		else if (!plot && (!group || !plotGroupHandler->checkIfGroupExists(group->getName()) ||
						   plotGroupHandler->getGroup(group->getName()) != group))
			error = "采样组已被删除";
		else if (draft.name.empty())
			error = "名称不能为空";
		else if (draft.name != oldName && plotHandler->checkIfPlotExists(draft.name))
			error = "组件名称已存在";
		else if (draft.type == Plot::Type::XY && !draft.arrayDisplay && !draft.xAxisVariable.empty() && !variableHandler->contains(draft.xAxisVariable))
			error = "未找到 X 轴变量";
		else
			error = nullptr;
		if (error)
			return false;

		if (!plot)
			plot = plotHandler->addPlot(draft.name);
		else if (draft.name != oldName)
		{
			plotHandler->renamePlot(oldName, draft.name);
			plotGroupHandler->renamePlotInAllGroups(oldName, draft.name);
		}

		plot->setType(draft.type);
		plot->setArrayDisplay(draft.arrayDisplay);
		plot->samplingRateLimit = draft.samplingRateLimit;
		plot->highlightEnabled = draft.highlightEnabled;
		plot->highlightCondition = draft.highlightCondition;
		plot->highlightThreshold = draft.highlightThreshold;
		plot->secondaryWriteEnabled = draft.secondaryWriteEnabled;
		plot->addressColumnEnabled = draft.addressColumnEnabled;
		plot->connectPoints = draft.connectPoints;
		if (draft.type == Plot::Type::XY && !draft.arrayDisplay)
			plot->setXAxisVariable(draft.xAxisVariable.empty() ? nullptr : variableHandler->getVariable(draft.xAxisVariable).get());

		if (group)
		{
			group->addPlot(plot);
			plotGroupHandler->setActiveGroup(group->getName());
		}
		confirmedPlot = plot;
		return true;
	}

	void drawSettings()
	{
		if (!GuiHelper::beginForm("##plotForm", 137))
			return;

		const float controlWidth = -GuiHelper::formHintWidth();
		GuiHelper::formRow("名称:");
		if (focusName)
		{
			ImGui::SetKeyboardFocusHere();
			focusName = false;
		}
		ImGui::SetNextItemWidth(controlWidth);
		if (ImGui::InputText("##name", &draft.name, ImGuiInputTextFlags_AutoSelectAll, nullptr, nullptr))
			error = nullptr;

		GuiHelper::formRow("类型:");
		ImGui::SetNextItemWidth(controlWidth);
		if (ImGui::BeginCombo("##type", Plot::typeLabel(draft.type)))
		{
			for (const auto type : Plot::types)
			{
				const bool selected = type == draft.type;
				if (ImGui::Selectable(Plot::typeLabel(type), selected) && !selected)
				{
					draft.type = type;
					if (!editedPlot && draft.name == automaticName)
						draft.name = automaticName = plotHandler->nextPlotName(type);
					error = nullptr;
				}
				if (selected)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		GuiHelper::formRow("采样率限制:");
		const char* rateLimits[] = {"最大", "1 Hz", "10 Hz", "100 Hz", "1 kHz"};
		const uint32_t rateValues[] = {0, 1, 10, 100, 1000};
		int rateIndex = 0;
		for (int i = 0; i < IM_ARRAYSIZE(rateValues); ++i)
			if (draft.samplingRateLimit == rateValues[i])
				rateIndex = i;
		ImGui::SetNextItemWidth(controlWidth);
		if (ImGui::Combo("##samplingRateLimit", &rateIndex, rateLimits, IM_ARRAYSIZE(rateLimits)))
			draft.samplingRateLimit = rateValues[rateIndex];
		ImGui::SameLine();
		ImGui::HelpMarker("限制该组件变量的采样率，非“最大”采样的变量不写入日志。");

		if (draft.type == Plot::Type::TABLE)
		{
			GuiHelper::formRow("条件高亮:");
			ImGui::Checkbox("##highlightEnabled", &draft.highlightEnabled);

			ImGui::BeginDisabled(!draft.highlightEnabled);
			const char* conditions[] = {"大于", "小于", "等于", "不等于", "大于等于", "小于等于"};
			int condition = static_cast<int>(draft.highlightCondition);
			GuiHelper::formRow("条件:");
			ImGui::SetNextItemWidth(controlWidth);
			if (ImGui::Combo("##highlightCondition", &condition, conditions, IM_ARRAYSIZE(conditions)))
				draft.highlightCondition = static_cast<Plot::HighlightCondition>(condition);

			GuiHelper::formRow("阈值:");
			ImGui::SetNextItemWidth(controlWidth);
			ImGui::InputDouble("##highlightThreshold", &draft.highlightThreshold, 0.0, 0.0, "%.6g");
			ImGui::EndDisabled();

			GuiHelper::formRow("备用写入列:");
			ImGui::Checkbox("##secondaryWrite", &draft.secondaryWriteEnabled);
			GuiHelper::formRow("显示地址列:");
			ImGui::Checkbox("##addressColumn", &draft.addressColumnEnabled);
		}
		else if (draft.type == Plot::Type::XY)
		{
			ImGui::BeginDisabled(draft.arrayDisplay);
			GuiHelper::formRow("X 轴变量:");
			const float buttonWidth = 60.0f * GuiHelper::contentScale;
			const float spacing = ImGui::GetStyle().ItemSpacing.x;
			ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - buttonWidth - spacing + controlWidth));
			if (ImGui::InputText("##xAxisVar", &draft.xAxisVariable, 0, nullptr, nullptr))
				error = nullptr;
			ImGui::SameLine();
			if (ImGui::Button("选择##xAxis", ImVec2(buttonWidth, 0)))
				variablePicker.setShowState(true);
			ImGui::EndDisabled();

			GuiHelper::formRow("数组显示:");
			ImGui::Checkbox("##arrayDisplay", &draft.arrayDisplay);
			ImGui::SameLine();
			ImGui::HelpMarker("勾选后清空原有变量，只能导入数组变量，X轴为数组下标，Y轴为数组元素值，仅重启连续采样或单次采样时更新");

			GuiHelper::formRow("连接数据点:");
			ImGui::Checkbox("##connectPoints", &draft.connectPoints);
		}
		GuiHelper::endForm();
	}

	PlotHandler* plotHandler;
	PlotGroupHandler* plotGroupHandler;
	VariableHandler* variableHandler;
	std::mutex& dataMutex;

	Settings draft;
	std::string automaticName;
	std::shared_ptr<Plot> editedPlot, confirmedPlot;
	std::weak_ptr<PlotGroup> targetGroup;
	const char* error = nullptr;
	bool visible = false;
	bool focusName = false;

	std::set<std::string> selection;
	SelectVariableWindow variablePicker;
};

#endif
