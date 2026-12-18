#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Robert Nisipeanu
# libwocpatch.so against a test program (target.c): all or nothing, only the
# plan's program, the result file, the redirects, Android Auto's receive
# buffer (fstatfail.c fails fstat); its guidance hooks against
# stand-ins of the Cinemo SDK and vsomeip (guide.c, someip.cpp); its cluster
# view hooks against a stand-in of Cinemo's CarPlay library (cinemo_cp.c,
# view.c). Run by `make test-preload` in the unit's
# toolchain image: preload_test.sh <libwocpatch.so> <target> <work dir>
set -eu
LIB=$1 BIN=$2 W=$3
mkdir -p "$W"
fails=0
ok() { echo "ok: $*"; }
bad() { echo "FAIL: $*"; fails=$((fails + 1)); }
id=$(readelf -n "$BIN" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')
set -- $("$BIN" dump)
mva=$2 mstock=$3; ava=$5 astock=$6
mpatched=$(printf 'patched message' | od -An -tx1 | tr -d ' \n')00
apatched=2a000000
plan() {   # plan <file> <build-id> <answer stock> [extra line]
    { echo "wocplan 1"; echo "build-id $2"
      echo "edit message $mva $mstock $mpatched"; echo "edit answer $ava $3 $apatched"
      [ -n "${4:-}" ] && echo "$4"; echo "end ${5:-2}"; } > "$1"
}
run() {   # run <plan> [args] -> stdout of the target; result in $W/result
    : > "$W/result"
    p=$1; shift
    WOC_PATCH_PLAN=$p WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$BIN" "$@" 2> "$W/err"
}
stock="stock message!! 41414141"

plan "$W/p1" "$id" "$astock"
out=$(run "$W/p1")
[ "$out" = "patched message 2a
child" ] && ok "the plan's edits in .rodata and .text applied" || bad "applied: got '$out' $(cat "$W/err")"
grep -q '"applied":true,.*"edits":\["message","answer"\]' "$W/result" && ok "result: applied, both edits" || bad "result: $(cat "$W/result")"
grep -q '"pid":[1-9][0-9]*,' "$W/result" && grep -q 'applied 2 edits in memory' "$W/err" && ok "stderr says so" || bad "stderr: $(cat "$W/err")"

plan "$W/p2" 0000000000000000000000000000000000000000 "$astock"
out=$(run "$W/p2")
[ "$out" = "$stock
child" ] && [ ! -s "$W/result" ] && [ ! -s "$W/err" ] && ok "another program's plan: nothing, no result" || bad "other build: '$out' result '$(cat "$W/result")'"

plan "$W/p3" "$id" 00000000
out=$(run "$W/p3")
[ "$(echo "$out" | head -1)" = "$stock" ] && grep -q '"applied":false' "$W/result" && grep -q 'answer at .* does not read as' "$W/result" \
    && ok "one site not stock: nothing applied (the other site stays stock)" || bad "mismatch: '$out' $(cat "$W/result")"

plan "$W/p4" "$id" "$astock"; head -c -6 "$W/p4" > "$W/p4c"
out=$(run "$W/p4c")
[ "$(echo "$out" | head -1)" = "$stock" ] && [ ! -s "$W/result" ] && grep -q 'cut short\|not ended' "$W/err" && ok "a plan cut short: nothing, said on stderr, no result" || bad "cut short: $(cat "$W/result" "$W/err")"

plan "$W/p5" "$id" "$astock" "hook answer 1000 x"
out=$(run "$W/p5")
[ "$(echo "$out" | head -1)" = "$stock" ] && grep -q 'unknown line kind' "$W/err" && ok "a kind this library does not know: nothing" || bad "unknown kind: $(cat "$W/result")"

plan "$W/p6" "$id" "$astock" "" 3
out=$(run "$W/p6")
[ "$(echo "$out" | head -1)" = "$stock" ] && grep -q 'its end says 3' "$W/err" && ok "an edit count that does not match: nothing" || bad "count: $(cat "$W/result")"

{ echo "wocplan 1"; echo "build-id $id"; echo "edit far ffffff00 00 01"; echo "end 1"; } > "$W/p7"
out=$(run "$W/p7")
[ "$(echo "$out" | head -1)" = "$stock" ] && grep -q 'not in a loaded part' "$W/result" && ok "an address outside the program: nothing" || bad "outside: $(cat "$W/result")"

{ echo "wocplan 1"; echo "build-id $id"; echo "edit wrap ffffffffffffffff 0000 0101"; echo "end 1"; } > "$W/p7b"
out=$(run "$W/p7b")
[ "$(echo "$out" | head -1)" = "$stock" ] && grep -q 'address overflow' "$W/result" && ok "an address that overflows vaddr+len: nothing" || bad "overflow: $(cat "$W/result")"

out=$(WOC_PATCH_PLAN=$W/none WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$BIN" 2>/dev/null)
[ "$(echo "$out" | head -1)" = "$stock" ] && ok "no plan file: stock" || bad "no plan: $out"

out=$(LD_PRELOAD=$LIB "$BIN" 2>&1)
[ "$out" = "$stock
child" ] && ok "no WOC_PATCH_PLAN: stock, silent" || bad "unarmed: $out"

# Another library's thread, started before ours (libdlt's in carplay): applied.
THR=$(dirname "$BIN")/libthread.so
: > "$W/result"
out=$(WOC_PATCH_PLAN=$W/p1 WOC_PATCH_RESULT=$W/result LD_PRELOAD="$LIB $THR" "$BIN" 2>/dev/null)
[ "$(echo "$out" | head -1)" = "patched message 2a" ] && grep -q '"applied":true,"threads":2' "$W/result" \
    && ok "a thread another library started: applied, code pages kept executable" || bad "with a thread: '$out' $(cat "$W/result")"

# The test build that aborts once it has applied: the process ends with SIGABRT
# (an armed start that crashes, which boot recovery counts).
CRASH=$(dirname "$LIB")/libwocpatch-crash.so
: > "$W/result"
WOC_PATCH_PLAN=$W/p1 WOC_PATCH_RESULT=$W/result LD_PRELOAD=$CRASH "$BIN" >/dev/null 2>&1 && rc=0 || rc=$?
[ "$rc" -eq 134 ] && grep -q '"applied":true' "$W/result" && ok "the crash test build applies, then aborts" || bad "crash build: rc $rc $(cat "$W/result")"

# The result file is never created by the library.
rm -f "$W/result"
WOC_PATCH_PLAN=$W/p1 WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$BIN" >/dev/null 2>&1
[ ! -e "$W/result" ] && ok "a missing result file is not created" || bad "result created"

# A plan's redirect: once applied, a read of <from> opens <to>, by fopen,
# open and openat alike; a write opens <from> itself. Not applied (a site
# not stock), or in another program, nothing is redirected.
echo "the original" > "$W/from"; echo "the copy" > "$W/to"
plan "$W/p8" "$id" "$astock" "redirect $W/from $W/to"
out=$(run "$W/p8" read "$W/from")
[ "$out" = "patched message 2a
fopen the copy
open the copy
openat the copy
write itself" ] && grep -q '"applied":true' "$W/result" && ok "redirect: reads open the copy once applied, writes the file itself" || bad "redirect: '$out' $(cat "$W/err")"
plan "$W/p9" "$id" 00000000 "redirect $W/from $W/to"
out=$(run "$W/p9" read "$W/from")
[ "$out" = "$stock
fopen the original
open the original
openat the original
write itself" ] && grep -q '"applied":false' "$W/result" && ok "redirect: nothing redirected when the edits are not applied" || bad "redirect, not applied: '$out'"
plan "$W/p10" 0000000000000000000000000000000000000000 "$astock" "redirect $W/from $W/to"
out=$(run "$W/p10" read "$W/from")
[ "$(echo "$out" | sed -n 2p)" = "fopen the original" ] && ok "redirect: another program's plan redirects nothing" || bad "redirect, other build: '$out'"
out=$(run "$W/p8" read "$W/to")
[ "$(echo "$out" | sed -n 2p)" = "fopen the copy" ] && ok "redirect: other paths open as they are" || bad "redirect, other path: '$out'"
plan "$W/p13" "$id" "$astock" "redirect $W/from $W/missing"
out=$(run "$W/p13" read "$W/from")
[ "$out" = "patched message 2a
fopen the original
open the original
openat the original
write itself" ] && grep -q '"applied":true' "$W/result" && ok "redirect: a target that does not exist leaves the open as it is, errno too" || bad "redirect, no target: '$out'"
plan "$W/p11" "$id" "$astock" "redirect from $W/to"
out=$(run "$W/p11" read "$W/from")
[ "$(echo "$out" | sed -n 2p)" = "fopen the original" ] && grep -q 'bad redirect line' "$W/err" && ok "redirect: a relative path refuses the plan" || bad "redirect, relative: '$out' $(cat "$W/err")"

# std::ifstream, as aapd reads its configuration: redirected too. The plan
# names the test program's ELF header, unchanged, as its one edit.
IFS_BIN=$(dirname "$BIN")/ifstream
ifs_id=$(readelf -n "$IFS_BIN" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')
{ echo "wocplan 1"; echo "build-id $ifs_id"; echo "edit header 0 7f454c46 7f454c46"; echo "redirect $W/from $W/to"; echo "end 1"; } > "$W/p12"
: > "$W/result"
out=$(WOC_PATCH_PLAN=$W/p12 WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$IFS_BIN" "$W/from" 2> "$W/err")
[ "$out" = "ifstream the copy" ] && grep -q '"applied":true' "$W/result" && ok "redirect: std::ifstream reads the copy" || bad "ifstream: '$out' $(cat "$W/err" "$W/result")"

# The phone's guidance: carplay's hook against the Cinemo stand-in, aapd's
# against the vsomeip stand-in, each only in the plan's program and only
# with the socket and hook named.
D=$(dirname "$BIN")
GUIDE=$D/guide SOMEIP=$D/someip SOCK=$W/guide.sock
gplan() {   # gplan <file> <program>: a plan for that program, its ELF header unchanged
    { echo "wocplan 1"; echo "build-id $(readelf -n "$2" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')"
      echo "edit header 0 7f454c46 7f454c46"; echo "end 1"; } > "$1"
}
gplan "$W/pg" "$GUIDE"; gplan "$W/ps" "$SOMEIP"
grun() {   # grun <plan> <hook> <program> [args]
    p=$1 h=$2 b=$3; shift 3
    : > "$W/result"
    WOC_PATCH_PLAN=$p WOC_PATCH_RESULT=$W/result WOC_GUIDANCE_SOCKET=$SOCK WOC_GUIDANCE_HOOK=$h LD_PRELOAD=$LIB "$b" "$@" 2> "$W/err"
}
out=$(grun "$W/pg" cinemo "$GUIDE")
[ "$(echo "$out" | sed -n 1,2p)" = "open 59 update 1 maneuver 6 lane 1
session hooked guidance hooked" ] && ok "CarPlay: Open and every callback still run, their results passed back" || bad "carplay hook: '$out' $(cat "$W/err")"
[ "$(echo "$out" | grep -c '^maneuver ')" -eq 6 ] && echo "$out" | grep -q '^maneuver 7 type 30 road Rotunda dist 800 exit 90$' \
    && echo "$out" | grep -q '^maneuver 8 type 12 road  dist 50 exit -$' && ok "CarPlay: six manoeuvres sent, each as the SDK passed it" || bad "manoeuvres: '$out'"
echo "$out" | grep -q '^update state 1 dist 300 units 2 road Rua Atual list 3,4,5,6,7,8$' && ok "CarPlay: the update with the current list" || bad "update: '$out'"
grep -q 'guidance hook cinemo to' "$W/err" && ok "CarPlay: stderr names the hook" || bad "stderr: $(cat "$W/err")"
out=$(grun "$W/pg" cinemo "$GUIDE" twice)
[ "$(echo "$out" | grep '^open' | sed -n 2p)" = "open 59 update 2 maneuver 12 lane 2" ] && [ "$(echo "$out" | grep -c '^update ')" -eq 2 ] \
    && ok "CarPlay: a second session hooked as well, the vtable copies reused" || bad "second session: '$out'"
export WOC_TEST_SESSION=other
out=$(grun "$W/pg" cinemo "$GUIDE")
unset WOC_TEST_SESSION
[ "$out" = "open 59 update 1 maneuver 6 lane 1
session stock guidance stock" ] && ok "CarPlay: a session whose class is not an ICinemoIAP, nothing hooked, nothing sent" || bad "other session: '$out' $(cat "$W/err")"
out=$(grun "$W/pg" cinemo "$GUIDE" other)
[ "$out" = "open 59 update 1 maneuver 6 lane 1
session hooked guidance stock" ] && ok "CarPlay: a route guidance object whose class is not an ICinemoIAPRouteGuidance, not hooked, nothing sent" || bad "other guidance: '$out' $(cat "$W/err")"
out=$(grun "$W/pg" cinemo "$GUIDE" bad)
long=$(i=0; while [ $i -lt 127 ]; do printf '\303\251'; i=$((i + 1)); done)
first64=$(i=0; while [ $i -lt 64 ]; do [ $i -gt 0 ] && printf ','; printf '%d' $i; i=$((i + 1)); done)
[ "$(echo "$out" | sed -n '/^bad /,$p')" = "bad update 14 maneuver 12
maneuver 3 type 2 road Fim dist 120 exit -
maneuver 4 type 2 road $long dist 120 exit -
maneuver 5 type 54 road Rua Um dist 120 exit -
maneuver 6 type 2 road Rua Um dist 120 exit - angles 16
update state 1 dist 300 units 2 road Rua Atual list $first64
update state 1 dist 300 units 2 road Rua Atual list 3,9
update state 1 dist 300 units 2 road Rua Atual list 3,4,5,6,7,8" ] \
    && ok "CarPlay: unreadable structs, strings and lists, values out of range and strings not UTF-8 sent nothing; carplay's callbacks still ran; the good ones went out, lists cut to their caps, any type and index as sent" \
    || bad "bad structs: '$out' $(cat "$W/err")"
with=$(grun "$W/pg" cinemo "$GUIDE" bench 2000 | grep '^bench')
without=$(WOC_GUIDANCE_SOCKET=$SOCK "$GUIDE" bench 2000 | grep '^bench')
echo "info: CarPlay callback, hooked: $with; stock: $without (ns)"
out=$(WOC_GUIDANCE_SOCKET=$SOCK WOC_GUIDANCE_HOOK=cinemo LD_PRELOAD=$LIB "$GUIDE" 2>&1)
[ "$out" = "open 59 update 1 maneuver 6 lane 1
session stock guidance stock" ] && ok "CarPlay: no plan, nothing hooked, nothing sent" || bad "unarmed: '$out'"
gplan "$W/po" "$BIN"
out=$(grun "$W/po" cinemo "$GUIDE")
[ "$out" = "open 59 update 1 maneuver 6 lane 1
session stock guidance stock" ] && ok "CarPlay: another program's plan, nothing hooked" || bad "other plan: '$out'"
: > "$W/result"
out=$(WOC_PATCH_PLAN=$W/pg WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$GUIDE" 2>&1 | grep -v 'applied 1 edits')
[ "$out" = "open 59 update 1 maneuver 6 lane 1
session stock guidance stock" ] && ok "CarPlay: the plan applied but no hook named, nothing hooked" || bad "no hook named: '$out'"
out=$(grun "$W/pg" someip "$GUIDE")
[ "$(echo "$out" | sed -n 2p)" = "session stock guidance stock" ] && ok "CarPlay: aapd's hook named, carplay's not taken" || bad "other hook: '$out'"
out=$(: > "$W/result"; WOC_PATCH_PLAN=$W/pg WOC_PATCH_RESULT=$W/result WOC_GUIDANCE_SOCKET=$W/nobody.sock WOC_GUIDANCE_HOOK=cinemo LD_PRELOAD=$LIB "$GUIDE" 2>/dev/null)
[ "$(echo "$out" | sed -n 1,2p)" = "open 59 update 1 maneuver 6 lane 1
session hooked guidance hooked" ] && ok "CarPlay: nobody listening, carplay runs on" || bad "no listener: '$out'"
out=$(grun "$W/ps" someip "$SOMEIP")
[ "$out" = "sent fb35 13 300
sent 1234 13 300
sent fb35 12 4
sent fb35 9 8
someip method 13 version 1 bytes 300 00..2b
someip method 9 version 1 bytes 8 00..01
use count 1" ] && ok "aapd: every message sent, 0xFB35's events and guidance state passed on, the payload's references given back" || bad "someip hook: '$out' $(cat "$W/err")"
out=$(grun "$W/ps" cinemo "$SOMEIP")
[ "$(echo "$out" | grep -c '^someip')" -eq 0 ] && [ "$(echo "$out" | grep -c '^sent')" -eq 4 ] && ok "aapd: carplay's hook named, nothing passed on" || bad "someip, other hook: '$out'"
out=$(WOC_GUIDANCE_SOCKET=$SOCK WOC_GUIDANCE_HOOK=someip LD_PRELOAD=$LIB "$SOMEIP" 2>&1)
[ "$(echo "$out" | grep -c '^someip')" -eq 0 ] && [ "$(echo "$out" | grep -c '^sent')" -eq 4 ] && ok "aapd: no plan, nothing passed on" || bad "someip unarmed: '$out'"

# Android Auto's receive buffer: in a program whose plan redirects
# /etc/aapd.conf, the first SO_RCVBUF of exactly 16384 on each connected TCP
# socket is skipped; every later call on it, and every other socket, passes.
armed="accepted 16384 kept
accepted 16384 set
accepted 65536 set
accepted 16384 set
reconnect 16384 kept
reconnect 16384 set
other-first 40000 set
other-first 16384 set
smaller 8192 set
listener 16384 set
unconnected 16384 set
udp 16384 set
udp-connected 16384 set
unix 16384 set
after-others 16384 kept"
passed=$(echo "$armed" | sed 's/ kept$/ set/')
plan "$W/p14" "$id" "$astock" "redirect /etc/aapd.conf $W/to"
out=$(run "$W/p14" sock)
[ "$out" = "patched message 2a
$armed" ] && ok "aapd: the first SO_RCVBUF 16384 of each connection skipped, later calls and other sockets passed, errno kept" || bad "aapd sock: '$out' $(cat "$W/err")"
out=$(WOC_GUIDANCE_HOOK=someip run "$W/p14" sock)
[ "$out" = "patched message 2a
$armed" ] && ok "aapd with its guidance hook: the same" || bad "aapd sock, someip: '$out' $(cat "$W/err")"
: > "$W/result"
out=$(WOC_PATCH_PLAN=$W/p14 WOC_PATCH_RESULT=$W/result LD_PRELOAD="$LIB $(dirname "$BIN")/libfstatfail.so" "$BIN" sock-fstat 2> "$W/err")
[ "$out" = "patched message 2a
fstat-fails 16384 set
then 16384 set
then 16384 set
reconnect 16384 kept" ] && ok "aapd: a socket fstat fails on passes, its next calls too, the next connection skipped again" || bad "aapd sock, fstat fails: '$out' $(cat "$W/err")"
out=$(WOC_GUIDANCE_HOOK=someip run "$W/p1" sock)
[ "$out" = "patched message 2a
$passed" ] && ok "a plan without the aapd.conf redirect, aapd's hook named: every SO_RCVBUF passed" || bad "someip, no redirect: '$out' $(cat "$W/err")"
out=$(WOC_GUIDANCE_HOOK=cinemo run "$W/p1" sock)
[ "$out" = "patched message 2a
$passed" ] && ok "carplay: every SO_RCVBUF passed" || bad "carplay sock: '$out' $(cat "$W/err")"
plan "$W/p15" "$id" 00000000 "redirect /etc/aapd.conf $W/to"
out=$(run "$W/p15" sock)
[ "$out" = "$stock
$passed" ] && grep -q '"applied":false' "$W/result" && ok "aapd plan not applied: every SO_RCVBUF passed" || bad "unapplied sock: '$out' $(cat "$W/err")"
out=$(LD_PRELOAD=$LIB "$BIN" sock 2>/dev/null)
[ "$out" = "$stock
$passed" ] && ok "no plan: every SO_RCVBUF passed" || bad "unarmed sock: '$out'"
out=$("$BIN" sock)
[ "$out" = "$stock
$passed" ] && ok "the test program alone: every SO_RCVBUF set" || bad "no library: '$out'"

# CarPlay's keyframe request: carplay's ICinemoCarPlay hooked against the
# Cinemo stand-in (kf_cinemo.c), the request's folder watched from the glib
# stand-in's main loop (kf_loop.c), keyframe.c playing carplay.
KF=$D/keyframe KD=$W/kf
UUID=dd44b566-fa53-4893-b573-b6344b262958 URL=maps:/car/instrumentcluster/map
gplan "$W/pk" "$KF"
kfrun() {   # kfrun <plan> <keyframe.c's args>
    p=$1; shift
    : > "$W/result"
    WOC_PATCH_PLAN=$p WOC_PATCH_RESULT=$W/result WOC_KEYFRAME_DIR=$KD LD_PRELOAD=$LIB "$KF" "$@" 2> "$W/err"
}
rm -rf "$KD"; mkdir "$KD"
out=$(kfrun "$W/pk" stream main 2600 "100:req=keyframe 1" "300:req=keyframe 2" "1900:req=showui 3" "2200:req=showui 4")
[ "$out" = "vtable hooked forces 3 shows 2 uuid $UUID url $URL showuuid $UUID" ] \
    && ok "keyframe: requests call ForceKeyframe and ShowUI with carplay's uuid and URL, at most every 1.5 s and 30 s" || bad "keyframe: '$out' $(cat "$W/err")"
grep -q 'keyframe: on: ForceKeyframe slot 7, ShowUI slot 11; watching' "$W/err" && grep -q "request 1: ForceKeyframe(\"$UUID\") returned 0x0" "$W/err" \
    && grep -q "request 3: ShowUI(\"$URL\", \"$UUID\") returned 0x0" "$W/err" && ! grep -q 'request [24]:' "$W/err" \
    && ok "keyframe: stderr names the slots and each call made" || bad "keyframe stderr: $(cat "$W/err")"
out=$(kfrun "$W/pk" nostream main 600 "100:req=keyframe 1")
[ "$out" = "vtable hooked forces 0 shows 0 uuid - url - showuuid -" ] && grep -q 'request 1: carplay has not started the cluster stream' "$W/err" \
    && ok "keyframe: before carplay starts the cluster stream nothing is asked" || bad "keyframe nostream: '$out' $(cat "$W/err")"
rm -rf "$KD"
out=$(kfrun "$W/pk" stream main 2900 "300:mkdir" "2500:req=keyframe 1")
[ "$out" = "vtable hooked forces 2 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q 'is not there' "$W/err" && grep -q "watching $KD" "$W/err" \
    && ok "keyframe: a folder made after carplay starts is watched once there" || bad "keyframe late folder: '$out' $(cat "$W/err")"
out=$(kfrun "$W/pk" stream main 3000 "100:rmdir" "300:mkdir" "2600:req=keyframe 1")
[ "$out" = "vtable hooked forces 2 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q "watching $KD" "$W/err" \
    && ok "keyframe: a folder removed and made again (the render restarting) is watched again" || bad "keyframe folder again: '$out' $(cat "$W/err")"
out=$(kfrun "$W/pk" stream thread 600 "100:req=keyframe 1")
[ "$out" = "vtable hooked forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q "not carplay's main thread: off" "$W/err" \
    && ok "keyframe: a main loop off carplay's main thread asks nothing" || bad "keyframe thread: '$out' $(cat "$W/err")"
out=$(kfrun "$W/pk" stream main 600 "100:req=hello")
[ "$out" = "vtable hooked forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q 'neither keyframe nor showui' "$W/err" \
    && ok "keyframe: a request of another kind asks nothing" || bad "keyframe other request: '$out' $(cat "$W/err")"
out=$(export WOC_TEST_KF=error; kfrun "$W/pk" stream main 600 "100:req=keyframe 1")
[ "$out" = "vtable hooked forces 2 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q "ForceKeyframe(\"$UUID\") returned 0x80004005" "$W/err" \
    && ok "keyframe: Cinemo's error said, carplay runs on" || bad "keyframe error: '$out' $(cat "$W/err")"
out=$(export LD_LIBRARY_PATH=$D/bare; kfrun "$W/pk" stream main 600 "100:req=keyframe 1")
[ "$out" = "vtable hooked forces 2 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q 'on: ForceKeyframe slot 7, ShowUI slot 11' "$W/err" \
    && LD_LIBRARY_PATH=$D/bare ldd "$KF" | grep -q "$D/bare/libkfcinemo.so" && strings -a "$D/bare/libkfcinemo.so" | grep -qx '\[0x%p\]->ForceKeyframe()' \
    && ok "keyframe: a library logging ForceKeyframe() without its argument: found the same" || bad "keyframe bare text: '$out' $(cat "$W/err")"
out=$(export WOC_TEST_KF=other; kfrun "$W/pk" stream main 600 "100:req=keyframe 1")
[ "$out" = "vtable stock forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q 'does not check (its class is not CinemoCarPlay' "$W/err" \
    && ok "keyframe: another class: its vtable left, nothing asked" || bad "keyframe other class: '$out' $(cat "$W/err")"
out=$(export WOC_TEST_KF=twice; kfrun "$W/pk" stream main 600 "100:req=keyframe 1")
[ "$out" = "vtable stock forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q 'not one slot each for ForceKeyframe and ShowUI' "$W/err" \
    && ok "keyframe: ShowUI in two slots: its vtable left" || bad "keyframe twice: '$out' $(cat "$W/err")"
out=$(WOC_KEYFRAME_DIR=kf WOC_PATCH_PLAN=$W/pk WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$KF" stream main 300 2> "$W/err")
[ "$out" = "vtable stock forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && grep -q 'keyframe: off: the request.s folder is not an absolute path' "$W/err" \
    && ok "keyframe: a folder that is not an absolute path: off" || bad "keyframe relative: '$out' $(cat "$W/err")"
out=$(WOC_KEYFRAME_DIR=$KD LD_PRELOAD=$LIB "$KF" stream main 600 "100:req=keyframe 1" 2>&1)
[ "$out" = "vtable stock forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && ok "keyframe: no plan: stock, silent" || bad "keyframe unarmed: '$out'"
out=$(kfrun "$W/pg" stream main 600 "100:req=keyframe 1")
[ "$out" = "vtable stock forces 1 shows 1 uuid $UUID url $URL showuuid $UUID" ] && [ ! -s "$W/err" ] \
    && ok "keyframe: another program's plan: stock, silent" || bad "keyframe other plan: '$out' $(cat "$W/err")"
out=$(grun "$W/pg" cinemo "$GUIDE")
! grep -q 'keyframe' "$W/err" && ok "keyframe: silent in a program without CinemoCreateCarPlay" || bad "keyframe in guide: $(cat "$W/err")"

# The cluster's map colours and view: carplay's hooks against the Cinemo
# CarPlay stand-in (cinemo_cp.c), only with the plan's cp-view line for the
# library build loaded.
VIEW=$D/view CPLIB=$D/libcinemocp.so
export WOC_TEST_CONF=$W/view.conf WOC_TEST_STATE=$W/view.state
vplan() {   # vplan <file> [library build-id]: a plan for view with a cp-view line
    { echo "wocplan 1"; echo "build-id $(readelf -n "$VIEW" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')"
      echo "edit header 0 7f454c46 7f454c46"
      echo "cp-view $W/view.conf $W/view.state ${2:-$(readelf -n "$CPLIB" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')} $("$VIEW" facts)"
      echo "end 1"; } > "$1"
}
vplan "$W/pv"; vplan "$W/pv-other" 0123456789abcdef0123456789abcdef01234567
vrun() {   # vrun <plan> [steps]
    p=$1; shift
    : > "$W/result"; : > "$W/view.state"
    WOC_PATCH_PLAN=$p WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$VIEW" "$@" 2> "$W/err"
}
CL=dd44b566-fa53-4893-b573-b6344b262958 MAIN=13997179-6b5c-4b0c-b182-4de0b4b3ff43
rm -f "$W/view.conf"
out=$(vrun "$W/pv" hooked info night0 state2 wait commands info)
[ "$out" = "night hooked
info cluster nightMode 1 keys 1
night 0 -> 0
info cluster nightMode 1 keys 1" ] && grep -q '^hooks on$' "$W/view.state" \
    && ok "view: no settings file: nothing sent, the cluster's nightMode as carplay has it" || bad "view no file: '$out' $(cat "$W/err" "$W/view.state")"
out=$(vrun "$W/pv" auto wait hooked info night0 state2 wait commands info)
[ "$(echo "$out" | sed -n 1,3p)" = "night hooked
info cluster nightMode 1 keys 1
night 0 -> 0" ] && echo "$out" | grep -q "^command setNightMode nightMode false uuid $CL\$" && [ "$(echo "$out" | tail -1)" = "info cluster nightMode 0 keys 1" ] \
    && ok "view: Auto: the car's day sent to the cluster at the session's start, /info follows it" || bad "view auto: '$out' $(cat "$W/err" "$W/view.state")"
out=$(vrun "$W/pv" night info state2 wait commands info day wait commands info)
echo "$out" | grep -q "^command setNightMode nightMode true uuid $CL\$" && echo "$out" | grep -q '^info cluster nightMode 1 keys 1$' \
    && [ "$(echo "$out" | tail -2)" = "command setNightMode nightMode false uuid $CL
info cluster nightMode 0 keys 1" ] && ok "view: Night, then Day while the session runs: each sent at once, /info follows" || bad "view night/day: '$out' $(cat "$W/err")"
out=$(vrun "$W/pv" night state2 wait night1 night0 wait commands)
[ -z "$(echo "$out" | grep '^command')" ] && ok "view: Night: nothing sent before the phone named its cluster, the car's mode not followed" || bad "view fixed: '$out'"
out=$(vrun "$W/pv" auto wait night0 info state2 wait commands night1 wait commands)
[ "$(echo "$out" | grep '^command' | sed -n 1p)" = "command setNightMode nightMode false uuid $CL" ] \
    && [ "$(echo "$out" | grep '^command' | tail -1)" = "command setNightMode nightMode true uuid $CL" ] \
    && ok "view: Auto: the car's day sent, then its night mirrored to the cluster while the session runs" || bad "view mirror: '$out'"
out=$(vrun "$W/pv" auto+panels wait info)
[ "$(echo "$out" | sed -n 1,3p)" = "info cluster nightMode 1 keys 2
panel uid $MAIN 1920 720 290 109 properties [] streams 1 originXPixels 0 originYPixels 0 zIndex 0 uuid $MAIN
panel uid $CL 1088 480 138 61 properties [Instrument Cluster] streams 1 originXPixels 0 originYPixels 0 zIndex 0 uuid $CL" ] \
    && grep -q '^panels-info 1$' "$W/view.state" && ok "view: Same map view: displayPanels, one panel a display, the cluster an Instrument Cluster" || bad "view panels: '$out' $(cat "$W/err" "$W/view.state")"
out=$(vrun "$W/pv" auto+panels wait info info info info info info info)
[ "$(echo "$out" | grep -c '^panel uid')" -eq 10 ] && [ "$(echo "$out" | tail -1)" = "info cluster nightMode 1 keys 1" ] && grep -q '^panels-dropped 1$' "$W/view.state" \
    && ok "view: the phone asking /info again and again with no lasting session: panels left out after 5, the state says so" || bad "view drop: '$out' $(cat "$W/view.state")"
out=$(vrun "$W/pv" auto+panels wait info info info info info info auto wait auto+panels wait info)
[ "$(echo "$out" | grep -c '^panel uid')" -eq 12 ] && grep -q '^panels-dropped 0$' "$W/view.state" \
    && ok "view: Same map view turned on again after a drop: panels again, the count afresh" || bad "view re-tick: '$out' $(cat "$W/view.state")"
out=$(vrun "$W/pv" auto+panels wait info state2 wait wait wait info)
[ "$(echo "$out" | grep -c '^panel uid')" -eq 4 ] && ok "view: a connection's two /info answers: panels in both" || bad "view keep: '$out'"
export WOC_TEST_DISPLAYS=1
out=$(vrun "$W/pv" auto+panels wait info)
unset WOC_TEST_DISPLAYS
[ "$out" = "info cluster nightMode -1 keys 1" ] && grep -q 'not two displays' "$W/err" && ok "view: one display: /info left as it is" || bad "view one display: '$out' $(cat "$W/err")"
out=$(vrun "$W/pv" newstate wait)
[ "$(sed 2d "$W/view.state")" = "wocviewstate 1
hooks on
panels-info -
panels-dropped 0
end" ] && grep -q '^pid [1-9][0-9]*$' "$W/view.state" && ok "view: a state file made after carplay started gets the state, carplay's pid in it" || bad "view late state: $(cat "$W/view.state" "$W/err")"
rm -f "$W/view.conf"
out=$(vrun "$W/pv-other" hooked info night0 state2 wait commands)
[ "$out" = "night stock
info cluster nightMode 1 keys 1
night 0 -> 0" ] && grep -q '^hooks off libNmeCarPlay is not the build the plan was made for$' "$W/view.state" \
    && ok "view: another library build: nothing hooked, /info as Cinemo made it, the state says why" || bad "view other build: '$out' $(cat "$W/err" "$W/view.state")"
# Both of carplay's ICinemoCarPlay hooks on one object: the keyframe
# request's (on with the glib stand-in, view-kf) makes the vtable copy, the
# cluster view sets its slot in it.
VIEWKF=$D/view-kf
{ echo "wocplan 1"; echo "build-id $(readelf -n "$VIEWKF" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')"
  echo "edit header 0 7f454c46 7f454c46"
  echo "cp-view $W/view.conf $W/view.state $(readelf -n "$CPLIB" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p') $("$VIEW" facts)"
  echo "end 1"; } > "$W/pvk"
mkdir -p "$KD"; : > "$W/result"; : > "$W/view.state"
out=$(WOC_PATCH_PLAN=$W/pvk WOC_PATCH_RESULT=$W/result WOC_KEYFRAME_DIR=$KD LD_PRELOAD=$LIB "$VIEWKF" slots auto wait info night0 state2 wait commands 2> "$W/err")
[ "$(echo "$out" | sed -n 1p)" = "slots 7 ours 9 ours 11 ours" ] && echo "$out" | grep -q "^command setNightMode nightMode false uuid $CL\$" \
    && ! grep -q 'keyframe.*off\|cluster view: off' "$W/err" \
    && ok "view and keyframe: both hooks on one object, ForceKeyframe, SetNightMode and ShowUI ours, the colours sent" || bad "view+keyframe: '$out' $(cat "$W/err")"
out=$(vrun "$W/pg" hooked info)
[ "$out" = "night stock
info cluster nightMode 1 keys 1" ] && [ ! -s "$W/view.state" ] && ok "view: a plan without a cp-view line: nothing hooked" || bad "view no line: '$out'"
# CarPlay's cluster map layouts: the plan's cp-layouts line against the
# Cinemo stand-in (lay_cinemo.c, carplay 22.28.3's structs), the glib
# stand-in's main loop (kf_loop.c) and layouts.c playing carplay and the
# render's view socket.
LAY=$D/layouts LW=$W/lay
LAYID=$(readelf -n "$D/liblaycinemo.so" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')
GEOM="440 1e0 8a 3d 8 170 216 48"
FACTS="38 40 70 28 18 20 40 48 20 10 18 50 58 60 c8 0 8 10 a8"
lplan() {   # lplan <file> [<library build-id>]: a plan for layouts.c with the line
    { echo "wocplan 1"; echo "build-id $(readelf -n "$LAY" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')"
      echo "edit header 0 7f454c46 7f454c46"
      echo "cp-layouts $LW/cat/layouts $LW/run $LW/view.sock ${2:-$LAYID} $GEOM $FACTS"; echo "end 1"; } > "$1"
}
lrun() {    # lrun <plan> <layouts.c's args after its folder>
    p=$1; shift
    rm -rf "$LW"; mkdir -p "$LW/run" "$LW/cat" "$W/kf"
    : > "$W/result"
    WOC_PATCH_PLAN=$p WOC_PATCH_RESULT=$W/result WOC_KEYFRAME_DIR=$W/kf LD_PRELOAD=$LIB "$LAY" "$LW" "$@" 2> "$W/err"
}
lplan "$W/pl"
MAPA="[1088x480+0+0 safe 8x368+534+72]" PANA="[1920x720+0+0 safe 1920x720+0+0]"
CAT='woclayouts 1\ngen 0123456789abcdef\nlayout zed.app/wide 1632 720 1000 560 316 80\nlayout acme/tall 960 720 400 600 280 60\nlayout acme/same 1632 720 1000 560 316 80\nlayout acme/map 1088 480 8 368 534 72\nend\n'
CAT2='woclayouts 1\ngen fedcba9876543210\nlayout acme/tall 960 720 400 600 280 60\nend\n'

out=$(lrun "$W/pl" 300)
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 2 px 1920x720 mm 244x92 init 0 adj 1 $MAPA $PANA uva 0 index 0 others 0 uuid -"*) ok "layouts: the built-ins declared as specified: woc/map as Edit 4 has it, woc/panel whole, 1920x720 at the same pitch, every other area adjacent";;
    *) bad "layouts built-ins: '$out' $(cat "$W/err")";; esac
grep -q '^area 0 1088 480 0 0 8 368 534 72 woc/map$' "$LW/run/carplay.session" && grep -q '^area 1 1920 720 0 0 1920 720 0 0 woc/panel$' "$LW/run/carplay.session" \
    && grep -q '^gen builtin$' "$LW/run/carplay.session" && ok "layouts: carplay.session lists the built-ins" || bad "layouts session: $(cat "$LW/run/carplay.session" "$W/err")"
grep -q 'layouts: on: SetInitialInfoResponse slot 22, SetCallbacks slot 21, UpdateViewArea slot 31' "$W/err" && grep -q 'layouts: 2 areas declared for the cluster dd44b566' "$W/err" \
    && ok "layouts: stderr names the slots and the areas" || bad "layouts stderr: $(cat "$W/err")"

out=$(lrun "$W/pl" 300 "0:cat=$CAT"; echo; cat "$LW/run/carplay.session")
case "$out" in *"sir 2 areas 4 px 1920x720"*"$MAPA $PANA [1632x720+0+0 safe 1000x560+316+80] [960x720+0+0 safe 400x600+280+60]"*) \
    echo "$out" | grep -q '^area 2 1632 720 0 0 1000 560 316 80 acme/same,zed.app/wide$' && echo "$out" | grep -q '^area 0 1088 480 0 0 8 368 534 72 woc/map,acme/map$' \
    && echo "$out" | grep -q '^gen 0123456789abcdef$' && ok "layouts: a catalogue written with no session declared at once: by the id of each area's first layout, one area per geometry" \
    || bad "layouts catalogue session: '$out'";;
    *) bad "layouts catalogue: '$out' $(cat "$W/err")";; esac

out=$(lrun "$W/pl" 300 "0:nobind")
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 1 px 1088x480 mm 138x61 init 0 adj 0 $MAPA uva 0"*) grep -q '^off .*takes no view notice' "$LW/run/carplay.session" \
    && ok "layouts: the gate closed (an older render): carplay's info untouched, the session file says off" || bad "layouts gate session: $(cat "$LW/run/carplay.session")";;
    *) bad "layouts gate: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 2700 "0:nobind" "100:bind")
case "$out" in *"sir 2 areas 2 px 1920x720"*) ok "layouts: the render's socket appearing with no session: the areas declared then";;
    *) bad "layouts late render: '$out' $(cat "$W/err")";; esac

out=$(export WOC_TEST_LAY=refuse; lrun "$W/pl" 300)
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 1 px 1088x480 mm 138x61"*) grep -q 'Cinemo refused 2 areas (0x5)' "$W/err" && grep -q '^off Cinemo refused' "$LW/run/carplay.session" \
    && ok "layouts: Cinemo refusing the areas: carplay's info given again, its result returned, said" || bad "layouts refuse stderr: $(cat "$W/err" "$LW/run/carplay.session")";;
    *) bad "layouts refuse: '$out' $(cat "$W/err")";; esac

out=$(lrun "$W/pl" 600 "100:ev=i" "150:ev=s" "200:req=select 7 1" "400:ev=f"; echo; cat "$LW/run/carplay.active")
case "$out" in *"cb 1 1 1"*"uva 1 index 1 others 1 uuid dd44b566-fa53-4893-b573-b6344b262958"*"active 7 1 0") ok "layouts: select calls UpdateViewArea with the cluster's uuid, the index and every other one; carplay's callbacks still called";;
    *) bad "layouts select: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 600 "0:cat=$CAT" "100:ev=i" "150:ev=s" "200:req=select 8 3"; echo; cat "$LW/run/carplay.active")
case "$out" in *"uva 1 index 3 others 3 uuid dd44"*"active 8 3 0") ok "layouts: a high index of a larger set: every other index adjacent";;
    *) bad "layouts select high: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 600 "100:req=select 9 1" "200:ev=i" "300:ev=s"; echo; cat "$LW/run/carplay.active")
case "$out" in *"uva 2 index 1 others 1"*"active 9 1 0") grep -q 'select 9: UpdateViewArea.* returned 0xd' "$W/err" \
    && ok "layouts: 0xd (no session) tried again when the session starts" || bad "layouts 0xd stderr: $(cat "$W/err")";;
    *) bad "layouts 0xd: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 300 "100:req=select 3 5"; echo; cat "$LW/run/carplay.active")
case "$out" in *"uva 0 "*"active 3 5 -1") ok "layouts: an index not declared: nothing called, -1";; *) bad "layouts bad index: '$out' $(cat "$W/err")";; esac

out=$(lrun "$W/pl" 500 "100:ev=i" "200:ev=s" "300:ev=v" "350:ev=o")
case "$out" in *"view view 1920 720 0 0") ok "layouts: fnVideoSetViewArea sends the cluster's rect to the view socket, another display's nothing";;
    *) bad "layouts view: '$out' $(cat "$W/err")";; esac

out=$(lrun "$W/pl" 900 "0:cat=$CAT" "100:ev=i" "150:ev=f" "300:ev=i" "350:ev=f" "500:ev=i" "550:ev=f" "700:ev=i" "750:ev=f")
case "$out" in *"sir 4 areas 1 px 1088x480"*) grep -q 'refused the catalogue 0123456789abcdef: the built-in layouts' "$W/err" && grep -q 'refused the built-in layouts: carplay.s one area' "$W/err" \
    && ok "layouts: sessions ending with no cluster picture: the built-ins, then carplay's one area" || bad "layouts refusal stderr: $(cat "$W/err")";;
    *) bad "layouts refusal: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 700 "0:cat=$CAT" "100:ev=i" "150:ev=f" "300:ev=i" "350:ev=f" "500:cat=$CAT2")
case "$out" in *"sir 4 areas 3 px 1920x720"*"[960x720+0+0 safe 400x600+280+60]"*) ok "layouts: a refused catalogue left out until it changes";;
    *) bad "layouts refused then changed: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 600 "100:ev=i" "150:ev=s" "200:ev=v" "300:ev=f" "400:ev=i" "450:ev=s" "460:ev=v" "500:ev=f")
case "$out" in *"sir 1 areas 2"*) ! grep -q 'no cluster picture' "$W/err" && ok "layouts: sessions with a cluster picture: no refusal, nothing declared again" || bad "layouts good sessions: $(cat "$W/err")";;
    *) bad "layouts good sessions: '$out' $(cat "$W/err")";; esac
out=$(lrun "$W/pl" 600 "100:ev=i" "150:ev=s" "200:cat=$CAT" "400:ev=f")
case "$out" in *"sir 2 areas 4"*) ok "layouts: a catalogue written during a session declared when it ends";; *) bad "layouts during session: '$out' $(cat "$W/err")";; esac

out=$(lrun "$W/pl" 1200 "100:ev=i" "200:cat=$CAT" "300:ev=F")
case "$out" in *"sir 2 areas 4"*) grep -q 'Cinemo is busy with a session (0xd): the areas again in 250 ms' "$W/err" \
    && ok "layouts: a session ending before it started, Cinemo still busy (0xd) at its end: the areas again a moment later" || bad "layouts busy stderr: $(cat "$W/err")";;
    *) bad "layouts busy: '$out' $(cat "$W/err")";; esac
out=$(export WOC_TEST_LAY=nouva; lrun "$W/pl" 300)
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 1 px 1088x480"*) grep -q 'layouts: off: carplay.s ICinemoCarPlay does not check (not one slot each for SetInitialInfoResponse' "$W/err" \
    && grep -q 'keyframe: on:' "$W/err" && grep -q '^off carplay' "$LW/run/carplay.session" \
    && ok "layouts: no UpdateViewArea slot: off, said, the keyframe request on" || bad "layouts nouva stderr: $(cat "$W/err" "$LW/run/carplay.session")";;
    *) bad "layouts nouva: '$out' $(cat "$W/err")";; esac
lplan "$W/plx" 0000000000000000000000000000000000000000
out=$(lrun "$W/plx" 300)
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 1 px 1088x480"*) grep -q 'layouts: off: libNmeCarPlay is not the build the plan was made for' "$W/err" \
    && ok "layouts: another library build: off, said, carplay's info untouched" || bad "layouts build: $(cat "$W/err")";;
    *) bad "layouts other build: '$out' $(cat "$W/err")";; esac
out=$(export WOC_TEST_LAY=other; lrun "$W/pl" 300)
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 1 px 1088x480"*) grep -q 'layouts: off: carplay.s ICinemoCarPlay does not check' "$W/err" \
    && ok "layouts: another class: off, said" || bad "layouts class: $(cat "$W/err")";;
    *) bad "layouts other class: '$out' $(cat "$W/err")";; esac
{ head -3 "$W/pl"; sed -n 4p "$W/pl" | sed 's/ 8a 3d / 8b 3d /'; echo "end 1"; } > "$W/plg"
out=$(lrun "$W/plg" 300)
case "$out" in "ret 0 cb 0 0 0 sir 1 areas 1 px 1088x480"*) grep -q 'of carplay.s 2 displays have the plan.s geometry' "$W/err" \
    && ok "layouts: no display with the plan's geometry: carplay's info untouched, said" || bad "layouts geometry: $(cat "$W/err")";;
    *) bad "layouts geometry: '$out' $(cat "$W/err")";; esac
{ head -3 "$W/pl"; sed -n 4p "$W/pl" | sed 's/ 70 28 / 71 28 /'; echo "end 1"; } > "$W/plb"
out=$(lrun "$W/plb" 300)
[ "$(echo "$out" | head -1 | cut -c1-30)" = "ret 0 cb 0 0 0 sir 1 areas 1 p" ] && grep -q 'bad cp-layouts line' "$W/err" \
    && ok "layouts: a line out of range refuses the plan" || bad "layouts bad line: '$out' $(cat "$W/err")"
out=$(lrun "$W/pl" 300 "0:cat=woclayouts 1\ngen 0123456789abcdef\nlayout acme/x 63 720 8 16 0 0\nend\n")
case "$out" in *"sir 1 areas 2"*) grep -q 'not a layout: the built-in layouts alone' "$W/err" && ok "layouts: a catalogue that does not check: the built-ins alone" || bad "layouts bad cat: $(cat "$W/err")";;
    *) bad "layouts bad catalogue: '$out' $(cat "$W/err")";; esac

# Android Auto's cluster map layouts: aapd's ICinemoAndroidAuto and its
# listeners hooked against the Cinemo stand-in (aal_cinemo.c: its display,
# and the phone answering each change), the request watched from the glib
# stand-in's main loop, aal.c playing aapd. The line's facts: the stand-in
# library's build-id and slots, aal.c's listeners' vtables.
AAL=$D/aal AW=$W/aal
LID=$(readelf -n "$D/libaalcinemo.so" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')
set -- $("$AAL" dump); ACORE=$2 AVIDEO=$4
aplan() {   # aplan <file> [<core vtable>] [<library build-id>]
    { echo "wocplan 1"; echo "build-id $(readelf -n "$AAL" | sed -n 's/.*Build ID: *\([0-9a-f]*\).*/\1/p')"
      echo "edit header 0 7f454c46 7f454c46"
      echo "aa-layouts $AW/catalogue $AW/run $AW/view.sock ${3:-$LID} 780 438 0 0 500 234 150 54 250 1b0 0 0 500 234 6 12 1 f 10 11 1 ${2:-$ACORE} 5 $AVIDEO 4 5"
      echo "end 1"; } > "$1"
}
aplan "$W/pa"
arun() {   # arun <plan> <aal.c's args>
    p=$1; shift
    : > "$W/result"
    WOC_TEST_RUN=$AW/run WOC_TEST_VIEW=$AW/view.sock WOC_TEST_REG="0 516 0 640 84 48 336 352" \
        WOC_PATCH_PLAN=$p WOC_PATCH_RESULT=$W/result LD_PRELOAD=$LIB "$AAL" "$@" 2> "$W/err"
}
areset() { rm -rf "$AW"; mkdir -p "$AW/run"; }
MAP='0 516 0 640 -> 0
SetContentInsets() 84 48 336 352 -> 0
SetStableContentInsets() 84 48 336 352 -> 0'
PANEL='0 360 0 0 -> 0
SetContentInsets() 0 0 0 0 -> 0
SetStableContentInsets() 0 0 0 0 -> 0'
areset
out=$(arun "$W/pa" 1600 "100:ready" "300:req=select 2 1" "900:req=select 3 0")
[ "$out" = "SetMargins() $PANEL
SetMargins() $MAP
notice view 1280 564 0 0
notice view 1920 720 0 0
notice view 1280 564 0 0
listener end 0 ready 1 ui 6
inside 0
releases 2" ] && ok "aa layouts: woc/map noticed at the session's start; a select sends the area's margins and insets on the main loop, each answer's area noticed, aapd's listeners still called" \
    || bad "aa layouts switch: '$out' $(cat "$W/err")"
[ "$(cat "$AW/run/aa.session")" = "woclayoutsession 1
stream 1920 1080
gen builtin
area 0 1280 564 0 0 592 432 336 84 woc/map
area 1 1920 720 0 0 1920 720 0 0 woc/panel
end" ] && [ "$(cat "$AW/run/aa.active")" = "active 3 0 0" ] && ok "aa layouts: the session file has the stream and the built-ins; the result of each select" \
    || bad "aa layouts session: $(cat "$AW/run/aa.session" "$AW/run/aa.active")"
grep -q "aa layouts: aapd's ICinemoAndroidAuto hooked: SetCallbacks slot 6, GetDisplay slot 18" "$W/err" && grep -q "aa layouts: aapd's core and video listeners hooked" "$W/err" && grep -q 'aa layouts: on: watching' "$W/err" && grep -q 'session: 2 areas (catalogue builtin)' "$W/err" && ok "aa layouts: stderr says it is on and each session's areas" \
    || bad "aa layouts stderr: $(cat "$W/err")"
areset
out=$(arun "$W/pa" 1700 "100:ready" "300:req=select 2 1" "700:end" "900:ready" "1000:req=select 2 1" "1100:req=select 3 1")
[ "$out" = "SetMargins() $PANEL
SetMargins() $PANEL
notice view 1280 564 0 0
notice view 1920 720 0 0
notice view 1280 564 0 0
notice view 1920 720 0 0
listener end 1 ready 2 ui 6
inside 0
releases 2" ] && ok "aa layouts: a reconnect starts at woc/map, noticed; the render's next select sends its area again" \
    || bad "aa layouts reconnect: '$out' $(cat "$W/err")"
areset
out=$(arun "$W/pa" 900 "100:ready" "200:end" "400:req=select 5 1" "700:ready")
[ "$(cat "$AW/run/aa.active")" = "active 5 1 13" ] && ! echo "$out" | grep -q Set \
    && ok "aa layouts: a select with no session: 0xd, and not taken by the next session (its areas may differ)" || bad "aa layouts 0xd: '$out' $(cat "$AW/run/aa.active" "$W/err")"
areset
out=$(export WOC_TEST_AAL=busy; arun "$W/pa" 900 "100:ready" "300:req=select 2 1" "600:req=select 3 1")
[ "$(echo "$out" | grep -c Set)" = 1 ] && echo "$out" | head -1 | grep -qx 'SetMargins() 0 360 0 0 -> 13' && [ "$(cat "$AW/run/aa.active")" = "active 3 1 13" ] && grep -q 'request 2: area 1: not sent, 0xd' "$W/err" \
    && ok "aa layouts: the setters' 0xd: said, the session taken as over, nothing in flight" || bad "aa layouts setter 0xd: '$out' $(cat "$AW/run/aa.active" "$W/err")"
areset
out=$(arun "$W/pa" 600 "100:ready" "300:req=select 2 7")
[ "$(cat "$AW/run/aa.active")" = "active 2 7 -1" ] && ! echo "$out" | grep -q Set && ok "aa layouts: a select of no area: -1, nothing sent" || bad "aa layouts no area: '$out'"
areset
out=$(export WOC_TEST_AAL=silent; arun "$W/pa" 4200 "100:ready" "300:req=select 2 1" "3700:req=select 3 1")
[ "$out" = "SetMargins() $PANEL
SetMargins() $MAP
notice view 1280 564 0 0
listener end 0 ready 1 ui 0
inside 0
releases 2" ] && [ "$(cat "$AW/run/aa.active")" = "active 3 1 -2" ] && grep -q 'did not take area 1 (no answer)' "$W/err" \
    && ok "aa layouts: a phone that does not answer: woc/map's sent back once, no other area for the session" || bad "aa layouts silent: '$out' $(cat "$W/err")"
areset
out=$(export WOC_TEST_AAL=other; arun "$W/pa" 1200 "100:ready" "300:req=select 2 1")
[ "$out" = "SetMargins() $PANEL
SetMargins() $MAP
notice view 1280 564 0 0
listener end 0 ready 1 ui 6
inside 0
releases 2" ] && grep -q 'did not take area 1 (its answer has other margins or insets)' "$W/err" \
    && ok "aa layouts: a phone answering with other margins: woc/map's sent back, nothing noticed" || bad "aa layouts other: '$out' $(cat "$W/err")"
areset
printf 'woclayouts 1\ngen 0123456789abcdef\nlayout a.app/wide 1632 720 1000 560 316 80\nlayout a.app/full 1920 720 1920 720 0 0\nend\n' > "$AW/catalogue"
out=$(arun "$W/pa" 900 "100:ready" "300:req=select 2 2")
[ "$out" = "SetMargins() 0 360 0 288 -> 0
SetContentInsets() 80 80 316 316 -> 0
SetStableContentInsets() 80 80 316 316 -> 0
notice view 1280 564 0 0
notice view 1632 720 0 0
listener end 0 ready 1 ui 3
inside 0
releases 1" ] && grep -q '^area 1 1920 720 0 0 1920 720 0 0 woc/panel,a.app/full$' "$AW/run/aa.session" && grep -q '^gen 0123456789abcdef$' "$AW/run/aa.session" \
    && ok "aa layouts: the catalogue's layouts: one geometry shares an area, a layout's margins and insets" || bad "aa layouts catalogue: '$out' $(cat "$AW/run/aa.session" "$W/err")"
areset
aplan "$W/pab" 10
out=$(arun "$W/pab" 600 "100:ready" "300:req=select 2 1")
[ "$out" = "listener end 0 ready 1 ui 0
inside 0
releases 0" ] && grep -q "off: aapd's listeners are not the vtables the plan names" "$W/err" \
    && ok "aa layouts: listeners that are not the plan's: off, aapd's own still called" || bad "aa layouts listeners: '$out' $(cat "$W/err")"
areset
aplan "$W/pal" "" 0000000000000000000000000000000000000000
out=$(arun "$W/pal" 600 "100:ready" "300:req=select 2 1")
[ "$out" = "listener end 0 ready 1 ui 0
inside 0
releases 0" ] && grep -q 'off: its vtable is not in the library build the plan was made for' "$W/err" \
    && ok "aa layouts: another library build: off, its vtable left" || bad "aa layouts build: '$out' $(cat "$W/err")"
areset
out=$(WOC_TEST_RUN=$AW/run WOC_TEST_VIEW=$AW/view.sock WOC_TEST_REG="0 516 0 640 84 48 336 352" LD_PRELOAD=$LIB "$AAL" 600 "100:ready" "300:req=select 2 1" 2>&1)
[ "$out" = "listener end 0 ready 1 ui 0
inside 0
releases 0" ] && ok "aa layouts: no plan: nothing, silent" || bad "aa layouts unarmed: '$out'"

# Only the linker's own symbols (_init, _fini, the section bounds), the
# open functions the redirects take, setsockopt, the two the guidance hooks
# take, CinemoCreateCarPlay (the keyframe request's, the CarPlay layouts' and
# the cluster view's hooks) and CinemoCreateAndroidAuto (the Android Auto
# layouts').
OPENS='open|open64|openat|openat64|__open_2|__open64_2|__openat_2|__openat64_2|fopen|fopen64|freopen|freopen64'
SOCKS='setsockopt'
HOOKS='CinemoCreateIAP|CinemoCreateCarPlay|CinemoCreateAndroidAuto|_ZN10vsomeip_v316application_impl4sendESt10shared_ptrINS_7messageEE'
nm -D --defined-only "$LIB" | grep -v -E " (__bss_start|_edata|_end|_init|_fini|$OPENS|$SOCKS|$HOOKS)\$" | grep -q . && bad "exports: $(nm -D --defined-only "$LIB")" || ok "exports the open functions, setsockopt and the hooks only"
[ "$(nm -D --defined-only "$LIB" | grep -c -E " T ($HOOKS)\$")" -eq 4 ] && ok "exports the four hooks" || bad "hooks: $(nm -D --defined-only "$LIB")"
[ "$(nm -D --defined-only "$LIB" | grep -c -E " T ($SOCKS)\$")" -eq 1 ] && ok "exports setsockopt" || bad "setsockopt: $(nm -D --defined-only "$LIB")"
[ "$(nm -D --defined-only "$LIB" | grep -c -E " T ($OPENS)\$")" -eq 12 ] && ok "exports each open function" || bad "open functions: $(nm -D --defined-only "$LIB")"
[ $fails -eq 0 ] && echo "preload_test: all passed" || { echo "preload_test: $fails failed"; exit 1; }
