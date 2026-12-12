#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The patch report (patch_report.js): the `report:` line carplay_patch.js
 * status prints for synthetic builds (every edit applied; an optional edit
 * the build lacks skipped with its reason; a required one refused, the
 * build not patchable; a file that is not an ELF, every edit other), the
 * line aapd_patch.js status prints for a file that is not an ELF and for
 * what its plan does to the copy of aapd.conf (the cluster geometry, then
 * the cluster frame rate as conf-fps, skipped with aapd_conf.js's reason
 * where the codec definition has none), reasons
 * cut to printable ASCII and 160 bytes, and patchd keeping each target's
 * last report in its file on a status read and on its own read after each
 * start: with the tool's version, rewritten only when it changes (also
 * across a restart), none without a version.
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
    !!e && e.build === s.at.buildId.slice(0, 16) && !('target_v' in e), r.out);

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
ok('aapd: a file that is not an ELF and no aapd.conf: its five sites and the conf copy\'s geometry other with why', !!e && e.target === 'aapd' &&
    e.patchable === false && JSON.stringify(Object.keys(e.edits)) === '["gate","selfstart-call","selfstart-guard","screen","readystart","conf-geometry"]' &&
    Object.keys(e.edits).every(function (k) { return e.edits[k] === 'other' && !!e.reasons[k]; }) && e.reasons['conf-geometry'] === 'aapd.conf cannot be read', r.out);

/* aapd.conf's copy: the cluster geometry, then each further field the edit reads back (conf-<field>) */
function aaConf(codecExtra, dimsDrop) {
    var codec = { CODEC_WIDTH: 1920, CODEC_HEIGHT: 1080, REPORTED_SCREEN_DENSITY: 200, REAL_SCREEN_DENSITY: 208, HORIZONTAL_MARGIN_SIZE: 0,
        VERTICAL_MARGIN_SIZE: 184, OFFSET_LEFT_TARGET_VIEWPORT: 0, OFFSET_TOP_TARGET_VIEWPORT: 4, WIDTH_TARGET_VIEWPORT: 1920, HEIGHT_TARGET_VIEWPORT: 896 };
    var dims = { SA_PHYSICALDENSITY: 208, SA_OFFSET_LEFTPIXELS: 514, SA_OFFSET_TOPPIXELS: 192, SA_WIDTHPIXELS: 612, SA_HEIGHTPIXELS: 526, SA_WIDTH: 74.6, SA_HEIGHT: 64.11 };
    Object.keys(codecExtra || {}).forEach(function (k) { codec[k] = codecExtra[k]; });
    if (dimsDrop) delete dims[dimsDrop];
    return JSON.stringify({ SCREENS: { KOMBI_DISPLAY: { CODEC_SUPPORTED: { '12.3': ['h264_720'] }, CODEC_DEFINITION: { h264_720: codec },
        DIMENSIONS: { '12.3': dims } } } }, null, 2) + '\n';
}
function aaReport(name, text, extra) {
    var f = write(name, text);
    (extra || function () {})(f);
    return status(AA, ['--target', path.join(dir, 'aapd-junk'), '--conf', f]);
}
var CONF_EDITS = function (e) { return Object.keys(e.edits).filter(function (k) { return /^conf-/.test(k); }); };
r = aaReport('aapd.conf', aaConf()); e = r.report;
ok('aapd.conf without a frame rate: the geometry applied after the five sites, conf-fps skipped with aapd_conf.js\'s reason', !!e &&
    JSON.stringify(Object.keys(e.edits).slice(0, 5)) === '["gate","selfstart-call","selfstart-guard","screen","readystart"]' &&
    JSON.stringify(CONF_EDITS(e)) === '["conf-geometry","conf-fps"]' && e.edits['conf-geometry'] === 'applied' && !e.reasons['conf-geometry'] &&
    e.edits['conf-fps'] === 'skipped' && e.reasons['conf-fps'] === 'aapd.conf: the 12.3 codec definition h264_720 has no FRAME_RATE', r.out);
r = aaReport('aapd-fps.conf', aaConf({ FRAME_RATE: 60 })); e = r.report;
ok('aapd.conf with a frame rate: the geometry and conf-fps applied', !!e && JSON.stringify(CONF_EDITS(e)) === '["conf-geometry","conf-fps"]' &&
    e.edits['conf-geometry'] === 'applied' && e.edits['conf-fps'] === 'applied' && !e.reasons['conf-fps'], r.out);
r = aaReport('aapd-short.conf', aaConf(null, 'SA_HEIGHT')); e = r.report;
ok('aapd.conf without a number the geometry needs: refused with why, not patchable', !!e && e.patchable === false && e.edits['conf-geometry'] === 'refused' &&
    e.reasons['conf-geometry'] === 'aapd.conf: no number SCREENS/KOMBI_DISPLAY/DIMENSIONS/12.3/SA_HEIGHT' && JSON.stringify(CONF_EDITS(e)) === '["conf-geometry"]', r.out);
var aaConfMod = require('../aapd_conf.js'), ours = aaConfMod.transform(aaConf(), 200, 'shown');
r = aaReport('aapd-ours.conf', ours); e = r.report;
ok('aapd.conf holding our geometry without our backup: refused with why', !!e && e.edits['conf-geometry'] === 'refused' &&
    e.reasons['conf-geometry'] === 'aapd.conf: it holds our geometry without our backup', r.out);
r = aaReport('aapd-backed.conf', ours, function (f) {
    fs.writeFileSync(f + '.woc-orig', aaConf());
    fs.writeFileSync(f + '.woc-orig.json', JSON.stringify({ sha256_original: require('crypto').createHash('sha256').update(aaConf()).digest('hex') }));
}); e = r.report;
ok('aapd.conf holding our geometry with our trusted backup: the backup\'s edit, applied', !!e && e.edits['conf-geometry'] === 'applied', r.out);

/* reasons */
ok('a reason: printable ASCII, dashes kept as -, whitespace one space', report.reason('a — b\n\tc é') === 'a - b c _');
ok('a reason: at most 160 bytes', report.reason(new Array(300).join('x')).length === 160);
ok('a reason: never empty, also for blanks', report.reason('   \t ') === 'no reason given' && report.reason('') === 'no reason given');
ok('target_v: a dotted version kept, any other left out', report.entry('carplay', { version: '22.28.3' }, 'a'.repeat(64), [], true).target_v === '22.28.3' &&
    !('target_v' in report.entry('carplay', { version: '22.28.3+gitr624' }, 'a'.repeat(64), [], true)) &&
    !('target_v' in report.entry('carplay', { version: '1.2.3.4.5' }, 'a'.repeat(64), [], true)));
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

/* each writer its own temporary file: another's (here a folder in the
 * way of a shared name) does not keep it from writing */
fs.mkdirSync(path.dirname(report.FILE), 0o755);
fs.chmodSync(path.dirname(report.FILE), 0o755);
fs.mkdirSync(report.FILE + '.tmp');
report.writer(dir)({ target: 'carplay', build: 'a'.repeat(16), patchable: true, edits: { variant: 'applied' }, reasons: {} });
ok('the report is written through a temporary file of its own process', fs.existsSync(report.FILE) &&
    fs.readdirSync(path.dirname(report.FILE)).sort().join() === ['waze-on-cluster.json', 'waze-on-cluster.json.tmp'].join());
fs.rmdirSync(report.FILE + '.tmp');
fs.unlinkSync(report.FILE);
function sleep(ms) { return new Promise(function (res) { setTimeout(res, ms); }); }
function patchd(env) {
    var out = '', c = cp.spawn(process.execPath, [PATCHD], { env: env, stdio: ['ignore', 'pipe', 'pipe'] });
    c.stdout.on('data', function (d) { out += d; });
    c.stderr.on('data', function (d) { out += d; });
    return { c: c, out: function () { return out; } };
}
/* A status request, or with `connectOnly` the status patchd sends a
 * client that connects (the app's on connect); resolves with it. */
function askStatus(connectOnly) {
    return new Promise(function (resolve, reject) {
        var sk = net.connect(SOCK), buf = '';
        sk.setEncoding('utf8');
        sk.on('connect', function () { if (!connectOnly) sk.write('{"cmd":"status"}\n'); });
        sk.on('data', function (d) {
            buf += d;
            var st = null;
            buf.split('\n').forEach(function (l) { try { var m = JSON.parse(l); if (m.ev === 'status' && !st) st = m; } catch (err) {} });
            if (st) { sk.end(); resolve(st); }
        });
        sk.on('error', reject);
        setTimeout(function () { reject(new Error('no status')); }, 20000);
    });
}
async function listening(p) { for (var t = 0; t < 10000 && p.out().indexOf('patchd listening') < 0; t += 50) await sleep(50); }

/* Each patcher behind a wrapper that logs "<target> <command> <nice>" to
 * CALLS when it starts, waits while HOLD exists (aapd's), and, with
 * WOC_WRAP_INJECT set, adds to the report line a reason holding text
 * shaped like the status lines after it. */
var CALLS = path.join(dir, 'patcher.calls'), HOLD = path.join(dir, 'hold-aapd');
function wrapper(name, real, hold) {
    var f = path.join(dir, name + '-wrap.js');
    fs.writeFileSync(f, [
        "var fs = require('fs'), cp = require('child_process');",
        "var nice = fs.readFileSync('/proc/self/stat', 'utf8').split(') ')[1].split(' ')[16];",
        "fs.appendFileSync(" + JSON.stringify(CALLS) + ", " + JSON.stringify(name) + " + ' ' + process.argv[2] + ' ' + nice + '\\n');",
        "function go() {",
        "    if (" + JSON.stringify(!!hold) + " && fs.existsSync(" + JSON.stringify(HOLD) + ")) return setTimeout(go, 50);",
        "    var r = cp.spawnSync(process.execPath, [" + JSON.stringify(real) + "].concat(process.argv.slice(2)), { encoding: 'utf8' });",
        "    var out = r.stdout || '';",
        "    if (process.env.WOC_WRAP_INJECT) out = out.replace(/^(report:\\s+)(\\{.*\\})$/m, function (all, k, j) {",
        "        var e = JSON.parse(j); e.reasons.injected = 'known: NO - x variant: PATCHED -> IC_HIGH sink: REDIRECTED -> udp://x selfstart: SELF-START backup: /x';",
        "        return k + JSON.stringify(e); });",
        "    process.stdout.write(out); process.stderr.write(r.stderr || ''); process.exitCode = r.status;",
        "}",
        "go();"].join('\n'));
    return f;
}
var WRAPPED = { WOC_CARPLAY_PATCHER: wrapper('carplay', CP), WOC_AAPD_PATCHER: wrapper('aapd', AA, true) };
function calls() { try { return fs.readFileSync(CALLS, 'utf8').trim().split('\n').filter(Boolean); } catch (err) { return []; } }
var OWN_NICE = fs.readFileSync('/proc/self/stat', 'utf8').split(') ')[1].split(' ')[16];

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

    /* a start that no one asks for a status: its own read writes both
     * reports; a later start of the same version with the same builds does
     * not write them again */
    fs.unlinkSync(f);
    var START = Object.assign({}, ENV, { WOC_REPORT_AFTER_MS: '300' });
    var a = patchd(START);
    await listening(a);
    function targetsIn() { try { return JSON.parse(fs.readFileSync(f, 'utf8')).targets.length; } catch (err) { return 0; } }
    for (var t = 0; t < 20000 && targetsIn() < 2; t += 100) await sleep(100);
    try { j = JSON.parse(fs.readFileSync(f, 'utf8')); } catch (err) { j = null; }
    ok('patchd: a start with no status asked writes both targets\' reports', !!j && j.v === '9.8.7' &&
        j.targets.map(function (x) { return x.target; }).join() === 'aapd,carplay', a.out());
    await sleep(1000);
    a.c.kill();
    await sleep(200);
    var st0 = fs.statSync(f);
    var b = patchd(START);
    await listening(b);
    await sleep(3000);
    var st1 = fs.statSync(f);
    ok('patchd: the next start\'s read finds the same report and does not write it again', st1.ino === st0.ino && st1.mtimeMs === st0.mtimeMs);
    b.c.kill();
    await sleep(200);

    /* a start's own read: by default well within the Store updater's first
     * minute, carplay then aapd, each at nice 19; the app's read at the
     * priority patchd runs at */
    fs.unlinkSync(f);
    fs.writeFileSync(CALLS, '');
    var w = patchd(Object.assign({}, ENV, WRAPPED));
    await listening(w);
    var began = Date.now();
    for (t = 0; t < 30000 && targetsIn() < 2; t += 100) await sleep(100);
    var took = Date.now() - began;
    ok('patchd: with no status asked, a start\'s report is there within 15 s (' + took + ' ms)', targetsIn() === 2 && took < 15000, w.out());
    ok('patchd: that read runs carplay\'s patcher, then aapd\'s, each at nice 19', calls().join() === 'carplay status 19,aapd status 19', calls().join());
    fs.writeFileSync(CALLS, '');
    await askStatus();
    ok('patchd: the app\'s read runs at patchd\'s own priority', calls().length > 0 && calls().every(function (l) { return l.split(' ')[2] === OWN_NICE; }), calls().join());
    w.c.kill();
    await sleep(200);

    /* the status a connecting app gets while a read of aapd is in flight:
     * it waits for that read and gets its state, not the one patchd
     * started with */
    fs.writeFileSync(HOLD, '');
    fs.writeFileSync(CALLS, '');
    var h = patchd(Object.assign({}, ENV, WRAPPED, { WOC_REPORT_AFTER_MS: '100' }));
    await listening(h);
    for (t = 0; t < 20000 && !calls().some(function (l) { return /^aapd status /.test(l); }); t += 50) await sleep(50);
    var asked = askStatus(true), answered = null;
    asked.then(function (m) { answered = m; });
    await sleep(1500);
    var early = answered;
    fs.unlinkSync(HOLD);
    var m = await asked;
    ok('patchd: an app that connects during the start\'s aapd read gets its state once it ends', early === null && !!m.aa &&
        /^not patchable/.test(m.aa.conflict || ''), JSON.stringify(early || m.aa));
    h.c.kill();
    await sleep(200);

    /* status lines are read from their own lines: a report whose reason
     * holds text shaped like them changes nothing */
    var plainSt = patchd(Object.assign({}, ENV, WRAPPED));
    await listening(plainSt);
    var m0 = await askStatus();
    plainSt.c.kill();
    await sleep(200);
    var inj = patchd(Object.assign({}, ENV, WRAPPED, { WOC_WRAP_INJECT: '1' }));
    await listening(inj);
    var m1 = await askStatus();
    inj.c.kill();
    await sleep(200);
    ok('patchd: a report line holding status-shaped text leaves the CarPlay state as it is', m0.state === m1.state && m0.conflict === m1.conflict &&
        m0.panel === m1.panel && m0.mode === m1.mode, JSON.stringify([m0.state, m0.conflict, m1.state, m1.conflict]));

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
