// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The map's layout state (layout_state.h): the session table, the catalogue
 * and the view notice parsed, garbled ones refused; the switch rule (an IDR
 * soon after the notice, else a frame arriving an interval after it); the
 * active area from the session's start and from each notice, stale ones and
 * unknown rects ignored; what is served for woc/map, the panel and a layout
 * only the catalogue has; the select request once per session and on each
 * change of the wanted area, coalesced; a changed file seen by its stamp. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <fstream>
#include <string>
#include <vector>

#include "layout_state.h"

using namespace woc;

static int failures = 0;

static void expect(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

static const char kBuiltins[] =
    "woclayoutsession 1\n"
    "gen builtin\n"
    "area 0 1088 480 0 0 1000 400 44 40 woc/map\n"
    "area 1 1920 720 0 0 1920 720 0 0 woc/panel\n"
    "end\n";

static const char kWithApp[] =
    "woclayoutsession 1\n"
    "gen 0123456789abcdef\n"
    "area 0 1088 480 0 0 1000 400 44 40 woc/map\n"
    "area 1 1920 720 0 0 1920 720 0 0 woc/panel,robertn_cluster/full\n"
    "area 2 1632 720 0 0 1000 560 316 80 robertn_cluster/wide\n"
    "end\n";

static LayoutSession session(const char *text)
{
    LayoutSession s;
    expect(parse_session(text, &s) == nullptr, "a valid session parses");
    return s;
}

static ViewNotice notice(uint32_t w, uint32_t h, int64_t ms)
{
    ViewNotice n;
    n.w = w;
    n.h = h;
    n.ms = ms;
    return n;
}

int main()
{
    {
        LayoutSession s = session(kWithApp);
        expect(s.declared && s.gen == "0123456789abcdef" && s.areas.size() == 3, "session: its areas");
        expect(s.areas[1].ids.size() == 2 && s.areas[1].serves("robertn_cluster/full") && s.areas[2].w == 1632,
               "session: an area's layouts and size");
        expect(parse_session("woclayoutsession 1\noff the gate is closed\nend\n", &s) == nullptr && !s.declared &&
                   s.off == "the gate is closed",
               "session: off, with why");
        const char *garbled[] = {
            "",
            "woclayoutsession 2\noff x\nend\n",
            "woclayoutsession 1\narea 0 1088 480 0 0 1000 400 44 40 woc/map\n",   /* no end */
            "woclayoutsession 1\narea 0 1088 480 0 0 woc/map\nend\n",            /* short */
            "woclayoutsession 1\narea 0 1087 480 0 0 1000 400 44 40 woc/map\nend\n",   /* odd */
            "woclayoutsession 1\narea 0 1920 720 2 0 1000 400 44 40 woc/map\nend\n",   /* outside */
            "woclayoutsession 1\narea 0 1088 480 0 0 1000 400 44 40 Woc/Map\nend\n",   /* bad id */
            "woclayoutsession 1\narea 0 1088 480 0 0 1000 400 44 40 woc/map\narea 0 1920 720 0 0 1920 720 0 0 "
            "woc/panel\nend\n",   /* one index twice */
            "woclayoutsession 1\nend\n",   /* nothing */
            "woclayoutsession 1\nsurprise\nend\n",
        };
        for (const char *g : garbled) {
            s = session(kBuiltins);
            expect(parse_session(g, &s) != nullptr && !s.declared && s.areas.empty(), "session: a garbled one refused");
        }
    }
    {
        std::vector<CatalogueLayout> c;
        expect(parse_catalogue("woclayouts 1\ngen 0123456789abcdef\nlayout robertn_cluster/round 800 600 600 500 100 "
                               "50\nend\n",
                               &c) == nullptr &&
                   c.size() == 1 && c[0].id == "robertn_cluster/round" && c[0].w == 800 && c[0].h == 600,
               "catalogue: its layouts");
        expect(parse_catalogue("woclayouts 1\nlayout x/y 801 600 1 1 0 0\nend\n", &c) != nullptr && c.empty(),
               "catalogue: an odd size refused");
        expect(parse_catalogue("woclayouts 1\nlayout x/y 800 600 1 1 0 0\n", &c) != nullptr, "catalogue: no end");
    }
    {
        ViewNotice n;
        expect(parse_notice("view 1920 720 0 0 123456", 24, &n) && n.w == 1920 && n.h == 720 && n.ms == 123456,
               "notice: parsed");
        expect(parse_notice("view 1088 480 0 0 5\n", 20, &n) && n.ms == 5, "notice: a trailing newline");
        expect(!parse_notice("view 1088 480 0 0", 17, &n) && !parse_notice("view 1088 480 0 0 5 6", 21, &n) &&
                   !parse_notice("view 1088 480 0 0 -5", 20, &n) && !parse_notice("hello", 5, &n),
               "notice: garbled ones refused");
    }
    {
        const int64_t t = 1000, f = LayoutState::kFrameMs;
        expect(switch_at(false, 0, -1, f) == SwitchAt::Arrival, "switch: no notice: at once");
        expect(switch_at(true, t + 5, t, f) == SwitchAt::Idr, "switch: an IDR right after the notice");
        expect(switch_at(true, t + 3 * f, t, f) == SwitchAt::Idr, "switch: an IDR three intervals after it");
        expect(switch_at(false, t + 5, t, f) == SwitchAt::Wait, "switch: a frame within an interval: sent before");
        expect(switch_at(false, t - 20, t, f) == SwitchAt::Wait && switch_at(true, t - 20, t, f) == SwitchAt::Wait,
               "switch: a frame from before the notice");
        expect(switch_at(false, t + f, t, f) == SwitchAt::Arrival, "switch: a frame an interval after it");
        expect(switch_at(true, t + 3 * f + 50, t, f) == SwitchAt::Arrival, "switch: a late IDR is an arrival");
    }
    {
        /* No session: nothing served or asked. */
        LayoutState st(1088, 480);
        std::string req;
        expect(!st.serve().crop.set() && st.serve().id.empty() && !st.request(10, &req), "no session: nothing");
        expect(st.notice(notice(1920, 720, 5)) != nullptr, "no session: a notice ignored");
        LayoutSession off;
        parse_session("woclayoutsession 1\noff refused\nend\n", &off);
        st.set_session(off, 0);
        expect(!st.serve().crop.set() && !st.request(10, &req), "a session off: nothing");
        expect(st.describe() == "layouts: session off (refused)", "a session off: described");
    }
    {
        LayoutState st(1088, 480);
        st.set_session(session(kBuiltins), 1000);
        const LayoutServe s0 = st.serve();
        expect(s0.id == "woc/map" && s0.crop.crop.seq_w == 1920 && s0.crop.crop.seq_h == 720 && s0.crop.crop.w == 1088 &&
                   s0.crop.crop.h == 480 && s0.crop.out_w == 1088 && s0.crop.out_h == 480 && s0.notice_ms == -1,
               "a session's start: woc/map's area at the texture's size, at once");
        std::string req;
        expect(st.request(2000, &req) && req == "select 2000 0\n", "a session's start: asked once");
        expect(!st.request(2001, &req), "asked once only");
        /* wanted and given back before the request: nothing to ask */
        st.set_desired("woc/panel");
        st.set_desired("woc/map");
        expect(!st.request(2002, &req), "requests coalesced: the latest only");
        st.set_desired("woc/panel");
        expect(st.request(2003, &req) && req == "select 2003 1\n" && !st.request(2004, &req), "the panel asked once");
        expect(st.serve().id == "woc/map", "still woc/map until the phone switches");
        const uint64_t n = st.serve().n;
        expect(st.notice(notice(1920, 720, 2100)) == nullptr, "the panel's notice taken");
        expect(st.serve().id == "woc/panel" && st.serve().crop.crop.w == 1920 && st.serve().crop.out_w == 1920 &&
                   st.serve().crop.out_h == 720 && st.serve().notice_ms == 2100 && st.serve().n == n + 1,
               "the panel served from its notice's time");
        expect(st.notice(notice(1088, 480, 2050)) != nullptr && st.serve().id == "woc/panel",
               "a notice older than the last ignored");
        expect(st.notice(notice(1000, 480, 2200)) != nullptr && st.serve().id == "woc/panel",
               "a notice of a rect no area has ignored");
        expect(st.notice(notice(1088, 480, 900)) != nullptr, "a notice older than the session ignored");
        /* the phone switched by someone else: served as its area's own */
        expect(st.notice(notice(1088, 480, 2300)) == nullptr && st.serve().id == "woc/map" &&
                   st.serve().notice_ms == 2300,
               "an area not asked for served as its own");
        expect(!st.request(2400, &req), "nothing asked again for it");
        /* a new session: back to its first area, asked again */
        st.set_session(session(kBuiltins), 3000);
        const bool asked = st.request(3001, &req);
        expect(st.serve().id == "woc/map" && asked && req == "select 3001 1\n",
               "a new session: its first area, the wanted one asked again");
        expect(st.describe().find("wanted woc/panel (asked for area 1); active woc/map: 1088x480+0+0 made at "
                                  "1088x480; no notice") != std::string::npos,
               "described");
    }
    {
        /* Layouts of an app: one the session has, one only the catalogue
         * has (from the panel, its shape in the middle), one nobody has. */
        LayoutState st(1088, 480);
        st.set_session(session(kWithApp), 0);
        std::vector<CatalogueLayout> c;
        parse_catalogue("woclayouts 1\nlayout robertn_cluster/round 800 600 600 500 100 50\nlayout "
                        "robertn_cluster/wide 1632 720 1000 560 316 80\nend\n",
                        &c);
        st.set_catalogue(c);
        std::string req;
        st.request(1, &req);
        st.set_desired("robertn_cluster/wide");
        expect(st.request(2, &req) && req == "select 2 2\n", "a layout of the session: its area asked");
        st.notice(notice(1632, 720, 10));
        expect(st.serve().id == "robertn_cluster/wide" && st.serve().crop.crop.w == 1632 && st.serve().crop.out_w == 1632,
               "a layout of the session: its area at its size");
        st.set_desired("robertn_cluster/full");
        expect(st.request(3, &req) && req == "select 3 1\n", "a layout sharing the panel's area: that area");
        st.notice(notice(1920, 720, 20));
        expect(st.serve().id == "robertn_cluster/full" && st.serve().crop.out_w == 1920, "the shared area as the layout");
        st.set_desired("robertn_cluster/round");
        expect(!st.request(4, &req), "only in the catalogue: the panel, already asked");
        const LayoutCrop &r = st.serve().crop;
        expect(st.serve().id == "robertn_cluster/round" && r.crop.w == 960 && r.crop.h == 720 && r.crop.x == 480 &&
                   r.crop.y == 0 && r.out_w == 800 && r.out_h == 600 && st.serve().notice_ms == -1,
               "only in the catalogue: its shape in the middle of the panel, at its size, at once");
        st.set_desired("nobody/has");
        expect(st.request(5, &req) && req == "select 5 0\n", "a layout nobody has: woc/map");
        st.set_desired("");
        expect(!st.request(6, &req), "none wanted: woc/map");
    }
    {
        /* The HUD's part of a layout's picture: woc/map's shape and size
         * around the safe area's centre, held inside the picture. */
        HudPart p = hud_part(1632, 720, SafeArea{1000, 560, 316, 80}, 1088, 480);
        expect(p.w == 1088 && p.h == 480 && p.x == 272 && p.y == 120, "hud part: 1088x480 around the safe area");
        p = hud_part(1920, 720, SafeArea{400, 300, 0, 0}, 1088, 480);
        expect(p.w == 1088 && p.h == 480 && p.x == 0 && p.y == 0, "hud part: held inside the picture");
        p = hud_part(640, 480, SafeArea{640, 480, 0, 0}, 1088, 480);
        expect(p.w == 640 && p.h == 282 && p.x == 0 && p.y == 98, "hud part: the largest of its shape in a small one");
        LayoutState st(1088, 480);
        st.set_session(session(kWithApp), 0);
        std::vector<CatalogueLayout> c;
        parse_catalogue("woclayouts 1\nlayout robertn_cluster/round 800 600 600 500 100 50\nend\n", &c);
        st.set_catalogue(c);
        expect(!st.serve().crop.hud.set(), "hud part: none for woc/map");
        st.set_desired("robertn_cluster/round");
        st.notice(notice(1920, 720, 10));
        const HudPart &r = st.serve().crop.hud;
        expect(r.w == 800 && r.h == 352 && r.x == 0 && r.y == 124, "hud part: a catalogue layout's, around its safe area");
    }
    {
        /* Android Auto's: a stream line, areas inside it, the crop of a
         * picture of its size. */
        LayoutSession s;
        expect(parse_session("woclayoutsession 1\nstream 1920 1080\ngen builtin\narea 0 1280 564 0 0 592 432 336 84 woc/map\n"
                             "area 1 1920 720 0 0 1920 720 0 0 woc/panel\narea 2 1632 1080 0 0 1000 560 316 80 a/tall\nend\n",
                             &s) == nullptr &&
                   s.stream_w == 1920 && s.stream_h == 1080 && s.areas.size() == 3 && s.asks,
               "a session with its stream parses, an area as tall as the stream");
        expect(parse_session("woclayoutsession 1\nstream 1920 1080\narea 0 1280 1082 0 0 8 16 0 0 woc/map\nend\n", &s) != nullptr,
               "an area taller than the stream refused");
        expect(parse_session("woclayoutsession 1\narea 0 1920 722 0 0 8 16 0 0 woc/map\nend\n", &s) != nullptr,
               "without a stream line, 1920x720");
        expect(parse_session("woclayoutsession 1\narea 0 1280 564 0 0 8 16 0 0 woc/map\nstream 1920 1080\nend\n", &s) != nullptr,
               "a stream line after an area refused");
        expect(parse_session("woclayoutsession 1\nstream 1921 1080\narea 0 1280 564 0 0 8 16 0 0 woc/map\nend\n", &s) != nullptr,
               "an odd stream refused");
        LayoutState st(1088, 480);
        st.set_session(session("woclayoutsession 1\nstream 1920 1080\ngen builtin\narea 0 1280 564 0 0 592 432 336 84 woc/map\n"
                               "area 1 1920 720 0 0 1920 720 0 0 woc/panel\nend\n"),
                       10);
        const LayoutCrop &c = st.serve().crop;
        expect(st.serve().id == "woc/map" && c.crop.seq_w == 1920 && c.crop.seq_h == 1080 && c.crop.w == 1280 && c.crop.h == 564 &&
                   c.out_w == 1088 && c.out_h == 480,
               "Android Auto's woc/map: its rect of the 1920x1080 picture, at the map's size");
        std::string req;
        st.set_desired("woc/panel");
        expect(st.request(20, &req) && req == "select 20 1\n", "its panel asked for");
        expect(st.notice(notice(1920, 720, 30)) == nullptr && st.serve().crop.crop.seq_h == 1080 && st.serve().crop.out_w == 1920,
               "its panel's notice: the panel's rect of the 1920x1080 picture");
        /* a notice that came after the next session's table was written,
         * before the table was read: that session's */
        LayoutState rc(1088, 480);
        const char *aa = "woclayoutsession 1\nstream 1920 1080\ngen builtin\narea 0 1280 564 0 0 592 432 336 84 woc/map\n"
                         "area 1 1920 720 0 0 1920 720 0 0 woc/panel\nend\n";
        rc.set_session(session(aa), 100);
        expect(rc.notice(notice(1920, 720, 500)) == nullptr, "the panel noticed on the old table");
        rc.set_session(session(aa), 450);
        expect(rc.serve().id == "woc/panel" && rc.serve().crop.crop.w == 1920, "a notice newer than the table: the session at its area");
        rc.set_session(session(aa), 600);
        expect(rc.serve().id == "woc/map", "a notice older than the table: the session at its first area");
        /* without aapd's file */
        SourceCrop src;
        expect(parse_source_crop("1280x720:0,156,1280,564", &src) == nullptr, "src_crop parses");
        LayoutState fb(1088, 480);
        fb.set_session(aa_fallback_session(src), -1);
        const LayoutCrop &f = fb.serve().crop;
        expect(fb.serve().id == "woc/map" && f.crop.seq_w == 1920 && f.crop.seq_h == 1080 && f.crop.y == 156 && f.crop.w == 1280 &&
                   f.crop.h == 564 && f.out_w == 1088,
               "the fallback: woc/map at src_crop's rect of the 1920x1080 picture");
        fb.set_desired("woc/panel");
        expect(!fb.request(5, &req), "the fallback asks nothing");
        fb.set_session(aa_fallback_session(SourceCrop()), -1);
        expect(fb.serve().crop.crop.x == 0 && fb.serve().crop.crop.y == 0 && fb.serve().crop.crop.w == 1280 && fb.serve().crop.crop.h == 564,
               "the fallback without src_crop: 1280x564 at (0,0)");
    }
    {
        /* A file's stamp changes with its contents. */
        char path[] = "/tmp/layout_state_test.XXXXXX";
        const int fd = mkstemp(path);
        expect(fd >= 0, "a temporary file");
        close(fd);
        std::string text;
        const FileStamp a = stamp_file(path, &text);
        {
            std::ofstream out(path);
            out << kBuiltins;
        }
        const FileStamp b = stamp_file(path, &text);
        expect(a.exists && b.exists && a != b && text == kBuiltins, "a changed file: a new stamp, its text");
        expect(stamp_file(path) == b, "an unchanged file: the same stamp");
        unlink(path);
        expect(!stamp_file(path).exists && stamp_file(path) != b, "a removed file: gone");
    }
    if (failures) {
        fprintf(stderr, "layout_state_test: %d failures\n", failures);
        return 1;
    }
    printf("layout_state_test: ok\n");
    return 0;
}
