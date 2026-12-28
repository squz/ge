# ge's default build parallelism (🎯T196) — a default a consumer can see and
# override, never a silent override of the consumer's own choice.
#
# Included by Module.mk (consumer builds) and by ge's own top-level Makefile.
#
# Rule: ge adds `-j$(ge/JOBS)` to MAKEFLAGS only when nobody else has chosen.
# Somebody has chosen when any of these holds:
#
#   * `-j` / `--jobs` is on the command line   (make -j1, make --jobs=4)
#   * `-j` / `--jobs` is in the MAKEFLAGS environment variable
#   * this is a sub-make under an outer make's jobserver
#   * the consumer set `ge/JOBS` itself (see below)
#
# Overrides, strongest first:
#   make -j1                  serial; ge adds nothing
#   make ge/JOBS=2            ge's default becomes 2
#   ge/JOBS := 1              in the consumer Makefile, before the include
#   ge/JOBS :=                (empty) ge adds no -j at all: make's own default
#                             (serial) applies unless the caller passes -j
# `make ge/jobs` prints which of these is in force.
#
# If make's command line cannot be read, nobody can say whether -j1 is on it.
# ge then adds nothing, and says so: unasked parallelism needs proof.
#
# Why this is not `$(findstring -j,$(MAKEFLAGS))`: macOS ships GNU Make 3.81,
# which hides -j from $(MAKEFLAGS) while the makefiles are read, so the usual
# test sees nothing and ge would overrule `make -j1`. tools/jobs-chosen.sh reads
# the command line from the parent process, and the environment from the shell.
#
# Why a default at all: a cold clone cooks SDL and builds ~300 objects, which
# is unusable serially. A consumer whose rules have a latent ordering bug
# (a missing prerequisite on a generated header) fails on that cold parallel
# build; `make -j1` or `ge/JOBS := 1` is the way to tell whose choice it was.

ge/NCPU := $(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
# The one compile budget: the most compilers ge runs at once, whatever the
# nesting. make's jobserver enforces it (🎯T196 picks its size); tool scripts
# that fan out join that jobserver (tools/compile-budget.sh).
GE_COMPILE_BUDGET ?= $(ge/NCPU)
ge/JOBS ?= $(GE_COMPILE_BUDGET)
ge/BUDGET_GIVEN := $(GE_COMPILE_BUDGET)

# Only one plain command: with a `||` here, the script's parent is a shell, not make.
ge/JOBS_CHOSEN := $(or $(strip $(shell $(dir $(lastword $(MAKEFILE_LIST)))jobs-chosen.sh)),unknown)

# `override`: the budget follows the parallelism make has, whatever a
# GE_COMPILE_BUDGET on the command line says; it then only sizes ge's default.
ifneq ($(word 2,$(ge/JOBS_CHOSEN)),)
override GE_COMPILE_BUDGET := $(word 2,$(ge/JOBS_CHOSEN))
else ifeq ($(ge/JOBS_CHOSEN),none)
override GE_COMPILE_BUDGET := $(or $(strip $(ge/JOBS)),1)
ifneq ($(strip $(ge/JOBS)),)
MAKEFLAGS += -j$(strip $(ge/JOBS))
endif
else
# Chosen, but the number is not known, or not even whether there is one. Recipes
# can tell: MFLAGS then shows a jobserver, or a bare -j, if make is parallel.
override GE_COMPILE_BUDGET = $(if $(filter --jobserver% -j%,$(MFLAGS)),$(ge/BUDGET_GIVEN),1)
endif
export GE_COMPILE_BUDGET

# Prefix for a recipe that runs a fanning-out script: `+` hands it make's
# jobserver. Empty under `make -n`, where `+` would run the recipe for real.
ge/JOBSERVER = $(if $(findstring n,$(filter-out --% -I% -o% -W% -l%,$(MFLAGS))),,+)

# The `ge/jobs` diagnostic target lives in Module.mk, after `all:` -- a target
# defined here would be the first in the consumer's Makefile and become its
# default goal.
