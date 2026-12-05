// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "files.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <sys/stat.h>
#include <unistd.h>

#include "sha256.h"
#include "sys.h"

namespace wocr {

namespace {

std::vector<std::string> splitOn(const std::string &s, char sep) {
    std::vector<std::string> out;
    size_t b = 0;
    for (;;) {
        size_t k = s.find(sep, b);
        if (k == std::string::npos) { out.push_back(s.substr(b)); return out; }
        out.push_back(s.substr(b, k - b));
        b = k + 1;
    }
}

/* s.split(/\s+/) */
std::vector<std::string> splitWs(const std::string &s) {
    std::vector<std::string> out;
    std::string cur;
    bool inWs = false;
    for (char c : s) {
        bool w = c == ' ' || (c >= '\t' && c <= '\r');
        if (w) { if (!inWs) { out.push_back(cur); cur.clear(); } inWs = true; }
        else { cur += c; inWs = false; }
    }
    out.push_back(cur);
    return out;
}

bool allDigits(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    return true;
}

bool readJson(const std::string &f, Json &out) {
    std::string t;
    if (!readFile(f, t)) { out = Json::null(); return true; }
    return Json::parse(t, out);
}

bool numIs(const Json &j, double v) { return j.isNum() && j.n == v; }

}  // namespace

std::string procDir() { return env("WOC_PROC", "/proc"); }

/* ---- boot_id.js ---- */

std::string bootId() { return trim(readText(env("WOC_BOOT_ID", "/proc/sys/kernel/random/boot_id"))); }

bool bootTime(double &ms) {
    for (const auto &l : splitOn(readText(env("WOC_PROC_STAT", "/proc/stat")), '\n')) {
        long s;
        if (l.compare(0, 6, "btime ") != 0 || !digitsToLong(l.substr(6), s)) continue;
        ms = double(s) * 1000;
        return true;
    }
    return false;
}

/* ---- recmgr_list.js ---- */

bool recmgrHas(const std::string &text, const std::string &name) {
    bool wl = false, wles = false;
    std::string section;
    for (auto line : splitOn(text, '\n')) {
        line = trim(line);
        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') { section = line.substr(1, line.size() - 2); continue; }
        if (line == name) {
            if (section == "Whitelist") wl = true;
            if (section == "WhitelistExitSuccess") wles = true;
        }
    }
    return wl && wles;
}

bool recmgrLoadedOrSeen(const std::string &name) {
    std::string conf = env("WOC_RECMGR_CONF", "/etc/recmgr-restartlist.conf"), cur;
    if (!readFile(conf, cur) || !recmgrHas(cur, name)) return false;
    Json at;
    if (!readJson(env("WOC_RECMGR_AT_BOOT", "/var/opt/mgu-deploy/recmgr-at-boot.json"), at)) at = Json::null();
    std::string id = bootId();
    if (at.truthy() && at["boot"].truthy() && at["boot"].strIs(id)) return recmgrHas(at["text"].isStr() ? at["text"].s : "", name);
    Json seen;
    if (!readJson(env("WOC_RECMGR_SEEN", "/var/opt/mgu-deploy/recmgr-seen.json"), seen)) seen = Json::null();
    if (!id.empty() && seen.truthy() && seen["boot"].isStr() && !seen["boot"].s.empty() && seen["boot"].s != id &&
        seen["sha256"].strIs(sha256Hex(cur)))
        return true;
    double btime;
    if (!bootTime(btime)) return false;
    Stat st;
    return statOf(conf, st) && double(st.mtimeMs) < btime;
}

/* ---- patch_record.js ---- */

Json patchRecord(const std::string &target) {
    std::string text;
    Json rec;
    Stat st;
    if (!readFile(target + ".woc-patch.json", text) || !Json::parse(text, rec) || !statOf(target, st)) return Json();
    if (!rec.objectLike() || rec["patched"].t != Json::Bool) return Json();
    if (!numIs(rec["ino"], double(st.ino)) || !numIs(rec["size"], double(st.size)) || !numIs(rec["mtime"], double(st.mtimeMs))) return Json();
    return rec;
}

/* ---- remount_lock.js ---- */

namespace {

std::string lockPath() { return env("WOC_REMOUNT_LOCK", "/dev/shm/waze-on-cluster/remount.lock"); }

/* field 22 of /proc/<pid>/stat, "" when unavailable */
std::string procStartTime(long pid) {
    std::string stat;
    if (!readFile(join(procDir(), std::to_string(pid)) + "/stat", stat)) return "";
    size_t rp = stat.rfind(')');
    if (rp == std::string::npos) return "";
    auto f = splitOn(rp + 2 <= stat.size() ? stat.substr(rp + 2) : std::string(), ' ');
    return f.size() > 19 && allDigits(f[19]) ? f[19] : "";
}

bool pidAlive(long pid, const std::string &expectedStart) {
    bool alive = kill(pid_t(pid), 0) == 0 || errno == EPERM;
    if (!alive) return false;
    if (!expectedStart.empty()) {
        std::string cur = procStartTime(pid);
        if (!cur.empty()) return cur == expectedStart;
        if (!procStartTime(getpid()).empty()) return false;
    }
    return true;
}

std::string hex2(int n) {
    char b[16];
    snprintf(b, sizeof b, "%s%x", n < 16 ? "0" : "", n);
    return b;
}

bool runs(const Stat &st) {
    int32_t d = int32_t(uint32_t(st.dev & 0xffffffffULL));
    std::string mapped = " " + hex2((d >> 8) & 0xfff) + ":" + hex2((d & 0xff) | ((d >> 12) & 0xfff00)) + " " + std::to_string(st.ino) + " ";
    std::string proc = procDir();
    DIR *dir = opendir(proc.c_str());
    if (!dir) return false;
    std::vector<std::string> pids;
    while (struct dirent *e = readdir(dir))
        if (allDigits(e->d_name)) pids.push_back(e->d_name);
    closedir(dir);
    for (const auto &pid : pids) {
        Stat x;
        if (statOf(proc + "/" + pid + "/exe", x) && x.ino == st.ino && x.dev == st.dev) return true;
        std::string maps;
        if (readFile(proc + "/" + pid + "/maps", maps) && maps.find(mapped) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

bool remountTryAcquire() {
    std::string lock = lockPath();
    for (int round = 0; round < 64; round++) {
        int fd = open(lock.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd >= 0) {
            std::string start = procStartTime(getpid());
            std::string line = std::to_string(getpid()) + (start.empty() ? "" : " " + start) + " " + isoNow() + "\n";
            bool ok = writeFull(fd, line);
            close(fd);
            /* a lock that names no holder would hold everyone off for STALE_MS */
            if (!ok) unlink(lock.c_str());
            return ok;
        }
        if (errno == ENOENT) {
            if (!mkdirOne(dirname(lock), 0755)) return false;
            continue;
        }
        if (errno != EEXIST) return false;
        Stat st, st1;
        std::string text, again;
        if (!statOf(lock, st) || !readFile(lock, text)) return false;
        auto parts = splitWs(trim(text));
        long long pid = 0;
        bool hasPid = parseIntJs(parts[0], pid) && pid > 0;
        std::string lockStart = parts.size() > 1 && allDigits(parts[1]) ? parts[1] : "";
        if (hasPid) {
            if (pidAlive(long(pid), lockStart)) return false;
            if (!statOf(lock, st1) || !readFile(lock, again)) return false;
            if (st1.ino == st.ino && again == text) { if (unlink(lock.c_str()) != 0) return false; }
            continue;
        }
        long stale = envInt("WOC_REMOUNT_LOCK_STALE_MS", 120000);
        if (wallMs() - double(st.mtimeMs) > double(stale)) { if (unlink(lock.c_str()) != 0) return false; continue; }
        return false;
    }
    return false;
}

void remountRelease() {
    std::string lock = lockPath(), text;
    if (!readFile(lock, text)) return;
    auto parts = splitWs(trim(text));
    if (parts[0] != std::to_string(getpid())) return;
    std::string self = procStartTime(getpid());
    if (!self.empty() && parts.size() > 1 && allDigits(parts[1]) && parts[1] != self) return;
    unlink(lock.c_str());
}

bool inUse(const std::string &file) {
    Stat st;
    return statOf(file, st) && runs(st);
}


/* ---- inmem.js ---- */

const InmemTarget &inmemTarget(const std::string &name) {
    static std::map<std::string, InmemTarget> targets;
    auto it = targets.find(name);
    if (it != targets.end()) return it->second;
    std::string stateDir = env("WOC_STATE_DIR", "/var/opt/waze-on-cluster"), runDir = env("WOC_PRELOAD_DIR", "/run/woc-preload");
    InmemTarget t;
    t.name = name;
    if (name == "aapd") {
        t.unit = "aapd.service";
        t.target = env("WOC_AAPD", "/usr/bin/aapd");
        t.inputs.push_back(env("WOC_AAPD_CONF", "/etc/aapd.conf"));
        t.copies.push_back({"conf", env("WOC_AAPD_RUN_CONF", "/run/aapd.conf"), join(stateDir, "inmem-aapd.conf")});
    } else {
        t.unit = "carplay.service";
        t.target = env("WOC_CARPLAY", "/usr/bin/carplay");
    }
    t.record = join(stateDir, "inmem-" + name + ".json");
    t.plan = join(stateDir, "inmem-" + name + ".plan");
    t.env = join(runDir, name + ".env");
    t.runPlan = join(runDir, name + ".plan");
    t.result = join(runDir, name + ".result");
    return targets.emplace(name, t).first->second;
}

Json inmemReadRecord(const std::string &name) {
    std::string text;
    Json r;
    if (!readFile(inmemTarget(name).record, text) || !Json::parse(text, r)) return Json();
    if (!r.objectLike() || !(numIs(r["v"], 1) || numIs(r["v"], 2) || numIs(r["v"], 3))) return Json();
    return r;
}

bool inmemDescribes(const std::string &name, const Json &rec) {
    const InmemTarget &t = inmemTarget(name);
    Stat st;
    std::string plan;
    if (!statOf(t.target, st)) return false;
    if (!rec.truthy() || !numIs(rec["ino"], double(st.ino)) || !numIs(rec["size"], double(st.size)) || !numIs(rec["mtime"], double(st.mtimeMs)) ||
        !readFile(t.plan, plan) || !rec["planSha256"].strIs(sha256Hex(plan)))
        return false;
    const Json &insJ = rec["inputs"];
    std::vector<Json> ins;
    if (insJ.truthy()) {
        if (insJ.t != Json::Arr) return false;
        ins = insJ.a;
    }
    if (ins.size() != t.inputs.size()) return false;
    for (size_t i = 0; i < t.inputs.size(); i++) {
        Stat now;
        if (!ins[i].truthy() || !ins[i]["file"].strIs(t.inputs[i]) || !statOf(t.inputs[i], now)) return false;
        if (!numIs(ins[i]["ino"], double(now.ino)) || !numIs(ins[i]["size"], double(now.size)) || !numIs(ins[i]["mtime"], double(now.mtimeMs)))
            return false;
    }
    for (const auto &c : t.copies) {
        std::string b;
        if (!readFile(c.state, b) || !rec["copies"].truthy() || !rec["copies"][c.key].strIs(sha256Hex(b))) return false;
    }
    return true;
}

Json inmemCurrent(const std::string &name) {
    Json rec = inmemReadRecord(name);
    return !rec.undef() && rec["enabled"].isTrue() && inmemDescribes(name, rec) ? rec : Json();
}

std::string inmemKind(const std::string &name) {
    Json rec = inmemCurrent(name);
    if (rec.undef()) return "";
    return rec["proven"].isTrue() && !rec["trial"].isTrue() ? "proven" : "unproven";
}

bool inmemUpdate(const std::string &name, const Json &fields, std::string &err) {
    Json rec = inmemReadRecord(name);
    if (rec.undef()) { err = "no in-memory record for " + name; return false; }
    for (const auto &kv : fields.o) rec.set(kv.first, kv.second);
    Err e;
    if (!writeWhole(inmemTarget(name).record, rec.dump() + "\n", 0644, true, &e)) { err = e.message; return false; }
    return true;
}

bool inmemDisable(const std::string &name, const Json &fields, std::string &err) {
    if (inmemReadRecord(name).undef()) return true;
    Json all = Json::object();
    all.set("enabled", Json::boolean(false));
    all.set("at", Json::str(isoNow()));
    for (const auto &kv : fields.o) all.set(kv.first, kv.second);
    return inmemUpdate(name, all, err);
}

bool inmemDisarm(const std::string &name) {
    const InmemTarget &t = inmemTarget(name);
    bool ok = true;
    for (const auto &f : {t.env, t.runPlan})
        if (unlink(f.c_str()) != 0 && errno != ENOENT) ok = false;
    return ok;
}

Json inmemResult(const std::string &name) {
    std::string text;
    Json r;
    if (!readFile(inmemTarget(name).result, text) || !Json::parse(text, r)) return Json();
    return r.truthy() && numIs(r["v"], 1) ? r : Json();
}

std::string inmemPatchId(const Json &rec) {
    const Json &c = rec["copies"];
    std::vector<std::string> keys;
    if (c.isObj()) for (const auto &kv : c.o) if (!kv.second.undef()) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());
    std::string s = rec["planSha256"].jsString();
    for (const auto &k : keys) s += " " + k + "=" + c[k].jsString();
    return sha256Hex(s);
}

std::string inmemRunningId(int pid) {
    std::string envText;
    if (!readFile(join(procDir(), std::to_string(pid)) + "/environ", envText)) return "";
    const std::string key = "WOC_PATCH_ID=";
    size_t at = 0;
    while ((at = envText.find(key, at)) != std::string::npos) {
        if (at == 0 || envText[at - 1] == '\0') {
            size_t v = at + key.size();
            bool ok = v + 64 <= envText.size();
            for (size_t k = 0; ok && k < 64; k++) {
                char ch = envText[v + k];
                ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
            }
            if (ok && (v + 64 == envText.size() || envText[v + 64] == '\0')) return envText.substr(v, 64);
        }
        at++;
    }
    return "";
}

namespace {

/* parseInt(s, 16), false for NaN */
bool parseHex(const std::string &in, unsigned long long &out) {
    size_t i = 0;
    while (i < in.size() && (in[i] == ' ' || (in[i] >= '\t' && in[i] <= '\r'))) i++;
    if (in.compare(i, 2, "0x") == 0 || in.compare(i, 2, "0X") == 0) i += 2;
    unsigned long long v = 0;
    size_t b = i;
    for (; i < in.size(); i++) {
        char c = in[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) break;
        v = v * 16 + unsigned(d);
    }
    if (i == b) return false;
    out = v;
    return true;
}

/* Buffer.from(s, 'hex') */
std::string fromHex(const std::string &s) {
    std::string out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        unsigned long long v;
        std::string pair = s.substr(i, 2);
        if (!isxdigit((unsigned char)pair[0]) || !isxdigit((unsigned char)pair[1]) || !parseHex(pair, v)) break;
        out += char(v);
    }
    return out;
}

struct Edit { unsigned long long va; std::string stock, patched; };

bool planEdits(const std::string &text, std::vector<Edit> &edits) {
    auto lines = splitOn(text, '\n');
    std::string last = lines.back();
    lines.pop_back();
    if (last != "" || lines.empty() || lines[0] != "wocplan 1") return false;
    bool ended = false, id = false;
    for (size_t i = 1; i < lines.size(); i++) {
        auto f = splitOn(lines[i], ' ');
        if (ended) return false;
        unsigned long long va = 0;
        if (f[0] == "build-id" && f.size() == 2) id = !f[1].empty();
        else if (f[0] == "edit" && f.size() == 5) {
            if (!parseHex(f[2], va)) va = ~0ULL;
            edits.push_back({va, fromHex(f[3]), fromHex(f[4])});
        } else if (f[0] == "redirect" && f.size() == 3 && !f[1].empty() && f[1][0] == '/' && !f[2].empty() && f[2][0] == '/') {
        } else if (f[0] == "end" && f.size() == 2) {
            char *e = nullptr;
            double n = f[1].empty() ? 0 : strtod(f[1].c_str(), &e);
            if (!(e && *e == '\0' && n == double(edits.size()))) return false;
            ended = true;
        } else return false;
    }
    return ended && id && !edits.empty();
}

}  // namespace

std::string inmemMemState(const std::string &name, int pid) {
    const InmemTarget &t = inmemTarget(name);
    std::string plan;
    readFile(t.plan, plan);
    std::vector<Edit> edits;
    if (!planEdits(plan, edits) || !(pid > 0)) return "";
    std::string proc = join(procDir(), std::to_string(pid)), exe = proc + "/exe", exeName;
    char buf[4096];
    ssize_t n = readlink(exe.c_str(), buf, sizeof buf - 1);
    if (n > 0) exeName = basename(std::string(buf, size_t(n)));
    std::vector<unsigned long long> inodes;
    std::vector<std::string> files;
    if (exeName.compare(0, basename(t.target).size(), basename(t.target)) == 0) files.push_back(exe);
    for (const char *sfx : {"", ".woc-running", ".woc-running.1", ".woc-running.2"}) files.push_back(t.target + sfx);
    for (const auto &f : files) { Stat st; if (statOf(f, st)) inodes.push_back(st.ino); }
    std::string maps;
    if (!readFile(proc + "/maps", maps) || maps.empty()) return "";
    bool found = false;
    unsigned long long base = 0;
    for (const auto &l : splitOn(maps, '\n')) {
        auto f = splitWs(l);
        unsigned long long off;
        if (f.size() < 6 || !parseHex(f[2], off) || off != 0) continue;
        char *e = nullptr;
        double ino = f[4].empty() ? 0 : strtod(f[4].c_str(), &e);
        if (!e || *e) continue;
        if (std::find(inodes.begin(), inodes.end(), (unsigned long long)ino) == inodes.end()) continue;
        if (!parseHex(splitOn(f[0], '-')[0], base)) continue;
        found = true;
        break;
    }
    if (!found) return "";
    int fd = open((proc + "/mem").c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    int patched = 0, stock = 0, other = 0, changed = 0;
    for (const auto &e : edits) {
        if (e.va == ~0ULL) { close(fd); return ""; }
        std::string b(e.stock.size(), '\0');
        size_t got = 0;
        while (got < b.size()) {
            ssize_t r = pread(fd, &b[got], b.size() - got, off_t(base + e.va + got));
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) { close(fd); return ""; }
            if (r == 0) break;   /* the rest reads as zeros, as a short readSync leaves it */
            got += size_t(r);
        }
        if (e.stock == e.patched) { if (b != e.stock) other++; continue; }
        changed++;
        if (b == e.patched) patched++;
        else if (b == e.stock) stock++;
        else other++;
    }
    close(fd);
    return other ? "mixed" : patched == changed ? "patched" : stock == changed ? "stock" : "mixed";
}

}  // namespace wocr
