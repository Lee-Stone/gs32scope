#pragma once

#include <algorithm>

#include "GuiHelper.hpp"
#include "PlotGroupHandler.hpp"
#include "imgui.h"

class GroupEditWindow
{
   public:
	explicit GroupEditWindow(PlotGroupHandler* handler) : plotGroupHandler(handler)
	{
	}

	void openNew()
	{
		openEdit(std::make_shared<PlotGroup>(plotGroupHandler->nextGroupName()));
		editedGroup.reset();
	}

	void openEdit(std::shared_ptr<PlotGroup> group)
	{
		editedGroup = group;
		name = group->getName();
		overrideAcquisition = group->getOverrideAcquisition();
		samplingFrequency = group->getOverrideSamplingFrequencyHz();
		viewportWidth = group->getOverrideViewportWidthMs();
		error = nullptr;
		visible = focusName = true;
	}

	void draw()
	{
		if (!visible)
			return;

		const char* title = editedGroup ? "编辑采样组" : "新建采样组";
		if (focusName)
			ImGui::OpenPopup(title);
		if (GuiHelper::beginSettingsDialog(title, &visible, 395))
		{
			drawSettings();

			if (error)
				ImGui::TextColored(GuiHelper::errorTextColor(), "%s", error);
			ImGui::Separator();
			const bool confirm = ImGui::Button("完成", ImVec2(-FLT_MIN, ImGui::GetFrameHeight()));
			const bool cancel = ImGui::IsKeyPressed(ImGuiKey_Escape);
			if (cancel || (confirm && commit()))
			{
				visible = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
		if (!visible)
			editedGroup.reset();
	}

   private:
	bool commit()
	{
		auto group = editedGroup;
		const std::string oldName = group ? group->getName() : "";
		if (group && (!plotGroupHandler->checkIfGroupExists(oldName) || plotGroupHandler->getGroup(oldName) != group))
			error = "采样组已被删除";
		else if (name.empty())
			error = "名称不能为空";
		else if (name != oldName && plotGroupHandler->checkIfGroupExists(name))
			error = "采样组名称已存在";
		else
			error = nullptr;
		if (error)
			return false;

		if (!group)
		{
			group = plotGroupHandler->addGroup(name);
			plotGroupHandler->setActiveGroup(name);
		}
		else if (name != oldName)
			plotGroupHandler->renameGroup(oldName, name);

		group->setOverrideAcquisition(overrideAcquisition);
		group->setOverrideSamplingFrequencyHz(samplingFrequency);
		group->setOverrideViewportWidthMs(viewportWidth);
		return true;
	}

	void drawSettings()
	{
		if (!GuiHelper::beginForm("##groupForm", 139))
			return;

		const float controlWidth = -GuiHelper::formHintWidth();
		GuiHelper::formRow("名称:");
		if (focusName)
		{
			ImGui::SetKeyboardFocusHere();
			focusName = false;
		}
		ImGui::SetNextItemWidth(controlWidth);
		if (ImGui::InputText("##name", &name, ImGuiInputTextFlags_AutoSelectAll, nullptr, nullptr))
			error = nullptr;

		GuiHelper::formRow("覆盖采集参数:");
		ImGui::Checkbox("##overrideAcquisition", &overrideAcquisition);
		ImGui::SameLine();
		ImGui::HelpMarker("启用后，本组使用独立的采样率与视口宽度。");

		ImGui::BeginDisabled(!overrideAcquisition);
		GuiHelper::formRow("采样频率 [Hz]:");
		ImGui::SetNextItemWidth(controlWidth);
		if (ImGui::InputScalar("##overrideSampleRate", ImGuiDataType_U32, &samplingFrequency))
			samplingFrequency = std::clamp(samplingFrequency, 1u, 1000000u);

		GuiHelper::formRow("视口宽度 [ms]:");
		ImGui::SetNextItemWidth(controlWidth);
		if (ImGui::InputDouble("##overrideViewportWidth", &viewportWidth, 0.0, 0.0, "%.0f"))
			viewportWidth = std::clamp(viewportWidth, 1.0, 3600000.0);
		ImGui::EndDisabled();
		GuiHelper::endForm();
	}

	PlotGroupHandler* plotGroupHandler;
	std::shared_ptr<PlotGroup> editedGroup;
	std::string name;
	bool overrideAcquisition = false;
	uint32_t samplingFrequency = 100;
	double viewportWidth = 1000.0;
	const char* error = nullptr;
	bool visible = false;
	bool focusName = false;
};
