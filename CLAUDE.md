# Orangutan

C++26 Personal Agent runtime and pure-Vulkan native desktop application. Prefer
pure value transformations, explicit Asio effect boundaries, RAII ownership, and
verified tests. Delete replaced code and stale documents.

## Workflow

1. Read [STATUS](docs/STATUS.md), [ROADMAP](docs/ROADMAP.md), and [ARCHITECTURE](docs/ARCHITECTURE.md).
2. Follow [critical rules](docs/rules/critical-rules.md) and [code style](docs/rules/code-style.md).
3. Verify affected behavior with `xmake build`, `xmake test`, `orangutan-desktop --validate`, and `make ci`.
4. Keep owning docs in sync ([docs-in-sync](docs/rules/docs-in-sync.md)).

## Reference Routing

| Work | Read |
| --- | --- |
| System boundaries & headers | [ARCHITECTURE](docs/ARCHITECTURE.md), `include/oran/` |
| Pure-Vulkan desktop (`apps/desktop-vk`) | [STATUS](docs/STATUS.md), `apps/desktop-vk/` |
| Prompts & cache identity | [prompt-design](docs/rules/prompt-design.md) |
| Configuration & example | [config.example.json](config.example.json), `include/oran/config/` |
| Build, dependencies & tests | [BUILD_SYSTEM](docs/BUILD_SYSTEM.md), [libraries](docs/rules/libraries.md), [testing-and-bench](docs/rules/testing-and-bench.md) |

## Commands

```sh
xmake f -y -m release
xmake build -j4
xmake test -j4
make ci
```

Default build produces all 15 runtime libraries plus the `orangutan` Personal Agent CLI binary.
Use `xmake build -j4 orangutan-desktop` for the pure-Vulkan native desktop, and `xmake build test-<lib>` / `xmake run test-<lib>` while iterating.
