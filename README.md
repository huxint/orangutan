<p align="center">
  <img src="docs/assets/hero-orangutan.jpg" alt="Orangutan — 运行在自己机器上的个人 AI Agent 运行时与纯 Vulkan 原生桌面端" width="100%">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-26%20(GCC%2016.1%2B)-b24a1d?style=flat-square" alt="C++26">
  <img src="https://img.shields.io/badge/Desktop-Pure%20Vulkan%20Native-ea582a?style=flat-square" alt="Pure Vulkan Native Desktop">
  <img src="https://img.shields.io/badge/Build-xmake%203.1.1%2B-3d6b4a?style=flat-square" alt="xmake">
  <img src="https://img.shields.io/badge/Platform-Linux-476b83?style=flat-square" alt="Linux">
</p>

<p align="center">
  <a href="#核心能力">核心能力</a> ·
  <a href="#纯-vulkan-原生桌面端实机预览">桌面预览</a> ·
  <a href="#个性化主-agent-与动态专家团队">主 Agent 与团队</a> ·
  <a href="#快速开始">快速开始</a> ·
  <a href="#接入自己的应用">嵌入运行时</a> ·
  <a href="#系统架构与工作循环">系统架构</a> ·
  <a href="#测试与开发">测试与开发</a>
</p>

# Orangutan

**Orangutan** 是一个用 **C++26** 编写的本地 **Personal Agent** 运行时与 **纯 Vulkan 原生桌面端**。

它坚持三项极简而锋利的设计原则：

1. **精简工具面，Shell 自主组合**：不堆砌几十个碎片化工具包装，内置只保留核心文件读写编辑（`FileRead` / `FileWrite` / `FileEdit`）与受控进程组隔离的 `ShellExec`，让 Agent 通过真实 Shell 自主组合 `ls`、`rg`、`git`、构建与脚本能力，所有外部副作用经权限规则、交互审批与持久化审计把关。
2. **按任务动态组队，而非固定工具孤岛**：面对复杂目标时，由可定制的 **Lead Personal Agent** 按需创建**动态专家团队（Dynamic Team Specialists）**，拆分依赖任务并行推进并审查结果，而不是把工具切成孤岛。
3. **纯 C++26 + Vulkan 原生桌面端（零网页、零外部贴图）**：无 Electron、无浏览器壳、无外部位图贴图——2D 解析 SDF 界面、HarfBuzz + FreeType2 排版（内嵌 Inter 4.1 / JetBrains Mono / STIX Two Math）、原生流式 Markdown / Intelligent UI / LaTeX 公式 / Mermaid 图表与程序化组合 2D 矢量伙伴（8 造型 × 9 配色 × 8 配饰 × 6 行为个性）**全部由 Vulkan 着色器实时渲染**，进程内直连 `oran-bootstrap` 与本地 SQLite，中性极简浅 / 深双主题零延迟交互。

## 核心能力

| 能力域 | 已实现能力 |
| --- | --- |
| **纯 Vulkan 原生桌面端 (`orangutan-desktop`)** | `apps/desktop-vk/`：分层 C++26 + Vulkan 1.0 2D 解析 SDF 渲染器 + 组合式程序化 2D 矢量伙伴（8×9×8×6）+ SDL3（Wayland/X11 + 中文 IME + 原生 CSD 窗口控制）+ HarfBuzz / FreeType2（内嵌 Inter 4.1 / JetBrains Mono / STIX Two Math），支持增量流式 GFM Markdown / 原生 Intelligent UI（`ui:{metrics,chart,tabs,steps,cards,actions}` 与智能表格）/ LaTeX 数学公式 / Mermaid 图表、统一可缩放侧边栏与 3 标签对话 Inspector（托管动态团队执行树）、Agents Studio 与任务 / 日程 / 用量 / 文件 / 记忆视图、`Ctrl+K` 命令面板、9 页设置弹层、中性浅 / 深双主题与 `--screenshot` 无头离屏导出。 |
| **本地终端 CLI (`orangutan`)** | 默认构建 `orangutan` 二进制：支持 `orangutan chat` 交互对话与 `orangutan ask` 单轮提问，内置交互权限确认、SQLite 提醒与 `--demo` 零密钥本地体验。 |
| **精简工作区与 Shell 工具** | 内置 `FileRead`、`FileWrite`、`FileEdit` 与进程组隔离、可取消、限流限时的 `ShellExec`（`io::run_subprocess`）；目录浏览、全文搜索、Git 与构建由 Agent 直接通过 Shell 组合。 |
| **模型接入与提示缓存** | 支持 Anthropic Messages 与 OpenAI Responses；流式响应、原生工具调用、重试与回退、用量统计与费用估算。 |
| **会话、长期记忆与提醒** | SQLite 原子提交会话后缀与工作检查点；长对话按预算压缩模型视图而保留原始记录；支持 FTS5 + 中文子串检索的作用域长期记忆，以及持久化个人提醒。 |
| **动态子任务与 Agent 团队** | `AgentRun` 按需创建有界子会话；启用后台服务后支持动态角色团队、依赖审查、队友会话复用与定向消息。 |
| **多端消息渠道** | 可直接部署的 Telegram 私聊宿主（`oran-telegram`）、QQ 扫码绑定（`oran-qq-login`）与飞书协议适配。 |

## 纯 Vulkan 原生桌面端实机预览

`orangutan-desktop` 直接使用 **C++26 + Pure Vulkan 1.0（2D 解析 SDF 着色器 + HarfBuzz / FreeType2 字形图集 + 程序化组合 2D 矢量伙伴）** 渲染，零网页壳、零外部贴图，采用圆角浅 / 深中性单色工作区（统一侧边栏 + 46px 对齐页眉 + 双行卡片输入框 + 3 标签对话 Inspector），进程内直连 `oran-bootstrap` 与本地 SQLite：

<p align="center">
  <img src="docs/assets/desktop-vulkan-chat.png" alt="Orangutan 纯 Vulkan 桌面端（浅色主题）：原生 LaTeX 公式与 Mermaid 时序图、紧凑 Agent Team 条目、底部审批栏与右侧 Inspector 动态团队执行树" width="100%">
</p>

<p align="center">
  <img src="docs/assets/desktop-vulkan-dark.png" alt="Orangutan 纯 Vulkan 桌面端（深色主题）：中性单色暗色工作区、右侧动态团队协作树与写入 diff 审批门禁" width="100%">
</p>

<p align="center">
  <img src="docs/assets/desktop-vulkan-agents.png" alt="Orangutan 纯 Vulkan 桌面端（Agents Studio）：自定义主 Personal Agent 名称、8×9×8×6 组合 2D 矢量形象与动态专家只读视图" width="100%">
</p>

## 个性化主 Agent 与动态专家团队

所有角色形象均为 **100% 纯代码实时渲染的程序化 2D 矢量伙伴**（Vulkan SDF 着色器实时驱动呼吸、眨眼、状态指示与轻盈动效，无外部贴图），由 **8 种 SDF 造型**（`sprout` / `fox` / `cloud` / `droplet` / `shield` / `spark` / `owl` / `star`）× **9 套配色** × **8 种配饰** × **6 种行为个性**自由组合：

- **可定制主 Personal Agent**：在 `Agents` 面板中自由命名你的主 Agent，定制造型、配色、配饰与行为个性，并持久化默认模型、推理强度与专属指令。
- **按需创建的动态专家团队**：面对复杂目标时，主 Agent 通过 `TeamCreate` / `TeamMemberAdd` / `TeamTaskCreate` 动态定义角色、工具子集与依赖任务图，为每位专家分配辨识度清晰的外观组合（未显式指定时按名称稳定映射）。
- **轻量对话流 + 右侧 Inspector 执行树**：对话中仅以紧凑团队条展示协作进度，点击即可展开右侧 3 标签 Inspector（`Activity | Context | Members`）查看完整并行执行树、专家职责清单与关键写入/Shell 操作的 diff 审批门禁。

## 快速开始

### 1. 构建 C++26 核心运行时与测试

需要 **Linux**、**GCC 16.1+**、**xmake 3.1.1+**，以及系统 `libcurl` 开发文件与 `pkg-config`（依赖见 [依赖清单](docs/rules/libraries.md)）：

```sh
git clone https://github.com/huxint/orangutan.git
cd orangutan

xmake f -y -m release
xmake build -j4
xmake test -j4
make ci
```

### 2. 启动纯 Vulkan 原生桌面端 (`orangutan-desktop`)

需要系统已安装 `SDL3`、`FreeType2`、`HarfBuzz`、`Fontconfig`、`libpng16` 与 Vulkan 驱动（`libvulkan.so.1`）：

```sh
xmake build -j4 orangutan-desktop

# 零密钥本地体验（真实运行 C++26 引擎、ShellExec 与 SQLite 存储）
build/linux/x86_64/release/orangutan-desktop --demo

# 接入真实模型配置 + 深色主题
build/linux/x86_64/release/orangutan-desktop --config config.example.json --theme dark

# 无头离屏 Vulkan 渲染校验与截图（支持 --light / --dark / --inspector / --view <name>）
build/linux/x86_64/release/orangutan-desktop --validate --showcase --inspector --screenshot /tmp/orangutan-vk.png
```

### 3. 终端 CLI 交互

```sh
# 终端直接对话或单轮提问
build/linux/x86_64/release/orangutan chat --demo
build/linux/x86_64/release/orangutan ask "列出工作区文件" --demo
```

### 4. 通过 Telegram 私聊使用

```sh
xmake build -j4 oran-telegram
build/linux/x86_64/release/oran-telegram \
  --config apps/telegram/deepseek.example.json \
  --allow-user "$TELEGRAM_USER_ID" \
  --workspace "$WORKSPACE_DIR" \
  --state "$STATE_DIR"
```

## 接入自己的应用

链接 `oran-bootstrap` 并包含 `<oran/bootstrap.hpp>`，即可在自己的 C++26 应用中组合完整会话：

| 核心接口 | 职责 |
| --- | --- |
| `HttpProviderBackend` | 从显式配置构造模型路由、凭据解析与 HTTP/SSE 传输。 |
| `RuntimeAssembly` | 装配并持有工作区权威、权限审批、钩子总线、审计与 SQLite 存储服务。 |
| `AgentSession` | 载入检查点与记忆索引、驱动模型与工具循环并原子持久化会话。 |
| `BackgroundTasks` | 可选宿主级后台子任务与动态 Agent 团队服务（设置 `enable_teams` 开启）。 |

从 [config.example.json](config.example.json) 开始配置模型路由与权限规则；密钥通过 `api_key_env` 等环境变量引用注入。完整分层与公开头文件见 [ARCHITECTURE.md](docs/ARCHITECTURE.md)。

## 系统架构与工作循环

<p align="center">
  <img src="docs/assets/architecture-overview.svg" alt="Orangutan 系统架构" width="100%">
</p>

15 个静态库的分层依赖图由 [ARCHITECTURE.md](docs/ARCHITECTURE.md) 维护并经 CI 自动检查。

<details>
<summary><strong>展开查看：单条消息循环、记忆系统与动态 Agent 团队动图</strong></summary>

### 一次提问如何完成

<p align="center">
  <img src="docs/assets/message-flow.svg" alt="Orangutan 消息循环" width="100%">
</p>

### 会话历史与长期记忆

<p align="center">
  <img src="docs/assets/memory-system.svg" alt="Orangutan 记忆系统" width="100%">
</p>

### 动态 Agent 团队

<p align="center">
  <img src="docs/assets/orangutan-multi-agent.svg" alt="Orangutan Agent 团队" width="100%">
</p>

</details>

## 测试与开发

```sh
# C++26 核心运行时、15 个测试套件与契约检查
xmake build -j4
xmake test -j4
make ci

# 纯 Vulkan 原生桌面端构建、单元测试与无头校验
xmake build -j4 orangutan-desktop test-desktop-core test-desktop-model
xmake run test-desktop-core
xmake run test-desktop-model
build/linux/x86_64/release/orangutan-desktop --validate --showcase --screenshot /tmp/orangutan-vk.png
```

开发约定与演进方向见 [AGENTS.md](AGENTS.md)、[STATUS.md](docs/STATUS.md)、[ROADMAP.md](docs/ROADMAP.md) 与 [BUILD_SYSTEM.md](docs/BUILD_SYSTEM.md)。

## License

本仓库目前未提供再分发许可。
