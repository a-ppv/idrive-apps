// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/// `woc-recovery` is boot recovery's watcher, `woc-recovery boot carplay|aapd`
/// a boot step. `woc-recovery --check` exits 0: the units run the binary only
/// once it runs on the unit, and the JavaScript otherwise.
fn main() {
    let mut args = std::env::args().skip(1);
    match args.next().as_deref() {
        Some("--check") => std::process::exit(0),
        Some("boot") => woc_daemon::boot::main(args.next()),
        _ => woc_daemon::watcher::main(),
    }
}
