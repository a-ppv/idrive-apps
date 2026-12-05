// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "map_size.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "map_geometry.h"

using namespace woc;

static int failures = 0;

static void expect(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

int main()
{
    char tmpl[] = "/tmp/map_size_test.XXXXXX";
    const char *dir = mkdtemp(tmpl);
    expect(dir != nullptr, "a scratch folder");
    const std::string ma = std::string(dir) + "/oap-mainapp21";
    expect(head_unit_generation(ma) == 7, "without MainApp-21's folder: iDrive 7");
    FILE *f = fopen(ma.c_str(), "w");
    if (f)
        fclose(f);
    expect(head_unit_generation(ma) == 7, "a file of that name is no folder: iDrive 7");
    unlink(ma.c_str());
    mkdir(ma.c_str(), 0755);
    expect(head_unit_generation(ma) == 8, "with MainApp-21's folder: iDrive 8");
    rmdir(ma.c_str());
    rmdir(dir);

    const MapSize a = map_picture(7), b = map_picture(8);
    expect(a.w == 1088 && a.h == 480, "iDrive 7: the cluster's 1088x480 map area");
    expect(b.w == 840 && b.h == 720, "iDrive 8: 840x720");
    /* iDrive 8's picture has the shape of the IC box's 874x749 map area, and
     * the renderer's map quad fills that area with it */
    const crk::QuadRect q = crk::map_quad(874, 749, b.w, b.h);
    expect(q.x == 0 && q.y == 0 && q.w == 874 && q.h == 749, "840x720 fills the 874x749 map target");
    const crk::QuadRect q7 = crk::map_quad(1088, 480, a.w, a.h);
    expect(q7.x == 0 && q7.y == 0 && q7.w == 1088 && q7.h == 480, "1088x480 fills iDrive 7's map slot");

    expect(!tex_size_error(1088, 480) && !tex_size_error(840, 720) && !tex_size_error(720, 320), "both pictures and a smaller one");
    expect(!tex_size_error(800, 600), "inside iDrive 8's picture");
    expect(tex_size_error(1088, 720) != nullptr, "taller than iDrive 7's area and wider than iDrive 8's picture");
    expect(tex_size_error(844, 720) != nullptr && tex_size_error(840, 722) != nullptr, "larger than iDrive 8's picture");
    expect(tex_size_error(844, 480) == nullptr, "inside iDrive 7's area");
    expect(tex_size_error(838, 600) != nullptr, "width not a multiple of 4");
    expect(tex_size_error(840, 601) != nullptr, "odd height");
    expect(tex_size_error(60, 600) != nullptr, "narrower than 64");
    expect(tex_size_error(1087, 480) != nullptr, "kit's rules inside iDrive 7's area");

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("map_size_test: ok\n");
    return 0;
}
