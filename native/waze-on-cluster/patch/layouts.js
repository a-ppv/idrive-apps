// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* layouts.js — patchd's catalogue of cluster map layouts (README.md "Map
 * layouts"): what every installed app and tool declares in its
 * cluster-map-layouts.json, and what apps register at runtime over
 * patch.sock, compiled into /var/opt/waze-on-cluster/layouts for carplay's
 * preload (libwocpatch.so) to hand the phone at its next connection.
 *
 * Owners. A component counts as installed as the Store's own status does:
 *   - an app <id>: its registry entry oap_12201/data/apps/<id>.json parses
 *     with a numeric userId U, and /var/opt/public/oap/oap_U/source/
 *     package.json has name <id>; its layouts from cluster-map-layouts.json
 *     beside that package.json;
 *   - a tool <id>: /var/opt/<id>/current/component.json parses with id
 *     <id>; its layouts from /var/opt/<id>/current/cluster-map-layouts.json.
 * Each installed owner's layouts are copied into the owners file (STORE,
 * on flash, written only when they change), so an owner whose package is
 * out of reach for a while (MainApp removes source/ during an update; a
 * tool's current folder changes with each version) keeps them. Owners are
 * keyed by id, never by uid (an app's uid may change across a reinstall).
 *
 * When an owner that has layouts is not installed, it keeps them while the
 * deploy tool expects it back:
 *   - an app: /var/opt/mgu-deploy/state.json has apps[id], held[id],
 *     inflight.id === id, or data_stash[id] not marked drop; or its
 *     registry entry exists but does not parse;
 *   - a tool: /var/opt/<id> holds what a cut-short install leaves:
 *     current.new, current.switch, current.legacy-*, versions/*.partial-*
 *     or versions/*.old-*.
 * Otherwise it is gone, and its layouts (declared and runtime) are dropped
 * only once two checks at least CONFIRM_MS apart both found it gone.
 *
 * Nothing is decided (no owner added, refreshed or dropped) while:
 * /var/opt/public is not an ecryptfs mount or the registry folder is
 * missing; the deploy tool's lock is live (its pid alive in this boot);
 * state.json exists and does not parse. A check skipped for the lock also
 * starts any drop's confirmation over.
 *
 * Checks run at start, on events (fs.watch, not recursive, of the registry
 * folder, /var/opt and /var/opt/mgu-deploy; DEBOUNCE_MS), RETRY_MS after a
 * check that could not decide or found an owner gone, and every POLL_MS.
 *
 * Compile: each layout <owner>/<name>, w x h at (0,0) of the 1920x720
 * stream, its safe area inside it (validate()); layouts of the same
 * w, h and safe area share one area of the phone's stream. At most
 * MAX_DISTINCT distinct areas besides the two built-ins: the areas of the
 * catalogue written last (incumbents) are kept, then the others in id
 * order; the rest are refused, with the reason in list(). The file lists
 * the areas in order of their first owner's layout id, each area's layouts
 * by id:
 *   woclayouts 1
 *   gen <16 hex: sha256 of the layout lines>
 *   layout <id> <w> <h> <safe w> <safe h> <safe x> <safe y>
 *   end
 * written atomically and only when its content changes; with no layout at
 * all there is no file (built-ins only).
 *
 * Node 8. No dependencies. */
var fs = require('fs');
var path = require('path');
var crypto = require('crypto');

var FILE_NAME = 'cluster-map-layouts.json';
var REGISTRY = 'oap/oap_12201/data/apps';
var STREAM_W = 1920, STREAM_H = 720;
var MAX_DISTINCT = 1998;   /* 2000 areas in the phone's session, woc/map and woc/panel included */
var MAX_PER_OWNER = 2000;
var NAME_RE = /^[a-z0-9][a-z0-9_-]{0,31}$/;
var OWNER_RE = /^[a-z0-9][a-z0-9._-]{0,63}$/;
var RESERVED_OWNER = 'woc';
var DEBOUNCE_MS = 2000;
var CONFIRM_MS = 30000;
var RETRY_MS = 30000;
var POLL_MS = 12 * 60 * 1000;

function readText(f) { try { return fs.readFileSync(f, 'utf8'); } catch (e) { return null; } }
function readJson(f) {
    var t = readText(f);
    if (t === null) return { missing: true };
    try { return { value: JSON.parse(t) }; } catch (e) { return { bad: true }; }
}
function list(d) { try { return fs.readdirSync(d); } catch (e) { return null; } }
function isDir(d) { try { return fs.statSync(d).isDirectory(); } catch (e) { return false; } }
function exists(p) { try { fs.lstatSync(p); return true; } catch (e) { return false; } }

/* One layout of owner as a component declares it: { name, w, h, safe: { w,
 * h, x, y } }. Null when it is one, else why not. */
function validate(owner, l) {
    if (!l || typeof l !== 'object') return 'not an object';
    if (typeof l.name !== 'string' || !NAME_RE.test(l.name)) return 'name must match ' + NAME_RE.source;
    if (!OWNER_RE.test(owner)) return 'owner ' + owner + ' is not a component id';
    if (owner === RESERVED_OWNER) return 'woc/ is reserved for the built-in layouts';
    function whole(v) { return typeof v === 'number' && v === Math.floor(v) && isFinite(v); }
    if (!whole(l.w) || !whole(l.h) || l.w < 64 || l.w > STREAM_W || l.h < 32 || l.h > STREAM_H || l.w % 2 || l.h % 2)
        return 'w must be an even 64-1920 and h an even 32-720';
    var s = l.safe;
    if (!s || !whole(s.w) || !whole(s.h) || !whole(s.x) || !whole(s.y)) return 'safe must have whole w, h, x and y';
    if (s.w < 8 || s.h < 16 || s.x < 0 || s.y < 0 || s.x + s.w > l.w || s.y + s.h > l.h)
        return 'safe must lie inside the layout and be at least 8x16';
    return null;
}

/* A component's cluster-map-layouts.json text: { layouts: [...] } (valid
 * ones only, each as validate() takes it) and refusals [{ id, reason }]. */
function parseFile(owner, text) {
    var out = { layouts: [], refusals: [] };
    var j;
    try { j = JSON.parse(text); } catch (e) { out.refusals.push({ id: owner + '/*', reason: FILE_NAME + ' is not JSON' }); return out; }
    if (!j || j.version !== 1 || !Array.isArray(j.layouts)) {
        out.refusals.push({ id: owner + '/*', reason: FILE_NAME + ' must be {"version":1,"layouts":[...]}' });
        return out;
    }
    take(owner, j.layouts, out);
    return out;
}

/* layouts into out.layouts, each one checked; a name given twice is refused. */
function take(owner, layouts, out) {
    var seen = {};
    layouts.forEach(function (l, i) {
        if (i >= MAX_PER_OWNER) {
            if (i === MAX_PER_OWNER) out.refusals.push({ id: owner + '/*', reason: 'more than ' + MAX_PER_OWNER + ' layouts' });
            return;
        }
        var why = validate(owner, l);
        var id = owner + '/' + (l && typeof l.name === 'string' ? l.name : '?');
        if (!why && seen[l.name]) why = 'declared twice';
        if (why) { out.refusals.push({ id: id, reason: why }); return; }
        seen[l.name] = true;
        out.layouts.push({ name: l.name, w: l.w, h: l.h, safe: { w: l.safe.w, h: l.safe.h, x: l.safe.x, y: l.safe.y } });
    });
}

function geomKey(l) { return [l.w, l.h, l.safe.w, l.safe.h, l.safe.x, l.safe.y].join(' '); }

/* owners { id: { declared: [...], runtime: [...] } } into the catalogue:
 * { lines: ['layout ...'], ids: [...], keys: [geometry keys kept],
 * refusals: [{ id, reason }] }. incumbents: geometry keys of the catalogue
 * written last. */
function compile(owners, incumbents, maxDistinct) {
    var max = maxDistinct === undefined ? MAX_DISTINCT : maxDistinct;
    var all = [], refusals = [];
    Object.keys(owners).sort().forEach(function (o) {
        var rec = owners[o], names = {};
        (rec.declared || []).forEach(function (l) { names[l.name] = true; all.push({ id: o + '/' + l.name, l: l }); });
        (rec.runtime || []).forEach(function (l) {
            if (names[l.name]) { refusals.push({ id: o + '/' + l.name, reason: 'also in its ' + FILE_NAME }); return; }
            all.push({ id: o + '/' + l.name, l: l });
        });
    });
    var groups = {};
    all.forEach(function (e) {
        var k = geomKey(e.l);
        (groups[k] = groups[k] || { key: k, ids: [], l: e.l }).ids.push(e.id);
    });
    var gl = Object.keys(groups).map(function (k) { var g = groups[k]; g.ids.sort(); return g; });
    gl.sort(function (a, b) { return a.ids[0] < b.ids[0] ? -1 : a.ids[0] > b.ids[0] ? 1 : 0; });
    var inc = {};
    (incumbents || []).forEach(function (k) { inc[k] = true; });
    var kept = {}, n = 0;
    gl.forEach(function (g) { if (inc[g.key] && n < max) { kept[g.key] = true; n++; } });
    gl.forEach(function (g) {
        if (kept[g.key]) return;
        if (n < max) { kept[g.key] = true; n++; return; }
        g.ids.forEach(function (id) {
            refusals.push({ id: id, reason: 'the phone takes at most ' + (max + 2) + ' layouts: installed after the catalogue was full' });
        });
    });
    var lines = [], ids = [], keys = [];
    gl.forEach(function (g) {
        if (!kept[g.key]) return;
        keys.push(g.key);
        g.ids.forEach(function (id) { ids.push(id); lines.push('layout ' + id + ' ' + g.key); });
    });
    refusals.sort(function (a, b) { return a.id < b.id ? -1 : a.id > b.id ? 1 : 0; });
    return { lines: lines, ids: ids, keys: keys, refusals: refusals };
}

/* The catalogue file's text for lines, and its gen; null with no layout. */
function catalogueText(lines) {
    if (!lines.length) return null;
    var body = lines.join('\n') + '\n';
    var gen = crypto.createHash('sha256').update(body).digest('hex').slice(0, 16);
    return { gen: gen, text: 'woclayouts 1\ngen ' + gen + '\n' + body + 'end\n' };
}

/* The catalogue file's geometry keys and gen (for incumbents and pending). */
function readCatalogue(text) {
    var out = { gen: null, keys: [], ids: [] };
    if (!text || text.split('\n')[0] !== 'woclayouts 1') return out;
    var seen = {};
    text.split('\n').forEach(function (line) {
        var m = /^gen ([0-9a-f]{16})$/.exec(line);
        if (m) out.gen = m[1];
        var p = line.split(' ');
        if (p[0] === 'layout' && p.length === 8) {
            out.ids.push(p[1]);
            var k = p.slice(2).join(' ');
            if (!seen[k]) { seen[k] = true; out.keys.push(k); }
        }
    });
    return out;
}

/* carplay.session's text: { declared, gen, off, ids } (phase 2's preload
 * writes it; SPEC "Session state"). */
function readSession(text) {
    var s = { exists: text !== null, declared: false, gen: null, off: null, ids: [] };
    if (!text || text.split('\n')[0] !== 'woclayoutsession 1') return s;
    text.split('\n').forEach(function (line) {
        var p = line.split(' ');
        if (p[0] === 'gen') s.gen = p[1] || null;
        else if (p[0] === 'off') s.off = p.slice(1).join(' ') || 'off';
        else if (p[0] === 'area' && p.length >= 11) {
            s.declared = true;
            p[10].split(',').forEach(function (id) { if (id) s.ids.push(id); });
        }
    });
    return s;
}

/* Paths, each overridable for the tests. */
function paths(o) {
    o = o || {};
    var varopt = o.varopt || '/var/opt';
    var pub = o.public || path.join(varopt, 'public');
    var deploy = o.deploy || path.join(varopt, 'mgu-deploy');
    var root = o.root || path.join(varopt, 'waze-on-cluster');
    var run = o.run || '/run/waze-on-cluster/layouts';
    return {
        varopt: varopt, public: pub, registry: path.join(pub, REGISTRY), deploy: deploy,
        lock: path.join(deploy, 'lock'), state: path.join(deploy, 'state.json'),
        mounts: o.mounts || '/proc/mounts', bootId: o.bootId || '/proc/sys/kernel/random/boot_id',
        catalogue: o.catalogue || path.join(root, 'layouts'), store: o.store || path.join(root, 'layout-owners.json'),
        session: o.session || path.join(run, 'carplay.session'), active: o.active || path.join(run, 'carplay.active')
    };
}

/* Whether anything can be judged now: null, or why not. */
function gate(p, alive) {
    var mounts = readText(p.mounts) || '';
    var mounted = mounts.split('\n').some(function (l) {
        var f = l.split(' ');
        return f[1] === p.public && f[2] === 'ecryptfs';
    });
    if (!mounted) return 'waiting for ' + p.public;
    if (!isDir(p.registry)) return 'waiting for the app registry';
    if (lockLive(p, alive)) return 'lock';
    if (readJson(p.state).bad) return 'the deploy tool\'s state.json does not parse';
    return null;
}

/* The deploy tool's lock: "pid boot_id", live while that pid runs in this
 * boot (its own test; the lock is only read). */
function lockLive(p, alive) {
    var t = readText(p.lock);
    if (t === null) return false;
    var f = t.trim().split(/\s+/), pid = Number(f[0]), boot = (readText(p.bootId) || '').trim();
    if (!(pid > 0) || f[1] !== boot) return false;
    return alive(pid);
}

function processAlive(pid) {
    try { process.kill(pid, 0); return true; } catch (e) { return e.code === 'EPERM'; }
}

/* The installed app id: { uid, dir } (its package's folder), or null;
 * undecided: true when its entry exists but does not parse. */
function installedApp(p, id) {
    var e = readJson(path.join(p.registry, id + '.json'));
    if (e.bad) return { undecided: true };
    if (e.missing || !e.value || typeof e.value.userId !== 'number') return null;
    var dir = path.join(p.public, 'oap', 'oap_' + e.value.userId, 'source');
    var pkg = readJson(path.join(dir, 'package.json'));
    if (!pkg.value || pkg.value.name !== id) return null;
    return { uid: e.value.userId, dir: dir };
}

function installedTool(p, id) {
    var dir = path.join(p.varopt, id, 'current');
    var c = readJson(path.join(dir, 'component.json'));
    return c.value && c.value.id === id ? { uid: 0, dir: dir } : null;
}

function appExpected(state, id) {
    if (!state) return false;
    function has(o) { return !!o && typeof o === 'object' && Object.prototype.hasOwnProperty.call(o, id); }
    if (has(state.apps) || has(state.held)) return true;
    if (state.inflight && state.inflight.id === id) return true;
    return has(state.data_stash) && !(state.data_stash[id] && state.data_stash[id].drop);
}

function toolMarkers(p, id) {
    var root = path.join(p.varopt, id);
    var names = list(root) || [];
    if (names.some(function (n) { return n === 'current.new' || n === 'current.switch' || /^current\.legacy-/.test(n); })) return true;
    return (list(path.join(root, 'versions')) || []).some(function (n) { return /\.(partial|old)-\d+$/.test(n); });
}

/* The ids of the installed apps and tools (each with what it declares). */
function survey(p) {
    var found = {};
    (list(p.registry) || []).forEach(function (n) {
        var m = /^(.+)\.json$/.exec(n);
        if (!m || !OWNER_RE.test(m[1])) return;
        var a = installedApp(p, m[1]);
        if (a && !a.undecided) found[m[1]] = { kind: 'app', dir: a.dir, uid: a.uid };
    });
    (list(p.varopt) || []).forEach(function (n) {
        if (found[n] || !OWNER_RE.test(n) || n === 'public') return;
        var t = installedTool(p, n);
        if (t) found[n] = { kind: 'tool', dir: t.dir, uid: 0 };
    });
    return found;
}

function Layouts(o) {
    o = o || {};
    this.p = paths(o.paths);
    this.log = o.log || function () {};
    this.now = o.now || function () { var h = process.hrtime(); return h[0] * 1000 + Math.floor(h[1] / 1e6); };
    this.alive = o.alive || processAlive;
    this.onChange = o.onChange || function () {};
    this.maxDistinct = o.maxDistinct === undefined ? MAX_DISTINCT : o.maxDistinct;
    this.confirmMs = o.confirmMs === undefined ? CONFIRM_MS : o.confirmMs;
    this.owners = {};         /* id: { kind, declared, runtime } (STORE) */
    this.fileRefusals = {};   /* id: refusals of its file, from the last check */
    this.goneAt = {};         /* id: when a check first found it gone */
    this.refusals = [];
    this.waiting = null;      /* why the last check decided nothing */
    this.written = readCatalogue(readText(this.p.catalogue));
    this.timers = [];
    this.watchers = {};
    var s = readJson(this.p.store);
    if (s.value && s.value.version === 1 && s.value.owners && typeof s.value.owners === 'object') {
        var self = this;
        Object.keys(s.value.owners).forEach(function (id) {
            var r = s.value.owners[id];
            if (!r || (r.kind !== 'app' && r.kind !== 'tool') || !OWNER_RE.test(id)) return;
            var d = { layouts: [], refusals: [] }, rt = { layouts: [], refusals: [] };
            take(id, Array.isArray(r.declared) ? r.declared : [], d);
            take(id, Array.isArray(r.runtime) ? r.runtime : [], rt);
            self.owners[id] = { kind: r.kind, declared: d.layouts, runtime: rt.layouts };
        });
    }
    this.storeText = this.storeJson();
}

Layouts.prototype.storeJson = function () {
    var o = {}, self = this;
    Object.keys(this.owners).sort().forEach(function (id) { o[id] = self.owners[id]; });
    return JSON.stringify({ version: 1, owners: o }) + '\n';
};

/* One check (the header's "Owners"): true when it decided. */
Layouts.prototype.check = function () {
    var p = this.p, self = this, why = gate(p, this.alive);
    if (why) {
        if (why === 'lock') this.goneAt = {};
        if (why !== this.waiting) this.log('layouts: deciding nothing: ' + (why === 'lock' ? 'the Store is installing or removing something' : why));
        this.waiting = why;
        return false;
    }
    if (this.waiting) this.log('layouts: checking the installed apps and tools again');
    this.waiting = null;
    var state = readJson(p.state).value || null, now = this.now();
    var found = survey(p), changed = false;
    Object.keys(found).forEach(function (id) {
        var f = found[id], text = readText(path.join(f.dir, FILE_NAME));
        var parsed = text === null ? { layouts: [], refusals: [] } : parseFile(id, text);
        self.fileRefusals[id] = parsed.refusals;
        delete self.goneAt[id];
        var r = self.owners[id];
        if (!parsed.layouts.length && !r) return;
        if (!r) {
            r = self.owners[id] = { kind: f.kind, declared: [], runtime: [] };
            changed = true;
        }
        if (r.kind !== f.kind || JSON.stringify(r.declared) !== JSON.stringify(parsed.layouts)) {
            r.kind = f.kind;
            r.declared = parsed.layouts;
            changed = true;
        }
    });
    var retry = false;
    Object.keys(this.owners).forEach(function (id) {
        if (found[id]) return;
        var r = self.owners[id], keep;
        if (r.kind === 'app') {
            var a = installedApp(p, id);
            keep = (a && a.undecided) || appExpected(state, id);
        } else {
            keep = toolMarkers(p, id);
        }
        if (keep) { delete self.goneAt[id]; return; }
        if (self.goneAt[id] === undefined) {
            self.goneAt[id] = now;
            self.log('layouts: ' + id + ' is not installed; its layouts go once that holds ' + Math.round(self.confirmMs / 1000) + ' s');
            retry = true;
            return;
        }
        if (now - self.goneAt[id] < self.confirmMs) { retry = true; return; }
        self.log('layouts: ' + id + ' was removed: its layouts dropped');
        delete self.owners[id];
        delete self.goneAt[id];
        delete self.fileRefusals[id];
        changed = true;
    });
    Object.keys(this.fileRefusals).forEach(function (id) { if (!found[id]) delete self.fileRefusals[id]; });
    this.retryDue = retry;
    this.apply(changed);
    return true;
};

/* Compiles, writes what changed (the owners file, the catalogue). */
Layouts.prototype.apply = function () {
    var self = this;
    var c = compile(this.owners, this.written.keys, this.maxDistinct);
    var refusals = [];
    Object.keys(this.fileRefusals).sort().forEach(function (id) { refusals = refusals.concat(self.fileRefusals[id]); });
    refusals = refusals.concat(c.refusals);
    var rk = JSON.stringify(refusals);
    if (rk !== JSON.stringify(this.refusals)) {
        refusals.forEach(function (r) { self.log('layouts: ' + r.id + ' refused: ' + r.reason); });
        this.refusals = refusals;
    }
    var st = this.storeJson();
    if (st !== this.storeText) {
        try {
            writeAtomic(this.p.store, st, 0o600);
            this.storeText = st;
        } catch (e) { this.log('layouts: the owners file could not be written: ' + e.message); }
    }
    var cat = catalogueText(c.lines);
    var now = cat ? cat.text : null, before = readText(this.p.catalogue);
    if (now !== before) {
        try {
            if (now) writeAtomic(this.p.catalogue, now, 0o644);
            else fs.unlinkSync(this.p.catalogue);
            this.log('layouts: catalogue ' + (cat ? cat.gen + ', ' + c.ids.length + ' layouts in ' + c.keys.length + ' areas' : 'empty: the built-in layouts only'));
        } catch (e) { this.log('layouts: the catalogue could not be written: ' + e.message); }
    }
    this.written = readCatalogue(readText(this.p.catalogue));
    this.onChange();
};

/* An app's (or a tool's) runtime layouts, replacing its last ones: null, or
 * why not. owner must be installed (the claim proved it). */
Layouts.prototype.setRuntime = function (owner, kind, layouts) {
    if (!Array.isArray(layouts)) return 'layouts must be a list';
    var out = { layouts: [], refusals: [] };
    take(owner, layouts, out);
    if (out.refusals.length) return out.refusals.map(function (r) { return r.id + ': ' + r.reason; }).join('; ');
    var r = this.owners[owner] || (this.owners[owner] = { kind: kind, declared: [], runtime: [] });
    r.runtime = out.layouts;
    if (!r.declared.length && !r.runtime.length) delete this.owners[owner];
    this.log('layouts: ' + owner + ' registers ' + out.layouts.length + ' layouts');
    this.apply();
    return null;
};

/* What the app shows and Save logs keeps. sessionUp: a CarPlay session runs. */
Layouts.prototype.list = function (sessionUp) {
    var sess = readSession(readText(this.p.session));
    var cat = this.written;
    var inSession = {};
    sess.ids.forEach(function (id) { inSession[id] = true; });
    var missing = cat.ids.filter(function (id) { return !inSession[id]; });
    return {
        catalogue: { gen: cat.gen, layouts: cat.ids },
        session: { gen: sess.gen, declared: sess.declared, off: sess.off, layouts: sess.ids, exists: sess.exists },
        active: (readText(this.p.active) || '').trim() || null,
        pending: !!sessionUp && sess.declared && cat.gen !== sess.gen && missing.length > 0,
        waiting_for_connection: sessionUp && sess.declared ? missing : [],
        refusals: this.refusals,
        waiting: this.waiting,
        owners: Object.keys(this.owners).sort()
    };
};

/* The watches and timers of the header's "Checks". */
Layouts.prototype.start = function () {
    var self = this;
    this.run();
    this.timers.push(setInterval(function () { self.run(); }, POLL_MS));
    this.rearm();
};

Layouts.prototype.run = function () {
    var self = this;
    if (this.retryTimer) { clearTimeout(this.retryTimer); this.retryTimer = null; }
    var decided = this.check();
    this.rearm();
    if (!decided || this.retryDue) this.retryTimer = setTimeout(function () { self.retryTimer = null; self.run(); }, RETRY_MS);
};

Layouts.prototype.soon = function () {
    var self = this;
    if (this.debounce) return;
    this.debounce = setTimeout(function () { self.debounce = null; self.run(); }, DEBOUNCE_MS);
};

/* fs.watch on each folder that exists and is not watched yet; one that
 * errors (its folder gone or remounted) is armed again at the next run. */
Layouts.prototype.rearm = function () {
    var self = this;
    [this.p.registry, this.p.varopt, this.p.deploy].forEach(function (d) {
        if (self.watchers[d] || !isDir(d)) return;
        try {
            var w = fs.watch(d, { persistent: false }, function () { self.soon(); });
            w.on('error', function () { try { w.close(); } catch (e) {} if (self.watchers[d] === w) delete self.watchers[d]; });
            self.watchers[d] = w;
        } catch (e) {}
    });
};

Layouts.prototype.stop = function () {
    var self = this;
    this.timers.forEach(clearInterval);
    [this.retryTimer, this.debounce].forEach(function (t) { if (t) clearTimeout(t); });
    Object.keys(this.watchers).forEach(function (d) { try { self.watchers[d].close(); } catch (e) {} });
    this.watchers = {};
};

/* The owner's kind and uid when it is installed now, else null (for the
 * claims: an app's registry userId, 0 for a tool). */
Layouts.prototype.installed = function (owner) {
    if (!OWNER_RE.test(owner)) return null;
    var a = installedApp(this.p, owner);
    if (a && !a.undecided) return { kind: 'app', uid: a.uid };
    var t = installedTool(this.p, owner);
    return t ? { kind: 'tool', uid: 0 } : null;
};

function writeAtomic(file, text, mode) {
    var tmp = file + '.tmp-' + process.pid;
    var fd = fs.openSync(tmp, 'w', mode);
    try {
        fs.writeSync(fd, text);
        fs.fsyncSync(fd);
    } finally { fs.closeSync(fd); }
    fs.chmodSync(tmp, mode);
    fs.renameSync(tmp, file);
}

module.exports = {
    Layouts: Layouts, validate: validate, parseFile: parseFile, compile: compile, catalogueText: catalogueText,
    readCatalogue: readCatalogue, readSession: readSession, paths: paths, FILE_NAME: FILE_NAME,
    MAX_DISTINCT: MAX_DISTINCT, CONFIRM_MS: CONFIRM_MS
};
