#include "Gui.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace
{
std::string jtagDeviceLabel(size_t index)
{
	return "GS32-LINK[" + std::to_string(index + 1) + "]";
}
}

void Gui::updateActiveProbe(const IDebugProbe::DebugProbeSettings& settings)
{
	const std::shared_ptr<IDebugProbe> probe = settings.debugProbe == IDebugProbe::Serial ?
		std::shared_ptr<IDebugProbe>(serialProbe) : jtagProbe;
	if (probe != debugProbeDevice)
	{
		debugProbeDevice = probe;
		viewerDataHandler->setDebugProbe(probe);
	}
}

void Gui::scanProbeDevices(IDebugProbe::DebugProbeSettings& settings)
{
	if (settings.debugProbe == IDebugProbe::Serial)
	{
		serialPorts = serialProbe->getConnectedDevices();
		if (settings.serialPort.empty() && serialPorts.size() == 1)
			settings.serialPort = serialPorts.front();
	}
	else
	{
		devicesList = jtagProbe->getConnectedDevices();
		if (!devicesList.empty() && (settings.serialNumber.empty() || settings.serialNumber == "GS32-LINK"))
			settings.serialNumber = devicesList.front();
	}
}

bool Gui::drawProbeDeviceSelector(const char* id, IDebugProbe::DebugProbeSettings& settings)
{
	const bool serial = settings.debugProbe == IDebugProbe::Serial;
	const auto& devices = serial ? serialPorts : devicesList;
	auto& selectedDevice = serial ? settings.serialPort : settings.serialNumber;
	const auto current = std::find(devices.begin(), devices.end(), selectedDevice);
	const auto labelFor = [&](size_t index) { return serial ? devices[index] : jtagDeviceLabel(index); };
	const char* missing = serial ? "未找到串口" : "未找到调试器";
	const bool unavailable = devices.empty();
	const auto label = current != devices.end() ? labelFor(static_cast<size_t>(current - devices.begin())) :
		(unavailable ? missing : (serial ? "请选择串口" : "请选择调试器"));
	if (unavailable)
	{
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(218, 55, 61, 255));
	}
	bool changed = false;
	if (ImGui::BeginCombo(id, label.c_str()))
	{
		for (size_t i = 0; i < devices.size(); ++i)
		{
			const bool selected = devices[i] == selectedDevice;
			if (ImGui::Selectable(labelFor(i).c_str(), selected))
			{
				selectedDevice = devices[i];
				changed = true;
			}
			if (selected)
				ImGui::SetItemDefaultFocus();
		}
		if (unavailable)
			ImGui::TextDisabled("%s", missing);
		ImGui::EndCombo();
	}
	if (unavailable)
	{
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
	}
	return changed;
}

void Gui::acqusitionSettingsViewer()
{
	ViewerDataHandler::Settings settings = viewerDataHandler->getSettings();
	IDebugProbe::DebugProbeSettings probeSettings = viewerDataHandler->getProbeSettings();
	probeSettings.mode = IDebugProbe::Mode::NORMAL;
	bool gdbChanged = false;

	const float scale = GuiHelper::contentScale;
	const float labelW = 190.0f;
	const float spacing = ImGui::GetStyle().ItemSpacing.x;
	const float scanW = ImGui::GetFrameHeight();
	const float helpW = GuiHelper::formHintWidth();
	const float rightSlotW = std::max(scanW + spacing, helpW);
	const float helpPad = std::max(0.0f, (rightSlotW - helpW) * 0.5f);
	if (acqScanRequested_)
	{
		acqScanRequested_ = false;
		scanProbeDevices(probeSettings);
	}

	auto rowInputWidth = [&](float reserve = 0.0f)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		return std::max(1.0f, avail - reserve);
	};
	auto trailingHelp = [&](const char* hint)
	{
		ImGui::SameLine(0.0f, spacing + helpPad);
		ImGui::HelpMarker(hint);
	};

	ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f * scale, 2.0f * scale));

	GuiHelper::sectionHeader("常规");
	if (GuiHelper::beginForm("##acqGeneralForm", labelW))
	{
		GuiHelper::formRow("*.elf 文件:");
		{
			const float browseW = 40.0f * scale;
			ImGui::SetNextItemWidth(rowInputWidth(browseW + spacing));
			if (ImGui::InputText("##elfPath", &projectElfPath, 0, NULL, NULL))
			{
				detectedSerial.reset();
				serialDetectionError.clear();
				detectedRecorder.reset();
				recorderDetectionError.clear();
				refreshMcpProjectInfo();
			}
			std::error_code ec;
			if (!std::filesystem::is_regular_file(convertProjectPathToAbsolute(projectElfPath), ec))
				ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(218, 55, 61, 255), 4.0f);
			ImGui::SameLine();
			if (ImGui::Button("…##elf", ImVec2(browseW, 0)))
				openElfFile();
		}

		GuiHelper::formRow("使用相对 ELF 路径:");
		bool relative = !projectElfPath.empty() && std::filesystem::path(projectElfPath).is_relative();
		ImGui::BeginDisabled(projectConfigPath.empty() || projectElfPath.empty());
		if (ImGui::Checkbox("##relativeElf", &relative))
		{
			const auto absolute = convertProjectPathToAbsolute(projectElfPath);
			std::error_code ec;
			auto path = relative ? std::filesystem::relative(absolute, std::filesystem::path(projectConfigPath).parent_path(), ec)
								 : std::filesystem::path(absolute);
			if (!ec && !path.empty())
				projectElfPath = path.string();
			else
				setStatusMessage("无法转换相对路径，请检查工程和 ELF 所在磁盘。");
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::HelpMarker("保存工程并选择 ELF 后可切换，相对路径以工程目录为准。");

		GuiHelper::formRow("ELF 变化时刷新变量:");
		ImGui::Checkbox("##refresh", &settings.refreshAddressesOnElfChange);
		ImGui::SameLine();
		ImGui::HelpMarker("ELF 文件更新后自动重新读取变量地址。");

		GuiHelper::formRow("ELF 变化时停止采样:");
		ImGui::Checkbox("##stop", &settings.stopAcqusitionOnElfChange);
		ImGui::SameLine();
		ImGui::HelpMarker("检测到 ELF 文件更新时自动停止采样。");

		GuiHelper::formRow("采样率 [Hz]:");
		ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
		ImGui::InputScalar("##sample", ImGuiDataType_U32, &settings.sampleFrequencyHz, NULL, NULL, "%u");
		trailingHelp("最大采样频率，实际取决于调试器硬件。");
		settings.sampleFrequencyHz = std::clamp(settings.sampleFrequencyHz, ViewerDataHandler::minSamplinFrequencyHz, ViewerDataHandler::maxSamplinFrequencyHz);

		GuiHelper::formRow("视口宽度 [ms]:");
		ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
		ImGui::InputScalar("##viewportWidthMs", ImGuiDataType_U32, &settings.viewportWidthMs, NULL, NULL, "%u");
		trailingHelp("采样过程中显示的时间窗口宽度（毫秒），也用作触发窗口宽度。");
		settings.viewportWidthMs = std::clamp(settings.viewportWidthMs, 1u, 3600000u);

		GuiHelper::endForm();
	}

	GuiHelper::sectionHeader("调试器");
	if (GuiHelper::beginForm("##acqProbeForm", labelW))
	{
		GuiHelper::formRow("调试器:");
		const char* debugProbes[] = {"JTAG", "SERIAL"};
		int debugProbe = static_cast<int>(probeSettings.debugProbe);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::Combo("##debugProbe", &debugProbe, debugProbes, IM_ARRAYSIZE(debugProbes)))
		{
			probeSettings.debugProbe = debugProbe;
			scanProbeDevices(probeSettings);
			detectedSerial.reset();
			serialDetectionError.clear();
			detectedRecorder.reset();
			recorderDetectionError.clear();
		}

		const bool serial = probeSettings.debugProbe == IDebugProbe::Serial;
		GuiHelper::formRow(serial ? "串口:" : "已连接设备:");
		{
			ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
			if (drawProbeDeviceSelector("##debugProbeSN", probeSettings))
			{
				detectedSerial.reset();
				serialDetectionError.clear();
				detectedRecorder.reset();
				recorderDetectionError.clear();
			}
			ImGui::SameLine();
			if (GuiHelper::iconButton("##scanProbe", 0xf021))
				scanProbeDevices(probeSettings);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", serial ? "扫描串口" : "扫描调试器");
		}

		if (serial)
		{
			static constexpr uint32_t kSerialBaudRates[] = {
				9600, 19200, 38400, 57600, 115200, 230400, 460800, 500000,
				576000, 921600, 1000000, 1152000, 1500000, 2000000, 2500000, 3000000};
			if (probeSettings.serialBaud == 0)
				probeSettings.serialBaud = 115200;

			GuiHelper::formRow("波特率:");
			const std::string baudPreview = std::to_string(probeSettings.serialBaud);
			ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
			if (ImGui::BeginCombo("##serialBaud", baudPreview.c_str()))
			{
				for (const uint32_t rate : kSerialBaudRates)
				{
					const bool selected = probeSettings.serialBaud == rate;
					const std::string item = std::to_string(rate);
					if (ImGui::Selectable(item.c_str(), selected))
					{
						if (probeSettings.serialBaud != rate)
						{
							probeSettings.serialBaud = rate;
							detectedSerial.reset();
							serialDetectionError.clear();
							detectedRecorder.reset();
							recorderDetectionError.clear();
						}
					}
					if (selected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			trailingHelp("须与板端一致，使用 8 数据位、1 停止位、无校验。");

			GuiHelper::formRow("板端驱动:");
			ImGui::BeginDisabled(probeSettings.serialPort.empty() || probeSettings.serialBaud == 0);
			if (ImGui::Button("检测驱动"))
			{
				serialProbe->setElfFile(convertProjectPathToAbsolute(projectElfPath), settings.gdbCommand);
				detectedSerial = serialProbe->detect(probeSettings);
				serialDetectionError = detectedSerial ? "" : serialProbe->getLastErrorMsg();
			}
			ImGui::EndDisabled();
			if (detectedSerial)
			{
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::PushStyleColor(ImGuiCol_Text, GuiHelper::successTextColor());
				ImGui::TextWrapped("驱动 %u.%u，最多 %u 个变量", detectedSerial->version, detectedSerial->revision,
								   detectedSerial->maxVariables);
				ImGui::PopStyleColor();
			}
			else if (!serialDetectionError.empty())
			{
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::PushStyleColor(ImGuiCol_Text, GuiHelper::errorTextColor());
				ImGui::TextWrapped("%s", serialDetectionError.c_str());
				ImGui::PopStyleColor();
			}
		}
		else
		{
			GuiHelper::formRow("JTAG 速度 [kHz]:");
			ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
			ImGui::InputScalar("##speed", ImGuiDataType_U32, &probeSettings.speedkHz, NULL, NULL, "%u");
			trailingHelp("JTAG 调试时钟频率，默认 4000 kHz。");

			GuiHelper::formRow("目标:");
			ImGui::TextUnformatted("RISC-V");
		}

		GuiHelper::endForm();
	}

	if (probeSettings.speedkHz == 0)
		probeSettings.speedkHz = 4000;

	GuiHelper::sectionHeader("高速采样");
	if (GuiHelper::beginForm("##acqRecorderForm", labelW))
	{
		GuiHelper::formRow("启用高速采样:");
		if (ImGui::Checkbox("##enableRecorder", &settings.recorderEnabled) && !settings.recorderEnabled)
		{
			detectedRecorder.reset();
			recorderDetectionError.clear();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!settings.recorderEnabled);
		if (ImGui::Button("检测驱动##detectRecorder"))
		{
			const std::string absElf = convertProjectPathToAbsolute(projectElfPath);
			viewerDataHandler->setSettings(settings);
			viewerDataHandler->setProbeSettings(probeSettings);
			updateActiveProbe(probeSettings);
			viewerDataHandler->setElfPath(absElf);
			if (serialProbe)
				serialProbe->setElfFile(absElf, settings.gdbCommand);
			std::string detailError;
			detectedRecorder = viewerDataHandler->detectRecorder(detailError);
			if (detectedRecorder)
				recorderDetectionError.clear();
			else
			{
				if (logger && !detailError.empty())
					logger->warn("Recorder detection failed: {}", detailError);
				recorderDetectionError = "未检测到高速采样驱动，请检查板端驱动配置";
			}
		}
		ImGui::EndDisabled();
		if (settings.recorderEnabled && !detectedRecorder && !recorderDetectionError.empty())
		{
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::PushStyleColor(ImGuiCol_Text, GuiHelper::errorTextColor());
			ImGui::TextWrapped("%s", recorderDetectionError.c_str());
			ImGui::PopStyleColor();
		}

		if (settings.recorderEnabled)
		{
			auto showRow = [](const char* label, const std::string& value)
			{
				GuiHelper::formRow(label);
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(value.c_str());
			};

			if (detectedRecorder)
			{
				const double freqHz = 1e9 / double(detectedRecorder->timebaseNs);
				char freqBuf[64];
				if (freqHz >= 1e6)
					std::snprintf(freqBuf, sizeof(freqBuf), "%.6g MHz", freqHz / 1e6);
				else if (freqHz >= 1e3)
					std::snprintf(freqBuf, sizeof(freqBuf), "%.6g kHz", freqHz / 1e3);
				else
					std::snprintf(freqBuf, sizeof(freqBuf), "%.6g Hz", freqHz);

				showRow("驱动版本:", std::to_string(detectedRecorder->version) + "." + std::to_string(detectedRecorder->revision));
				showRow("采样时基:", freqBuf);
				showRow("缓冲区大小:", std::to_string(detectedRecorder->maxBufferSize) + " 字节");
				showRow("最大变量数:", std::to_string(detectedRecorder->maxVariables));
				showRow("浮点触发支持:", detectedRecorder->floatSupport ? "支持" : "不支持");
			}
			else
			{
				showRow("驱动版本:", "-");
				showRow("采样时基:", "-");
				showRow("缓冲区大小:", "-");
				showRow("最大变量数:", "-");
				showRow("浮点触发支持:", "-");
			}
		}

		GuiHelper::endForm();
	}

	GuiHelper::sectionHeader("数据记录");
	if (GuiHelper::beginForm("##acqLogForm", labelW))
	{
		GuiHelper::formRow("记录到 *.csv:");
		ImGui::Checkbox("##logging", &settings.shouldLog);
		ImGui::SameLine();
		ImGui::HelpMarker("把当前所有采样组变量记录到 CSV 文件。");

		GuiHelper::formRow("日志目录:");
		ImGui::BeginDisabled(!settings.shouldLog);
		{
			const float browseW = 40.0f * scale;
			ImGui::SetNextItemWidth(rowInputWidth(browseW + spacing));
			ImGui::InputText("##logDir", &settings.logFilePath, 0, NULL, NULL);
			ImGui::SameLine();
			if (ImGui::Button("…##logDir", ImVec2(browseW, 0)))
				openLogDirectory(settings.logFilePath);
		}
		ImGui::EndDisabled();

		GuiHelper::endForm();
	}

	GuiHelper::sectionHeader("高级");
	if (GuiHelper::beginForm("##acqAdvancedForm", labelW))
	{
		GuiHelper::formRow("GDB 命令:");
		ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
		gdbChanged = ImGui::InputText("##gdb", &settings.gdbCommand, 0, NULL, NULL);
		trailingHelp("用于解析 *.elf 的 GDB 可执行文件。");

		GuiHelper::formRow("MCP 端口:");
		uint32_t port = mcpPort_;
		ImGui::SetNextItemWidth(rowInputWidth(rightSlotW));
		if (ImGui::InputScalar("##mcpPort", ImGuiDataType_U32, &port, NULL, NULL, "%u"))
		{
			mcpPort_ = std::clamp(port, 1u, 65535u);
			savePreferences();
			if (mcpServer)
			{
				mcpServer->stop();
				mcpServer->start(mcpPort_);
				mcpServer->setProjectInfo(projectConfigPath, convertProjectPathToAbsolute(projectElfPath));
			}
		}
		trailingHelp("MCP 本地端口，默认 8765，被占用时自动递增。");

		GuiHelper::endForm();
	}

	viewerDataHandler->setSettings(settings);
	viewerDataHandler->setProbeSettings(probeSettings);
	updateActiveProbe(probeSettings);
	if (gdbChanged)
		refreshMcpProjectInfo();
	ImGui::PopStyleVar();
}
