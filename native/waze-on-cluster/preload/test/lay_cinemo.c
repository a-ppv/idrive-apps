// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A stand-in for Cinemo's CarPlay library as carplay meets it, for the
 * cluster map layouts (layouts.c drives it): CinemoCreateCarPlay
 * (ICinemoCarPlay **) makes an object of a class CinemoCarPlay (RTTI:
 * ICinemoCarPlay a public base at 0, NmeUnknown at 8) with 35 slots, the
 * structs laid out as carplay 22.28.3's library has them (PATCH.md
 * "CarPlay's cluster map layouts"):
 *
 *    7 ForceKeyframe(uuid)            logs its text, returns 0
 *   11 ShowUI(url, uuid)              logs its text, returns 0
 *   21 SetCallbacks(ctx, callbacks)   copies the 0xc8 bytes and the context
 *   22 SetInitialInfoResponse(info)   copies the cluster display (the one of
 *                                     uuid UUID): its pixel and physical
 *                                     size (each height, then width, as the
 *                                     library holds them), areas, initial area and
 *                                     adjacency; 0xd while a session
 *                                     initialises; with WOC_TEST_LAY=refuse,
 *                                     0x5 for an info whose cluster has more
 *                                     than one area
 *   31 UpdateViewArea(uuid, ms, index, adjacent, count)
 *                                     keeps the call; 0xd unless a session
 *                                     has started
 *
 * every other slot returning -1. WOC_TEST_LAY=other: another class with
 * the same vtable; nouva: no UpdateViewArea. test_lay_event plays Cinemo's session on a thread of its
 * own, calling the callbacks it was given: 'i' fnInitialize, 's'
 * fnSessionStarted, 'v' fnVideoSetViewArea(ctx, uuid, 1920, 720, 0, 0)
 * with the cluster's uuid ('o': another uuid), 'f' fnFinalize and then
 * the session's state back, as Cinemo orders them ('F': the state back
 * 400 ms after, not waited for).
 * test_lay_got reads what it was handed. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "rtti.h"

#define EXPORT __attribute__((visibility("default")))
#define SLOTS 35
#define UUID "dd44b566-fa53-4893-b573-b6344b262958"

static const struct ti_class unknown_ti = { TI_CLASS, "14ICinemoUnknown" };
static const struct ti_si iface_ti = { TI_SI, "14ICinemoCarPlay", &unknown_ti };
static const struct ti_class nme_ti = { TI_CLASS, "10NmeUnknown" };
static const struct ti_vmi2 cp_ti = { TI_VMI, "13CinemoCarPlay", 1, 2, { { &iface_ti, 2 }, { &nme_ti, 8 << 8 | 2 } } };
static const struct ti_vmi2 other_ti = { TI_VMI, "11CinemoOther", 1, 2, { { &iface_ti, 2 }, { &nme_ti, 8 << 8 | 2 } } };

static void *vtable[2 + SLOTS + 1];
static unsigned char cbs[0xc8];
static void *cb_ctx;
static int state;                 /* 0 none, 1 initialising, 2 started */

/* what SetInitialInfoResponse got for the cluster */
struct area { uint32_t w, h, x, y, sw, sh, sx, sy; };
static int sir_calls, sir_areas, sir_init, sir_adj, sir_adj_ok;
static uint32_t sir_px[2], sir_mm[2];
static struct area sir_area[4];   /* the first three and the last */
/* UpdateViewArea's last call */
static int uva_calls, uva_index, uva_n, uva_adj_ok = 1;
static char uva_uuid[64];

static const char *volatile logged;
__attribute__((noinline, noclone)) static void note(const char *text) { logged = text; }

static long slot_n(void) { return -1; }
static int force(void *self, const char *uuid) { (void)self; (void)uuid; note("[0x%p]->ForceKeyframe(%s)"); return 0; }
static int show(void *self, const char *url, const char *uuid) { (void)self; (void)url; (void)uuid; note("[0x%p]->ShowUI()"); return 0; }
static int set_callbacks(void *self, void *ctx, const void *cb) {
    (void)self;
    note("[0x%p]->SetCallbacks()");
    memcpy(cbs, cb, sizeof cbs);
    cb_ctx = ctx;
    return 0;
}

static uint32_t u32(const unsigned char *b, int at) { uint32_t v; memcpy(&v, b + at, 4); return v; }
static uint64_t u64(const unsigned char *b, int at) { uint64_t v; memcpy(&v, b + at, 8); return v; }

static int set_info(void *self, void *info) {
    (void)self;
    note("[0x%p]->SetInitialInfoResponse()");
    if (state == 1) return 0xd;
    const unsigned char *in = info;
    const unsigned char *d = (const unsigned char *)(uintptr_t)u64(in, 0x38);
    uint64_t n = u64(in, 0x40);
    for (uint64_t i = 0; i < n; i++) {
        const unsigned char *e = d + i * 0x70;
        const char *uuid = (const char *)(uintptr_t)u64(e, 0x28);
        if (!uuid || strcmp(uuid, UUID) != 0) continue;
        const char *env = getenv("WOC_TEST_LAY");
        if (env && strcmp(env, "refuse") == 0 && u64(e, 0x48) > 1) return 0x5;
        sir_calls++;
        sir_px[0] = u32(e, 0x1c); sir_px[1] = u32(e, 0x18);     /* held height, then width */
        sir_mm[0] = u32(e, 0x24); sir_mm[1] = u32(e, 0x20);
        sir_areas = (int)u64(e, 0x48);
        sir_init = (int)u32(e, 0x50);
        sir_adj = (int)u64(e, 0x60);
        const unsigned char *a = (const unsigned char *)(uintptr_t)u64(e, 0x40);
        const uint32_t *adj = (const uint32_t *)(uintptr_t)u64(e, 0x58);
        sir_adj_ok = 1;
        for (int k = 0; k < sir_adj; k++) if (adj[k] != (uint32_t)(k + 1)) sir_adj_ok = 0;
        memset(sir_area, 0, sizeof sir_area);
        for (int k = 0; k < sir_areas; k++) {
            int to = k < 3 ? k : 3;
            if (k >= 3 && k != sir_areas - 1) continue;
            const unsigned char *x = a + k * 0x20;
            const uint32_t *s = (const uint32_t *)(uintptr_t)u64(x, 0x10);
            struct area r = { u32(x, 0), u32(x, 4), u32(x, 8), u32(x, 12), 0, 0, 0, 0 };
            if (s) { r.sw = s[0]; r.sh = s[1]; r.sx = s[2]; r.sy = s[3]; }
            sir_area[to] = r;
        }
    }
    return 0;
}

static int update_view_area(void *self, const char *uuid, unsigned ms, unsigned index, const uint32_t *adj, size_t n) {
    (void)self;
    (void)ms;
    note("[0x%p]->UpdateViewArea()");
    uva_calls++;
    uva_index = (int)index;
    uva_n = (int)n;
    snprintf(uva_uuid, sizeof uva_uuid, "%s", uuid ? uuid : "(null)");
    uva_adj_ok = 1;
    for (unsigned i = 0, k = 0; i < n; i++, k++) {
        if (k == index) k++;
        if (adj[i] != k) uva_adj_ok = 0;
    }
    return state == 2 ? 0 : 0xd;
}

EXPORT int CinemoCreateCarPlay(void **out) {
    if (!vtable[2]) {
        const char *kind = getenv("WOC_TEST_LAY");
        vtable[1] = kind && strcmp(kind, "other") == 0 ? (void *)&other_ti : (void *)&cp_ti;
        for (int i = 0; i < SLOTS; i++) vtable[2 + i] = (void *)slot_n;
        vtable[2 + 7] = (void *)force;
        vtable[2 + 11] = (void *)show;
        vtable[2 + 21] = (void *)set_callbacks;
        vtable[2 + 22] = (void *)set_info;
        vtable[2 + 31] = kind && strcmp(kind, "nouva") == 0 ? (void *)slot_n : (void *)update_view_area;
    }
    void **obj = calloc(1, 0x80);
    if (!obj) return -1;
    obj[0] = vtable + 2;
    *out = obj;
    return 0;
}

typedef long (*cb6)(long, long, long, long, long, long);
static cb6 cb_at(int off) { cb6 f; memcpy(&f, cbs + off, sizeof f); return f; }

static void *session(void *arg) {
    char ev = (char)(intptr_t)arg;
    cb6 f;
    if (ev == 'i') { state = 1; if ((f = cb_at(0))) f((long)cb_ctx, 0x1234, (long)"phone", (long)"x", (long)"y", 0); }
    if (ev == 's') { state = 2; if ((f = cb_at(0x10))) f((long)cb_ctx, 0, 0, 0, 0, 0); }
    if (ev == 'v' || ev == 'o') {
        if ((f = cb_at(0xa8))) f((long)cb_ctx, (long)(ev == 'v' ? UUID : "13997179-6b5c-4b0c-b182-4de0b4b3ff43"), 1920, 720, 0, 0);
    }
    /* as Cinemo: fnFinalize, then the state back ('F': 400 ms later) */
    if (ev == 'f' || ev == 'F') { if ((f = cb_at(8))) f((long)cb_ctx, 0, 0, 0, 0, 0); }
    if (ev == 'F') usleep(400000);
    if (ev == 'f' || ev == 'F') state = 0;
    return NULL;
}

/* One session event, on a thread of Cinemo's ('F' not waited for). */
EXPORT void test_lay_event(char ev) {
    pthread_t t;
    if (pthread_create(&t, NULL, session, (void *)(intptr_t)ev) != 0) return;
    if (ev == 'F') pthread_detach(t);
    else pthread_join(t, NULL);
}

/* What SetInitialInfoResponse and UpdateViewArea got, as one line. */
EXPORT void test_lay_got(char *out, size_t cap) {
    int l = snprintf(out, cap, "sir %d areas %d px %ux%u mm %ux%u init %d adj %d%s", sir_calls, sir_areas, sir_px[0], sir_px[1], sir_mm[0], sir_mm[1],
                     sir_init, sir_adj, sir_adj_ok ? "" : " (not every other)");
    for (int k = 0; k < 4 && k < sir_areas && l > 0 && (size_t)l < cap; k++) {
        const struct area *a = &sir_area[k];
        l += snprintf(out + l, cap - (size_t)l, " [%ux%u+%u+%u safe %ux%u+%u+%u]", a->w, a->h, a->x, a->y, a->sw, a->sh, a->sx, a->sy);
    }
    if (l > 0 && (size_t)l < cap)
        snprintf(out + l, cap - (size_t)l, " uva %d index %d others %d%s uuid %s", uva_calls, uva_index, uva_n, uva_adj_ok ? "" : " (not every other)",
                 uva_uuid[0] ? uva_uuid : "-");
}
