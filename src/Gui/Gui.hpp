#ifndef _GUI_HPP
#define _GUI_HPP

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "ConfigHandler.hpp"
#include "GuiPlotEdit.hpp"
#include "GuiPlotsTree.hpp"
#include "GuiVarTable.hpp"
#include "GuiVariablesEdit.hpp"
#include "IDebugProbe.hpp"
#include "IFileHandler.hpp"
#include "ImguiPlugins.hpp"
#include "McpServer.hpp"
#include "Plot.hpp"
#include "PlotGroupHandler.hpp"
#include "Popup.hpp"
#include "SerialDebugProbe.hpp"
#include "VariableHandler.hpp"
#include "ViewerDataHandler.hpp"
#include "imgui.h"
#include "implot.h"

class Gui
{
   public:
	Gui(PlotHandler* plotHandler, VariableHandler* variableHandler, ConfigHandler* configHandler, PlotGroupHandler* plotGroupHandler, IFileHandler* fileHandler, ViewerDataHandler* viewerDataHandler, std::atomic<bool>& done, std::mutex* mtx, spdlog::logger* logger, std::string& projectPath);
	~Gui();

   private:
	static constexpr bool showDemoWindow = false;

	const std::map<DataHandlerBase::State, std::string> viewerStateMap{{DataHandlerBase::State::RUN, "采样中"}, {DataHandlerBase::State::STOP, "已停止"}};

	std::thread threadHandle;
	PlotHandler* plotHandler;
	VariableHandler* variableHandler;
	ConfigHandler* configHandler;
	PlotGroupHandler* plotGroupHandler;

	std::string projectConfigPath;
	std::string projectElfPath;
	bool showAcqusitionSettingsWindow = false;
	bool showPreferencesWindow = false;

	/* General preferences (persisted in %APPDATA%/GS32Scope/general.ini). */
	enum class UiTheme { Light, Dark, System };
	UiTheme uiTheme_ = UiTheme::Dark;
	bool uiThemeApplyPending_ = false;
	static constexpr float uiScaleBaseline_ = 1.45f;
	static constexpr int minUiScalePercent_ = 50;
	static constexpr int maxUiScalePercent_ = 140;
	float uiScale_ = 1.0f;
	int uiScalePreviewPercent_ = 100;
	bool uiScaleApplyPending_ = false;
	float dpiScale_ = 1.0f;
	int   floatPrecision_ = 6;     /* 0..9, persisted */
	bool  projectAutoSave_ = true;
	std::string logDirectory_;
	uint32_t sampleMemoryLimitMB_ = 1024;
	std::string screenshotDirectory_;
	std::string screenshotFileName_ = "GS32Scope_screenshot";
	bool  screenshotIncrement_ = true;
	bool  screenshotAskLocation_ = false;
	uint32_t mcpPort_ = 8765;

	ImGuiStyle baseStyle_{};
	bool styleInitialized_ = false;

	std::string statusMessage_ = "就绪";

	IFileHandler* fileHandler;
	ViewerDataHandler* viewerDataHandler;

	std::shared_ptr<IDebugProbe> jtagProbe;
	std::shared_ptr<SerialDebugProbe> serialProbe;
	std::shared_ptr<IDebugProbe> debugProbeDevice;
	std::vector<std::string> devicesList{};
	std::vector<std::string> serialPorts;
	std::optional<SerialDebugProbe::DriverInfo> detectedSerial;
	std::string serialDetectionError;
	std::optional<ViewerDataHandler::RecorderInfo> detectedRecorder;
	std::string recorderDetectionError;
	void updateActiveProbe(const IDebugProbe::DebugProbeSettings& settings);
	void scanProbeDevices(IDebugProbe::DebugProbeSettings& settings);
	bool drawProbeDeviceSelector(const char* id, IDebugProbe::DebugProbeSettings& settings);

	std::atomic<bool>& done;

	Popup popup;
	Popup acqusitionErrorPopup;

	std::mutex* mtx;

	spdlog::logger* logger;

	std::shared_ptr<PlotEditWindow> plotEditWindow;
	std::shared_ptr<VariableTableWindow> variableTable;
	std::shared_ptr<PlotsTree> plotsTree;

	std::unique_ptr<McpServer> mcpServer;
	ImFont* uiFont_ = nullptr;
	ImFont* boldFont_ = nullptr;
	bool fontsReady_ = false;
	bool fontReloadPending_ = false;
	bool useOpenGL3_ = true;
	bool acqScanRequested_ = true;
	bool dockLayoutInitialized_ = false;
	ImGuiID mainDockSpaceId_ = 0;
	ImGuiID plotDockSpaceId_ = 0;

	std::chrono::steady_clock::time_point lastAutoSave_{};
	std::chrono::steady_clock::time_point lastStatusMessage_{};

	/* Last focused plot window rectangle (ImGui coordinates) used for PNG export. */
	float plotCaptureX_ = 0.0f;
	float plotCaptureY_ = 0.0f;
	float plotCaptureW_ = 0.0f;
	float plotCaptureH_ = 0.0f;
	bool hasPlotCaptureRect_ = false;

   private:
	void mainThread(std::string externalPath);
	void drawMenu();
	void drawStartButton(DataHandlerBase* activeDataHandler);
	void drawAcqusitionSettingsWindow();
	void acqusitionSettingsViewer();

	void drawPreferencesWindow();
	void drawStatusBar();
	void drawLeftPanel();
	void drawMainDockSpace();
	void drawPlotWindows();
	void drawPlotWindow(std::shared_ptr<Plot> plot);

	void applyUiStyle();
	void updateUiTheme();
	void loadFonts(float fontPx);
	void reloadFonts();
	void loadPreferences();
	void savePreferences();
	std::string preferencesFilePath() const;

	void autoSaveProjectTick();
	bool savePlotsToPng();
	std::string makeScreenshotPath() const;
	bool saveFramebufferToPng(const std::string& path, int width, int height);
	void setStatusMessage(const std::string& message, float seconds = 4.0f);

	void drawPlots();
	void drawPlotCurve(std::shared_ptr<Plot> plot);
	void drawPlotBar(std::shared_ptr<Plot> plot);
	void drawPlotTable(std::shared_ptr<Plot> plot);
	void drawPlotXY(std::shared_ptr<Plot> plot);
	void drawPlotArray(std::shared_ptr<Plot> plot);

	void handleDragRect(uint32_t id, Plot::DragRect& dragRect, ImPlotRect plotLimits);
	void dragAndDropPlot(std::shared_ptr<Plot> plot);

	void showQuestionBox(const char* id, const char* question, std::function<void()> onYes, std::function<void()> onNo, std::function<void()> onCancel);
	void askShouldSaveOnExit(bool shouldOpenPopup);
	void askShouldSaveOnNew(bool shouldOpenPopup);
	bool saveProject();
	bool saveProjectAs();
	void showChangeFormatPopup(const char* text, Plot& plt, const std::string& name);
	bool openElfFile();
	bool openLogDirectory(std::string& logDirectory);
	std::string convertProjectPathToAbsolute(const std::string& projectRelativePath) const;
	void checkShortcuts();
	bool checkElfFileChanged();
	bool openProject(std::string externalPath = "");
	void refreshMcpProjectInfo();

	bool openWebsite(const char* url);
};

#endif
