// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The program preload_test.sh drives libwocpatch.so's cluster map layouts
 * with: it plays carplay against the Cinemo stand-in (lay_cinemo.c) and the
 * glib stand-in (kf_loop.c), and the render's view notice socket.
 *
 *   layouts <dir> <run ms> [<at ms>:<step>]...
 *
 * <dir> holds the plan's files: run/ (request, carplay.session,
 * carplay.active), view.sock, cat/layouts. Unless the step list starts
 * with `0:nobind`, it binds view.sock first. It makes the ICinemoCarPlay,
 * hands it carplay's callbacks (fnInitialize, fnFinalize and
 * fnSessionStarted counting their calls; fnVideoSetViewArea NULL, as BMW
 * leaves it) and carplay's info: a main display (1920x720, one area) and
 * the cluster (1088x480 at 138x61 mm, one area of that size, safe area
 * 8x368 at 534,72), as Edit 4 has it; then runs the main loop, each step
 * at its time: `ev=<c>` a session event of the stand-in's, `req=<text>`
 * the request (written whole, renamed), `cat=<text>` the catalogue (`\n`
 * for newlines; `cat=-` removes it), `sir` carplay's info again, `bind` and
 * `unbind` the view socket. It prints
 *
 *   ret <SetInitialInfoResponse's result> cb <i> <s> <f> <stand-in's line>
 *   view <each datagram received, `|` between>
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define UUID "dd44b566-fa53-4893-b573-b6344b262958"
#define MAIN_UUID "13997179-6b5c-4b0c-b182-4de0b4b3ff43"

int CinemoCreateCarPlay(void **out);
void test_lay_event(char ev);
void test_lay_got(char *out, size_t cap);
unsigned g_timeout_add(unsigned ms, int (*func)(void *), void *data);
void test_loop_run(long ms);

static char dir[400], sock_path[500];
static int vfd = -1;
static void *obj;
static unsigned char info[0x300] __attribute__((aligned(8)));
static int n_init, n_start, n_final;

static long cb_init(long a) { (void)a; n_init++; return 0; }
static long cb_final(long a) { (void)a; n_final++; return 0; }
static long cb_start(long a) { (void)a; n_start++; return 0; }

static void put32(unsigned char *b, int at, uint32_t v) { memcpy(b + at, &v, 4); }
static void put64(unsigned char *b, int at, uint64_t v) { memcpy(b + at, &v, 8); }

static void bind_view(void) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", sock_path);
    unlink(sock_path);
    vfd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (vfd < 0 || bind(vfd, (struct sockaddr *)&a, sizeof a) != 0) { perror("bind"); exit(2); }
}

static int sir(void) { return ((int (*)(void *, void *))(*(void ***)obj)[22])(obj, info); }

struct step { char text[1024]; };
static int run_step(void *data) {
    const struct step *s = data;
    char path[600], tmp[620];
    if (strncmp(s->text, "ev=", 3) == 0) test_lay_event(s->text[3]);
    else if (strcmp(s->text, "sir") == 0) sir();
    else if (strcmp(s->text, "bind") == 0) bind_view();
    else if (strcmp(s->text, "unbind") == 0) { close(vfd); vfd = -1; unlink(sock_path); }
    else if (strncmp(s->text, "req=", 4) == 0 || strncmp(s->text, "cat=", 4) == 0) {
        int req = s->text[0] == 'r';
        snprintf(path, sizeof path, "%s/%s", dir, req ? "run/request" : "cat/layouts");
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        if (!req && strcmp(s->text + 4, "-") == 0) { unlink(path); return 0; }
        FILE *f = fopen(tmp, "w");
        if (!f) return 0;
        for (const char *c = s->text + 4; *c; c++) {
            if (c[0] == '\\' && c[1] == 'n') { fputc('\n', f); c++; }
            else fputc(*c, f);
        }
        if (req) fputc('\n', f);
        fclose(f);
        rename(tmp, path);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: layouts <dir> <run ms> [<at ms>:<step>]...\n"); return 2; }
    snprintf(dir, sizeof dir, "%s", argv[1]);
    snprintf(sock_path, sizeof sock_path, "%s/view.sock", dir);
    if (!(argc > 3 && strcmp(argv[3], "0:nobind") == 0)) bind_view();
    if (CinemoCreateCarPlay(&obj) != 0 || !obj) { printf("create failed\n"); return 1; }
    /* carplay's callbacks */
    static unsigned char cbs[0xc8] __attribute__((aligned(8)));
    put64(cbs, 0, (uint64_t)(uintptr_t)cb_init);
    put64(cbs, 8, (uint64_t)(uintptr_t)cb_final);
    put64(cbs, 0x10, (uint64_t)(uintptr_t)cb_start);
    ((int (*)(void *, void *, const void *))(*(void ***)obj)[21])(obj, (void *)0x5555, cbs);
    /* carplay's info: two displays */
    static unsigned char disp[2 * 0x70] __attribute__((aligned(8)));
    static unsigned char area_main[0x20], area_cl[0x20];
    static uint32_t safe_cl[5] = { 8, 368, 534, 72, 0 };
    unsigned char *m = disp, *c = disp + 0x70;
    /* each size height, then width, as carplay's info holds it */
    put32(m, 0x18, 720); put32(m, 0x1c, 1920); put32(m, 0x20, 91); put32(m, 0x24, 244);
    put64(m, 0x28, (uint64_t)(uintptr_t)MAIN_UUID);
    put32(area_main, 0, 1920); put32(area_main, 4, 720);
    put64(m, 0x40, (uint64_t)(uintptr_t)area_main); put64(m, 0x48, 1);
    put32(c, 0x18, 480); put32(c, 0x1c, 1088); put32(c, 0x20, 61); put32(c, 0x24, 138);
    put64(c, 0x28, (uint64_t)(uintptr_t)UUID);
    put32(area_cl, 0, 1088); put32(area_cl, 4, 480);
    put64(area_cl, 0x10, (uint64_t)(uintptr_t)safe_cl);
    put64(c, 0x40, (uint64_t)(uintptr_t)area_cl); put64(c, 0x48, 1);
    put64(info, 0x38, (uint64_t)(uintptr_t)disp);
    put64(info, 0x40, 2);
    int ret = sir();
    if (*(void **)(info + 0x38) != disp) { printf("carplay's displays pointer not put back\n"); return 1; }
    for (int i = 3; i < argc; i++) {
        struct step *s = calloc(1, sizeof *s);
        char *colon = strchr(argv[i], ':');
        if (!s || !colon) return 2;
        snprintf(s->text, sizeof s->text, "%s", colon + 1);
        g_timeout_add((unsigned)atol(argv[i]), run_step, s);
    }
    test_loop_run(atol(argv[2]));
    char got[600];
    test_lay_got(got, sizeof got);
    printf("ret %d cb %d %d %d %s\n", ret, n_init, n_start, n_final, got);
    printf("view");
    char b[128];
    ssize_t n;
    int first = 1;
    while (vfd >= 0 && (n = recv(vfd, b, sizeof b - 1, 0)) > 0) {
        b[n] = 0;
        if (strncmp(b, "probe ", 6) == 0) continue;
        char *last = strrchr(b, ' ');
        if (last) *last = 0;            /* the time differs run to run */
        printf("%s%s", first ? " " : "|", b);
        first = 0;
    }
    printf("\n");
    return 0;
}
