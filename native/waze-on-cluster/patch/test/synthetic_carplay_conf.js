// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A small synthetic x86-64 ELF shaped like a carplay build that reads its
 * cluster display from carplay.conf, written from scratch: the variant
 * converter switch in the function loading the converter's name, the
 * two-argument ICSafeAreaProvider constructor calling storeICParameters
 * (which loads /etc/carplay.conf), a function loading the AVB stream 15
 * base URL, setStreamStatus, requestStream(const ProjectedModeStreamConfig&)
 * with its decoder-status gate (cmp dword [r12+0x108],1 ; je to resizeStream
 * and setShowUiUrl) and its ShowUI and ForceKeyframe checks, a caller
 * handing requestStream its stored config (lea rsi,[r13+0xa0] ; mov rdi,r13),
 * handleSuggestUiUrls calling setStreamStatus with 0 and with AVAILABLE (1),
 * and a log call reading the spare log string as text, the string in the
 * executable segment; program headers, a build-id note and an .eh_frame_hdr
 * search table.
 *
 *   build({ gateTwice, gateTo, configOther, avail, twoAvailable, oneArgCtor,
 *           noStoreCall, spareInData, spareReadTwice, spareNotLog, jumpIntoGate,
 *           pointSpare, noConfPath })
 *     -> { buf, at: the offsets the locator should report }
 */
'use strict';

var crypto = require('crypto');

var SPARE = 'Head-Unit does not support Alternate Displays feature.';

function build(o) {
    o = o || {};
    var CODE = 0x400, DATA = 0x2000, SIZE = DATA + 0x1000, codeVa = 0x10000, dataVa = 0x600000;
    var buf = Buffer.alloc(SIZE), labels = {}, fixes = [], starts = [], pc = CODE, pd = DATA + 8;
    function va(off) { return off < DATA ? codeVa + off : dataVa + (off - DATA); }
    function b() { for (var i = 0; i < arguments.length; i++) buf[pc++] = arguments[i]; }
    function u32(v) { buf.writeUInt32LE(v >>> 0, pc); pc += 4; }
    function fn(name) { while (pc & 15) buf[pc++] = 0xcc; labels[name] = pc; starts.push(pc); }
    function label(name) { labels[name] = pc; }
    function rel(target, size) { fixes.push({ at: pc, next: pc + size, target: target, size: size }); pc += size; }
    function call(target) { b(0xe8); rel(target, 4); }
    function lea(rex, modrm, target) { b(rex, 0x8d, modrm); rel(target, 4); }
    function str(name, s) { labels[name] = pd; pd += buf.write(s, pd, 'latin1') + 1; }
    function table(name, targets) {
        pd = (pd + 3) & ~3;
        labels[name] = pd;
        targets.forEach(function (t) { fixes.push({ at: pd, base: name, target: t }); pd += 4; });
    }
    function converter(name, kinds) {
        fn(name);
        b(0x80, 0x3f, kinds.length - 1, 0x77); rel(name + '.ret', 1);
        b(0x0f, 0xb6, 0x07); lea(0x48, 0x15, name + '.table');
        b(0x48, 0x63, 0x04, 0x82, 0x48, 0x01, 0xd0, 0xff, 0xe0);
        var handlers = [];
        kinds.forEach(function (k) {
            if (handlers.indexOf(k) >= 0) return;
            handlers.push(k);
            label(name + '.h' + k); b(0xc7, 0x06); u32(k); b(0xb8, 1, 0, 0, 0, 0xc3);
        });
        label(name + '.ret');
        lea(0x48, 0x0d, 's.conv');
        b(0x31, 0xc0, 0xc3);
        table(name + '.table', kinds.map(function (k) { return name + '.h' + k; }));
    }

    var note = 0x200;
    buf.writeUInt32LE(4, note); buf.writeUInt32LE(20, note + 4); buf.writeUInt32LE(3, note + 8); buf.write('GNU\0', note + 12, 'latin1');
    crypto.createHash('sha1').update('conf' + JSON.stringify(o)).digest().copy(buf, note + 16);

    converter('conv', [3, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 2]);
    fn('ss'); lea(0x48, 0x0d, 's.ss'); b(0xc3);
    fn('resize'); b(0x31, 0xc0); lea(0x48, 0x0d, 's.resize'); b(0xc3);
    fn('show'); b(0x31, 0xc0); lea(0x48, 0x0d, 's.show'); b(0xc3);
    fn('other'); b(0xc3);
    fn('check'); b(0xc3);
    /* requestStream: its name; the decoder gate; the start: resizeStream,
     * setShowUiUrl, the ShowUI and ForceKeyframe checks, setStreamStatus */
    fn('rs'); lea(0x48, 0x0d, 's.rs');
    b(0x49, 0x89, 0xf5, 0x49, 0x89, 0xfc);                       /* mov r13,rsi ; mov r12,rdi */
    for (var g = 0; g < (o.gateTwice ? 2 : 1); g++) {
        b(0x41, 0x83, 0xbc, 0x24, 0x08, 0x01, 0x00, 0x00, 0x01);  /* cmp dword [r12+0x108],1 */
        if (!g) label('rs.gate');
        b(0x0f, 0x84); rel('rs.start', 4);
    }
    lea(0x48, 0x35, 's.decoder'); call('check'); b(0xc3);
    label('rs.start'); b(0x4c, 0x89, 0xee, 0x4c, 0x89, 0xe7); call(o.gateTo || 'resize');
    label('rs.show'); b(0x4c, 0x89, 0xe7); call('show');
    lea(0x48, 0x35, 's.showUi'); call('check');
    lea(0x48, 0x35, 's.kf'); call('check');
    call('ss'); b(0xc3);
    if (o.jumpIntoGate) { fn('jumper'); b(0xe9); fixes.push({ at: pc, next: pc + 4, target: 'rs.gate', size: 4, plus: 2 }); pc += 4; }
    /* the decoder-status handler: requestStream with the stored config */
    fn('pend'); b(0x49, 0x8d, 0xb5); u32(0xa0); b(0x4c, 0x89, 0xef); call('rs'); b(0xc3);
    if (o.configOther) { fn('pend2'); b(0x49, 0x8d, 0xb5); u32(0xa8); b(0x4c, 0x89, 0xef); call('rs'); b(0xc3); }
    /* handleSuggestUiUrls: setStreamStatus(this, status) with 0, then with AVAILABLE */
    fn('hsu'); lea(0x48, 0x0d, 's.hsu');
    b(0xc7, 0x44, 0x24, 0x18, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x89, 0xf6, 0x4c, 0x89, 0xef); call('ss');
    b(0xc7, 0x44, 0x24, 0x18, o.avail === undefined ? 1 : o.avail, 0x00, 0x00, 0x00, 0x4c, 0x89, 0xf6, 0x4c, 0x89, 0xef);
    label('hsu.call'); call('ss');
    if (o.twoAvailable) { b(0xc7, 0x44, 0x24, 0x18, 0x01, 0x00, 0x00, 0x00); call('ss'); }
    b(0xc3);
    /* the constructor taking the configuration manager, storeICParameters */
    fn('store'); b(0x31, 0xc0); lea(0x48, 0x0d, 's.store'); if (!o.noConfPath) lea(0x48, 0x35, 's.confPath'); b(0xc3);
    fn('ctor'); lea(0x48, 0x0d, 's.ctor'); if (!o.noStoreCall) call('store'); b(0xc3);
    if (o.oneArgCtor) { fn('ctor1'); lea(0x48, 0x0d, 's.ctor1'); b(0xc3); }
    fn('sinkUser'); lea(0x48, 0x35, 's.avb'); b(0xc3);
    /* the log call reading the spare string as text */
    fn('logInfo'); b(0xc3);
    fn('start'); call('logInfo');
    label('start.spare'); lea(0x48, 0x35, 'spare'); b(0x48, o.spareNotLog ? 0x89 : 0x89, o.spareNotLog ? 0xc6 : 0xc7); call('logInfo'); b(0xc3);
    if (o.spareReadTwice) { fn('reader2'); lea(0x48, 0x35, 'spare'); b(0xc3); }
    fn('last'); b(0xc3);
    /* the spare string, in the executable segment (as carplay's .rodata) */
    pc += 16;
    if (o.spareInData) { pd++; str('spare', SPARE); }
    else { buf[pc - 1] = 0; labels.spare = pc; pc += buf.write(SPARE, pc, 'latin1') + 1; }
    if (pc > DATA) throw new Error('synthetic code overruns its segment');

    str('s.conv', 'bool pmcommon::coding::codingToInternal(const CodingKOMBI_HUD::eKI_KOMBI_VARIANT&, pmcommon::coding::KombiVariant::Values&)');
    str('s.ss', 'void carplay::navi_handler::AlternateDisplays::setStreamStatus(const v22::GuidingTypes::ProjectedModeStreamStatus&)');
    str('s.rs', 'void carplay::navi_handler::AlternateDisplays::requestStream(const v22::GuidingTypes::ProjectedModeStreamConfig&)');
    str('s.hsu', 'void carplay::navi_handler::AlternateDisplays::handleSuggestUiUrls(bool)');
    str('s.resize', 'void carplay::navi_handler::AlternateDisplays::resizeStream(const v22::GuidingTypes::ProjectedModeStreamConfig&)');
    str('s.show', 'void carplay::navi_handler::AlternateDisplays::setShowUiUrl()');
    str('s.showUi', 'mCinemoCarPlay->ShowUI( mShowUiUrl.c_str(), uuid)');
    str('s.kf', 'mCinemoCarPlay->ForceKeyframe( uuid)');
    str('s.decoder', 'Decoder is not enabled, falling back');
    str('s.ctor', 'base::config::ICSafeAreaProvider::ICSafeAreaProvider(const pmcommon::coding::KombiVariant::Values&, base::confmanager::IConfigurationManager::Ptr)');
    if (o.oneArgCtor) str('s.ctor1', 'base::config::ICSafeAreaProvider::ICSafeAreaProvider(const pmcommon::coding::KombiVariant::Values&)');
    str('s.store', 'void base::config::ICSafeAreaProvider::storeICParameters()');
    str('s.confPath', '/etc/carplay.conf');
    str('s.avb', 'avb://media_transport.avb_streaming.15');
    pd = (pd + 7) & ~7;
    labels.word = pd; pd += 8;

    pd = (pd + 3) & ~3;
    labels.eh = pd;
    buf.writeUInt32BE(0x011b033b, pd); buf.writeUInt32LE(starts.length, pd + 8);
    starts.forEach(function (s, i) { buf.writeInt32LE(va(s) - va(labels.eh), pd + 12 + i * 8); });
    pd += 12 + starts.length * 8;
    var relas = o.pointSpare ? [{ at: 'word', addend: 'spare', plus: 4 }] : [];
    if (relas.length) {
        pd = (pd + 7) & ~7;
        labels.rela = pd;
        relas.forEach(function (r) {
            fixes.push({ va: r.at, at: pd }); buf.writeUInt32LE(8, pd + 8);
            fixes.push({ va: r.addend, plus: r.plus, at: pd + 16 });
            pd += 24;
        });
        labels.dyn = pd;
        [[7, 'rela'], [8, 24 * relas.length], [0, 0]].forEach(function (e) {
            buf.writeUInt32LE(e[0], pd);
            if (typeof e[1] === 'string') fixes.push({ va: e[1], at: pd + 8 }); else buf.writeUInt32LE(e[1], pd + 8);
            pd += 16;
        });
    }
    if (pd > SIZE) throw new Error('synthetic data overruns its segment');

    fixes.forEach(function (f) {
        if (f.va) { buf.writeUInt32LE(va(labels[f.va]) + (f.plus || 0), f.at); return; }
        var v = f.base ? va(labels[f.target]) - va(labels[f.base]) : va(labels[f.target]) + (f.plus || 0) - va(f.next);
        if (f.size === 1) buf.writeInt8(v, f.at); else buf.writeInt32LE(v, f.at);
    });

    buf.writeUInt32BE(0x7f454c46, 0); buf[4] = 2; buf[5] = 1; buf[6] = 1;
    buf.writeUInt16LE(3, 16); buf.writeUInt16LE(62, 18); buf.writeUInt32LE(1, 20);
    buf.writeUInt32LE(64, 32); buf.writeUInt16LE(64, 52); buf.writeUInt16LE(56, 54);
    var ph = [[1, 5, 0, codeVa, DATA], [1, 4, DATA, dataVa, SIZE - DATA], [4, 4, note, va(note), 36],
              [0x6474e550, 4, labels.eh, va(labels.eh), 12 + starts.length * 8]];
    if (relas.length) ph.push([2, 4, labels.dyn, va(labels.dyn), 48]);
    buf.writeUInt16LE(ph.length, 56);
    ph.forEach(function (p, i) {
        var at = 64 + i * 56;
        buf.writeUInt32LE(p[0], at); buf.writeUInt32LE(p[1], at + 4);
        buf.writeUInt32LE(p[2], at + 8); buf.writeUInt32LE(p[3], at + 16); buf.writeUInt32LE(p[3], at + 24);
        buf.writeUInt32LE(p[4], at + 32); buf.writeUInt32LE(p[4], at + 40);
    });
    return {
        buf: buf,
        at: {
            buildId: buf.toString('hex', note + 16, note + 36), slot: labels['conv.table'] + 28,
            gate: labels['rs.gate'], gateTo: labels['rs.show'], cave: labels.spare, call: labels['hsu.call'],
            setStreamStatus: labels.ss, requestStream: labels.rs, handleSuggestUiUrls: labels.hsu, ctor: labels.ctor, store: labels.store, avb: labels['s.avb'],
            va: va,
        },
    };
}

module.exports = { build: build, SPARE: SPARE };
