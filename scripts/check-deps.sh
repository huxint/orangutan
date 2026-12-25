#!/usr/bin/env bash
# scripts/check-deps.sh
#
# Walks xmake/targets.lua, extracts each oran-X library's add_deps() list,
# validates the result against the layering documented in docs/ARCHITECTURE.md
# ("Boundaries"), and cross-checks actual #include <oran/<dep>...> directives
# in include/oran/<lib>/, include/oran/<lib>.hpp, and src/oran-<lib>/ against
# the declared dependencies. A library may depend only on libraries strictly
# below its own layer; sibling deps within the same layer are rejected unless
# an explicit exception is wired in below.
#
# Also enforces the apps/desktop-vk/ module include DAG documented in
# docs/ARCHITECTURE.md (keeping gfx, text, ui, doc, model, and view decoupled
# and confining <SDL3/*> to app/).
#
# Exit codes:
#   0 — every oran-X target's deps are downward, known, and match includes.
#   1 — at least one upward, sideways, unknown, undeclared, or unused dep was
#       found; details printed to stderr before exit.
#
# When a new oran-X library lands, register it in `LAYER` below in the
# same commit that adds the xmake target — otherwise the script will
# reject the new target as unknown.

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
targets="${repo_root}/xmake/targets.lua"

if [[ ! -f "${targets}" ]]; then
  echo "check-deps: ${targets} not found" >&2
  exit 1
fi

# Layering, lowest (foundation) → highest (composition root). Matches the
# dependency direction in docs/ARCHITECTURE.md.
# `bootstrap` composes the platform and agent libraries for their host.
declare -A LAYER=(
  [core]=0
  # platform
  [async]=1
  [http]=1
  [io]=1
  [storage]=1
  [config]=1
  # composition utilities
  [prompt]=2
  [tool]=2
  [memory]=2
  [permission]=2
  [hook]=2
  [provider]=2
  # agent runtime
  [agent]=3
  [channel]=3
  # composition root
  [bootstrap]=4
)

# Human-readable layer names for the failure messages.
declare -A LAYER_NAME=(
  [0]="foundation"
  [1]="platform"
  [2]="composition"
  [3]="agent-runtime"
  [4]="composition-root"
)

# Explicit sibling-dep allowlist. Same-layer deps are forbidden by
# the architecture unless the relationship is
# documented in docs/ARCHITECTURE.md's library inventory and added here.
# Keys are `<dependent>__<dep>` pairs (double underscore — single dash
# trips shfmt's arithmetic reformatter inside `[]`).
#
# Current exceptions (all from xmake/targets.lua + ARCHITECTURE.md):
#   http   -> async    : HTTP callers supply executor-owned blocking transport work.
#   io     -> async    : every io call hops onto the executor.
#   storage-> async    : Pool/Repository acquire writer/reader slots via the executor.
#   tool   -> permission: dispatch consults RuleSet + AuditSink directly.
#   tool   -> hook     : dispatch publishes tool_before / tool_after.
declare -A ALLOWED_SIBLING=(
  [http__async]=1
  [io__async]=1
  [storage__async]=1
  [tool__permission]=1
  [tool__hook]=1
)

failed=0
declare -a DECLARED_LIBS=()
declare -A DECLARED_DEP=()
declare -A SEEN_INC=()

# `oran_lib("name", { "oran-dep1", "oran-dep2" }, ...)` is the canonical
# shape — `xmake/targets.lua` declares every library through that helper.
# We tolerate the dep list being empty (`{}`) and we tolerate optional
# trailing arguments (private_packages, public_packages).
while IFS= read -r line; do
  if [[ "${line}" =~ ^[[:space:]]*oran_lib\(\"([a-z][a-z-]*)\"[[:space:]]*,[[:space:]]*\{([^}]*)\} ]]; then
    name="${BASH_REMATCH[1]}"
    deps_str="${BASH_REMATCH[2]}"
    DECLARED_LIBS+=("${name}")

    if [[ -z "${LAYER[${name}]+x}" ]]; then
      echo "check-deps: target oran-${name} is not registered in scripts/check-deps.sh LAYER table" >&2
      failed=1
      continue
    fi
    self_layer="${LAYER[${name}]}"
    self_layer_name="${LAYER_NAME[${self_layer}]}"

    # Extract every quoted oran-X token from the dep list.
    while IFS= read -r dep; do
      [[ -z "${dep}" ]] && continue
      dep_name="${dep#oran-}"
      DECLARED_DEP["${name}__${dep_name}"]=1
      if [[ -z "${LAYER[${dep_name}]+x}" ]]; then
        echo "check-deps: oran-${name} declares dep on unknown library oran-${dep_name}" >&2
        failed=1
        continue
      fi
      if [[ "${name}" == "config" && "${dep_name}" != "core" ]]; then
        echo "check-deps: config may depend only on core values, not oran-${dep_name}" >&2
        failed=1
      fi
      if [[ "${dep_name}" == "config" && "${name}" != "bootstrap" ]]; then
        echo "check-deps: oran-${name} may not depend on config; bootstrap owns configuration adapters" >&2
        failed=1
      fi
      dep_layer="${LAYER[${dep_name}]}"
      dep_layer_name="${LAYER_NAME[${dep_layer}]}"
      if ((dep_layer > self_layer)); then
        echo "check-deps: upward dep — oran-${name} (${self_layer_name}) may not depend on oran-${dep_name} (${dep_layer_name})" >&2
        failed=1
      elif ((dep_layer == self_layer)); then
        if [[ -z "${ALLOWED_SIBLING[${name}__${dep_name}]+x}" ]]; then
          echo "check-deps: undocumented sibling dep — oran-${name} -> oran-${dep_name} (both ${self_layer_name}); add an entry to ALLOWED_SIBLING in check-deps.sh and to docs/ARCHITECTURE.md if intentional" >&2
          failed=1
        fi
      fi
    done < <(printf '%s\n' "${deps_str}" | grep -oE '"oran-[a-z][a-z-]*"' | tr -d '"' || true)
  fi
done <"${targets}"

# Cross-check actual #include <oran/<dep>...> directives against declared
# xmake/targets.lua dependencies in both directions.
for name in "${DECLARED_LIBS[@]}"; do
  scan_paths=()
  if [[ -d "${repo_root}/include/oran/${name}" ]]; then
    scan_paths+=("${repo_root}/include/oran/${name}")
  fi
  if [[ -f "${repo_root}/include/oran/${name}.hpp" ]]; then
    scan_paths+=("${repo_root}/include/oran/${name}.hpp")
  fi
  if [[ -d "${repo_root}/src/oran-${name}" ]]; then
    scan_paths+=("${repo_root}/src/oran-${name}")
  fi
  if ((${#scan_paths[@]} == 0)); then
    continue
  fi

  while IFS= read -r inc_dep; do
    [[ -z "${inc_dep}" || "${inc_dep}" == "${name}" ]] && continue
    SEEN_INC["${name}__${inc_dep}"]=1
    if [[ -z "${DECLARED_DEP[${name}__${inc_dep}]+x}" ]]; then
      echo "check-deps: undeclared include — oran-${name} includes <oran/${inc_dep}> without declaring \"oran-${inc_dep}\" in xmake/targets.lua:" >&2
      grep -rnE --include='*.hpp' --include='*.h' --include='*.cpp' \
        "^[[:space:]]*#include[[:space:]]+[<\"]oran/${inc_dep}(\\.hpp|/)" \
        "${scan_paths[@]}" >&2 || true
      failed=1
    fi
  done < <(
    grep -rhoE --include='*.hpp' --include='*.h' --include='*.cpp' \
      '^[[:space:]]*#include[[:space:]]+[<"]oran/[a-z][a-z-]*(\.hpp|/)' \
      "${scan_paths[@]}" 2>/dev/null |
      sed -E 's|.*[<"]oran/([a-z][a-z-]*)(\.hpp\|/).*|\1|' |
      sort -u || true
  )
done

for key in "${!DECLARED_DEP[@]}"; do
  if [[ -z "${SEEN_INC[${key}]+x}" ]]; then
    owner="${key%%__*}"
    decl_dep="${key#*__}"
    echo "check-deps: unused declared dep — oran-${owner} declares \"oran-${decl_dep}\" in xmake/targets.lua but has no #include <oran/${decl_dep}>" >&2
    failed=1
  fi
done

# Enforce apps/desktop-vk/ module include DAG (docs/ARCHITECTURE.md).
# Narrow POD value/ABI headers are the only permitted cross-boundary exceptions:
#   gfx -> model/renderer_info.hpp : 5-field Vulkan diagnostics struct (breaks view -> gfx).
#   ui  -> gfx/ui_instance.hpp     : 112-byte std430 GPU instance ABI emitted by DrawList.
vk_root="${repo_root}/apps/desktop-vk"
if [[ -d "${vk_root}" ]]; then
  declare -a VK_MODULES=(gfx text ui doc model view)
  declare -A VK_FORBIDDEN=(
    [gfx]="text ui doc model view app SDL3"
    [text]="gfx ui doc model view app SDL3"
    [ui]="gfx doc model view app SDL3"
    [doc]="gfx model view app SDL3"
    [model]="gfx text doc view app SDL3"
    [view]="gfx app SDL3"
  )
  declare -A VK_ALLOWED_HEADER=(
    ["gfx__model/renderer_info.hpp"]=1
    ["ui__gfx/ui_instance.hpp"]=1
  )

  vk_inc_re='^[[:space:]]*#[[:space:]]*include[[:space:]]+[<"]([^">]+)[">]'
  for mod in "${VK_MODULES[@]}"; do
    mod_dir="${vk_root}/${mod}"
    [[ -d "${mod_dir}" ]] || continue
    forbidden=" ${VK_FORBIDDEN[${mod}]} "

    while IFS= read -r hit; do
      [[ -z "${hit}" ]] && continue
      file="${hit%%:*}"
      rest="${hit#*:}"
      lineno="${rest%%:*}"
      code="${rest#*:}"
      if [[ "${code}" =~ ${vk_inc_re} ]]; then
        inc_target="${BASH_REMATCH[1]}"
        while [[ "${inc_target}" == ../* ]]; do
          inc_target="${inc_target#../}"
        done
        inc_mod="${inc_target%%/*}"
        if [[ "${forbidden}" == *" ${inc_mod} "* ]]; then
          if [[ -z "${VK_ALLOWED_HEADER[${mod}__${inc_target}]+x}" ]]; then
            rel_file="${file#"${repo_root}/"}"
            echo "check-deps: forbidden desktop-vk include — apps/desktop-vk/${mod}/ may not include ${inc_mod}/ (${rel_file}:${lineno}: ${inc_target})" >&2
            failed=1
          fi
        fi
      fi
    done < <(
      grep -rnE --include='*.hpp' --include='*.h' --include='*.cpp' \
        '^[[:space:]]*#[[:space:]]*include[[:space:]]+[<"][^">]+/' \
        "${mod_dir}" 2>/dev/null || true
    )
  done
fi

if ((failed)); then
  exit 1
fi

echo "check-deps: dependency layering and include cross-check ok"
