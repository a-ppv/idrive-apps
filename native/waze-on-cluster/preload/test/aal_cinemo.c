// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A stand-in for Cinemo's Android Auto library and the phone behind it,
 * for the cluster map's layouts (aal.c drives it), laid out as
 * libNmeAndroidAuto 523deb44's:
 *
 *   CinemoCreateAndroidAuto(ICinemoAndroidAuto **)
 *                          an object of class CinemoAndroidAuto (RTTI:
 *                          ICinemoAndroidAuto a public base at 0 and nine
 *                          more bases), 55 slots:
 *      6 SetCallbacks(other, core, video)   keeps the listeners
 *     18 GetDisplay(**out, index)           a new display object of class
 *                                           CinemoAndroidAutoDisplay
 *                                           (ICinemoAndroidAutoDisplay at 0)
 *   the display, 23 slots:
 *      1 Release()                          counted
 *     15 SetMargins(insets *)
 *     16 SetContentInsets(insets *)
 *     17 SetStableContentInsets(insets *)   each logged; 0xd while the
 *                                           cluster display is not ready; a
 *                                           call from inside a listener call
 *                                           is counted (the real library
 *                                           would deadlock); else the phone
 *                                           merges the part into its config
 *                                           and, 40 ms later on a thread of
 *                                           its own, answers with all of it:
 *                                           OnVideoUiConfigChange(1, ...)
 *
 * every other slot returning -1. test_aal_ready() and test_aal_end() play
 * the phone setting up the cluster display (OnVideoReady(1)) and the
 * session ending (OnEndSession), each on a thread of its own, holding the
 * display's lock as Cinemo does while it calls a listener. The registered
 * config (test_aal_registered) is the session's start. WOC_TEST_AAL picks a
 * phone or library that misbehaves: "silent" answers nothing, "other"
 * answers with margins of its own, "busy" has the setters return 0xd with
 * the display ready (its session ending meanwhile). test_aal_log reads what was called. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "rtti.h"

#define EXPORT __attribute__((visibility("default")))
#define AA_SLOTS 55
#define D_SLOTS 23

struct cins { uint32_t ht, t, hb, b, hl, l, hr, r; };

static const struct ti_class unknown_ti = { TI_CLASS, "14ICinemoUnknown" };
static const struct ti_class nme_ti = { TI_CLASS, "10NmeUnknown" };
static const struct ti_si aa_iface_ti = { TI_SI, "18ICinemoAndroidAuto", &unknown_ti };
/* CinemoAndroidAuto: ten bases, as in the unit's library */
struct ti_vmi10 { const void *vt; const char *name; unsigned flags, count; struct { const void *ti; long offset_flags; } base[10]; };
static const struct ti_vmi10 aa_ti = { TI_VMI, "17CinemoAndroidAuto", 1, 10, { { &aa_iface_ti, 2 }, { &nme_ti, 8 << 8 | 2 }, { &nme_ti, 16 << 8 | 2 },
    { &nme_ti, 24 << 8 | 2 }, { &nme_ti, 32 << 8 | 2 }, { &nme_ti, 40 << 8 | 2 }, { &nme_ti, 48 << 8 | 2 }, { &nme_ti, 56 << 8 | 2 }, { &nme_ti, 64 << 8 | 2 },
    { &nme_ti, 72 << 8 | 2 } } };
static const struct ti_si d_iface_ti = { TI_SI, "25ICinemoAndroidAutoDisplay", &unknown_ti };
static const struct ti_vmi2 d_ti = { TI_VMI, "24CinemoAndroidAutoDisplay", 1, 2, { { &d_iface_ti, 2 }, { &nme_ti, 8 << 8 | 2 } } };

static void *aa_vt[2 + AA_SLOTS + 1], *d_vt[2 + D_SLOTS + 1];
static void *core, *audio, *video;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;   /* the display's lock, held while a listener runs */
static pthread_t holder;
static int held, ready, inside, releases;
static struct cins pm, pc, ps;   /* the phone's config */
static char log_[8192];
static size_t log_n;
static pthread_mutex_t log_lk = PTHREAD_MUTEX_INITIALIZER;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void say(const char *fmt, ...) {
    va_list ap;
    pthread_mutex_lock(&log_lk);
    va_start(ap, fmt);
    int n = vsnprintf(log_ + log_n, sizeof log_ - log_n, fmt, ap);
    va_end(ap);
    if (n > 0 && (size_t)n < sizeof log_ - log_n) log_n += (size_t)n;
    pthread_mutex_unlock(&log_lk);
}

/* The log call: kept out of line, so each slot loads its text itself. */
static const char *volatile logged;
__attribute__((noinline, noclone)) static void note(const char *text) { logged = text; }

static long slot_n(void) { return -1; }

static void take(void) { pthread_mutex_lock(&lk); holder = pthread_self(); held = 1; }
static void give(void) { held = 0; pthread_mutex_unlock(&lk); }
/* Whether the caller is inside a listener call (it holds the lock). */
static int in_listener(void) { return held && pthread_equal(holder, pthread_self()); }

static int cb_set(void *self, void *a, void *c, void *v) {
    (void)self;
    note("[0x%p]->SetCallbacks()");
    audio = a; core = c; video = v;
    return 0;
}

static void *answer(void *arg) {
    (void)arg;
    usleep(40000);
    const char *kind = getenv("WOC_TEST_AAL");
    if (kind && strcmp(kind, "silent") == 0) return NULL;
    take();
    struct cins m = pm, c = pc, s = ps;
    if (kind && strcmp(kind, "other") == 0) m.r += 2;
    if (ready && video)
        ((int (*)(void *, uint32_t, int, const struct cins *, int, const struct cins *, int, const struct cins *, int, int))(*(void ***)video)[5])(
            video, 1, 1, &m, 1, &c, 1, &s, 0, 0);
    give();
    return NULL;
}
static int set_part(void *self, const struct cins *i, struct cins *into, const char *name) {
    (void)self;
    note(name);
    if (in_listener()) { __atomic_fetch_add(&inside, 1, __ATOMIC_ACQ_REL); return 0xd; }
    const char *kind = getenv("WOC_TEST_AAL");
    pthread_mutex_lock(&lk);
    int r = ready && !(kind && strcmp(kind, "busy") == 0) ? 0 : 0xd;
    if (!r) *into = *i;
    pthread_mutex_unlock(&lk);
    say("%s %u %u %u %u -> %d\n", name + 8, i->t, i->b, i->l, i->r, r);
    if (!r) {
        pthread_t t;
        if (pthread_create(&t, NULL, answer, NULL) == 0) pthread_detach(t);
    }
    return r;
}
static int set_m(void *self, const struct cins *i) { return set_part(self, i, &pm, "[0x%p]->SetMargins()"); }
static int set_c(void *self, const struct cins *i) { return set_part(self, i, &pc, "[0x%p]->SetContentInsets()"); }
static int set_s(void *self, const struct cins *i) { return set_part(self, i, &ps, "[0x%p]->SetStableContentInsets()"); }
static long d_release(void *self) { free(self); __atomic_fetch_add(&releases, 1, __ATOMIC_ACQ_REL); return 0; }
static int focus(void *self) { (void)self; note("[0x%p]->SetVideoFocus()"); return 0; }

static int get_display(void *self, void **out, uint32_t index) {
    (void)self;
    note("[0x%p]->GetDisplay()");
    if (index != 1) return 0xb;
    void **d = calloc(1, 0x80);
    if (!d) return -1;
    d[0] = d_vt + 2;
    *out = d;
    return 0;
}

EXPORT int CinemoCreateAndroidAuto(void **out) {
    if (!aa_vt[2]) {
        aa_vt[1] = (void *)&aa_ti;
        for (int i = 0; i < AA_SLOTS; i++) aa_vt[2 + i] = (void *)slot_n;
        aa_vt[2 + 6] = (void *)cb_set;
        aa_vt[2 + 18] = (void *)get_display;
        d_vt[1] = (void *)&d_ti;
        for (int i = 0; i < D_SLOTS; i++) d_vt[2 + i] = (void *)slot_n;
        d_vt[2 + 1] = (void *)d_release;
        d_vt[2 + 14] = (void *)focus;
        d_vt[2 + 15] = (void *)set_m;
        d_vt[2 + 16] = (void *)set_c;
        d_vt[2 + 17] = (void *)set_s;
    }
    void **obj = calloc(1, 0x100);
    if (!obj) return -1;
    obj[0] = aa_vt + 2;
    *out = obj;
    return 0;
}

static void *do_ready(void *arg) {
    (void)arg;
    take();
    ready = 1;
    if (video) ((int (*)(void *, uint32_t))(*(void ***)video)[4])(video, 1);
    give();
    return NULL;
}
static void *do_end(void *arg) {
    (void)arg;
    take();
    ready = 0;
    if (core) ((int (*)(void *, int))(*(void ***)core)[5])(core, 0);
    give();
    return NULL;
}
static void run(void *(*f)(void *)) {
    pthread_t t;
    if (pthread_create(&t, NULL, f, NULL) == 0) pthread_join(t, NULL);
}

/* The session's start: the registered margins and insets. */
EXPORT void test_aal_registered(const uint32_t m[4], const uint32_t c[4]) {
    pm = (struct cins){ 1, m[0], 1, m[1], 1, m[2], 1, m[3] };
    pc = ps = (struct cins){ 1, c[0], 1, c[1], 1, c[2], 1, c[3] };
}
EXPORT void test_aal_ready(void) { run(do_ready); }
EXPORT void test_aal_end(void) { run(do_end); }
EXPORT const char *test_aal_log(int *in, int *rel) {
    *in = __atomic_load_n(&inside, __ATOMIC_ACQUIRE);
    *rel = __atomic_load_n(&releases, __ATOMIC_ACQUIRE);
    return log_;
}
