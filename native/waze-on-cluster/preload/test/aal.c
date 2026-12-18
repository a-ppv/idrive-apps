// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The program preload_test.sh drives libwocpatch.so's Android Auto cluster
 * map layouts with: it plays aapd against the Cinemo stand-in
 * (aal_cinemo.c) and the glib stand-in (kf_loop.c).
 *
 *   aal dump
 *       prints "core <va> video <va>": its listeners' vtables (slot 0),
 *       from its load address, for the plan's aa-layouts line
 *   aal <run ms> [<at ms>:<step>]...
 *       makes the ICinemoAndroidAuto (CinemoCreateAndroidAuto), hands it
 *       its listeners (SetCallbacks: another, core, video, as aapd's
 *       CinemoAndroidAutoEvents hands its bases at +16 and +48), binds the view
 *       notice socket $WOC_TEST_VIEW, then runs the main loop for <run ms>
 *       with each step at its time: `ready` (the phone sets the cluster
 *       display up), `end` (the session ends), `req=<text>` the file
 *       $WOC_TEST_RUN/aa.request written whole (renamed into place).
 *
 * It prints the Cinemo stand-in's log (each setter's call), then
 * "notice <text>" for each view notice, "listener end <n> ready <n> ui <n>"
 * (aapd's own handlers' calls, which must all still run), "inside <n>"
 * (setters called from inside a listener) and "releases <n>". The margins
 * and insets the session starts at are WOC_TEST_REG ("t b l r t b l r"). */
#define _GNU_SOURCE
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "rtti.h"

int CinemoCreateAndroidAuto(void **out);
void test_aal_registered(const uint32_t m[4], const uint32_t c[4]);
void test_aal_ready(void);
void test_aal_end(void);
const char *test_aal_log(int *in, int *rel);
unsigned g_timeout_add(unsigned ms, int (*func)(void *), void *data);
void test_loop_run(long ms);

static int ends, readies, uis;

/* aapd's CinemoAndroidAutoEvents: its own vtable at +0, the core listener
 * at +16, the video listener at +48 (its bases' vtables, offset-to-top -16
 * and -48), each thunk adjusting this as g++'s do. */
static const struct ti_class events_ti = { TI_CLASS, "N4aapd5utils6cinemo23CinemoAndroidAutoEventsE" };
struct events { void *vt0; void *pad; void *core_vt; void *pad2[3]; void *video_vt; void *pad3[4]; };

static long none(void) { return 0; }
static int on_end(void *self, int reason) { (void)self; (void)reason; __atomic_fetch_add(&ends, 1, __ATOMIC_ACQ_REL); return 0; }
static int on_ready(void *self, uint32_t d) { (void)self; (void)d; __atomic_fetch_add(&readies, 1, __ATOMIC_ACQ_REL); return 0; }
static int on_ui(void *self, uint32_t d, int hm, const void *m, int hc, const void *c, int hs, const void *s, int ht, int theme) {
    (void)self; (void)d; (void)hm; (void)m; (void)hc; (void)c; (void)hs; (void)s; (void)ht; (void)theme;
    __atomic_fetch_add(&uis, 1, __ATOMIC_ACQ_REL);
    return 0;
}

static void *const core_vt[2 + 8] = { (void *)-16, (void *)&events_ti, (void *)none, (void *)none, (void *)none, (void *)none, (void *)none,
                                      (void *)on_end, (void *)none, (void *)none };
static void *const video_vt[2 + 6] = { (void *)-48, (void *)&events_ti, (void *)none, (void *)none, (void *)none, (void *)none,
                                       (void *)on_ready, (void *)on_ui };
static void *const own_vt[2 + 2] = { (void *)0, (void *)&events_ti, (void *)none, (void *)none };

static uintptr_t base;
static int first(struct dl_phdr_info *info, size_t size, void *data) { (void)size; (void)data; base = info->dlpi_addr; return 1; }

struct step { char text[128]; };
static const char *run_dir;

static int run_step(void *data) {
    const struct step *s = data;
    if (strcmp(s->text, "ready") == 0) test_aal_ready();
    else if (strcmp(s->text, "end") == 0) test_aal_end();
    else if (strncmp(s->text, "req=", 4) == 0) {
        char path[512], tmp[520];
        snprintf(path, sizeof path, "%s/aa.request", run_dir);
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *f = fopen(tmp, "w");
        if (f) { fprintf(f, "%s\n", s->text + 4); fclose(f); rename(tmp, path); }
    }
    return 0;
}

int main(int argc, char **argv) {
    dl_iterate_phdr(first, NULL);
    if (argc == 2 && strcmp(argv[1], "dump") == 0) {
        printf("core %lx video %lx\n", (unsigned long)((uintptr_t)&core_vt[2] - base), (unsigned long)((uintptr_t)&video_vt[2] - base));
        return 0;
    }
    if (argc < 2) { fprintf(stderr, "usage: aal dump | aal <run ms> [<at ms>:<step>]...\n"); return 2; }
    run_dir = getenv("WOC_TEST_RUN");
    const char *view = getenv("WOC_TEST_VIEW"), *reg = getenv("WOC_TEST_REG");
    uint32_t r[8] = { 0 };
    if (!run_dir || !view || !reg || sscanf(reg, "%u %u %u %u %u %u %u %u", &r[0], &r[1], &r[2], &r[3], &r[4], &r[5], &r[6], &r[7]) != 8) {
        fprintf(stderr, "aal: WOC_TEST_RUN, WOC_TEST_VIEW and WOC_TEST_REG\n");
        return 2;
    }
    test_aal_registered(r, r + 4);
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof a.sun_path, "%s", view);
    unlink(view);
    int vfd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (vfd < 0 || bind(vfd, (struct sockaddr *)&a, sizeof a) != 0) { perror("aal: view socket"); return 1; }
    void *aa = NULL;
    if (CinemoCreateAndroidAuto(&aa) != 0 || !aa) { printf("create failed\n"); return 1; }
    struct events *ev = calloc(1, sizeof *ev);
    ev->vt0 = (void *)&own_vt[2];
    ev->core_vt = (void *)&core_vt[2];
    ev->video_vt = (void *)&video_vt[2];
    void *audio = ev;
    /* as aapd's CinemoAndroidAutoEvents does: another base, the core
     * listener, the video listener */
    ((int (*)(void *, void *, void *, void *))(*(void ***)aa)[6])(aa, audio, &ev->core_vt, &ev->video_vt);
    for (int i = 2; i < argc; i++) {
        struct step *s = calloc(1, sizeof *s);
        char *colon = strchr(argv[i], ':');
        if (!s || !colon) return 2;
        snprintf(s->text, sizeof s->text, "%s", colon + 1);
        g_timeout_add((unsigned)atol(argv[i]), run_step, s);
    }
    test_loop_run(atol(argv[1]));
    int in, rel;
    printf("%s", test_aal_log(&in, &rel));
    char b[256];
    ssize_t n;
    while ((n = recv(vfd, b, sizeof b - 1, 0)) > 0) {
        b[n] = 0;
        char *sp = strrchr(b, ' ');
        if (sp) *sp = 0;   /* the time, which varies */
        printf("notice %s\n", b);
    }
    printf("listener end %d ready %d ui %d\ninside %d\nreleases %d\n", ends, readies, uis, in, rel);
    return 0;
}
