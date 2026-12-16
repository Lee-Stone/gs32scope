#include "Gui.hpp"

#ifdef _WIN32
#include <windows.h>
#endif
#include <GL/gl.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <imgui_internal.h>

#include "commons.hpp"
#include "glfw3.h"

#include <algorithm>
#include <chrono>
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
	if (mcpServer)
		mcpServer->setProjectInfo(projectConfigPath, convertProjectPathToAbsolute(projectElfPath));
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

		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(statusMessage_.c_str());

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
		const float dotWidth = ImGui::CalcTextSize("●").x;
		const float memWidth = ImGui::CalcTextSize(memoryText.c_str()).x;
		const float spacing = ImGui::GetStyle().ItemSpacing.x * 3.0f;
		const float rightWidth = memWidth + mcpTextWidth + dotWidth + spacing;
		const float startX = std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - rightWidth - 10.0f * GuiHelper::contentScale);
		ImGui::SameLine(startX);
		ImGui::TextUnformatted(memoryText.c_str());

		ImGui::SameLine();
		const ImVec4 dotColor = mcpRunning ? (mcpConnected ? GuiHelper::green : ImVec4(0.95f, 0.72f, 0.25f, 1.0f)) : GuiHelper::red;
		ImGui::TextColored(dotColor, "●");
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
	const float margin = 8.0f * GuiHelper::contentScale;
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
		ImGui::DockBuilderSplitNode(kDockId, ImGuiDir_Left, 0.285f, &left, &right);
		ImGui::DockBuilderDockWindow("变量查看", left);
		ImGui::DockBuilderFinish(kDockId);
	}
	ImGui::DockSpace(kDockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
	ImGui::End();
}

void Gui::drawLeftPanel()
{
	static ImGuiWindowClass leftWindowClass;
	leftWindowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
	ImGui::SetNextWindowClass(&leftWindowClass);
	const float scale = GuiHelper::contentScale;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 12.0f * scale));
	if (ImGui::Begin("变量查看", nullptr, ImGuiWindowFlags_NoScrollWithMouse))
	{
		drawAcqusitionSettingsWindow();
		plotEditWindow->draw();

		drawStartButton(viewerDataHandler);
		ImGui::Spacing();

		static int mainProbeIndex = 0;
		const char* mainProbes[] = {"\uf07b  GS32-Link JTAG  (RISC-V)"};
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f * scale, 7.0f * scale));
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::Combo("##mainProbeSelector", &mainProbeIndex, mainProbes, IM_ARRAYSIZE(mainProbes));
		ImGui::PopStyleVar();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("当前仅支持 GS32-Link JTAG，目标固定为 RISC-V");

		const float gap = 8.0f * scale;
		const float remaining = ImGui::GetContentRegionAvail().y;
		float bottomHeight = std::clamp(remaining * 0.40f, 220.0f * scale, remaining * 0.50f);
		float tableHeight = remaining - bottomHeight - ImGui::GetStyle().ItemSpacing.y;
		if (tableHeight < 150.0f * scale)
			tableHeight = std::max(100.0f * scale, remaining * 0.5f);

		variableTable->draw(tableHeight);
		plotsTree->draw(ImGui::GetContentRegionAvail().y);
	}
	ImGui::End();
	ImGui::PopStyleVar();
}

void Gui::drawPreferencesWindow()
{
	if (showPreferencesWindow)
		ImGui::OpenPopup("常规");

	const float scale = GuiHelper::contentScale;
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(720 * scale, 540 * scale));
	if (ImGui::BeginPopupModal("常规", &showPreferencesWindow, 0))
	{
		const float buttonHeight = ImGui::GetFrameHeight();
		const float contentHeight = ImGui::GetContentRegionAvail().y - buttonHeight - ImGui::GetStyle().ItemSpacing.y * 2.0f;
		const float labelW = 160.0f;
		if (ImGui::BeginChild("##prefsContent", ImVec2(-FLT_MIN, contentHeight), false))
		{
			if (ImGui::BeginTabBar("##prefsTabs"))
			{
				if (ImGui::BeginTabItem("常规"))
				{
					GuiHelper::sectionHeader("界面");
					if (GuiHelper::beginForm("##prefsGeneralForm", labelW))
					{
						GuiHelper::formRow("界面缩放:");
						float scalePercent = uiScale_ * 100.0f;
						ImGui::SetNextItemWidth(240 * scale);
						if (ImGui::SliderFloat("##uiScale", &scalePercent, 75.0f, 200.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
						{
							uiScale_ = std::clamp(scalePercent / 100.0f, 0.75f, 2.0f);
							applyUiStyle();
						}
						ImGui::SameLine();
						ImGui::TextDisabled("整体界面大小");

						GuiHelper::formRow("项目自动保存:");
						ImGui::Checkbox("##autosave", &projectAutoSave_);
						ImGui::SameLine();
						ImGui::TextDisabled("每 2 分钟自动保存项目文件");

						GuiHelper::formRow("日志目录:");
						{
							const float btnW = 68 * scale;
							const float spacing = ImGui::GetStyle().ItemSpacing.x;
							ImGui::SetNextItemWidth(std::max(120 * scale, ImGui::GetContentRegionAvail().x - btnW * 2 - spacing * 2));
							ImGui::InputText("##logDirectory", &logDirectory_, 0, NULL, NULL);
							ImGui::SameLine();
							if (ImGui::Button("打开##openLogDir", ImVec2(btnW, 0)))
							{
								if (!logDirectory_.empty())
								{
									std::error_code ec;
									std::filesystem::create_directories(logDirectory_, ec);
									openWebsite(logDirectory_.c_str());
								}
							}
							ImGui::SameLine();
							if (ImGui::Button("选择…##pickLogDir", ImVec2(btnW, 0)))
							{
								std::string dir = logDirectory_;
								if (openLogDirectory(dir))
									logDirectory_ = dir;
							}
						}

						GuiHelper::formRow("浮点小数位:");
						int precision = floatPrecision_;
						ImGui::SetNextItemWidth(240 * scale);
						if (ImGui::SliderInt("##floatPrecision", &precision, 0, 9, "%d", ImGuiSliderFlags_AlwaysClamp))
						{
							floatPrecision_ = precision;
							applyUiStyle();
						}
						ImGui::SameLine();
						ImGui::TextDisabled("曲线、表格和统计的小数位数");

						GuiHelper::formRowWithHint("采样内存 [MB]:", "样本内存上限：达到上限后图中最旧的样本被丢弃；日志文件仍保留所有样本。设为 0 表示无限制。");
						uint32_t memoryMb = sampleMemoryLimitMB_;
						ImGui::SetNextItemWidth(160 * scale);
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
						ImGui::TextDisabled("0 = 无限制");

						GuiHelper::formRow("使用统计:");
						ImGui::BeginDisabled(true);
						ImGui::Checkbox("##usageStatistics", &usageStatistics_);
						ImGui::EndDisabled();
						ImGui::SameLine();
						ImGui::TextDisabled("GS32Scope 不收集或发送使用统计");

						GuiHelper::endForm();
					}
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("图表导出"))
				{
					GuiHelper::sectionHeader("图表 PNG 导出");
					if (GuiHelper::beginForm("##prefsExportForm", labelW))
					{
						GuiHelper::formRow("导出目录:");
						{
							const float btnW = 84 * scale;
							const float spacing = ImGui::GetStyle().ItemSpacing.x;
							ImGui::SetNextItemWidth(std::max(120 * scale, ImGui::GetContentRegionAvail().x - btnW - spacing));
							ImGui::InputText("##screenshotDir", &screenshotDirectory_, 0, NULL, NULL);
							ImGui::SameLine();
							if (ImGui::Button("选择…##shotDir", ImVec2(btnW, 0)))
							{
								std::string dir;
								if (openLogDirectory(dir))
									screenshotDirectory_ = dir;
							}
						}

						GuiHelper::formRow("文件名:");
						ImGui::SetNextItemWidth(280 * scale);
						ImGui::InputText("##screenshotName", &screenshotFileName_, 0, NULL, NULL);
						ImGui::SameLine();
						ImGui::TextDisabled(".png");

						GuiHelper::formRow("每次询问保存位置:");
						ImGui::Checkbox("##shotAsk", &screenshotAskLocation_);

						GuiHelper::formRow("递增文件名:");
						ImGui::Checkbox("##shotIncrement", &screenshotIncrement_);
						ImGui::SameLine();
						ImGui::TextDisabled("连续保存时自动追加序号");

						GuiHelper::endForm();
					}
					ImGui::Spacing();
					ImGui::TextWrapped("快捷键 Ctrl+P 或“文件 → 保存图表为 PNG”可导出当前图表窗口区域。");
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
		}
		ImGui::EndChild();

		const float resetW = 130.0f * scale;
		ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, ImGui::GetWindowSize().y - buttonHeight - ImGui::GetStyle().WindowPadding.y));
		if (ImGui::Button("恢复默认", ImVec2(resetW, buttonHeight)))
		{
			uiScale_ = 1.0f;
			floatPrecision_ = 6;
			projectAutoSave_ = true;
			sampleMemoryLimitMB_ = 1024;
			screenshotDirectory_.clear();
			screenshotFileName_ = "GS32Scope_screenshot";
			screenshotIncrement_ = true;
			screenshotAskLocation_ = false;
			applyUiStyle();
			if (viewerDataHandler)
			{
				auto settings = viewerDataHandler->getSettings();
				settings.sampleMemoryLimitMB = sampleMemoryLimitMB_;
				viewerDataHandler->setSettings(settings);
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			savePreferences();
			showPreferencesWindow = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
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
		setStatusMessage("没有可导出的图表");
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
		setStatusMessage("保存图表图片失败: " + path);
		return false;
	}
	setStatusMessage("已保存图表图片到: " + path);
	return true;
}
