# Current Contracts Stay In Sync

Update the owning document when a change affects public behavior, interfaces,
configuration, build commands, dependencies or architectural invariants. Internal
refactors and tests do not require unrelated documentation churn.

| Change | Owner |
| --- | --- |
| Library, executable or dependency direction | `docs/ARCHITECTURE.md` and `docs/STATUS.md`. |
| Public behavior or effect boundary | Owning public header (`include/oran/`) and `docs/ARCHITECTURE.md` / `docs/STATUS.md`. |
| Configuration or usage | `config.example.json` and `README.md`. |
| Build, toolchain or CI | `docs/BUILD_SYSTEM.md`, `.github/workflows/ci.yml` and relevant rule. |
| Open follow-ups spanning commits | `docs/ROADMAP.md`. |

One current document owns each fact. Keep indexes short. Delete replaced code,
completed plans and historical design narratives. Git owns history.

`make ci` checks required documents, the rules index, referenced scripts/headers,
build inventory, package versions, test/bench parity and `Capability::` references.
It also checks dependency direction and public include hygiene. Review checks
current behavior and link validity; structural checks cannot infer every semantic
contract.
