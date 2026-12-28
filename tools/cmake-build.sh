#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Build a configured cmake directory inside the shared compile budget.
#
# Usage: tools/cmake-build.sh <build dir>     (in make, behind $(ge/JOBSERVER))
set -euo pipefail
# shellcheck source=tools/compile-budget.sh
source "$(dirname "$0")/compile-budget.sh"
ge_cmake_build "$1"
