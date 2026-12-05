// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "map_size.h"

#include <sys/stat.h>

#include "map_geometry.h"

namespace woc {

int head_unit_generation(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? 8 : 7;
}

MapSize map_picture(int generation)
{
    return generation == 8 ? kId8MapPicture : kId7MapPicture;
}

const char *tex_size_error(uint32_t w, uint32_t h)
{
    const bool id7 = w <= crk::kMapAreaWidth && h <= crk::kMapAreaHeight;
    const bool id8 = w <= kId8MapPicture.w && h <= kId8MapPicture.h;
    if (id7)
        return crk::texture_size_error(w, h);
    if (!id8)
        return "texture larger than iDrive 7's 1088x480 map area and iDrive 8's 840x720 picture";
    if (w < 64)
        return "texture smaller than 64x32";
    if (w % 2 || h % 2)
        return "texture width and height must be even";
    if (w % 4)
        return "texture width must be a multiple of 4";
    return nullptr;
}

}  // namespace woc
