#include "GuiHelper.hpp"

#include <filesystem>

std::string GuiHelper::intToHexString(uint32_t var)
{
	std::stringstream ss;
	ss << std::hex << var;
	return ss.str();
}

void GuiHelper::drawCenteredText(std::string&& text)
{
	ImGui::SetCursorPosX((ImGui::GetWindowSize().x - ImGui::CalcTextSize(text.c_str()).x) * 0.5f);
	ImGui::Text("%s", text.c_str());
}

void GuiHelper::drawTextAlignedToSize(std::string&& text, size_t)
{
	ImGui::TextUnformatted(text.c_str());
}

bool GuiHelper::beginForm(const char* id, float labelWidth)
{
	if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings))
		return false;
	ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, labelWidth * contentScale);
	ImGui::TableSetupColumn("##control", ImGuiTableColumnFlags_WidthStretch);
	return true;
}

void GuiHelper::endForm()
{
	ImGui::EndTable();
}

void GuiHelper::formRow(const char* label)
{
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(label);
	ImGui::TableSetColumnIndex(1);
}

void GuiHelper::formRowWithHint(const char* label, const char* hint)
{
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(label);
	if (hint && ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", hint);
	ImGui::TableSetColumnIndex(1);
}

void GuiHelper::sectionHeader(const char* title)
{
	ImGui::Spacing();
	pushBoldFont();
	ImGui::TextColored(ImVec4(0.72f, 0.80f, 0.92f, 1.0f), "%s", title);
	popBoldFont();
	ImGui::Separator();
	ImGui::Spacing();
}

void GuiHelper::pushBoldFont()
{
	if (boldFont)
		ImGui::PushFont(boldFont);
}

void GuiHelper::popBoldFont()
{
	if (boldFont)
		ImGui::PopFont();
}

uint32_t GuiHelper::hexStringToDecimal(const std::string& hexStr)
{
	std::string cleanHexStr = hexStr;

	if (hexStr.size() >= 2 && (hexStr[0] == '0' && (hexStr[1] == 'x' || hexStr[1] == 'X')))
		cleanHexStr = hexStr.substr(2);

	uint32_t decimalValue;
	std::stringstream ss;
	ss << std::hex << cleanHexStr;
	ss >> decimalValue;

	return decimalValue;
}


std::string GuiHelper::convertProjectPathToAbsolute(const std::string* relativePath, std::string* projectConfigPath)
{
	if (relativePath->empty())
		return "";

	try
	{
		// Convert relative path to absolute path based on project file location
		std::filesystem::path absPath = std::filesystem::absolute(std::filesystem::path(*projectConfigPath).parent_path() / (*relativePath));
		return absPath.string();
	}
	catch (std::filesystem::filesystem_error& e)
	{
		// logger->error("Failed to convert path to absolute: {}", e.what()); // TODO
		return "";
	}
}

std::optional<std::string> GuiHelper::showDeletePopup(const char* text, const std::string& name)
{
	ImGui::PushID(name.c_str());
	if (ImGui::BeginPopupContextItem(text))
	{
		if (ImGui::Button(text))
		{
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			ImGui::PopID();
			return name;
		}
		ImGui::EndPopup();
	}
	ImGui::PopID();
	return std::nullopt;
}

void GuiHelper::showQuestionBox(const char* id, const char* question, std::function<void()> onYes, std::function<void()> onNo, std::function<void()> onCancel)
{
	float buttonWidth = 120.0f * GuiHelper::contentScale;
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	if (ImGui::BeginPopupModal(id, NULL, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::Text("%s", question);
		ImGui::Separator();
		if (ImGui::Button("是", ImVec2(buttonWidth, 0)))
		{
			onYes();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("否", ImVec2(buttonWidth, 0)))
		{
			onNo();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("取消", ImVec2(buttonWidth, 0)))
		{
			onCancel();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}
