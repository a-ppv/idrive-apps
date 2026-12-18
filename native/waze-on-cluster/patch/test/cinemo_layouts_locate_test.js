#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* cinemo_layouts_locate.js on real builds of Cinemo's CarPlay library, and
 * perturbations of the reference build that must be refused.
 *
 * Builds: the reference (CINEMO_CP_LIB, libNmeCarPlay.so of carplay
 * 22.28.3, checked by SHA-256) locates to the facts recorded below, which
 * were read from its code by hand (PATCH.md "CarPlay's cluster map
 * layouts"); every build in CINEMO_CP_LIBS (paths separated by ':') with a
 * known build-id locates as recorded, any other is reported. A file that is
 * not the library is refused.
 *
 * Perturbations: each changes a copy of the reference in memory where one
 * fact is anchored (the call to SetInitialInfoResponse's implementation,
 * the display count's place, the area lookup's shift, a safe area field,
 * the adjacency list's element size, the callbacks' copy, a callback's log
 * text, UpdateViewArea's log text), and the locator must refuse the copy.
 * Nothing is written to disk; no Cinemo bytes are held here.
 *
 *   CINEMO_CP_LIB=<libNmeCarPlay.so 22.28.3> [CINEMO_CP_LIBS=<lib>:<lib>] node cinemo_layouts_locate_test.js
 */
'use strict';

var fs = require('fs');
var crypto = require('crypto');
var L = require('../cinemo_layouts_locate.js');
var E = require('../carplay_locate.js').elf;

var REF_SHA = 'a4ead81b5c57b29e66079f12784d2ede363f220f99a836022112b05741e8508f';
var FACTS_22 = { displays: 0x38, ndisplays: 0x40, dstride: 0x70, uuid: 0x28, px: 0x18, mm: 0x20, areas: 0x40, nareas: 0x48, astride: 0x20,
    asafe: 0x10, atrans: 0x18, init: 0x50, adj: 0x58, nadj: 0x60, cbsize: 0xc8, cbinit: 0, cbfinal: 8, cbstarted: 0x10, cbview: 0xa8 };
var KNOWN = {
    /* carplay 22.28.3's (swfl_000056e5.bin.030_016_002) */
    '7eaabb0fd9fdb8450394dea0a9367f46a2de9c59': FACTS_22,
    /* carplay 23.12.3's: the same structs (carplay 23.12.3 itself is not
     * patchable, so no plan carries them) */
    '92b581bb4a1be00d4d18d4e9df887cc77517c610': FACTS_22,
};

var fails = 0;
function ok(name, cond, detail) {
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (detail !== undefined && !cond ? '  — ' + detail : '') + '\n');
    if (!cond) fails++;
}
function hexFacts(f) { var o = {}; L.FACTS.forEach(function (k) { if (f && k in f) o[k] = f[k].toString(16); }); return JSON.stringify(o); }
function sha(b) { return crypto.createHash('sha256').update(b).digest('hex'); }

ok('a file that is not an ELF is refused', !L.lib(Buffer.from('not an elf')).ok);
ok('an unknown check name throws', (function () { try { L.lib(Buffer.alloc(0), { off: ['nope'] }); return false; } catch (e) { return true; } })());
ok('the facts are the plan line\'s 19', L.FACTS.length === 19);

var SRC = process.env.CINEMO_CP_LIB || '';
var others = (process.env.CINEMO_CP_LIBS || '').split(':').filter(Boolean);
if (!fs.existsSync(SRC)) {
    process.stdout.write('SKIP: set CINEMO_CP_LIB to a copy of the unit\'s /usr/lib/cinemo/libNmeCarPlay.so (carplay 22.28.3)\n');
    process.exit(fails ? 1 : 0);
}
var REF = fs.readFileSync(SRC);
if (sha(REF) !== REF_SHA) { process.stdout.write('SKIP: CINEMO_CP_LIB is not carplay 22.28.3\'s libNmeCarPlay.so\n'); process.exit(fails ? 1 : 0); }
var ref = L.lib(REF);
ok('the reference locates to the recorded facts', ref.ok && ref.buildId === '7eaabb0fd9fdb8450394dea0a9367f46a2de9c59' &&
   hexFacts(ref.facts) === hexFacts(FACTS_22), (ref.reason || '') + ' ' + hexFacts(ref.facts));
ok('another ELF (node) is refused', !L.lib(fs.readFileSync(process.execPath)).ok);

others.forEach(function (p) {
    var b = fs.readFileSync(p), r = L.lib(b);
    if (!KNOWN[r.buildId]) { process.stdout.write('note ' + p + ': build ' + r.buildId + ' (' + sha(b) + '): ' + (r.ok ? 'located ' + hexFacts(r.facts) : r.reason) + '\n'); return; }
    ok(p + ' (' + r.buildId + ') locates to its recorded facts', r.ok && hexFacts(r.facts) === hexFacts(KNOWN[r.buildId]), r.reason || hexFacts(r.facts));
});

/* ---- perturbations of the reference ---- */
var im = new E.Image(REF, E.parseElf(REF));
/* the bytes at the reference's address va must read `hex` (the anchor) */
function at(b, va, hex) {
    var o = im.off(va);
    if (o === null || b.toString('hex', o, o + hex.length / 2) !== hex) throw new Error('perturbation anchor 0x' + va.toString(16) + ' does not read ' + hex);
    return o;
}
function refused(name, mutate) {
    var b = Buffer.from(REF);
    mutate(b);
    var r = L.lib(b);
    ok(name + ': refused', !r.ok, 'located ' + hexFacts(r.facts));
}
function bytes(b, o, hex) { Buffer.from(hex, 'hex').copy(b, o); }

refused('SetInitialInfoResponse calls its implementation after add rsi, not add rdi', function (b) {
    b[at(b, 0x190d5, '4883c748e8') + 2] = 0xc6;
});
refused('the display count not right after the displays', function (b) {
    b[at(b, 0xb0b5b, '49394740') + 3] = 0x48;
});
refused('the area lookup shifting right, not left', function (b) {
    b[at(b, 0xb0464, '48c1e005') + 2] = 0xf8;
});
refused('the safe area\'s fifth field not read', function (b) {
    b[at(b, 0xb03b6, '8b5210') + 2] = 0x14;
});
refused('the adjacency list\'s elements 8 bytes', function (b) {
    b[at(b, 0xb051e, '4a8d14aa') + 3] = 0xea;
});
refused('the callbacks not copied whole', function (b) {
    b[at(b, 0xa5d9c, 'f30f6f4340') + 4] = 0x48;
});
refused('fnVideoSetViewArea\'s log text renamed', function (b) {
    var t = Buffer.from('callback fnVideoSetViewArea=0x%p\0', 'latin1'), o = b.indexOf(t);
    if (o < 0) throw new Error('no fnVideoSetViewArea text');
    b[o + 9] = 0x46;
});
refused('UpdateViewArea\'s log text renamed', function (b) {
    var t = Buffer.from('[0x%p]->UpdateViewArea()\0', 'latin1'), o = b.indexOf(t);
    if (o < 0) throw new Error('no UpdateViewArea text');
    bytes(b, o + 8, '75');
});
refused('SetInitialInfoResponse\'s log text twice', function (b) {
    var t = Buffer.from('[0x%p]->SetInitialInfoResponse()\0', 'latin1'), o = b.indexOf(t), u = Buffer.from('[0x%p]->UpdateViewArea()\0', 'latin1');
    var o2 = b.indexOf(u);
    if (o < 0 || o2 < 0) throw new Error('no texts');
    /* the second one where UpdateViewArea's was, cut to fit: a stray copy */
    bytes(b, o2, Buffer.from('[0x%p]->SetInitialInfoResponse()', 'latin1').slice(0, u.length - 1).toString('hex'));
});

process.stdout.write(fails ? fails + ' failed\n' : 'all passed\n');
process.exit(fails ? 1 : 0);
