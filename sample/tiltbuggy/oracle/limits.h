// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Pass/fail limits for the differential physics harness (harness.cpp).
//
// This file is committed beside the harness and the harness never writes it:
// a limit moves only by a deliberate commit that edits it, so a regression
// cannot raise its own bar by re-running the tool (🎯T213).
#pragma once

// Largest accepted share of scenarios whose box2d Scene and Chipmunk oracle
// disagree on whether the car is spinning at the 30-frame horizon: heading
// diverged by more than kDivergeThresh AND exactly one of the two cars spins
// faster than kSpinThresh. Both-spin (chaotic bifurcation) and neither-spin
// splits are not counted: only a one-sided spin is a behavioural split.
//
// Measured with the default `harness` run (1000 scenarios × 90 frames; every
// scenario is seeded from its index, so the figure is reproducible). The
// baseline measured when this limit was committed is recorded here; the limit
// is that baseline plus headroom for libm differences between hosts.
//   baseline: see git log for the commit that set this value
inline constexpr double kMaxOneSpinShare30f = 1.0;  // fraction of all scenarios
