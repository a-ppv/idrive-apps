#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* patchd's map layouts over patch.sock on a fake unit: an installed app's
 * cluster-map-layouts.json in the catalogue from the start; {"cmd":"layouts"}
 * lists it; an app registers a layout at runtime through
 * js/cluster_map_layouts.js (the claim file made as its own uid), clears
 * it; a registration naming another app's id is refused; the status's
 * layouts_pending false with no phone; the logs ring carries the layouts
 * and the last claim's outcome. */
'use strict';
var cp = require('child_process');
var fs = require('fs');
var net = require('net');
var path = require('path');
var tmp = require('./tmp.js');
var helper = require('../../js/cluster_map_layouts.js');

var PATCHD = path.join(__dirname, '..', 'patchd.js');
var dir = tmp.dir();
var SOCK = path.join(dir, 'sock', 'patch.sock');
var LOGS_SOCK = path.join(dir, 'sock', 'logs.sock');
var varopt = path.join(dir, 'var', 'opt'), pub = path.join(varopt, 'public');
var reg = path.join(pub, 'oap', 'oap_12201', 'data', 'apps'), deploy = path.join(varopt, 'mgu-deploy');
var wocRoot = path.join(dir, 'woc'), run = path.join(dir, 'run');
var me = process.getuid();
function write(f, t) { fs.mkdirSync(path.dirname(f), { recursive: true }); fs.writeFileSync(f, typeof t === 'string' ? t : JSON.stringify(t)); }
function app(id, uid, layouts) {
    write(path.join(reg, id + '.json'), { userId: uid });
    var src = path.join(pub, 'oap', 'oap_' + uid, 'source');
    write(path.join(src, 'package.json'), { name: id });
    if (layouts) write(path.join(src, 'cluster-map-layouts.json'), { version: 1, layouts: layouts });
}
var WIDE = { name: 'wide', w: 1632, h: 720, safe: { w: 1000, h: 560, x: 316, y: 80 } };
var TALL = { name: 'tall', w: 1088, h: 720, safe: { w: 600, h: 600, x: 244, y: 60 } };
app('com.ex.decl', me + 5, [WIDE]);
app('com.ex.me', me);
write(path.join(deploy, 'state.json'), { apps: {} });
fs.mkdirSync(wocRoot, { recursive: true });
fs.mkdirSync(run, { recursive: true });
write(path.join(dir, 'mounts'), 'none ' + pub + ' ecryptfs rw 0 0\n');

var ENV = Object.assign({}, process.env, {
    WOC_PATCH_SOCK: SOCK, WOC_PATCH_LOGS_SOCK: LOGS_SOCK, WOC_PATCH_GROUP: '', WOC_PATCH_LOGS_GROUP: '',
    WOC_LOCAL_CONF: path.join(dir, 'local.conf'), WOC_STATE_DIR: dir,
    WOC_CARPLAY: path.join(dir, 'no-carplay'), WOC_STREAM_STATE: path.join(dir, 'no-stream.json'),
    WOC_RESYNC_FILE: path.join(dir, 'resync.json'), WOC_RECMGR_CONF: path.join(dir, 'no-recmgr'),
    WOC_RECMGR_AT_BOOT: path.join(dir, 'no-recmgr-at-boot.json'), WOC_PROC_STAT: path.join(dir, 'no-stat'),
    WOC_BOOT_ID: path.join(dir, 'no-boot-id'), WOC_MOUNT: path.join(dir, 'no-mount'),
    WOC_PROC_MOUNTS: path.join(dir, 'no-mounts'), WOC_CAPTURE_SOCK: path.join(dir, 'no-capture.sock'),
    WOC_DLT_RECEIVE: path.join(dir, 'no-dlt-receive'), WOC_DLT_RETRY_MS: '600000',
    WOC_REMOUNT_LOCK: path.join(dir, 'remount.lock'),
    WOC_VAROPT: varopt, WOC_PUBLIC: pub, WOC_DEPLOY: deploy, WOC_LAYOUT_ROOT: wocRoot, WOC_LAYOUT_RUN: run,
    WOC_MOUNTS: path.join(dir, 'mounts'), WOC_CLAIMS_DIR: path.join(dir, 'claims')
});
var out = '';
var p = cp.spawn(process.execPath, [PATCHD], { env: ENV, stdio: ['ignore', 'pipe', 'pipe'] });
p.stdout.on('data', function (d) { out += d; });
p.stderr.on('data', function (d) { out += d; });

function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
function ask(obj, want, sock) {
    return new Promise(function (resolve, reject) {
        var s = net.connect(sock || SOCK), buf = '';
        s.setEncoding('utf8');
        s.on('connect', function () { s.write(JSON.stringify(obj) + '\n'); });
        s.on('data', function (d) {
            buf += d;
            var i;
            while ((i = buf.indexOf('\n')) >= 0) {
                var l = buf.slice(0, i), m = null;
                buf = buf.slice(i + 1);
                try { m = JSON.parse(l); } catch (e) {}
                if (m && want(m)) { s.end(); resolve(m); }
            }
        });
        s.on('error', reject);
        setTimeout(function () { reject(new Error('no reply to ' + obj.cmd)); }, 8000);
    });
}
function register(owner, layouts) {
    return new Promise(function (r) { helper.register(owner, layouts, function (e) { r(e); }, { sock: SOCK }); });
}
function clear(owner) {
    return new Promise(function (r) { helper.clear(owner, function (e) { r(e); }, { sock: SOCK }); });
}

var passed = 0, total = 0;
function ok(name, cond, detail) {
    total++;
    if (cond) passed++;
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (cond || detail === undefined ? '' : ' (' + detail + ')') + '\n');
}
function catalogue() { try { return fs.readFileSync(path.join(wocRoot, 'layouts'), 'utf8'); } catch (e) { return ''; } }

(async function () {
    for (var t = 0; t < 5000 && out.split('patchd listening').length < 2; t += 50) await sleep(50);
    for (t = 0; t < 3000 && catalogue().indexOf('com.ex.decl/wide') < 0; t += 50) await sleep(50);
    ok('an installed app\'s declared layout in the catalogue at the start', /layout com.ex.decl\/wide 1632 720 1000 560 316 80/.test(catalogue()), catalogue());
    var claimsMode = fs.statSync(path.join(dir, 'claims')).mode & 0o7777;
    ok('the claims folder: mode 1770', claimsMode === 0o1770, claimsMode.toString(8));
    var l = await ask({ cmd: 'layouts' }, function (m) { return m.ev === 'layouts-reply'; });
    ok('layouts: the catalogue, no session, not pending', l.catalogue.layouts.join(',') === 'com.ex.decl/wide' && !l.session.exists &&
       l.pending === false && Array.isArray(l.refusals), JSON.stringify(l));
    var e = await register('com.ex.me', [TALL]);
    ok('the helper registers a runtime layout as the app\'s own uid', e === null && /com.ex.me\/tall/.test(catalogue()), e && e.message);
    ok('the claim file is gone', fs.readdirSync(path.join(dir, 'claims')).length === 0);
    e = await register('com.ex.decl', [TALL]);
    ok('a registration for another app\'s id refused', e && /belongs to uid/.test(e.message), e && e.message);
    e = await register('com.ex.nobody', [TALL]);
    ok('an owner not installed refused', e && /installed app or tool/.test(e.message), e && e.message);
    e = await register('com.ex.me', [{ name: 'bad', w: 3 }]);
    ok('a bad layout refused with the reason, the last ones kept', e && /w must be/.test(e.message) && /com.ex.me\/tall/.test(catalogue()), e && e.message);
    var st = await ask({ cmd: 'status' }, function (m) { return m.ev === 'status'; });
    ok('status: layouts_pending false with no phone', st.layouts_pending === false, JSON.stringify(st.layouts_pending));
    var logs = await ask({ cmd: 'logs' }, function (m) { return m.ev === 'logs'; }, LOGS_SOCK);
    ok('the logs ring: the catalogue and the last claim\'s outcome', logs.layouts && logs.layouts.catalogue.layouts.indexOf('com.ex.me/tall') >= 0 &&
       logs.layouts.claim && logs.layouts.claim.ok === false, JSON.stringify(logs.layouts));
    e = await clear('com.ex.me');
    ok('cleared: gone from the catalogue', e === null && !/com.ex.me\//.test(catalogue()), e && e.message);
    p.kill('SIGTERM');
    process.stdout.write(passed + '/' + total + ' passed\n');
    process.exit(passed === total ? 0 : 1);
})().catch(function (err) {
    process.stdout.write('FAIL ' + err.message + '\n' + out);
    p.kill('SIGKILL');
    process.exit(1);
});
