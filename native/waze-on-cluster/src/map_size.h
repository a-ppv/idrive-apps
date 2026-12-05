// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The map's picture: the size the CarPlay patch asks the phone for and the
 * decoder's texture (tex_size = auto).
 *
 * iDrive 7: the cluster's central map area, 1088x480, pixel for pixel
 * (kit/map_geometry.h). iDrive 8: every iDrive 8 head unit drives an IC box,
 * whose map area is cluster-render's `map` target, 874x749; the picture is
 * 840x720, that area's shape at most 720 high (the tallest video
 * cluster-render takes), which the renderer scales to the area.
 * patch/carplay_patch.js RES_ID8 holds the same size. */
#ifndef WOC_MAP_SIZE_H
#define WOC_MAP_SIZE_H

#include <stdint.h>

#include <string>

namespace woc {

struct MapSize {
    uint32_t w, h;
};

const MapSize kId7MapPicture = {1088, 480};
const MapSize kId8MapPicture = {840, 720};

/* 8 where MainApp-21's folder is a directory, else 7 (patch/head_unit.js
 * generation). path: the folder, /usr/lib/oap-mainapp21 on the unit. */
int head_unit_generation(const std::string &path = "/usr/lib/oap-mainapp21");

/* The picture of a head unit of that generation. */
MapSize map_picture(int generation);

/* Why w x h cannot be the map texture, or null: both sides even, the width
 * a multiple of 4, at least 64x32, and inside iDrive 7's map area or iDrive
 * 8's picture. */
const char *tex_size_error(uint32_t w, uint32_t h);

}  // namespace woc

#endif
