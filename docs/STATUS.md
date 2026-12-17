# Current Status

Orangutan is a **C++26 Personal Agent runtime and pure-Vulkan native desktop application**, built as 15 layered static libraries plus the default `orangutan` CLI executable, the opt-in pure-Vulkan native desktop (`orangutan-desktop`), and opt-in channel hosts (`oran-telegram`, `oran-qq-login`).

## Implemented Core

- **Runtime composition (`oran-bootstrap`)**: `RuntimeAssembly`, `HttpProviderBackend`, `AgentSession`, `BackgroundTasks` and dynamic Agent Teams over explicit Asio executors and SQLite pools.
- **Lean workspace & shell tools (`oran-tool`, `oran-io`)**: Minimal built-in surface (`FileRead`, `FileWrite`, `FileEdit`, plus bounded cancel-aware `ShellExec` over `io::run_subprocess`) behind pinned directory authority, path locks, permission evaluation, hooks and durable audit. Listing, searching and local CLI utilities compose directly through `ShellExec`.
- **Session & bilingual long-term memory (`oran-memory`, `oran-storage`)**: Atomic SQLite transcript + working-context checkpoint commits, budgeted context compaction, scoped FTS5 notes with CJK substring search support, revision-preserving updates and snapshot backup/import.
- **Dynamic subagents & teams (`oran-agent`, `oran-bootstrap`)**: One-generation bounded child runs, background jobs, dynamic specialist roles, reviewed dependency graphs and bounded peer messaging.
- **Pure-Vulkan Native Desktop (`apps/desktop-vk` → `desktop-vk-{core,ui,model,view}` → `orangutan-desktop`)**: Layered C++26 + Vulkan 1.0 2D analytical SDF UI (`FIFO` + `FrameDemand` event-driven redraw) with strict compile-time module separation (`gfx/`, `text/`, `ui/`, `doc/`, `model/`, `view/`, `app/`), HarfBuzz + FreeType2 + `#embed`-bundled Inter 4.1 / JetBrains Mono / STIX Two Math typography with scoped tabular numerals, OpenType `MATH` typesetting, and CJK fallback, incremental streaming GFM Markdown with native LaTeX math and native Vulkan Mermaid diagrams (`parse_appended`, TeX box-model fractions/radicals/limits/matrices/extensible delimiters, Sugiyama flowcharts, sequence diagrams, state diagrams, `Source`/`Diagram` toggle, alerts, footnotes, upgraded numeric tables, read-only text selection), and 100% procedural animated 2D vector **Forest Companions** (`Oran`, `Scout`, `Moss`, `Fern`, `Pebble`, `Pip`) directly hosting `oran-bootstrap` in-process with zero browser/web shell and zero external bitmap assets, featuring a frameless neutral sidebar-plus-workspace shell (persistent labeled sidebar, shared 52px header band doubling as CSD drag region with floating top-right window controls, warm Paper & Ink / Graphite surfaces separated by 1px hairline splitters), 3-tab right inspector, 9-page modal Settings overlay sheet (`Ctrl+,` / `--settings`), persisted UI preferences & zoom, System/Light/Dark themes, interactive approval gates, and headless Vulkan offscreen PNG capture (`--screenshot`, `--stream-cut`, `--chat-scroll`).
- **Personal Agent CLI (`apps/personal` → `orangutan`)**: `orangutan chat` and `orangutan ask` with durable SQLite reminders and interactive terminal confirmations, supporting configured providers (`--config`) or zero-credential `--demo` exploration.
- **Messaging channels (`oran-channel`, `apps/telegram`, `apps/qq`)**: Deployable `oran-telegram` private host; `oran-qq-login` official QR binding + webhook verification/token refresh; Feishu adapter.

## Verification Gate

```sh
xmake f -y -m release
xmake build -j4
xmake test -j4
xmake build -j4 orangutan-desktop   # desktop Linux with Vulkan + SDL3 + FreeType2
build/linux/x86_64/release/orangutan-desktop --validate --showcase --screenshot /tmp/oran-vk.png
make ci
```
