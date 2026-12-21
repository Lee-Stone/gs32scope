# GS32Scope

GS32 在线变量示波器，采用 Dear ImGui + ImPlot 深色圆角界面与中文交互。

当前分支是 GS32Scope 的全新重构版（原 Qt 版保留在 `main` 分支历史中）。

## 当前范围

- **目标固定为 RISC-V（GS32 DSP）**，不提供芯片型号选择。
- **只保留 JTAG 调试接口**：通过 `gs32link_gslink.dll`（FTDI MPSSE + JTAG + RISC-V SBA）访问目标 RAM。
- 不包含：Simulation、SCI/UART、CAN 网关、ST-Link/JLink、Recorder、Network Probe、SWO Trace。
- 变量导入使用 **GDB / ELF** 流程（仓库自带 `gdb.exe`，已验证可解析 GS32 RISC-V ELF）。

## 功能

### 变量查看与工程

- ELF 导入变量（搜索、Ctrl 多选、双击导入、重复导入提示）、添加/复制/删除/编辑变量、从 ELF 刷新地址、ELF 变化提示与自动刷新。
- 变量表：名称/地址/类型、彩色标记、复制/删除/属性右键菜单、F2/Delete 快捷键。
- 变量属性：ELF 符号覆盖、地址/类型手动编辑、写入开关、写入范围限制、后处理（右移、掩码）、定点数。
- 工程 `.cfg` 保存/打开/另存为、命令行 `-p/--project`、每 2 分钟自动保存。
- 顶部大按钮开始/停止、单次捕获；采集状态显示已停止/采样中/等待触发/已触发；右上角连接状态徽标与实时采样率。

### 采样、触发与内存

- 采样频率（1 Hz–1 MHz）、视口宽度 [ms]（滚动时间窗口）。
- **采样组触发**：边沿（上升/下降/任意 + 电平/迟滞）、窗口（进入/离开 + 上下限）、数值（变为/离开/变化）、脉冲（高/低脉冲 + 长于/短于）、周期、频率、超时；支持触发位置 [%]、保持时间 [ms]。
- 单次触发捕获窗口并在图区显示 T 标记；连续触发统计触发次数并继续等待下一次触发。
- 采样组采集参数覆盖：为单个采样组设置独立采样频率与视口宽度。
- 采样内存上限（MB，0 为无限制）：达到上限后丢弃最旧样本，状态栏显示实时样本内存用量；CSV 日志保留全部样本。
- 单次 JTAG 批量事务读取所有当前采样变量；支持连续记录，并可将当前组件中的变量导出为 CSV。

### 图表、表格与游标

- 组件窗口可停靠、分屏、切换标签和关闭。关闭后可在采样组树勾选恢复。右键打开「新建 → 组件」可直接选择类型，在弹窗中点「完成」后添加。
- 类型：曲线、柱状图、表格、XY 图。
- **XY 图**：可选择 X 轴变量和散点或折线。开启「数组显示」后只接受从 ELF 识别出长度的一维数组，X 轴显示下标，Y 轴显示元素值。每次开始或单次采样读取一次，连续采样期间保留该次结果。旧工程中的数组可用「刷新地址」补齐长度和首地址。
- **表格**：独立显示变量类型。右键点击某行的读取值，可单独切换十进制、十六进制和二进制。浮点数与定点数在十六进制和二进制下显示存储位模式。可选备用写入列、地址列和条件高亮。
- **游标**：曲线和 XY 图支持 X、Y、X+Y 模式。采样前可在坐标轴上拖动游标，有采样点后可使用吸附。
- **统计**：采样过程中实时统计，可选区间或整段数据；t0/t1/dt、最小值、最大值、差值、平均值、标准差；数字信号频率统计。
- **实时视图**：采样中滚轮缩放会释放时间轴锁定，双击曲线恢复自动跟随。右键点击图区或坐标轴可调整坐标轴选项。
- 每个图表支持采样率限制（最大/1 Hz/10 Hz/100 Hz/1 kHz，受限变量不写入日志）。
- 图表变量列表：快速显示/隐藏、改色、右键删除；缺失变量以红色显示。

### 界面与设置

- `设置 → 首选项` 的「常规」可设置个性主题、界面缩放（50%–140%，默认 100%）、项目自动保存、日志目录、浮点小数位和采样内存上限。个性主题支持浅色、深色和跟随 Windows 应用主题，默认深色。
- `设置 → 首选项` 的「图片导出」可设置导出目录、文件名、每次询问保存位置和递增文件名。
- `文件 → 保存图片` 或 `Ctrl+P` 可将当前组件保存为 PNG，默认目录为「图片/GS32Scope」。
- `选项 → 采集设置`：ELF、刷新/停止选项、采样率、视口宽度、JTAG/RISC-V 调试设置、日志记录、GDB 命令、MCP 端口。
- 字体采用 Noto Sans CJK SC（中文、字母与数字，正文 Medium，标题 Bold，SIL OFL）和 FontAwesome 图标，按实际缩放像素重建。窗口布局保存在 `imgui.ini`。

### MCP 服务器（AI 代理集成）

- 内置本地 HTTP MCP 服务器，默认 `http://127.0.0.1:8765/mcp`；端口可在采集设置或 `general.ini` 修改，被占用时自动递增。
- 状态栏右侧显示 MCP 指示点，悬停可查看端口与代理连接状态，同时显示样本内存用量。
- 支持的 MCP 工具（部分）：`get_instance_info`、`get_acquisition_state`、`start_acquisition`、`stop_acquisition`、`list_variables`、`get_variable_value`、`set_variable_value`、`get_variable_stats`、`get_curve_data`、`add_variable`、`remove_variable`、`configure_variable`、`list_groups`、`list_plots`、`set_active_group`、`add_plot`、`delete_plot`、`configure_plot`、`add_variable_to_plot`、`set_sampling`、`set_trigger`、`set_logging`。
- 示例配置（Claude Code `.mcp.json`）：

```json
{
  "mcpServers": {
    "gs32scope": {
      "type": "http",
      "url": "http://127.0.0.1:8765/mcp"
    }
  }
}
```

## 目录

```
src/                应用源码
  Gui/              ImGui/ImPlot 界面（中文）
  MemoryReader/     IDebugProbe + Gs32JtagProbe（JTAG 适配）
  DataHandler/      变量采样线程（批量读取、触发、内存限制、频率限制）
  Trigger/          采样组触发配置与求值器
  McpServer/        本地 HTTP MCP 服务器
  Variable*/        变量模型与配置
  Plot*/            曲线/柱状/表格/XY 与采样组
  GdbParser/        ELF -> 变量列表（GDB MI）
  ConfigHandler/    工程读写
third_party/        imgui、implot、GLFW、spdlog、mINI、nfd、CLI11、GDB、nlohmann/json、stb_image_write、fonts（Noto Sans CJK SC / FontAwesome）
gs32link/           GS32Link 通讯库源码（当前仅构建 gslink JTAG 后端）
```

## 构建

依赖：Windows x64、MinGW-w64（g++ 13+）、CMake 3.16+、系统 OpenGL；GLFW、spdlog、GDB、nlohmann/json、stb_image_write 等已放在 `third_party/`。

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
```

如果 CMake 找不到编译器，可显式指定：

```powershell
cmake -S . -B build -G "MinGW Makefiles" `
  -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe `
  -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe `
  -DCMAKE_MAKE_PROGRAM=C:/Qt/Tools/mingw1310_64/bin/mingw32-make.exe
cmake --build build -j8
```

构建会同时生成 `build/drivers/gs32link_gslink.dll`，并复制 `glfw3.dll`、`libspdlog.dll`、`gdb.exe`、`imgui.ini`、字体与 MinGW 运行库到可执行文件目录，`build\GS32Scope.exe` 可直接运行。

推送到 `GS32Scope` 或向该分支提交拉取请求时，GitHub Actions 会构建 Windows x64 Release，并验证程序的命令行入口、GDB 和 JTAG 驱动能从构建包加载。构建成功后，可从该次运行的 Artifacts 下载 `GS32Scope-windows-x64`，完整解压后运行其中的 `GS32Scope.exe`。

## 运行

```powershell
build\GS32Scope.exe
# 或直接打开工程
build\GS32Scope.exe -p .\test.cfg
```

首次运行后在“选项 → 采集设置”中选择 `*.elf`、采样率、JTAG 速度（默认 4000 kHz）：

1. 在“变量”区域点击“导入变量”，搜索并勾选变量后点击“导入”（或双击变量直接导入）。
2. 将变量拖入右侧图表，或在采样组中新建/选择图表；右键/双击图表可编辑属性。
3. 点击“已停止”开始连续采样，或点击“单次”执行一次捕获。
4. 需要触发时右击采样组并选择“触发设置”，启用触发并选择可见曲线图中的变量作为触发源。

## 许可

本仓库包含 GPLv3 许可的开源代码与第三方组件，分发前请阅读根目录 `LICENSE` 与 `third_party/` 下各组件许可。原 GS32Scope Qt 版保留在 `main` 分支历史中。
