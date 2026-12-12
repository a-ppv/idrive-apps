#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The patch report (patch_report.js): the `report:` line carplay_patch.js
 * status prints for synthetic builds (every edit applied; an optional edit
 * the build lacks skipped with its reason; a required one refused, the
 * build not patchable; a file that is not an ELF, every edit other), the
 * line aapd_patch.js status prints for a file that is not an ELF, reasons
 * cut to printable ASCII and 160 bytes, and patchd keeping each target's
 * last report in its file on a status read: with the tool's version,
 * rewritten only when it changes, none without a version.
 *
 *   node patch_report_test.js
 */
'use strict';

require('./head_unit_env.js');   /* a HIGH head unit for every patcher and patchd this runs */

var fs = require('fs');
var net = require('net');
var path = require('path');
var cp = require('child_process');
var tmp = require('./tmp.js');
var synthetic = require('./synthetic_carplay.js');

var dir = tmp.dir();
process.env.WOC_PATCH_REPORT = path.join(dir, 'run', 'mgu-patches', 'waze-on-cluster.json');
var report = require('../patch_report.js');
var CP = path.join(__dirname, '..', 'carplay_patch.js'), AA = path.join(__dirname, '..', 'aapd_patch.js'), PATCHD = path.join(__dirname, '..', 'patchd.js');

var fails = 0;
function ok(name, cond, detail) {
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (detail !== undefined && !cond ? '  — ' + detail : '') + '\n');
    if (!cond) fails++;
}
function status(script, args) {
    var r = cp.spawnSync(process.execPath, [script, 'status'].concat(args), { encoding: 'utf8' });
    return { out: r.stdout || '', report: report.parse(r.stdout) };
}
function write(name, buf) { var f = path.join(dir, name); fs.writeFileSync(f, buf); return f; }
/* the edits every build is classified for, first; any edit added later follows */
var EDITS = ['variant', 'sink', 'selfstart', 'res', 'mapurl', 'showui'];

/* carplay */
var s = synthetic.build({}), r = status(CP, ['--target', write('carplay', s.buf)]), e = r.report;
ok('carplay: every edit found, all applied, patchable, no reasons', !!e && e.target === 'carplay' && e.patchable === true &&
    JSON.stringify(Object.keys(e.edits).slice(0, EDITS.length)) === JSON.stringify(EDITS) &&
    Object.keys(e.edits).every(function (k) { return e.edits[k] === 'applied'; }) && JSON.stringify(e.reasons) === '{}', r.out);
ok('carplay: build is the build-id\'s first 16 hex digits, target_v null without a version in debug paths',
    !!e && e.build === s.at.buildId.slice(0, 16) && e.target_v === null, r.out);

r = status(CP, ['--target', write('carplay-nourl', synthetic.build({ noUrlGlobal: true }).buf)]); e = r.report;
ok('carplay: the map URL not found is skipped with the locator\'s reason, the build patchable', !!e && e.patchable === true &&
    e.edits.mapurl === 'skipped' && e.reasons.mapurl === 'map URL: the cluster display builder loads 0 string globals (want 1)' &&
    Object.keys(e.reasons).length === 1, r.out);

r = status(CP, ['--target', write('carplay-showui', synthetic.build({ setShowUi: true }).buf)]); e = r.report;
ok('carplay: the ShowUI URL not applicable is skipped with why', !!e && e.patchable === true && e.edits.showui === 'skipped' &&
    e.reasons.showui === 'ShowUI URL: not applicable (the build adds carplay.conf\'s SHOW_UI_OPTIONS to it)', r.out);

r = status(CP, ['--target', write('carplay-twosinks', synthetic.build({ twoSinks: true }).buf)]); e = r.report;
ok('carplay: a required edit found twice is refused with why, the build not patchable, the others applied', !!e && e.patchable === false &&
    e.edits.sink === 'refused' && e.reasons.sink === 'sink: URL slot found 2 times' && e.edits.variant === 'applied', r.out);

var junk = Buffer.from('not an ELF file\n');
r = status(CP, ['--target', write('carplay-junk', junk)]); e = r.report;
ok('carplay: a file that is not an ELF: the four required edits other with the locator\'s reason, the build its SHA-256\'s',
    !!e && e.patchable === false && JSON.stringify(Object.keys(e.edits)) === '["variant","sink","selfstart","res"]' &&
    Object.keys(e.edits).every(function (k) { return e.edits[k] === 'other' && e.reasons[k] && e.reasons[k] === e.reasons.variant; }) &&
    e.build === require('crypto').createHash('sha256').update(junk).digest('hex').slice(0, 16), r.out);

/* aapd */
r = status(AA, ['--target', write('aapd-junk', junk), '--conf', path.join(dir, 'no-aapd.conf')]); e = r.report;
ok('aapd: a file that is not an ELF: its five sites other with why', !!e && e.target === 'aapd' && e.patchable === false &&
    JSON.stringify(Object.keys(e.edits)) === '["gate","selfstart-call","selfstart-guard","screen","readystart"]' &&
    Object.keys(e.edits).every(function (k) { return e.edits[k] === 'other' && !!e.reasons[k]; }), r.out);

/* reasons */
ok('a reason: printable ASCII, dashes kept as -, whitespace one space', report.reason('a — b\n\tc é') === 'a - b c _');
ok('a reason: at most 160 bytes', report.reason(new Array(300).join('x')).length === 160);
ok('a line with an unknown result is not a report', report.parse('report:   {"target":"carplay","edits":{"variant":"maybe"}}') === null &&
    report.parse('report:   {not json}') === null && report.parse('known: yes') === null);

/* patchd: a status read leaves both targets' reports in the file */
var SOCK = path.join(dir, 'sock', 'patch.sock'), COMPONENT = path.join(dir, 'component.json');
fs.writeFileSync(COMPONENT, JSON.stringify({ id: 'waze-on-cluster', version: '9.8.7' }));
var ENV = Object.assign({}, process.env, {
    WOC_PATCH_SOCK: SOCK, WOC_PATCH_GROUP: '', WOC_STATE_DIR: path.join(dir, 'state'),
    WOC_CARPLAY: path.join(dir, 'carplay-nourl'), WOC_AAPD: path.join(dir, 'aapd-junk'), WOC_AAPD_CONF: path.join(dir, 'no-aapd.conf'),
    WOC_COMPONENT_JSON: COMPONENT, WOC_PRELOAD_DIR: path.join(dir, 'preload'),
    WOC_RECMGR_CONF: path.join(dir, 'no-recmgr'), WOC_RECMGR_AT_BOOT: path.join(dir, 'no-recmgr-at-boot.json'),
    WOC_PROC_STAT: path.join(dir, 'no-stat'), WOC_BOOT_ID: path.join(dir, 'no-boot-id'), WOC_MOUNT: path.join(dir, 'no-mount'),
    WOC_PROC_MOUNTS: path.join(dir, 'no-mounts'), WOC_CAPTURE_SOCK: path.join(dir, 'no-capture.sock'),
    WOC_DLT_RECEIVE: path.join(dir, 'no-dlt-receive'), WOC_DLT_RETRY_MS: '600000', WOC_REMOUNT_LOCK: path.join(dir, 'remount.lock'),
});
fs.mkdirSync(ENV.WOC_STATE_DIR);
fs.mkdirSync(path.join(dir, 'run'));
function sleep(ms) { return new Promise(function (res) { setTimeout(res, ms); }); }
function patchd(env) {
    var out = '', c = cp.spawn(process.execPath, [PATCHD], { env: env, stdio: ['ignore', 'pipe', 'pipe'] });
    c.stdout.on('data', function (d) { out += d; });
    c.stderr.on('data', function (d) { out += d; });
    return { c: c, out: function () { return out; } };
}
/* A status request; resolves once patchd answered it. */
function askStatus() {
    return new Promise(function (resolve, reject) {
        var sk = net.connect(SOCK), buf = '';
        sk.setEncoding('utf8');
        sk.on('connect', function () { sk.write('{"cmd":"status"}\n'); });
        sk.on('data', function (d) {
            buf += d;
            if (buf.split('\n').some(function (l) { try { return JSON.parse(l).ev === 'status'; } catch (err) { return false; } })) { sk.end(); resolve(); }
        });
        sk.on('error', reject);
        setTimeout(function () { reject(new Error('no status')); }, 20000);
    });
}
async function listening(p) { for (var t = 0; t < 10000 && p.out().indexOf('patchd listening') < 0; t += 50) await sleep(50); }

(async function () {
    var p = patchd(ENV);
    await listening(p);
    await askStatus();
    var f = report.FILE, text = fs.existsSync(f) ? fs.readFileSync(f, 'utf8') : '', j = null;
    try { j = JSON.parse(text); } catch (err) {}
    ok('patchd: the report file holds the tool, its version and both targets, aapd then carplay', !!j && j.tool === 'waze-on-cluster' && j.v === '9.8.7' &&
        j.targets.map(function (t) { return t.target; }).join() === 'aapd,carplay' && j.targets[1].edits.mapurl === 'skipped', text + p.out());
    ok('patchd: the file 0644 in a folder 0755', !!j && (fs.statSync(f).mode & 0o777) === 0o644 && (fs.statSync(path.dirname(f)).mode & 0o777) === 0o755);
    var ino = j && fs.statSync(f).ino;
    await askStatus();
    ok('patchd: an unchanged report is not written again', !!j && fs.statSync(f).ino === ino);
    fs.copyFileSync(path.join(dir, 'carplay'), path.join(dir, 'carplay-nourl'));
    await askStatus();
    try { j = JSON.parse(fs.readFileSync(f, 'utf8')); } catch (err) { j = null; }
    ok('patchd: a changed build is written again', !!j && j.targets[1].edits.mapurl === 'applied' && fs.statSync(f).ino !== ino);
    p.c.kill();
    await sleep(200);

    /* without component.json beside it: no report */
    fs.unlinkSync(f);
    var q = patchd(Object.assign({}, ENV, { WOC_COMPONENT_JSON: path.join(dir, 'no-component.json') }));
    await listening(q);
    await askStatus();
    ok('patchd: without the tool\'s version no report is written', !fs.existsSync(f));
    q.c.kill();

    process.stdout.write(fails ? '\n' + fails + ' check(s) failed\n' : '\nall checks passed\n');
    process.exit(fails ? 1 : 0);
})().catch(function (err) { process.stdout.write('FAIL ' + err.stack + '\n'); process.exit(1); });
