// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* carplay_conf.js — the cluster display CarPlay describes to the phone, in
 * a copy of /etc/carplay.conf (or /etc/carplay_bmw_m.conf), on a carplay
 * build that reads it from there (PATCH.md "carplay.conf").
 *
 * Such a build's ICSafeAreaProvider takes the cluster's pixel size,
 * physical size and view and safe areas from SCREENS.KOMBI_DISPLAY,
 * AZV_HIGH or AZV_MID by the variant, and AlternateDisplays the URL ShowUI
 * sends from OPTIONS: 2ND_VIDEO_MAIN_SUGGEST_URL (2ND_VIDEO_MAP_SUGGEST_URL
 * while the HUD shows the phone's guidance), followed by `?` and
 * SHOW_UI_OPTIONS. The copy gives every KOMBI_DISPLAY entry the geometry
 * this tool shows (each of its view/safe area entries, IC_LAYOUT_TYPE
 * kept) and makes 2ND_VIDEO_MAIN_SUGGEST_URL the map URL, so the phone
 * draws the map at that size from the stream's start. Everything else
 * stays as it is (as JSON: the copy is the file parsed and written out
 * again, two spaces an indent).
 *
 * Node 8 on the unit, no dependencies. */
'use strict';

var MAP_URL = 'maps:/car/instrumentcluster/map';
var MAIN_URL = '2ND_VIDEO_MAIN_SUGGEST_URL';

function parse(text) {
    var j;
    try { j = JSON.parse(text); } catch (e) { return { err: 'not JSON' }; }
    var k = j && j.SCREENS && j.SCREENS.KOMBI_DISPLAY;
    if (!k || typeof k !== 'object') return { err: 'no SCREENS.KOMBI_DISPLAY' };
    var keys = Object.keys(k).filter(function (n) { return /^AZV_/.test(n); });
    if (!Array.isArray(k.AZV_HIGH) || !k.AZV_HIGH.length) return { err: 'no SCREENS.KOMBI_DISPLAY.AZV_HIGH entry' };
    if (keys.some(function (n) { return !Array.isArray(k[n]) || k[n].some(function (e) { return !e || typeof e !== 'object'; }); }))
        return { err: 'a SCREENS.KOMBI_DISPLAY entry is not a list of displays' };
    if (!j.OPTIONS || typeof j.OPTIONS !== 'object' || typeof j.OPTIONS[MAIN_URL] !== 'string') return { err: 'no OPTIONS.' + MAIN_URL };
    return { j: j, keys: keys };
}

function out(j) { return JSON.stringify(j, null, 2) + '\n'; }

/* The geometry of a display entry: {w, h, mmw, mmh, safew, safeh, safex,
 * safey} from its size and its first view/safe area, or null. */
function geometryOf(e) {
    var a = Array.isArray(e.VIEW_SAFE_AREAS) ? e.VIEW_SAFE_AREAS[0] : null;
    var g = { w: e.RESOLUTION_X, h: e.RESOLUTION_Y, mmw: e.PHYSICAL_SIZE_X, mmh: e.PHYSICAL_SIZE_Y,
              safew: a && a.SAFE_AREA_RESOLUTION_X, safeh: a && a.SAFE_AREA_RESOLUTION_Y, safex: a && a.SAFE_AREA_OFFSET_X, safey: a && a.SAFE_AREA_OFFSET_Y };
    return Object.keys(g).every(function (n) { return typeof g[n] === 'number' && g[n] >= 0 && Math.floor(g[n]) === g[n]; }) ? g : null;
}

/* The copy of `text` with geometry g in every KOMBI_DISPLAY entry and the
 * map URL as 2ND_VIDEO_MAIN_SUGGEST_URL. Throws with why when the file
 * lacks what the copy changes. */
function transform(text, g) {
    var p = parse(text);
    if (p.err) throw new Error(p.err);
    var k = p.j.SCREENS.KOMBI_DISPLAY;
    p.keys.forEach(function (n) {
        k[n].forEach(function (e) {
            e.RESOLUTION_X = g.w; e.RESOLUTION_Y = g.h;
            e.PHYSICAL_SIZE_X = g.mmw; e.PHYSICAL_SIZE_Y = g.mmh;
            var areas = Array.isArray(e.VIEW_SAFE_AREAS) && e.VIEW_SAFE_AREAS.length ? e.VIEW_SAFE_AREAS : [{}];
            areas.forEach(function (a) {
                a.VIEW_AREA_RESOLUTION_X = g.w; a.VIEW_AREA_RESOLUTION_Y = g.h; a.VIEW_AREA_OFFSET_X = 0; a.VIEW_AREA_OFFSET_Y = 0;
                a.SAFE_AREA_RESOLUTION_X = g.safew; a.SAFE_AREA_RESOLUTION_Y = g.safeh; a.SAFE_AREA_OFFSET_X = g.safex; a.SAFE_AREA_OFFSET_Y = g.safey;
            });
            e.VIEW_SAFE_AREAS = areas;
        });
    });
    p.j.OPTIONS[MAIN_URL] = MAP_URL;
    return out(p.j);
}

/* The geometry `copy` gives, when it is exactly our copy of `orig`, else
 * null. */
function edited(orig, copy) {
    var p = parse(copy);
    if (p.err) return null;
    var g = geometryOf(p.j.SCREENS.KOMBI_DISPLAY.AZV_HIGH[0]);
    if (!g) return null;
    try { return transform(orig, g) === copy ? g : null; } catch (e) { return null; }
}

/* Why `text` cannot be the original a copy is made from, or null: a file
 * lacking what the copy changes, or one that already reads as a copy of
 * ours. */
function check(text) {
    var p = parse(text);
    if (p.err) return p.err;
    var g = geometryOf(p.j.SCREENS.KOMBI_DISPLAY.AZV_HIGH[0]);
    if (g && p.j.OPTIONS[MAIN_URL] === MAP_URL && transform(text, g) === out(p.j)) return 'it already holds our geometry';
    return null;
}

module.exports = { MAP_URL: MAP_URL, transform: transform, edited: edited, check: check, geometryOf: geometryOf };
