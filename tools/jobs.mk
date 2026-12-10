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
ge/JOBS ?= $(ge/NCPU)

ge/JOBS_CHOSEN := $(shell $(dir $(lastword $(MAKEFILE_LIST)))jobs-chosen.sh)

ifeq ($(strip $(ge/JOBS_CHOSEN)),)
ifneq ($(strip $(ge/JOBS)),)
MAKEFLAGS += -j$(strip $(ge/JOBS))
endif
endif

# The `ge/jobs` diagnostic target lives in Module.mk, after `all:` -- a target
# defined here would be the first in the consumer's Makefile and become its
# default goal.
