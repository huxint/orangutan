#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

required_files=(
  "AGENTS.md"
  "CLAUDE.md"
  "README.md"
  "CONTRIBUTING.md"
  "SECURITY.md"
  "Makefile"
  "docs/ARCHITECTURE.md"
  "docs/BUILD_SYSTEM.md"
  "docs/STATUS.md"
  "docs/ROADMAP.md"
  "docs/rules/README.md"
  "docs/rules/critical-rules.md"
  "docs/rules/code-style.md"
  "docs/rules/docs-in-sync.md"
  "docs/rules/libraries.md"
  "docs/rules/prompt-design.md"
  "docs/rules/testing-and-bench.md"
)

missing=0
for path in "${required_files[@]}"; do
  if [[ ! -f "${repo_root}/${path}" ]]; then
    echo "missing required file: ${path}"
    missing=1
  fi
done

if ! grep -q "docs/" "${repo_root}/AGENTS.md"; then
  echo "AGENTS.md should point to docs/ as the system of record"
  missing=1
fi

if [[ "${missing}" -ne 0 ]]; then
  exit 1
fi

echo "required-docs check passed"
