#include "Gui.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include "ini.h"
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iomanip>
#include <set>
#include <vector>
#include <sstream>
#include <string>
#include <utility>

#include "PlotHandler.hpp"
#include "Statistics.hpp"
#include "Gs32JtagProbe.hpp"
#include "glfw3.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_opengl2.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
#include <GL/gl.h>

Gui::Gui(PlotHandler* plotHandler, VariableHandler* variableHandler, ConfigHandler* configHandler, PlotGroupHandler* plotGroupHandler, IFileHandler* fileHandler, ViewerDataHandler* viewerDataHandler, std::atomic<bool>& done, std::mutex* mtx, spdlog::logger* logger, std::string& projectPath) : plotHandler(plotHandler), variableHandler(variableHandler), configHandler(configHandler), plotGroupHandler(plotGroupHandler), fileHandler(fileHandler), viewerDataHandler(viewerDataHandler), done(done), mtx(mtx), logger(logger)
{
	plotEditWindow = std::make_shared<PlotEditWindow>(plotHandler, plotGroupHandler, variableHandler, *mtx);
	plotsTree = std::make_shared<PlotsTree>(viewerDataHandler, plotHandler, plotGroupHandler, variableHandler, plotEditWindow, fileHandler, logger, popup);
	variableTable = std::make_shared<VariableTableWindow>(viewerDataHandler, plotHandler, variableHandler, &projectElfPath, &projectConfigPath, logger);

	variableHandler->renameCallback = [&](std::string oldName, std::string newName)
	{
		for (std::shared_ptr<Plot> plt : *this->plotHandler)
			plt->renameSeries(oldName, newName);
	};
	mcpServer = std::make_unique<McpServer>(plotHandler, plotGroupHandler, variableHandler, viewerDataHandler, mtx, logger);

	threadHandle = std::thread(&Gui::mainThread, this, projectPath);
}

Gui::~Gui()
{
	if (mcpServer)
		mcpServer->stop();
	if (threadHandle.joinable())
		threadHandle.join();
}

std::string Gui::preferencesFilePath() const
{
	const char* appdata = std::getenv("APPDATA");
	std::filesystem::path dir;
	if (appdata && *appdata)
		dir = std::filesystem::path(appdata) / "GS32Scope";
	else
		dir = std::filesystem::current_path() / "GS32Scope";
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);
	return (dir / "general.ini").string();
}

void Gui::loadPreferences()
{
	uiTheme_ = UiTheme::Dark;
	uiScale_ = 1.0f;
	floatPrecision_ = 6;
	projectAutoSave_ = true;
	sampleMemoryLimitMB_ = 1024;
	screenshotDirectory_.clear();
	screenshotFileName_ = "GS32Scope_screenshot";
	screenshotIncrement_ = true;
	screenshotAskLocation_ = false;
	mcpPort_ = 8765;

	{
		const char* appdata = std::getenv("APPDATA");
		std::filesystem::path logs = (appdata && *appdata)
			? std::filesystem::path(appdata) / "GS32Scope" / "logs"
			: std::filesystem::current_path() / "logs";
		logDirectory_ = logs.string();
	}

	mINI::INIFile file(preferencesFilePath());
	mINI::INIStructure ini;
	if (file.read(ini))
	{
		const std::string theme = ini["general"].get("ui_theme");
		if (theme == "light")
			uiTheme_ = UiTheme::Light;
		else if (theme == "system")
			uiTheme_ = UiTheme::System;

		try
		{
			const std::string scaleRev = ini["general"].get("ui_scale_rev");
			const std::string scale = ini["general"].get("ui_scale");
			if (!scale.empty() && (scaleRev == "2" || scaleRev == "3"))
			{
				const float percent = std::stof(scale);
				if (std::isfinite(percent))
					uiScale_ = percent / (scaleRev == "2" ? 100.0f * uiScaleBaseline_ : 100.0f);
			}
			const std::string precision = ini["general"].get("float_precision");
			if (!precision.empty())
				floatPrecision_ = std::stoi(precision);
			const std::string autoSave = ini["general"].get("project_auto_save");
			if (!autoSave.empty())
				projectAutoSave_ = autoSave != "false";
			const std::string logDir = ini["general"].get("log_directory");
			if (!logDir.empty())
				logDirectory_ = logDir;
			const std::string memory = ini["general"].get("sample_memory_limit_mb");
			if (!memory.empty())
				sampleMemoryLimitMB_ = static_cast<uint32_t>(std::max(0, std::stoi(memory)));
			const std::string shotDir = ini["general"].get("screenshot_directory");
			if (!shotDir.empty())
				screenshotDirectory_ = shotDir;
			const std::string shotName = ini["general"].get("screenshot_file_name");
			if (!shotName.empty())
				screenshotFileName_ = shotName;
			const std::string shotInc = ini["general"].get("screenshot_increment");
			if (!shotInc.empty())
				screenshotIncrement_ = shotInc != "false";
			const std::string shotAsk = ini["general"].get("screenshot_ask_location");
			if (!shotAsk.empty())
				screenshotAskLocation_ = shotAsk == "true";
			const std::string port = ini["general"].get("mcp_port");
			if (!port.empty())
				mcpPort_ = static_cast<uint32_t>(std::clamp(std::stoi(port), 1, 65535));
		}
		catch (...)
		{
		}
	}
	uiScale_ = std::clamp(uiScale_, minUiScalePercent_ / 100.0f, maxUiScalePercent_ / 100.0f);
	floatPrecision_ = std::clamp(floatPrecision_, 0, 9);

	if (viewerDataHandler)
	{
		auto settings = viewerDataHandler->getSettings();
		settings.sampleMemoryLimitMB = sampleMemoryLimitMB_;
		if (!logDirectory_.empty())
			settings.logFilePath = logDirectory_;
		viewerDataHandler->setSettings(settings);
	}
}

void Gui::savePreferences()
{
	mINI::INIFile file(preferencesFilePath());
	mINI::INIStructure ini;
	file.read(ini);
	ini["general"]["ui_theme"] = uiTheme_ == UiTheme::Light ? "light" : uiTheme_ == UiTheme::System ? "system" : "dark";
	ini["general"]["ui_scale"] = std::to_string(int(std::lround(uiScale_ * 100.0f)));
	ini["general"]["ui_scale_rev"] = "3";
	ini["general"]["float_precision"] = std::to_string(floatPrecision_);
	ini["general"]["project_auto_save"] = projectAutoSave_ ? "true" : "false";
	ini["general"]["log_directory"] = logDirectory_;
	ini["general"]["sample_memory_limit_mb"] = std::to_string(sampleMemoryLimitMB_);
	ini["general"].remove("usage_statistics");
	ini["general"]["screenshot_directory"] = screenshotDirectory_;
	ini["general"]["screenshot_file_name"] = screenshotFileName_;
	ini["general"]["screenshot_increment"] = screenshotIncrement_ ? "true" : "false";
	ini["general"]["screenshot_ask_location"] = screenshotAskLocation_ ? "true" : "false";
	ini["general"]["mcp_port"] = std::to_string(mcpPort_);
	file.generate(ini, true);

	if (viewerDataHandler)
	{
		auto settings = viewerDataHandler->getSettings();
		settings.sampleMemoryLimitMB = sampleMemoryLimitMB_;
		settings.logFilePath = logDirectory_;
		viewerDataHandler->setSettings(settings);
	}
}

void Gui::applyUiStyle()
{
	GuiHelper::contentScale = dpiScale_ * uiScaleBaseline_ * uiScale_;
	GuiHelper::floatPrecision = floatPrecision_;
	Plot::floatPrecision = floatPrecision_;
	if (styleInitialized_)
	{
		ImGui::GetStyle() = baseStyle_;
		ImGui::GetStyle().ScaleAllSizes(GuiHelper::contentScale);
	}
	ImGui::GetIO().FontGlobalScale = 1.0f;
	if (styleInitialized_ && fontsReady_)
		fontReloadPending_ = true;
}


namespace
{
std::filesystem::path exeDirectory()
{
#ifdef _WIN32
	wchar_t buf[MAX_PATH] = {};
	GetModuleFileNameW(nullptr, buf, MAX_PATH);
	return std::filesystem::path(buf).parent_path();
#else
	return std::filesystem::current_path();
#endif
}

std::string findAsset(const std::string& relative)
{
	const std::filesystem::path exe = exeDirectory();
	const std::filesystem::path candidates[] = {
		exe / relative,
		exe / "third_party" / relative,
		std::filesystem::current_path() / "third_party" / relative,
		std::filesystem::current_path() / relative,
	};
	for (const auto& p : candidates)
		if (std::filesystem::exists(p))
			return p.string();
	return "";
}

std::string findChineseFont()
{
#ifdef _WIN32
	wchar_t winDir[MAX_PATH] = {};
	if (GetWindowsDirectoryW(winDir, MAX_PATH))
	{
		const std::filesystem::path fonts = std::filesystem::path(winDir) / "Fonts";
		for (const wchar_t* name : {L"msyh.ttc", L"msyhbd.ttc", L"msyhl.ttc", L"simhei.ttf",
								  L"simsun.ttc", L"Deng.ttf", L"simkai.ttf", L"simfang.ttf"})
		{
			const auto path = fonts / name;
			if (std::filesystem::exists(path))
				return path.string();
		}
	}
#endif
	for (const char* path : {"C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/simhei.ttf", "C:/Windows/Fonts/simsun.ttc"})
		if (std::filesystem::exists(path))
			return path;
	return "";
}

void configureBaseStyle(ImGuiStyle& st)
{
	st.WindowRounding = 8.0f;
	st.ChildRounding = 4.0f;
	st.FrameRounding = 4.0f;
	st.PopupRounding = 8.0f;
	st.ScrollbarRounding = 8.0f;
	st.GrabRounding = 4.0f;
	st.TabRounding = 6.0f;
	st.WindowBorderSize = 1.0f;
	st.ChildBorderSize = 1.0f;
	st.PopupBorderSize = 1.0f;
	st.FrameBorderSize = 0.0f;
	st.TabBorderSize = 0.0f;
	st.WindowPadding = ImVec2(6, 6);
	st.FramePadding = ImVec2(5, 2);
	st.ItemSpacing = ImVec2(8, 4);
	st.ItemInnerSpacing = ImVec2(6, 5);
	st.CellPadding = ImVec2(7, 2);
	st.ScrollbarSize = 16.0f;
	st.GrabMinSize = 12.0f;

	st.Colors[ImGuiCol_Text] = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
	st.Colors[ImGuiCol_TextDisabled] = ImVec4(0.46f, 0.48f, 0.52f, 1.00f);
	st.Colors[ImGuiCol_WindowBg] = ImVec4(0.110f, 0.110f, 0.120f, 1.00f);
	st.Colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
	st.Colors[ImGuiCol_PopupBg] = ImVec4(0.105f, 0.105f, 0.115f, 1.00f);
	st.Colors[ImGuiCol_Border] = ImVec4(0.225f, 0.235f, 0.255f, 1.00f);
	st.Colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
	st.Colors[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.21f, 0.32f, 1.00f);
	st.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.16f, 0.27f, 0.41f, 1.00f);
	st.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.34f, 0.51f, 1.00f);
	st.Colors[ImGuiCol_TitleBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.00f);
	st.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.153f, 0.153f, 0.173f, 1.00f);
	st.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.14f, 0.14f, 0.15f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.08f, 0.08f, 0.09f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.27f, 0.30f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.34f, 0.37f, 0.42f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.42f, 0.46f, 0.52f, 1.00f);
	st.Colors[ImGuiCol_CheckMark] = ImVec4(0.30f, 0.60f, 0.95f, 1.00f);
	st.Colors[ImGuiCol_SliderGrab] = ImVec4(0.25f, 0.47f, 0.72f, 1.00f);
	st.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.34f, 0.60f, 0.88f, 1.00f);
	st.Colors[ImGuiCol_Button] = ImVec4(0.17f, 0.30f, 0.46f, 1.00f);
	st.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.40f, 0.63f, 1.00f);
	st.Colors[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.24f, 0.39f, 1.00f);
	st.Colors[ImGuiCol_Header] = ImVec4(0.16f, 0.26f, 0.39f, 1.00f);
	st.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.29f, 0.39f, 1.00f);
	st.Colors[ImGuiCol_HeaderActive] = ImVec4(0.24f, 0.34f, 0.47f, 1.00f);
	st.Colors[ImGuiCol_Separator] = ImVec4(0.27f, 0.27f, 0.29f, 1.00f);
	st.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.35f, 0.45f, 0.60f, 1.00f);
	st.Colors[ImGuiCol_SeparatorActive] = ImVec4(0.40f, 0.55f, 0.75f, 1.00f);
	st.Colors[ImGuiCol_ResizeGrip] = ImVec4(0.22f, 0.28f, 0.38f, 0.60f);
	st.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.30f, 0.42f, 0.60f, 0.80f);
	st.Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.35f, 0.52f, 0.78f, 0.90f);
	st.Colors[ImGuiCol_Tab] = ImVec4(0.14f, 0.15f, 0.17f, 1.00f);
	st.Colors[ImGuiCol_TabHovered] = ImVec4(0.22f, 0.35f, 0.53f, 1.00f);
	st.Colors[ImGuiCol_TabActive] = ImVec4(0.21f, 0.21f, 0.24f, 1.00f);
	st.Colors[ImGuiCol_TabUnfocused] = ImVec4(0.13f, 0.14f, 0.16f, 1.00f);
	st.Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.20f, 0.20f, 0.23f, 1.00f);
	st.Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.17f, 0.18f, 0.20f, 1.00f);
	st.Colors[ImGuiCol_TableBorderStrong] = ImVec4(0.23f, 0.24f, 0.27f, 1.00f);
	st.Colors[ImGuiCol_TableBorderLight] = ImVec4(0.18f, 0.19f, 0.21f, 1.00f);
	st.Colors[ImGuiCol_TableRowBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.00f);
	st.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(0.125f, 0.125f, 0.135f, 1.00f);
	st.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.22f, 0.38f, 0.58f, 0.60f);
	st.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.16f);

	ImPlotStyle& ps = ImPlot::GetStyle();
	ps.PlotBorderSize = 1.0f;
	ps.PlotPadding = ImVec2(5, 5);
	ps.LabelPadding = ImVec2(4, 4);
	ps.LegendPadding = ImVec2(6, 4);
	ps.LegendInnerPadding = ImVec2(4, 4);
	ps.LegendSpacing = ImVec2(4, 2);
	ps.MajorGridSize = ImVec2(1.0f, 1.0f);
	ps.MinorGridSize = ImVec2(1.0f, 1.0f);
	ps.MinorAlpha = 0.18f;
	ps.Colors[ImPlotCol_FrameBg] = ImVec4(0.105f, 0.105f, 0.115f, 1.00f);
	ps.Colors[ImPlotCol_PlotBg] = ImVec4(0.105f, 0.105f, 0.115f, 1.00f);
	ps.Colors[ImPlotCol_PlotBorder] = ImVec4(0.23f, 0.24f, 0.27f, 1.00f);
	ps.Colors[ImPlotCol_LegendBg] = ImVec4(0.13f, 0.13f, 0.15f, 0.95f);
	ps.Colors[ImPlotCol_LegendBorder] = ImVec4(0.25f, 0.26f, 0.29f, 1.00f);
	ps.Colors[ImPlotCol_LegendText] = ImVec4(0.88f, 0.89f, 0.91f, 1.00f);
	ps.Colors[ImPlotCol_TitleText] = ImVec4(0.90f, 0.91f, 0.93f, 1.00f);
	ps.Colors[ImPlotCol_InlayText] = ImVec4(0.90f, 0.91f, 0.93f, 1.00f);
	ps.Colors[ImPlotCol_AxisText] = ImVec4(0.82f, 0.84f, 0.87f, 1.00f);
	ps.Colors[ImPlotCol_AxisGrid] = ImVec4(0.33f, 0.35f, 0.39f, 0.50f);
	ps.Colors[ImPlotCol_AxisTick] = ImVec4(0.45f, 0.47f, 0.51f, 1.00f);
}

ImVec4 rgb(unsigned hex)
{
	return ImVec4(((hex >> 16) & 0xff) / 255.0f, ((hex >> 8) & 0xff) / 255.0f, (hex & 0xff) / 255.0f, 1.0f);
}

void configureLightColors(ImGuiStyle& st)
{
	ImGui::StyleColorsLight(&st);
	ImPlot::StyleColorsLight();

	const ImVec4 ink = rgb(0x211A1E);
	const ImVec4 white = rgb(0xFFFFFF);
	const ImVec4 paper = rgb(0xFBF8FA);
	const ImVec4 line = rgb(0xDDD1D7);
	const ImVec4 pink = rgb(0xDC8DA3);
	const ImVec4 rose = rgb(0x9D3658);
	const ImVec4 palePink = rgb(0xF3DCE4);
	const ImVec4 softPink = rgb(0xEEC5D2);
	auto* colors = st.Colors;

	colors[ImGuiCol_Text] = ink;
	colors[ImGuiCol_TextDisabled] = rgb(0x756870);
	colors[ImGuiCol_WindowBg] = white;
	colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
	colors[ImGuiCol_PopupBg] = white;
	colors[ImGuiCol_Border] = line;
	colors[ImGuiCol_TitleBg] = paper;
	colors[ImGuiCol_TitleBgActive] = palePink;
	colors[ImGuiCol_TitleBgCollapsed] = paper;
	colors[ImGuiCol_MenuBarBg] = paper;
	colors[ImGuiCol_DockingEmptyBg] = GuiHelper::backdropColor();

	colors[ImGuiCol_FrameBg] = palePink;
	colors[ImGuiCol_FrameBgHovered] = softPink;
	colors[ImGuiCol_FrameBgActive] = softPink;
	colors[ImGuiCol_Button] = pink;
	colors[ImGuiCol_ButtonHovered] = rgb(0xE59DB0);
	colors[ImGuiCol_ButtonActive] = rgb(0xD5859D);
	colors[ImGuiCol_CheckMark] = rose;
	colors[ImGuiCol_SliderGrab] = rgb(0xC77B93);
	colors[ImGuiCol_SliderGrabActive] = pink;
	colors[ImGuiCol_Header] = palePink;
	colors[ImGuiCol_HeaderHovered] = softPink;
	colors[ImGuiCol_HeaderActive] = pink;

	colors[ImGuiCol_Tab] = paper;
	colors[ImGuiCol_TabHovered] = softPink;
	colors[ImGuiCol_TabActive] = palePink;
	colors[ImGuiCol_TabUnfocused] = paper;
	colors[ImGuiCol_TabUnfocusedActive] = palePink;
	colors[ImGuiCol_TableHeaderBg] = rgb(0xF3EDF0);
	colors[ImGuiCol_TableBorderStrong] = line;
	colors[ImGuiCol_TableBorderLight] = rgb(0xEDE5E9);
	colors[ImGuiCol_TableRowBg] = white;
	colors[ImGuiCol_TableRowBgAlt] = paper;
	colors[ImGuiCol_ScrollbarBg] = paper;
	colors[ImGuiCol_ScrollbarGrab] = softPink;
	colors[ImGuiCol_ScrollbarGrabHovered] = pink;
	colors[ImGuiCol_ScrollbarGrabActive] = rose;

	colors[ImGuiCol_Separator] = line;
	colors[ImGuiCol_SeparatorHovered] = pink;
	colors[ImGuiCol_SeparatorActive] = rose;
	colors[ImGuiCol_ResizeGrip] = softPink;
	colors[ImGuiCol_ResizeGripHovered] = pink;
	colors[ImGuiCol_ResizeGripActive] = rose;
	colors[ImGuiCol_DockingPreview] = ImVec4(pink.x, pink.y, pink.z, 0.55f);
	colors[ImGuiCol_TextSelectedBg] = softPink;
	colors[ImGuiCol_NavHighlight] = rose;
	colors[ImGuiCol_DragDropTarget] = rose;
	colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.19f, 0.12f, 0.16f, 0.20f);

	auto* plotColors = ImPlot::GetStyle().Colors;
	plotColors[ImPlotCol_FrameBg] = white;
	plotColors[ImPlotCol_PlotBg] = white;
	plotColors[ImPlotCol_PlotBorder] = line;
	plotColors[ImPlotCol_LegendBg] = paper;
	plotColors[ImPlotCol_LegendBorder] = line;
	plotColors[ImPlotCol_LegendText] = ink;
	plotColors[ImPlotCol_TitleText] = ink;
	plotColors[ImPlotCol_InlayText] = ink;
	plotColors[ImPlotCol_AxisText] = rgb(0x50444C);
	plotColors[ImPlotCol_AxisGrid] = rgb(0xE8E1E5);
	plotColors[ImPlotCol_AxisTick] = rgb(0xB5A7AF);
	plotColors[ImPlotCol_AxisBgHovered] = palePink;
	plotColors[ImPlotCol_AxisBgActive] = softPink;
	plotColors[ImPlotCol_Selection] = rose;
}

bool systemUsesLightTheme()
{
#ifdef _WIN32
	DWORD value = 0;
	DWORD size = sizeof(value);
	return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
						L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS && value != 0;
#else
	return false;
#endif
}
} // namespace

void Gui::updateUiTheme()
{
	const bool light = uiTheme_ == UiTheme::Light || (uiTheme_ == UiTheme::System && systemUsesLightTheme());
	if (styleInitialized_ && GuiHelper::lightTheme == light)
		return;

	GuiHelper::lightTheme = light;
	ImGui::StyleColorsDark(&baseStyle_);
	ImPlot::StyleColorsDark();
	configureBaseStyle(baseStyle_);
	if (light)
		configureLightColors(baseStyle_);

	std::copy_n(baseStyle_.Colors, ImGuiCol_COUNT, ImGui::GetStyle().Colors);
}

static void glfw_error_callback(int error, const char* description)
{
	fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

static float getContentScale(GLFWwindow* window)
{
	float xscale;
	float yscale;
	glfwGetWindowContentScale(window, &xscale, &yscale);
	return (xscale + yscale) / 2.0f;
}

void Gui::loadFonts(float fontPx)
{
	ImGuiIO& io = ImGui::GetIO();
	const std::string notoMedium = findAsset("fonts/noto/NotoSansCJKsc-Medium.otf");
	const std::string notoBold = findAsset("fonts/noto/NotoSansCJKsc-Bold.otf");
	const std::string bodyPath = !notoMedium.empty() ? notoMedium : (!notoBold.empty() ? notoBold : findChineseFont());
	const std::string faFont = findAsset("fonts/fontawesome/fa-solid-900.ttf");

	/* Compact CJK glyph set: ~2500 common characters + the handful of extra
	   technical UI characters. This keeps the font atlas small (compatible with
	   low-end / legacy OpenGL drivers) and startup fast. */
	static ImVector<ImWchar> cjkRanges;
	if (cjkRanges.empty())
	{
		ImFontGlyphRangesBuilder builder;
		builder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
		builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
		builder.AddText("帧枚滞缀轴辑阈频纳勾缓冲识烧录兼丢弃（），。；：？！“”‘’—…×");
		builder.BuildRanges(&cjkRanges);
	}
	// Keep Han characters, capitals and digits in the same font family and at the same size.
	auto loadTextFont = [&](const std::string& path)
	{
		ImFontConfig text;
		text.SizePixels = fontPx;
		text.OversampleH = 2;
		text.OversampleV = 2;
		text.PixelSnapH = true;
		ImFont* font = path.empty() ? io.Fonts->AddFontDefault(&text) :
			io.Fonts->AddFontFromFileTTF(path.c_str(), fontPx, &text, cjkRanges.Data);
		if (!font)
			font = io.Fonts->AddFontDefault(&text);

		if (!faFont.empty())
		{
			static const ImWchar iconRanges[] = {0xf000, 0xf9ff, 0};
			ImFontConfig icons;
			icons.MergeMode = true;
			icons.DstFont = font;
			icons.OversampleH = 1;
			icons.OversampleV = 1;
			icons.PixelSnapH = true;
			io.Fonts->AddFontFromFileTTF(faFont.c_str(), fontPx, &icons, iconRanges);
		}
		return font;
	};

	uiFont_ = loadTextFont(bodyPath);
	boldFont_ = notoBold.empty() || notoBold == bodyPath ? uiFont_ : loadTextFont(notoBold);
	GuiHelper::boldFont = boldFont_;
	io.FontDefault = uiFont_;
}

void Gui::reloadFonts()
{
	ImGuiIO& io = ImGui::GetIO();
	io.Fonts->Clear();
	loadFonts(18.0f * GuiHelper::contentScale);
	io.Fonts->Build();
	if (useOpenGL3_)
	{
		ImGui_ImplOpenGL3_DestroyFontsTexture();
		ImGui_ImplOpenGL3_CreateFontsTexture();
	}
	else
	{
		ImGui_ImplOpenGL2_DestroyFontsTexture();
		ImGui_ImplOpenGL2_CreateFontsTexture();
	}
}

void Gui::mainThread(std::string externalPath)
{
	glfwSetErrorCallback(glfw_error_callback);
	if (!glfwInit())
	{
		done = true;
		return;
	}

	/* Request an OpenGL 3.0 context BEFORE creating the window. On machines
	   without a 3.x driver (VMs, remote desktop, basic display adapter), fall
	   back to a legacy context and the OpenGL2 fixed-pipeline ImGui backend so
	   the UI still renders instead of showing a black window. */
	const bool forceLegacyGL = std::getenv("GS32SCOPE_FORCE_GL2") != nullptr;
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
	const std::string windowTitle = std::string("GS32Scope | ") + projectConfigPath;
	GLFWwindow* window = forceLegacyGL ? nullptr : glfwCreateWindow(1500, 1000, windowTitle.c_str(), NULL, NULL);
	useOpenGL3_ = (window != nullptr);
	if (!window)
	{
		glfwDefaultWindowHints();
		window = glfwCreateWindow(1500, 1000, windowTitle.c_str(), NULL, NULL);
		useOpenGL3_ = false;
	}
	if (window == NULL)
	{
		fprintf(stderr, "Failed to create GLFW window\n");
#ifdef _WIN32
		MessageBoxA(nullptr, "无法创建 OpenGL 窗口，请检查显卡驱动。", "GS32Scope", MB_ICONERROR | MB_OK);
#endif
		glfwTerminate();
		done = true;
		return;
	}
	glfwMakeContextCurrent(window);
	glfwMaximizeWindow(window);

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImPlot::CreateContext();

	dpiScale_ = getContentScale(window);
	loadPreferences();
	GuiHelper::contentScale = dpiScale_ * uiScaleBaseline_ * uiScale_;

	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

	loadFonts(18.0f * GuiHelper::contentScale);

	static const ImGuiLocEntry locEntries[] = {
		{ImGuiLocKey_TableSizeOne, "调整为默认宽度"},
		{ImGuiLocKey_TableSizeAllFit, "全部适应宽度"},
		{ImGuiLocKey_TableSizeAllDefault, "全部默认宽度"},
		{ImGuiLocKey_TableResetOrder, "重置列顺序"},
		{ImGuiLocKey_WindowingMainMenuBar, "主菜单栏"},
		{ImGuiLocKey_WindowingPopup, "弹出窗口"},
		{ImGuiLocKey_WindowingUntitled, "未命名"},
		{ImGuiLocKey_DockingHideTabBar, "隐藏标签栏"},
	};
	ImGui::LocalizeRegisterEntries(locEntries, IM_ARRAYSIZE(locEntries));

	updateUiTheme();
	styleInitialized_ = true;
	applyUiStyle();

	ImGui_ImplGlfw_InitForOpenGL(window, true);
	if (useOpenGL3_)
	{
		ImGui_ImplOpenGL3_Init("#version 130");
		if (!ImGui_ImplOpenGL3_CreateDeviceObjects())
		{
			ImGui_ImplOpenGL3_Shutdown();
			useOpenGL3_ = false;
		}
	}
	if (!useOpenGL3_)
		ImGui_ImplOpenGL2_Init();
	fontsReady_ = true;
	{
		const char* glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
		const char* glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
		if (logger)
			logger->info("Renderer backend: {} | OpenGL {} | {}", useOpenGL3_ ? "OpenGL3" : "OpenGL2 (fallback)",
						 glVersion ? glVersion : "unknown", glRenderer ? glRenderer : "unknown");
	}

	fileHandler->init();

	jtagProbe = std::make_shared<Gs32JtagProbe>(logger);
	serialProbe = std::make_shared<SerialDebugProbe>();
	auto initialProbeSettings = viewerDataHandler->getProbeSettings();
	updateActiveProbe(initialProbeSettings);
	scanProbeDevices(initialProbeSettings);
	viewerDataHandler->setProbeSettings(initialProbeSettings);

	if (mcpServer)
	{
		mcpServer->setProjectInfo(projectConfigPath, projectElfPath);
		if (!mcpServer->start(mcpPort_))
			logger->warn("Failed to start MCP server on port {}", mcpPort_);
	}
	lastAutoSave_ = std::chrono::steady_clock::now();

	if (!externalPath.empty())
		openProject(externalPath);

	int lastSwapInterval = -1;
	std::string lastWindowTitle;
	auto nextSystemThemeCheck = std::chrono::steady_clock::now();
	while (!done)
	{
		if (glfwGetWindowAttrib(window, GLFW_ICONIFIED))
		{
			glfwWaitEvents();
			continue;
		}

		const bool useVsync = glfwGetWindowAttrib(window, GLFW_FOCUSED) || (viewerDataHandler->getState() == DataHandlerBase::State::RUN);
		const int swapInterval = useVsync ? 1 : 4;
		if (swapInterval != lastSwapInterval)
		{
			glfwSwapInterval(swapInterval);
			lastSwapInterval = swapInterval;
		}

		const std::string windowTitle = projectConfigPath.empty() ? "GS32Scope" : "GS32Scope - " + projectConfigPath;
		if (windowTitle != lastWindowTitle)
		{
			glfwSetWindowTitle(window, windowTitle.c_str());
			lastWindowTitle = windowTitle;
		}
		glfwPollEvents();
		const auto now = std::chrono::steady_clock::now();
		if (uiThemeApplyPending_ || (uiTheme_ == UiTheme::System && now >= nextSystemThemeCheck))
		{
			updateUiTheme();
			uiThemeApplyPending_ = false;
			nextSystemThemeCheck = now + std::chrono::seconds(1);
		}
		if (uiScaleApplyPending_)
		{
			uiScaleApplyPending_ = false;
			applyUiStyle();
		}
		if (fontReloadPending_)
		{
			fontReloadPending_ = false;
			reloadFonts();
		}
		if (useOpenGL3_)
			ImGui_ImplOpenGL3_NewFrame();
		else
			ImGui_ImplOpenGL2_NewFrame();
		ImGui_ImplGlfw_NewFrame();

		ImGui::NewFrame();
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
		drawMenu();
		drawStatusBar();
		autoSaveProjectTick();
		drawMainDockSpace();
		ImGui::PopStyleColor();

		if (showDemoWindow)
			ImPlot::ShowDemoWindow();

		if (glfwWindowShouldClose(window))
		{
			viewerDataHandler->setState(DataHandlerBase::State::STOP);

			if (configHandler->isSavingRequired(projectElfPath))
				askShouldSaveOnExit(glfwWindowShouldClose(window));
			else
				done = true;
		}
		glfwSetWindowShouldClose(window, done);
		checkShortcuts();

		drawPreferencesWindow();
		drawLeftPanel();
		drawPlotWindows();

		popup.handle();

		// Rendering
		ImGui::Render();
		int display_w, display_h;
		glfwGetFramebufferSize(window, &display_w, &display_h);
		glViewport(0, 0, display_w, display_h);
		/* Always paint the full framebuffer: docked panels leave a margin/gap that is
		   not covered by any ImGui window; without an explicit clear the backbuffer
		   can alternate between stale frames and flicker on some drivers. */
		const ImVec4 backdrop = GuiHelper::backdropColor();
		glClearColor(backdrop.x, backdrop.y, backdrop.z, backdrop.w);
		glClear(GL_COLOR_BUFFER_BIT);
		if (useOpenGL3_)
			ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
		else
			ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData());

		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			GLFWwindow* backup_current_context = glfwGetCurrentContext();
			ImGui::UpdatePlatformWindows();
			ImGui::RenderPlatformWindowsDefault();
			glfwMakeContextCurrent(backup_current_context);
		}

		glfwSwapBuffers(window);
	}

	logger->info("Exiting GUI main thread");
	viewerDataHandler->setState(DataHandlerBase::State::STOP);
	done = true;

	if (useOpenGL3_)
		ImGui_ImplOpenGL3_Shutdown();
	else
		ImGui_ImplOpenGL2_Shutdown();
	ImGui_ImplGlfw_Shutdown();
	ImGui::DestroyContext();

	glfwDestroyWindow(window);
	glfwTerminate();
	fileHandler->deinit();
}

void Gui::drawMenu()
{
	bool shouldSaveOnClose = false;
	bool shouldSaveOnNew = false;
	ImGui::BeginMainMenuBar();

	bool active = !(viewerDataHandler->getState() == DataHandlerBase::State::RUN);

	if (ImGui::BeginMenu("文件"))
	{
		if (ImGui::MenuItem("新建"))
			shouldSaveOnNew = true;

		if (ImGui::MenuItem("打开", "Ctrl+O"))
			openProject();

		if (ImGui::MenuItem("保存", "Ctrl+S", false, (!projectConfigPath.empty())))
			saveProject();

		if (ImGui::MenuItem("另存为…"))
			saveProjectAs();

		if (ImGui::MenuItem("导出图片", "Ctrl+P", false, plotHandler->getPlotsCount() > 0))
			savePlotsToPng();

		if (ImGui::MenuItem("退出"))
			shouldSaveOnClose = true;

		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("选项"))
	{
		ImGui::MenuItem("采集设置", NULL, &showAcqusitionSettingsWindow, active);
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("设置"))
	{
		ImGui::MenuItem("首选项", NULL, &showPreferencesWindow, true);
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("帮助"))
	{
		if (ImGui::MenuItem("文档"))
		{
#ifdef _WIN32
			const auto manual = exeDirectory() / L"GS32Scope用户手册.pdf";
			SHELLEXECUTEINFOW launch = {};
			launch.cbSize = sizeof(launch);
			launch.fMask = SEE_MASK_FLAG_NO_UI;
			launch.lpVerb = L"open";
			launch.lpFile = manual.c_str();
			launch.nShow = SW_SHOWNORMAL;
			std::error_code error;
			if (!std::filesystem::is_regular_file(manual, error) || !ShellExecuteExW(&launch))
			{
				launch.lpFile = L"https://www.gejian-semi.com/";
				ShellExecuteExW(&launch);
			}
#endif
		}
		ImGui::EndMenu();
	}

	const bool sampling = viewerDataHandler->getState() == DataHandlerBase::State::RUN;
	const char* badgeText = sampling ? "已连接" : "未连接";
	const ImVec4 badgeColor = sampling ? GuiHelper::green : GuiHelper::red;
	const float scale = GuiHelper::contentScale;
	std::ostringstream rate;
	rate << "采样率: " << std::fixed << std::setprecision(2) << viewerDataHandler->getAverageSamplingFrequency() << " Hz";
	const std::string rateText = rate.str();
	const float rateWidth = ImGui::CalcTextSize(rateText.c_str()).x;

	GuiHelper::pushBoldFont();
	const ImVec2 badgeTextSize = ImGui::CalcTextSize(badgeText);
	const float badgeMaxTextWidth = std::max(ImGui::CalcTextSize("已连接").x, ImGui::CalcTextSize("未连接").x);
	const float badgePadX = std::round(5.0f * scale);
	const float badgeGap = std::round(8.0f * scale);
	const ImVec2 badgeSize(badgeMaxTextWidth + 2 * badgePadX, ImGui::GetFrameHeight());
	GuiHelper::popBoldFont();

	const float rateMinWidth = ImGui::CalcTextSize("采样率: 99999.99 Hz").x;
	const float rateSlotWidth = std::max(rateMinWidth, rateWidth);
	const float groupWidth = badgeSize.x + badgeGap + rateSlotWidth;
	const float rightEdge = ImGui::GetWindowWidth() - std::round(12.0f * scale);
	const float groupStart = rightEdge - groupWidth;
	if (groupStart >= ImGui::GetCursorPosX())
	{
		ImGui::SetCursorPosX(groupStart);
		GuiHelper::pushBoldFont();
		const ImVec2 badgePos = ImGui::GetCursorScreenPos();
		const ImVec2 badgeEnd(badgePos.x + badgeSize.x, badgePos.y + badgeSize.y);
		auto* draw = ImGui::GetWindowDrawList();
		draw->AddRectFilled(badgePos, badgeEnd, ImGui::GetColorU32(badgeColor), 5.0f * scale);
		draw->AddText(ImVec2(badgePos.x + (badgeSize.x - badgeTextSize.x) * 0.5f,
							 badgePos.y + (badgeSize.y - badgeTextSize.y) * 0.5f),
					  IM_COL32(255, 255, 255, 255), badgeText);
		ImGui::Dummy(badgeSize);
		GuiHelper::popBoldFont();
		ImGui::SameLine(0.0f, badgeGap);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(rateText.c_str());
	}

	ImGui::EndMainMenuBar();
	askShouldSaveOnExit(shouldSaveOnClose);
	askShouldSaveOnNew(shouldSaveOnNew);
}

void Gui::drawStartButton(DataHandlerBase* activeDataHandler)
{
	bool shouldDisableButton = false;
	ImGui::BeginDisabled(shouldDisableButton);

	DataHandlerBase::State state = activeDataHandler->getState();
	const std::string readerError = activeDataHandler->getLastReaderError();

	if (state == DataHandlerBase::State::RUN)
	{
		ImGui::PushStyleColor(ImGuiCol_Button, GuiHelper::green);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, GuiHelper::greenLight);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, GuiHelper::greenLightDim);
	}
	else if (!readerError.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Button, GuiHelper::red);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, GuiHelper::redLight);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, GuiHelper::redLightDim);
	}
	else
	{
		ImGui::PushStyleColor(ImGuiCol_Button, GuiHelper::lightTheme ? rgb(0xECE3E8) : GuiHelper::orange);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, GuiHelper::lightTheme ? rgb(0xE8D5DE) : GuiHelper::orangeLight);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, GuiHelper::lightTheme ? rgb(0xDFC7D3) : GuiHelper::orangeLightDim);
	}

	const float available = ImGui::GetContentRegionAvail().x;
	const float buttonGap = ImGui::GetStyle().ItemSpacing.x;
	const float singleWidth = std::clamp(available * 0.25f, 96.0f * GuiHelper::contentScale, 150.0f * GuiHelper::contentScale);
	const float mainWidth = (available > singleWidth + buttonGap) ? (available - singleWidth - buttonGap) : available;
	const float bigButtonH = 50.0f * GuiHelper::contentScale;

	std::string runLabel;
	if (state == DataHandlerBase::State::RUN)
	{
		if (viewerDataHandler->isWaitingForTrigger())
			runLabel = "等待触发…";
		else if (viewerDataHandler->isCapturingTrigger())
			runLabel = "已触发";
		else
			runLabel = "采样中";
	}
	else
		runLabel = readerError.empty() ? "已停止" : "错误";
	const bool useWhiteText = GuiHelper::lightTheme && (state == DataHandlerBase::State::RUN || !readerError.empty());
	if (useWhiteText)
		ImGui::PushStyleColor(ImGuiCol_Text, GuiHelper::white);
	GuiHelper::pushBoldFont();
	const bool startClicked = ImGui::Button((runLabel + "###acquisitionToggle").c_str(), ImVec2(mainWidth, bigButtonH)) ||
		(ImGui::IsKeyPressed(ImGuiKey_Space, false) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));
	GuiHelper::popBoldFont();
	if (useWhiteText)
		ImGui::PopStyleColor();
	if (ImGui::IsItemHovered())
	{
		if (readerError.empty())
			ImGui::SetTooltip("%s", state == DataHandlerBase::State::RUN ? "停止采集（空格）" : "开始采集（空格）");
		else
		{
			ImGui::BeginTooltip();
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
			ImGui::TextUnformatted(readerError.c_str());
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}
	}
	if (startClicked)
	{
		if (state == DataHandlerBase::State::STOP)
		{
			logger->info("Start clicked!");
			plotHandler->eraseAllPlotData();
			viewerDataHandler->setSingleShot(false);
			activeDataHandler->setState(DataHandlerBase::State::RUN);
		}
		else
		{
			logger->info("Stop clicked!");
			activeDataHandler->setState(DataHandlerBase::State::STOP);
		}
	}
	ImGui::PopStyleColor(3);

	ImGui::SameLine();
	ImGui::BeginDisabled(shouldDisableButton || state == DataHandlerBase::State::RUN);
	GuiHelper::pushBoldFont();
	const bool singleClicked = ImGui::Button("单次", ImVec2(singleWidth, bigButtonH));
	GuiHelper::popBoldFont();
	if (singleClicked)
	{
		logger->info("Single clicked!");
		plotHandler->eraseAllPlotData();
		viewerDataHandler->setSingleShot(true);
		activeDataHandler->setState(DataHandlerBase::State::RUN);
	}
	ImGui::EndDisabled();
	ImGui::EndDisabled();
}

void Gui::drawAcqusitionSettingsWindow()
{
	if (showAcqusitionSettingsWindow)
		ImGui::OpenPopup("采集设置");

	static bool wasAcqOpen = false;
	if (showAcqusitionSettingsWindow && !wasAcqOpen)
		acqScanRequested_ = true;
	wasAcqOpen = showAcqusitionSettingsWindow;

	if (GuiHelper::beginSettingsDialog("采集设置", &showAcqusitionSettingsWindow, 710))
	{
		const float buttonHeight = ImGui::GetFrameHeight();
		acqusitionSettingsViewer();
		acqusitionErrorPopup.handle();

		ImGui::Separator();
		if (ImGui::Button("完成", ImVec2(ImGui::GetContentRegionAvail().x, buttonHeight)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			showAcqusitionSettingsWindow = false;
			ImGui::CloseCurrentPopup();
		}

		ImGui::EndPopup();
	}
}


void Gui::askShouldSaveOnExit(bool shouldOpenPopup)
{
	if (shouldOpenPopup)
		ImGui::OpenPopup("保存？");

	auto onYes = [&]()
	{
		viewerDataHandler->setState(DataHandlerBase::State::STOP);
		done = true;
		if (!saveProject())
			saveProjectAs();
	};

	auto onNo = [&]()
	{
		viewerDataHandler->setState(DataHandlerBase::State::STOP);
		done = true;
	};
	auto onCancel = [&]()
	{ done = false; };

	if (variableHandler->isEmpty() && projectElfPath.empty() && shouldOpenPopup)
	{
		viewerDataHandler->setState(DataHandlerBase::State::STOP);
		done = true;
	}

	GuiHelper::showQuestionBox("保存？", "是否保存当前配置？\n", onYes, onNo, onCancel);
}

void Gui::askShouldSaveOnNew(bool shouldOpenPopup)
{
	auto onNo = [&]()
	{
		variableHandler->clear();
		plotHandler->removeAllPlots();
		plotGroupHandler->removeAllGroups();
		projectElfPath = "";
		projectConfigPath = "";
		refreshMcpProjectInfo();
	};

	if (variableHandler->isEmpty() && projectElfPath.empty() && shouldOpenPopup)
		onNo();
	else if (shouldOpenPopup)
		ImGui::OpenPopup("保存配置？");

	auto onYes = [&]()
	{
		if (!saveProject())
			saveProjectAs();
		onNo();
	};

	GuiHelper::showQuestionBox("保存配置？", "是否保存当前配置？\n", onYes, onNo, []() {});
}

bool Gui::saveProject()
{
	if (!projectConfigPath.empty())
	{
		const bool ok = configHandler->saveConfigFile(projectElfPath, "");
		if (ok)
		{
			lastAutoSave_ = std::chrono::steady_clock::now();
			refreshMcpProjectInfo();
		}
		return ok;
	}
	return false;
}

bool Gui::saveProjectAs()
{
	std::string path = fileHandler->saveFile(std::pair<std::string, std::string>("项目文件", "cfg"));
	if (path != "")
	{
		std::string elf = projectElfPath;
		if (!elf.empty() && std::filesystem::path(elf).is_relative())
		{
			const auto absolute = convertProjectPathToAbsolute(elf);
			std::error_code ec;
			auto relative = std::filesystem::relative(absolute, std::filesystem::path(path).parent_path(), ec);
			elf = ec || relative.empty() ? absolute : relative.string();
		}
		if (!configHandler->saveConfigFile(elf, path))
			return false;
		projectElfPath = elf;
		projectConfigPath = path;
		logger->info("Project config path: {}", projectConfigPath);
		lastAutoSave_ = std::chrono::steady_clock::now();
		refreshMcpProjectInfo();
		return true;
	}
	return false;
}

bool Gui::openProject(std::string externalPath)
{
	std::string path = "";

	if (externalPath.empty())
		path = fileHandler->openFile(std::pair<std::string, std::string>("项目文件", "cfg"));
	else
		path = externalPath;

	if (path != "")
	{
		projectConfigPath = path;
		configHandler->changeConfigFile(projectConfigPath);
		variableHandler->clear();
		plotHandler->removeAllPlots();
		configHandler->readConfigFile(projectElfPath);

		/* Global general settings stay authoritative for memory limit / log directory. */
		{
			auto settings = viewerDataHandler->getSettings();
			settings.sampleMemoryLimitMB = sampleMemoryLimitMB_;
			if (!logDirectory_.empty())
				settings.logFilePath = logDirectory_;
			viewerDataHandler->setSettings(settings);
		}

		logger->info("Project config path: {}", projectConfigPath);
		devicesList.clear();
		serialPorts.clear();
		detectedSerial.reset();
		serialDetectionError.clear();
		detectedRecorder.reset();
		recorderDetectionError.clear();
		updateActiveProbe(viewerDataHandler->getProbeSettings());
		lastAutoSave_ = std::chrono::steady_clock::now();
		refreshMcpProjectInfo();

		return true;
	}
	return false;
}

bool Gui::openElfFile()
{
	std::string path = fileHandler->openFile({"ELF 文件", "elf"});

	if (path != "")
	{
		std::error_code ec;
		std::filesystem::path relPath;
		if (!projectConfigPath.empty())
			relPath = std::filesystem::relative(path, std::filesystem::path(projectConfigPath).parent_path(), ec);
		if (relPath != "")
			projectElfPath = relPath.string();
		else
			projectElfPath = path;

		logger->info("Project elf file path: {}", projectElfPath);
		refreshMcpProjectInfo();
		return true;
	}
	return false;
}

bool Gui::openLogDirectory(std::string& logDirectory)
{
	std::string path = fileHandler->openDirectory({"", ""});

	if (path != "")
	{
		logDirectory = path;
		logger->info("Log directory: {}", path);
		return true;
	}
	return false;
}

void Gui::checkShortcuts()
{
	const ImGuiIO& io = ImGui::GetIO();
	bool wasSaved = false;

	if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O))
		openProject();
	else if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S))
	{
		saveProjectAs();
	}
	else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S))
	{
		wasSaved = saveProject();
		if (!wasSaved)
			saveProjectAs();

		popup.show("提示", "保存成功！", 0.65f);
	}
	else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_P))
	{
		savePlotsToPng();
	}
}

void Gui::showChangeFormatPopup(const char* text, Plot& plt, const std::string& name)
{
	int format = static_cast<int>(plt.getSeriesDisplayFormat(name));

	if (plt.getSeries(name)->var->getType() == Variable::Type::F32)
		return;

	if (ImGui::BeginPopupContextItem(name.c_str()))
	{
		if (ImGui::RadioButton("十进制", &format, 0))
			ImGui::CloseCurrentPopup();
		if (ImGui::RadioButton("十六进制", &format, 1))
			ImGui::CloseCurrentPopup();
		if (ImGui::RadioButton("二进制", &format, 2))
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	plt.setSeriesDisplayFormat(name, static_cast<Plot::displayFormat>(format));
}
