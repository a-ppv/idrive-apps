// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* cinemo_aa_layouts_locate.js — finds what libwocpatch.so's Android Auto
 * cluster map layouts rely on (PATCH.md "Android Auto's cluster map
 * layouts"), by code and data structure, for aapd's plan's aa-layouts line.
 * No list of builds decides it. It only reads the buffers.
 *
 * In Cinemo's Android Auto library (/usr/lib/cinemo/libNmeAndroidAuto.so),
 * lib(buf):
 *
 *   callbacks   the slot of ICinemoAndroidAuto's SetCallbacks(core, audio,
 *               video) in the vtable of the library's class
 *               CinemoAndroidAuto: of the slots whose function logs
 *               "[0x%p]->SetCallbacks()", the one that forwards to the
 *               function refusing "Mandatory core, audio or video callbacks"
 *               and keeping three pointers, once;
 *   getdisplay  the slot logging "[0x%p]->GetDisplay()", once;
 *   release     ICinemoAndroidAutoDisplay's Release in the vtable of the
 *               class CinemoAndroidAutoDisplay: slot 1, `add rdi,imm8 ; jmp`
 *               NmeUnknown::Release (its PLT stub);
 *   margins, content, stable
 *               the slots logging "[0x%p]->SetMargins()",
 *               "[0x%p]->SetContentInsets()" and
 *               "[0x%p]->SetStableContentInsets()", each once, consecutive,
 *               right after the one logging "[0x%p]->SetVideoFocus()"; each
 *               forwards to a function that locks the display's mutex
 *               (pthread_mutex_lock of `lea rax,[rdi+d]`), and returns 0xd
 *               with the log text "Unable to <name>() without active player
 *               or correct configuration!".
 *
 * A class is found by its RTTI: the typeinfo naming it, once, with its
 * interface (ICinemo...) a public base at offset 0; its vtable the one with
 * that typeinfo and offset-to-top 0, once; its slots read from the dynamic
 * relocations that fill them. A library with text relocations is refused.
 *
 * In aapd, aapd(buf), its class aapd::utils::cinemo::CinemoAndroidAutoEvents
 * (the listener aapd hands SetCallbacks), by its RTTI, and among the
 * vtables of its bases (offset-to-top below 0):
 *
 *   video       the one holding thunks (`sub rdi,n` or `add rdi,-n`, n its
 *               offset, then `jmp`) to OnVideoReady and to
 *               OnVideoUiConfigChange: its address, and their slots;
 *   core        the one holding a thunk to OnEndSession: its address and
 *               that slot;
 *   display     the cluster display's index: the constant
 *               Application::initAlternateDisplays() passes GetDisplay (`mov
 *               edx,imm32` right before the call through the register it
 *               loaded from the vtable at getdisplay's slot), once.
 * Each function is found by the name its logging loads, with the argument
 * list the hook is written for (EVENTS), loaded by one function only.
 *
 * Each check has a name (CHECKS); lib(buf, { off }) and aapd(buf, { off })
 * skip those, for the mutation test.
 *
 * Node 8 on the unit, no dependencies. */
'use strict';

var E = require('./carplay_locate.js').elf;

var AA_CLASS = '17CinemoAndroidAuto', AA_IFACE = '18ICinemoAndroidAuto';
var DISPLAY_CLASS = '24CinemoAndroidAutoDisplay', DISPLAY_IFACE = '25ICinemoAndroidAutoDisplay';
var EVENTS_CLASS = 'N4aapd5utils6cinemo23CinemoAndroidAutoEventsE';
var RELEASE_SYM = '_ZN10NmeUnknown7ReleaseEv';
var MANDATORY = 'Mandatory core, audio or video callbacks are missing!';
var UNABLE = function (name) { return 'Unable to ' + name + '() without active player or correct configuration!'; };
var PREFIX = 'virtual CinemoError aapd::utils::cinemo::CinemoAndroidAutoEvents::';
/* The listener functions the hook wraps, with the argument lists it is
 * written for. */
var EVENTS = {
    ready: 'OnVideoReady(uint32)',
    uiconfig: 'OnVideoUiConfigChange(uint32, int, const CinemoAndroidAutoInsets&, int, const CinemoAndroidAutoInsets&, int, ' +
        'const CinemoAndroidAutoInsets&, int, CINEMO_ANDROIDAUTO_UI_THEME)',
    end: 'OnEndSession(CINEMO_ANDROIDAUTO_SESSION_END_REASON)',
};
var INIT_DISPLAYS = 'void aapd::app::Application::initAlternateDisplays()';
/* The index is set within NEAR_INDEX bytes before GetDisplay's call. */
var NEAR_INDEX = 0x20;
var SLOTS_MAX = 256;

/* The facts, in the plan line's order (PATCH.md "Android Auto's cluster map
 * layouts"). */
var LIB_FACTS = ['callbacks', 'getdisplay', 'release', 'margins', 'content', 'stable'];
var AAPD_FACTS = ['display', 'core', 'end', 'video', 'ready', 'uiconfig'];

var CHECKS = ['reloc', 'aa-class', 'aa-iface', 'aa-vtable', 'getdisplay-slot', 'callbacks-slot', 'callbacks-forward', 'callbacks-keeps',
    'display-class', 'display-iface', 'display-vtable', 'setter-slots', 'setter-order', 'setter-forward', 'setter-lock', 'setter-refuse',
    'release-slot', 'events-class', 'events-name', 'events-thunk', 'events-same', 'display-index'];
var off = {};
function on(name) { return !off[name]; }
function fail(why) { return { ok: false, reason: why }; }
function setOff(opts) {
    off = {};
    ((opts && opts.off) || []).forEach(function (c) { if (CHECKS.indexOf(c) < 0) throw new Error('no check ' + c); off[c] = true; });
}

/* ---- relocations, symbols, RTTI ------------------------------------------- */

var R_64 = 1, R_JUMP_SLOT = 7, R_RELATIVE = 8;

/* The dynamic relocations: { byAt: {va: r}, list: [r], why } with r { at,
 * type, sym (name or null), addend }; why when they cannot be read. */
function relocs(im) {
    var buf = im.buf, d = {}, out = { byAt: {}, list: [], why: null };
    if (im.dynBad || !im.dyn) { out.why = 'no dynamic section'; return out; }
    for (var o = im.dyn.off; o + 16 <= im.dyn.off + im.dyn.size; o += 16) {
        if (buf.readUInt32LE(o + 4) !== 0) continue;
        var tag = buf.readUInt32LE(o);
        if (tag === 0) break;
        if (buf.readUInt32LE(o + 12) === 0) d[tag] = buf.readUInt32LE(o + 8);
    }
    if ((d[22] !== undefined || (d[30] & 4)) && on('reloc')) { out.why = 'text relocations'; return out; }   /* DT_TEXTREL, DF_TEXTREL */
    var symtab = d[6] !== undefined ? im.off(d[6]) : null, strtab = d[5] !== undefined ? im.off(d[5]) : null;
    function name(i) {
        if (!i || symtab === null || strtab === null || symtab + 24 * (i + 1) > buf.length) return null;
        var s = strtab + buf.readUInt32LE(symtab + 24 * i), e = buf.indexOf(0, s);
        return s < buf.length && e > s ? buf.toString('latin1', s, e) : null;
    }
    [[7, 8], [23, 2]].forEach(function (t) {                    /* DT_RELA/RELASZ, DT_JMPREL/PLTRELSZ */
        if (d[t[0]] === undefined) return;
        var at = im.off(d[t[0]]), n = d[t[1]] || 0;
        if (at === null || at + n > buf.length) { out.why = 'relocations not readable'; return; }
        for (var r = at; r + 24 <= at + n; r += 24) {
            if (buf.readUInt32LE(r + 4) !== 0) continue;
            var x = { at: buf.readUInt32LE(r), type: buf.readUInt32LE(r + 8), sym: name(buf.readUInt32LE(r + 12)),
                addend: buf.readUInt32LE(r + 20) === 0 ? buf.readUInt32LE(r + 16) : null };
            out.list.push(x);
            out.byAt[x.at] = x;
        }
    });
    return out;
}

/* Every address of `text` followed by a NUL, and preceded by one. */
function strings(im, text) {
    var key = Buffer.from(text + '\0', 'latin1'), out = [];
    for (var i = im.buf.indexOf(key); i >= 0; i = im.buf.indexOf(key, i + 1)) {
        if (i > 0 && im.buf[i - 1] !== 0) continue;
        var va = im.va(i);
        if (va !== null) out.push(va);
    }
    return out;
}

/* The typeinfos whose name reads `text`: their addresses (word 0 a
 * libstdc++ typeinfo class, word 1 the name). */
function typeinfos(im, rl, text) {
    var names = strings(im, text), out = [];
    rl.list.forEach(function (r) {
        if (r.type !== R_RELATIVE || names.indexOf(r.addend) < 0) return;
        var w0 = rl.byAt[r.at - 8];
        if (w0 && w0.type === R_64 && /^_ZTVN10__cxxabiv1\d+__(?:si_|vmi_)?class_type_infoE$/.test(w0.sym || '')) out.push(r.at - 8);
    });
    return out;
}

/* Whether the typeinfo at ti has the typeinfo base (of the name `iface`) as
 * its public base at offset 0: an si typeinfo's one base, or a vmi
 * typeinfo's first. */
function baseAtZero(im, rl, ti, iface) {
    var w0 = rl.byAt[ti], o = im.off(ti), ifaces = typeinfos(im, rl, iface);
    function isIface(va) { var b = rl.byAt[va]; return !!b && b.type === R_RELATIVE && ifaces.indexOf(b.addend) >= 0; }
    if (!w0 || o === null) return false;
    if (/__si_class_type_infoE$/.test(w0.sym)) return isIface(ti + 16);
    /* vmi: flags at 16, count at 20, then { base, offset << 8 | flags } */
    return /__vmi_class_type_infoE$/.test(w0.sym) && im.buf.readUInt32LE(o + 20) >= 1 && isIface(ti + 24) &&
        im.buf.readUInt32LE(o + 32) === 2 && im.buf.readUInt32LE(o + 36) === 0;
}

/* The vtables with typeinfo ti: [{ vt (slot 0's address), top (offset-to-top) }]. */
function vtablesOf(im, rl, ti) {
    var out = [];
    rl.list.forEach(function (r) {
        if (r.type !== R_RELATIVE || r.addend !== ti || rl.byAt[r.at - 8]) return;
        var o = im.off(r.at - 8);
        if (o === null) return;
        var lo = im.buf.readUInt32LE(o), hi = im.buf.readInt32LE(o + 4);
        if (hi !== 0 && hi !== -1) return;
        out.push({ vt: r.at + 8, top: hi === -1 ? lo - 0x100000000 : lo });
    });
    return out;
}

/* A vtable's slots: each the address its relocation stores (RELATIVE: a
 * function of this file; R_64: null, another file's), up to the first word
 * no relocation fills (the next vtable's offset-to-top). */
function slotsOf(rl, vt) {
    var out = [];
    for (var s = 0; s < SLOTS_MAX; s++) {
        var w = rl.byAt[vt + 8 * s];
        if (!w || (w.type !== R_RELATIVE && w.type !== R_64)) break;
        out.push(w.type === R_RELATIVE ? w.addend : null);
    }
    return out;
}

/* The class `cls` with its interface `iface` at offset 0 and its one
 * vtable of offset-to-top 0: { ti, vt, slots } or { err }. */
function klass(im, rl, cls, iface, checks, label) {
    var tis = typeinfos(im, rl, cls);
    if (tis.length !== 1 && (on(checks[0]) || !tis.length)) return { err: label + ': its typeinfo ' + (tis.length ? 'found ' + tis.length + ' times' : 'not found') };
    var ti = tis[0];
    if (on(checks[1]) && !baseAtZero(im, rl, ti, iface)) return { err: label + ': its interface is not its public base at offset 0' };
    var vts = vtablesOf(im, rl, ti).filter(function (v) { return v.top === 0; });
    if (vts.length !== 1 && (on(checks[2]) || !vts.length)) return { err: label + ': its vtable ' + (vts.length ? 'found ' + vts.length + ' times' : 'not found') };
    return { ti: ti, vt: vts[0].vt, slots: slotsOf(rl, vts[0].vt) };
}

/* ---- code ------------------------------------------------------------------ */

/* The function starting at va: { off, end } (file offsets), or null. */
function fnAt(im, va) {
    var o = va === null || va === undefined ? null : im.off(va), f = o === null ? null : im.func(o);
    return f && f.off === o ? f : null;
}

/* The rip-relative lea sites loading the string `text` (whole), by file
 * offset. */
function loadsOf(im, text) {
    var offs = strings(im, text).map(function (v) { return im.off(v); }).filter(function (o) { return o !== null; });
    var refs = E.leaRefs(im, offs), out = [];
    Object.keys(refs).forEach(function (k) { out = out.concat(refs[k]); });
    return out;
}
/* The rip-relative lea sites loading any string that starts with `start`. */
function loadsOfPrefix(im, start) {
    var key = Buffer.from(start, 'latin1'), offs = [];
    for (var i = im.buf.indexOf(key); i >= 0; i = im.buf.indexOf(key, i + 1)) if (i > 0 && im.buf[i - 1] === 0) offs.push(i);
    var refs = E.leaRefs(im, offs), out = [];
    Object.keys(refs).forEach(function (k) { out = out.concat(refs[k]); });
    return out;
}
function within(sites, f) { return sites.some(function (p) { return p >= f.off && p < f.end; }); }

/* Whether the call at `at` reaches the PLT stub of `sym`. */
function callsImport(im, rl, at, sym) {
    var buf = im.buf;
    if (buf[at] !== 0xe8 && buf[at] !== 0xe9) return false;
    var to = im.rel(at + 1, at + 5);
    if (to === null || buf[to] !== 0xff || buf[to + 1] !== 0x25) return false;
    var got = im.va(to + 6) + buf.readInt32LE(to + 2), r = rl.byAt[got];
    return !!r && r.type === R_JUMP_SLOT && r.sym === sym;
}

/* ---- the library ------------------------------------------------------------ */

/* The slot of `slots` whose function loads the log text "[0x%p]->name()":
 * { slot } or { err }. */
function slotLogging(im, slots, name, check) {
    var sites = loadsOf(im, '[0x%p]->' + name + '()'), hits = [];
    slots.forEach(function (va, i) { var f = fnAt(im, va); if (f && within(sites, f)) hits.push(i); });
    if (hits.length !== 1 && (on(check) || !hits.length)) return { err: name + ': ' + (hits.length ? hits.length + ' slots log its name' : 'no slot logs its name'), hits: hits };
    return { slot: hits[0], hits: hits };
}

/* f's calls of a function that loads one of `sites`: [the callee]. */
function forwardsTo(im, f, sites) {
    var out = [];
    im.calls(f.off, f.end).forEach(function (c) {
        var g = im.func(c.to);
        if (g && g.off === c.to && within(sites, g) && !out.some(function (x) { return x.off === g.off; })) out.push(g);
    });
    return out;
}

/* SetCallbacks' implementation keeps its three pointers (rsi, rdx, rcx,
 * as copied into callee-saved registers) in its object: three stores
 * `mov [rbx+d],reg` of three distinct registers. */
function keepsThree(im, g) {
    var buf = im.buf, regs = {};
    /* mov [rbx+disp32],r64: 4c 89 (a3|ab|b3|bb) or 48 89 (ab|b3|bb...) */
    for (var p = g.off; p + 7 <= g.end; p++) {
        if ((buf[p] === 0x48 || buf[p] === 0x4c) && buf[p + 1] === 0x89 && (buf[p + 2] & 0xc7) === 0x83) regs[(buf[p] === 0x4c ? 8 : 0) + ((buf[p + 2] >> 3) & 7)] = true;
    }
    return Object.keys(regs).length >= 3;
}

/* The setter's implementation: locks [rdi+d] and refuses with 0xd and the
 * log text. { err } or {}. */
function setterImpl(im, rl, g, name) {
    var buf = im.buf;
    var locks = false;
    im.calls(g.off, g.end).forEach(function (c) { if (callsImport(im, rl, c.at, 'pthread_mutex_lock')) locks = true; });
    if (on('setter-lock') && !locks) return { err: name + ': its implementation takes no lock' };
    var refuses = E.scan(buf, g.off, g.end, [null, 0x0d, 0x00, 0x00, 0x00]).some(function (q) { return buf[q] >= 0xb8 && buf[q] <= 0xbf; });
    if (on('setter-refuse') && !refuses) return { err: name + ': its implementation never returns 0xd' };
    return {};
}

function libFind(im) {
    var rl = relocs(im);
    if (rl.why) return fail(rl.why);
    if (!im.starts.length) return fail('no function table');
    var aa = klass(im, rl, AA_CLASS, AA_IFACE, ['aa-class', 'aa-iface', 'aa-vtable'], 'CinemoAndroidAuto');
    if (aa.err) return fail(aa.err);
    var gd = slotLogging(im, aa.slots, 'GetDisplay', 'getdisplay-slot');
    if (gd.err) return fail(gd.err);
    /* SetCallbacks: the slots logging it, the one forwarding to the
     * function that refuses missing core, audio or video callbacks */
    var cbs = slotLogging(im, aa.slots, 'SetCallbacks', 'callbacks-slot'), mand = loadsOfPrefix(im, '[0x%p]->%s() ' + MANDATORY);
    var cands = (cbs.hits || []).filter(function (i) {
        var f = fnAt(im, aa.slots[i]);
        return f && forwardsTo(im, f, mand).length === 1;
    });
    if (cands.length !== 1 && (on('callbacks-forward') || !cands.length))
        return fail('SetCallbacks: ' + (cands.length ? cands.length + ' slots forward' : 'no slot forwards') + ' to the function refusing missing callbacks');
    var impl = forwardsTo(im, fnAt(im, aa.slots[cands[0]]), mand)[0];
    if (on('callbacks-keeps') && !keepsThree(im, impl)) return fail('SetCallbacks: its implementation does not keep three pointers');
    /* the display */
    var dp = klass(im, rl, DISPLAY_CLASS, DISPLAY_IFACE, ['display-class', 'display-iface', 'display-vtable'], 'CinemoAndroidAutoDisplay');
    if (dp.err) return fail(dp.err);
    var names = ['SetVideoFocus', 'SetMargins', 'SetContentInsets', 'SetStableContentInsets'], at = [];
    for (var i = 0; i < names.length; i++) {
        var s = slotLogging(im, dp.slots, names[i], 'setter-slots');
        if (s.err) return fail(s.err);
        at.push(s.slot);
    }
    if (on('setter-order') && !(at[1] === at[0] + 1 && at[2] === at[0] + 2 && at[3] === at[0] + 3))
        return fail('the display\'s setters are not SetVideoFocus, SetMargins, SetContentInsets and SetStableContentInsets in a row');
    for (i = 1; i < 4; i++) {
        var fw = forwardsTo(im, fnAt(im, dp.slots[at[i]]), loadsOfPrefix(im, '[0x%p]->%s() ' + UNABLE(names[i])));
        if (fw.length !== 1 && (on('setter-forward') || !fw.length)) return fail(names[i] + ': ' + (fw.length ? 'forwards ' + fw.length + ' times' : 'forwards to nothing that refuses it'));
        if (fw.length) {
            var si = setterImpl(im, rl, fw[0], names[i]);
            if (si.err) return fail(si.err);
        }
    }
    /* Release: slot 1, the interface's NmeUnknown::Release */
    var rel = fnAt(im, dp.slots[1]), rb = rel ? im.buf : null;
    var relOk = rel && rb[rel.off] === 0x48 && rb[rel.off + 1] === 0x83 && rb[rel.off + 2] === 0xc7 && callsImport(im, rl, rel.off + 4, RELEASE_SYM);
    if (on('release-slot') && !relOk) return fail('the display\'s slot 1 is not NmeUnknown::Release');
    return { callbacks: cands[0], getdisplay: gd.slot, release: 1, margins: at[1], content: at[2], stable: at[3] };
}

/* ---- aapd ------------------------------------------------------------------- */

/* The function at the thunk va: { to, adj } for `sub rdi,n ; jmp to` or
 * `add rdi,-n ; jmp to` (n > 0), else null. */
function thunk(im, va) {
    var o = im.off(va), b = im.buf;
    if (o === null || o + 12 > b.length) return null;
    var adj = null, p = o;
    if (b[p] === 0x48 && b[p + 1] === 0x83 && b[p + 2] === 0xef) { adj = b[p + 3]; p += 4; }
    else if (b[p] === 0x48 && b[p + 1] === 0x81 && b[p + 2] === 0xef) { adj = b.readInt32LE(p + 3); p += 7; }
    else if (b[p] === 0x48 && b[p + 1] === 0x83 && b[p + 2] === 0xc7) { adj = -b.readInt8(p + 3); p += 4; }
    else return null;
    if (adj <= 0) return null;
    var to;
    if (b[p] === 0xe9) to = im.rel(p + 1, p + 5);
    else if (b[p] === 0xeb) to = p + 2 + b.readInt8(p + 1);
    else return null;
    return to === null ? null : { to: to, adj: adj };
}

function aapdFind(im, getdisplaySlot) {
    var rl = relocs(im);
    if (rl.why) return fail(rl.why);
    if (!im.starts.length) return fail('no function table');
    var tis = typeinfos(im, rl, EVENTS_CLASS);
    if (tis.length !== 1 && (on('events-class') || !tis.length)) return fail('CinemoAndroidAutoEvents: its typeinfo ' + (tis.length ? 'found ' + tis.length + ' times' : 'not found'));
    var bases = vtablesOf(im, rl, tis[0]).filter(function (v) { return v.top < 0; });
    if (!bases.length) return fail('CinemoAndroidAutoEvents: no vtable of a base');
    /* the three functions, each by the one function loading its name */
    var fns = {};
    var keys = Object.keys(EVENTS);
    for (var i = 0; i < keys.length; i++) {
        var sites = loadsOf(im, PREFIX + EVENTS[keys[i]]), f = sites.length ? im.func(sites[0]) : null;
        if (on('events-name') && (!f || sites.some(function (p) { var g = im.func(p); return !g || g.off !== f.off; })))
            return fail('CinemoAndroidAutoEvents::' + EVENTS[keys[i]].replace(/\(.*/, '') + ': ' + (f ? 'its name loaded by several functions' : 'not found with the argument list the hook is written for'));
        if (!f) return fail('CinemoAndroidAutoEvents::' + keys[i] + ': not found');
        fns[keys[i]] = f.off;
    }
    /* each function's thunk in a base's vtable, its adjustment that base's
     * offset */
    function slotsTo(fo) {
        var hits = [];
        bases.forEach(function (b) {
            slotsOf(rl, b.vt).forEach(function (va, s) {
                var t = va === null ? null : thunk(im, va);
                if (t && t.to === fo && (t.adj === -b.top || !on('events-thunk'))) hits.push({ vt: b.vt, slot: s });
            });
        });
        return hits;
    }
    var hit = {};
    for (i = 0; i < keys.length; i++) {
        var h = slotsTo(fns[keys[i]]);
        if (h.length !== 1) return fail('CinemoAndroidAutoEvents::' + keys[i] + ': ' + (h.length ? h.length + ' thunks to it' : 'no base\'s vtable has a thunk to it'));
        hit[keys[i]] = h[0];
    }
    if (on('events-same') && (hit.ready.vt !== hit.uiconfig.vt || hit.end.vt === hit.ready.vt))
        return fail('CinemoAndroidAutoEvents: OnVideoReady and OnVideoUiConfigChange are not in one base, OnEndSession in another');
    /* the cluster display's index: initAlternateDisplays() loads GetDisplay
     * from the vtable (mov r,[rax+slot*8]) and calls it with edx set */
    var init = loadsOf(im, INIT_DISPLAYS), g = init.length ? im.func(init[0]) : null;
    if (!g) return fail('Application::initAlternateDisplays(): not found');
    var buf = im.buf, disp = getdisplaySlot * 8, idx = [];
    E.scan(buf, g.off, g.end, [null, 0x8b, null, disp & 0xff, (disp >>> 8) & 0xff, 0, 0]).forEach(function (q) {
        if ((buf[q] & 0xfb) !== 0x48 || (buf[q + 2] & 0xc0) !== 0x80) return;
        var reg = ((buf[q] & 4) ? 8 : 0) + ((buf[q + 2] >> 3) & 7);
        /* call reg after it, `mov edx,imm32` within NEAR_INDEX before that */
        for (var c = q + 7; c + 3 <= Math.min(g.end, q + 0x80); c++) {
            var isCall = reg < 8 ? buf[c] === 0xff && buf[c + 1] === (0xd0 | reg) : buf[c] === 0x41 && buf[c + 1] === 0xff && buf[c + 2] === (0xd0 | (reg & 7));
            if (!isCall) continue;
            var sets = E.scan(buf, Math.max(q + 7, c - NEAR_INDEX), c, [0xba, null, null, null, null]);
            if (sets.length) idx.push(buf.readUInt32LE(sets[sets.length - 1] + 1));
            break;
        }
    });
    if (idx.length !== 1 && (on('display-index') || !idx.length)) return fail('Application::initAlternateDisplays(): ' + (idx.length ? idx.length + ' calls of GetDisplay' : 'no call of GetDisplay with a constant index'));
    if (idx[0] < 1 || idx[0] > 7) return fail('Application::initAlternateDisplays(): GetDisplay\'s index ' + idx[0] + ' is not a second display\'s');
    return { display: idx[0], core: hit.end.vt, end: hit.end.slot, video: hit.ready.vt, ready: hit.ready.slot, uiconfig: hit.uiconfig.slot };
}

/* ---- entry points ------------------------------------------------------------ */

function run(buf, opts, find) {
    setOff(opts);
    var elf = E.parseElf(buf), out = { elf: !!elf.load, buildId: null, ok: false };
    if (!elf.load) { out.reason = elf.reason; return out; }
    out.buildId = E.noteBuildId(buf, elf.notes);
    var r;
    try { r = find(new E.Image(buf, elf)); } catch (e) { r = fail('not located (' + e.message + ')'); }
    if (r.ok === false) { out.reason = r.reason; return out; }
    out.facts = r;
    out.ok = true;
    return out;
}

/* Cinemo's Android Auto library: { ok, elf, buildId, facts: LIB_FACTS } or
 * { ok: false, reason }. */
function lib(buf, opts) { return run(buf, opts, libFind); }

/* aapd, with the library's GetDisplay slot: { ok, elf, buildId, facts:
 * AAPD_FACTS } or { ok: false, reason }. */
function aapd(buf, getdisplaySlot, opts) {
    return run(buf, opts, function (im) { return aapdFind(im, getdisplaySlot); });
}

module.exports = { lib: lib, aapd: aapd, LIB_FACTS: LIB_FACTS, AAPD_FACTS: AAPD_FACTS, CHECKS: CHECKS, EVENTS: EVENTS };
