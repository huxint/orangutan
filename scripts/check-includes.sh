#!/usr/bin/env bash
# Reject heavy dependencies and unsupported headers in public headers (C6/C2/C17)
# and forbid <thread> (C2) and <iostream> (C17) in runtime library sources.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if [[ ! -d "${repo_root}/include/oran" ]]; then
  echo "include/oran/ is missing" >&2
  exit 1
fi

if [[ ! -d "${repo_root}/src" ]]; then
  echo "src/ is missing" >&2
  exit 1
fi

public_pat='^[[:space:]]*#include[[:space:]]+(<nlohmann/json\.hpp>|<asio\.hpp>|<sqlite3\.h>|<curl/curl\.h>|<re2/re2\.h>|<thread>|<future>|<iostream>)'
src_pat='^[[:space:]]*#include[[:space:]]+(<thread>|<iostream>)'

failed=0

public_matches=$(
  grep -rnE --include='*.hpp' --include='*.h' "${public_pat}" "${repo_root}/include/oran" || true
)
if [[ -n "${public_matches}" ]]; then
  printf '%s\n' "${public_matches}" | sed 's|^|forbidden include in public header: |'
  failed=1
fi

src_matches=$(
  grep -rnE --include='*.hpp' --include='*.h' --include='*.cpp' "${src_pat}" "${repo_root}/src" || true
)
if [[ -n "${src_matches}" ]]; then
  printf '%s\n' "${src_matches}" | sed 's|^|forbidden include in runtime source: |'
  failed=1
fi

if [[ "${failed}" -ne 0 ]]; then
  exit 1
fi

echo "include-hygiene check passed"
