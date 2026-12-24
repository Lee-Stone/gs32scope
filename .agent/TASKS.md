# GS32Scope — 当前进度与后续计划（TASKS.md）

> 更新于 2026-12-22。状态图例：`[x]` 已完成；`[~]` 部分完成/待复测；`[ ]` 未开始。

---

## 1. 近期已完成

- [x] **ImGui + ImPlot 重构与核心功能集**：变量导入与编辑（手动符号、自定义地址、位域后处理、定点、自定义枚举、写入限制）、四类组件（曲线/表格/XY 图/柱状图）、7 类采样组触发、游标与区间统计、CSV 连续记录与单组件导出、PNG 导出、工程 `.cfg` 读写与自动保存、深色/浅色/跟随系统主题、OpenGL3/OpenGL2 回退、本地 HTTP MCP 服务（22 工具）。
- [x] **XY 数组显示与曲线跟随优化**：支持一维数组分块快照读取与 0 基下标绘图；默认关闭新建组件自动适应、优化 1000 Hz 轮询时间节拍与暂停/双击恢复体验；修复空柱状图拖入首个变量崩溃问题。
- [x] **SERIAL 串口采集与板端驱动**：新增 Windows SERIAL 后端（协议 1.2，COM 扫描、波特率、驱动检测、FTDI 1 ms 低延迟自动管理）与板端 C 驱动；在实板完成 460800 连续采样（三标量约 953 Hz）、1000 点数组读与写入回读，并验证 SCI FIFO 中断接收。
- [x] **右上角连接状态位置固定**：`src/Gui/Gui.cpp` 为「已连接 / 未连接」徽标和右侧采样率预留固定宽度，实测 `0.00 Hz`、`100.00 Hz`、`999.99 Hz` 位置零偏移。
- [x] **串口驱动目录与 CI 整理**：将板端驱动移至 `gs32link/drivers/GS32Scope/`（移除独立 README），CMake 与 CI 打包脚本输出至运行/发行目录 `drivers/GS32Scope/` 并校验不含多余 README。
- [x] **SERIAL 采集设置界面优化**：移除 `SERIAL` 模式下多余的「目标」与独立「检测状态」行，点击「检测驱动」后状态同行显示于按钮右侧，波特率改为 `9600`～`3000000` 共 16 档下拉选择。
- [x] **修复 `.cfg` 导入负数变正数缺陷**：修复 Windows 下 `atoi`/`atol` 解析 `mask = 4294967295` 截断为 `0x7FFFFFFF` 导致符号位被清空的问题，并通过导入含 `F32`/`I32` 负值及历史受损 `mask` 的 `.cfg` 实测验证通过。
- [x] **高速采样驱动与采集设置集成（50 µs / 20 kHz+ 环形缓冲，JTAG & SERIAL 通用）**：拆分板端为 `GS32Scope.h/.c`（串口）与 `GS32ScopeRecorder.h/.c`（高速采样，删除冗余 `GS32ScopeProtocol.h`），注释统一为英文 `/* ... */` 并消除 `_Static_assert` C99/C11 警告，仅需宏配置与中断单行调用 `GS32Scope_recorderStep()`，支持环形预触发与可选浮点触发；上位机迁入「采集设置 → 高速采样」并对齐右侧控件、去除冗余提示与 `(?)`、修复重编浮窗停靠缺陷。已完成 C99/C11 零警告编译、板端单元测试，以及 JTAG/SERIAL 双接口实板检测与 20 kHz / 50% 预触发波形验证。
- [x] **修复退出卡死与 FTDI/串口占用问题**：移除退出期 `FreeLibrary(ftd2xx.dll / gs32link_gslink.dll)` 死锁，补齐 `cancelIo()`、退出前强制 `stopAcqusition()`、先关 MCP 监听套接字与 `spdlog::shutdown()` 前对象析构，实板验证 JTAG / SERIAL 采样中关闭约 `0.17s` 正常退出并立即释放 FTDI/COM 口。
- [x] **1000 Hz 多变量采样与多窗格停靠优化**：合并连续地址 SBA 突发读取、消除批内 `0x87` USB 分片、`ScrollingBuffer` 增量拷贝、`timeBeginPeriod(1)` + 高优先级采样线程与 `ImGuiCond_FirstUseEver` 布局持久化；实板 5 变量 1000 Hz 实测 `1000.34 Hz`、`dt` 中位数 `1.000 ms`、0 次 `>2 ms` 卡顿。
- [x] **用户手册精简重写、高速采样章节与 29 张实板截图同步**：按清晰精简结构维护 `README.md` 与 `README.pdf`（新增 **高速采样** 驱动配置与检测采样章节，同步更新 **串口驱动** 为两文件并更新 **采集设置** 与 **常见问题**，保持零第三方品牌名、无标题括号注解与无 GitHub/Issue/Release 文案），基于实板重拍/新增配图至 29 张（`images/01`～`29`），根目录 `README.pdf` 已同步导出。
- [x] **高速采样量程保持与本地一键打包脚本**：修复 `GuiPlots.cpp` 高速采样关闭 X/Y「自动适应」后重启仍强制重置 X 量程的问题并实测验证通过；新增 `.github/scripts/build.bat` 本地一键检查环境与编译打包 `GS32Scope V1.0.0` 至项目根目录，并使 `package-windows.ps1` 兼容 Windows PowerShell 5.1 与 PowerShell 7。
- [x] **工作区 Agent 规范迁移**：新建 `.agent/`（`rules/gs32scope.md`、`HANDOFF.md`、`PROJECT_CONTEXT.md`、`MEMORY.md`、`TASKS.md`）并删除过时的 `begin.rule`。

## 2. 待验证 / 后续计划

- [ ] **SERIAL 高速主动推流模式（10 kHz 以上）**：当前 SERIAL 协议 1.2 为主机问答式轮询，受限于 USB-UART 往返延迟（约 1 kHz 级）。后续需设计并实现板端主动流推协议（上位机一次下发变量表，板端定时器/中断按设定周期连续发送打包帧，支持高波特率与 DMA/发送缓冲），突破 1 ms 往返瓶颈，满足 10 kHz+ 实时采样需求。
- [~] **串口驱动最新修改后的整套实板复测**：在串口空闲时对连续采样、数组与写入做整套实板回归。
- [ ] **旧显卡 / 第二台电脑兼容性确认**：将最新打包产物复制到曾出现黑屏的电脑验证 OpenGL3 / OpenGL2 自动回退与日志输出。
- [ ] **按需触发 Windows Release**：如确认本轮改动全部就绪，可在 GitHub Actions 手动运行 `Publish GS32Scope` 工作流生成新版本发行包。
- [ ] **更高采样速率探索（按需）**：若未来需要 10 kHz 级硬件连续流，需在 `gs32link` 或自研调试器固件中实现 STREAM 块流通道，而非仅提高主机轮询设定值。

## 3. 已明确排除（勿恢复）

- Simulation 仿真后端、旧 SCI 后端、CAN 网关、ST-Link / J-Link / GDB Server / OpenOCD、SWO 跟踪采样 / Trace Viewer、应用内烧录（Flash）。
