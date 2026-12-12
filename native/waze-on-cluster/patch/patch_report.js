// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* The patch state of each build this tool patches, for the Store's
 * anonymous usage statistics (the Store's updater sends it in its daily
 * ping): which of the patch's edits the build takes, and why each other
 * one is not.
 *
 * The patchers' status prints it as one `report:` line, a JSON object
 * (entry):
 *
 *   {"target": "carplay" | "aapd", "target_v": the binary's version as its
 *    debug paths name it ("22.28.3"; left out when they name none, or one
 *    that is not 1 to 4 dotted numbers), "build":
 *    the first 16 hex digits of its GNU build-id (of its SHA-256 without
 *    one), "patchable": every edit the patch needs is found and verifies,
 *    "edits": {<edit>: applied | skipped | refused | other}, "reasons":
 *    {<edit>: why, for each edit not applied}}
 *
 *   applied   found and verified: the patch applies it on this build
 *   skipped   an optional edit the build lacks: the others are applied
 *   refused   not found, or found but not verified
 *   other     the binary could not be read as a whole
 *
 * A reason is printable ASCII, at most MAX_REASON bytes, never empty.
 *
 * patchd keeps the last line of each target it reads in FILE, on tmpfs
 * (each status read, and patchd's own read shortly after each start, so
 * every start reports its builds whether or not the app is opened):
 * {"tool": "waze-on-cluster", "v": the tool's version, "targets": [entry,
 * ...]}, 0644 in a folder 0755 whatever the umask, written through a
 * temporary file of the writing process (patchd and the install hooks may
 * write at once) and renamed, only when it changes (writer).
 *
 * Node 8 on the unit. No dependencies. */
var fs = require('fs');
var path = require('path');

var TOOL = 'waze-on-cluster';
var FILE = process.env.WOC_PATCH_REPORT || '/run/mgu-patches/' + TOOL + '.json';
var MAX_REASON = 160;
var RESULTS = ['applied', 'skipped', 'refused', 'other'];

/* why as printable ASCII, at most MAX_REASON bytes; never empty. */
function reason(why) {
    var s = String(why || '').replace(/[\u2013\u2014]/g, '-').replace(/\s+/g, ' ').replace(/[^\x20-\x7e]/g, '_').trim();
    return s.slice(0, MAX_REASON).trim() || 'no reason given';
}

/* The versions the Store's updater takes: 1 to 4 dotted numbers. */
var TARGET_VERSION = /^[0-9]{1,6}(\.[0-9]{1,6}){0,3}$/;

/* The entry for `target`, whose locator read `loc` ({buildId, version}),
 * of SHA-256 `sha`: edits, [[name, result, why]] in the patch's order.
 * target_v is left out for a version that is not TARGET_VERSION's. */
function entry(target, loc, sha, edits, patchable) {
    var out = { target: target, build: (loc.buildId || sha).slice(0, 16), patchable: !!patchable, edits: {}, reasons: {} };
    if (TARGET_VERSION.test(loc.version || '')) out.target_v = loc.version;
    edits.forEach(function (e) {
        out.edits[e[0]] = e[1];
        if (e[1] !== 'applied') out.reasons[e[0]] = reason(e[2]);
    });
    return out;
}

/* The entry a status's `report:` line holds, or null. */
function parse(text) {
    var m = /^report:\s+(\{.*\})$/m.exec(text || '');
    if (!m) return null;
    var e;
    try { e = JSON.parse(m[1]); } catch (err) { return null; }
    if (!e || typeof e.target !== 'string' || typeof e.edits !== 'object' || !e.edits) return null;
    var ok = Object.keys(e.edits).every(function (k) { return RESULTS.indexOf(e.edits[k]) >= 0; });
    return ok ? e : null;
}

/* The tool's version, from the component.json the deploy tool installs
 * beside this file; null without one. */
function toolVersion(dir) {
    try {
        var v = JSON.parse(fs.readFileSync(process.env.WOC_COMPONENT_JSON || path.join(dir, 'component.json'), 'utf8')).version;
        return typeof v === 'string' && v ? v : null;
    } catch (e) { return null; }
}

/* publish(entry): FILE with each target's last entry, rewritten only when
 * it changes; nothing without the tool's version. A failure is logged once
 * until a write succeeds. */
function writer(dir, log) {
    var v = toolVersion(dir), targets = {}, written = null, failed = false;
    /* what an earlier run of this version left this boot, so the same
     * report is not written again */
    try {
        var text = fs.readFileSync(FILE, 'utf8'), j = JSON.parse(text);
        if (j.tool === TOOL && j.v === v && Array.isArray(j.targets)) {
            j.targets.forEach(function (e) { if (e && typeof e.target === 'string') targets[e.target] = e; });
            written = text;
        }
    } catch (err) {}
    return function publish(e) {
        if (!v || !e) return;
        targets[e.target] = e;
        var text = JSON.stringify({ tool: TOOL, v: v, targets: Object.keys(targets).sort().map(function (k) { return targets[k]; }) }) + '\n';
        if (text === written) return;
        var tmp = FILE + '.' + process.pid + '.tmp';
        try {
            try { fs.mkdirSync(path.dirname(FILE)); fs.chmodSync(path.dirname(FILE), 0o755); } catch (err) { if (err.code !== 'EEXIST') throw err; }
            fs.writeFileSync(tmp, text);
            fs.chmodSync(tmp, 0o644);
            fs.renameSync(tmp, FILE);
            written = text;
            failed = false;
        } catch (err) {
            try { fs.unlinkSync(tmp); } catch (e2) {}
            if (!failed && log) log('patch report: ' + err.message);
            failed = true;
        }
    };
}

module.exports = { FILE: FILE, MAX_REASON: MAX_REASON, reason: reason, entry: entry, parse: parse, writer: writer };
