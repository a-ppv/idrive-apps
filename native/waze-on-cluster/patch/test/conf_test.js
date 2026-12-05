// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* A carplay that reads its cluster display from carplay.conf (PATCH.md
 * "carplay.conf"), on the synthetic build of synthetic_carplay_conf.js: the
 * locator (the variant, the build's sink and geometry, no self-start, map
 * URL or ShowUI URL site; each mutation refused); carplay_patch.js plan,
 * overlay, status and verify (the variant alone, no redirect, the refusals,
 * the geometry CarPlay's Patch button gives it); patchd's reading of those
 * lines; inmem.js's record of the plan; and Android Auto refused on
 * iDrive 8. */
var assert = require('assert');
var fs = require('fs');
var path = require('path');
var cp = require('child_process');
require('./head_unit_env.js');
var tmp = require('./tmp.js');
var S = require('./synthetic_carplay_conf.js');

var dir = tmp.dir();
Object.assign(process.env, {
    WOC_CARPLAY: path.join(dir, 'carplay'), WOC_STATE_DIR: path.join(dir, 'state'), WOC_PRELOAD_DIR: path.join(dir, 'run', 'woc-preload'),
    WOC_PRELOAD_LIB: path.join(dir, 'libwocpatch.so'), WOC_PASSWD: path.join(dir, 'passwd'),
});
fs.mkdirSync(path.join(dir, 'run'));
fs.writeFileSync(process.env.WOC_PRELOAD_LIB, '');
fs.writeFileSync(process.env.WOC_PASSWD, 'cia_13002:x:13002:13002::/:/bin/false\n');
var L = require('../carplay_locate.js');
var cpp = require('../carplay_patch.js');
var inmem = require('../inmem.js');
var patchd = require('../patchd.js');
var PATCHER = path.join(__dirname, '..', 'carplay_patch.js');

var passed = 0, failed = 0;
function check(name, fn) {
    try { fn(); passed++; console.log('ok   ' + name); } catch (e) { failed++; console.log('FAIL ' + name + '\n     ' + (e.stack || e)); }
}

/* ---- the locator ---- */
var s = S.build(), loc = L.locate(s.buf);
check('a build reading carplay.conf: the variant found; sink and geometry the build\'s own; no self-start, map URL or ShowUI URL site', function () {
    assert(loc.ok && loc.config, loc.reason);
    assert.strictEqual(loc.variant.slot, s.at.slot);
    assert(loc.sink.ok && loc.sink.config && loc.sink.len === 0 && loc.sink.offset === s.at.avb);
    assert(loc.res.ok && loc.res.config && loc.res.ctor === s.at.ctor && loc.res.store === s.at.store);
    assert(loc.selfstart.ok && loc.selfstart.config);
    assert.deepStrictEqual(loc.selfstart.sites, []);
    assert(loc.mapurl.na && !loc.showui.ok);
    var c = cpp.classify(s.buf);
    assert.deepStrictEqual([c.variant.state, c.sink.state, c.selfstart.state, c.res.state], ['original', 'original', 'config', 'config']);
});
check('each mutation refused with its reason; the one-argument constructor is not a build reading carplay.conf', function () {
    [[{ noStoreCall: true }, 'resolution: ICSafeAreaProvider does not call storeICParameters'],
     [{ noConfPath: true }, 'resolution: /etc/carplay.conf not referenced']].forEach(function (m) {
        var l = L.locate(S.build(m[0]).buf);
        assert(!l.ok, JSON.stringify(m[0]));
        assert(l.reason.split('; ').indexOf(m[1]) >= 0, JSON.stringify(m[0]) + ': ' + l.reason);
    });
    var one = L.locate(S.build({ oneArgCtor: true }).buf);
    assert(!one.config && !one.ok);
});

/* ---- carplay_patch.js ---- */
fs.writeFileSync(process.env.WOC_CARPLAY, s.buf);
function patcher(args) {
    var r = cp.spawnSync(process.execPath, [PATCHER].concat(args), { encoding: 'utf8' });
    return { code: r.status, out: r.stdout, err: r.stderr };
}
function plan(extra) {
    var out = path.join(dir, 'p.plan');
    return Object.assign(patcher(['plan', '--panel', 'high', '--target', process.env.WOC_CARPLAY, '--out', out].concat(extra || [])), { plan: out });
}
check('plan: the variant alone, no redirect; overlay reads it patched, the cluster asking for the stream and its geometry', function () {
    var r = plan();
    assert.strictEqual(r.code, 0, r.err);
    var sum = JSON.parse(r.out.trim().split('\n').pop()), text = fs.readFileSync(r.plan, 'utf8');
    assert.deepStrictEqual(sum.edits, ['variant']);
    assert.deepStrictEqual(sum.writes, { mapurl: false, showui: false, res: null });
    assert(!sum.copies && !sum.record);
    assert(text.indexOf('redirect') < 0, text);
    var o = patcher(['overlay', '--target', process.env.WOC_CARPLAY, '--plan', r.plan]).out;
    assert(/^overlay:\s+ok$/m.test(o), o);
    assert(/^variant:\s+PATCHED -> IC_HIGH$/m.test(o) && /^selfstart:\s+CLUSTER /m.test(o) && /^res:\s+CLUSTER /m.test(o) && /^sink:\s+ORIGINAL/m.test(o), o);
    var es = patchd.editState(o, true);
    assert.deepStrictEqual([es.state, es.mode, es.res, es.safe, es.mapurl, es.panel, es.reason], ['patched', 'avb', null, null, null, 'high', null]);
});
check('plan refuses the mid panel, --res, --safe and a sink on this build; probe names it patchable', function () {
    [[['--panel', 'mid'], /high panel only/], [['--res', '720x616'], /--res and --safe do not apply/], [['--res', 'stock'], /--res and --safe do not apply/],
     [['--safe', 'full'], /--res and --safe do not apply/], [['--sink', 'udp://127.0.0.1:1?x'], /AVB stream 15 only/]].forEach(function (t) {
        var r = patcher(['plan', '--target', process.env.WOC_CARPLAY, '--out', path.join(dir, 'x.plan'), '--panel', 'high'].concat(t[0]));
        assert.strictEqual(r.code, 1, t[0].join(' '));
        assert(t[1].test(r.err), r.err);
    });
    var p = patcher(['probe', process.env.WOC_CARPLAY]).out;
    assert(/^patchable: yes$/m.test(p) && /^res:\s+from carplay\.conf/m.test(p) && /^selfstart:\s+CLUSTER /m.test(p), p);
});
check('status: the stock build reads original; want: the cluster\'s geometry, which patchd reports as null res and safe', function () {
    var o = patcher(['status', '--target', process.env.WOC_CARPLAY]).out;
    assert(/^want:\s+the cluster's geometry$/m.test(o), o);
    var es = patchd.editState(o, true);
    assert.strictEqual(es.state, 'original');
    assert.deepStrictEqual(es.want, { res: null, safe: null });
    assert.strictEqual(es.ours, false);
});
check('verify: the variant alone is the whole patch on this build', function () {
    var out = Buffer.from(s.buf);
    out.writeUInt32LE(loc.variant.high, loc.variant.slot);
    var f = path.join(dir, 'patched');
    fs.writeFileSync(f, out);
    var r = patcher(['verify', '--target', f]);
    assert.strictEqual(r.code, 0, r.err);
    assert(/self-start the cluster's, res the cluster's/.test(r.out), r.out);
});
check('patchd: a status without a want line (an earlier patcher) has no want; an iDrive 7 build\'s is the default geometry', function () {
    assert.strictEqual(patchd.editState('variant:   ORIGINAL (x)\nsink:      ORIGINAL (x)\n', true).want, null);
    var es = patchd.editState('variant:   ORIGINAL (x)\nsink:      ORIGINAL (x)\nwant:      res 1088x480, safe 504x368+286+72\n', true);
    assert.deepStrictEqual(es.want, { res: '1088x480', safe: '504x368+286+72' });
});

/* ---- inmem.js ---- */
inmem.makePlan('carplay', ['--panel', 'high'], 30000, function (e, rec) {
    check('inmem: the plan made (the variant alone, no copies) and armed', function () {
        assert(!e, e && e.message);
        assert.deepStrictEqual(rec.edits, ['variant']);
        assert(inmem.current('carplay'));
        var a = inmem.arm('carplay', { preload: '', user: 'cia_13002' });
        assert(a.armed, a.why);
        assert(inmem.armed('carplay'));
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
        assert.deepStrictEqual([l.variant.slot, l.sink.offset, l.res.ctor, l.res.store], [0x54a130, 0x544bb8, 0x3f2f70, 0x3f2b70]);
        assert.deepStrictEqual(l.selfstart.sites, []);
    });
    console.log(failed ? failed + ' FAILED' : passed + '/' + passed + ' passed');
    process.exit(failed ? 1 : 0);
});
