// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* A carplay that reads its cluster display from carplay.conf (PATCH.md
 * "carplay.conf"), on the synthetic build of synthetic_carplay_conf.js and
 * synthetic carplay.conf files: the locator's sites and every check
 * (each mutation refused, a byte sweep over the sites and the code around
 * them locating no site wrongly), the sites read stock, patched or partly
 * patched; carplay_conf.js's copy; carplay_patch.js plan and overlay (the
 * copies, the redirects, the refusals);
 * inmem.js's record of a plan with copies (made, describing the files,
 * armed with the copies in place) beside one without; and Android Auto
 * refused on iDrive 8. */
var assert = require('assert');
var fs = require('fs');
var path = require('path');
var cp = require('child_process');
var env = require('./head_unit_env.js');
var tmp = require('./tmp.js');
var S = require('./synthetic_carplay_conf.js');

var dir = tmp.dir();
var CONF = path.join(dir, 'carplay.conf'), MCONF = path.join(dir, 'carplay_bmw_m.conf');
Object.assign(process.env, {
    WOC_CARPLAY_CONF: CONF, WOC_CARPLAY_MCONF: MCONF, WOC_CARPLAY_RUN_CONF: path.join(dir, 'run', 'carplay.conf'),
    WOC_CARPLAY_RUN_MCONF: path.join(dir, 'run', 'carplay_bmw_m.conf'), WOC_CARPLAY: path.join(dir, 'carplay'),
    WOC_STATE_DIR: path.join(dir, 'state'), WOC_PRELOAD_DIR: path.join(dir, 'run', 'woc-preload'),
    WOC_PRELOAD_LIB: path.join(dir, 'libwocpatch.so'), WOC_PASSWD: path.join(dir, 'passwd'),
});
fs.mkdirSync(path.join(dir, 'run'));
fs.writeFileSync(process.env.WOC_PRELOAD_LIB, '');
fs.writeFileSync(process.env.WOC_PASSWD, 'cia_13002:x:13002:13002::/:/bin/false\n');
var L = require('../carplay_locate.js');
var cpp = require('../carplay_patch.js');
var conf = require('../carplay_conf.js');
var inmem = require('../inmem.js');
var PATCHER = path.join(__dirname, '..', 'carplay_patch.js');

var passed = 0, failed = 0;
function check(name, fn) {
    try { fn(); passed++; console.log('ok   ' + name); } catch (e) { failed++; console.log('FAIL ' + name + '\n     ' + (e.stack || e)); }
}

/* carplay.conf as BMW lays it out, with made-up numbers */
function kombiEntry(layouts) {
    var areas = (layouts || [null]).map(function (l) {
        var a = { VIEW_AREA_RESOLUTION_X: 1600, VIEW_AREA_RESOLUTION_Y: 800, VIEW_AREA_OFFSET_X: 0, VIEW_AREA_OFFSET_Y: 0,
            SAFE_AREA_RESOLUTION_X: 500, SAFE_AREA_RESOLUTION_Y: 400, SAFE_AREA_OFFSET_X: 400, SAFE_AREA_OFFSET_Y: 150 };
        return l ? Object.assign({ IC_LAYOUT_TYPE: l }, a) : a;
    });
    return { RESOLUTION_X: 1600, RESOLUTION_Y: 800, PHYSICAL_SIZE_X: 200, PHYSICAL_SIZE_Y: 100, VIEW_SAFE_AREAS: areas, NIGHT_MODE: true };
}
function confText(m) {
    var k = { AZV_HIGH: [kombiEntry(m ? ['ROAD', 'SPORT'] : null)] };
    if (!m) k.AZV_MID = [kombiEntry()];
    return JSON.stringify({ SCREENS: { MAIN_DISPLAY: { AZV_HIGH: [{ RESOLUTION_X: 2000, RESOLUTION_Y: 600, TOUCH_INPUT_RES_RATIO_X: 0.5 }] }, KOMBI_DISPLAY: k },
        OPTIONS: { '2ND_VIDEO_MAIN_SUGGEST_URL': 'maps:/car/instrumentcluster', '2ND_VIDEO_MAP_SUGGEST_URL': 'maps:/car/instrumentcluster/map',
            AVB_URL_OPTIONS: 'mime_type=video/H264', SHOW_UI_OPTIONS: 'showETA=yes' } }, null, 4);
}
var G = { w: 1088, h: 480, mmw: 138, mmh: 61, safew: 504, safeh: 368, safex: 286, safey: 72 };
/* What the plan writes on this build: the IC box's map geometry (carplay_patch.js RES_ID8), the whole frame safe. */
var G8 = { w: 840, h: 720, mmw: 107, mmh: 92, safew: 840, safeh: 720, safex: 0, safey: 0 };

/* ---- the locator ---- */
var s = S.build(), loc = L.locate(s.buf);
function sitesOf(l) { return JSON.stringify([l.variant.slot, l.selfstart.sites && l.selfstart.sites.map(function (x) { return x[1]; })]); }
check('a build reading carplay.conf: every site found; sink and geometry from carplay.conf; no map URL or ShowUI URL edit', function () {
    assert(loc.ok && loc.config, loc.reason);
    assert.strictEqual(loc.variant.slot, s.at.slot);
    assert(loc.sink.ok && loc.sink.config && loc.sink.len === 0 && loc.sink.offset === s.at.avb);
    assert(loc.res.ok && loc.res.config && loc.res.ctor === s.at.ctor && loc.res.store === s.at.store);
    assert.strictEqual(loc.selfstart.kind, 'gate');
    assert.deepStrictEqual(loc.selfstart.sites.map(function (x) { return [x[0], x[1], x[2].length / 2]; }),
        [['selfstart-gate', s.at.gate, 6], ['selfstart-cave', s.at.cave, 19], ['selfstart-call', s.at.call, 5]]);
    assert.strictEqual(loc.selfstart.config, 0xa0);
    assert(loc.mapurl.na && loc.showui.na);
});
check('the patched bytes: the gate jumps to setShowUiUrl\'s mov rdi, the cave calls setStreamStatus and jumps to requestStream with this+0xa0, the call goes to the cave', function () {
    var va = s.at.va, g = loc.selfstart.sites[0][3];
    assert.strictEqual(g.slice(0, 2), 'e9');
    assert.strictEqual(va(s.at.gate) + 5 + Buffer.from(g.slice(2, 10), 'hex').readInt32LE(0), va(s.at.gateTo));
    assert.strictEqual(g.slice(10), '90');
    var cave = Buffer.from(loc.selfstart.sites[1][3], 'hex');
    assert.strictEqual(cave.length, 19);
    assert.strictEqual(cave[0], 0x57); assert.strictEqual(cave[1], 0xe8);
    assert.strictEqual(va(s.at.cave) + 6 + cave.readInt32LE(2), va(s.at.setStreamStatus));
    assert.deepStrictEqual([].slice.call(cave, 6, 10), [0x5f, 0x48, 0x8d, 0xb7]);
    assert.strictEqual(cave.readInt32LE(10), 0xa0);
    assert.strictEqual(cave[14], 0xe9);
    assert.strictEqual(va(s.at.cave) + 19 + cave.readInt32LE(15), va(s.at.requestStream));
    var call = Buffer.from(loc.selfstart.sites[2][3], 'hex');
    assert.strictEqual(va(s.at.call) + 5 + call.readInt32LE(1), va(s.at.cave));
});
function patched(buf, l, which) {
    var out = Buffer.from(buf);
    l.selfstart.sites.forEach(function (x) { if (!which || which.indexOf(x[0]) >= 0) Buffer.from(x[3], 'hex').copy(out, x[1]); });
    return out;
}
check('patched, the sites are found where they were and read patched; stock, every edit reads as built', function () {
    var c = cpp.classify(patched(s.buf, loc));
    assert(c.loc.ok, c.loc.reason);
    assert.strictEqual(sitesOf(c.loc), sitesOf(loc));
    assert.strictEqual(c.selfstart.state, 'patched');
    var c0 = cpp.classify(s.buf);
    assert.deepStrictEqual([c0.variant.state, c0.sink.state, c0.selfstart.state, c0.res.state], ['original', 'original', 'original', 'config']);
});
check('some self-start sites written and not the others: self-start partly patched, unrecognised', function () {
    [['selfstart-gate'], ['selfstart-cave'], ['selfstart-call'], ['selfstart-gate', 'selfstart-cave'], ['selfstart-cave', 'selfstart-call']].forEach(function (w) {
        var c = cpp.classify(patched(s.buf, loc, w));
        assert.strictEqual(c.selfstart.state, 'unknown', w.join(' '));
        assert.strictEqual(c.selfstart.reason, 'self-start: partly patched');
    });
});
check('each mutation refused with its reason', function () {
    [[{ gateTwice: true }, 'self-start: decoder gate found 2 times'],
     [{ gateTo: 'other' }, 'self-start: decoder gate not found'],
     [{ configOther: true }, 'self-start: requestStream\'s stored config differs between its callers'],
     [{ avail: 0 }, 'self-start: handleSuggestUiUrls AVAILABLE call not found'],
     [{ twoAvailable: true }, 'self-start: handleSuggestUiUrls AVAILABLE call found 2 times'],
     [{ noStoreCall: true }, 'resolution: ICSafeAreaProvider does not call storeICParameters'],
     [{ noConfPath: true }, 'resolution: /etc/carplay.conf not referenced'],
     [{ spareInData: true }, 'self-start: log string for the cave not found'],
     [{ spareReadTwice: true }, 'self-start: cave log string loaded 2 times (want 1)'],
     [{ spareNotLog: true }, 'self-start: cave log string not read as a log text'],
     [{ jumpIntoGate: true }, 'self-start: a branch into the decoder gate'],
     [{ pointSpare: true }, 'self-start: a data pointer into the cave log string']].forEach(function (m) {
        var l = L.locate(S.build(m[0]).buf);
        assert(!l.ok, JSON.stringify(m[0]));
        assert(l.reason.split('; ').indexOf(m[1]) >= 0, JSON.stringify(m[0]) + ': ' + l.reason);
    });
    var one = L.locate(S.build({ oneArgCtor: true }).buf);
    assert(!one.config && !one.ok, 'a build with the one-argument constructor is not read as one reading carplay.conf');
});
check('a byte sweep over the sites and the code around them: every image refused or located at the same sites', function () {
    var lo = s.at.requestStream, hi = s.at.cave + 19, wrong = 0, refused = 0, same = 0;
    for (var p = lo; p < hi; p++) {
        [0x00, 0xff, 0x90].forEach(function (v) {
            if (s.buf[p] === v) return;
            var b = Buffer.from(s.buf); b[p] = v;
            var l = L.locate(b);
            if (!l.ok) refused++;
            else if (sitesOf(l) === sitesOf(loc)) same++;
            else wrong++;
        });
    }
    assert.strictEqual(wrong, 0, wrong + ' located wrongly');
    console.log('     ' + (refused + same) + ' mutations: ' + same + ' located the same, ' + refused + ' refused, 0 located wrongly');
});

/* ---- carplay_conf.js ---- */
check('the copy: every KOMBI_DISPLAY entry and view/safe area with the geometry (IC_LAYOUT_TYPE kept), the map URL, the rest as it was', function () {
    [false, true].forEach(function (m) {
        var t = confText(m), c = JSON.parse(conf.transform(t, G)), o = JSON.parse(t);
        Object.keys(c.SCREENS.KOMBI_DISPLAY).forEach(function (k) {
            c.SCREENS.KOMBI_DISPLAY[k].forEach(function (e, i) {
                assert.deepStrictEqual([e.RESOLUTION_X, e.RESOLUTION_Y, e.PHYSICAL_SIZE_X, e.PHYSICAL_SIZE_Y], [1088, 480, 138, 61]);
                assert.strictEqual(e.NIGHT_MODE, true);
                e.VIEW_SAFE_AREAS.forEach(function (a, j) {
                    assert.deepStrictEqual([a.VIEW_AREA_RESOLUTION_X, a.VIEW_AREA_RESOLUTION_Y, a.VIEW_AREA_OFFSET_X, a.VIEW_AREA_OFFSET_Y,
                        a.SAFE_AREA_RESOLUTION_X, a.SAFE_AREA_RESOLUTION_Y, a.SAFE_AREA_OFFSET_X, a.SAFE_AREA_OFFSET_Y], [1088, 480, 0, 0, 504, 368, 286, 72]);
                    assert.strictEqual(a.IC_LAYOUT_TYPE, o.SCREENS.KOMBI_DISPLAY[k][i].VIEW_SAFE_AREAS[j].IC_LAYOUT_TYPE);
                });
            });
        });
        assert.strictEqual(c.OPTIONS['2ND_VIDEO_MAIN_SUGGEST_URL'], 'maps:/car/instrumentcluster/map');
        assert.deepStrictEqual(c.SCREENS.MAIN_DISPLAY, o.SCREENS.MAIN_DISPLAY);
        ['2ND_VIDEO_MAP_SUGGEST_URL', 'AVB_URL_OPTIONS', 'SHOW_UI_OPTIONS'].forEach(function (k) { assert.strictEqual(c.OPTIONS[k], o.OPTIONS[k]); });
        assert.deepStrictEqual(conf.edited(t, conf.transform(t, G)), G);
    });
});
check('carplay_conf.js: a copy of another geometry or one edited by hand is not our edit; a file already holding it, or lacking KOMBI_DISPLAY.AZV_HIGH or the URL, is refused', function () {
    var t = confText(false), c = conf.transform(t, G);
    assert.strictEqual(conf.edited(t, c.replace('"NIGHT_MODE": true', '"NIGHT_MODE": false')), null);
    assert.strictEqual(conf.edited(confText(true), c), null);
    assert.strictEqual(conf.check(t), null);
    assert.strictEqual(conf.check(c), 'it already holds our geometry');
    assert.strictEqual(conf.check('{'), 'not JSON');
    var j = JSON.parse(t); delete j.SCREENS.KOMBI_DISPLAY.AZV_HIGH;
    assert.strictEqual(conf.check(JSON.stringify(j)), 'no SCREENS.KOMBI_DISPLAY.AZV_HIGH entry');
    j = JSON.parse(t); delete j.OPTIONS['2ND_VIDEO_MAIN_SUGGEST_URL'];
    assert.strictEqual(conf.check(JSON.stringify(j)), 'no OPTIONS.2ND_VIDEO_MAIN_SUGGEST_URL');
});

/* ---- carplay_patch.js plan and overlay ---- */
fs.writeFileSync(process.env.WOC_CARPLAY, s.buf);
fs.writeFileSync(CONF, confText(false));
fs.writeFileSync(MCONF, confText(true));
function patcher(args) {
    var r = cp.spawnSync(process.execPath, [PATCHER].concat(args), { encoding: 'utf8' });
    return { code: r.status, out: r.stdout, err: r.stderr };
}
function plan(extra) {
    var out = path.join(dir, 'p.plan');
    return Object.assign(patcher(['plan', '--panel', 'high', '--target', process.env.WOC_CARPLAY, '--out', out, '--conf-out', path.join(dir, 'p.conf'),
        '--mconf-out', path.join(dir, 'p.mconf')].concat(extra || [])), { plan: out });
}
check('plan: the variant and the three self-start sites; redirects of both files to their copies; a version 3 record with the copies and the files', function () {
    var r = plan();
    assert.strictEqual(r.code, 0, r.err);
    var sum = JSON.parse(r.out.trim().split('\n').pop()), text = fs.readFileSync(r.plan, 'utf8');
    assert.deepStrictEqual(sum.edits, ['variant', 'selfstart-gate', 'selfstart-cave', 'selfstart-call']);
    assert.strictEqual(sum.record, 3);
    assert.deepStrictEqual(Object.keys(sum.copies), ['conf', 'mconf']);
    assert.deepStrictEqual(Object.keys(sum.inputs), ['conf', 'mconf']);
    assert.strictEqual(sum.writes.res, '840x720/107x92/840x720+0+0');
    assert(text.indexOf('redirect ' + CONF + ' ' + process.env.WOC_CARPLAY_RUN_CONF + '\n') >= 0);
    assert(text.indexOf('redirect ' + MCONF + ' ' + process.env.WOC_CARPLAY_RUN_MCONF + '\n') >= 0);
    assert.deepStrictEqual(conf.edited(confText(false), fs.readFileSync(path.join(dir, 'p.conf'), 'utf8')), G8);
    assert.deepStrictEqual(conf.edited(confText(true), fs.readFileSync(path.join(dir, 'p.mconf'), 'utf8')), G8);
    var o = patcher(['overlay', '--target', process.env.WOC_CARPLAY, '--plan', r.plan, '--conf-copy', path.join(dir, 'p.conf'), '--mconf-copy', path.join(dir, 'p.mconf')]).out;
    assert(/^overlay:\s+ok$/m.test(o), o);
    assert(/^res:\s+PATCHED \(IC_HIGH advertises 840x720 at 107x92mm, safe 840x720 at 0,0\)$/m.test(o), o);
    assert(/^mapurl:\s+PATCHED /m.test(o) && /^selfstart:\s+SELF-START/m.test(o) && /^sink:\s+ORIGINAL/m.test(o));
});
check('plan: --res keeps the IC box\'s physical size and the whole frame safe; --safe sets the safe area', function () {
    var r = plan(['--res', '720x616']);
    assert.strictEqual(r.code, 0, r.err);
    assert.strictEqual(JSON.parse(r.out.trim().split('\n').pop()).writes.res, '720x616/107x92/720x616+0+0');
    r = plan(['--safe', '600x500+120+110']);
    assert.strictEqual(r.code, 0, r.err);
    assert.strictEqual(JSON.parse(r.out.trim().split('\n').pop()).writes.res, '840x720/107x92/600x500+120+110');
});
check('overlay: a copy that is not our edit of its file: NO', function () {
    var r = plan();
    assert.strictEqual(r.code, 0, r.err);
    fs.writeFileSync(path.join(dir, 'p.mconf'), confText(true));
    var o = patcher(['overlay', '--target', process.env.WOC_CARPLAY, '--plan', r.plan, '--conf-copy', path.join(dir, 'p.conf'), '--mconf-copy', path.join(dir, 'p.mconf')]).out;
    assert(/^overlay:\s+NO — the copy of .*carplay_bmw_m\.conf is not our edit of it$/m.test(o), o);
});
check('plan refuses the mid panel, --res stock and a sink on this build; probe names it patchable', function () {
    [[['--panel', 'mid'], /high panel only/], [['--res', 'stock'], /--res stock does not apply/], [['--sink', 'udp://127.0.0.1:1?x'], /AVB stream 15 only/]].forEach(function (t) {
        var r = patcher(['plan', '--target', process.env.WOC_CARPLAY, '--out', path.join(dir, 'x.plan'), '--conf-out', path.join(dir, 'x.c'), '--mconf-out', path.join(dir, 'x.m'),
            '--panel', 'high'].concat(t[0]));
        assert.strictEqual(r.code, 1, t[0].join(' '));
        assert(t[1].test(r.err), r.err);
    });
    var p = patcher(['probe', process.env.WOC_CARPLAY]).out;
    assert(/^patchable: yes$/m.test(p) && /^res:\s+from carplay\.conf/m.test(p) && /^selfstart:\s+gate 0x/m.test(p), p);
});
check('plan with carplay_bmw_m.conf missing: a copy and a redirect of carplay.conf alone; with carplay.conf holding our geometry: refused', function () {
    fs.unlinkSync(MCONF);
    var r = plan();
    assert.strictEqual(r.code, 0, r.err);
    var sum = JSON.parse(r.out.trim().split('\n').pop());
    assert.deepStrictEqual(Object.keys(sum.copies), ['conf']);
    assert(fs.readFileSync(r.plan, 'utf8').indexOf(MCONF) < 0);
    fs.writeFileSync(MCONF, confText(true));
    fs.writeFileSync(CONF, conf.transform(confText(false), G));
    r = plan();
    assert(r.code === 1 && /refusing: .*carplay\.conf: it already holds our geometry/.test(r.err), r.err);
    fs.writeFileSync(CONF, confText(false));
});

/* ---- inmem.js ---- */
inmemTests();
function inmemTests() {
    var r = null;
    inmem.makePlan('carplay', ['--panel', 'high'], 30000, function (e, rec) { r = { e: e, rec: rec }; afterPlan(r); });
}
function afterPlan(r) {
    check('inmem: the plan made with both copies (record v 3), naming both files; it describes carplay while the files are as they were', function () {
        assert(!r.e, r.e && r.e.message);
        assert.strictEqual(r.rec.v, 3);
        assert.deepStrictEqual(Object.keys(r.rec.copies), ['conf', 'mconf']);
        assert.deepStrictEqual(r.rec.inputs.map(function (x) { return x.file; }), [CONF, MCONF]);
        assert.deepStrictEqual(inmem.recCopies('carplay', r.rec).map(function (c) { return c.key; }), ['conf', 'mconf']);
        assert(inmem.current('carplay'));
    });
    check('inmem: arming writes both copies to their places before the env file; a changed carplay.conf leaves nothing current', function () {
        var a = inmem.arm('carplay', { preload: '', user: 'cia_13002' });
        assert(a.armed, a.why);
        assert.strictEqual(fs.readFileSync(process.env.WOC_CARPLAY_RUN_CONF, 'utf8'), fs.readFileSync(inmem.paths('carplay').copies[0].state, 'utf8'));
        assert.strictEqual(fs.readFileSync(process.env.WOC_CARPLAY_RUN_MCONF, 'utf8'), fs.readFileSync(inmem.paths('carplay').copies[1].state, 'utf8'));
        assert(inmem.armed('carplay'));
        var t = fs.readFileSync(CONF, 'utf8');
        fs.writeFileSync(CONF, t + ' ');
        assert.strictEqual(inmem.current('carplay'), null);
        fs.writeFileSync(CONF, t);
    });
    check('inmem: a record without copies (a build with no carplay.conf, an earlier release\'s) names no copy and no file', function () {
        var rec = { copies: {}, inputs: [] };
        assert.deepStrictEqual(inmem.recCopies('carplay', rec), []);
        assert.deepStrictEqual(inmem.recCopies('carplay', { }), []);
    });

    /* ---- Android Auto on iDrive 8 ---- */
    check('aapd_patch.js plan on iDrive 8 (MainApp-21\'s folder): refused as not supported on this car', function () {
        var ma = path.join(dir, 'oap-mainapp21');
        fs.mkdirSync(ma);
        var r2 = cp.spawnSync(process.execPath, [path.join(__dirname, '..', 'aapd_patch.js'), 'plan', '--target', process.env.WOC_CARPLAY, '--out', path.join(dir, 'a.plan'),
            '--conf-out', path.join(dir, 'a.conf')], { encoding: 'utf8', env: Object.assign({}, process.env, { WOC_MAINAPP21: ma }) });
        assert.strictEqual(r2.status, 1);
        assert(/error: refusing: not supported on this car \(Android Auto on iDrive 8\)/.test(r2.stderr), r2.stderr);
        assert.strictEqual(require('../head_unit.js').generation(), 7);
    });
    /* ---- carplay 23.12.3 itself, where a copy is at hand ---- */
    if (!process.env.CARPLAY8_BIN) console.log('skip carplay 23.12.3: set CARPLAY8_BIN to a copy of an iDrive 8 unit\'s /usr/bin/carplay');
    else check('carplay 23.12.3 (build-id b5e23a5a…): patchable, the sites at PATCH.md\'s offsets', function () {
        var l = L.locate(fs.readFileSync(process.env.CARPLAY8_BIN));
        assert(l.ok && l.config, l.reason);
        assert.strictEqual(l.buildId, 'b5e23a5ae24bc38ff295a5c7c56b20bf932c13d5');
        assert.deepStrictEqual([l.variant.slot, l.selfstart.gate, l.selfstart.cave, l.selfstart.offset, l.sink.offset, l.res.ctor, l.res.store],
            [0x54a130, 0x343539, 0x462a50, 0x341258, 0x544bb8, 0x3f2f70, 0x3f2b70]);
        assert.deepStrictEqual(l.selfstart.sites.map(function (x) { return x[3]; }), ['e99500000090', '57e8badbedff5f488db7a0000000e9fd08eeff', 'e8f3171200']);
    });
    console.log(failed ? failed + ' FAILED' : passed + '/' + passed + ' passed');
    process.exit(failed ? 1 : 0);
}
