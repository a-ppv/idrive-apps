// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* layout_claims.js — proof that a runtime layout registration over
 * patch.sock comes from the owner it names (README.md "Map layouts",
 * "Registering at runtime"). patch.sock is open to every OAP app (group
 * tm_oap_app), and Node 8 cannot read a socket peer's uid, so the sender
 * proves its uid through a file:
 *
 *   1. ask(owner, what): a one-time code (128 random bits) for the change;
 *   2. the sender creates an empty file named by the code in DIR
 *      (/dev/shm/waze-on-cluster/claims: root:tm_oap_app, mode 1770, so
 *      every app may create files there and none may remove another's);
 *   3. redeem(code): the change is taken only when that file is a plain
 *      file with one link, owned by the owner's uid: the userId of the
 *      app's registry entry (each OAP app runs as its own uid), or 0 for an
 *      installed tool. The file goes in every case, and so does the code.
 *
 * A code not redeemed within TTL_MS is stale, and goes with its file at the
 * next ask(). At most MAX_OPEN codes are open at once (the oldest goes).
 *
 * Node 8. No dependencies. */
var fs = require('fs');
var path = require('path');
var crypto = require('crypto');

var DIR = '/dev/shm/waze-on-cluster/claims';
var TTL_MS = 60000;
var MAX_OPEN = 32;

/* o.dir, o.now (ms), o.owner(owner) -> { kind, uid } while installed, else
 * null; o.prepare(dir): makes DIR as the header says. */
function Claims(o) {
    this.dir = o.dir || DIR;
    this.now = o.now;
    this.owner = o.owner;
    this.open = {};   /* code: { owner, what, at } */
    this.last = null;  /* the last outcome, for Save logs */
    if (o.prepare) o.prepare(this.dir);
}

Claims.prototype.ask = function (owner, what) {
    var self = this, now = this.now();
    Object.keys(this.open).forEach(function (c) { if (now - self.open[c].at >= TTL_MS) self.forget(c); });
    var codes = Object.keys(this.open);
    if (codes.length >= MAX_OPEN) {
        codes.sort(function (a, b) { return self.open[a].at - self.open[b].at; });
        this.forget(codes[0]);
    }
    var code = crypto.randomBytes(16).toString('hex');
    this.open[code] = { owner: owner, what: what, at: now };
    return { code: code, path: path.join(this.dir, code) };
};

/* A code no longer open, its claim file gone with it. */
Claims.prototype.forget = function (code) {
    delete this.open[code];
    try { fs.unlinkSync(path.join(this.dir, code)); } catch (e) {}
};

/* { owner, kind, what } when the claim holds, else { reason }. */
Claims.prototype.redeem = function (code) {
    var c = typeof code === 'string' && /^[0-9a-f]{32}$/.test(code) ? this.open[code] : null;
    var file = c ? path.join(this.dir, code) : null;
    var st = null;
    if (file) { try { st = fs.lstatSync(file); } catch (e) {} }
    if (file) { try { fs.unlinkSync(file); } catch (e) {} }
    if (c) delete this.open[code];
    var out = this.decide(c, st);
    this.last = { owner: c ? c.owner : null, ok: !out.reason, reason: out.reason || null };
    return out;
};

Claims.prototype.decide = function (c, st) {
    if (!c) return { reason: 'no such code (stale or used)' };
    if (this.now() - c.at >= TTL_MS) return { reason: 'the code is stale' };
    if (!st) return { reason: 'no claim file for the code' };
    if (!st.isFile() || st.nlink !== 1) return { reason: 'the claim is not a plain file of its own' };
    var o = this.owner(c.owner);
    if (!o) return { reason: c.owner + ' is not installed' };
    if (st.uid !== o.uid)
        return { reason: 'the claim file belongs to uid ' + st.uid + ', not ' + c.owner + '\'s (' + o.uid + ')' };
    return { owner: c.owner, kind: o.kind, what: c.what };
};

module.exports = { Claims: Claims, DIR: DIR, TTL_MS: TTL_MS };
