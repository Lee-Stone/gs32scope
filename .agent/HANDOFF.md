# GS32Scope 开发交接

更新于 2026-12-22。

新会话接手时，先阅读本页与 [.agent/rules/gs32scope.md](rules/gs32scope.md)，再按需查阅同目录的 [PROJECT_CONTEXT.md](PROJECT_CONTEXT.md)、[MEMORY.md](MEMORY.md) 与 [TASKS.md](TASKS.md)。如历史记录与实际代码冲突，以本页和当前源码为准。

## 当前范围

- Windows x64、C++20、Dear ImGui + ImPlot、面向 GS32 RISC-V。
- 支持 **JTAG**（GS32-LINK，`gs32link_gslink.dll`）与 **SERIAL**（Windows COM，协议 1.2）。旧 SCI、仿真（Simulation）、CAN、跟踪采样（Trace Viewer）、Recorder 与应用内烧录继续停用。
- 手册源文件为根目录 `README.md` 与 `README.pdf`；发行包中的手册名为 `GS32Scope用户手册.pdf`，本地缺失时「帮助 → 文档」自动打开格见半导体官网。
- 参考资料、测试脚本、mock 驱动与截图统一保留在被 `.gitignore` 忽略的 `.zcode/` 目录中，受跟踪源码和文档保持完全品牌中立。

## 最新代码状态

- **退出防卡死与 FTDI/串口资源释放**：修复采样中关闭或切换接口时进程残留并锁死 FTDI/COM 口的问题——`SerialDebugProbe`、`Gs32JtagProbe` 与 `FtdiJtag` 移除析构/静态析构期 `FreeLibrary(ftd2xx.dll / gs32link_gslink.dll)` 并改为进程级单例缓存；`IDebugProbe` 新增 `cancelIo()`（取消挂起 I/O 并清理 FIFO/缓冲区），`ViewerDataHandler` 在退出前强制执行 `cancelIo()` 与 `stopAcqusition()`，`McpServer` 先关闭监听套接字再 `join`，`main.cpp` 将核心对象放入内层作用域确保在 `spdlog::shutdown()` 前完成析构。实板验证 JTAG / SERIAL 采样中关闭窗口约 `0.17s` 内正常退出（`rc=0`）并立即释放双通道 FTDI 与 COM 口。
- **1000 Hz 多变量采样与多窗格持久化优化**：`riscv_debug.cpp` 在 `readRegions()` 中按地址排序并合并相邻/重叠区间为单次 SBA 自增突发读取（5 个相邻 `float` 从 17 笔降至 9 笔 DMI 扫描，单次读取延迟中位数降至 `0.307 ms`）；`ftdi_jtag.cpp` 仅在 `flushBatch()` 末尾发单次 `0x87` 消除 USB 分片；`ScrollingBuffer::copyData()` 改为增量环形拷贝；`ViewerDataHandler` 采集期启用 `timeBeginPeriod(1)` 与 `THREAD_PRIORITY_ABOVE_NORMAL` 并收紧节拍重锚阈值；`GuiPlots.cpp` 将首次停靠改为 `ImGuiCond_FirstUseEver` 以保留 `imgui.ini` 中的多窗格分屏布局。实板 5 变量 1000 Hz 采样平均 `1000.34 Hz`、`dt` 中位数 `1.000 ms`、0 次 `>2 ms` 丢拍。
- **SERIAL 上位机**：`src/MemoryReader/SerialDebugProbe.cpp` 实现 Windows COM 串口采集（支持 FTDI D2XX 1 ms 低延迟自动切换与退出恢复，枚举时跳过已被其他句柄打开的通道，`identify()` 增设清缓冲重试以保证 JTAG→SERIAL 一次握手成功）。`src/Gui/GuiAcqusition.cpp` 在 `SERIAL` 模式下移除「目标」与独立「检测状态」行，点击「检测驱动」后状态直接显示在按钮右侧（使用主题适配的 `GuiHelper::successTextColor()` / `errorTextColor()`），并将波特率改为包含 `9600`～`3000000` 共 16 档常用速率的下拉选择框。工程 `.cfg` 持久化 `serial_port` 与 `serial_baud`，旧工程默认沿用 JTAG。
- **`.cfg` 导入符号位修复**：修复 Windows LLP64 下 `ConfigHandler::loadVariables()` 使用 `atoi`/`atol` 解析 `mask = 4294967295`（`0xFFFFFFFF`）与 `color`（`0xFFxxxxxx`）溢出截断为 `0x7FFFFFFF`、导致导入 `.cfg` 后 `float`/`int32_t` 负数被清掉符号位变正数的问题；改为 `std::from_chars(..., uint32_t)` 与 `std::stoull`/`std::stoll`，并在 `Variable::setRawValue()` 中让 `F32` 跳过掩码位移以兼容历史受损 `.cfg`。
- **SERIAL 板端驱动**：源码位于 `gs32link/drivers/GS32Scope/`（`GS32Scope.c`、`GS32Scope.h`、`GS32ScopeProtocol.h`，不含单独 `README.md`）。CMake `POST_BUILD` 与 CI 打包脚本均将其复制至运行目录 `drivers/GS32Scope/`。协议 1.2 通过 ELF 中的 `____serialDriverSettings` 握手，支持批量标量读、数组分块读和受控写入，允许访问的 RAM 区间由板端工程显式注册。
- **校验算法**：协议 1.2 校验表每项按 8 步多项式迭代生成，计算时每半字节右移 4 位（不同于标准 CRC-16/MODBUS），勿随意替换。
- **UI 细节**：修复右上角「已连接 / 未连接」徽标随采样率字宽抖动问题（`src/Gui/Gui.cpp`），预留固定槽宽，实测 `0.00 Hz`、`100.00 Hz`、`999.99 Hz` 位置完全对齐。
- **文档与规范**：根目录 `README.md` 与 `README.pdf` 已同步更新，按精简清晰结构重写并重拍全套 27 张实板高清截图（`images/01-introduction.png`～`27-preferences.png`），主图采用多组件并列停靠布局，弹窗统一无裁切独立装框，串口驱动仅保留中断接收移植方式并去除已下线的自定义枚举与标题括号注解。

## 构建、打包与验证现状

- 本地 `build/GS32Scope.exe` 已完成 Release 构建（MinGW-w64 GCC 13.1.0 + CMake），`build/drivers/GS32Scope/` 仅含三份板端 C/H 文件，真实 `build/drivers/gs32link_gslink.dll` 已校验无误。
- GitHub Actions（`.github/workflows/build.yml`）仅在手动触发 `workflow_dispatch` 时构建并发布带版本号的 Windows Release（默认 `V1.0.0`），普通推送不会自动发版。
- 实板验证：
  - JTAG 已实测 1000 Hz 多变量连续采样、数组快照、触发捕获、表格写入与浅色/深色主题；
  - SERIAL 已在实板完成 460800 8N1 连续采样（三标量约 953 Hz）、1000 点数组读取、变量写入回读，以及板端 SCI FIFO 中断接收验证。
