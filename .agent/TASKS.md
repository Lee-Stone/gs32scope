# GS32Scope — 当前进度与后续计划（TASKS.md）

> 更新于 2026-12-21。分支：`GS32Scope`。状态图例：`[x]` 已完成；`[~]` 部分完成/待复测；`[ ]` 未开始。

---

## 1. 近期已完成

- [x] **ImGui + ImPlot 重构与核心功能集**：变量导入与编辑（手动符号、自定义地址、位域后处理、定点、自定义枚举、写入限制）、四类组件（曲线/表格/XY 图/柱状图）、7 类采样组触发、游标与区间统计、CSV 连续记录与单组件导出、PNG 导出、工程 `.cfg` 读写与自动保存、深色/浅色/跟随系统主题、OpenGL3/OpenGL2 回退、本地 HTTP MCP 服务（22 工具）。
- [x] **XY 数组显示与曲线跟随优化**：支持一维数组分块快照读取与 0 基下标绘图；默认关闭新建组件自动适应、优化 1000 Hz 轮询时间节拍与暂停/双击恢复体验；修复空柱状图拖入首个变量崩溃问题。
- [x] **SERIAL 串口采集与板端驱动**：新增 Windows SERIAL 后端（协议 1.2，COM 扫描、波特率、驱动检测、FTDI 1 ms 低延迟自动管理）与板端 C 驱动；在实板完成 460800 连续采样（三标量约 953 Hz）、1000 点数组读与写入回读，并验证 SCI FIFO 中断接收。
- [x] **右上角连接状态位置固定**：`src/Gui/Gui.cpp` 为「已连接 / 未连接」徽标和右侧采样率预留固定宽度，实测 `0.00 Hz`、`100.00 Hz`、`999.99 Hz` 位置零偏移。
- [x] **串口驱动目录与 CI 整理**：将板端驱动移至 `gs32link/drivers/GS32Scope/`（移除独立 README），CMake 与 CI 打包脚本输出至运行/发行目录 `drivers/GS32Scope/` 并校验不含多余 README。
- [x] **用户手册对齐与 PDF 更新**：参考官方文档结构重写 `README.md`，合入通用 GS32 串口驱动移植章节（含轮询与中断两种模式，移除特定芯片型号），同步更新 `README.pdf`。
- [x] **工作区 Agent 规范迁移**：新建 `.agent/`（`rules/gs32scope.md`、`HANDOFF.md`、`PROJECT_CONTEXT.md`、`MEMORY.md`、`TASKS.md`）并删除过时的旧 Qt `begin.rule`。

## 2. 待验证 / 后续计划

- [~] **串口驱动最新修改后的整套实板复测**：在 COM4 空闲时使用 `.zcode/serial-validation/test_hardware.py COM4` 或实板工程完整回归连续采样、数组与写入。
- [ ] **旧显卡 / 第二台电脑兼容性确认**：将最新打包产物复制到曾出现黑屏的电脑验证 OpenGL3 / OpenGL2 自动回退与日志输出。
- [ ] **按需触发 Windows Release**：如确认本轮改动全部就绪，可在 GitHub Actions 手动运行 `Publish GS32Scope` 工作流生成新版本发行包。
- [ ] **更高采样速率探索（按需）**：若未来需要 10 kHz 级硬件连续流，需在 `gs32link` 或自研调试器固件中实现 STREAM 块流通道，而非仅提高主机轮询设定值。

## 3. 已明确排除（勿恢复）

- Simulation 仿真后端、旧 SCI 后端、CAN 网关、ST-Link / J-Link / GDB Server / OpenOCD、SWO 跟踪采样 / Trace Viewer、Recorder、应用内烧录（Flash）。
- 不修改或合并覆盖 `main` 分支保留的旧 Qt 版本。
