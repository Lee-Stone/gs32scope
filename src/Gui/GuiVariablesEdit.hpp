#ifndef _GUI_VARIABLESEDIT_HPP
#define _GUI_VARIABLESEDIT_HPP

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "GuiHelper.hpp"
#include "GuiSelectVariable.hpp"
#include "ImguiPlugins.hpp"
#include "Popup.hpp"
#include "Variable.hpp"
#include "VariableHandler.hpp"
#include "imgui.h"

class VariableEditWindow
{
   public:
	VariableEditWindow(VariableHandler* variableHandler) : variableHandler(variableHandler)
	{
		selectVariableWindow = std::make_unique<SelectVariableWindow>(variableHandler, &selection, 1);
		selectVariableWindowBase = std::make_unique<SelectVariableWindow>(variableHandler, &selectionBase, 2);
	}

	void draw()
	{
		if (showVariableEditWindow)
			ImGui::OpenPopup("编辑变量");

		if (GuiHelper::beginSettingsDialog("编辑变量", &showVariableEditWindow, 545))
		{
			const float buttonHeight = ImGui::GetFrameHeight();
			drawVariableEditSettings();

			ImGui::Separator();
			if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				showVariableEditWindow = false;
				selection.clear();
				selectionBase.clear();
				ImGui::CloseCurrentPopup();
			}

			popup.handle();
			selectVariableWindow->draw();
			selectVariableWindowBase->draw();
			ImGui::EndPopup();
		}
	}

	void setVariableToEdit(std::shared_ptr<Variable> variable)
	{
		editedVariable = variable;
	}

	void setShowVariableEditWindowState(bool state)
	{
		if (showVariableEditWindow != state)
			stateChanged = true;
		showVariableEditWindow = state;
	}

	void drawVariableEditSettings()
	{
		if (editedVariable == nullptr)
			return;

		const float scale = GuiHelper::contentScale;
		const float btnW = 86.0f * scale;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;

		std::string name = editedVariable->getName();
		std::string address = std::string("0x") + std::string(GuiHelper::intToHexString(editedVariable->getAddress()));
		std::string shift = std::to_string(editedVariable->getShift());
		std::string mask = std::string("0x") + std::string(GuiHelper::intToHexString(editedVariable->getMask()));
		bool shouldUpdateFromElf = editedVariable->getShouldUpdateFromElf();
		bool selectNameManually = editedVariable->getIsTrackedNameDifferent();
		const bool isFloat = editedVariable->getType() == Variable::Type::F32;

		GuiHelper::sectionHeader("常规");
		if (GuiHelper::beginForm("##varFormGeneral", 170.0f))
		{
			GuiHelper::formRow("名称:");
			if (stateChanged)
			{
				ImGui::SetKeyboardFocusHere(0);
				stateChanged = false;
			}
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			ImGui::InputText("##name", &name, ImGuiInputTextFlags_None, NULL, NULL);
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				if (!name.empty() && !variableHandler->contains(name))
					variableHandler->renameVariable(editedVariable->getName(), name);
				else
					popup.show("错误", name.empty() ? "变量名不能为空！" : "变量已存在！", 1.5f);
			}

			GuiHelper::formRow("指定采样变量名:");
			ImGui::BeginDisabled(!shouldUpdateFromElf);
			if (ImGui::Checkbox("##selectNameManually", &selectNameManually))
				editedVariable->setIsTrackedNameDifferent(selectNameManually);
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::HelpMarker("使用不同于显示名的 ELF 符号进行采样。");

			GuiHelper::formRow("采样变量:");
			ImGui::BeginDisabled(!selectNameManually || !shouldUpdateFromElf);
			std::string trackedVarName = selection.empty() ? editedVariable->getTrackedName() : *selection.begin();
			ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - btnW - spacing - GuiHelper::formHintWidth()));
			if (ImGui::InputText("##trackedVarName", &trackedVarName, ImGuiInputTextFlags_None, NULL, NULL) || editedVariable->getTrackedName() != trackedVarName)
			{
				if (variableHandler->contains(trackedVarName))
				{
					editedVariable->setTrackedName(trackedVarName);
					editedVariable->setAddress(variableHandler->getVariable(trackedVarName)->getAddress());
					editedVariable->setType(variableHandler->getVariable(trackedVarName)->getType());
					selection.clear();
				}
			}
			if (ImGui::IsItemDeactivatedAfterEdit() && !variableHandler->contains(trackedVarName))
				popup.show("错误", "采样变量不存在！", 1.5f);
			ImGui::SameLine();
			if (ImGui::Button("选择…##tracked", ImVec2(btnW, 0)))
				selectVariableWindow->setShowState(true);
			ImGui::SameLine();
			ImGui::HelpMarker("选择或输入从 *.elf 导入的变量名。");
			ImGui::EndDisabled();

			GuiHelper::formRow("从 *.elf 更新:");
			if (ImGui::Checkbox("##shouldUpdateFromElf", &shouldUpdateFromElf))
			{
				editedVariable->setShouldUpdateFromElf(shouldUpdateFromElf);
				editedVariable->setIsTrackedNameDifferent(false);
			}
			ImGui::SameLine();
			ImGui::HelpMarker("勾选后变量地址和类型会自动从 *.elf 更新。");

			GuiHelper::formRow("地址:");
			ImGui::BeginDisabled(shouldUpdateFromElf);
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputText("##address", &address, ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase, NULL, NULL))
				editedVariable->setAddress(GuiHelper::hexStringToDecimal(address));
			ImGui::EndDisabled();

			GuiHelper::formRow("基础类型:");
			ImGui::BeginDisabled(shouldUpdateFromElf);
			int32_t type = static_cast<int32_t>(editedVariable->getType());
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::Combo("##varType", &type, Variable::types, IM_ARRAYSIZE(Variable::types)))
				editedVariable->setType(static_cast<Variable::Type>(type));
			ImGui::EndDisabled();

			GuiHelper::endForm();
		}

		GuiHelper::sectionHeader("写入");
		if (GuiHelper::beginForm("##varFormWrite", 170.0f))
		{
			GuiHelper::formRow("允许写入:");
			bool writeEnabled = editedVariable->getWriteEnabled();
			if (ImGui::Checkbox("##writeEnabled", &writeEnabled))
				editedVariable->setWriteEnabled(writeEnabled);
			ImGui::SameLine();
			ImGui::HelpMarker("禁用后无法向该变量写入值。");

			GuiHelper::formRow("写入限制:");
			bool writeLimits = editedVariable->getWriteLimitsEnabled();
			if (ImGui::Checkbox("##writeLimitsEnabled", &writeLimits))
				editedVariable->setWriteLimitsEnabled(writeLimits);
			ImGui::SameLine();
			ImGui::HelpMarker("启用后，超出指定范围的写入会被拒绝。");

			ImGui::BeginDisabled(!writeLimits);
			double limitMin = editedVariable->getWriteLimitMin();
			double limitMax = editedVariable->getWriteLimitMax();
			GuiHelper::formRow("最小值:");
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputDouble("##writeLimitMin", &limitMin, 0.0, 0.0, "%.6g"))
			{
				if (limitMin <= limitMax)
					editedVariable->setWriteLimits(limitMin, limitMax);
				else
					popup.show("错误", "最小值不能大于最大值！", 1.5f);
			}
			GuiHelper::formRow("最大值:");
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputDouble("##writeLimitMax", &limitMax, 0.0, 0.0, "%.6g"))
			{
				if (limitMax >= limitMin)
					editedVariable->setWriteLimits(limitMin, limitMax);
				else
					popup.show("错误", "最大值不能小于最小值！", 1.5f);
			}
			ImGui::EndDisabled();
			GuiHelper::endForm();
		}

		GuiHelper::sectionHeader("后处理");
		if (GuiHelper::beginForm("##varFormPost", 170.0f))
		{
			GuiHelper::formRow("右移位数:");
			ImGui::BeginDisabled(isFloat);
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputText("##shift", &shift, ImGuiInputTextFlags_CharsDecimal, NULL, NULL))
			{
				uint32_t shiftDec = GuiHelper::convertStringToNumber<uint32_t>(shift);
				shiftDec = std::clamp<uint32_t>(shiftDec, 0, (editedVariable->getSize() * 8) - 1);
				editedVariable->setShift(shiftDec);
			}
			ImGui::EndDisabled();

			GuiHelper::formRow("掩码:");
			ImGui::BeginDisabled(isFloat);
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputText("##mask", &mask, ImGuiInputTextFlags_None, NULL, NULL))
				editedVariable->setMask(GuiHelper::hexStringToDecimal(mask));
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::HelpMarker("采样后执行 [(value >> shift) & mask]，浮点变量不支持后处理。");

			GuiHelper::endForm();
		}

		GuiHelper::sectionHeader("数值解释");
		if (GuiHelper::beginForm("##varFormInterpret", 170.0f))
		{
			GuiHelper::formRow("类型:");
			ImGui::BeginDisabled(isFloat);
			int32_t highLeveltype = static_cast<int32_t>(editedVariable->getHighLevelType());
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::Combo("##varHighLevelType", &highLeveltype, Variable::highLevelTypes, IM_ARRAYSIZE(Variable::highLevelTypes)))
				editedVariable->setHighLevelType(static_cast<Variable::HighLevelType>(highLeveltype));
			ImGui::EndDisabled();

			if (editedVariable->isFractional())
			{
				Variable::Fractional fractional = editedVariable->getFractional();
				std::string fractionalBits = std::to_string(fractional.fractionalBits);
				bool shouldUpdate = false;

				GuiHelper::formRow("小数位数:");
				ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
				if (ImGui::InputText("##fractional", &fractionalBits, ImGuiInputTextFlags_CharsDecimal, NULL, NULL))
					shouldUpdate = true;

				std::string base;
				if (!selectionBase.empty())
					base = *selectionBase.begin();
				else if (fractional.baseVariable != nullptr)
					base = fractional.baseVariable->getName();
				else
					base = std::to_string(fractional.base);

				GuiHelper::formRow("基准值:");
				ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - btnW - spacing - GuiHelper::formHintWidth()));
				if (ImGui::InputText("##base", &base, ImGuiInputTextFlags_None, NULL, NULL))
					shouldUpdate = true;
				if (fractional.baseVariable != nullptr && base != fractional.baseVariable->getName())
					shouldUpdate = true;
				ImGui::SameLine();
				ImGui::PushID("fractional");
				if (ImGui::Button("选择…##base", ImVec2(btnW, 0)))
					selectVariableWindowBase->setShowState(true);
				ImGui::PopID();

				if (shouldUpdate)
				{
					fractional.fractionalBits = std::clamp<uint32_t>(GuiHelper::convertStringToNumber<uint32_t>(fractionalBits), 0, (editedVariable->getSize() * 8) - 1);
					if (variableHandler->contains(base))
						fractional.baseVariable = variableHandler->getVariable(base).get();
					else
					{
						fractional.base = GuiHelper::convertStringToNumber<double>(base);
						fractional.baseVariable = nullptr;
					}
					selectionBase.clear();
					if (fractional.base <= 0.0)
						fractional.base = 1.0;
					editedVariable->setFractional(fractional);
				}
			}
			GuiHelper::endForm();
		}

	}

   private:
	bool showVariableEditWindow = false;
	bool stateChanged = false;

	std::shared_ptr<Variable> editedVariable = nullptr;

	VariableHandler* variableHandler;

	Popup popup;

	std::set<std::string> selection{};
	std::unique_ptr<SelectVariableWindow> selectVariableWindow;

	std::set<std::string> selectionBase{};
	std::unique_ptr<SelectVariableWindow> selectVariableWindowBase;
};

#endif
