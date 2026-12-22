# GS32Scope — 技术记忆、硬件约束与踩坑记录（MEMORY.md）

> 更新于 2026-12-22。与 [.agent/rules/gs32scope.md](rules/gs32scope.md)、[HANDOFF.md](HANDOFF.md)、[PROJECT_CONTEXT.md](PROJECT_CONTEXT.md)、[TASKS.md](TASKS.md) 配套。

---

## 1. 硬件与协议关键约束（不可违背）

### 1.1 RISC-V 0.13.2 / GS32 JTAG（`gs32link/drivers/gslink`）
- **JTAG DMI 事务**：Update-DR 后保证 8 个 IDLE 周期（1 进 IDLE + 7 保持，`dtmcs.idle=7`）。
- **DM 激活**：写 `dmcontrol.dmactive=1` 后需**回读 `dmcontrol` bit0**，不要读 `dmstatus`。
- **SBA 读路径**：不轮询 `sbbusy`。DMI 事务（ms 级）远慢于 SBA 总线访问（ns 级），下一笔 JTAG 到达时访问已完成（见 `riscv_debug.cpp` 的 `sbaReadN`）。
- **SBA 写路径**：写 `sbdata0` 后必须**轮询 `sbbusy` 清零**；上笔未完成即写下一笔会置粘滞 `sbbusyerror`。
- **SBA 错误清除**：`sberror[14:12]` 与 `sbbusyerror[22]` 是 W1C，必须**独立写一笔**清除，不能混在配置字里。
- **突发读**：`sbautoincrement`（bit16）+ `sbreadondata`（bit15）已实测支持；末次读存在“段末+1 越界读”副作用，批末需追加读 `SBCS` + NOP 检查 `sberror`，出错则 W1C 并回退慢路径。
- **访问宽度与寄存器**：支持 8/16/32-bit（不支持 64/128-bit）；`SBDATA0` 地址为 `0x3C`（`0x3D` 为 `sbdata1` 高 32 位，32 位系统恒 0）。
- **1000 Hz 轮询节拍与突发合并**：`riscv_debug.cpp` 的 `readRegions()` 对相邻或重叠地址区间合并为单次 SBA 自增突发读取，大幅减少 DMI 扫描次数与变量间撕裂窗口；`ftdi_jtag.cpp` 仅在 `flushBatch()` 末尾发一次 `0x87` 避免逐扫描 USB 分片；采集期启用 `timeBeginPeriod(1)` + `THREAD_PRIORITY_ABOVE_NORMAL` 并将 `ScrollingBuffer::copyData()` 改为增量环形拷贝以缩短持锁时间；读请求落后时重排下一次读取而非追赶过去时隙，第一笔 JTAG 诊断结束后对正时钟，其余样本按读事务中点打时间戳；即使 CSV 关闭也必须调用 `transformToDouble()` 更新数值。
- **FTDI / DLL 卸载防死锁（关键避坑）**：切勿在析构函数或进程退出 `atexit` 阶段调用 `FreeLibrary(ftd2xx.dll)` / `FreeLibrary(gs32link_gslink.dll)`，否则 Windows 加载器锁与 `ftdibus.sys` 内核等待会形成无法被 `taskkill /F` 杀掉的僵尸进程并长期占用 FTDI/COM 口。D2XX/libftdi API 需保持进程级单例缓存；退出时先调用 `debugProbe->cancelIo()`（`CancelIoEx` / `PurgeComm` / `FT_Purge`），再在 `spdlog::shutdown()` 之前完成所有工作线程与探测对象的析构；枚举 FTDI 通道时跳过 `flags & 1`（已被打开的通道）。

### 1.2 SERIAL 协议 1.2（`SerialDebugProbe.cpp` & `gs32link/drivers/GS32Scope`）
- **握手符号**：`volatile const GS32Scope_DriverInfo ____serialDriverSettings = {1u, 2u, GS32SCOPE_MAX_VARIABLES};`（3 个 `uint32_t`），驱动内部 `permitted()` 自动放行只读，确保 `--gc-sections` 不会裁掉且上位机可通过 GDB 解析其地址。
- **校验算法（极易踩坑）**：协议 1.2 的 16 位校验查表每项按 8 步多项式迭代生成，但报文更新每个半字节时只**右移 4 位**（见 `GS32Scope.c` 的 `crc16` 与 `src/MemoryReader/SerialProtocol.hpp`）。**切勿替换为标准 CRC-16/MODBUS**，否则握手校验必失败。
- **FTDI 串口低延迟与速率上限**：Windows 默认 16 ms 聚合延迟会把轮询串口采样卡在约 63 Hz；`SerialDebugProbe` 对匹配的 FTDI COM 口在连接期间启用 1 ms 延迟（460800 下 2~3 标量可达 ~950~993 Hz），断开时恢复原延迟值。但协议 1.2 属于主机问答式轮询，受 USB 往返底噪限制实测上限约 1~1.5 kHz；**用户已明确后续 SERIAL 侧可能需要 10 kHz+ 采样率**，届时需扩展板端主动连续推流模式（绕开单次问答往返）。
- **串口数组读取与发送回调注意**：XY 图数组显示通过 `GS32SCOPE_READ_BUFFER` 按每块最大 255 字节分块读取，板端需将整个数组 `{ arr, sizeof(arr), false }` 注册到 `GS32Scope_Region` 表，且 `GS32Scope_send()` 必须能完整发完 255 字节（使用 `SCI_writeCharBlockingFIFO` 或发送缓冲/DMA，不可直接循环 `SCI_writeCharNonBlocking` 否则超过 16 字节 TX FIFO 会丢字节）。
- **高速采样 ABI 与板端驱动兼容约束（`GS32ScopeRecorder.c/.h` & `GS32Scope.c/.h`，JTAG / SERIAL 通用）**：板端仅需在 `GS32ScopeRecorder.h` 配置 4 个宏并在高速定时中断末尾调用 `GS32Scope_recorderStep()`（无需初始化函数）。`____recorderSettings` 为编译期静态只读元数据（`REC1` 魔数、版本、时基、缓冲大小、最大变量数、浮点触发支持）；`____recorder` 前 60 字节为固定偏移控制头，后接 `sampleList[maxVariables]`（每项 8 字节）与按字节紧凑打包的环形缓冲 `buffer[maxBufferSize]`（偏移 `60 + maxVariables * 8`），与用户修改宏尺寸完全解耦。ELF GCC 下 `GS32Scope.c` 通过弱符号 `GS32Scope_recorderPermit()` 自动放行高速采样块，MinGW PE-COFF 构建以 `#if defined(__GNUC__) && defined(__ELF__)` 隔离以保证独立链接通过。板端驱动代码禁止使用 C11 `_Static_assert`（改用 `#if ... #error` 与 `typedef char ...[(expr) ? 1 : -1];` 兼容 C99/C11 与 Eclipse CDT），所有注释统一采用英文 `/* ... */` 格式。上位机通过 `GdbParser::findRecorderAddresses()` 一次 GDB 查询解析两符号并在「采集设置 → 高速采样」检测展示 5 项只读参数，按环形 `startIndex` 展开支持预触发与 `ScrollingBuffer::replaceAll()` 无闪烁刷新。
- **GS32 SDK SCI 驱动注意（`uart_v30`）**：
  - 在非 FIFO 模式下，调用 `SCI_clearInterruptStatus(base, SCI_INT_RXRDY_BRKDT)` 会触发 `SCI_performSoftwareReset(base)`；
  - 推荐使用硬件 FIFO + `SCI_INT_RXFF`（`SCI_FIFO_RX1`）+ `UART_writeCharArray()`，中断中清除 `SCI_INT_RXFF` 仅写 `RXFFINTCLR`，不会误复位外设。

---

## 2. 渲染、字体与 UI 避坑清单

- **OpenGL3 + OpenGL2 自动回退**：`glfwWindowHint(3, 0)` 必须在 `glfwCreateWindow` 之前调用；创建窗口或 `ImGui_ImplOpenGL3_CreateDeviceObjects()` 失败时调用 `glfwDefaultWindowHints()` 重建窗口并走 `ImGui_ImplOpenGL2`。保留 `GS32SCOPE_FORCE_GL2=1` 测试钩子与 `third_party/imgui/backends/imgui_impl_opengl2.cpp`。
- **字体图集大小限制**：使用 `GetGlyphRangesChineseSimplifiedCommon()` + 补充技术符号，**不要改回 `GetGlyphRangesChineseFull()`**（旧显卡会因纹理超限黑屏）。新增 UI 中文若显示 `?`，补充到 `loadFonts` 的 `builder.AddText(...)`。
- **延迟重载字体**：缩放或字体变化只能置 `fontReloadPending_ = true`，在下一帧 `NewFrame` 前执行 `reloadFonts()`（同步重建 GL3/GL2 字体纹理）；严禁在 ImGui 帧中直接 `io.Fonts->Clear()`。
- **默认缩放体系**：默认 `uiScale_ = 1.0f`（显示 `100%`），配合 `uiScaleBaseline_ = 1.45f`（等价旧版 145% 视觉尺寸），统一采用 Noto Sans CJK SC 字体；`general.ini` 的 `ui_scale_rev = "3"` 兼容旧配置自动换算。
- **菜单栏右侧状态固定**：右上角「已连接 / 未连接」徽标使用两者最大字宽，右侧采样率预留 `采样率: 99999.99 Hz` 固定最小槽宽，避免数值位数变化引起徽标左右跳动。
- **Dock 外边距闪烁**：主循环每帧必须显式 `glClearColor` + `glClear(GL_COLOR_BUFFER_BIT)`；缓存窗口标题和 `glfwSwapInterval`，最小化时 `glfwWaitEvents()`。
- **表单对齐**：所有设置/属性表单使用 `GuiHelper::beginForm` / `formRow`，不要用空格补齐；`beginForm` 内部会对 `labelWidth` 乘 `contentScale`，调用方传未缩放的基础宽度，勿重复相乘。
- **柱状图拖放崩溃避坑**：柱状图绘制帧内拖放会修改变量列表，必须在消费完已生成的位置/数值数组后再处理拖放，避免越界。
- **曲线跟随与坐标轴**：曲线 `followTime` 仅控制时间轴滚动，`x_auto_follow` 控制跟随时是否采用配置视口宽度；XY 图 X 轴使用独立 `x_auto_fit`；新建曲线/XY 默认关闭 X/Y 自动适应，采样中点击或滚轮暂停跟随，双击按当前量程恢复滚动，停止保持量程。
- **XY 数组显示**：ELF 一维数组通过 GDB 解析元素类型与长度，使用 `&arr` 作为首元素地址（不是 `&arr[N]`）；切换数组模式以点击「完成」为提交点并清空原绑定；启动或单次采样分块读取整组数组并发布快照，连续循环不重复读取。
- **多窗格布局持久化与防浮窗**：`imgui.ini` 默认必须带 `[Docking][Data]` 及 `DockId`；`GuiFeatures.cpp` 维护右侧绘图区节点 `plotDockSpaceId_`，`GuiPlots.cpp` 首次绘制组件时仅在 `FindWindowSettings` 无有效 `DockId` 时按 `ImGuiCond_Once` 停靠到 `plotDockSpaceId_`（已有自定义分屏 `DockId` 保持不动）；`CMakeLists.txt` 仅在目标目录缺少 `imgui.ini` 时复制默认模板，避免每次重编覆盖本地布局。
- **第三方中文化保留**：`third_party/implot/implot.cpp` 已做右键菜单中文化、`third_party/imgui/imgui.cpp` 调整了 `DOCKING_SPLITTER_SIZE = 6.0f`，升级第三方库时注意保留补丁。

---

## 3. 数据、配置与 MCP 避坑清单

- **Windows LLP64 `uint32_t` 配置解析避坑**：Windows x64 下 `int` 与 `long` 均为有符号 32 位，对无符号 32 位值（如 `mask = 4294967295` = `0xFFFFFFFF`、`color = 0xFFxxxxxx`、高位内存地址）使用 `atoi`/`atol` 会溢出钳位到 `0x7FFFFFFF`，进而清除 `float`/`int32_t` 的第 31 位符号位。解析无符号 32 位配置必须使用 `std::from_chars(..., uint32_t)` 或 `std::stoull`，且 `Variable::setRawValue()` 对 `F32` 直接按原值解码不套用位掩码。
- **MCP HTTP 分片请求**：接收循环内必须每次重新切片 `body = request.substr(headerEnd + 4)`，不能仅在首次 `recv` 取 body，否则分包到达会超时。
- **触发源隐藏采样**：触发使能时，即使触发源变量所在图表已隐藏，`createSampleList` 也必须包含该触发源变量。
- **内存上限与 CSV 分离**：`sampleMemoryLimitMB` 仅淘汰内存中旧样本，不限制连续 CSV 落盘；设置了组件采样率限制的变量不写入连续 CSV。
- **ELF 相对路径与 GDB**：工程内 ELF 相对路径相对 `.cfg` 所在目录解析；`gdbCommand` 为 `"gdb"` / `"gdb.exe"` 时优先查找可执行文件同目录的 `gdb.exe`。
- **日志缓冲**：spdlog 在进程被强杀时可能未 flush；验证渲染后端日志（`Renderer backend:`）应通过优雅关闭窗口退出。
- **帮助手册回退**：程序从同目录打开 `GS32Scope用户手册.pdf`，文件缺失或系统无法打开时直接跳转格见半导体官网。

---

## 4. 构建与发布避坑清单

- **文件占用**：重新构建前先关闭正在运行的 `GS32Scope.exe`，否则链接器写入 exe 失败。
- **真实驱动校验**：若测试阶段临时替换过 `.zcode/mock/gs32link_gslink.dll`，测试结束必须立刻恢复真实 `build/drivers/gs32link_gslink.dll` 并核对 MD5。
- **发行目录整包分发**：跨机器复制不能只拷 `.exe`，必须带上 `glfw3.dll`、`libspdlog.dll`、`gdb.exe`、`imgui.ini`、MinGW 运行库、`fonts/`、`drivers/gs32link_gslink.dll`、`drivers/GS32Scope/` 与 `GS32Scope用户手册.pdf`。
- **ZIP 路径分隔符兼容**：CI 校验 ZIP 条目时需将 `\` 归一化为 `/`，避免不同 PowerShell 版本 `Compress-Archive` 条目分隔符差异导致误报。
- **PDF 同步**：根目录 `README.pdf` 由用户从 `README.md` 导出，修改 `README.md` 后需提醒重新导出 `README.pdf` 再发版。
