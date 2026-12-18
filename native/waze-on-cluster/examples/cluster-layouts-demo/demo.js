// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 Robert Nisipeanu
/**
 * A custom cluster that hosts the phone's map in layouts of its own
 * (../../README.md "Map layouts"). It declares two layouts in its
 * cluster-map-layouts.json (cluster-layouts-demo/wide, 1632x720, and
 * cluster-layouts-demo/center, 960x720), registers a third at runtime
 * (cluster-layouts-demo/split, 1280x720, through cluster_map_layouts.js),
 * draws a dark background on the panel and hosts the map there, centred,
 * switching between the three and woc/map every --every-ms by sending the
 * host again with another layout. Maps on cluster serves each at its own
 * size from the next phone connection on; until then a layout the phone
 * does not have yet is cropped from the whole panel.
 *
 * Installed as a tool (its component.json), on a test unit:
 *   node /var/opt/cluster-layouts-demo/current/demo.js [--every-ms 10000]
 * as root (the runtime registration's claim is root's for a tool).
 */
'use strict';

const { ClusterRender } = require('/var/opt/cluster-render/current/cluster_render_client.js');
const layouts = require('/var/opt/waze-on-cluster/current/cluster_map_layouts.js');

const ID = 'cluster-layouts-demo';
const PANEL_W = 1920;
/* the declared ones (cluster-map-layouts.json), the runtime one, and the
 * built-in woc/map, each hosted centred at its own size */
const CYCLE = [
    { layout: ID + '/wide', w: 1632, h: 720 },
    { layout: ID + '/center', w: 960, h: 720 },
    { layout: ID + '/split', w: 1280, h: 720 },
    { layout: 'woc/map', w: 1088, h: 480 }
];
const RUNTIME = [{ name: 'split', w: 1280, h: 720, safe: { w: 800, h: 560, x: 240, y: 80 } }];
const BACKGROUND_FS = `#version 100
precision mediump float;
varying vec2 v_uv;
void main() { gl_FragColor = vec4(0.05, 0.06, 0.08 + 0.05 * v_uv.y, 1.0); }`;

function main() {
    const i = process.argv.indexOf('--every-ms');
    const every = i > 0 ? Number(process.argv[i + 1]) || 10000 : 10000;
    const log = (s) => console.log(new Date().toISOString() + ' ' + s);
    layouts.register(ID, RUNTIME, (err) => log(err ? 'runtime layout refused: ' + err.message : 'runtime layout ' + ID + '/split registered'));

    const cr = new ClusterRender(ID);
    cr.on('refused', (op, ref, reason) => log('refused ' + op + ': ' + reason));
    cr.on('host', (target, ev) => { if (target === 'map') log('map hosted ' + (ev.into ? 'in ' + ev.into + ' as ' + (ev.layout || 'woc/map') : 'nowhere')); });
    let n = 0, timer = null;
    const host = () => {
        const c = CYCLE[n++ % CYCLE.length];
        cr.host('panel', { target: 'map', x: Math.round((PANEL_W - c.w) / 2), y: 0, w: c.w, h: c.h, layout: c.layout });
    };
    cr.on('ready', () => {
        if (timer) return;   /* a reconnect: the client sends the layer and the host again */
        if (!cr.hostLayout) log('this cluster-render takes no host layout: the map stays woc/map');
        cr.effect({ target: 'panel', klass: 'ambient', fs: BACKGROUND_FS });
        host();
        timer = setInterval(host, every);
    });
    const end = () => { cr.close(); process.exit(0); };
    process.on('SIGINT', end);
    process.on('SIGTERM', end);
    cr.connect();
}

main();
