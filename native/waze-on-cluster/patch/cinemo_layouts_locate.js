// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* cinemo_layouts_locate.js — finds, in Cinemo's CarPlay library
 * (/usr/lib/cinemo/libNmeCarPlay.so), what libwocpatch.so's cluster map
 * layouts rely on (PATCH.md "CarPlay's cluster map layouts"), by code
 * structure, for the carplay plan's cp-layouts line. No list of builds
 * decides it. It only reads the buffer.
 *
 * The layout of the info carplay hands ICinemoCarPlay::SetInitialInfoResponse
 * and of the callbacks it hands SetCallbacks are the library's public
 * structs; the library copies both, field by field, during the call. Each
 * fact is read from that copying code:
 *
 *   the info  SetInitialInfoResponse: the one function loading its log text
 *             "[0x%p]->SetInitialInfoResponse(...)" calls, after `add
 *             rdi,imm8`, its implementation, which calls the function that
 *             copies the info (the one of its callees that reads as below);
 *   displays, ndisplays, dstride
 *             in that copy, with the info in the register rsi is moved to:
 *             `add rD,[info+displays]` (the display at the loop's index, the
 *             index kept at [rsp+s]), `add qword [rsp+s],dstride` and `cmp
 *             [info+ndisplays],r` closing the loop;
 *   areas, nareas, astride
 *             in the loop: `mov rA,rI ; shl rA,k ; add rA,[rD+areas]` (the
 *             area at index rI, astride 1 << k), `cmp [rD+nareas],rI`;
 *   asafe, atrans
 *             the area's safe area pointer `mov r,[rA+asafe]` right after,
 *             whose five dwords (w, h, x, y, drawUIOutsideSafeArea) are read,
 *             the area's own four (w, h, x, y) and its transition byte
 *             `movzx r32,byte [rA+atrans]`;
 *   adj, nadj the adjacent areas: `mov rJ,[rD+adj]`, then `lea rJ,[rJ+rK*4]`,
 *             `cmp [rD+nadj],rK`;
 *   init      the one dword read from the display between nareas and adj;
 *   uuid      the first of the two strings read from the display (`mov
 *             rsi,[rD+uuid]`, each handed to a call);
 *   px, mm    six dwords read in a row from the display, at hdr..hdr+0x14:
 *             features, maxFPS, the pixel size (px = hdr+8) and the
 *             physical size (mm = hdr+0x10), each a height, then a width
 *             (carplay 22.28.3's info holds its 1088x480 cluster as 480,
 *             1088, which the library's own log prints as (1088, 480));
 *   the callbacks
 *             SetCallbacks: the one function loading "[0x%p]->SetCallbacks(
 *             ...)" calls, after `add rdi,imm8`, its implementation, which
 *             logs each callback's pointer, `push qword [rB+off]` next to
 *             the `lea` of its text "callback <name>=0x%p": cbinit
 *             (fnInitialize), cbfinal (fnFinalize), cbstarted
 *             (fnSessionStarted), cbview (fnVideoSetViewArea); cbsize, the
 *             struct's size: the 64-bit fields it copies in a row from the
 *             start, past every callback it logs;
 *   UpdateViewArea
 *             its log text "[0x%p]->UpdateViewArea(...)" once (the preload
 *             finds the slot by it, as it finds SetInitialInfoResponse's and
 *             SetCallbacks').
 *
 * lib(buf, { off: [check names] }) -> { ok, reason, buildId, facts };
 * each check has a name (CHECKS), and `off` skips those for the mutation
 * test. Node 8 on the unit, no dependencies. */
'use strict';

var E = require('./carplay_locate.js').elf;
var X86 = require('./x86_flow.js');

var CHECKS = ['texts', 'sir-impl', 'copy-once', 'copy-info', 'copy-displays', 'copy-stride', 'copy-areas', 'copy-area', 'copy-safe',
    'copy-adj', 'copy-init', 'copy-uuid', 'copy-sizes', 'cb-impl', 'cb-names', 'cb-copy'];
var off = {};
function on(name) { return !off[name]; }

/* The order the plan line carries the facts in (carplay_patch.js, wocpatch.c). */
var FACTS = ['displays', 'ndisplays', 'dstride', 'uuid', 'px', 'mm', 'areas', 'nareas', 'astride', 'asafe', 'atrans', 'init', 'adj', 'nadj',
    'cbsize', 'cbinit', 'cbfinal', 'cbstarted', 'cbview'];
var CALLBACKS = { cbinit: 'fnInitialize', cbfinal: 'fnFinalize', cbstarted: 'fnSessionStarted', cbview: 'fnVideoSetViewArea' };
/* a log text's argument list, at most this long */
var ARGS = 16;
/* an area's fields are read this near its lookup */
var AREA_NEAR = 0x100;
/* a function's instructions are read this far, at most */
var FN_MAX = 0x8000;

/* ---- instructions --------------------------------------------------------- */

/* The instruction at p with its operands: { at, len, kind, to, W, op (one
 * byte, or 0x0f00 | the second), reg, mod, rm, base (-2 rip, -1 none),
 * index, scale, disp, imm } or null when it does not decode. */
function insn(buf, p, end) {
    var d = X86.decode(buf, p, end);
    if (!d) return null;
    var q = p;
    while (q < p + d.len && [0x66, 0xf2, 0xf3, 0x2e, 0x3e, 0x26, 0x36, 0x64, 0x65, 0xf0].indexOf(buf[q]) >= 0) q++;
    var rex = (buf[q] & 0xf0) === 0x40 ? buf[q++] : 0, op = buf[q++];
    if (op === 0x0f) op = 0x0f00 | buf[q++];
    var out = { at: p, len: d.len, kind: d.kind, to: d.to, W: !!(rex & 8), op: op, reg: -1, mod: -1, rm: -1, base: -1, index: -1, scale: 1, disp: 0, imm: null };
    var hasModrm = d.mem !== undefined || [0x89, 0x8b, 0x8d, 0x03, 0x39, 0x3b, 0x83, 0x85, 0xc1, 0xff, 0x0fb6, 0x0fb7].indexOf(op) >= 0;
    if (!hasModrm || q >= p + d.len) return out;
    var v = buf[q++];
    out.mod = v >> 6; out.reg = ((v >> 3) & 7) | ((rex & 4) << 1); out.rm = (v & 7) | ((rex & 1) << 3);
    if (out.mod !== 3) {
        if ((v & 7) === 4) {
            var sib = buf[q++];
            out.scale = 1 << (sib >> 6);
            out.index = ((sib >> 3) & 7) | ((rex & 2) << 2);
            if (out.index === 4) out.index = -1;
            out.base = (sib & 7) | ((rex & 1) << 3);
            if ((sib & 7) === 5 && out.mod === 0) { out.base = -1; out.disp = buf.readInt32LE(q); q += 4; }
        } else if (out.mod === 0 && (v & 7) === 5) { out.base = -2; out.disp = buf.readInt32LE(q); q += 4; }
        else out.base = out.rm;
        if (out.mod === 1) { out.disp = buf.readInt8(q); q += 1; } else if (out.mod === 2) { out.disp = buf.readInt32LE(q); q += 4; }
    }
    if (q < p + d.len) out.imm = d.len - (q - p) === 1 ? buf.readInt8(q) : d.len - (q - p) === 4 ? buf.readInt32LE(q) : null;
    return out;
}

/* The instructions of the function `fn` ({ off, end }) in a row, or null
 * when one does not decode. */
function linear(buf, fn) {
    var out = [], end = Math.min(fn.end, fn.off + FN_MAX);
    for (var p = fn.off; p < end;) { var i = insn(buf, p, end); if (!i) return null; out.push(i); p += i.len; }
    return out;
}

function mem(i, base) { return i.mod !== 3 && i.mod >= 0 && i.base === base && i.index < 0; }

/* ---- strings ----------------------------------------------------------------- */

/* The file offsets of the whole strings `start`, then at most ARGS
 * printable characters other than ')', then ")" (a log text), or exactly
 * `start` when `exact`. */
function texts(buf, start, exact) {
    var k = Buffer.from(start, 'latin1'), out = [];
    for (var i = buf.indexOf(k); i >= 0; i = buf.indexOf(k, i + 1)) {
        if (i > 0 && buf[i - 1] !== 0) continue;
        var j = i + k.length;
        if (exact) { if (buf[j] === 0) out.push(i); continue; }
        while (j < buf.length && j - i - k.length <= ARGS && buf[j] !== 0x29 && buf[j] >= 0x20 && buf[j] < 0x7f) j++;
        if (buf[j] === 0x29 && buf[j + 1] === 0) out.push(i);
    }
    return out;
}

/* The functions loading one of `offs` with a rip-relative lea. */
function funcsLoading(im, offs) {
    var refs = E.leaRefs(im, offs), out = [];
    Object.keys(refs).forEach(function (k) {
        refs[k].forEach(function (p) { var f = im.func(p); if (f && !out.some(function (g) { return g.off === f.off; })) out.push(f); });
    });
    return out;
}

function fail(out, why) { out.reason = why; return out; }

/* The implementation a public method calls: the one call target right
 * after `add rdi,imm8` in the one function loading the method's log text.
 * { pub, impl } (file offsets) or { err }. */
function implOf(im, name, check) {
    var t = texts(im.buf, '[0x%p]->' + name + '(');
    if (t.length !== 1) return { err: name + ': its log text found ' + t.length + ' times' };
    var fs = funcsLoading(im, t);
    if (fs.length !== 1) return { err: name + ': ' + fs.length + ' functions load its log text' };
    var ins = linear(im.buf, fs[0]), to = [];
    if (!ins) return { err: name + ': its function does not decode' };
    ins.forEach(function (x, k) {
        var c = ins[k + 1];
        if (x.op === 0x83 && x.W && x.mod === 3 && x.rm === 7 && (x.reg & 7) === 0 && x.imm > 0 && c && c.kind === 'call') {
            var f = im.func(c.to);
            if (f && f.off === c.to && to.indexOf(c.to) < 0) to.push(c.to);
        }
    });
    if (to.length !== 1 && (on(check) || !to.length)) return { err: name + ': ' + to.length + ' implementations called after add rdi' };
    return { pub: fs[0].off, impl: to[0] };
}

/* ---- the info's copy ---------------------------------------------------------- */

/* The facts of the info, from the function `fn` if it is the copy:
 * { facts } or { err } (or null when it is not one at all). */
function copyFacts(im, fn) {
    var buf = im.buf, ins = linear(buf, fn);
    if (!ins) return null;
    /* the register the info (rsi) is moved to, in its prologue */
    var info = -1;
    for (var k = 0; k < ins.length && k < 16; k++) {
        var x = ins[k];
        if (x.op === 0x89 && x.W && x.mod === 3 && x.reg === 6) { info = x.rm; break; }
        if (x.op === 0x8b && x.W && x.mod === 3 && x.rm === 6) { info = x.reg; break; }
    }
    if (info < 0) return null;
    /* the display: mov rD,[rsp+s] ; add rD,[info+displays] (other arrays
     * of the info are walked the same way: the displays' loop is the one
     * that reads areas as below) */
    var adds = [];
    ins.forEach(function (x, k) { if (x.op === 0x03 && x.W && mem(x, info)) adds.push(k); });
    if (!adds.length) return null;
    var found = [], why = null;
    adds.forEach(function (k) {
        var r = displayLoop(ins, k, info);
        if (r.facts) found.push(r.facts); else if (r.near) why = why || r.err;
    });
    if (found.length !== 1 && (on('copy-displays') || !found.length))
        return { err: found.length ? 'the info\'s copy: ' + found.length + ' display loops' : why || 'the info\'s copy: no display loop' };
    return { facts: found[0] };
}

/* The display loop starting at ins[k] (`add rD,[info+displays]`): { facts },
 * or { err, near } (near: it reads areas, so its error is the copy's). */
function displayLoop(ins, k0, info) {
    var a = ins[k0], prev = ins[k0 - 1], D = a.reg;
    if (!prev || !(prev.op === 0x8b && prev.W && prev.reg === D && mem(prev, 4))) return { err: 'not the index at a stack slot' };
    var slot = prev.disp;
    /* the loop's end: add qword [rsp+s],dstride ... cmp [info+ndisplays],r */
    var stride = null, ndisplays = null, endAt = -1;
    for (var j = k0 + 1; j < ins.length; j++) {
        var y = ins[j];
        if (y.op === 0x83 && y.W && (y.reg & 7) === 0 && mem(y, 4) && y.disp === slot) stride = y.imm;
        if (stride !== null && y.op === 0x39 && y.W && mem(y, info)) { ndisplays = y.disp; endAt = j; break; }
    }
    if (stride === null || ndisplays === null || stride <= 0) return { err: 'no stride and count closing its loop' };
    var body = ins.slice(k0, endAt), f = { displays: a.disp, ndisplays: ndisplays, dstride: stride };
    if (ndisplays !== a.disp + 8 && on('copy-stride')) return { err: 'the info\'s copy: the display count not after the displays', near: true };
    function reads(base, w) { return body.filter(function (x) { return x.op === 0x8b && x.W === w && mem(x, base); }); }

    /* the areas: mov rA,rI ; shl rA,k ; add rA,[rD+areas] ; cmp [rD+nareas],rI */
    var ar = [];
    body.forEach(function (x, k) {
        var s = body[k - 1], m = body[k - 2];
        if (x.op === 0x03 && x.W && mem(x, D) && s && s.op === 0xc1 && s.W && s.mod === 3 && (s.reg & 7) === 4 && s.rm === x.reg &&
            m && m.op === 0x89 && m.W && m.mod === 3 && m.rm === x.reg) ar.push({ at: k, A: x.reg, I: m.reg, areas: x.disp, astride: 1 << s.imm });
    });
    if (!ar.length) return { err: 'no area lookup' };
    if (ar.length !== 1 && on('copy-areas')) return { err: 'the info\'s copy: ' + ar.length + ' area lookups', near: true };
    var A = ar[0];
    var nareas = body.filter(function (x) { return x.op === 0x39 && x.W && mem(x, D) && x.reg === A.I; });
    if (nareas.length !== 1 && (on('copy-areas') || !nareas.length)) return { err: 'the info\'s copy: the area count compared ' + nareas.length + ' times', near: true };
    f.areas = A.areas; f.nareas = nareas[0].disp; f.astride = A.astride;
    /* the area's safe area pointer, right after; its own fields and transition byte */
    var near = body.filter(function (x) { return Math.abs(x.at - body[A.at].at) <= AREA_NEAR; });
    var sp = body.slice(A.at + 1, A.at + 4).filter(function (x) { return x.op === 0x8b && x.W && mem(x, A.A); });
    var own = [0, 4, 8, 12].every(function (o) { return near.some(function (x) { return x.op === 0x8b && !x.W && mem(x, A.A) && x.disp === o; }); });
    var tr = near.filter(function (x) { return x.op === 0x0fb6 && mem(x, A.A) && x.disp > 12; });
    if ((sp.length !== 1 || !own || tr.length !== 1) && (on('copy-area') || !sp.length || !tr.length))
        return { err: 'the info\'s copy: the area\'s safe area, fields and transition not read as one area', near: true };
    f.asafe = sp[0].disp; f.atrans = tr[0].disp;
    var S = sp[0].reg;
    var safe = [0, 4, 8, 12, 16].every(function (o) { return near.some(function (x) { return x.op === 0x8b && !x.W && mem(x, S) && x.disp === o; }); });
    if (!safe && on('copy-safe')) return { err: 'the info\'s copy: the safe area\'s five fields not read', near: true };
    /* the adjacent areas: mov rJ,[rD+adj] ; (up to two others) ; lea rJ,[rJ+rK*4] ;
     * cmp [rD+nadj],rK */
    var adj = [];
    body.forEach(function (x, k) {
        if (!(x.op === 0x8b && x.W && mem(x, D))) return;
        for (var n = k + 1; n < body.length && n <= k + 3; n++) {
            var l = body[n];
            if (l.op === 0x8d && l.W && l.mod !== 3 && l.base === x.reg && l.index >= 0 && l.scale === 4 && l.disp === 0) { adj.push({ adj: x.disp, K: l.index }); return; }
            if (l.reg === x.reg && l.op !== 0x39 && l.op !== 0x3b) return;
        }
    });
    if (adj.length !== 1 && (on('copy-adj') || !adj.length)) return { err: 'the info\'s copy: ' + adj.length + ' adjacency lists', near: true };
    var nadj = body.filter(function (x) { return x.op === 0x39 && x.W && mem(x, D) && x.reg === adj[0].K; }).map(function (x) { return x.disp; })
        .filter(function (v, i, all) { return all.indexOf(v) === i; });
    if (nadj.length !== 1 && (on('copy-adj') || !nadj.length)) return { err: 'the info\'s copy: the adjacency count read at ' + nadj.length + ' places', near: true };
    f.adj = adj[0].adj; f.nadj = nadj[0];
    /* the initial area: the one dword between the area count and the adjacency list */
    var dw = reads(D, false).map(function (x) { return x.disp; });
    var init = dw.filter(function (o, i) { return o > f.nareas && o < f.adj && dw.indexOf(o) === i; });
    if (init.length !== 1 && (on('copy-init') || !init.length)) return { err: 'the info\'s copy: ' + init.length + ' initial area fields', near: true };
    f.init = init[0];
    /* the uuid: the first of the two strings handed to a call (mov rsi,[rD+x],
     * rsi kept until a call) */
    var strs = [];
    body.forEach(function (x, k) {
        if (!(x.op === 0x8b && x.W && x.reg === 6 && mem(x, D))) return;
        for (var n = k + 1; n < body.length && n <= k + 16; n++) {
            if (body[n].kind === 'call') { strs.push(x.disp); return; }
            if (body[n].reg === 6 && [0x8b, 0x8d, 0x89].indexOf(body[n].op) >= 0 && (body[n].op !== 0x89 || body[n].mod === 3 && body[n].rm === 6)) return;
        }
    });
    if (strs.length !== 2 && (on('copy-uuid') || !strs.length)) return { err: 'the info\'s copy: ' + strs.length + ' strings of the display', near: true };
    f.uuid = Math.min.apply(null, strs);
    /* the sizes: six dwords in a row */
    var hdr = dw.filter(function (o, i) { return dw.indexOf(o) === i && [0, 4, 8, 12, 16, 20].every(function (d) { return dw.indexOf(o + d) >= 0; }); });
    if (hdr.length !== 1 && (on('copy-sizes') || !hdr.length)) return { err: 'the info\'s copy: ' + hdr.length + ' runs of six dwords', near: true };
    f.px = hdr[0] + 8; f.mm = hdr[0] + 16;
    return { facts: f };
}

/* ---- the callbacks ------------------------------------------------------------ */

function callbackFacts(im) {
    var c = implOf(im, 'SetCallbacks', 'cb-impl');
    if (c.err) return c;
    var buf = im.buf, fn = im.func(c.impl), ins = linear(buf, { off: fn.off, end: fn.end + 0x2000 > im.exec.end ? im.exec.end : fn.end + 0x2000 });
    if (!ins) ins = linear(buf, fn);
    if (!ins) return { err: 'SetCallbacks: its implementation does not decode' };
    /* the implementation's text loads may lie in its cold blocks after it:
     * every `push qword [r+off]` within 0x30 bytes of the lea of a
     * callback's text */
    var got = {}, bad = null, base = null;
    Object.keys(CALLBACKS).forEach(function (k) {
        var t = texts(buf, 'callback ' + CALLBACKS[k] + '=0x%p', true);
        if (t.length !== 1) { bad = bad || CALLBACKS[k] + ': its text found ' + t.length + ' times'; return; }
        var refs = (E.leaRefs(im, t)[t[0]] || []).filter(function (p) { return p >= fn.off && p < fn.off + FN_MAX; });
        var offs = [];
        refs.forEach(function (p) {
            ins.forEach(function (x) {
                if (x.op === 0xff && (x.reg & 7) === 6 && x.mod !== 3 && x.base >= 0 && x.index < 0 && Math.abs(x.at - p) <= 0x30) {
                    offs.push(x.disp);
                    if (base === null) base = x.base; else if (base !== x.base) bad = bad || 'the callbacks pushed from two registers';
                }
            });
        });
        var u = offs.filter(function (v, i) { return offs.indexOf(v) === i; });
        if (u.length !== 1) { bad = bad || CALLBACKS[k] + ': ' + u.length + ' fields logged'; return; }
        got[k] = u[0];
    });
    if (bad && (on('cb-names') || Object.keys(got).length < 4)) return { err: 'SetCallbacks: ' + bad };
    /* the struct's size: the 64-bit fields copied from [base] in a row from
     * its start (movdqu 16 bytes, mov 8); every callback the implementation
     * logs lies inside it */
    var copied = [];
    ins.forEach(function (x) {
        if (x.mod === 3 || x.base !== base || x.index >= 0 || x.at >= fn.end) return;
        if (x.op === 0x0f6f) { copied.push(x.disp); copied.push(x.disp + 8); }
        else if (x.op === 0x8b && x.W) copied.push(x.disp);
    });
    var size = 0;
    while (copied.indexOf(size) >= 0) size += 8;
    var logged = [];
    ins.forEach(function (x) { if (x.op === 0xff && (x.reg & 7) === 6 && x.mod !== 3 && x.base === base && x.index < 0) logged.push(x.disp); });
    var past = logged.filter(function (o) { return o < 0 || o >= size; });
    if ((past.length || !logged.length) && on('cb-copy')) return { err: 'SetCallbacks: its callbacks not copied whole (' + size + ' bytes copied)' };
    if (Object.keys(got).some(function (k) { return got[k] >= size; })) return { err: 'SetCallbacks: a callback past what it copies' };
    got.cbsize = size;
    return { facts: got };
}

/* { ok, reason, buildId, facts }. opts.off: the CHECKS not to make. */
function lib(buf, opts) {
    off = {};
    ((opts && opts.off) || []).forEach(function (c) { if (CHECKS.indexOf(c) < 0) throw new Error('no check ' + c); off[c] = true; });
    var elf = E.parseElf(buf), out = { ok: false, buildId: null };
    if (!elf.load) return fail(out, elf.reason);
    out.buildId = E.noteBuildId(buf, elf.notes);
    var im = new E.Image(buf, elf);
    if (!im.starts.length) return fail(out, 'no function table');
    var u = texts(buf, '[0x%p]->UpdateViewArea(');
    if (u.length !== 1 && (on('texts') || !u.length)) return fail(out, 'UpdateViewArea: its log text found ' + u.length + ' times');
    var s = implOf(im, 'SetInitialInfoResponse', 'sir-impl');
    if (s.err) return fail(out, s.err);
    var fi = im.func(s.impl), insI = linear(buf, fi);
    if (!insI) return fail(out, 'SetInitialInfoResponse: its implementation does not decode');
    var hits = [], why = null;
    insI.forEach(function (x) {
        if (x.kind !== 'call') return;
        var f = im.func(x.to);
        if (!f || f.off !== x.to || hits.some(function (h) { return h.at === x.to; })) return;
        var r = copyFacts(im, f);
        if (r && r.facts) hits.push({ at: x.to, facts: r.facts });
        else if (r && r.err) why = why || r.err;
    });
    if (hits.length !== 1 && (on('copy-once') || !hits.length))
        return fail(out, why && !hits.length ? why : 'SetInitialInfoResponse: ' + hits.length + ' functions copy the info');
    var cb = callbackFacts(im);
    if (cb.err) return fail(out, cb.err);
    var f = Object.assign({}, hits[0].facts, cb.facts);
    var missing = FACTS.filter(function (k) { return typeof f[k] !== 'number' || f[k] < 0 || f[k] > 0xffff; });
    if (missing.length) return fail(out, 'not placed: ' + missing.join(', '));
    out.ok = true;
    out.facts = f;
    return out;
}

module.exports = { lib: lib, CHECKS: CHECKS, FACTS: FACTS };
