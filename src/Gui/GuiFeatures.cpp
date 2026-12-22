#include "Gui.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
#include <GL/gl.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <imgui_internal.h>

#include "commons.hpp"
#include "glfw3.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace
{
std::string formatBytes(uint64_t bytes)
{
	std::ostringstream ss;
	ss << std::fixed << std::setprecision(1);
	if (bytes >= 1024ull * 1024ull * 1024ull)
		ss << double(bytes) / (1024.0 * 1024.0 * 1024.0) << " GB";
	else if (bytes >= 1024ull * 1024ull)
		ss << double(bytes) / (1024.0 * 1024.0) << " MB";
	else if (bytes >= 1024ull)
		ss << double(bytes) / 1024.0 << " kB";
	else
		return std::to_string(bytes) + " B";
	return ss.str();
}

std::filesystem::path defaultPicturesDirectory()
{
#ifdef _WIN32
	const char* userProfile = std::getenv("USERPROFILE");
	if (userProfile && *userProfile)
		return std::filesystem::path(userProfile) / "Pictures" / "GS32Scope";
#endif
	return std::filesystem::current_path() / "screenshots";
}
} // namespace

std::string Gui::convertProjectPathToAbsolute(const std::string& projectRelativePath) const
{
	if (projectRelativePath.empty())
		return "";
	std::filesystem::path p(projectRelativePath);
	if (p.is_absolute())
		return p.string();
	if (!projectConfigPath.empty())
	{
		std::string rel = projectRelativePath;
		std::string cfg = projectConfigPath;
		return GuiHelper::convertProjectPathToAbsolute(&rel, &cfg);
	}
	return p.string();
}

void Gui::setStatusMessage(const std::string& message, float seconds)
{
	statusMessage_ = message;
	lastStatusMessage_ = std::chrono::steady_clock::now();
	(void)seconds;
	if (logger)
		logger->info("{}", message);
}

void Gui::refreshMcpProjectInfo()
{
	const std::string absElf = convertProjectPathToAbsolute(projectElfPath);
	if (viewerDataHandler)
		viewerDataHandler->setElfPath(absElf);
	if (serialProbe)
	{
		serialProbe->setElfFile(absElf, viewerDataHandler->getSettings().gdbCommand);
		detectedSerial.reset();
		serialDetectionError.clear();
	}
	detectedRecorder.reset();
	recorderDetectionError.clear();
	if (mcpServer)
		mcpServer->setProjectInfo(projectConfigPath, absElf);
}

void Gui::autoSaveProjectTick()
{
	if (!projectAutoSave_ || projectConfigPath.empty())
		return;
	if (viewerDataHandler->getState() != DataHandlerBase::State::STOP)
		return;
	const auto now = std::chrono::steady_clock::now();
	if (std::chrono::duration_cast<std::chrono::seconds>(now - lastAutoSave_).count() < 120)
		return;
	lastAutoSave_ = now;
	if (configHandler->isSavingRequired(projectElfPath))
	{
		if (saveProject())
			setStatusMessage("项目已自动保存");
	}
}

void Gui::drawStatusBar()
{
	ImGuiViewport* viewport = ImGui::GetMainViewport();
	const float height = ImGui::GetFrameHeight();
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * GuiHelper::contentScale, 3.0f * GuiHelper::contentScale));
	const bool statusBarOpen = ImGui::BeginViewportSideBar("##MainStatusBar", viewport, ImGuiDir_Down, height,
									ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
										ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar);
	ImGui::PopStyleVar();
	if (statusBarOpen)
	{
		if (statusMessage_ != "就绪" &&
			std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - lastStatusMessage_).count() > 4)
			statusMessage_ = "就绪";

		const uint64_t usedBytes = viewerDataHandler->getSampleMemoryUsedBytes();
		const uint64_t limitBytes = viewerDataHandler->getSampleMemoryLimitBytes();
		std::string memoryText;
		if (limitBytes == 0)
			memoryText = "样本内存: " + formatBytes(usedBytes) + "，无限制";
		else
			memoryText = "样本内存: " + formatBytes(usedBytes) + " / " + formatBytes(limitBytes);

		const bool mcpRunning = mcpServer && mcpServer->isRunning();
		const bool mcpConnected = mcpServer && mcpServer->isAgentConnected();
		const char* mcpText = "MCP 服务器";
		const float mcpTextWidth = ImGui::CalcTextSize(mcpText).x;
		const float dotWidth = ImGui::GetFontSize() * 0.55f;
		const float memWidth = ImGui::CalcTextSize(memoryText.c_str()).x;
		const float spacing = ImGui::GetStyle().ItemSpacing.x * 3.0f;
		const float rightWidth = memWidth + mcpTextWidth + dotWidth + spacing;
		const float startX = std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - rightWidth - 10.0f * GuiHelper::contentScale);
		const float messageWidth = std::max(0.0f, startX - ImGui::GetCursorPosX() - ImGui::GetStyle().ItemSpacing.x);
		const auto messagePos = ImGui::GetCursorScreenPos();
		const auto readerError = viewerDataHandler->getLastReaderError();
		ImGui::PushClipRect(messagePos, ImVec2(messagePos.x + messageWidth, messagePos.y + height), true);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(readerError.empty() ? statusMessage_.c_str() : readerError.c_str());
		ImGui::PopClipRect();
		ImGui::SameLine(startX);
		ImGui::TextUnformatted(memoryText.c_str());

		ImGui::SameLine();
		const ImVec4 dotColor = mcpRunning ? (mcpConnected ? GuiHelper::green : ImVec4(0.95f, 0.72f, 0.25f, 1.0f)) : GuiHelper::red;
		const ImVec2 dotPos = ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dotPos.x + dotWidth * 0.5f, dotPos.y + ImGui::GetTextLineHeight() * 0.5f), dotWidth * 0.42f, ImGui::GetColorU32(dotColor));
		ImGui::Dummy(ImVec2(dotWidth, ImGui::GetTextLineHeight()));
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::TextUnformatted(mcpText);
		if (ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			if (mcpRunning)
			{
				ImGui::Text("代理: %s", mcpConnected ? "已连接" : "未连接");
				ImGui::Text("端口: %u", mcpServer->getPort());
				ImGui::Text("地址: http://127.0.0.1:%u/mcp", mcpServer->getPort());
			}
			else
			{
				ImGui::TextUnformatted("MCP 服务器未运行");
			}
			ImGui::EndTooltip();
		}
	}
	ImGui::End();
}

void Gui::drawMainDockSpace()
{
	static const ImGuiID kDockId = 0x5A17D0C4;
	mainDockSpaceId_ = kDockId;

	ImGuiViewport* viewport = ImGui::GetMainViewport();
	const float margin = 6.0f * GuiHelper::contentScale;
	const ImVec2 hostPos(viewport->WorkPos.x + margin, viewport->WorkPos.y + margin);
	const ImVec2 hostSize(std::max(120.0f, viewport->WorkSize.x - margin * 2.0f),
						  std::max(120.0f, viewport->WorkSize.y - margin * 2.0f));
	ImGui::SetNextWindowPos(hostPos);
	ImGui::SetNextWindowSize(hostSize);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
	ImGui::Begin("##MainDockHost", nullptr, flags);
	ImGui::PopStyleColor();
	ImGui::PopStyleVar(3);

	if (!ImGui::DockBuilderGetNode(kDockId))
	{
		ImGui::DockBuilderAddNode(kDockId, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodePos(kDockId, hostPos);
		ImGui::DockBuilderSetNodeSize(kDockId, hostSize);
		ImGuiID left = 0;
		ImGuiID right = 0;
		ImGui::DockBuilderSplitNode(kDockId, ImGuiDir_Left, 0.357f, &left, &right);
		ImGui::DockBuilderDockWindow("变量查看", left);
		ImGui::DockBuilderFinish(kDockId);
		plotDockSpaceId_ = right;
	}
	else
	{
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(kDockId);
		if (node && node->ChildNodes[1])
		{
			node = node->ChildNodes[1];
			while (node && node->IsSplitNode() && node->ChildNodes[0])
				node = node->ChildNodes[0];
		}
		plotDockSpaceId_ = node ? node->ID : kDockId;
	}
	ImGui::PushStyleColor(ImGuiCol_Separator, GuiHelper::backdropColor());
	ImGui::DockSpace(kDockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
	ImGui::PopStyleColor();
	ImGui::End();
}

void Gui::drawLeftPanel()
{
	static ImGuiWindowClass leftWindowClass;
	leftWindowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
	ImGui::SetNextWindowClass(&leftWindowClass);
	const float scale = GuiHelper::contentScale;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5.0f * scale, 5.0f * scale));
	if (ImGui::Begin("变量查看", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar))
	{
		drawAcqusitionSettingsWindow();
		plotEditWindow->draw();

		GuiHelper::drawDockFrame();
		drawStartButton(viewerDataHandler);

		const float remaining = ImGui::GetContentRegionAvail().y;
		const float tableHeight = std::max(3.5f * ImGui::GetFrameHeight(), remaining * 0.41f);
		variableTable->draw(tableHeight);
		ImGui::Separator();
		plotsTree->draw(ImGui::GetContentRegionAvail().y);
	}
	ImGui::End();
	ImGui::PopStyleVar();
}

void Gui::drawPreferencesWindow()
{
	const bool wasOpen = showPreferencesWindow;
	if (wasOpen)
		ImGui::OpenPopup("首选项");

	const float scale = GuiHelper::contentScale;
	if (GuiHelper::beginSettingsDialog("首选项", &showPreferencesWindow, 690))
	{
		if (ImGui::IsWindowAppearing())
			uiScalePreviewPercent_ = static_cast<int>(std::lround(uiScale_ * 100.0f));
		const float buttonHeight = ImGui::GetFrameHeight();
		const float labelW = 160.0f;
		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f * scale, 2.0f * scale));
		GuiHelper::sectionHeader("常规");
		if (GuiHelper::beginForm("##prefsGeneralForm", labelW))
		{
			GuiHelper::formRow("个性主题:");
			const char* themes[] = {"浅色", "深色", "跟随主题"};
			int themeIndex = static_cast<int>(uiTheme_);
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::Combo("##uiTheme", &themeIndex, themes, IM_ARRAYSIZE(themes)))
			{
				uiTheme_ = static_cast<UiTheme>(themeIndex);
				uiThemeApplyPending_ = true;
			}

			GuiHelper::formRow("界面缩放:");
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			ImGui::SliderInt("##uiScale", &uiScalePreviewPercent_, minUiScalePercent_, maxUiScalePercent_, "%d%%", ImGuiSliderFlags_AlwaysClamp);
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				uiScale_ = uiScalePreviewPercent_ / 100.0f;
				uiScaleApplyPending_ = true;
			}
			ImGui::SameLine();
			ImGui::HelpMarker("默认 100%，松开滑块后应用。");

			GuiHelper::formRow("项目自动保存:");
			ImGui::Checkbox("##autosave", &projectAutoSave_);
			ImGui::SameLine();
			ImGui::HelpMarker("每 2 分钟自动保存项目文件。");

			GuiHelper::formRow("日志目录:");
			{
				const float btnW = 62 * scale;
				const float spacing = ImGui::GetStyle().ItemSpacing.x;
				ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - btnW - spacing));
				ImGui::InputText("##logDirectory", &logDirectory_, ImGuiInputTextFlags_ReadOnly, nullptr, nullptr);
				ImGui::SameLine();
				if (ImGui::Button("打开##openLogDir", ImVec2(btnW, 0)) && !logDirectory_.empty())
				{
					std::error_code ec;
					std::filesystem::create_directories(logDirectory_, ec);
					if (!ec)
						openWebsite(logDirectory_.c_str());
				}
			}

			GuiHelper::formRow("浮点小数位:");
			int precision = floatPrecision_;
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputInt("##floatPrecision", &precision, 1, 1))
			{
				floatPrecision_ = std::clamp(precision, 0, 9);
				GuiHelper::floatPrecision = floatPrecision_;
				Plot::floatPrecision = floatPrecision_;
			}
			ImGui::SameLine();
			ImGui::HelpMarker("曲线、表格和统计中的浮点数小数位数。");

			const char* memoryHint = "超过内存上限时会丢弃最旧的样本，日志保留全部样本。设为 0 表示不限。";
			GuiHelper::formRowWithHint("采样内存 [MB]:", memoryHint);
			uint32_t memoryMb = sampleMemoryLimitMB_;
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			if (ImGui::InputScalar("##sampleMemoryLimit", ImGuiDataType_U32, &memoryMb, NULL, NULL, "%u"))
			{
				sampleMemoryLimitMB_ = memoryMb;
				if (viewerDataHandler)
				{
					auto settings = viewerDataHandler->getSettings();
					settings.sampleMemoryLimitMB = sampleMemoryLimitMB_;
					viewerDataHandler->setSettings(settings);
				}
			}
			ImGui::SameLine();
			ImGui::HelpMarker(memoryHint);


			GuiHelper::endForm();
		}
		GuiHelper::sectionHeader("图片导出");
		if (GuiHelper::beginForm("##prefsExportForm", labelW))
		{
			GuiHelper::formRow("每次询问保存位置:");
			ImGui::Checkbox("##shotAsk", &screenshotAskLocation_);
			ImGui::SameLine();
			ImGui::HelpMarker("每次导出都打开另存为对话框。");

			GuiHelper::formRow("导出目录:");
			{
				const float btnW = 60 * scale;
				const float spacing = ImGui::GetStyle().ItemSpacing.x;
				ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - 2 * (btnW + spacing)));
				std::string path = screenshotDirectory_.empty() ? defaultPicturesDirectory().string() : screenshotDirectory_;
				ImGui::InputText("##screenshotDir", &path, ImGuiInputTextFlags_ReadOnly, nullptr, nullptr);
				ImGui::SameLine();
				if (ImGui::Button("…##shotDir", ImVec2(btnW, 0)))
				{
					std::string dir;
					if (openLogDirectory(dir))
						screenshotDirectory_ = dir;
				}
				ImGui::SameLine();
				if (ImGui::Button("打开##shotDir", ImVec2(btnW, 0)))
				{
					auto dir = screenshotDirectory_.empty() ? defaultPicturesDirectory() : std::filesystem::path(screenshotDirectory_);
					std::error_code ec;
					std::filesystem::create_directories(dir, ec);
					if (!ec)
						openWebsite(dir.string().c_str());
				}
			}

			GuiHelper::formRow("文件名:");
			ImGui::SetNextItemWidth(-GuiHelper::formHintWidth());
			ImGui::InputText("##screenshotName", &screenshotFileName_, 0, NULL, NULL);
			ImGui::SameLine();
			ImGui::HelpMarker("导出文件的基础名称，后缀为 .png。");

			GuiHelper::formRow("递增文件名:");
			ImGui::Checkbox("##shotIncrement", &screenshotIncrement_);
			ImGui::SameLine();
			ImGui::HelpMarker("连续保存时自动追加序号，避免覆盖已有文件。");

			GuiHelper::endForm();
		}

		ImGui::PopStyleVar();

		ImGui::Separator();
		if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			showPreferencesWindow = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	if (wasOpen && !showPreferencesWindow)
		savePreferences();
}

std::string Gui::makeScreenshotPath() const
{
	std::filesystem::path dir = screenshotDirectory_.empty() ? defaultPicturesDirectory() : std::filesystem::path(screenshotDirectory_);
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);
	std::string baseName = screenshotFileName_.empty() ? "GS32Scope_screenshot" : screenshotFileName_;
	if (baseName.size() > 4 && toLower(baseName.substr(baseName.size() - 4)) == ".png")
		baseName = baseName.substr(0, baseName.size() - 4);

	if (!screenshotIncrement_)
		return (dir / (baseName + ".png")).string();

	for (uint32_t index = 0; index < 100000; index++)
	{
		const std::filesystem::path candidate = dir / (baseName + "_" + std::to_string(index) + ".png");
		if (!std::filesystem::exists(candidate))
			return candidate.string();
	}
	return (dir / (baseName + ".png")).string();
}

bool Gui::saveFramebufferToPng(const std::string& path, int width, int height)
{
	if (width <= 0 || height <= 0)
		return false;
	std::vector<unsigned char> pixels(size_t(width) * size_t(height) * 4);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

	/* OpenGL starts at the bottom-left; flip vertically for PNG. */
	std::vector<unsigned char> flipped(pixels.size());
	const size_t rowBytes = size_t(width) * 4;
	for (int y = 0; y < height; y++)
	{
		const unsigned char* src = pixels.data() + size_t(height - 1 - y) * rowBytes;
		unsigned char* dst = flipped.data() + size_t(y) * rowBytes;
		std::memcpy(dst, src, rowBytes);
	}

	/* Crop to the last focused plot window if available. */
	int x0 = 0, y0 = 0, x1 = width, y1 = height;
	if (hasPlotCaptureRect_ && plotCaptureW_ > 10.0f && plotCaptureH_ > 10.0f)
	{
		const ImGuiIO& io = ImGui::GetIO();
		const float scaleX = io.DisplaySize.x > 0.0f ? float(width) / io.DisplaySize.x : 1.0f;
		const float scaleY = io.DisplaySize.y > 0.0f ? float(height) / io.DisplaySize.y : 1.0f;
		x0 = std::clamp(int(plotCaptureX_ * scaleX), 0, width - 1);
		y0 = std::clamp(int(plotCaptureY_ * scaleY), 0, height - 1);
		x1 = std::clamp(int((plotCaptureX_ + plotCaptureW_) * scaleX), x0 + 1, width);
		y1 = std::clamp(int((plotCaptureY_ + plotCaptureH_) * scaleY), y0 + 1, height);
	}
	const int outW = x1 - x0;
	const int outH = y1 - y0;
	std::vector<unsigned char> cropped(size_t(outW) * size_t(outH) * 4);
	for (int y = 0; y < outH; y++)
	{
		const unsigned char* src = flipped.data() + size_t(y0 + y) * rowBytes + size_t(x0) * 4;
		unsigned char* dst = cropped.data() + size_t(y) * size_t(outW) * 4;
		std::memcpy(dst, src, size_t(outW) * 4);
	}
	return stbi_write_png(path.c_str(), outW, outH, 4, cropped.data(), outW * 4) != 0;
}

bool Gui::savePlotsToPng()
{
	if (plotHandler->getPlotsCount() == 0)
	{
		setStatusMessage("没有可导出的组件");
		return false;
	}
	std::string path;
	if (screenshotAskLocation_)
	{
		path = fileHandler->saveFile({"PNG 图像", "png"});
		if (path.empty())
			return false;
		if (path.size() < 4 || toLower(path.substr(path.size() - 4)) != ".png")
			path += ".png";
	}
	else
		path = makeScreenshotPath();

	int fbWidth = 0, fbHeight = 0;
	GLFWwindow* window = glfwGetCurrentContext();
	if (!window)
		return false;
	glfwGetFramebufferSize(window, &fbWidth, &fbHeight);
	if (!saveFramebufferToPng(path, fbWidth, fbHeight))
	{
		setStatusMessage("图片导出失败：" + path);
		return false;
	}
	setStatusMessage("图片已导出到 " + path);
	return true;
}

bool Gui::openWebsite(const char* url)
{
#ifdef _WIN32
	ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__) || defined(_UNIX)
	const char* browser = std::getenv("BROWSER");
	if (browser == nullptr)
		browser = "xdg-open";
	char command[256];
	std::snprintf(command, sizeof(command), "%s %s", browser, url);
#else
#error "Your system is not supported!"
#endif
	return true;
}
