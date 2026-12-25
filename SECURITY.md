# Security Policy

## Reporting A Vulnerability

Do **not** open a public issue for a suspected vulnerability.

Instead, report it through a private channel:

- Email the maintainers (replace with project email when the project goes real).
- Include:
  - Affected area and impact.
  - Reproduction steps or proof of concept.
  - Known mitigations or workarounds.

We will acknowledge within 2 business days and aim to provide an initial
assessment within 7 days.

## Scope

Orangutan is a local-first Personal Agent runtime and native desktop application. Its security boundaries are documented in:

- [Architecture](docs/ARCHITECTURE.md#authority-and-state) — capability evaluation, workspace authority, and session/state boundaries.
- [Critical Rules](docs/rules/critical-rules.md) — credential-redaction rules (`C5`) and permissioned external tool boundaries (`C10`).
- Public headers under `include/oran/permission/`, `include/oran/tool/`, and `include/oran/io/` — concrete rule, approval, pinned directory authority, and private-directory contracts.

Sensitive areas include workspace boundary escapes, unauthorized subprocess or file writes, credential leakage in logs/traces/errors, and channel webhook or credential verification.
