// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* coding.js — the cluster the car is coded with, shared by carplay_patch.js,
 * aapd_patch.js, recovery.js, patchd.js and logs_extra.js.
 *
 * The firmware's Runtime Variant Provider (runvariantp.service, before
 * basic.target) reads KOMBI_HUD.KI_KOMBI_VARIANT with the firmware's own
 * coding layout and publishes it as the one file in /run/variant/kombi,
 * named for the value: high_4_1 (7), ic_box_high (9), ic_box_mid (10),
 * nicht_aktiv (0), high_35up (1), mid_35up_apix (2), ...; a value outside
 * its table as nicht_aktiv. Every name in its table is letters, digits and
 * underscores. The folder is root's and sin_rvp's only. --kombi <dir> or
 * WOC_KOMBI points it elsewhere for tests.
 *
 * Node 8 on the unit, no dependencies. */
'use strict';

var fs = require('fs');

var KOMBI_DIR = '/run/variant/kombi';
/* The cluster the map is made for (KI_KOMBI_VARIANT 7), the ones that
 * stream the map themselves (9, 10), and no cluster display (0). */
var WANT = 'high_4_1';
var BUILT_IN = ['ic_box_high', 'ic_box_mid'];
var NONE = 'nicht_aktiv';

/* KI_KOMBI_VARIANT of the names the firmware's provider gives for them,
 * where known: what a patch record keeps (inmem.js), the number every
 * release's boot recovery compares. */
var NUMBER = { nicht_aktiv: 0, high_35up: 1, mid_35up_apix: 2, high_4_1: 7, ic_box_high: 9, ic_box_mid: 10 };

function kombiDir(dir) { return dir || process.env.WOC_KOMBI || KOMBI_DIR; }

/* {kombi} or {err}: a folder that cannot be read or holds nothing (not
 * published yet) is unreadable. One that holds anything but one name of
 * letters, digits and underscores is no folder the provider writes: kombi
 * UNEXPECTED, a cluster the patch is not made for, with what it holds in
 * held. */
var UNEXPECTED = 'unexpected';
function readCoding(dir) {
    var d = kombiDir(dir), names;
    try { names = fs.readdirSync(d); } catch (e) { return { err: d + ' unreadable' }; }
    if (!names.length) return { err: d + ' holds nothing' };
    if (names.length === 1 && /^[A-Za-z0-9_]+$/.test(names[0])) return { kombi: names[0] };
    return { kombi: UNEXPECTED, held: JSON.stringify(names.sort()) };
}

/* The folder by the names it holds, for a cache of what was read from it:
 * one name replaced by another within the folder's mtime resolution is a
 * change. */
function folderKey(dir) {
    try { return JSON.stringify(fs.readdirSync(kombiDir(dir)).sort()); } catch (e) { return '-'; }
}

/* Why the patch is not for a coding readCoding read ({kombi} or {err}), or
 * null. high_4_1 is the supported cluster; ic_box_high and ic_box_mid
 * stream the map natively; nicht_aktiv codes no cluster display; a coding
 * that cannot be read is planned as high_4_1 on trial. */
function codingRefusal(cd) {
    if (cd.err || cd.kombi === WANT) return null;
    return cd.kombi === NONE ? 'not supported on this car (kombi ' + NONE + ': no cluster display is coded)'
        : BUILT_IN.indexOf(cd.kombi) >= 0 ? 'built in on this cluster (kombi ' + cd.kombi + ': CarPlay and Android Auto stream the cluster map themselves)'
        : 'not supported on this cluster (kombi ' + cd.kombi + '; the map is made for ' + WANT + ')';
}

/* The status line of a coding readCoding read (patchd reads it back with
 * STATUS_RE: the name, or no match when unreadable). */
function statusText(cd) { return cd.err ? 'unreadable (' + cd.err + ')' : 'kombi ' + cd.kombi + (cd.held ? ' (the folder holds ' + cd.held + ')' : ''); }
var STATUS_RE = /^kombi ([A-Za-z0-9_]+)(?: \(.*\))?$/;

module.exports = { KOMBI_DIR: KOMBI_DIR, WANT: WANT, NUMBER: NUMBER, UNEXPECTED: UNEXPECTED, BUILT_IN: BUILT_IN, NONE: NONE, kombiDir: kombiDir, readCoding: readCoding, folderKey: folderKey,
    codingRefusal: codingRefusal, statusText: statusText, STATUS_RE: STATUS_RE };
