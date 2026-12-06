#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Proves recmgr_list.js's recmgrLoaded and recmgrLoadedOrSeen: an at-boot
 * copy of this boot decides alone; for recmgrLoadedOrSeen a list mgu-deploy
 * noted in an earlier boot (recmgr-seen.json) counts as loaded whatever the
 * clock says, also with the list's mtime after this boot's start, while
 * recmgrLoaded goes by the mtime; a record of this boot, of other bytes or
 * malformed leaves both to the list's mtime against the boot's start; a name
 * the list does not hold is never loaded.
 *
 *   node recmgr_list_test.js
 */
'use strict';

var fs = require('fs');
var path = require('path');
var crypto = require('crypto');
var tmp = require('./tmp.js');

var dir = tmp.dir();
var CONF = path.join(dir, 'recmgr-restartlist.conf');
var AT_BOOT = path.join(dir, 'recmgr-at-boot.json');
var SEEN = path.join(dir, 'recmgr-seen.json');
var BOOT_ID = path.join(dir, 'boot_id');
var STAT = path.join(dir, 'stat');
process.env.WOC_RECMGR_CONF = CONF;
process.env.WOC_RECMGR_AT_BOOT = AT_BOOT;
process.env.WOC_RECMGR_SEEN = SEEN;
process.env.WOC_BOOT_ID = BOOT_ID;
process.env.WOC_PROC_STAT = STAT;
var recmgr = require('../recmgr_list.js');

var LISTED = '[Whitelist]\ncarplay\naapd\n[WhitelistExitSuccess]\ncarplay\naapd\n';
var STOCK = '[Whitelist]\nfoo\n[WhitelistExitSuccess]\nfoo\n';
var BOOT = 'this-boot', EARLIER = 'earlier-boot';
var BOOT_S = 1800000000;

function sha(text) { return crypto.createHash('sha256').update(Buffer.from(text)).digest('hex'); }
function rm(f) { try { fs.unlinkSync(f); } catch (e) { /* absent */ } }

/* A world: the list's bytes, its mtime against the boot's start (s), the
 * at-boot copy and the record (objects written as JSON, strings as they
 * are, null for none), and the boot id. */
function world(w) {
    if (w.list === null) rm(CONF);
    else {
        fs.writeFileSync(CONF, w.list);
        fs.utimesSync(CONF, BOOT_S + w.mtime, BOOT_S + w.mtime);
    }
    [[AT_BOOT, w.atBoot], [SEEN, w.seen]].forEach(function (f) {
        if (f[1] === null || f[1] === undefined) rm(f[0]);
        else fs.writeFileSync(f[0], typeof f[1] === 'string' ? f[1] : JSON.stringify(f[1]) + '\n');
    });
    fs.writeFileSync(BOOT_ID, (w.boot === undefined ? BOOT : w.boot) + '\n');
    fs.writeFileSync(STAT, 'cpu  1 2 3\nbtime ' + BOOT_S + '\n');
}

var BEHIND = 3600, BEFORE = -3600;
var cases = [
    ['list older than the boot, no record', { list: LISTED, mtime: BEFORE }, [true, true]],
    ['list after the boot (clock behind), no record', { list: LISTED, mtime: BEHIND }, [false, false]],
    ['clock behind, list noted in an earlier boot', { list: LISTED, mtime: BEHIND, seen: { boot: EARLIER, sha256: sha(LISTED) } }, [false, true]],
    ['clock behind, list noted in this boot only', { list: LISTED, mtime: BEHIND, seen: { boot: BOOT, sha256: sha(LISTED) } }, [false, false]],
    ['list older than the boot, noted in this boot', { list: LISTED, mtime: BEFORE, seen: { boot: BOOT, sha256: sha(LISTED) } }, [true, true]],
    ['clock behind, record of other bytes', { list: LISTED, mtime: BEHIND, seen: { boot: EARLIER, sha256: sha(STOCK) } }, [false, false]],
    ['clock behind, record with no boot', { list: LISTED, mtime: BEHIND, seen: { boot: '', sha256: sha(LISTED) } }, [false, false]],
    ['clock behind, record with a boot that is no string', { list: LISTED, mtime: BEHIND, seen: { boot: 1, sha256: sha(LISTED) } }, [false, false]],
    ['clock behind, record not JSON', { list: LISTED, mtime: BEHIND, seen: '{"boot":' }, [false, false]],
    ['clock behind, no boot id', { list: LISTED, mtime: BEHIND, boot: '', seen: { boot: EARLIER, sha256: sha(LISTED) } }, [false, false]],
    ['at-boot copy of this boot without the name decides over the record',
        { list: LISTED, mtime: BEFORE, atBoot: { boot: BOOT, text: STOCK }, seen: { boot: EARLIER, sha256: sha(LISTED) } }, [false, false]],
    ['at-boot copy of this boot with the name, clock behind',
        { list: LISTED, mtime: BEHIND, atBoot: { boot: BOOT, text: LISTED } }, [true, true]],
    ['at-boot copy of an earlier boot is ignored, record decides',
        { list: LISTED, mtime: BEHIND, atBoot: { boot: EARLIER, text: STOCK }, seen: { boot: EARLIER, sha256: sha(LISTED) } }, [false, true]],
    ['name not in the list, record of it', { list: STOCK, mtime: BEFORE, seen: { boot: EARLIER, sha256: sha(STOCK) } }, [false, false]],
    ['no list', { list: null, seen: { boot: EARLIER, sha256: sha(LISTED) } }, [false, false]],
];

var fails = 0;
function ok(name, cond, detail) {
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (cond ? '' : '  — ' + detail) + '\n');
    if (!cond) fails++;
}

cases.forEach(function (c) {
    world(c[1]);
    var got = [recmgr.recmgrLoaded('carplay'), recmgr.recmgrLoadedOrSeen('carplay')];
    ok(c[0], got[0] === c[2][0] && got[1] === c[2][1], 'recmgrLoaded, recmgrLoadedOrSeen gave ' + got.join(', '));
});

/* The record's sha256 is mgu-deploy's: of the list read as UTF-8 and encoded
 * again, so a byte that is no UTF-8 matches as it does there. */
var bytes = Buffer.concat([Buffer.from(LISTED), Buffer.from([0x23, 0x20, 0xff, 0x0a])]);
fs.writeFileSync(CONF, bytes);
fs.utimesSync(CONF, BOOT_S + BEHIND, BOOT_S + BEHIND);
rm(AT_BOOT);
fs.writeFileSync(SEEN, JSON.stringify({ boot: EARLIER, sha256: sha(fs.readFileSync(CONF, 'utf8')) }) + '\n');
ok('list with a byte that is no UTF-8, noted as mgu-deploy notes it', recmgr.recmgrLoadedOrSeen('carplay') === true, 'not loaded');
fs.writeFileSync(SEEN, JSON.stringify({ boot: EARLIER, sha256: crypto.createHash('sha256').update(bytes).digest('hex') }) + '\n');
ok('a record of the raw bytes, which mgu-deploy never writes, is not the list', recmgr.recmgrLoadedOrSeen('carplay') === false, 'loaded');

console.log(fails ? fails + ' failed' : 'all passed');
process.exit(fails ? 1 : 0);
