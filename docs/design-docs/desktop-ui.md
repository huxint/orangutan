# Pure-Vulkan Native Desktop (`apps/desktop-vk/`)

Orangutan ships a single, zero-browser **pure C++26 + Vulkan 1.0** native desktop application (`orangutan-desktop`) hosting `oran-bootstrap` directly in-process with zero web/Electron/HTML shell and zero external bitmap image dependencies.

## GPU Architecture

`orangutan-desktop` renders the entire 4-pane interface, full GFM Markdown documents, analytics charts, and all six animated 2D vector **Forest Companions** through a single instanced GLSL 450 graphics pipeline compiled to embedded SPIR-V (`shaders_spv.hpp`) with only two descriptor bindings (instance SSBO + dynamic FreeType2 R8 glyph atlas):

- **Analytical 2D UI SDFs**: crisp 1px hairlines, rounded rectangles with independent per-corner radii, diagonal hatched fill bars, dashed lines, circles, rings, arcs, ellipses, triangles, whisper-soft floating chrome shadows, optically balanced vector icons, and FreeType2/Fontconfig CJK + Latin + Mono typography (with 4096×2048 dynamic R8 glyph atlas).
- **Pure-Code Animated 2D Vector Mascots**: every companion (`Oran`, `Scout`, `Moss`, `Fern`, `Pebble`, `Pip`) is drawn 100% procedurally via analytical 2D SDFs with distinct silhouettes, calm breathing motion, periodic blinks, cursor-tracking eyes, mood expressions, and click bounce feedback.
- **Full GFM Markdown & Code Highlighting**: cached AST parser and renderer (`markdown_ast.*`, `markdown_render.*`) supporting headings, paragraphs, bold/italic/strikethrough/inline-code/clickable-links, fenced syntax-highlighted code blocks with copy buttons, nested lists & task checklists, blockquotes, horizontal rules, and GFM tables.
- **Native Editing & Draggable Workspace**: UTF-8 `TextEditor` with word/line navigation, Shift+click/drag selection, undo/redo, CJK IME composition underlines, system clipboard, native OS cursors (`DEFAULT`, `POINTER`, `TEXT`, `EW_RESIZE`), and smooth draggable pane splitters across Chat, Tasks, and Workspace Files.

| File | Responsibility |
| --- | --- |
| `shaders/ui.vert`, `shaders/ui.frag`, `shaders_spv.hpp` | Single-pass instanced 2D analytical SDF + diagonal hatch + FreeType2 R8 glyph shader embedded as SPIR-V. |
| `vk_abi.hpp`, `vk_renderer.hpp/.cpp` | Pure Vulkan 1.0 + `VK_KHR_swapchain` renderer with dynamic `libvulkan` loading, 2 frames in flight, optional `VK_LAYER_KHRONOS_validation`, and 2-pass headless offscreen PNG capture (`--screenshot`). |
| `font_atlas.hpp/.cpp` | FreeType2 + Fontconfig dynamic R8 glyph atlas with Regular/Medium/Semibold/Bold/Italic/Mono weights, CJK fallback, UTF-8 wrapping, and caret hit-testing. |
| `theme.hpp`, `primitives.hpp/.cpp` | Flat minimalist light/dark theme tokens, 2D analytical SDF `DrawList`, vector icons, and animated 2D vector mascot renderer. |
| `text_editor.hpp/.cpp`, `widgets.hpp/.cpp` | Pure UTF-8 multi-line `TextEditor`, clip-intersected Z-ordered `UiCtx`, draggable scrollbars, search inputs, segmented controls, toggles, tooltips, and toast overlays. |
| `markdown_ast.hpp/.cpp`, `markdown_render.hpp/.cpp` | GFM Markdown parser, multi-language syntax tokenizer, and cached Vulkan Markdown renderer. |
| `desktop_model.hpp`, `agent_bridge.hpp/.cpp` | Direct in-process bridge to `oran-bootstrap` (`AgentSession`, `Fts5Backend`, `ReminderStore`, durable routines, blocking `permission_ask_rendered` approvals, token usage telemetry, and bounded workspace explorer). |
| `view_chat.hpp/.cpp`, `view_inspector.hpp/.cpp` | Main conversation stream (floating header pill, GFM bubbles, reactions, quote-replies, expandable peer exchanges, approval gate, auto-growing composer) and 6-tab right inspector (`Coding`, `Handbook`, `Computer`, `Members`, `Files`, `Routines`). |
| `view_usage.hpp/.cpp`, `view_agents_tasks.hpp/.cpp`, `view_workspace.hpp/.cpp` | Seven full-page workspace views: Token Usage & Cost analytics, Agents Team Studio, split-pane Tasks & Coding Threads, Memory & Handbook, Routines & Reminders, split-pane Workspace Files Explorer, and Settings. |
| `ui_app.hpp/.cpp`, `main.cpp` | Flat-minimalist 4-pane shell (56px Icon Rail, draggable Chats sidebar, Main Chat / 8 views, draggable Right Inspector), global shortcuts (`Ctrl+1..8`, `Ctrl+K`, `Ctrl+B`, `Ctrl+I`, `Ctrl+Shift+T`), SDL3 Wayland/X11 windowing, clipboard/URL hooks, and CLI flags. |

## 4-Pane Workspace & 8 Views

The shell follows a clean, flat, hairline-divided 4-pane layout:

1. **Left Icon Rail (56px)**: brand badge, 7 primary views (`Chats`, `Agents`, `Usage`, `Tasks`, `Memory`, `Routines`, `Files`) with unread badge, plus bottom theme toggle, `Settings`, and user avatar.
2. **Chats Sidebar (draggable `190–380px`, default `244px`, double-click resets)**: pinned multi-agent rooms, collapsible `Employees` DMs with live status dots, collapsible `Channels`, inline search, and inline channel creation.
3. **Primary Canvas**: rich conversation stream in `Chats`, or full-width workspace views for `Agents`, `Usage`, `Tasks`, `Memory`, `Routines`, `Files`, and `Settings`.
4. **Right Context Inspector (collapsible, draggable `248–440px`, default `296px`, double-click resets)**: six tabs (`Coding`, `Handbook`, `Computer`, `Members`, `Files`, `Routines`) tied to the active room.

## CLI Options & Verification

```sh
# Build desktop binary and unit tests for Markdown AST + TextEditor
xmake build -j4 orangutan-desktop test-desktop-core
xmake run test-desktop-core

# Offscreen pure-Vulkan validation screenshots (supports --view, --dark|--light,
# --inspector-tab, --no-inspector, --usage-range, --usage-metric, --width, --height)
build/linux/x86_64/release/orangutan-desktop --validate --showcase --width 1440 --height 900 --screenshot /tmp/oran-chat-light.png
build/linux/x86_64/release/orangutan-desktop --validate --showcase --dark --width 1440 --height 900 --screenshot /tmp/oran-chat-dark.png
build/linux/x86_64/release/orangutan-desktop --validate --showcase --view usage --width 1440 --height 900 --screenshot /tmp/oran-usage.png
```
