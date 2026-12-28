#!/usr/bin/env bash
#
# server-clean-tree-check.sh — 🎯T221: a consumer's server build works from a
# clean tree, with no hand-run shader step.
#
# The failure it guards against (2026-12-05): tiltbuggy listed its shader as a
# literal `build/shaders/simple.h`, so `make server` (BUILD_DIR=build-server)
# stopped with "No rule to make target build/shaders/simple.h" in any fresh
# worktree, and nothing ordered shader generation before the objects that
# include the headers. A warm checkout hid both, because the header was left
# over from a desktop build.
#
# Every step runs against a brand-new, empty BUILD_DIR, so nothing left over
# from an earlier build can satisfy a prerequisite:
#
#   1. A planted APP_SHADERS entry outside BUILD_DIR must be refused at parse
#      time with the 🎯T221 message (proves the guard is live).
#   2. `make -n` of the server binary must resolve: every prerequisite of the
#      link has a rule.
#   3. The app's objects are really compiled, with -j, from the clean
#      BUILD_DIR, and afterwards every APP_SHADERS header and every ge render
#      shader header must exist (proves the headers are prerequisites of the
#      objects, not only of the link).
#
# FULL=1 also links the whole server binary from the clean BUILD_DIR (all of
# libge in server mode: minutes, not seconds). The standing gate runs the fast
# form; run FULL=1 by hand after changing Module.mk's build graph.
#
# Usage: tools/server-clean-tree-check.sh [sample-dir]   (default sample/tiltbuggy)

set -euo pipefail

ge_root="$(cd "$(dirname "$0")/.." && pwd)"
sample="${1:-sample/tiltbuggy}"
app_dir="$ge_root/$sample"
[[ -f "$app_dir/Makefile" ]] || { echo "✗ server-clean-tree-check: no Makefile in $app_dir"; exit 2; }

work="$(mktemp -d "${TMPDIR:-/tmp}/ge-server-clean.XXXXXX")"
cleanup() { [[ -n "${work:-}" && -d "$work" && "$work" == */ge-server-clean.* ]] && rm -rf "$work"; }
trap cleanup EXIT

bd="$work/build-server"
mk=(make -C "$app_dir" --no-print-directory GE_SERVER=1 BUILD_DIR="$bd")

# 1. Planted refusal.
planted_out="$work/planted.log"
if "${mk[@]}" -n APP_SHADERS=build/shaders/planted.h ge/print-APP_OBJ >"$planted_out" 2>&1; then
    echo "✗ server-clean-tree-check: an APP_SHADERS entry outside BUILD_DIR was accepted"
    exit 1
fi
if ! grep -q "T221" "$planted_out"; then
    echo "✗ server-clean-tree-check: planted APP_SHADERS failed, but not with the 🎯T221 guard:"
    cat "$planted_out"
    exit 1
fi

app_name="$("${mk[@]}" ge/print-APP_NAME)"
app_obj="$("${mk[@]}" ge/print-APP_OBJ)"
app_shaders="$("${mk[@]}" ge/print-APP_SHADERS)"
render_shaders="$("${mk[@]}" ge/print-ge/RENDER_SHADERS)"
[[ -n "$app_obj" ]] || { echo "✗ server-clean-tree-check: APP_OBJ is empty for $sample"; exit 1; }

# 2. The whole server graph resolves from nothing.
graph_out="$work/graph.log"
if ! "${mk[@]}" -n "bin/$app_name-server" >"$graph_out" 2>&1; then
    echo "✗ server-clean-tree-check: \`make -n bin/$app_name-server\` from a clean BUILD_DIR failed:"
    tail -20 "$graph_out"
    exit 1
fi

# 3. Compile the app objects for real; the shader headers must come with them.
# shellcheck disable=SC2086  # word-splitting the object list is intended
objs_out="$work/objects.log"
if ! "${mk[@]}" $app_obj >"$objs_out" 2>&1; then
    echo "✗ server-clean-tree-check: compiling $sample's objects from a clean BUILD_DIR failed:"
    tail -30 "$objs_out"
    exit 1
fi
missing=()
for h in $app_shaders $render_shaders; do
    [[ -s "$h" ]] || missing+=("$h")
done
if (( ${#missing[@]} > 0 )); then
    echo "✗ server-clean-tree-check: app objects compiled but these shader headers were not made first:"
    printf '    %s\n' ${missing[@]+"${missing[@]}"}
    exit 1
fi

if [[ "${FULL:-0}" == 1 ]]; then
    full_out="$work/full.log"
    if ! "${mk[@]}" APP="$work/$app_name-server" "$work/$app_name-server" >"$full_out" 2>&1; then
        echo "✗ server-clean-tree-check: full clean server link failed:"
        tail -30 "$full_out"
        exit 1
    fi
    echo "✓ server-clean-tree-check: $sample server links from a clean BUILD_DIR (FULL=1)"
fi

echo "✓ server-clean-tree-check: $sample server graph resolves and its objects compile from a clean BUILD_DIR"
