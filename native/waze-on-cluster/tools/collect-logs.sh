#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Robert Nisipeanu
# collect-logs.sh — gather what a report of the map on the cluster needs into
# one archive, to send back. Run it on the head unit as root:
#
#   sh /var/opt/waze-on-cluster/current/collect-logs.sh [-o <folder>]
#
# It writes woc-logs-<UTC date and time>.tar.gz into the folder (/tmp by
# default) and prints its path: both tools' log files (with their .1), the
# journal lines the journal service keeps (in RAM: journal.log and its
# rotations; on /var/opt: the journal-*.log written around failures and at
# shutdowns), its samples of each second (samples.log and its rotations,
# in RAM), CarPlay's boot recovery state with its log of how each start
# was counted, and the shutdown marks of carplay and aapd,
# the renderer's and the capture's status files, this boot's journal of the
# tools and of carplay (what the journal still holds), the list of boots,
# the carplay patch probe (where its edit sites are in this carplay), the
# tools' folders, their local settings, the time and the uptime,
# this boot's journal of aapd and the Android Auto boot step, the aapd
# patch's site report (aapd_patch.js probe: each edit's offset and bytes,
# the backup's and the running copy's SHA-256, the patch record),
# wifi.txt: CarPlay's Wi-Fi band as patchd last read it, each P2P
# interface's /proc/net/dev counters and the kernel's last 802.1X and DHCP
# lines for them, wifi-power.txt: connman's lines about powering Wi-Fi and
# P2P and starting its P2P group, the Wi-Fi driver's failures (a hung or
# crashed chip, firmware that did not load, commands that timed out) and
# the Internet uplink's lines about taking the car's Wi-Fi, the aapd
# patch's status (aapd_patch.js status: its build, edits and backups, and
# the cluster coding), and what logs_extra.js reads:
# the patch records, the aapd boot recovery's state, the restart records the
# boot step kept, the deploy tool's versions and state, and the cluster the
# car is coded with, BMW's restart records, recmgr's crash table and the
# list of kept core dumps (root's to read: the logs service gets them from
# the snapshot its firewall unit takes as root, in SNAPSHOT; run by root, it
# takes them itself), kombi-net.txt, the head unit's link to the cluster as
# it is now: its IPsec associations and counters, the sockets to it,
# vsomeipd's lines about its services and a ping of it (patchd collects it
# as root; run by root, it collects it itself),
# layouts-catalogue.txt, layouts-carplay.session, layouts-carplay.active,
# layouts-aa.session, layouts-aa.active: the cluster map layouts patchd
# compiled and what carplay's and aapd's sessions took,
# patchd-logs.json: patchd's carplay, marker, AVB and audio lines, its
# DLT reader's health and its map layouts (with the refused ones and the
# last runtime registration's outcome), and incidents.txt: the tools' INCIDENT lines with the
# boots and this export, oldest first (logs_extra.js).
# Everything is gathered in a folder of its own, then scrubbed into the
# archive's (logs_extra.js scrub: VINs, MAC and IP addresses, network and
# device names, keys and tokens); a file that cannot be scrubbed is left out.
# Anything missing is left out, and a step that fails leaves out only its
# part. It changes nothing on the unit but the archive.
# POSIX sh, for the unit's shell.
set -u
umask 077

PROC_NET_DEV=${WOC_PROC_NET_DEV:-/proc/net/dev}
WIFI_BAND=${WOC_WIFI_FILE:-/dev/shm/waze-on-cluster/wifi-band.json}
SNAPSHOT=${WOC_LOGS_SNAPSHOT:-/run/waze-on-cluster-logs}
# prefixes the paths of the files copied (tests)
ROOT=${WOC_LOGS_ROOT:-}

OUTDIR=/tmp
if [ "${1:-}" = -o ] && [ -n "${2:-}" ]; then
    OUTDIR=$2
elif [ $# -gt 0 ]; then
    echo "usage: collect-logs.sh [-o <folder>]" >&2
    exit 2
fi

STAMP=$(date -u +%Y%m%dT%H%M%SZ)
NAME=woc-logs-$STAMP
OUT=$OUTDIR/$NAME.tar.gz
PART=$OUTDIR/.$NAME.tar.gz.part
STAGE=$(mktemp -d /tmp/woc-logs.XXXXXX) || { echo "collect-logs: cannot make a folder in /tmp" >&2; exit 1; }
trap 'rm -rf "$STAGE"; rm -f "$PART"' EXIT
trap 'exit 1' INT TERM
# DIR: what is gathered, unscrubbed; OUTDIR/NAME: the archive's, scrubbed
DIR=$STAGE/raw
mkdir -p "$DIR" "$STAGE/$NAME"

# copy SRC DEST_NAME: a regular file (never a link), silently skipped otherwise
copy() {
    if [ -f "$1" ] && [ ! -L "$1" ]; then
        cat "$1" > "$DIR/$2" 2>/dev/null || rm -f "$DIR/$2"
    fi
}

for tool in cluster-render waze-on-cluster; do
    for f in "$tool.log" "$tool.log.1"; do
        copy "$ROOT/var/opt/$tool/log/$f" "$f"
    done
    copy "$ROOT/var/opt/$tool/$tool.local.conf" "$tool.local.conf"
done
for f in "$ROOT"/run/waze-on-cluster-journal/journal.log* "$ROOT"/var/opt/waze-on-cluster/journal/journal-*.log; do
    copy "$f" "kept-${f##*/}"
done
for f in "$ROOT"/run/waze-on-cluster-journal/samples.log*; do
    copy "$f" "${f##*/}"
done
copy "$ROOT/var/opt/waze-on-cluster/boot-recovery.json" boot-recovery.json
copy "$ROOT/var/opt/waze-on-cluster/shutdown" boot-recovery-shutdown
copy "$ROOT/var/opt/waze-on-cluster/shutdown-aapd" boot-recovery-shutdown-aapd

for f in /run/cluster-render/*; do
    copy "$f" "run-cluster-render-${f##*/}"
done
for f in status.json probe.txt; do
    copy "/run/waze-on-cluster/$f" "run-waze-on-cluster-$f"
done
# the map layouts: patchd's catalogue, and carplay's and aapd's sessions and last switches
copy "$ROOT/var/opt/waze-on-cluster/layouts" layouts-catalogue.txt
for f in carplay.session carplay.active aa.session aa.active; do
    copy "$ROOT/run/waze-on-cluster/layouts/$f" "layouts-$f"
done

if command -v journalctl >/dev/null 2>&1; then
    for unit in cluster-render waze-on-cluster waze-on-cluster-patchd waze-on-cluster-boot waze-on-cluster-recovery \
            waze-on-cluster-capture waze-on-cluster-journal waze-on-cluster-journal.timer waze-on-cluster-logs \
            waze-on-cluster-logs-fw waze-on-cluster-aa-boot carplay aapd; do
        journalctl -b -o short-precise --no-pager -u "$unit" 2>/dev/null |
            grep -v -E '\] (Intercepting function|Blocked function|Notice in function: findThreadByName)' > "$DIR/journal-$unit.txt"
    done
    journalctl --list-boots --no-pager > "$DIR/boots.txt" 2>/dev/null
fi

HERE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
NODE=$(command -v node || echo /usr/bin/node)
if [ -f "$HERE/carplay_patch.js" ]; then
    "$NODE" "$HERE/carplay_patch.js" probe > "$DIR/carplay-probe.txt" 2>&1
fi
AAPD=${WOC_AAPD:-/usr/bin/aapd}
if [ -f "$HERE/aapd_patch.js" ]; then
    if [ "$(id -u 2>/dev/null)" = 0 ]; then
        "$NODE" "$HERE/aapd_patch.js" status --target "$AAPD" --kombi "$ROOT/run/variant/kombi" > "$DIR/aapd-status.txt" 2>&1
    else
        # /run/variant/kombi is root's and the provider's: the cluster as
        # the root snapshot read it (coding.txt)
        "$NODE" "$HERE/aapd_patch.js" status --target "$AAPD" --coding-from "$SNAPSHOT/coding.txt" > "$DIR/aapd-status.txt" 2>&1
    fi
    "$NODE" "$HERE/aapd_patch.js" probe --target "$AAPD" > "$DIR/aapd-probe.txt" 2>&1
fi
if [ -f "$HERE/logs_extra.js" ]; then
    "$NODE" "$HERE/logs_extra.js" report "$DIR" > /dev/null 2>&1
    if [ "$(id -u 2>/dev/null)" = 0 ]; then
        "$NODE" "$HERE/logs_extra.js" snapshot "$DIR" > /dev/null 2>&1
    else
        for f in "$SNAPSHOT"/*; do
            copy "$f" "${f##*/}"
        done
    fi
    "$NODE" "$HERE/logs_extra.js" patchd "$DIR" > /dev/null 2>&1
    "$NODE" "$HERE/logs_extra.js" kombi-net "$DIR" > /dev/null 2>&1
fi

ls -l /var/opt/cluster-render /var/opt/waze-on-cluster /var/opt/waze-on-cluster/journal /var/opt/waze-on-cluster/saved \
    /run/waze-on-cluster-journal > "$DIR/ls.txt" 2>&1

# The kernel's lines for the P2P interfaces: the journal's (the logs
# service's group reads it), else dmesg's.
P2P_LINES='(802_1X|DHCP)\[p2p-'
{
    echo "-- CarPlay Wi-Fi band (patchd, $WIFI_BAND)"
    cat "$WIFI_BAND" 2>/dev/null || echo "(none)"
    echo "-- P2P interfaces in $PROC_NET_DEV"
    grep -E '^ *p2p-[^:]*:' "$PROC_NET_DEV" 2>/dev/null || echo "(none)"
    echo "-- 802.1X and DHCP lines for P2P interfaces (the last 60)"
    LINES=$(journalctl -k -b -o short-precise --no-pager 2>/dev/null | grep -E "$P2P_LINES" | tail -n 60)
    [ -n "$LINES" ] || LINES=$(dmesg 2>/dev/null | grep -E "$P2P_LINES" | tail -n 60)
    if [ -n "$LINES" ]; then echo "$LINES"; else echo "(none)"; fi
} > "$DIR/wifi.txt"

# The car's devicemanager switches the car's Wi-Fi off, and keeps it off,
# when connman's Wi-Fi or P2P is not powered just after it powers them on:
# connman's lines about its technologies and about starting its P2P group,
# the Wi-Fi driver's failures, and the uplink's lines about taking and
# giving back the car's Wi-Fi, over this boot (sleeps included). Only lines
# of the connman functions that name a technology, power it on and off or
# follow its radio's block, connman's P2P failures with their error, and
# uplink lines that never name a network, each matched from the start of
# the message: connman's other lines may carry the car's hotspot name.
CONNMAN_LINES='^[^]]*\]: (src/technology\.c:(technology_(get|enable|disable)|__connman_technology_(enabled|disabled)|powered_changed|[a-z_]*rfkill[a-z_]*)\(\)|gsupplicant/supplicant\.c:[a-z_]*p2p[a-z_]*\(\) (P2P group add failure|Unable to start p2p group|Unable to set P2P Device configuration))'
# The failure messages of the Broadcom (bcmdhd) and NXP (moal) drivers,
# matched at the start of the message (after the journal's or dmesg's
# prefix and the reporting function's name, if any). Once the chip is down
# bcmdhd repeats a line for every command, so the first lines, which say
# why, are kept with the last.
DRIVER_LINES='^([^ ]+ +[0-9]+ [0-9:.]+ [^ ]+ kernel:|\[[^]]*\]) ([A-Za-z0-9_]+( ?[:,])? *)?(Event HANG sen[dt] up|HANG was sent up earlier|TRAP occurred|FW TRAP has occurred|dongle is not up|(bus|BUS) is (down|DOWN)|'"'"'?[Rr]esumed on timeout|dhd_bus_init failed|failed to download firmware|p2p_ifdel failed|Set P2P in firmware failed|fail when driver hang|EVENT_FW_HANG_REPORT|==== FW DUMP|request_firmware(_nowait)?(\(\))? failed|FW download failure|Timeout cmd id|IOCTL timeout)'
# ends N: the first N lines and the last N, with how many were left out
ends() {
    awk -v n="$1" 'NR <= n { print; next } { r[NR % n] = $0 }
        END { s = n + 1; if (NR > 2 * n) { print "(" NR - 2 * n " lines left out)"; s = NR - n + 1 } for (i = s; i <= NR; i++) print r[i % n] }'
}
UPLINK_LINES='^[^]]*\]: wifi: (the unit woke|taking |giving |keeping |unblocked |waiting for the car|(wlan[0-9a-z]*|switched) (on|off)$|using the car|the car.s wpa_supplicant started again |the car.s Wi-Fi is off$|preparing for sleep)'
{
    echo "-- connman: Wi-Fi and P2P powered on and off, P2P failures (the last 300)"
    LINES=$(journalctl -b -o short-precise --no-pager -u connman 2>/dev/null | grep -E "$CONNMAN_LINES" | tail -n 300)
    if [ -n "$LINES" ]; then echo "$LINES"; else echo "(none)"; fi
    echo "-- kernel: Wi-Fi driver failures (the first 50 and the last 50)"
    LINES=$(journalctl -k -b -o short-precise --no-pager 2>/dev/null | grep -E "$DRIVER_LINES" | ends 50)
    [ -n "$LINES" ] || LINES=$(dmesg 2>/dev/null | grep -E "$DRIVER_LINES" | ends 50)
    if [ -n "$LINES" ]; then echo "$LINES"; else echo "(none)"; fi
    echo "-- mgu-uplink: the car's Wi-Fi taken and given back (the last 200)"
    LINES=$(journalctl -b -o short-precise --no-pager -u mgu-uplink 2>/dev/null | grep -E "$UPLINK_LINES" | tail -n 200)
    if [ -n "$LINES" ]; then echo "$LINES"; else echo "(none)"; fi
} > "$DIR/wifi-power.txt"

{
    echo "date: $(date 2>/dev/null)"
    echo "utc: $(date -u 2>/dev/null)"
    echo "uptime: $(uptime 2>/dev/null)"
} > "$DIR/time.txt"

if [ -f "$HERE/logs_extra.js" ]; then
    "$NODE" "$HERE/logs_extra.js" incidents "$DIR" > /dev/null 2>&1
    "$NODE" "$HERE/logs_extra.js" scrub "$DIR" "$STAGE/$NAME" > /dev/null 2>&1 ||
        echo "the scrub failed; what it had not written is left out" >> "$STAGE/$NAME/left-out.txt"
else
    echo "no scrubber; everything is left out" > "$STAGE/$NAME/left-out.txt"
fi

if ! tar -cf "$STAGE/$NAME.tar" -C "$STAGE" "$NAME" 2>/dev/null || ! gzip -c "$STAGE/$NAME.tar" > "$PART" ||
        ! mv "$PART" "$OUT"; then
    echo "collect-logs: could not write $OUT" >&2
    exit 1
fi
echo "$OUT"
