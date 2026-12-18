// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The producer's picture pace (picture_fps, picture_pace.h) against the fake
 * MSDK (fake_msdk.h), fed over its UDP source and its FIFO, as the phone's
 * stream reaches it.
 *
 * Over UDP (the decode thread): a frame the pace skips while a newer one
 * comes stays without a picture and is counted once; the newest skipped
 * frame gets its picture late, not before its slot, and is not counted
 * again. A skipped frame whose late picture comes after the map was shown
 * again gets it whole, not as the same picture again. Over the FIFO (its
 * reader thread): a skipped frame's late picture comes at its slot, well
 * before the decode thread's 500 ms wait for a packet. picture_fps 0: every
 * frame gets a picture. Unseen (kUnseenFps): a frame decoded within the
 * second after a picture has none, and gets it at once when the rate goes
 * back to every frame. Layouts (set_layout): from the access unit the
 * switch rule picks, a frame arriving before the notice keeping the layout
 * before, an IDR after it or a frame arriving an interval after it taking
 * the new one, each frame at its layout's size.
 *
 * Linux only: the producer's pipes are pipe2's. */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "fake_msdk.h"
#include "video_producer.h"

/* The IAS AVB bridge, which the unit's library provides: never joined here
 * (avb_stream empty). */
extern "C" {
void *ias_avbbridge_create_receiver(const char *, const char *) { return nullptr; }
int ias_avbbridge_register_H264_cb(void *, void (*)(void *, const void *, void *), void *) { return -1; }
void ias_avbbridge_destroy_receiver(void *) {}
}

using fake_msdk::access_unit;
using woc::VideoConfig;
using woc::VideoProducer;

static int failures;
static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

static int64_t now_ms()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static VideoConfig config(unsigned picture_fps)
{
    VideoConfig c;
    c.drm_device = "/dev/null";
    c.tex_level_bits = 0;
    c.gpu_copy = false;
    c.picture_fps = picture_fps;
    return c;
}

/* A picture the producer hands out: its first byte (the fake's content) and
 * whether it is the same as the last again. */
struct Picture {
    bool got = false;
    int content = -1;
    bool same = false;
    int64_t at = 0;
    size_t bytes = 0;        /* its atlas's */
    woc::OutputPart part;    /* the part of the frame it is */
    uint32_t w = 0, h = 0;   /* its size */
};

static Picture next_picture(VideoProducer &p, int timeout_ms)
{
    Picture r;
    std::vector<uint8_t> frame;
    const int64_t end = now_ms() + timeout_ms;
    for (int64_t now = now_ms(); now < end; now = now_ms()) {
        struct pollfd pfd = {p.ready_fd(), POLLIN, 0};
        poll(&pfd, 1, (int)(end - now));
        uint64_t id = 0;
        if (p.take(&frame, &id, &r.same, &r.part, &r.w, &r.h)) {
            r.got = true;
            r.at = now_ms();
            r.bytes = frame.size();
            r.content = r.same || frame.empty() ? -1 : frame[0];
            return r;
        }
    }
    return r;
}

static unsigned long long decoded(const VideoProducer &p)
{
    unsigned long long n = 0;
    std::sscanf(p.decode_status().c_str(), "%*[^,], %llu frames", &n);
    return n;
}

/* The fake stream over RTP, one NAL unit a packet, the marker on the slice. */
struct Rtp {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    uint16_t seq = 0;
    uint32_t ts = 0;

    explicit Rtp(uint16_t port)
    {
        to.sin_family = AF_INET;
        to.sin_port = htons(port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    ~Rtp() { close(fd); }

    void send(const char *sps, bool idr, uint8_t content, bool mark_slice = true)
    {
        const std::string au = access_unit(sps, idr, content);
        ts += 3000;
        size_t at = 0;
        while (at < au.size()) {
            const size_t start = at + 4;
            size_t end = au.find(std::string("\0\0\0\1", 4), start);
            if (end == std::string::npos)
                end = au.size();
            const bool slice = (au[start] & 0x1f) == 1 || (au[start] & 0x1f) == 5;
            std::string pkt(12, '\0');
            pkt[0] = (char)0x80;
            pkt[1] = (char)(96 | (mark_slice && slice ? 0x80 : 0));
            pkt[2] = (char)(seq >> 8);
            pkt[3] = (char)seq;
            seq++;
            for (int i = 0; i < 4; i++)
                pkt[4 + i] = (char)(ts >> (24 - 8 * i));
            pkt[8] = 1;
            pkt += au.substr(start, end - start);
            sendto(fd, pkt.data(), pkt.size(), 0, (const sockaddr *)&to, sizeof to);
            at = end;
        }
    }
};

static uint16_t free_udp_port()
{
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof a;
    bind(fd, (const sockaddr *)&a, sizeof a);
    getsockname(fd, (sockaddr *)&a, &n);
    close(fd);
    return ntohs(a.sin_port);
}

static void over_udp()
{
    /* 2 a second: a slot every 500 ms, a lead of 125 ms. */
    VideoConfig c = config(2);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);

    rtp.send("1088x480", true, 1);
    const Picture first = next_picture(p, 2000);
    ok("udp: the first frame's picture", first.got && first.content == 1);
    rtp.send(nullptr, false, 2);
    sleep_ms(50);   /* decoded on its own, not to catch up */
    rtp.send(nullptr, false, 3);
    const Picture late = next_picture(p, 2000);
    ok("udp: the newest skipped frame's late picture", late.got && late.content == 3);
    ok("udp: not before its slot", late.at - first.at >= 450);
    ok("udp: soon after its slot", late.at - first.at < 1200);
    ok("udp: every frame counted once", decoded(p) == 3);
    ok("udp: the frame a newer one passed counted for picture_fps", p.take_paced() == 1);

    /* The next slot is 1000 ms after the first picture: this frame is
     * skipped, and its late picture comes after the map was shown again. */
    rtp.send(nullptr, false, 3);
    sleep_ms(50);
    p.set_pictures(false);
    p.set_pictures(true);
    const Picture again = next_picture(p, 2000);
    ok("udp: after the map was shown again, the late picture whole", again.got && !again.same && again.content == 3);
    ok("udp: no frame counted for picture_fps", p.take_paced() == 0);
    ok("udp: still every frame counted once", decoded(p) == 4);
}

static void over_fifo()
{
    char dir[] = "/tmp/woc-producer-XXXXXX";
    if (!mkdtemp(dir)) {
        ok("fifo: a temporary directory", false);
        return;
    }
    VideoConfig c = config(15);
    c.fifo_path = std::string(dir) + "/video.h264";
    {
        VideoProducer p(c);
        const int fd = open(c.fifo_path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        ok("fifo: open for writing", fd >= 0);
        /* An access unit delimiter ends each access unit in the byte stream. */
        const std::string aud("\0\0\0\1\x09\xf0", 6);
        auto put = [&](const char *sps, bool idr, uint8_t content) {
            const std::string b = access_unit(sps, idr, content) + aud;
            ok("fifo: written", write(fd, b.data(), b.size()) == (ssize_t)b.size());
        };
        put("1088x480", true, 10);
        const Picture first = next_picture(p, 2000);
        ok("fifo: the first frame's picture", first.got && first.content == 10);
        bool soon = true, right = true;
        for (uint8_t content = 11; content < 14; content++) {
            /* Skipped (its slot is 66 ms after the last picture), then given
             * its picture at the slot and the lead (16 ms) after it. */
            const int64_t sent = now_ms();
            put(nullptr, false, content);
            const Picture late = next_picture(p, 2000);
            right = right && late.got && late.content == content;
            soon = soon && late.got && late.at - sent < 300;
            if (late.got && late.at - sent >= 300)
                std::printf("     fifo: frame %u's picture after %lld ms\n", content, (long long)(late.at - sent));
        }
        ok("fifo: each frame's picture", right);
        ok("fifo: each within its slot, not the decode thread's 500 ms wait", soon);
        ok("fifo: every frame counted once", decoded(p) == 4);
        close(fd);
    }
    unlink(c.fifo_path.c_str());
    rmdir(dir);
}

static void off()
{
    VideoConfig c = config(0);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);
    rtp.send("1088x480", true, 20);
    bool every = next_picture(p, 2000).content == 20;
    for (uint8_t content = 21; content < 25; content++) {
        rtp.send(nullptr, false, content);
        every = every && next_picture(p, 2000).content == content;
    }
    ok("off: every frame's picture at once", every);
    ok("off: none counted for picture_fps", p.take_paced() == 0);
}

/* hosted_vpp_scale: without set_part every frame whole; with it, from the
 * next frame, the part at its size, said so by take(), keeping the stream
 * live; unset, whole again. */
static void parts()
{
    VideoConfig c = config(0);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);
    rtp.send("1088x480", true, 30);
    const Picture whole = next_picture(p, 2000);
    ok("parts: none asked for, the whole frame", whole.got && !whole.part.set() && whole.bytes == 1088 * 720 &&
                                                     whole.content == 30);
    const woc::OutputPart want{24, 0, 1040, 480, 936, 432};
    p.set_part(want);
    const int64_t sent = now_ms();
    rtp.send(nullptr, false, 31);
    const Picture part = next_picture(p, 2000);
    ok("parts: the next frame the part, at its size", part.got && part.part == want && part.bytes == 936 * 648 &&
                                                          part.content == 31);
    ok("parts: its frames keep the stream live", p.last_frame_ms() >= sent);
    p.set_part(woc::OutputPart());
    rtp.send(nullptr, false, 32);
    const Picture again = next_picture(p, 2000);
    ok("parts: unset, the whole frame again", again.got && !again.part.set() && again.bytes == 1088 * 720 &&
                                                  again.content == 32);
}

/* Unseen (picture_pace.h kUnseenFps): every frame decoded, a picture a
 * second; a frame decoded in between has none, and once the map is seen
 * again (the rate back to every frame) its picture comes at once, not at
 * the next frame. */
static void unseen()
{
    VideoConfig c = config(0);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);
    rtp.send("1088x480", true, 30);
    ok("unseen: the first frame's picture", next_picture(p, 2000).content == 30);
    p.set_picture_fps(woc::kUnseenFps);
    rtp.send(nullptr, false, 31);
    const Picture first = next_picture(p, 2000);
    ok("unseen: the first frame after it its picture (the rate starts again)", first.got && first.content == 31);
    rtp.send(nullptr, false, 32);
    ok("unseen: the next frame, within the second, none", !next_picture(p, 300).got && decoded(p) == 3);
    const int64_t seen = now_ms();
    p.set_picture_fps(0);
    const Picture now = next_picture(p, 2000);
    ok("seen again: that frame's picture at once", now.got && now.content == 32 && now.at - seen < 200);
    ok("seen again: every frame counted once", decoded(p) == 3);
}

/* Unmarked RTP slices flush on packet idle without waiting for the next frame's timestamp. */
static void rtp_idle_flush()
{
    VideoConfig c = config(0);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);

    const int64_t t0 = now_ms();
    rtp.send("1088x480", true, 40, false);
    const Picture p1 = next_picture(p, 500);
    ok("rtp idle flush: unmarked IDR delivered without next frame", p1.got && p1.content == 40 && p1.at - t0 < 200);

    const int64_t t1 = now_ms();
    rtp.send(nullptr, false, 41, false);
    const Picture p2 = next_picture(p, 500);
    ok("rtp idle flush: unmarked P-slice delivered without next frame", p2.got && p2.content == 41 && p2.at - t1 < 200);
    ok("rtp idle flush: each frame counted once", decoded(p) == 2);
}

/* Frames whose size differs from tex_width x tex_height (!sized) must neither
 * leave ready_fd() permanently readable nor emit spurious repeats. */
static void unsized()
{
    VideoConfig c = config(0);
    c.tex_width = 0;
    c.tex_height = 0;
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);

    auto wait_decoded = [&](unsigned long long want) {
        const int64_t end = now_ms() + 2000;
        while (now_ms() < end && decoded(p) < want)
            sleep_ms(10);
        return decoded(p) == want;
    };

    rtp.send("1088x480", true, 50);
    ok("unsized: first !sized atlas frame decoded", wait_decoded(1));
    struct pollfd pfd = {p.ready_fd(), POLLIN, 0};
    std::vector<uint8_t> frame;
    uint64_t id = 0;
    bool same = false;
    ok("unsized: !sized atlas does not wake ready_fd or publish",
       poll(&pfd, 1, 50) == 0 && !p.take(&frame, &id, &same));

    /* Identical second frame triggers Decoder's f.same while still !sized. */
    rtp.send(nullptr, false, 50);
    ok("unsized: second !sized same frame decoded", wait_decoded(2));
    pfd.revents = 0;
    ok("unsized: !sized same does not wake ready_fd or set repeat",
       poll(&pfd, 1, 50) == 0 && !p.take(&frame, &id, &same));
}

static woc::LayoutServe layout(const char *id, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, int64_t notice_ms,
                               uint32_t sh = 720)
{
    static uint64_t n = 0;
    woc::LayoutServe l;
    l.id = id;
    l.crop.crop.seq_w = 1920;
    l.crop.crop.seq_h = sh;
    l.crop.crop.w = w;
    l.crop.crop.h = h;
    l.crop.out_w = ow;
    l.crop.out_h = oh;
    l.notice_ms = notice_ms;
    l.n = ++n;
    return l;
}

static void layouts()
{
    VideoConfig c = config(0);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);
    p.set_layout(layout("woc/map", 1088, 480, 1088, 480, -1));
    rtp.send("1920x720", true, 10);
    Picture r = next_picture(p, 1000);
    ok("layouts: woc/map's rect of the 1920x720 stream at the texture's size",
       r.got && r.content == 10 && r.w == 1088 && r.h == 480 && r.bytes == (size_t)1088 * 720);
    /* a notice still to come: frames arriving before it keep the map */
    p.set_layout(layout("woc/panel", 1920, 720, 1920, 720, now_ms() + 60000));
    rtp.send(nullptr, false, 11);
    r = next_picture(p, 1000);
    ok("layouts: a frame arriving before the notice keeps the layout before", r.got && r.content == 11 && r.w == 1088);
    /* a notice an interval and more ago: the next frame takes it */
    p.set_layout(layout("woc/panel", 1920, 720, 1920, 720, now_ms() - 100));
    rtp.send(nullptr, false, 12);
    r = next_picture(p, 1000);
    ok("layouts: a frame arriving an interval after the notice takes it",
       r.got && r.content == 12 && r.w == 1920 && r.h == 720 && r.bytes == (size_t)1920 * 1080);
    ok("layouts: the switch by arrival described", p.layout_switch().find("woc/panel at a frame arriving") == 0);
    /* a notice just now: an IDR right after it takes it */
    p.set_layout(layout("woc/map", 1088, 480, 1088, 480, now_ms()));
    rtp.send(nullptr, true, 13);
    r = next_picture(p, 1000);
    ok("layouts: an IDR right after the notice takes it", r.got && r.content == 13 && r.w == 1088 && r.h == 480);
    ok("layouts: the switch at the IDR described", p.layout_switch().find("woc/map at an IDR") == 0);
    /* none: the whole picture at the texture's size, as without layouts */
    p.set_layout(woc::LayoutServe());
    rtp.send(nullptr, false, 14);
    r = next_picture(p, 1000);
    ok("layouts: none: the whole picture at the texture's size", r.got && r.content == 14 && r.w == 1088 && r.h == 480);
}

/* CarPlay's layout and Android Auto's: the one of the stream's size served,
 * from the first access unit of a stream of the other's size. */
static void two_projections()
{
    VideoConfig c = config(0);
    c.udp_port = free_udp_port();
    VideoProducer p(c);
    Rtp rtp(c.udp_port);
    p.set_layout(layout("woc/panel", 1920, 720, 1920, 720, -1), 0);
    p.set_layout(layout("woc/map", 1280, 564, 1088, 480, -1, 1080), 1);
    rtp.send("1920x1080", true, 20);
    Picture r = next_picture(p, 1000);
    ok("projections: Android Auto's 1920x1080 stream: its woc/map at the texture's size, from its first picture",
       r.got && r.content == 20 && r.w == 1088 && r.h == 480);
    rtp.send("1920x720", true, 21);
    r = next_picture(p, 1000);
    ok("projections: CarPlay's 1920x720 stream: its layout from its first picture", r.got && r.content == 21 && r.w == 1920 && r.h == 720);
    /* Android Auto's switch, notified: taken while its stream is the one */
    rtp.send("1920x1080", true, 22);
    r = next_picture(p, 1000);
    ok("projections: back to Android Auto's", r.got && r.content == 22 && r.w == 1088);
    p.set_layout(layout("woc/panel", 1920, 720, 1920, 720, now_ms() - 100, 1080), 1);
    rtp.send(nullptr, false, 23);
    r = next_picture(p, 1000);
    ok("projections: Android Auto's panel, notified", r.got && r.content == 23 && r.w == 1920 && r.h == 720);
    /* a 1280x720 stream (no layout of its size): as without layouts */
    rtp.send("1280x720", true, 24);
    r = next_picture(p, 1000);
    ok("projections: a stream of neither's size goes whole at the texture's size", r.got && r.content == 24 && r.w == 1088 && r.h == 480);
}

int main()
{
    off();
    parts();
    over_udp();
    over_fifo();
    unseen();
    rtp_idle_flush();
    unsized();
    layouts();
    two_projections();
    return failures ? 1 : 0;
}
