// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A small synthetic x86-64 ELF holding the structures carplay_locate.js looks
 * for, written from scratch: the variant converter switch in the function
 * loading the converter's name and a smaller switch beside it, the sink URL
 * with the one function loading it and its next-string anchor,
 * setStreamStatus, requestStream (and a direct caller) and onSuggestUi with
 * their name strings, and the ICSafeAreaProvider constructor with its
 * IC_HIGH/IC_MID checks, two geometry builders and a caller reading the
 * geometry through its getters and handing a display constructor the
 * address of the initial-URL global, a static initializer building that
 * global from "" and registering its destructor, the alternate-display gate
 * and the start-up code that logs the spare log string when it says no,
 * requestStream's ShowUI call with the cluster display's URL read through
 * its getter (the global the static initializer builds from
 * "maps:/car/instrumentcluster") and its result checked with its log text,
 * the cluster display builder and another display builder (each with an
 * rbp frame) each reading the max FPS constant through its getter, spilling
 * it and handing it to the display configuration's constructor in ecx,
 * plus program headers, a build-id note, an .eh_frame_hdr search table and,
 * with relocSink, relocUrl, pointSpare, relocShow, pointShow or relocFps, a
 * dynamic relocation over the sink slot, the initial URL's lea, the ShowUI
 * call site or the max FPS site, or one storing an address inside the spare
 * string or the ShowUI log text; with fpsGuard, the getter's stack-protector
 * call goes through a PLT stub to the import fpsGuard names
 * ('__stack_chk_fail' for true), with its JMPREL entry, symbol and name,
 * or, with fpsGuardGot, straight through its GOT slot (`call [rip+slot]`),
 * or, with fpsGuard 'local', to the other constant getter. Code and data
 * sit in two segments whose addresses differ from their file offsets by
 * different amounts.
 *
 *   build({ pad, codeVa, dataVa, dataAt, highViaJne, midFirst, twoSinks,
 *           twoConverters, noEhFrame, relocSink, relocUrl, pointSpare,
 *           twoSpares, spareReadTwice, gateCmp, logFallsIn, logJumpedTo,
 *           urlBuiltTwice, urlFrom, urlCtorOther, noUrlGlobal, noUrlDtor,
 *           showSwapped, showFrom, showRaxRead, showRsiSet, showUnchecked,
 *           showExpr, setShowUi, twoAltGetters, altGetterCalls, altBuiltTwice,
 *           altAlone, showJumpedInto, showShortJumpedInto, showReadTwice, relocShow, pointShow,
 *           fpsPatched, fpsAlone, fpsOther, fpsValue, fpsRegister, fpsRestored,
 *           fpsStoreImm, fpsOtherBase, fpsRsp, fpsRspPush, fpsGuard,
 *           fpsGetterBranch, fpsJumpedInto, fpsShortJumpedInto, fpsStoreDisp32,
 *           fpsStoreWide, fpsRbpMoved, fpsImmBytes, fpsStoreThrough,
 *           fpsBelowRsp, fpsStoreIndexed, fpsLeaIndexed, fpsLeaInterior,
 *           fpsMovssBeside, fpsRspRedZone, fpsRspLeave, fpsGuardGot, fpsGuardBnd,
 *           fpsFrameFromRdi, fpsStoreByRbp, relocFps })
 *     -> { buf, at: the offsets and values the locator should report }
 */
'use strict';

var crypto = require('crypto');

var SINK = 'avb://media_transport.avb_streaming.15?mime_type=video/H264';
var SPARE = 'Head-Unit does not support Alternate Displays feature.';
var SHOW = 'mCinemoCarPlay->ShowUI( ::carplay::CarPlayConstantsRepository::alternateDisplayUrl().c_str(), ::carplay::CarPlayConstantsRepository::alternateDisplayUuid().c_str())';
var STOCK_HIGH = { mmw: 200, mmh: 100, w: 1600, h: 800, safew: 600, safeh: 500, safex: 400, safey: 150 };
var STOCK_MID = { mmw: 200, mmh: 80, w: 1600, h: 640, safew: 500, safeh: 400, safex: 500, safey: 100 };

function build(o) {
    o = o || {};
    var CODE = 0x400, DATA = o.dataAt || 0x2000, SIZE = DATA + 0x1000;
    var codeVa = o.codeVa !== undefined ? o.codeVa : 0x10000;
    var dataVa = o.dataVa !== undefined ? o.dataVa : 0x600000;
    var buf = Buffer.alloc(SIZE), labels = {}, fixes = [], starts = [], pc = CODE + (o.pad || 0), pd = DATA + 8;
    function va(off) { return off < DATA ? codeVa + off : dataVa + (off - DATA); }

    function b() { for (var i = 0; i < arguments.length; i++) buf[pc++] = arguments[i]; }
    function u32(v) { buf.writeUInt32LE(v >>> 0, pc); pc += 4; }
    function fn(name) { while (pc & 15) buf[pc++] = 0xcc; labels[name] = pc; starts.push(pc); }   /* int3 padding */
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

    /* a switch: cmp byte [rdi],n-1 ; ja ; movzx ; lea rdx,[rip+table] ; movsxd ; add ; jmp rax,
     * and its handlers: mov dword [rsi],value ; mov eax,1 ; ret */
    function converter(name, kinds, named) {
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
        if (named) lea(0x48, 0x0d, 's.conv');   /* the invalid-value log */
        b(0x31, 0xc0, 0xc3);
        table(name + '.table', kinds.map(function (k) { return name + '.h' + k; }));
    }
    function builder(name, g) {
        fn(name);
        b(0x48, 0xba); label(name + '.mm'); u32(g.mmw); u32(g.mmh);
        b(0x48, 0x83, 0xec, 0x18, 0x48, 0x89, 0x57, 0x10, 0x48, 0xb8); label(name + '.px'); u32(g.w); u32(g.h);
        b(0x48, 0x89, 0x47, 0x08, 0x48, 0x89, 0x47, 0x18, 0x48, 0xb8); label(name + '.safe1'); u32(0); u32(g.safew);
        b(0x48, 0x89, 0x47, 0x20, 0x48, 0xb8); label(name + '.safe2'); u32(g.safeh);
        buf.writeUInt16LE(g.safex, pc); buf.writeUInt16LE(g.safey, pc + 2); pc += 4;
        b(0x48, 0x89, 0x47, 0x28, 0x48, 0x83, 0xc4, 0x18, 0xc3);
    }

    /* the build-id note */
    var note = 0x200;
    buf.writeUInt32LE(4, note); buf.writeUInt32LE(20, note + 4); buf.writeUInt32LE(3, note + 8); buf.write('GNU\0', note + 12, 'latin1');
    crypto.createHash('sha1').update(JSON.stringify(o)).digest().copy(buf, note + 16);

    converter('small', [2, 2, 0, 1, 3]);
    var kinds = [3, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 2];
    converter('conv', kinds, true);
    if (o.twoConverters) converter('conv2', kinds, false);

    fn('ss'); lea(0x48, 0x0d, 's.ss'); b(0xc3);
    /* The cluster display's URL getter: sub rsp ; lea rax,[rip+G] ; add rsp ; ret */
    fn('altGetter'); b(0x48, 0x83, 0xec, 0x18); if (o.altGetterCalls) call('ss'); lea(0x48, 0x05, 'g.alt'); b(0x48, 0x83, 0xc4, 0x18, 0xc3);
    if (o.twoAltGetters) { fn('altGetter2'); lea(0x48, 0x05, 'g.alt'); b(0xc3); }
    fn('check'); b(0xc3);
    /* the PLT stub of the stack-protector failure: jmp [rip+GOT slot] */
    var guardImport = o.fpsGuard === true ? '__stack_chk_fail' : typeof o.fpsGuard === 'string' && o.fpsGuard !== 'local' ? o.fpsGuard : null;
    if (guardImport) { fn('plt.guard'); b(0xff, 0x25); rel('got.guard', 4); }
    /* requestStream: its name; ShowUI(url, uuid) through r13 with the URL
     * from the getter (call ; mov rdi,r12 ; mov rsi,[rax], or the movs
     * swapped); the result checked with the log text; the keyframe check;
     * setStreamStatus. */
    fn('rs'); lea(0x4c, 0x05, 's.rs');
    b(0x4c, 0x8b, 0x6f, 0x58, 0x49, 0x89, 0xfc);   /* mov r13,[rdi+0x58] ; mov r12,rdi */
    label('rs.showui'); call('altGetter'); label('rs.showui.mid');
    var movRdi = o.showFrom === 'rbx' ? [0x48, 0x89, 0xdf] : [0x4c, 0x89, 0xe7];
    if (o.showSwapped) b.apply(null, [0x48, 0x8b, 0x30].concat(movRdi)); else b.apply(null, movRdi.concat([0x48, 0x8b, 0x30]));
    b.apply(null, o.showRaxRead ? [0x48, 0x89, 0xc2] : o.showRsiSet ? [0x4c, 0x89, 0xf6] : [0x4c, 0x89, 0xf2]);   /* mov rdx,r14 */
    b(0x41, 0xff, 0xd5);                            /* call r13 */
    lea(0x48, 0x15, 's.rsShort'); lea(0x48, 0x35, 's.show'); b(0x89, o.showUnchecked ? 0xc6 : 0xc7); call('check');
    lea(0x48, 0x35, 's.kf'); call('ss'); b(0xc3);
    if (o.showReadTwice) { fn('reader3'); lea(0x48, 0x35, 's.show'); b(0xc3); }
    if (o.showJumpedInto) { fn('jumper2'); b(0xe9); rel('rs.showui.mid', 4); }
    if (o.showShortJumpedInto) { fn('jumper5'); b(0xeb); rel('rs.showui.mid', 1); }
    fn('osu'); lea(0x48, 0x0d, 's.osu');
    b(0xc7, 0x44, 0x24, 0x08, 0x01, 0x00, 0x00, 0x00, 0x48, 0x83, 0xc0, 0x10, 0x48, 0x89, 0x04, 0x24);
    label('call'); call('ss'); b(0x48, 0x8b, 0x44, 0x24, 0x18, 0xc3);
    fn('cmd'); label('cmd.call'); call('rs'); b(0xc3);
    fn('sinkUser'); lea(0x48, 0x35, 'sink0'); b(0xc3);

    fn('isHigh'); b(0x8b, 0x07, 0x85, 0xc0, 0x0f, 0x94, 0xc0, 0xc3);
    fn('isMid'); b(0x83, 0x3f, 0x01, 0x0f, 0x94, 0xc0, 0xc3);
    if (o.midFirst) { builder('mid', STOCK_MID); builder('high', STOCK_HIGH); }
    else { builder('high', STOCK_HIGH); builder('mid', STOCK_MID); }
    fn('ctor'); lea(0x48, 0x0d, 's.ctor');
    if (o.highViaJne) {
        call('isHigh'); b(0x84, 0xc0, 0x75); rel('ctor.high', 1);
        call('isMid'); b(0x48, 0x89, 0xef, 0x84, 0xc0, 0x0f, 0x84); rel('ctor.end', 4);
        call('mid'); b(0xc3);
        label('ctor.high'); b(0x48, 0x89, 0xef); call('high');
        label('ctor.end'); b(0xc3);
    } else {
        call('isHigh'); b(0x84, 0xc0, 0x0f, 0x84); rel('ctor.mid', 4);
        b(0x48, 0x89, 0xef); call('high'); b(0xc3);
        label('ctor.mid'); call('isMid'); b(0x48, 0x89, 0xef, 0x84, 0xc0, 0x75); rel('ctor.callmid', 1); b(0xc3);
        label('ctor.callmid'); call('mid'); b(0xc3);
    }
    /* the info builder: the constructor, then the getters of the fields the edit writes */
    var getters = [['g18', [0x48, 0x8b, 0x47, 0x18]], ['g20', [0x0f, 0xb7, 0x47, 0x20]], ['g22', [0x0f, 0xb7, 0x47, 0x22]],
        ['g24', [0x48, 0x8b, 0x47, 0x24]], ['g2c', [0x0f, 0xb7, 0x47, 0x2c]], ['g2e', [0x0f, 0xb7, 0x47, 0x2e]]];
    getters.forEach(function (g) { fn(g[0]); b.apply(null, g[1].concat([0xc3])); });
    fn('display'); b(0xc3);
    /* The max FPS: getters returning a read-only constant's address
     * (sub rsp ; lea rax,[rip+C] ; add rsp ; ret; with fpsGuard a
     * stack-protector jne past the ret to a call of its PLT stub, or of the
     * other getter, with fpsGetterBranch a jne to the lea), and the display
     * configuration's constructor. */
    fn('fpsGetter'); b(0x48, 0x83, 0xec, 0x18);
    if (o.fpsGuard) { b(0x75); rel('fpsGetter.fail', 1); }
    if (o.fpsGetterBranch) { b(0x75); rel('fpsGetter.lea', 1); }
    label('fpsGetter.lea'); lea(0x48, 0x05, 'c.fps'); b(0x48, 0x83, 0xc4, 0x18, 0xc3);
    if (o.fpsGuard) {
        label('fpsGetter.fail');
        if (o.fpsGuardBnd) b(0xf2);                             /* bnd call */
        if (o.fpsGuardGot) { b(0xff, 0x15); rel('got.guard', 4); } else call(guardImport ? 'plt.guard' : 'fpsGetter2');
    }
    fn('fpsGetter2'); b(0x48, 0x83, 0xec, 0x18); lea(0x48, 0x05, 'c.fps2'); b(0x48, 0x83, 0xc4, 0x18, 0xc3);
    fn('dispCfg'); b(0xc3);
    var FRAME = [0x55, 0x48, 0x89, 0xe5, 0x48, 0x83, 0xec, 0x20];   /* push rbp ; mov rbp,rsp ; sub rsp,0x20 */
    /* with fpsFrameFromRdi, rbp from rdi: the stack is not followed through it */
    fn('info'); b.apply(null, o.fpsFrameFromRdi ? [0x55, 0x48, 0x89, 0xfd, 0x48, 0x83, 0xec, 0x20] : FRAME); call('ctor'); getters.forEach(function (g) { b(0x48, 0x89, 0xdf); call(g[0]); });
    /* call getter ; mov eax,[rax] (or the patched mov eax,30 ; xchg ax,ax) ;
     * mov [rbp-0x10],eax ; mov ecx,[rbp-0x10] ; call dispCfg, and between
     * the spill and the load the instructions the options name */
    label('info.fps');
    if (o.fpsPatched) { b(0xb8, 30, 0, 0, 0); label('info.fps.in'); b(0x66, 0x90); } else { call('fpsGetter'); label('info.fps.in'); b(0x8b, 0x00); }
    if (o.fpsRegister) b(0x89, 0xc3, 0x90); else if (o.fpsRspRedZone) b(0x89, 0x44, 0x24, 0xf0);
    else if (o.fpsRsp) b(0x89, 0x44, 0x24, 0x10); else b(0x89, 0x45, 0xf0);
    if (o.fpsRestored) b(0x89, 0x5d, 0xf0);
    if (o.fpsStoreImm) b(0xc7, 0x45, 0xf0, 0, 0, 0, 0);    /* mov dword [rbp-0x10],0 */
    if (o.fpsOtherBase) b(0x41, 0x89, 0x45, 0xf0);         /* mov [r13-0x10],eax */
    if (o.fpsRspPush) b(0x6a, 0x00);                        /* push 0 */
    if (o.fpsStoreDisp32) b(0x89, 0x9d, 0xf0, 0xff, 0xff, 0xff);   /* mov [rbp-0x10],ebx, disp32 */
    if (o.fpsStoreWide) b(0x48, 0x89, 0x5d, 0xee);         /* mov [rbp-0x12],rbx */
    if (o.fpsRbpMoved) b(0x48, 0x8d, 0x6d, 0x08);          /* lea rbp,[rbp+8] */
    if (o.fpsImmBytes) b(0xba, 0x45, 0xf0, 0x00, 0x00);    /* mov edx,0xf045 */
    if (o.fpsStoreThrough) b(0x48, 0x8d, 0x45, 0xe0, 0x89, 0x58, 0x10);   /* lea rax,[rbp-0x20] ; mov [rax+0x10],ebx */
    if (o.fpsBelowRsp) b(0x48, 0x83, 0xc4, 0x20, 0x6a, 0x00, 0x58);       /* add rsp,0x20 ; push 0 ; pop rax: the slot below rsp */
    if (o.fpsStoreIndexed) b(0x89, 0x44, 0x8d, 0xe0);       /* mov [rbp+rcx*4-0x20],eax */
    if (o.fpsLeaIndexed) b(0x48, 0x8d, 0x7c, 0x8d, 0xe0);   /* lea rdi,[rbp+rcx*4-0x20] */
    if (o.fpsLeaInterior) b(0x48, 0x8d, 0x7d, 0xf1);        /* lea rdi,[rbp-0x0f] */
    if (o.fpsStoreByRbp) b(0x89, 0x54, 0x29, 0xf0);       /* mov [rcx+rbp-0x10],edx */
    if (o.fpsMovssBeside) b(0xf3, 0x0f, 0x11, 0x45, 0xec);  /* movss [rbp-0x14],xmm0: the 4 bytes below the slot */
    if (o.fpsRspRedZone) call('check');                     /* a call over the slot at rsp-0x10 */
    if (o.fpsRspLeave) b(0xc9);                             /* leave */
    if (o.fpsRspRedZone) b(0x8b, 0x4c, 0x24, 0xf0); else if (o.fpsRsp) b(0x8b, 0x4c, 0x24, 0x10); else b(0x8b, 0x4d, 0xf0);
    call('dispCfg');
    if (!o.noUrlGlobal) { lea(0x48, 0x15, 'g.url'); call('display'); }
    b(0xc9, 0xc3);
    if (o.fpsShortJumpedInto) { fn('jumper4'); b(0xeb); rel('info.fps.in', 1); }
    /* the other display's builder: the same, a call between the spill and the load */
    if (!o.fpsAlone) {
        fn('mainInfo'); b.apply(null, FRAME); call(o.fpsOther ? 'fpsGetter2' : 'fpsGetter'); b(0x8b, 0x00, 0x89, 0x45, 0xe8); call('check');
        b(0x8b, 0x4d, 0xe8); call('dispCfg'); b(0xc9, 0xc3);
    }
    if (o.fpsJumpedInto) { fn('jumper3'); b(0xe9); rel('info.fps.in', 4); }

    /* The static initializer: two global std::strings, each built (lea rsi ;
     * lea rdi ; call) and its destructor registered, the first from "maps:",
     * the second, the initial URL, from "". */
    fn('strctor'); b(0xc3);
    fn('objctor'); b(0xc3);
    fn('atexit'); b(0xc3);
    fn('sinit');
    lea(0x48, 0x35, 's.maps'); lea(0x48, 0x3d, 'g.other'); call('strctor');
    lea(0x48, 0x15, 'g.dso'); b(0x4c, 0x89, 0xef); lea(0x48, 0x35, 'g.other'); call('atexit');
    for (var u = 0; u < (o.urlBuiltTwice ? 2 : 1); u++) {
        if (!u) label('sinit.url');
        lea(0x48, 0x35, o.urlFrom || 's.empty'); lea(0x48, 0x3d, 'g.url'); call(o.urlCtorOther ? 'objctor' : 'strctor');
    }
    lea(0x48, 0x15, 'g.dso'); b(0x4c, 0x89, 0xef);
    if (!o.noUrlDtor) { lea(0x48, 0x35, 'g.url'); call('atexit'); }
    if (!o.altAlone) altInit('s.alt');
    b(0xc3);
    /* The cluster display's URL, built with the allocator argument between
     * the leas: lea rsi ; mov rdx,rbp ; lea rdi ; call, its destructor
     * registered. altAlone: in a static initializer of its own. */
    function altInit(src) {
        lea(0x48, 0x35, src); b(0x48, 0x89, 0xea); lea(0x48, 0x3d, 'g.alt'); call('strctor');
        lea(0x48, 0x15, 'g.dso'); b(0x4c, 0x89, 0xef); lea(0x48, 0x35, 'g.alt'); call('atexit');
    }
    if (o.altAlone) { fn('sinit2'); altInit('s.alt'); b(0xc3); }
    if (o.altBuiltTwice) { fn('sinit3'); altInit('s.alt2'); b(0xc3); }

    /* The alternate-display gate (variant <= 1) and the start-up code that
     * logs the spare string when it says no. */
    fn('altGate'); b(0x31, 0xc0); label('altGate.cmp'); b(0x83, 0xfe, o.gateCmp || 0x01, 0x0f, 0x96, 0xc0, 0xc3);
    fn('release'); b(0xc3);
    fn('logInfo'); b(0xc3);
    fn('start'); b(0x48, 0x89, 0xfb); call('altGate'); b(0x41, 0x89, 0xc7, 0x48, 0x89, 0xdf); call('release');
    b(0x45, 0x84, 0xff, 0x0f, 0x84); rel('start.log', 4);
    b(0x31, 0xc0);
    if (!o.logFallsIn) b(0xc3);
    b(0x0f, 0x1f, 0x00);
    label('start.log'); b(0x4c, 0x89, 0xf7); call('logInfo');
    label('start.spare'); lea(0x48, 0x35, 's.spare'); b(0x48, 0x89, 0xc7); call('logInfo'); b(0xc3);
    if (o.spareReadTwice) { fn('reader2'); lea(0x48, 0x35, 's.spare'); b(0xc3); }
    if (o.logJumpedTo) { fn('jumper'); b(0xe9); rel('start.log', 4); }
    fn('last'); b(0xc3);
    if (pc > DATA) throw new Error('synthetic code overruns its segment');

    str('s.ss', 'void carplay::navi_handler::AlternateDisplays::setStreamStatus(const StreamStatus&)');
    str('s.osu', 'void carplay::navi_handler::AlternateDisplays::onSuggestUi()');
    str('s.rs', 'void carplay::navi_handler::AlternateDisplays::requestStream()');
    str('s.show', o.showExpr || SHOW);
    str('s.rsShort', 'requestStream');
    str('s.alt', 'maps:/car/instrumentcluster');
    if (o.altBuiltTwice) str('s.alt2', 'maps:/car/instrumentcluster/');
    if (o.setShowUi) str('s.setShowUi', 'void carplay::navi_handler::AlternateDisplays::setShowUiUrl()');
    str('s.kf', 'mCinemoCarPlay->ForceKeyframe( uuid)');
    str('s.ctor', 'base::config::ICSafeAreaProvider::ICSafeAreaProvider(const pmcommon::coding::KombiVariant::Values&)');
    str('s.conv', 'bool pmcommon::coding::codingToInternal(const CodingKOMBI_HUD::eKI_KOMBI_VARIANT&, pmcommon::coding::KombiVariant::Values&)');
    str('s.other', 'source');
    str('s.maps', 'maps:');
    str('s.empty', '');
    str('s.spare', SPARE);
    if (o.twoSpares) { str('s.x', 'x'); str('s.spare2', SPARE); }
    pd = (pd + 7) & ~7;
    labels['g.other'] = pd; pd += 32;
    labels['g.url'] = pd; pd += 32;
    labels['g.alt'] = pd; pd += 32;
    labels['g.dso'] = pd; pd += 8;
    pd = (pd + 3) & ~3;
    labels['c.fps'] = pd; buf.writeUInt32LE(o.fpsValue !== undefined ? o.fpsValue : 60, pd); pd += 4;
    labels['c.fps2'] = pd; buf.writeUInt32LE(50, pd); pd += 4;
    if (guardImport) {
        pd = (pd + 7) & ~7;
        labels['got.guard'] = pd; pd += 8;
        labels.dynstr = pd; pd += 1 + buf.write(guardImport, pd + 1, 'latin1') + 1;   /* "\0name\0" */
        pd = (pd + 7) & ~7;
        labels.dynsym = pd; buf.writeUInt32LE(1, pd + 24); pd += 48;                   /* symbol 0, symbol 1 named at 1 */
    }
    str('s.decoy', 'mCarPlay->GetDisplaySource(videoSource, uiid)');
    for (var n = 0; n < (o.twoSinks ? 2 : 1); n++) {
        str('s.before' + n, 'checkError().');
        str('sink' + n, SINK);
        pd += 4;
        str('s.next' + n, 'mCarPlay->GetDisplaySource( videoSource, uuid)');
    }

    /* .eh_frame_hdr: version 1, pcrel sdata4, udata4, datarel sdata4 */
    if (!o.noEhFrame) {
        pd = (pd + 3) & ~3;
        labels.eh = pd;
        buf.writeUInt32BE(0x011b033b, pd); buf.writeUInt32LE(starts.length, pd + 8);
        starts.forEach(function (s, i) { buf.writeInt32LE(va(s) - va(labels.eh), pd + 12 + i * 8); });
        pd += 12 + starts.length * 8;
    }
    /* PT_DYNAMIC: DT_RELA/DT_RELASZ over R_X86_64_RELATIVE entries: at the
     * sink slot, at the initial URL's lea, or at a data word storing an
     * address inside the spare string. */
    var relas = [];
    if (o.relocSink) relas.push({ at: 'sink0' });
    if (o.relocUrl) relas.push({ at: 'sinit.url' });
    if (o.pointSpare) relas.push({ at: 'g.dso', addend: 's.spare', plus: 4 });
    if (o.relocShow) relas.push({ at: 'rs.showui' });
    if (o.pointShow) relas.push({ at: 'g.dso', addend: 's.show', plus: 30 });
    if (o.relocFps) relas.push({ at: 'info.fps' });
    var dyn = [];
    if (relas.length) {
        pd = (pd + 7) & ~7;
        labels.rela = pd;
        relas.forEach(function (r) {
            fixes.push({ va: r.at, at: pd }); buf.writeUInt32LE(8, pd + 8);
            if (r.addend) fixes.push({ va: r.addend, plus: r.plus, at: pd + 16 });
            pd += 24;
        });
        dyn.push([7, 'rela'], [8, 24 * relas.length]);
    }
    /* the JMPREL entry: R_X86_64_JUMP_SLOT (7) of symbol 1 at the GOT slot */
    if (guardImport) {
        pd = (pd + 7) & ~7;
        labels.jmprel = pd;
        fixes.push({ va: 'got.guard', at: pd }); buf.writeUInt32LE(7, pd + 8); buf.writeUInt32LE(1, pd + 12); pd += 24;
        dyn.push([23, 'jmprel'], [2, 24], [6, 'dynsym'], [5, 'dynstr'], [11, 24]);
    }
    if (dyn.length) {
        labels.dyn = pd;
        dyn.concat([[0, 0]]).forEach(function (e) {
            buf.writeUInt32LE(e[0], pd);
            if (typeof e[1] === 'string') fixes.push({ va: e[1], at: pd + 8 }); else buf.writeUInt32LE(e[1], pd + 8);
            pd += 16;
        });
    }
    if (pd > SIZE) throw new Error('synthetic data overruns its segment');

    fixes.forEach(function (f) {
        if (f.va) { buf.writeUInt32LE(va(labels[f.va]) + (f.plus || 0), f.at); return; }
        var v = f.base ? va(labels[f.target]) - va(labels[f.base]) : va(labels[f.target]) - va(f.next);
        if (f.size === 1) buf.writeInt8(v, f.at); else buf.writeInt32LE(v, f.at);
    });

    /* ELF header and program headers: code LOAD r-x, data LOAD r--, EH_FRAME, NOTE */
    buf.writeUInt32BE(0x7f454c46, 0); buf[4] = 2; buf[5] = 1; buf[6] = 1;
    buf.writeUInt16LE(3, 16); buf.writeUInt16LE(62, 18); buf.writeUInt32LE(1, 20);
    buf.writeUInt32LE(64, 32); buf.writeUInt16LE(64, 52); buf.writeUInt16LE(56, 54);
    var ph = [[1, 5, 0, codeVa, DATA], [1, 4, DATA, dataVa, SIZE - DATA], [4, 4, note, va(note), 36]];
    if (!o.noEhFrame) ph.push([0x6474e550, 4, labels.eh, va(labels.eh), 12 + starts.length * 8]);
    if (dyn.length) ph.push([2, 4, labels.dyn, va(labels.dyn), 16 * (dyn.length + 1)]);
    buf.writeUInt16LE(ph.length, 56);
    ph.forEach(function (p, i) {
        var at = 64 + i * 56;
        buf.writeUInt32LE(p[0], at); buf.writeUInt32LE(p[1], at + 4);
        buf.writeUInt32LE(p[2], at + 8); buf.writeUInt32LE(p[3], at + 16); buf.writeUInt32LE(p[3], at + 24);
        buf.writeUInt32LE(p[4], at + 32); buf.writeUInt32LE(p[4], at + 40);
    });

    function slot(i) { return buf.readUInt32LE(labels['conv.table'] + i * 4); }
    function callTo(t) { var r = Buffer.alloc(4); r.writeInt32LE(va(labels[t]) - va(labels.call + 5), 0); return 'e8' + r.toString('hex'); }
    return {
        buf: buf,
        at: {
            buildId: buf.toString('hex', note + 16, note + 36),
            table: labels['conv.table'], slot: labels['conv.table'] + 28, original: slot(1), high: slot(9), mid: slot(10),
            highHandler: labels['conv.h0'], cmdCall: labels['cmd.call'], getter2c: labels.g2c, dyn: labels.dyn,
            sink: labels.sink0,
            call: labels.call, setStreamStatus: labels.ss, requestStream: labels.rs, onSuggestUi: labels.osu,
            callOriginal: callTo('ss'), callPatched: callTo('rs'),
            builder: labels.high, mm: labels['high.mm'], px: labels['high.px'], safe1: labels['high.safe1'], safe2: labels['high.safe2'],
            stock: STOCK_HIGH,
            spare: labels['s.spare'], urlLea: labels['sinit.url'], info: labels.info, log: labels['start.spare'], gUrl: labels['g.url'], gateCmp: labels['altGate.cmp'],
            showStr: labels['s.show'], showCall: labels['rs.showui'], altGetter: labels.altGetter,
            fpsSite: labels['info.fps'], fpsGetter: labels.fpsGetter, fpsConst: labels['c.fps'], fpsCtor: labels.dispCfg,
            fpsGuardCall: labels['fpsGetter.fail'], codeVa: codeVa, lastVa: va(SIZE - 2),
        },
    };
}

module.exports = { build: build };
