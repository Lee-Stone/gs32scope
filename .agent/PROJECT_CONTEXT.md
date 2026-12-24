# GS32Scope — 项目架构与构建环境（PROJECT_CONTEXT.md）

> 更新于 2026-12-22。与 [.agent/rules/gs32scope.md](rules/gs32scope.md)、[HANDOFF.md](HANDOFF.md)、[MEMORY.md](MEMORY.md)、[TASKS.md](TASKS.md) 配套。

---

## 1. 项目定位与整体架构

- **项目名称**：GS32Scope
- **运行平台**：Windows x64 桌面应用（C++20）
- **目标架构**：GS32 RISC-V（固定目标，无型号下拉）
- **通信接口**：
  - **JTAG**：`Gs32JtagProbe` 动态加载 `drivers/gs32link_gslink.dll`（FTDI MPSSE + JTAG + RISC-V 0.13.2 SBA 批量读写）
  - **SERIAL**：`SerialDebugProbe` 通过 Windows COM（FTDI D2XX 低延迟优先 + Win32 Serial 回退）与板端 `gs32link/drivers/GS32Scope` 通信（协议 1.2）

```text
src/main.cpp
  ├─ CLI11: -d/--debug, -p/--project <cfg>
  ├─ spdlog: stdout + %APPDATA%/GS32Scope/logs/logfile.txt (5 MB × 10)
  ├─ 核心管理器: PlotGroupHandler / VariableHandler / PlotHandler
  │              ViewerDataHandler / ConfigHandler / NFDFileHandler
  └─ Gui (独立主线程)
        ├─ GLFW + OpenGL 3.0 (失败自动回退 OpenGL 2.0 固定管线)
        │    └─ Dear ImGui (Docking) + ImPlot
        │         ├─ 菜单栏（右侧固定槽宽：已连接/未连接 + 实测采样率）
        │         ├─ 状态栏（状态提示、样本内存、MCP 服务指示点）
        │         ├─ 左侧「变量查看」（控制区、变量表、采样组树与组件设置）
        │         ├─ 绘图区（曲线 / 表格 / XY 图[含数组快照] / 柱状图）
        │         └─ 弹窗（采集设置 / 首选项 / 变量属性 / 组件属性 / 采样组属性 / 触发设置 / 导入变量 / 关于）
        ├─ ViewerDataHandler（采样线程）
        │    ├─ IDebugProbe -> Gs32JtagProbe / SerialDebugProbe
        │    ├─ 批量标量读 readMemoryBatch & 数组分块读 readMemory
        │    ├─ Trigger::evaluate（7 类采样组触发状态机）
        │    ├─ ScrollingBuffer / 采样内存上限 / 每组件限速
        │    └─ CSVStreamer（连续采样日志）
        ├─ ConfigHandler：.cfg (mINI) 读写与旧配置兼容
        ├─ GdbParser：调用随包 gdb.exe --interpreter=mi 解析 ELF 符号与数组
        ├─ McpServer：Winsock 本地 HTTP JSON-RPC (127.0.0.1:8765/mcp，23 工具)
        └─ NFDFileHandler：原生文件对话框
```

---

## 2. 目录结构

```text
gs32scope/
├─ CMakeLists.txt                       主构建入口（含可选 GS32SCOPE_RELEASE_VERSION）
├─ README.md / README.pdf               用户手册源文件与已导出 PDF（打包重命名为 GS32Scope用户手册.pdf）
├─ images/                              用户手册配图（29 张）
├─ imgui.ini                            默认最小布局文件
├─ LICENSE                              开源许可
├─ .agent/                              Agent 工作区约束与记忆文档
│  ├─ rules/gs32scope.md                核心约束（always_on）
│  ├─ HANDOFF.md / PROJECT_CONTEXT.md / MEMORY.md / TASKS.md
├─ .github/
│  ├─ workflows/build.yml               手动触发 Windows Release 打包与发布
│  └─ scripts/
│     ├─ build.bat                      双击本地一键检查环境、编译并打包 GS32Scope V1.0.0 至项目根目录
│     └─ package-windows.ps1            发行包组装与无编译器 PATH 冒烟验证（兼容 PS 5.1 / PS 7）
├─ src/
│  ├─ main.cpp / commons.cpp
│  ├─ Gui/                              ImGui/ImPlot 界面各模块
│  ├─ MemoryReader/                     IDebugProbe、Gs32JtagProbe、SerialDebugProbe
│  ├─ DataHandler/                      ViewerDataHandler 采样线程、触发、日志与内存控制
│  ├─ Trigger/                          Trigger.hpp 7 类触发器
│  ├─ McpServer/                        本地 HTTP MCP 服务器
│  ├─ GdbParser/                        GDB/MI ELF 符号与一维数组解析
│  ├─ ConfigHandler/                    工程 .cfg 读写
│  ├─ Variable/, VariableHandler/       变量模型与管理
│  ├─ Plot/, PlotHandler/, PlotGroupHandler/
│  └─ CSVStreamer/, ScrollingBuffer/, MovingAverage/, Statistics/, FileHandler/, ImguiPlugins/
├─ gs32link/
│  ├─ include/gs32link.h                纯 C ABI
│  ├─ common/gs32link_util.h
│  └─ drivers/
│     ├─ gslink/                        JTAG 真实驱动源码（FTDI + RISC-V SBA）
│     └─ GS32Scope/                     板端 C 驱动源码（串口 GS32Scope.c/.h + 高速采样 GS32ScopeRecorder.c/.h）
├─ third_party/                         imgui, implot, GLFW, spdlog, mINI, nfd, CLI11, GDB, nlohmann, stb, fonts
├─ build/                               本地构建与运行目录（gitignored）
└─ .zcode/                              本地测试脚本、mock、截图与便携工具（gitignored）
```

---

## 3. 编译、运行与发行打包

### 3.1 工具链
- **编译器**：MinGW-w64 `g++` / `gcc` 与 `mingw32-make`（CI 使用 MSYS2 UCRT64 MinGW-w64）。
- **CMake**：>= 3.16。
- **编译标志**：`-std=c++20 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -Wa,-mbig-obj -static-libstdc++ -static-libgcc`。

### 3.2 本地构建命令（PowerShell）
```powershell
# 构建前如 GS32Scope.exe 正在运行，需先关闭
# 若 MinGW 工具链不在 PATH 中，可通过 -DCMAKE_CXX_COMPILER / -DCMAKE_C_COMPILER / -DCMAKE_MAKE_PROGRAM 指定
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
```

`POST_BUILD` 自动输出并校验以下运行资产至 `build/`：
- `GS32Scope.exe`（或带 `-DGS32SCOPE_RELEASE_VERSION=V1.0.0` 时为 `GS32Scope V1.0.0.exe`）
- `glfw3.dll`、`libspdlog.dll`、`gdb.exe`、`imgui.ini`、`fonts/`
- MinGW 运行库（`libwinpthread-1.dll`、`libgcc_s_seh-1.dll`、`libstdc++-6.dll`，同时复制到 `build/` 与 `build/drivers/`）
- `drivers/gs32link_gslink.dll`
- `drivers/GS32Scope/{GS32Scope.c, GS32Scope.h, GS32ScopeRecorder.c, GS32ScopeRecorder.h}`（先清理旧目录再复制，保证无多余文件）

### 3.3 运行与用户数据路径
- 启动：`build\GS32Scope.exe`（支持 `-p <工程.cfg>`、`-d/--debug`）
- 强制 OpenGL2 回退测试：环境变量 `GS32SCOPE_FORCE_GL2=1`
- 日志：`%APPDATA%\GS32Scope\logs\logfile.txt`（优雅关闭时 flush）
- 首选项：`%APPDATA%\GS32Scope\general.ini`（`ui_theme`、`ui_scale`、`ui_scale_rev`、`float_precision`、`project_auto_save`、`log_directory`、`sample_memory_limit_mb`、`screenshot_*`、`mcp_port`）
- 默认截图目录：`%USERPROFILE%\Pictures\GS32Scope`

### 3.4 Windows 发行打包与 CI
- `.github/scripts/package-windows.ps1`：兼容 Windows PowerShell 5.1 与 PowerShell 7，校验 `README.pdf` 为合法 PDF，复制所有运行文件、`drivers/GS32Scope/*`、`LICENSE`、`README.md`、`images/` 与重命名后的 `GS32Scope用户手册.pdf`，并在无编译器 PATH 环境下冒烟测试 `--help`、`gdb.exe --version` 及 `drivers/gs32link_gslink.dll` 导出符号。
- `.github/scripts/build.bat`：支持双击运行的本地编译打包脚本，默认编译 `V1.0.0`（可传版本参数），执行版本号与仓库校验、工具链检测（CMake >= 3.16、MinGW-w64 x64、运行库 DLL、PowerShell）、`build-release/` 编译、调用 `package-windows.ps1` 组装与冒烟测试、生成并校验 ZIP，最终输出 `GS32Scope V1.0.0/` 与 `GS32Scope V1.0.0.zip` 至项目根目录。
- `.github/workflows/build.yml`：手动触发 `workflow_dispatch`，打包 ZIP 并校验关键文件存在且不含 `drivers/GS32Scope/README.md`，随后上传产物并创建 GitHub Release。

---

## 4. 核心模块要点

### 4.1 探针接口（`IDebugProbe`）
- **JTAG（`Gs32JtagProbe`）**：动态加载 `drivers/gs32link_gslink.dll`，配置 `backend="gslink"`, `device="riscv32"`, `interface="jtag"`, 默认 `4000 kHz`。`readMemoryBatch()` 合并所有标量变量为单次 `gs32_read` 事务；`getConnectedDevices()` 真实枚举/尝试打开设备。
- **SERIAL（`SerialDebugProbe`）**：通过 `GdbParser::findSerialDriverAddress()` 定位 ELF 中 `____serialDriverSettings`（12 字节：`version=1, revision=2, maxVariables`），经协议 1.2 读取验证；FTDI 串口优先走 D2XX 1 ms 低延迟模式并在关闭时恢复延迟；支持批量标量读、数组分块读与 1/2/4 字节变量写入。

### 4.2 数据、触发与配置
- **变量类型**：`U8/I8/U16/I16/U32/I32/F32` 及一维数组（不支持 `uint64_t`、`double` 与指针）；支持右移/掩码后处理、有符号/无符号定点解释、自定义枚举、写入开关与写入上下限。
- **组件类型**：`CURVE`、`TABLE`、`XY`（支持普通 XY 与「数组显示」快照）、`BAR`；新建曲线/XY 默认关闭 X/Y 自动适应，曲线时间跟随独立控制。
- **触发**：`EDGE / WINDOW / VALUE / PULSE / PERIOD / FREQUENCY / TIMEOUT` 7 类，支持保持时间、触发位置百分比与覆盖视口宽度。
- **配置持久化（`.cfg`）**：`[elf]`、`[settings]`（含 `probe_type`、`serial_port`、`serial_baud` 等）、`[varN]`、`[plotM]`、`[plotM-seriesK]`、`[groupG]`、`[groupG-plotP]`。

### 4.3 本地 MCP 服务
- 监听 `http://127.0.0.1:<port>/mcp`（默认 `8765`，冲突自动递增最多 100 个端口），提供 23 个工具：`get_instance_info`, `get_acquisition_state`, `start_acquisition`, `stop_acquisition`, `list_variables`, `get_variable_value`, `set_variable_value`, `get_variable_stats`, `get_curve_data`, `list_groups`, `list_plots`, `set_active_group`, `add_plot`, `delete_plot`, `configure_plot`, `add_variable_to_plot`, `add_variable`, `remove_variable`, `configure_variable`, `set_trigger`, `set_sampling`, `detect_recorder`, `set_logging`。
