---
trigger: always_on
description: >-
  GS32Scope 项目级核心开发约束、架构边界、UI/代码规范、构建验证与 Git 协作规则。
---

# GS32Scope — Agent 项目级约束规则

> 适用仓库：`gs32scope`（当前开发分支：`GS32Scope`；`main` 保留旧 Qt 历史版本）
> 配套记忆文档：[.agent/HANDOFF.md](../HANDOFF.md)、[.agent/PROJECT_CONTEXT.md](../PROJECT_CONTEXT.md)、[.agent/MEMORY.md](../MEMORY.md)、[.agent/TASKS.md](../TASKS.md)

## 0. 会话启动与收尾流程

开始任何实质修改前：
1. 阅读 `.agent/HANDOFF.md` 了解当前最新代码、实板状态与待办；按任务需要查阅 `.agent/PROJECT_CONTEXT.md`、`.agent/MEMORY.md`、`.agent/TASKS.md` 与根目录 `README.md`。
2. 执行 `git branch --show-current`、`git status --short`、`git log -5 --oneline`，确认分支为 `GS32Scope` 及当前工作区状态。

冲突处理优先级：
**用户在当前会话中的最新明确指令 > 本规则硬性约束 > 实际代码与构建验证事实 > 历史记忆文档。**

任务完成后：
- 如架构、关键技术事实、避坑经验或进度发生变化，同步更新 `.agent/` 下的对应记忆文档（以及本地 `.codex/` 若存在）。

---

## 1. 硬性约束（最高优先级）

### 1.1 分支与 Git 保护
- **所有开发仅在 `GS32Scope` 分支进行**；`main` 保存旧 Qt 版本，严禁修改、重置、强推或合并覆盖 `main`。
- 不要将旧 `main` 分支的 Qt `app/`、`tests/`、`qmake` 或已移除的旧功能迁移回当前分支。
- **仅在用户明确要求“提交 / 推送 / commit / push”时**才执行 `git commit` / `git push`。
- 提交信息使用英文，遵循 `feat: ...` / `fix: ...` 格式；推送前先检查远端是否有更新（`git pull --ff-only origin GS32Scope`），绝不 `push --force`。

### 1.2 产品范围
- **支持平台**：Windows x64，Dear ImGui + ImPlot 全中文桌面端，C++20。
- **支持接口**：
  - **JTAG**：通过 `gs32link_gslink.dll`（FTDI MPSSE + JTAG + RISC-V SBA）连接 GS32-LINK；
  - **SERIAL**：通过 Windows COM（协议 1.2，`____serialDriverSettings` 握手）配合板端 C 驱动 `gs32link/drivers/GS32Scope`。
- **固定目标**：RISC-V / GS32（不做芯片型号选择列表）。
- **明确排除（禁止重新引入）**：Simulation 仿真后端、旧 SCI 后端、CAN 网关、ST-Link / J-Link / GDB Server / OpenOCD 后端、SWO 跟踪采样 / Trace Viewer、Recorder、应用内烧录（Flash）。

### 1.3 品牌中立与目录隔离
- **受 Git 跟踪的任何文件**（源码、注释、README、CMake、CI、文档、日志、提交说明）必须保持完全品牌中立，禁止出现第三方参考产品的英文原名。
- 面向用户的界面文案与沟通统一使用**中文**；窗口标题（如 `变量查看`、`新图表0`）需与默认 `imgui.ini` 保持一致。
- 临时脚本、测试截图、mock 驱动、分析资料与便携工具统一放在被 `.gitignore` 忽略的 `.zcode/` 目录中，禁止散落到仓库根目录。
- 板端串口驱动源码位于 `gs32link/drivers/GS32Scope/`（不含单独 README），构建和 CI 打包后输出至 `build/drivers/GS32Scope/` 与发行包 `drivers/GS32Scope/`；根目录不保留 `drivers/`。
- 手册源文件为根目录 `README.md` 与 `README.pdf`，发行包中手册名为 `GS32Scope用户手册.pdf`。

### 1.4 驱动与外部资产安全
- `build/drivers/gs32link_gslink.dll` 交付时必须是真实构建的驱动 DLL，绝不能把测试用 mock DLL 遗留在构建或发行目录中。
- 重新编译前若 `GS32Scope.exe` 正在运行，需先退出/结束进程避免链接被占用。
- 未经用户明确指令，不得修改工作区外的示例工程、固件或 ELF 文件。

---

## 2. UI 与代码实现规范

### 2.1 UI 观感与交互统一
- **主题**：默认深色，支持浅色（白底、深色文字、粉色主色 `#DC8DA3`）与跟随 Windows 应用主题；采样/连接保持红绿状态语义。
- **缩放与字体**：默认缩放 `100%`（视觉基准对应旧版 `145%`），松手后生效；中英文统一使用随包附带的 Noto Sans CJK SC 清晰加粗字体，图标用 FontAwesome。
- **布局与弹窗**：圆角面板、无大片留白、无遮挡/裁切；左侧「变量查看」无外层滚动条，变量表与采样组树动态分配高度；设置/属性弹窗紧凑居中；右上角「已连接 / 未连接」徽标位置固定，不随采样率文字长度抖动。
- **表单规范**：使用 `GuiHelper::beginForm` / `formRow` / `formRowWithHint` / `sectionHeader` / `HelpMarker` 表格布局对齐，禁用旧 `drawTextAlignedToSize` 空格对齐；分区标题居中，说明文字放 `(?)` 提示；菜单「采集设置」「首选项」不加省略号。
- **渲染兼容**：保留 OpenGL 3.0 主路径 + OpenGL 2.0 自动回退（含 `GS32SCOPE_FORCE_GL2=1` 测试钩子）；中文字体图集使用简体常用汉字 + 补充字符集，不要改回全量汉字；调整缩放/字体必须通过 `fontReloadPending_` 延迟到下一帧 `NewFrame` 前重载，禁止在帧内 `io.Fonts->Clear()`。

### 2.2 编码与同步修改
- 保持 UTF-8 源文件编码及 CMake 的 `-finput-charset=UTF-8 -fexec-charset=UTF-8`，沿用现有 Tab 缩进与大括号换行风格。
- 新增或修改变量/图表/采样组/触发/偏好字段时，必须同步检查并更新：
  - `ConfigHandler` 读写与旧配置默认值兼容；
  - `Plot` / `PlotGroupHandler` / `VariableHandler` 复制、删除、改名、清空；
  - `ViewerDataHandler` 采样/触发/日志；
  - `McpServer` 对应工具列表与分发；
  - GUI 弹窗与右键菜单。

---

## 3. 构建与交付自查

1. **编译**：使用 MinGW-w64 GCC + CMake 构建 Release 到 `build/`，确认 `[100%] Built target GS32Scope`，且 `src/`、`CMakeLists.txt`、`gs32link/drivers/GS32Scope/` 无比 `build/GS32Scope.exe` 更新的源码。
2. **实测验证**：不能只报“编译通过”。交付前必须实际启动程序操作或脚本验证改动项（检查 `%APPDATA%\GS32Scope\logs\logfile.txt`、截图或实板验证），如实报告已验证项与受限未验证项。
3. **交付前检查**：
   - `build/drivers/gs32link_gslink.dll` 为真实驱动；
   - `build/drivers/GS32Scope/` 仅含 `GS32Scope.c`、`GS32Scope.h`、`GS32ScopeProtocol.h`（无单独 `README.md`）；
   - 受跟踪文件无禁用参考产品名、无构建产物或临时测试痕迹；
   - 如更新了 `README.md`，提醒用户同步重新导出 `README.pdf`。
