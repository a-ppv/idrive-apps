// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The cluster map's layout on a phone's cluster stream, one LayoutState
 * for each projection.
 *
 * CarPlay: with view areas declared, the phone's cluster stream is one
 * 1920x720 picture and the phone draws its map in one area of it at a
 * time, the session's active one; libwocpatch.so in carplay declares the
 * areas, switches the active one when asked, and tells this render the
 * moment the phone switched. Android Auto: the stream is one 1920x1080
 * picture (aapd's plan with an aa-layouts line) and each area a set of
 * margins and insets inside it, which libwocpatch.so in aapd sends the
 * phone; its session file names the stream (`stream 1920 1080`).
 * LayoutState, on the main loop, holds:
 *   - the session (set_session; kSessionFile or kAaSessionFile,
 *     parse_session): the stream and the areas the phone's session has,
 *     each an index, a rect of the stream and the layouts it serves;
 *     written by carplay each time it hands Cinemo the areas, by aapd at
 *     each session's start. Without one declaring areas (an older preload,
 *     areas not declared, a missing or garbled file) there is no layout:
 *     nothing is served or asked for, and the stream is decoded as it
 *     always was. For Android Auto, without its file, aa_fallback_session:
 *     woc/map alone, never asked for (a 1920x1080 stream whose plan's hook
 *     is off still shows the map);
 *   - the catalogue (set_catalogue; kCatalogueFile, parse_catalogue): every
 *     installed layout's size, for a wanted one the session lacks;
 *   - the active area: the session's first (index 0, woc/map) from its
 *     start, then each view notice's (notice; kViewSocket, parse_notice): the
 *     area whose rect the notice has, from the notice's time. A notice older
 *     than the session or than the last one taken is stale, and one whose
 *     rect no area has is ignored;
 *   - the wanted layout (set_desired), its one input: woc/map unless the map's
 *     host asks for another.
 * And gives:
 *   - the select request (request(); kLayoutRequest or kAaRequest): the
 *     index of the area
 *     the wanted layout needs (its own, woc/panel's for one only the
 *     catalogue has, else woc/map's), when it differs from the last one
 *     asked in this session, and once at each session's start: the latest
 *     only, never repeated;
 *   - what the decoder serves (serve()): the active area's rect of the
 *     stream, made at woc/map's output size for woc/map (the map's texture,
 *     the size it always had) and at the area's own size for any other; for
 *     a wanted layout only the catalogue has, while woc/panel is active, the
 *     largest rect of its shape in the middle of the panel, made at its size.
 *     A change a notice made carries the notice's time, for switch_at; any
 *     other applies at once. For any layout but woc/map, the part the HUD
 *     shows (hud_part): the HUD looks as it does with woc/map, its picture
 *     of the same shape and scale, around the layout's safe area.
 * Not thread-safe. */
#ifndef WOC_LAYOUT_STATE_H
#define WOC_LAYOUT_STATE_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

#include "source_crop.h"

namespace woc {

/* The view-area notices from carplay and aapd: a datagram socket this
 * render binds. */
extern const char *const kViewSocket;
/* The folder of the session table and the select request (group-writable by
 * carplay's group: carplay writes the session, this render the request). */
extern const char *const kLayoutDir;
extern const char *const kSessionFile;
extern const char *const kLayoutRequest;
/* aapd's session table and the select request it acts on. */
extern const char *const kAaSessionFile;
extern const char *const kAaRequest;
/* The user aapd runs as: its notices are Android Auto's. */
extern const char *const kAapdUser;
/* The installed layouts. */
extern const char *const kCatalogueFile;
/* The built-in layouts. */
extern const char *const kMapLayout;
extern const char *const kPanelLayout;

/* A safe area: where the phone keeps what matters of its map, in the
 * layout's own pixels. */
struct SafeArea {
    uint32_t w = 0, h = 0, x = 0, y = 0;
};

struct LayoutArea {
    unsigned index = 0;
    uint32_t w = 0, h = 0, x = 0, y = 0;
    SafeArea safe;
    std::vector<std::string> ids;   /* the layouts it serves, the first its own */
    bool serves(const std::string &id) const;
};

struct LayoutSession {
    bool declared = false;   /* areas declared; else off (why) */
    bool asks = true;        /* select requests are written for it */
    uint32_t stream_w = 0, stream_h = 0;   /* its `stream` line; 0: none */
    std::string gen, off;
    std::vector<LayoutArea> areas;
};

/* A session table's text into *out:
 *   woclayoutsession 1 / [stream <w> <h>] / gen <gen> / area <index> <w>
 *   <h> <x> <y> <safe w> <safe h> <safe x> <safe y> <id>[,<id>...] ... /
 *   end
 * or woclayoutsession 1 / off <why> / end. Null, or why it is garbled (then
 * *out declares nothing). The stream even, 64x32 to 4096x4096, 1920x720
 * without the line; every area inside it, its numbers even, at least
 * 64x32, its index its own. */
const char *parse_session(const std::string &text, LayoutSession *out);

/* Android Auto's session without aapd's file: a 1920x1080 stream with
 * woc/map alone, src_crop's rect when it is one of a 1280x720 picture
 * (the UI is at the same place in both), else 1280x564 at (0,0); asks
 * nothing. */
LayoutSession aa_fallback_session(const SourceCrop &src_crop);

struct CatalogueLayout {
    std::string id;
    uint32_t w = 0, h = 0;
    SafeArea safe;
};

/* The part of a layout's w x h picture the HUD shows: the map texture's
 * shape (tex_w:tex_h, today's HUD picture) at the texture's size, or the
 * largest of that shape the picture holds, centred on the safe area's
 * centre and held inside the picture; even. */
HudPart hud_part(uint32_t w, uint32_t h, const SafeArea &safe, uint32_t tex_w, uint32_t tex_h);

/* The catalogue's text into *out: woclayouts 1 / gen <gen> / layout <id> <w>
 * <h> <safe w> <safe h> <safe x> <safe y> ... / end. Null, or why it is
 * garbled (then *out is empty). */
const char *parse_catalogue(const std::string &text, std::vector<CatalogueLayout> *out);

/* A view notice: "view <w> <h> <x> <y> <monotonic ms>". */
struct ViewNotice {
    uint32_t w = 0, h = 0, x = 0, y = 0;
    int64_t ms = 0;
};
bool parse_notice(const char *data, size_t len, ViewNotice *out);

/* When a picture of the stream takes the layout a notice at notice_ms
 * started: the first IDR arriving within kIdrFrames frame intervals of it,
 * else the first frame arriving at least one interval after it (a frame
 * arriving sooner was most likely sent before it). notice_ms < 0: at once. */
enum class SwitchAt { Wait, Idr, Arrival };
const int64_t kIdrFrames = 3;
SwitchAt switch_at(bool idr, int64_t arrival_ms, int64_t notice_ms, int64_t frame_ms);

/* What the decoder serves. */
struct LayoutServe {
    std::string id;           /* empty: no layout */
    LayoutCrop crop;
    int64_t notice_ms = -1;   /* the notice that made it, for switch_at; -1: at once */
    uint64_t n = 0;           /* changes with each change of the above */
};

class LayoutState {
public:
    /* The phone's frame interval switch_at takes (30 frames a second). */
    static const int64_t kFrameMs = 33;

    /* map_w x map_h: woc/map's output size, the map's texture. */
    LayoutState(uint32_t map_w, uint32_t map_h) : map_w_(map_w), map_h_(map_h) {}

    /* A session table written at written_ms (monotonic): a new session,
     * at its first area, or at the area of a notice taken since it was
     * written (the notice came before the table was read). */
    void set_session(const LayoutSession &s, int64_t written_ms);
    const LayoutSession &session() const { return session_; }
    void set_catalogue(const std::vector<CatalogueLayout> &c);
    void set_desired(const std::string &id);
    /* A view notice: null when taken, else why it is not. */
    const char *notice(const ViewNotice &n);
    /* The select request to write ("select <seq> <index>\n"), when one is
     * due; seq grows with each, from now_ms (monotonic). */
    bool request(int64_t now_ms, std::string *text);
    const LayoutServe &serve() const { return serve_; }
    /* One line for the diagnostics: the session's table, what is wanted,
     * the active area and what is served, the last notice. */
    std::string describe() const;

private:
    void update(int64_t notice_ms);
    /* The session's area serving id, or -1. */
    int area_of(const std::string &id) const;
    const CatalogueLayout *in_catalogue(const std::string &id) const;

    uint32_t map_w_, map_h_;
    LayoutSession session_;
    int64_t session_ms_ = -1;
    std::vector<CatalogueLayout> catalogue_;
    std::string desired_ = "woc/map";
    int active_ = -1;              /* the active area's place in session_.areas */
    bool have_notice_ = false;
    ViewNotice last_notice_;
    int requested_ = -1;           /* the index last asked for in this session */
    int64_t request_seq_ = 0;
    LayoutServe serve_;
};

/* What changed in a file between two reads. */
struct FileStamp {
    bool exists = false;
    uint64_t ino = 0, size = 0;
    int64_t mtime_ns = 0;
    bool operator==(const FileStamp &o) const
    {
        return exists == o.exists && ino == o.ino && size == o.size && mtime_ns == o.mtime_ns;
    }
    bool operator!=(const FileStamp &o) const { return !(*this == o); }
};

/* path's stamp now; with text, its contents when it exists (empty when it
 * cannot be read). */
FileStamp stamp_file(const std::string &path, std::string *text = nullptr);

/* kLayoutDir (or dir), made when missing, carplay's group and writable by it
 * (02775). false with *err when it cannot be made. */
bool make_layout_dir(const std::string &dir, const std::string &group, std::string *err);

/* The view-notice socket at path (an old one replaced), non-blocking,
 * writable by group: its fd, or -1 with *err. */
int bind_view_socket(const std::string &path, const std::string &group, std::string *err);

}  // namespace woc

#endif
