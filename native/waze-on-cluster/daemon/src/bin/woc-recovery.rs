// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/// `woc-recovery --check` exits 0: the units run the binary only once it runs on
/// the unit, and the JavaScript otherwise.
fn main() {
    if std::env::args().nth(1).as_deref() == Some("--check") {
        std::process::exit(0);
    }
    woc_daemon::watcher::main()
}
