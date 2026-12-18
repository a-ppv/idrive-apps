// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* libwocpatch.so: applies waze-on-cluster's carplay or aapd edits to the
 * running process's memory, before the program's own code runs. The file on
 * disk is never written (PATCH.md "In memory").
 *
 * carplay.service and aapd.service load it with LD_PRELOAD only when their
 * boot step armed this start: it wrote /run/woc-preload/<name>.env, which
 * the tool's drop-in names with EnvironmentFile=-, so without that file the
 * service starts as it ships. The env names the plan (WOC_PATCH_PLAN) and
 * the result file (WOC_PATCH_RESULT).
 *
 * The plan is made by the patcher's `plan` (carplay_patch.js,
 * aapd_patch.js), as root, from the binary on disk with the patcher's own
 * locator and checks: the build-id, and one line per edit region with its
 * address, the bytes the build ships there and the bytes to write. This
 * library finds nothing by itself. It applies every edit or none:
 *
 *   - the main program's GNU build-id must be the plan's: any other program
 *     (one the service starts, inheriting LD_PRELOAD) is left alone and
 *     writes no result;
 *   - the plan must be whole (a known version, every line well formed, its
 *     closing line with the edit count) and hold only kinds this library
 *     knows;
 *   - every region must lie in one PT_LOAD of the main program, inside its
 *     file-backed part and outside PT_GNU_RELRO, and read exactly its stock
 *     bytes.
 *
 * A plan may also name files the program reads in place of others
 * (`redirect <from> <to>`: aapd reads the copy of aapd.conf with the
 * cluster geometry in place of /etc/aapd.conf). Once every edit is applied,
 * and only then, each open of `from` for reading, by its exact path, opens
 * `to`: open, open64, openat, openat64, their _FORTIFY_SOURCE forms, fopen,
 * fopen64, freopen and freopen64, which the library exports for that,
 * while `to` exists (an open of `from` goes through as it is otherwise).
 * Every other call, and every call in a process the plan was not applied
 * to, goes to the C library unchanged. The C library's own functions are
 * looked up (dlsym) as the library starts, before the program's code runs;
 * a call another library's constructor makes before that looks its
 * function up then. One the C library lacks ends the process (abort).
 *
 * A plan that cannot be read or parsed names no program: it is reported on
 * stderr only, and the result file is left as it is.
 * Then each page is made writable, the bytes written, the page given its
 * segment's protection back, and every region read back. A code page stays
 * executable while it is written (read, write and execute for that
 * moment): libraries' constructors start threads before this one runs
 * (libdlt's dlt_receiver and dlt_segmented in carplay), and a page they
 * might run must never lose execute. None of them runs the program's own
 * code yet: its constructors and main have not run, and the edits are in
 * that code and its read-only data. A failure before
 * any write changes nothing; one after (an mprotect refused) makes every
 * page writable again, writes the stock bytes back and restores the
 * protections. Only a page that cannot get its protection back ends the
 * process (abort), which boot recovery counts as a crash of an armed
 * start. The result, applied or not and why, goes to WOC_PATCH_RESULT (a
 * file the boot step created for the service's user; never created here) and
 * to stderr, the journal.
 *
 * Once the plan is applied, and only then, the library also passes the
 * phone's route guidance to waze-on-cluster ("The phone's guidance" below),
 * when the env names its socket (WOC_GUIDANCE_SOCKET) and which hook this
 * program takes (WOC_GUIDANCE_HOOK: "cinemo" in carplay, "someip" in aapd).
 * In aapd (a plan that redirects /etc/aapd.conf), it also skips the Android
 * Auto library's own 16 KB receive buffer on each phone connection, which
 * keeps the kernel's receive-buffer autotuning on ("Android Auto's receive
 * buffer" below). In carplay it also asks the phone for a keyframe of the
 * cluster stream when waze-on-cluster's render requests one ("CarPlay's
 * keyframe request" below), and, with a plan's cp-layouts line, gives the
 * phone the cluster map's layouts and switches between them ("CarPlay's
 * cluster map layouts" below). In aapd, a plan with an aa-layouts line also
 * switches the cluster map's layouts ("Android Auto's cluster map layouts"
 * below).
 *
 * A carplay plan may also hold a `cp-view` line: the CarPlay cluster map
 * then takes Maps on cluster's colours and view settings ("The cluster's
 * map colours and view" below); what those hooks rely on in Cinemo's
 * CarPlay library comes from the line (the patcher's cinemo_view_locate.js).
 *
 * Built with the unit's toolchain (gcc 7.5, glibc 2.27): libc, libdl and
 * libpthread. Exports the open functions above, setsockopt, CinemoCreateIAP,
 * CinemoCreateCarPlay, CinemoCreateAndroidAuto and
 * vsomeip_v3::application_impl::send, and nothing else.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define PLAN_MAX (32 * 1024)
#define EDITS_MAX 32
#define BYTES_MAX 128
#define NAME_MAX_ 32
#define ID_MAX 64
#define PAGES_MAX (EDITS_MAX * 2)
#define REDIRECTS_MAX 4
#define PATH_MAX_ 128

struct redirect {
    char from[PATH_MAX_];
    char to[PATH_MAX_];
};

struct edit {
    char name[NAME_MAX_];
    uintptr_t vaddr;
    size_t len;
    unsigned char stock[BYTES_MAX];
    unsigned char patched[BYTES_MAX];
    unsigned char *at;
    int prot;               /* the segment's protection */
};

/* The plan's cp-view line: the cluster view's settings and state files,
 * and what its hooks rely on in Cinemo's CarPlay library ("The cluster's
 * map colours and view" below). */
#define VIEW_FACTS 30
struct view_plan {
    char conf[PATH_MAX_], state[PATH_MAX_];
    unsigned char id[ID_MAX];       /* libNmeCarPlay's GNU build-id */
    size_t id_len;
    uintptr_t f[VIEW_FACTS];        /* cinemo_view_locate.js FACTS, in its order */
};

/* The plan's cp-layouts line: the cluster map layouts' files, the geometry
 * the plan advertises and what the layouts rely on in Cinemo's CarPlay
 * library ("CarPlay's cluster map layouts" below). */
#define LAY_GEOM 8
#define LAY_FACTS 19
struct layouts_plan {
    char catalogue[PATH_MAX_], run[PATH_MAX_], view[PATH_MAX_];
    unsigned char id[ID_MAX];       /* libNmeCarPlay's GNU build-id */
    size_t id_len;
    uint32_t g[LAY_GEOM];           /* w h mmw mmh safew safeh safex safey */
    uint32_t f[LAY_FACTS];          /* cinemo_layouts_locate.js FACTS, in its order */
};

/* An aa-layouts line ("Android Auto's cluster map layouts" below): the
 * catalogue, the run folder, the render's view notice socket, the build-id
 * of Cinemo's Android Auto library, and AAL_NUMS numbers (AG_ the map's
 * geometry, AF_ the facts located in the library and in aapd). */
#define AAL_NUMS 26
enum { AG_SW, AG_SH, AG_UX, AG_UY, AG_UW, AG_UH, AG_FX, AG_FY, AG_FW, AG_FH, AG_CX, AG_CY, AG_CW, AG_CH,
       AF_CALLBACKS, AF_GETDISPLAY, AF_RELEASE, AF_MARGINS, AF_CONTENT, AF_STABLE,
       AF_DISPLAY, AF_CORE, AF_END, AF_VIDEO, AF_READY, AF_UICONFIG };
struct aal_plan {
    char catalogue[PATH_MAX_], run[PATH_MAX_], view[PATH_MAX_];
    unsigned char id[ID_MAX];
    size_t id_len;
    uint32_t n[AAL_NUMS];
};

struct plan {
    unsigned char build_id[ID_MAX];
    size_t build_id_len;
    struct edit edits[EDITS_MAX];
    int n;
    struct redirect redirects[REDIRECTS_MAX];
    int nr;
    struct view_plan view;
    int has_view;
    struct layouts_plan layouts;
    int has_layouts;
    struct aal_plan aal;
    int has_aal;
};

/* The redirects in force: set once, by the constructor, after every edit
 * is applied; read by the open functions of every thread. */
static struct redirect active[REDIRECTS_MAX];
static int nactive;

struct image {
    uintptr_t base;
    const ElfW(Phdr) *phdr;
    int phnum;
    int found;
};

struct page { uintptr_t at; int prot; };

/* One-time constructor workspace, mapped anonymously and unmapped on return
 * so none of it stays resident in the target process's .bss. */
struct scratch {
    char text[PLAN_MAX];
    struct plan plan;
    char why[256];
    struct page pages[PAGES_MAX];
    char status_buf[4096];
    char out[2048];
    char line[512];
};

static void __attribute__((format(printf, 2, 3))) because(struct scratch *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->why, sizeof s->why, fmt, ap);
    va_end(ap);
}

static size_t __attribute__((format(printf, 4, 5))) appendf(char *buf, size_t cap, size_t len, const char *fmt, ...) {
    if (len >= cap - 1) return cap - 1;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf + len, cap - len, fmt, ap);
    va_end(ap);
    if (r < 0) return len;
    if ((size_t)r >= cap - len) return cap - 1;
    return len + (size_t)r;
}

/* The main program is the first object dl_iterate_phdr reports. */
static int first_object(struct dl_phdr_info *info, size_t size, void *data) {
    struct image *img = data;
    (void)size;
    img->base = info->dlpi_addr;
    img->phdr = info->dlpi_phdr;
    img->phnum = info->dlpi_phnum;
    img->found = 1;
    return 1;
}

/* The main program's GNU build-id, from its PT_NOTE segments in memory. */
static int build_id(const struct image *img, const unsigned char **id, size_t *len) {
    for (int i = 0; i < img->phnum; i++) {
        const ElfW(Phdr) *p = &img->phdr[i];
        if (p->p_type != PT_NOTE) continue;
        const unsigned char *at = (const unsigned char *)(img->base + p->p_vaddr), *end = at + p->p_memsz;
        while (at + sizeof(ElfW(Nhdr)) <= end) {
            const ElfW(Nhdr) *nh = (const ElfW(Nhdr) *)at;
            size_t name = (nh->n_namesz + 3) & ~(size_t)3, desc = (nh->n_descsz + 3) & ~(size_t)3;
            const unsigned char *n = at + sizeof *nh, *d = n + name;
            if (d + desc > end) break;
            if (nh->n_type == NT_GNU_BUILD_ID && nh->n_namesz == 4 && memcmp(n, "GNU", 4) == 0) {
                *id = d;
                *len = nh->n_descsz;
                return 0;
            }
            at = d + desc;
        }
    }
    return -1;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* Lowercase hex of exactly 2*max bytes or fewer; returns the byte count, -1 when malformed. */
static long unhex(const char *s, size_t slen, unsigned char *out, size_t max) {
    if (slen == 0 || slen % 2 || slen / 2 > max) return -1;
    for (size_t i = 0; i < slen; i += 2) {
        int hi = hexval((unsigned char)s[i]), lo = hexval((unsigned char)s[i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i / 2] = (unsigned char)(hi << 4 | lo);
    }
    return (long)(slen / 2);
}

/* The next space-separated field of a line, or NULL. */
static const char *field(const char **at, const char *end, size_t *len) {
    const char *s = *at;
    while (s < end && *s == ' ') s++;
    if (s >= end) return NULL;
    const char *e = s;
    while (e < end && *e != ' ') e++;
    *len = (size_t)(e - s);
    *at = e;
    return s;
}

static int is(const char *s, size_t len, const char *word) { return len == strlen(word) && memcmp(s, word, len) == 0; }

static int parse_view(struct view_plan *v, const char *p, const char *nl);
static int parse_layouts(struct layouts_plan *v, const char *p, const char *nl);

/* An aa-layouts line's fields after its kind: 0, or -1 when one is missing,
 * malformed or out of range, or there is one more: the stream even and at
 * most 4096x4096, the UI, the crop (each at least 16x16, even) and the
 * safe area (at least 8x16, inside the UI) inside it; the slots below 256;
 * the display 1 to 7; the listeners' vtables two distinct, aligned
 * addresses. */
static int parse_aal(struct aal_plan *v, const char *p, const char *nl) {
    size_t l[4], more = 0;
    const char *f[4];
    char *dst[3] = { v->catalogue, v->run, v->view };
    for (int i = 0; i < 4; i++) if (!(f[i] = field(&p, nl, &l[i]))) return -1;
    for (int i = 0; i < 3; i++) {
        if (l[i] >= PATH_MAX_ || f[i][0] != '/' || memchr(f[i], 0, l[i])) return -1;
        memcpy(dst[i], f[i], l[i]);
        dst[i][l[i]] = 0;
    }
    long n = unhex(f[3], l[3], v->id, ID_MAX);
    if (n <= 0) return -1;
    v->id_len = (size_t)n;
    for (int i = 0; i < AAL_NUMS; i++) {
        size_t k;
        const char *x = field(&p, nl, &k);
        uint32_t val = 0;
        if (!x || k > 8) return -1;
        for (size_t j = 0; j < k; j++) {
            int h = hexval((unsigned char)x[j]);
            if (h < 0) return -1;
            val = val << 4 | (uint32_t)h;
        }
        v->n[i] = val;
    }
    if (field(&p, nl, &more)) return -1;
    const uint32_t *g = v->n;
    if (g[AG_SW] < 64 || g[AG_SH] < 32 || g[AG_SW] > 4096 || g[AG_SH] > 4096 || (g[AG_SW] | g[AG_SH]) & 1) return -1;
    for (int r = AG_UX; r <= AG_CX; r += 4) {
        if ((uint64_t)g[r] + g[r + 2] > g[AG_SW] || (uint64_t)g[r + 1] + g[r + 3] > g[AG_SH]) return -1;
        if (r != AG_FX && (g[r + 2] < 16 || g[r + 3] < 16 || (g[r] | g[r + 1] | g[r + 2] | g[r + 3]) & 1)) return -1;
    }
    if (g[AG_FW] < 8 || g[AG_FH] < 16 || g[AG_FX] < g[AG_UX] || g[AG_FY] < g[AG_UY] || g[AG_FX] + g[AG_FW] > g[AG_UX] + g[AG_UW] ||
        g[AG_FY] + g[AG_FH] > g[AG_UY] + g[AG_UH]) return -1;
    static const int slots[] = { AF_CALLBACKS, AF_GETDISPLAY, AF_RELEASE, AF_MARGINS, AF_CONTENT, AF_STABLE, AF_END, AF_READY, AF_UICONFIG };
    for (size_t i = 0; i < sizeof slots / sizeof slots[0]; i++) if (g[slots[i]] >= 256) return -1;
    if (g[AF_DISPLAY] < 1 || g[AF_DISPLAY] > 7 || !g[AF_CORE] || !g[AF_VIDEO] || (g[AF_CORE] | g[AF_VIDEO]) & 7 || g[AF_CORE] == g[AF_VIDEO]) return -1;
    return 0;
}

/* The plan (the patcher's plan, "wocplan 1"):
 *   wocplan 1
 *   build-id <hex>
 *   edit <name> <vaddr hex> <stock hex> <patched hex>     (one per region)
 *   redirect <from> <to>                                  (any number up to
 *                                                          REDIRECTS_MAX;
 *                                                          absolute paths)
 *   cp-view <settings> <state> <build-id hex> <fact hex>...
 *                                                         (at most one;
 *                                                          carplay's: parse_view)
 *   cp-layouts <catalogue> <run folder> <view socket> <build-id hex> <hex>...
 *                                                         (at most one;
 *                                                          carplay's:
 *                                                          parse_layouts)
 *   aa-layouts <catalogue> <run> <view> <build-id> <n>... (at most one;
 *                                                          parse_aal)
 *   end <edit count>
 * Any other line, kind or version refuses the plan. */
static int parse_plan(struct scratch *s, const char *text, size_t size) {
    struct plan *pl = &s->plan;
    const char *at = text, *end = text + size;
    int lines = 0, ended = 0;
    memset(pl, 0, sizeof *pl);
    while (at < end) {
        const char *nl = memchr(at, '\n', (size_t)(end - at));
        if (!nl) { because(s, "plan: last line not ended"); return -1; }
        const char *p = at;
        size_t l1 = 0, l2 = 0, l3 = 0, l4 = 0, l5 = 0;
        const char *k = field(&p, nl, &l1);
        at = nl + 1;
        if (ended) { because(s, "plan: lines after its end"); return -1; }
        if (!k) { because(s, "plan: empty line"); return -1; }
        if (lines++ == 0) {
            const char *v = field(&p, nl, &l2);
            if (!is(k, l1, "wocplan") || !v || !is(v, l2, "1") || field(&p, nl, &l3)) { because(s, "plan: not a version 1 plan"); return -1; }
        } else if (is(k, l1, "build-id")) {
            const char *v = field(&p, nl, &l2);
            long n = v ? unhex(v, l2, pl->build_id, ID_MAX) : -1;
            if (n <= 0 || field(&p, nl, &l3)) { because(s, "plan: bad build-id"); return -1; }
            pl->build_id_len = (size_t)n;
        } else if (is(k, l1, "edit")) {
            if (pl->n >= EDITS_MAX) { because(s, "plan: more than %d edits", EDITS_MAX); return -1; }
            struct edit *e = &pl->edits[pl->n];
            const char *nm = field(&p, nl, &l2), *va = field(&p, nl, &l3), *st = field(&p, nl, &l4), *pa = field(&p, nl, &l5);
            size_t l6 = 0;
            if (!nm || !va || !st || !pa || field(&p, nl, &l6) || l2 >= NAME_MAX_) { because(s, "plan: bad edit line %d", lines); return -1; }
            memcpy(e->name, nm, l2);
            uintptr_t v = 0;
            for (size_t i = 0; i < l3; i++) {
                int h = hexval((unsigned char)va[i]);
                if (h < 0 || i >= 2 * sizeof v) { because(s, "plan: bad address on line %d", lines); return -1; }
                v = v << 4 | (uintptr_t)h;
            }
            long ns = unhex(st, l4, e->stock, BYTES_MAX), np = unhex(pa, l5, e->patched, BYTES_MAX);
            if (ns <= 0 || ns != np) { because(s, "plan: bad bytes on line %d", lines); return -1; }
            e->vaddr = v;
            e->len = (size_t)ns;
            pl->n++;
        } else if (is(k, l1, "redirect")) {
            if (pl->nr >= REDIRECTS_MAX) { because(s, "plan: more than %d redirects", REDIRECTS_MAX); return -1; }
            struct redirect *r = &pl->redirects[pl->nr];
            const char *from = field(&p, nl, &l2), *to = field(&p, nl, &l3);
            if (!from || !to || field(&p, nl, &l4) || l2 >= PATH_MAX_ || l3 >= PATH_MAX_ || from[0] != '/' || to[0] != '/' ||
                memchr(from, 0, l2) || memchr(to, 0, l3)) {
                because(s, "plan: bad redirect line %d", lines);
                return -1;
            }
            memcpy(r->from, from, l2);
            memcpy(r->to, to, l3);
            pl->nr++;
        } else if (is(k, l1, "cp-view")) {
            if (pl->has_view) { because(s, "plan: more than one cp-view line"); return -1; }
            if (parse_view(&pl->view, p, nl) < 0) { because(s, "plan: bad cp-view line %d", lines); return -1; }
            pl->has_view = 1;
        } else if (is(k, l1, "cp-layouts")) {
            if (pl->has_layouts) { because(s, "plan: more than one cp-layouts line"); return -1; }
            if (parse_layouts(&pl->layouts, p, nl) < 0) { because(s, "plan: bad cp-layouts line %d", lines); return -1; }
            pl->has_layouts = 1;
        } else if (is(k, l1, "aa-layouts")) {
            if (pl->has_aal || parse_aal(&pl->aal, p, nl) < 0) { because(s, "plan: bad aa-layouts line %d", lines); return -1; }
            pl->has_aal = 1;
        } else if (is(k, l1, "end")) {
            const char *v = field(&p, nl, &l2);
            char num[16];
            if (!v || l2 >= sizeof num || field(&p, nl, &l3)) { because(s, "plan: bad end line"); return -1; }
            memcpy(num, v, l2);
            num[l2] = 0;
            if (strtol(num, NULL, 10) != pl->n) { because(s, "plan: %d edits, its end says %s", pl->n, num); return -1; }
            ended = 1;
        } else {
            because(s, "plan: unknown line kind on line %d", lines);
            return -1;
        }
    }
    if (!ended) { because(s, "plan: no end line (cut short)"); return -1; }
    if (!pl->build_id_len) { because(s, "plan: no build-id"); return -1; }
    if (!pl->n) { because(s, "plan: no edits"); return -1; }
    return 0;
}

static int read_file(const char *path, char *buf, size_t max, size_t *size) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t got = 0;
    for (;;) {
        ssize_t r = read(fd, buf + got, max - got);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { close(fd); return -1; }
        if (r == 0) break;
        got += (size_t)r;
        if (got == max) { close(fd); errno = EFBIG; return -1; }
    }
    close(fd);
    *size = got;
    return 0;
}

static int threads(struct scratch *s) {
    size_t n;
    if (read_file("/proc/self/status", s->status_buf, sizeof s->status_buf - 1, &n) < 0) return -1;
    s->status_buf[n] = 0;
    char *t = strstr(s->status_buf, "\nThreads:");
    return t ? atoi(t + 9) : -1;
}

/* The other threads' names (/proc/self/task/<tid>/comm), for the log. */
static void thread_names(char *out, size_t max) {
    out[0] = 0;
    DIR *d = opendir("/proc/self/task");
    if (!d) return;
    struct dirent *e;
    size_t len = 0;
    while ((e = readdir(d)) && len + 24 < max) {
        if (e->d_name[0] == '.' || atol(e->d_name) == (long)getpid()) continue;
        char path[300], comm[32];
        size_t got = 0;
        snprintf(path, sizeof path, "/proc/self/task/%s/comm", e->d_name);
        if (read_file(path, comm, sizeof comm - 1, &got) < 0) continue;
        while (got && (comm[got - 1] == '\n')) got--;
        comm[got] = 0;
        for (char *c = comm; *c; c++)
            if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) *c = '_';
        len = appendf(out, max, len, "%s%s", len ? "," : "", comm);
    }
    closedir(d);
}

/* Every region inside one file-backed PT_LOAD part, no two overlapping. */
static int place(struct scratch *s, const struct image *img) {
    struct plan *pl = &s->plan;
    for (int i = 0; i < pl->n; i++) {
        struct edit *e = &pl->edits[i];
        if (e->len > UINTPTR_MAX - e->vaddr) { because(s, "%s: address overflow", e->name); return -1; }
        const uintptr_t e_end = e->vaddr + e->len;
        const ElfW(Phdr) *seg = NULL;
        for (int j = 0; j < img->phnum; j++) {
            const ElfW(Phdr) *p = &img->phdr[j];
            if (p->p_type == PT_LOAD && e->vaddr >= p->p_vaddr && e->vaddr - p->p_vaddr <= p->p_filesz &&
                e->len <= p->p_filesz - (e->vaddr - p->p_vaddr)) { seg = p; break; }
        }
        if (!seg) { because(s, "%s: 0x%lx is not in a loaded part of the program", e->name, (unsigned long)e->vaddr); return -1; }
        for (int j = 0; j < img->phnum; j++) {
            const ElfW(Phdr) *p = &img->phdr[j];
            if (p->p_type == PT_GNU_RELRO) {
                const uintptr_t p_end = p->p_memsz <= UINTPTR_MAX - p->p_vaddr ? p->p_vaddr + p->p_memsz : UINTPTR_MAX;
                if (e->vaddr < p_end && p->p_vaddr < e_end) {
                    because(s, "%s: 0x%lx is in the relocated read-only data", e->name, (unsigned long)e->vaddr);
                    return -1;
                }
            }
        }
        e->at = (unsigned char *)(img->base + e->vaddr);
        e->prot = (seg->p_flags & PF_R ? PROT_READ : 0) | (seg->p_flags & PF_W ? PROT_WRITE : 0) | (seg->p_flags & PF_X ? PROT_EXEC : 0);
        for (int k = 0; k < i; k++) {
            const struct edit *o = &pl->edits[k];
            if (e->vaddr < o->vaddr + o->len && o->vaddr < e_end) { because(s, "%s overlaps %s", e->name, o->name); return -1; }
        }
    }
    return 0;
}

static int pages_of(const struct plan *pl, struct page *pages, long psz) {
    int n = 0;
    for (int i = 0; i < pl->n; i++) {
        const struct edit *e = &pl->edits[i];
        uintptr_t first = (uintptr_t)e->at & ~(uintptr_t)(psz - 1), last = ((uintptr_t)e->at + e->len - 1) & ~(uintptr_t)(psz - 1);
        for (uintptr_t pg = first; pg <= last; pg += (uintptr_t)psz) {
            int seen = 0;
            for (int k = 0; k < n; k++) if (pages[k].at == pg) { seen = 1; if (pages[k].prot != e->prot) return -1; }
            if (seen) continue;
            if (n >= PAGES_MAX) return -1;
            pages[n].at = pg;
            pages[n].prot = e->prot;
            n++;
        }
    }
    return n;
}

static void put_stock(const struct plan *pl, int upto) {
    for (int i = 0; i < upto; i++) memcpy(pl->edits[i].at, pl->edits[i].stock, pl->edits[i].len);
}

/* All or nothing. 0 when applied. */
static int apply(struct scratch *s) {
    struct plan *pl = &s->plan;
    struct page *pages = s->pages;
    long psz = sysconf(_SC_PAGESIZE);
    if (psz <= 0) { because(s, "no page size"); return -1; }
    for (int i = 0; i < pl->n; i++) {
        const struct edit *e = &pl->edits[i];
        if (memcmp(e->at, e->stock, e->len) != 0) {
            because(s, "%s at 0x%lx does not read as the plan's stock bytes%s", e->name, (unsigned long)e->vaddr,
                    memcmp(e->at, e->patched, e->len) == 0 ? " (it reads patched: a patched file on disk?)" : "");
            return -1;
        }
    }
    int n = pages_of(pl, pages, psz);
    if (n < 0) { because(s, "edit pages: too many, or one in two segments"); return -1; }
    int opened = 0;
    for (; opened < n; opened++) {
        if (mprotect((void *)pages[opened].at, (size_t)psz, PROT_READ | PROT_WRITE | (pages[opened].prot & PROT_EXEC)) != 0) break;
    }
    if (opened < n) {
        int err = errno;
        for (int k = 0; k < opened; k++)
            if (mprotect((void *)pages[k].at, (size_t)psz, pages[k].prot) != 0) {
                static const char msg[] = "wocpatch: a page could not get its protection back; aborting\n";
                (void)!write(2, msg, sizeof msg - 1);
                abort();
            }
        because(s, "mprotect writable: %s", strerror(err));
        return -1;
    }
    for (int i = 0; i < pl->n; i++) memcpy(pl->edits[i].at, pl->edits[i].patched, pl->edits[i].len);
    const char *bad = NULL;
    for (int i = 0; i < pl->n; i++) if (memcmp(pl->edits[i].at, pl->edits[i].patched, pl->edits[i].len) != 0) { bad = "the written bytes did not read back"; break; }
    if (bad) put_stock(pl, pl->n);
    int failed = 0;
    for (int k = 0; k < n; k++) if (mprotect((void *)pages[k].at, (size_t)psz, pages[k].prot) != 0) failed++;
    if (failed) {
        /* A page kept its writable protection: every page writable again
         * (each was, a moment ago), the stock bytes back, then each page its
         * segment's protection. The program cannot run with a page that does
         * not get it back. */
        static const char msg[] = "wocpatch: a page could not get its protection back; aborting\n";
        for (int k = 0; k < n; k++)
            if (mprotect((void *)pages[k].at, (size_t)psz, PROT_READ | PROT_WRITE | (pages[k].prot & PROT_EXEC)) != 0) {
                (void)!write(2, msg, sizeof msg - 1);
                abort();
            }
        put_stock(pl, pl->n);
        for (int k = 0; k < n; k++)
            if (mprotect((void *)pages[k].at, (size_t)psz, pages[k].prot) != 0) {
                (void)!write(2, msg, sizeof msg - 1);
                abort();
            }
        bad = "mprotect: a page did not take its protection back; the stock bytes are back";
    }
    if (bad) { because(s, "%s", bad); return -1; }
    return 0;
}

static void report(struct scratch *s, int applied) {
    char names[160];
    thread_names(names, sizeof names);
    size_t len = 0;
    len = appendf(s->out, sizeof s->out, len, "{\"v\":1,\"pid\":%ld,\"applied\":%s,\"threads\":%d,\"others\":\"%s\",\"edits\":[",
                  (long)getpid(), applied ? "true" : "false", threads(s), names);
    for (int i = 0; applied && i < s->plan.n && len < sizeof s->out - 64; i++)
        len = appendf(s->out, sizeof s->out, len, "%s\"%s\"", i ? "," : "", s->plan.edits[i].name);
    len = appendf(s->out, sizeof s->out, len, "],\"why\":\"");
    for (const char *c = applied ? "" : s->why; *c && len + 5 < sizeof s->out; c++) {
        if (*c == '"' || *c == '\\') s->out[len++] = '\\';
        s->out[len++] = (unsigned char)*c < 0x20 ? ' ' : *c;
    }
    len = appendf(s->out, sizeof s->out, len, "\"}\n");
    const char *path = getenv("WOC_PATCH_RESULT");
    if (path) {
        int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0) { (void)!write(fd, s->out, len); close(fd); }
    }
    int l = applied ? snprintf(s->line, sizeof s->line, "wocpatch: applied %d edits in memory\n", s->plan.n)
                    : snprintf(s->line, sizeof s->line, "wocpatch: not applied, the program runs as it ships: %s\n", s->why);
    if (l > 0) (void)!write(2, s->line, (size_t)(l < (int)sizeof s->line ? l : (int)sizeof s->line - 1));
}

/* ---- the redirects ------------------------------------------------------ */

/* The file to open in place of `path` for a read: its redirect's target
 * while that exists, else `path` itself. */
static const char *redirected(const char *path, int reading) {
    int n = __atomic_load_n(&nactive, __ATOMIC_ACQUIRE);
    if (!reading || !path) return path;
    for (int i = 0; i < n; i++) {
        if (strcmp(path, active[i].from) != 0) continue;
        int saved = errno, there = access(active[i].to, F_OK) == 0;
        errno = saved;
        return there ? active[i].to : path;
    }
    return path;
}

static int reads(int flags) { return (flags & O_ACCMODE) == O_RDONLY && !(flags & (O_CREAT | O_TRUNC)); }
static int reads_mode(const char *mode) { return mode && mode[0] == 'r' && !strchr(mode, '+'); }
/* open's mode argument: given with O_CREAT or O_TMPFILE only. */
static int wants_mode(int flags) { return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE; }

/* The C library's function `name`, looked up once. */
static void *next(void **slot, const char *name) {
    void *f = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (!f) {
        f = dlsym(RTLD_NEXT, name);
        if (!f) { static const char msg[] = "wocpatch: no next open function; aborting\n"; (void)!write(2, msg, sizeof msg - 1); abort(); }
        __atomic_store_n(slot, f, __ATOMIC_RELEASE);
    }
    return f;
}

/* Each function is defined under its own name with an asm label, which
 * keeps it clear of the C library's _FORTIFY_SOURCE inline of open. */
#define EXPORT __attribute__((visibility("default")))
#define OPEN_LIKE(fn, sym)                                                                     \
    static void *real_##fn;                                                                  \
    EXPORT int fn(const char *path, int flags, ...) __asm__(sym);                              \
    int fn(const char *path, int flags, ...) {                                                 \
        mode_t mode = 0;                                                                       \
        if (wants_mode(flags)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, mode_t); va_end(ap); } \
        return ((int (*)(const char *, int, ...))next(&real_##fn, sym))(redirected(path, reads(flags)), flags, mode); \
    }
#define OPENAT_LIKE(fn, sym)                                                                   \
    static void *real_##fn;                                                                  \
    EXPORT int fn(int dir, const char *path, int flags, ...) __asm__(sym);                     \
    int fn(int dir, const char *path, int flags, ...) {                                        \
        mode_t mode = 0;                                                                       \
        if (wants_mode(flags)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, mode_t); va_end(ap); } \
        return ((int (*)(int, const char *, int, ...))next(&real_##fn, sym))(dir, redirected(path, reads(flags)), flags, mode); \
    }
#define OPEN2_LIKE(fn, sym)                                                                    \
    static void *real_##fn;                                                                  \
    EXPORT int fn(const char *path, int flags) __asm__(sym);                                   \
    int fn(const char *path, int flags) {                                                      \
        return ((int (*)(const char *, int))next(&real_##fn, sym))(redirected(path, reads(flags)), flags); \
    }
#define OPENAT2_LIKE(fn, sym)                                                                  \
    static void *real_##fn;                                                                  \
    EXPORT int fn(int dir, const char *path, int flags) __asm__(sym);                          \
    int fn(int dir, const char *path, int flags) {                                             \
        return ((int (*)(int, const char *, int))next(&real_##fn, sym))(dir, redirected(path, reads(flags)), flags); \
    }
#define FOPEN_LIKE(fn, sym)                                                                    \
    static void *real_##fn;                                                                  \
    EXPORT FILE *fn(const char *path, const char *mode) __asm__(sym);                          \
    FILE *fn(const char *path, const char *mode) {                                             \
        return ((FILE *(*)(const char *, const char *))next(&real_##fn, sym))(redirected(path, reads_mode(mode)), mode); \
    }
#define FREOPEN_LIKE(fn, sym)                                                                  \
    static void *real_##fn;                                                                  \
    EXPORT FILE *fn(const char *path, const char *mode, FILE *f) __asm__(sym);                 \
    FILE *fn(const char *path, const char *mode, FILE *f) {                                    \
        return ((FILE *(*)(const char *, const char *, FILE *))next(&real_##fn, sym))(redirected(path, reads_mode(mode)), mode, f); \
    }

#define INTERPOSERS(X)                                                                         \
    X(OPEN_LIKE, woc_open, "open") X(OPEN_LIKE, woc_open64, "open64")                          \
    X(OPENAT_LIKE, woc_openat, "openat") X(OPENAT_LIKE, woc_openat64, "openat64")              \
    X(OPEN2_LIKE, woc_open_2, "__open_2") X(OPEN2_LIKE, woc_open64_2, "__open64_2")            \
    X(OPENAT2_LIKE, woc_openat_2, "__openat_2") X(OPENAT2_LIKE, woc_openat64_2, "__openat64_2") \
    X(FOPEN_LIKE, woc_fopen, "fopen") X(FOPEN_LIKE, woc_fopen64, "fopen64")                    \
    X(FREOPEN_LIKE, woc_freopen, "freopen") X(FREOPEN_LIKE, woc_freopen64, "freopen64")
#define DEFINE(kind, fn, sym) kind(fn, sym)
INTERPOSERS(DEFINE)

/* ---- Android Auto's receive buffer ------------------------------------- *
 *
 * aapd's Cinemo Android Auto library (libNmeAndroidAuto.so) sets the
 * receive buffer of each phone connection right after accept(), through
 * NmeSockBase::SetRecvBuffer in libNmeBaseClasses, which calls
 * setsockopt(SO_RCVBUF) with the size as given: 16384, built in, in the
 * build iDrive 7 ships (build-id 523deb44...); 65536 or more in the newer
 * build 945c30d1... On the head unit's kernel 16384 fixes the buffer at
 * 32 KB (about 16 KB of window) and turns the kernel's receive-buffer
 * autotuning off for the connection, which carries the phone's video and
 * audio. The phone may send a size of its own later (its connection
 * configuration), which the library sets on the same socket the same way.
 *
 * In aapd, once its plan is applied, the first SO_RCVBUF call of exactly
 * 16384 on a connected TCP socket is skipped (returns 0, the socket keeps
 * autotuning); every later call on that socket, whatever its size, reaches
 * the socket. This relies on the library's own call being the first on
 * each socket. A socket is known by its inode (sockfs numbers each new
 * socket afresh), kept per fd, so a new connection on a reused fd counts
 * as new. An unrelated TCP socket whose first SO_RCVBUF is exactly 16384
 * keeps autotuning too. */
#define RCVBUF_STOCK 16384
/* aapd's hard RLIMIT_NOFILE on the unit: no fd it can open is beyond it.
 * Untouched pages of the table take no memory. */
#define RCVBUF_FDS 4096
#define INO_UNKNOWN ((ino_t)-1)
static int rcvbuf_armed;
static ino_t rcvbuf_seen[RCVBUF_FDS];   /* 0: none seen; INO_UNKNOWN: inode unread */

/* fd's inode when it is a connected TCP socket over IPv4 or IPv6, else 0
 * (INO_UNKNOWN when it is one whose inode could not be read). */
static ino_t connected_tcp(int fd) {
    int type = 0;
    socklen_t tlen = sizeof type;
    struct sockaddr_storage peer;
    socklen_t plen = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &tlen) != 0 || type != SOCK_STREAM) return 0;
    if (getpeername(fd, (struct sockaddr *)&peer, &plen) != 0) return 0;
    if (peer.ss_family != AF_INET && peer.ss_family != AF_INET6) return 0;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_ino == 0 || st.st_ino == INO_UNKNOWN) return INO_UNKNOWN;
    return st.st_ino;
}

static void *real_setsockopt;
EXPORT int woc_setsockopt(int fd, int level, int name, const void *val, socklen_t len) __asm__("setsockopt");
int woc_setsockopt(int fd, int level, int name, const void *val, socklen_t len) {
    if (__atomic_load_n(&rcvbuf_armed, __ATOMIC_ACQUIRE) && level == SOL_SOCKET && name == SO_RCVBUF &&
        val && len == sizeof(int) && fd >= 0 && fd < RCVBUF_FDS) {
        int saved = errno, skip = 0;
        ino_t ino = connected_tcp(fd);
        if (ino) {
            ino_t prev = __atomic_exchange_n(&rcvbuf_seen[fd], ino, __ATOMIC_ACQ_REL);
            if (ino != INO_UNKNOWN && prev != ino && prev != INO_UNKNOWN) {
                int size;
                memcpy(&size, val, sizeof size);
                skip = size == RCVBUF_STOCK;
            }
        }
        errno = saved;
        if (skip) return 0;
    }
    return ((int (*)(int, int, int, const void *, socklen_t))next(&real_setsockopt, "setsockopt"))(fd, level, name, val, len);
}

/* Every one of them looked up now, so no call after this one looks one up
 * (dlsym is not safe in a signal handler or a child of fork). */
#define RESOLVE(kind, fn, sym) next(&real_##fn, sym);
static void resolve_all(void) { INTERPOSERS(RESOLVE) next(&real_setsockopt, "setsockopt"); }

/* ---- the phone's guidance ----------------------------------------------- *
 *
 * Each hook copies what the phone's navigation sent into one datagram, sends
 * it to waze-on-cluster's socket without waiting (dropped when nobody
 * listens or its queue is full) and then calls the program's own function
 * with the same arguments, returning its result. Nothing is changed on the
 * way. A hook that finds anything it does not expect sends nothing.
 *
 * The datagram: "WOCG", version 1, its kind, two bytes 0, then the kind's
 * fields, little-endian; a string a u16 length (at most 255 bytes, cut at a
 * character) and its bytes (guidance_hook.h in the tool reads it).
 *
 * Every read of the SDK's or carplay's memory below goes through
 * safe_copy: an address that cannot be read is an error, not a crash. The
 * objects are taken by what they are, each vtable checked once and the
 * answer kept; one that does not check is left alone, and the program runs
 * as it ships.
 *
 * carplay ("cinemo"). carplay makes its iAP2 session with the Cinemo SDK's
 * CinemoCreateIAP(ICinemoIAP **), which this library exports: it calls the
 * SDK's, and when the session's class implements Cinemo's ICinemoIAP (its
 * RTTI: that interface a public base at offset 0, as libNmeIAP's CinemoIAP
 * has it) and the interface's Open (slot 5, which the SDK exports no name
 * for) is a function of the library that defines that class, points the
 * session at a copy of its vtable in which Open is ours. Open's fourth
 * argument is carplay's configuration, whose pointer at 0x78 is carplay's
 * route guidance: when that object's class implements Cinemo's
 * ICinemoIAPRouteGuidance (as carplay's IapSessionWrapper::
 * RouteGuidanceEvents does) with the interface's 5-slot vtable (its three
 * callbacks and two destructors), Open points it at a copy whose
 * RouteGuidanceUpdate (slot 0) and RouteGuidanceManeuverInformation (slot
 * 1) are ours, then calls the SDK's Open. The vtables are copied whole:
 * every entry from the first to the last that points into a loaded
 * program's code, the session's no more than 256. Each object's own vtable
 * pointer is the only thing written; the SDK's and carplay's vtables stay
 * as they are.
 *
 * The SDK calls the two callbacks with its structs of iAP2's fields, each
 * field a byte saying whether it was sent and its value; their strings and
 * lists live only for the call. Each struct is copied once, up to the last
 * field carplay's own handlers read (at the same offsets in carplay 22.28.3
 * and 23.12.3), and read from the copy; then its strings and lists. A
 * message goes out only when what it holds could be the SDK's: each "sent"
 * byte 0 or 1; each small enum that was sent within iAP2's range
 * (routeGuidanceState 0-6, maneuverState 0-3, display units 0-4,
 * drivingSide and junctionType 0-1); a list's entries readable where it
 * has any; every string readable and valid UTF-8 in its first 255 bytes
 * (cut before a character that does not fit there). One that does not is
 * not sent; the next is looked at the same way. maneuverType and the
 * indices go out as the phone sent them (the tool keeps at most 256
 * manoeuvres and draws a type it has no arrow for as the plain mark), and
 * a list goes out up to its first 64 entries (junction angles 16).
 *
 * aapd ("someip"). aapd passes Android Auto's guidance to the navigation
 * through vsomeip, whose vsomeip_v3::application_impl::send(shared_ptr
 * <message>) (libvsomeip3 3.1.34 and 3.1.37 call it through their vtable,
 * bound by name) this library exports. For each message it asks the service
 * (vsomeip's message_base, as send itself does); a request to
 * ProjectedModeGuiding (0xFB35) setGuidanceState (9), addEventsOnRoute (11)
 * or updateEventsOnRoute (13) goes out with its payload as it is. The first
 * message of each type is checked: its type is vsomeip's message_impl, and
 * its message_base functions are message_base_impl's get_service,
 * get_method and get_interface_version; the payload's type is payload_impl
 * with its get_data and get_length. A type that does not check is passed on
 * untouched from then on. */

#define GUIDE_STR_MAX 255
#define GUIDE_LIST_MAX 64
#define GUIDE_ANGLES_MAX 16
#define GUIDE_BUF 1536
#define GUIDE_PAYLOAD_MAX (60 * 1024)
#define VT_MAX 256
#define VT_CACHE 8
#define PIPES 4
#define PAGE 4096   /* x86-64's */

enum { GUIDE_OFF = 0, GUIDE_CINEMO = 1, GUIDE_SOMEIP = 2 };
enum { GK_CP_UPDATE = 1, GK_CP_MANEUVER = 2, GK_SOMEIP = 3 };

static int guide_mode;   /* set once by the constructor, after the socket */
static int guide_fd = -1;
static struct sockaddr_un guide_addr;
static socklen_t guide_addr_len;

/* Reads that cannot fault: safe_copy copies len bytes (at most PIPE_BUF)
 * from src in this process through a pipe of our own, whose write returns
 * EFAULT for an address that cannot be read (the unit's kernels have no
 * process_vm_readv). A copy takes a pipe no other thread is using, or
 * fails, counted in pipe_misses; it never waits. errno is kept. 0 when every
 * byte was copied. */
static int pipes[PIPES][2];
static int pipe_busy[PIPES];
static int npipes;   /* set once by the constructor */
static int pipe_misses;

static int safe_copy(void *dst, const void *src, size_t len) {
    if (!len) return 0;
    if (len > PIPE_BUF) return -1;
    int saved = errno, r = -1, i = 0;
    while (i < npipes && __atomic_exchange_n(&pipe_busy[i], 1, __ATOMIC_ACQUIRE)) i++;
    if (i < npipes) {
        ssize_t w = write(pipes[i][1], src, len), got = w > 0 ? read(pipes[i][0], dst, (size_t)w) : w;
        r = w == (ssize_t)len && got == w ? 0 : -1;
        if (w <= 0 || got == w) __atomic_store_n(&pipe_busy[i], 0, __ATOMIC_RELEASE);   /* else it holds bytes: kept taken */
    } else {
        __atomic_fetch_add(&pipe_misses, 1, __ATOMIC_RELAXED);
    }
    errno = saved;
    return r;
}

/* The string at src into out (cap bytes, no NUL added): its length, cap
 * when it is longer, -1 when it cannot be read. Read a page at a time, so a
 * short string at the end of a mapping reads. */
static long safe_cstr(char *out, const char *src, size_t cap) {
    size_t got = 0;
    while (got < cap) {
        uintptr_t a = (uintptr_t)src + got;
        size_t n = PAGE - (a & (PAGE - 1));
        if (n > cap - got) n = cap - got;
        if (safe_copy(out + got, (const void *)a, n) < 0) return -1;
        const char *z = memchr(out + got, 0, n);
        if (z) return z - out;
        got += n;
    }
    return (long)cap;
}

/* Whether s holds whole UTF-8 characters only (no overlong form, surrogate
 * or code point past U+10FFFF). */
static int utf8_ok(const unsigned char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = s[i], k, cp, min;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0) k = 1, cp = c & 0x1F, min = 0x80;
        else if ((c & 0xF0) == 0xE0) k = 2, cp = c & 0x0F, min = 0x800;
        else if ((c & 0xF8) == 0xF0) k = 3, cp = c & 0x07, min = 0x10000;
        else return 0;
        if (k >= n - i) return 0;
        for (unsigned j = 1; j <= k; j++) {
            if ((s[i + j] & 0xC0) != 0x80) return 0;
            cp = cp << 6 | (s[i + j] & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += k + 1;
    }
    return 1;
}

/* A string of the SDK's into out (GUIDE_STR_MAX + 1 bytes): its first
 * GUIDE_STR_MAX bytes at most, cut before a character that does not fit;
 * NULL as empty. Its length; -1 when it cannot be read or is not UTF-8. */
static long take_str(char *out, const char *s) {
    if (!s) return 0;
    long n = safe_cstr(out, s, GUIDE_STR_MAX + 1);
    if (n > GUIDE_STR_MAX) {
        n = GUIDE_STR_MAX;
        while (n && ((unsigned char)out[n] & 0xC0) == 0x80) n--;
    }
    return n >= 0 && utf8_ok((const unsigned char *)out, (size_t)n) ? n : -1;
}

struct wbuf { unsigned char *b; size_t n, cap; int bad; };

static void put(struct wbuf *w, const void *p, size_t n) {
    if (w->bad || n > w->cap - w->n) { w->bad = 1; return; }
    memcpy(w->b + w->n, p, n);
    w->n += n;
}
static void put8(struct wbuf *w, unsigned v) { unsigned char c = (unsigned char)v; put(w, &c, 1); }
static void put16(struct wbuf *w, unsigned v) { unsigned char c[2] = { (unsigned char)v, (unsigned char)(v >> 8) }; put(w, c, 2); }
static void put32(struct wbuf *w, uint32_t v) {
    unsigned char c[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };
    put(w, c, 4);
}
static void putstr(struct wbuf *w, const char *s, long n) {
    put16(w, (unsigned)n);
    if (n) put(w, s, (size_t)n);
}
static void head(struct wbuf *w, unsigned kind) { put(w, "WOCG", 4); put8(w, 1); put8(w, kind); put16(w, 0); }

static void send_iov(struct iovec *iov, int n) {
    struct msghdr m;
    memset(&m, 0, sizeof m);
    m.msg_name = &guide_addr;
    m.msg_namelen = guide_addr_len;
    m.msg_iov = iov;
    m.msg_iovlen = (size_t)n;
    int saved = errno;
    (void)sendmsg(guide_fd, &m, MSG_DONTWAIT | MSG_NOSIGNAL);
    errno = saved;
}
static void send_buf(const struct wbuf *w) {
    if (w->bad) return;
    struct iovec iov = { w->b, w->n };
    send_iov(&iov, 1);
}

/* Whether a points into a loaded object's executable segment. */
struct exec_hit { uintptr_t a; int hit; };
static int exec_of(struct dl_phdr_info *info, size_t size, void *data) {
    struct exec_hit *e = data;
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        uintptr_t lo = info->dlpi_addr + p->p_vaddr;
        if (p->p_type == PT_LOAD && (p->p_flags & PF_X) && e->a >= lo && e->a - lo < p->p_memsz) {
            e->hit = 1;
            return 1;
        }
    }
    return 0;
}
static int in_code(const void *a) {
    struct exec_hit e = { (uintptr_t)a, 0 };
    dl_iterate_phdr(exec_of, &e);
    return e.hit;
}
/* The end of the loaded object's readable segment (a PT_LOAD) that holds
 * the address a; 0 when none does. */
struct read_scan { uintptr_t a, end; };
static int segment_of(struct dl_phdr_info *info, size_t size, void *data) {
    struct read_scan *r = data;
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        uintptr_t lo = info->dlpi_addr + p->p_vaddr;
        if (p->p_type == PT_LOAD && (p->p_flags & PF_R) && r->a >= lo && r->a - lo < p->p_memsz) {
            r->end = lo + p->p_memsz;
            return 1;
        }
    }
    return 0;
}
static uintptr_t segment_end(const void *a) {
    struct read_scan r = { (uintptr_t)a, 0 };
    dl_iterate_phdr(segment_of, &r);
    return r.end;
}
/* Whether len bytes from a lie in one loaded object's readable segment. */
static int readable(const void *a, size_t len) {
    uintptr_t end = segment_end(a);
    return end && len <= end - (uintptr_t)a;
}

/* A vtable copy: the program's vtable and ours, each pointing at slot 0. */
struct vt_copy { void **orig, **copy; };
static struct vt_copy vt_cache[VT_CACHE];
static int vt_count;
static int vt_lock;

static void lock(int *l) { while (__atomic_exchange_n(l, 1, __ATOMIC_ACQUIRE)) ; }
static void unlock(int *l) { __atomic_store_n(l, 0, __ATOMIC_RELEASE); }

/* The program's vtable whose copy is vt; NULL if it is not one of ours. */
static void **orig_of(void **vt) {
    int n = __atomic_load_n(&vt_count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) if (vt_cache[i].copy == vt) return vt_cache[i].orig;
    return NULL;
}

/* A copy of vt's n slots (and the two words before slot 0) with slots
 * repl[i] replaced by fns[i]; one per vtable, kept for the process's life.
 * NULL when the cache is full, memory is short or vt cannot be read. The
 * copy is made before vt_lock is taken: only memory work is done under it. */
static void **copy_of(void **vt, int n, const int *repl, void *const *fns, int nrepl) {
    void **got = NULL, **block = malloc((size_t)(n + 2) * sizeof *block);
    if (!block || safe_copy(block, vt - 2, (size_t)(n + 2) * sizeof *block) != 0) {
        free(block);
        return NULL;
    }
    for (int i = 0; i < nrepl; i++) block[2 + repl[i]] = fns[i];
    lock(&vt_lock);
    for (int i = 0; i < vt_count && !got; i++) if (vt_cache[i].orig == vt) got = vt_cache[i].copy;
    if (!got && vt_count < VT_CACHE) {
        vt_cache[vt_count].orig = vt;
        vt_cache[vt_count].copy = block + 2;
        __atomic_store_n(&vt_count, vt_count + 1, __ATOMIC_RELEASE);
        got = block + 2;
        block = NULL;
    }
    unlock(&vt_lock);
    free(block);
    return got;
}

/* How many slots vt has (entries pointing into code, from slot 0, all in
 * the segment that holds it), up to max + 1; -1 when the vtable cannot be
 * read. */
static int slots_of(void **vt, int max) {
    uintptr_t end = segment_end(vt - 2);
    if (!end || end - (uintptr_t)(vt - 2) < 3 * sizeof(void *)) return -1;
    size_t words = (end - (uintptr_t)vt) / sizeof(void *);
    if (words > (size_t)max + 1) words = (size_t)max + 1;
    void *w[VT_MAX + 1];
    if (words > sizeof w / sizeof w[0] || safe_copy(w, vt, words * sizeof(void *)) < 0) return -1;
    int n = 0;
    while ((size_t)n < words && in_code(w[n])) n++;
    return n;
}

/* ---- what an object is: its RTTI ------------------------------------------ */

/* libstdc++'s typeinfo classes for a class with one base and with several,
 * as a typeinfo's first word holds them; NULL in a program without
 * libstdc++. Set once by the constructor. */
static const void *si_type, *vmi_type;

/* A vtable's offset-to-top and typeinfo (its words -2 and -1). */
static int vt_head(void **vt, const void *h[2]) { return safe_copy(h, vt - 2, 2 * sizeof(void *)); }

/* Whether the typeinfo at ti names the class name (mangled: "10ICinemoIAP"). */
static int ti_named(const void *ti, const char *name) {
    const char *w[2];
    char n[128];
    if (!ti || ((uintptr_t)ti & 7) || safe_copy(w, ti, sizeof w) < 0 || !w[1]) return 0;
    long len = safe_cstr(n, w[1], sizeof n - 1);
    if (len < 0 || len >= (long)sizeof n - 1) return 0;
    n[len] = 0;
    return strcmp(n[0] == '*' ? n + 1 : n, name) == 0;
}

/* Whether the class whose typeinfo is at ti is the class name or has it as
 * a public, non-virtual base at offset 0, depth levels down at most: an
 * object of it, by its primary vtable, is then one of name. libstdc++'s
 * typeinfo: a single base's typeinfo at word 2; several bases' count at
 * byte 20 and, from byte 24, each base's typeinfo and its offset << 8 |
 * flags (1 virtual, 2 public). */
static int derives(const void *ti, const char *name, int depth) {
    const void *w[3];
    if (ti_named(ti, name)) return 1;
    if (depth <= 0 || safe_copy(w, ti, sizeof w) < 0) return 0;
    if (si_type && w[0] == si_type) return derives(w[2], name, depth - 1);
    if (!vmi_type || w[0] != vmi_type) return 0;
    uint32_t count;
    if (safe_copy(&count, (const char *)ti + 20, sizeof count) < 0 || count > 32) return 0;
    for (uint32_t i = 0; i < count; i++) {
        const void *b[2];
        if (safe_copy(b, (const char *)ti + 24 + 16 * i, sizeof b) < 0) return 0;
        if ((intptr_t)b[1] == 2 && derives(b[0], name, depth - 1)) return 1;
    }
    return 0;
}

/* Vtables looked at, each with whether it checked; at most VT_CACHE of a
 * kind (past that, a new one does not check). A check that failed while a
 * copy found every pipe taken is not kept: the vtable is looked at again. */
struct vt_type { void **vt; int ok; };
struct vt_types { struct vt_type t[VT_CACHE]; int n; };
static int type_lock;

static int checked(struct vt_types *c, void **vt, void *obj, int (*check)(void **, void *)) {
    int n = __atomic_load_n(&c->n, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) if (c->t[i].vt == vt) return c->t[i].ok;
    if (n >= VT_CACHE) return 0;
    int misses = __atomic_load_n(&pipe_misses, __ATOMIC_RELAXED), ok = check(vt, obj);
    if (!ok && __atomic_load_n(&pipe_misses, __ATOMIC_RELAXED) != misses) return 0;
    lock(&type_lock);
    n = c->n;
    if (n < VT_CACHE) {
        c->t[n].vt = vt;
        c->t[n].ok = ok;
        __atomic_store_n(&c->n, n + 1, __ATOMIC_RELEASE);
    }
    unlock(&type_lock);
    return ok;
}

/* ---- carplay ----------------------------------------------------------- */

/* carplay's iAP2 route guidance (ICinemoIAPRouteGuidance): each callback's
 * struct up to the last field carplay 22.28.3 and 23.12.3 read. */
#define UPDATE_SIZE 0xac
#define MANEUVER_SIZE 0x74
#define AT(s, o, t) (*(const t *)((const unsigned char *)(s) + (o)))
static int flags_ok(const unsigned char *s, const unsigned short *at, int n) {
    for (int i = 0; i < n; i++) if (s[at[i]] > 1) return 0;
    return 1;
}
/* The enum at o, sent when the byte at f says so, at most max then. */
static int in_range(const unsigned char *s, unsigned f, unsigned o, unsigned max) { return !s[f] || s[o] <= max; }

static void send_update(const void *at) {
    static const unsigned short sent[] = { 0x10, 0x12, 0x18, 0x74, 0x80, 0x90, 0xa8 };
    unsigned char s[UPDATE_SIZE] __attribute__((aligned(8)));
    if (!at || ((uintptr_t)at & 7) || safe_copy(s, at, sizeof s) < 0 || !flags_ok(s, sent, (int)(sizeof sent / sizeof sent[0]))) return;
    /* routeGuidanceState 0-6, maneuverState 0-3, display units 0-4 */
    if (!in_range(s, 0x10, 0x11, 6) || !in_range(s, 0x12, 0x13, 3) || !in_range(s, 0x90, 0x91, 4)) return;
    uint64_t count = AT(s, 0x98, uint64_t);   /* routeGuidanceManeuverCurrentList */
    const uint16_t *at_list = AT(s, 0xa0, const uint16_t *);
    uint16_t list[GUIDE_LIST_MAX];
    unsigned n = count < GUIDE_LIST_MAX ? (unsigned)count : GUIDE_LIST_MAX;   /* its first n */
    if (n && (!at_list || safe_copy(list, at_list, n * sizeof *list) < 0)) return;
    char dist[GUIDE_STR_MAX + 1], road[GUIDE_STR_MAX + 1];
    long nd = take_str(dist, s[0x80] ? AT(s, 0x88, const char *) : NULL);   /* the distance's display string */
    long nr = take_str(road, s[0x18] ? AT(s, 0x20, const char *) : NULL);   /* currentRoadName */
    if (nd < 0 || nr < 0) return;
    unsigned char b[GUIDE_BUF];
    struct wbuf w = { b, 0, sizeof b, 0 };
    head(&w, GK_CP_UPDATE);
    unsigned flags = (s[0x10] ? 1u : 0) | (s[0x12] ? 2u : 0) | (s[0x74] ? 4u : 0) | (s[0x80] ? 8u : 0) |
                     (s[0x90] ? 16u : 0) | (s[0x18] ? 32u : 0) | (s[0xa8] ? 64u : 0) | (n ? 128u : 0);
    put16(&w, flags);
    put8(&w, s[0x10] ? s[0x11] : 0);                         /* routeGuidanceState */
    put8(&w, s[0x12] ? s[0x13] : 0);                         /* maneuverState */
    put32(&w, s[0x74] ? AT(s, 0x78, uint32_t) : 0);          /* distanceToNextManeuver */
    put8(&w, s[0x90] ? s[0x91] : 0);                         /* its display units */
    put16(&w, s[0xa8] ? AT(s, 0xaa, uint16_t) : 0);          /* routeGuidanceManeuverCount */
    putstr(&w, dist, nd);
    putstr(&w, road, nr);
    put16(&w, n);
    for (unsigned i = 0; i < n; i++) put16(&w, list[i]);
    send_buf(&w);
}

static void send_maneuver(const void *at) {
    static const unsigned short sent[] = { 0x18, 0x28, 0x30, 0x40, 0x48, 0x58, 0x5a, 0x5c, 0x70 };
    unsigned char s[MANEUVER_SIZE] __attribute__((aligned(8)));
    if (!at || ((uintptr_t)at & 7) || safe_copy(s, at, sizeof s) < 0 || !flags_ok(s, sent, (int)(sizeof sent / sizeof sent[0]))) return;
    /* display units 0-4, drivingSide and junctionType 0-1 */
    if (!in_range(s, 0x58, 0x59, 4) || !in_range(s, 0x5a, 0x5b, 1) || !in_range(s, 0x5c, 0x5d, 1)) return;
    uint64_t count = AT(s, 0x60, uint64_t);   /* junctionElementAngle */
    const int16_t *at_angles = AT(s, 0x68, const int16_t *);
    int16_t angles[GUIDE_ANGLES_MAX];
    unsigned n = count < GUIDE_ANGLES_MAX ? (unsigned)count : GUIDE_ANGLES_MAX;   /* its first n */
    if (n && (!at_angles || safe_copy(angles, at_angles, n * sizeof *angles) < 0)) return;
    char dist[GUIDE_STR_MAX + 1], road[GUIDE_STR_MAX + 1], desc[GUIDE_STR_MAX + 1];
    long nd = take_str(dist, s[0x48] ? AT(s, 0x50, const char *) : NULL);   /* the distance's display string */
    long nr = take_str(road, s[0x30] ? AT(s, 0x38, const char *) : NULL);   /* afterManeuverRoadName */
    long ns = take_str(desc, s[0x18] ? AT(s, 0x20, const char *) : NULL);   /* maneuverDescription */
    if (nd < 0 || nr < 0 || ns < 0) return;
    unsigned char b[GUIDE_BUF];
    struct wbuf w = { b, 0, sizeof b, 0 };
    head(&w, GK_CP_MANEUVER);
    unsigned flags = (s[0x28] ? 1u : 0) | (s[0x30] ? 2u : 0) | (s[0x18] ? 4u : 0) | (s[0x40] ? 8u : 0) |
                     (s[0x48] ? 16u : 0) | (s[0x58] ? 32u : 0) | (s[0x5a] ? 64u : 0) | (s[0x5c] ? 128u : 0) |
                     (s[0x70] ? 256u : 0);
    put16(&w, flags);
    put16(&w, AT(s, 0x10, uint16_t));                                   /* index */
    put8(&w, s[0x28] ? s[0x29] : 0);                                    /* maneuverType */
    put8(&w, s[0x5a] ? s[0x5b] : 0);                                    /* drivingSide */
    put8(&w, s[0x5c] ? s[0x5d] : 0);                                    /* junctionType */
    put16(&w, s[0x70] ? (uint16_t)AT(s, 0x72, int16_t) : 0);            /* junctionElementExitAngle */
    put32(&w, s[0x40] ? AT(s, 0x44, uint32_t) : 0);                     /* distanceBetweenManeuver */
    put8(&w, s[0x58] ? s[0x59] : 0);                                    /* its display units */
    putstr(&w, dist, nd);
    putstr(&w, road, nr);
    putstr(&w, desc, ns);
    put8(&w, n);
    for (unsigned i = 0; i < n; i++) put16(&w, (uint16_t)angles[i]);
    send_buf(&w);
}

typedef long (*cb_fn)(void *, const void *);
static long rg_update(void *self, const void *s) {
    send_update(s);
    return ((cb_fn)orig_of(*(void ***)self)[0])(self, s);
}
static long rg_maneuver(void *self, const void *s) {
    send_maneuver(s);
    return ((cb_fn)orig_of(*(void ***)self)[1])(self, s);
}

/* carplay's route guidance: its class implements ICinemoIAPRouteGuidance,
 * and its vtable is that interface's 5 slots. */
static int route_guidance_ok(void **vt, void *obj) {
    const void *h[2];
    (void)obj;
    return vt_head(vt, h) == 0 && !h[0] && derives(h[1], "23ICinemoIAPRouteGuidance", 4) && slots_of(vt, 6) == 5;
}
/* The session: its class implements ICinemoIAP, and the interface's Open
 * (slot 5) is a function of the library that defines that class. */
static int session_ok(void **vt, void *obj) {
    const void *h[2];
    void *open;
    Dl_info of_open, of_class;
    (void)obj;
    return vt_head(vt, h) == 0 && !h[0] && derives(h[1], "10ICinemoIAP", 4) && slots_of(vt, 6) > 5 &&
           safe_copy(&open, vt + 5, sizeof open) == 0 && dladdr(open, &of_open) && dladdr(h[1], &of_class) &&
           of_open.dli_fbase == of_class.dli_fbase;
}
static struct vt_types rg_types, iap_types;

/* Points carplay's route guidance object at our copy of its vtable. */
static void hook_route_guidance(void *obj) {
    void **vt;
    if (!obj || ((uintptr_t)obj & 7) || safe_copy(&vt, obj, sizeof vt) < 0) return;
    if (!vt || ((uintptr_t)vt & 7) || orig_of(vt) || !checked(&rg_types, vt, obj, route_guidance_ok)) return;
    static const int repl[] = { 0, 1 };
    void *const fns[] = { (void *)rg_update, (void *)rg_maneuver };
    void **copy = copy_of(vt, 5, repl, fns, 2);
    if (copy) __atomic_store_n((void ***)obj, copy, __ATOMIC_RELEASE);
}

typedef long (*open_fn)(void *, long, long, long, long, long);
static long iap_open(void *self, long a1, long a2, long config, long a4, long a5) {
    void **orig = orig_of(*(void ***)self), *rg;
    if (config && !(config & 7) && safe_copy(&rg, (const char *)config + 0x78, sizeof rg) == 0) hook_route_guidance(rg);
    return ((open_fn)orig[5])(self, a1, a2, config, a4, a5);
}

typedef int (*create_fn)(void **);
static void *real_create_iap;
EXPORT int woc_create_iap(void **out) __asm__("CinemoCreateIAP");
int woc_create_iap(void **out) {
    int r = ((create_fn)next(&real_create_iap, "CinemoCreateIAP"))(out);
    if (r != 0 || !out || !*out || __atomic_load_n(&guide_mode, __ATOMIC_ACQUIRE) != GUIDE_CINEMO) return r;
    void *obj = *out, **vt;
    if (((uintptr_t)obj & 7) || safe_copy(&vt, obj, sizeof vt) < 0) return r;
    if (!vt || ((uintptr_t)vt & 7) || orig_of(vt) || !checked(&iap_types, vt, obj, session_ok)) return r;
    int n = slots_of(vt, VT_MAX);
    if (n <= 5 || n > VT_MAX) return r;
    static const int repl[] = { 5 };
    void *const fns[] = { (void *)iap_open };
    void **copy = copy_of(vt, n, repl, fns, 1);
    if (copy) __atomic_store_n((void ***)obj, copy, __ATOMIC_RELEASE);
    return r;
}

/* ---- aapd ---------------------------------------------------------------- */

/* vsomeip's message and payload, by their vtables (vsomeip 3.1's
 * interface): message (virtual base message_base, its offset in the vtable's
 * word -3) slot 2 get_payload; message_base slots 5 get_service, 9
 * get_method, 18 get_interface_version; payload slots 5 get_data (const),
 * 8 get_length. */
static struct vt_types msg_types, payload_types;

static int named(void *fn, const char *suffix) {
    Dl_info info;
    if (!dladdr(fn, &info) || !info.dli_sname) return 0;
    size_t a = strlen(info.dli_sname), b = strlen(suffix);
    return a >= b && strcmp(info.dli_sname + a - b, suffix) == 0;
}
static int type_named(void **vt, const char *name) {
    const void *h[2];
    return vt_head(vt, h) == 0 && ti_named(h[1], name);
}
/* message's message_base vtable, from obj (a message) and its vtable vt. */
static void **base_vt(void *obj, void **vt) { return *(void ***)((char *)obj + ((const intptr_t *)vt)[-3]); }

static int message_ok(void **vt, void *obj) {
    if (!type_named(vt, "N10vsomeip_v312message_implE") || !readable(vt - 3, sizeof(void *)) || slots_of(vt, 3) < 3) return 0;
    void **base = base_vt(obj, vt);
    return base && !((uintptr_t)base & 7) && slots_of(base, 19) >= 19 && named(base[5], "message_base_impl11get_serviceEv") &&
           named(base[9], "message_base_impl10get_methodEv") && named(base[18], "message_base_impl21get_interface_versionEv");
}
static int payload_ok(void **vt, void *obj) {
    (void)obj;
    return type_named(vt, "N10vsomeip_v312payload_implE") && slots_of(vt, 9) >= 9 &&
           named(vt[5], "NK10vsomeip_v312payload_impl8get_dataEv") && named(vt[8], "NK10vsomeip_v312payload_impl10get_lengthEv");
}

/* Drops a std::shared_ptr's reference (libstdc++'s _Sp_counted_base: its
 * use count at 8, weak count at 12; _M_dispose slot 2, _M_destroy 3). */
static void release(void *ctrl) {
    if (!ctrl) return;
    if (__atomic_fetch_sub((int *)((char *)ctrl + 8), 1, __ATOMIC_ACQ_REL) == 1) {
        ((void (*)(void *))(*(void ***)ctrl)[2])(ctrl);
        if (__atomic_fetch_sub((int *)((char *)ctrl + 12), 1, __ATOMIC_ACQ_REL) == 1) ((void (*)(void *))(*(void ***)ctrl)[3])(ctrl);
    }
}

static void see_message(void *msg) {
    if (!msg || ((uintptr_t)msg & 7)) return;
    void **vt = *(void ***)msg;
    if (!vt || ((uintptr_t)vt & 7) || !checked(&msg_types, vt, msg, message_ok)) return;
    char *base = (char *)msg + ((const intptr_t *)vt)[-3];
    void **bvt = *(void ***)base;
    if (((uint16_t (*)(void *))bvt[5])(base) != 0xFB35) return;
    uint16_t method = ((uint16_t (*)(void *))bvt[9])(base);
    if (method != 9 && method != 11 && method != 13) return;
    uint8_t version = ((uint8_t (*)(void *))bvt[18])(base);
    void *sp[2] = { NULL, NULL };   /* the shared_ptr<payload> get_payload returns */
    ((void (*)(void *, void *))vt[2])(sp, msg);
    void **pvt = sp[0] ? *(void ***)sp[0] : NULL;
    if (pvt && !((uintptr_t)pvt & 7) && checked(&payload_types, pvt, sp[0], payload_ok)) {
        const unsigned char *data = ((const unsigned char *(*)(void *))pvt[5])(sp[0]);
        uint32_t len = ((uint32_t (*)(void *))pvt[8])(sp[0]);
        if ((data || !len) && len <= GUIDE_PAYLOAD_MAX) {
            unsigned char b[16];
            struct wbuf w = { b, 0, sizeof b, 0 };
            head(&w, GK_SOMEIP);
            put16(&w, method);
            put8(&w, version);
            put8(&w, 0);
            put32(&w, len);
            struct iovec iov[2] = { { b, w.n }, { (void *)data, len } };
            if (!w.bad) send_iov(iov, len ? 2 : 1);
        }
    }
    release(sp[1]);
}

typedef void (*send_fn)(void *, void *);
static void *real_send;
#define SEND_SYM "_ZN10vsomeip_v316application_impl4sendESt10shared_ptrINS_7messageEE"
EXPORT void woc_someip_send(void *self, void *message) __asm__(SEND_SYM);
void woc_someip_send(void *self, void *message) {
    if (__atomic_load_n(&guide_mode, __ATOMIC_ACQUIRE) == GUIDE_SOMEIP && message) see_message(*(void **)message);
    ((send_fn)next(&real_send, SEND_SYM))(self, message);
}

/* The hook the env names, once the plan is applied: its socket and pipes
 * made, the functions it calls looked up, then switched on. Silent when not
 * asked. */
static void guidance_init(void) {
    const char *path = getenv("WOC_GUIDANCE_SOCKET"), *hook = getenv("WOC_GUIDANCE_HOOK");
    if (!path || !hook) return;
    int mode = strcmp(hook, "cinemo") == 0 ? GUIDE_CINEMO : strcmp(hook, "someip") == 0 ? GUIDE_SOMEIP : GUIDE_OFF;
    size_t len = strlen(path);
    const char *why = NULL;
    if (mode == GUIDE_OFF) why = "WOC_GUIDANCE_HOOK names no hook";
    else if (path[0] != '/' || len >= sizeof guide_addr.sun_path) why = "WOC_GUIDANCE_SOCKET is not an absolute path that fits";
    else if (mode == GUIDE_CINEMO && !dlsym(RTLD_NEXT, "CinemoCreateIAP")) why = "no CinemoCreateIAP in this program";
    else if (mode == GUIDE_SOMEIP && !dlsym(RTLD_NEXT, SEND_SYM)) why = "no vsomeip application_impl::send in this program";
    if (!why) {
        guide_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (guide_fd < 0) why = "no socket";
    }
    if (!why) {
        char a = 1, b = 0;
        while (npipes < PIPES && pipe2(pipes[npipes], O_CLOEXEC | O_NONBLOCK) == 0) npipes++;
        if (!npipes || safe_copy(&b, &a, 1) < 0 || b != 1) why = "no pipe to read through";
    }
    void **si = dlsym(RTLD_DEFAULT, "_ZTVN10__cxxabiv120__si_class_type_infoE");
    void **vmi = dlsym(RTLD_DEFAULT, "_ZTVN10__cxxabiv121__vmi_class_type_infoE");
    si_type = si ? si + 2 : NULL;
    vmi_type = vmi ? vmi + 2 : NULL;
    char line[200];
    int l = why ? snprintf(line, sizeof line, "wocpatch: no guidance hook: %s\n", why)
                : snprintf(line, sizeof line, "wocpatch: guidance hook %s to %s\n", hook, path);
    if (l > 0) (void)!write(2, line, (size_t)(l < (int)sizeof line ? l : (int)sizeof line - 1));
    if (why) return;
    guide_addr.sun_family = AF_UNIX;
    memcpy(guide_addr.sun_path, path, len + 1);
    guide_addr_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
    __atomic_store_n(&guide_mode, mode, __ATOMIC_RELEASE);
}

/* ---- CarPlay's keyframe request ----------------------------------------- *
 *
 * (PATCH.md "Keyframe cadence".) The phone sends SPS, PPS and an IDR only
 * when its cluster stream starts; carplay asks it for a keyframe once, in
 * requestStream. While waze-on-cluster's render has no picture to decode on
 * that stream, it writes a request (keyframe_ask.h in the tool) to the file
 * `request` in KF_DIR (WOC_KEYFRAME_DIR in the tests), and this library, in
 * carplay, asks the phone through Cinemo's own ICinemoCarPlay:
 *
 *   - carplay makes its ICinemoCarPlay with the Cinemo SDK's
 *     CinemoCreateCarPlay(ICinemoCarPlay **), bound by name, which this
 *     library exports: it calls the SDK's and, when the object's class is
 *     CinemoCarPlay with ICinemoCarPlay a public base at offset 0 (its
 *     RTTI), finds ForceKeyframe and ShowUI among its vtable's slots by the
 *     log text each function loads, "[0x%p]->ForceKeyframe(...)" and
 *     "[0x%p]->ShowUI(...)" (any argument list of up to KF_ARGS
 *     characters: Cinemo's builds differ there), each one string found
 *     once in the library that defines the class: within KF_SCAN bytes of
 *     the slots' functions in that library, exactly one rip-relative lea
 *     loads the text, and its slot is the one whose function starts
 *     nearest before it (one slot only). It then points the object at a
 *     copy of its vtable whose two slots are ours: each keeps what carplay
 *     passes (ShowUI's URL and uuid, ForceKeyframe's uuid; carplay's
 *     requestStream calls both for the cluster display when it starts the
 *     stream) and calls Cinemo's with the same arguments, returning its
 *     result. A slot is called by this library only after carplay itself
 *     called it with a uuid;
 *   - the request's folder is watched (inotify) from glib's default main
 *     context, which carplay's Qt iterates on carplay's main thread (the
 *     first callback checks it runs there, or stops). A folder that is not
 *     there, or goes away, is looked for again every KF_RETRY_MS;
 *   - each request (`request` renamed into place or written and closed),
 *     on carplay's main thread: "keyframe <seq>" calls
 *     ForceKeyframe(<uuid>); "showui <seq>" calls ShowUI(<url>, <uuid>),
 *     then ForceKeyframe(<uuid>), with the uuid and URL carplay last gave
 *     the cluster display (a uuid: 36 characters, hex digits and four
 *     dashes). ForceKeyframe goes at most once every KF_FORCE_MS and
 *     ShowUI once every KF_SHOWUI_MS, whatever the requests; nothing is
 *     called before carplay first starts the cluster stream. A result
 *     other than 0 is said on stderr and changes nothing (carplay's own
 *     calls throw it; ours never do).
 *
 * What does not check is said once on stderr, and nothing is asked: an
 * object that is not as above keeps its vtable; where the watch cannot be
 * set up or glib's main context runs on another thread, the object's two
 * slots still only pass carplay's calls on. */

#define KF_DIR "/run/waze-on-cluster/keyframe"
#define KF_NAME "request"
#define KF_SCAN 0x100
#define KF_STR 256
#define KF_FORCE_MS 1500
#define KF_SHOWUI_MS 30000
#define KF_RETRY_MS 2000
#define KF_IO_IN 1     /* glib's G_IO_IN, G_IO_ERR, G_IO_HUP */
#define KF_IO_ERR 8
#define KF_IO_HUP 16

/* The log texts' starts; each text is one string: the start, at most
 * KF_ARGS characters of an argument list, ")". */
static const char kf_force_text[] = "[0x%p]->ForceKeyframe(";
static const char kf_show_text[] = "[0x%p]->ShowUI(";
#define KF_ARGS 16

typedef int (*kf_gio_fn)(void *, int, void *);
typedef int (*kf_gsrc_fn)(void *);
typedef int (*kf_force_fn)(void *, const char *);
typedef int (*kf_show_fn)(void *, const char *, const char *);

static int kf_on;                 /* set once by the constructor */
static char kf_dir[PATH_MAX_];
static void *(*kf_g_chan)(int);
static unsigned (*kf_g_watch)(void *, int, kf_gio_fn, void *);
static unsigned (*kf_g_timeout)(unsigned, kf_gsrc_fn, void *);
static int kf_force = -1, kf_show = -1;   /* the slots, set by kf_obj_ok */
/* the layouts' (below), which kf_obj_ok and cp_hook share */
static int lay_on;                /* set once by the constructor */
static void __attribute__((format(printf, 1, 2))) lay_off_once(const char *fmt, ...);
static int lay_take(void);
static void lay_hooked(void *obj);
static int lay_sir_call(void *self, void *info);
static int lay_cb_call(void *self, void *ctx, const void *cb);
static const char *kf_why = "";
static struct vt_types kf_types;
static void *kf_obj;              /* the ICinemoCarPlay hooked */
static int kf_watching, said_kf_obj, said_kf_copy;
/* carplay's main thread only: */
static int kf_fd = -1, kf_wd = -1, kf_retrying, kf_main, kf_forced, kf_shown, kf_last_r, said_kf_none, said_kf_text;
static long kf_force_at, kf_show_at;
static unsigned kf_calls;

/* Under kf_lock: the URL and uuid of carplay's last ShowUI, the uuid of its
 * last ForceKeyframe and the URL of a ShowUI to that uuid before it. */
static int kf_lock;
static char kf_show_url[KF_STR], kf_show_uuid[KF_STR], kf_uuid[KF_STR], kf_url[KF_STR];

/* One line on stderr: "wocpatch: <what>: " and the text. errno is kept. */
static void vsay(const char *what, const char *fmt, va_list ap) {
    char line[400];
    const int l = snprintf(line, sizeof line, "wocpatch: %s: ", what);
    const size_t cap = sizeof line - (size_t)l - 1;   /* one byte kept for the newline */
    int m = vsnprintf(line + l, cap, fmt, ap);
    if (m < 0) return;
    size_t n = (size_t)l + ((size_t)m < cap ? (size_t)m : cap - 1);
    line[n++] = '\n';
    int saved = errno;
    (void)!write(2, line, n);
    errno = saved;
}
static void __attribute__((format(printf, 1, 2))) kf_say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsay("keyframe", fmt, ap);
    va_end(ap);
}

static long kf_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* A string carplay passes into out (KF_STR bytes): printable ASCII with no
 * space, 1 to KF_STR - 1 bytes. 0 when it is one. */
static int kf_take(char *out, const char *s) {
    char b[KF_STR];
    long n = s ? safe_cstr(b, s, sizeof b) : -1;
    if (n <= 0 || n >= (long)sizeof b) return -1;
    for (long i = 0; i < n; i++) if (b[i] < 0x21 || b[i] > 0x7e) return -1;
    memcpy(out, b, (size_t)n);
    out[n] = 0;
    return 0;
}

/* Whether s (from kf_take) is a uuid: 8-4-4-4-12 hex digits. */
static int kf_uuid_shaped(const char *s) {
    for (int i = 0; i < 36; i++) {
        int dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? s[i] != '-' : hexval((unsigned char)(s[i] | 0x20)) < 0) return 0;
    }
    return s[36] == 0;
}

/* ICinemoCarPlay's ShowUI and ForceKeyframe, as carplay calls them. */
static int kf_show_call(void *self, const char *url, const char *uuid) {
    char u[KF_STR], id[KF_STR];
    if (kf_take(u, url) == 0 && kf_take(id, uuid) == 0 && kf_uuid_shaped(id)) {
        lock(&kf_lock);
        memcpy(kf_show_url, u, sizeof u);
        memcpy(kf_show_uuid, id, sizeof id);
        unlock(&kf_lock);
    }
    return ((kf_show_fn)orig_of(*(void ***)self)[kf_show])(self, url, uuid);
}
static int kf_force_call(void *self, const char *uuid) {
    char id[KF_STR];
    if (kf_take(id, uuid) == 0 && kf_uuid_shaped(id)) {
        lock(&kf_lock);
        memcpy(kf_uuid, id, sizeof id);
        if (strcmp(kf_show_uuid, id) == 0) memcpy(kf_url, kf_show_url, sizeof kf_url);
        else kf_url[0] = 0;
        unlock(&kf_lock);
    }
    return ((kf_force_fn)orig_of(*(void ***)self)[kf_force])(self, uuid);
}

/* The loaded object holding the address a: its load address and program
 * headers (phdr NULL when none holds it). */
struct kf_lib { uintptr_t a, base; const ElfW(Phdr) *phdr; int phnum; };
static int kf_lib_of(struct dl_phdr_info *info, size_t size, void *data) {
    struct kf_lib *k = data;
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        uintptr_t lo = info->dlpi_addr + p->p_vaddr;
        if (p->p_type == PT_LOAD && k->a >= lo && k->a - lo < p->p_memsz) {
            k->base = info->dlpi_addr;
            k->phdr = info->dlpi_phdr;
            k->phnum = info->dlpi_phnum;
            return 1;
        }
    }
    return 0;
}
/* Whether a lies in an executable segment of lib. */
static int kf_in_code(const struct kf_lib *lib, const void *a) {
    for (int i = 0; i < lib->phnum; i++) {
        const ElfW(Phdr) *p = &lib->phdr[i];
        uintptr_t lo = lib->base + p->p_vaddr;
        if (p->p_type == PT_LOAD && (p->p_flags & PF_X) && (uintptr_t)a >= lo && (uintptr_t)a - lo < p->p_filesz) return 1;
    }
    return 0;
}
/* Whether the string at s (before end) is start, then at most KF_ARGS
 * printable characters other than ')', then ")" and its NUL. */
static int kf_log_text(const char *s, const char *end, const char *start, size_t len) {
    if ((size_t)(end - s) < len || memcmp(s, start, len) != 0) return 0;
    for (const char *c = s + len; c < end && c <= s + len + KF_ARGS; c++) {
        if (*c == ')') return c + 1 < end && c[1] == 0;
        if (*c < 0x20 || *c > 0x7e) return 0;
    }
    return 0;
}
/* The address of the log text with the start text (len bytes, no NUL) in
 * lib's readable segments, a whole string (a NUL before it), when there is
 * one; 0 when there is none or more than one. */
static uintptr_t kf_text_in(const struct kf_lib *lib, const char *text, size_t len) {
    uintptr_t at = 0;
    int n = 0;
    for (int i = 0; i < lib->phnum; i++) {
        const ElfW(Phdr) *p = &lib->phdr[i];
        if (p->p_type != PT_LOAD || !(p->p_flags & PF_R)) continue;
        const char *seg = (const char *)(lib->base + p->p_vaddr), *s = seg, *end = seg + p->p_filesz, *hit;
        while (s < end && (hit = memmem(s, (size_t)(end - s), text, len))) {
            if (hit > seg && hit[-1] == 0 && kf_log_text(hit, end, text, len)) {
                at = (uintptr_t)hit;
                n++;
            }
            s = hit + 1;
        }
    }
    return n == 1 ? at : 0;
}
/* The instructions loading text (lea r64,[rip+disp32]) in the first
 * KF_SCAN bytes from fn, inside its segment: how many, the address of the
 * last in *at; -1 when the bytes cannot be read. */
static int kf_loads(const void *fn, uintptr_t text, uintptr_t *at) {
    unsigned char b[KF_SCAN];
    uintptr_t end = segment_end(fn);
    size_t n = sizeof b;
    if (!end || end <= (uintptr_t)fn) return -1;
    if (end - (uintptr_t)fn < n) n = end - (uintptr_t)fn;
    if (safe_copy(b, fn, n) < 0) return -1;
    int hits = 0;
    for (size_t i = 0; i + 7 <= n; i++) {
        if ((b[i] != 0x48 && b[i] != 0x4c) || b[i + 1] != 0x8d || (b[i + 2] & 0xc7) != 0x05) continue;
        int32_t d;
        memcpy(&d, b + i + 3, sizeof d);
        if ((uintptr_t)fn + i + 7 + (uintptr_t)(intptr_t)d == text) { *at = (uintptr_t)fn + i; hits++; }
    }
    return hits;
}

/* The one lea loading text from the first KF_SCAN bytes of the n slot
 * functions s (those in lib's code) belongs to the slot whose function
 * starts nearest before it: that slot, or -1 when no lea or more than one
 * does, or two slots share that function; -2 when code cannot be read. */
static int kf_slot_of(void *const *s, int n, const struct kf_lib *lib, uintptr_t text) {
    uintptr_t at = 0, a = 0;
    int slot = -1;
    for (int i = 0; i < n; i++) {
        if (!kf_in_code(lib, s[i])) continue;
        int k = kf_loads(s[i], text, &a);
        if (k < 0) return -2;
        if (k > 1 || (k && at && a != at)) return -1;
        if (k) at = a;
    }
    if (!at) return -1;
    for (int i = 0; i < n; i++)
        if (kf_in_code(lib, s[i]) && (uintptr_t)s[i] <= at && (slot < 0 || (uintptr_t)s[i] > (uintptr_t)s[slot])) slot = i;
    for (int i = 0; slot >= 0 && i < n; i++)
        if (i != slot && s[i] == s[slot]) return -1;
    return slot;
}

/* The slots the layouts take ("CarPlay's cluster map layouts" below), each
 * found as kf_slot_of finds ForceKeyframe's, by its log text; -1 where not
 * found. Set by kf_obj_ok. */
static const char lay_sir_text[] = "[0x%p]->SetInitialInfoResponse(";
static const char lay_cb_text[] = "[0x%p]->SetCallbacks(";
static const char lay_uva_text[] = "[0x%p]->UpdateViewArea(";
static int lay_slot_sir = -1, lay_slot_cb = -1, lay_slot_uva = -1;
static const char *lay_slot_why = "";
static struct kf_lib cp_lib;      /* the library of the object's class */

/* The slot loading the log text `text` (len bytes) once, in lib, among the n
 * slots s: its index, or -1, or -2 when code cannot be read. */
static int cp_slot(void *const *s, int n, const struct kf_lib *lib, const char *text, size_t len) {
    uintptr_t t = kf_text_in(lib, text, len);
    return t ? kf_slot_of(s, n, lib, t) : -1;
}

/* The object: its class CinemoCarPlay, an ICinemoCarPlay at offset 0; then
 * one slot each loading ForceKeyframe's and ShowUI's log text (the keyframe
 * request's, when it is on), and SetInitialInfoResponse's, SetCallbacks' and
 * UpdateViewArea's (the layouts', when they are on). It checks when the
 * slots of at least one of the two are found. */
static int kf_obj_ok(void **vt, void *obj) {
    const void *h[2];
    void *s[VT_MAX];
    struct kf_lib lib = { 0, 0, NULL, 0 };
    (void)obj;
    if (vt_head(vt, h) != 0 || h[0] || !ti_named(h[1], "13CinemoCarPlay") || !derives(h[1], "14ICinemoCarPlay", 4)) {
        kf_why = lay_slot_why = "its class is not CinemoCarPlay with ICinemoCarPlay at offset 0";
        return 0;
    }
    int n = slots_of(vt, VT_MAX);
    if (n <= 0 || n > VT_MAX || safe_copy(s, vt, (size_t)n * sizeof *s) < 0) { kf_why = lay_slot_why = "its vtable cannot be read"; return 0; }
    lib.a = (uintptr_t)h[1];
    dl_iterate_phdr(kf_lib_of, &lib);
    if (!lib.phdr) { kf_why = lay_slot_why = "its class is in no loaded object"; return 0; }
    cp_lib = lib;
    int kf_ok = 0, lay_ok = 0;
    if (__atomic_load_n(&kf_on, __ATOMIC_ACQUIRE)) {
        uintptr_t ft = kf_text_in(&lib, kf_force_text, sizeof kf_force_text - 1);
        uintptr_t st = kf_text_in(&lib, kf_show_text, sizeof kf_show_text - 1);
        int force = ft ? kf_slot_of(s, n, &lib, ft) : -1, show = st ? kf_slot_of(s, n, &lib, st) : -1;
        if (!ft || !st) kf_why = "its library does not hold ForceKeyframe's and ShowUI's log texts once each";
        else if (force == -2 || show == -2) kf_why = "a slot's code cannot be read";
        else if (force < 0 || show < 0 || force == show) kf_why = "not one slot each for ForceKeyframe and ShowUI";
        else { kf_force = force; kf_show = show; kf_ok = 1; }
    }
    if (__atomic_load_n(&lay_on, __ATOMIC_ACQUIRE)) {
        int sir = cp_slot(s, n, &lib, lay_sir_text, sizeof lay_sir_text - 1);
        int cb = cp_slot(s, n, &lib, lay_cb_text, sizeof lay_cb_text - 1);
        int uva = cp_slot(s, n, &lib, lay_uva_text, sizeof lay_uva_text - 1);
        if (sir < 0 || cb < 0 || uva < 0 || sir == cb || sir == uva || cb == uva)
            lay_slot_why = "not one slot each for SetInitialInfoResponse, SetCallbacks and UpdateViewArea";
        else if ((kf_ok && (sir == kf_force || sir == kf_show || cb == kf_force || cb == kf_show || uva == kf_force || uva == kf_show)))
            lay_slot_why = "a layouts slot is also the keyframe request's";
        else { lay_slot_sir = sir; lay_slot_cb = cb; lay_slot_uva = uva; lay_ok = 1; }
    }
    return kf_ok || lay_ok;
}

/* A request, on carplay's main thread. */
static void kf_request(void) {
    char path[PATH_MAX_ + sizeof KF_NAME + 1], text[64], uuid[KF_STR], url[KF_STR];
    size_t len;
    snprintf(path, sizeof path, "%s/%s", kf_dir, KF_NAME);
    if (read_file(path, text, sizeof text - 1, &len) < 0) return;   /* replaced again: the next event reads it */
    text[len] = 0;
    int showui = strncmp(text, "showui ", 7) == 0;
    if (!showui && strncmp(text, "keyframe ", 9) != 0) {
        if (!said_kf_text) kf_say("a request that is neither keyframe nor showui: nothing asked");
        said_kf_text = 1;
        return;
    }
    unsigned long seq = strtoul(text + (showui ? 7 : 9), NULL, 10);
    void *obj = __atomic_load_n(&kf_obj, __ATOMIC_ACQUIRE), **vt = NULL;
    void **orig = obj && safe_copy(&vt, obj, sizeof vt) == 0 ? orig_of(vt) : NULL;   /* still our copy */
    lock(&kf_lock);
    memcpy(uuid, kf_uuid, sizeof uuid);
    memcpy(url, kf_url, sizeof url);
    unlock(&kf_lock);
    if (!orig || !uuid[0]) {
        if (!said_kf_none) kf_say("request %lu: carplay has not started the cluster stream: nothing asked", seq);
        said_kf_none = 1;
        return;
    }
    said_kf_none = 0;
    long now = kf_now();
    if (showui && url[0] && (!kf_shown || now - kf_show_at >= KF_SHOWUI_MS)) {
        int r = ((kf_show_fn)orig[kf_show])(obj, url, uuid);
        kf_shown = 1;
        kf_show_at = now;
        kf_say("request %lu: ShowUI(\"%s\", \"%s\") returned 0x%x", seq, url, uuid, (unsigned)r);
    }
    if (kf_forced && now - kf_force_at < KF_FORCE_MS) return;
    int r = ((kf_force_fn)orig[kf_force])(obj, uuid);
    kf_forced = 1;
    kf_force_at = now;
    kf_calls++;
    if (kf_calls <= 3 || r != kf_last_r || kf_calls % 20 == 0)
        kf_say("request %lu: ForceKeyframe(\"%s\") returned 0x%x (%u calls)", seq, uuid, (unsigned)r, kf_calls);
    kf_last_r = r;
}

static int kf_add(void) {
    kf_wd = inotify_add_watch(kf_fd, kf_dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_ONLYDIR);
    return kf_wd;
}
static int kf_retry(void *data) {
    (void)data;
    if (kf_add() < 0) return 1;
    kf_retrying = 0;
    kf_say("watching %s", kf_dir);
    return 0;
}
static int kf_io(void *chan, int cond, void *data) {
    char buf[2048] __attribute__((aligned(8)));
    int hit = 0, gone = 0;
    (void)chan;
    (void)data;
    if (!kf_main) {
        long tid = syscall(SYS_gettid);
        if (tid != (long)getpid()) {
            kf_say("glib's main context runs on thread %ld, not carplay's main thread: off", tid);
            return 0;
        }
        kf_main = 1;
    }
    for (;;) {
        ssize_t n = read(kf_fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (ssize_t i = 0; i + (ssize_t)sizeof(struct inotify_event) <= n;) {
            const struct inotify_event *e = (const struct inotify_event *)(buf + i);
            if (e->wd == kf_wd && (e->mask & IN_IGNORED)) gone = 1;
            else if (e->wd == kf_wd && (e->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) && e->len && strcmp(e->name, KF_NAME) == 0) hit = 1;
            i += (ssize_t)(sizeof *e + e->len);
        }
    }
    if (hit) kf_request();
    if (gone) {
        kf_wd = -1;
        if (!kf_retrying) {
            kf_retrying = 1;
            if (!kf_g_timeout(KF_RETRY_MS, kf_retry, NULL)) kf_retrying = 0;
        }
    }
    return !(cond & (KF_IO_ERR | KF_IO_HUP));
}

/* The watch, once an object is hooked. */
static void kf_watch_start(void) {
    if (__atomic_exchange_n(&kf_watching, 1, __ATOMIC_ACQ_REL)) return;
    kf_fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    void *chan = kf_fd >= 0 ? kf_g_chan(kf_fd) : NULL;
    if (!chan || !kf_g_watch(chan, KF_IO_IN | KF_IO_ERR | KF_IO_HUP, kf_io, NULL)) {
        kf_say("glib took no watch of %s: off", kf_dir);
        if (kf_fd >= 0) close(kf_fd);
        kf_fd = -1;
        return;
    }
    if (kf_add() >= 0) {
        kf_say("on: ForceKeyframe slot %d, ShowUI slot %d; watching %s", kf_force, kf_show, kf_dir);
        return;
    }
    kf_say("on: ForceKeyframe slot %d, ShowUI slot %d; %s is not there (%s), looked for every %d s", kf_force, kf_show, kf_dir,
           strerror(errno), KF_RETRY_MS / 1000);
    kf_retrying = 1;
    if (!kf_g_timeout(KF_RETRY_MS, kf_retry, NULL)) kf_retrying = 0;
}

/* ---- CarPlay's cluster map layouts ---------------------------------------- *
 *
 * (PATCH.md "CarPlay's cluster map layouts".) A carplay plan with a
 * cp-layouts line gives the phone the cluster map's layouts as view areas of
 * one 1920x720 cluster stream, and switches between them live. What it
 * relies on in Cinemo's CarPlay library (libNmeCarPlay) comes from the line
 * (the patcher's cinemo_layouts_locate.js, from the library on disk, in the
 * order of its FACTS); none of it is used unless the library loaded is the
 * build the line names (GNU build-id). The slots are found as the keyframe
 * request finds its own, by their log texts, in the one copy of the
 * object's vtable both take.
 *
 *   - SetInitialInfoResponse(info) (carplay's, at its start and whenever it
 *     reconfigures; carplay keeps the info it hands over): when the layouts
 *     are on, the session callbacks below are hooked and the render's view
 *     notice socket takes a datagram ("probe <ms>", the gate: an older
 *     render has none), it finds the cluster display among the info's
 *     displays: the one display with exactly the geometry the plan
 *     advertises (pixel and physical size, each held as height then width,
 *     one area of that size at (0,0)
 *     with the plan's safe area, no adjacent areas), the uuid carplay last
 *     started the cluster stream with where it has. It hands Cinemo a copy
 *     of the displays whose cluster entry has the layouts' areas (the
 *     built-ins, then the catalogue's when it is in use), the first initial,
 *     every other one adjacent, a pixel size of 1920x720 and a physical size
 *     at the same pixel pitch: the info's displays pointer points at the
 *     copy for the call (Cinemo copies everything during it) and is put
 *     back. When Cinemo returns an error, carplay's info goes to Cinemo
 *     again as it is, and its result is what carplay gets. Anything that does
 *     not check hands Cinemo carplay's info as it is. Each call writes
 *     <run>/carplay.session (whole, by rename): the areas and the layouts
 *     each holds, or "off <why>";
 *   - SetCallbacks(context, callbacks): Cinemo gets a copy of carplay's
 *     callbacks whose fnInitialize, fnFinalize and fnSessionStarted are
 *     ours (each writes one byte to a pipe the main loop reads and calls
 *     carplay's) and whose fnVideoSetViewArea is ours (BMW leaves it NULL;
 *     a non-NULL one is called after ours): for the cluster's uuid it sends
 *     the render "view <w> <h> <x> <y> <monotonic ms>" (non-blocking,
 *     dropped on failure) and writes a byte to the pipe; nothing else on
 *     Cinemo's threads;
 *   - from glib's default main context, on carplay's main thread (the first
 *     callback checks it): each "select <seq> <index>" written to
 *     <run>/request calls UpdateViewArea(<cluster uuid>, 0, index, <every
 *     other index>) and writes "active <seq> <index> <result>" to
 *     <run>/carplay.active (-1: not called, no such area). A result of 0xd
 *     (no session) is tried once more when a session starts. With no
 *     session, the areas are handed Cinemo again (carplay's last info) when
 *     what is wanted changes: the catalogue file, the gate, or a refusal
 *     (Cinemo still busy, 0xd, as it calls fnFinalize before it sets the
 *     session's state back: again every LAY_BUSY_MS, LAY_BUSY_TRIES times at
 *     most). carplay handing Cinemo its info during a session keeps the
 *     session's areas;
 *   - a refusal: a session that ends within LAY_SHORT_MS of its start with
 *     no cluster view notice, twice within LAY_WINDOW_MS. Refused with the
 *     catalogue's layouts, the next sessions get the built-ins only until the
 *     catalogue changes; refused with the built-ins only, carplay's own one
 *     area for the rest of carplay's run. Cinemo refusing the areas does the
 *     same at once. Nothing is retried in a loop.
 *
 * The catalogue (patchd's): "woclayouts 1", "gen <16 hex>", lines "layout
 * <owner>/<name> <w> <h> <safe w> <safe h> <safe x> <safe y>", "end"; a
 * file missing or not whole means the built-ins alone (gen "builtin").
 * Layouts are sorted by id, those of one geometry share an area, at most
 * LAY_MAX areas in all (the rest left out, said). */

enum { LF_DISPLAYS, LF_NDISPLAYS, LF_DSTRIDE, LF_UUID, LF_PX, LF_MM, LF_AREAS, LF_NAREAS, LF_ASTRIDE, LF_ASAFE, LF_ATRANS, LF_INIT, LF_ADJ,
       LF_NADJ, LF_CBSIZE, LF_CBINIT, LF_CBFINAL, LF_CBSTARTED, LF_CBVIEW };
enum { LG_W, LG_H, LG_MMW, LG_MMH, LG_SW, LG_SH, LG_SX, LG_SY };

#define LAY_MAX 2000            /* areas the phone is given at most (iOS connects with 2000) */
#define LAY_LINES 8192          /* catalogue lines read at most */
#define LAY_FILE_MAX (1024 * 1024)
#define LAY_DISPLAYS_MAX 8
#define LAY_CB_MAX 0x400
#define LAY_PANEL_W 1920
#define LAY_PANEL_H 720
#define LAY_SHORT_MS 30000
#define LAY_WINDOW_MS 120000
#define LAY_RETRY_MS 2000
#define LAY_BUSY_MS 250
#define LAY_BUSY_TRIES 20
#define LAY_ID_MAX 100        /* an id: 63 + 1 + 32 characters and its NUL */

typedef int (*lay_sir_fn)(void *, void *);
typedef int (*lay_cbs_fn)(void *, void *, const void *);
typedef int (*lay_uva_fn)(void *, const char *, unsigned, unsigned, const uint32_t *, size_t);
typedef long (*lay_fn6)(long, long, long, long, long, long);

static struct layouts_plan lp;            /* set once by the constructor */
static void *lay_obj;                     /* the ICinemoCarPlay hooked */
static int lay_ev[2] = { -1, -1 };        /* the callbacks' events, to the main loop */
static int lay_view_fd = -1;
static struct sockaddr_un lay_view_addr;
static socklen_t lay_view_len;
static int said_lay_off;
/* carplay's callbacks (atomic), and the copy Cinemo gets */
static lay_fn6 lay_o_init, lay_o_final, lay_o_started, lay_o_view;
static unsigned char lay_cbs[LAY_CB_MAX] __attribute__((aligned(16)));
static int lay_cb_hooked;
/* under lay_lock: the cluster's uuid while its areas are declared */
static int lay_lock;
static char lay_uuid[KF_STR];

/* carplay's main thread only: */
struct lay_area { uint32_t w, h, sw, sh, sx, sy; char *ids; };
static struct lay_area *lay_tab;          /* the areas declared */
static int lay_n;                         /* how many; 0: carplay's own */
static int lay_kind;                      /* 0 carplay's own, 1 built-ins, 2 the catalogue's */
static char lay_gen[24];                  /* the catalogue gen declared */
static char lay_refused_gen[24];          /* a catalogue the phone refused */
static int lay_builtins_refused, lay_cinemo_refused;
static void *lay_info, *lay_self;         /* carplay's last info and object */
static int lay_ino = -1, lay_wd_run = -1, lay_wd_view = -1, lay_wd_cat = -1, lay_retrying, lay_main, lay_main_bad;
static int lay_session, lay_saw;
static long lay_t0, lay_refused_at;
static int lay_refusals;
static int lay_pending;
static unsigned long lay_pend_seq;
static unsigned lay_pend_index;
static unsigned lay_calls;
static int lay_last_r, said_lay_write;

static void __attribute__((format(printf, 1, 2))) lay_say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsay("layouts", fmt, ap);
    va_end(ap);
}

/* A cp-layouts line's fields after its kind: 0, or -1 when one is missing,
 * malformed or out of range, or there is one more. The structs' fields lie
 * inside them, at their types' alignment, below 4 KiB. */
static int parse_layouts(struct layouts_plan *v, const char *p, const char *nl) {
    size_t l[4], more = 0;
    const char *f[4];
    char *dst[3] = { v->catalogue, v->run, v->view };
    for (int i = 0; i < 4; i++) if (!(f[i] = field(&p, nl, &l[i]))) return -1;
    for (int i = 0; i < 3; i++) {
        if (l[i] >= PATH_MAX_ || f[i][0] != '/' || memchr(f[i], 0, l[i])) return -1;
        memcpy(dst[i], f[i], l[i]);
        dst[i][l[i]] = 0;
    }
    long n = unhex(f[3], l[3], v->id, ID_MAX);
    if (n <= 0) return -1;
    v->id_len = (size_t)n;
    for (int i = 0; i < LAY_GEOM + LAY_FACTS; i++) {
        size_t k;
        const char *x = field(&p, nl, &k);
        uint32_t val = 0;
        if (!x || k > 8) return -1;
        for (size_t j = 0; j < k; j++) {
            int h = hexval((unsigned char)x[j]);
            if (h < 0) return -1;
            val = val << 4 | (uint32_t)h;
        }
        if (i < LAY_GEOM) v->g[i] = val; else v->f[i - LAY_GEOM] = val;
    }
    if (field(&p, nl, &more)) return -1;
    const uint32_t *g = v->g, *t = v->f;
    if (g[LG_W] < 16 || g[LG_W] > LAY_PANEL_W || g[LG_H] < 16 || g[LG_H] > 1080 || (g[LG_W] | g[LG_H]) & 1 || !g[LG_MMW] || !g[LG_MMH] ||
        g[LG_MMW] > 1000 || g[LG_MMH] > 1000 || g[LG_SW] < 8 || g[LG_SH] < 16 || g[LG_SX] + g[LG_SW] > g[LG_W] || g[LG_SY] + g[LG_SH] > g[LG_H])
        return -1;
    static const int a8[] = { LF_DISPLAYS, LF_NDISPLAYS, LF_DSTRIDE, LF_UUID, LF_AREAS, LF_NAREAS, LF_ASTRIDE, LF_ASAFE, LF_ADJ, LF_NADJ, LF_CBSIZE,
                              LF_CBINIT, LF_CBFINAL, LF_CBSTARTED, LF_CBVIEW };
    for (size_t i = 0; i < sizeof a8 / sizeof a8[0]; i++) if (t[a8[i]] & 7 || t[a8[i]] >= 0x1000) return -1;
    if ((t[LF_PX] | t[LF_MM] | t[LF_INIT]) & 3) return -1;
    uint32_t d = t[LF_DSTRIDE];
    if (d < 0x20 || t[LF_UUID] + 8 > d || t[LF_PX] + 8 > d || t[LF_MM] + 8 > d || t[LF_AREAS] + 8 > d || t[LF_NAREAS] + 8 > d ||
        t[LF_INIT] + 4 > d || t[LF_ADJ] + 8 > d || t[LF_NADJ] + 8 > d) return -1;
    if (t[LF_ASTRIDE] < 0x18 || t[LF_ASTRIDE] > 0x100 || t[LF_ASAFE] < 16 || t[LF_ASAFE] + 8 > t[LF_ASTRIDE] || t[LF_ATRANS] < 16 ||
        t[LF_ATRANS] >= t[LF_ASTRIDE] || (t[LF_ATRANS] >= t[LF_ASAFE] && t[LF_ATRANS] < t[LF_ASAFE] + 8)) return -1;
    if (t[LF_CBSIZE] > LAY_CB_MAX || t[LF_CBINIT] >= t[LF_CBSIZE] || t[LF_CBFINAL] >= t[LF_CBSIZE] || t[LF_CBSTARTED] >= t[LF_CBSIZE] ||
        t[LF_CBVIEW] >= t[LF_CBSIZE]) return -1;
    return 0;
}

/* Writes text to <run>/<name> whole, by rename (0644). */
static void lay_write(const char *name, const char *text, size_t len) {
    char path[PATH_MAX_ + 32], tmp[PATH_MAX_ + 40];
    snprintf(path, sizeof path, "%s/%s", lp.run, name);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int saved = errno, fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644), ok = 0;
    if (fd >= 0) {
        size_t at = 0;
        while (at < len) {
            ssize_t w = write(fd, text + at, len - at);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) break;
            at += (size_t)w;
        }
        ok = at == len && fchmod(fd, 0644) == 0;
        ok = close(fd) == 0 && ok && rename(tmp, path) == 0;
        if (!ok) unlink(tmp);
    }
    if (!ok && !said_lay_write) { said_lay_write = 1; lay_say("%s cannot be written (%s)", path, strerror(errno)); }
    if (ok) said_lay_write = 0;
    errno = saved;
}

/* The session file: the areas declared, or off and why. */
static void lay_session_file(const char *why) {
    if (!lay_n) {
        char t[300];
        int l = snprintf(t, sizeof t, "woclayoutsession 1\noff %s\nend\n", why);
        if (l > 0) lay_write("carplay.session", t, (size_t)(l < (int)sizeof t ? l : (int)sizeof t - 1));
        return;
    }
    size_t cap = 64, len = 0;
    for (int i = 0; i < lay_n; i++) cap += 96 + strlen(lay_tab[i].ids);
    char *t = malloc(cap);
    if (!t) return;
    len = appendf(t, cap, len, "woclayoutsession 1\ngen %s\n", lay_kind == 2 ? lay_gen : "builtin");
    for (int i = 0; i < lay_n; i++) {
        const struct lay_area *a = &lay_tab[i];
        len = appendf(t, cap, len, "area %d %u %u 0 0 %u %u %u %u %s\n", i, a->w, a->h, a->sw, a->sh, a->sx, a->sy, a->ids);
    }
    len = appendf(t, cap, len, "end\n");
    lay_write("carplay.session", t, len);
    free(t);
}

static void lay_free(struct lay_area *t, int n) {
    for (int i = 0; t && i < n; i++) free(t[i].ids);
    free(t);
}

/* Said once on stderr and in the session file: the layouts are off for
 * the rest of carplay's run, which keeps its one area. */
static void lay_off_once(const char *fmt, ...) {
    char why[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, sizeof why, fmt, ap);
    va_end(ap);
    for (char *c = why; *c; c++) if (*c == '\n') *c = ' ';
    __atomic_store_n(&lay_on, 0, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&said_lay_off, 1, __ATOMIC_ACQ_REL)) return;
    lay_say("off: %s%s", why, lay_n ? " (the areas declared stay until carplay hands Cinemo its info again)" : "");
    if (!lay_n) lay_session_file(why);
}

/* ---- the catalogue -------------------------------------------------------- */

struct lay_entry { char id[LAY_ID_MAX]; uint32_t w, h, sw, sh, sx, sy; };

static int lay_entry_cmp(const void *a, const void *b) { return strcmp(((const struct lay_entry *)a)->id, ((const struct lay_entry *)b)->id); }

/* An id: <owner>/<name>, owner 1-63 of [A-Za-z0-9._-], name
 * ^[a-z0-9][a-z0-9_-]{0,31}$; not one of the built-ins. */
static int lay_id_ok(const char *s, size_t len) {
    const char *slash = memchr(s, '/', len);
    if (!slash || slash == s || slash - s > 63) return 0;
    for (const char *c = s; c < slash; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '_' || *c == '-')) return 0;
    size_t nl = len - (size_t)(slash - s) - 1;
    if (nl < 1 || nl > 32 || !((slash[1] >= 'a' && slash[1] <= 'z') || (slash[1] >= '0' && slash[1] <= '9'))) return 0;
    for (const char *c = slash + 1; c < s + len; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) return 0;
    return !(len == 7 && memcmp(s, "woc/map", 7) == 0) && !(len == 9 && memcmp(s, "woc/panel", 9) == 0);
}

/* A decimal of at most 5 digits: its value, or -1. */
static long lay_num(const char *s, size_t len) {
    long v = 0;
    if (!len || len > 5) return -1;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

/* The catalogue's layouts into *out (malloc'd, sorted by id), their count
 * in *n and its gen; 0, or -1 with why (the built-ins alone then). */
static int lay_catalogue(struct lay_entry **out, int *n, char *gen, size_t gcap, char *why, size_t wcap) {
    struct stat st;
    *out = NULL;
    *n = 0;
    int fd = open(lp.catalogue, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { snprintf(why, wcap, "no catalogue (%s)", strerror(errno)); return -1; }
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > LAY_FILE_MAX) { close(fd); snprintf(why, wcap, "the catalogue is empty or too large"); return -1; }
    char *text = malloc((size_t)st.st_size + 1);
    size_t got = 0;
    while (text && got < (size_t)st.st_size) {
        ssize_t r = read(fd, text + got, (size_t)st.st_size - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (!text || got != (size_t)st.st_size) { free(text); snprintf(why, wcap, "the catalogue cannot be read"); return -1; }
    struct lay_entry *e = calloc(LAY_LINES, sizeof *e);
    const char *at = text, *end = text + got;
    int line = 0, ended = 0, k = 0, bad = 0;
    gen[0] = 0;
    while (e && at < end && !bad) {
        const char *nl = memchr(at, '\n', (size_t)(end - at)), *p = at;
        size_t l0 = 0, l1 = 0, lx = 0;
        if (!nl) { bad = 1; snprintf(why, wcap, "the catalogue's last line is not ended"); break; }
        at = nl + 1;
        const char *kind = field(&p, nl, &l0), *a1 = field(&p, nl, &l1);
        if (ended || !kind) { bad = 1; snprintf(why, wcap, "the catalogue: line %d", line + 1); break; }
        if (line++ == 0) {
            if (!is(kind, l0, "woclayouts") || !a1 || !is(a1, l1, "1") || field(&p, nl, &lx)) { bad = 1; snprintf(why, wcap, "not a version 1 catalogue"); }
        } else if (is(kind, l0, "gen")) {
            if (gen[0] || !a1 || l1 != 16 || field(&p, nl, &lx) || l1 >= gcap) { bad = 1; snprintf(why, wcap, "the catalogue's gen"); break; }
            for (size_t i = 0; i < l1; i++) if (hexval((unsigned char)a1[i]) < 0) bad = 1;
            if (bad) { snprintf(why, wcap, "the catalogue's gen"); break; }
            memcpy(gen, a1, l1);
            gen[l1] = 0;
        } else if (is(kind, l0, "layout")) {
            long v[6];
            for (int i = 0; i < 6; i++) { size_t lv; const char *f = field(&p, nl, &lv); v[i] = f ? lay_num(f, lv) : -1; }
            if (!a1 || !lay_id_ok(a1, l1) || l1 >= LAY_ID_MAX || field(&p, nl, &lx) || v[0] < 64 || v[0] > LAY_PANEL_W || v[1] < 32 ||
                v[1] > LAY_PANEL_H || (v[0] | v[1]) & 1 || v[2] < 8 || v[3] < 16 || v[4] < 0 || v[5] < 0 || v[4] + v[2] > v[0] || v[5] + v[3] > v[1]) {
                bad = 1;
                snprintf(why, wcap, "the catalogue's line %d is not a layout", line);
                break;
            }
            if (k >= LAY_LINES) { bad = 1; snprintf(why, wcap, "the catalogue has more than %d layouts", LAY_LINES); break; }
            memcpy(e[k].id, a1, l1);
            e[k].id[l1] = 0;
            e[k].w = (uint32_t)v[0]; e[k].h = (uint32_t)v[1]; e[k].sw = (uint32_t)v[2]; e[k].sh = (uint32_t)v[3];
            e[k].sx = (uint32_t)v[4]; e[k].sy = (uint32_t)v[5];
            k++;
        } else if (is(kind, l0, "end")) {
            if (a1) { bad = 1; snprintf(why, wcap, "the catalogue's end"); break; }
            ended = 1;
        } else {
            bad = 1;
            snprintf(why, wcap, "the catalogue's line %d", line);
        }
    }
    free(text);
    if (!e) { snprintf(why, wcap, "no memory for the catalogue"); return -1; }
    if (!bad && (!ended || !gen[0])) { bad = 1; snprintf(why, wcap, "the catalogue is cut short"); }
    qsort(e, (size_t)k, sizeof *e, lay_entry_cmp);
    for (int i = 1; !bad && i < k; i++) if (strcmp(e[i].id, e[i - 1].id) == 0) { bad = 1; snprintf(why, wcap, "the catalogue holds %s twice", e[i].id); }
    if (bad) { free(e); return -1; }
    *out = e;
    *n = k;
    return 0;
}

/* The areas wanted (malloc'd, *n of them; the built-ins first) and their
 * kind (1 built-ins, 2 the catalogue's), with the catalogue's gen. */
static struct lay_area *lay_build(int *n, int *kind, char *gen, size_t gcap) {
    const uint32_t *g = lp.g;
    struct lay_entry *e = NULL;
    int ne = 0;
    char why[160] = "";
    *kind = 1;
    gen[0] = 0;
    if (!lay_builtins_refused && lay_catalogue(&e, &ne, gen, gcap, why, sizeof why) == 0 && strcmp(gen, lay_refused_gen) != 0) *kind = 2;
    else if (why[0]) { static char said[160]; if (strcmp(said, why) != 0) { snprintf(said, sizeof said, "%s", why); lay_say("%s: the built-in layouts alone", why); } }
    struct lay_area *t = calloc((size_t)(*kind == 2 ? ne : 0) + 2, sizeof *t);
    if (!t) { free(e); return NULL; }
    t[0] = (struct lay_area){ g[LG_W], g[LG_H], g[LG_SW], g[LG_SH], g[LG_SX], g[LG_SY], strdup("woc/map") };
    t[1] = (struct lay_area){ LAY_PANEL_W, LAY_PANEL_H, LAY_PANEL_W, LAY_PANEL_H, 0, 0, strdup("woc/panel") };
    int k = 2, dropped = 0;
    for (int i = 0; *kind == 2 && i < ne; i++) {
        int j = 0;
        for (; j < k; j++) {
            const struct lay_area *a = &t[j];
            if (a->w == e[i].w && a->h == e[i].h && a->sw == e[i].sw && a->sh == e[i].sh && a->sx == e[i].sx && a->sy == e[i].sy) break;
        }
        if (j == k && k >= LAY_MAX) { dropped++; continue; }
        if (j == k) { t[k] = (struct lay_area){ e[i].w, e[i].h, e[i].sw, e[i].sh, e[i].sx, e[i].sy, strdup(e[i].id) }; k++; continue; }
        size_t l = strlen(t[j].ids) + strlen(e[i].id) + 2;
        char *ids = t[j].ids ? malloc(l) : NULL;
        if (ids) { snprintf(ids, l, "%s,%s", t[j].ids, e[i].id); free(t[j].ids); t[j].ids = ids; }
    }
    free(e);
    for (int i = 0; i < k; i++) if (!t[i].ids) { lay_free(t, k); return NULL; }
    if (dropped) lay_say("the catalogue %s: %d layouts left out, %d areas at most", gen, dropped, LAY_MAX);
    *n = k;
    return t;
}

/* The areas declared, copied (carplay handing Cinemo its info again while a
 * session runs keeps the session's areas). */
static struct lay_area *lay_copy(int *n, int *kind, char *gen, size_t gcap) {
    struct lay_area *t = calloc((size_t)lay_n, sizeof *t);
    for (int i = 0; t && i < lay_n; i++) {
        t[i] = lay_tab[i];
        if (!(t[i].ids = strdup(lay_tab[i].ids))) { lay_free(t, i); return NULL; }
    }
    *n = lay_n;
    *kind = lay_kind;
    snprintf(gen, gcap, "%s", lay_gen);
    return t;
}

/* ---- the cluster display ---------------------------------------------------- */

static uint32_t lay_u32(const unsigned char *b, uint32_t at) { uint32_t v; memcpy(&v, b + at, sizeof v); return v; }
static uint64_t lay_u64(const unsigned char *b, uint32_t at) { uint64_t v; memcpy(&v, b + at, sizeof v); return v; }
static void lay_put32(unsigned char *b, uint32_t at, uint32_t v) { memcpy(b + at, &v, sizeof v); }
static void lay_put64(unsigned char *b, uint32_t at, uint64_t v) { memcpy(b + at, &v, sizeof v); }

/* The info's displays copied into *out (malloc'd, *n of them) and the
 * cluster's index and uuid (KF_STR); 0, or -1 with why. */
static int lay_cluster(void *info, unsigned char **out, int *n, int *at, char *uuid, char *why, size_t wcap) {
    const uint32_t *f = lp.f, *g = lp.g;
    unsigned char head[0x100];
    uint64_t dp, dn;
    *out = NULL;
    if (!info || ((uintptr_t)info & 7) || safe_copy(&dp, (char *)info + f[LF_DISPLAYS], 8) < 0 || safe_copy(&dn, (char *)info + f[LF_NDISPLAYS], 8) < 0) {
        snprintf(why, wcap, "carplay's info cannot be read");
        return -1;
    }
    if (!dp || (dp & 7) || dn < 1 || dn > LAY_DISPLAYS_MAX) { snprintf(why, wcap, "carplay's info has %lu displays", (unsigned long)dn); return -1; }
    size_t size = (size_t)dn * f[LF_DSTRIDE];
    unsigned char *d = malloc(size);
    if (!d) { snprintf(why, wcap, "no memory"); return -1; }
    for (size_t o = 0; o < size; o += 256) {
        size_t k = size - o < 256 ? size - o : 256;
        if (safe_copy(d + o, (const char *)(uintptr_t)dp + o, k) < 0) { free(d); snprintf(why, wcap, "carplay's displays cannot be read"); return -1; }
    }
    char want[KF_STR];
    lock(&kf_lock);
    memcpy(want, kf_uuid, sizeof want);
    unlock(&kf_lock);
    int hit = -1, hits = 0;
    char seen[LAY_DISPLAYS_MAX][160];
    for (int i = 0; i < (int)dn; i++) {
        unsigned char *e = d + (size_t)i * f[LF_DSTRIDE];
        uint64_t ap = lay_u64(e, f[LF_AREAS]), an = lay_u64(e, f[LF_NAREAS]), jn = lay_u64(e, f[LF_NADJ]), sp = 0;
        uint32_t sa[4] = { 0, 0, 0, 0 };
        char u[KF_STR] = "-";
        int area = an == 1 && ap && !(ap & 7) && f[LF_ASTRIDE] <= sizeof head && safe_copy(head, (const void *)(uintptr_t)ap, f[LF_ASTRIDE]) == 0;
        if (area) sp = lay_u64(head, f[LF_ASAFE]);
        int safe = area && sp && !(sp & 3) && safe_copy(sa, (const void *)(uintptr_t)sp, sizeof sa) == 0;
        int named = kf_take(u, (const char *)(uintptr_t)lay_u64(e, f[LF_UUID])) == 0 && kf_uuid_shaped(u);
        snprintf(seen[i], sizeof seen[i], "%.40s %ux%u %ux%u mm, %lu areas%s, safe %ux%u+%u+%u, %lu adjacent", named ? u : "(no uuid)",
                 lay_u32(e, f[LF_PX] + 4), lay_u32(e, f[LF_PX]), lay_u32(e, f[LF_MM] + 4), lay_u32(e, f[LF_MM]), (unsigned long)an,
                 area && (lay_u32(head, 0) != g[LG_W] || lay_u32(head, 4) != g[LG_H] || lay_u32(head, 8) || lay_u32(head, 12)) ? " (another size)" : "",
                 sa[0], sa[1], sa[2], sa[3], (unsigned long)jn);
        if (lay_u32(e, f[LF_PX]) != g[LG_H] || lay_u32(e, f[LF_PX] + 4) != g[LG_W] || lay_u32(e, f[LF_MM]) != g[LG_MMH] ||
            lay_u32(e, f[LF_MM] + 4) != g[LG_MMW] || jn != 0 || !area || !safe)
            continue;
        if (lay_u32(head, 0) != g[LG_W] || lay_u32(head, 4) != g[LG_H] || lay_u32(head, 8) || lay_u32(head, 12) || sa[0] != g[LG_SW] ||
            sa[1] != g[LG_SH] || sa[2] != g[LG_SX] || sa[3] != g[LG_SY])
            continue;
        if (!named || (want[0] && strcmp(u, want) != 0)) continue;
        hit = i;
        hits++;
        memcpy(uuid, u, sizeof u);
    }
    if (hits != 1) {
        static int said;
        for (int i = 0; !said && i < (int)dn; i++) lay_say("carplay's display %d: %s", i, seen[i]);
        said = 1;
        free(d);
        snprintf(why, wcap, "%d of carplay's %lu displays have the plan's geometry (%ux%u, %ux%u mm, safe %ux%u+%u+%u)", hits, (unsigned long)dn, g[LG_W],
                 g[LG_H], g[LG_MMW], g[LG_MMH], g[LG_SW], g[LG_SH], g[LG_SX], g[LG_SY]);
        return -1;
    }
    *out = d;
    *n = (int)dn;
    *at = hit;
    return 0;
}

/* Whether the 8 bytes at a may be written: not in a loaded object's
 * segment without write permission or in its relocated read-only data
 * (carplay's info lives on its heap). */
struct lay_w { uintptr_t a; int bad; };
static int lay_w_of(struct dl_phdr_info *info, size_t size, void *data) {
    struct lay_w *w = data;
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        uintptr_t lo = info->dlpi_addr + p->p_vaddr;
        if ((p->p_type == PT_LOAD || p->p_type == PT_GNU_RELRO) && w->a + 8 > lo && w->a < lo + p->p_memsz &&
            (p->p_type == PT_GNU_RELRO || !(p->p_flags & PF_W))) w->bad = 1;
    }
    return w->bad;
}
static int lay_writable(const void *a) {
    struct lay_w w = { (uintptr_t)a, 0 };
    dl_iterate_phdr(lay_w_of, &w);
    return !w.bad;
}

/* Whether the render's view notice socket takes a datagram (the gate). */
static int lay_gate(char *why, size_t wcap) {
    char m[40];
    int l = snprintf(m, sizeof m, "probe %ld", kf_now()), saved = errno;
    ssize_t r = sendto(lay_view_fd, m, (size_t)l, MSG_DONTWAIT | MSG_NOSIGNAL, (const struct sockaddr *)&lay_view_addr, lay_view_len);
    int ok = r == l || (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS));
    if (!ok) snprintf(why, wcap, "%s takes no view notice (%s): the render is older or not running", lp.view, strerror(errno));
    errno = saved;
    return ok;
}

static void lay_set_uuid(const char *u) {
    lock(&lay_lock);
    snprintf(lay_uuid, sizeof lay_uuid, "%s", u);
    unlock(&lay_lock);
}

/* Cinemo still busy with a session that ended (it calls fnFinalize before
 * it sets the session state back): the areas again in LAY_BUSY_MS, at most
 * LAY_BUSY_TRIES times in a row. */
static int lay_busy_tries, lay_busy_armed;
static void lay_settle(void);
static int lay_busy_again(void *data) {
    (void)data;
    lay_busy_armed = 0;
    lay_settle();
    return 0;
}
static void lay_busy(void) {
    if (lay_busy_armed) return;
    if (lay_busy_tries > LAY_BUSY_TRIES) return;
    if (++lay_busy_tries > LAY_BUSY_TRIES) { lay_say("Cinemo stayed busy (0xd): the areas wait for the next session's end"); return; }
    if (lay_busy_tries == 1) lay_say("Cinemo is busy with a session (0xd): the areas again in %d ms", LAY_BUSY_MS);
    lay_busy_armed = kf_g_timeout(LAY_BUSY_MS, lay_busy_again, NULL) != 0;
}

/* Hands Cinemo carplay's info, with the layouts' areas where they are on
 * and check (carplay: carplay's own call, whose result it gets). With
 * `ours`, only when the areas wanted are not the ones declared. */
static int lay_declare(void *self, void *info, int ours) {
    void **orig = orig_of(*(void ***)self);
    lay_sir_fn sir = (lay_sir_fn)orig[lay_slot_sir];
    char why[240] = "", gen[24] = "", uuid[KF_STR];
    unsigned char *disp = NULL;
    int nd = 0, at = -1, n = 0, kind = 0;
    struct lay_area *t = NULL;
    if (!__atomic_load_n(&lay_on, __ATOMIC_ACQUIRE)) snprintf(why, sizeof why, "off");
    else if (lay_cinemo_refused) snprintf(why, sizeof why, "Cinemo refused the areas: carplay's one area");
    else if (lay_builtins_refused) snprintf(why, sizeof why, "the phone refused the built-in layouts: carplay's one area");
    else if (!__atomic_load_n(&lay_cb_hooked, __ATOMIC_ACQUIRE)) snprintf(why, sizeof why, "the session callbacks are not hooked");
    else if (!lay_writable((char *)info + lp.f[LF_DISPLAYS])) snprintf(why, sizeof why, "carplay's info is not writable memory");
    else if (lay_gate(why, sizeof why) && lay_cluster(info, &disp, &nd, &at, uuid, why, sizeof why) == 0 &&
             !(t = lay_session && lay_n ? lay_copy(&n, &kind, gen, sizeof gen) : lay_build(&n, &kind, gen, sizeof gen)))
        snprintf(why, sizeof why, "no memory for the areas");
    if (!t) {
        static char said[240];
        free(disp);
        if (ours && !lay_n) {                          /* carplay's own already */
            if (strcmp(said, why) != 0) { snprintf(said, sizeof said, "%s", why); lay_say("carplay's one area: %s", why); }
            return 0;
        }
        snprintf(said, sizeof said, "%s", why);
        int r = sir(self, info);
        if (r == 0 || !ours) {
            lay_free(lay_tab, lay_n);
            lay_tab = NULL;
            lay_n = lay_kind = 0;
            lay_gen[0] = 0;
            lay_set_uuid("");
            lay_say("carplay's one area (%s)%s", why, r ? "; Cinemo refused it too" : "");
            lay_session_file(why);
        }
        return r;
    }
    if (kind != 2) gen[0] = 0;
    if (ours && kind == lay_kind && n == lay_n && strcmp(gen, lay_gen) == 0) { free(disp); lay_free(t, n); return 0; }
    const uint32_t *f = lp.f;
    unsigned char *areas = calloc((size_t)n, f[LF_ASTRIDE]);
    uint32_t *safes = calloc((size_t)n, 5 * sizeof *safes), *adj = calloc((size_t)n, sizeof *adj);
    if (!areas || !safes || !adj) {
        free(areas); free(safes); free(adj); free(disp); lay_free(t, n);
        return ours ? 0 : sir(self, info);
    }
    for (int i = 0; i < n; i++) {
        unsigned char *a = areas + (size_t)i * f[LF_ASTRIDE];
        uint32_t *s = safes + 5 * i;
        lay_put32(a, 0, t[i].w); lay_put32(a, 4, t[i].h); lay_put32(a, 8, 0); lay_put32(a, 12, 0);
        s[0] = t[i].sw; s[1] = t[i].sh; s[2] = t[i].sx; s[3] = t[i].sy; s[4] = 0;
        lay_put64(a, f[LF_ASAFE], (uint64_t)(uintptr_t)s);
        a[f[LF_ATRANS]] = 0;
        if (i) adj[i - 1] = (uint32_t)i;
    }
    unsigned char *e = disp + (size_t)at * f[LF_DSTRIDE];
    lay_put64(e, f[LF_AREAS], (uint64_t)(uintptr_t)areas);
    lay_put64(e, f[LF_NAREAS], (uint64_t)n);
    lay_put32(e, f[LF_INIT], 0);
    lay_put64(e, f[LF_ADJ], (uint64_t)(uintptr_t)adj);
    lay_put64(e, f[LF_NADJ], (uint64_t)(n - 1));
    /* each size as carplay's info holds it: height, then width */
    lay_put32(e, f[LF_MM], (lp.g[LG_MMH] * LAY_PANEL_H + lp.g[LG_H] / 2) / lp.g[LG_H]);
    lay_put32(e, f[LF_MM] + 4, (lp.g[LG_MMW] * LAY_PANEL_W + lp.g[LG_W] / 2) / lp.g[LG_W]);
    lay_put32(e, f[LF_PX], LAY_PANEL_H);
    lay_put32(e, f[LF_PX] + 4, LAY_PANEL_W);
    /* the displays carplay's info points at: ours for the call, then back */
    void **slot = (void **)((char *)info + f[LF_DISPLAYS]), *was = *slot;
    *slot = disp;
    int r = sir(self, info);
    *slot = was;
    free(areas); free(safes); free(adj); free(disp);
    if (r != 0) {
        lay_free(t, n);
        /* busy with a session (0xd): Cinemo keeps what it had; ours wait
         * for the session's end, carplay's own call gets carplay's info */
        if (r == 0xd && ours) { lay_busy(); return r; }
        int rr = sir(self, info);
        if (r == 0xd && rr != 0) { lay_say("Cinemo is busy with a session (0xd): carplay's info gave 0x%x", (unsigned)rr); return rr; }
        if (r != 0xd) lay_cinemo_refused = 1;
        lay_free(lay_tab, lay_n);
        lay_tab = NULL;
        lay_n = lay_kind = 0;
        lay_gen[0] = 0;
        lay_set_uuid("");
        if (r == 0xd) snprintf(why, sizeof why, "Cinemo was busy with a session (0xd) and took carplay's info");
        else snprintf(why, sizeof why, "Cinemo refused %d areas (0x%x): carplay's one area from now on", n, (unsigned)r);
        lay_say("%s; carplay's info alone gave 0x%x", why, (unsigned)rr);
        lay_session_file(why);
        return rr;
    }
    lay_free(lay_tab, lay_n);
    lay_tab = t;
    lay_n = n;
    lay_kind = kind;
    snprintf(lay_gen, sizeof lay_gen, "%s", gen);
    lay_set_uuid(uuid);
    lay_busy_tries = 0;
    lay_say("%d areas declared for the cluster %s (%s), 1920x720", n, uuid, kind == 2 ? gen : "the built-ins");
    lay_session_file("");
    return 0;
}

/* SetInitialInfoResponse, as carplay calls it (on its main thread, where
 * the main loop's work runs too). */
static int lay_sir_call(void *self, void *info) {
    if (syscall(SYS_gettid) != (long)getpid()) {
        lay_off_once("carplay hands Cinemo its info off its main thread");
        return ((lay_sir_fn)orig_of(*(void ***)self)[lay_slot_sir])(self, info);
    }
    lay_self = self;
    lay_info = info;
    return lay_declare(self, info, 0);
}

/* ---- the session callbacks ------------------------------------------------- */

static void lay_event(char c) {
    int saved = errno;
    (void)!write(lay_ev[1], &c, 1);
    errno = saved;
}
#define LAY_CB(name, ev, slot)                                                                     \
    static long name(long a, long b, long c, long d, long e, long f) {                             \
        lay_event(ev);                                                                             \
        lay_fn6 o = __atomic_load_n(&slot, __ATOMIC_ACQUIRE);                                      \
        return o ? o(a, b, c, d, e, f) : 0;                                                        \
    }
LAY_CB(lay_on_init, 'i', lay_o_init)
LAY_CB(lay_on_final, 'f', lay_o_final)
LAY_CB(lay_on_started, 's', lay_o_started)

/* fnVideoSetViewArea(context, uuid, w, h, x, y), on Cinemo's stream thread. */
static long lay_on_view(long a, long b, long c, long d, long e, long f) {
    char u[KF_STR];
    if (kf_take(u, (const char *)b) == 0) {
        lock(&lay_lock);
        int mine = lay_uuid[0] && strcmp(u, lay_uuid) == 0;
        unlock(&lay_lock);
        if (mine) {
            char m[96];
            int l = snprintf(m, sizeof m, "view %u %u %u %u %ld", (unsigned)c, (unsigned)d, (unsigned)e, (unsigned)f, kf_now()), saved = errno;
            (void)sendto(lay_view_fd, m, (size_t)l, MSG_DONTWAIT | MSG_NOSIGNAL, (const struct sockaddr *)&lay_view_addr, lay_view_len);
            errno = saved;
            lay_event('v');
        }
    }
    lay_fn6 o = __atomic_load_n(&lay_o_view, __ATOMIC_ACQUIRE);
    return o ? o(a, b, c, d, e, f) : 0;
}

/* SetCallbacks, as carplay calls it. */
static int lay_cb_call(void *self, void *ctx, const void *cb) {
    void **orig = orig_of(*(void ***)self);
    lay_cbs_fn set = (lay_cbs_fn)orig[lay_slot_cb];
    const uint32_t *f = lp.f;
    unsigned char c[LAY_CB_MAX] __attribute__((aligned(16)));
    if (!__atomic_load_n(&lay_on, __ATOMIC_ACQUIRE)) return set(self, ctx, cb);
    if (!cb || ((uintptr_t)cb & 7) || safe_copy(c, cb, f[LF_CBSIZE]) < 0) {
        lay_off_once("carplay's callbacks cannot be read");
        return set(self, ctx, cb);
    }
    lay_fn6 init = (lay_fn6)(uintptr_t)lay_u64(c, f[LF_CBINIT]), fin = (lay_fn6)(uintptr_t)lay_u64(c, f[LF_CBFINAL]);
    lay_fn6 started = (lay_fn6)(uintptr_t)lay_u64(c, f[LF_CBSTARTED]), view = (lay_fn6)(uintptr_t)lay_u64(c, f[LF_CBVIEW]);
    if (!init || !fin || !started || !in_code((void *)init) || !in_code((void *)fin) || !in_code((void *)started) || (view && !in_code((void *)view))) {
        lay_off_once("carplay sets no fnInitialize, fnFinalize and fnSessionStarted, or not to code");
        return set(self, ctx, cb);
    }
    __atomic_store_n(&lay_o_init, init, __ATOMIC_RELEASE);
    __atomic_store_n(&lay_o_final, fin, __ATOMIC_RELEASE);
    __atomic_store_n(&lay_o_started, started, __ATOMIC_RELEASE);
    __atomic_store_n(&lay_o_view, view, __ATOMIC_RELEASE);
    lay_put64(c, f[LF_CBINIT], (uint64_t)(uintptr_t)lay_on_init);
    lay_put64(c, f[LF_CBFINAL], (uint64_t)(uintptr_t)lay_on_final);
    lay_put64(c, f[LF_CBSTARTED], (uint64_t)(uintptr_t)lay_on_started);
    lay_put64(c, f[LF_CBVIEW], (uint64_t)(uintptr_t)lay_on_view);
    memcpy(lay_cbs, c, f[LF_CBSIZE]);
    int r = set(self, ctx, lay_cbs);
    if (r != 0) {
        lay_say("Cinemo refused the callbacks (0x%x): carplay's own given again", (unsigned)r);
        __atomic_store_n(&lay_cb_hooked, 0, __ATOMIC_RELEASE);
        return set(self, ctx, cb);
    }
    if (!__atomic_exchange_n(&lay_cb_hooked, 1, __ATOMIC_ACQ_REL)) lay_say("session callbacks hooked%s", view ? " (carplay's fnVideoSetViewArea kept)" : "");
    lay_event('c');
    return 0;
}

/* ---- the main loop ------------------------------------------------------------ */

static void lay_active(unsigned long seq, unsigned index, int r) {
    char t[80];
    int l = snprintf(t, sizeof t, "active %lu %u %d\n", seq, index, r);
    if (l > 0) lay_write("carplay.active", t, (size_t)l);
}

/* A select request, on carplay's main thread. */
static void lay_select(unsigned long seq, unsigned index) {
    char uuid[KF_STR];
    lock(&lay_lock);
    memcpy(uuid, lay_uuid, sizeof uuid);
    unlock(&lay_lock);
    void *obj = __atomic_load_n(&lay_obj, __ATOMIC_ACQUIRE), **vt = NULL;
    void **orig = obj && safe_copy(&vt, obj, sizeof vt) == 0 ? orig_of(vt) : NULL;
    lay_pending = 0;
    if (!orig || !lay_n || !uuid[0] || index >= (unsigned)lay_n) {
        lay_active(seq, index, -1);
        lay_say("select %lu %u: no such area (%d declared)", seq, index, lay_n);
        return;
    }
    uint32_t *adj = malloc((size_t)lay_n * sizeof *adj);
    if (!adj) { lay_active(seq, index, -1); return; }
    unsigned k = 0;
    for (unsigned i = 0; i < (unsigned)lay_n; i++) if (i != index) adj[k++] = i;
    int r = ((lay_uva_fn)orig[lay_slot_uva])(obj, uuid, 0, index, adj, k);
    free(adj);
    lay_calls++;
    lay_active(seq, index, r);
    if (lay_calls <= 3 || r != lay_last_r || lay_calls % 20 == 0)
        lay_say("select %lu: UpdateViewArea(\"%s\", 0, %u, %u others) returned 0x%x (%u calls)", seq, uuid, index, k, (unsigned)r, lay_calls);
    lay_last_r = r;
    if (r == 0xd) { lay_pending = 1; lay_pend_seq = seq; lay_pend_index = index; }
}

static void lay_request(void) {
    char path[PATH_MAX_ + 16], text[64];
    size_t len;
    snprintf(path, sizeof path, "%s/request", lp.run);
    if (read_file(path, text, sizeof text - 1, &len) < 0) return;
    text[len] = 0;
    unsigned long seq, index;
    char tail = '\n';
    int got = sscanf(text, "select %lu %lu%c", &seq, &index, &tail);
    if (got < 2 || tail != '\n' || index > 0xffff) {
        static int said;
        if (!said) lay_say("a request that is not \"select <seq> <index>\": nothing asked");
        said = 1;
        return;
    }
    lay_select(seq, (unsigned)index);
}

/* With no session: the areas again where what is wanted changed. */
static void lay_settle(void) {
    if (lay_session || !lay_info || !lay_self || lay_main_bad) return;
    lay_declare(lay_self, lay_info, 1);
}

/* A session's events, from the callbacks' pipe. */
static void lay_events(const char *b, ssize_t n) {
    int settle = 0;
    for (ssize_t i = 0; i < n; i++) {
        long now = kf_now();
        switch (b[i]) {
        case 'c': settle = 1; break;
        case 'i': lay_session = 1; lay_t0 = now; lay_saw = 0; lay_busy_tries = 0; break;
        case 's':
            if (!lay_session) { lay_session = 1; lay_t0 = now; lay_saw = 0; }
            if (lay_pending) lay_select(lay_pend_seq, lay_pend_index);
            break;
        case 'v': lay_saw = 1; break;
        case 'f':
            if (!lay_session) break;
            lay_session = 0;
            settle = 1;
            if (!lay_n || lay_saw) { lay_refusals = 0; break; }
            if (now - lay_t0 >= LAY_SHORT_MS) break;
            if (lay_refusals && now - lay_refused_at > LAY_WINDOW_MS) lay_refusals = 0;
            lay_refusals++;
            lay_refused_at = now;
            lay_say("a session ended after %ld ms with no cluster picture (%d)", now - lay_t0, lay_refusals);
            if (lay_refusals < 2) break;
            lay_refusals = 0;
            if (lay_kind == 2) {
                snprintf(lay_refused_gen, sizeof lay_refused_gen, "%s", lay_gen);
                lay_say("the phone refused the catalogue %s: the built-in layouts from the next session until it changes", lay_gen);
            } else {
                lay_builtins_refused = 1;
                lay_say("the phone refused the built-in layouts: carplay's one area from the next session");
            }
            break;
        default: break;
        }
    }
    if (settle) lay_settle();
}

static int lay_add(void) {
    char dir[PATH_MAX_];
    int missing = 0;
    if (lay_wd_run < 0 && (lay_wd_run = inotify_add_watch(lay_ino, lp.run, IN_CLOSE_WRITE | IN_MOVED_TO | IN_ONLYDIR)) < 0) missing++;
    if (lay_wd_view < 0) {
        snprintf(dir, sizeof dir, "%s", lp.view);
        char *sl = strrchr(dir, '/');
        if (sl == dir) sl[1] = 0; else *sl = 0;
        if ((lay_wd_view = inotify_add_watch(lay_ino, dir, IN_CREATE | IN_MOVED_TO | IN_DELETE | IN_MOVED_FROM | IN_ONLYDIR)) < 0) missing++;
    }
    if (lay_wd_cat < 0) {
        snprintf(dir, sizeof dir, "%s", lp.catalogue);
        char *sl = strrchr(dir, '/');
        if (sl == dir) sl[1] = 0; else *sl = 0;
        if ((lay_wd_cat = inotify_add_watch(lay_ino, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_MOVED_FROM | IN_ONLYDIR)) < 0) missing++;
    }
    return missing;
}
static int lay_retry(void *data) {
    (void)data;
    if (lay_add()) return 1;
    lay_retrying = 0;
    lay_settle();
    return 0;
}
static void lay_retry_later(void) {
    if (lay_retrying) return;
    lay_retrying = 1;
    if (!kf_g_timeout(LAY_RETRY_MS, lay_retry, NULL)) lay_retrying = 0;
}

static int lay_on_main(void) {
    if (lay_main) return 1;
    if (lay_main_bad) return 0;
    long tid = syscall(SYS_gettid);
    if (tid != (long)getpid()) {
        lay_main_bad = 1;
        lay_off_once("glib's main context runs on thread %ld, not carplay's main thread", tid);
        return 0;
    }
    lay_main = 1;
    return 1;
}

static int lay_io(void *chan, int cond, void *data) {
    char buf[2048] __attribute__((aligned(8)));
    int req = 0, settle = 0, gone = 0;
    const char *vb = strrchr(lp.view, '/') + 1, *cb = strrchr(lp.catalogue, '/') + 1;
    (void)chan;
    (void)data;
    if (!lay_on_main()) return 0;
    for (;;) {
        ssize_t n = read(lay_ino, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (ssize_t i = 0; i + (ssize_t)sizeof(struct inotify_event) <= n;) {
            const struct inotify_event *e = (const struct inotify_event *)(buf + i);
            if (e->mask & IN_IGNORED) {
                if (e->wd == lay_wd_run) lay_wd_run = -1;
                if (e->wd == lay_wd_view) { lay_wd_view = -1; settle = 1; }
                if (e->wd == lay_wd_cat) lay_wd_cat = -1;
                gone = 1;
            } else if (e->mask & IN_Q_OVERFLOW) {
                settle = req = 1;
            } else if (e->len) {
                if (e->wd == lay_wd_run && strcmp(e->name, "request") == 0) req = 1;
                if ((e->wd == lay_wd_view && strcmp(e->name, vb) == 0) || (e->wd == lay_wd_cat && strcmp(e->name, cb) == 0)) settle = 1;
            }
            i += (ssize_t)(sizeof *e + e->len);
        }
    }
    if (req) lay_request();
    if (settle) lay_settle();
    if (gone) lay_retry_later();
    return !(cond & (KF_IO_ERR | KF_IO_HUP));
}

static int lay_ev_io(void *chan, int cond, void *data) {
    char b[256];
    (void)chan;
    (void)data;
    if (!lay_on_main()) return 0;
    for (;;) {
        ssize_t n = read(lay_ev[0], b, sizeof b);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        lay_events(b, n);
    }
    return !(cond & (KF_IO_ERR | KF_IO_HUP));
}

/* The object's library is the plan line's build. */
static int lay_take(void) {
    const unsigned char *id;
    size_t idlen;
    struct image img = { cp_lib.base, cp_lib.phdr, cp_lib.phnum, cp_lib.phdr != NULL };
    if (!img.found || build_id(&img, &id, &idlen) != 0 || idlen != lp.id_len || memcmp(id, lp.id, idlen) != 0) {
        lay_off_once("libNmeCarPlay is not the build the plan was made for");
        return 0;
    }
    return 1;
}

/* The object hooked: its main-loop watches. */
static void lay_hooked(void *obj) {
    static int once;
    __atomic_store_n(&lay_obj, obj, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL)) return;   /* the watches are the first object's */
    lay_ino = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    void *c1 = lay_ino >= 0 ? kf_g_chan(lay_ino) : NULL, *c2 = kf_g_chan(lay_ev[0]);
    if (!c1 || !c2 || !kf_g_watch(c1, KF_IO_IN | KF_IO_ERR | KF_IO_HUP, lay_io, NULL) || !kf_g_watch(c2, KF_IO_IN | KF_IO_ERR | KF_IO_HUP, lay_ev_io, NULL)) {
        lay_off_once("glib took no watch");
        return;
    }
    int missing = lay_add();
    lay_say("on: SetInitialInfoResponse slot %d, SetCallbacks slot %d, UpdateViewArea slot %d; %s, %s, %s%s", lay_slot_sir, lay_slot_cb, lay_slot_uva,
            lp.run, lp.view, lp.catalogue, missing ? " (a folder not there yet, looked for every 2 s)" : "");
    if (missing) lay_retry_later();
}

/* The plan's cp-layouts line, once the plan is applied, in a program that
 * makes an ICinemoCarPlay. */
static void lay_init(const struct layouts_plan *v) {
    lp = *v;
    const char *off = NULL;
    size_t len = strlen(lp.view);
    if (!dlsym(RTLD_NEXT, "CinemoCreateCarPlay")) off = "no CinemoCreateCarPlay in this program";
    else if (!kf_g_chan || !kf_g_watch || !kf_g_timeout) off = "no glib main loop in this program";
    else if (getenv("QT_NO_GLIB") && getenv("QT_NO_GLIB")[0]) off = "QT_NO_GLIB is set: carplay's Qt runs no glib main loop";
    else if (!npipes) off = "no pipe to read through";
    else if (!vmi_type) off = "no libstdc++ typeinfo classes in this program";
    else if (len >= sizeof lay_view_addr.sun_path) off = "the view socket's path does not fit";
    else if (pipe2(lay_ev, O_CLOEXEC | O_NONBLOCK) != 0) off = "no pipe for the session events";
    else if ((lay_view_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)) < 0) off = "no socket";
    if (off) { lay_say("off: %s", off); lay_session_file(off); return; }
    lay_view_addr.sun_family = AF_UNIX;
    memcpy(lay_view_addr.sun_path, lp.view, len + 1);
    lay_view_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
    __atomic_store_n(&lay_on, 1, __ATOMIC_RELEASE);
}

/* carplay's ICinemoCarPlay, made: the keyframe request's and the layouts'
 * slots, where each is on and found, in one copy of its vtable. */
static void cp_hook(void *obj) {
    int kf = __atomic_load_n(&kf_on, __ATOMIC_ACQUIRE), lay = __atomic_load_n(&lay_on, __ATOMIC_ACQUIRE);
    void **vt;
    if (!kf && !lay) return;
    if (((uintptr_t)obj & 7) || safe_copy(&vt, obj, sizeof vt) < 0 || !vt || ((uintptr_t)vt & 7) || orig_of(vt)) return;
    if (!checked(&kf_types, vt, obj, kf_obj_ok)) {
        if (kf && !__atomic_exchange_n(&said_kf_obj, 1, __ATOMIC_ACQ_REL)) kf_say("carplay's ICinemoCarPlay does not check (%s): off", kf_why);
        if (lay) lay_off_once("carplay's ICinemoCarPlay does not check (%s)", lay_slot_why);
        return;
    }
    /* each hook's slots, where it is on and found; one copy of the vtable */
    int repl[4], nrepl = 0, kf_hook = kf && kf_force >= 0 && kf_show >= 0, lay_hook = lay && lay_slot_sir >= 0 && lay_take();
    void *fns[4];
    if (kf && !kf_hook && !__atomic_exchange_n(&said_kf_obj, 1, __ATOMIC_ACQ_REL)) kf_say("carplay's ICinemoCarPlay does not check (%s): off", kf_why);
    if (lay && lay_slot_sir < 0) lay_off_once("carplay's ICinemoCarPlay does not check (%s)", lay_slot_why);
    if (kf_hook) { repl[nrepl] = kf_force; fns[nrepl++] = (void *)kf_force_call; repl[nrepl] = kf_show; fns[nrepl++] = (void *)kf_show_call; }
    if (lay_hook) {
        repl[nrepl] = lay_slot_sir; fns[nrepl++] = (void *)lay_sir_call;
        repl[nrepl] = lay_slot_cb; fns[nrepl++] = (void *)lay_cb_call;
    }
    if (!nrepl) return;
    int n = slots_of(vt, VT_MAX);
    void **copy = n > 0 && n <= VT_MAX ? copy_of(vt, n, repl, fns, nrepl) : NULL;
    if (!copy) {
        if (kf_hook && !__atomic_exchange_n(&said_kf_copy, 1, __ATOMIC_ACQ_REL)) kf_say("no copy of carplay's ICinemoCarPlay vtable: off");
        if (lay_hook) lay_off_once("no copy of carplay's ICinemoCarPlay vtable");
        return;
    }
    __atomic_store_n((void ***)obj, copy, __ATOMIC_RELEASE);
    if (kf_hook) {
        __atomic_store_n(&kf_obj, obj, __ATOMIC_RELEASE);
        kf_watch_start();
    }
    if (lay_hook) lay_hooked(obj);
}

/* What the CarPlay hooks (in a program that makes an ICinemoCarPlay) and
 * Android Auto's layouts (in aapd) need: glib's main loop functions, the
 * pipes safe_copy reads through and libstdc++'s typeinfo classes, looked up
 * once. */
static void cp_resolve(void) {
    kf_g_chan = (void *(*)(int))dlsym(RTLD_DEFAULT, "g_io_channel_unix_new");
    kf_g_watch = (unsigned (*)(void *, int, kf_gio_fn, void *))dlsym(RTLD_DEFAULT, "g_io_add_watch");
    kf_g_timeout = (unsigned (*)(unsigned, kf_gsrc_fn, void *))dlsym(RTLD_DEFAULT, "g_timeout_add");
    char a = 1, b = 0;
    while (npipes < PIPES && pipe2(pipes[npipes], O_CLOEXEC | O_NONBLOCK) == 0) npipes++;
    if (npipes && (safe_copy(&b, &a, 1) < 0 || b != 1)) npipes = 0;
    if (!si_type && !vmi_type) {
        void **si = dlsym(RTLD_DEFAULT, "_ZTVN10__cxxabiv120__si_class_type_infoE");
        void **vmi = dlsym(RTLD_DEFAULT, "_ZTVN10__cxxabiv121__vmi_class_type_infoE");
        si_type = si ? si + 2 : NULL;
        vmi_type = vmi ? vmi + 2 : NULL;
    }
}

/* Once the plan is applied, in a program that makes an ICinemoCarPlay
 * (silent in any other): what the hook needs looked up, then switched on. */
static void kf_init(void) {
    const char *dir = getenv("WOC_KEYFRAME_DIR"), *off = NULL;
    if (!dir) dir = KF_DIR;
    size_t len = strlen(dir);
    if (dir[0] != '/' || len >= sizeof kf_dir) off = "the request's folder is not an absolute path that fits";
    else if (!kf_g_chan || !kf_g_watch || !kf_g_timeout) off = "no glib main loop in this program";
    else if (getenv("QT_NO_GLIB") && getenv("QT_NO_GLIB")[0]) off = "QT_NO_GLIB is set: carplay's Qt runs no glib main loop";
    else if (!npipes) off = "no pipe to read through";
    else if (!vmi_type) off = "no libstdc++ typeinfo classes in this program";
    if (off) { kf_say("off: %s", off); return; }
    memcpy(kf_dir, dir, len + 1);
    __atomic_store_n(&kf_on, 1, __ATOMIC_RELEASE);
}

/* ---- Android Auto's cluster map layouts ---------------------------------- *
 *
 * (PATCH.md "Android Auto's cluster map layouts".) An aapd plan with an
 * aa-layouts line has the copy of aapd.conf ask the phone for a 1920x1080
 * cluster stream whose margins and insets give the map (woc/map) exactly
 * its 1280x720 geometry, and switches the cluster map's layouts live, each
 * a set of margins and insets inside that stream. What it relies on in
 * Cinemo's Android Auto library (libNmeAndroidAuto) and in aapd comes from
 * the line (the patcher's cinemo_aa_layouts_locate.js); none of the
 * library's facts is used unless the library loaded is the build the line
 * names (GNU build-id), and none of aapd's unless aapd's listeners are the
 * vtables the line names.
 *
 *   - CinemoCreateAndroidAuto(ICinemoAndroidAuto **), bound by name, which
 *     this library exports: the object of class CinemoAndroidAuto
 *     (ICinemoAndroidAuto a public base at 0, its vtable in the line's
 *     library) gets a copy of its vtable whose SetCallbacks slot is ours;
 *   - SetCallbacks(a, b, c), which aapd's CinemoAndroidAutoEvents calls with
 *     three of its bases: the two whose vtables are aapd's core and video
 *     listeners' (in whichever place) each get a copy whose
 *     slots OnEndSession (core), OnVideoReady and OnVideoUiConfigChange
 *     (video) are ours: each writes one byte to a pipe the main loop reads,
 *     then calls aapd's; OnVideoUiConfigChange of the cluster display also
 *     sends the render "view <w> <h> <x> <y> <monotonic ms>" (non-blocking,
 *     dropped on failure) when the phone's margins and content insets
 *     become another area's. Nothing else runs on Cinemo's threads, and
 *     nothing of Cinemo's is called there;
 *   - from glib's default main context, on aapd's main thread (the first
 *     callback checks it): at the first OnVideoReady of the cluster display
 *     in a session, the areas (woc/map, woc/panel, then the catalogue's)
 *     are written to <run>/aa.session (whole, by rename) and the phone is
 *     taken to be at woc/map's margins and insets, the ones aapd registered;
 *     each "select <seq> <index>" written to <run>/aa.request takes that
 *     area: GetDisplay(<cluster display>), then SetMargins,
 *     SetContentInsets and SetStableContentInsets with the parts that
 *     differ from the phone's (nothing when none does), Release, and
 *     "active <seq> <index> <result>" in <run>/aa.active (-1: no such area;
 *     0xd: no session). At most one change is in flight; a request
 *     meanwhile waits for it, the latest only. Each session starts at
 *     woc/map, which the render is told with a view notice, and takes the
 *     area the render asks for once it has read the session's file (a
 *     request written before is another session's);
 *   - a refusal: the phone answers a change with other margins or insets,
 *     or not within AAL_REPLY_MS. The session is sent all of woc/map's
 *     margins and insets (once) and takes no other area ("active ... -2"); after AAL_FAILS
 *     refused sessions the layouts are off for the rest of aapd's run.
 *     Nothing is retried in a loop.
 *
 * Areas: woc/map's (index 0) is the line's UI, safe area and crop (the
 * render's rect); woc/panel's (1) the stream's top 1920x720, all of it
 * safe; a catalogue layout's its size at (0,0) with its safe area. Margins:
 * the stream less the area; content and stable insets: the area less its
 * safe area. Layouts of one set of margins and insets share an area; at
 * most AAL_MAX areas. */

#define AAL_MAX 2000
#define AAL_LINES 8192
#define AAL_FILE_MAX (1024 * 1024)
#define AAL_ID_MAX 100        /* an id: 64 + 1 + 32 characters and its NUL */
#define AAL_PANEL_W 1920
#define AAL_PANEL_H 720
#define AAL_REPLY_MS 3000
#define AAL_RETRY_MS 2000
#define AAL_FAILS 2
#define AAL_REQ "aa.request"

/* Cinemo's CinemoAndroidAutoInsets: a has-word and a value for each side. */
struct aal_cins { uint32_t has_top, top, has_bottom, bottom, has_left, left, has_right, right; };
struct aal_ins { uint32_t t, b, l, r; };
struct aal_area { struct aal_ins m, c; uint32_t x, y, w, h, sw, sh, sx, sy; char *ids; };

typedef int (*aal_cb_fn)(void *, void *, void *, void *);
typedef int (*aal_gd_fn)(void *, void **, uint32_t);
typedef int (*aal_set_fn)(void *, const struct aal_cins *);
typedef long (*aal_rel_fn)(void *);
typedef int (*aal_end_fn)(void *, int);
typedef int (*aal_ready_fn)(void *, uint32_t);
typedef int (*aal_ui_fn)(void *, uint32_t, int, const struct aal_cins *, int, const struct aal_cins *, int, const struct aal_cins *, int, int);

static struct aal_plan aal;              /* set once by the constructor */
static int aal_on;
static uintptr_t aal_base;               /* aapd's load address */
static void *aal_obj;                    /* the ICinemoAndroidAuto hooked */
static int aal_ev[2] = { -1, -1 };       /* the listeners' events, to the main loop */
static int aal_view_fd = -1;
static struct sockaddr_un aal_view_addr;
static socklen_t aal_view_len;
static struct vt_types aal_types, aal_disp_types;
static const char *aal_why = "";
static int said_aal_obj, said_aal_cb, said_aal_off;

/* Under aal_lock (the main loop writes, the listeners read): the session's
 * areas, whether a session's cluster display is ready, the phone's margins
 * and insets as its answers give them, the area last noticed, and the
 * answers counted. */
static int aal_lock;
static struct aal_area *aal_tab;
static int aal_n;
static int aal_live;
static struct aal_ins aal_pm, aal_pc, aal_ps;
static int aal_noticed;
static unsigned long aal_answers;

/* aapd's main thread only: */
static int aal_ino = -1, aal_wd = -1, aal_retrying, aal_main, aal_main_bad, aal_watching;
static int aal_session, aal_sess_off, aal_fails;
static unsigned long aal_seq, aal_seq_done, aal_seq_floor, aal_seq_waits;
static unsigned aal_want;
static int aal_flight;                   /* answers still awaited */
static unsigned long aal_flight_base;
static unsigned aal_flight_gen;
static unsigned aal_target;              /* the area the change in flight takes */
static int aal_back;                     /* the change in flight takes the session back to woc/map */
static int said_aal_write;

static void __attribute__((format(printf, 1, 2))) aal_say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsay("aa layouts", fmt, ap);
    va_end(ap);
}

/* Off for the rest of aapd's run, said once. */
static void aal_off(const char *why) {
    __atomic_store_n(&aal_on, 0, __ATOMIC_RELEASE);
    if (!__atomic_exchange_n(&said_aal_off, 1, __ATOMIC_ACQ_REL)) aal_say("off: %s", why);
}

static int ins_eq(const struct aal_ins *a, const struct aal_ins *b) { return a->t == b->t && a->b == b->b && a->l == b->l && a->r == b->r; }
static struct aal_cins cins_of(const struct aal_ins *i) { return (struct aal_cins){ 1, i->t, 1, i->b, 1, i->l, 1, i->r }; }
/* The sides an answer has, over *i. */
static void ins_take(struct aal_ins *i, const struct aal_cins *c) {
    if (c->has_top) i->t = c->top;
    if (c->has_bottom) i->b = c->bottom;
    if (c->has_left) i->l = c->left;
    if (c->has_right) i->r = c->right;
}

/* Writes text to <run>/<name> whole, by rename (0644). */
static void aal_write(const char *name, const char *text, size_t len) {
    char path[PATH_MAX_ + 32], tmp[PATH_MAX_ + 40];
    snprintf(path, sizeof path, "%s/%s", aal.run, name);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int saved = errno, fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644), ok = 0;
    if (fd >= 0) {
        size_t at = 0;
        while (at < len) {
            ssize_t w = write(fd, text + at, len - at);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) break;
            at += (size_t)w;
        }
        ok = at == len && fchmod(fd, 0644) == 0;
        ok = close(fd) == 0 && ok && rename(tmp, path) == 0;
        if (!ok) unlink(tmp);
    }
    if (!ok && !said_aal_write) { said_aal_write = 1; aal_say("%s cannot be written (%s)", path, strerror(errno)); }
    if (ok) said_aal_write = 0;
    errno = saved;
}

static void aal_active(unsigned long seq, unsigned index, int r) {
    char t[80];
    int l = snprintf(t, sizeof t, "active %lu %u %d\n", seq, index, r);
    if (l > 0) aal_write("aa.active", t, (size_t)l);
}

/* ---- the areas ------------------------------------------------------------- */

struct aal_entry { char id[AAL_ID_MAX]; uint32_t w, h, sw, sh, sx, sy; };

static int aal_entry_cmp(const void *a, const void *b) { return strcmp(((const struct aal_entry *)a)->id, ((const struct aal_entry *)b)->id); }

/* An id, as the render takes it: <owner>/<name>, owner
 * ^[a-z0-9][a-z0-9._-]{0,63}$, name ^[a-z0-9][a-z0-9_-]{0,31}$; not one of
 * the built-ins. */
static int aal_id_ok(const char *s, size_t len) {
    const char *slash = memchr(s, '/', len);
    if (!slash || slash == s || slash - s > 64 || !((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9'))) return 0;
    for (const char *c = s; c < slash; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '_' || *c == '-')) return 0;
    size_t nl = len - (size_t)(slash - s) - 1;
    if (nl < 1 || nl > 32 || !((slash[1] >= 'a' && slash[1] <= 'z') || (slash[1] >= '0' && slash[1] <= '9'))) return 0;
    for (const char *c = slash + 1; c < s + len; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) return 0;
    return !(len == 7 && memcmp(s, "woc/map", 7) == 0) && !(len == 9 && memcmp(s, "woc/panel", 9) == 0);
}

/* A decimal of at most 5 digits: its value, or -1. */
static long aal_num(const char *s, size_t len) {
    long v = 0;
    if (!len || len > 5) return -1;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

/* The catalogue's layouts into *out (malloc'd, sorted by id), their count
 * in *n and its gen: 0, or -1 with why (the built-ins alone then). */
static int aal_catalogue(struct aal_entry **out, int *n, char *gen, size_t gcap, char *why, size_t wcap) {
    struct stat st;
    *out = NULL;
    *n = 0;
    int fd = open(aal.catalogue, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { snprintf(why, wcap, "no catalogue (%s)", strerror(errno)); return -1; }
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > AAL_FILE_MAX) { close(fd); snprintf(why, wcap, "the catalogue is empty or too large"); return -1; }
    char *text = malloc((size_t)st.st_size + 1);
    size_t got = 0;
    while (text && got < (size_t)st.st_size) {
        ssize_t r = read(fd, text + got, (size_t)st.st_size - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (!text || got != (size_t)st.st_size) { free(text); snprintf(why, wcap, "the catalogue cannot be read"); return -1; }
    struct aal_entry *e = calloc(AAL_LINES, sizeof *e);
    const char *at = text, *end = text + got;
    int line = 0, ended = 0, k = 0, bad = 0;
    gen[0] = 0;
    while (e && at < end && !bad) {
        const char *nl = memchr(at, '\n', (size_t)(end - at)), *p = at;
        size_t l0 = 0, l1 = 0, lx = 0;
        if (!nl) { bad = 1; snprintf(why, wcap, "the catalogue's last line is not ended"); break; }
        at = nl + 1;
        const char *kind = field(&p, nl, &l0), *a1 = field(&p, nl, &l1);
        if (ended || !kind) { bad = 1; snprintf(why, wcap, "the catalogue: line %d", line + 1); break; }
        if (line++ == 0) {
            if (!is(kind, l0, "woclayouts") || !a1 || !is(a1, l1, "1") || field(&p, nl, &lx)) { bad = 1; snprintf(why, wcap, "not a version 1 catalogue"); }
        } else if (is(kind, l0, "gen")) {
            if (gen[0] || !a1 || l1 != 16 || field(&p, nl, &lx) || l1 >= gcap) { bad = 1; snprintf(why, wcap, "the catalogue's gen"); break; }
            for (size_t i = 0; i < l1; i++) if (hexval((unsigned char)a1[i]) < 0) bad = 1;
            if (bad) { snprintf(why, wcap, "the catalogue's gen"); break; }
            memcpy(gen, a1, l1);
            gen[l1] = 0;
        } else if (is(kind, l0, "layout")) {
            long v[6];
            for (int i = 0; i < 6; i++) { size_t lv; const char *f = field(&p, nl, &lv); v[i] = f ? aal_num(f, lv) : -1; }
            if (!a1 || !aal_id_ok(a1, l1) || l1 >= AAL_ID_MAX || field(&p, nl, &lx) || v[0] < 64 || v[0] > AAL_PANEL_W || v[1] < 32 ||
                v[1] > AAL_PANEL_H || (v[0] | v[1]) & 1 || v[2] < 8 || v[3] < 16 || v[4] < 0 || v[5] < 0 || v[4] + v[2] > v[0] || v[5] + v[3] > v[1]) {
                bad = 1;
                snprintf(why, wcap, "the catalogue's line %d is not a layout", line);
                break;
            }
            if (k >= AAL_LINES) { bad = 1; snprintf(why, wcap, "the catalogue has more than %d layouts", AAL_LINES); break; }
            memcpy(e[k].id, a1, l1);
            e[k].id[l1] = 0;
            e[k].w = (uint32_t)v[0]; e[k].h = (uint32_t)v[1]; e[k].sw = (uint32_t)v[2]; e[k].sh = (uint32_t)v[3];
            e[k].sx = (uint32_t)v[4]; e[k].sy = (uint32_t)v[5];
            k++;
        } else if (is(kind, l0, "end")) {
            if (a1) { bad = 1; snprintf(why, wcap, "the catalogue's end"); break; }
            ended = 1;
        } else {
            bad = 1;
            snprintf(why, wcap, "the catalogue's line %d", line);
        }
    }
    free(text);
    if (!e) { snprintf(why, wcap, "no memory for the catalogue"); return -1; }
    if (!bad && (!ended || !gen[0])) { bad = 1; snprintf(why, wcap, "the catalogue is cut short"); }
    qsort(e, (size_t)k, sizeof *e, aal_entry_cmp);
    for (int i = 1; !bad && i < k; i++) if (strcmp(e[i].id, e[i - 1].id) == 0) { bad = 1; snprintf(why, wcap, "the catalogue holds %s twice", e[i].id); }
    if (bad) { free(e); return -1; }
    *out = e;
    *n = k;
    return 0;
}

static void aal_free(struct aal_area *t, int n) {
    for (int i = 0; t && i < n; i++) free(t[i].ids);
    free(t);
}

/* An area of w x h at (0,0) of the stream with its safe area. */
static struct aal_area aal_area_of(uint32_t w, uint32_t h, uint32_t sw, uint32_t sh, uint32_t sx, uint32_t sy) {
    const uint32_t *g = aal.n;
    struct aal_area a = { { 0, g[AG_SH] - h, 0, g[AG_SW] - w }, { sy, h - sy - sh, sx, w - sx - sw }, 0, 0, w, h, sw, sh, sx, sy, NULL };
    return a;
}

/* The areas (malloc'd, *n of them): woc/map's, woc/panel's, then the
 * catalogue's; and the catalogue's gen ("builtin" without one). */
static struct aal_area *aal_build(int *n, char *gen, size_t gcap) {
    const uint32_t *g = aal.n;
    struct aal_entry *e = NULL;
    int ne = 0;
    char why[160] = "";
    if (aal_catalogue(&e, &ne, gen, gcap, why, sizeof why) < 0) {
        static char said[160];
        if (strcmp(said, why) != 0) { snprintf(said, sizeof said, "%s", why); aal_say("%s: the built-in layouts alone", why); }
        snprintf(gen, gcap, "builtin");
    }
    struct aal_area *t = calloc((size_t)ne + 2, sizeof *t);
    if (!t) { free(e); return NULL; }
    /* woc/map: the registered UI and safe area; the render's crop */
    struct aal_area m = { { g[AG_UY], g[AG_SH] - g[AG_UY] - g[AG_UH], g[AG_UX], g[AG_SW] - g[AG_UX] - g[AG_UW] },
                          { g[AG_FY] - g[AG_UY], g[AG_UY] + g[AG_UH] - g[AG_FY] - g[AG_FH], g[AG_FX] - g[AG_UX], g[AG_UX] + g[AG_UW] - g[AG_FX] - g[AG_FW] },
                          g[AG_CX], g[AG_CY], g[AG_CW], g[AG_CH], 0, 0, 0, 0, strdup("woc/map") };
    /* its safe area in the crop's pixels, cut to it */
    uint32_t x0 = g[AG_FX] > g[AG_CX] ? g[AG_FX] : g[AG_CX], y0 = g[AG_FY] > g[AG_CY] ? g[AG_FY] : g[AG_CY];
    uint32_t x1 = g[AG_FX] + g[AG_FW] < g[AG_CX] + g[AG_CW] ? g[AG_FX] + g[AG_FW] : g[AG_CX] + g[AG_CW];
    uint32_t y1 = g[AG_FY] + g[AG_FH] < g[AG_CY] + g[AG_CH] ? g[AG_FY] + g[AG_FH] : g[AG_CY] + g[AG_CH];
    if (x1 > x0 && y1 > y0) { m.sx = x0 - g[AG_CX]; m.sy = y0 - g[AG_CY]; m.sw = x1 - x0; m.sh = y1 - y0; }
    t[0] = m;
    int k = 1, dropped = 0;
    if (g[AG_SW] >= AAL_PANEL_W && g[AG_SH] >= AAL_PANEL_H) {
        t[1] = aal_area_of(AAL_PANEL_W, AAL_PANEL_H, AAL_PANEL_W, AAL_PANEL_H, 0, 0);
        t[1].ids = strdup("woc/panel");
        k = 2;
    }
    for (int i = 0; i < ne; i++) {
        if (e[i].w > g[AG_SW] || e[i].h > g[AG_SH]) { dropped++; continue; }
        struct aal_area a = aal_area_of(e[i].w, e[i].h, e[i].sw, e[i].sh, e[i].sx, e[i].sy);
        int j = 0;
        for (; j < k; j++) if (ins_eq(&t[j].m, &a.m) && ins_eq(&t[j].c, &a.c)) break;
        if (j == k && k >= AAL_MAX) { dropped++; continue; }
        if (j == k) { a.ids = strdup(e[i].id); t[k++] = a; continue; }
        size_t l = strlen(t[j].ids) + strlen(e[i].id) + 2;
        char *ids = t[j].ids ? malloc(l) : NULL;
        if (ids) { snprintf(ids, l, "%s,%s", t[j].ids, e[i].id); free(t[j].ids); t[j].ids = ids; }
    }
    free(e);
    for (int i = 0; i < k; i++) if (!t[i].ids) { aal_free(t, k); return NULL; }
    if (dropped) aal_say("the catalogue %s: %d layouts left out (larger than the stream, or past %d areas)", gen, dropped, AAL_MAX);
    *n = k;
    return t;
}

/* The session file: the stream and the areas. */
static void aal_session_file(const struct aal_area *t, int n, const char *gen) {
    size_t cap = 96, len = 0;
    for (int i = 0; i < n; i++) cap += 96 + strlen(t[i].ids);
    char *s = malloc(cap);
    if (!s) return;
    len = appendf(s, cap, len, "woclayoutsession 1\nstream %u %u\ngen %s\n", aal.n[AG_SW], aal.n[AG_SH], gen);
    for (int i = 0; i < n; i++) {
        const struct aal_area *a = &t[i];
        len = appendf(s, cap, len, "area %d %u %u %u %u %u %u %u %u %s\n", i, a->w, a->h, a->x, a->y, a->sw, a->sh, a->sx, a->sy, a->ids);
    }
    len = appendf(s, cap, len, "end\n");
    aal_write("aa.session", s, len);
    free(s);
}

/* ---- the listeners (Cinemo's threads) ------------------------------------- */

/* The render's view notice: "view <w> <h> <x> <y> <monotonic ms>",
 * non-blocking, dropped on failure. */
static void aal_notice(uint32_t w, uint32_t h, uint32_t x, uint32_t y) {
    char t[96];
    int l = snprintf(t, sizeof t, "view %u %u %u %u %ld", w, h, x, y, kf_now());
    int saved = errno;
    if (l > 0 && aal_view_fd >= 0)
        (void)sendto(aal_view_fd, t, (size_t)l, MSG_DONTWAIT | MSG_NOSIGNAL, (const struct sockaddr *)&aal_view_addr, aal_view_len);
    errno = saved;
}

static void aal_event(char c) {
    int saved = errno;
    (void)!write(aal_ev[1], &c, 1);
    errno = saved;
}

/* The area the phone's margins and content insets are, under aal_lock;
 * -1 for none. */
static int aal_area_now(void) {
    for (int i = 0; i < aal_n; i++) if (ins_eq(&aal_tab[i].m, &aal_pm) && ins_eq(&aal_tab[i].c, &aal_pc)) return i;
    return -1;
}

static int aal_end_call(void *self, int reason) {
    if (__atomic_load_n(&aal_on, __ATOMIC_ACQUIRE)) {
        lock(&aal_lock);
        aal_live = 0;
        unlock(&aal_lock);
        aal_event('E');
    }
    return ((aal_end_fn)orig_of(*(void ***)self)[aal.n[AF_END]])(self, reason);
}

static int aal_ready_call(void *self, uint32_t display) {
    if (display == aal.n[AF_DISPLAY] && __atomic_load_n(&aal_on, __ATOMIC_ACQUIRE)) aal_event('R');
    return ((aal_ready_fn)orig_of(*(void ***)self)[aal.n[AF_READY]])(self, display);
}

static int aal_ui_call(void *self, uint32_t display, int hm, const struct aal_cins *m, int hc, const struct aal_cins *c, int hs,
                       const struct aal_cins *s, int ht, int theme) {
    if (display == aal.n[AF_DISPLAY] && __atomic_load_n(&aal_on, __ATOMIC_ACQUIRE)) {
        int notice = -1;
        lock(&aal_lock);
        if (aal_live) {
            if (hm && m) ins_take(&aal_pm, m);
            if (hc && c) ins_take(&aal_pc, c);
            if (hs && s) ins_take(&aal_ps, s);
            aal_answers++;
            int now = aal_area_now();
            if (now >= 0 && now != aal_noticed) { aal_noticed = now; notice = now; }
        }
        uint32_t w = 0, h = 0, x = 0, y = 0;
        if (notice >= 0) { w = aal_tab[notice].w; h = aal_tab[notice].h; x = aal_tab[notice].x; y = aal_tab[notice].y; }
        unlock(&aal_lock);
        if (notice >= 0) aal_notice(w, h, x, y);
        aal_event('U');
    }
    return ((aal_ui_fn)orig_of(*(void ***)self)[aal.n[AF_UICONFIG]])(self, display, hm, m, hc, c, hs, s, ht, theme);
}

/* ---- the main loop ------------------------------------------------------------ */

/* The phone's margins and insets, as its answers give them. */
static void aal_phone(struct aal_ins *m, struct aal_ins *c, struct aal_ins *s, unsigned long *answers) {
    lock(&aal_lock);
    *m = aal_pm;
    *c = aal_pc;
    *s = aal_ps;
    if (answers) *answers = aal_answers;
    unlock(&aal_lock);
}

static int aal_timeout(void *data);
static void aal_apply(void);
static int aal_disp_ok(void **vt, void *obj);

/* Sends area idx's parts that differ from the phone's (all of them with
 * all): the setters' result (0 sent; -1 no area), the answers to wait for
 * in *sent. */
static int aal_send(unsigned idx, int all, int *sent) {
    struct aal_ins pm, pc, ps;
    unsigned long answers;
    *sent = 0;
    if (idx >= (unsigned)aal_n) return -1;
    const struct aal_area *a = &aal_tab[idx];
    aal_phone(&pm, &pc, &ps, &answers);
    const int dm = all || !ins_eq(&pm, &a->m), dc = all || !ins_eq(&pc, &a->c), ds = all || !ins_eq(&ps, &a->c);
    if (!dm && !dc && !ds) return 0;
    void **orig = orig_of(*(void ***)aal_obj), *d = NULL;
    if (!orig) return -1;
    int r = ((aal_gd_fn)orig[aal.n[AF_GETDISPLAY]])(aal_obj, &d, aal.n[AF_DISPLAY]);
    if (r != 0 || !d) return r ? r : 0xd;
    void **dvt = NULL;
    if (((uintptr_t)d & 7) || safe_copy(&dvt, d, sizeof dvt) < 0 || !dvt || ((uintptr_t)dvt & 7) || !checked(&aal_disp_types, dvt, d, aal_disp_ok)) {
        aal_off(aal_why[0] ? aal_why : "the cluster display is not CinemoAndroidAutoDisplay of the plan's library");
        return -1;
    }
    struct aal_cins mm = cins_of(&a->m), cc = cins_of(&a->c);
    aal_flight_base = answers;
    if (dm && (r = ((aal_set_fn)dvt[aal.n[AF_MARGINS]])(d, &mm)) == 0) (*sent)++;
    if (!r && dc && (r = ((aal_set_fn)dvt[aal.n[AF_CONTENT]])(d, &cc)) == 0) (*sent)++;
    if (!r && ds && (r = ((aal_set_fn)dvt[aal.n[AF_STABLE]])(d, &cc)) == 0) (*sent)++;
    ((aal_rel_fn)dvt[aal.n[AF_RELEASE]])(d);
    return r;
}

/* A change that was not taken: the session goes back to woc/map's (once)
 * and takes no other area; after AAL_FAILS such sessions, off. */
static void aal_refused(const char *why) {
    aal_say("the phone did not take area %u (%s): woc/map for the rest of the session", aal_target, why);
    aal_active(aal_seq, aal_want, -2);
    aal_seq_done = aal_seq;
    aal_sess_off = 1;
    if (++aal_fails >= AAL_FAILS) aal_say("%d sessions refused a layout: off for the rest of aapd's run after this one", aal_fails);
    /* the phone may have taken it without saying so: all of woc/map's */
    int sent = 0, r = aal_back ? 0 : aal_send(0, 1, &sent);
    aal_back = 1;
    if (r == 0 && sent) {
        aal_flight = sent;
        aal_target = 0;
        unsigned gen = ++aal_flight_gen;
        kf_g_timeout(AAL_REPLY_MS, aal_timeout, (void *)(uintptr_t)gen);
    }
}

/* The answers to the change in flight, when they are all in. */
static void aal_answered(void) {
    struct aal_ins pm, pc, ps;
    unsigned long answers;
    if (!aal_flight) return;
    aal_phone(&pm, &pc, &ps, &answers);
    if (answers - aal_flight_base < (unsigned long)aal_flight) return;
    aal_flight = 0;
    const struct aal_area *a = &aal_tab[aal_target];
    if (aal_back) return;
    if (!ins_eq(&pm, &a->m) || !ins_eq(&pc, &a->c)) { aal_refused("its answer has other margins or insets"); return; }
    aal_apply();
}

static int aal_timeout(void *data) {
    if ((unsigned)(uintptr_t)data == aal_flight_gen && aal_flight) {
        aal_flight = 0;
        if (!aal_back) aal_refused("no answer");
    }
    return 0;
}

/* The area wanted, when the session's cluster display is ready and no
 * change is in flight. */
static void aal_apply(void) {
    if (!__atomic_load_n(&aal_on, __ATOMIC_ACQUIRE)) return;
    if (aal_session && aal_sess_off) {
        if (aal_seq != aal_seq_done) { aal_active(aal_seq, aal_want, -2); aal_seq_done = aal_seq; }
        return;
    }
    if (aal_flight) return;
    if (!aal_session) {
        if (aal_seq != aal_seq_done && aal_seq != aal_seq_waits) { aal_active(aal_seq, aal_want, 0xd); aal_seq_waits = aal_seq; }
        return;
    }
    int sent = 0, r = aal_send(aal_want, 0, &sent);
    if (r == 0 && sent) {
        aal_flight = sent;
        aal_target = aal_want;
        aal_back = 0;
        unsigned gen = ++aal_flight_gen;
        kf_g_timeout(AAL_REPLY_MS, aal_timeout, (void *)(uintptr_t)gen);
    }
    if (aal_seq != aal_seq_done) {
        if (sent || r) aal_say("request %lu: area %u: %s 0x%x", aal_seq, aal_want, sent ? "sent" : "not sent,", (unsigned)r);
        aal_active(aal_seq, aal_want, r);
        aal_seq_done = aal_seq;
    }
    if (r == 0xd) aal_session = 0;   /* no session: the next one starts at OnVideoReady */
}

/* The request on file, when it is newer than the floor. */
static void aal_request(void) {
    char path[PATH_MAX_ + sizeof AAL_REQ + 1], text[64];
    size_t len;
    snprintf(path, sizeof path, "%s/%s", aal.run, AAL_REQ);
    if (read_file(path, text, sizeof text - 1, &len) < 0) return;
    text[len] = 0;
    char *e1, *e2;
    if (strncmp(text, "select ", 7) != 0) return;
    unsigned long seq = strtoul(text + 7, &e1, 10), index = strtoul(e1, &e2, 10);
    if (e1 == text + 7 || e2 == e1 || seq <= aal_seq_floor || seq == aal_seq) return;
    aal_seq = seq;
    if (index >= (unsigned long)aal_n) {
        aal_active(seq, (unsigned)(index > 0xffffffffUL ? 0xffffffffUL : index), -1);
        aal_seq_done = seq;
        return;
    }
    aal_want = (unsigned)index;
    aal_apply();
}

/* A session's cluster display ready: its areas, the phone at woc/map's
 * (aapd's registered margins and insets), and the render told so; the
 * render asks for the area it wants once it has read the session's file
 * (a request written before is another session's). */
static void aal_ready(void) {
    if (aal_session) return;
    int n = 0;
    char gen[24];
    struct aal_area *t = aal_build(&n, gen, sizeof gen);
    if (!t) { aal_say("no memory for the areas"); return; }
    if (aal_fails >= AAL_FAILS) { aal_off("the phone refused a layout in two sessions"); aal_free(t, n); return; }
    struct aal_area *old = aal_tab;
    int oldn = aal_n;
    lock(&aal_lock);
    aal_tab = t;
    aal_n = n;
    aal_pm = t[0].m;
    aal_pc = t[0].c;
    aal_ps = t[0].c;
    aal_noticed = 0;
    aal_live = 1;
    unlock(&aal_lock);
    aal_free(old, oldn);
    aal_session_file(t, n, gen);
    aal_notice(t[0].w, t[0].h, t[0].x, t[0].y);
    aal_session = 1;
    aal_sess_off = 0;
    aal_flight = 0;
    aal_back = 0;
    aal_want = 0;
    aal_seq_floor = aal_seq;
    aal_say("session: %d areas (catalogue %s)", n, gen);
}

static void aal_events(void) {
    char b[64];
    ssize_t n;
    while ((n = read(aal_ev[0], b, sizeof b)) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (b[i] == 'R') aal_ready();
            else if (b[i] == 'E') { aal_session = 0; aal_flight = 0; aal_back = 0; }
            else if (b[i] == 'U') aal_answered();
        }
    }
}

static int aal_on_main(void) {
    if (aal_main) return 1;
    if (aal_main_bad) return 0;
    long tid = syscall(SYS_gettid);
    if (tid != (long)getpid()) {
        aal_main_bad = 1;
        aal_say("glib's main context runs on thread %ld, not aapd's main thread", tid);
        aal_off("no main loop on aapd's main thread");
        return 0;
    }
    return aal_main = 1;
}

static int aal_ev_io(void *chan, int cond, void *data) {
    (void)chan;
    (void)data;
    if (!aal_on_main()) return 0;
    aal_events();
    return !(cond & (KF_IO_ERR | KF_IO_HUP));
}

static int aal_add(void) { return aal_wd = inotify_add_watch(aal_ino, aal.run, IN_CLOSE_WRITE | IN_MOVED_TO | IN_ONLYDIR); }
static int aal_retry(void *data) {
    (void)data;
    if (aal_add() < 0) return 1;
    aal_retrying = 0;
    aal_say("watching %s", aal.run);
    aal_request();
    return 0;
}
static int aal_io(void *chan, int cond, void *data) {
    char buf[2048] __attribute__((aligned(8)));
    int hit = 0, gone = 0;
    (void)chan;
    (void)data;
    if (!aal_on_main()) return 0;
    for (;;) {
        ssize_t n = read(aal_ino, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (ssize_t i = 0; i + (ssize_t)sizeof(struct inotify_event) <= n;) {
            const struct inotify_event *e = (const struct inotify_event *)(buf + i);
            if (e->wd == aal_wd && (e->mask & IN_IGNORED)) gone = 1;
            else if (e->wd == aal_wd && (e->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) && e->len && strcmp(e->name, AAL_REQ) == 0) hit = 1;
            i += (ssize_t)(sizeof *e + e->len);
        }
    }
    if (hit) aal_request();
    if (gone) {
        aal_wd = -1;
        if (!aal_retrying) {
            aal_retrying = 1;
            if (!kf_g_timeout(AAL_RETRY_MS, aal_retry, NULL)) aal_retrying = 0;
        }
    }
    return !(cond & (KF_IO_ERR | KF_IO_HUP));
}

/* The watches, once an object is hooked. */
static void aal_watch_start(void) {
    if (__atomic_exchange_n(&aal_watching, 1, __ATOMIC_ACQ_REL)) return;
    void *ev = kf_g_chan(aal_ev[0]);
    aal_ino = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    void *ino = aal_ino >= 0 ? kf_g_chan(aal_ino) : NULL;
    if (!ev || !ino || !kf_g_watch(ev, KF_IO_IN | KF_IO_ERR | KF_IO_HUP, aal_ev_io, NULL) || !kf_g_watch(ino, KF_IO_IN | KF_IO_ERR | KF_IO_HUP, aal_io, NULL)) {
        aal_off("glib took no watch");
        return;
    }
    if (aal_add() >= 0) { aal_say("on: watching %s", aal.run); return; }
    aal_say("on: %s is not there (%s), looked for every %d s", aal.run, strerror(errno), AAL_RETRY_MS / 1000);
    aal_retrying = 1;
    if (!kf_g_timeout(AAL_RETRY_MS, aal_retry, NULL)) aal_retrying = 0;
}

/* ---- the objects --------------------------------------------------------------- */

/* Whether the loaded object holding a is the line's library build. */
struct aal_lib { uintptr_t a; struct image img; };
static int aal_lib_of(struct dl_phdr_info *info, size_t size, void *data) {
    struct aal_lib *k = data;
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        uintptr_t lo = info->dlpi_addr + p->p_vaddr;
        if (p->p_type == PT_LOAD && k->a >= lo && k->a - lo < p->p_memsz) {
            k->img.base = info->dlpi_addr;
            k->img.phdr = info->dlpi_phdr;
            k->img.phnum = info->dlpi_phnum;
            k->img.found = 1;
            return 1;
        }
    }
    return 0;
}
static int aal_of_build(const void *a) {
    struct aal_lib k = { (uintptr_t)a, { 0, NULL, 0, 0 } };
    const unsigned char *id;
    size_t len;
    dl_iterate_phdr(aal_lib_of, &k);
    return k.img.found && build_id(&k.img, &id, &len) == 0 && len == aal.id_len && memcmp(id, aal.id, len) == 0;
}

/* What a vtable says of its class, for the log: "<name> at <offset>". */
static char aal_what[200];
static const char *aal_class(void **vt) {
    const void *h[2];
    const char *w[2];
    char n[128] = "?";
    if (vt_head(vt, h) == 0 && h[1] && !((uintptr_t)h[1] & 7) && safe_copy(w, h[1], sizeof w) == 0 && w[1]) {
        long len = safe_cstr(n, w[1], sizeof n - 1);
        n[len > 0 && len < (long)sizeof n ? len : 0] = 0;
    }
    snprintf(aal_what, sizeof aal_what, "its class is %s at offset %ld", n[0] ? n : "?", -(long)(intptr_t)h[0]);
    return aal_what;
}

/* The object: class CinemoAndroidAuto, ICinemoAndroidAuto at offset 0, its
 * vtable in the line's library, with the line's slots. */
static int aal_obj_ok(void **vt, void *obj) {
    const void *h[2];
    (void)obj;
    if (vt_head(vt, h) != 0 || h[0] || !ti_named(h[1], "17CinemoAndroidAuto") || !derives(h[1], "18ICinemoAndroidAuto", 4)) {
        aal_why = aal_class(vt);
        return 0;
    }
    if (!aal_of_build(vt)) { aal_why = "its vtable is not in the library build the plan was made for"; return 0; }
    int n = slots_of(vt, VT_MAX);
    if (n <= (int)aal.n[AF_CALLBACKS] || n <= (int)aal.n[AF_GETDISPLAY]) { aal_why = "its vtable is shorter than the plan's slots"; return 0; }
    return 1;
}
/* The cluster display: class CinemoAndroidAutoDisplay,
 * ICinemoAndroidAutoDisplay at offset 0, in the line's library, with the
 * line's slots. */
static int aal_disp_ok(void **vt, void *obj) {
    const void *h[2];
    (void)obj;
    if (vt_head(vt, h) != 0 || h[0] || !ti_named(h[1], "24CinemoAndroidAutoDisplay") || !derives(h[1], "25ICinemoAndroidAutoDisplay", 4)) {
        aal_why = "the cluster display's class is not CinemoAndroidAutoDisplay with ICinemoAndroidAutoDisplay at offset 0";
        return 0;
    }
    if (!aal_of_build(vt)) { aal_why = "the cluster display is not of the library build the plan was made for"; return 0; }
    int n = slots_of(vt, VT_MAX), top = 0;
    const int s[] = { AF_RELEASE, AF_MARGINS, AF_CONTENT, AF_STABLE };
    for (int i = 0; i < 4; i++) if ((int)aal.n[s[i]] > top) top = (int)aal.n[s[i]];
    if (n <= top) { aal_why = "the cluster display's vtable is shorter than the plan's slots"; return 0; }
    return 1;
}

/* A listener whose vtable is want (aapd's) or our copy of it: hooked with
 * our slots; 0, or -1 when it is neither. */
static int aal_hook(void *obj, uintptr_t want, const int *slots, void *const *fns, int k) {
    void **vt;
    if (!obj || ((uintptr_t)obj & 7) || safe_copy(&vt, obj, sizeof vt) < 0) return -1;
    if (orig_of(vt) == (void **)want) return 0;
    if ((uintptr_t)vt != want) return -1;
    int n = slots_of(vt, VT_MAX);
    for (int i = 0; i < k; i++) if (n <= slots[i]) return -1;
    void **copy = copy_of(vt, n, slots, fns, k);
    if (!copy) return -1;
    __atomic_store_n((void ***)obj, copy, __ATOMIC_RELEASE);
    return 0;
}

/* SetCallbacks(a, b, c): of its three listeners, the one whose vtable is
 * aapd's core listener's and the one whose is its video listener's (in
 * whichever place aapd hands them) hooked. */
static int aal_cb_call(void *self, void *a, void *b, void *c) {
    if (__atomic_load_n(&aal_on, __ATOMIC_ACQUIRE)) {
        const int es[] = { (int)aal.n[AF_END] }, vs[] = { (int)aal.n[AF_READY], (int)aal.n[AF_UICONFIG] };
        void *const ef[] = { (void *)aal_end_call }, *const vf[] = { (void *)aal_ready_call, (void *)aal_ui_call };
        void *const l[] = { a, b, c };
        int core = 0, video = 0;
        for (int i = 0; i < 3; i++) {
            if (!core && aal_hook(l[i], aal_base + aal.n[AF_CORE], es, ef, 1) == 0) core = 1;
            else if (!video && aal_hook(l[i], aal_base + aal.n[AF_VIDEO], vs, vf, 2) == 0) video = 1;
        }
        if (!core || !video) {
            if (!__atomic_exchange_n(&said_aal_cb, 1, __ATOMIC_ACQ_REL)) aal_off("aapd's listeners are not the vtables the plan names");
        } else {
            if (!__atomic_exchange_n(&said_aal_cb, 1, __ATOMIC_ACQ_REL)) aal_say("aapd's core and video listeners hooked");
            aal_watch_start();
        }
    }
    return ((aal_cb_fn)orig_of(*(void ***)self)[aal.n[AF_CALLBACKS]])(self, a, b, c);
}

static void *real_create_aa;
EXPORT int woc_create_aa(void **out) __asm__("CinemoCreateAndroidAuto");
int woc_create_aa(void **out) {
    int r = ((create_fn)next(&real_create_aa, "CinemoCreateAndroidAuto"))(out);
    if (r != 0 || !out || !*out || !__atomic_load_n(&aal_on, __ATOMIC_ACQUIRE)) return r;
    void *obj = *out, **vt;
    if (((uintptr_t)obj & 7) || safe_copy(&vt, obj, sizeof vt) < 0 || !vt || ((uintptr_t)vt & 7) || orig_of(vt)) return r;
    if (!checked(&aal_types, vt, obj, aal_obj_ok)) {
        if (!__atomic_exchange_n(&said_aal_obj, 1, __ATOMIC_ACQ_REL)) aal_off(aal_why);
        return r;
    }
    int n = slots_of(vt, VT_MAX);
    const int repl[] = { (int)aal.n[AF_CALLBACKS] };
    void *const fns[] = { (void *)aal_cb_call };
    void **copy = n > 0 && n <= VT_MAX ? copy_of(vt, n, repl, fns, 1) : NULL;
    if (!copy) { aal_off("no copy of aapd's ICinemoAndroidAuto vtable"); return r; }
    __atomic_store_n((void ***)obj, copy, __ATOMIC_RELEASE);
    __atomic_store_n(&aal_obj, obj, __ATOMIC_RELEASE);
    aal_say("aapd's ICinemoAndroidAuto hooked: SetCallbacks slot %u, GetDisplay slot %u", aal.n[AF_CALLBACKS], aal.n[AF_GETDISPLAY]);
    return r;
}

/* Once the plan is applied, for an aa-layouts line: what the hooks need
 * looked up and made, then switched on; a session file an earlier aapd
 * wrote removed. Off, said, when anything is missing. */
static void aal_init(const struct aal_plan *v, uintptr_t base) {
    const char *off = NULL;
    memcpy(&aal, v, sizeof aal);
    aal_base = base;
    if (!dlsym(RTLD_NEXT, "CinemoCreateAndroidAuto")) off = "no CinemoCreateAndroidAuto in this program";
    if (!off) {
        cp_resolve();
        if (!kf_g_chan || !kf_g_watch || !kf_g_timeout) off = "no glib main loop in this program";
        else if (getenv("QT_NO_GLIB") && getenv("QT_NO_GLIB")[0]) off = "QT_NO_GLIB is set: aapd's Qt runs no glib main loop";
        else if (!npipes) off = "no pipe to read through";
        else if (!vmi_type) off = "no libstdc++ typeinfo classes in this program";
    }
    if (!off && pipe2(aal_ev, O_CLOEXEC | O_NONBLOCK) != 0) off = "no pipe for the listeners' events";
    size_t len = strlen(aal.view);
    if (!off && len < sizeof aal_view_addr.sun_path) {
        aal_view_addr.sun_family = AF_UNIX;
        memcpy(aal_view_addr.sun_path, aal.view, len + 1);
        aal_view_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
        aal_view_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    }
    if (!off && aal_view_fd < 0) off = "no socket for the view notices";
    char path[PATH_MAX_ + 32];
    snprintf(path, sizeof path, "%s/aa.session", aal.run);
    unlink(path);
    if (off) { aal_say("off: %s", off); return; }
    aal_say("stream %ux%u, the cluster display %u; waiting for aapd's Android Auto object", aal.n[AG_SW], aal.n[AG_SH], aal.n[AF_DISPLAY]);
    __atomic_store_n(&aal_on, 1, __ATOMIC_RELEASE);
}

/* ---- The cluster's map colours and view ---------------------------------- *
 *
 * (PATCH.md "The cluster's map colours and view".) A carplay plan with a
 * cp-view line gives the CarPlay cluster map the owner's colours (Maps on
 * cluster's Map colours: Auto, Day or Night) at once, and, with Same map
 * view on both screens, describes the displays to the phone so that it
 * takes the cluster for a second centre screen, from the phone's next
 * connection. What the hooks rely on in Cinemo's CarPlay library
 * (libNmeCarPlay) comes from the line (the patcher's cinemo_view_locate.js,
 * from the library on disk, in the order of its FACTS); none of it is used
 * unless the library loaded is the build the line names (GNU build-id).
 *
 *   - carplay makes its ICinemoCarPlay with the Cinemo SDK's
 *     CinemoCreateCarPlay(ICinemoCarPlay **), bound by name, which this
 *     library exports. It calls the SDK's and then, once: takes the library
 *     the object's vtable lies in, which must be the line's build; finds
 *     the one slot of that vtable holding the line's SetNightMode; checks
 *     that the line's call site is a `call rel32` to its
 *     AirPlayCopyServerInfo. Then it points the object at a copy of its
 *     vtable whose SetNightMode is ours (or sets that slot in the copy
 *     another hook made), points the call site at a jump to our /info
 *     builder (a page of ours within 2 GB of it), and starts a thread of
 *     its own. Anything that does not check leaves all of it as it ships;
 *   - SetNightMode (BMW's, the car's day or night for every display) calls
 *     the library's, keeps the mode and wakes the thread;
 *   - the /info builder calls AirPlayCopyServerInfo. When its displays are
 *     two (the centre screen first, the cluster), each a dictionary with a
 *     uuid string, it keeps the cluster's uuid and sets the cluster's
 *     nightMode to the colours in effect (Auto: the car's, when known). With
 *     Same map view on, it builds displayPanels, one panel a display: uid,
 *     widthPixels, heightPixels, widthPhysical and heightPhysical (the
 *     display's, each a whole number in range), properties (the cluster's
 *     ["Instrument Cluster"]) and initialVideoStreams [{originXPixels 0,
 *     originYPixels 0, uuid, zIndex 0}]; reads each value back from what it
 *     built, and only then adds it. Anything that does not check leaves the
 *     dictionary as Cinemo made it;
 *   - the thread watches the settings file's folder (inotify) and looks at
 *     the session every 0.5 s; a state file made empty after carplay started
 *     (patchd starts later at boot) gets the state then. It sends the phone the cluster's nightMode
 *     ({type: setNightMode, params: {nightMode, uuid: <cluster>}}, through
 *     the library's AirPlayReceiverSessionSendCommand under the
 *     implementation's mutex, as the library's own SetNightMode sends its
 *     command) when the colours change, when the car's mode changes while
 *     they are Auto, and when a session starts (its state 2, or another
 *     session object);
 *   - Same map view's safeguard: a phone that does not take the panels
 *     tears its session down and connects again. When an /info answer
 *     would carry panels after PANELS_TRIES - 1 that did, all within
 *     PANELS_WINDOW s, with no session lasting PANELS_LONG s since the first
 *     of them, the panels are left out and the state file says so (patchd
 *     turns the setting off), until the settings turn them on again.
 *
 * The settings file (patchd's, read whole): "wocview 1", "colours
 * auto|day|night", "panels 0|1", "end"; any other text, or none, leaves the
 * cluster's colours as carplay has them (no command, /info's own) and no
 * panels. The state file (made by patchd for carplay's user; written whole,
 * in one write, never created here): "wocviewstate 1", "pid <carplay's>",
 * "hooks on" or "hooks off <why>", "panels-info 0|1|-" (what the last
 * /info had), "panels-dropped 0|1", "end". */

enum { VF_NIGHT, VF_IMPL, VF_MUTEX, VF_STATE, VF_SESSION, VF_VALID, VF_MODE, VF_COMMAND, VF_DICT, VF_KEYCB, VF_VALCB, VF_SET,
       VF_RELEASE, VF_TRUE, VF_FALSE, VF_INFO, VF_SITE, VF_GET, VF_CSTR, VF_CPTR, VF_SETINT, VF_ARRAY, VF_ARRAYCB, VF_APPEND,
       VF_TYPED, VF_COUNT, VF_TYPEDAT, VF_GETINT, VF_ARRAYTYPE, VF_DICTTYPE };

#define VIEW_UTF8 0x8000100u
#define PANELS_TRIES 6
#define PANELS_WINDOW 180
#define PANELS_LONG 20
#define VIEW_TICK_MS 500
#define UUID_LEN 36

/* A cp-view line's fields after its kind: 0, or -1 when one is missing or
 * malformed, or there is one more. Field offsets: the implementation, its
 * mutex and session 8-aligned, its state 4-aligned, all below 64 KiB;
 * addresses not 0. */
static int parse_view(struct view_plan *v, const char *p, const char *nl) {
    size_t l1 = 0, l2 = 0, l3 = 0, more = 0;
    const char *c = field(&p, nl, &l1), *st = field(&p, nl, &l2), *id = field(&p, nl, &l3);
    if (!c || !st || !id || l1 >= PATH_MAX_ || l2 >= PATH_MAX_ || c[0] != '/' || st[0] != '/' || memchr(c, 0, l1) || memchr(st, 0, l2)) return -1;
    long n = unhex(id, l3, v->id, ID_MAX);
    if (n <= 0) return -1;
    for (int i = 0; i < VIEW_FACTS; i++) {
        size_t l;
        const char *f = field(&p, nl, &l);
        uintptr_t x = 0;
        if (!f || l > 2 * sizeof x) return -1;
        for (size_t k = 0; k < l; k++) {
            int h = hexval((unsigned char)f[k]);
            if (h < 0) return -1;
            x = x << 4 | (uintptr_t)h;
        }
        if (!x) return -1;
        v->f[i] = x;
    }
    if (field(&p, nl, &more)) return -1;
    const uintptr_t *f = v->f;
    if ((f[VF_IMPL] & 7) || (f[VF_MUTEX] & 7) || (f[VF_SESSION] & 7) || (f[VF_STATE] & 3) || f[VF_IMPL] > 0xfff8 || f[VF_MUTEX] > 0xfff8 ||
        f[VF_SESSION] > 0xfff8 || f[VF_STATE] > 0xfffc || f[VF_VALID] > 0xffff || f[VF_MODE] > 0xffff) return -1;
    memcpy(v->conf, c, l1);
    v->conf[l1] = 0;
    memcpy(v->state, st, l2);
    v->state[l2] = 0;
    v->id_len = (size_t)n;
    return 0;
}

typedef void *(*cf3_fn)(void *, void *, void *);
typedef void *(*cfdict_fn)(void *, long, const void *, const void *);
typedef void *(*cfarray_fn)(void *, long, const void *);
typedef void (*cfset_fn)(void *, const void *, const void *);
typedef int (*cfsetint_fn)(void *, const void *, int64_t);
typedef void (*cfrel_fn)(const void *);
typedef void (*cfappend_fn)(void *, const void *);
typedef void *(*cfstr_fn)(void *, const char *, unsigned);
typedef const char *(*cfptr_fn)(const void *, unsigned);
typedef void *(*cfget_fn)(const void *, const void *);
typedef void *(*cftyped_fn)(const void *, const void *, unsigned long, int *);
typedef long (*cfcount_fn)(const void *);
typedef void *(*cftypedat_fn)(const void *, long, unsigned long, int *);
typedef int64_t (*cfgetint_fn)(const void *, const void *, int *);
typedef unsigned long (*cftype_fn)(void);
typedef int (*cmd_fn)(void *, void *, void *, void *);
typedef int (*night_fn)(void *, int);
typedef void *(*info_fn)(void *, void *, void *);

static struct view_plan vp;      /* set once by the constructor */
static int view_armed;           /* the line checked; CinemoCreateCarPlay not yet taken */
static uintptr_t view_base;      /* libNmeCarPlay's load address, once taken */
static void *view_obj;           /* the ICinemoCarPlay hooked */
static int view_slot;            /* SetNightMode's slot */
static int view_wake = -1;       /* the thread's pipe: a write wakes it */
#define VA(i) ((void *)(view_base + vp.f[i]))

/* The settings in effect: colours -1 none (the cluster's as carplay has
 * them), 0 Auto, 1 Day, 2 Night; panels 0 or 1. */
static int view_colours = -1, view_panels;
/* The car's mode as BMW last set it (-1: not set) */
static int car_mode = -1;
/* The cluster's uuid, as the last /info had it */
static char cluster_uuid[UUID_LEN + 1];
static int uuid_lock;
/* the keys, made once; the string objects' first two header bytes */
enum { K_DISPLAYS, K_UUID, K_UID, K_NIGHT, K_TYPE, K_SETNIGHT, K_PARAMS, K_PANELS, K_WPX, K_HPX, K_WMM, K_HMM, K_PROPS, K_STREAMS,
       K_OX, K_OY, K_Z, K_CLUSTER, KEYS };
static const char *const key_text[KEYS] = { "displays", "uuid", "uid", "nightMode", "type", "setNightMode", "params", "displayPanels",
    "widthPixels", "heightPixels", "widthPhysical", "heightPhysical", "properties", "initialVideoStreams", "originXPixels",
    "originYPixels", "zIndex", "Instrument Cluster" };
static void *key[KEYS];
static unsigned char str_head[2];
/* Same map view's safeguard: when each of the last /info answers with
 * panels went out, whether they are left out, and when a session that
 * started last lasted PANELS_LONG s */
static long panels_at[PANELS_TRIES];
static int panels_n, panels_dropped, panels_said, panels_info = -1;
static long long_at;
static int state_lock;
static char view_why[160];

static long mono_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec;
}

static void __attribute__((format(printf, 1, 2))) view_say(const char *fmt, ...) {
    char line[300];
    int n = snprintf(line, sizeof line, "wocpatch: cluster view: ");
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    n += m < (int)(sizeof line - (size_t)n - 1) ? m : (int)(sizeof line - (size_t)n - 2);
    line[n++] = '\n';
    int saved = errno;
    (void)!write(2, line, (size_t)n);
    errno = saved;
}

/* The state file, whole, in one write. */
static void view_state(void) {
    char out[300];
    lock(&state_lock);
    int info = panels_info, dropped = panels_dropped;
    int n = snprintf(out, sizeof out, "wocviewstate 1\npid %ld\nhooks %s%s\npanels-info %s\npanels-dropped %d\nend\n", (long)getpid(),
                     view_why[0] ? "off " : "on", view_why, info < 0 ? "-" : info ? "1" : "0", dropped);
    unlock(&state_lock);
    if (n <= 0 || n >= (int)sizeof out) return;
    int saved = errno, fd = open(vp.state, O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW);
    if (fd >= 0) { (void)!write(fd, out, (size_t)n); close(fd); }
    errno = saved;
}

static void view_off(const char *why) {
    lock(&state_lock);
    snprintf(view_why, sizeof view_why, "%s", why);
    for (char *c = view_why; *c; c++) if (*c == '\n') *c = ' ';
    unlock(&state_lock);
    view_say("off: %s", why);
    view_state();
}

/* The settings file: 0 when it is whole and one of its forms; else -1,
 * colours -1 and no panels. */
static int view_read(int *colours, int *panels) {
    static const char *const names[3] = { "auto", "day", "night" };
    char t[128], want[128];
    size_t n;
    *colours = -1;
    *panels = 0;
    if (read_file(vp.conf, t, sizeof t - 1, &n) < 0) return -1;
    t[n] = 0;
    for (int c = 0; c < 3; c++)
        for (int p = 0; p < 2; p++) {
            snprintf(want, sizeof want, "wocview 1\ncolours %s\npanels %d\nend\n", names[c], p);
            if (strcmp(t, want) == 0) { *colours = c; *panels = p; return 0; }
        }
    return -1;
}

/* The cluster's mode for the colours in effect: 0 day, 1 night, -1 not known. */
static int cluster_mode(void) {
    int c = __atomic_load_n(&view_colours, __ATOMIC_ACQUIRE);
    if (c < 0) return -1;
    if (c == 1) return 0;
    if (c == 2) return 1;
    int m = __atomic_load_n(&car_mode, __ATOMIC_ACQUIRE);
    if (m >= 0) return m;
    unsigned char vm[2];
    char *impl = (char *)view_obj + vp.f[VF_IMPL];
    if (safe_copy(&vm[0], impl + vp.f[VF_VALID], 1) < 0 || safe_copy(&vm[1], impl + vp.f[VF_MODE], 1) < 0) return -1;
    return vm[0] == 1 && vm[1] <= 1 ? vm[1] : -1;
}

/* Whether o is a string object of the library's (its header's first two bytes). */
static int is_string(const void *o) {
    unsigned char h[2];
    return o && !((uintptr_t)o & 7) && safe_copy(h, o, 2) == 0 && h[0] == str_head[0] && h[1] == str_head[1];
}

/* The uuid string of display d into out (UUID_LEN + 1): 0, or -1. */
static int uuid_of(const void *d, char *out) {
    void *u = ((cfget_fn)VA(VF_GET))(d, key[K_UUID]);
    if (!is_string(u)) return -1;
    const char *p = ((cfptr_fn)VA(VF_CPTR))(u, VIEW_UTF8);
    if (!p || safe_cstr(out, p, UUID_LEN + 1) != UUID_LEN) return -1;
    out[UUID_LEN] = 0;
    for (int i = 0; i < UUID_LEN; i++) {
        int dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? out[i] != '-' : hexval((unsigned char)(out[i] | 0x20)) < 0) return -1;
    }
    return 0;
}

/* Sends the phone the cluster's mode, from the thread. */
static void send_cluster(const char *why) {
    char uuid[UUID_LEN + 1];
    int m = cluster_mode();
    lock(&uuid_lock);
    memcpy(uuid, cluster_uuid, sizeof uuid);
    unlock(&uuid_lock);
    if (m < 0 || !uuid[0]) return;
    char *impl = (char *)view_obj + vp.f[VF_IMPL];
    void *boolean, *u = ((cfstr_fn)VA(VF_CSTR))(NULL, uuid, VIEW_UTF8);
    if (!u || safe_copy(&boolean, (void *)(view_base + (m ? vp.f[VF_TRUE] : vp.f[VF_FALSE])), sizeof boolean) < 0 || !boolean) {
        if (u) ((cfrel_fn)VA(VF_RELEASE))(u);
        return;
    }
    void *cmd = ((cfdict_fn)VA(VF_DICT))(NULL, 0, VA(VF_KEYCB), VA(VF_VALCB));
    void *params = ((cfdict_fn)VA(VF_DICT))(NULL, 0, VA(VF_KEYCB), VA(VF_VALCB));
    int r = -1, sent = 0;
    if (cmd && params) {
        ((cfset_fn)VA(VF_SET))(cmd, key[K_TYPE], key[K_SETNIGHT]);
        ((cfset_fn)VA(VF_SET))(params, key[K_NIGHT], boolean);
        ((cfset_fn)VA(VF_SET))(params, key[K_UUID], u);
        ((cfset_fn)VA(VF_SET))(cmd, key[K_PARAMS], params);
        pthread_mutex_t *mx = (pthread_mutex_t *)(impl + vp.f[VF_MUTEX]);
        pthread_mutex_lock(mx);
        int state = 0;
        void *holder = NULL, *session = NULL;
        if (safe_copy(&state, impl + vp.f[VF_STATE], sizeof state) == 0 && state == 2 &&
            safe_copy(&holder, impl + vp.f[VF_SESSION], sizeof holder) == 0 && holder && !((uintptr_t)holder & 7) &&
            safe_copy(&session, holder, sizeof session) == 0 && session) {
            r = ((cmd_fn)VA(VF_COMMAND))(session, cmd, NULL, NULL);
            sent = 1;
        }
        pthread_mutex_unlock(mx);
    }
    if (params) ((cfrel_fn)VA(VF_RELEASE))(params);
    if (cmd) ((cfrel_fn)VA(VF_RELEASE))(cmd);
    ((cfrel_fn)VA(VF_RELEASE))(u);
    if (sent) view_say("the cluster's map %s (%s): sent, %d", m ? "night" : "day", why, r);
}

/* ICinemoCarPlay::SetNightMode, BMW's. */
static int view_night(void *self, int mode) {
    int r = ((night_fn)orig_of(*(void ***)self)[view_slot])(self, mode);
    if (mode == 0 || mode == 1) __atomic_store_n(&car_mode, mode, __ATOMIC_RELEASE);
    if (__atomic_load_n(&view_colours, __ATOMIC_ACQUIRE) == 0) { char c = 'n'; (void)!write(view_wake, &c, 1); }
    return r;
}

/* One display's panel, built and read back: its dictionary, or NULL. */
static void *panel_of(const void *d, int cluster) {
    static const int sizes[4] = { K_WPX, K_HPX, K_WMM, K_HMM };
    int64_t v[4];
    char uuid[UUID_LEN + 1];
    for (int i = 0; i < 4; i++) {
        int err = 0;
        v[i] = ((cfgetint_fn)VA(VF_GETINT))(d, key[sizes[i]], &err);
        if (err || v[i] < 1 || v[i] > 10000) return NULL;
    }
    if (uuid_of(d, uuid) < 0) return NULL;
    void *p = ((cfdict_fn)VA(VF_DICT))(NULL, 0, VA(VF_KEYCB), VA(VF_VALCB));
    void *u = ((cfstr_fn)VA(VF_CSTR))(NULL, uuid, VIEW_UTF8);
    void *props = ((cfarray_fn)VA(VF_ARRAY))(NULL, 0, VA(VF_ARRAYCB));
    void *streams = ((cfarray_fn)VA(VF_ARRAY))(NULL, 0, VA(VF_ARRAYCB));
    void *st = ((cfdict_fn)VA(VF_DICT))(NULL, 0, VA(VF_KEYCB), VA(VF_VALCB));
    int ok = p && u && props && streams && st;
    if (ok) {
        ((cfset_fn)VA(VF_SET))(p, key[K_UID], u);
        for (int i = 0; i < 4; i++) ok &= ((cfsetint_fn)VA(VF_SETINT))(p, key[sizes[i]], v[i]) == 0;
        if (cluster) ((cfappend_fn)VA(VF_APPEND))(props, key[K_CLUSTER]);
        ((cfset_fn)VA(VF_SET))(p, key[K_PROPS], props);
        ok &= ((cfsetint_fn)VA(VF_SETINT))(st, key[K_OX], 0) == 0;
        ok &= ((cfsetint_fn)VA(VF_SETINT))(st, key[K_OY], 0) == 0;
        ok &= ((cfsetint_fn)VA(VF_SETINT))(st, key[K_Z], 0) == 0;
        ((cfset_fn)VA(VF_SET))(st, key[K_UUID], u);
        ((cfappend_fn)VA(VF_APPEND))(streams, st);
        ((cfset_fn)VA(VF_SET))(p, key[K_STREAMS], streams);
    }
    /* read back: every value as set */
    if (ok) {
        char back[UUID_LEN + 1];
        int err = 0;
        void *uid = ((cfget_fn)VA(VF_GET))(p, key[K_UID]);
        const char *t = is_string(uid) ? ((cfptr_fn)VA(VF_CPTR))(uid, VIEW_UTF8) : NULL;
        ok = t && safe_cstr(back, t, UUID_LEN + 1) == UUID_LEN && memcmp(back, uuid, UUID_LEN) == 0;
        for (int i = 0; ok && i < 4; i++) ok = ((cfgetint_fn)VA(VF_GETINT))(p, key[sizes[i]], &err) == v[i] && !err;
        void *a = ok ? ((cftyped_fn)VA(VF_TYPED))(p, key[K_PROPS], ((cftype_fn)VA(VF_ARRAYTYPE))(), &err) : NULL;
        ok = ok && a && !err && ((cfcount_fn)VA(VF_COUNT))(a) == (cluster ? 1 : 0);
        void *s = ok ? ((cftyped_fn)VA(VF_TYPED))(p, key[K_STREAMS], ((cftype_fn)VA(VF_ARRAYTYPE))(), &err) : NULL;
        ok = ok && s && !err && ((cfcount_fn)VA(VF_COUNT))(s) == 1;
        void *e = ok ? ((cftypedat_fn)VA(VF_TYPEDAT))(s, 0, ((cftype_fn)VA(VF_DICTTYPE))(), &err) : NULL;
        ok = ok && e && !err && ((cfget_fn)VA(VF_GET))(e, key[K_UUID]) == u;
        for (int i = K_OX; ok && i <= K_Z; i++) ok = ((cfgetint_fn)VA(VF_GETINT))(e, key[i], &err) == 0 && !err;
    }
    if (st) ((cfrel_fn)VA(VF_RELEASE))(st);
    if (streams) ((cfrel_fn)VA(VF_RELEASE))(streams);
    if (props) ((cfrel_fn)VA(VF_RELEASE))(props);
    if (u) ((cfrel_fn)VA(VF_RELEASE))(u);
    if (!ok && p) { ((cfrel_fn)VA(VF_RELEASE))(p); p = NULL; }
    return p;
}

/* Same map view's safeguard, at each /info answer with panels: 1 to leave
 * them out from now on. */
static int panels_fail(void) {
    long now = mono_s();
    lock(&state_lock);
    if (panels_n && long_at >= panels_at[0]) panels_n = 0;
    if (panels_n == PANELS_TRIES) { memmove(panels_at, panels_at + 1, sizeof panels_at - sizeof panels_at[0]); panels_n--; }
    panels_at[panels_n++] = now;
    while (panels_n && now - panels_at[0] > PANELS_WINDOW) { memmove(panels_at, panels_at + 1, sizeof panels_at - sizeof panels_at[0]); panels_n--; }
    int drop = panels_n >= PANELS_TRIES;
    if (drop) panels_dropped = 1;
    unlock(&state_lock);
    return drop;
}

/* AirPlayCopyServerInfo's one call, pointed here. */
static void *view_info(void *a, void *b, void *c) {
    void *info = ((info_fn)VA(VF_INFO))(a, b, c);
    if (!info) return info;
    int err = 0, panels = 0;
    char uuid[UUID_LEN + 1];
    void *arr = ((cftyped_fn)VA(VF_TYPED))(info, key[K_DISPLAYS], ((cftype_fn)VA(VF_ARRAYTYPE))(), &err);
    long n = arr && !err ? ((cfcount_fn)VA(VF_COUNT))(arr) : -1;
    void *d[2] = { NULL, NULL };
    for (int i = 0; n == 2 && i < 2; i++) {
        err = 0;
        d[i] = ((cftypedat_fn)VA(VF_TYPEDAT))(arr, i, ((cftype_fn)VA(VF_DICTTYPE))(), &err);
        if (err) d[i] = NULL;
    }
    if (n != 2 || !d[0] || !d[1] || uuid_of(d[1], uuid) < 0) {
        static int said;
        if (!__atomic_exchange_n(&said, 1, __ATOMIC_ACQ_REL)) view_say("/info: not two displays with a uuid (%ld): left as it is", n);
        return info;
    }
    lock(&uuid_lock);
    memcpy(cluster_uuid, uuid, sizeof uuid);
    unlock(&uuid_lock);
    int m = cluster_mode();
    if (m >= 0) ((cfsetint_fn)VA(VF_SETINT))(d[1], key[K_NIGHT], m);
    if (__atomic_load_n(&view_panels, __ATOMIC_ACQUIRE) && !__atomic_load_n(&panels_dropped, __ATOMIC_ACQUIRE)) {
        void *list = ((cfarray_fn)VA(VF_ARRAY))(NULL, 0, VA(VF_ARRAYCB));
        void *p0 = list ? panel_of(d[0], 0) : NULL, *p1 = p0 ? panel_of(d[1], 1) : NULL;
        if (p0 && p1) {
            ((cfappend_fn)VA(VF_APPEND))(list, p0);
            ((cfappend_fn)VA(VF_APPEND))(list, p1);
            err = 0;
            if (((cfcount_fn)VA(VF_COUNT))(list) == 2) {
                if (panels_fail()) view_say("/info: the phone kept ending its sessions after displayPanels: they are left out from now on");
                else {
                    ((cfset_fn)VA(VF_SET))(info, key[K_PANELS], list);
                    panels = 1;
                }
            }
        } else {
            view_say("/info: the displays' panels did not check: left out");
        }
        if (p1) ((cfrel_fn)VA(VF_RELEASE))(p1);
        if (p0) ((cfrel_fn)VA(VF_RELEASE))(p0);
        if (list) ((cfrel_fn)VA(VF_RELEASE))(list);
    }
    lock(&state_lock);
    int changed = panels_info != panels || panels_said != panels_dropped;
    panels_info = panels;
    panels_said = panels_dropped;
    unlock(&state_lock);
    if (changed) view_state();
    return info;
}

/* The thread: the settings file, the session, and what to send. */
static void *view_thread(void *arg) {
    char dir[PATH_MAX_], buf[2048] __attribute__((aligned(8)));
    const char *slash = strrchr(vp.conf, '/'), *base = slash + 1, *state_base = strrchr(vp.state, '/') + 1;
    int restate = 1;
    size_t dl = slash == vp.conf ? 1 : (size_t)(slash - vp.conf);
    char *impl = (char *)view_obj + vp.f[VF_IMPL];
    int fd = (int)(intptr_t)arg, last_state = 0;
    void *last_session = NULL;
    long started = 0;
    memcpy(dir, vp.conf, dl);
    dir[dl] = 0;
    int ino = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (ino >= 0 && inotify_add_watch(ino, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE) < 0) { close(ino); ino = -1; }
    if (ino < 0) view_say("%s cannot be watched: settings are read every %d ms", dir, VIEW_TICK_MS);
    for (int reread = 1;;) {
        if (reread) {
            int c, p, was_c = __atomic_load_n(&view_colours, __ATOMIC_ACQUIRE);
            (void)view_read(&c, &p);
            if (p && !__atomic_load_n(&view_panels, __ATOMIC_ACQUIRE)) {
                /* turned on again: the safeguard starts afresh */
                lock(&state_lock);
                int was = panels_dropped;
                panels_dropped = panels_n = 0;
                unlock(&state_lock);
                if (was) view_state();
            }
            __atomic_store_n(&view_colours, c, __ATOMIC_RELEASE);
            __atomic_store_n(&view_panels, p, __ATOMIC_RELEASE);
            if (c != was_c) send_cluster("the colours changed");
            reread = 0;
        }
        struct pollfd pf[2] = { { fd, POLLIN, 0 }, { ino, POLLIN, 0 } };
        int r = poll(pf, ino >= 0 ? 2 : 1, VIEW_TICK_MS);
        if (r > 0 && (pf[0].revents & POLLIN)) {
            while (read(fd, buf, sizeof buf) > 0) {}
            send_cluster("the car's mode");
        }
        if (ino >= 0 && r > 0 && (pf[1].revents & POLLIN)) {
            ssize_t got;
            while ((got = read(ino, buf, sizeof buf)) > 0)
                for (ssize_t i = 0; i + (ssize_t)sizeof(struct inotify_event) <= got;) {
                    const struct inotify_event *e = (const struct inotify_event *)(buf + i);
                    if ((e->mask & IN_Q_OVERFLOW) || (e->len && strcmp(e->name, base) == 0)) reread = 1;
                    if (e->len && strcmp(e->name, state_base) == 0) restate = 1;
                    i += (ssize_t)(sizeof *e + e->len);
                }
        }
        if (ino < 0) reread = restate = 1;
        /* the state file made after carplay started (patchd's start): written now */
        struct stat sst;
        if (restate && stat(vp.state, &sst) == 0 && sst.st_size == 0) view_state();
        restate = 0;
        /* the session: started, another one, or lasting */
        int state = 0;
        void *session = NULL;
        if (safe_copy(&state, impl + vp.f[VF_STATE], sizeof state) < 0) state = 0;
        if (state == 2 && safe_copy(&session, impl + vp.f[VF_SESSION], sizeof session) < 0) session = NULL;
        if (state == 2 && (last_state != 2 || session != last_session)) {
            started = mono_s();
            send_cluster("a session started");
        }
        if (state == 2 && started && mono_s() - started >= PANELS_LONG) {
            lock(&state_lock);
            long_at = mono_s();
            unlock(&state_lock);
            started = 0;
        }
        last_state = state;
        last_session = session;
    }
    return NULL;
}

/* Writes the 4 bytes at a, in a code page of the library (prot its
 * segment's protection): 0, or -1 with nothing changed. */
static int code_patch(unsigned char *a, const unsigned char *b, int prot) {
    static const char msg[] = "wocpatch: a page could not get its protection back; aborting\n";
    uintptr_t pg = (uintptr_t)a & ~(uintptr_t)(PAGE - 1);
    size_t len = ((uintptr_t)a + 4 - pg) > PAGE ? 2 * PAGE : PAGE;
    unsigned char old[4];
    memcpy(old, a, 4);
    if (mprotect((void *)pg, len, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return -1;
    memcpy(a, b, 4);
    int ok = memcmp(a, b, 4) == 0;
    if (!ok) memcpy(a, old, 4);
    if (mprotect((void *)pg, len, prot) != 0) {
        memcpy(a, old, 4);
        if (mprotect((void *)pg, len, prot) != 0) { (void)!write(2, msg, sizeof msg - 1); abort(); }
        return -1;
    }
    return ok ? 0 : -1;
}

/* The loaded object holding o->a: its image. */
static int lib_of(struct dl_phdr_info *info, size_t size, void *data) {
    struct { uintptr_t a; struct image img; } *o = data;
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        uintptr_t lo = info->dlpi_addr + p->p_vaddr;
        if (p->p_type == PT_LOAD && o->a >= lo && o->a - lo < p->p_memsz) {
            o->img.base = info->dlpi_addr;
            o->img.phdr = info->dlpi_phdr;
            o->img.phnum = info->dlpi_phnum;
            o->img.found = 1;
            return 1;
        }
    }
    return 0;
}

/* The protection of the library's executable segment holding [va, va+n), or -1. */
static int exec_seg(const struct image *img, uintptr_t va, size_t n) {
    for (int j = 0; j < img->phnum; j++) {
        const ElfW(Phdr) *p = &img->phdr[j];
        if (p->p_type == PT_LOAD && (p->p_flags & PF_X) && va >= p->p_vaddr && va - p->p_vaddr <= p->p_filesz && n <= p->p_filesz - (va - p->p_vaddr))
            return PROT_EXEC | (p->p_flags & PF_R ? PROT_READ : 0);
    }
    return -1;
}

/* A page of ours within 2 GB of a, holding `jmp [rip+0] ; <to>`: its
 * address, or NULL. */
static unsigned char *near_stub(uintptr_t a, uintptr_t to) {
    static const unsigned char jmp[6] = { 0xff, 0x25, 0, 0, 0, 0 };
    for (uintptr_t d = 1u << 20; d < (1u << 30); d <<= 1) {
        for (int side = 0; side < 2; side++) {
            uintptr_t hint = side ? (a & ~(uintptr_t)(PAGE - 1)) + d : (a & ~(uintptr_t)(PAGE - 1)) - d;
            if (!side && hint > a) continue;
            unsigned char *s = mmap((void *)hint, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (s == MAP_FAILED) continue;
            intptr_t dist = (intptr_t)((uintptr_t)s - (a + 5));
            if (dist > INT32_MAX - PAGE || dist < INT32_MIN + PAGE) { munmap(s, PAGE); continue; }
            memcpy(s, jmp, sizeof jmp);
            memcpy(s + sizeof jmp, &to, sizeof to);
            if (mprotect(s, PAGE, PROT_READ | PROT_EXEC) != 0) { munmap(s, PAGE); return NULL; }
            return s;
        }
    }
    return NULL;
}

/* carplay's ICinemoCarPlay, made: every hook set, or none. */
static void view_take(void *obj) {
    void **vt;
    char why[120];
    struct { uintptr_t a; struct image img; } o;
    const unsigned char *id;
    size_t idlen;
    if (((uintptr_t)obj & 7) || safe_copy(&vt, obj, sizeof vt) < 0 || !vt || ((uintptr_t)vt & 7)) { view_off("the ICinemoCarPlay cannot be read"); return; }
    void **own = orig_of(vt), **real = own ? own : vt;
    memset(&o, 0, sizeof o);
    o.a = (uintptr_t)real;
    dl_iterate_phdr(lib_of, &o);
    if (!o.img.found || build_id(&o.img, &id, &idlen) != 0 || idlen != vp.id_len || memcmp(id, vp.id, idlen) != 0) {
        view_off("libNmeCarPlay is not the build the plan was made for");
        return;
    }
    view_base = o.img.base;
    int n = slots_of(real, VT_MAX), slot = -1, hits = 0;
    for (int i = 0; i < n && n <= VT_MAX; i++) {
        void *f;
        if (safe_copy(&f, real + i, sizeof f) == 0 && (uintptr_t)f == view_base + vp.f[VF_NIGHT]) { slot = i; hits++; }
    }
    unsigned char *site = (unsigned char *)(view_base + vp.f[VF_SITE]);
    int prot = exec_seg(&o.img, vp.f[VF_SITE], 5);
    int32_t rel;
    if (hits != 1) { snprintf(why, sizeof why, "SetNightMode is in %d slots of its vtable", hits); view_off(why); return; }
    if (prot < 0 || exec_seg(&o.img, vp.f[VF_INFO], 1) < 0 || site[0] != 0xe8 || (memcpy(&rel, site + 1, 4), (uintptr_t)(site + 5 + rel)) != view_base + vp.f[VF_INFO]) {
        view_off("the /info call site is not a call of AirPlayCopyServerInfo");
        return;
    }
    for (int i = 0; i < KEYS; i++) {
        key[i] = ((cfstr_fn)VA(VF_CSTR))(NULL, key_text[i], VIEW_UTF8);
        if (!key[i]) { view_off("no strings"); return; }
    }
    if (safe_copy(str_head, key[K_UUID], 2) < 0 || !is_string(key[K_DISPLAYS])) { view_off("its strings cannot be read"); return; }
    int pf[2];
    if (pipe2(pf, O_CLOEXEC | O_NONBLOCK) != 0) { view_off("no pipe"); return; }
    unsigned char *stub = near_stub((uintptr_t)site, (uintptr_t)view_info);
    if (!stub) { close(pf[0]); close(pf[1]); view_off("no page near the /info call site"); return; }
    void **copy = NULL;
    view_slot = slot;
    view_obj = obj;
    view_wake = pf[1];
    if (own) {
        __atomic_store_n(&vt[slot], (void *)view_night, __ATOMIC_RELEASE);   /* our copy, another hook's */
    } else {
        int r1[1] = { slot };
        void *const fns[] = { (void *)view_night };
        copy = copy_of(vt, n, r1, fns, 1);
        if (!copy) { munmap(stub, PAGE); close(pf[0]); close(pf[1]); view_off("no copy of its vtable"); return; }
    }
    int32_t to = (int32_t)((intptr_t)stub - (intptr_t)(site + 5));
    if (code_patch(site + 1, (const unsigned char *)&to, prot) < 0) {
        if (own) __atomic_store_n(&vt[slot], real[slot], __ATOMIC_RELEASE);
        munmap(stub, PAGE);
        close(pf[0]);
        close(pf[1]);
        view_off("the /info call site could not be written");
        return;
    }
    if (copy) __atomic_store_n((void ***)obj, copy, __ATOMIC_RELEASE);
    sigset_t all, old;
    pthread_attr_t at;
    pthread_t t;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    int r = pthread_attr_init(&at);
    if (r == 0) {
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 128 * 1024);
        r = pthread_create(&t, &at, view_thread, (void *)(intptr_t)pf[0]);
        pthread_attr_destroy(&at);
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    if (r != 0) view_say("no thread (%s): the colours apply at the next connection only", strerror(r));
    view_say("on: SetNightMode slot %d, /info at %p", slot, (void *)site);
    view_state();
}

/* The plan's cp-view line, once the plan is applied. */
static void view_init(const struct view_plan *v) {
    vp = *v;
    if (!dlsym(RTLD_NEXT, "CinemoCreateCarPlay")) { view_off("no CinemoCreateCarPlay in this program"); return; }
    if (!npipes) { view_off("no pipe to read through"); return; }   /* cp_resolve's */
    __atomic_store_n(&view_armed, 1, __ATOMIC_RELEASE);
}

/* CinemoCreateCarPlay: the SDK's, then the keyframe request's and the
 * layouts' hooks (cp_hook), then the cluster view's, which sets its slot in
 * the vtable copy cp_hook made (cp_hook leaves an object whose vtable is
 * already a copy alone). */
static void *real_create_cp;
EXPORT int woc_create_cp(void **out) __asm__("CinemoCreateCarPlay");
int woc_create_cp(void **out) {
    int r = ((create_fn)next(&real_create_cp, "CinemoCreateCarPlay"))(out);
    if (r != 0 || !out || !*out) return r;
    cp_hook(*out);
    if (__atomic_exchange_n(&view_armed, 0, __ATOMIC_ACQ_REL)) view_take(*out);
    return r;
}

__attribute__((constructor)) static void wocpatch_init(void) {
    resolve_all();
    const char *path = getenv("WOC_PATCH_PLAN");
    if (!path) return;
    struct image img = { 0 };
    dl_iterate_phdr(first_object, &img);
    if (!img.found) return;
    struct scratch *s = mmap(NULL, sizeof *s, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (s == MAP_FAILED) {
        static const char msg[] = "wocpatch: not applied: cannot map scratch buffer\n";
        (void)!write(2, msg, sizeof msg - 1);
        return;
    }
    const unsigned char *id;
    size_t idlen;
    size_t size;
    int applied = 0;
    /* A plan that cannot be read names no program: the line goes to
     * stderr, and the result file, which may be another process's, stays
     * as it is. Not the plan's program: nothing, not even a result. */
    if (read_file(path, s->text, sizeof s->text, &size) < 0) {
        int l = snprintf(s->line, sizeof s->line, "wocpatch: not applied: plan %s: %s\n", path, strerror(errno));
        if (l > 0) (void)!write(2, s->line, (size_t)(l < (int)sizeof s->line ? l : (int)sizeof s->line - 1));
    } else if (parse_plan(s, s->text, size) < 0) {
        int l = snprintf(s->line, sizeof s->line, "wocpatch: not applied: %s\n", s->why);
        if (l > 0) (void)!write(2, s->line, (size_t)(l < (int)sizeof s->line ? l : (int)sizeof s->line - 1));
    } else if (build_id(&img, &id, &idlen) == 0 && idlen == s->plan.build_id_len &&
               memcmp(id, s->plan.build_id, idlen) == 0) {
        if (place(s, &img) < 0 || apply(s) < 0) {
            report(s, 0);
        } else {
            memcpy(active, s->plan.redirects, sizeof active);
            __atomic_store_n(&nactive, s->plan.nr, __ATOMIC_RELEASE);
            for (int i = 0; i < s->plan.nr; i++)
                if (strcmp(s->plan.redirects[i].from, "/etc/aapd.conf") == 0) __atomic_store_n(&rcvbuf_armed, 1, __ATOMIC_RELEASE);
            report(s, 1);
            applied = 1;
            guidance_init();
            if (dlsym(RTLD_NEXT, "CinemoCreateCarPlay")) {
                cp_resolve();
                kf_init();
                if (s->plan.has_layouts) lay_init(&s->plan.layouts);
            }
            if (s->plan.has_view) view_init(&s->plan.view);
            if (s->plan.has_aal) aal_init(&s->plan.aal, img.base);
        }
    }
    munmap(s, sizeof *s);
#ifdef WOC_TEST_CRASH
    /* Test builds only (make test-preload): an armed start that crashes. */
    if (applied) abort();
#else
    (void)applied;
#endif
}
