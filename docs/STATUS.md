# Current Status

Orangutan is a **C++26 Personal Agent runtime and pure-Vulkan native desktop application**, built as 15 layered static libraries plus the default `orangutan` CLI executable, the opt-in pure-Vulkan native desktop (`orangutan-desktop`), and opt-in channel hosts (`oran-telegram`, `oran-qq-login`).

## Implemented Core

- **Runtime composition (`oran-bootstrap`)**: `RuntimeAssembly`, `HttpProviderBackend`, `AgentSession`, `BackgroundTasks` and dynamic Agent Teams over explicit Asio executors and SQLite pools.
- **Lean workspace & shell tools (`oran-tool`, `oran-io`)**: Minimal built-in surface (`FileRead`, `FileWrite`, `FileEdit`, plus bounded cancel-aware `ShellExec` over `io::run_subprocess`) behind pinned directory authority, path locks, permission evaluation, hooks and durable audit. Listing, searching and local CLI utilities compose directly through `ShellExec`.
- **Session & bilingual long-term memory (`oran-memory`, `oran-storage`)**: Atomic SQLite transcript + working-context checkpoint commits, budgeted context compaction, scoped FTS5 notes with CJK substring search support, revision-preserving updates and snapshot backup/import.
- **Dynamic subagents & teams (`oran-agent`, `oran-bootstrap`)**: One-generation bounded child runs, background jobs, dynamic specialist roles, reviewed dependency graphs and bounded peer messaging.
- **Pure-Vulkan Native Desktop (`apps/desktop-vk` → `desktop-vk-{core,ui,model,view}` → `orangutan-desktop`)**: In-process C++26 desktop hosting `oran-bootstrap` with zero browser/web shell, zero external bitmap assets, and `scripts/check-deps.sh`-enforced module boundaries (`gfx/`, `text/`, `ui/`, `doc/`, `model/`, `view/`, `app/`):
  - **Vulkan rendering, typography & document engine**: Vulkan 1.0 2D analytical SDF renderer (`FIFO` + `FrameDemand` event-driven redraw, ranked multi-GPU fallback, double-buffered glyph atlas staging upload, clip-culled `DrawList::emit`), HarfBuzz + FreeType2 + `#embed`-bundled Inter 4.1 / JetBrains Mono / STIX Two Math typography (scoped tabular numerals, OpenType `MATH`, CJK fallback), incremental streaming GFM Markdown (`parse_appended`) with native Intelligent UI blocks (`ui:{metrics,chart,tabs,steps,cards,actions}`, sortable/filterable smart-cell tables, interactive task lists, `<details>` disclosures, workspace file links via `OpenWorkspaceFileIntent`, Chat-only `allow_send_actions` guard), native LaTeX math (TeX box-model fractions, radicals, limits, matrices, extensible delimiters), and native Vulkan Mermaid diagrams (Sugiyama flowcharts, sequence and state diagrams, `Source`/`View` toggle, alerts, footnotes, read-only text selection).
  - **Procedural mascots, workspace & inspector UI**: Combinatorial animated 2D vector mascots (**8 silhouettes × 9 palettes × 8 accessories × 6 motion personalities**) for the customizable Lead Personal Agent and leader-created Dynamic Team Specialists over live `AgentSession`, `BackgroundTasks` teams, `inspect_session` telemetry, `memory_read_after` recall tracking, and `FileEdit`/`FileWrite` diff excerpts. Calm neutral monochrome rounded-sheet workspace with resizable sidebar (brand header, Lead card, `Tasks | Agents | Usage | Library`, attention-first conversations with context menus and Undo deletes, Settings/theme/workspace footer), `46px` CSD sheet headers, 2-row composer (slash/mention autocomplete, searchable file attachments, queued follow-ups, expandable redacted approval previews, per-conversation drafts/scroll restore), compact Agent Team strips opening the docked 3-tab right inspector (`Activity | Context | Members`), Agents Studio, fuzzy MRU Command Palette (`Ctrl+K`), 9-page Settings sheet (`Ctrl+,` / `--settings`), System/Light/Dark themes, and SDL3 IME positioning, middle-click paste, file drop, window geometry persistence, and attention flashing.
  - **SQLite persistence & headless validation**: Durable `DesktopStore` persistence in `personal.db` (incremental `upsert_message` writes, conversations with unique `TurnId` sessions, timelines, routines, Lead overrides, coding threads, and usage events) plus headless Vulkan offscreen PNG capture (`--validate`, `--screenshot`, `--conversation`, `--stream-cut`).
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
