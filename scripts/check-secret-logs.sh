#!/usr/bin/env bash
# Check diagnostic sinks for known secret-field identifiers using source heuristics.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# Word-bounded secret identifiers; credential references such as `api_key_env`
# and presence flags such as `api_key_set` stay allowed per critical-rules.md#C5.
secret_tok='(^|[^[:alnum:]_])(api_key|client_secret|password|ORAN_SECRET_PASSWORD)([^[:alnum:]_]|$)'

patterns=(
  "std::(print|println|format|format_to)([^[:alnum:]_]|$).*${secret_tok}"
  "(Error::|\\.with\\().*${secret_tok}"
)

scan_dirs=()
for dir in src include apps; do
  if [[ -d "${repo_root}/${dir}" ]]; then
    scan_dirs+=("${repo_root}/${dir}")
  fi
done

failed=0
for pat in "${patterns[@]}"; do
  matches=$(
    grep -rnE --include='*.hpp' --include='*.h' --include='*.cpp' \
      "${pat}" "${scan_dirs[@]}" 2>/dev/null |
      grep -vE '^[^:]+:[0-9]+:[[:space:]]*//' || true
  )
  if [[ -n "${matches}" ]]; then
    printf '%s\n' "${matches}"
    echo "potential secret in diagnostic sink (pattern: ${pat})"
    failed=1
  fi
done

if [[ "${failed}" -ne 0 ]]; then
  exit 1
fi

echo "secret-log check passed"
