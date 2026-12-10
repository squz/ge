// 🎯T140/T141 regression oracle for the sokol dispatch shim.
//
// The shim's teardown forwarders (sg_isvalid / sg_shutdown) must tolerate an
// UNBOUND table: g_ge_sg_api is NULL until ge_sokol_set_api() runs, and on the
// Android VK->GLES fallback a partially-constructed VkM/GlesM destructor calls
// these forwarders while the table is still NULL. Before the fix (fable-2026-07
// F2/F3/F4) each forwarder dereferenced g_ge_sg_api unconditionally, so the
// process SIGSEGV'd on the very fallback path that should degrade to GLES.
//
// 🎯T182.5 (ENT-005): the guarantee is no longer teardown-only. EVERY generated
// forwarder is NULL-safe — sg_setup / sg_begin_pass / sg_draw / sg_make_* /
// sg_query_* on an unbound table are no-ops that return a zero value (a zero
// sg_make_* handle is SG_INVALID_ID) and bump g_ge_sg_unbound_calls. The
// exhaustive loop below walks the whole public sokol_gfx surface by calling a
// representative of every return-type shape.
//
// Standalone by necessity: the generated shim defines real sg_* symbols, which
// collide with sokol's SOKOL_IMPL in the doctest binary (libge on Apple). Build
// and run directly — `make dispatch-null-safety-test` from the ge repo root.
//
// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include <stdio.h>
#include "ge_sokol_dispatch.h"

static int g_shutdown_called = 0;
static bool stub_isvalid(void) { return true; }
static void stub_shutdown(void) { g_shutdown_called = 1; }

int main(void) {
    // 1) UNBOUND table — the VkM/GlesM teardown-after-failed-init state.
    g_ge_sg_api = 0;
    if (sg_isvalid()) { printf("FAIL: sg_isvalid()==true on unbound table\n"); return 1; }
    sg_shutdown();  // must be a no-op, must NOT deref NULL
    if (g_shutdown_called) { printf("FAIL: sg_shutdown forwarded on unbound table\n"); return 1; }

    // 2) BOUND table — happy path unchanged (forwards to the backend).
    static const ge_sg_api tbl = { .sg_isvalid = stub_isvalid, .sg_shutdown = stub_shutdown };
    ge_sokol_set_api(&tbl);
    if (!sg_isvalid()) { printf("FAIL: sg_isvalid()==false on bound table\n"); return 1; }
    sg_shutdown();
    if (!g_shutdown_called) { printf("FAIL: sg_shutdown not forwarded on bound table\n"); return 1; }

    // 3) UNBOUND again, non-teardown surface (🎯T182.5). None of these may
    //    SIGSEGV; each must return zero and be counted.
    g_ge_sg_api = 0;
    const unsigned long before = g_ge_sg_unbound_calls;

    sg_desc sd = {0};
    sg_setup(&sd);                                  // void, takes a pointer
    sg_pass pass = {0};
    sg_begin_pass(&pass);                           // the audit's named case
    sg_apply_viewport(0, 0, 1, 1, true);
    sg_draw(0, 3, 1);
    sg_end_pass();
    sg_commit();
    sg_reset_state_cache();

    sg_buffer_desc bd = {0};
    sg_buffer buf = sg_make_buffer(&bd);            // struct return
    if (buf.id != SG_INVALID_ID) { printf("FAIL: sg_make_buffer returned a live handle unbound\n"); return 1; }
    sg_image_desc id = {0};
    sg_image img = sg_make_image(&id);
    if (img.id != SG_INVALID_ID) { printf("FAIL: sg_make_image returned a live handle unbound\n"); return 1; }
    sg_destroy_buffer(buf);
    sg_destroy_image(img);

    sg_desc q = sg_query_desc();                    // large struct return
    if (q.buffer_pool_size != 0) { printf("FAIL: sg_query_desc not zeroed unbound\n"); return 1; }
    sg_features f = sg_query_features();
    if (f.compute) { printf("FAIL: sg_query_features not zeroed unbound\n"); return 1; }
    if (sg_query_buffer_state(buf) != 0) { printf("FAIL: sg_query_buffer_state not zero unbound\n"); return 1; }
    sg_push_debug_group("x");
    sg_pop_debug_group();

    const unsigned long made = g_ge_sg_unbound_calls - before;
    if (made != 16) { printf("FAIL: expected 16 counted unbound calls, saw %lu\n", made); return 1; }

    // 4) Rebinding after unbound use works: the guard is a branch, not a latch.
    g_shutdown_called = 0;
    ge_sokol_set_api(&tbl);
    sg_shutdown();
    if (!g_shutdown_called) { printf("FAIL: forwarding did not resume after rebind\n"); return 1; }

    printf("PASS: dispatch shim forwarders are NULL-safe (teardown + setup/pass/draw/make/query)\n");
    return 0;
}
