# The carplay patch, byte for byte

Seven edits to carplay let waze-on-cluster receive the CarPlay
instrument-cluster map, at the size and frame rate it displays and from the
phone's connection, on a head unit coded `KI_KOMBI_VARIANT` 7. This tool applies
them in carplay's memory at each start it arms, and `/usr/bin/carplay` stays
as it ships ("In memory"). `carplay_patch.js` locates and checks them and
makes the plan the preloaded `libwocpatch.so` applies; it also applies,
verifies and reverts them in the file, as earlier releases did and
`woc-patch.sh` does from a shell. `patchd.js` runs it for the app and
the install hooks.

## Supported head units

Every head-unit variant is supported: HIGH, MID and HIGH F. The tool
refuses a head unit whose variant it cannot
read, from the bootloader's `hwvariant=` on `/proc/cmdline`, which every
user can read, so every part decides the same way: none or only empty
ones, two that disagree, or a command line it cannot read (`head unit:
unknown variant is not supported (...)`). `head_unit.js` holds
the rule for the patchers, patchd and boot recovery, cluster-render's
`src/head_unit.cpp` the same rule for the two native services. The tool
runs on iDrive 7 only, and also refuses head-unit software without
vsomeip 3 (no `libvsomeip3.so.3` in `/usr/lib` or `/lib`: 2019 software
has only vsomeip 2), which `cluster-render-idrive7` and the Android Auto
relays link (`head unit: software without vsomeip 3 is not supported
(...)`); cluster-render refuses the same on both generations, its iDrive 8
service loading the library through RAMSES 27.

The first install on a HIGH F unit applies a patch again where an earlier
release's boot recovery removed it on HIGH F (the file is exactly the
original its trusted backup records), as a fresh install does, but not
where boot recovery removed it after failed head-unit
starts. `/var/opt/waze-on-cluster/highf-repatched` records each of CarPlay
and Android Auto once that is done or a Patch or Remove patch button was
used; later installs leave a removed patch removed.

On a refused head unit:

- `carplay_patch.js plan` and `aapd_patch.js apply` refuse with
  `error: refusing: head unit: ...`, whatever the flags (`--unproven`
  included); `revert` works.
- patchd reports the conflict `not supported on this car (head unit:
  ...)` for CarPlay and Android Auto, which the app shows as `Status: Not
  supported on this head unit`; it refuses an apply with the reason. The install
  hook writes nothing and leaves no pending marker; the removal reverts.
- With a backup of ours, the boot steps restore a restorable patch before
  carplay or aapd starts, whatever the crash count ("Boot recovery").
- cluster-render and waze-on-cluster's capture start idle: no Dcsm2,
  vsomeip, RAMSES, AVB join, UDP or FIFO source, VA-API or MSDK. They stay
  up holding only their sockets, answer with not supported, and stop
  cleanly; `Restart=on-failure` does not start them again.

## Builds

`carplay_locate.js` finds the edit sites in each build by its code and
data, as each edit's "Found by" says, so the patch applies to any build in
which every site of Edits 1–4 is found exactly once and passes its checks,
and Edits 5, 6 and 7 where their sites are too. A build where a site of Edits 1–4 is
missing, found more than once or fails a check is not patchable; the
reason names what was not found, and `patchd` reports it as a conflict
(`not patchable: <reason>`). File offsets and virtual addresses are converted
through the ELF program headers, and function bounds come from the
`.eh_frame_hdr` search table; without that table no site but the sink is
found. A site a dynamic relocation covers is refused, and every site in a
build with text relocations or relocations the locator cannot read (REL,
RELR): the loader would write over the edit.

`carplay_patch.js probe [<file>]` (`woc-patch.sh probe`) reads a binary and
prints its size, SHA-256, GNU build-id, the carplay version its debug source
paths name, where each site is, how it reads,
and `patchable: yes` or `no` with every reason; it never writes. For a
build in `SHIPPED` whose file is not the shipped one, `differs:` names each
part that differs: a loaded segment (`loaded segment 1 (r-x, file
0x0-0x338d21)`) or the bytes no segment loads (section headers,
`.gnu_debuglink`, which differ between firmware images of the same
build).
`collect-logs.sh` includes its output.

**Patch report.** `status` also prints one `report:` line
(`patch_report.js`), the build's patch state for the Store's anonymous
usage statistics: the target (`carplay`, or `aapd` for Android Auto's
patcher), the version its debug source paths name, the first 16 hex
digits of its GNU build-id (of its SHA-256 without one), `patchable`, and
each edit's result: `applied` (found and verified), `skipped` (an
optional edit the build lacks: the map URL, the ShowUI URL, Android
Auto's ready start), `refused` (not found or not verified) or `other`
(the file is not an ELF the locator reads), with the reason for each edit
not applied, printable ASCII, at most 160 bytes. Every edit the
classifier reads is reported, so a new edit is reported as soon as it
classifies. Android Auto's are aapd's sites (`gate`, `selfstart-call`,
`selfstart-guard`, `screen`, `readystart`), then what the plan does to
the copy of `/etc/aapd.conf` (its original: our trusted backup, else the
file): `conf-geometry`, the cluster geometry, required (`refused` with
`aapd_conf.js`'s reason when the file lacks what it needs, `other` when
it cannot be read), then each further field `aapd_conf.js` `edited` reads
back from that edit as `conf-<field>`, `applied` when the edit sets it,
else `skipped` with `aapd_conf.js`'s reason (`conf-fps`: the cluster
codec definition has no `FRAME_RATE`); Android Auto is `patchable` only with every site of the
four and the geometry applied. `patchd` keeps each target's last report in
`/run/mgu-patches/waze-on-cluster.json`, `{"tool", "v", "targets": [...]}`
with the tool's version from the `component.json` installed beside it,
written through a temporary file of the writing process and renamed, only
when it changes, also across a restart of `patchd` in the same boot;
tmpfs, so nothing of it is written to the eMMC. Besides each status read,
`patchd` reads both patches' state 10 seconds after its start, so every
head-unit start reports its builds whether or not the app is opened, well
before the Store's updater sends its day's ping (with its first check, a
minute after it starts). That read runs carplay's patcher, then aapd's
(each holds about 200 MB while it reads), at nice 19, the lowest CPU
priority, which an I/O scheduler that takes priorities turns into the
lowest best-effort I/O priority. The boot step writes no report: with a
plan already made it arms that plan without reading carplay or aapd, and
it reads them only to make a plan still to make ("In memory"). The Store's updater reads the file for its daily ping.

**Any build is planned** whose sites are all found and pass every check:
no list of builds decides whether it is patched, and the install arms it
as it arms any other. Since two edits run at every CarPlay start (below),
a build that has not run patched on this car starts **on trial**: boot
recovery turns it off at its third failed start and carplay runs stock,
and a healthy run records it proven ("Boot recovery", "A first patch on
trial"). A build counts as pristine when all its sites read stock.
`SHIPPED` in `carplay_patch.js` keeps, by build-id, the shipped SHA-256
and bytes of the two builds earlier releases patched in the file
(carplay 22.28.3 and 21.27.4). It never decides whether a build is
patched. What it writes or trusts needs the file to be the shipped one,
apart from our edits: putting back such a patch without its backup
("Undo") and boot recovery's checks ("Boot recovery"); `probe` compares
any file of such a build with it to name what differs. The locator's
checks decide whether a file is pristine: a file with such a build-id
that is not the shipped file, its sites found and reading as stock, is
patched like any other build, whatever else differs (another firmware
image, or bytes another tool left in a geometry immediate the classifier
reads as stock).

**The cluster coding.** The patch is made for cars coded
`KI_KOMBI_VARIANT` 7 (`high_4_1`), the value Edit 1 remaps and the cluster
whose map slot, safe area and crop this tool's geometry was measured on
("The coding gate stays at 7" below). Both patchers read the coding as
the firmware publishes it (`coding.js`): its Runtime Variant Provider
(`runvariantp.service`, before `basic.target`) reads
`KOMBI_HUD.KI_KOMBI_VARIANT` with the firmware's own coding layout and
names it by the one file in `/run/variant/kombi`: `high_4_1` (7),
`ic_box_high` (9), `ic_box_mid` (10), `nicht_aktiv` (0), `high_35up` (1),
`mid_35up_apix` (2), and so on. No offset into the coding image is read,
so a CAFD whose layout differs reads the same. `status` prints it
(`coding: kombi <name>`, or `unreadable (...)`). The plan refuses every
other cluster: `ic_box_high` and `ic_box_mid`, which CarPlay and Android
Auto stream the map to themselves, as `built in on this cluster (kombi
<name>: CarPlay and Android Auto stream the cluster map themselves)`;
`nicht_aktiv` as `not supported on this car (kombi nicht_aktiv: no cluster
display is coded)`; any other as `not supported on this cluster (kombi
<name>; the map is made for high_4_1)`. The provider rewrites the folder when the
car is recoded, so any reading but `high_4_1` is read again a second later,
until two reads in a row agree (three tries), before a plan is refused or
turned off; a folder that keeps changing reads as unreadable. A folder
holding anything but one name of letters, digits and underscores reads as
`kombi unexpected`, another cluster. `patchd`
reports the same conflict for both patches, an install and the Patch
buttons plan nothing, an install puts an earlier patch of ours back as
it ships (on 9 and 10 the cluster's own map then takes over), and the app
shows `Status: Built in`, `Status: Not supported — no cluster display` or
`Status: Not supported — this cluster` with no Patch button. A coding
that cannot be read is planned as 7, on trial ("Boot recovery").
`--unproven`, which earlier releases' records pass, is accepted and
changes nothing.

**The coding a plan is for.** A plan's record keeps the coding it was
made for (`coding`: the value, or `unreadable`; a record without one, an
earlier release's, counts as 7). When the coding reads otherwise (a plan
made while it could not be read, a car recoded since), that plan cannot
work: the boot step, before the service starts, and the watcher, once the
coding reads, turn its record into a plan still to make and plan it again
with every check a plan has (`recovery.js` `codingMoved`), and an install
drops it. Meanwhile `patchd` reports the coding's conflict, also while the
running service still holds the patch.

**At CarPlay start**, with or without a phone, `ApplicationPrivate::start()`
builds the CarPlay info: it converts the variant (Edit 1), constructs
`ICSafeAreaProvider` from it, reads the IC_HIGH geometry through its getters
(Edit 4) and the displays' maximum frame rate (Edit 7) and hands it to
`mCarPlay->SetInitialInfoResponse(…)`, whose result check throws on an
error. A build whose Cinemo rejects the geometry, or whose
IC_HIGH start path needs more than a variant-7 car has, fails there at every
start. Edit 3 runs only on the phone's `onSuggestUi` event, Edit 2 only when
the second stream starts. Edit 5's URL is the cluster display's initial URL,
which CarPlay sends the phone with that display. Edit 6 runs in
`requestStream`, which Edit 3 calls at `onSuggestUi`.

The offsets and bytes below are those of carplay 22.28.3:

| | |
|---|---|
| package | `carplay 22.28.3+gitr624+993efc1-r0.14` |
| file | `/usr/bin/carplay`, ELF x86-64 PIE, stripped |
| size | 3 484 912 bytes |
| sha256 | `ddb33e33161387c6479c391684b3d019b0de54ecfcee8d6877eca94aa62f3e50` |
| build-id | `5de62156575d737391ea42254e778a97dbbb51f8` |

In it, file offset equals virtual address in the ranges used here.

## Edit 1 — variant (ungate the second display)

CarPlay maps the raw coding value `KI_KOMBI_VARIANT` through a converter
jump table at `0x2ba4d4` (12 signed int32 offsets from the table base):

| raw | handler | internal value |
|---|---|---|
| 9 `ic_box_high` | `0x239790` | IC_HIGH (0) |
| 10 `ic_box_mid` | `0x2397e0` | IC_MID (1) |
| 0 | `0x2397d0` | NOT_ACTIVE (3) |
| everything else, incl. 7 `high_4_1` | `0x2397c0` | OTHER (2) |

OTHER fails the accessory-feature gate and the `ICSafeAreaProvider`
resolution builder, so the alternate display is never advertised. The patch
copies the IC_HIGH (or IC_MID) slot value into slot 7; only variant 7 is
affected.

| | offset | bytes |
|---|---|---|
| slot 7 original | `0x2ba4f0` | `ec f2 f7 ff` → OTHER |
| → IC_HIGH | `0x2ba4f0` | `bc f2 f7 ff` (slot 9's value) |
| → IC_MID | `0x2ba4f0` | `0c f3 f7 ff` (slot 10's value) |

**Found by** the converter's name and code. The converter is the one function
loading its name string, `bool …codingToInternal(const
…eKI_KOMBI_VARIANT&, …KombiVariant::Values&)`; its switch is the jump
`cmp byte [rdi],n ; ja ; movzx eax,byte [rdi] ; lea rdx,[rip+table] ; movsxd
rax,[rdx+rax*4] ; add rax,rdx ; jmp rax` inside it. A switch of that shape
elsewhere that decodes to the same mapping is another copy of the converter,
which the edit would leave unpatched, and refuses the build. Other switches
share the shape, so each table of at least 11 slots is decoded through its
handlers (`mov dword [rsi],value`); the converter is the
only switch mapping 9 → IC_HIGH, 10 → IC_MID, 0 → NOT_ACTIVE and every other
value to one shared OTHER table value, with slot 7 holding that OTHER value
(stock) or slot 9's or 10's (patched). The stock and patched slot values are
read from the table itself.

The app applies IC_HIGH; IC_MID (`--panel mid`) keeps its stock 1920x720
geometry.

## Edit 2 — sink (where the stream goes)

The second-stream Cinemo sink URL at `0x2a20b0` is, as shipped:

```
avb://media_transport.avb_streaming.15?mime_type=video/H264    (59 bytes + NUL)
```

`mime_type=video/H264` keeps the H.264 undecoded; the stream is RTP (payload
type 96, single NAL units and FU-A; VERIFIED on a car capture). The modes:

- **avb** (what the app applies; an apply without `--sink`): the stock sink,
  which the render joins as an extra receiver.
- **udp**: `--sink udp://127.0.0.1:20557?mime_type=video/H264`. `udp://` and
  `tcp://` map to Cinemo's `NmeVfsSocket`, a stream sink. That the bridge
  accepts it and sends the same RTP is INFERRED, not verified on a car.
- **fifo**: `--capture <fifo>` writes `file://<fifo>?mime_type=video/H264`.
  The projection bridge rejects a `file://` sink on the car
  (`configureProjectionBridge` fails).

A replacement is NUL-padded to 59 bytes; a longer URL is refused. The NUL
run after the slot and the next string are never written. The render listens
on all three sinks.

**Found by** the string after it, `mCarPlay->GetDisplaySource( …`: the slot
is its own NUL-terminated string ending 1 to 16 NULs before that string, and
holds either the stock URL above or a `udp://`, `tcp://` or `file://` URL no
longer than it. Exactly one such slot must exist, loaded by exactly one
rip-relative `lea`, with no `lea` loading a string inside it (a merged string
that a redirect would change). A build whose stock URL
differs is not patchable: the render joins stream 15.

## Edit 3 — self-start

With Edits 1 and 2 CarPlay advertises the display, but the stream never
starts: `AlternateDisplays` waits for NavController to forward a
`requestStream` command (`ProjectedModeGuiding.streamCommandChanged`), and on
this build NavController's `Guidance.requestStream` is an unimplemented stub.
The fix makes CarPlay start the stream itself.

`requestStream()` (`0x181810`) needs no stored config: it calls `ShowUI` and
`ForceKeyframe` through `mCinemoCarPlay` (`[this+0x28]`) with the URL and UUID
from `CarPlayConstantsRepository`, skips when `mStreamStatus` (`[this+0x48]`)
is already 2, and ends with `setStreamStatus(STREAMING)`.

`AlternateDisplays::onSuggestUi()` (`0x1816f0`), once the display is
available and not streaming, calls `setStreamStatus(this, AVAILABLE)` at
`0x18176c` with `this` in `rdi`. The patch retargets that call:

| | offset | bytes |
|---|---|---|
| original | `0x18176c` | `e8 ef fd ff ff` → `call setStreamStatus` (`0x181560`) |
| self-start | `0x18176c` | `e8 9f 00 00 00` → `call requestStream` (`0x181810`) |

Only the rel32 changes. NavController then receives STREAMING where stock
sends AVAILABLE; it is inert either way, and these messages never reach the
phone. Both guards make it one-shot per session. Every mode applies it.

The stream thus starts with the session, before any navigation app draws on
the cluster. Without Edit 5 the phone sends a blank picture until one does.
The render keeps the stock map up until the first non-blank picture (README).

**Found by** name. setStreamStatus, requestStream and onSuggestUi are the
functions that load their own function-name strings (`void
…AlternateDisplays::setStreamStatus(…`, `…::requestStream()`,
`…::onSuggestUi()`) with a rip-relative `lea`, each string from one function
only and within its first 0x60 bytes (the logging prologue; an inlined copy
or a split-off part loads it deeper), the three functions within 64 KiB of
each other. requestStream must also load the `mCinemoCarPlay->ShowUI(` and
`mCinemoCarPlay->ForceKeyframe(` checks, call setStreamStatus, and be called
directly from outside onSuggestUi: a callback that inlined it has another
argument contract. The site is
onSuggestUi's one call to either function, with AVAILABLE stored as its
argument (`mov dword [rsp+…],1`) in the 24 bytes before it. Its stock and
self-start rel32 are computed from the functions' virtual addresses.

**Exception risk.** `ShowUI` and `ForceKeyframe` are each followed by a
result check (`0x18189b`, `0x1818da`) that calls the throw helper `0x250980`
on error, and the call site has only a cleanup handler. An uncaught throw
would kill CarPlay, which reboots the head unit ("Boot recovery"), and could
repeat at every phone connection. CarPlay's Remove patch button, or boot
recovery (below), restores the stock call path, which has no throw.

### Keyframe cadence

CarPlay forces exactly one keyframe, inside `requestStream` (`0x1818ca`, the
binary's only `ForceKeyframe` reference). The phone sends SPS, PPS and an
IDR only at stream start, then non-IDR slices only. A decoder that misses the start never syncs. So
the render runs from boot with its sources listening, starts the decoder at
the stream's first SPS, and decodes whether or not the map is shown. A lost
RTP packet costs only the NAL unit it carried: the decoder decodes through it
and the map shows smudges until the phone codes those areas again.
`probe.txt` counts `seq_gaps` and its `late-join:` line reads `RISK` on
this stream.

A render that missed the start (it restarted), or whose decoder gave up its
sequence after decode errors in a row, has nothing to decode until the
phone sends another keyframe. Its status says `Stream lost`, and it asks
the phone for one through carplay, with no reconnect:

- **The render** (`src/keyframe_ask.h`). While the stream is lost, or
  what arrived since the last picture has decoded nothing for 2 s with no
  keyframe in it (pauses counted in, for a map that does not move and
  sends a frame every few seconds; `src/keyframe_wait.h`), and CarPlay's
  cluster stream is connected (the alternate screen's TCP connection,
  `src/alt_screen.h`), it writes a request to
  `/run/waze-on-cluster/keyframe/request` (RAM only; the render makes the
  folder at its start), a line `keyframe <seq>` written whole by rename:
  the first at once, the next 2, 4 and 8 s after the one before, then one
  every 15 s, never two within 2 s. Each request costs the phone about a
  second of heavy frames, so they are never chained, and none is written
  while a picture decodes. From 20 s into a loss a request reads
  `showui <seq>` instead, at most twice a loss and 60 s apart. The loss
  ends at the first decoded picture, at a keyframe, or when the CarPlay
  stream ends. A loss within 60 s of the last one ending with a picture
  carries on with its spacing and counts, so a picture that keeps breaking
  up does not bring the requests back to once every 2 s. The log has a line
  at a loss's first request, at each `showui` and at its end (none for a
  loss that carries on), and `probe.txt`'s `stream:` line counts the
  requests.
- **carplay** (`preload/wocpatch.c`, "CarPlay's keyframe request"). The
  patch in memory's library wraps the Cinemo SDK's `CinemoCreateCarPlay`.
  On the object it makes, when its class is `CinemoCarPlay` with
  `ICinemoCarPlay` a public base at offset 0 (RTTI), it finds
  `ForceKeyframe` and `ShowUI` among the vtable's slots by the log text
  each function loads (`[0x%p]->ForceKeyframe(…)`, `[0x%p]->ShowUI(…)`,
  with any short argument list, each one string found once in the library
  that defines the class, each loaded by one `lea` within 0x100 bytes of
  one slot's function): slot 7 (`+0x38`) and slot 11 (`+0x58`), the slots
  `requestStream` calls, in the libNmeCarPlay.so of carplay 22.28.3
  (`[0x%p]->ForceKeyframe(%s)`) and of 23.12.3. Cinemo's 2019 library has
  ForceKeyframe in slot 7 too (`[0x%p]->ForceKeyframe()`, no display) and
  no ShowUI, so the hook stays off there. It points the object at a copy
  of its vtable whose two slots keep what carplay passes (the cluster
  display's uuid and ShowUI's URL, Edit 6's map URL where Edit 6 is
  applied) and call Cinemo's; a slot is called only after carplay itself
  called it with a uuid. It watches the request's folder from glib's
  default main context, on carplay's main thread, as Qt runs it; while the
  folder is not there (the render not started, or restarting, which
  removes its run folder) it is looked for again every 2 s. Each request
  calls `ForceKeyframe(uuid)`, at most once every 1.5 s; `showui` first
  calls `ShowUI(url, uuid)`, at most once every 30 s. The uuid must read as
  one (8-4-4-4-12 hex digits). Nothing is called before carplay first
  starts the cluster stream. Cinemo
  returns an error code where carplay's own call sites throw it (Edit 3,
  "Exception risk"); this library's calls only log it.

Where the class, either log text or either slot is not found, the object
keeps its vtable; where the watch cannot be set up, or glib's main loop is
not on carplay's main thread, its two slots only pass carplay's calls on.
Either way nothing is asked and the journal says why (`wocpatch: keyframe:
off`, `does not check (…)`, `glib took no watch`, `not carplay's main
thread`); the map then returns with the next CarPlay session, when the
phone reconnects. The same holds without the patch in memory.

**Android Auto.** Cinemo's Android Auto library has no keyframe request.
Its nearest is each display's `CinemoAndroidAutoDisplay::SetVideoFocus(mode,
unsolicited)` (slot 15 in aapd 22.39.3's library), which aapd calls as
`mCinemoAndroidAutoDisplay->SetVideoFocus(…)` when the HMI moves video
focus. Taking the cluster display's focus away and giving it back may
make the phone restart its encoder, and so send a keyframe, but whether
it does, and what the cluster shows meanwhile, is not known, so it is
not used. A lost Android Auto stream returns when the phone reconnects.

## Edit 4 — resolution

Stock IC_HIGH advertises a 1920x900 display (234x110 mm), so the phone renders
at that size and the map would be scaled twice. Edit 4 advertises the size
the map is shown at: the cluster's central map area, 1088x480 px at
138x61 mm, the view area the full frame. The decoder then passes the picture
through unscaled.

The IC_HIGH builder in `ICSafeAreaProvider` (`0x20ca30`) fills its object from
four `movabs` immediates; only the 8 immediate bytes after each 2-byte opcode
change:

| field | immediate at | stock | patched (default) |
|---|---|---|---|
| mm (→ `+0x10`) | `0x20ca32` | `ea000000 6e000000` (234x110) | `8a000000 3d000000` (138x61) |
| px (→ `+0x08`, `+0x18`) | `0x20ca54` | `80070000 84030000` (1920x900) | `40040000 e0010000` (1088x480) |
| view x,y (u16) + safe width | `0x20ca66` | `00000000 64020000` | `00000000 08000000` |
| safe height + safe x,y (u16) | `0x20ca74` | `0e020000 0202c000` | `70010000 16024800` |

The getters at `0x20ce00`–`0x20cf40` read these fields; the config built from
them (`0x2078f1`) is what `SetVideoParams` and the view-area report carry.
The IC_MID builder (`0x20caa0`) is never written: `--panel mid` advertises
stock 1920x720, and switching high → mid restores the IC_HIGH immediates, so
the binary carries one panel's geometry at a time. `--res WxH` (even, up to
1920x1080) picks another pixel size at the same physical size; `--res stock`
keeps stock. The size is negotiated at phone connection, so it applies from
the next CarPlay session after CarPlay restarts.

**Found by** the `ICSafeAreaProvider(const …KombiVariant::Values&)`
constructor, the function that loads its name string. It calls exactly two
geometry builders, within 64 KiB of it: functions of at most 0x80 bytes
opening with `movabs rdx` (the mm pair) and holding `mov [rdi+0x10],rdx ;
movabs rax ; mov [rdi+8],rax ; mov [rdi+0x18],rax ; movabs rax ; mov
[rdi+0x20],rax ; movabs rax ; mov [rdi+0x28],rax` once. The IC_HIGH builder
is the one called on the true branch of the constructor's one call to its
IC_HIGH check, a small function doing `mov eax,[rdi] ; test eax,eax ; sete
al` (or `cmp dword [rdi],0 ; sete al`); the IC_MID builder, the other one, on
the true branch of its one call to the IC_MID check (`cmp dword [rdi],1 ;
sete al`). The `test al,al` and `je` or `jne` after each call give the
branch. A caller of the constructor then reads the fields the edit writes
through one-field getters: `+0x18` (pixel size), `+0x20`, `+0x22` (view x,
y), `+0x24` (safe width and height), `+0x2c`, `+0x2e` (safe x, y).

This tool's geometry has its 138x61 mm physical size, the view area at (0,0)
and a safe area inside the frame, so the safe areas earlier releases wrote
(504x368 at (286, 72): `f8010000` and `70010000 1e014800`; 0.10.6's 476x306
at (306, 72): `dc010000` and `32010000 32014800`) read as patched, and a
plan writes the build's default ("Safe area") in their place. A stock
geometry has another physical size and a safe area inside the frame; any
other geometry is not recognised.
`--res stock` and `--panel mid` write the backup's stock immediates back.

### Safe area

The phone draws the map across the whole view area (Cinemo's `viewAreas`)
and keeps its UI, such as the manoeuvre banner, inside the safe area; a car
capture of the stock geometry shows exactly that. With a full-frame safe area
the banner lands in the top-left corner, under the cluster's gauge mask.

The phone also places its car arrow by the safe area. Apple Maps, Google
Maps and Waze centre it there; Yandex Maps puts it (safe width − 452) / 2
px right of the safe area's left edge, and at that edge in a safe area
narrower than 452 px. The default safe area is **8x368 at (534, 72)** (x
534–542, y 72–440): a strip down the middle of the map the cluster shows,
whose centre is x 538, so every one of them puts the arrow there, within
5 px of it (iOS 27.0.1: Yandex Maps 3191, Apple Maps, Google Maps 26.46.1,
Waze 5.27.5). Google Maps, Waze and Yandex Maps draw the same UI at any
safe area width. Apple Maps' arrival-time pill would be empty in one this
narrow; the phone is asked for the map alone (Edit 6), and the turn card
shows the next manoeuvre and the arrival time (README, "Turn card"). y
starts below the native model badge, which covers the top of the area to
y ≈ 64. The physical size does not change where the arrow goes.

**On a build without Edit 6** the phone is asked for its full cluster page
(ShowUI sends `maps:/car/instrumentcluster`), and the default safe area is
**504x368 at (286, 72)** (x 286–790, y 72–440), the part of the map the
gauges and native readouts leave visible:

- x: BMW's own IC_MID safe area (504x456 at (708, 153) on the panel) lies
  inside the map area at (422, 134); in map-area coordinates it spans
  x 286–790, between the native speed readout (to x ≈ 170) and consumption
  readout (from x ≈ 800).
- y: below the native model badge.

With the full cluster page, a smaller safe area, such as 476x306 at (306,
72), makes Apple Maps show a black cluster map or its turn card alone. The
plan chooses the default once it has located Edit 6 in the build.

`--safe WxH+X+Y` writes another (at least 8x16, inside the frame) on any
build, `--safe full` the whole frame; `--res` scales the default, at least
2 px wide. `patchd` reports `res`, and `safe` as `null` while it is the
default for that size on that build, the area itself otherwise (patchd.js,
the protocol): the app offers CarPlay's Patch button when `res` is not
1088x480 or `safe` is not `null`, and apps up to 0.6.21, which compare
`safe` with 504x368+286+72, find nothing to update either. A high-panel
binary with stock geometry reads as partially patched.

### View areas: the render's side

With view areas declared, the phone's stream is one 1920x720 picture and
the render crops the active area from it (README "Map layouts"). The render
provides what carplay's preload needs for that, at its start:

- `/run/waze-on-cluster/view.sock`, a datagram socket, group `video`
  (`carplay_group`), mode 0620: carplay sends the view notice to it. A
  render that has it takes notices; the preload declares areas only when a
  datagram to it is accepted, so an older render keeps the single 1088x480
  stream.
- `/run/waze-on-cluster/layouts/`, group `video`, mode 02775: carplay
  writes `carplay.session` there, the render `request`.

A render beside an older preload (no session file, no notices) decodes the
1088x480 stream exactly as without view areas.

The layouts carplay declares beside the two built-ins come from patchd's
catalogue, `/var/opt/waze-on-cluster/layouts` (mode 0644, so carplay's and
aapd's users read it; README "Map layouts", "The catalogue"). patchd writes
it, atomically, only when the installed apps' and tools' layouts change;
carplay takes it at the phone's next connection.

## Edit 5 — map URL

CarPlay gives the phone the cluster display with an empty initial URL, so
with Edits 1–4 the phone streams the cluster map only once a route starts,
and until then the app shows `Cluster map: Waiting for the phone's map`.
Edit 5 makes the initial URL `maps:/car/instrumentcluster/map`: the phone
streams the map from its connection, with no route and no app open. The phone reads
no options from this URL: on the car (CarPlay 22.28.3), an initial URL with
`?showETA=yes` brought no arrival-time card in any app.

The cluster display's initial URL is a global `std::string` (`0x556e00`),
which a static initializer builds from `""` (`0x294793`) at `0x7b533`. The
URL needs 32 bytes in the file, so it takes the end of a 55-byte log string
read only by the log call at `0x88aa2`, on the path that says the head unit
lacks the alternate-display feature, which Edit 1 keeps from running. That
string keeps a shorter text, and the `lea` loads the URL after it:

| | offset | stock | patched |
|---|---|---|---|
| log string | `0x257838` (55 B) | `Head-Unit does not support Alternate Displays feature.\0` | `Head-Unit: no AltDisp.\0maps:/car/instrumentcluster/map\0` (URL at `0x25784f`) |
| initial URL | `0x7b533` | `48 8d 35 59 92 21 00` → `lea rsi,[0x294793]` (`""`) | `48 8d 35 15 c3 1d 00` → `lea rsi,[0x25784f]` |

These are the bytes some earlier releases wrote and the car ran.

**The URL with ETA.** Other earlier releases wrote
`maps:/car/instrumentcluster/map?showETA=yes` at the same sites: the log
string `No AltDisp\0maps:/car/instrumentcluster/map?showETA=yes\0` (URL at
`0x257843`) and the `lea` `48 8d 35 09 c3 1d 00`. The locator recognises
that form too. `status` shows it as `mapurl: PATCHED WITH ETA (…)`,
`verify` as `map URL on with ETA`, and `patchd` reports `mapurl:
"outdated"`, for which the app shows `Status: Update needed`. An apply, an
update's `activate` among them, writes this URL over it at both sites, and
a revert restores the stock bytes from either form.

The cluster display builder (`0x2078b0`, below) and the builder of the
other display CarPlay describes (`0x2074f0`) both hand their display the
same global, so the edit gives both the URL.

**Found by** the cluster display builder: the one function that constructs
`ICSafeAreaProvider` and reads its geometry through the getters (Edit 4's
"Found by"). Among the globals it loads by address (a rip-relative `lea`),
exactly one is built by the sequence `lea rsi,[S] ; lea rdi,[G] ; call`.
That global must be built that way exactly once, from a NUL byte (`""`) or
from the URL of either patched form inside the log string, and registered right after (`lea
rsi,[G] ; call`, within 0x20 bytes). Its constructor and its registration call
must also build and register another global from a printable C string:
the pair is then the static initializer's `std::string` constructor and
destructor registration. The site is that build's `lea rsi`.

The log string, or one of its patched forms, must be found once as its own
string. One `lea` loads its start, and nothing else loads any byte inside it
except, in a patched form, the initial URL's `lea` at that form's URL. No RELA addend
points into it. The function holding that `lea` must decode instruction by
instruction. In it, one call to the alternate-display gate (a function of
at most 0x40 bytes doing `cmp esi|edi,1 ; setbe al`, that is `variant <=
1`, IC_HIGH or IC_MID) is followed by its result, through register copies
and calls that keep it, to `test ; je`. The `je` lands in a block that runs
straight to the log `lea` without a branch. No other branch in the function
and no rel32 branch anywhere lands in that block, and the code before it
does not fall into it. Edit 1 turns variant 7 into IC_HIGH or IC_MID, so the
gate says yes and the block, the string's only reader, never runs.

A dynamic relocation over either site refuses the edit.

**A build where it is not found.** Edits 5, 6 and 7 are the edits a build
may lack. When a check fails, `status` and `probe` show `mapurl: NOT APPLIED
(map URL: <reason>)`, and the other edits apply, verify and revert as they
do without it. A build missing one of Edits 1–4 is still refused.

One site patched and the other not, or the two sites holding different
forms (a write cut short), reads as unrecognised (`map URL: partly
patched`), as a located site that reads as neither does: `apply` refuses it
and `revert` writes the whole backup. A region-wise `revert` also restores
the backup's map URL sites wherever the target holds either form's bytes
there, even when another change keeps the locator from finding the edit in
the target. Every
mode and both panels apply it. An apply over a patch without it (an earlier
release's) adds these sites, and Edit 6's where they are stock; `verify`
calls such a patch complete, since the map still comes with a route.

On carplay 21.27.4 `probe` says whether Edit 5 is found; neither of its
sites is on that build's `stock` list.

## Edit 6 — ShowUI URL

When CarPlay starts the cluster stream, `requestStream` (Edit 3) sends the
phone `ShowUI(url, uuid)` with the cluster display's URL,
`maps:/car/instrumentcluster`, the phone's full cluster page: with it Apple
Maps draws its own manoeuvre card on the cluster map, which the narrow safe
area (Edit 4) would crush, and an arrival-time pill. Edit 6 sends
`maps:/car/instrumentcluster/map`, the map alone (the URL Edit 5 gives the
display), so the phone draws no card of its own; the turn card shows the
next manoeuvre and the arrival time over the map (README, "Turn card").
Newer BMW CarPlay builds build the URL themselves: carplay 23.12.3's
`AlternateDisplays::setShowUiUrl()` appends `?` and carplay.conf's
`SHOW_UI_OPTIONS` (`showCompass=user&showETA=yes&showSpeedLimit=no`) to the
URL ShowUI sends.

The URL is a global `std::string` (`0x556ce0`) that a static initializer
builds from `maps:/car/instrumentcluster` (`0x2a2be4`), read through its
getter `CarPlayConstantsRepository::alternateDisplayUrl()` (`0x1fe5e0`).
The getter has two callers: `requestStream`, which hands its `c_str()` to
ShowUI, and the display configuration CarPlay builds at start (`0x2073d0`,
in ConfigCollector), which keeps the URL as built. Only the ShowUI call is
changed. Its URL needs 32 bytes in the file. ShowUI's result is checked
with the call's own log text, `mCinemoCarPlay->ShowUI(
::carplay::CarPlayConstantsRepository::alternateDisplayUrl().c_str(),
…alternateDisplayUuid().c_str())` (`0x2908a0`, 165 bytes), read only by
that check. The edit cuts that text to `mCinemoCarPlay->ShowUI(`, which
still names the call, and puts the URL after its NUL; requestStream then
loads the URL in place of calling the getter:

| | offset | stock | patched |
|---|---|---|---|
| log text | `0x2908a0` (first 64 B) | `mCinemoCarPlay->ShowUI( ::carplay::CarPlayConstantsRepository::a` | `mCinemoCarPlay->ShowUI(\0maps:/car/instrumentcluster/map\0` and 8 NULs (URL at `0x2908b8`) |
| ShowUI's URL | `0x18188a` (11 B) | `e8 51 cd 07 00 4c 89 e7 48 8b 30` → `call 0x1fe5e0 ; mov rdi,r12 ; mov rsi,[rax]` | `4c 89 e7 48 8d 35 24 f0 10 00 90` → `mov rdi,r12 ; lea rsi,[0x2908b8] ; nop` |

The rest of the log text (`lternateDisplayUrl().c_str(), …`) stays in place,
read by nothing. The getter only returns the global's address, so leaving
its call out changes nothing else; `rax` is not read before ShowUI's call
overwrites it. Cinemo's ShowUI (`libNmeCarPlay.so`) turns the URL into a
string and posts it to the phone as a command without waiting for the
phone's reply, so its result, and the check that throws on an error (Edit 3,
"Exception risk"), does not depend on the URL.

**The URL with ETA.** Releases 0.10.4 to 0.14.31 sent
`maps:/car/instrumentcluster?showETA=yes` from the same sites: the log
text `mCinemoCarPlay->ShowUI(\0maps:/car/instrumentcluster?showETA=yes\0`,
the same call site. The locator recognises that form too. `status` shows
it as `showui: PATCHED WITH ETA (…)`, `verify` as `ShowUI URL with ETA`,
and `patchd` reports `mapurl: "outdated"`, for which the app shows
`Status: Update needed`. A plan, an update's among them, writes the map
URL there, and a revert restores the stock bytes from either form.

**Found by** requestStream (Edit 3's "Found by"). Not applicable to a build
whose name strings include `AlternateDisplays::setShowUiUrl()`: it adds
carplay.conf's options to the ShowUI URL itself, and `status` shows
`showui: NOT APPLIED (ShowUI URL: not applicable (…))`; there,
`SHOW_UI_OPTIONS` in `/etc/carplay.conf` is what to change.

- The log text: the one string starting `mCinemoCarPlay->ShowUI(`, reading
  as `mCinemoCarPlay->ShowUI( ::…CarPlayConstantsRepository::alternateDisplayUrl().c_str(), `
  and more (stock) or as either patched form's 64 bytes. One `lea`, in requestStream,
  loads it; nothing else loads any byte of its first 64 but, patched, the
  call site's `lea` at the URL; no RELA addend points into them.
- The URL getter: `maps:/car/instrumentcluster` found once as its own
  string, loaded once, by `lea rsi,[S] ; [mov rdx,r64 ;] lea rdi,[G] ;
  call` building the global G, which no other `lea rdi` builds. The same
  static initializer builds another global from a printable string with
  the same constructor, and G is registered for destruction (`lea rsi,[G]
  ; call`, within 0x20 bytes) through the same call as it. The getter is
  the one function of at most 0x40 bytes holding `lea rax,[rip+G]` with no
  call before its `ret`.
- The call site: the one place in requestStream holding `call getter`
  followed by `mov rdi,r64` and `mov rsi,[rax]` in either order (stock), or
  `mov rdi,r64 ; lea rsi,[URL] ; nop` (patched). After it, at most three
  `mov r64,r64` that write neither `rdi` nor `rsi` and read no `rax`, then
  `call r64` (ShowUI through the object's table), then, with no branch,
  `mov edi,eax`, the `lea` of the log text, and the check's call. No branch
  in requestStream, which must decode instruction by instruction around
  the site, and no rel32 branch or call anywhere lands inside the 11 bytes.

A dynamic relocation over either site refuses the edit. Like Edit 5, a
build where it is not found gets the other edits without it, and `status`
and `probe` show `showui: NOT APPLIED (ShowUI URL: <reason>)`.

One site patched and the other not, or a site holding the patched bytes up
to some byte and the stock bytes after it, or the reverse (a write cut
short; in the log text, a NUL where both patched forms have one, after
`ShowUI(` or at the 64th byte, where the stock text has none), reads as
unrecognised (`ShowUI URL: partly patched`): `apply` refuses it and
`revert` writes the whole backup. A region-wise `revert` also restores the
backup's ShowUI URL sites wherever the target holds either form's bytes
there. Every mode and both panels apply it. An apply over a patch without
it adds its sites, and Edit 5's where they are stock or hold the URL with
ETA. `status` shows `showui: ORIGINAL (…)`, `PATCHED (…)` or `PATCHED
WITH ETA (…)`, and `verify` `ShowUI URL stock`, `map` or `with ETA`.
`patchd` reports `mapurl: "map"` when Edits 5 and 6 are in place, or the
one of them a build has; `"outdated"`, for which the app shows
`Status: Update needed`, when either holds the URL with ETA, or one of
Edits 5 and 6 is in place and the other stock; `"off"` when both are
stock, as in a patch of a release without Edit 5, which an update's
`activate` brings up to date.

carplay 23.12.3 has `setShowUiUrl`, so the edit does not apply there (nor
do Edits 2–4, whose sites it lacks). On carplay 21.27.4 `probe` says
whether Edit 6 is found; neither of its sites is on that build's `stock`
list.

## Edit 7 — maximum frame rate

CarPlay describes each display to the phone with the most frames a second
the phone may send it: Cinemo's `libNmeCarPlay.so` puts it in the display's
`maxFPS` key, next to `uuid`, `widthPixels` and the rest, and leaves the key
out when it is 0. carplay 22.28.3 gives the main display and the cluster
display the same constant, 60, so the phone may send the cluster map 60
frames a second. waze-on-cluster updates the cluster map at most 30 times a
second (`target_fps`), fewer while another app hosts the map
(cluster-render's `others_fps`, 15 to 60) or the upload is short, and every
frame the phone sends goes over the Wi-Fi it shares with CarPlay's audio:
owners' logs show 1 800 to 2 400 frames a minute decoded while the
cluster showed at most 1 733 a minute (about 29 a second), and about 600 at
a 2000 KB/s upload cap. Edit 7 asks the phone for at most 30, the rate the
cluster map is updated at most and one iOS takes for a display (carplay
builds with `MAX_FPS` in `/etc/carplay.conf` give the main display 30 on
2.4 GHz). It is meant to save the Wi-Fi the frames above 30 a second take,
which the cluster cannot show. Whether a phone keeps to the limit is up to
the phone. A phone that sends 30 or fewer sends what it did.

The cluster display builder (`0x2078b0`, Edit 5's) reads the constant
through its getter and spills it, and hands it to the display
configuration's constructor (`0x20b940`) as its fourth argument, which
Cinemo turns into `maxFPS`:

| | offset | bytes |
|---|---|---|
| stock | `0x207a24` | `e8 77 6b ff ff 8b 00` → `call 0x1fe5a0 ; mov eax,[rax]` (60, at `0x2a2c50`) |
| patched | `0x207a24` | `b8 1e 00 00 00 66 90` → `mov eax,30 ; xchg ax,ax` |

The getter only returns the constant's address; besides that it runs its
own stack-protector check, on its own frame. Leaving its call out changes
nothing but `eax`, which then holds 30, zero-extended as the load leaves it.
On carplay 22.28.3 the spill is followed straight by a call to another
getter, so no register the left-out call would have changed, and no flag,
is read before a call changes it anyway. The main display builder (`0x2074f0`) keeps the constant. The phone
learns the rate at connection, so it applies from the next CarPlay session
after CarPlay restarts. Like every edit since 0.13.0 it is applied in
memory only: no release writes it to `/usr/bin/carplay`.

**Exception risk.** The edit adds no call and no throw. The value reaches
`SetInitialInfoResponse` as the other displays' does; Cinemo only tests
it for 0, which the edit never writes. A phone that refused the value would
refuse the session, not crash carplay.

**Found by** the cluster display builder (Edit 5's: the one function
constructing `ICSafeAreaProvider` and reading its geometry), which must
decode instruction by instruction. In it, the one place holding `call
getter ; mov eax,[rax]` (stock) or `mov eax,30 ; xchg ax,ax` (patched)
whose value is spilled to a 4-byte slot (`mov [rbp|rsp+disp],eax`) and
loaded into `ecx` for the next call (`mov ecx,[slot]`, the same base and
displacement), with no branch or write of `ecx` between the load and that
call: the display configuration's constructor. Between the spill and the
load the code runs straight (calls allowed), and the decoded memory
operands show that nothing writes the slot's base register (for an `rsp`
slot, nothing moves `rsp`, `leave` included), stores to memory overlapping
the slot's 4 bytes, takes the address of one of its bytes (`lea`) or runs a
string store. An address through another register is placed by the
builder's stack data-flow: through a register holding a stack address, at
its offset from `rsp`; through any other register, it is not into the
frame. An address with an index register, off or indexed by the slot's
base or a stack address, and a store of a size its operand does not
bound into the frame, count as reaching the slot. The slot is placed
against `rsp` (an `rbp` slot by the flow), and a push or call while it lies
below `rsp` refuses the site. The getter is a function
of at most 0x40 bytes whose one rip-relative `lea` before its `ret` is `lea
rax,[rip+C]`, with no call before the `ret`, nothing writing `rax` after the
`lea`, its only branches going past the `ret` to a call of
`__stack_chk_fail` (its stack-protector failure: the call reaches a PLT stub
`jmp [rip+slot]`, or is `call [rip+slot]`, and the slot's JMPREL or RELA
entry names that dynamic symbol), and `C` a 32-bit value in a loaded segment
that is not writable. Every other function
calling that constructor this way (the main display builder, at least one)
reads one and the same getter, whose constant is a frame rate above 30 (up
to 240); the stock site calls that getter. No branch lands inside the 7
bytes: no rel32 jump, conditional jump or call from anywhere in the code,
and no rel8 one (`jmp`, `jcc`, `loop`, `jrcxz`) from the code within reach.
The rel8 ones are read around the site, which may hold a write cut short:
each function in reach decoded from its start up to the site and from the
site's end on, and a part that does not decode, or code before the first
function the unwind table names, read with every byte as a start. The same check guards the ShowUI URL call site (around the call
site), the log path of the map URL edit and Android Auto's ready start. A dynamic relocation over the 7 bytes refuses
the edit. The
stock bytes are the call to that getter, computed from its address.

**A build where it is not found** gets the other edits without it, as for
Edits 5 and 6: `status` and `probe` show `fps: NOT APPLIED (max FPS:
<reason>)`. A build whose cluster display reads another constant than the
other displays, whose displays already ask for 30 or fewer, or whose site
loads another rate, is one such build.
`status` shows `fps: ORIGINAL (the phone may send the cluster map 60 frames
a second)` or `PATCHED (… 30 frames a second)`, and `verify` `max FPS stock`
or `30`.

On every carplay build at hand, Edit 7 is found wherever Edits 1–4 are:

| carplay | build-id | Edits 1–4 | Edit 7 |
|---|---|---|---|
| 22.28.3 | `5de62156…` | found | stock at `0x207a24` (constant 60) |
| 21.44.4 | `f14b9b02…` | found | stock at `0x206f14` (constant 60) |
| 23.12.3 | `b5e23a5a…` | not found (sink, self-start, resolution) | no cluster display builder |
| 1.0.0 | `6ede66be…` | not found | no cluster display builder |
| 2019 builds without a version in their paths | `afd92958…`, `db37da27…` | not found | no cluster display builder |

carplay 23.12.3 gives its cluster display its maximum frame rate through a
getter returning an immediate (`mov eax,60` before its `ret`), and reads each display's
`MAX_FPS` from `/etc/carplay.conf` (`KOMBI_DISPLAY` has none); since the
rest of the patch does not apply to it, the locator does not take that
form.

## Activation

The running CarPlay keeps its old binary until it next starts. A `systemctl
stop` or `restart` of `carplay.service` power-cycles the head unit: CarPlay
dumps core on SIGTERM. Two more things restart the head unit when CarPlay
ends:

- recmgr, when a service its restart list (read only at boot) does not name
  fails or exits;
- the firmware's `carplay.service` has `OnFailure=mediaddpserver_kill.service`,
  which runs `kill -s SIGQUIT $(pidof mediaddpserver)`. `mediaddpserver`
  dumps core on it, and recmgr and crashhandler, on neither of whose
  `[Whitelist]` it is, request a head-unit restart. Any failed end of a
  CarPlay run does this, a SIGKILL included, whatever recmgr's list says.

So `patchd` restarts CarPlay itself only when both are in effect:

- `carplay` is in both `[Whitelist]` and `[WhitelistExitSuccess]` of
  `/etc/recmgr-restartlist.conf` as recmgr loaded it this boot (the file
  while it is older than the boot, else the deploy tool's copy taken at
  boot; `recmgr_list.js`);
- systemd loaded the tool's drop-in
  `/etc/systemd/system/carplay.service.d/50-waze-on-cluster.conf`
  (`systemctl show carplay.service -p DropInPaths` names it), whose
  `SuccessExitStatus=SIGKILL` makes the kill a successful exit: the unit
  does not fail and `OnFailure=` does not run. The deploy tool writes it at
  install and removes it at removal, each with a `daemon-reload`.

`carplay.service` has no `Restart=`, so `patchd` starts it itself: it
records the running CarPlay's `InvocationID` in
`/dev/shm/waze-on-cluster/carplay-killed` (boot recovery does not count the
end of that run as a crash), SIGKILLs its main PID, waits for systemd to
reap it, runs `systemctl start carplay.service` and waits for `is-active`. No main PID, a
failed start or a unit that stays inactive is an error, never a fallback to
stop or restart.

Otherwise a change is deferred:

- the binary is written (backup, verify, atomic rename) with `/` read-write
  only for the write, and the running binary is kept hard-linked as
  `<target>.woc-running`, so no replaced file stays open and `/` can return
  to read-only;
- `/dev/shm/waze-on-cluster/activation-pending`
  (`{"action":"apply"|"revert","reason":…,"boot":…}`, 0644, readable by the
  app while `patchd` is not running) marks it until the next start. A marker
  whose `boot` is not this boot's id (`/proc/sys/kernel/random/boot_id`) is
  from an earlier boot whose start activated the change: `patchd` removes it
  and reads the files' state. One without `boot` (written by an older
  `patchd`) counts: `/dev/shm` starts empty at every boot. Android Auto's
  marker, `aa-pending`, also holds `run`, the density and turn card aapd runs
  until then (`null` without a patch), read before the change writes
  anything and kept by later changes before the start;
- `patchd` reports `carplay: deferred` and `pending: apply|revert`; the app
  shows `Status: Patched after restart` or `Status: Removed after restart` and a **Restart head unit**
  button.

A change that puts back the bytes CarPlay is running moves the kept link
back to `<target>`; nothing is pending.

**`reboot`.** `patchd` takes `{"cmd":"reboot"}` only while a change,
CarPlay's or Android Auto's, is pending and no other operation runs, one
request at a time, and at most once every 10 minutes. The time of each
request is written to `/var/opt/waze-on-cluster/reboots.json` before the
command runs, so a restarted `patchd` keeps the limit; a reboot command that
fails takes out only its own time. It answers with `reboot-reply` and runs
`/usr/bin/nsm_control --requestRestart 7 --normal`, the Node State Manager's
restart the HMI's own restart sends, never a CarPlay or aapd stop or
restart. A command that exits non-zero, runs longer than 30 s or prints
nsm_control's `[Error. <why>]` (it exits 0 then too), or a unit still up
3 minutes after the request, ends the restart with a `reboot-reply`
`ok: false` and its reason. A failed command takes out the request's
time; a unit that stayed up keeps it. Every status carries `restart`:
`{state: idle|restarting|failed, code: refused|stayed|error, reason,
possibleAt}`, `possibleAt` while the limit holds; a failed restart changes
no patch state.

**Busy and refusals.** Every status carries `busy` (`carplay`, `aa`,
`restart` or null) while an operation runs. A command `patchd` does not
take (another operation runs, the 10 s spacing between density and card
changes, a value off the steps) gets `{"ev":"refused","cmd","reason"}`, to
its asker only, and changes no state; while the spacing holds, `aa.changeAt`
says when a change is taken again. `aa.error` holds why the last Android
Auto change failed, until one succeeds.

### The `.woc-running` link

It exists only while a process runs the binary it links and that binary is
not `<target>`'s own file. A process runs a file when its `/proc/<pid>/exe`
is that file or it maps the file (a binary translator
runs it so, its `exe` the translator):

| When | What happens to it |
|---|---|
| a change is written while CarPlay runs `<target>` | created; kept while CarPlay runs it |
| a change puts CarPlay's running bytes back | moved back to `<target>` |
| `patchd` restarts CarPlay | removed |
| `patchd` starts, or any later write window | removed once nothing runs it |
| the tool is removed | `deactivate` removes one that holds nothing; a held one goes to the deploy tool (`"removeWhenUnused"`), which removes it once nothing runs it, at the latest at a later start |

It never outlives its process by more than one head-unit start.

For the length of a change, `<target>.woc-running.1` and `.2` link the file
the change replaces and, while `patchd` puts the running file back, the
file the change wrote. A crash restart in that time may start the service
from either one. After the change each that a process runs is kept,
renamed to `<target>.woc-running` when that name is free, and every other
goes, so no file a process runs is left without a name and `/` goes
read-only again. They are removed and handed over like the link above.
With no name free for the file a change wrote, the running file is not
put back: the written one stays at `<target>` and the change is handled
as any other. A patcher that fails after writing a file leaves the change
waiting for the start (the pending marker) while the service runs another
file than the one on disk, or read aapd.conf before it changed; the
service is not restarted for it.

**Remove patch while a patch waits.** `patchd` reports `removable` (the
revert would change a file now) for CarPlay and Android Auto, and the app
offers Remove patch from it, also while a patch waits for the head-unit
start. A patch waiting over the original has not run: its revert writes
the running bytes back, so the link is moved back to `<target>`, the
marker goes, nothing waits, and the Status reads `Not patched` at once.
Over a running patch the revert writes other bytes than run, so the
removal waits for the start (`Removed after restart`). When the service
started from the replaced file while the revert ran (a crash restart),
that file stays linked and `patchd` restarts the service where it may
restart it; otherwise the removal waits for the start. When it started
from the file the revert wrote, before `patchd` put the running file back,
that file stays linked: CarPlay runs the reverted bytes and nothing waits;
aapd may have read aapd.conf before the revert reached it, so Android
Auto's removal waits for the start.

### Install-time activation

The deploy tool (`mgu-deploy` 0.7.0 and later) runs `patchd.js activate` as
root after each install and update, and `patchd.js deactivate` before a
removal deletes anything. Both **never stop, kill or restart CarPlay**,
even where recmgr would allow it. This version patches CarPlay in memory
only ("In memory"): it writes carplay only to put back a patch an earlier
release wrote, under the shared remount lock. The hook's last stdout line,
`{"status":…,"reboot":"patch armed in memory; takes effect at the next
head-unit start"}`, makes the deploy tool mark a restart pending, which the Store
shows.

| carplay on disk | `activate` | `deactivate` |
|---|---|---|
| the pristine build (any build whose sites are found and verify), no backup of ours | plans the patch in memory and arms carplay's next start (pending), on trial until it ran healthy on this car ("Boot recovery") | nothing |
| a patch of ours (an earlier release's), with our verified backup or, without one, on a build `SHIPPED` knows | puts the file back as it ships, drops our backup, then plans and arms as above; nothing pending where the running carplay holds the plan's bytes | puts the file back, drops our backup |
| a patch of ours plus another tool's change elsewhere (`foreign: yes`) | nothing: a conflict, the file and its backup left as they are, nothing armed | puts our edits back, keeps theirs, drops our backup |
| a car coded otherwise than `high_4_1` (`KI_KOMBI_VARIANT` 7; a coding that cannot be read is planned as 7) | puts a patch of ours back as it ships and drops an enabled plan in memory; plans nothing: a conflict (`built in on this cluster (kombi ic_box_high or ic_box_mid: …)`, `not supported on this car (kombi nicht_aktiv: no cluster display is coded)`, `not supported on this cluster (kombi <name>; …)`) | as on any car |
| another build by its build-id beside our backup (a car software update replaced carplay after an earlier release patched it) | drops the backup of the build no longer there, leaves carplay as it is, then plans and arms as for the pristine build | drops our backup |
| another build beside our backup that its build-id does not tell (the same build-id, another size, or no build-id) | nothing: a conflict (`carplay is another build than our backup`) | nothing |
| the original with our backup (CarPlay's Remove patch button was used, or boot recovery removed the patch), or a patch in memory turned off (Remove patch: whatever carplay is, a firmware update's included; boot recovery: the carplay it turned off, another one is planned again on trial) | nothing: the map stays off; the first install on HIGH F applies it again ("Supported head units"), except where boot recovery removed the patch | drops our backup |
| a build with an edit site not found or not recognised | nothing: a conflict | with our verified backup of the same build differing from it (`restorable`), writes the backup whole (pending) and drops it; else nothing |
| another build with one of our edits and no backup of ours to trust | nothing: a conflict | nothing: the removal is refused (exit 1) |
| `carplay.service` starting another program (an `ExecStart` in a unit or drop-in under `/etc` or `/run/systemd/system`) | puts a patch of ours back as it ships; plans nothing: a conflict | turns the patch in memory off; puts a patch of ours back |

A conflict is not a failure: the hook exits 0 with `conflict` in its result,
`patchd` reports it, and the app shows it with CarPlay's Patch button, which applies only
on request (the patcher still refuses a binary it cannot patch). A plan that
cannot be made for another reason (an I/O error, a timeout) is no failure
either: carplay runs as it ships, the status shows the error, and the
watcher plans it again at the next head-unit start ("In memory"). A hook
exits non-zero only when it could not do its job (`/` would not remount,
putting carplay back failed), so the deploy tool rolls the install back or
keeps the tool installed. Once carplay is put back the hook exits 0, even
if `/` stayed writable (the next boot mounts it read-only).

Removal drops the backup (`carplay_patch.js revert --drop-backup`), so a
later install patches like a fresh one. A removal passes only when, after
its step, no edit of ours reads in carplay and its state could be read;
otherwise `deactivate` exits non-zero and the tool stays with its boot
recovery.

**Removal.** The Store removes the app, then the tool. After `deactivate`
the deploy tool stops and removes the tool's units, recmgr entries and
`/var/opt/waze-on-cluster`; the renderer releases the map's slot, and the
capture puts back the DLT tracing mode, the default log level and the log
levels of CarPlay's and Android Auto's contexts it raised as it stops.

## In memory

This tool applies the seven edits to carplay's memory, never to
`/usr/bin/carplay`: the file stays as it ships, and `/` is not remounted
to patch, unpatch or recover CarPlay. The edits, their sites and their
checks are the ones above, from the same locator. Android Auto's patch is
applied to aapd's memory the same way, with the same library, record,
arming and boot recovery ("Android Auto in memory" below).

**The plan.** `carplay_patch.js plan` reads carplay on disk, which must be
the pristine build, runs every check an apply's first edit runs (the head
unit, the coding, the locator) and builds
the edited image as `apply` does. For each edit region that differs it
writes one line: the region's virtual address, the bytes the build ships
there and the bytes to write. It then lays the plan over the file again
(`overlay`) and keeps it only when that gives exactly the edited image.

```
wocplan 1
build-id 5de62156575d737391ea42254e778a97dbbb51f8
edit variant 2ba4f0 ecf2f7ff bcf2f7ff
edit selfstart 18176c e8effdffff e89f000000
...
end 10
```

With the map's geometry and Cinemo's CarPlay library located, one more line
comes before `end`, `cp-layouts …`, and the record is v 5 ("CarPlay's
cluster map layouts" below).

`patchd` keeps the plan in `/var/opt/waze-on-cluster/inmem-carplay.plan`
and its record in `inmem-carplay.json` (`inmem.js`): enabled or not, by
whom it was turned off (`user`, `recovery`), `proven` or `trial`, the
plan's SHA-256 and carplay's inode, size and modification time. The record
describes carplay only while all of them match: a firmware update that
replaces carplay, or any other write of the file, leaves nothing armed.

**A car software update.** Nothing plans the patch for a carplay or aapd a
car software update put in place: the service runs as it ships until the
next install of this tool, which plans it as any other build (on trial),
or its Patch button. A record of a plan still to make (`needsPlan`) keeps
the GNU build-id of the file it was for (`build`); the boot step and the
watcher plan it again only for that build, and drop the record over
another one or one that names none (an earlier release's). A patch turned off with Remove patch stays off across the
update, until the Patch button; one boot recovery turned off stays off
for the file it turned off, and the next install plans another build
again, on trial.

**The library.** `libwocpatch.so` (C, libc and libdl only, exporting only
the open functions its redirects take, `setsockopt`, the two its guidance
hooks take and `CinemoCreateCarPlay`, below) runs as
a constructor of a preloaded library, after the libraries' own
constructors and before carplay's: its static initialisers (Edit 5's site
is one) and `main` have not run. It reads the plan and applies every edit
or none:

- the main program's GNU build-id, from its own `PT_NOTE` in memory, must
  be the plan's; any other program (one carplay starts, which inherits
  `LD_PRELOAD`) is left alone and writes no result;
- the plan must be whole: its version, every line, its closing count, and
  only kinds of line this library knows, so a newer plan never meets an
  older library half-understood;
- each region must lie inside the file-backed part of one `PT_LOAD`,
  outside `PT_GNU_RELRO`, and read exactly its stock bytes. A site that
  reads patched (a patched file on disk) refuses the plan too. A region
  the plan leaves as it ships (the sink in the avb mode) is listed too and
  checked the same way.

It then makes each page writable, keeping a code page executable for that
moment (`libdlt`'s constructor has started two threads by then; neither
runs carplay's code, which has not started), writes, gives each page its
segment's protection back and reads every region back. A failure before
the write changes nothing; one after it makes every page writable again,
writes the stock bytes back and restores the protections. Only a page that
cannot get its protection back ends carplay (`abort`), a crash boot
recovery counts; so does a page that cannot be made writable again to
put the stock bytes back. A region inside `PT_GNU_RELRO` refuses the plan. A plan that cannot
be read or parsed is reported on stderr only. The result goes to `/run/woc-preload/carplay.result`
(`{pid, applied, edits, why}`, a file the boot step made for carplay's user;
the library never creates one) and to the journal.

**Redirects.** A plan may also hold `redirect <from> <to>` lines (absolute
paths, up to four): once every edit is applied, and only then, each open of
`from` for reading, by that exact path, opens `to` while `to` exists (one
access check per such open; without `to` the open goes through as it is). The library exports
`open`, `open64`, `openat`, `openat64`, their `_FORTIFY_SOURCE` forms
(`__open_2` …), `fopen`, `fopen64`, `freopen` and `freopen64` for that;
each hands every call to the C library's own (`dlsym(RTLD_NEXT)`, looked up
as the library starts; one the C library lacks ends the process), the path
replaced only for a read of a redirected file in a process the plan was
applied to. A write, any other path, a process the plan names no build of
and one where the plan was not applied go through unchanged. Android
Auto's plan redirects `/etc/aapd.conf` ("Android Auto in memory"); carplay's
has none. A library of an earlier release refuses a plan with a redirect
whole (a kind of line it does not know), so the program runs as it ships.

**The phone's guidance.** Once every edit is applied, and only then, the
library also passes the phone's route guidance to waze-on-cluster's socket
(`WOC_GUIDANCE_SOCKET`, `/run/waze-on-cluster/guidance.sock`, the tool's
`guidance_socket`), by the hook `WOC_GUIDANCE_HOOK` names: arming writes
`cinemo` for carplay and `someip` for aapd. A start armed by an earlier
release's env file, without these lines, takes no hook; arming writes the
env file again (the run's result kept), so the next start does. Each hook
sends one datagram without waiting (dropped while nobody listens or the
socket's queue is full) and then calls the program's own function with the
same arguments, returning its result; nothing is changed on the way, and a
hook that finds anything it does not expect sends nothing
(`preload/wocpatch.c`, "The phone's guidance"; the datagrams:
`src/guidance_hook.h`).

- **carplay** makes its iAP2 session with the Cinemo SDK's
  `CinemoCreateIAP(ICinemoIAP **)`, bound by name, which the library
  exports: it calls the SDK's and, when the session is what it expects,
  points the session object at a copy of its vtable whose `Open` (slot 5)
  is the library's. `Open`'s fourth argument is carplay's configuration,
  whose pointer at 0x78 is carplay's route guidance; when that object is
  what it expects, the library points it at a copy of its 5-slot vtable
  whose `RouteGuidanceUpdate` (slot 0) and `RouteGuidanceManeuverInformation`
  (slot 1) are its own, then calls the SDK's `Open`.
  `LaneGuidanceInformation` (slot 2) and the destructors stay carplay's.
  Both objects' vtables are copied whole (every entry from slot 0 that
  points into a loaded program's code, the session's at most 256, the route
  guidance's exactly 5) and only the objects' own vtable pointers are
  written: the SDK's and carplay's vtables stay as they are.

  Each object is identified at run time by its C++ RTTI, the way the aapd
  hook identifies its own, each vtable once with the answer kept: the
  session's class implements Cinemo's `ICinemoIAP` (a public base at offset
  0, as the SDK's `CinemoIAP` has it, beside `NmeUnknown`), and slot 5 is a
  function of the library that defines that class (the SDK exports no name
  for `Open`); the route guidance's class implements Cinemo's
  `ICinemoIAPRouteGuidance` (as carplay's
  `IapSessionWrapper::RouteGuidanceEvents` does) and its vtable is that
  interface's 5 slots. The interfaces are checked, not carplay's or the
  SDK's class names, so any build with these objects is hooked and no list
  of builds is kept. An object that does not check is left alone: carplay
  runs as it ships and the card uses the route box.

  Every read of the SDK's or carplay's memory (the configuration's pointer,
  the vtables and typeinfo, the callbacks' structs, their strings and lists)
  is a copy through a pipe of the library's own: `write` returns `EFAULT`
  for an address that cannot be read, so a layout other than the expected
  one is an error, not a crash. (The head unit's Linux 4.14 kernels are
  built without `process_vm_readv`.) Each callback's struct is copied
  once, up to the last field carplay's own handlers read (at the same
  offsets in carplay 22.28.3 and 23.12.3), and read from the copy. A
  message goes out only when what it holds could be the SDK's: each "sent"
  byte 0 or 1; each small enum that was sent within iAP2's range
  (`routeGuidanceState` 0–6, `maneuverState` 0–3, display units 0–4,
  `drivingSide` and `junctionType` 0–1); a list's entries readable where it
  has any; each string readable and valid UTF-8 in its first 255 bytes (cut
  before a character that does not fit there). One that does not is not
  sent, and the next is looked at the same way. `maneuverType` and the
  manoeuvre indices are not range-checked: they go out as the phone sent
  them (the tool keeps at most 256 manoeuvres, and draws a type it has no
  arrow for as the plain mark). A list goes out with its first 64 indices
  (junction angles 16).
- **aapd** sends Android Auto's guidance to the navigation through vsomeip,
  whose `vsomeip_v3::application_impl::send(std::shared_ptr<message>)`
  libvsomeip3 3.1.34 and 3.1.37 call through their vtable, bound by name;
  the library exports it. For each message it asks the service (one call,
  as `send` itself does); a ProjectedModeGuiding (0xFB35) request
  `setGuidanceState` (9), `addEventsOnRoute` (11) or `updateEventsOnRoute`
  (13) goes out with its payload as vsomeip sends it. The first message of
  each type is checked once: vsomeip's `message_impl` with
  `message_base_impl`'s `get_service`, `get_method` and
  `get_interface_version` in its vtable, and the payload a `payload_impl`
  with its `get_data` and `get_length`. Another type is passed on untouched.

Each costs one datagram per call of the phone's guidance (about 1 to 2 a
second while guiding); in carplay each call also makes 4 or 5 copies
through the pipe (8 to 10 system calls), about 10 µs a call with the
datagram on a desktop CPU (`make test-preload`'s programs; the datagram
alone about 4 µs); every other vsomeip message in aapd, one comparison
and one virtual call (about 10 ns on a desktop CPU, `make test-preload`'s
programs). A crash of an armed start is boot recovery's as for the edits.

**The keyframe request.** Once every edit is applied, in carplay (a
program with `CinemoCreateCarPlay`), the library also exports
`CinemoCreateCarPlay` and asks the phone for a keyframe when the render
requests one ("Keyframe cadence" under Edit 3). It needs nothing in the
plan or the env file: what it calls is found in the running process, and
the request's folder is fixed (`/run/waze-on-cluster/keyframe`). A start
armed by an earlier release's plan takes it too.

**Arming.** The tool's drop-in for `carplay.service` has
`EnvironmentFile=-/run/woc-preload/carplay.env`. Without that file carplay
starts as it ships. Boot recovery writes it, only for a start it arms
(below), last after the plan copy and the empty result file:
`LD_PRELOAD` holds the unit's own preload (`carplay.service` has
`Environment=LD_PRELOAD=/usr/lib/libschedconfig.so.1`; an `EnvironmentFile`
setting replaces it, so it is read from the unit and kept first), then
this version's library, `WOC_PATCH_PLAN`, `WOC_PATCH_RESULT`, and the
guidance hook's `WOC_GUIDANCE_SOCKET` and `WOC_GUIDANCE_HOOK`. `/run`
starts empty at every head-unit start, so a start is armed only by that
boot's decision. carplay runs as `cia_13002` and is not setuid, so the
loader honours the preload; the library and plan are world-readable.

**Activation.** A change of the patch in memory takes effect when carplay
next starts. `patchd` restarts carplay itself where it may (above,
"Activation": SIGKILL with the run recorded, then start), so CarPlay's
Patch and Remove patch buttons need no head-unit start there. Install and
removal never restart it.

| On disk before the install | `activate` | Head-unit starts to get the map |
|---|---|---|
| the pristine build | plans and arms, on trial; a change pending | 1 |
| an earlier release's patch | puts the file back as it ships (our verified backup, or the build's shipped bytes from `SHIPPED`; each kept only when its SHA-256 verifies), drops the backup, plans and arms, in one step | 0 when the running carplay holds the plan's bytes (the earlier patch runs them), else 1 |
| an earlier release's patch beside another tool's change | nothing: a conflict, nothing armed | — |

Before it puts the file back, `patchd` records the patch as one still to
plan (`needsPlan`), so a reset between the write and the plan leaves carplay
stock with a record the next head-unit start plans before carplay starts. A plan
that cannot be made (an I/O error, a timeout, the coding not published
yet) leaves the same record with its reason: carplay runs as it ships,
`patchd` reports the error state, and the next head-unit start (its boot
step, before carplay starts) or CarPlay's Patch button plans it again. A
refusal of the file (not patchable, not the pristine build, the coding) is
a conflict instead, and so is a plan whose own check fails (`not patchable:
the edited image does not verify`, `not patchable: the plan does not
reproduce the edited image`), which fails the same way for the same file:
no record is kept, so no head-unit start waits for it, and the next update
or the Patch button plans it again. A
plan that is made but cannot be armed (the library or carplay.service's
user missing, `/run` not writable) shows the error state with its reason
too. A patch planned anew starts boot recovery's count at nothing.
The plan keeps an earlier patch's proven state only where carplay held
exactly the plan's bytes and its record says it ran healthy on this car
coded 7; otherwise it starts on trial. After the migration carplay on disk
is the shipped file and the running carplay keeps the earlier patch until
it ends; any later start of this boot (a crash restart included) is armed,
so the map is never off between the two.

`patchd`'s status reads the plan's overlay of carplay for `res`, `safe`,
`mapurl` and the mode, and reads the running carplay's memory at the
plan's sites (`/proc/<pid>/mem`, read-only, at the mapping of the file it
runs): `patched` while it holds the plan's bytes, else the change is
pending (`Patched after restart`), unless the library's result for the
running carplay says it refused: then the conflict `not applied in memory:
<why>`, which a restart does not change. A plan turned off while carplay
still holds it reads `Removed after restart`.

**Boot recovery.** A start armed in memory is counted as a patched start
is ("Boot recovery" below), with the same thresholds: 3 failed starts or
crashes for a patch on trial or unproven, 5 for a proven one, and, where the
head unit stays up, 1 or 2 crashes the watcher sees in one start. A restart
recmgr or crashhandler recorded counts even after a healthy run, since a
reset that beats the shutdown mark leaves only that record. At the threshold the restore is: remove the env file, then turn the
record off (`by: "recovery"`). Nothing is written to `/`, and the next
start, in this boot or the next, runs carplay as it ships. A patch on
trial becomes proven after a healthy run in which the running carplay's
memory holds the plan and the library's result names its PID. After boot
recovery turned a patch off, its Patch button plans it again, on trial; a
patch the user turned off keeps its proven state for the same plan. The
boot step, the watcher and `patchd` each read and write the count: every
read-modify-write holds `boot-recovery.json.lock` (the holder's PID; a lock
whose holder is gone, or held past 2 s, is taken over), so no update is
lost.

**A patch in the file.** carplay's patch lives in memory only. A patch of
ours found in carplay's file at the boot step (an install whose `activate`
did not get to it) is put back to the original before carplay starts,
whatever the count, and our backup and record beside it go, unless the
file also holds another change: then it is left as it is and counted like
an earlier release's patch, so failed boots and crashes up to the
threshold put our backup back. An enabled plan takes the original back by
its SHA-256 and is armed for that start; without one, the patch is planned
there and then. A plan still to
make (one that failed, a put-back cut short) is made at the boot step too,
before carplay starts, so that start applies it, once the cluster coding
reads (up to 5 s); the watcher tries again at its own start when the boot
step did not get to it, waiting up to 120 s for the coding and then
planning whatever it reads. The watcher follows each service from its own
start; only a service whose plan it still has to make waits for that
plan. Only the boot step
puts a file patch back: at an install the deploy tool starts the watcher
before `activate`, which moves such a patch into memory itself.

**Removal and rollback.** `deactivate` turns the patch off (env removed,
record and plan deleted) and reverts any patch of an earlier release left
in the file. A release installed after this one finds a stock carplay with
no backup: it patches the file as it always did, and its boot recovery
restores that patch to stock. The record no longer describes that file, so
this version, installed again, never arms the plan over it
(`rollback_test.js`, part 6). An older release's drop-in has no
`EnvironmentFile`, so an env file left in `/run` from this boot is never
read.

### The cluster's map colours and view

Maps on cluster's **Map colours** (Auto, Day, Night) and **Same map view on
both screens** reach CarPlay through `libwocpatch.so`, with no edit of
carplay's file and no carplay restart. Both act in Cinemo's CarPlay
library (`/usr/lib/cinemo/libNmeCarPlay.so`), on what the plan's `cp-view`
line names:

    cp-view <settings> <state> <build-id> <30 facts in hex>

`carplay_patch.js plan` adds the line when `cinemo_view_locate.js` locates
the library on disk (the facts' order is its `FACTS`); the record of such a
plan is v 4 (v 5 with a `cp-layouts` line too), which earlier releases do
not arm. Without the library, or
with one it does not locate, the plan is made as before and the settings
show greyed. The library is used only when the build loaded is the one the
line names (GNU build-id).

**What is located, by code and data structure** (no list of builds):

| Fact | 22.28.3 | Found from |
|---|---|---|
| `AirPlayReceiverSessionSetNightMode` | `0x92380` | the one function loading the constant string `setNightMode` that builds `{type, params: {nightMode}}` with `CFDictionaryCreateMutable` twice and hands it to the session's queue while its started byte (`+0x486`) is set; gives the dictionary, set, release and boolean helpers |
| `AirPlayReceiverSessionSendCommand` | `0x89e50` | the one other function handing the same function to the same queue call, building no dictionary |
| `ICinemoCarPlay::SetNightMode` | `0x151b0` | the one function loading `[0x%p]->SetNightMode()` that calls, with `this+0x48`, the function that under the mutex at `+0x7a8` sends the mode (`+0x4c0`, valid `+0x4c1`) through the session at `+0x7e0` while the state at `+0x7d8` is 2 |
| `AirPlayCopyServerInfo`, its call | `0x7f670`, `0x80693` | the one function loading `displays` that makes a dictionary and sets `displays` in it, called from exactly one `call rel32` |
| typed reads | `0x4a970` and others | the function reading `streams` with `CFDictionaryGetTypedValue`, `CFArrayGetCount`, `CFArrayGetTypedValueAtIndex` and `CFDictionaryGetInt64` |
| `CFDictionarySetInt64`, arrays | `0x4c050`, `0x3e8a0` | the function setting a display's `nightMode` from a byte |

23.12.3's library locates too (`cinemo_view_locate_test.js` records both);
its carplay is not patched, so no plan carries the line there.

**At carplay's start**, the library's `CinemoCreateCarPlay` export takes the
object carplay makes, once: the vtable's library must be the line's build,
exactly one slot must hold `SetNightMode`, and the call site must be a
`call rel32` to `AirPlayCopyServerInfo`. Then the object gets a copy of its
vtable with `SetNightMode` ours (or that slot set in a copy another hook
made), the call site's displacement points at a jump in a page of ours
within 2 GB, and a thread starts. Anything that does not check leaves
everything as it ships and says why in the state file.

**Map colours.** The cluster declares its own `nightMode` in `/info` (BMW
fixes it to `true`), so the phone does not apply the global `setNightMode`
to it; a command naming the cluster's `uuid` does. So:

- `/info`: the cluster's `nightMode` is the colours in effect (Auto: the
  car's last mode, when known), so a new connection starts right;
- the thread sends `{type: setNightMode, params: {nightMode, uuid:
  <cluster>}}` through `AirPlayReceiverSessionSendCommand`, under the
  implementation's mutex as the library's own `SetNightMode` does, when the
  colours change, when the car's mode changes while they are Auto (our
  `SetNightMode` wakes it), and when a session starts (the state turns 2,
  or another session object). It never runs on a Cinemo callback or the
  session's queue.

The cluster is the second of the two displays `/info` lists; with any other
count `/info` is left as Cinemo made it and nothing is sent.

**Same map view on both screens.** With the setting on, `/info` gets
`displayPanels`, one panel a display: `uid` (the display's uuid),
`widthPixels`, `heightPixels`, `widthPhysical`, `heightPhysical` (copied
from its `displays` entry, each a whole number from 1 to 10000),
`properties` (the cluster's `["Instrument Cluster"]`, without
`showsInstruments`; the centre screen's empty) and `initialVideoStreams`
`[{originXPixels 0, originYPixels 0, uuid, zIndex 0}]`. Each panel is read
back with the library's own getters before the list is added. `displays`
stays as Cinemo made it; with the setting off, `/info` is Cinemo's own. The
phone reads `/info` once a connection, and no session command describes a
display again, so the setting applies from the phone's next connection.

A phone that does not take the panels ends its session and connects again.
When a 6th `/info` answer would carry panels within 180 s of the first of
5 that did, with no session lasting 20 s since that first one, it and the
next ones leave the panels out and
the state file says `panels-dropped 1`; `patchd` then turns the setting off
and keeps it off until the owner ticks it again, which starts the count
afresh.

**The files** (`/run/woc-preload`, RAM):

- `carplay-view`, written by `patchd` (rename), read whole by the thread
  when it changes (inotify on the folder): `wocview 1`, `colours
  auto|day|night`, `panels 0|1`, `end`. With any other text, or none, the
  cluster's colours stay as carplay has them (BMW's: always dark) and no
  panels are added. `patchd`'s default is night (Dark), the cluster as BMW
  ships it.
- `carplay-view.state`, made empty by `patchd` for carplay's user, written
  whole by the library: `wocviewstate 1`, `pid <carplay's>`, `hooks on`
  or `hooks off <why>`, `panels-info 0|1|-` (what the last `/info` had),
  `panels-dropped 0|1`, `end`. `patchd` takes it only while that process
  runs, so a carplay started without the library shows the settings greyed.

### CarPlay's cluster map layouts

The cluster map has several layouts: `woc/map`, the map this tool shows
(Edit 4's 1088x480 with its safe area), `woc/panel`, the whole 1920x720
cluster, and those apps and tools register (the catalogue below). CarPlay
carries them as view areas of one 1920x720 cluster stream: the phone learns
them once, at its connection, and switches between them live, without a
reconnect, when carplay calls `UpdateViewArea`. The render (`src/`) crops
the active area out of the stream.

**The plan's line.** Where the plan advertises the map's geometry (the high
panel at 1088x480, any safe area) and Cinemo's CarPlay library is located,
carplay's plan holds one more line before `end`:

```
cp-layouts /var/opt/waze-on-cluster/layouts /run/waze-on-cluster/layouts /run/waze-on-cluster/view.sock 7eaabb0fd9fdb8450394dea0a9367f46a2de9c59 440 1e0 8a 3d 8 170 216 48 38 40 70 28 18 20 40 48 20 10 18 50 58 60 c8 0 8 10 a8
```

The catalogue, the folder of the select request and of carplay's state,
the render's view notice socket, the library's GNU build-id, the plan's
geometry (pixel size, physical size, safe area) and the library's structs
(hex). `carplay_patch.js plan` reads `/usr/lib/cinemo/libNmeCarPlay.so`
(`WOC_CINEMO_CP`), and `cinemo_layouts_locate.js` reads each value from the
code that copies the structs, no list of builds deciding it:

| | in carplay 22.28.3's library |
|---|---|
| `SetInitialInfoResponse` (slot 22, `0x18fb0`) | its log text `[0x%p]->SetInitialInfoResponse()`; after `add rdi,0x48` it calls its implementation `0xaa630`, which copies the info with `0xaf9b0` and returns `0xd` while a session initialises |
| the info | displays at `+0x38`, their count at `+0x40`, `0x70` bytes each (`add rbp,[r15+0x38]` `0xb035d`, `cmp [r15+0x40],rax` `0xb0b5b`) |
| a display | uuid `+0x28`; features, maxFPS, pixel size (`+0x18`), physical size (`+0x20`), six dwords from `+0x10`, each size its height, then its width (carplay's 1088x480 cluster reads 480, 1088 there, which the library's log prints as `(1088, 480)`); areas `+0x40`, count `+0x48` (`shl rax,5 ; add rax,[rbp+0x40]` `0xb0464`); initial area `+0x50`; adjacent areas `+0x58`, count `+0x60` (`lea rdx,[rdx+r13*4]` `0xb051e`) |
| an area | `0x20` bytes: w, h, x, y, its safe area pointer `+0x10` (w, h, x, y, drawUIOutsideSafeArea), the transition byte `+0x18` |
| `SetCallbacks` (slot 21, `0x18940`) | its implementation `0xa5b70` copies `0xc8` bytes and the context; it logs fnInitialize `+0x0`, fnFinalize `+0x8`, fnSessionStarted `+0x10`, fnVideoSetViewArea `+0xa8` |
| `UpdateViewArea` (slot 31, `0x1c180`) | `(uuid, durationMs, index, adjacent, count)`; `0` done, `0xd` no session (`0xa8950`) |

The library of carplay 23.12.3 (`92b581bb…`) has the same structs; carplay
23.12.3 itself has no plan. `cinemo_layouts_locate_test.js` locates both
libraries and shows copies of 22.28.3's changed where a fact is read
refused. Without the line (another size, the mid panel, the library missing
or not located: why in the plan's summary, `layouts`) the plan has no
`cp-layouts` line, and the cluster keeps its one area. A plan with the line
is record v 5 (with or without a `cp-view` line), which releases before
0.18.0 do not read: their library would refuse the line, and with it the
whole plan. The library is not one of the record's inputs:
a firmware update that replaced it but not carplay leaves a line naming the
old build, which the hook then leaves alone.

**The hook** (`preload/wocpatch.c`, "CarPlay's cluster map layouts"). The
library hooks carplay's `ICinemoCarPlay` with the keyframe request: one copy
of its vtable, the slots found by their log texts, in which the cluster
view sets its `SetNightMode` slot; none of the line's facts
is used unless the library loaded is the build the line names.

- `SetInitialInfoResponse`: carplay hands Cinemo its displays at its start
  and when it reconfigures, and keeps that info; the phone reads Cinemo's
  copy at each connection (`GET /info`). When the layouts are on, the
  session callbacks below are hooked, and the render's view notice socket
  takes a datagram (`probe <ms>`; an older render has none, and gets
  today's one area), the hook finds the cluster display: the one display
  with exactly the plan's geometry (one area of its pixel size at (0,0)
  with the plan's safe area, no adjacent areas), the uuid carplay last
  started the cluster stream with where it has. Cinemo gets a copy of the
  displays whose cluster entry has the layouts' areas, area 0 initial,
  every other area adjacent, the pixel size 1920x720 and a physical size
  at the same pitch (244x92 mm). The info's displays pointer points at the
  copy for the call, as Cinemo copies everything during it, and is put
  back. When Cinemo returns an error, carplay's info goes to it again as
  it is, and carplay gets that result; the areas stay off for the rest of
  carplay's run. Each call writes `/run/waze-on-cluster/layouts/
  carplay.session`.
- `SetCallbacks`: Cinemo gets a copy of carplay's callbacks whose
  fnInitialize, fnFinalize and fnSessionStarted also write one byte to a
  pipe carplay's main loop reads, and whose fnVideoSetViewArea (BMW leaves
  it NULL) sends the render `view <w> <h> <x> <y> <monotonic ms>` for the
  cluster's uuid. Nothing else runs on Cinemo's threads.
- From glib's main context, on carplay's main thread: each `select <seq>
  <index>` written to `layouts/request` calls `UpdateViewArea(<cluster
  uuid>, 0, index, <every other index>)` and writes `active <seq> <index>
  <result>` to `layouts/carplay.active` (`-1`: no such area declared). `0xd`
  is tried once more when the next session starts. With no session, the
  areas go to Cinemo again (carplay's last info) when what is wanted
  changes: the catalogue, the render's socket, a refusal. Cinemo calls
  fnFinalize before it sets the session's state back, so a `0xd` then is
  tried again every 250 ms, 20 times at most. carplay handing Cinemo its
  info while a session runs keeps that session's areas.
- A refusal: a session that ends within 30 s with no cluster view notice,
  twice within 2 minutes. Refused with the catalogue's layouts, the next
  sessions get the built-ins until the catalogue changes; refused with the
  built-ins, carplay's one area for the rest of its run. Nothing is retried
  in a loop.

`woc/panel`'s safe area is the whole panel on every build. With the map
alone (Edit 6) the safe area only places the car arrow, which a whole-frame
safe area puts in the frame's middle in Apple Maps, Google Maps and Waze,
where an app showing the whole cluster wants it; without Edit 6 the phone
keeps its cluster page's UI inside the safe area, which such an app shows
uncovered. `woc/map` keeps Edit 4's safe area ("Safe area" above), fitted
to the part of the map the cluster leaves visible.

**The catalogue** (`/var/opt/waze-on-cluster/layouts`, patchd's):
`woclayouts 1`, `gen <16 hex>`, lines `layout <owner>/<name> <w> <h>
<safe w> <safe h> <safe x> <safe y>`, `end`. A file missing or not whole:
the built-ins alone. Areas are ordered by the id of each one's first
layout; layouts of one geometry share an area, `woc/map`'s and
`woc/panel`'s included; at most 2000 areas (iOS connects with 2000 at the
first try), the rest left out and said.

**The session file**: `woclayoutsession 1`, `gen <the catalogue's, or
builtin>`, lines `area <index> <w> <h> <x> <y> <safe w> <safe h> <safe x>
<safe y> <id>[,<id>...]`, `end`; or `off <why>` in place of the areas.
carplay writes it (and `carplay.active`) by rename in the render's
`layouts` folder, which must be writable by carplay's user (`cia_13002`,
group `video` with the render's `hmi_5000`).

**The size of `/info`.** Cinemo's reply to `GET /info` has no size limit:
`AirPlayCopyServerInfo` (`0x7f670`) builds the dictionary, `0x7e5f0`
serialises it as a binary plist into a buffer of its own size (`0x44740`,
`malloc`) and `HTTPMessageSetBody` (`0x54b00`) keeps that buffer and its
length (`Content-Length` printed with `%zu`). The 2000 areas the phone
connects with stay the limit.

Each line on stderr (carplay's journal) starts `wocpatch: layouts:`: `on:`
with the three slots, the areas declared and for which cluster uuid, each
`UpdateViewArea` (its first three, a change of result, then every 20th),
refusals, why the layouts are off and, when no display has the plan's
geometry, each display carplay describes. `make test-preload` runs the hook
against stand-ins of carplay, Cinemo's CarPlay library (22.28.3's structs,
its session callbacks in Cinemo's order) and glib's main loop.

### Android Auto in memory

aapd's patch is planned and armed as carplay's (`inmem.js` target
`aapd`, `aapd_patch.js plan` and `overlay`), and `/usr/bin/aapd` and
`/etc/aapd.conf` stay as they ship. Its plan holds the four edits of
"Android Auto: the edits", the ready start, and the redirect of aapd's
configuration file:

```
wocplan 1
build-id 2dfb9881706bff435b05f621486e8eb8b6c55984
edit gate 998bd 83bb1c02000001 83bb1c02000002
edit selfstart-call 1d43eb e800f8ffff e840fbffff
edit selfstart-guard 1d3f53 837b3802740a837b44020f848d000000 807b4100740a837b38020f858d000000
edit screen 15b440 660fefc0ebe1662e0f1f840000000000 83f802740b660fefc0ebdc0f1f440000
edit readystart 1d3bbf 488b44240864483304252800000075074883c4185b5dc3 4889ef4883c4185b5de9630300000f1f80000000006690
redirect /etc/aapd.conf /run/aapd.conf
end 5
```

With Cinemo's Android Auto library and aapd's listener located, one more
line comes before `end`, `aa-layouts …`, the copy of aapd.conf asks for a
1920x1080 stream, and the record is v 6 ("Android Auto's cluster map
layouts" below).

**aapd.conf in memory too.** aapd reads its cluster geometry from
`/etc/aapd.conf`, which earlier releases edited in place. Boot recovery
writes, for a start it arms, a copy of aapd.conf with the geometry to
`/run/aapd.conf` (`aapd_conf.js` applied to `/etc/aapd.conf` as it is), and
the library opens that copy for each of aapd's reads of `/etc/aapd.conf`
("Redirects" above; aapd reads it with `std::ifstream`, which opens it with
`fopen`). No site in aapd is needed for it, so whatever a build does with
the path string (32 static initialisers copy it into `std::string`s in
22.39.3; 23.16.5 holds `/etc/aapd_bmw_m.conf` beside it) does not matter,
and no file of `/` is written. Only reads are redirected; aapd writes
neither file.

The plan's record also names its inputs and copies: `/etc/aapd.conf`'s
inode, size, modification time and SHA-256 (a firmware update that
replaces it leaves nothing armed), and the copy's SHA-256 (kept as
`/var/opt/waze-on-cluster/inmem-aapd.conf`). Arming writes the copy to
`/run/aapd.conf` (0644) before the env file. A density or turn-card
change plans a new copy; the edits stay the same. The env file names the
plan and copy it was armed with (`WOC_PATCH_ID`), and `patchd` reads it
from the running aapd's `/proc/<pid>/environ`: aapd runs the patch while its
memory holds the plan's bytes and it was started with the record's copy.
Disarming removes the env file only; the copy stays in `/run` until the
next head-unit start, for an aapd that still reads it.

**The receive buffer.** On iDrive 7, aapd's Cinemo Android Auto library
(`libNmeAndroidAuto.so`, build-id `523deb44…`) sets the receive buffer of
each phone connection right after `accept()` to a built-in 16384 bytes,
through `NmeSockBase::SetRecvBuffer` in libNmeBaseClasses
(`setsockopt(SO_RCVBUF, 16384)`); `TCP_BUFFER_5_GHZ` in aapd.conf does not
reach the socket. On the head unit's kernel that fixes the buffer at 32 KB,
about 16 KB of window (about 2.9 Mbit/s at 45 ms of round trip), and turns
the kernel's receive-buffer autotuning off for the connection, which
carries the phone's video and audio. The library exports `setsockopt`;
once aapd's plan is applied (a plan that redirects `/etc/aapd.conf`), the
built-in 16 KB call after accept is skipped (it returns 0, and the
connection keeps autotuning, up to `tcp_rmem`'s 6 MB); the phone's own
setting passes. A size the phone
sends later (its connection configuration, which the library sets on the
same socket the same way) reaches the socket whatever it is, 16384
included.

The library takes the first `SO_RCVBUF` of exactly 16384 on a connected
IPv4 or IPv6 TCP socket for the built-in call, so it relies on that call
coming first on each socket. It knows a socket by its inode, kept per fd
(below 4096, aapd's hard limit of open files), so a new connection on a
reused fd counts as new; an unrelated TCP socket whose first `SO_RCVBUF`
is exactly 16384 keeps autotuning too. Other sizes, other options,
listening, unconnected, UDP and `AF_UNIX` sockets, carplay, a start whose
plan was not applied and aapd's exec'd children pass unchanged. The newer
Cinemo build `945c30d1…` (iDrive 8's aapd 23.16.5) sets 65536 or more
itself; this tool does not arm iDrive 8.

**Arming.** The tool's drop-in for `aapd.service` has
`EnvironmentFile=-/run/woc-preload/aapd.env`. `aapd.service` has
`Environment=LD_PRELOAD=/usr/lib/libschedconfig.so.1`, kept first. aapd
runs as `cia_13006`, is not setuid and has no file capabilities (its
process has none: `CapEff`, `CapPrm` 0), so the loader honours the
preload. `patchd` never restarts aapd ("Android Auto: Activation").

**Activation.** Every change waits for the next head-unit start. A change
of the turn card also changes the render's crop, which it reads at its
start, so the change waits for the next head-unit start
("Android Auto: the geometry").

| On disk before the install | `activate` | Head-unit starts to get the map |
|---|---|---|
| aapd and aapd.conf as they ship | plans and arms; a change pending | 1 |
| an earlier release's patch of aapd and aapd.conf | puts both files back as they ship (our verified backups, or their shipped content from `SHIPPED`), drops the backups, plans and arms | 0: the running aapd keeps the earlier patch until its next start, which applies the plan |
| an earlier release's patch beside another tool's change in either file | nothing: a conflict, nothing armed | — |

**Boot recovery.** As for carplay, with aapd's own rules ("Boot recovery":
a crash of an armed start turns the patch off at once, `by: "recovery"`,
`why: "crash"`, and the watcher starts aapd again, stock). A patch of ours
found in aapd or aapd.conf at its boot step is put back before aapd starts
and planned there and then. A plan still to make is made at the boot step
(`waze-on-cluster-aa-boot.service`, after `runvariantp.service`, the
firmware's provider of `/run/variant/kombi`) once the cluster coding
reads, and otherwise by the watcher.

## Reversibility

Before the first edit the patcher writes the backup under a temporary name and
checks it, writes the record of the original (SHA-256, build-id and version)
to `<target>.woc-orig.json` in full by rename, and then renames the backup to
`<target>.woc-orig`: a backup never exists without its record. The
temporary files of an apply cut short go at the next first edit and at a
removal (`revert --drop-backup`). `apply`
re-checks the backup: its recorded SHA-256, a pristine build (above), and the
same build as the target (size, build-id and every site). The stock geometry
`apply` writes back (`--res stock`, `--panel mid`) is the backup's.

`revert` needs no locator to trust the backup: its SHA-256 and GNU build-id
must be the recorded ones (each when recorded). The target is the backup's
build when both have the same build-id and size, or, when either has no
build-id, the same size and at most 488 bytes apart (twice the edits'
bytes). When the locator recognises the target and the backup as the same
build, `revert` restores only the edits' regions, so another tool's change
elsewhere stays, and confirms every edit reads original. Otherwise, over
the backup's build, it writes the whole backup: that undoes a patch any
version of this tool wrote, also one whose sites the locator now refuses.
Over another build (a firmware update) it refuses; `revert --force` writes
the whole backup there too, and `revert --drop-backup` over a build whose
build-id differs from the backup's drops the backup and leaves carplay as
it is. A backup without a record (an older release's)
is written whole only when the locator reads it as the pristine build or it
has the target's size, `--force` or not.

**Without a backup to trust** (none, or one whose record does not vouch for
it), a build `SHIPPED` knows in which an edit of ours reads is rebuilt
from its own bytes: the shipped bytes of every offset any version of this
tool writes in it (`SHIPPED[...].stock`) are written over the target, and
the result is kept only when its SHA-256 is the shipped file's. Such a
build with none of our edits in it is left as it is, and reads `restorable: no`. Another
build still needs a verified backup, and so does carplay 21.27.4: its list
lacks the variant slot and three of the geometry immediates.

`status` prints `restorable: yes` when the revert would change the target,
else `no` with why, and `replaced: yes` when the target is another build
than the backup by its build-id (a car software update). Every write is an atomic rename, with the original's
mode and owner (file_mode.js); a pristine original that carplay.service's
user cannot run gets only those from `revert`, or from an `apply` that
changes nothing. After each write to the target the patcher records it in
`<target>.woc-patch.json` for boot recovery ("Boot recovery"), and a
removal drops that record with the backup.

## Rollback

Every release up to 0.9.10 knows four edits; 0.9.11–0.10.3 know Edit 5,
0.9.11–0.10.1 only with this version's URL, and none knows Edit 6. So the
revert of an earlier release that finds this version's Edit 6 in carplay
(and, before 0.9.11, its Edit 5) never fully restores the file, nor does
boot recovery up to 0.8.4. What each release does with a carplay this
version patched (`rollback_test.js` runs each one from its release tag,
and this version as the next release while its patch folder differs from
the newest release's):

| releases | boot recovery after failed starts | Remove patch, removal | activate, Patch button |
|---|---|---|---|
| 0.5.0–0.6.3 (A) | its revert: Edits 1–4 restored, Edits 5 and 6 left | the same | Edits 1–4 written, Edits 5 and 6 kept |
| 0.7.0–0.7.6 (B) | as A | as A | as A |
| 0.7.7–0.8.4 (C) | as A | as A | as A |
| 0.8.5–0.9.10 (D) | the whole trusted backup: stock | as A | as A |
| 0.9.11 (E) | stock | Edits 1–5 restored, Edit 6 left | Edits 1–5 written, Edit 6 kept |
| 0.9.12–0.10.1 (F) | stock | as E | as E |
| 0.10.2–0.10.3 (G) | stock | as E | Edits 1–4 and Edit 5 with the URL with ETA written, Edit 6 kept |
| 0.10.4–0.10.6 (H) | stock | stock | 0.10.4–0.10.5: nothing to write; 0.10.6: its safe area 476x306 written |
| 0.11.0–0.12.1 (I) | stock | stock | as this version: carplay put back to stock, the patch planned in memory |

Every release reads this version's Edit 4 as patched (138x61 mm, a safe
area inside the frame), and its activate writes its own safe area. A and B
restore the edits' bytes of a file they recognise and refuse one
they do not; C and later write the whole backup over a file they do not
recognise. No content of the patched file makes every release write the
whole backup, so older releases are kept from meeting Edits 5 and 6:

- **Before a rollback, a downgrade or a removal, this version's
  `deactivate` reverts the whole patch.** This tool requires mgu-deploy 0.7.17 or later, which runs
  it before a rollback, a downgrade, an install from another source and a
  removal. The release installed next then patches a stock carplay and
  handles its own patch fully (`rollback_test.js`: every release's boot
  recovery, Remove patch and removal end stock).
- **This version restores every release's patch.** Its boot recovery
  writes the whole trusted backup, and its revert restores Edits 1–4, Edit
  5 with either URL and Edit 6 wherever their bytes read as ours, whichever
  release wrote them (an update, one skipping versions, the same version
  again, an update cut short); one Edit 5 or Edit 6 site written and the
  other not, Edit 5's sites of different URLs, or an Edit 6 site cut short
  inside reads as partly patched, and its revert writes the whole backup.

**Left open.** No `deactivate` runs before an older release takes over
when `mgu-deploy restore <snapshot>` (the command line) points the tool at
another kept version, when mgu-deploy is rolled back below 0.7.17 on the
command line, when an older version is installed after a firmware update
before this one is set up again (mgu-deploy then records the replaced
version as deactivated without running it), and on a car still on 0.9.11
(it writes Edit 5 and requires only mgu-deploy 0.7.11). An older release
there does what the table says: boot recovery restores stock from D on and
leaves Edits 5 and 6 in A–C, Remove patch and removal leave this version's
Edits 5 and 6 in A–D and its Edit 6 in E–G, and any release from this one
on restores what is left. What is left is the URL edits alone: the shorter
log texts, the initial URL of a cluster display that CarPlay, with Edit 1
reverted, does not offer the phone, and the ShowUI URL of the cluster
stream that display would carry.

On those paths a release from 0.13.0 on reads the CarPlay patch in memory
this version left. A plan made for `KI_KOMBI_VARIANT` 7 is the plan they
make. CarPlay's plan made while the coding could not be read is one
releases before 0.14.19 would not make: its record is `v: 2`, which their
`readRecord` does not read. Android Auto's plan redirects aapd.conf, which
only this version's library applies: its record is `v: 3`, which no earlier
release reads. A release that reads no record finds no patch to arm, the
service runs as it ships, its status reads it not patched, and its
`activate` plans its own patch over the same record and plan files
(`rollback_test.js`).

**Android Auto.** Every release from 0.8.0 to 0.12.1 writes its Android
Auto patch to aapd and aapd.conf, with backups; 0.8.0–0.10.10 the
self-start guard this version reads as outdated, 0.10.11–0.12.1 this
version's. None reads the record or plan of the patch in memory. This
version's `deactivate` turns the patch off and deletes them, so the
release installed next finds both files as they ship with no backup and
patches them as it always did; its boot recovery, Remove patch and removal
end stock. That patch is another file than the plan's record describes,
so this version, installed again, arms nothing over it: its boot step and
`activate` put it back (whatever the count) and plan in memory
(`rollback_test.js`, part 7). 0.11.0 to 0.12.1 also patch carplay in
memory: each plans the app's patch and reads this version's record, and
this version reads theirs (parts 1 and 2).

## Android Auto

The same pipeline shows Android Auto's cluster view: Google Maps renders it
for the display aapd declares to the phone as Android Auto's cluster display,
and aapd sends it to the same AVB stream 15. `aapd_patch.js` plans four
edits to aapd and its ready start, and the geometry of a copy of
`/etc/aapd.conf` (`aapd_conf.js`) that aapd reads in its place, applied in
aapd's memory ("Android Auto in memory"); `patchd` runs it for the app and
the install hooks. Releases up to
0.12.1 wrote the same edits to `/usr/bin/aapd` and `/etc/aapd.conf`; this
version puts such a patch back ("Backups and undo").

### Builds and the coding

`aapd_locate.js` finds the five edit sites in each build by its code, as
each edit's "Found by" below says, in their stock or patched form, with
`carplay_locate.js`'s ELF reading: function bounds from the `.eh_frame_hdr`
search table, functions by the name strings their logging prologues load
(each string once, loaded by one function only, within 0x80 bytes of its
start), a site a dynamic relocation covers not taken. A build where a site is
not found, is found more than once or fails a check is refused with the
reason; `patchd` reports it as `not patchable: <reason>` (`Status: Not
supported — this Android Auto version` in the app; the locator's own words
go to patchd's log and `aapd-probe.txt`). A build whose ready start is not
found or does not verify is planned without it ("readystart" below): the
plan writes nothing there. Each check has a
name in `aapd_locate.js` (`CHECKS`), and `aapd_locate_test.js` shows for
each one a changed build whose outcome it alone decides. Every check
protects a site the plan writes: that the bytes there are the instruction
the edit replaces, and that the edited code is safe. The gate's kept result
must be the flag that turns the cluster display code on; the self-start's
guard must read the ready flag the phone's display setup sets and the
session end clears (`ready-flag`, `ready-subscribe`, `end-resets`,
`guard-ready`), since a request before that setup, or after the session
ended, makes aapd abort; its fields must be those the session start and
end set, and its opening test must read the object its function was
called with. No list of builds decides it: a build of
another version patches when its code has the same shape. `plan`
locates its own edited image again, and writes no plan unless every site
reads patched at the same offsets and the plan laid over the file gives
exactly that image. `aapd_patch.js probe [<file>]`
prints each site's offset, its bytes on disk and both forms, or why it is
not found, the backup's and the running copy's SHA-256 and the patch
record; Save logs includes it (`aapd-probe.txt`).

**Any build is planned** whose sites are all found and pass every check,
and counts as pristine when all its sites read stock: no list of builds
decides whether it is patched. The one site a build may lack is the ready
start's ("readystart" below). An install arms it as any other, on trial
until it ran healthy on this car ("Boot recovery"). `SHIPPED` in
`aapd_patch.js` keeps the shipped SHA-256 and bytes of aapd 22.39.3, the
build earlier releases patched in the file, for the same uses as
CarPlay's, each needing the whole file to be the shipped one; the
locator's checks decide whether a file is pristine. `probe`
prints `differs:` as CarPlay's does. `--unproven`, which earlier
releases' Patch button passed, changes nothing. `status` prints the
build-id, the version its debug source paths name, `known:` (every
edit's site found, or the first reason one is not) and `foreign:` (our
edits beside another change in either file).

What a build must have for the map, and what it may lack:

| Part | Without it | A build without it |
|---|---|---|
| gate | aapd builds no cluster display for a car coded 7 | refused |
| screen | aapd skips aapd.conf and sends an 800x480 stream of another shape | refused |
| selfstart call and guard | the stream never starts (the car never asks for it); the call without the guard lets a request reach `SetVideoFocus` before the phone's display is set up, and aapd aborts | refused |
| readystart | the map waits for a navigation status after a reconnect | planned without it (revision 2), as is one that does not verify; `onAlternateVideoReady()` itself must be there, since the guard's ready flag is the one it sets |
| aapd.conf | — | needs no site: the plan redirects its reads |

An edit's site found but changed (by another tool) is refused like one not
found; a ready start in any form it does not know is left out of the plan.

| | |
|---|---|
| package | `aapd 22.39.3+gitrAUTOINC+d5a1db18c4-r0` (MGU P18_23w44.2-1-3) |
| file | `/usr/bin/aapd`, 7 367 952 bytes |
| sha256 | `6880f54c3abba40c1368f2bf254c77bd4a169323c0d4cab8f9662a7c912dcf89` |
| build-id | `2dfb9881706bff435b05f621486e8eb8b6c55984` |
| aapd.conf sha256 | `9584c540f287bb79744e79cf973795208719ca798f13d881c4dac582656b0f16` |

The other build known, aapd 23.16.5 of ID8 (build-id
`ef291b7185f210a24d8e68855d94d44e9f32cb62`), is refused: its
`isSecondVideoEnabled()` also weighs a `SECOND_VIDEO_SCREEN_MODE` setting
and keeps the variant check in another register, and its
`AlternateDisplays` has no `onNewNavigationStatus()`. Only the screen-size
helper is found there.

aapd maps the raw `KI_KOMBI_VARIANT` through
`codingToInternal(const CodingKOMBI_HUD::eKI_KOMBI_VARIANT&, KombiVariant&)`
(`0x4f8840`): 9 → 0, 10 → 1, 1–8 and 11 → 2, 0 → 3. The gate edit admits
class 2 whole, so the plan refuses unless the car is coded `high_4_1` (7),
the coding the patch is made for, as the firmware's provider publishes it
("The cluster coding"). aapd and carplay read the value from the coding
image at an offset built into each firmware (`CodingKOMBI_HUD` is
`CodingBase(0x75a, 150)` in aapd 22.39.3 and carplay 22.28.3); other
firmware and CAFDs place the block elsewhere, so the patchers read the
provider's name instead. A coding that cannot be read is planned as 7, on
trial. `patchd` reports `ic_box_high` and `ic_box_mid` as `built in on this
cluster (…)`, `nicht_aktiv` as `not supported on this car (kombi
nicht_aktiv: no cluster display is coded)` and any other as `not supported
on this cluster (kombi <name>; the map is made for high_4_1)`, as CarPlay's
("The cluster coding").

### The edits

In aapd 22.39.3:

| Edit | Offset | Stock | Patched |
|---|---|---|---|
| gate | `0x998bd` | `83bb1c020000 01` (`cmp dword [rbx+0x21c],1`) | `…02` |
| selfstart call | `0x1d43eb` | `e800f8ffff` (`call setNaviStreamStatus`) | `e840fbffff` (`call requestStream`) |
| selfstart guard | `0x1d3f53` | `837b3802 740a 837b4402 0f848d000000` (`cmp dword [rbx+0x38],2 ; je L1 ; cmp dword [rbx+0x44],2 ; je 0x1d3ff0`) | `807b4100 740a 837b3802 0f858d000000` (`cmp byte [rbx+0x41],0 ; je L1 ; cmp dword [rbx+0x38],2 ; jne 0x1d3ff0`) |
| screen | `0x15b440` | `660fefc0 ebe1 662e0f1f840000000000` | `83f802 740b 660fefc0 ebdc 0f1f440000` |
| readystart (in memory only) | `0x1d3bbf` | `488b442408 644833042528000000 7507 4883c418 5b 5d c3` (`mov rax,[rsp+8] ; xor rax,fs:[0x28] ; jne Lfail ; add rsp,0x18 ; pop rbx ; pop rbp ; ret`) | `4889ef 4883c418 5b 5d e963030000 0f1f8000000000 6690` (`mov rdi,rbp ; add rsp,0x18 ; pop rbx ; pop rbp ; jmp requestStream ; nop ; nop`) |

- **gate.** `Application::secondVideoEnabled()` returns `featureFlag &&
  KombiVariant <= 1` (`cmp … ; setbe al`); a variant-7 car is class 2, so
  the cluster screen is off. `<= 2` admits it; class 3 (no cluster) stays
  off.
- **selfstart.** With the gate alone aapd sets up the cluster display and
  then waits for a `ProjectedModeRequestStreamCommand` the car never sends,
  as CarPlay waits for NavController. `onNewNavigationStatus()`'s shared
  tail calls `requestStream(this)` instead of `setNaviStreamStatus(this,
  status)` (the extra argument is unused), on every status but rerouting
  and active while streaming. `requestStream()` sets the stream status to
  STREAMING and calls the cluster display's
  `SetVideoFocus(PROJECTED, unsolicited)`, whose error
  `throwOnCinemoError` throws and nothing catches: aapd aborts. Cinemo
  refuses that call until the phone has set the cluster display up
  (`Unable to SetVideoFocus() without active player or correct
  configuration!`), as before a session, before the phone's display is
  ready, after the session ends or with a phone that offers no cluster
  display. Stock, the call can come only from the car's request, to which
  aapd subscribes in `onAlternateVideoReady()`. So the edit replaces
  requestStream's opening test, not streaming (`[rbx+0x38] != 2`) and the
  focus mode native (`[rbx+0x44] == 2`), with: the cluster display ready
  (`[rbx+0x41]`, which `onAlternateVideoReady()` sets and `onEndSession()`
  clears) and not streaming. Before that, it logs `Ignoring event. Already
  streaming...` and returns; the next navigation status after the display
  is ready starts the stream. The focus mode test goes, so a stream the
  phone's main-display focus change marked ERROR starts again at the next
  status. The two go together. Releases up to 0.10.10 made the focus test
  a `jmp` and kept no readiness test; the locator reads that guard as
  `outdated`, and an install replaces it with this one.
- **screen.** `loadKombiDisplayDefinition()` turns the class into the screen
  size it looks up in aapd.conf (`0x15b400`: 0 → 12.3, 1 → 10.25, else
  0.0); with 0.0 it skips aapd.conf and sends an 800x480 stream with the UI
  in its top 800x300. The fall-through's 16 bytes (10 of them padding)
  become `cmp eax,2 ; je <the 12.3 load> ; pxor xmm0,xmm0 ; jmp <return>`:
  class 2 reads 12.3, every other class as before.
- **aapd.conf.** No edit: the plan redirects aapd's reads of
  `/etc/aapd.conf` to the copy with the geometry ("Android Auto in
  memory"). Releases up to 0.12.1 edited `/etc/aapd.conf` itself; 0.13.0 to
  0.14.19 rewrote the path string in aapd's memory (an edit named
  `confpath`), which needed that string once and alone in the build.
  `overlay` reads such a plan's `confpath` as aapd reading the copy
  (`redirect: PATCHED (confpath)`).
- **readystart.** The selfstart edits start the stream on a navigation
  status that arrives while the cluster display is ready. On a later
  session in the same aapd run, the status the phone sends as it connects
  can come before the phone has set the cluster display up again: then
  requestStream ignores it, nothing starts the stream until a route does
  (a status ACTIVE), and once the route is cancelled the stream stays until
  the session ends. So `onAlternateVideoReady()`, which runs at every
  session once the phone has set the cluster display up (`OnVideoReady` of
  the second display; it sets the ready flag and subscribes to the car's
  stream commands), ends with a tail jump to `requestStream()` with its own
  `this` in place of its return. The stream is asked for there, through
  requestStream's own test (the display ready, not streaming), delivered as
  the navigation status's request is (a Qt connection from the same Cinemo
  events object to the same receiving thread). aapd's main display has the
  same rule: its `SetVideoFocus` only after that display's `OnVideoReady`. A
  status that follows finds it streaming and changes nothing. The 23 bytes
  are the function's end after the `subscribeEvents()` call; its
  stack-protector check goes, to make room for the jump. `onEndSession()`
  still clears the ready flag and the stream status, so each session starts
  its stream again. A build whose `onAlternateVideoReady()` lacks the site
  (its frame, its one call after the ready flag or that call's own `this`
  differ) is planned without it: the plan names no
  `readystart` and its record keeps `rev: 2` (`PATCH_REV`, the patch
  without it); the overlay reads it `NOT APPLIED (<reason>)`.
  A ready start whose end is neither form (a newer compiler's `sub`
  stack check, another `jne` distance, another tool's bytes), with a
  branch into it, or under a dynamic relocation is left out the same way.
  On such a build the map does not come back after the phone reconnects
  until a navigation status starts the stream (a route).

**Found by.**

- *the variant mapping* (gate and screen): `codingToInternal(const
  CodingKOMBI_HUD::eKI_KOMBI_VARIANT&, KombiVariant::Values&)`, by its own
  name string, holds one jump-table switch whose handlers store the class:
  raw 9 must store 0, 10 store 1 and 7 store 2. A switch elsewhere decoding
  to that mapping (another copy of the converter) refuses the build.
- *screen*: `loadKombiDisplayDefinition()` reads the variant through the
  coding getter and, right after, calls the one helper of this shape,
  handing it in the same preserved register the address the getter wrote:
  `mov eax,[rdi] ; test eax,eax ; je L0 ; movsd xmm0,[rip+C1] ; cmp eax,1 ;
  jne Lf`, with `C1` the double 10.25, `L0` `movsd xmm0,[rip+C0] ; jmp Lret`
  with `C0` 12.3, and `Lf` the stock fall-through (`pxor ; jmp Lret`, NOP
  padding to `L0`) or the patched one, 11 to 16 bytes. The patched bytes
  are built from the located `L0` and `Lret`, padded with GNU NOPs.
- *gate*: `initCodingProvider()` calls that same coding getter once,
  with the address of one field of its object (`lea rsi,[reg+disp] ;
  call`): the variant. `prepareCinemoConfiguration()` calls one short function holding
  `test al,al ; je +10 ; cmp dword [reg+field],1|2 ; setbe al` and keeps
  its result as a byte of its object. No other code compares the field with
  1 or 2.
- *selfstart*: `requestStream()` copies `rdi` (its `this`) into the register its opening test reads and
  opens with `cmp [this+A],2 ; je +10 ; cmp [this+B],2 ; je Ldo`, or the
  patched `cmp byte [this+F],0 ; je +10 ; cmp [this+A],2 ; jne Ldo`, or
  the outdated `... ; jmp Ldo ; nop`; before `Ldo` it logs `Ignoring
  event. Already streaming...`, after it `Request Stream Command event
  received`, calls `setNaviStreamStatus(STREAMING)` (2) and sets `B` to 1.
  `onAlternateVideoReady()` sets one byte field `F` to 1 and calls
  `subscribeEvents()`; `onEndSession()` sets `F` to 0, `A` to 0 and `B`
  to 2; the patched test must read that `F`, and in the patched form `B` is
  the field set to 1 after the call that `onEndSession()` sets to 2.
  `setNaviStreamStatus` copies its argument's value (`[rsi+X]`) into `A`.
  The gate's kept result (a byte of the Application) is tested by
  `initAlternateDisplays()`, which builds the cluster display.
  `onNewNavigationStatus()` calls `setNaviStreamStatus` (stock) or
  `requestStream` (patched) exactly once: that call. On every path to it,
  `rsi` holds `rsp+B`, its value followed through the function by
  `x86_flow.js`: set from `rsp` (`lea R,[rsp+d]`, `mov R,rsp`), copied
  between registers (`mov R2,R1`, `lea R2,[R1+d]`), moved by `add` or `sub
  R,imm`, and kept across pushes, pops and `add`/`sub rsp,imm` as `rsp`
  moves; any other write to a register, or a call for the ones a call may
  change, makes its value unknown, and paths that disagree make it unknown.
  The argument's stores and the call see the same `rsp` (the same depth
  below the function's entry) on every path. The pass follows paths into
  code outside the function a branch or a fall-through reaches (up to 2000
  instructions); a function, or code reached from it, it cannot decode, a
  branch into the middle of one of the function's instructions or out of
  the executable code, a reachable indirect jump, or a `ret` with `rsp`
  known and away from the entry depth (a push and ret) refuses the build.
  Its argument's vtable is stored at `[rsp+B]` in the 24 bytes before it,
  the UNAVAILABLE (0) status at `[rsp+B+X]` right before that tail,
  falling into it, and the
  AVAILABLE (1) status in the same slot by the one store that jumps to the
  tail; STREAMING in `requestStream()` is stored the same way.
  `setNaviStreamStatus` is the one function within 64 KiB of
  `onNewNavigationStatus()` that `requestStream()` calls after the request;
  the STREAMING, argument and field checks identify it (22.39.3 has no
  name string for it).

*readystart*: in `onAlternateVideoReady()` (by its name string), opening
`push rbp ; mov rbp,rdi ; push rbx` and `sub rsp,0x18` (the frame its end
undoes, `this` in `rbp`), its one store of the ready flag (`[rbp+F] = 1`,
as for the guard) followed by `mov rdi,rbp` and a call: the 23 bytes after
that call are the stock or the patched end, the stock `jne` landing on the
call right after them, and no branch lands on or inside them. The jump's rel32
is computed from requestStream's address (`aapd_locate.js` `ready-*`
checks).

**The coding gate stays at 7.** The gate edit admits KombiVariant class 2
whole (raw 1–8 and 11), and the screen edit gives class 2 the 12.3"
geometry this tool's 1088x480 map slot is cut from; the slot, the safe area
and the crop were measured on a `KI_KOMBI_VARIANT` 7 (`high_4_1`) cluster
only. Raw 9 and 10 (`ic_box_high`, `ic_box_mid`) are other cluster
hardware, which takes aapd's and carplay's own cluster stream at its own
geometry (carplay: IC_HIGH 1920x900, IC_MID 1920x720), and nothing places
this tool's map slot there: aapd and carplay show the map on those
clusters as they ship. The other values name other clusters again. So the
plan refuses every raw value but 7, on every build: 9 and 10 as built in,
0 as no cluster display, the rest as not supported on this cluster; a
coding that cannot be read is planned as 7.

### The geometry

aapd builds the cluster display from aapd.conf's `KOMBI_DISPLAY`: the
`DIMENSIONS` entry for the screen size (`12.3`) and the codec definition
`CODEC_SUPPORTED` names for it (`HIGH_1080P`). The stream follows
`CODEC_HEIGHT` (720 → 1280x720); the margins are `OFFSET_LEFT/TOP_TARGET_VIEWPORT`
and `HORIZONTAL/VERTICAL_MARGIN_SIZE` less them; the content insets are the
entry's `SA_*PIXELS` rectangle; the density is `REPORTED_SCREEN_DENSITY`.
`aapd_conf.js` replaces those numbers in a copy of `/etc/aapd.conf`, the
rest of the file byte for byte, and aapd reads that copy
(`/run/aapd.conf`, "Android Auto in memory"). It works on any aapd.conf that is JSON with no key twice in one
object, names exactly one codec for `12.3` in `CODEC_SUPPORTED`, and holds
each number it sets in that codec definition and the `12.3` `DIMENSIONS`
entry; another is refused with what is missing, and `patchd` reports it as
`aapd.conf not usable: <why>`. A file that already holds one of our
geometries (an earlier release's patch not put back) is refused too: its
original is unknown. The edit:

- a 1280x720 stream with the UI in its top 1280x564 (margins 0x156 at
  0,0), the map slot's 2.27:1;
- the safe area 592x432 at (336, 84): 504x368 at (286, 72) of the map
  slot at the stream's scale, the part the gauges leave clear, so the
  turn card stays there;
- the density chosen (150–400 dpi in steps of 10, 180 by default; kept in
  `/var/opt/waze-on-cluster/aa-density`). A lower one makes the phone take
  the screen for a larger one: more map, smaller text;
- `FRAME_RATE` 30, the most the cluster map is updated a second (60 as it
  ships). Android Auto's video configuration carries the frame rate as one
  of two values, `VIDEO_FPS_60` and `VIDEO_FPS_30`: Cinemo's Android Auto
  library sends 60 for a `FRAME_RATE` of 60 and 30 for any other. So the
  phone sends the cluster map at most 30 frames a second, not 60, over the
  Wi-Fi it shares with its audio. A codec definition without `FRAME_RATE`
  keeps the phone's default. Copies an earlier release made, which left
  `FRAME_RATE` as it was, read as ours, and status shows the rate (`30 fps`
  or `frame rate as shipped`) after the crop.

The decoder crops the picture to the UI (`src_crop = 1280x720:0,0,1280,564`
in `waze-on-cluster.conf`, which applies to a 1280x720 sequence only; CarPlay's
1088x480 is used whole) and scales it 0.85x into the 1088x480 map area. The
`10.25` entry and `MID_1080P` are left stock.

**The 1920x1080 stream.** A plan with an `aa-layouts` line ("Android Auto's
cluster map layouts") has the copy ask for the same UI, safe area, density
and frame rate in a 1920x1080 stream: `CODEC_WIDTH` 1920, `CODEC_HEIGHT`
1080, `HORIZONTAL_MARGIN_SIZE` 640 and `VERTICAL_MARGIN_SIZE` 516 (360 with
the card hidden), the viewport, offsets and `SA_*` as above. aapd gives the
phone the margins as the codec size less the viewport and its offset, and
the content and stable insets from the safe area less the offset, against
the viewport (`WIDTH/HEIGHT_TARGET_VIEWPORT`, `0x11c5c0` in 22.39.3), so
the phone's display is the one it gets from the 1280x720 stream: the
emulator's Android Auto 18.1 reports `dispWidth=1280, dispHeight=564,
dispLeft=0, dispTop=0, dpi=180` and the same insets for both, with
`codecWidth` 1280 or 1920. The decoder takes the map's rect from aapd's
session file (or the same rect of `src_crop` without it), so `woc/map` is
the same picture at 1088x480.

**Turn card hidden** (`/var/opt/waze-on-cluster/aa-card`). This aapd has no
setting for Android Auto's own flag to hide the card, so the UI is the whole
picture with the safe area from its top (592x672 at 336,0), where Maps pins
the card, and the crop takes the rows under it. The card's bottom edge is
about 0.62 x dpi rows down, so the cut is 156 rows up to 200 dpi, then
0.62 x dpi + 10 rounded up to even, the crop narrowed and centred to keep
1088:480 (240 dpi `4,160,1270,560`, 300 `46,196,1188,524`, 400
`116,258,1048,462`). The render reads its crop at start: `patchd` writes this
one to `/var/opt/waze-on-cluster/aa-crop.env`, which `waze-on-cluster.service`
passes as `-s src_crop=…`. A crop other than the one the running render
read at its start (its `WOC_SRC_CROP`, from `/proc/<pid>/environ`) waits,
with the copy of aapd.conf it goes with, for the next head-unit start; with
no render running, any change of the file does. Showing the card again
removes the file. A render
that restarts before that start (an update of the tool, a crash) reads the
new crop early, while the phone still draws the old geometry: the map is
cropped wrongly until the head-unit start.

### Android Auto's cluster map layouts

The cluster map's layouts (`woc/map`, `woc/panel` and those apps and tools
register in the catalogue, `/var/opt/waze-on-cluster/layouts`: `woclayouts
1`, `gen <16 hex>`, lines `layout <owner>/<name> <w> <h> <safe w> <safe h>
<safe x> <safe y>`, `end`; a file missing or not whole means the built-ins
alone) are, on Android Auto, sets of margins and insets inside one 1920x1080
cluster stream: the phone draws its UI in the stream less the margins, and
keeps its own UI (the turn card) inside the content insets. The stream's
size is fixed for a session; Cinemo's display can change the margins and
insets during it, which the phone takes without a reconnect (it redraws in
the new area, with its own loading screen for 1–5 s).

**The plan's line.** Where Cinemo's Android Auto library and aapd's
listener are located, aapd's plan holds one more line before `end`:

```
aa-layouts /var/opt/waze-on-cluster/layouts /run/waze-on-cluster/layouts /run/waze-on-cluster/view.sock 523deb44ffc333af0ee3cdd15f741548cc3bd0eb 780 438 0 0 500 234 150 54 250 1b0 0 0 500 234 6 12 1 f 10 11 1 9011c8 5 9012a0 4 5
```

The catalogue, the folder of the select request and of aapd's state, the
render's view notice socket, the library's GNU build-id, then (hex) the
stream (1920x1080), `woc/map`'s UI, safe area and crop in it (`x y w h`
each; aapd_conf.js `mapLayout`, by the density and card), and the facts
`aapd_patch.js plan` locates in `/usr/lib/cinemo/libNmeAndroidAuto.so`
(`WOC_CINEMO_AA`) and in aapd (`cinemo_aa_layouts_locate.js`), no list of
builds deciding them:

| | libNmeAndroidAuto `523deb44…` / aapd 22.39.3 |
|---|---|
| `SetCallbacks` | slot 6 of `CinemoAndroidAuto` (vtable `0x3c5608`, RTTI `17CinemoAndroidAuto`, `ICinemoAndroidAuto` at 0): of the two slots logging `[0x%p]->SetCallbacks()`, the one forwarding to `0x67100`, which refuses `Mandatory core, audio or video callbacks are missing!` and keeps its three listeners |
| `GetDisplay` | slot 18 (`0x3f8a0`), its log text |
| the display | `CinemoAndroidAutoDisplay` (vtable `0x3c3bd8`): `Release` slot 1 (`add rdi,0x10 ; jmp NmeUnknown::Release`); `SetMargins`, `SetContentInsets`, `SetStableContentInsets` slots 15, 16, 17, right after `SetVideoFocus`, each by its log text, each forwarding to a function (`0x75950`, `0x75a10`, `0x75ad0`) that takes the display's lock and returns `0xd` with `Unable to <name>() without active player or correct configuration!` |
| the cluster display | index 1: `Application::initAlternateDisplays()` calls `GetDisplay` (`[rax+0x90]`) with `mov edx,1` (`0x9a0bd`) |
| aapd's listeners | `CinemoAndroidAutoEvents` (RTTI `N4aapd5utils6cinemo23CinemoAndroidAutoEventsE`): its base at `+0x18` (vtable `0x9011c8`) has the thunk to `OnEndSession` (`0x2c5e30`) in slot 5; its base at `+0x30` (vtable `0x9012a0`) the thunks to `OnVideoReady(uint32)` (`0x2c7eb0`) in slot 4 and to `OnVideoUiConfigChange(uint32, int, const CinemoAndroidAutoInsets&, int, const CinemoAndroidAutoInsets&, int, const CinemoAndroidAutoInsets&, int, CINEMO_ANDROIDAUTO_UI_THEME)` (`0x2c8030`) in slot 5; each function by the name its logging loads, with that argument list, each thunk adjusting `this` by its base's offset |

`cinemo_aa_layouts_locate_test.js` locates both and refuses copies of them
changed where a fact is anchored; iDrive 8's library (`945c30d1…`) is
refused. Without the line (the library missing or not located, aapd's
listener not located: why in the plan's summary, `layouts`, and the
record's) the plan and the copy are as above: the 1280x720 stream and one
layout. A plan with the line is record v 6, which releases before 0.18.0
do not read: their library would refuse the line, and with it the whole
plan. The library is not one of the record's inputs: a firmware update that
replaced it but not aapd leaves a line naming the old build, which the hook
then leaves alone; the stream stays 1920x1080 with `woc/map` in it.

**The hook** (`preload/wocpatch.c`, "Android Auto's cluster map layouts").
None of the library's facts is used unless the library loaded is the build
the line names, and none of aapd's unless aapd's listeners are the vtables
the line names.

- `CinemoCreateAndroidAuto`, which the library exports: the object, of
  class `CinemoAndroidAuto` with `ICinemoAndroidAuto` at 0 and its vtable in
  the line's library, gets a copy of its vtable whose `SetCallbacks` is
  ours.
- `SetCallbacks(a, b, c)`: aapd's `CinemoAndroidAutoEvents` constructor
  calls it with its bases at `+0x10`, `+0x18` and `+0x30` (`0x2c5a35`). The
  two whose vtables are the line's core and video listeners get a copy each,
  whose `OnEndSession`, `OnVideoReady` and `OnVideoUiConfigChange` write a
  byte to a pipe the main loop reads and then call aapd's. For the cluster
  display (index 1), `OnVideoUiConfigChange` also sends the render `view
  <w> <h> <x> <y> <monotonic ms>` when the phone's margins and content
  insets become another area's. Nothing of Cinemo's is called on Cinemo's
  threads (Cinemo calls the listeners holding the display's lock, which
  is not recursive).
- On aapd's main thread (glib's default main context, which aapd's Qt
  iterates; the first callback checks it): at the cluster display's first
  `OnVideoReady` of a session, the areas are written to
  `/run/waze-on-cluster/layouts/aa.session` and the phone is taken to be at
  `woc/map`'s margins and insets, the ones aapd registered. Each `select
  <seq> <index>` written to `layouts/aa.request` calls `GetDisplay(1)`,
  then `SetMargins`, `SetContentInsets` and `SetStableContentInsets` with
  the parts that differ from the phone's (none: nothing is sent), then
  `Release`, and writes `active <seq> <index> <result>` to
  `layouts/aa.active` (`-1` no such area, `0xd` no session, `-2`
  refused). One change is in flight at a time; a request meanwhile waits
  for its answers and the latest is taken. Each session starts at
  `woc/map`, which the render is told with a view notice, and takes the
  area the render asks for once it has read the session's file (the render
  asks again at each session); a request written before is another
  session's.
- A refusal: the phone answers with other margins or insets, or not within
  3 s. The session is sent all of `woc/map`'s margins and insets once and
  takes no other area; after two such sessions the layouts are off for the
  rest of aapd's run. Nothing is retried in a loop.

The areas: `woc/map` (index 0) the line's UI and safe area, its rect for
the render the line's crop; `woc/panel` (1) the stream's top 1920x720, all
of it safe; each catalogue layout its size at (0,0) with its safe area,
sorted by id. Margins are the stream less the area, content and stable
insets the area less its safe area. Layouts with the same margins and
insets share an area. The session file is carplay.session's with a
`stream 1920 1080` line after its first line.

The phone takes each of the three requests on its own (one RESIZE each;
the emulator's Android Auto 18.1 answers each with `0x800A` within
0.01–0.25 s), so the notice waits for the answer in which both the margins
and the content insets are the area's.

Each line on stderr (aapd's journal) starts `wocpatch: aa layouts:`: the
stream and display, the object and listeners hooked, each session's areas,
each change sent and its result, refusals, and why the layouts are off.
`make test-preload` runs the hook against stand-ins of aapd (its listeners
handed as aapd hands them), Cinemo's Android Auto library (`CinemoAndroidAuto`
with its ten bases, its display, and a phone answering each change, or not,
or with other margins) and glib's main loop.

### Backups and undo

This version writes aapd and aapd.conf only to put back a patch a release up
to 0.12.1 wrote. Before its first change of each file such a release wrote
the file's backup under a temporary name, fsynced and verified it, wrote the
record (the SHA-256) in full by rename, then renamed the backup:
`/usr/bin/aapd.woc-orig` and `/etc/aapd.conf.woc-orig`, each with
`.woc-orig.json`. The record also keeps the original's mode and owner,
which the put-back gives the file (aapd at least 0755, aapd.conf at least
0644: aapd runs as `cia_13006`). A backup is trusted only when its SHA-256
is the recorded one; one without a record is not.

`revert` needs no locator. aapd is restored over a file of the backup's
build (the same size and build-id, or at most 88 bytes apart without one):
the edits' bytes only when the locator reads it and the pristine backup as
the same build at the same sites, else the whole backup.
aapd.conf is restored whole over a file that differs from the backup only in
numbers inside `KOMBI_DISPLAY`, whatever geometry wrote them. Each file is
restored on its own: one whose backup is not trusted, or that is another
build (a firmware update; `--force` writes over that), is left as it is.
Without a backup to trust, an aapd `SHIPPED` knows is rebuilt from its own
bytes (`SHIPPED[...].stock`) when an edit of ours reads in it, and the
shipped aapd.conf from its own text when its numbers are one of the geometries this
tool writes (a density and turn-card setting of its edit), the shipped value
of every number any version of this tool sets written back as it was
(`aapd_conf.js` `SHIPPED`); each is kept only when its SHA-256 is the
shipped file's. A file with nothing of ours in it, such as an aapd.conf
another tool changed, is left as it is and reads nothing to undo. Another
build still needs a verified backup.
`revert` exits non-zero unless each file ends at its original, with no
backup of ours, or another build than its backup; `--drop-backup` drops the
backups of those files only, the backup of an aapd whose build-id differs
from its backup's (a car software update) included. `status` prints
`restorable: yes` when the revert would change either file, or only its
mode, `replaced: yes` when aapd is another build than its backup by its
build-id and aapd.conf's backup, if any, is trusted and of its own build,
and `undo:` with each
file's state (`original`, `none`, `other`, `restorable` or `untrusted`).
Each file is written with its original's mode and owner (above); a file
that is exactly its original but lacks the access aapd.service's user needs
reads restorable, and its repair counts as nothing to do, so `patchd`
restarts nothing for it.

### Activation

aapd reads its plan when it starts, and the copy of aapd.conf the plan
points it at. `aapd.service` (`Type=simple`, `WatchdogSec=30`,
`User=cia_13006`) has no `Restart=` and no `OnFailure=`, and the firmware's
recmgr and crash-handler lists do not name it. So its end matters only to
recmgr, which restarts the head unit for a service it does not list, and,
for a core dump, to the crash handler. `patchd` never restarts aapd: an
aapd started while the head unit runs gets no touch or iDrive controller
input until the next head-unit start, unless its input relays are freed
first ("Input after a restart"), which the watcher does but which no car
with a phone attached has confirmed. So Patch, Remove patch, Zoom and the
turn card each wait for the next head-unit start (the app's **Restart head
unit**), `/dev/shm/waze-on-cluster/aa-pending`
marking it with what aapd runs until then (`run`: its density and turn
card, null for stock). Remove patch of a patch still waiting leaves nothing
waiting: aapd runs as it ships already. A put-back of an earlier release's
patch keeps the running aapd's file linked as `/usr/bin/aapd.woc-running`
while it runs.

The deploy tool adds `aapd` to recmgr's lists and to the crash handler's
(`crashNames`), from the next head-unit start.

### Install and removal

`patchd.js activate` and `deactivate` do CarPlay first, then Android Auto,
with the rules of the tables in "In memory" for each, and never stop or
restart either service. Android Auto's outcome never fails an install: a
car with another coding, an aapd build the locator refuses, no aapd, an
aapd.conf without what the geometry sets, or a plan that cannot be made is
reported in the hook's result (`"aa": {"status", "conflict"}`) and nothing
is armed. A patch Remove patch turned off stays off for any aapd and
aapd.conf, a firmware update's included, until the Patch button. A patch
boot recovery turned off stays off, in memory or (an earlier release's) in
the files, unless `PATCH_REV` (2 for this version's own plan of a build
without the ready start's site, which stays off) is newer than the
turned-off one or a firmware update replaced aapd or aapd.conf
(planned again, on trial); what a restore cut short left of it in the files is put back. When CarPlay's step fails, Android Auto's does not run.
`deactivate` turns the patch in memory off (record, plan and copy deleted)
and puts back an earlier release's patch left in the files.

The deploy tool SIGKILLs a hook after 120 s. A hook ends within 105 s:
every command it runs is cut to what is left, keeping 22 s to put `/` back
read-only, and Android Auto's step starts only with 40 s left. A hook that
cannot take the remount lock within 20 s changes nothing and exits
non-zero.

A removal goes ahead only when Android Auto is undone or known not to be
ours: its state is read whole first, and after its step `deactivate` reads
the status again: no record of the patch in memory may be left, and each of aapd
and aapd.conf must be at its original, have no backup of ours, or be
another build than our backup (a firmware update; left as it is, like
carplay's, and our backup dropped when the build-id tells it), and no edit
of ours may read in either; carplay's status
likewise. Either status counts only when read whole: the patcher's last
line, `end: complete`, and exit code 0. Otherwise (a state unreadable or
cut short, no time left for its step, a file still restorable or with a
backup that is not trusted, an edit of ours left) `deactivate` exits
non-zero and the tool stays with its boot recovery and whitelists.

`patchd` holds the remount lock for every write: a user's change waits
15 s for it, then gives up and writes nothing. It is busy from the moment
it accepts a change (Zoom and the turn card included), so no second change
and no head-unit restart starts meanwhile.

### Input after a restart

Touch and the iDrive controller reach aapd through the HMI's
`de.bmw.infotainment.hmi.inputrelay.InputRelayManager:v1_1`
(`InputRelayManagerInst1`, SOME/IP service 0xfcae, instance 0x0080).
aapd asks it for two relays with fixed UUIDs, `createInputRelay`
(method 0x0001): `bfc59d48-ef3d-4a2f-bb02-6c84fd2bca29` (touch and the
controller) and `23c567a0-3d4d-4751-9823-2062a8f211db` (the steering
wheel's push-to-talk). The HMI keeps a relay for as long as it runs and
answers a second create of the same UUID with `ALREADY_EXISTS` (3).
aapd 22.39.3 takes only `OK` (0), logs `Failed to create Input Relay(...)
with error: 3` and never subscribes to input; it does not destroy its
relays when it ends (a crash, SIGKILL or SIGTERM). So an aapd started
again while the HMI runs has no touch or controller input.

Before each start that follows an end of aapd (below, "Boot recovery"),
and only while `aapd.service` is inactive or failed, the watcher runs
`woc-aa-relays` (`src/aa_relays.cpp`) as the service's `User=` and
`Group=` (`systemctl show`, resolved in `/etc/passwd` and `/etc/group`:
`cia_13006`), whose vsomeip security policy allows requests to 0xfcae.
It calls `destroyInputRelay` (method 0x0002) for both UUIDs through the
unit's vsomeipd and `/etc/vsomeip`, as aapd does, and exits 0 when each
answer is `OK` (destroyed) or `NOT_FOUND` (4, no relay); without the
service within 3 s, a reply within 2 s or another answer it exits
non-zero. The UUID goes as a CommonAPI string (a big-endian byte length
counting the UTF-8 BOM and the NUL, the BOM, the UUID, a NUL); the answer
is an `InputRelayError`, a big-endian UInt32. The watcher gives it 10 s,
logs what it said (`aapd's input relays: ...`) and starts aapd whatever
came of it, once per scheduled start. It links the unit's
`libvsomeip3.so.3` through the stub of the shared renderer's
`dcsm/abi/libvsomeip3.so.3.symbols` and its vsomeip 3.1.37.1 headers
(`../cluster-render/dcsm/DCSM.md`, "Build and ABI"). The boot steps do
not run it.

## Boot recovery

The boot steps (`waze-on-cluster-boot.service`, `waze-on-cluster-aa-boot.service`)
and the watcher (`waze-on-cluster-recovery.service`) run in the deploy tool's
safe mode too (`"runsInSafeMode": true` in `component.json`; mgu-store's
deploy/README.md, "Safe mode"), which keeps every other unit of ours off
after repeated failed starts of the head unit. They restore the originals
there under the same conditions as at any other start.

On a head unit that refuses our parts ("Supported head units"), a patch of
ours (by the patch record below, or a binary of our backup's build the
record does not describe, or an aapd.conf that still differs from its
verified backup) is restored at the boot step before CarPlay or aapd
starts, whatever the counter, with the same verified restore; the log
says `head unit: ...; restoring the original carplay` and the result. Where
nothing is restorable `/` is not remounted. A head unit that runs our parts
is not touched by this.

A patch can keep the head unit from starting: the patched CarPlay crashes,
or it makes another process crash, and the head unit restarts with the
patched binary still on disk, every few seconds, with no HMI to turn the map
off. A CarPlay crash (a core dump, or a watchdog timeout) fails
`carplay.service`, so its `OnFailure=` restarts the head unit
("Activation"), and the core dump goes to crashhandler. Its `[Whitelist]` is
in `/etc/crashhandler-restartlist.conf` (the default of
`Restart/RestartListPath`, which `/etc/crashhandler.ini` does not set), a
list of its own, not recmgr's, and the firmware's has no `carplay`; the
recmgr entry and the drop-in do not prevent it; the drop-in adds SIGKILL to
the exits that count as successful, not a core dump. Another process's
failure restarts the head unit through recmgr. Boot recovery counts the
starts that fail with the patch on disk, whatever crashed, and restores the
original binary before CarPlay starts.

**How the head unit goes down.** recmgr and crashhandler ask the
NodeStateManager for a fast shutdown; it runs `var-opt-ro.service`, which
syncs and remounts `/var/opt` read-only, and the IOC then resets the SoC.
systemd stops no service: there is no SIGTERM, no `ExecStop` and no
`shutdown.target`. A switch-off takes the same path. What tells them apart
is the restart record each of recmgr and crashhandler writes when it asks
for the restart, `/var/opt/public/sin/recmgr/restartInfo.xml` and
`/var/opt/public/sin/crashhandler/restartInfo.xml`, which each deletes when
it starts at the next boot. Restart head unit asks the NodeStateManager for
a normal restart, which runs `var-opt-ro.service` and writes no restart
record; a `systemctl reboot` is an orderly systemd shutdown, which stops
every service and does not run `var-opt-ro.service`.

Android Auto has the same recovery, with a counter of its own, and the
sections below apply to aapd as to CarPlay, with `aapd.service`,
`/var/opt/waze-on-cluster/aa-boot-recovery.json`, the shutdown record
`shutdown-aapd` and the boot step `waze-on-cluster-aa-boot.service`
(`woc-recovery boot aapd`, `Before=aapd.service`). For the patch in memory
the restore turns it off as carplay's ("In memory"); for an earlier
release's patch in the files it puts back aapd and aapd.conf. A SIGKILL of aapd ends it failed with `Result=signal`,
`ExecMainCode=2`, `ExecMainStatus=9`; that is no crash, and the watcher
starts aapd again as after a crash. The shutdown record writes such an end
as `stopped`, so the boot step does not count it either. The watcher
follows aapd only on a unit that has it.

Android Auto differs in what follows an end, so that it is never left down
and a failing patch is not tried again:

- **A crash of the patched aapd turns the patch off at once**, the
  first one, on trial or proven: the watcher, where the head unit stays
  up, then starts aapd as it ships; the boot step, where the crash
  restarted the head unit (the watcher saw it, or the shutdown record says
  `failed`), before aapd starts. A failed start with no crash of aapd
  recorded counts against the thresholds below, as for CarPlay. A crash of
  the run that was up when a change waiting for the next start
  (`aa-pending`) replaced its file is not counted: the start runs the file
  on disk, and a crash of that run counts.
- **aapd is started again after every end** the watcher sees where recmgr
  loaded its entry this boot (as for CarPlay, below): a crash, a SIGKILL
  `patchd` did not send, and a clean exit of a run that started
  (`ExecMainStartTimestampMonotonic` above 0), each start after freeing
  its input relays at the HMI ("Input after a restart"), 2 s, 5 s, 15 s and 30 s
  after the first four ends in a row, then 60 s after each one, with no
  limit. A run active 60 s makes the next start 2 s again. A start that
  fails is tried again the same way.
- **The patch stays off** while its record names the restore (the plan's
  record `by: "recovery"`, or an earlier release's patch record): an
  install leaves it off, unless its patch revision (`aapd_patch.js`
  `PATCH_REV`, kept in the record as `rev`, 1 when there is none; 2 for
  this version's own plan of a build without the ready start's site) is
  newer than the removed patch's, or the plan's record no longer describes
  aapd and aapd.conf (a firmware update replaced one); Android Auto's Patch button applies it
  again. `patchd` reports the restore as `recovered` with
  `recoveredWhy`: `crash` (the patched aapd crashed) or `boot` (failed
  head-unit starts).

**What is recorded.**

- The patch record, `<target>.woc-patch.json` (`patch_record.js`), beside
  the binary: `{patched, proven, ino, size, mtime}`, written by the
  patcher after each write to the target (and by an `apply` or `revert`
  with nothing to write when the file has changed since the record was
  written, or there is none), by the watcher when a patch on trial ran
  healthy (below), by the restore below with `by: "recovery"`,
  `at`, `fails`, `why` (`crash` or `boot`) and `rev` (the removed patch's
  revision) after failed starts or a crash, or `by: "refused"` and `at` on a
  head unit that refuses our parts, and removed with the backup. It describes the target while its inode, size and
  modification time are the recorded ones. Earlier releases wrote it; for
  aapd `proven` was whether the build was its one known build, for carplay
  true only for a build on that release's list, on a car coded
  `KI_KOMBI_VARIANT` 7, whose patch had run healthy on this car; the
  record of the first patch of such a build had `proven: false` and
  `trial: true`, and a revert of a patch that ran healthy records
  `healthy: true` and, in `mapurl` and `showui`, the URLs of that patch's
  Edits 5 and 6 as this version writes them (`false` for none or another
  URL; earlier releases wrote `mapurl: true` for Edit 5's URL, the URL
  with ETA as a string, and no `showui`), and in `res` the geometry Edit 4
  advertised (pixel size, size in mm and safe area, as
  `1088x480/138x61/8x368+534+72`; `false` for the stock one; releases
  before 0.10.6 wrote none).
- `/var/opt/waze-on-cluster/boot-recovery.json`, written whole: a
  temporary file, fsync'd, renamed over it, the folder fsync'd. A write
  that fails leaves the previous state as it was. It holds:
  - `fails`: failed patched starts and crashes of the patched CarPlay since
    the last healthy one;
  - `unknown`: patched starts in a row since then that ended with no
    record;
  - `arm`: this start's record, `{boot, at, patch, crashes, ran, confirmed,
    crashKey, clean}`, written before a patched CarPlay starts; `at` is
    when (ms since the epoch), `patch` is `proven`, `unproven` or
    `unknown`, `ran` that the watcher saw CarPlay running, `confirmed`
    that a run of the patch ran the healthy window without a break,
    `crashKey` recmgr's newest crash key at the arm;
  - `prev`: the last start counted;
  - `starts`: the CarPlay starts made this boot;
  - `ended`: the last CarPlay run whose end was handled;
  - `log`: the newest 16 lines of what boot recovery did, each with the
    time, the boot and its uptime: how each armed start ended as the boot
    step read it (its shutdown mark as written, or none and whether a
    restart record of it was found; what the watcher saw) and how it was
    counted, each crash the watcher saw, a count set to 0 for a new patch,
    and each restore, each line at most 240 characters. A save that fails
    is tried once more without the log, so the log never keeps the count
    from being saved. Save logs includes the file, Android Auto's
    `aa-boot-recovery.json` and both shutdown records.
- The shutdown record, `/var/opt/waze-on-cluster/shutdown`, written by
  `shutdown_mark.sh`, run by a drop-in for `var-opt-ro.service`
  (`50-waze-on-cluster.conf`) before `/var/opt` goes read-only: `<boot id>
  running|failed|stopped` from `carplay.service`'s `ActiveState` and
  `Result` (`failed` is any `Result` other than `success`), followed by
  ` crash` when a restart record of recmgr or crashhandler is there and
  was written in this boot (its modification time, by `stat`, not before
  `/proc/stat`'s `btime` and not after now, a second of slack each way),
  ` ran` when systemd started the service in that boot
  (`ExecMainStartTimestampMonotonic` above 0), and ` up <s>`, the boot's
  system uptime. It writes nothing for a service
  `systemctl` does not answer for within 3 s, and always exits 0, so it
  never holds up the remount. `var-opt-ro.service` syncs `/var/opt` next.
- `/var/opt/waze-on-cluster/restart-requested`: the boot `patchd`'s
  `reboot` was asked in, written before the reboot runs. The Store's
  updater writes the same for its restarts to
  `/var/opt/mgu-deploy/restart-requested` (mgu-store deploy/README.md,
  "Safe mode"); boot recovery reads both.

**The boot step** (`woc-recovery boot carplay`, `waze-on-cluster-boot.service`, a
oneshot wanted by `multi-user.target`, `Before=carplay.service`, which
`late.target` starts after `multi-user.target`). It reads the state, the
previous start's shutdown record, `restart-requested`, the other service's
state, whether our backup exists, the patch record, a `stat` of the
binary and, with no shutdown record, a `stat` of the two restart records
and the boot's start time, and recmgr's newest crash key: when it arms a
start, and when it counts a start whose CarPlay ran healthy and that ended
with no record (below). It reads nothing else, and the binary only to
restore it. The step is native (Rust, `../daemon/`), `recovery.js`'s
`boot` rule for rule. A boot that needs more than counting, arming or
turning the patch in memory off it hands whole to `recovery.js boot`
before it reads anything else: a head unit that refuses our parts, a file
that lacks its user's access, our backup beside the service's files,
restart records to keep, a plan to make or adopt, or a cluster coding not
published, other than high_4_1 or other than the plan was made for. Where
`current/` holds no `woc-recovery` that runs and knows the step
(`woc-recovery --check boot`; a rollback to an earlier release keeps the
newer unit), the unit runs `recovery.js boot`.

A start counts as failed only on evidence of a crash. The evidence is the
restart record recmgr or crashhandler writes when it asks for a head-unit
restart (`restartInfo.xml`, above, deleted by each at its next start):
the shutdown mark's ` crash` says it was there at the shutdown, and with no
mark, the record itself stands in when it is still there at the next boot
step and was written in the armed boot: its modification time at or after
`at`, before this boot's `btime` and not after now, each within a second of
slack for the file system's clock. Whatever process
it names counts: a patch can take another one down. Neither crashhandler's
core dump folder (it also keeps dumps of processes on its whitelist, which
restart nothing), NodeStateManager's last shutdown reason (kept inside
NSM, reachable only over SOME/IP) nor a journal (it is volatile) serves.
The previous start, when it was armed, counts in this order:

| How it ended | `fails` | `unknown` |
|---|---|---|
| CarPlay crashed in it (seen by the watcher, or the shutdown record says `failed`) | + its crashes (at least 1) | 0 |
| otherwise, CarPlay ran healthy (60 s without a break) and, patched in memory, the start ended with no restart record and, with no shutdown record either, no crash in recmgr's table since the arm (below) | 0 | 0 |
| CarPlay never ran in it (the shutdown record says `stopped` without ` ran`, the watcher never saw it running) | kept | kept |
| Android Auto, patched in it, crashed in it | kept (counted for Android Auto) | 0 |
| a restart recmgr or crashhandler recorded (` crash`, or its record with no mark) | + 1 | 0 |
| a switch-off or an NSM restart after the healthy window (a shutdown record without ` crash` from a boot whose system uptime, `up`, is 60 s or more), or a restart the user asked for (either `restart-requested` names it, or the watcher stopped while `shutdown.target` was queued) | kept | 0 |
| no record: a power cut, a 12 V disconnect, a dealer tool, a restart whose records were lost, or a shutdown record without ` crash` from a boot shorter than the healthy window | kept, or + 1 when it is the second such start in a row | + 1, or 0 when it counted |

A start with no record is unknown, not failed: one never removes a patch.
Two in a row count one failure, so a loop that leaves no record (a reset
before `var-opt-ro.service` runs and before recmgr's record reaches the
disk, or a record the shutdown record missed) is still caught: one start
later than a loop with records for a patch on trial or unproven, two
starts later for a proven one.

**A healthy run with no record.** Many head units leave no shutdown
record when the car is switched off, and their clock at the next start can
be the build time of their software or the time kept from their last
shutdown, so neither the record nor the time off tells a switch-off from
a reset. A start whose patched CarPlay ran the healthy window therefore
clears the count unless it ended in a crash restart. A restart record
placed in that boot counts as one (the table above). With no shutdown
record, two other signs make it a start with no record: a restart record
written after the arm that the clock cannot place in that boot (ahead of
the clock or of this boot's start: a clock not yet set, or set to the time
kept from the last shutdown), or a crash in recmgr's crash table
(`recmgr_stats.db`, read with the firmware's `sqlite3` at the arm, and at
the count only for such a start) newer than its newest at the arm. Its
rows carry no time, so a crash early in the next boot, before the boot
step, counts too. A table that cannot be read at either time tells nothing. A loop resets the head unit
before its patched service has run the healthy window, or leaves a
record; a reset after a healthy minute that leaves no trace at all is not
counted, and the head unit's HMI, with the Remove patch button, is usable
in every such start.

At its start the boot step snapshots the modification times of any
restart records on disk (in case `recmgr` or `crashhandler` deletes them
while it runs). On a cold start the wall clock begins at the firmware's
build time (before 2025) and `timemanager.service`, which starts in
parallel with the boot step, sets it a few seconds into the boot; when the
step has a patch to arm and the clock reads before 2025, it polls the wall
clock up to 10 s before counting and arming, then re-reads `/proc/stat`'s
`btime` (which moves with the clock), so the restart records' times and
the arm's are read against a set clock when it is set in time.

The cost is accepted: two short boots in a row with no record (two quick
switch-offs within a minute of the start, a dealer tool's or the IOC's
resets) count one failure, which removes an unproven patch at the third
such pair, or a proven one at the fifth, with no healthy boot between.

Then, by the binary about to start:

| On disk | The step |
|---|---|
| no backup of ours, or the patch record says original | clears the counter; arms nothing |
| our patch, `fails` below the threshold | arms this start |
| our patch, `fails` at the threshold | arms this start, restores the original |
| this start's arm cannot be saved | restores the original at once |

The threshold is 3 failed starts for a patch the record does not call
proven (`proven: false`: a patch on trial, which every build is until it
ran healthy on this car) and 5 for a proven one or a
binary of the backup's build the record does not describe (`unknown`, an
older release's patch). Most failed starts are read from what the head
unit left behind, which a normal switch-off can resemble; a loop that
leaves records reaches the threshold within its first few restarts. Only
a healthy start clears the counter: a proven patch is restored after five
failed starts, or
crashes of the patched service, with no healthy start between them, the
switch-offs, restarts asked for and starts it never ran in between counting
nothing either way. A single crash restart of some BMW process within the
window never removes it. When both patches are on disk and a start fails with no crash
of either recorded, it counts for both, each against its own threshold:
nothing tells which patch made another process crash, and a loop costs the
car its HMI where a restored patch costs one press of Patch. The crash of
one counts for it alone.

**A first patch on trial.** A build patched for the first time on a car
is one no start has run there yet, and a car or build whose start path
needs more than the cars it ran on fails at every CarPlay start ("At
CarPlay start"). So every build, whatever its version, starts on trial:
its record in memory says `proven: false, trial: true` (an earlier
release's patch record said so of its file), restored after three failed
starts, until the watcher sees CarPlay run it healthy in a
clean boot: a run active 60 s without a break whose process runs the
target's own file (not a file a change waiting for the next start
replaced), in a boot armed for it with no crash of CarPlay in it and no
failed start or crash counted before it. A trial that crashed stays on
trial, even when its restore failed and a later run in the same boot stays
up. Then the
watcher writes the record `{patched: true, proven: true}`, under the
remount lock with `/` read-write only for that write, the binary
untouched; with the lock held or a remount failing it tries again a
minute later, and a stop waits for the write. When `/` stays read-write
after the write, the log says the patch is recorded proven and `/` stays
read-write until the next start; nothing is tried again. From then on the
patch is restored after five failed starts. A plan made while the coding
cannot be read is on trial too.

A patch of ours that no record describes (`unknown`: the record is missing
or another write changed the file) counts as proven at the boot step. The
next install on a head unit that runs our parts handles it as the table
in "Install-time activation" says; one it plans is on trial, since nothing shows it ran healthy, so for about the first healthy minute
after that install it is turned off after three failed starts, then the
watcher records it proven.

A record saying `proven: true` without
`trial` keeps it across later applies, as does the record of a patch
written before trials existed (0.9.4 and earlier), which only proven
builds got: a car running such a patch is restored at the threshold it
had, and an update does not lower it. Edits 4–6 are the exception: an
apply that adds Edit 5 or 6, writes Edit 5's URL over the URL with ETA, or
writes a geometry of its own other than the one that ran, to a patch that ran healthy
without them as this version writes them, or after the revert of such a
patch (a revert record whose `mapurl`, `showui` or `res` is not what this
version writes, as every earlier release wrote), is on trial, since no
healthy run with them was seen. An update from 0.10.6, which wrote another
safe area, is therefore on trial. A
revert of a proven patch records
`healthy: true`, so the next apply of that build there is proven at once;
a revert of one on trial, a restore by boot recovery, a removal (which
drops the record) or a firmware update that replaces carplay (the record
no longer describes it) leave nothing of it, and the next first patch is
on trial again.

| Loop | unproven restored before the start | proven |
|---|---|---|
| the patched service crashes at start, or another process does, with records | 4th | 6th |
| the same, every record lost | 7th | 11th |

60 s is the healthy window: past the head unit's own start-up, when its
services come up and connect, and past the start of a CarPlay or Android
Auto session of a phone already attached; a failure after it is the
watcher's to see, as a crash of its own. A healthy start is the service
running 60 s without a break, as the watcher sees it; the shutdown
record's 60 s is the boot's system uptime (`/proc/uptime`), so a
switch-off within 60 s of the head unit's start, with no restart record,
counts as a start with no record.

Before it counts anything, the step gives back the mode and owner of a
file that holds exactly its original (the verified backup, or a shipped
file `SHIPPED` knows) but lacks the access its service's user needs:
carplay or aapd not readable and executable by group and other, or
aapd.conf not readable by them. carplay runs as `cia_13002` and aapd as `cia_13006`, so a stock
carplay at `0700` fails at `status=203/EXEC` and the head unit restarts as
for a crash. Only the mode and owner change, under the remount lock, with
`/` read-write for that alone. A patch of ours that lacks them is left to
the count and the restore. With nothing wrong this is a stat per file.

A restore reads the
backup, checks it against the SHA-256 its record took when it was made (a
backup without its record only when it is a shipped file the patchers'
`SHIPPED` tables know: carplay 22.28.3 or 21.27.4, aapd 22.39.3 and its
aapd.conf), and checks that the binary is the backup's build (the same size and GNU
build-id, or, without a build-id, at most the patcher's bound of bytes
apart); then, under the remount lock, with `/` read-write only for the
write, it writes the backup whole to a fresh temporary file, sets the
original's owner and mode on it (as its record keeps them, else the
binary's, with at least 0755 for a binary and 0644 for aapd.conf) and checks
them, fsyncs it, renames it over the binary, fsyncs the folder,
writes the patch record, removes the pending marker and remounts `/`
read-only, checked. It refuses a backup that does not match its record:
CarPlay starts as it is, the refusal is logged and the next start tries
again. Over another build (a firmware update) it writes nothing and clears
the counter. aapd.conf another file than its backup, or with a backup that
does not match its record, is left while aapd is restored. A restore takes
a second or two; every remount is bounded (10 s), and the step gives up at
56 s whatever hangs (up to 10 s waiting for the wall clock to be set, up to
10 s waiting for the other boot step's restore, the two
run side by side and share the remount lock, then the restore's bound) and
exits by 66 s, after one bounded try to put `/` back read-only and
releasing the lock. CarPlay waits for the step 75 s at most
(`TimeoutStartSec`). CarPlay does
not require the step: it starts when the step has exited, failed or timed
out. The step exits 0 whatever happens, and it is in recmgr's lists, so a
timeout does not reboot the unit. Its `RequiresMountsFor=/var/opt` adds no
wait to CarPlay: `/var/opt` is mounted from fstab before `local-fs.target`,
which CarPlay is already ordered after.

After a restore the original is on disk with our backup: install-time
activation leaves the patch off while the patch record names the restore,
whatever else is left of the patch (an aapd.conf the restore did not get
to), `patchd` reports `recovered` with the count, and the app's Status row
reads `Removed — head unit kept restarting`; the Patch button applies the
patch again. A restore on a head unit that refuses our parts is recorded
`by: "refused"`, not as `recovered`, and the app says `Not supported on
this head unit` there.

**The watcher** (`waze-on-cluster-recovery.service`, after the boot step)
is native, `woc-recovery` (Rust, `../daemon/`): `recovery.js`'s watcher rule
for rule, on the same files and locks. Its boot decision for each service
as it starts (the same as the boot step's, plus a plan still to make and the
cluster coding's check) and a restore of a patch written to a file run as
`recovery.js` (`watcher-start`, `restore`), in a Node process that ends
once they are done; a patch in memory it turns off itself. Where `current/`
holds no `woc-recovery` that runs and knows the watcher (`woc-recovery
--check watch`; a rollback to an earlier release keeps the newer unit), the
unit runs `recovery.js`'s own watcher. It follows CarPlay by run
(systemd's `InvocationID`). While a
run is active it checks every second that its main PID is in `/proc` and
asks systemd every 60 s, or at once when the PID is gone; while CarPlay is
down it asks every 5 s. A run that ended `failed` (a `Result` other than
`success`) is a crash, counted once per run, also when it ended before the
watcher first looked: unless `patchd` killed that run to activate a change
(it records the run's `InvocationID` in
`/dev/shm/waze-on-cluster/carplay-killed`), or the system is stopping: a
systemd shutdown (`shutdown.target` queued or active) or an NSM shutdown
(`var-opt-ro.service` queued or running, or this boot's shutdown record
already written, since CarPlay can die in it after the record). A
run a SIGKILL ended under the drop-in ends `success` (`ExecMainCode=2`,
`ExecMainStatus=9`) and is no crash either; unless `patchd` killed it (it
starts CarPlay itself) or the system is stopping, the watcher starts CarPlay
again, as after a crash below. A run that exited by SIGTERM or with code 0
is left as it is. A run active for 60 s marks the start healthy, and
records a patch on trial proven (above). A SIGTERM
while the system stops marks a start without a crash orderly.
The crash is written to `arm` at once, before anything else, since the next
moment can be the reboot. When that write fails, the watcher restores the
patch at once, whatever the count; this boot's crashes and starts are also
kept in memory, so an unwritable state file does not lift the start limit.

Otherwise the watcher only records the crash, and the boot step restores at
the next start. Where recmgr loaded its `carplay` entry this boot (as
`patchd` decides it, or the list stands as the deploy tool's
`recmgr-seen.json` notes it in an earlier boot, whatever the clock says:
after an end recmgr did not allow, the head unit restarts anyway) and the
head unit stays up, for a patch at `fails` plus this start's crashes at the
threshold, or at this start's first crash of a patch not proven or its
second of a proven one (a crash it saw, not one read from what a restart
left; the count is then raised to its threshold, so a restore that fails
is tried again at the next start), the watcher restores the original, then
starts CarPlay with
`systemctl start carplay.service`, 5 s, 15 s and 60 s after a crash, at
most three times per head-unit start (aapd: after every end, above), only while CarPlay is down, the
system is not stopping and `patchd` does not hold the remount lock. The run
it starts is probed at the next tick. The watcher also runs the boot step's
logic at its own start, so a start whose boot step did not run or finish is
counted, and a restore it left undone is retried. The watcher keeps the
patched binary linked as `<target>.woc-running`, since CarPlay could start
between its check and the rename; the boot step, which CarPlay waits for,
links it only if a process runs it. `patchd` removes a link nothing runs. A
shared remount lock (`remount_lock.js`) keeps it and `patchd` from
remounting `/` at once; the watcher yields to `patchd`, a boot step waits up
to 10 s for it. A stop waits for a restore in progress. Recovery never
stops, kills, restarts or reboots anything; its only action on a service is
the start above.

**By hand.** Keep the phone from connecting (unplug it, or turn off its
Wi-Fi and Bluetooth) so neither phone has a session to crash in, then over
SSH run `sh /var/opt/waze-on-cluster/current/woc-patch.sh off` (CarPlay: its
next start runs as it ships) and `... woc-patch.sh aa-revert`
(Android Auto: aapd and aapd.conf) and restart the head unit. `aa-status`
shows what is on disk first. `woc-patch.sh revert` puts back a carplay an
earlier release patched in the file. Both reverts work without our backups
on carplay 22.28.3 and aapd 22.39.3, from each file's own shipped content
(above).

**After a factory reset.** The reset wipes `/var/opt/public` and
`/var/opt/personal`: the app and the Store go. The tool, its patches, its
state (`/var/opt/waze-on-cluster`), the deploy tool and the restart lists in
`/etc` stay, and nothing of the tool lives in the wiped folders, so `patchd`,
both boot steps and the watcher run as before and still restore a patch
that crash-loops. Without the app, the patches are removed by installing the
Store again (the deploy tool's installer, from a computer or a USB stick)
and then the app, whose Remove patch rows work again, or by removing the
tool in the Store, or over SSH with `woc-patch.sh` as above.

## Tests

`make test` runs them all. The binary tests take copies of the unit's files
(the repository carries no BMW binary) and are skipped without them:
`CARPLAY_BIN` (carplay 22.28.3, the SHA above), `CARPLAY_BINS` (other
carplay builds, separated by `:`), `AAPD_BIN` (aapd 22.39.3),
`AAPD_CONF` and `AAPD_BINS` (other aapd builds, separated by `:`),
`CINEMO_AA_LIB` (`/usr/lib/cinemo/libNmeAndroidAuto.so` of aapd 22.39.3's
firmware) and `CINEMO_AA_LIBS` (other builds of it, separated by `:`).
`TEST_ONLY=<part of a name>` runs only the `recovery_test.js` and
`recovery_watcher_test.js` tests it names. The tests that run the watcher as
a process run the native one, built for the host (`WOC_WATCHER`);
`recovery_watcher_test.js` runs each of its cases on both watchers and
requires the same files, starts and log from each.
