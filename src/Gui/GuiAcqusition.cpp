#include "Gui.hpp"

#include <algorithm>

void Gui::acqusitionSettingsViewer()
{
	ViewerDataHandler::Settings settings = viewerDataHandler->getSettings();
	IDebugProbe::DebugProbeSettings probeSettings = viewerDataHandler->getProbeSettings();
	probeSettings.debugProbe = 0;
	probeSettings.mode = IDebugProbe::Mode::NORMAL;

	const float scale = GuiHelper::contentScale;
	const float controlW = 190.0f * scale;
	const float labelW = 190.0f;
	ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f * scale, 2.0f * scale));

	GuiHelper::sectionHeader("常规");
	if (GuiHelper::beginForm("##acqGeneralForm", labelW))
	{
		GuiHelper::formRow("*.elf 文件:");
		{
			const float browseW = 84.0f * scale;
			const float spacing = ImGui::GetStyle().ItemSpacing.x;
			ImGui::SetNextItemWidth(std::max(120.0f * scale, ImGui::GetContentRegionAvail().x - browseW - spacing));
			ImGui::InputText("##elfPath", &projectElfPath, 0, NULL, NULL);
			ImGui::SameLine();
			if (ImGui::Button("浏览…##elf", ImVec2(browseW, 0)))
				openElfFile();
		}

		GuiHelper::formRow("ELF 变化时刷新变量:");
		ImGui::Checkbox("##refresh", &settings.refreshAddressesOnElfChange);
		ImGui::SameLine();
		ImGui::TextDisabled("自动更新变量地址");

		GuiHelper::formRow("ELF 变化时停止采样:");
		ImGui::Checkbox("##stop", &settings.stopAcqusitionOnElfChange);
		ImGui::SameLine();
		ImGui::TextDisabled("重新编译后自动停止");

		GuiHelper::formRow("采样率 [Hz]:");
		ImGui::SetNextItemWidth(controlW);
		ImGui::InputScalar("##sample", ImGuiDataType_U32, &settings.sampleFrequencyHz, NULL, NULL, "%u");
		ImGui::SameLine();
		ImGui::HelpMarker("最大采样频率，实际能否达到取决于 JTAG 调试器与目标。");
		settings.sampleFrequencyHz = std::clamp(settings.sampleFrequencyHz, ViewerDataHandler::minSamplinFrequencyHz, ViewerDataHandler::maxSamplinFrequencyHz);

		GuiHelper::formRow("视口宽度 [ms]:");
		ImGui::SetNextItemWidth(controlW);
		ImGui::InputScalar("##viewportWidthMs", ImGuiDataType_U32, &settings.viewportWidthMs, NULL, NULL, "%u");
		ImGui::SameLine();
		ImGui::HelpMarker("采样过程中显示的时间窗口宽度（毫秒），也用作触发窗口宽度。");
		settings.viewportWidthMs = std::clamp(settings.viewportWidthMs, 1u, 3600000u);

		GuiHelper::endForm();
	}

	GuiHelper::sectionHeader("调试器");
	if (GuiHelper::beginForm("##acqProbeForm", labelW))
	{
		GuiHelper::formRow("调试器:");
		const char* debugProbes[] = {"\uf07b  JTAG"};
		int32_t debugProbe = 0;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::Combo("##debugProbe", &debugProbe, debugProbes, IM_ARRAYSIZE(debugProbes)))
			probeSettings.debugProbe = debugProbe;

		GuiHelper::formRow("设备:");
		static int SNptr = 0;
		if (devicesList.empty() || devicesList.front() == noDevices)
		{
			devicesList = debugProbeDevice->getConnectedDevices();
			if (devicesList.empty())
				devicesList.push_back(noDevices);
			SNptr = 0;
		}
		if (SNptr >= static_cast<int>(devicesList.size()))
			SNptr = 0;
		{
			const float refreshW = 84.0f * scale;
			const float spacing = ImGui::GetStyle().ItemSpacing.x;
			ImGui::SetNextItemWidth(std::max(140.0f * scale, ImGui::GetContentRegionAvail().x - refreshW - spacing));
			if (ImGui::Combo("##debugProbeSN", &SNptr, devicesList))
			{
				if (devicesList.front() != noDevices)
					probeSettings.serialNumber = devicesList[SNptr];
			}
			ImGui::SameLine();
			if (ImGui::Button("刷新##probeRefresh", ImVec2(refreshW, 0)))
			{
				devicesList = debugProbeDevice->getConnectedDevices();
				if (devicesList.empty())
					devicesList.push_back(noDevices);
				if (devicesList.front() != noDevices)
					probeSettings.serialNumber = devicesList[0];
				SNptr = 0;
			}
		}

		GuiHelper::formRow("JTAG 速度 [kHz]:");
		ImGui::SetNextItemWidth(controlW);
		ImGui::InputScalar("##speed", ImGuiDataType_U32, &probeSettings.speedkHz, NULL, NULL, "%u");
		ImGui::SameLine();
		ImGui::TextDisabled("默认 4000");

		GuiHelper::formRow("目标:");
		ImGui::TextUnformatted("RISC-V");

		GuiHelper::formRow("采样模式:");
		ImGui::TextUnformatted("轮询 (SBA)");

		GuiHelper::endForm();
	}

	if (probeSettings.speedkHz == 0)
		probeSettings.speedkHz = 4000;

	GuiHelper::sectionHeader("数据记录");
	if (GuiHelper::beginForm("##acqLogForm", labelW))
	{
		GuiHelper::formRow("记录到文件:");
		ImGui::Checkbox("##logging", &settings.shouldLog);
		ImGui::SameLine();
		ImGui::TextDisabled("每次开始采样重新创建 CSV");

		GuiHelper::formRow("日志目录:");
		ImGui::BeginDisabled(!settings.shouldLog);
		{
			const float browseW = 84.0f * scale;
			const float spacing = ImGui::GetStyle().ItemSpacing.x;
			ImGui::SetNextItemWidth(std::max(120.0f * scale, ImGui::GetContentRegionAvail().x - browseW - spacing));
			ImGui::InputText("##logDir", &settings.logFilePath, 0, NULL, NULL);
			ImGui::SameLine();
			if (ImGui::Button("浏览…##logDir", ImVec2(browseW, 0)))
				openLogDirectory(settings.logFilePath);
		}
		ImGui::EndDisabled();

		GuiHelper::endForm();
	}

	GuiHelper::sectionHeader("高级");
	if (GuiHelper::beginForm("##acqAdvancedForm", labelW))
	{
		GuiHelper::formRow("GDB 命令:");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::InputText("##gdb", &settings.gdbCommand, 0, NULL, NULL);

		GuiHelper::formRow("MCP 端口:");
		uint32_t port = mcpPort_;
		ImGui::SetNextItemWidth(controlW);
		if (ImGui::InputScalar("##mcpPort", ImGuiDataType_U32, &port, NULL, NULL, "%u"))
		{
			mcpPort_ = std::clamp(port, 1u, 65535u);
			savePreferences();
			if (mcpServer)
			{
				mcpServer->stop();
				mcpServer->start(mcpPort_);
			}
		}
		ImGui::SameLine();
		ImGui::HelpMarker("AI 代理 (MCP) 服务器的本地端口，默认 8765；端口被占用时会自动递增。");

		GuiHelper::endForm();
	}

	viewerDataHandler->setSettings(settings);
	viewerDataHandler->setProbeSettings(probeSettings);
	viewerDataHandler->setDebugProbe(debugProbeDevice);
	ImGui::PopStyleVar();
}

