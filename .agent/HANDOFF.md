# GS32Scope 开发交接

更新于 2026-12-22。

新会话接手时，先阅读本页与 [.agent/rules/gs32scope.md](rules/gs32scope.md)，再按需查阅同目录的 [PROJECT_CONTEXT.md](PROJECT_CONTEXT.md)、[MEMORY.md](MEMORY.md) 与 [TASKS.md](TASKS.md)。如历史记录与实际代码冲突，以本页和当前源码为准。

## 当前范围

- Windows x64、C++20、Dear ImGui + ImPlot、面向 GS32 RISC-V。
- 支持 **JTAG**（GS32-LINK，`gs32link_gslink.dll`）、**SERIAL**（Windows COM，协议 1.2）以及 **高速采样**（板端 `GS32ScopeRecorder.c/.h` 环形帧缓冲，JTAG & SERIAL 通用）。旧 SCI、仿真（Simulation）、CAN、跟踪采样（Trace Viewer）与应用内烧录继续停用。
- 手册源文件为根目录 `README.md` 与 `README.pdf`；发行包中的手册名为 `GS32Scope用户手册.pdf`，本地缺失时「帮助 → 文档」自动打开格见半导体官网。
- 参考资料、测试脚本、mock 驱动与截图统一保留在被 `.gitignore` 忽略的 `.zcode/` 目录中，受跟踪源码和文档保持完全品牌中立。

## 最新代码状态

- **高速采样（规范化板端驱动 + 采集设置集成检测，JTAG & SERIAL 通用）**：
  - 板端驱动目录 `gs32link/drivers/GS32Scope/` 精简为两对独立文件并删除多余的 `GS32ScopeProtocol.h`，全量注释统一为英文 `/* ... */` 格式，静态断言改用 `#if ... #error` 与 C89/C99/C11 兼容 `typedef char` 形式（移除 `_Static_assert` 以消除 C99/Eclipse 警告）：
    - 串口驱动：`GS32Scope.h` + `GS32Scope.c`（自包含协议 1.2 与 CRC/字节序辅助函数；ELF GCC 工具链下通过弱符号 `GS32Scope_recorderPermit` 自动放行高速采样块）；
    - 高速采样驱动：`GS32ScopeRecorder.h`（4 个宏 `GS32SCOPE_REC_TIMEBASE_NS`、`GS32SCOPE_REC_BUFFER_SIZE`、`GS32SCOPE_REC_MAX_VARS`、`GS32SCOPE_REC_FLOAT_SUPPORT` + 唯一接口 `GS32Scope_recorderStep()`，无需初始化函数）+ `GS32ScopeRecorder.c`（编译期静态元数据 `____recorderSettings` + 运行时控制与环形缓冲 `____recorder`，支持自由采满帧、上传死区自动丢弃、环形缓冲预触发、降采样与可选浮点/整型边沿触发）。
  - 上位机将高速采样开关迁入「选项 → 采集设置 → 高速采样」分区：提供「启用高速采样」勾选框与「检测驱动」按钮（不含 `(?)` 解释），启用后下方竖排展示 5 项只读参数（`驱动版本`、`采样时基`（频率单位）、`缓冲区大小`、`最大变量数`、`浮点触发支持`），未检测时统一显示 `-`；检测成功仅直接更新参数不显示冗余成功文案，失败时在按钮右侧以红色提示 `未检测到高速采样驱动，请检查板端驱动配置`。同时修正 JTAG/SERIAL 下拉框末尾右对齐、修复重编后默认曲线窗口悬浮未停靠问题（`imgui.ini` 带 `[Docking][Data]`、`plotDockSpaceId_` 回退停靠、`CMakeLists.txt` 仅缺失时复制 `imgui.ini`），并修复高速采样在关闭 X/Y「自动适应」后重启采样仍强制重置 X 量程的问题（`GuiPlots.cpp`：`frameMode` 仅在 `xAutoFollow` 为真时满帧适配，关闭时保留用户缩放量程，仅当完全越出帧区间时按原宽平移回帧内）。`.cfg` 持久化 `[settings] recorder_enabled`，MCP 新增 `detect_recorder` 并在 `set_sampling` 支持 `recorder_enabled`。
  - 本地一键发行打包：新增 `.github/scripts/build.bat`（双击即可自动检查环境、编译打包并冒烟校验，默认在项目根目录输出 `GS32Scope V1.0.0` 目录与 `GS32Scope V1.0.0.zip`），同步将 `.github/scripts/package-windows.ps1` 升级为兼容 Windows PowerShell 5.1 与 PowerShell 7 双运行环境，并在 `.gitignore` 忽略根目录发行输出。
  - 验证状态：板端两套驱动在 `-std=c99` / `-std=gnu99` / `-std=c11` / `-std=gnu11` 与 `-Wall -Wextra -Werror`（含 `FLOAT_SUPPORT=0/1` 及独立编译 `GS32Scope.c`）下零警告并通过全部单元测试；实板已验证 JTAG 与 SERIAL（`COM4 @ 460800`）双接口高速采样驱动检测、20 kHz / 50 µs 连续与 50% 预触发单次波形捕获，以及未集成驱动时的拦阻与正常 JTAG 1000 Hz 回归。
- **退出防卡死与 FTDI/串口资源释放**：修复采样中关闭或切换接口时进程残留并锁死 FTDI/COM 口的问题——`SerialDebugProbe`、`Gs32JtagProbe` 与 `FtdiJtag` 移除析构/静态析构期 `FreeLibrary(ftd2xx.dll / gs32link_gslink.dll)` 并改为进程级单例缓存；`IDebugProbe` 新增 `cancelIo()`（取消挂起 I/O 并清理 FIFO/缓冲区），`ViewerDataHandler` 在退出前强制执行 `cancelIo()` 与 `stopAcqusition()`，`McpServer` 先关闭监听套接字再 `join`，`main.cpp` 将核心对象放入内层作用域确保在 `spdlog::shutdown()` 前完成析构。实板验证 JTAG / SERIAL 采样中关闭窗口约 `0.17s` 内正常退出（`rc=0`）并立即释放双通道 FTDI 与 COM 口。
- **1000 Hz 多变量采样与多窗格持久化优化**：`riscv_debug.cpp` 在 `readRegions()` 中按地址排序并合并相邻/重叠区间为单次 SBA 自增突发读取（5 个相邻 `float` 从 17 笔降至 9 笔 DMI 扫描，单次读取延迟中位数降至 `0.307 ms`）；`ftdi_jtag.cpp` 仅在 `flushBatch()` 末尾发单次 `0x87` 消除 USB 分片；`ScrollingBuffer::copyData()` 改为增量环形拷贝；`ViewerDataHandler` 采集期启用 `timeBeginPeriod(1)` 与 `THREAD_PRIORITY_ABOVE_NORMAL` 并收紧节拍重锚阈值；`GuiPlots.cpp` 将首次停靠改为 `ImGuiCond_FirstUseEver` 以保留 `imgui.ini` 中的多窗格分屏布局。实板 5 变量 1000 Hz 采样平均 `1000.34 Hz`、`dt` 中位数 `1.000 ms`、0 次 `>2 ms` 丢拍。
- **SERIAL 上位机**：`src/MemoryReader/SerialDebugProbe.cpp` 实现 Windows COM 串口采集（支持 FTDI D2XX 1 ms 低延迟自动切换与退出恢复，枚举时跳过已被其他句柄打开的通道，`identify()` 增设清缓冲重试以保证 JTAG→SERIAL 一次握手成功）。`src/Gui/GuiAcqusition.cpp` 在 `SERIAL` 模式下移除「目标」与独立「检测状态」行，点击「检测驱动」后状态直接显示在按钮右侧（使用主题适配的 `GuiHelper::successTextColor()` / `errorTextColor()`），并将波特率改为包含 `9600`～`3000000` 共 16 档常用速率的下拉选择框。工程 `.cfg` 持久化 `serial_port` 与 `serial_baud`，旧工程默认沿用 JTAG。
- **`.cfg` 导入符号位修复**：修复 Windows LLP64 下 `ConfigHandler::loadVariables()` 使用 `atoi`/`atol` 解析 `mask = 4294967295`（`0xFFFFFFFF`）与 `color`（`0xFFxxxxxx`）溢出截断为 `0x7FFFFFFF`、导致导入 `.cfg` 后 `float`/`int32_t` 负数被清掉符号位变正数的问题；改为 `std::from_chars(..., uint32_t)` 与 `std::stoull`/`std::stoll`，并在 `Variable::setRawValue()` 中让 `F32` 跳过掩码位移以兼容历史受损 `.cfg`。
- **SERIAL 板端驱动**：源码位于 `gs32link/drivers/GS32Scope/`（`GS32Scope.c`、`GS32Scope.h`，同目录另有独立的高速采样驱动 `GS32ScopeRecorder.c`、`GS32ScopeRecorder.h`，不含单独 `README.md` 与 `GS32ScopeProtocol.h`）。CMake `POST_BUILD` 与 CI 打包脚本均将其复制至运行目录 `drivers/GS32Scope/`。协议 1.2 通过 ELF 中的 `____serialDriverSettings` 握手，支持批量标量读、数组分块读和受控写入，允许访问的 RAM 区间由板端工程显式注册。
- **校验算法**：协议 1.2 校验表每项按 8 步多项式迭代生成，计算时每半字节右移 4 位（不同于标准 CRC-16/MODBUS），勿随意替换。
- **UI 细节**：修复右上角「已连接 / 未连接」徽标随采样率字宽抖动问题（`src/Gui/Gui.cpp`），预留固定槽宽，实测 `0.00 Hz`、`100.00 Hz`、`999.99 Hz` 位置完全对齐。
- **文档与规范**：根目录 `README.md` 与 `README.pdf` 已同步更新，新增 **高速采样** 章节（含板端移植步骤、4 项宏说明与触发采样流程）、更新 **串口驱动**（精简为 `GS32Scope.h/.c` 两文件并注明自动放行高速采样块）、**采集设置** 与 **常见问题**，并基于实板重拍/新增配图至 29 张（`images/01-introduction.png`～`29-recorder-capture.png`，含最新采集设置截图与高速采样实板捕获图）。

## 构建、打包与验证现状

- 本地 `build/GS32Scope.exe` 已完成 Release 构建（MinGW-w64 GCC 13.1.0 + CMake），`build/drivers/GS32Scope/` 仅含四份板端 C/H 文件（`GS32Scope.c/.h` 与 `GS32ScopeRecorder.c/.h`），真实 `build/drivers/gs32link_gslink.dll` 已校验无误。
- GitHub Actions（`.github/workflows/build.yml`）仅在手动触发 `workflow_dispatch` 时构建并发布带版本号的 Windows Release（默认 `V1.0.0`），普通推送不会自动发版。
- 实板验证：
  - JTAG 已实测 1000 Hz 多变量连续采样、数组快照、触发捕获、表格写入与浅色/深色主题；
  - SERIAL 已在实板完成 460800 8N1 连续采样（三标量约 953 Hz）、1000 点数组读取、变量写入回读，以及板端 SCI FIFO 中断接收验证。
