// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Files, clocks, the log and child processes for woc-recovery, with the
 * semantics of the Node calls recovery.js makes (fs.*Sync, Date,
 * process.hrtime, child_process.execFile), and the single-threaded event
 * loop the watcher runs on: timers, child processes, SIGTERM and SIGINT. */
#pragma once

#include <functional>
#include <map>
#include <string>
#include <sys/types.h>
#include <vector>

namespace wocr {

/* An error as Node words it: code ("ENOENT"), message ("ENOENT: no such
 * file or directory, open '/x'"). */
struct Err {
    std::string code, message;
    bool set() const { return !code.empty() || !message.empty(); }
};
Err sysErr(int e, const char *syscall, const std::string &path, const std::string &dest = "");
Err plainErr(const std::string &message);

std::string env(const char *name, const char *def);
/* parseInt(process.env[name], 10) || def */
long envInt(const char *name, long def);

std::string dirname(const std::string &p);
std::string basename(const std::string &p);
std::string join(const std::string &a, const std::string &b);

bool readFile(const std::string &path, std::string &out, Err *err = nullptr);
/* readFileSync(f, 'utf8'), '' when it cannot be read */
std::string readText(const std::string &path);
/* fs.existsSync */
bool exists(const std::string &path);
struct Stat {
    unsigned long long ino = 0, dev = 0;
    long long size = 0, mtimeMs = 0;   /* mtimeMs as fs.Stats mtime.getTime() gives it */
};
bool statOf(const std::string &path, Stat &st);
/* the file written whole: <file>.tmp.<pid>, mode, fsynced unless !sync,
 * renamed over it, the folder fsynced */
bool writeWhole(const std::string &file, const std::string &data, int mode, bool sync, Err *err);
/* write() until all of data is written; false (errno set) when it cannot */
bool writeFull(int fd, const std::string &data);
void fsyncPath(const std::string &path, Err *err = nullptr);
/* mkdirSync(d, mode); EEXIST is no error */
bool mkdirOne(const std::string &dir, int mode, Err *err = nullptr);

/* process.hrtime in ms, and Date.now() */
double monoMs();
double wallMs();
/* new Date(ms).toISOString() */
std::string isoTime(double ms);
std::string isoNow();

/* '[<ISO time>] recovery: <line>' on stdout */
void logLine(const std::string &line);

/* JavaScript's String.prototype.trim (ASCII whitespace, NBSP and BOM are what the files hold) */
std::string trim(const std::string &s);
/* s.slice(0, n) by UTF-16 code units */
std::string sliceUnits(const std::string &s, size_t n);
/* parseInt(s, 10): the leading integer, false when there is none */
bool parseIntJs(const std::string &s, long long &out);
/* s as a decimal number of digits only that fits a long */
bool digitsToLong(const std::string &s, long &out);

/* "SIGTERM" for 15, as Node names a signal */
const char *signalName(int sig);

/* ---- the event loop ---- */

struct ExecResult {
    std::string out, errOut;
    int code = -1;              /* exit status, -1 when a signal ended it or it never ran */
    int signal = 0;
    bool killed = false;        /* the timeout killed it */
    Err spawnErr;
    bool failed() const { return spawnErr.set() || killed || signal || code != 0; }
    /* Node's err.message for a failed execFile */
    std::string message(const std::string &file, const std::vector<std::string> &args) const;
};

struct ExecOpts {
    double timeoutMs = 0;
    int killSignal = 15;
    bool asUser = false;
    uid_t uid = 0;
    gid_t gid = 0;
    /* stdout and stderr go to ours instead of being captured */
    bool inherit = false;
    /* a pipe at fd 3 whose lines go to onLine */
    std::function<void(const std::string &)> onLine;
    /* the child is sent SIGTERM when this process ends (Linux) */
    bool dieWithParent = false;
};

class Loop {
public:
    static Loop &get();
    /* setTimeout / clearTimeout */
    int after(double ms, std::function<void()> fn);
    void cancel(int id);
    /* child_process.execFile: cb once it has ended and its output is read */
    pid_t exec(const std::string &file, const std::vector<std::string> &args, const ExecOpts &opts,
               std::function<void(const ExecResult &)> cb);
    /* whether pid is a child of ours that has not ended */
    bool running(pid_t pid) const { return children_.count(pid) && !children_.at(pid).exited; }
    /* SIGTERM and SIGINT */
    void onStop(std::function<void()> fn) { onStop_ = fn; }
    /* run after every callback the loop makes (the end of a turn) */
    void onTurnEnd(std::function<void()> fn) { turnEnd_ = fn; }
    void run();
    void exit(int code);

private:
    Loop();
    struct Timer { double due; int id; std::function<void()> fn; };
    struct Child {
        pid_t pid;
        int out = -1, err = -1, line = -1;
        std::string outBuf, errBuf, lineBuf;
        ExecOpts opts;
        int timer = 0;
        bool exited = false;
        ExecResult res;
        std::function<void(const ExecResult &)> cb;
    };
    void reap();
    void drain(Child &c, int &fd, std::string &buf, bool lines);
    void finish(pid_t pid);
    void turn();
    std::multimap<double, Timer> timers_;
    std::map<pid_t, Child> children_;
    int nextTimer_ = 1;
    std::function<void()> onStop_, turnEnd_;
};

}  // namespace wocr
