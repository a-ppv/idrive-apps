// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "sys.h"

#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace wocr {

/* ---- errors ---- */

namespace {

const char *codeName(int e) {
    switch (e) {
    case ENOENT: return "ENOENT";
    case EACCES: return "EACCES";
    case EPERM: return "EPERM";
    case EROFS: return "EROFS";
    case ENOSPC: return "ENOSPC";
    case EEXIST: return "EEXIST";
    case EISDIR: return "EISDIR";
    case ENOTDIR: return "ENOTDIR";
    case EIO: return "EIO";
    case EBUSY: return "EBUSY";
    case EDQUOT: return "EDQUOT";
    case EINVAL: return "EINVAL";
    case EMFILE: return "EMFILE";
    case ENOTEMPTY: return "ENOTEMPTY";
    case EXDEV: return "EXDEV";
    case ELOOP: return "ELOOP";
    case ENAMETOOLONG: return "ENAMETOOLONG";
    default: return "EUNKNOWN";
    }
}

/* libuv's uv_strerror words */
std::string uvWords(int e) {
    switch (e) {
    case ENOENT: return "no such file or directory";
    case EACCES: return "permission denied";
    case EPERM: return "operation not permitted";
    case EROFS: return "read-only file system";
    case ENOSPC: return "no space left on device";
    case EEXIST: return "file already exists";
    case EISDIR: return "illegal operation on a directory";
    case ENOTDIR: return "not a directory";
    case EIO: return "i/o error";
    case EBUSY: return "resource busy or locked";
    case EDQUOT: return "disk quota exceeded";
    case EINVAL: return "invalid argument";
    case EMFILE: return "too many open files";
    case ENOTEMPTY: return "directory not empty";
    case EXDEV: return "cross-device link not permitted";
    default: {
        std::string s = strerror(e);
        for (auto &c : s) c = char(tolower((unsigned char)c));
        return s;
    }
    }
}

}  // namespace

Err sysErr(int e, const char *syscall, const std::string &path, const std::string &dest) {
    Err r;
    r.code = codeName(e);
    r.message = r.code + ": " + uvWords(e) + ", " + syscall + " '" + path + "'" + (dest.empty() ? "" : " -> '" + dest + "'");
    return r;
}

Err plainErr(const std::string &message) {
    Err r;
    r.message = message;
    return r;
}

std::string env(const char *name, const char *def) {
    const char *v = getenv(name);
    return v && *v ? std::string(v) : std::string(def);
}

long envInt(const char *name, long def) {
    const char *v = getenv(name);
    long long n;
    if (!v || !parseIntJs(v, n) || n == 0) return def;
    return long(n);
}

std::string dirname(const std::string &p) {
    size_t k = p.find_last_of('/');
    if (k == std::string::npos) return ".";
    if (k == 0) return "/";
    return p.substr(0, k);
}

std::string basename(const std::string &p) {
    size_t k = p.find_last_of('/');
    return k == std::string::npos ? p : p.substr(k + 1);
}

std::string join(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    return a.back() == '/' ? a + b : a + "/" + b;
}

bool readFile(const std::string &path, std::string &out, Err *err) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { if (err) *err = sysErr(errno, "open", path); return false; }
    out.clear();
    char buf[65536];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (err) *err = sysErr(errno, "read", path);
            close(fd);
            return false;
        }
        if (n == 0) break;
        out.append(buf, size_t(n));
    }
    close(fd);
    return true;
}

std::string readText(const std::string &path) {
    std::string s;
    return readFile(path, s) ? s : std::string();
}

bool exists(const std::string &path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

bool statOf(const std::string &path, Stat &out) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return false;
    out.ino = st.st_ino;
    out.dev = st.st_dev;
    out.size = st.st_size;
    /* Node's stat mtime.getTime(): the time in ms as a double, rounded */
#ifdef __APPLE__
    double ms = double(st.st_mtimespec.tv_sec) * 1e3 + double(st.st_mtimespec.tv_nsec) / 1e6;
#else
    double ms = double(st.st_mtim.tv_sec) * 1e3 + double(st.st_mtim.tv_nsec) / 1e6;
#endif
    out.mtimeMs = (long long)std::floor(ms + 0.5);
    return true;
}

void fsyncPath(const std::string &path, Err *err) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { if (err) *err = sysErr(errno, "open", path); return; }
    if (fsync(fd) != 0 && err) *err = sysErr(errno, "fsync", path);
    close(fd);
}

bool writeFull(int fd, const std::string &data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(fd, data.data() + off, data.size() - off);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) { errno = EIO; return false; }
        off += size_t(n);
    }
    return true;
}

bool mkdirOne(const std::string &dir, int mode, Err *err) {
    if (mkdir(dir.c_str(), mode_t(mode)) == 0 || errno == EEXIST) return true;
    if (err) *err = sysErr(errno, "mkdir", dir);
    return false;
}

bool writeWhole(const std::string &file, const std::string &data, int mode, bool sync, Err *err) {
    std::string tmp = file + ".tmp." + std::to_string(getpid());
    Err e;
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode_t(mode));
    if (fd < 0) e = sysErr(errno, "open", tmp);
    else {
        if (!writeFull(fd, data)) e = sysErr(errno, "write", tmp);
        close(fd);
        if (!e.set() && chmod(tmp.c_str(), mode_t(mode)) != 0) e = sysErr(errno, "chmod", tmp);
        if (!e.set() && sync) fsyncPath(tmp, &e);
        if (!e.set() && rename(tmp.c_str(), file.c_str()) != 0) e = sysErr(errno, "rename", tmp, file);
    }
    if (e.set()) {
        unlink(tmp.c_str());
        if (err) *err = e;
        return false;
    }
    if (sync) fsyncPath(dirname(file));
    return true;
}

double monoMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return double(ts.tv_sec) * 1000.0 + double(ts.tv_nsec) / 1e6;
}

double wallMs() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return double((long long)tv.tv_sec * 1000 + tv.tv_usec / 1000);
}

std::string isoTime(double ms) {
    long long t = (long long)std::floor(ms / 1000.0);
    int milli = int((long long)ms - t * 1000);
    time_t tt = time_t(t);
    struct tm tm;
    gmtime_r(&tt, &tm);
    char buf[128];
    snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
             tm.tm_sec, milli);
    return buf;
}

std::string isoNow() { return isoTime(wallMs()); }

void logLine(const std::string &line) {
    std::string s = "[" + isoNow() + "] recovery: " + line + "\n";
    fwrite(s.data(), 1, s.size(), stdout);
    fflush(stdout);
}

std::string trim(const std::string &s) {
    auto space = [&](size_t i, size_t &len) -> bool {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || (c >= '\t' && c <= '\r')) { len = 1; return true; }
        if (c == 0xc2 && i + 1 < s.size() && (unsigned char)s[i + 1] == 0xa0) { len = 2; return true; }
        if (c == 0xef && i + 2 < s.size() && (unsigned char)s[i + 1] == 0xbb && (unsigned char)s[i + 2] == 0xbf) { len = 3; return true; }
        return false;
    };
    size_t b = 0, len = 0;
    while (b < s.size() && space(b, len)) b += len;
    size_t e = s.size();
    while (e > b) {
        size_t k = e - 1;
        while (k > b && ((unsigned char)s[k] & 0xc0) == 0x80) k--;
        if (!space(k, len) || k + len != e) break;
        e = k;
    }
    return s.substr(b, e - b);
}

std::string sliceUnits(const std::string &s, size_t n) {
    size_t units = 0, i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        size_t len = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        size_t u = len == 4 ? 2 : 1;
        if (units + u > n) break;
        units += u;
        i += len;
    }
    return s.substr(0, i);
}

bool parseIntJs(const std::string &s, long long &out) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r'))) i++;
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) { neg = s[i] == '-'; i++; }
    if (i >= s.size() || !isdigit((unsigned char)s[i])) return false;
    long long v = 0;
    while (i < s.size() && isdigit((unsigned char)s[i])) { v = v * 10 + (s[i] - '0'); i++; }
    out = neg ? -v : v;
    return true;
}

bool digitsToLong(const std::string &s, long &out) {
    if (s.empty() || s.size() > 18) return false;
    long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

/* ---- child processes ---- */

std::string ExecResult::message(const std::string &file, const std::vector<std::string> &args) const {
    if (spawnErr.set()) return spawnErr.message;
    std::string cmd = file;
    for (const auto &a : args) cmd += " " + a;
    return "Command failed: " + cmd + "\n" + errOut;
}

namespace {

int g_sig[2] = {-1, -1};
volatile sig_atomic_t g_stopSeen = 0;

void onSignal(int sig) {
    int saved = errno;
    if (sig == SIGTERM || sig == SIGINT) g_stopSeen = 1;
    char c = char(sig);
    if (write(g_sig[1], &c, 1) < 0) {}
    errno = saved;
}

void cloexecNonblock(int fd, bool nonblock) {
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (nonblock) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

const char *sigName(int s) {
    switch (s) {
    case SIGTERM: return "SIGTERM";
    case SIGKILL: return "SIGKILL";
    case SIGINT: return "SIGINT";
    case SIGHUP: return "SIGHUP";
    case SIGABRT: return "SIGABRT";
    case SIGSEGV: return "SIGSEGV";
    case SIGPIPE: return "SIGPIPE";
    case SIGQUIT: return "SIGQUIT";
    default: return "SIGNAL";
    }
}

}  // namespace

Loop &Loop::get() {
    static Loop loop;
    return loop;
}

Loop::Loop() {
    if (pipe(g_sig) == 0) {
        cloexecNonblock(g_sig[0], true);
        cloexecNonblock(g_sig[1], true);
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);
}

int Loop::after(double ms, std::function<void()> fn) {
    int id = nextTimer_++;
    double due = monoMs() + (ms > 1 ? ms : 1);
    timers_.emplace(due, Timer{due, id, fn});
    return id;
}

void Loop::cancel(int id) {
    for (auto it = timers_.begin(); it != timers_.end(); ++it)
        if (it->second.id == id) { timers_.erase(it); return; }
}

pid_t Loop::exec(const std::string &file, const std::vector<std::string> &args, const ExecOpts &opts,
                 std::function<void(const ExecResult &)> cb) {
    int out[2] = {-1, -1}, err[2] = {-1, -1}, line[2] = {-1, -1}, report[2] = {-1, -1};
    bool ok = pipe(report) == 0;
    if (ok && !opts.inherit) ok = pipe(out) == 0 && pipe(err) == 0;
    if (ok && opts.onLine) ok = pipe(line) == 0;
    for (int fd : {out[0], out[1], err[0], err[1], line[0], line[1], report[0], report[1]})
        if (fd >= 0) cloexecNonblock(fd, false);
    ExecResult failed;
    if (!ok) {
        failed.spawnErr = plainErr(std::string("spawn ") + file + " " + codeName(errno));
        for (int fd : {out[0], out[1], err[0], err[1], line[0], line[1], report[0], report[1]})
            if (fd >= 0) close(fd);
        after(0, [cb, failed] { cb(failed); });
        return -1;
    }
    std::vector<std::string> argvS;
    argvS.push_back(file);
    argvS.insert(argvS.end(), args.begin(), args.end());
    std::vector<char *> argv;
    for (auto &a : argvS) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    pid_t parent = getpid();
    pid_t pid = fork();
    int forkErr = errno;
    if (pid == 0) {
        /* libuv's child set-up: default signal actions, no supplementary
         * groups when the user changes, then the program. Every fd it
         * passes on is first moved above 9, so none lands on another's
         * target when this process started with 0-2 closed. */
        for (int s = 1; s < 32; s++) if (s != SIGKILL && s != SIGSTOP) signal(s, SIG_DFL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
#ifdef __linux__
        if (opts.dieWithParent && (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent)) _exit(127);
#else
        (void)parent;
#endif
        auto high = [](int fd) { return fd < 0 ? -1 : fcntl(fd, F_DUPFD_CLOEXEC, 10); };
        int rep = high(report[1]), devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
        devnull = high(devnull);
        int o = opts.inherit ? -1 : high(out[1]), er = opts.inherit ? -1 : high(err[1]), ln = opts.onLine ? high(line[1]) : -1;
        if (devnull >= 0) dup2(devnull, 0);
        if (o >= 0) dup2(o, 1);
        if (er >= 0) dup2(er, 2);
        if (ln >= 0) dup2(ln, 3);
        int e = 0;
        if (opts.asUser) {
            if (setgroups(0, nullptr) != 0 && errno != EPERM) e = errno;
            if (!e && setgid(opts.gid) != 0) e = errno;
            if (!e && setuid(opts.uid) != 0) e = errno;
        }
        if (!e) { execvp(file.c_str(), argv.data()); e = errno; }
        if (write(rep, &e, sizeof e) < 0) {}
        _exit(127);
    }
    close(report[1]);
    if (out[1] >= 0) close(out[1]);
    if (err[1] >= 0) close(err[1]);
    if (line[1] >= 0) close(line[1]);
    int e = 0;
    ssize_t n;
    do { n = read(report[0], &e, sizeof e); } while (n < 0 && errno == EINTR);
    close(report[0]);
    if (pid < 0 || n == sizeof e) {
        int code = pid < 0 ? forkErr : e;
        if (pid > 0) { int st; while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {} }
        for (int fd : {out[0], err[0], line[0]}) if (fd >= 0) close(fd);
        failed.spawnErr = plainErr(std::string("spawn ") + file + " " + codeName(code));
        failed.spawnErr.code = codeName(code);
        after(0, [cb, failed] { cb(failed); });
        return -1;
    }
    Child c;
    c.pid = pid;
    c.out = out[0];
    c.err = err[0];
    c.line = line[0];
    c.opts = opts;
    c.cb = cb;
    for (int fd : {c.out, c.err, c.line}) if (fd >= 0) cloexecNonblock(fd, true);
    if (opts.timeoutMs > 0) {
        int sig = opts.killSignal;
        c.timer = after(opts.timeoutMs, [this, pid, sig] {
            auto it = children_.find(pid);
            if (it == children_.end() || it->second.exited) return;
            it->second.res.killed = true;
            kill(pid, sig);
        });
    }
    children_[pid] = c;
    return pid;
}

void Loop::drain(Child &c, int &fd, std::string &buf, bool lines) {
    if (fd < 0) return;
    char tmp[4096];
    for (;;) {
        ssize_t n = read(fd, tmp, sizeof tmp);
        if (n > 0) {
            buf.append(tmp, size_t(n));
            if (lines) {
                size_t nl;
                while ((nl = buf.find('\n')) != std::string::npos) {
                    std::string l = buf.substr(0, nl);
                    buf.erase(0, nl + 1);
                    if (c.opts.onLine) { c.opts.onLine(l); turn(); }
                }
            }
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        close(fd);
        fd = -1;
        return;
    }
}

void Loop::reap() {
    for (;;) {
        int st;
        pid_t pid = waitpid(-1, &st, WNOHANG);
        if (pid <= 0) return;
        auto it = children_.find(pid);
        if (it == children_.end()) continue;
        Child &c = it->second;
        c.exited = true;
        if (WIFEXITED(st)) c.res.code = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) c.res.signal = WTERMSIG(st);
        finish(pid);
    }
}

void Loop::finish(pid_t pid) {
    auto it = children_.find(pid);
    if (it == children_.end()) return;
    Child &c = it->second;
    if (!c.exited) return;
    /* What it wrote before it ended; a descendant that keeps the pipe open
     * is not waited for. */
    drain(c, c.out, c.outBuf, false);
    drain(c, c.err, c.errBuf, false);
    drain(c, c.line, c.lineBuf, true);
    for (int *fd : {&c.out, &c.err, &c.line}) if (*fd >= 0) { close(*fd); *fd = -1; }
    if (c.timer) cancel(c.timer);
    c.res.out = c.outBuf;
    c.res.errOut = c.errBuf;
    auto cb = c.cb;
    ExecResult res = c.res;
    children_.erase(it);
    cb(res);
    turn();
}

void Loop::turn() {
    if (turnEnd_) turnEnd_();
}

void Loop::exit(int code) {
    fflush(stdout);
    fflush(stderr);
    ::exit(code);
}

void Loop::run() {
    for (;;) {
        double now = monoMs();
        while (!timers_.empty() && timers_.begin()->first <= now) {
            auto fn = timers_.begin()->second.fn;
            timers_.erase(timers_.begin());
            fn();
            turn();
            now = monoMs();
        }
        std::vector<struct pollfd> fds;
        std::vector<std::pair<pid_t, int>> who;
        fds.push_back({g_sig[0], POLLIN, 0});
        who.push_back({0, 0});
        for (auto &kv : children_) {
            if (kv.second.out >= 0) { fds.push_back({kv.second.out, POLLIN, 0}); who.push_back({kv.first, 1}); }
            if (kv.second.err >= 0) { fds.push_back({kv.second.err, POLLIN, 0}); who.push_back({kv.first, 2}); }
            if (kv.second.line >= 0) { fds.push_back({kv.second.line, POLLIN, 0}); who.push_back({kv.first, 3}); }
        }
        int timeout = -1;
        if (!timers_.empty()) {
            double d = timers_.begin()->first - monoMs();
            timeout = d <= 0 ? 0 : int(std::ceil(d));
        }
        int r = poll(fds.data(), fds.size(), timeout);
        if (r < 0 && errno != EINTR) { perror("poll"); ::exit(1); }
        if (r <= 0) continue;
        bool stop = false;
        for (size_t k = 0; k < fds.size(); k++) {
            if (!fds[k].revents) continue;
            if (who[k].first == 0) {
                char buf[64];
                while (read(g_sig[0], buf, sizeof buf) > 0) {}
                reap();
                if (g_stopSeen) { g_stopSeen = 0; stop = true; }
                continue;
            }
            auto it = children_.find(who[k].first);
            if (it == children_.end()) continue;
            Child &c = it->second;
            if (who[k].second == 1) drain(c, c.out, c.outBuf, false);
            else if (who[k].second == 2) drain(c, c.err, c.errBuf, false);
            else drain(c, c.line, c.lineBuf, true);
        }
        reap();
        if (stop && onStop_) { onStop_(); turn(); }
    }
}

const char *signalName(int s) { return sigName(s); }

}  // namespace wocr
