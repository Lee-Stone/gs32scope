#pragma once

#include <algorithm>
#include <future>
#include <optional>
#include <set>
#include <string>

#include "GdbParser.hpp"
#include "GuiHelper.hpp"
#include "GuiImportVariables.hpp"
#include "GuiVariablesEdit.hpp"
#include "ImguiPlugins.hpp"
#include "PlotHandler.hpp"
#include "Popup.hpp"
#include "Variable.hpp"
#include "VariableHandler.hpp"
#include "ViewerDataHandler.hpp"

class VariableTableWindow
{
   public:
	VariableTableWindow(ViewerDataHandler* viewerDataHandler, PlotHandler* plotHandler, VariableHandler* variableHandler, std::string* projectElfPath, std::string* projectConfigPath, spdlog::logger* logger)
		: viewerDataHandler(viewerDataHandler), plotHandler(plotHandler), variableHandler(variableHandler), projectElfPath(projectElfPath), projectConfigPath(projectConfigPath), logger(logger)
	{
		parser = std::make_shared<GdbParser>(variableHandler, logger);
		variableEditWindow = std::make_shared<VariableEditWindow>(variableHandler);
		importVariablesWindow = std::make_shared<ImportVariablesWindow>(parser.get(), projectElfPath, projectConfigPath, variableHandler);
	}

	void draw(float totalHeight = -1.0f)
	{
		static ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
									   ImGuiTableFlags_BordersV | ImGuiTableFlags_Resizable | ImGuiTableFlags_NoSavedSettings;
		static std::set<std::string> selection;

		const float scale = GuiHelper::contentScale;
		const float startY = ImGui::GetCursorPosY();
		const float buttonH = ImGui::GetFrameHeight();
		const bool running = viewerDataHandler->getState() == DataHandlerBase::State::RUN;

		const float toolbarGap = ImGui::GetStyle().ItemSpacing.x;
		const float toolbarW = std::max(60.0f * scale, (ImGui::GetContentRegionAvail().x - toolbarGap) / 2.0f);

		ImGui::BeginDisabled(projectElfPath->empty() || running);
		if (ImGui::Button("导入变量", ImVec2(toolbarW, buttonH)))
			importVariablesWindow->setShowImportVariablesWindow(true);
		ImGui::EndDisabled();
		ImGui::SameLine();
		drawUpdateAddressesFromElf(toolbarW, buttonH);

		static std::string search{};
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("搜索");
		ImGui::SameLine();
		const float clearW = buttonH;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		ImGui::SetNextItemWidth(std::max(60.0f * scale, ImGui::GetContentRegionAvail().x - clearW - spacing));
		ImGui::InputText("##search", &search, 0, NULL, NULL);
		ImGui::SameLine();
		if (ImGui::Button("×##clearSearch", ImVec2(clearW, buttonH)))
			search.clear();

		float tableHeight = 0.0f;
		if (totalHeight > 0.0f)
			tableHeight = std::max(70.0f * scale, totalHeight - (ImGui::GetCursorPosY() - startY) - ImGui::GetStyle().ItemSpacing.y);
		else
			tableHeight = ImGui::GetContentRegionAvail().y;

		ImGui::BeginDisabled(running);
		if (ImGui::BeginTable("table_scrolly", 3, flags, ImVec2(0.0f, tableHeight)))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("名称", ImGuiTableColumnFlags_WidthStretch, 1.6f);
			ImGui::TableSetupColumn("地址", ImGuiTableColumnFlags_WidthFixed, 108.0f * scale);
			ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 88.0f * scale);
			ImGui::TableHeadersRow();

			std::optional<std::string> varNameToDelete;

			for (std::shared_ptr<Variable> var : *variableHandler)
			{
				const std::string name = var->getName();
				if (toLower(name).find(toLower(search)) == std::string::npos)
					continue;

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::PushID(name.c_str());
				ImGui::ColorEdit4("##", &var->getColor().r, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
				ImGui::SameLine();
				ImGui::PopID();

				const bool itemIsSelected = selection.contains(name);
				if (ImGui::Selectable(name.c_str(), itemIsSelected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowItemOverlap | ImGuiSelectableFlags_AllowDoubleClick))
				{
					if (ImGui::IsMouseDoubleClicked(0))
					{
						variableEditWindow->setVariableToEdit(var);
						variableEditWindow->setShowVariableEditWindowState(true);
					}

					if (ImGui::GetIO().KeyCtrl && var->getIsFound())
					{
						if (itemIsSelected)
							selection.erase(name);
						else
							selection.insert(name);
					}
					else
					{
						selection.clear();
						selection.insert(name);
					}
				}

				drawMenuVariablePopup(name,
									  [&]()
									  { variableHandler->addNewVariable(""); },
									  [&](std::string name)
									  { variableHandler->addNewVariable(name); },
									  [&](std::string name)
									  { varNameToDelete = name; },
									  [&](std::string name)
									  {
										  variableEditWindow->setVariableToEdit(var);
										  variableEditWindow->setShowVariableEditWindowState(true);
									  });

				if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
				{
					if (selection.empty())
						selection.insert(name);

					std::set<std::string>* selectionPtr = &selection;
					ImGui::SetDragDropPayload("MY_DND", &selectionPtr, sizeof(selectionPtr));
					ImGui::PushID(name.c_str());
					ImGui::ColorEdit4("##", &variableHandler->getVariable(*selection.begin())->getColor().r, ImGuiColorEditFlags_NoInputs);
					ImGui::PopID();
					ImGui::SameLine();
					if (selection.size() > 1)
						ImGui::TextUnformatted("<多个变量>");
					else
						ImGui::TextUnformatted(selection.begin()->c_str());
					ImGui::EndDragDropSource();
				}

				ImGui::TableSetColumnIndex(1);
				if (var->getIsFound())
					ImGui::Text("0x%s", GuiHelper::intToHexString(var->getAddress()).c_str());
				else
					ImGui::TextColored(ImVec4(1.0f, 0.32f, 0.32f, 1.0f), "未找到");

				ImGui::TableSetColumnIndex(2);
				ImGui::TextUnformatted(var->getTypeStr().c_str());
			}

			if (!ImGui::GetIO().WantTextInput && selection.size() == 1 && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows))
			{
				if (ImGui::IsKeyPressed(ImGuiKey_F2))
				{
					variableEditWindow->setVariableToEdit(variableHandler->getVariable(*selection.begin()));
					variableEditWindow->setShowVariableEditWindowState(true);
				}
				if (ImGui::IsKeyPressed(ImGuiKey_Delete))
					varNameToDelete = *selection.begin();
			}

			if (varNameToDelete.has_value())
			{
				for (std::shared_ptr<Plot> plt : *plotHandler)
					plt->removeSeries(varNameToDelete.value_or(""));
				variableHandler->erase(varNameToDelete.value_or(""));
				selection.erase(varNameToDelete.value_or(""));
			}
			ImGui::EndTable();
		}
		ImGui::EndDisabled();

		variableEditWindow->draw();
		importVariablesWindow->draw();
	}

   private:
	void drawUpdateAddressesFromElf(float width, float height)
	{
		static std::future<bool> refreshThread{};
		static bool shouldPopStyle = false;

		static constexpr size_t textSize = 48;
		char buttonText[textSize]{};

		if (refreshThread.valid() && refreshThread.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			snprintf(buttonText, textSize, "刷新中 %c", "|/-\\"[(int)(ImGui::GetTime() / 0.05f) & 3]);
		else
		{
			snprintf(buttonText, textSize, "刷新地址");
			if (refreshThread.valid() && !refreshThread.get())
				popup.show("错误", "更新失败，请检查 *.elf 文件路径！", 2.0f);
		}

		ImGui::BeginDisabled(projectElfPath->empty() || viewerDataHandler->getState() == DataHandlerBase::State::RUN);

		bool elfChanged = checkElfFileChanged();
		performVariablesUpdate = importVariablesWindow->shouldPerformVariableUpdate();

		if (elfChanged)
		{
			ImVec4 color = ImColor::HSV(0.1f, 0.97f, 0.72f);
			snprintf(buttonText, textSize, "更新地址（ELF 已变更）");
			ImGui::PushStyleColor(ImGuiCol_Button, color);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, color);

			if (viewerDataHandler->getSettings().stopAcqusitionOnElfChange)
				viewerDataHandler->setState(DataHandlerBase::State::STOP);

			if (viewerDataHandler->getSettings().refreshAddressesOnElfChange)
			{
				performVariablesUpdate = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			}
			shouldPopStyle = true;
		}

		if (ImGui::Button(buttonText, ImVec2(width, height)) || performVariablesUpdate)
		{
			parser->changeCurrentGDBCommand(viewerDataHandler->getSettings().gdbCommand);
			lastModifiedTime = std::filesystem::file_time_type::clock::now();
			refreshThread = std::async(std::launch::async, &GdbParser::updateVariableMap, parser, GuiHelper::convertProjectPathToAbsolute(projectElfPath, projectConfigPath));
			performVariablesUpdate = false;
		}

		if (shouldPopStyle)
		{
			ImGui::PopStyleColor(3);
			shouldPopStyle = false;
		}
		ImGui::EndDisabled();
	}

	bool checkElfFileChanged()
	{
		std::string path = GuiHelper::convertProjectPathToAbsolute(projectElfPath, projectConfigPath);
		if (!std::filesystem::exists(path))
			return false;

		auto writeTime = std::filesystem::last_write_time(path);
		return writeTime > lastModifiedTime;
	}

	void drawMenuVariablePopup(const std::string& name, std::function<void()> onNew, std::function<void(const std::string&)> onCopy, std::function<void(const std::string&)> onDelete, std::function<void(const std::string&)> onProperties)
	{
		ImGui::PushID(name.c_str());
		if (ImGui::BeginPopupContextItem(name.c_str()))
		{
			if (ImGui::MenuItem("新建"))
				onNew();
			if (ImGui::MenuItem("复制"))
				onCopy(name);
			if (ImGui::MenuItem("删除"))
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
	VariableHandler* variableHandler;
	std::string* projectElfPath;
	std::string* projectConfigPath;
	spdlog::logger* logger;

	Popup popup;
	std::shared_ptr<GdbParser> parser;
	std::shared_ptr<VariableEditWindow> variableEditWindow;
	std::shared_ptr<ImportVariablesWindow> importVariablesWindow;

	std::filesystem::file_time_type lastModifiedTime = std::filesystem::file_time_type::clock::now();

	bool performVariablesUpdate = false;
};
