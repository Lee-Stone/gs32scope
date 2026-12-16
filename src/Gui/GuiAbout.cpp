#include "../commons.hpp"
#include "../gitversion.hpp"
#include "Gui.hpp"

#ifdef _WIN32
#include <shellapi.h>
#endif

void Gui::drawAboutWindow()
{
	if (showAboutWindow)
		ImGui::OpenPopup("关于");

	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(500 * GuiHelper::contentScale, 300 * GuiHelper::contentScale));
	if (ImGui::BeginPopupModal("关于", &showAboutWindow, 0))
	{
		GuiHelper::drawCenteredText("GS32Scope");
		std::string line2("版本: " + std::to_string(GS32SCOPE_VERSION_MAJOR) + "." + std::to_string(GS32SCOPE_VERSION_MINOR) + "." + std::to_string(GS32SCOPE_VERSION_REVISION));
		GuiHelper::drawCenteredText(std::move(line2));
		GuiHelper::drawCenteredText(std::string(GIT_HASH));
		ImGui::SameLine();
		const bool copy = ImGui::SmallButton("复制");
		if (copy)
		{
			ImGui::LogToClipboard();
			ImGui::LogText("%s", GIT_HASH);
			ImGui::LogFinish();
		}

		ImGui::Dummy(ImVec2(-1, 20 * GuiHelper::contentScale));
		GuiHelper::drawCenteredText("GS32Scope 在线变量示波器");
		ImGui::Dummy(ImVec2(-1, 20 * GuiHelper::contentScale));

		const float buttonHeight = ImGui::GetFrameHeight();

		ImGui::SetCursorPosX((ImGui::GetWindowSize().x - 320 * GuiHelper::contentScale) / 2.0f);

		if (ImGui::Button("项目主页", ImVec2(155 * GuiHelper::contentScale, buttonHeight)))
			openWebsite("https://github.com/Lee-Stone/gs32scope");
		ImGui::SameLine();
		if (ImGui::Button("GitHub 仓库", ImVec2(155 * GuiHelper::contentScale, buttonHeight)))
			openWebsite("https://github.com/Lee-Stone/gs32scope");

		ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, ImGui::GetWindowSize().y - buttonHeight - ImGui::GetStyle().WindowPadding.y));
		if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			showAboutWindow = false;
			ImGui::CloseCurrentPopup();
		}

		ImGui::EndPopup();
	}
}

bool Gui::openWebsite(const char* url)
{
#ifdef _WIN32
	ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#elif defined(__APPLE__) || defined(_UNIX)
	const char* browser = getenv("BROWSER");
	if (browser == NULL)
		browser = "xdg-open";
	char command[256];
	snprintf(command, sizeof(command), "%s %s", browser, url);
	// auto status = system(command);
#else
#error "Your system is not supported!"
#endif
	return true;
}
