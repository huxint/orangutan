# Build System

Supported toolchain: **Linux**, **GCC 16.1+** (C++26 reflection), **xmake 3.1.1+**, system `libcurl` dev headers and `pkg-config`.
The pure-Vulkan native desktop (`orangutan-desktop`) additionally requires system `SDL3`, `FreeType2`, `HarfBuzz`, `Fontconfig`, `libpng16`, and a Vulkan driver (`libvulkan`).

## Common Commands

```sh
# Configure, build default runtime libs + `orangutan` CLI executable, and run all 17 default test targets (15 runtime + 2 desktop)
xmake f -y -m release
xmake build -j4
xmake test -j4

# Iterate on one test bucket
xmake build test-tool && xmake run test-tool

# Debug + ASan/UBSan
xmake f -y -m debug --sanitizers=y
xmake build -j4 && xmake test -j4

# Opt-in pure-Vulkan native desktop, channel hosts & evaluations
xmake build -j4 orangutan-desktop # requires system SDL3, FreeType2, HarfBuzz, Fontconfig, libpng16, libvulkan
xmake build -j4 oran-telegram
xmake build -j4 oran-qq-login     # requires system libqrencode 4.1.1
xmake build -j4 eval-context eval-qq

# Repository contract checks (independent of C++ build)
make ci
```

## Build Layout

| File | Owns |
| --- | --- |
| `xmake.lua` | Project metadata, C++26 standard, warnings, build modes, and root includes. |
| `xmake/options.lua` | Build-time options (`lto`, `hardened`, `sanitizers`, `analyze`). |
| `xmake/toolchain.lua` | `oran-gcc` standalone GCC 16.1+ compiler and binutils discovery. |
| `xmake/build-policy.lua` | Shared `oran.build` rule (`-freflection`, parallel `-flto=auto`, sanitizers, hardening, `-fanalyzer`). |
| `xmake/targets.lua` | 15 static `oran-*` library targets. |
| `xmake/apps.lua` | Default `orangutan` Personal Agent CLI plus opt-in `orangutan-desktop`, `oran-telegram` and `oran-qq-login`. |
| `xmake/packages.lua` | Pinned third-party dependencies (synced with [libraries.md](rules/libraries.md)). |
| `xmake/tests.lua`, `xmake/bench.lua`, `xmake/evals.lua` | 17 Catch2 tests (15 runtime + 2 desktop), 15 nanobench targets, and opt-in evaluations. |

## Build Options & Compile Hygiene

| Option | Default | Effect |
| --- | --- | --- |
| `lto` | On | Parallel link-time optimization (`-flto=auto`) in release builds. |
| `sanitizers` | Off | ASan/UBSan in debug builds. |
| `hardened` | Off | `_FORTIFY_SOURCE=3`, stack and control-flow protection. |
| `analyze` | Off | GCC `-fanalyzer` with analyzer warnings promoted to errors. |

Public headers (`include/oran/`) keep heavy third-party definitions (`nlohmann/json`, `asio`, `sqlite3`, `libcurl`, `re2`) private to `.cpp` files and share `include/oran/_pch.hpp`, while `apps/desktop-vk/` targets share a lightweight stdlib PCH (`apps/desktop-vk/_pch.hpp`; `desktop-vk-model` uses `include/oran/_pch.hpp`). `scripts/check-includes.sh` enforces public include hygiene and forbids `<thread>` / `<iostream>` across `include/oran/` and `src/`, and `scripts/check-deps.sh` enforces dependency layering across both the 15 `oran-*` runtime libraries and `apps/desktop-vk/` modules.
