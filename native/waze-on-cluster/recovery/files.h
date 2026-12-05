// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* What woc-recovery reads and writes beside the state files, each the same
 * rule and the same files as the JavaScript module named, which every
 * release shares (patch/<module>.js):
 *   boot_id.js       this boot's id and start time
 *   recmgr_list.js   whether recmgr loaded a service's restart entry
 *   patch_record.js  <target>.woc-patch.json, a patch written to a file
 *   remount_lock.js  the remount lock shared with patchd, and whether a
 *                    process runs a file
 *   inmem.js         the patch in memory: its record, plan, this boot's
 *                    arming and what a run applied
 * WOC_* variables point them elsewhere for tests, as for the modules. */
#pragma once

#include <string>
#include <vector>

#include "json.h"

namespace wocr {

/* ---- boot_id.js ---- */
std::string bootId();
/* ms since the epoch, false when unknown */
bool bootTime(double &ms);

/* ---- recmgr_list.js ---- */
bool recmgrHas(const std::string &text, const std::string &name);
bool recmgrLoadedOrSeen(const std::string &name);

/* ---- patch_record.js ---- */
/* the record while it describes target as it is, else absent */
Json patchRecord(const std::string &target);

/* ---- remount_lock.js ---- */
bool remountTryAcquire();
void remountRelease();
bool inUse(const std::string &file);
bool holds(const std::string &link, const std::string &target);

/* ---- inmem.js ---- */
struct InmemTarget {
    std::string name, unit, target;
    std::vector<std::string> inputs;
    struct Copy { std::string key, run, state; };
    std::vector<Copy> copies;
    std::string record, plan, env, runPlan, result;
};
const InmemTarget &inmemTarget(const std::string &name);
/* readRecord: v 1, 2 or 3, else absent */
Json inmemReadRecord(const std::string &name);
bool inmemDescribes(const std::string &name, const Json &rec);
/* current: the record while it describes the target and is enabled */
Json inmemCurrent(const std::string &name);
/* kind: "proven", "unproven" or "" */
std::string inmemKind(const std::string &name);
/* update: fields merged into the record, written whole */
bool inmemUpdate(const std::string &name, const Json &fields, std::string &err);
/* disable: enabled false and at, then fields; false when it could not be written */
bool inmemDisable(const std::string &name, const Json &fields, std::string &err);
/* disarm: the next start runs stock; false when the env file stays */
bool inmemDisarm(const std::string &name);
Json inmemResult(const std::string &name);
std::string inmemPatchId(const Json &rec);
/* WOC_PATCH_ID the process was started with, "" when none */
std::string inmemRunningId(int pid);
/* "patched", "stock", "mixed", or "" when it cannot be read */
std::string inmemMemState(const std::string &name, int pid);

/* WOC_PROC or /proc */
std::string procDir();

}  // namespace wocr
