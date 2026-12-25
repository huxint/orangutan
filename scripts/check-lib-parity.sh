#!/usr/bin/env bash
# Enforce critical-rules.md#C12: every oran-* library in src/ and xmake/targets.lua
# must agree and have non-empty tests/<lib>/ and bench/<lib>/ buckets plus matching
# oran_test("<lib>") and oran_bench("<lib>") targets in xmake/{tests,bench}.lua.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
targets_lua="${repo_root}/xmake/targets.lua"
tests_lua="${repo_root}/xmake/tests.lua"
bench_lua="${repo_root}/xmake/bench.lua"

for required in "${targets_lua}" "${tests_lua}" "${bench_lua}"; do
  if [[ ! -f "${required}" ]]; then
    echo "${required#${repo_root}/} is missing" >&2
    exit 1
  fi
done

if [[ ! -d "${repo_root}/src" ]]; then
  echo "src/ is missing" >&2
  exit 1
fi

target_libs=$(
  grep -oE 'oran_lib\("[a-z][a-z0-9-]*"' "${targets_lua}" |
    sed -E 's/oran_lib\("([a-z0-9-]*)"/\1/' |
    sort -u || true
)
src_libs=$(
  find "${repo_root}/src" -maxdepth 1 -type d -name 'oran-*' -printf '%f\n' 2>/dev/null |
    sed 's/^oran-//' |
    sort -u || true
)

failed=0

while IFS= read -r base; do
  [[ -z "${base}" ]] && continue
  if ! grep -qxF -- "${base}" <<<"${target_libs}"; then
    echo "src/oran-${base}/ is not declared via oran_lib(\"${base}\") in xmake/targets.lua"
    failed=1
  fi
done <<<"${src_libs}"

while IFS= read -r base; do
  [[ -z "${base}" ]] && continue
  if [[ ! -d "${repo_root}/src/oran-${base}" ]]; then
    echo "src/oran-${base}/ missing for oran-${base} declared in xmake/targets.lua"
    failed=1
  fi
  if [[ ! -d "${repo_root}/tests/${base}" ]]; then
    echo "tests/${base}/ missing for oran-${base}"
    failed=1
  elif [[ -z "$(find "${repo_root}/tests/${base}" -type f -name '*.cpp' -print -quit)" ]]; then
    echo "tests/${base}/ has no .cpp files for oran-${base}"
    failed=1
  fi
  if [[ ! -d "${repo_root}/bench/${base}" ]]; then
    echo "bench/${base}/ missing for oran-${base}"
    failed=1
  elif [[ -z "$(find "${repo_root}/bench/${base}" -type f -name '*.cpp' -print -quit)" ]]; then
    echo "bench/${base}/ has no .cpp files for oran-${base}"
    failed=1
  fi
  if ! grep -qE "^[[:space:]]*oran_test\\(\"${base}\"" "${tests_lua}"; then
    echo "xmake/tests.lua missing oran_test(\"${base}\") target for oran-${base}"
    failed=1
  fi
  if ! grep -qE "^[[:space:]]*oran_bench\\(\"${base}\"" "${bench_lua}"; then
    echo "xmake/bench.lua missing oran_bench(\"${base}\") target for oran-${base}"
    failed=1
  fi
done <<<"${target_libs}"

if [[ "${failed}" -ne 0 ]]; then
  exit 1
fi

echo "library-parity check passed"
