// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* woc-recovery — boot recovery's watcher (waze-on-cluster-recovery.service,
 * PATCH.md "Boot recovery"): it follows carplay, and aapd where the unit has
 * it, for the rest of the boot, records each crash the moment it is seen and
 * a healthy start once the service has run HEALTHY_MS, records a patch on
 * trial proven after such a run, restores at the crash threshold where
 * recmgr loaded the service's entry and starts the service again. It is
 * recovery.js's watcher (its Recovery and watch), rule for rule, on the
 * same files and locks as the boot steps and patchd, which share them.
 *
 * Each service's boot decision, made as the watcher starts (Recovery
 * startBoot with its plan still to make before it and the cluster coding's
 * check after), and a restore of a patch written to a file run as the
 * vetted JavaScript, `node recovery.js watcher-start <service>...` and
 * `node recovery.js restore <service> <fails> <why>`; a patch in memory is
 * turned off here. WOC_NODE and WOC_RECOVERY_JS name the two for tests.
 *
 * It never stops, kills, restarts or reboots anything; the only start is
 * `systemctl start` of the service after a crash or a SIGKILL patchd did not
 * send. A stop waits for a restore in progress, so / is not left writable. */
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstring>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <functional>
#include <limits.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "files.h"
#include "json.h"
#include "sys.h"

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace wocr {

namespace {

const double INF = HUGE_VAL;

/* recovery.js's constants */
const int THRESHOLD_PROVEN = 5, THRESHOLD_UNPROVEN = 3;
const int CRASH_THRESHOLD_PROVEN = 2, CRASH_THRESHOLD_UNPROVEN = 1;
const double LOOK_MS = 60000, PROBE_MS = 5000, ALIVE_PROBE_MS = 60000, PROVE_RETRY_MS = 60000;
const std::vector<double> START_DELAYS_MS = {5000, 15000, 60000};
const std::vector<double> AA_START_DELAYS_MS = {2000, 5000, 15000, 30000, 60000};
const size_t LOG_MAX = 16, LOG_LINE = 240;

double HEALTHY_MS, TICK_MS, STEP_MS, LOCK_WAIT_MS;
std::string SYSTEMCTL, PROC, NODE, RECOVERY_JS, AA_RELAYS, PASSWD, GROUP;

int threshold(const std::string &kind) { return kind == "unproven" ? THRESHOLD_UNPROVEN : THRESHOLD_PROVEN; }
int crashThreshold(const std::string &kind) { return kind == "unproven" ? CRASH_THRESHOLD_UNPROVEN : CRASH_THRESHOLD_PROVEN; }

std::string selfDir() {
    char buf[PATH_MAX];
#ifdef __APPLE__
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) == 0) {
        char real[PATH_MAX];
        if (realpath(buf, real)) return dirname(real);
    }
    return ".";
#else
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    return n > 0 ? dirname(std::string(buf, size_t(n))) : ".";
#endif
}

/* ---- what is watched (recovery.js targets) ---- */

struct Target {
    std::string name, unit, target, state, stateLock, mark, pending, killed;
    std::vector<std::string> backups;
    bool aapd = false;
    /* aapd: restored at its first crash, started after every end, its input
     * relays freed before each start */
    int ownCrashThreshold = 0;
    const std::vector<double> *startDelays = nullptr;
    bool restartOnExit = false, inputRelays = false;
};

struct Info {
    std::string run, state, result, code, status;
    int pid = 0;
    bool started = false;
};

Target makeTarget(const std::string &name) {
    std::string state = env("WOC_RECOVERY_STATE", join(env("WOC_STATE_DIR", "/var/opt/waze-on-cluster"), "boot-recovery.json").c_str());
    std::string sock = env("WOC_PATCH_SOCK", "/dev/shm/waze-on-cluster/patch.sock");
    std::string dir = dirname(state), shm = dirname(sock);
    Target t;
    t.name = name;
    if (name == "aapd") {
        t.aapd = true;
        t.unit = "aapd.service";
        t.target = env("WOC_AAPD", "/usr/bin/aapd");
        std::string conf = env("WOC_AAPD_CONF", "/etc/aapd.conf");
        t.backups = {t.target + ".woc-orig", conf + ".woc-orig"};
        t.state = join(dir, "aa-boot-recovery.json");
        t.stateLock = join(shm, "aa-boot-recovery.json.lock");
        t.mark = join(dir, "shutdown-aapd");
        t.pending = join(shm, "aa-pending");
        t.killed = join(shm, "aapd-killed");
        t.ownCrashThreshold = 1;
        t.startDelays = &AA_START_DELAYS_MS;
        t.restartOnExit = true;
        t.inputRelays = true;
    } else {
        t.unit = "carplay.service";
        t.target = env("WOC_CARPLAY", "/usr/bin/carplay");
        t.backups = {t.target + ".woc-orig"};
        t.state = state;
        t.stateLock = join(shm, basename(state) + ".lock");
        t.mark = join(dir, "shutdown");
        t.pending = join(shm, "activation-pending");
        t.killed = join(shm, "carplay-killed");
    }
    return t;
}

/* a SIGKILL that is no crash: carplay's drop-in makes it a success; aapd's
 * run ends failed with Result=signal */
bool killedRun(const Target &t, const Info &i) {
    bool sig9 = i.code == "2" && i.status == "9";
    if (t.aapd) return (i.state == "failed" || i.state == "inactive") && i.result == "signal" && sig9;
    return i.state == "inactive" && i.result == "success" && sig9;
}

/* diskPatchKind: "none", "original", "proven", "unproven" or "unknown" */
std::string diskPatchKind(const Target &t) {
    bool any = false;
    for (const auto &b : t.backups) any = any || exists(b);
    if (!any) return "none";
    Json rec = patchRecord(t.target);
    return rec.undef() ? "unknown" : !rec["patched"].truthy() ? "original" : rec["proven"].truthy() ? "proven" : "unproven";
}

std::string patchKind(const Target &t) {
    std::string k = inmemKind(t.name);
    return !k.empty() ? k : diskPatchKind(t);
}

/* the shutdown mark of boot id, as markOf reads it: whether there is one */
bool markOf(const Target &t, const std::string &id) {
    std::string text = readText(t.mark);
    size_t sp = text.find(' ');
    if (sp == std::string::npos || sp == 0) return false;
    std::string first = text.substr(0, sp);
    for (char c : first) if (c == ' ' || (c >= '\t' && c <= '\r')) return false;
    std::string rest = text.substr(sp + 1);
    size_t i = 0;
    bool state = false;
    for (const char *w : {"running", "failed", "stopped"})
        if (rest.compare(0, strlen(w), w) == 0) { i = strlen(w); state = true; break; }
    if (!state) return false;
    if (rest.compare(i, 6, " crash") == 0) i += 6;
    if (rest.compare(i, 4, " ran") == 0) i += 4;
    if (rest.compare(i, 4, " up ") == 0 && i + 4 < rest.size() && isdigit((unsigned char)rest[i + 4])) {
        i += 4;
        while (i < rest.size() && isdigit((unsigned char)rest[i])) i++;
    }
    for (; i < rest.size(); i++) if (!(rest[i] == ' ' || (rest[i] >= '\t' && rest[i] <= '\r'))) return false;
    return first == id;
}

/* ---- systemd (recovery.js probeTarget, realSystemState, startTarget) ---- */

std::string showProp(const std::string &text, const std::string &k) {
    size_t at = 0;
    for (;;) {
        size_t e = text.find('\n', at);
        std::string line = text.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (line.compare(0, k.size() + 1, k + "=") == 0) return trim(line.substr(k.size() + 1));
        if (e == std::string::npos) return "";
        at = e + 1;
    }
}

Info parseShow(const std::string &text) {
    Info i;
    std::string start = showProp(text, "ExecMainStartTimestampMonotonic");
    i.run = showProp(text, "InvocationID");
    if (i.run.empty() && !start.empty() && start != "0") i.run = "t" + start;
    long long pid;
    i.pid = parseIntJs(showProp(text, "MainPID"), pid) ? int(pid) : 0;
    i.state = showProp(text, "ActiveState");
    i.result = showProp(text, "Result");
    i.code = showProp(text, "ExecMainCode");
    i.status = showProp(text, "ExecMainStatus");
    i.started = !start.empty() && start != "0";
    return i;
}

const std::vector<std::string> SHOW_PROPS = {"-p", "InvocationID", "-p", "ExecMainStartTimestampMonotonic", "-p", "MainPID", "-p",
                                             "ActiveState", "-p", "Result", "-p", "ExecMainCode", "-p", "ExecMainStatus"};

void execFile(const std::string &file, const std::vector<std::string> &args, double timeoutMs, std::function<void(const ExecResult &)> cb) {
    ExecOpts o;
    o.timeoutMs = timeoutMs;
    Loop::get().exec(file, args, o, cb);
}

void probeTargets(const std::vector<const Target *> &list, std::function<void(std::vector<Info>)> cb) {
    std::vector<std::string> args = {"show"};
    for (auto *t : list) args.push_back(t->unit);
    args.insert(args.end(), SHOW_PROPS.begin(), SHOW_PROPS.end());
    size_t n = list.size();
    execFile(SYSTEMCTL, args, STEP_MS, [cb, n](const ExecResult &r) {
        std::vector<Info> out;
        if (n == 1) { out.push_back(parseShow(r.out)); cb(out); return; }
        /* blocks separated by a blank line, in the units' order */
        std::string all = trim(r.out);
        std::vector<std::string> blocks;
        size_t at = 0;
        while (at <= all.size()) {
            size_t e = all.find("\n\n", at);
            if (e == std::string::npos) { blocks.push_back(all.substr(at)); break; }
            blocks.push_back(all.substr(at, e - at));
            at = e;
            while (at < all.size() && all[at] == '\n') at++;
        }
        for (size_t k = 0; k < n; k++) out.push_back(parseShow(k < blocks.size() ? blocks[k] : ""));
        cb(out);
    });
}

bool lineMatches(const std::string &text, const std::function<bool(const std::string &)> &f) {
    size_t at = 0;
    for (;;) {
        size_t e = text.find('\n', at);
        if (f(text.substr(at, e == std::string::npos ? std::string::npos : e - at))) return true;
        if (e == std::string::npos) return false;
        at = e + 1;
    }
}

void systemState(std::function<void(const std::string &)> cb) {
    execFile(SYSTEMCTL, {"show", "shutdown.target", "var-opt-ro.service", "-p", "ActiveState", "-p", "Job"}, STEP_MS, [cb](const ExecResult &r) {
        bool stopping = lineMatches(r.out, [](const std::string &l) {
            if (l.compare(0, 4, "Job=") == 0 && l.size() > 4) {
                size_t k = 4;
                while (k < l.size() && isdigit((unsigned char)l[k])) k++;
                if (k > 4) return true;
            }
            return l == "ActiveState=active" || l == "ActiveState=activating";
        });
        if (stopping) { cb("stopping"); return; }
        execFile(SYSTEMCTL, {"is-system-running"}, STEP_MS, [cb](const ExecResult &r2) { cb(trim(r2.out)); });
    });
}

/* ---- aapd's input relays (recovery.js freeInputRelays, serviceIds) ---- */

struct Ids { std::string err, user, group; long uid = 0, gid = 0; };

Ids serviceIds(const std::string &show, const std::string &passwd, const std::string &group) {
    auto entry = [](const std::string &text, const std::string &name) {
        std::vector<std::string> f;
        size_t at = 0;
        for (;;) {
            size_t e = text.find('\n', at);
            std::string line = text.substr(at, e == std::string::npos ? std::string::npos : e - at);
            if (line.substr(0, line.find(':')) == name) {
                size_t b = 0;
                for (;;) {
                    size_t c = line.find(':', b);
                    f.push_back(line.substr(b, c == std::string::npos ? std::string::npos : c - b));
                    if (c == std::string::npos) break;
                    b = c + 1;
                }
                return f;
            }
            if (e == std::string::npos) return f;
            at = e + 1;
        }
    };
    auto digits = [](const std::string &s) {
        if (s.empty()) return false;
        for (char c : s) if (!isdigit((unsigned char)c)) return false;
        return true;
    };
    Ids id;
    std::string user = showProp(show, "User"), gname = showProp(show, "Group");
    if (user.empty()) { id.err = "no User="; return id; }
    auto pw = entry(passwd, user);
    if (pw.empty() || !digits(pw.size() > 2 ? pw[2] : "") || !digits(pw.size() > 3 ? pw[3] : "")) { id.err = "no user " + user; return id; }
    long gid = std::stol(pw[3]);
    if (!gname.empty()) {
        auto gr = entry(group, gname);
        if (gr.empty() || !digits(gr.size() > 2 ? gr[2] : "")) { id.err = "no group " + gname; return id; }
        gid = std::stol(gr[2]);
    }
    id.user = user;
    id.group = gname.empty() ? std::to_string(gid) : gname;
    id.uid = std::stol(pw[2]);
    id.gid = gid;
    return id;
}

const double AA_RELAYS_MS = 10000;

void freeInputRelays(const Target &t, std::function<void(const std::string &err, const std::string &said)> cb) {
    std::string unit = t.unit;
    execFile(SYSTEMCTL, {"show", unit, "-p", "User", "-p", "Group"}, STEP_MS, [cb, unit](const ExecResult &r) {
        Ids id = serviceIds(r.out, readText(PASSWD), readText(GROUP));
        if (!id.err.empty()) {
            std::string m = r.failed() ? r.message(SYSTEMCTL, {"show", unit, "-p", "User", "-p", "Group"}) : "";
            cb(unit + ": " + id.err + (m.empty() ? "" : " (" + m.substr(0, m.find('\n')) + ")"), "");
            return;
        }
        if (!exists(AA_RELAYS)) { cb(AA_RELAYS + " is missing", ""); return; }
        std::string as = " (as " + id.user + ":" + id.group + ")";
        ExecOpts o;
        o.timeoutMs = AA_RELAYS_MS;
        o.killSignal = SIGKILL;
        o.asUser = true;
        o.uid = uid_t(id.uid);
        o.gid = gid_t(id.gid);
        Loop::get().exec(AA_RELAYS, {}, o, [cb, as](const ExecResult &r2) {
            std::string said;
            size_t at = 0;
            const std::string &out = r2.out;
            for (;;) {
                size_t e = out.find('\n', at);
                std::string l = out.substr(at, e == std::string::npos ? std::string::npos : e - at);
                if (l.compare(0, 5, "relay") == 0 && l.size() > 5 &&
                    (l[5] == ' ' || l[5] == ':' || (l[5] == 's' && l.size() > 6 && (l[6] == ' ' || l[6] == ':'))))
                    said += (said.empty() ? "" : "; ") + l;
                if (e == std::string::npos) break;
                at = e + 1;
            }
            if (said.empty()) said = "nothing";
            if (!r2.failed()) { cb("", said + as); return; }
            std::string why = r2.killed ? "no answer within " + std::to_string(int(AA_RELAYS_MS / 1000)) + " s"
                              : r2.spawnErr.set() ? r2.spawnErr.message
                              : r2.code >= 0 ? "status " + std::to_string(r2.code)
                              : r2.signal ? std::string("ended by ") + signalName(r2.signal)
                              : "failed";
            cb(why + ": " + said + as, "");
        });
    });
}

/* ---- the counter's file (Recovery _load, _save, the state lock) ---- */

struct State {
    double fails = 0, unknown = 0;
    Json arm, prev, starts, ended;   /* null or an object */
    std::vector<std::string> log;
    bool read = false;
};

double numOr0(const Json &j) { return j.isNum() && !std::isnan(j.n) ? j.n : 0; }

/* normArm: the arm as every release since 0.7.6 writes it */
Json normArm(const Json &a) {
    if (!a.objectLike()) return Json::null();
    Json r = Json::object();
    r.set("boot", a["boot"]);
    r.set("at", a["at"].truthy() ? a["at"] : Json::num(0));
    r.set("patch", a["patch"].truthy() ? a["patch"] : Json::str("unknown"));
    r.set("crashes", a["crashes"].truthy() ? a["crashes"] : Json::num(0));
    r.set("ran", Json::boolean(a["ran"].truthy()));
    r.set("confirmed", Json::boolean(a["confirmed"].truthy() || a["state"].strIs("confirmed")));
    r.set("crashKey", a["crashKey"].isNum() ? a["crashKey"] : Json::null());
    r.set("clean", Json::boolean(a["clean"].truthy() || a["state"].strIs("clean")));
    r.set("own", Json::boolean(a["own"].truthy()));
    r.set("inmem", Json::boolean(a["inmem"].truthy()));
    return r;
}

Json newArm(const std::string &id, const std::string &patch, bool inMem, double at) {
    Json a = Json::object();
    a.set("boot", Json::str(id));
    a.set("at", Json::num(at));
    a.set("patch", Json::str(patch));
    a.set("crashes", Json::num(0));
    a.set("ran", Json::boolean(false));
    a.set("confirmed", Json::boolean(false));
    a.set("clean", Json::boolean(false));
    if (inMem) a.set("inmem", Json::boolean(true));
    return a;
}

std::vector<std::string> logOf(const Json &st) {
    std::vector<std::string> out;
    if (st["log"].t == Json::Arr)
        for (const auto &l : st["log"].a) if (l.isStr()) out.push_back(l.s);
    if (out.size() > LOG_MAX) out.erase(out.begin(), out.end() - LOG_MAX);
    return out;
}

void note(State &st, const std::string &bootIdV, const std::string &what) {
    long long up = -1;
    bool hasUp = parseIntJs(readText("/proc/uptime"), up);
    std::string id = bootIdV.empty() ? "?" : bootIdV;
    std::string line = isoNow() + " boot " + sliceUnits(id, 8) + (hasUp && up >= 0 ? " up " + std::to_string(up) + " s" : "") + ": " + what;
    st.log.push_back(sliceUnits(line, LOG_LINE));
    if (st.log.size() > LOG_MAX) st.log.erase(st.log.begin(), st.log.end() - LOG_MAX);
}

class Recovery;
std::vector<Recovery *> g_recs;

class Recovery {
public:
    explicit Recovery(const Target &t) : t_(t) {
        statePath_ = t.state;
        lockPath_ = t.stateLock.empty() ? statePath_ + ".lock" : t.stateLock;
        bootId_ = bootId();
    }

    const Target &target() const { return t_; }
    bool watching = false, restoring = false, busy = false;

    /* ---- the state lock: one read-modify-write per turn of the loop ---- */
    void stateLock() {
        if (stateLocked_) return;
        double deadline = monoMs() + LOCK_WAIT_MS;
        unsigned long long blankIno = 0;
        bool blankSeen = false;
        double blankSince = 0;
        std::string pid = std::to_string(getpid());
        for (;;) {
            int fd = open(lockPath_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            if (fd >= 0) {
                bool wrote = write(fd, pid.data(), pid.size()) == ssize_t(pid.size());
                close(fd);
                if (!wrote) unlink(lockPath_.c_str());
                break;
            }
            if (errno == ENOENT) {
                std::string dir = dirname(lockPath_);
                if (mkdir(dir.c_str(), 0755) == 0) chmod(dir.c_str(), 0755);
                else if (errno != EEXIST) return;
                continue;
            }
            if (errno != EEXIST) return;
            long long holder = 0;
            bool blank = !(parseIntJs(readText(lockPath_), holder) && holder > 0);
            Stat st0;
            if (!statOf(lockPath_, st0)) continue;
            double now = monoMs();
            if (blank) {
                if (!blankSeen || blankIno != st0.ino) { blankSeen = true; blankIno = st0.ino; blankSince = now; }
            } else blankSeen = false;
            bool blankStale = blank && (now - blankSince > 1000 || wallMs() - double(st0.mtimeMs) > 1000);
            bool alive = !blank && (kill(pid_t(holder), 0) == 0 || errno == EPERM);
            bool stale = holder == getpid() || blankStale || (!blank && !alive), late = now >= deadline;
            if (stale || late) {
                if (late && !stale) log_(basename(lockPath_) + " held by " + std::to_string(holder) + " for " + std::to_string(long(LOCK_WAIT_MS)) + " ms: taken over");
                Stat st1;
                long long cur = 0;
                if (statOf(lockPath_, st1)) {
                    bool curPid = parseIntJs(readText(lockPath_), cur) && cur > 0;
                    if (st1.ino == st0.ino && st1.mtimeMs == st0.mtimeMs && (blank ? !curPid : cur == holder) && unlink(lockPath_.c_str()) != 0 &&
                        errno != ENOENT)
                        return;
                } else if (errno != ENOENT) return;
                if (late) deadline = monoMs() + LOCK_WAIT_MS;
                blankSeen = false;
                continue;
            }
            usleep(10000);
        }
        stateLocked_ = true;
    }
    void stateUnlock() {
        if (!stateLocked_) return;
        stateLocked_ = false;
        if (readText(lockPath_) == std::to_string(getpid())) unlink(lockPath_.c_str());
    }

    State load() {
        stateLock();
        State st;
        std::string text;
        Err e;
        if (!readFile(statePath_, text, &e)) { st.read = e.code == "ENOENT"; st.arm = st.prev = st.starts = st.ended = Json::null(); return st; }
        Json j;
        if (!Json::parse(text, j) || !j.objectLike()) { st.arm = st.prev = st.starts = st.ended = Json::null(); return st; }
        bool legacy = !j.has("unknown");
        st.fails = legacy ? 0 : numOr0(j["fails"]);
        st.unknown = legacy ? 0 : numOr0(j["unknown"]);
        st.arm = normArm(j["arm"]);
        st.prev = normArm(j["prev"]);
        st.starts = j["starts"].truthy() ? j["starts"] : Json::null();
        st.ended = j["ended"].truthy() ? j["ended"] : Json::null();
        st.log = logOf(j);
        st.read = true;
        return st;
    }

    bool save(State &st, bool quiet = false) {
        stateLock();
        std::string dir = dirname(statePath_), tmp = statePath_ + ".tmp." + std::to_string(getpid());
        std::vector<std::string> logv = st.log;
        if (logv.size() > LOG_MAX) logv.erase(logv.begin(), logv.end() - LOG_MAX);
        auto write = [&](const std::vector<std::string> &entries, Err &e) -> bool {
            if (!mkdirOne(dir, 0755, &e)) return false;
            Json o = Json::object();
            o.set("fails", Json::num(st.fails));
            o.set("unknown", Json::num(st.unknown));
            o.set("arm", st.arm.truthy() ? st.arm : Json::null());
            o.set("prev", st.prev.truthy() ? st.prev : Json::null());
            o.set("starts", st.starts.truthy() ? st.starts : Json::null());
            o.set("ended", st.ended.truthy() ? st.ended : Json::null());
            Json l = Json::array();
            for (const auto &s : entries) l.a.push_back(Json::str(s));
            o.set("log", l);
            std::string data = o.dump() + "\n";
            int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd < 0) { e = sysErr(errno, "open", tmp); return false; }
            size_t off = 0;
            while (off < data.size()) {
                ssize_t n = ::write(fd, data.data() + off, data.size() - off);
                if (n < 0) { if (errno == EINTR) continue; e = sysErr(errno, "write", tmp); close(fd); return false; }
                off += size_t(n);
            }
            if (fsync(fd) != 0) { e = sysErr(errno, "fsync", tmp); close(fd); return false; }
            close(fd);
            if (rename(tmp.c_str(), statePath_.c_str()) != 0) { e = sysErr(errno, "rename", tmp, statePath_); return false; }
            return true;
        };
        Err e;
        if (!write(logv, e)) {
            Err e2;
            if (logv.empty() || (unlink(tmp.c_str()), !write({}, e2))) {
                Err fin = logv.empty() ? e : e2;
                unlink(tmp.c_str());
                if (!quiet) log_("could not persist state: " + fin.message);
                saveError_ = fin.code;
                return false;
            }
            st.log.clear();
            if (!quiet) log_("state saved without its log (" + e.message + ")");
        }
        Err se;
        fsyncPath(dir, &se);
        if (se.set()) log_("could not sync " + dir + ": " + se.message);
        return true;
    }

    bool armed(const State &st) const { return st.arm.truthy() && st.arm["boot"].strIs(bootId_); }
    bool thisBoot(const Json &rec) const { return rec.truthy() && rec["boot"].strIs(bootId_); }

    /* resetCount's part kept in memory: the file's is the decision's */
    void resetCrashes() { crashes_ = 0; }

    void clear(const std::string &what) {
        State st = load();
        if (!what.empty()) note(st, bootId_, what);
        st.fails = 0;
        st.unknown = 0;
        st.arm = Json::null();
        crashes_ = 0;
        save(st);
    }

    void whenRestored(std::function<void()> cb) {
        if (restoring) restored_.push_back(cb);
        else cb();
    }

    /* ---- one watcher poll ---- */
    double probeInterval() const {
        if (pid_) return ALIVE_PROBE_MS;
        return std::min(ALIVE_PROBE_MS, PROBE_MS * std::pow(2.0, std::max(0, downProbes_ - 3)));
    }
    bool aliveNow(int pid) const { return exists(join(PROC, std::to_string(pid))); }
    bool needsProbe(double now) const {
        if (busy || restoring) return false;
        if (hasStartAt_ && now >= startAt_) return false;
        bool fresh = now - lastProbe_ < probeInterval();
        return !(fresh && (!pid_ || aliveNow(pid_)));
    }

    void tick() {
        if (busy || restoring) return;
        double now = monoMs();
        if (hasStartAt_ && now >= startAt_) { startDue(); return; }
        bool fresh = now - lastProbe_ < probeInterval();
        if (fresh && (!pid_ || aliveNow(pid_))) { healthy(now); return; }
        busy = true;
        probeTargets({&t_}, [this, now](std::vector<Info> infos) { onProbe(infos[0], now); });
    }

    void onProbe(const Info &info, double now) {
        lastProbe_ = now;
        /* patchd writes its pending marker only while a run is up, which
         * keeps the file it replaced: the run of the first probe that sees
         * the marker */
        if (t_.restartOnExit) {
            if (!exists(t_.pending)) hasPendingRun_ = false;
            else if (!hasPendingRun_) { hasPendingRun_ = true; pendingRun_ = info.run.empty() ? "-" : info.run; }
        }
        if (info.state == "active") {
            if (info.run != run_) { run_ = info.run; hasActiveSince_ = true; activeSince_ = now; lookedAt_ = -INF; ran(); }
            pid_ = info.pid;
            downProbes_ = 0;
        } else {
            run_.clear();
            pid_ = 0;
            hasActiveSince_ = false;
            downProbes_++;
        }
        bool killed = killedRun(t_, info);
        bool ended = !killed && (info.state == "failed" || (info.state == "inactive" && !info.result.empty() && info.result != "success"));
        bool exited = !killed && !ended && t_.restartOnExit && info.state == "inactive" && info.result == "success" && info.started;
        if (!(ended || killed || exited) || info.run.empty() || handled(info.run)) { busy = false; healthy(now); return; }
        markHandled(info.run);
        if (info.run == trim(readText(t_.killed))) { busy = false; return; }
        systemState([this, info, killed, exited](const std::string &sys) {
            /* an end while the head unit shuts down, its mark already written, is no crash */
            if (sys == "stopping" || markOf(t_, bootId_)) { busy = false; return; }
            if (killed) { onKill(info); return; }
            if (exited) { onExit(info); return; }
            onCrash(info);
        });
    }

    bool handled(const std::string &run) {
        Json e = load().ended;
        return run == ended_ || (thisBoot(e) && e["run"].strIs(run));
    }
    void markHandled(const std::string &run) {
        ended_ = run;
        State st = load();
        Json e = Json::object();
        e.set("boot", Json::str(bootId_));
        e.set("run", Json::str(run));
        st.ended = e;
        save(st);
    }
    void ran() {
        State st = load();
        if (armed(st) && !st.arm["ran"].truthy()) { st.arm.set("ran", Json::boolean(true)); save(st); }
    }

    /* the run of the target's own file the record describes */
    bool runsTarget() {
        Json rec = inmemCurrent(t_.name);
        if (rec.undef()) return inUse(t_.target);
        Json r = inmemResult(t_.name);
        if (!r.truthy() || !r["applied"].isTrue() || !(r["pid"].isNum() && r["pid"].n == double(pid_))) return false;
        if (inmemMemState(t_.name, pid_) != "patched") return false;
        return inmemTarget(t_.name).copies.empty() || inmemRunningId(pid_) == inmemPatchId(rec);
    }

    std::string healthy(double now) {
        if (!hasActiveSince_ || now - activeSince_ < HEALTHY_MS) return "watch";
        if (hasSettled_ && settled_ == run_ && now - lookedAt_ < LOOK_MS) return "watch";
        State st = load();
        std::string action = "watch";
        bool settled = st.read;
        /* aapd: a healthy run makes its next start after an end quick again */
        if (t_.startDelays && startsThisBoot() > 0) {
            starts_ = 0;
            Json s = Json::object();
            s.set("boot", Json::str(bootId_));
            s.set("n", Json::num(0));
            st.starts = s;
            settled = save(st) && settled;
        }
        bool isArmed = armed(st), ofPatch = isArmed && (!st.arm["inmem"].truthy() || runsTarget());
        if (ofPatch && !st.arm["confirmed"].truthy()) {
            st.arm.set("confirmed", Json::boolean(true));
            log_(t_.name + " healthy");
            action = "confirmed";
            settled = save(st) && settled;
        }
        if (now - lookedAt_ >= LOOK_MS) lookedAt_ = now;
        bool notSettled = !hasSettled_ || settled_ != run_;
        bool trialRunDiff = !hasTrialRun_ || trialRun_ != run_;
        if ((notSettled || (ofPatch && trialRunDiff)) && trial(now, st)) settled = false;
        if (settled) {
            hasSettled_ = true;
            settled_ = run_;
            if (ofPatch) { hasTrialRun_ = true; trialRun_ = run_; }
        }
        return action;
    }

    /* a patch on trial that this healthy run runs is recorded proven, in a clean boot only */
    bool trial(double now, const State &st) {
        Json im = inmemCurrent(t_.name);
        if (im.undef() || !im["trial"].truthy()) return false;
        if (!armed(st) || st.fails || numOr0(st.arm["crashes"]) || crashes_) {
            log_(t_.name + " ran its patch healthy, but this boot is not clean (" +
                 (!armed(st) ? std::string("not armed") : "failed starts and crashes " + num(st.fails + std::max(numOr0(st.arm["crashes"]), double(crashes_)))) +
                 "): the patch stays on trial");
            return false;
        }
        if (now < proveAt_) return true;
        if (!runsTarget()) return false;
        restoring = true;
        std::string err;
        bool wrote = prove(err);
        restoring = false;
        if (!err.empty()) {
            proveAt_ = monoMs() + PROVE_RETRY_MS;
            log_(t_.name + " ran its patch healthy; recording it proven failed: " + err + "; trying again in " + std::to_string(long(PROVE_RETRY_MS / 1000)) + " s");
        } else if (wrote) log_(t_.name + " ran its patch healthy: the patch is recorded proven");
        auto waiting = restored_;
        restored_.clear();
        for (auto &f : waiting) f();
        return true;
    }

    /* proveInmem: the record says proven, under the remount lock; / is not remounted */
    bool prove(std::string &err) {
        if (!remountTryAcquire()) { err = "remount lock held; deferring"; return false; }
        bool wrote = false;
        Json rec = inmemCurrent(t_.name);
        if (!rec.undef() && rec["trial"].isTrue() && runsTarget()) {
            Json f = Json::object();
            f.set("proven", Json::boolean(true));
            f.set("trial", Json::boolean(false));
            f.set("provenAt", Json::str(isoNow()));
            std::string e;
            if (inmemUpdate(t_.name, f, e)) wrote = true;
            else err = "writing: " + e;
        }
        remountRelease();
        return wrote;
    }

    /* a crash: recorded at once, restored at the threshold where recmgr
     * loaded the entry, then the service started again */
    void onCrash(const Info &info) {
        bool loaded = recmgrLoadedOrSeen(t_.name);
        auto done = [this]() { busy = false; };
        auto next = [this, loaded, done]() { if (loaded) scheduleStart(); done(); };
        log_(t_.name + " (run " + info.run + ") ended: " + info.result);
        if (hasPendingRun_ && info.run == pendingRun_) {
            log_(t_.name + " ran the file a change replaced: not counted; the start runs " + t_.target + " as it is now");
            next();
            return;
        }
        crashes_++;
        State st = load();
        bool saved = true;
        if (armed(st)) {
            st.arm.set("crashes", Json::num(std::max(numOr0(st.arm["crashes"]) + 1, double(crashes_))));
            note(st, bootId_, t_.name + " ended: " + info.result + (!info.code.empty() ? " (code " + info.code + ", status " + info.status + ")" : ""));
            saved = save(st);
        }
        auto goingDown = [&]() {
            if (saved || saveError_ != "EROFS") return false;
            log_("/var/opt is read-only: the head unit is going down; the boot step counts this at the next start");
            done();
            return true;
        };
        if (goingDown()) return;
        if (saved && !loaded) {
            log_("recmgr did not load a " + t_.name + " entry this boot: the boot step decides at the next start");
            done();
            return;
        }
        std::string kind = patchKind(t_);
        if (kind == "none" || kind == "original") { clear(""); next(); return; }
        if (!armed(st)) {
            st.arm = newArm(bootId_, kind, false, wallMs());
            st.arm.set("crashes", Json::num(crashes_));
            saved = save(st);
        }
        if (goingDown()) return;
        double now = std::max(numOr0(st.arm["crashes"]), double(crashes_)), total = st.fails + now;
        double limit = std::min(double(threshold(kind)), t_.ownCrashThreshold ? double(t_.ownCrashThreshold) : INF);
        log_(t_.name + " crashes while patched: " + num(total));
        if (saved && total < limit && now < crashThreshold(kind)) { next(); return; }
        /* restored for this start's crashes before the count's threshold:
         * the count is raised to it, so a restore that fails is tried
         * again by the next boot step */
        if (saved && total < limit) { st.fails = limit - now; saved = save(st); }
        restoreWith(total, saved, [next]() { next(); }, t_.ownCrashThreshold ? "crash" : "boot");
    }

    void onKill(const Info &info) {
        log_(t_.name + " (run " + info.run + ") was killed");
        if (recmgrLoadedOrSeen(t_.name)) scheduleStart();
        busy = false;
    }
    void onExit(const Info &info) {
        log_(t_.name + " (run " + info.run + ") exited");
        if (recmgrLoadedOrSeen(t_.name)) scheduleStart();
        busy = false;
    }

    /* the restore at the threshold, or because the count could not be saved */
    void restoreWith(double fails, bool saved, std::function<void()> cb, const std::string &why) {
        std::string n = t_.name;
        double t0 = monoMs();
        log_(saved ? "restoring the original " + n + " after " + num(fails) + " failed patched boots or crashes"
                   : "restoring the original " + n + ": the boot-recovery state cannot be saved");
        restoring = true;
        bool inMem = !inmemKind(t_.name).empty();
        auto after = [this, n, inMem, fails, why, t0, cb](const std::string &err, const std::string &outcome) {
            restoring = false;
            if (!err.empty()) {
                log_("boot recovery restore failed: " + err + "; " + n + " starts as it is");
            } else {
                log_(inMem && outcome == "restored" ? "turned the in-memory patch of " + n + " off: its next start runs it as it ships; its Patch button applies it again"
                     : outcome == "restored" ? "restored the original " + n + " in " + std::to_string(long(std::round(monoMs() - t0))) +
                                                   " ms; its patch is off until its Patch button applies it" +
                                                   (t_.ownCrashThreshold ? " or an update brings a newer patch" : "")
                     : outcome == "other" ? n + " is another build than our backup (a firmware update): not ours to restore"
                     : n + " is the original already");
                clear(outcome != "restored" ? ""
                      : why == "file" ? n + ": a patch in its files put back as they ship"
                      : n + ": patch " + (inMem ? "turned off" : "restored") + " after " + num(fails) + " failed starts or crashes" +
                            (why == "crash" ? " (its own crash)" : ""));
            }
            cb();
            auto waiting = restored_;
            restored_.clear();
            for (auto &f : waiting) f();
        };
        if (inMem) {
            /* disarmTarget: the next start of this boot runs stock, then the record is turned off */
            if (!inmemDisarm(t_.name)) { after("could not remove " + inmemTarget(t_.name).env, ""); return; }
            Json f = Json::object();
            f.set("by", Json::str("recovery"));
            f.set("fails", Json::num(fails));
            f.set("why", Json::str(why.empty() ? "boot" : why));
            std::string e;
            if (!inmemDisable(t_.name, f, e)) { after("the next start is stock; turning the patch off failed: " + e, ""); return; }
            after("", "restored");
            return;
        }
        /* a patch written to the files: the JavaScript restore (restoreTarget) */
        auto res = std::make_shared<Json>();
        ExecOpts o;
        o.inherit = true;
        o.onLine = [res](const std::string &l) { Json j; if (Json::parse(l, j) && j.isObj()) *res = j; };
        Loop::get().exec(NODE, {RECOVERY_JS, "restore", t_.name, num(fails), why}, o, [res, after](const ExecResult &r) {
            if (res->isObj()) { after((*res)["err"].isStr() ? (*res)["err"].s : "", (*res)["outcome"].isStr() ? (*res)["outcome"].s : ""); return; }
            after("the restore did not finish (" + (r.spawnErr.set() ? r.spawnErr.message : r.signal ? std::string(signalName(r.signal)) : "status " + std::to_string(r.code)) + ")", "");
        });
    }

    /* ---- starts after an end ---- */
    int startsThisBoot() {
        Json s = load().starts;
        return std::max(thisBoot(s) ? int(numOr0(s["n"])) : 0, starts_);
    }
    void scheduleStart() {
        int n = startsThisBoot();
        const std::vector<double> *d = t_.startDelays;
        if (!d && size_t(n) >= START_DELAYS_MS.size()) {
            log_(t_.name + " stays down: started " + std::to_string(n) + " times this boot already");
            return;
        }
        double delay = d ? (*d)[std::min(size_t(n), d->size() - 1)] : START_DELAYS_MS[size_t(n)];
        if (d) log_("starting " + t_.name + " in " + num(delay / 1000) + " s");
        hasStartAt_ = true;
        startAt_ = monoMs() + delay;
    }
    void startDue() {
        busy = true;
        auto done = [this]() { busy = false; };
        probeTargets({&t_}, [this, done](std::vector<Info> infos) {
            Info info = infos[0];
            if (info.state == "active" || info.state == "activating") { hasStartAt_ = false; done(); return; }
            systemState([this, info, done](const std::string &sys) {
                if (sys == "stopping") { hasStartAt_ = false; done(); return; }
                beforeStart(info, [this, done]() { startNow(done); });
            });
        });
    }
    void beforeStart(const Info &info, std::function<void()> cb) {
        if (!t_.inputRelays || (info.state != "inactive" && info.state != "failed") || (hasRelaysFor_ && relaysFor_ == startAt_)) { cb(); return; }
        hasRelaysFor_ = true;
        relaysFor_ = startAt_;
        freeInputRelays(t_, [this, cb](const std::string &err, const std::string &said) {
            log_(t_.name + "'s input relays: " + (err.empty() ? said : "not freed: " + err));
            cb();
        });
    }
    void startNow(std::function<void()> done) {
        if (!remountTryAcquire()) { done(); return; }
        int n = startsThisBoot() + 1;
        starts_ = n;
        State st = load();
        Json s = Json::object();
        s.set("boot", Json::str(bootId_));
        s.set("n", Json::num(n));
        st.starts = s;
        save(st);
        hasStartAt_ = false;
        log_("starting " + t_.name + " (start " + std::to_string(n) + (t_.startDelays ? " since its last healthy run" : " this boot") + ")");
        std::string unit = t_.unit;
        execFile(SYSTEMCTL, {"start", unit}, 30000, [this, done, unit](const ExecResult &r) {
            remountRelease();
            if (r.failed()) log_("starting " + t_.name + " failed: " + r.message(SYSTEMCTL, {"start", unit}));
            if (r.failed() && t_.startDelays) scheduleStart();
            downProbes_ = 0;
            lastProbe_ = -INF;
            done();
        });
    }

    /* SIGTERM while the system stops (an orderly reboot) exempts a boot with no crash */
    void onShutdown(std::function<void()> cb) {
        State st = load();
        if (!armed(st) || numOr0(st.arm["crashes"]) || crashes_ || st.arm["clean"].truthy()) { cb(); return; }
        systemState([this, cb](const std::string &sys) {
            if (sys == "stopping") {
                State now = load();
                if (armed(now)) { now.arm.set("clean", Json::boolean(true)); save(now); }
            }
            log_(t_.name + ": stopped while the system is " + (sys.empty() ? std::string("unknown") : sys) +
                 (sys == "stopping" ? ": this start ended in order" : ""));
            cb();
        });
    }

    bool defaultProbe = true;

private:
    static std::string num(double v) { return Json::num(v).dump(); }
    void log_(const std::string &l) { logLine(l); }

    Target t_;
    std::string statePath_, lockPath_, bootId_;
    bool stateLocked_ = false;
    std::string saveError_;
    std::vector<std::function<void()>> restored_;
    int pid_ = 0, downProbes_ = 0, crashes_ = 0, starts_ = 0;
    std::string run_, ended_;
    double lastProbe_ = -INF, lookedAt_ = -INF, proveAt_ = -INF;
    bool hasActiveSince_ = false; double activeSince_ = 0;
    bool hasSettled_ = false; std::string settled_;
    bool hasTrialRun_ = false; std::string trialRun_;
    bool hasStartAt_ = false; double startAt_ = 0;
    bool hasRelaysFor_ = false; double relaysFor_ = 0;
    bool hasPendingRun_ = false; std::string pendingRun_;
};

/* ---- the watcher (recovery.js runWatcher, watch) ---- */

struct Start {
    Recovery *r;
    bool booting = false, started = false;
};

std::vector<std::unique_ptr<Start>> g_starts;
/* the one `recovery.js watcher-start` for every service */
pid_t g_starter = -1;
bool g_starterExited = false;
bool g_stopping = false, g_finished = false;
int g_timer = 0;

void finish();

/* Every decision made or ended: a stop goes ahead only then, so a restore
 * one of them runs is never cut short. */
bool allSettled() {
    for (auto &s : g_starts) if (!s->started && !g_starterExited) return false;
    return true;
}

/* The service's boot decision made: it is followed from now on. */
void onStarted(Start &s) {
    if (s.started) return;
    s.started = true;
    s.r->watching = true;
    if (g_stopping && allSettled()) finish();
}

Start *startOf(const Json &j) {
    for (auto &s : g_starts) if (j["service"].strIs(s->r->target().name)) return s.get();
    return nullptr;
}

void startServices() {
    std::vector<std::string> args = {RECOVERY_JS, "watcher-start"};
    for (auto &s : g_starts) args.push_back(s->r->target().name);
    ExecOpts o;
    o.inherit = true;
    o.onLine = [](const std::string &l) {
        Json j;
        if (!Json::parse(l, j) || !j.isObj()) return;
        Start *s = startOf(j);
        if (!s) return;
        if (j["booting"].isTrue()) s->booting = true;
        if (j["started"].isTrue()) onStarted(*s);
        if (j["reset"].isTrue()) s->r->resetCrashes();
    };
    g_starter = Loop::get().exec(NODE, args, o, [](const ExecResult &r) {
        g_starterExited = true;
        for (auto &s : g_starts) {
            if (s->started) continue;
            if (!g_stopping) logLine(s->r->target().name + ": its boot decision ended before it was made (" +
                                     (r.spawnErr.set() ? r.spawnErr.message : r.signal ? std::string(signalName(r.signal)) : "status " + std::to_string(r.code)) +
                                     "); watching it");
            if (!g_stopping || s->booting) onStarted(*s);
        }
        if (g_stopping && allSettled()) finish();
    });
    if (g_starter < 0) g_starterExited = true;
}

void exitAll() {
    for (auto *r : g_recs) r->stateUnlock();
    /* a check after the decisions ends with the watcher */
    if (g_starter > 0 && !g_starterExited) kill(g_starter, SIGTERM);
    Loop::get().exit(0);
}

void finish() {
    if (g_finished) return;
    g_finished = true;
    if (g_timer) Loop::get().cancel(g_timer);
    std::vector<Recovery *> on;
    for (auto *r : g_recs) if (r->watching) on.push_back(r);
    if (on.empty()) { exitAll(); return; }
    auto left = std::make_shared<size_t>(on.size());
    for (auto *r : on)
        r->whenRestored([r, left]() { r->onShutdown([left]() { if (--*left == 0) exitAll(); }); });
}

void stop() {
    if (g_stopping) return;
    g_stopping = true;
    /* a decision not begun is not made; one under way finishes first */
    if (g_starter > 0 && !g_starterExited) kill(g_starter, SIGTERM);
    if (allSettled()) finish();
}

/* Polled even with no patch to watch: the service stays up. When more than
 * one watched unit is due for a probe on the same tick, one systemctl show
 * queries all of them together. */
void poll() {
    double now = monoMs();
    std::vector<Recovery *> due;
    for (auto *r : g_recs) if (r->watching && r->defaultProbe && r->needsProbe(now)) due.push_back(r);
    if (due.size() > 1) {
        std::vector<const Target *> ts;
        for (auto *r : due) { r->busy = true; ts.push_back(&r->target()); }
        probeTargets(ts, [due, now](std::vector<Info> infos) {
            for (size_t i = 0; i < due.size(); i++) due[i]->onProbe(infos[i], now);
        });
        for (auto *r : g_recs) if (r->watching && std::find(due.begin(), due.end(), r) == due.end()) r->tick();
    } else {
        for (auto *r : g_recs) if (r->watching) r->tick();
    }
}

void schedulePoll() {
    g_timer = Loop::get().after(TICK_MS, [] { schedulePoll(); poll(); });
}

}  // namespace

int run() {
    HEALTHY_MS = double(envInt("WOC_RECOVERY_HEALTHY_MS", 60000));
    TICK_MS = double(envInt("WOC_RECOVERY_TICK_MS", 1000));
    STEP_MS = double(envInt("WOC_RECOVERY_STEP_MS", 10000));
    LOCK_WAIT_MS = double(envInt("WOC_RECOVERY_LOCK_WAIT_MS", 2000));
    SYSTEMCTL = env("WOC_SYSTEMCTL", "systemctl");
    PROC = procDir();
    std::string here = selfDir();
    NODE = env("WOC_NODE", "/usr/bin/node");
    RECOVERY_JS = env("WOC_RECOVERY_JS", join(here, "recovery.js").c_str());
    AA_RELAYS = env("WOC_AA_RELAYS", join(here, "woc-aa-relays").c_str());
    PASSWD = env("WOC_PASSWD", "/etc/passwd");
    GROUP = env("WOC_GROUP", "/etc/group");

    static std::vector<Target> targets;
    targets.push_back(makeTarget("carplay"));
    Target aa = makeTarget("aapd");
    if (exists(aa.target)) targets.push_back(aa);
    static std::vector<std::unique_ptr<Recovery>> recs;
    for (auto &t : targets) {
        recs.emplace_back(new Recovery(t));
        g_recs.push_back(recs.back().get());
    }
    Loop &loop = Loop::get();
    loop.onTurnEnd([] { for (auto *r : g_recs) r->stateUnlock(); });
    loop.onStop([] { stop(); });
    for (auto *r : g_recs) {
        g_starts.emplace_back(new Start());
        g_starts.back()->r = r;
    }
    startServices();
    schedulePoll();
    loop.run();
    return 0;
}

}  // namespace wocr

int main() { return wocr::run(); }
