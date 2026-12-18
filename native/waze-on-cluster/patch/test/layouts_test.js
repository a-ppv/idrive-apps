#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* layouts.js and layout_claims.js on fake trees: every state of
 * uninstall/PROOF.md's tables (an app installed, mid-update with its
 * registry entry and source/ gone and the lock live, its record in
 * state.json after an interrupted update or reinstall, uninstalled, a
 * leftover home; a tool installed, its .partial/.old/current.* markers,
 * uninstalled, a folder without current), the storage gate, the two checks
 * 30 s apart before a drop, keyed by id across a new uid; the compile
 * (validation, dedupe, order, the 2000 limit keeping incumbents, refusals);
 * the catalogue written only when its content changes; the pending line;
 * the claims (the right uid, a wrong one, root for a tool, a stale or used
 * code, a hard link). */
'use strict';
var fs = require('fs');
var path = require('path');
var tmp = require('./tmp.js');
var L = require('../layouts.js');
var C = require('../layout_claims.js');

var passed = 0, total = 0;
function ok(name, cond, detail) {
    total++;
    if (cond) passed++;
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (cond || detail === undefined ? '' : ' (' + detail + ')') + '\n');
}

function mkdirp(d) { fs.mkdirSync(d, { recursive: true }); }
function write(f, text) { mkdirp(path.dirname(f)); fs.writeFileSync(f, typeof text === 'string' ? text : JSON.stringify(text)); }
function rmrf(p) { try { fs.rmSync(p, { recursive: true, force: true }); } catch (e) {} }

var WIDE = { name: 'wide', w: 1632, h: 720, safe: { w: 1000, h: 560, x: 316, y: 80 } };
var ROUND = { name: 'round', w: 800, h: 600, safe: { w: 600, h: 500, x: 100, y: 50 } };

/* A fake unit: /var/opt with public mounted, the registry, the deploy tool. */
function Unit() {
    var root = tmp.dir();
    this.root = root;
    this.varopt = path.join(root, 'var', 'opt');
    this.pub = path.join(this.varopt, 'public');
    this.reg = path.join(this.pub, 'oap', 'oap_12201', 'data', 'apps');
    this.deploy = path.join(this.varopt, 'mgu-deploy');
    this.mounts = path.join(root, 'mounts');
    this.bootId = path.join(root, 'boot_id');
    this.run = path.join(root, 'run');
    this.wocRoot = path.join(root, 'woc');
    mkdirp(this.reg);
    mkdirp(this.deploy);
    mkdirp(this.run);
    mkdirp(this.wocRoot);
    write(this.bootId, 'boot-1\n');
    this.mount(true);
    this.state({ apps: {} });
    this.t = 0;
    this.lines = [];
    this.alivePids = {};
}
Unit.prototype.mount = function (on) {
    write(this.mounts, on ? 'none ' + this.pub + ' ecryptfs rw 0 0\n' : '/dev/root / ext4 rw 0 0\n');
};
Unit.prototype.state = function (s) { write(path.join(this.deploy, 'state.json'), s); };
Unit.prototype.lock = function (pid) {
    if (pid === null) rmrf(path.join(this.deploy, 'lock'));
    else { write(path.join(this.deploy, 'lock'), pid + ' boot-1\n'); this.alivePids[pid] = true; }
};
Unit.prototype.app = function (id, uid, layouts) {
    write(path.join(this.reg, id + '.json'), { appId: id, userId: uid });
    var src = path.join(this.pub, 'oap', 'oap_' + uid, 'source');
    write(path.join(src, 'package.json'), { name: id, version: '1.0.0' });
    if (layouts) write(path.join(src, L.FILE_NAME), { version: 1, layouts: layouts });
};
Unit.prototype.tool = function (id, v, layouts) {
    var vd = path.join(this.varopt, id, 'versions', v);
    write(path.join(vd, 'component.json'), { id: id, version: v });
    if (layouts) write(path.join(vd, L.FILE_NAME), { version: 1, layouts: layouts });
    rmrf(path.join(this.varopt, id, 'current'));
    fs.symlinkSync(path.join('versions', v), path.join(this.varopt, id, 'current'));
};
Unit.prototype.layouts = function (extra) {
    var self = this;
    return new L.Layouts(Object.assign({
        paths: { varopt: this.varopt, public: this.pub, deploy: this.deploy, mounts: this.mounts, bootId: this.bootId,
            root: this.wocRoot, run: this.run },
        log: function (l) { self.lines.push(l); },
        now: function () { return self.t; },
        alive: function (pid) { return !!self.alivePids[pid]; }
    }, extra || {}));
};
Unit.prototype.catalogue = function () { try { return fs.readFileSync(path.join(this.wocRoot, 'layouts'), 'utf8'); } catch (e) { return null; } };
Unit.prototype.ids = function () { return L.readCatalogue(this.catalogue()).ids; };

/* ---- validation and compile ---- */
ok('validate: a good layout', L.validate('my_app', WIDE) === null);
ok('validate: odd w, a safe area outside, too small, a bad name, the reserved owner',
   L.validate('a', { name: 'x', w: 101, h: 100, safe: { w: 8, h: 16, x: 0, y: 0 } }) &&
   L.validate('a', { name: 'x', w: 100, h: 100, safe: { w: 8, h: 16, x: 96, y: 0 } }) &&
   L.validate('a', { name: 'x', w: 100, h: 100, safe: { w: 6, h: 16, x: 0, y: 0 } }) &&
   L.validate('a', { name: 'X', w: 100, h: 100, safe: { w: 8, h: 16, x: 0, y: 0 } }) &&
   L.validate('woc', { name: 'x', w: 100, h: 100, safe: { w: 8, h: 16, x: 0, y: 0 } }) &&
   L.validate('a', { name: 'x', w: 1922, h: 100, safe: { w: 8, h: 16, x: 0, y: 0 } }));
var pf = L.parseFile('a', JSON.stringify({ version: 1, layouts: [WIDE, WIDE, { name: 'bad' }] }));
ok('a file: one taken, a name twice and a bad one refused with reasons',
   pf.layouts.length === 1 && pf.refusals.length === 2 && pf.refusals[0].reason === 'declared twice');
ok('a file that is not version 1 refused whole', L.parseFile('a', '{"layouts":[]}').refusals.length === 1);

var c = L.compile({
    zeta: { declared: [WIDE], runtime: [] },
    alpha: { declared: [Object.assign({}, WIDE, { name: 'same' }), ROUND], runtime: [Object.assign({}, ROUND, { name: 'wide2' })] }
}, []);
ok('compile: identical geometry shares an area; areas by their first id, each area\'s ids sorted',
   c.keys.length === 2 && c.ids.join(',') === 'alpha/round,alpha/wide2,alpha/same,zeta/wide', c.ids.join(','));
var r2 = L.compile({ a: { declared: [WIDE], runtime: [WIDE] } }, []);
ok('compile: a runtime layout of a declared name refused', r2.ids.length === 1 && r2.refusals[0].id === 'a/wide');
function many(prefix, n, from) {
    var out = [];
    for (var i = 0; i < n; i++) out.push({ name: prefix + i, w: 64 + 2 * (from + i), h: 32, safe: { w: 8, h: 16, x: 0, y: 0 } });
    return out;
}
var full = L.compile({ b: { declared: many('l', 5, 0), runtime: [] } }, [], 3);
ok('compile: past the limit the rest refused, with the reason', full.keys.length === 3 && full.refusals.length === 2 &&
   /at most 5 layouts/.test(full.refusals[0].reason), JSON.stringify(full.refusals));
var inc = L.compile({ a: { declared: many('x', 2, 100), runtime: [] }, b: { declared: many('l', 3, 0), runtime: [] } },
    full.keys, 3);
ok('compile: the incumbents kept, a newcomer sorted before them refused',
   inc.ids.join(',') === 'b/l0,b/l1,b/l2' && inc.refusals.length === 2 && inc.refusals[0].id === 'a/x0', inc.ids.join(','));
var real = L.compile({ b: { declared: many('l', 2000, 0).map(function (l, i) { l.w = 64 + 2 * (i % 929); l.h = 32 + 2 * Math.floor(i / 929); return l; }), runtime: [] } }, []);
ok('compile: 2000 distinct layouts: 1998 kept beside the two built-ins', real.keys.length === 1998 && real.refusals.length === 2);

/* ---- the lifecycle ---- */
var u = new Unit();
u.app('com.ex.wide', 20001, [WIDE]);
u.tool('cluster-ex', '1.0.0', [ROUND]);
mkdirp(path.join(u.varopt, 'iteriodev-carkey'));
var lay = u.layouts();
lay.check();
ok('installed app and tool: their layouts in the catalogue', u.ids().join(',') === 'cluster-ex/round,com.ex.wide/wide', u.ids());
var cat1 = u.catalogue();
ok('the catalogue: woclayouts 1, gen, layout lines, end; readable by carplay', /^woclayouts 1\ngen [0-9a-f]{16}\nlayout cluster-ex\/round 800 600 600 500 100 50\nlayout com.ex.wide\/wide 1632 720 1000 560 316 80\nend\n$/.test(cat1) &&
   (fs.statSync(path.join(u.wocRoot, 'layouts')).mode & 0o777) === 0o644, cat1);
var m1 = fs.statSync(path.join(u.wocRoot, 'layouts')).mtimeMs, ino1 = fs.statSync(path.join(u.wocRoot, 'layouts')).ino;
var s1 = fs.statSync(path.join(u.wocRoot, 'layout-owners.json')).ino;
lay.check();
ok('a check that changes nothing writes nothing (no flash write)', fs.statSync(path.join(u.wocRoot, 'layouts')).ino === ino1 &&
   fs.statSync(path.join(u.wocRoot, 'layouts')).mtimeMs === m1 && fs.statSync(path.join(u.wocRoot, 'layout-owners.json')).ino === s1);

/* state 2a: update in MainApp: entry and source/ gone, lock live */
var src = path.join(u.pub, 'oap', 'oap_20001', 'source');
rmrf(src);
rmrf(path.join(u.reg, 'com.ex.wide.json'));
u.lock(4242);
u.state({ apps: { 'com.ex.wide': { uid: 20001, version: '1.0.0' } }, inflight: { id: 'com.ex.wide', version: '1.1.0' } });
u.t += 60000;
ok('mid-update, the lock live: nothing decided', lay.check() === false && u.ids().length === 2);
u.t += 60000;
lay.check();
ok('still: kept', u.ids().length === 2);
/* power cut during it: the lock stale (another boot), inflight kept */
write(path.join(u.deploy, 'lock'), '4242 boot-0\n');
u.t += 60000;
lay.check();
u.t += 60000;
lay.check();
ok('interrupted update (stale lock, inflight): kept from patchd\'s own copy', u.ids().indexOf('com.ex.wide/wide') >= 0);
/* 2e: power cut during a reinstall: apps gone, data_stash kept */
u.state({ apps: {}, data_stash: { 'com.ex.wide': { home: 'x' } } });
u.t += 60000; lay.check(); u.t += 60000; lay.check();
ok('interrupted reinstall (data_stash): kept', u.ids().indexOf('com.ex.wide/wide') >= 0);
u.state({ apps: {}, data_stash: { 'com.ex.wide': { drop: true } } });
u.t += 1000;
lay.check();
ok('data_stash marked drop, first check: not dropped yet', u.ids().indexOf('com.ex.wide/wide') >= 0);
/* the app back under a new uid: keyed by id */
u.app('com.ex.wide', 20007, [WIDE]);
u.state({ apps: { 'com.ex.wide': { uid: 20007 } } });
u.t += 40000;
lay.check();
ok('back under a new uid: kept (by id), nothing dropped', u.ids().indexOf('com.ex.wide/wide') >= 0 && !lay.goneAt['com.ex.wide']);

/* state 7: a leftover home names the app, no entry */
rmrf(path.join(u.reg, 'com.ex.wide.json'));
u.state({ apps: {} });
u.t += 1000;
lay.check();
ok('a leftover home does not count as installed: gone at the first check, kept until confirmed',
   u.ids().indexOf('com.ex.wide/wide') >= 0 && lay.goneAt['com.ex.wide'] !== undefined);
u.t += 10000;
lay.check();
ok('gone again 10 s later: still kept', u.ids().indexOf('com.ex.wide/wide') >= 0);
u.lock(5151);
u.t += 30000;
lay.check();
ok('a live lock between: the confirmation starts over', lay.goneAt['com.ex.wide'] === undefined && u.ids().indexOf('com.ex.wide/wide') >= 0);
u.lock(null);
u.t += 1000; lay.check();
u.t += 30000; lay.check();
ok('uninstalled (4): dropped after two checks 30 s apart with the lock free', u.ids().join(',') === 'cluster-ex/round', u.ids());
ok('the drop logged', u.lines.some(function (l) { return /com.ex.wide was removed/.test(l); }));

/* a registry entry that does not parse: undecided, kept */
u.app('com.ex.bad', 20010, [Object.assign({}, WIDE, { name: 'b' })]);
lay.check();
write(path.join(u.reg, 'com.ex.bad.json'), '{"userId":');
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('a registry entry that does not parse: kept', u.ids().indexOf('com.ex.bad/b') >= 0);

/* tools: markers */
var troot = path.join(u.varopt, 'cluster-ex');
fs.renameSync(path.join(troot, 'versions', '1.0.0'), path.join(troot, 'versions', '1.0.0.old-77'));
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('a tool with its version folder .old- (current dangling): kept', u.ids().indexOf('cluster-ex/round') >= 0);
fs.renameSync(path.join(troot, 'versions', '1.0.0.old-77'), path.join(troot, 'versions', '1.0.0.partial-78'));
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('.partial-: kept', u.ids().indexOf('cluster-ex/round') >= 0);
rmrf(path.join(troot, 'versions'));
fs.symlinkSync('versions/1.1.0', path.join(troot, 'current.new'));
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('current.new: kept', u.ids().indexOf('cluster-ex/round') >= 0);
rmrf(path.join(troot, 'current.new'));
write(path.join(troot, 'current.legacy-9', 'component.json'), { id: 'cluster-ex' });
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('current.legacy-: kept', u.ids().indexOf('cluster-ex/round') >= 0);
u.tool('cluster-ex', '1.1.0', [ROUND, Object.assign({}, ROUND, { name: 'tall', h: 720 })]);
rmrf(path.join(troot, 'current.legacy-9'));
lay.check();
ok('a tool\'s update: its new version\'s layouts', u.ids().indexOf('cluster-ex/tall') >= 0);
rmrf(troot);
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('a tool uninstalled (its folder gone): dropped', u.ids().indexOf('cluster-ex/round') < 0 && u.ids().indexOf('cluster-ex/tall') < 0);
ok('a folder of /var/opt without current is no tool', lay.owners['iteriodev-carkey'] === undefined);

/* the storage gate */
u.app('com.ex.two', 20011, [ROUND]);
lay.check();
u.mount(false);
rmrf(path.join(u.reg, 'com.ex.two.json'));
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('/var/opt/public not mounted: nothing decided, kept', u.ids().indexOf('com.ex.two/round') >= 0 &&
   u.lines.some(function (l) { return /waiting for/.test(l); }));
u.mount(true);
u.state('{"apps":');
u.t += 1000; lay.check(); u.t += 40000; lay.check();
ok('state.json that does not parse: nothing decided', u.ids().indexOf('com.ex.two/round') >= 0);

/* patchd's copy survives a restart: the store */
u.state({ apps: { 'com.ex.two': {} } });
var again = u.layouts();
ok('a new patchd reads its owners back', again.owners['com.ex.two'] && again.owners['com.ex.two'].declared[0].name === 'round');

/* runtime layouts */
u.app('com.ex.rt', 20012);
lay.check();
ok('runtime: taken for an installed app', lay.setRuntime('com.ex.rt', 'app', [WIDE]) === null && u.ids().indexOf('com.ex.rt/wide') >= 0);
ok('runtime: a bad layout refused whole', /w must be/.test(lay.setRuntime('com.ex.rt', 'app', [{ name: 'x', w: 3, h: 3, safe: {} }])) &&
   u.ids().indexOf('com.ex.rt/wide') >= 0);
ok('runtime: cleared', lay.setRuntime('com.ex.rt', 'app', []) === null && u.ids().indexOf('com.ex.rt/wide') < 0);

/* pending */
lay.setRuntime('com.ex.rt', 'app', [WIDE]);
write(path.join(u.run, 'carplay.session'), 'woclayoutsession 1\ngen builtin\narea 0 1088 480 0 0 8 368 534 72 woc/map\narea 1 1920 720 0 0 1920 720 0 0 woc/panel\nend\n');
var li = lay.list(true);
ok('pending: a CarPlay session without a layout of the catalogue', li.pending && li.waiting_for_connection.indexOf('com.ex.rt/wide') >= 0);
ok('not pending with no phone', !lay.list(false).pending);
var gen = L.readCatalogue(u.catalogue()).gen;
var areas = 'area 0 1088 480 0 0 8 368 534 72 woc/map\narea 1 1920 720 0 0 1920 720 0 0 woc/panel\n';
var n = 2;
L.readCatalogue(u.catalogue()).ids.forEach(function (id) { areas += 'area ' + (n++) + ' 64 32 0 0 8 16 0 0 ' + id + '\n'; });
write(path.join(u.run, 'carplay.session'), 'woclayoutsession 1\ngen ' + gen + '\n' + areas + 'end\n');
ok('not pending once the session has the catalogue', !lay.list(true).pending);
write(path.join(u.run, 'carplay.session'), 'woclayoutsession 1\noff gate closed\nend\n');
ok('not pending when the session declares no areas (an older render)', !lay.list(true).pending);
lay.stop();
again.stop();

/* the catalogue goes when nothing is left */
var u2 = new Unit();
u2.app('a.b', 20020, [WIDE]);
var l2 = u2.layouts();
l2.check();
rmrf(path.join(u2.reg, 'a.b.json'));
u2.t += 1000; l2.check(); u2.t += 40000; l2.check();
ok('no layout left: no catalogue file (built-ins only)', u2.catalogue() === null);
l2.stop();

/* ---- claims ---- */
var cdir = tmp.dir(), t = 0, me = process.getuid();
var owners = { 'my.app': { kind: 'app', uid: me }, 'other.app': { kind: 'app', uid: me + 1 }, 'a-tool': { kind: 'tool', uid: 0 } };
var cl = new C.Claims({ dir: cdir, now: function () { return t; }, owner: function (o) { return owners[o] || null; } });
var a = cl.ask('my.app', { cmd: 'layout-set', layouts: [WIDE] });
ok('a code: 32 hex, its file in the claims folder', /^[0-9a-f]{32}$/.test(a.code) && a.path === path.join(cdir, a.code));
fs.writeFileSync(a.path, '');
var res = cl.redeem(a.code);
ok('the owner\'s uid: taken, the file gone', res.owner === 'my.app' && res.what.layouts.length === 1 && !fs.existsSync(a.path));
ok('the same code again: refused (one time)', /no such code/.test(cl.redeem(a.code).reason));
var b = cl.ask('other.app', {});
fs.writeFileSync(b.path, '');
ok('another uid\'s claim: refused, the file gone', /belongs to uid/.test(cl.redeem(b.code).reason) && !fs.existsSync(b.path));
var tc = cl.ask('a-tool', {});
fs.writeFileSync(tc.path, '');
ok(me === 0 ? 'root for a tool: taken' : 'a tool needs uid 0: refused for this uid', me === 0 ? !cl.redeem(tc.code).reason : /belongs to uid/.test(cl.redeem(tc.code).reason));
var st = cl.ask('my.app', {});
fs.writeFileSync(st.path, '');
t += C.TTL_MS + 1;
cl.ask('my.app', {});
ok('a stale code: refused', /no such code|stale/.test(cl.redeem(st.code).reason) && !fs.existsSync(st.path));
var h = cl.ask('my.app', {});
var other = path.join(tmp.dir(), 'x');
fs.writeFileSync(other, '');
fs.linkSync(other, h.path);
ok('a hard link to another file: refused', /plain file of its own/.test(cl.redeem(h.code).reason));
var nf = cl.ask('my.app', {});
ok('no file: refused', /no claim file/.test(cl.redeem(nf.code).reason));
var gone = cl.ask('gone.app', {});
fs.writeFileSync(gone.path, '');
ok('an owner not installed: refused', /not installed/.test(cl.redeem(gone.code).reason));
ok('the last outcome kept for Save logs', cl.last && cl.last.ok === false && cl.last.owner === 'gone.app');

process.stdout.write(passed + '/' + total + ' passed\n');
process.exit(passed === total ? 0 : 1);
