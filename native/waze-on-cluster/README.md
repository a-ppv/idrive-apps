# waze-on-cluster

The part of [Maps on cluster](../../apps/robertn_waze_cluster) that runs in
the background: it puts the CarPlay or Android Auto map on the instrument
cluster of a BMW with iDrive 7.

You don't install or use it on its own. The Store installs it with the
**Maps on cluster** app, and you control it from that app. Settings, what to
do if the map doesn't show, and how to send logs:
[Maps on cluster](../../apps/robertn_waze_cluster/README.md).

## For developers

Shows the CarPlay instrument-cluster map (Waze, Apple Maps or Google Maps),
or Android Auto's (Google Maps), on the instrument cluster of a BMW with an
iDrive 7 head unit (MGU). It runs as root tools on the head unit and is
driven from the HMI by the companion app
[robertn_waze_cluster](../../apps/robertn_waze_cluster).

Both send the cluster map only as H.264 video, with no map data, so this is
a video pipeline:

1. **Ungate the second display.** A patch of carplay, applied in its
   memory at start while `/usr/bin/carplay` stays as it ships, makes `KI_KOMBI_VARIANT` 7 resolve to a supported
   cluster variant, makes CarPlay start the cluster stream itself, and
   advertises the size the map is shown at, and asks the phone for at most
   30 frames a second, the most the map is updated, to save the Wi-Fi it
   shares with the phone's audio
   ([patch/PATCH.md](patch/PATCH.md)). Another, applied in aapd's memory
   while `/usr/bin/aapd` and `/etc/aapd.conf` stay as they ship, does the
   same for Android Auto (PATCH.md "Android Auto"). Each is applied only where it is supported,
   and each on its own.
2. **Capture.** The phone sends the stream as RTP to the stock media-bus sink,
   AVB stream `media_transport.avb_streaming.15`; the render joins it as an
   extra receiver. It also listens on a local UDP port and a FIFO, which
   other sink patches can point at.
3. **Decode.** One decode thread depacketises RTP to H.264 Annex B
   (`src/rtp_h264.*`) and decodes it with the unit's Intel Media SDK / VAAPI
   on `/dev/dri/renderD128`, through any lost packets.
4. **Draw.** Each frame goes to the shared cluster renderer,
   [cluster-render](../cluster-render), as a video layer (`src/map_feed.*`)
   on its `map` target, and on `hud` when the map is shown there.

### Install and remove

The Store installs it with the app `robertn_waze_cluster`; it requires
`cluster-render` and `mgu-deploy` (`component.json`, `"requires"`).

**Install.** The deploy tool runs `patchd.js activate` as root. On a car
coded `KI_KOMBI_VARIANT` 7 (`high_4_1`, as the firmware's
`/run/variant/kombi` names it), or whose coding cannot be read (planned as
7),
with any carplay build whose edit sites the
patcher finds and verifies, it plans the patch in memory and arms
CarPlay's next start, on trial until it has run healthy on that car (see
Boot recovery), and never stops, kills or
restarts CarPlay: the Store shows a restart pending, the app `Status:
Patched after restart`, and one head-unit start runs CarPlay with the
patch. Over an earlier release's patch of `/usr/bin/carplay` it puts the
shipped file back in the same step; the earlier patch keeps running until
CarPlay next starts, which then applies the patch in memory, so no restart
is needed for it. It then does the same for Android Auto on any aapd build
it can plan: an earlier release's patch of `/usr/bin/aapd` and `/etc/aapd.conf`
goes back as they ship, and the patch is armed in aapd's memory. Where the
sites are not found or not recognised, or another tool's change is found
beside our own edits, it leaves everything as it is, and the app's Status
says why; bytes away from the sites do not count. On a car coded
otherwise it plans nothing, drops a patch planned for another coding and
puts an earlier release's patch back as it ships. On a cluster coded 9 or
10 CarPlay and Android Auto show the map themselves, and the app says
`Built in`; on 0 (no cluster display) or any other coding the map's
geometry is not known to fit, and it says `Not supported — no cluster
display` or `Not supported — this cluster`. A car software update that
replaces CarPlay or aapd leaves them running as they ship until the next
install or Patch. A patch you turned off with Remove patch stays off across
updates, car software updates and restarts, until you press Patch
(PATCH.md "Install-time activation", "In memory").

**Remove.** In the Store, remove the app, then the tool (refused while the
app is installed). `patchd.js deactivate` turns both patches in memory
off, reverts our edits to carplay, aapd and aapd.conf where an earlier
release wrote them and drops our backups; the deploy tool then removes this
tool's services and files. The next head-unit start runs the original
CarPlay and aapd.

### Using it

The app's **Patch** and **Remove patch** buttons, for CarPlay and for
Android Auto, apply and revert the patches through the root patch daemon
`patchd`. A change takes effect when CarPlay (or aapd) next starts: `patchd`
restarts CarPlay at once only where that cannot restart the head unit
(PATCH.md "Activation"); otherwise, and for Android Auto always (an aapd
started on its own gets no touch input), the app shows **Restart head
unit**.

**Never `systemctl stop` or `restart` carplay or aapd**: CarPlay dumps core
on SIGTERM, which restarts the head unit.

**Boot recovery.** If a patch keeps the head unit restarting, the boot step
stops arming CarPlay's patch in memory (and restores the original aapd)
before CarPlay (or aapd) starts: after three failed starts for a patch not
yet proven on that car, after five for a proven one, or, where the head unit
stays up, at CarPlay's first crash in one start for a patch not yet proven,
its second for a proven one. CarPlay comes back without
the map, its Status reads `Removed — head
unit kept restarting`, and its Patch button applies the patch again
(PATCH.md "Boot recovery"). A start in which CarPlay ran a healthy minute
counts as one that ended in order, with or without a shutdown record,
unless a crash restarted the head unit; so do the Store's restarts.
Android Auto's patch is removed at the first crash of the patched aapd,
and aapd is started again after every end, so Android Auto comes back
without the cluster map; the patch stays off until
its Patch button applies it, an update brings a newer patch, or a car
software update replaces aapd or aapd.conf (then it is tried again, on
trial).

To break a loop by hand: keep the phone from connecting (unplug it, or turn
off its Wi-Fi and Bluetooth), then over SSH run
`sh /var/opt/waze-on-cluster/current/woc-patch.sh off` (CarPlay: its next
start runs stock) or `... woc-patch.sh aa-revert` (Android Auto), and restart
the head unit.

**Android Auto.** **Zoom out** and **Zoom in** change the density the phone
is told (150-400 dpi, 180 by default; lower shows more map with smaller
text), and **Hide phone's turn card** crops Google Maps' turn card off the
top of the map. Each takes effect when aapd next starts.

**When the map shows.** The map comes up in the cluster's central map slot
at the stream's first non-blank picture and stays while the phone's
cluster stream is live. When the stream ends, stays blank for `blank_ms`
(10 s) or freezes for `freeze_ms` (10 s), the slot goes back to the
cluster's own content until the next picture. The render runs from boot and
decodes whether or not the map is shown, since the phone sends a keyframe
only when its stream starts. A render that missed the start, or whose
decoder gave up, has no picture (status `Stream lost`): with CarPlay it
asks the phone for a keyframe through carplay, at once and then less and
less often while the picture stays lost, and the map returns at the next
keyframe, usually within seconds, with no reconnect (PATCH.md "Keyframe
cadence"). With Android Auto, or without the patch in memory, the map
returns when the phone reconnects. While cluster-render reports the map's target
parked, waiting or unavailable (the cluster shows other content in the slot,
the slot is locked, the HUD gives way to BMW's lists and pop-ups), or its host hides it,
one picture a second is made and none is sent; the newest goes the moment
the map is seen again, and is the first one the cluster writes (cluster-
render's `fresh_ms`) unless the cluster's target cannot wait for it (tiles
of the map a change uncovers there). With a cluster-render that does not
take `fresh_ms`, only a map its host hides counts as not seen.

**BMW's turn box.** While the map shows, BMW's CarPlay turn-by-turn box on
the cluster is hidden (cluster-render README, "Guide hold"). The app's
**Hide BMW's turn box** checkbox turns that off and on at once.

**Turn card.** The next manoeuvre (an arrow, the distance and the road),
the arrival time and the time left as an image layer over the cluster map
(`src/turn_card.h`): at the top of the map, on two lines (the default);
below the phone's position arrow and the street name it writes there,
compact (all on one line); or none. It shows and hides with the map, on
the map slot only (not while hosted, not on the HUD). The app's **Turn
card** sets where, kept in `turn_card_state_file`. Where the carplay
build allows it, CarPlay's patch asks the phone for the map alone, so the phone draws no turn card or arrival
time of its own there, and centres its car arrow in a narrow safe area
down the middle of the map, where every navigation app then puts it
(PATCH.md, Edit 4 "Safe area" and Edit 6). The arrows follow BMW's own: a
heavy white way to go, the roads not taken (a fork's other branch, the
motorway left, a roundabout's ring) grey. The text is antialiased Roboto drawn ahead of time
(`src/card_font.h`, `tools/card_font.py`; Apache License 2.0,
`LICENSES/Apache-2.0.txt`), with Latin, Greek and Cyrillic letters. A road
name in another script takes its letters from that script's pack in
`fonts/`, drawn ahead of time from Noto (`src/card_pack.h`; SIL Open Font
License 1.1, `LICENSES/OFL-1.1.txt`):

| Pack | Letters | Size |
|---|---|---|
| `card-ko.font` | Korean: KS X 1001's 2,350 Hangul syllables | 345 KB |
| `card-ja.font` | Japanese: kana and JIS X 0208's 6,355 kanji | 1.1 MB |
| `card-zh-hans.font` | Simplified Chinese: GB 2312's 6,763 hanzi | 1.1 MB |
| `card-zh-hant.font` | Traditional Chinese: Big5's 5,401 level 1 hanzi | 920 KB |
| `card-he.font` | Hebrew | 2 KB |
| `card-ar.font` | Arabic, Persian and Urdu letters | 19 KB |
| `card-th.font` | Thai | 5 KB |
| `card-ka.font`, `card-hy.font` | Georgian, Armenian | 4 KB, 6 KB |

A pack is mapped, read-only, the first time a road name has a letter of
its script, and only the parts of it drawn are read from the file; road
names in Latin, Greek and Cyrillic open none. A line's CJK letters come
from the Japanese pack where it has kana, otherwise from the first pack,
in the order of the region the last line that told one apart was in,
Simplified then Traditional Chinese then Japanese, that has them all.
Arabic letters are joined, a Hebrew or Arabic line is shown right to left
with its numbers left to right, and Thai tone marks over a vowel are
raised. Scripts that need a shaping engine (Devanagari and the other Indic
scripts, Khmer, Myanmar, Lao) are not drawn. A letter none of the fonts
has is a `?`, and a line that does not fit ends in an ellipsis.
`make build/host/turn_card_preview` writes every kind of card as one
picture, `scripts` the road names in each pack's script.

What it shows is the phone's own next manoeuvre, whatever the cluster's
central display area is set to, while the patch's hooks report it
(`guidance_socket`, `src/guidance_hook.h`): with CarPlay or Android Auto
patched in memory, `libwocpatch.so` passes on, in carplay, the iAP2 route
guidance as the phone sends it (the current list of manoeuvres, each with
its type, road, distance, side of the road and a roundabout's exit angle)
and, in aapd, the list of events it sends the navigation (ProjectedModeGuiding
0xFB35), each as one datagram to that socket, carplay's only once its
values check (PATCH.md "The phone's guidance"). The card shows the first manoeuvre: CarPlay's with the distance
to it as the phone shows it, Android Auto's with its event's distance; the
whole list is kept. CarPlay's manoeuvre types are drawn as carplay converts
them for the navigation: turns, slight and sharp turns, U-turns over the
side traffic keeps to, keep left or right, an off-ramp as an exit to its
side, a roundabout by its exit angle where traffic keeps right, the
destination ahead or on a side; a ferry, a motorway entry or a change of
motorway get the plain mark. The card follows the hook of the phone whose
guidance the navigation shows (guidingProvider names CarPlay or Android
Auto), and only then. A hook reports until its program ends or its
phone says no route is set (CarPlay's routeGuidanceState no route or
arrived, Android Auto's guidance state inactive); the log has each change of
where the card's manoeuvre comes from.

Otherwise (no hook reporting, among them a carplay whose session or route
guidance the hook does not recognise, the car's own navigation, a
navigation app that sends CarPlay no route guidance) the card shows the BMW navigation's
next manoeuvre as the cluster's route
box has it, CarPlay's guidance included (`guidance = 1`): the tool reads
GuidanceEventList (SOME/IP 0xFB1B, event 0x8002) as uid 5000, the way the
HMI does, and only reads (`src/guidance_link.h`, `src/route_box.h`). Each
of its events is a kind (a turn, a fork, a roundabout, the destination, an
empty slot) and a direction: a turn's straight on, left, slight, sharp,
right or U-turn, a fork's keep left or right, a roundabout's exit (its angle
and number), the destination's side. Distances come in metres or
kilometres. A kind not seen on a drive yet (a ferry, a motorway entry) gets
a plain mark, with the distance and road still shown, and the log names its
number once, never the road. The box empties now and then while the
navigation guides (a route's start, a recalculation); the tool also reads
whether it guides (Guidance 0xFB1A: guidanceState, event 0x8002, for BMW's
own route, and guidingProvider, event 0x8015, for CarPlay's or Android
Auto's), and while it does the card keeps an instruction with no distance
(the way out) through those spells and one with a distance for 2.5 s
(`src/guided_card.h`). The arrival time, `HH:MM` in bold, over the time
left (`12 min`, `1 h 05`) in a segment of its own after a thin divider at
the card's right end (on the compact card the time left only where the
road still fits), is the destination's as the navigation has it
(Guidance's finalDestinationInfo, event 0x8005, `src/arrival.h`). Nothing
in it says whether its hour is the car's (CarPlay's is UTC until the phone
sends its time zone), so the card checks each payload, as it comes, against
the car's own clock (KombiIF's statusShowTimeDate) plus the time left, and
keeps the outcome until the next one: within 2 min, it shows
it; off by a time zone's whole quarter hours, it shows the car's clock plus
the time left; otherwise, or while the car's clock is not known, no
segment. The log has the event's length and the 26 bytes the card reads, in
hex (not the destination's position after them), and each change of the
check's outcome. The tool loads the unit's libvsomeip3 at run time, once
the card is on, so it starts on head-unit software without vsomeip 3 too.
The cluster's central display area (CAR › Settings › Displays › Instrument
cluster) decides whether there is a route box to read: set to Off or
Assisted Driving View, the navigation gives the card no manoeuvres. The
tool reads that setting (KombiIF's statusConfigurationKombi5, event 0x8037,
`src/cluster_nav_view.h`; the log has the first payload and each change),
and while the card is on, its map shows on the cluster, the navigation
guides and the card follows the route box (no hook reports), the status
line names it:
`"turn_card_blocked":"off"` or `"assisted_driving_view"`. The view the
cluster switches to by itself while driver assistance is active is not part
of that setting, and the status line does not name it.
Without a saved choice the card is at the top over CarPlay's map and off
over Android Auto's, which draws a turn card of its own: the map is the
phone's whose guidance the navigation shows (guidingProvider), or while
none does, Android Auto's while its stream is 1280x720 or 1920x1080 and
CarPlay's alternate screen is not connected. While the app sends a
manoeuvre (its **Show an example**), the card shows the app's until the
app sends `none`, or for 12 s at most (`src/card_choice.h`): the app's own
end does not come while its page is in the background.

**Where the map shows.** The app's **Show on** sets the cluster, the HUD,
both or neither (**Off**), at once. On the HUD the frames are scaled on the
head unit to the size shown (**Size**, 30 % to 85 % of the HUD's width, or
Standard, about 57 %), moved by **Position**, the corners rounded and a
night map's background made black, which the HUD shows as nothing. With
both, the HUD gets up to half the upload budget, only what it uses. The
HUD map steps aside while BMW's HUD lists and pop-ups show (never for route guidance),
unless **Keep HUD map over BMW's pop-ups** is ticked. **Own settings for
this driver** gives the driver profile in use its own copy of these
settings.

**BMW's own route.** While BMW's navigation guides a route of its own, the
map is off on the cluster and the HUD, so they show BMW's map and route,
and it comes back where **Show on** puts it once the route ends. The tool
reads that from the navigation's Guidance service (0xFB1A): guidanceState
active (2) with no phone named in guidingProvider (`src/guided_card.h`,
`GuidedCard::bmw_route`). A CarPlay or Android Auto route the navigation
shows never sets guidanceState: the navigation keeps a state of its own
for a phone's guidance and names the phone in guidingProvider, so a
phone's route never takes the map away. The app shows **Hidden while BMW
navigation guides**. With `guidance = 0` the map stays.

**Inside another app's scene.** An app that shows a scene file on a target
with `layers` 1 can host the map there (cluster-render PROTOCOL.md
"Hosting another target"), and so can an app that draws a target with
layers only, a cluster theme on the panel for example, with no scene file
(PROTOCOL.md "Hosting from layers", cluster-render releases after 0.8.1): the map
is then drawn only in the rect it names, scaled on the head unit to that
part of the picture, under the theme's layers (the map's layer is marked
as the hosted map, so cluster-render knows it). With
`hosted_vpp_scale = 1` the GPU does that scaling instead ("Experimental:
hosted_vpp_scale and always_packed" below). The app hiding its layers,
ending the host or exiting puts the map back on its own slot, and so does
any host whose place the map cannot be drawn in (its part misses the map,
or lands smaller than 64x32), a scene's host included. An app that
shows the map nowhere on one of its pages sends its host with `shown` 0
and `hide` (PROTOCOL.md "Hosting from layers"): the map is then hidden,
nothing of it sent, while the app's layers are drawn on that target and
no other app shows the map; without `hide`, `shown` 0 puts it back on its
own slot.

### Settings

Settings are in `waze-on-cluster.conf` (documented inline), which each
install writes anew. Besides it and the command line (the Android Auto
crop, PATCH.md), the service reads only the app's saved choices
(`/var/opt/waze-on-cluster/map.state.conf` and the turn-box setting) and
the opt-in settings in `/var/opt/waze-on-cluster/features.conf`. On the
cluster the map goes on its map slot, or into a hosting app's scene or theme.

`/var/opt/waze-on-cluster/waze-on-cluster.local.conf`, which versions up to
0.10.9 read, is not read; it stays on the unit for a downgrade, and the log
names it at each start.

### Map size and upload

The map requests cluster-render's optional map updates on both the cluster
and the HUD. Older renderers ignore the hint. Set the upload budget with `upload_kb_per_s` in
`/var/opt/cluster-render/cluster-render.local.conf` (cluster-render README,
"Upload budget").

The map covers the cluster's central map area, 1088x480 on the 1920x720
panel. The patch advertises exactly that, so `tex_size` must equal it.
`src_crop` takes part of a picture of one size and scales it to `tex_size`
(Android Auto's 1280x720 stream has its map in the top 1280x564).
`map_rect` draws the map stretched into a rect of the map slot.
Set `map_updates = 0` to use the ordinary video uploads and shaders on
both displays. This leaves `pan_blocks` and `picture_fps` independent.
`target_fps` (30) caps the frame rate. `picture_fps` defaults to
30 conversions a second. Every frame is decoded, and a skipped last frame
still gets its picture when the phone goes quiet. Set it to 0 to convert
every frame. While another
app's layer on the cluster asks for upload bandwidth (cluster-render's
`others_fps`), the renderer writes the map at most at the rate it asks, 15
a second at the least, and the pictures follow; when that app hides its
content or exits, both go back to these settings. Nothing is written to
disk for it.
`always_packed = 1` sends fewer bytes for the same map ("Experimental:
hosted_vpp_scale and always_packed" below).

### Map layouts

An app that hosts the map (cluster-render PROTOCOL.md "host") can have it
at a size and safe area of its own: a **map layout**. The phone then draws
its map for that shape, not a cut-out of the 1088x480 one.

**Declaring layouts.** An installed app or tool declares its layouts in
`cluster-map-layouts.json`: an app beside its `package.json` (in its package
tree, `apps/<id>/package/`, and listed in that `package.json`'s `files`,
which is all its OAP package holds), a tool in its installed version folder
(a `files` entry of its `component.json` with `"path":
"cluster-map-layouts.json"`):

```json
{ "version": 1,
  "layouts": [{ "name": "wide", "w": 1632, "h": 720,
                "safe": { "w": 1000, "h": 560, "x": 316, "y": 80 } }] }
```

- The layout's id is `<component id>/<name>`; `name` matches
  `^[a-z0-9][a-z0-9_-]{0,31}$`. `woc/map` and `woc/panel` are the built-in
  ones, always there.
- A layout is a `w` x `h` area at (0,0) of the phone's 1920x720 cluster
  stream: `w` an even 64-1920, `h` an even 32-720. `safe` is where the phone
  keeps what matters (the car arrow, the route), in the layout's own pixels,
  inside it and at least 8x16.
- A layout that breaks a rule is refused (with the reason in `layouts` and
  Save logs); the component's other layouts are taken.

**Hosting the map in a layout.** The app sends its host with `layout`, for
example `cr.host('panel', { target: 'map', x: 144, y: 0, w: 1632, h: 720,
layout: 'my_app/wide' })`, and sends it again with another `layout` to
switch. The render serves the host's layout: one the phone's session has
at its own size, switched in place; one only the catalogue has (installed
after the phone connected) as the largest rect of its shape in the middle
of `woc/panel`, made at its size, until the next phone connection; none,
an unknown one, or the map not hosted or hidden: `woc/map`. While another
layout than `woc/map` is shown, the HUD shows the 1088x480 part of it
around its safe area's centre (or the largest part of that shape it has),
scaled as `woc/map` is, so the HUD looks the same.

**Registering at runtime.** Layouts that depend on the app's settings go
through `cluster_map_layouts.js` (shipped in this tool's folder; copy it
into the app, MPL-2.0):

```js
const layouts = require('./cluster_map_layouts.js');
layouts.register('my_app', [{ name: 'split', w: 1280, h: 720,
    safe: { w: 800, h: 560, x: 240, y: 80 } }], (err) => { ... });
layouts.clear('my_app', (err) => { ... });
```

`register` replaces the app's runtime layouts; they stay while the app is
installed (also across restarts) and go with it. A runtime layout may not
reuse a name of the app's file.

**`patch.sock` commands** (newline-delimited JSON):

- `{"cmd":"layouts"}` → `layouts-reply`: `catalogue` (`gen`, `layouts`),
  `session` (carplay's: `gen`, `declared`, `off`, `layouts`), `active`
  (`carplay.active`), `pending`, `waiting_for_connection`, `refusals`
  (`id`, `reason`), `waiting` (why owners are not being checked now) and
  `owners`.
- `{"cmd":"layout-set","owner":"<id>","layouts":[...]}` and
  `{"cmd":"layout-clear","owner":"<id>"}` → `{"ev":"layout-claim","code",
  "path"}`. The sender proves it is the owner: it creates the empty file
  `path` (in `/dev/shm/waze-on-cluster/claims`, `root:tm_oap_app`, mode
  1770) and sends `{"cmd":"layout-claimed","code"}`. patchd takes the change
  only when that file is a plain file owned by the app's uid (the `userId`
  of its registry entry; each OAP app runs as its own user), or by root for
  an installed tool, then removes it; the answer is `layout-set-reply` or
  `layout-clear-reply` with `ok` and `reason`, or `layout-claimed-reply`
  with `ok` false and `reason` when the claim does not hold. A code is good once, for 60
  s. One message is at most 64 KB.

**Which components count, and for how long.** patchd keeps its own copy of
each owner's layouts (`/var/opt/waze-on-cluster/layout-owners.json`). An
app counts as installed when its registry entry
(`/var/opt/public/oap/oap_12201/data/apps/<id>.json`) has a `userId` whose
home has `source/package.json` named `<id>`; a tool when
`/var/opt/<id>/current/component.json` has its id. A component that is
not installed keeps its layouts while the deploy tool expects it back (an
app in `state.json`'s `apps`, `held`, `inflight` or `data_stash`; a tool
with what an interrupted install leaves in its folder), so an update
never drops them. Otherwise they go once two checks at least 30 s apart
found it gone. patchd decides nothing while `/var/opt/public` is not
mounted, the registry folder is missing, the deploy tool's lock is live or
its `state.json` does not parse. It checks at its start, on changes of the
registry folder, `/var/opt` and `/var/opt/mgu-deploy` (2 s later), 30 s
after a check that could not decide or found a component gone, and every
12 minutes.

**The catalogue.** patchd compiles every kept layout into
`/var/opt/waze-on-cluster/layouts`, written only when its content changes:

```
woclayouts 1
gen <16 hex: the SHA-256 of the layout lines>
layout <id> <w> <h> <safe w> <safe h> <safe x> <safe y>
end
```

Layouts with the same size and safe area share one area of the phone's
stream. The phone takes at most 2000 areas, the two built-ins included: the
areas of the catalogue already written are kept, then the others in id
order, and the rest are refused ("the phone takes at most 2000 layouts").
The areas are listed in order of their first layout's id. With no layout
there is no file.

**Applies at next phone connection.** carplay hands the phone the catalogue
when the phone connects, never during a session. While a CarPlay session
runs without a layout of the catalogue, the status has `layouts_pending`
true and the app shows `Map layouts: Applies at next phone connection`.

**The render's side.** When carplay's preload declares view areas, the
phone's cluster stream is one 1920x720 picture and the phone draws its map
in one area of it at a time. The render then serves the active area as the
map (`src/layout_state.h`):

- `/run/waze-on-cluster/layouts/carplay.session` (carplay writes it each
  time it hands Cinemo the areas) lists the session's areas: index, rect of
  the stream, safe area and the layouts each serves. `woc/map` (1088x480 at
  0,0) is index 0 and the area the phone starts at; `woc/panel` is the whole
  1920x720.
- carplay sends `view <w> <h> <x> <y> <monotonic ms>` to the datagram socket
  `/run/waze-on-cluster/view.sock` (the render binds it, writable by
  carplay's group) the moment the phone switches areas.
- The render asks for the area of the layout it wants by writing
  `select <seq> <index>` to `/run/waze-on-cluster/layouts/request`: once at
  each session's start and on each change, never repeated.
- The decoder crops the active area in place, at the access unit the
  notice's timing picks: the first IDR within three frame intervals of the
  notice, else the first frame arriving a frame interval after it. No
  decoder restart and no keyframe request.
- `woc/map` goes out exactly as without layouts: 1088x480, the map's layer
  and upload. Any other layout goes out at its own size, in a layer of that
  size: in the rect of the app hosting the map, or fitted in the map slot.

On Android Auto (aapd's plan with an `aa-layouts` line, PATCH.md
"Android Auto's cluster map layouts") the phone's cluster stream is one
1920x1080 picture, each layout a set of margins and insets in it:

- `/run/waze-on-cluster/layouts/aa.session` (aapd writes it at each
  session's start) has the same lines after `stream 1920 1080`. `woc/map`'s
  rect is the part of the phone's 1280x564 (or, with the turn card hidden,
  1280x720) UI the map is cut from, made at 1088x480 as from the 1280x720
  stream; the panel is the stream's top 1920x720.
- aapd sends the same view notice when the phone answers a change with
  the area's margins and insets; the render tells aapd's notices from
  carplay's by their sender (aapd's user, `cia_13006`).
- The render asks with `select <seq> <index>` in
  `/run/waze-on-cluster/layouts/aa.request`, once at each session's start
  (aapd starts each session at `woc/map` and tells the render so) and on
  each change. A notice that comes after a session's file was written but
  before the render read it counts for that session.
- Without `aa.session` (aapd's hook off, or before its first session) a
  1920x1080 stream is still served as `woc/map`, at `src_crop`'s rect.

CarPlay's and Android Auto's layouts are kept apart: each picture takes the
layout of the projection whose stream is its sequence's size (1920x720 or
1920x1080); a stream of another size (1088x480, 1280x720) is decoded as it
always was.

The control socket's `{"cmd":"layout","id":"woc/panel"}` asks for a layout
over the host's until the next `layout` command (an empty `id` gives it
back), for tests and diagnostics. Without a session that declares areas
(an older preload, or none declared) nothing of this runs and the stream is
decoded as it always was.

`probe.txt` has a `layouts:` line (CarPlay's) and an `aa layouts:` line
(Android Auto's): the session's table, the wanted layout
and the area asked for, the active one and what is made of it, the last
notice, and how the last switch was timed (at an IDR, or at a frame's
arrival, and how long after the notice). Save logs adds the catalogue
(`layouts-catalogue.txt`), carplay's session and last switch
(`layouts-carplay.session`, `layouts-carplay.active`), aapd's
(`layouts-aa.session`, `layouts-aa.active`), and in
`patchd-logs.json` the refused layouts and the last runtime registration's
outcome.

**Example.** `examples/cluster-layouts-demo/` is a tool that declares two
layouts, registers a third at runtime and hosts the map in each in turn
(its `demo.js`).

### Experimental: hosted_vpp_scale and always_packed

Two settings for a head unit that is short of CPU or of upload to the
cluster, for example while an app hosts the map in its own scene. Both are
0 (off) by default, and with 0 nothing changes.

| Key | What it does | When it helps | Cost |
|---|---|---|---|
| `hosted_vpp_scale` | While an app hosts the map and the HUD map is off, the decoder's VPP crops the host's part of each picture and scales it to the size shown, on the GPU. The CPU then copies and packs only that part and scales nothing. | A hosted map: the CPU neither copies the whole 1088x480 frame nor scales it. | VPP's scaling looks a little different from the CPU's. |
| `always_packed` | Every update of the cluster's map, in its own slot or hosted, goes as packed 4x4 colour blocks, never the exact picture. Only the blocks that changed are sent, at most 64 rects an update. The whole packed picture goes once when the map's layer starts (a new stream, a new size, a host moving it). A still map sends nothing. The HUD map is not affected. | Little upload to spare: about a third of the exact bytes, or less, for the same change. | A slightly softer picture: thin lines and small text show the 4x4 blocks. |

They can be used alone or together; with both, the GPU-made part is packed.

**Turning them on.** Add the lines to `/var/opt/waze-on-cluster/features.conf`,
which updates keep and earlier versions do not read:

```
hosted_vpp_scale = 1
always_packed = 1
```

They take effect when waze-on-cluster next starts (the next head-unit
start). A restart of the service applies them at once, but the map stays
blank until the phone connects again.

patchd moves any it finds in `waze-on-cluster.local.conf` to
`features.conf`, so a downgrade never meets them there.

**What they need.**
- Both: a waze-on-cluster whose `waze-on-cluster.conf` has the key. An older
  one does not read `features.conf` and sends the map as with 0.
- `hosted_vpp_scale`: only acts while an app hosts the map (cluster-render
  PROTOCOL.md "Hosting another target") and the HUD map is off. Otherwise
  the map goes as with 0.
- `always_packed`: a cluster-render whose hello has `always_packed`
  (PROTOCOL.md), `pan_blocks = 1`, and a map (or host's part) whose width
  and height are multiples of 4. waze-on-cluster reads the hello at every
  connection, so a cluster-render updated later is picked up when it
  reconnects.

**Checking they work.** In the log ("Logs" below):
- `decoder: VPP makes the output's WxH at X,Y as WxH (hosted_vpp_scale)`:
  the GPU makes the host's part.
- `render: map layer on ... every update packed (always_packed)`: the map is
  packed.

If one cannot be used, the log says why once, and the map goes as with 0:
- `decoder: VPP cannot make ...`: the part is an odd size, outside the
  frame, more than 8 times smaller than its rect, or VPP failed. That
  stream's pictures are scaled on the CPU.
- `render: always_packed: the map's WxH not packed, ...`: the size is not
  a multiple of 4, or cluster-render does not take it.

**Side effects of `hosted_vpp_scale`.**
- The freeze watch and the minute's tally judge a blank or frozen picture
  by the part shown, not the whole frame.
- A host moving the map, the map going back to its own slot when the host
  drops it, and the HUD map turning on all show the map from the phone's
  next frame.

**Apps that host the map** can turn these on for their users by writing the
lines into `features.conf`, never over a value the owner set. Remove the
lines when the app is removed.

Not yet measured on a car: the unit's VPP with a part, the packed picture
and the CPU and GPU cost. `waze-on-cluster.conf` has the details for each
key.

### Logs

For a report, use the app's **Logs** page (Maps on cluster README, "Logs
and reporting a problem"), or run as root on the unit
`sh /var/opt/waze-on-cluster/current/collect-logs.sh [-o <folder>]`: it
writes `woc-logs-<UTC date and time>.tar.gz` into the folder (`/tmp` by
default) and prints its path. The archive holds both tools' logs, the kept
journal, the samples of each second (`samples.log`), patchd's CarPlay, DLT
and audio lines and the DLT capture's own log (`patchd-logs.json`), the
status files, the patchers' state and the head unit's restart records.
`kombi-net.txt` shows the head unit's link to the cluster (KOMBI), whose
display service the map needs, as it is when you press Save logs:
strongSwan's IPsec associations (`ipsec statusall`) and journal, the
kernel's IPsec counters, the head unit's sockets to the cluster, vsomeipd's
lines about services coming and going, and a ping of the cluster. Each
command only reads and is stopped after 5 s; SPIs, long hex runs and hex
dumps are left out. The cluster's fault codes are not read.
`incidents.txt` lists the tools' `INCIDENT` lines (each time the map was
lost), the boots and the time of the export, oldest first. Every file is
scrubbed before it goes in: VINs, MAC addresses, IP addresses outside the
car's own networks, Wi-Fi network names, phone and device names, keys and
tokens are replaced by tags (one address keeps one tag within an archive).
The coding image, core dumps and the deploy tool's tokens, credentials and
sources are left out.

- The render's log: `/var/opt/waze-on-cluster/log/waze-on-cluster.log`
  (and `.log.1`), in UTC.
- Its status, once a second: `/run/waze-on-cluster/status.json` (what the
  app shows) and `probe.txt` (the sources, the decoder, losses, timing).
- The journal service keeps in RAM, in `/run/waze-on-cluster-journal/`
  (10 files of 384 KiB), the tools' journal, the lines of carplay, aapd,
  recmgr and the crash handler, systemd's lines about any unit that starts,
  stops, is killed or fails, and the kernel's, without the high-volume
  lines that explain nothing (the firewall's blocked packets, Wi-Fi scans,
  audit records) and with a short summary of each boot's kernel log. Every
  30 s it adds a load line: the load averages, MemAvailable, the processes
  in D state and the 5 processes that used the most CPU.
- It writes the newest of those lines to `/var/opt/waze-on-cluster/journal/`
  only when they are worth keeping across a restart: shortly after a
  failure (an `INCIDENT` line, a crash or failure of carplay, aapd or one
  of the tools, a segfault or out-of-memory kill, a boot recovery step, a
  patch removed) and a minute later, and at each head-unit shutdown. Each
  write is one file `journal-<UTC>-<reason>.log` of at most 256 KiB: the
  last 10 minutes not written yet, lines that repeat with other numbers
  kept only 3 times. It keeps 16 files, 2 MiB at most, and removes the
  oldest of a shutdown before the oldest of a failure.
- The journal keeper samples once a second, in RAM only
  (`/run/waze-on-cluster-journal/samples.log` and its rotations: 6 files
  of 512 KiB, 3 MiB: the last hour or so), never
  on the eMMC. Each line has the second's counts: the cluster stream's RTP
  bytes, packets and frames, its largest frame, the oldest packet's wait
  in the render's queue and its lost, unparseable and dropped packets
  (`rtp=bytes/packets/frames max= wait= lost= bad= drop=`) and the
  pictures given to the cluster's and the HUD's layers (`pic=`), then
  cluster-render's upload (`up=bytes/frames holds=`), each group with the
  ms its writer's counts span (`over=`: two of its seconds read in one show
  as about 2000); each P2P interface's and wlan1's
  received and sent bytes, and errors (`e`) and drops (`d`) when there are
  any (`net=`); and the CPU time and run-queue wait in ms of carplay, aapd,
  the AVB stream handler, the ALSA routing adapter and the tool's own
  processes, by name and PID, then of each of their threads that ran or
  waited 0.1 ms or more (`cpu=name/pid:cpu/wait[tid:cpu/wait …]`, from
  `schedstat`; `?` when its threads cannot be read). Lines with
  `#` say what changed: a process found or gone (a new PID is a restart),
  a thread's name and scheduling policy and priority, an interface that
  appears or goes and its carrier changes, the interface CarPlay's and
  Android Auto's connections use, the CarPlay Wi-Fi band and frequency
  patchd reads, the map's state, host and HUD, and each source that cannot
  be read, with why. Processes are looked for every 10 s.
- While a wireless CarPlay or Android Auto session runs, patchd keeps the
  DLT daemon's tracing on, which the daemon needs to take a reader, and
  raises to INFO only the Cinemo contexts of the app in session (CarPlay's
  `ACP` or Android Auto's `AAPD`, checked by the app's description, the
  contexts by theirs); the default log level and every other context stay
  as they are. A session runs while carplay or aapd holds an established
  connection to another device whose address is on a P2P interface that is
  up, or on the bridge the P2P groups are in while one of its P2P ports is
  up and receives 128 B/s or more (as the Wi-Fi band keeps a session). A
  restart of carplay or aapd is a new session: its contexts are raised
  again. 25 s after the session ends, or when patchd stops, the
  contexts and then the tracing mode go back as they were; one the daemon
  will not take back is tried again, and the mode goes back regardless.
  The follow is refused, with its reason in patchd's log, while another
  DLT reader is open or the daemon's record of this lifecycle holds 400
  lines, keeping room for **Start capture**; it is tried again at the next
  session. Of the DLT lines of those two apps, Cinemo's CarPlay receiver's
  and its audio output's lines about glitches, underruns, lost, late and
  concealed packets and retransmissions, which Android Auto's player
  shares, are kept in RAM (the newest 600) and go to Save logs as `audio`
  in `patchd-logs.json`, with the daemon's time and the message's
  timestamp. Tracing on writes nothing to the eMMC: the head unit's
  `dlt.conf` sets no offline trace or log storage.
- **Save logs** keeps at most 5 archives in `/var/opt/waze-on-cluster/saved`.
  The Logs page serves them to a phone on the car's Wi-Fi hotspot, at the
  address it shows, while the page is open and for 15 minutes after a save.

### Processes

Each Node process costs the head unit tens of MB of RAM, so the tool runs
as few as it safely can, and native code where it can:

| Service | Runs | As |
|---|---|---|
| `waze-on-cluster` | the render (C++) | `hmi_5000` |
| `waze-on-cluster-patchd` | the patches and settings (`patchd.js`) and the DLT capture (`dlt_capture.js`) | root |
| `waze-on-cluster-recovery` | boot recovery's watcher (`woc-recovery`, Rust; `recovery.js` for each start's boot decision) | root |
| `waze-on-cluster-journal` | the journal keeper and the samples (`woc-journal`, Rust), from 10 s after boot | dynamic user |
| `waze-on-cluster-logs`, `-logs-fw` | Save logs, only while the Logs page needs them | dynamic user, root |

The DLT capture runs inside patchd: both run as root, and a failure of the
capture restarts the capture, not patchd. Boot recovery stays a process of
its own, so a hang, crash or out-of-memory in any other part can never
delay or stop it from recording a crash and turning a patch off. The journal
keeper stays unprivileged, so it never runs as root. A downgrade lays a
`waze-on-cluster-capture.service` that runs the capture on its own; while
that unit is installed or runs, it serves the capture and patchd doesn't.
The capture's own log is in Save logs' `patchd-logs.json` (`capture`).

### The patches

`patch/carplay_patch.js` and `patch/aapd_patch.js` (Node 8, no
dependencies) find their edit sites in the build and check them.
Their edits go into a plan that `preload/wocpatch.c` (`libwocpatch.so`,
preloaded into carplay or aapd) applies in memory; aapd's reads of
`/etc/aapd.conf` open a copy of it with the cluster geometry, in `/run`,
which needs no site in aapd. Android Auto needs the four sites that turn
the cluster display on, size it and start the map; a build where the
place the map is asked for again as the phone reconnects is missing or in
a form the patch does not know is patched without it. Neither file on `/` is
written but to put back a patch an earlier release wrote, from verified
backups, by atomic rename. The install patches any build whose sites are
all found and verify, on trial until it has run healthy on that car; no
list of builds decides it. Edits and sites:
[patch/PATCH.md](patch/PATCH.md).

`woc-patch.sh` (in `/var/opt/waze-on-cluster/current/`) is the shell path,
for reading the patches' state and undoing them without the app:

| Command | |
|---|---|
| `status`, `aa-status` | what is on disk |
| `probe` | where the edit sites are in a carplay binary and whether it is patchable, without writing |
| `aa-probe [<file>]` | the same for aapd (`/usr/bin/aapd` by default) |
| `verify` | whether carplay's patch is complete |
| `off`, `aa-off` | turns carplay's or Android Auto's patch in memory off: the next start runs stock |
| `revert [--force]` | restores the original carplay where an earlier release patched the file; `--force` over another build (a firmware update) |
| `aa-revert [--force]` | restores the original aapd and aapd.conf where an earlier release patched them |

It remounts `/` read-write only for the write.

### Building and testing

```sh
make test                         # host tests
make test-preload                 # libwocpatch.so against a test program, with the unit's toolchain in Docker
make test-x86                     # the C++ tests with the unit's toolchain in Docker (SSE2 paths)
make target                       # build/target/waze-on-cluster and woc-aa-relays in Docker, imports checked
make test-firmware ROOTFS=<dir>   # DLT capture against the unit's own dlt-daemon in Docker
make test-msdk-sw MFXSW=<dir>     # the decoder's layouts against the unit's software Media SDK in Docker
```

`test-msdk-sw` takes `MFXSW`, a folder with the unit's `libmfxsw64.so` and
the `libva.so.1` it needs (links to them do), and decodes
`test/data/layout_1920x720.h264` (ffmpeg's `testsrc2`, one SPS and one
keyframe) with layouts switched in place; each 1:1 layout's pictures must
equal that part of the whole picture byte for byte.

`CR` names cluster-render's tree, `../cluster-render` by default; it also
gives the log, the config, the unit's ABI tools and the build image. The
target builds in Ubuntu 18.04 (gcc 7.5, glibc 2.27) against link-only stubs
of the unit's libmfx, libva, libva-drm and IAS AVB bridge
(`abi/*.symbols`).

The repository carries no BMW binary. The patch tests take copies of the
unit's files: `CARPLAY_BIN` (carplay 22.28.3), `CARPLAY_BINS` (other
carplay builds, separated by `:`), `AAPD_BIN` (aapd 22.39.3),
`AAPD_CONF` and `AAPD_BINS` (other aapd builds, separated by `:`),
`CINEMO_AA_LIB` and `CINEMO_AA_LIBS` (Cinemo's Android Auto library); tests
that need one are skipped without it. `test-firmware` takes `ROOTFS`, an
extracted root file system of the unit.

### License

GPL-3.0-or-later (`LICENSE`); `js/cluster_map_layouts.js` and
`examples/cluster-layouts-demo/` are MPL-2.0 (`LICENSES/MPL-2.0.txt`), so
apps may copy them. `abi/include/mfx/` is a subset of the Intel
Media SDK headers under the MIT license (`abi/include/mfx/LICENSE`).
Third-party files keep their own licenses.
