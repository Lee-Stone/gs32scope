#include <future>
#include <string>
#include <unordered_map>
#include <utility>

#include "GdbParser.hpp"
#include "Gui.hpp"
#include "ImguiPlugins.hpp"
#include "Popup.hpp"
#include "VariableHandler.hpp"

class ImportVariablesWindow
{
   public:
	ImportVariablesWindow(GdbParser* parser, std::string* projectElfPath, std::string* projectConfigPath, VariableHandler* variableHandler) : parser(parser), projectElfPath(projectElfPath), projectConfigPath(projectConfigPath), variableHandler(variableHandler)
	{
	}

	void draw()
	{
		static std::unordered_map<std::string, uint32_t> selection;
		static std::future<bool> refreshThread{};
		static bool wasPreviouslyOpened = false;
		static bool shouldUpdateOnOpen = false;

		if (showImportVariablesWindow)
		{
			ImGui::OpenPopup("导入变量");

			if (!wasPreviouslyOpened)
			{
				selection.clear();
				shouldUpdateOnOpen = true;
			}
		}

		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(600 * GuiHelper::contentScale, 560 * GuiHelper::contentScale), ImGuiCond_Once);

		if (ImGui::BeginPopupModal("导入变量", &showImportVariablesWindow, 0))
		{
			char buttonText[30]{};

			if (refreshThread.valid() && refreshThread.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				snprintf(buttonText, 30, "正在刷新 %c", "|/-\\"[(int)(ImGui::GetTime() / 0.05f) & 3]);
			else
			{
				if (refreshThread.valid() && !refreshThread.get())
					acqusitionErrorPopup.show("错误", "更新失败，请检查 *.elf 文件路径！", 2.0f);
				snprintf(buttonText, 30, "刷新");
			}

			if (ImGui::Button(buttonText, ImVec2(-FLT_MIN, 0)) || shouldUpdateOnOpen)
			{
				refreshThread = std::async(std::launch::async, &GdbParser::parse, parser, GuiHelper::convertProjectPathToAbsolute(projectElfPath, projectConfigPath));
				shouldUpdateOnOpen = false;
			}

			static std::string search{};
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted("搜索");
			ImGui::SameLine();
			const float clearW = ImGui::GetFrameHeight();
			const float spacing = ImGui::GetStyle().ItemSpacing.x;
			ImGui::SetNextItemWidth(std::max(80.0f * GuiHelper::contentScale, ImGui::GetContentRegionAvail().x - clearW - spacing));
			ImGui::InputText("##search", &search, 0, NULL, NULL);
			ImGui::SameLine();
			if (ImGui::Button("×##clearSearch", ImVec2(clearW, clearW)))
				search.clear();
			ImGui::SameLine();
			ImGui::HelpMarker("双击变量可立即导入；如果找不到变量，请检查 ELF 文件与编译选项。");

			const bool doubleClickImport = drawImportVariablesTable(parser->getParsedData(), selection, search);

			std::string importBtnName{"导入 ("};
			importBtnName += std::to_string(selection.size()) + std::string(")");

			if (ImGui::Button(importBtnName.c_str(), ImVec2(-FLT_MIN, 0)) || doubleClickImport)
			{
				std::vector<std::string> namesAlreadyImported;
				for (auto& [newName, newAddress] : selection)
				{
					if (!variableHandler->contains(newName))
					{
						variableHandler->addNewVariable(newName);
						variableHandler->getVariable(newName)->setAddress(newAddress);
					}
					else
						namesAlreadyImported.push_back(newName);
				}

				if (namesAlreadyImported.size() > 0)
				{
					std::string message = "以下变量已经导入：\n";

					for (auto& name : namesAlreadyImported)
					{
						message += "-" + name;
						if (name != namesAlreadyImported.back())
							message += ", ";
						message += "\n";
					}

					importWarningPopup.show("警告", message.c_str(), 2.0f);
				}
				shouldUpdate = true;
			}

			if (ImGui::Button("完成", ImVec2(-FLT_MIN, 0)))
			{
				showImportVariablesWindow = false;
				ImGui::CloseCurrentPopup();
			}

			acqusitionErrorPopup.handle();
			importWarningPopup.handle();

			ImGui::EndPopup();
		}

		wasPreviouslyOpened = showImportVariablesWindow;
	}

	void setShowImportVariablesWindow(bool show)
	{
		showImportVariablesWindow = show;
	}

	bool shouldPerformVariableUpdate()
	{
		bool temp = shouldUpdate;
		shouldUpdate = false;
		return temp;
	}

   private:
	bool drawImportVariablesTable(const std::map<std::string, GdbParser::VariableData>& importedVars, std::unordered_map<std::string, uint32_t>& selection, const std::string& substring)
	{
		static ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersV | ImGuiTableFlags_Resizable;
		bool doubleClickImport = false;

		if (ImGui::BeginTable("table_scrolly", 2, flags, ImVec2(0.0f, 350 * GuiHelper::contentScale)))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("名称", 0);
			ImGui::TableSetupColumn("地址", 0);
			ImGui::TableHeadersRow();

			for (auto& [name, varData] : importedVars)
			{
				if (toLower(name).find(toLower(substring)) == std::string::npos)
					continue;

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);

				const bool item_is_selected = selection.contains(name);

				ImGuiSelectableFlags selectable_flags = ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowItemOverlap | ImGuiSelectableFlags_AllowDoubleClick;
				if (ImGui::Selectable(name.c_str(), item_is_selected, selectable_flags, ImVec2(0, 12 * GuiHelper::contentScale)))
				{
					if (ImGui::GetIO().KeyCtrl)
					{
						if (item_is_selected)
							selection.erase(name);
						else
							selection[name] = varData.address;
					}
					else
					{
						selection.clear();
						selection[name] = varData.address;
					}
					if (ImGui::IsMouseDoubleClicked(0))
						doubleClickImport = true;
				}
				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%s", ("0x" + std::string(GuiHelper::intToHexString(varData.address))).c_str());
			}

			ImGui::EndTable();
		}
		return doubleClickImport;
	}

   private:
	GdbParser* parser;
	std::string* projectElfPath;
	std::string* projectConfigPath;

	VariableHandler* variableHandler;

	Popup acqusitionErrorPopup;
	Popup importWarningPopup;

	bool showImportVariablesWindow = false;
	bool shouldUpdate = false;
};