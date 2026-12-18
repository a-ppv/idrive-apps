// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "layout_state.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>

namespace woc {

const char *const kViewSocket = "/run/waze-on-cluster/view.sock";
const char *const kLayoutDir = "/run/waze-on-cluster/layouts";
const char *const kSessionFile = "/run/waze-on-cluster/layouts/carplay.session";
const char *const kLayoutRequest = "/run/waze-on-cluster/layouts/request";
const char *const kAaSessionFile = "/run/waze-on-cluster/layouts/aa.session";
const char *const kAaRequest = "/run/waze-on-cluster/layouts/aa.request";
const char *const kAapdUser = "cia_13006";
const char *const kCatalogueFile = "/var/opt/waze-on-cluster/layouts";
const char *const kMapLayout = "woc/map";
const char *const kPanelLayout = "woc/panel";

namespace {

const uint32_t kStreamW = 1920, kStreamH = 720;
const uint32_t kAaStreamW = 1920, kAaStreamH = 1080;

std::vector<std::string> lines_of(const std::string &text)
{
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
        if (!line.empty())
            out.push_back(line);
    return out;
}

/* A layout id: <owner>/<name>; the name [a-z0-9][a-z0-9_-]{0,31}, the
 * owner (an installed component's id) [a-z0-9][a-z0-9._-]{0,63}. */
bool valid_id(const std::string &id)
{
    auto part = [](const std::string &p, size_t max, bool dots) {
        if (p.empty() || p.size() > max)
            return false;
        for (size_t i = 0; i < p.size(); i++) {
            const char c = p[i];
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
                continue;
            if (i == 0 || (c != '_' && c != '-' && !(dots && c == '.')))
                return false;
        }
        return true;
    };
    const size_t slash = id.find('/');
    return slash != std::string::npos && part(id.substr(0, slash), 64, true) && part(id.substr(slash + 1), 32, false);
}

bool even(uint32_t v) { return (v & 1) == 0; }

}  // namespace

bool LayoutArea::serves(const std::string &id) const { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

const char *parse_session(const std::string &text, LayoutSession *out)
{
    *out = LayoutSession();
    const std::vector<std::string> lines = lines_of(text);
    if (lines.empty() || lines[0] != "woclayoutsession 1")
        return "not a woclayoutsession 1 table";
    if (lines.back() != "end")
        return "no end line";
    LayoutSession s;
    uint32_t stream_w = kStreamW, stream_h = kStreamH;
    for (size_t i = 1; i + 1 < lines.size(); i++) {
        std::istringstream in(lines[i]);
        std::string word;
        in >> word;
        if (word == "stream") {
            if (s.stream_w || !s.areas.empty() || !(in >> stream_w >> stream_h) || !even(stream_w) || !even(stream_h) || stream_w < 64 || stream_h < 32 || stream_w > 4096 ||
                stream_h > 4096)
                return "a stream line that is not the first of its numbers, even, 64x32 to 4096x4096";
            s.stream_w = stream_w;
            s.stream_h = stream_h;
        } else if (word == "off") {
            std::getline(in, s.off);
            s.off.erase(0, s.off.find_first_not_of(' '));
            if (s.off.empty())
                s.off = "off";
        } else if (word == "gen") {
            in >> s.gen;
        } else if (word == "area") {
            LayoutArea a;
            uint32_t sw, sh, sx, sy;
            std::string ids;
            if (!(in >> a.index >> a.w >> a.h >> a.x >> a.y >> sw >> sh >> sx >> sy >> ids))
                return "an area line without its numbers and layouts";
            a.safe = SafeArea{sw, sh, sx, sy};
            if (!even(a.w) || !even(a.h) || !even(a.x) || !even(a.y) || a.w < 64 || a.h < 32 ||
                (uint64_t)a.x + a.w > stream_w || (uint64_t)a.y + a.h > stream_h)
                return "an area outside the stream, odd or smaller than 64x32";
            std::istringstream idin(ids);
            std::string id;
            while (std::getline(idin, id, ','))
                if (!valid_id(id))
                    return "an area with a layout id that is not <owner>/<name>";
                else
                    a.ids.push_back(id);
            if (a.ids.empty())
                return "an area without a layout";
            for (const LayoutArea &o : s.areas)
                if (o.index == a.index)
                    return "two areas of one index";
            s.areas.push_back(a);
        } else {
            return "an unknown line";
        }
    }
    if (!s.off.empty() && !s.areas.empty())
        return "off with areas";
    if (s.off.empty() && s.areas.empty())
        return "no areas and not off";
    s.declared = s.off.empty();
    *out = s;
    return nullptr;
}

const char *parse_catalogue(const std::string &text, std::vector<CatalogueLayout> *out)
{
    out->clear();
    const std::vector<std::string> lines = lines_of(text);
    if (lines.empty() || lines[0] != "woclayouts 1")
        return "not a woclayouts 1 file";
    if (lines.back() != "end")
        return "no end line";
    std::vector<CatalogueLayout> c;
    for (size_t i = 1; i + 1 < lines.size(); i++) {
        std::istringstream in(lines[i]);
        std::string word;
        in >> word;
        if (word == "gen")
            continue;
        CatalogueLayout l;
        uint32_t sw, sh, sx, sy;
        if (word != "layout" || !(in >> l.id >> l.w >> l.h >> sw >> sh >> sx >> sy))
            return "a line that is not gen or a layout";
        l.safe = SafeArea{sw, sh, sx, sy};
        if (!valid_id(l.id) || !even(l.w) || !even(l.h) || l.w < 64 || l.h < 32 || l.w > kStreamW || l.h > kStreamH)
            return "a layout with a bad id or size";
        c.push_back(l);
    }
    *out = c;
    return nullptr;
}

LayoutSession aa_fallback_session(const SourceCrop &src_crop)
{
    LayoutSession s;
    s.declared = true;
    s.asks = false;
    s.stream_w = kAaStreamW;
    s.stream_h = kAaStreamH;
    s.gen = "fallback";
    LayoutArea a;
    a.w = 1280;
    a.h = 564;
    if (src_crop.seq_w == 1280 && src_crop.seq_h == 720) {
        a.x = src_crop.x;
        a.y = src_crop.y;
        a.w = src_crop.w;
        a.h = src_crop.h;
    }
    a.ids.push_back(kMapLayout);
    s.areas.push_back(a);
    return s;
}

bool parse_notice(const char *data, size_t len, ViewNotice *out)
{
    std::string s(data, len);
    if (!s.empty() && s.back() == '\n')
        s.pop_back();
    unsigned w, h, x, y;
    long long ms;
    int end = -1;
    if (sscanf(s.c_str(), "view %u %u %u %u %lld%n", &w, &h, &x, &y, &ms, &end) != 5 || end != (int)s.size() || ms < 0)
        return false;
    out->w = w;
    out->h = h;
    out->x = x;
    out->y = y;
    out->ms = ms;
    return true;
}

HudPart hud_part(uint32_t w, uint32_t h, const SafeArea &safe, uint32_t tex_w, uint32_t tex_h)
{
    HudPart p;
    if (!w || !h || !tex_w || !tex_h)
        return p;
    uint32_t pw = tex_w, ph = tex_h;
    if (pw > w || ph > h) {
        pw = w;
        ph = (uint32_t)((uint64_t)w * tex_h / tex_w);
        if (ph > h) {
            ph = h;
            pw = (uint32_t)((uint64_t)h * tex_w / tex_h);
        }
    }
    pw &= ~1u;
    ph &= ~1u;
    /* the safe area's centre, the safe area held inside the picture */
    const int64_t cx = (int64_t)std::min(safe.x, w) + std::min(safe.w, w - std::min(safe.x, w)) / 2;
    const int64_t cy = (int64_t)std::min(safe.y, h) + std::min(safe.h, h - std::min(safe.y, h)) / 2;
    const int64_t x = std::max<int64_t>(0, std::min<int64_t>(cx - pw / 2, (int64_t)(w - pw)));
    const int64_t y = std::max<int64_t>(0, std::min<int64_t>(cy - ph / 2, (int64_t)(h - ph)));
    p.x = (uint32_t)x & ~1u;
    p.y = (uint32_t)y & ~1u;
    p.w = pw;
    p.h = ph;
    return p;
}

SwitchAt switch_at(bool idr, int64_t arrival_ms, int64_t notice_ms, int64_t frame_ms)
{
    if (notice_ms < 0)
        return SwitchAt::Arrival;
    if (idr && arrival_ms >= notice_ms && arrival_ms <= notice_ms + kIdrFrames * frame_ms)
        return SwitchAt::Idr;
    if (arrival_ms >= notice_ms + frame_ms)
        return SwitchAt::Arrival;
    return SwitchAt::Wait;
}

void LayoutState::set_session(const LayoutSession &s, int64_t written_ms)
{
    /* a notice taken since the table was written is this session's */
    const bool keep = have_notice_ && written_ms >= 0 && last_notice_.ms >= written_ms;
    session_ = s;
    session_ms_ = written_ms;
    have_notice_ = false;
    requested_ = -1;
    active_ = -1;
    if (s.declared) {
        /* the phone starts at the session's first area */
        for (size_t i = 0; i < s.areas.size(); i++)
            if (s.areas[i].index == 0)
                active_ = (int)i;
        if (active_ < 0)
            active_ = 0;
        if (keep && notice(last_notice_) == nullptr)
            return;
    }
    update(-1);
}

void LayoutState::set_catalogue(const std::vector<CatalogueLayout> &c)
{
    catalogue_ = c;
    update(-1);
}

void LayoutState::set_desired(const std::string &id)
{
    const std::string d = id.empty() ? kMapLayout : id;
    if (d == desired_)
        return;
    desired_ = d;
    update(-1);
}

const char *LayoutState::notice(const ViewNotice &n)
{
    if (!session_.declared)
        return "no session with areas";
    if (n.ms < session_ms_)
        return "older than the session";
    if (have_notice_ && n.ms < last_notice_.ms)
        return "older than the last notice";
    int found = -1;
    for (size_t i = 0; i < session_.areas.size(); i++) {
        const LayoutArea &a = session_.areas[i];
        if (a.w == n.w && a.h == n.h && a.x == n.x && a.y == n.y)
            found = (int)i;
    }
    if (found < 0)
        return "no area of the session has its rect";
    have_notice_ = true;
    last_notice_ = n;
    active_ = found;
    update(n.ms);
    return nullptr;
}

bool LayoutState::request(int64_t now_ms, std::string *text)
{
    if (!session_.declared || !session_.asks)
        return false;
    int want = area_of(desired_);
    if (want < 0 && in_catalogue(desired_))
        want = area_of(kPanelLayout);
    if (want < 0)
        want = area_of(kMapLayout);
    if (want < 0)
        want = 0;
    const int index = (int)session_.areas[(size_t)want].index;
    if (index == requested_)
        return false;
    requested_ = index;
    request_seq_ = std::max(now_ms, request_seq_ + 1);
    *text = "select " + std::to_string(request_seq_) + " " + std::to_string(index) + "\n";
    return true;
}

int LayoutState::area_of(const std::string &id) const
{
    for (size_t i = 0; i < session_.areas.size(); i++)
        if (session_.areas[i].serves(id))
            return (int)i;
    return -1;
}

const CatalogueLayout *LayoutState::in_catalogue(const std::string &id) const
{
    for (const CatalogueLayout &l : catalogue_)
        if (l.id == id)
            return &l;
    return nullptr;
}

void LayoutState::update(int64_t notice_ms)
{
    LayoutServe s;
    if (session_.declared && active_ >= 0 && (size_t)active_ < session_.areas.size()) {
        const LayoutArea &a = session_.areas[(size_t)active_];
        uint32_t sw = session_.stream_w, sh = session_.stream_h;
        if (!sw)
            for (const LayoutArea &o : session_.areas) {
                sw = std::max(sw, o.x + o.w);
                sh = std::max(sh, o.y + o.h);
            }
        s.crop.crop.seq_w = sw;
        s.crop.crop.seq_h = sh;
        s.crop.crop.x = a.x;
        s.crop.crop.y = a.y;
        s.crop.crop.w = a.w;
        s.crop.crop.h = a.h;
        const CatalogueLayout *only = a.serves(desired_) || area_of(desired_) >= 0 ? nullptr : in_catalogue(desired_);
        if (a.serves(desired_)) {
            s.id = desired_;
        } else if (only && a.serves(kPanelLayout)) {
            /* the largest rect of its shape in the middle of the panel */
            s.id = desired_;
            uint32_t cw = a.w, ch = (uint32_t)((uint64_t)a.w * only->h / only->w);
            if (ch > a.h) {
                ch = a.h;
                cw = (uint32_t)((uint64_t)a.h * only->w / only->h);
            }
            cw &= ~1u;
            ch &= ~1u;
            s.crop.crop.x = a.x + ((a.w - cw) / 2 & ~1u);
            s.crop.crop.y = a.y + ((a.h - ch) / 2 & ~1u);
            s.crop.crop.w = cw;
            s.crop.crop.h = ch;
        } else {
            s.id = a.ids[0];
        }
        if (s.id == kMapLayout) {
            s.crop.out_w = map_w_;
            s.crop.out_h = map_h_;
        } else if (only && s.id == desired_) {
            s.crop.out_w = only->w;
            s.crop.out_h = only->h;
            s.crop.hud = hud_part(only->w, only->h, only->safe, map_w_, map_h_);
        } else {
            s.crop.out_w = a.w;
            s.crop.out_h = a.h;
            s.crop.hud = hud_part(a.w, a.h, a.safe, map_w_, map_h_);
        }
    }
    if (s.id == serve_.id && s.crop == serve_.crop)
        return;
    s.notice_ms = notice_ms;
    s.n = serve_.n + 1;
    serve_ = s;
}

std::string LayoutState::describe() const
{
    std::string out = "layouts: ";
    if (!session_.declared) {
        out += session_.off.empty() ? "no session" : "session off (" + session_.off + ")";
        return out;
    }
    out += "session " + session_.gen + (session_.stream_w ? " " + std::to_string(session_.stream_w) + "x" + std::to_string(session_.stream_h) : std::string()) + " [";
    for (size_t i = 0; i < session_.areas.size(); i++) {
        const LayoutArea &a = session_.areas[i];
        char rect[64];
        snprintf(rect, sizeof rect, "%u %ux%u+%u+%u ", a.index, a.w, a.h, a.x, a.y);
        out += (i ? ", " : "") + std::string(rect);
        for (size_t k = 0; k < a.ids.size(); k++)
            out += (k ? "," : "") + a.ids[k];
    }
    out += "]; wanted " + desired_;
    if (requested_ >= 0)
        out += " (asked for area " + std::to_string(requested_) + ")";
    char line[160];
    const LayoutCrop &c = serve_.crop;
    snprintf(line, sizeof line, "; active %s: %ux%u+%u+%u made at %ux%u", serve_.id.c_str(), c.crop.w, c.crop.h,
             c.crop.x, c.crop.y, c.out_w, c.out_h);
    out += line;
    if (have_notice_) {
        snprintf(line, sizeof line, "; last notice %ux%u+%u+%u at %lld ms", last_notice_.w, last_notice_.h,
                 last_notice_.x, last_notice_.y, (long long)last_notice_.ms);
        out += line;
    } else {
        out += "; no notice";
    }
    return out;
}

FileStamp stamp_file(const std::string &path, std::string *text)
{
    FileStamp st;
    struct stat sb;
    if (stat(path.c_str(), &sb) != 0)
        return st;
    st.exists = true;
    st.ino = (uint64_t)sb.st_ino;
    st.size = (uint64_t)sb.st_size;
    st.mtime_ns = (int64_t)sb.st_mtim.tv_sec * 1000000000 + sb.st_mtim.tv_nsec;
    if (text) {
        std::ifstream in(path, std::ios::binary);
        text->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    return st;
}

static gid_t group_id(const std::string &group)
{
    if (group.empty())
        return (gid_t)-1;
    const struct group *g = getgrnam(group.c_str());
    return g ? g->gr_gid : (gid_t)-1;
}

bool make_layout_dir(const std::string &dir, const std::string &group, std::string *err)
{
    if (mkdir(dir.c_str(), 02775) != 0 && errno != EEXIST) {
        *err = dir + ": " + strerror(errno);
        return false;
    }
    const gid_t gid = group_id(group);
    /* carplay's user writes the session into it: its group, writable by it
     * whatever the umask, new files taking the group */
    if (gid != (gid_t)-1 && chown(dir.c_str(), (uid_t)-1, gid) != 0) {
        *err = dir + ": chgrp " + group + ": " + strerror(errno);
        return false;
    }
    if (chmod(dir.c_str(), 02775) != 0) {
        *err = dir + ": " + strerror(errno);
        return false;
    }
    return true;
}

int bind_view_socket(const std::string &path, const std::string &group, std::string *err)
{
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof addr.sun_path) {
        *err = path + ": too long for a socket";
        return -1;
    }
    memcpy(addr.sun_path, path.c_str(), path.size());
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        *err = std::string("socket: ") + strerror(errno);
        return -1;
    }
    unlink(path.c_str());
    if (bind(fd, (const struct sockaddr *)&addr, sizeof addr) != 0) {
        *err = path + ": " + strerror(errno);
        close(fd);
        return -1;
    }
    /* carplay's and aapd's users send to it: their group may write, nobody
     * else; each notice comes with its sender's credentials */
    const gid_t gid = group_id(group);
    const int on = 1;
    if ((gid != (gid_t)-1 && chown(path.c_str(), (uid_t)-1, gid) != 0) || chmod(path.c_str(), 0620) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &on, sizeof on) != 0) {
        *err = path + ": " + strerror(errno);
        close(fd);
        unlink(path.c_str());
        return -1;
    }
    return fd;
}

}  // namespace woc
