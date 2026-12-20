#!/bin/bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Print the path of a Python 3 interpreter that can import every module named
# on the command line (e.g. `tools/oracle-python.sh numpy PIL`), or fail with a
# message saying what is missing and how to fix it.
#
# Why: gate targets that need third-party modules (the parity oracle needs
# numpy and Pillow) used to run whatever `python3` came first on the caller's
# PATH, so the same tree passed from one shell and failed from another (cv 3356
# vs cv 3362, 2026-12-14). Gate recipes call this instead of bare `python3`.
#
# Search order, first match wins:
#   1. $GE_PYTHON, if set. It must work: an explicit choice is never skipped.
#   2. every python3 on PATH, in PATH order
#   3. common install locations: ~/.py/bin, ~/.venv/bin, /opt/homebrew/bin,
#      /usr/local/bin, /usr/bin
set -euo pipefail

if [[ $# -eq 0 ]]; then
    echo "usage: $0 module [module ...]" >&2
    exit 2
fi

imports=""
for m in "$@"; do imports+="import $m; "; done

can_import() {
    [[ -x "$1" ]] && "$1" -c "$imports" >/dev/null 2>&1
}

if [[ -n "${GE_PYTHON:-}" ]]; then
    if can_import "$GE_PYTHON"; then
        echo "$GE_PYTHON"
        exit 0
    fi
    echo "✗ GE_PYTHON=$GE_PYTHON cannot import: $*" >&2
    echo "  Install them for that interpreter, or unset GE_PYTHON." >&2
    exit 1
fi

tried=" "
while IFS= read -r p; do
    case "$tried" in *" $p "*) continue ;; esac
    tried+="$p "
    if can_import "$p"; then
        echo "$p"
        exit 0
    fi
done < <({ which -a python3 2>/dev/null || true
           printf '%s\n' "$HOME/.py/bin/python3" "$HOME/.venv/bin/python3" \
               /opt/homebrew/bin/python3 /usr/local/bin/python3 /usr/bin/python3; })

echo "✗ no Python 3 interpreter here can import: $*" >&2
echo "  Tried:$tried" >&2
echo "  Fix: install the missing packages for one of them (numpy and Pillow are" >&2
echo "  'python3 -m pip install --user numpy pillow'), or point GE_PYTHON at an" >&2
echo "  interpreter that has them." >&2
exit 1
