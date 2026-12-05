// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/**
 * Boot recovery's watcher as waze-on-cluster-recovery.service runs it, a
 * process on a head unit's files: each case runs on recovery.js's own
 * watcher and on the native one (woc-recovery, when WOC_WATCHER names its
 * build: make test builds it), each in a world of its own set up the same
 * way, and both must end with the same state files, patch records, starts
 * and log. recovery.js's watcher is the rule (recovery_test.js tests it
 * case by case); this holds the native one to it.
 *
 * Only systemd is faked: a systemctl that shows each unit as the case
 * writes it and records every call, and a /proc holding the services'
 * processes (their exe, maps, memory and environment).
 *
 *   node patch/test/recovery_watcher_test.js
 */
const assert = require('assert');
require('./head_unit_env.js');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const cp = require('child_process');
const tmp = require('./tmp.js');
const watcher = require('./watcher.js');

const sha = (b) => crypto.createHash('sha256').update(b).digest('hex');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function until(fn, ms, what) {
    for (const t = Date.now(); Date.now() - t < ms;) { if (fn()) return; await sleep(25); }
    assert(fn(), 'timed out waiting for ' + what);
}
const readJson = (f) => { try { return JSON.parse(fs.readFileSync(f, 'utf8')); } catch (e) { return null; } };

const BOOT = 'boot-1';
/* carplay's patch in memory: a plan of one edit at 0x10, and where the
 * service's process maps carplay */
const PLAN = 'wocplan 1\nbuild-id 00112233\nedit variant 10 0011 2233\nend 1\n';
const BASE = 0x400000;

function synthetic(seed) {
    const h = crypto.createHash('sha512').update(seed).digest(), out = Buffer.alloc(65536);
    for (let i = 0; i < out.length; i++) out[i] = h[i % h.length] ^ (i & 0xff);
    const patched = Buffer.from(out);
    [100, 2000, 30000].forEach((o) => { patched[o] ^= 0xff; });
    return { original: out, patched };
}

const SYSTEMCTL = `#!/bin/sh
D="$(dirname "$0")"
echo "$*" >> "$D/calls"
case "$1" in
show)
  shift
  if [ "$1" = shutdown.target ]; then
    if [ -e "$D/stopping" ]; then printf 'ActiveState=active\\nJob=\\n\\nActiveState=inactive\\nJob=\\n'; else printf 'ActiveState=inactive\\nJob=\\n\\nActiveState=inactive\\nJob=\\n'; fi
    exit 0
  fi
  first=1
  for u in "$@"; do
    case "$u" in -p) break;; esac
    [ $first = 1 ] || echo
    first=0
    cat "$D/units/$u" 2>/dev/null
  done ;;
is-system-running) if [ -e "$D/stopping" ]; then echo stopping; else echo running; fi ;;
start) echo "$2" >> "$D/started"; [ -x "$D/on-start" ] && "$D/on-start" "$2" ;;
esac
exit 0
`;

/* One head unit for implementation impl. opts: aapd (the unit has it),
 * recmgr (recmgr loaded both entries this boot; default true), sameLog
 * (false: the logs may differ). */
function world(impl, opts) {
    opts = Object.assign({ recmgr: true }, opts);
    const dir = tmp.dir(), p = (...x) => path.join(dir, ...x);
    ['var', 'shm', 'run', 'proc', 'units', 'bin', 'sin'].forEach((d) => fs.mkdirSync(p(d)));
    const uid = process.getuid(), gid = process.getgid();
    fs.writeFileSync(p('passwd'), `root:x:0:0::/:/bin/sh\nme:x:${uid}:${gid}::/:/bin/sh\n`);
    fs.writeFileSync(p('group'), `root:x:0:\nmine:x:${gid}:\n`);
    fs.writeFileSync(p('boot_id'), BOOT + '\n');
    fs.writeFileSync(p('libwocpatch.so'), 'lib');
    fs.writeFileSync(p('systemctl'), SYSTEMCTL, { mode: 0o755 });
    fs.writeFileSync(p('relays'), '#!/bin/sh\necho "relays: freed 2 ($(id -u))"\n', { mode: 0o755 });
    fs.writeFileSync(p('mounts'), '/dev/root / ext4 ro 0 0\n');
    fs.writeFileSync(p('mount'), '#!/bin/sh\necho "$*" >> "' + p('mount.log') + '"\ncase "$*" in *remount,rw*) echo "/dev/root / ext4 rw 0 0" > "' + p('mounts') +
        '";; *remount,ro*) echo "/dev/root / ext4 ro 0 0" > "' + p('mounts') + '";; esac\n', { mode: 0o755 });
    const list = '[Whitelist]\ncarplay\naapd\n[WhitelistExitSuccess]\ncarplay\naapd\n';
    if (opts.recmgr) {
        fs.writeFileSync(p('recmgr.conf'), list);
        fs.writeFileSync(p('recmgr-at-boot.json'), JSON.stringify({ boot: BOOT, text: list }));
    }
    const w = { dir, p, impl, bin: {}, carplay: p('bin', 'carplay'), aapd: p('bin', 'aapd'), aapdConf: p('bin', 'aapd.conf'), proc: null };
    w.bin.carplay = synthetic('carplay');
    fs.writeFileSync(w.carplay, w.bin.carplay.original, { mode: 0o755 });
    fs.chmodSync(w.carplay, 0o755);
    if (opts.aapd) {
        fs.writeFileSync(w.aapd, synthetic('aapd').original, { mode: 0o755 });
        fs.writeFileSync(w.aapdConf, '{}\n');
    }
    w.env = Object.assign({}, process.env, {
        WOC_CARPLAY: w.carplay, WOC_AAPD: w.aapd, WOC_AAPD_CONF: w.aapdConf, WOC_AAPD_RUN_CONF: p('run', 'aapd.conf'),
        WOC_STATE_DIR: p('var'), WOC_PATCH_SOCK: p('shm', 'patch.sock'), WOC_PRELOAD_DIR: p('run'), WOC_PRELOAD_LIB: p('libwocpatch.so'),
        WOC_PROC: p('proc'), WOC_BOOT_ID: p('boot_id'), WOC_PROC_STAT: p('no-stat'), WOC_SYSTEMCTL: p('systemctl'),
        WOC_PASSWD: p('passwd'), WOC_GROUP: p('group'), WOC_RECMGR_CONF: p('recmgr.conf'), WOC_RECMGR_AT_BOOT: p('recmgr-at-boot.json'),
        WOC_RECMGR_SEEN: p('no-seen'), WOC_REMOUNT_LOCK: p('shm', 'remount.lock'), WOC_MOUNT: p('mount'), WOC_PROC_MOUNTS: p('mounts'),
        WOC_SIN_DIR: p('sin'), WOC_AA_RELAYS: p('relays'), WOC_RECOVERY_TICK_MS: '50', WOC_RECOVERY_HEALTHY_MS: '400', WOC_SQLITE: p('no-sqlite'),
    });
    delete w.env.WOC_RECOVERY_STATE;
    w.state = (name) => readJson(p('var', name === 'aapd' ? 'aa-boot-recovery.json' : 'boot-recovery.json'));
    w.record = () => readJson(p('var', 'inmem-carplay.json'));
    w.calls = () => { try { return fs.readFileSync(p('calls'), 'utf8').split('\n').filter(Boolean); } catch (e) { return []; } };
    w.started = () => { try { return fs.readFileSync(p('started'), 'utf8').split('\n').filter(Boolean); } catch (e) { return []; } };
    w.armed = () => fs.existsSync(p('run', 'carplay.env'));

    /* The unit as systemctl shows it. */
    w.unit = (name, props) => fs.writeFileSync(p('units', name + '.service'), Object.keys(props).map((k) => k + '=' + props[k]).join('\n') + '\n');
    /* A run of the service, its process in /proc running its file. */
    w.runs = (name, run, pid) => {
        const target = name === 'aapd' ? w.aapd : w.carplay, d = p('proc', String(pid)), st = fs.statSync(target);
        fs.mkdirSync(d);
        fs.symlinkSync(target, path.join(d, 'exe'));
        fs.writeFileSync(path.join(d, 'maps'), `${BASE.toString(16)}-${(BASE + 0x10000).toString(16)} r-xp 00000000 08:01 ${st.ino} ${target}\n`);
        const mem = fs.openSync(path.join(d, 'mem'), 'w');
        fs.writeSync(mem, Buffer.from('2233', 'hex'), 0, 2, BASE + 0x10);
        fs.closeSync(mem);
        fs.writeFileSync(path.join(d, 'environ'), 'PATH=/bin\0');
        w.unit(name, { InvocationID: run, ExecMainStartTimestampMonotonic: '1000', MainPID: pid, ActiveState: 'active', Result: 'success', ExecMainCode: '0',
            ExecMainStatus: '0', User: 'me', Group: 'mine' });
        if (name === 'carplay') fs.writeFileSync(p('run', 'carplay.result'), JSON.stringify({ v: 1, pid, applied: true, edits: ['variant'] }) + '\n');
    };
    /* The run ends: its process gone, the unit as systemd leaves it. */
    w.ends = (name, run, pid, how) => {
        cp.execFileSync('rm', ['-rf', p('proc', String(pid))]);
        const end = { crash: ['failed', 'core-dump', '3', '11'], kill: name === 'aapd' ? ['failed', 'signal', '2', '9'] : ['inactive', 'success', '2', '9'],
            exit: ['inactive', 'success', '1', '0'] }[how];
        w.unit(name, { InvocationID: run, ExecMainStartTimestampMonotonic: '1000', MainPID: 0, ActiveState: end[0], Result: end[1], ExecMainCode: end[2],
            ExecMainStatus: end[3], User: 'me', Group: 'mine' });
    };
    /* carplay's patch in memory as patchd leaves it, and this boot armed
     * with it as the boot step leaves it (fields: proven, trial). */
    w.inmem = (fields, fails) => {
        const st = fs.statSync(w.carplay), planSha = sha(Buffer.from(PLAN));
        fs.writeFileSync(p('var', 'inmem-carplay.plan'), PLAN);
        fs.writeFileSync(p('var', 'inmem-carplay.json'), JSON.stringify(Object.assign({ v: 1, enabled: true, target: w.carplay, ino: st.ino, size: st.size,
            mtime: st.mtime.getTime(), sha256: sha(w.bin.carplay.original), build: '00112233', planSha256: planSha, edits: ['variant'], args: ['--panel', 'high'],
            inputs: [], copies: {} }, fields, { at: '2026-01-01T00:00:00.000Z' })) + '\n');
        fs.writeFileSync(p('run', 'carplay.plan'), PLAN);
        fs.writeFileSync(p('run', 'carplay.env'), `LD_PRELOAD=${p('libwocpatch.so')}\nWOC_PATCH_PLAN=${p('run', 'carplay.plan')}\nWOC_PATCH_RESULT=${p('run', 'carplay.result')}\n` +
            `WOC_PATCH_ID=${sha(Buffer.from(planSha))}\n`);
        w.armState('carplay', fields.proven && !fields.trial ? 'proven' : 'unproven', true, fails);
    };
    /* A patch of carplay's file as an earlier release wrote it: the
     * original in our backup with its record, and the patch record. */
    w.filePatch = (fails) => {
        const b = w.bin.carplay;
        fs.writeFileSync(w.carplay, b.patched);
        fs.chmodSync(w.carplay, 0o755);
        fs.writeFileSync(w.carplay + '.woc-orig', b.original, { mode: 0o600 });
        fs.writeFileSync(w.carplay + '.woc-orig.json', JSON.stringify({ target: w.carplay, sha256_original: sha(b.original) }));
        const st = fs.statSync(w.carplay);
        fs.writeFileSync(w.carplay + '.woc-patch.json', JSON.stringify({ patched: true, proven: false, ino: st.ino, size: st.size, mtime: st.mtime.getTime() }) + '\n');
        w.armState('carplay', 'unproven', false, fails);
    };
    /* the counter as the boot step leaves it for this boot */
    w.armState = (name, patch, inMem, fails) => {
        const arm = { boot: BOOT, at: Date.now(), patch, crashes: 0, ran: false, confirmed: false, clean: false, crashKey: 0 };
        if (inMem) arm.inmem = true;
        fs.writeFileSync(p('var', name === 'aapd' ? 'aa-boot-recovery.json' : 'boot-recovery.json'),
            JSON.stringify({ fails: fails || 0, unknown: 0, arm, prev: null, starts: null, ended: null, log: [] }) + '\n');
    };
    /* `systemctl start` runs the unit again as run, pid */
    w.onStart = (name, run, pid) => {
        fs.writeFileSync(p('on-start'), `#!/bin/sh\n[ "$1" = "${name}.service" ] || exit 0\nnode -e ${JSON.stringify(`
            var fs = require('fs'), d = ${JSON.stringify(dir)};
            fs.writeFileSync(d + '/units/${name}.service', 'InvocationID=${run}\\nExecMainStartTimestampMonotonic=2000\\nMainPID=${pid}\\nActiveState=active\\nResult=success\\nExecMainCode=0\\nExecMainStatus=0\\nUser=me\\nGroup=mine\\n');
            fs.mkdirSync(d + '/proc/${pid}');`)}\n`, { mode: 0o755 });
    };

    w.out = '';
    w.start = () => {
        const c = impl.command(w.env);
        w.child = cp.spawn(c.file, c.args, { env: c.env, stdio: ['ignore', 'pipe', 'pipe'] });
        w.child.stdout.on('data', (d) => { w.out += d; });
        w.child.stderr.on('data', (d) => { w.out += d; });
        w.exit = new Promise((r) => w.child.on('exit', (code, signal) => r({ code, signal })));
    };
    w.stop = async () => {
        w.child.kill('SIGTERM');
        const r = await Promise.race([w.exit, sleep(10000).then(() => null)]);
        if (!r) w.child.kill('SIGKILL');
        return r;
    };
    /* the watcher's first look at carplay */
    w.probed = (unit) => until(() => w.calls().some((c) => c.indexOf('show') === 0 && c.indexOf(unit || 'carplay.service') > 0 && /InvocationID/.test(c)), 8000, 'a probe');
    return w;
}

/* What two worlds must agree on: the files as written, with this world's
 * folder, the times and the uptime taken out. */
function outcome(w) {
    const norm = (v) => JSON.parse(JSON.stringify(v === undefined ? null : v).split(w.dir).join('<W>')
        .replace(/\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z/g, '<time>').replace(/ up \d+ s/g, ''));
    const st = (n) => {
        const s = norm(w.state(n));
        if (s && s.arm && typeof s.arm.at === 'number') s.arm.at = 'at';
        if (s && s.prev && typeof s.prev.at === 'number') s.prev.at = 'at';
        return s;
    };
    const lines = w.out.split('\n').filter((l) => / recovery: /.test(l)).map((l) => l.replace(/^\[[^\]]*\] /, '').split(w.dir).join('<W>')
        .replace(/ in \d+ ms/g, ' in <n> ms').replace(/\.tmp\.\d+/g, '.tmp.<pid>'));
    const rec = norm(w.record());
    if (rec) { delete rec.ino; delete rec.mtime; }
    return { carplay: st('carplay'), aapd: st('aapd'), record: rec, armed: w.armed(), started: w.started(),
        carplayFile: sha(fs.readFileSync(w.carplay)) === sha(w.bin.carplay.original) ? 'original' : 'other', log: lines };
}

const cases = [];
function test(name, fn, opts) { cases.push({ name, fn, opts }); }

test('a healthy run of a patch on trial confirms the start and records the patch proven', async (w) => {
    w.inmem({ proven: false, trial: true });
    w.runs('carplay', 'run-1', 4001);
    w.start();
    await until(() => { const s = w.state('carplay'), r = w.record(); return s && s.arm && s.arm.confirmed && r && r.proven === true; }, 10000, 'proven');
    await sleep(300);
    const r = await w.stop();
    assert.deepStrictEqual(r, { code: 0, signal: null });
    const rec = w.record(), st = w.state('carplay');
    assert(rec.proven === true && rec.trial === false && /T/.test(rec.provenAt) && rec.enabled === true, JSON.stringify(rec));
    assert(st.arm.ran === true && st.arm.confirmed === true && st.fails === 0, JSON.stringify(st));
    assert(w.armed(), 'still armed');
});

test('a crash of a patch not proven where recmgr loaded carplay: turned off at once, carplay started again', async (w) => {
    w.inmem({ proven: false, trial: false });
    w.runs('carplay', 'run-1', 4001);
    w.onStart('carplay', 'run-2', 4002);
    w.start();
    await w.probed();
    await sleep(200);
    w.ends('carplay', 'run-1', 4001, 'crash');
    await until(() => w.started().length > 0, 9000, 'the start');
    await sleep(300);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    const rec = w.record(), st = w.state('carplay');
    assert(rec.enabled === false && rec.by === 'recovery' && rec.fails === 1 && rec.why === 'boot', JSON.stringify(rec));
    assert(!w.armed(), 'the next start runs stock');
    assert(st.fails === 0 && st.arm === null && st.ended.run === 'run-1' && st.starts.n === 1, JSON.stringify(st));
    assert.deepStrictEqual(w.started(), ['carplay.service']);
});

test('a crash where recmgr did not load carplay: counted for the boot step, nothing restored or started', async (w) => {
    w.inmem({ proven: true, trial: false });
    w.runs('carplay', 'run-1', 4001);
    w.start();
    await w.probed();
    await sleep(200);
    w.ends('carplay', 'run-1', 4001, 'crash');
    await until(() => { const s = w.state('carplay'); return s && s.arm && s.arm.crashes === 1; }, 5000, 'the crash counted');
    await sleep(600);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    assert(w.armed() && w.record().enabled === true, 'the patch stays');
    assert.deepStrictEqual(w.started(), []);
}, { recmgr: false });

test('a proven patch: the first crash starts carplay again, the second in the same start turns it off', async (w) => {
    w.inmem({ proven: true, trial: false });
    w.runs('carplay', 'run-1', 4001);
    w.onStart('carplay', 'run-2', 4002);
    w.start();
    await w.probed();
    await sleep(200);
    w.ends('carplay', 'run-1', 4001, 'crash');
    await until(() => w.started().length === 1, 9000, 'the first start');
    await until(() => w.calls().filter((c) => /^show carplay\.service .*InvocationID/.test(c)).length >= 3, 5000, 'the new run probed');
    await sleep(200);
    w.ends('carplay', 'run-2', 4002, 'crash');
    await until(() => { const r = w.record(); return r && r.enabled === false; }, 5000, 'turned off');
    await sleep(300);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    const rec = w.record();
    assert(rec.by === 'recovery' && rec.fails === 2 && rec.why === 'boot', JSON.stringify(rec));
});

test('a patch in carplay\'s file crashing: the JavaScript restore writes the original back, / read-only again', async (w) => {
    w.filePatch();
    w.runs('carplay', 'run-1', 4001);
    w.onStart('carplay', 'run-2', 4002);
    w.start();
    await w.probed();
    await sleep(200);
    w.ends('carplay', 'run-1', 4001, 'crash');
    await until(() => fs.readFileSync(w.carplay).equals(w.bin.carplay.original), 8000, 'the original written');
    await until(() => w.started().length > 0, 9000, 'the start');
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    const rec = readJson(w.carplay + '.woc-patch.json');
    assert(rec && rec.patched === false && rec.by === 'recovery' && rec.fails === 1 && rec.why === 'boot', JSON.stringify(rec));
    assert(/remount,rw/.test(fs.readFileSync(w.p('mount.log'), 'utf8')) && /ro 0 0/.test(fs.readFileSync(w.p('mounts'), 'utf8')), '/ read-only again');
});

test('aapd exits: started again 2 s later, its input relays freed first as its own user', async (w) => {
    w.runs('carplay', 'run-c', 4001);
    w.runs('aapd', 'run-a1', 5001);
    w.onStart('aapd', 'run-a2', 5002);
    w.start();
    await w.probed('aapd.service');
    await sleep(200);
    w.ends('aapd', 'run-a1', 5001, 'exit');
    await until(() => w.started().indexOf('aapd.service') >= 0, 8000, 'the start');
    await sleep(300);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    assert(/aapd's input relays: relays: freed 2 \(\d+\) \(as me:mine\)/.test(w.out), w.out);
    assert(/starting aapd in 2 s/.test(w.out), w.out);
    assert.strictEqual(w.state('aapd').starts.n, 1);
}, { aapd: true });

test('aapd killed by another than patchd: started again; carplay killed by patchd: left to patchd', async (w) => {
    w.runs('carplay', 'run-c', 4001);
    w.runs('aapd', 'run-a1', 5001);
    w.onStart('aapd', 'run-a2', 5002);
    fs.writeFileSync(w.p('shm', 'carplay-killed'), 'run-c\n');
    w.start();
    await w.probed('aapd.service');
    await sleep(200);
    w.ends('aapd', 'run-a1', 5001, 'kill');
    w.ends('carplay', 'run-c', 4001, 'kill');
    await until(() => w.started().indexOf('aapd.service') >= 0, 8000, 'the start');
    await sleep(600);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    assert(/aapd \(run run-a1\) was killed/.test(w.out) && !/carplay \(run run-c\) was killed/.test(w.out), w.out);
    assert.deepStrictEqual(w.started(), ['aapd.service']);
    assert.strictEqual(w.state('carplay').ended.run, 'run-c');
}, { aapd: true });

test('aapd crashes in the run a pending change replaced: not counted, started again', async (w) => {
    w.runs('carplay', 'run-c', 4001);
    w.runs('aapd', 'run-a1', 5001);
    w.onStart('aapd', 'run-a2', 5002);
    fs.writeFileSync(w.p('shm', 'aa-pending'), 'apply\n');
    w.start();
    await until(() => w.calls().filter((c) => /aapd\.service/.test(c) && /InvocationID/.test(c)).length >= 1, 8000, 'aapd probed');
    await sleep(200);
    w.ends('aapd', 'run-a1', 5001, 'crash');
    await until(() => w.started().indexOf('aapd.service') >= 0, 8000, 'the start');
    await sleep(300);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    assert(/aapd ran the file a change replaced: not counted/.test(w.out), w.out);
}, { aapd: true });

test('stopped while the system stops: the armed start ended in order', async (w) => {
    w.inmem({ proven: true, trial: false });
    w.runs('carplay', 'run-1', 4001);
    w.start();
    await w.probed();
    await sleep(300);
    fs.writeFileSync(w.p('stopping'), '');
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    const st = w.state('carplay');
    assert(st.arm.clean === true, JSON.stringify(st));
    assert(/carplay: stopped while the system is stopping: this start ended in order/.test(w.out), w.out);
});

test('the state file cannot be written: a crash turns the patch off at once', async (w) => {
    w.inmem({ proven: true, trial: false });
    w.runs('carplay', 'run-1', 4001);
    w.onStart('carplay', 'run-2', 4002);
    w.start();
    await w.probed();
    await sleep(200);
    /* a folder where the state's temporary file goes */
    fs.mkdirSync(w.p('var', 'boot-recovery.json.tmp.' + w.child.pid));
    w.ends('carplay', 'run-1', 4001, 'crash');
    await until(() => { const r = w.record(); return r && r.enabled === false; }, 8000, 'turned off');
    await sleep(300);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    assert(/restoring the original carplay: the boot-recovery state cannot be saved/.test(w.out), w.out);
});

test('a stop as it starts: it ends cleanly, the boot decision made or not begun', async (w) => {
    w.inmem({ proven: true, trial: false });
    w.runs('carplay', 'run-1', 4001);
    w.start();
    await sleep(150);
    assert.deepStrictEqual(await w.stop(), { code: 0, signal: null });
    assert(w.armed() && w.record().enabled === true, 'nothing turned off');
}, { sameLog: false });

test('a stop during a restore of carplay\'s file waits for it: / read-only again, the original whole', async (w) => {
    w.filePatch();
    w.runs('carplay', 'run-1', 4001);
    /* each remount takes a second */
    fs.writeFileSync(w.p('mount'), '#!/bin/sh\nsleep 1\necho "$*" >> "' + w.p('mount.log') + '"\ncase "$*" in *remount,rw*) echo "/dev/root / ext4 rw 0 0" > "' +
        w.p('mounts') + '";; *remount,ro*) echo "/dev/root / ext4 ro 0 0" > "' + w.p('mounts') + '";; esac\n', { mode: 0o755 });
    w.start();
    await w.probed();
    await sleep(200);
    w.ends('carplay', 'run-1', 4001, 'crash');
    await until(() => /restoring the original carplay/.test(w.out), 8000, 'the restore under way');
    const r = await w.stop();
    assert.deepStrictEqual(r, { code: 0, signal: null });
    assert(fs.readFileSync(w.carplay).equals(w.bin.carplay.original), 'the original whole');
    assert(/ro 0 0/.test(fs.readFileSync(w.p('mounts'), 'utf8')), '/ read-only again');
    assert(/restored the original carplay/.test(w.out), w.out);
});

async function main() {
    const impls = watcher.implementations();
    if (impls.length < 2) console.log('note: WOC_WATCHER unset: recovery.js\'s watcher only');
    const only = process.env.TEST_ONLY;
    let failed = 0, ran = 0;
    for (const c of cases.filter((x) => !only || x.name.indexOf(only) >= 0)) {
        ran++;
        try {
            const results = [];
            for (const impl of impls) {
                const w = world(impl, c.opts);
                try { await c.fn(w); } catch (e) { throw new Error(impl.name + ": " + (e && e.message) + "\n--- its log:\n" + w.out); } finally {
                    if (w.child && w.child.exitCode === null && w.child.signalCode === null) w.child.kill('SIGKILL');
                }
                const o = outcome(w);
                /* where the stop lands depends on how fast each starts: what it wrote must agree, not what it said */
                if (c.opts && c.opts.sameLog === false) delete o.log;
                results.push({ name: impl.name, outcome: o });
            }
            for (let i = 1; i < results.length; i++)
                assert.deepStrictEqual(results[i].outcome, results[0].outcome, results[i].name + ' differs from ' + results[0].name);
            console.log('ok   ' + c.name);
        } catch (e) {
            failed++;
            console.log('FAIL ' + c.name + '\n     ' + (e && e.stack));
        }
    }
    console.log(`${ran - failed}/${ran} passed`);
    process.exit(failed ? 1 : 0);
}

main();
