// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
//! waze-on-cluster's native daemons: boot recovery's watcher (woc-recovery)
//! and the journal keeper (woc-journal), on the same files, locks and event
//! loop.

pub mod evloop;
pub mod files;
pub mod json;
pub mod keeper;
pub mod sha256;
pub mod sys;
pub mod watcher;
