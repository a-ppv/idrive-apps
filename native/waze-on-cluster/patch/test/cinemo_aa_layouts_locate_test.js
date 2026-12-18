#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* cinemo_aa_layouts_locate.js on real builds of Cinemo's Android Auto
 * library and of aapd, and perturbations of the reference builds that must
 * be refused.
 *
 * Builds: the references (CINEMO_AA_LIB, libNmeAndroidAuto.so 523deb44,
 * and AAPD_BIN, aapd 22.39.3, each checked by SHA-256) locate to the facts
 * recorded below, which were read from their code by hand (PATCH.md
 * "Android Auto's cluster map layouts"); every build in CINEMO_AA_LIBS and
 * AAPD_BINS (paths separated by ':') with a known SHA-256 locates or is
 * refused as recorded, any other is reported. A file that is not an ELF
 * is refused.
 *
 * Perturbations: each changes a copy of a reference in memory where one
 * fact is anchored (a log text, a class's name, the setters' order, the
 * refusal's 0xd, Release's code, SetCallbacks' implementation, a
 * listener's argument list, a thunk's adjustment, the display's index),
 * and the locator must refuse the copy. Nothing is written to disk; no
 * Cinemo or BMW bytes are held here.
 *
 *   CINEMO_AA_LIB=<libNmeAndroidAuto.so> AAPD_BIN=<aapd 22.39.3> \
 *     [CINEMO_AA_LIBS=<lib>:<lib>] [AAPD_BINS=<aapd>:<aapd>] node cinemo_aa_layouts_locate_test.js
 */
'use strict';

var fs = require('fs');
var crypto = require('crypto');
var L = require('../cinemo_aa_layouts_locate.js');

var LIB_SHA = '83fedb53a06fbe1e', AAPD_SHA = '6880f54c3abba40c1368f2bf254c77bd4a169323c0d4cab8f9662a7c912dcf89';
var LIB_FACTS = { callbacks: 6, getdisplay: 18, release: 1, margins: 15, content: 16, stable: 17 };
var AAPD_FACTS = { display: 1, core: 0x9011c8, end: 5, video: 0x9012a0, ready: 4, uiconfig: 5 };
/* Other builds, by SHA-256 prefix: their outcome. */
var KNOWN_LIBS = {
    /* iDrive 8's (aapd 23.16.5's Cinemo): its setters take no lock this way */
    '10446b6de0d99272': { refused: /^SetMargins: / },
};

var fails = 0;
function ok(name, cond, detail) {
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (detail !== undefined && !cond ? '  — ' + detail : '') + '\n');
    if (!cond) fails++;
}
function sha(b) { return crypto.createHash('sha256').update(b).digest('hex'); }
function json(x) { return JSON.stringify(x); }

ok('a file that is not an ELF is refused', !L.lib(Buffer.from('not an elf')).ok && !L.aapd(Buffer.from('not an elf'), 18).ok);
ok('the facts are the plan line\'s 6 and 6', L.LIB_FACTS.length === 6 && L.AAPD_FACTS.length === 6);

function list(v) { return (v || '').split(':').filter(Boolean); }
var libs = [process.env.CINEMO_AA_LIB || ''].concat(list(process.env.CINEMO_AA_LIBS)).filter(function (p, i, a) { return p && a.indexOf(p) === i; });
var aapds = [process.env.AAPD_BIN || ''].concat(list(process.env.AAPD_BINS)).filter(function (p, i, a) { return p && a.indexOf(p) === i; });
if (!libs.some(function (p) { return fs.existsSync(p); }) || !aapds.some(function (p) { return fs.existsSync(p); })) {
    process.stdout.write('SKIP: set CINEMO_AA_LIB to a copy of the unit\'s /usr/lib/cinemo/libNmeAndroidAuto.so and AAPD_BIN to its /usr/bin/aapd\n');
    process.exit(fails ? 1 : 0);
}

var LIB = null, AAPD = null;
libs.forEach(function (p) {
    if (!fs.existsSync(p)) { ok(p + ': readable', false); return; }
    var b = fs.readFileSync(p), h = sha(b), r = L.lib(b);
    if (h.indexOf(LIB_SHA) === 0) {
        LIB = b;
        ok('libNmeAndroidAuto 523deb44: located to the facts read by hand', r.ok && json(r.facts) === json(LIB_FACTS) && r.buildId === '523deb44ffc333af0ee3cdd15f741548cc3bd0eb', json(r));
        return;
    }
    var k = KNOWN_LIBS[h.slice(0, 16)];
    if (k) ok(p + ': ' + (k.refused ? 'refused as recorded' : 'located as recorded'), k.refused ? !r.ok && k.refused.test(r.reason) : r.ok, json(r));
    else process.stdout.write('note ' + p + ' (sha256 ' + h + ', build-id ' + r.buildId + '): ' + (r.ok ? 'located ' + json(r.facts) : 'refused: ' + r.reason) + '\n');
});
aapds.forEach(function (p) {
    if (!fs.existsSync(p)) { ok(p + ': readable', false); return; }
    var b = fs.readFileSync(p), h = sha(b), r = L.aapd(b, LIB_FACTS.getdisplay);
    if (h === AAPD_SHA) {
        AAPD = b;
        ok('aapd 22.39.3: located to the facts read by hand', r.ok && json(r.facts) === json(AAPD_FACTS), json(r));
        return;
    }
    process.stdout.write('note ' + p + ' (sha256 ' + h + ', build-id ' + r.buildId + '): ' + (r.ok ? 'located ' + json(r.facts) : 'refused: ' + r.reason) + '\n');
});
if (!LIB || !AAPD) {
    process.stdout.write('skip the perturbations: the references are not among the builds\n');
    process.exit(fails ? 1 : 0);
}

ok('the references with every check off: the same facts', json(L.lib(LIB, { off: L.CHECKS }).facts) === json(LIB_FACTS) &&
    json(L.aapd(AAPD, LIB_FACTS.getdisplay, { off: L.CHECKS }).facts) === json(AAPD_FACTS));
ok('aapd with another GetDisplay slot: no index found', !L.aapd(AAPD, 17).ok);

/* ---- perturbations ---------------------------------------------------- */

/* The one place `from` (bytes) is in b, replaced by `to`. */
function swap(b, from, to) {
    var f = Buffer.from(from), i = b.indexOf(f);
    if (i < 0 || b.indexOf(f, i + 1) >= 0) throw new Error('not once: ' + f.toString('hex').slice(0, 40));
    Buffer.from(to).copy(b, i);
    return b;
}
function str(b, from, to) { return swap(b, Buffer.from('\0' + from + '\0', 'latin1'), Buffer.from('\0' + to + '\0', 'latin1')); }
/* The RELA entry filling va: its offset in the file. */
function relaAt(b, va) {
    var key = Buffer.alloc(8);
    key.writeUInt32LE(va, 0);
    for (var i = b.indexOf(key); i >= 0; i = b.indexOf(key, i + 1))
        if (i % 8 === 0 && b.readUInt32LE(i + 8) === 8) return i;   /* R_X86_64_RELATIVE */
    throw new Error('no relocation at ' + va.toString(16));
}
var DISPLAY_VT = 0x3c3bd8;   /* CinemoAndroidAutoDisplay's vtable, slot 0 */

var CASES = [
    ['lib: GetDisplay\'s log text another', 'lib', function (b) { str(b, '[0x%p]->GetDisplay()', '[0x%p]->GetDisplaz()'); }],
    ['lib: SetMargins\' log text another', 'lib', function (b) { str(b, '[0x%p]->SetMargins()', '[0x%p]->SetMarginz()'); }],
    ['lib: the missing callbacks\' refusal another', 'lib', function (b) {
        swap(b, Buffer.from('Mandatory core, audio or video', 'latin1'), Buffer.from('Mandatory core, audio or vidEO', 'latin1')); }],
    ['lib: CinemoAndroidAuto another class', 'lib', function (b) { str(b, '17CinemoAndroidAuto', '17CinemoAndroidAutx'); }],
    ['lib: CinemoAndroidAutoDisplay another class', 'lib', function (b) { str(b, '24CinemoAndroidAutoDisplay', '24CinemoAndroidAutoDisplaz'); }],
    ['lib: SetMargins and SetContentInsets in each other\'s slots', 'lib', function (b) {
        var m = relaAt(b, DISPLAY_VT + 15 * 8), c = relaAt(b, DISPLAY_VT + 16 * 8), a = b.readUInt32LE(m + 16);
        b.writeUInt32LE(b.readUInt32LE(c + 16), m + 16);
        b.writeUInt32LE(a, c + 16); }],
    ['lib: SetMargins never refusing with 0xd', 'lib', function (b) {
        /* NmeAndroidAutoDisplay::SetMargins' `mov ebx,0xd` before its unlock
         * (the library's code is loaded at its file offset) */
        if (b.readUInt32BE(0x759db) !== 0xbb0d0000) throw new Error('not the refusal');
        b[0x759dc] = 0x0c; }],
    ['lib: the display\'s slot 1 not Release', 'lib', function (b) {
        var r = relaAt(b, DISPLAY_VT + 8);
        b.writeUInt32LE(b.readUInt32LE(relaAt(b, DISPLAY_VT) + 16), r + 16); }],
    ['lib: SetCallbacks\' implementation keeping one pointer', 'lib', function (b) {
        /* its stores of the video and audio callbacks: mov [rbx+0xd8],r15 ; mov [rbx+0xa0],r13 made loads */
        swap(b, [0x4c, 0x89, 0xbb, 0xd8, 0, 0, 0], [0x4c, 0x8b, 0xbb, 0xd8, 0, 0, 0]);
        swap(b, [0x4c, 0x89, 0xab, 0xa0, 0, 0, 0], [0x4c, 0x8b, 0xab, 0xa0, 0, 0, 0]); }],
    ['aapd: OnVideoUiConfigChange with another argument list', 'aapd', function (b) {
        swap(b, Buffer.from('OnVideoUiConfigChange(uint32, int,', 'latin1'), Buffer.from('OnVideoUiConfigChange(uint64, int,', 'latin1')); }],
    ['aapd: OnEndSession\'s name another', 'aapd', function (b) {
        swap(b, Buffer.from('::OnEndSession(CINEMO', 'latin1'), Buffer.from('::OnEndSessiom(CINEMO', 'latin1')); }],
    ['aapd: CinemoAndroidAutoEvents another class', 'aapd', function (b) { str(b, 'N4aapd5utils6cinemo23CinemoAndroidAutoEventsE', 'N4aapd5utils6cinemo23CinemoAndroidAutoEventsX'); }],
    ['aapd: the video listener\'s thunk to OnVideoReady adjusting another offset', 'aapd', function (b) {
        /* 0x2c8020: sub rdi,0x30 ; jmp OnVideoReady */
        var o = 0x2c8020 - 0x0;   /* aapd's code segment is loaded at its file offset */
        if (b[o] !== 0x48 || b[o + 1] !== 0x83 || b[o + 2] !== 0xef || b[o + 3] !== 0x30) throw new Error('not the thunk');
        b[o + 3] = 0x28; }],
    ['aapd: GetDisplay\'s index out of range', 'aapd', function (b) {
        swap(b, [0xba, 0x01, 0, 0, 0, 0x4c, 0x89, 0xe6, 0x4c, 0x89, 0xef, 0x41, 0xff, 0xd6], [0xba, 0x09, 0, 0, 0, 0x4c, 0x89, 0xe6, 0x4c, 0x89, 0xef, 0x41, 0xff, 0xd6]); }],
];
CASES.forEach(function (t) {
    var b = Buffer.from(t[1] === 'lib' ? LIB : AAPD), r;
    try { t[2](b); } catch (e) { ok(t[0] + ': perturbation made', false, e.message); return; }
    r = t[1] === 'lib' ? L.lib(b) : L.aapd(b, LIB_FACTS.getdisplay);
    ok(t[0] + ': refused', !r.ok, json(r));
});

/* aapd's display index another in range: located with it */
var d2 = swap(Buffer.from(AAPD), [0xba, 0x01, 0, 0, 0, 0x4c, 0x89, 0xe6, 0x4c, 0x89, 0xef, 0x41, 0xff, 0xd6], [0xba, 0x02, 0, 0, 0, 0x4c, 0x89, 0xe6, 0x4c, 0x89, 0xef, 0x41, 0xff, 0xd6]);
ok('aapd: GetDisplay(2): located with display 2', L.aapd(d2, LIB_FACTS.getdisplay).facts.display === 2);

process.stdout.write(fails ? ('\n' + fails + ' check(s) failed\n') : '\nall checks passed\n');
process.exit(fails ? 1 : 0);
