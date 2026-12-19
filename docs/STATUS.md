# Current Status

Orangutan is a **C++26 Personal Agent runtime and pure-Vulkan native desktop application**, built as 15 layered static libraries plus the default `orangutan` CLI executable, the opt-in pure-Vulkan native desktop (`orangutan-desktop`), and opt-in channel hosts (`oran-telegram`, `oran-qq-login`).

## Implemented Core

- **Runtime composition (`oran-bootstrap`)**: `RuntimeAssembly`, `HttpProviderBackend`, `AgentSession`, `BackgroundTasks` and dynamic Agent Teams over explicit Asio executors and SQLite pools.
- **Lean workspace & shell tools (`oran-tool`, `oran-io`)**: Minimal built-in surface (`FileRead`, `FileWrite`, `FileEdit`, plus bounded cancel-aware `ShellExec` over `io::run_subprocess`) behind pinned directory authority, path locks, permission evaluation, hooks and durable audit. Listing, searching and local CLI utilities compose directly through `ShellExec`.
- **Session & bilingual long-term memory (`oran-memory`, `oran-storage`)**: Atomic SQLite transcript + working-context checkpoint commits, budgeted context compaction, scoped FTS5 notes with CJK substring search support, revision-preserving updates and snapshot backup/import.
- **Dynamic subagents & teams (`oran-agent`, `oran-bootstrap`)**: One-generation bounded child runs, background jobs, dynamic specialist roles, reviewed dependency graphs and bounded peer messaging.
- **Pure-Vulkan Native Desktop (`apps/desktop-vk` → `desktop-vk-{core,ui,model,view}` → `orangutan-desktop`)**: Layered C++26 + Vulkan 1.0 2D analytical SDF UI (`FIFO` + `FrameDemand` event-driven redraw) with strict compile-time module separation (`gfx/`, `text/`, `ui/`, `doc/`, `model/`, `view/`, `app/`), HarfBuzz + FreeType2 + `#embed`-bundled Inter 4.1 / JetBrains Mono / STIX Two Math typography with scoped tabular numerals, OpenType `MATH` typesetting, and CJK fallback, incremental streaming GFM Markdown with native LaTeX math and native Vulkan Mermaid diagrams (`parse_appended`, TeX box-model fractions/radicals/limits/matrices/extensible delimiters, Sugiyama flowcharts, sequence diagrams, state diagrams, `Source`/`Diagram` toggle, alerts, footnotes, upgraded numeric tables, read-only text selection), and 100% procedural animated 2D vector **Forest Companions** (`Oran`, `Scout`, `Moss`, `Fern`, `Pebble`, `Pip`) directly hosting `oran-bootstrap` in-process (`AgentSession`, live `BackgroundTasks` teams, `inspect_session` telemetry, `memory_read_after` recall tracking, `FileEdit`/`FileWrite` diff excerpts) with zero browser/web shell and zero external bitmap assets, featuring a calm neutral monochrome rounded-sheet workspace (unified resizable left sidebar with warm-orange Oran brand header, pinned Lead Companion card, 4 labeled destinations `Tasks | Agents | Usage | Library` with attention badge, attention-first conversations with right-aligned companion clusters, and Settings/theme/workspace footer; aligned `46px` sheet headers with integrated top-right CSD window controls; elevated 2-row card composer with multi-agent recipient strip and Grove-style empty state; rounded `theme.surface` content & inspector sheets over quiet `theme.bg` chrome; invisible-at-rest splitters), durable `DesktopStore` SQLite persistence in `personal.db` (conversations with unique `TurnId` sessions, timelines, routines, per-agent overrides wired to `AgentSession`, coding threads, and usage events), full chat/sidebar lifecycle (`Ctrl+N` new chat, channel member picker, pin/rename/delete, workspace file attachments, live tool traces, save-to-memory, regenerate, in-place Memory editing, executable Threads/Routines, due-reminder polling), collapsed-by-default conversation-scoped 3-tab right inspector (`Activity | Context | Members`), 9-page modal Settings overlay sheet (`Ctrl+,` / `--settings`), persisted UI preferences & zoom, System/Light/Dark themes, interactive approval gates, and headless Vulkan offscreen PNG capture (`--screenshot`, `--stream-cut`).
- **Personal Agent CLI (`apps/personal` → `orangutan`)**: `orangutan chat` and `orangutan ask` with durable SQLite reminders and interactive terminal confirmations, supporting configured providers (`--config`) or zero-credential `--demo` exploration.
- **Messaging channels (`oran-channel`, `apps/telegram`, `apps/qq`)**: Deployable `oran-telegram` private host; `oran-qq-login` official QR binding + webhook verification/token refresh; Feishu adapter.

## Verification Gate

```sh
xmake f -y -m release
xmake build -j4
xmake test -j4
xmake build -j4 orangutan-desktop   # desktop Linux with Vulkan + SDL3 + FreeType2 + HarfBuzz
build/linux/x86_64/release/orangutan-desktop --validate --showcase --screenshot /tmp/oran-vk.png
make ci
```
