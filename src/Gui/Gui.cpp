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

#ifdef _WIN32
#include <windows.h>
#endif
#include <GL/gl.h>

Gui::Gui(PlotHandler* plotHandler, VariableHandler* variableHandler, ConfigHandler* configHandler, PlotGroupHandler* plotGroupHandler, IFileHandler* fileHandler, ViewerDataHandler* viewerDataHandler, std::atomic<bool>& done, std::mutex* mtx, spdlog::logger* logger, std::string& projectPath) : plotHandler(plotHandler), variableHandler(variableHandler), configHandler(configHandler), plotGroupHandler(plotGroupHandler), fileHandler(fileHandler), viewerDataHandler(viewerDataHandler), done(done), mtx(mtx), logger(logger)
{
	plotEditWindow = std::make_shared<PlotEditWindow>(plotHandler, plotGroupHandler, variableHandler);
	plotsTree = std::make_shared<PlotsTree>(viewerDataHandler, plotHandler, plotGroupHandler, variableHandler, plotEditWindow, fileHandler, logger);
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
	uiScale_ = 1.0f;
	floatPrecision_ = 6;
	projectAutoSave_ = true;
	sampleMemoryLimitMB_ = 1024;
	usageStatistics_ = false;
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
		try
		{
			const std::string scale = ini["general"].get("ui_scale");
			if (!scale.empty())
				uiScale_ = std::stof(scale) / 100.0f;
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
			const std::string usage = ini["general"].get("usage_statistics");
			if (!usage.empty())
				usageStatistics_ = usage == "true";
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
	uiScale_ = std::clamp(uiScale_, 0.75f, 2.0f);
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
	ini["general"]["ui_scale"] = std::to_string(int(std::lround(uiScale_ * 100.0f)));
	ini["general"]["float_precision"] = std::to_string(floatPrecision_);
	ini["general"]["project_auto_save"] = projectAutoSave_ ? "true" : "false";
	ini["general"]["log_directory"] = logDirectory_;
	ini["general"]["sample_memory_limit_mb"] = std::to_string(sampleMemoryLimitMB_);
	ini["general"]["usage_statistics"] = usageStatistics_ ? "true" : "false";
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
	GuiHelper::contentScale = dpiScale_ * uiScale_;
	GuiHelper::floatPrecision = floatPrecision_;
	Plot::floatPrecision = floatPrecision_;
	if (styleInitialized_)
	{
		ImGui::GetStyle() = baseStyle_;
		ImGui::GetStyle().ScaleAllSizes(GuiHelper::contentScale);
	}
	ImGui::GetIO().FontGlobalScale = uiScale_;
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
	st.WindowRounding = 12.0f;
	st.ChildRounding = 10.0f;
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
	st.WindowPadding = ImVec2(12, 12);
	st.FramePadding = ImVec2(10, 6);
	st.ItemSpacing = ImVec2(8, 6);
	st.ItemInnerSpacing = ImVec2(6, 5);
	st.CellPadding = ImVec2(8, 5);
	st.ScrollbarSize = 16.0f;
	st.GrabMinSize = 12.0f;

	st.Colors[ImGuiCol_Text] = ImVec4(0.90f, 0.91f, 0.93f, 1.00f);
	st.Colors[ImGuiCol_TextDisabled] = ImVec4(0.46f, 0.48f, 0.52f, 1.00f);
	st.Colors[ImGuiCol_WindowBg] = ImVec4(0.110f, 0.110f, 0.120f, 1.00f);
	st.Colors[ImGuiCol_ChildBg] = ImVec4(0.085f, 0.085f, 0.090f, 1.00f);
	st.Colors[ImGuiCol_PopupBg] = ImVec4(0.105f, 0.105f, 0.115f, 1.00f);
	st.Colors[ImGuiCol_Border] = ImVec4(0.225f, 0.235f, 0.255f, 1.00f);
	st.Colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
	st.Colors[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.20f, 0.31f, 1.00f);
	st.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.16f, 0.27f, 0.41f, 1.00f);
	st.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.34f, 0.51f, 1.00f);
	st.Colors[ImGuiCol_TitleBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.00f);
	st.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.13f, 0.15f, 0.18f, 1.00f);
	st.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.115f, 0.115f, 0.125f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.08f, 0.08f, 0.09f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.27f, 0.30f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.34f, 0.37f, 0.42f, 1.00f);
	st.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.42f, 0.46f, 0.52f, 1.00f);
	st.Colors[ImGuiCol_CheckMark] = ImVec4(0.30f, 0.60f, 0.95f, 1.00f);
	st.Colors[ImGuiCol_SliderGrab] = ImVec4(0.25f, 0.47f, 0.72f, 1.00f);
	st.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.34f, 0.60f, 0.88f, 1.00f);
	st.Colors[ImGuiCol_Button] = ImVec4(0.16f, 0.28f, 0.43f, 1.00f);
	st.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.38f, 0.58f, 1.00f);
	st.Colors[ImGuiCol_ButtonActive] = ImVec4(0.12f, 0.22f, 0.35f, 1.00f);
	st.Colors[ImGuiCol_Header] = ImVec4(0.17f, 0.20f, 0.25f, 1.00f);
	st.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.29f, 0.39f, 1.00f);
	st.Colors[ImGuiCol_HeaderActive] = ImVec4(0.24f, 0.34f, 0.47f, 1.00f);
	st.Colors[ImGuiCol_Separator] = ImVec4(0.23f, 0.24f, 0.27f, 1.00f);
	st.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.35f, 0.45f, 0.60f, 1.00f);
	st.Colors[ImGuiCol_SeparatorActive] = ImVec4(0.40f, 0.55f, 0.75f, 1.00f);
	st.Colors[ImGuiCol_ResizeGrip] = ImVec4(0.22f, 0.28f, 0.38f, 0.60f);
	st.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.30f, 0.42f, 0.60f, 0.80f);
	st.Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.35f, 0.52f, 0.78f, 0.90f);
	st.Colors[ImGuiCol_Tab] = ImVec4(0.14f, 0.15f, 0.17f, 1.00f);
	st.Colors[ImGuiCol_TabHovered] = ImVec4(0.22f, 0.35f, 0.53f, 1.00f);
	st.Colors[ImGuiCol_TabActive] = ImVec4(0.18f, 0.31f, 0.48f, 1.00f);
	st.Colors[ImGuiCol_TabUnfocused] = ImVec4(0.13f, 0.14f, 0.16f, 1.00f);
	st.Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.16f, 0.24f, 0.35f, 1.00f);
	st.Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.17f, 0.18f, 0.20f, 1.00f);
	st.Colors[ImGuiCol_TableBorderStrong] = ImVec4(0.23f, 0.24f, 0.27f, 1.00f);
	st.Colors[ImGuiCol_TableBorderLight] = ImVec4(0.18f, 0.19f, 0.21f, 1.00f);
	st.Colors[ImGuiCol_TableRowBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.00f);
	st.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(0.125f, 0.125f, 0.135f, 1.00f);
	st.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.22f, 0.38f, 0.58f, 0.60f);
	st.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.02f, 0.03f, 0.55f);

	ImPlotStyle& ps = ImPlot::GetStyle();
	ps.PlotBorderSize = 1.0f;
	ps.PlotPadding = ImVec2(10, 10);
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
} // namespace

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

void Gui::mainThread(std::string externalPath)
{
	glfwSetErrorCallback(glfw_error_callback);
	if (!glfwInit())
		return;

	GLFWwindow* window = glfwCreateWindow(1500, 1000, (std::string("GS32Scope | ") + projectConfigPath).c_str(), NULL, NULL);
	if (window == NULL)
		return;
	glfwMakeContextCurrent(window);
	glfwMaximizeWindow(window);

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImPlot::CreateContext();

	dpiScale_ = getContentScale(window);
	loadPreferences();
	GuiHelper::contentScale = dpiScale_ * uiScale_;

	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

	const float fontPx = 18.0f * dpiScale_;
	const std::string interFont = findAsset("fonts/inter/Inter_18pt-Regular.ttf");
	const std::string interBoldFont = findAsset("fonts/inter/Inter_28pt-Bold.ttf");
	const std::string notoMedium = findAsset("fonts/noto/NotoSansCJKsc-Medium.otf");
	const std::string notoBold = findAsset("fonts/noto/NotoSansCJKsc-Bold.otf");
	const std::string systemCjk = findChineseFont();
	const std::string cjkFontPath = !notoMedium.empty() ? notoMedium : systemCjk;
	const std::string cjkBoldPath = !notoBold.empty() ? notoBold : cjkFontPath;
	const std::string faFont = findAsset("fonts/fontawesome/fa-solid-900.ttf");

	auto addMergedFont = [&](const std::string& path, ImFont* target)
	{
		if (target && !path.empty())
		{
			ImFontConfig merged;
			merged.MergeMode = true;
			merged.FontNo = 0;
			merged.OversampleH = 2;
			merged.OversampleV = 2;
			merged.PixelSnapH = true;
			io.Fonts->AddFontFromFileTTF(path.c_str(), fontPx, &merged, io.Fonts->GetGlyphRangesChineseFull());
		}
		if (target && !faFont.empty())
		{
			static const ImWchar faRanges[] = {0xf000, 0xf9ff, 0};
			ImFontConfig merged;
			merged.MergeMode = true;
			merged.OversampleH = 1;
			merged.OversampleV = 1;
			merged.PixelSnapH = true;
			io.Fonts->AddFontFromFileTTF(faFont.c_str(), fontPx, &merged, faRanges);
		}
	};

	ImFont* uiFont = nullptr;
	if (!interFont.empty())
	{
		ImFontConfig cfg;
		cfg.OversampleH = 2;
		cfg.OversampleV = 2;
		cfg.PixelSnapH = true;
		uiFont = io.Fonts->AddFontFromFileTTF(interFont.c_str(), fontPx, &cfg, io.Fonts->GetGlyphRangesDefault());
	}
	if (!uiFont && !cjkFontPath.empty())
	{
		ImFontConfig cfg;
		cfg.FontNo = 0;
		cfg.OversampleH = 2;
		cfg.OversampleV = 2;
		cfg.PixelSnapH = true;
		uiFont = io.Fonts->AddFontFromFileTTF(cjkFontPath.c_str(), fontPx, &cfg, io.Fonts->GetGlyphRangesChineseFull());
	}
	if (uiFont && !interFont.empty())
		addMergedFont(cjkFontPath, uiFont);

	ImFont* boldFont = nullptr;
	if (!interBoldFont.empty())
	{
		ImFontConfig cfg;
		cfg.OversampleH = 2;
		cfg.OversampleV = 2;
		cfg.PixelSnapH = true;
		boldFont = io.Fonts->AddFontFromFileTTF(interBoldFont.c_str(), fontPx, &cfg, io.Fonts->GetGlyphRangesDefault());
	}
	if (!boldFont && !cjkBoldPath.empty())
	{
		ImFontConfig cfg;
		cfg.FontNo = 0;
		cfg.OversampleH = 2;
		cfg.OversampleV = 2;
		cfg.PixelSnapH = true;
		boldFont = io.Fonts->AddFontFromFileTTF(cjkBoldPath.c_str(), fontPx, &cfg, io.Fonts->GetGlyphRangesChineseFull());
	}
	if (boldFont && !interBoldFont.empty())
		addMergedFont(cjkBoldPath, boldFont);
	if (!boldFont)
		boldFont = uiFont;
	boldFont_ = boldFont;
	GuiHelper::boldFont = boldFont;

	if (!uiFont)
	{
		ImFontConfig cfg;
		cfg.SizePixels = fontPx;
		uiFont = io.Fonts->AddFontDefault(&cfg);
	}
	io.FontDefault = uiFont;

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

	ImGui::StyleColorsDark();
	ImPlot::StyleColorsDark();
	configureBaseStyle(ImGui::GetStyle());
	baseStyle_ = ImGui::GetStyle();
	styleInitialized_ = true;
	applyUiStyle();

	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
	ImGui_ImplGlfw_InitForOpenGL(window, true);
	ImGui_ImplOpenGL3_Init("#version 130");

	ImGuiWindowClass window_class;
	window_class.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;

	fileHandler->init();

	jtagProbe = std::make_shared<Gs32JtagProbe>(logger);
	debugProbeDevice = jtagProbe;
	viewerDataHandler->setDebugProbe(debugProbeDevice);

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

		const std::string windowTitle = std::string("GS32Scope - ") + projectConfigPath;
		if (windowTitle != lastWindowTitle)
		{
			glfwSetWindowTitle(window, windowTitle.c_str());
			lastWindowTitle = windowTitle;
		}
		glfwPollEvents();
		ImGui_ImplOpenGL3_NewFrame();
		ImGui_ImplGlfw_NewFrame();

		ImGui::NewFrame();
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.060f, 0.060f, 0.065f, 1.00f));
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

		drawAboutWindow();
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
		glClearColor(0.045f, 0.045f, 0.050f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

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

	ImGui_ImplOpenGL3_Shutdown();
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

		if (ImGui::MenuItem("保存图表为 PNG", "Ctrl+P", false, plotHandler->getPlotsCount() > 0))
			savePlotsToPng();

		if (ImGui::MenuItem("退出"))
			shouldSaveOnClose = true;

		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("选项"))
	{
		ImGui::MenuItem("采集设置…", NULL, &showAcqusitionSettingsWindow, active);
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("设置"))
	{
		ImGui::MenuItem("常规…", NULL, &showPreferencesWindow, true);
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("帮助"))
	{
		if (ImGui::MenuItem("文档"))
			openWebsite("https://github.com/Lee-Stone/gs32scope");
		if (ImGui::MenuItem("关于", NULL, &showAboutWindow, true))
			;
		ImGui::EndMenu();
	}

	const bool sampling = viewerDataHandler->getState() == DataHandlerBase::State::RUN;
	const float statusWidth = 265.0f * GuiHelper::contentScale;
	ImGui::SetCursorPosX(ImGui::GetWindowSize().x - statusWidth);
	const char* badgeText = sampling ? "已连接" : "未连接";
	const ImVec4 badgeColor = sampling ? GuiHelper::green : GuiHelper::red;
	if (boldFont_)
		ImGui::PushFont(boldFont_);
	const ImVec2 textSize = ImGui::CalcTextSize(badgeText);
	if (boldFont_)
		ImGui::PopFont();
	const ImVec2 badgePad(8.0f * GuiHelper::contentScale, 4.0f * GuiHelper::contentScale);
	const ImVec2 badgePos = ImGui::GetCursorScreenPos();
	const ImVec2 badgeSize(textSize.x + badgePad.x * 2.0f, textSize.y + badgePad.y * 2.0f);
	const ImVec2 badgeEnd(badgePos.x + badgeSize.x, badgePos.y + badgeSize.y);
	ImGui::GetWindowDrawList()->AddRectFilled(badgePos, badgeEnd,
		ImGui::GetColorU32(badgeColor), 5.0f * GuiHelper::contentScale);
	if (boldFont_)
		ImGui::PushFont(boldFont_);
	ImGui::GetWindowDrawList()->AddText(ImVec2(badgePos.x + badgePad.x, badgePos.y + badgePad.y),
		IM_COL32(255, 255, 255, 255), badgeText);
	if (boldFont_)
		ImGui::PopFont();
	ImGui::Dummy(badgeSize);
	ImGui::SameLine();
	GuiHelper::drawDescriptionWithNumber("采样率: ", viewerDataHandler->getAverageSamplingFrequency(), " Hz", 2);

	ImGui::EndMainMenuBar();
	askShouldSaveOnExit(shouldSaveOnClose);
	askShouldSaveOnNew(shouldSaveOnNew);
}

void Gui::drawStartButton(DataHandlerBase* activeDataHandler)
{
	bool shouldDisableButton = (!devicesList.empty() && devicesList.front() == noDevices);
	ImGui::BeginDisabled(shouldDisableButton);

	DataHandlerBase::State state = activeDataHandler->getState();

	if (state == DataHandlerBase::State::RUN)
	{
		ImGui::PushStyleColor(ImGuiCol_Button, GuiHelper::green);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, GuiHelper::greenLight);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, GuiHelper::greenLightDim);
	}
	else if (state == DataHandlerBase::State::STOP)
	{
		if (activeDataHandler->getLastReaderError() != "")
		{
			ImGui::PushStyleColor(ImGuiCol_Button, GuiHelper::red);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, GuiHelper::redLight);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, GuiHelper::redLightDim);
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, GuiHelper::orange);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, GuiHelper::orangeLight);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, GuiHelper::orangeLightDim);
		}
	}

	const float available = ImGui::GetContentRegionAvail().x;
	const float buttonGap = ImGui::GetStyle().ItemSpacing.x;
	const float singleWidth = std::clamp(available * 0.28f, 96.0f * GuiHelper::contentScale, 150.0f * GuiHelper::contentScale);
	const float mainWidth = (available > singleWidth + buttonGap) ? (available - singleWidth - buttonGap) : available;
	const float bigButtonH = 56.0f * GuiHelper::contentScale;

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
		runLabel = viewerStateMap.at(state);
	if (!activeDataHandler->getLastReaderError().empty())
		runLabel += " " + activeDataHandler->getLastReaderError();
	GuiHelper::pushBoldFont();
	const bool startClicked = ImGui::Button(runLabel.c_str(), ImVec2(mainWidth, bigButtonH)) ||
		(ImGui::IsKeyPressed(ImGuiKey_Space, false) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));
	GuiHelper::popBoldFont();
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

	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(920 * GuiHelper::contentScale, 820 * GuiHelper::contentScale));
	if (ImGui::BeginPopupModal("采集设置", &showAcqusitionSettingsWindow, 0))
	{
		const float buttonHeight = ImGui::GetFrameHeight();
		const float scrollHeight = ImGui::GetContentRegionAvail().y - buttonHeight - ImGui::GetStyle().ItemSpacing.y * 2.0f;
		if (ImGui::BeginChild("##acquisitionScroll", ImVec2(-FLT_MIN, scrollHeight), false))
		{
			acqusitionSettingsViewer();
			acqusitionErrorPopup.handle();
		}
		ImGui::EndChild();

		ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, ImGui::GetWindowSize().y - buttonHeight - ImGui::GetStyle().WindowPadding.y));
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
		done = true;
		if (!saveProject())
			saveProjectAs();
	};

	auto onNo = [&]()
	{ done = true; };
	auto onCancel = [&]()
	{ done = false; };

	if (variableHandler->isEmpty() && projectElfPath.empty() && shouldOpenPopup)
		done = true;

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
		projectConfigPath = path;
		configHandler->saveConfigFile(projectElfPath, projectConfigPath);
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
		debugProbeDevice = jtagProbe;
		viewerDataHandler->setDebugProbe(debugProbeDevice);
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
		std::filesystem::path relPath = std::filesystem::relative(path, std::filesystem::path(projectConfigPath).parent_path());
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
