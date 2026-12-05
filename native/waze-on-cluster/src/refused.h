// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The service idle: on a head unit that refuses it (cluster-render's
 * head_unit.h): no AVB join, no UDP or FIFO source, no VA-API or MSDK, no
 * cluster renderer connection. It stays up until stopped, holding only its
 * control socket, so neither the socket nor Restart= starts it again, and
 * gives each owner one status, which status.json holds too: state
 * "unsupported", the reason in the app's words ("Unavailable", what an
 * older app shows as is) and the why in "refused". */
#ifndef WOC_REFUSED_H
#define WOC_REFUSED_H

#include <string>

#include "config.h"

namespace woc {

/* The status line it gives. */
std::string refused_status(const std::string &why);

/* 0 once stopped (SIGTERM, SIGINT); 1 when the control socket cannot be had. */
int serve_refused(const cld::Config &cfg, const std::string &why);

/* iDrive 8: the cluster (an IC box) decodes and draws CarPlay's cluster map
 * itself once the patch makes CarPlay offer it (patch/PATCH.md
 * "carplay.conf"), so the service stays idle in the same way, its status
 * state "native" with the reason "Shown by the cluster". */
std::string native_status();
int serve_native(const cld::Config &cfg);

/* 8 where MainApp-21's folder is a directory (an iDrive 8 head unit, as
 * patch/head_unit.js generation tells it), else 7. */
int head_unit_generation(const std::string &mainapp21 = "/usr/lib/oap-mainapp21");

}  // namespace woc

#endif
