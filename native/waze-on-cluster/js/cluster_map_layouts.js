// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* cluster_map_layouts.js — registers an app's cluster map layouts with
 * Maps on cluster at runtime (README.md "Map layouts"): the layouts that
 * depend on the app's settings, kept by Maps on cluster while the app is
 * installed, replacing the ones it registered before. Layouts that never
 * change belong in the app's cluster-map-layouts.json instead.
 *
 *   const layouts = require('./cluster_map_layouts.js');
 *   layouts.register('my_app', [{ name: 'wide', w: 1632, h: 720,
 *       safe: { w: 1000, h: 560, x: 316, y: 80 } }], (err) => { ... });
 *   layouts.clear('my_app', (err) => { ... });
 *
 * owner is the app's id; the call proves it (patchd's claim file, created
 * by this process, so it must run as the app's own user). err is null when
 * taken, else an Error whose message says why (Maps on cluster not
 * installed or too old: "no layout commands"). A new layout reaches the
 * phone at its next connection.
 *
 * Copy this file into the app's sources, or require it from
 * /var/opt/waze-on-cluster/current/cluster_map_layouts.js. Node 8, no
 * dependencies. */
const fs = require('fs');
const net = require('net');

const SOCK = '/dev/shm/waze-on-cluster/patch.sock';
const TIMEOUT_MS = 10000;

function exchange(msg, opts, cb) {
    const o = opts || {};
    const sock = net.connect(o.sock || SOCK);
    let buf = '', done = false, claimFile = null;
    function finish(err) {
        if (done) return;
        done = true;
        clearTimeout(timer);
        if (claimFile && err) { try { fs.unlinkSync(claimFile); } catch (e) {} }
        sock.destroy();
        cb(err);
    }
    const timer = setTimeout(() => finish(new Error('no layout commands (no answer from Maps on cluster)')), o.timeoutMs || TIMEOUT_MS);
    sock.setEncoding('utf8');
    sock.on('error', (e) => finish(new Error('Maps on cluster is not reachable: ' + e.message)));
    sock.on('close', () => finish(new Error('Maps on cluster closed the connection')));
    sock.on('connect', () => sock.write(JSON.stringify(msg) + '\n'));
    sock.on('data', (d) => {
        buf += d;
        let i;
        while ((i = buf.indexOf('\n')) >= 0) {
            const line = buf.slice(0, i);
            buf = buf.slice(i + 1);
            let ev;
            try { ev = JSON.parse(line); } catch (e) { continue; }
            if (ev.ev === 'refused' && ev.cmd === msg.cmd) return finish(new Error(ev.reason || 'refused'));
            if (ev.ev === msg.cmd + '-reply' || ev.ev === 'layout-claimed-reply')
                return finish(ev.ok ? null : new Error(ev.reason || 'refused'));
            if (ev.ev === 'layout-claim' && ev.cmd === msg.cmd && typeof ev.path === 'string' && /^[0-9a-f]{32}$/.test(ev.code)) {
                try {
                    fs.writeFileSync(ev.path, '', { flag: 'wx', mode: 0o600 });
                } catch (e) {
                    return finish(new Error('the claim could not be made: ' + e.message));
                }
                claimFile = ev.path;
                sock.write(JSON.stringify({ cmd: 'layout-claimed', code: ev.code }) + '\n');
            }
        }
    });
}

/* owner's runtime layouts: each { name, w, h, safe: { w, h, x, y } }. */
function register(owner, layouts, cb, opts) {
    exchange({ cmd: 'layout-set', owner: owner, layouts: layouts }, opts, cb || (() => {}));
}

function clear(owner, cb, opts) {
    exchange({ cmd: 'layout-clear', owner: owner }, opts, cb || (() => {}));
}

module.exports = { register: register, clear: clear, SOCK: SOCK };
