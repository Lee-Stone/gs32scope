#include "GuiHelper.hpp"

#include <algorithm>
#include <cmath>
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

void GuiHelper::sectionHeader(const char* title, const char* help)
{
	ImGui::Spacing();
	const float baseX = ImGui::GetCursorPosX();
	const float avail = ImGui::GetContentRegionAvail().x;
	pushBoldFont();
	const float titleW = ImGui::CalcTextSize(title).x;
	popBoldFont();
	const float spaceW = ImGui::GetStyle().ItemSpacing.x;
	const float helpW = help ? (ImGui::CalcTextSize("(?)").x + spaceW) : 0.0f;
	const float startX = baseX + std::max(0.0f, (avail - titleW - helpW) * 0.5f);
	ImGui::SetCursorPosX(startX);
	pushBoldFont();
	ImGui::TextColored(lightTheme ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : ImVec4(0.86f, 0.90f, 0.96f, 1.0f), "%s", title);
	popBoldFont();
	if (help)
	{
		ImGui::SameLine();
		ImGui::HelpMarker(help);
	}
	ImGui::SetCursorPosX(baseX);
	ImGui::Separator();
	ImGui::Spacing();
}

void GuiHelper::drawDockFrame()
{
	if (!ImGui::IsWindowDocked())
		return;
	const ImVec2 pos = ImGui::GetWindowPos();
	const ImVec2 size = ImGui::GetWindowSize();
	const ImVec2 end(pos.x + size.x, pos.y + size.y);
	const float radius = 8.0f * contentScale;
	const float inset = radius * 0.6f;
	ImDrawList* draw = ImGui::GetWindowDrawList();
	// Clip the outer stroke to the panel so the splitter stays interactive and visible.
	draw->PushClipRect(pos, end, false);
	draw->AddRect(ImVec2(pos.x - inset, pos.y - inset), ImVec2(end.x + inset, end.y + inset),
				  ImGui::GetColorU32(backdropColor()), radius + inset, 0, 2 * inset);
	draw->AddRect(pos, end, lightTheme ? ImGui::GetColorU32(ImGuiCol_Border) : IM_COL32(67, 67, 72, 255), radius);
	draw->PopClipRect();
}

float GuiHelper::formHintWidth()
{
	return ImGui::CalcTextSize("(?)").x + ImGui::GetStyle().ItemSpacing.x;
}

namespace
{
void drawCenteredIcon(ImWchar icon)
{
	const ImFont* font = ImGui::GetFont();
	const ImFontGlyph* glyph = font->FindGlyphNoFallback(icon);
	if (!glyph)
		return;
	const auto size = ImGui::GetItemRectSize();
	const auto topLeft = ImGui::GetItemRectMin();
	const float extent = std::max(glyph->X1 - glyph->X0, glyph->Y1 - glyph->Y0);
	if (extent <= 0.0f)
		return;
	const float iconScale = (std::min(size.x, size.y) * 0.57f) / extent;
	const ImVec2 position(topLeft.x + (size.x - (glyph->X0 + glyph->X1) * iconScale) * 0.5f,
						  topLeft.y + (size.y - (glyph->Y0 + glyph->Y1) * iconScale) * 0.5f);
	font->RenderChar(ImGui::GetWindowDrawList(), font->FontSize * iconScale, position,
					 ImGui::GetColorU32(ImGuiCol_Text), icon);
}
}

bool GuiHelper::iconButton(const char* id, ImWchar icon)
{
	const float side = ImGui::GetFrameHeight();
	const bool pressed = ImGui::Button(id, ImVec2(side, side));
	drawCenteredIcon(icon);
	return pressed;
}

void GuiHelper::searchField(std::string& query, bool focus, const char* help)
{
	const float side = ImGui::GetFrameHeight();
	const float spacing = ImGui::GetStyle().ItemSpacing.x;
	const bool showClear = !query.empty();

	ImGui::Dummy(ImVec2(side, side));
	drawCenteredIcon(0xf002);
	ImGui::SameLine(0.0f, spacing * 0.5f);
	if (focus)
		ImGui::SetKeyboardFocusHere();
	const float trailing = (showClear ? side + spacing : 0.0f) + (help ? formHintWidth() : 0.0f);
	ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - trailing));
	ImGui::InputTextWithHint("##search", "搜索变量", &query);
	if (showClear)
	{
		ImGui::SameLine();
		if (iconButton("##clearSearch", 0xf00d))
			query.clear();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("清空搜索");
	}
	if (help)
	{
		ImGui::SameLine();
		ImGui::HelpMarker(help);
	}
}

bool GuiHelper::beginSettingsDialog(const char* title, bool* open, float width)
{
	const auto* viewport = ImGui::GetMainViewport();
	const float scaledWidth = std::floor(std::min(width * contentScale, viewport->WorkSize.x * 0.94f));
	ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(scaledWidth, 0.0f));
	const float maxHeight = std::floor(viewport->WorkSize.y * 0.90f);
	const ImVec2 padding(std::round(12 * contentScale), std::round(10 * contentScale));
	ImGui::SetNextWindowSizeConstraints(ImVec2(scaledWidth, 0), ImVec2(scaledWidth, maxHeight));
	ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
	// The auto-fit comparison can report a scrollbar for content already visible in full.
	if (const auto* previous = ImGui::FindWindowByName(title);
		previous && previous->ContentSizeIdeal.y + 2 * padding.y + ImGui::GetFrameHeight() < maxHeight)
		flags |= ImGuiWindowFlags_NoScrollbar;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
	const bool visible = ImGui::BeginPopupModal(title, open, flags);
	ImGui::PopStyleVar();
	return visible;
}

void GuiHelper::setDialogSize(float width, float height)
{
	const ImVec2 work = ImGui::GetMainViewport()->WorkSize;
	ImGui::SetNextWindowSize(ImVec2(std::min(width * contentScale, work.x * 0.95f),
									std::min(height * contentScale, work.y * 0.92f)));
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

	uint32_t decimalValue = 0;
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
