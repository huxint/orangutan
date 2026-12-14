# Pure-Vulkan Native Desktop (`apps/desktop-vk/`)

Orangutan ships a single, zero-browser **pure C++26 + Vulkan 1.0** native desktop application (`orangutan-desktop`) hosting `oran-bootstrap` directly in-process with zero web/Electron/HTML shell and zero external bitmap image dependencies.

## GPU Architecture

`orangutan-desktop` renders the entire 4-pane interface, full GFM Markdown documents, analytics charts, single-pass analytical SDF icons, and all six animated 2D vector **Forest Companions** through a single instanced GLSL 450 graphics pipeline compiled to embedded SPIR-V (`shaders_spv.hpp`) with only two descriptor bindings (instance SSBO + dynamic FreeType2 R8 glyph atlas):

- **Analytical 2D UI & Icon SDFs**: crisp 1px hairlines, rounded rectangles with independent per-corner radii, diagonal hatched fill bars, dashed lines, circles, rings, arcs, ellipses, triangles, whisper-soft floating chrome shadows, single-pass analytical SDF icons evaluated on a uniform 24×24 optical grid (zero seam lines or alpha knots), and FreeType2/Fontconfig CJK + Latin + Mono typography (4096×2048 dynamic R8 glyph atlas).
- **Pure-Code Animated 2D Vector Mascots**: every companion (`Oran`, `Scout`, `Moss`, `Fern`, `Pebble`, `Pip`) is drawn 100% procedurally via analytical 2D SDFs with distinct silhouettes, calm breathing motion, periodic blinks, cursor-tracking eyes, mood expressions, and click bounce feedback.
- **Full GFM Markdown & Code Highlighting**: cached AST parser and renderer (`markdown_ast.*`, `markdown_render.*`) supporting headings, paragraphs, bold/italic/strikethrough/inline-code/clickable-links, fenced syntax-highlighted code blocks with copy buttons, nested lists & task checklists, blockquotes, horizontal rules, and GFM tables.
- **Native Editing & Draggable Workspace**: UTF-8 `TextEditor` with word/line navigation, Shift+click/drag selection, undo/redo, CJK IME composition underlines, system clipboard, native OS cursors (`DEFAULT`, `POINTER`, `TEXT`, `EW_RESIZE`), and smooth draggable pane splitters across Chat, Tasks, Workspace Files, and Memory.

| File | Responsibility |
| --- | --- |
| `shaders/ui.vert`, `shaders/ui.frag`, `shaders_spv.hpp` | Single-pass instanced 2D analytical UI + icon SDF + diagonal hatch + FreeType2 R8 glyph shader embedded as SPIR-V. |
| `vk_abi.hpp`, `vk_renderer.hpp/.cpp` | Pure Vulkan 1.0 + `VK_KHR_swapchain` renderer with dynamic `libvulkan` loading, 2 frames in flight, optional `VK_LAYER_KHRONOS_validation`, and 2-pass headless offscreen PNG capture (`--screenshot`). |
| `font_atlas.hpp/.cpp` | FreeType2 + Fontconfig dynamic R8 glyph atlas with Regular/Medium/Semibold/Bold/Italic/Mono weights, CJK fallback, UTF-8 wrapping, and caret hit-testing. |
| `theme.hpp`, `primitives.hpp/.cpp` | Flat minimalist light/dark theme tokens, 2D analytical SDF `DrawList`, single-pass SDF vector icon dispatch, and animated 2D vector mascot renderer. |
| `text_editor.hpp/.cpp`, `widgets.hpp/.cpp` | Pure UTF-8 multi-line `TextEditor`, clip-intersected Z-ordered `UiCtx`, draggable scrollbars, search inputs, segmented controls, toggles, tooltips, and toast overlays. |
| `markdown_ast.hpp/.cpp`, `markdown_render.hpp/.cpp` | GFM Markdown parser, multi-language syntax tokenizer, and cached Vulkan Markdown renderer. |
| `desktop_model.hpp`, `agent_bridge.hpp/.cpp` | Direct in-process bridge to `oran-bootstrap` (`AgentSession`, `Fts5Backend`, `ReminderStore`, durable routines, blocking `permission_ask_rendered` approvals, token usage telemetry, and bounded workspace explorer). |
| `view_chat.hpp/.cpp`, `view_inspector.hpp/.cpp` | Docked 48px header conversation stream (GFM bubbles, reactions, quote-replies, expandable peer exchanges, compact approval bar, composer) and 3-tab contextual right inspector (`Threads`, `Context`, `Team`). |
| `view_usage.hpp/.cpp`, `view_agents_tasks.hpp/.cpp`, `view_workspace.hpp/.cpp` | Orthogonal workspace views: `Tasks` (`Threads | Routines`), `Agents` companion studio, `Usage` token/cost analytics, `Files` (`Workspace | Memory`), and strictly partitioned 5-category `Settings`. |
| `ui_app.hpp/.cpp`, `main.cpp` | Flat-minimalist 4-pane shell (52px 5-view Icon Rail, unified 48px top header beam, draggable Chats sidebar & Right Inspector), global shortcuts (`Ctrl+1..5`, `Ctrl+,`, `Ctrl+B`, `Ctrl+I`, `Ctrl+K`, `Ctrl+Shift+T`, `Esc`), SDL3 Wayland/X11 windowing, clipboard/URL hooks, and CLI flags. |

## Information Architecture (5-View Rail + Unified 48px Beam)

The shell follows a flat, hairline-divided layout anchored by a **52px Left Icon Rail** and a continuous **48px Top Header Beam** across every view:

1. **Left Icon Rail (52px)**: 32×32 brand mark (`O`), **5 orthogonal top destinations** with a 3px left active accent pill, plus bottom `Theme` toggle (`Ctrl+Shift+T`), `Settings` (`Ctrl+,` / `Ctrl+6`), and user avatar (`H`):
   - **Chats (`Ctrl+1`)**: Multi-agent rooms, employee DMs, and channels (`190–380px` draggable sidebar, docked 48px conversation bar, and collapsible `248–440px` draggable **3-tab Contextual Inspector**: `Threads`, `Context`, `Team`).
   - **Tasks (`Ctrl+2`)**: Unified work queue with segmented **`Threads | Routines`** switch in the 48px header — split-pane coding threads on `Threads` and full-height 56/44 `Triggers | Reminders` split on `Routines` (`--view routines` routes directly here).
   - **Agents (`Ctrl+3`)**: Companion studio for per-agent model, reasoning effort, instructions, and recent threads.
   - **Usage (`Ctrl+4`)**: Unified 48px header (`24h | 7d | 30d`, `Tokens | Cost`) with diagonal-hatched stacked bar chart and shared-scale per-agent sparklines.
   - **Files (`Ctrl+5`)**: Local knowledge hub with segmented **`Workspace | Memory`** switch in the 48px header — draggable workspace file tree + Markdown/code preview on `Workspace`, and draggable SQLite FTS5 note explorer + reader on `Memory` (`--view memory` routes directly here).
2. **Settings (`Ctrl+,` / `Ctrl+6`)**: Strictly partitioned 5-category master-detail (`212px` category list + `max 680px` content column):
   - `General` (appearance & UI toggles only: theme tiles, mascot animations, right inspector, notification sounds)
   - `Models` (default model, reasoning effort, context window, auto-compact, provider)
   - `Permissions` (default policy `Ask | Allow | Deny` and external tool guards `FileWrite`, `FileEdit`, `ShellExec`)
   - `Workspace` (directory, database, runtime, Vulkan renderer, reload)
   - `Shortcuts` (clean 2-column keycap reference)

## CLI Options & Verification

```sh
# Build desktop binary and unit tests for Markdown AST + TextEditor
xmake build -j4 orangutan-desktop test-desktop-core
xmake run test-desktop-core

# Offscreen pure-Vulkan validation screenshots (supports --view chat|tasks|routines|agents|usage|files|memory|settings,
# --dark|--light, --inspector-tab threads|context|team, --no-inspector, --usage-range, --usage-metric, --width, --height)
build/linux/x86_64/release/orangutan-desktop --validate --showcase --width 1440 --height 900 --screenshot /tmp/oran-chat-light.png
build/linux/x86_64/release/orangutan-desktop --validate --showcase --dark --width 1440 --height 900 --screenshot /tmp/oran-chat-dark.png
build/linux/x86_64/release/orangutan-desktop --validate --showcase --view settings --width 1440 --height 900 --screenshot /tmp/oran-settings.png
```
