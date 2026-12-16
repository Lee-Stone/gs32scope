#pragma once

#include <algorithm>

#include "GuiHelper.hpp"
#include "Plot.hpp"
#include "PlotGroupHandler.hpp"
#include "Popup.hpp"
#include "ViewerDataHandler.hpp"
#include "imgui.h"

class GroupEditWindow
{
   public:
	GroupEditWindow(PlotGroupHandler* plotGroupHandler, ViewerDataHandler* viewerDataHandler = nullptr) : plotGroupHandler(plotGroupHandler), viewerDataHandler(viewerDataHandler)
	{
	}

	void draw()
	{
		if (showGroupEditWindow)
			ImGui::OpenPopup("编辑采样组");

		const float scale = GuiHelper::contentScale;
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(620 * scale, 420 * scale));
		if (ImGui::BeginPopupModal("编辑采样组", &showGroupEditWindow, 0))
		{
			drawGroupEditSettings();

			const float buttonHeight = ImGui::GetFrameHeight();
			ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, ImGui::GetWindowSize().y - buttonHeight - ImGui::GetStyle().WindowPadding.y));
			if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				showGroupEditWindow = false;
				ImGui::CloseCurrentPopup();
			}

			popup.handle();
			ImGui::EndPopup();
		}
	}

	void setGroupToEdit(std::shared_ptr<PlotGroup> group)
	{
		editedGroup = group;
	}

	void setShowGroupEditWindowState(bool state)
	{
		if (showGroupEditWindow != state)
			stateChanged = true;
		showGroupEditWindow = state;
	}

	void drawGroupEditSettings()
	{
		if (editedGroup == nullptr)
			return;

		const float scale = GuiHelper::contentScale;
		std::string name = editedGroup->getName();

		GuiHelper::sectionHeader("采样组");
		if (GuiHelper::beginForm("##groupForm", 150.0f))
		{
			GuiHelper::formRow("名称:");
			if (stateChanged)
			{
				ImGui::SetKeyboardFocusHere(0);
				stateChanged = false;
			}
			ImGui::SetNextItemWidth(300 * scale);
			ImGui::InputText("##name", &name, ImGuiInputTextFlags_None, NULL, NULL);
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				if (!name.empty() && !plotGroupHandler->checkIfGroupExists(name))
				{
					std::string oldName = editedGroup->getName();
					plotGroupHandler->renameGroup(oldName, name);
				}
				else if (name.empty() || name != editedGroup->getName())
					popup.show("错误", "采样组已存在或名称为空！", 1.5f);
			}
			GuiHelper::endForm();
		}

		GuiHelper::sectionHeader("采集参数覆盖");
		if (GuiHelper::beginForm("##groupOverrideForm", 150.0f))
		{
			GuiHelper::formRow("覆盖采集参数:");
			bool overrideAcq = editedGroup->getOverrideAcquisition();
			if (ImGui::Checkbox("##overrideAcquisition", &overrideAcq))
				editedGroup->setOverrideAcquisition(overrideAcq);
			ImGui::SameLine();
			ImGui::TextDisabled("本组使用独立的采样率与视口宽度");

			ImGui::BeginDisabled(!editedGroup->getOverrideAcquisition());

			GuiHelper::formRow("采样频率 [Hz]:");
			uint32_t hz = editedGroup->getOverrideSamplingFrequencyHz();
			ImGui::SetNextItemWidth(180 * scale);
			if (ImGui::InputScalar("##overrideSampleRate", ImGuiDataType_U32, &hz, NULL, NULL, "%u"))
				editedGroup->setOverrideSamplingFrequencyHz(std::clamp<uint32_t>(hz, 1, 1000000));

			GuiHelper::formRow("视口宽度 [ms]:");
			double viewportMs = editedGroup->getOverrideViewportWidthMs();
			ImGui::SetNextItemWidth(180 * scale);
			if (ImGui::InputDouble("##overrideViewportWidth", &viewportMs, 0.0, 0.0, "%.0f"))
				editedGroup->setOverrideViewportWidthMs(std::clamp(viewportMs, 1.0, 3600000.0));

			ImGui::EndDisabled();
			GuiHelper::endForm();
		}

		if (viewerDataHandler)
		{
			const auto settings = viewerDataHandler->getSettings();
			ImGui::Spacing();
			ImGui::TextDisabled("全局默认: 采样率 %u Hz，视口宽度 %u ms", settings.sampleFrequencyHz, settings.viewportWidthMs);
		}
		ImGui::TextDisabled("触发设置请在采样组面板的“触发设置…”中配置。");
	}

   private:
	bool showGroupEditWindow = false;

	PlotGroupHandler* plotGroupHandler;
	ViewerDataHandler* viewerDataHandler = nullptr;
	std::shared_ptr<PlotGroup> editedGroup = nullptr;

	Popup popup;

	bool stateChanged = false;
};
