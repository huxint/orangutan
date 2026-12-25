#!/usr/bin/env bash
# scripts/check-docs-sync.sh
#
# Enforces docs-in-sync.md ("The Prime Directive"): code, build, config, and
# scripts must not drift away from the documentation that describes them.
#
# Active checks: rules index (1), script/Make/library/target references (2-5),
# public umbrella header inventory plus resolvable header references (6), and
# backticked Capability:: references (7). C12 test/bench library parity is
# enforced by scripts/check-lib-parity.sh.
#
# Exits non-zero on any detected drift.

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bt=$'\x60'
failed=0

fail() {
  echo "[docs-sync][FAIL] $*"
  failed=1
}

# Files we scan for references: current-contract documentation surfaces.
declare -a doc_surfaces=(
  "${repo_root}/AGENTS.md"
  "${repo_root}/README.md"
  "${repo_root}/CONTRIBUTING.md"
  "${repo_root}/SECURITY.md"
)
while IFS= read -r f; do
  doc_surfaces+=("$f")
done < <(find "${repo_root}/docs" -type f -name '*.md')

# -----------------------------------------------------------------------------
# Check 1: rules/README.md table mentions every rule file under docs/rules/
# -----------------------------------------------------------------------------
rules_index="${repo_root}/docs/rules/README.md"
if [[ -f "${rules_index}" ]]; then
  while IFS= read -r rule_path; do
    rule_file="$(basename "${rule_path}")"
    [[ "${rule_file}" == "README.md" ]] && continue
    if ! grep -qF "${bt}${rule_file}${bt}" "${rules_index}"; then
      fail "docs/rules/README.md does not reference ${rule_file}; add it to the table."
    fi
  done < <(find "${repo_root}/docs/rules" -maxdepth 1 -type f -name '*.md' | sort)
fi

# -----------------------------------------------------------------------------
# Check 2: scripts/ entries (.sh and .mjs) referenced in docs must exist.
# -----------------------------------------------------------------------------
referenced_scripts=$(
  grep -hoE '(^|[^[:alnum:]_-])scripts/[a-z][a-z0-9_-]+\.(sh|mjs)([^[:alnum:]_.-]|$)' \
    "${doc_surfaces[@]}" 2>/dev/null |
    grep -oE 'scripts/[a-z][a-z0-9_-]+\.(sh|mjs)' |
    sort -u || true
)
while IFS= read -r script_ref; do
  [[ -z "${script_ref}" ]] && continue
  if [[ ! -f "${repo_root}/${script_ref}" ]]; then
    fail "docs reference missing script: ${script_ref}"
  fi
done <<<"${referenced_scripts}"

# -----------------------------------------------------------------------------
# Check 3: Makefile targets referenced as backticked tokens must exist.
# Patterns matched (strict):
#   `make foo`
#   `make foo SLUG=...`
# Free-form prose like "make sure" or "make it" is ignored.
# -----------------------------------------------------------------------------
makefile="${repo_root}/Makefile"
if [[ -f "${makefile}" ]]; then
  referenced_targets=$(
    grep -hoE "${bt}make [a-z][a-z0-9-]+( [A-Z]+=[^${bt}]*)?${bt}" "${doc_surfaces[@]}" 2>/dev/null |
      tr -d "${bt}" |
      awk '{print $2}' |
      sort -u || true
  )
  while IFS= read -r mk_target; do
    [[ -z "${mk_target}" ]] && continue
    if ! grep -qE "^${mk_target}:" "${makefile}"; then
      fail "docs reference ${bt}make ${mk_target}${bt} but Makefile has no such target."
    fi
  done <<<"${referenced_targets}"
fi

# -----------------------------------------------------------------------------
# Check 4 (activates when xmake/packages.lua exists):
# every package and version constraint in xmake/packages.lua appears in
# docs/rules/libraries.md.
# -----------------------------------------------------------------------------
packages_lua="${repo_root}/xmake/packages.lua"
libraries_md="${repo_root}/docs/rules/libraries.md"
if [[ -f "${packages_lua}" && -f "${libraries_md}" ]]; then
  while IFS= read -r pkg_line; do
    spec=$(printf '%s\n' "${pkg_line}" |
      sed -nE 's/^[[:space:]]*add_requires\("([^"]+)".*/\1/p')
    if [[ -z "${spec}" ]]; then
      fail "could not parse package spec from xmake/packages.lua: ${pkg_line}"
      continue
    fi
    read -r name version _ <<<"${spec}"
    row=$(grep -F "${bt}${name}${bt}" "${libraries_md}" || true)
    if [[ -z "${row}" ]]; then
      fail "xmake/packages.lua adds '${name}' but docs/rules/libraries.md does not list it."
    elif [[ -n "${version}" ]] && ! grep -qF -- "${version}" <<<"${row}"; then
      fail "xmake/packages.lua pins ${name} ${version}; docs/rules/libraries.md disagrees."
    fi
  done < <(grep -E '^[[:space:]]*add_requires\(' "${packages_lua}")
fi

# -----------------------------------------------------------------------------
# Check 5 (activates when xmake/targets.lua exists):
# every oran-* library declared appears in docs/ARCHITECTURE.md.
# -----------------------------------------------------------------------------
targets_lua="${repo_root}/xmake/targets.lua"
architecture_md="${repo_root}/docs/ARCHITECTURE.md"
if [[ -f "${targets_lua}" && -f "${architecture_md}" ]]; then
  while IFS= read -r lib; do
    if ! grep -qE "${bt}?${lib}${bt}?" "${architecture_md}"; then
      fail "xmake/targets.lua defines '${lib}' but docs/ARCHITECTURE.md inventory does not list it."
    fi
  done < <(grep -oE 'oran_lib\("[a-z][a-z0-9-]*"' "${targets_lua}" |
    sed -E 's/oran_lib\("([a-z0-9-]*)"/oran-\1/' | sort -u)
fi

# -----------------------------------------------------------------------------
# Check 6: public umbrella headers are documented; documented headers exist.
# Header-level sync. (C12 test/bench parity lives in scripts/check-lib-parity.sh.)
# -----------------------------------------------------------------------------
if [[ -d "${repo_root}/include/oran" ]]; then
  umbrella_headers=$(find "${repo_root}/include/oran" -maxdepth 1 -name '*.hpp' -printf '%f\n' 2>/dev/null | sort || true)
  while IFS= read -r header; do
    [[ -z "${header}" || "${header}" == "_pch.hpp" ]] && continue
    if ! grep -qE "${bt}include/oran/${header}${bt}|<oran/${header}>" "${doc_surfaces[@]}" 2>/dev/null; then
      fail "public umbrella header include/oran/${header} is not documented; add it to docs/ARCHITECTURE.md."
    fi
  done <<<"${umbrella_headers}"

  # Reverse: every backticked or angle-bracketed header token in docs must resolve to a real file.
  referenced_headers=$(
    grep -hoE "${bt}include/oran/[a-z][a-z0-9_/-]+\\.hpp${bt}|<oran/[a-z][a-z0-9_/-]+\\.hpp>" \
      "${doc_surfaces[@]}" 2>/dev/null |
      tr -d "${bt}<>" | sort -u || true
  )
  while IFS= read -r header_ref; do
    [[ -z "${header_ref}" ]] && continue
    header_path="${header_ref#include/}"
    if [[ ! -f "${repo_root}/include/${header_path}" ]]; then
      fail "docs reference header ${header_ref} but it does not exist."
    fi
  done <<<"${referenced_headers}"
fi

# -----------------------------------------------------------------------------
# Check 7: every backticked Capability:: reference in docs resolves to a real
# enumerator in include/oran/core/capability.hpp.
# -----------------------------------------------------------------------------
capability_header="${repo_root}/include/oran/core/capability.hpp"
if [[ -f "${capability_header}" ]]; then
  actual_caps=$(
    sed -n '/enum class Capability/,/^};/p' "${capability_header}" |
      sed -E '1d; $d; s|//.*||' |
      grep -oE '^[[:space:]]*[a-z_][a-z_0-9]*' |
      tr -d ' \t' |
      sort -u || true
  )
  referenced_caps=$(
    grep -hoE "${bt}Capability::[a-z_0-9]+${bt}" "${doc_surfaces[@]}" 2>/dev/null |
      tr -d "${bt}" | sed 's/Capability:://' | sort -u || true
  )
  while IFS= read -r cap; do
    [[ -z "${cap}" ]] && continue
    if ! grep -qxF -- "${cap}" <<<"${actual_caps}"; then
      fail "docs reference Capability::${cap} which does not exist in include/oran/core/capability.hpp."
    fi
  done <<<"${referenced_caps}"
fi

# -----------------------------------------------------------------------------
if [[ "${failed}" -ne 0 ]]; then
  echo ""
  echo "docs-sync check failed — see lines above. Fix the drift before committing."
  echo "See docs/rules/docs-in-sync.md for the full change-type → docs-to-update map."
  exit 1
fi

echo "docs-sync check passed"
