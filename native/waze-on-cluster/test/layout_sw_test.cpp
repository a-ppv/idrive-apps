// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The decoder's layouts (decoder_msdk.h "A layout") against the unit's
 * software Media SDK (msdk_sw.cpp), on a 1920x720 stream with a single SPS
 * and IDR at its start (test/data/layout_1920x720.h264: ffmpeg's testsrc2,
 * x264 High, no B frames, one keyframe), as the phone's stream is with view
 * areas declared.
 *
 * The stream is decoded once whole, at its own size, as the reference; then
 * again with layouts switched at access units from the access-unit sink:
 * woc/map's 1088x480 at 0,0 (made at 1088x480), woc/panel's 1920x720, the
 * map again, a 1632x720 at 144,0 (a layout served from the panel) and the
 * whole picture made at 800x300. Every picture of a 1:1 layout equals its
 * rect of the reference byte for byte, the scaled one comes at its size,
 * and every picture of the stream comes out: the decoder never restarts
 * (the stream has no second SPS or keyframe to restart at).
 *
 *   layout_sw_test STREAM      LD_LIBRARY_PATH: the unit's libmfxsw64.so
 *                              and libva.so.1 */
#include <stdio.h>
#include <string.h>

#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "decoder_msdk.h"
#include "yuv_atlas.h"

using woc::AccessUnit;
using woc::Decoder;
using woc::LayoutCrop;
using woc::VideoFrame;

namespace {

int failures = 0;

void expect(bool ok, const std::string &what)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what.c_str());
        failures++;
    }
}

struct Picture {
    uint32_t w, h;
    std::vector<uint8_t> atlas;
};

/* Rect x,y,w,h of a W x H atlas (yuv_atlas.h), as a w x h atlas. */
std::vector<uint8_t> crop_atlas(const Picture &p, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    std::vector<uint8_t> out((size_t)w * crk::atlas_height(h));
    for (uint32_t r = 0; r < h; r++)
        memcpy(&out[(size_t)r * w], &p.atlas[(size_t)(y + r) * p.w + x], w);
    for (uint32_t r = 0; r < h / 2; r++) {
        const uint8_t *row = &p.atlas[(size_t)(p.h + y / 2 + r) * p.w];
        memcpy(&out[(size_t)(h + r) * w], row + x / 2, w / 2);
        memcpy(&out[(size_t)(h + r) * w + w / 2], row + p.w / 2 + x / 2, w / 2);
    }
    return out;
}

LayoutCrop layout(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh)
{
    LayoutCrop l;
    l.crop.seq_w = 1920;
    l.crop.seq_h = 720;
    l.crop.x = x;
    l.crop.y = y;
    l.crop.w = w;
    l.crop.h = h;
    l.out_w = ow;
    l.out_h = oh;
    return l;
}

std::vector<Picture> decode(const std::vector<uint8_t> &stream, uint32_t out_w, uint32_t out_h,
                            const std::function<void(Decoder &, int)> &at_au)
{
    std::vector<Picture> pics;
    Decoder dec;
    std::string err;
    if (!dec.init("/dev/null", out_w, out_h, 0, false, &err)) {
        fprintf(stderr, "init: %s\n", err.c_str());
        failures++;
        return pics;
    }
    int au_n = 0;
    dec.on_access_unit([&](const AccessUnit &) { at_au(dec, au_n++); });
    auto sink = [&](const VideoFrame &f) {
        expect(f.atlas != nullptr, "every picture with its atlas");
        if (f.atlas)
            pics.push_back(Picture{f.w, f.h, *f.atlas});
    };
    if (!dec.feed(stream.data(), stream.size(), sink, &err))
        expect(false, "decode: " + err);
    dec.flush(sink);
    return pics;
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: layout_sw_test STREAM\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<uint8_t> stream((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (stream.empty()) {
        fprintf(stderr, "layout_sw_test: %s is empty or missing\n", argv[1]);
        return 2;
    }

    const std::vector<Picture> ref = decode(stream, 0, 0, [](Decoder &, int) {});
    expect(ref.size() == 36, "the reference: all 36 pictures");
    for (const Picture &p : ref)
        expect(p.w == 1920 && p.h == 720, "the reference at the stream's size");

    const LayoutCrop map = layout(0, 0, 1088, 480, 1088, 480), panel = layout(0, 0, 1920, 720, 1920, 720),
                     wide = layout(144, 0, 1632, 720, 1632, 720), small = layout(0, 0, 1920, 720, 800, 300);
    const std::vector<Picture> got = decode(stream, 1088, 480, [&](Decoder &d, int au) {
        if (au == 0)
            d.set_layout(map);
        else if (au == 10)
            d.set_layout(panel);
        else if (au == 20)
            d.set_layout(map);
        else if (au == 26)
            d.set_layout(wide);
        else if (au == 31)
            d.set_layout(small);
    });
    expect(got.size() == ref.size(), "every picture with layouts switched: " + std::to_string(got.size()));
    for (size_t i = 0; i < got.size() && i < ref.size(); i++) {
        const Picture &g = got[i];
        const std::string at = "picture " + std::to_string(i);
        if (i < 10 || (i >= 20 && i < 26)) {
            expect(g.w == 1088 && g.h == 480 && g.atlas == crop_atlas(ref[i], 0, 0, 1088, 480),
                   at + ": woc/map's rect, byte for byte");
        } else if (i < 20) {
            expect(g.w == 1920 && g.h == 720 && g.atlas == ref[i].atlas, at + ": the whole panel, byte for byte");
        } else if (i < 31) {
            expect(g.w == 1632 && g.h == 720 && g.atlas == crop_atlas(ref[i], 144, 0, 1632, 720),
                   at + ": 1632x720 at 144,0, byte for byte");
        } else {
            expect(g.w == 800 && g.h == 300 && g.atlas.size() == (size_t)800 * crk::atlas_height(300),
                   at + ": the whole picture made at 800x300");
        }
    }
    if (failures)
        return 1;
    printf("layout_sw_test: %zu pictures, layouts switched in place at 4 access units: ok\n", got.size());
    return 0;
}
