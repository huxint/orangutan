#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

"${repo_root}/scripts/check-docs.sh"
"${repo_root}/scripts/check-repo-hygiene.sh"
"${repo_root}/scripts/check-docs-sync.sh"
"${repo_root}/scripts/check-deps.sh"
"${repo_root}/scripts/check-includes.sh"
"${repo_root}/scripts/check-lib-parity.sh"
"${repo_root}/scripts/check-secret-logs.sh"
"${repo_root}/scripts/check-prompt-preamble.sh"
"${repo_root}/scripts/check-action-pinning.sh"

# Validate shell scripts parse cleanly.
while IFS= read -r file; do
  bash -n "$file"
done < <(find "${repo_root}/scripts" -type f -name '*.sh' | sort)

# Run shellcheck when installed; warnings fail the check.
if command -v shellcheck >/dev/null 2>&1; then
  shellcheck "${repo_root}/scripts/"*.sh
fi

echo "base CI checks passed"
