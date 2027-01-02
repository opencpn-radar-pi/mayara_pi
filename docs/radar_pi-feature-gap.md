# Feature gap: radar_pi → mayara_pi

What [radar_pi](https://github.com/opencpn-radar-pi/radar_pi) does that mayara_pi
does not. Baseline radar_pi as of 2026-08-04, re-checked 2026-09-08: the only
radar_pi commits since are Navico receiver work (HALO 24's 32-byte status
report, offering only the controls the radar reports), which is
mayara-server's side of the line.

Compiled from radar_pi's `PersistentSettings` (`include/radar_pi.h`), its
`ControlType.inc`, and its canvas/overlay code, checked against mayara_pi's
source.

The two plugins split the work differently, so a feature missing here is not
automatically a feature to build here — mayara-server owns radar I/O, target
tracking, trails and guard-zone detection. Gaps below are the ones that really
do belong in the plugin; see [Not gaps](#not-gaps-despite-appearances) for the
ones that only look like gaps.

## PPI display and interaction

| Feature | radar_pi | mayara_pi |
|---|---|---|
| **EBL / VRM** | 2 bearing lines + 2 range rings per orientation, set by clicking the PPI, persisted | `m_ebl_on` was an unused placeholder with an icon |
| **Off-center / "Look Around"** | drag the PPI to pan; `CT_CENTER_VIEW` resets | wheel zoom only, always centred |
| **Cursor readout** | range/bearing under the pointer | the PPI's own pointer only; see [Chart cursor](#chart-cursor) for the chart's |
| **Guard-zone rendering** | drawn on PPI and optionally the overlay; shading / outline / both, transparency | zones could be *edited* (`ControlsPanel::AddZone`) but were never drawn |
| **Extreme-range ring** | red ring at max range + centre marker | — |
| **Refresh rate** | `CT_REFRESHRATE` control | hardcoded 200 ms timer |
| **Reverse zoom** | user option | — |
| **Menu auto-hide** | off / 10 s / 30 s | — |

Every row above is addressed by the "PPI display improvements" change; the table
is left as written so it still reads as the record of what was missing. The
sections below are the open work.

## Chart cursor

radar_pi does three things with OpenCPN's cursor callback and mouse hook that
the table above glossed over as "cursor readout", and all three were missing
until 2026-09-08. Built and checked against the host, not yet against a live
radar: the acquire and delete requests below are the same client calls the
PPI's own double-click makes, but nobody has yet watched a target appear from
a chart click.

- **Chart pointer on the PPI** — done. Every picture draws the chart pointer
  as a cyan cross at its range and bearing from that radar, with the same
  bottom-left readout chip the picture's own pointer gets (the picture's own
  pointer wins the chip while it is over the picture). So a contact seen on
  the chart can be found among the echoes without measuring. Needs a heading,
  like every true-referenced layer.
- **Chart click marker** — done. A left click on the chart leaves a marker on
  every picture, in the picture's text colour, until the next click. radar_pi
  does the same with its white "mouse" cursor.
- **ARPA from the chart** — done. "Acquire Mayara radar target" and "Delete
  Mayara radar target" on the canvas context menu act at the right-clicked
  spot, on the radars that canvas overlays; "Delete all Mayara radar targets"
  drops every target those radars hold, wherever the click was. Acquire goes
  to the shortest-ranged *transmitting* overlay radar that reaches the point
  (the nested inner one sees it better), else the longest transmitting one;
  a radar in standby tracks nothing, so it is never picked and never woken
  for this. Each candidate measures the point from its own position, since
  without an OpenCPN fix the radars run on what their own spokes say. Delete
  drops the target nearest the click within the same 12 px reach the PPI's
  own double-click uses, across all the canvas's radars. The entries are
  hidden, not greyed, whenever they could do nothing: no transmitting radar
  on that canvas, no pointer position yet, no targets.

The plugin declared `WANTS_CURSOR_LATLON` from the first scaffold without ever
overriding the callback; it now also declares `WANTS_MOUSE_EVENTS` for the
click and right-click positions, never claiming the event.

## Keyboard

radar_pi had no keys of its own; the request was moved here as #178. mayara_pi
now has the keys of mayara-server's web GUI on the radar picture: arrows move
a cursor that stays put on the ground, Enter or Space acquires the echo under
it, Delete drops the target there, M adjusts VRM/EBL 1 and 2 with the arrows,
+ / - and Page Up / Down change range, Shift + arrows and Home pan and recentre
the picture, I / O zoom it, and ? lists the keys.

OpenCPN uses the arrows, + and - for the chart, so the picture takes keys only
after it is clicked and gives them up as soon as anything else in OpenCPN has
the focus, such as the chart after a click. Keys it has no use for are left
alone. There is no `KeyboardEventHook`: the chart's keys never reach the
plugin.

Sliders and guard zones have keys too: opening the controls gives the first
slider the arrow keys, with Enter to keep the value and Escape to put the old
one back; editing a guard zone lets the arrows move its start or end corner,
Space change corner, Enter save and Escape cancel.

## Alarms

**Guard-zone bogey alarm.** The plugin subscribes to
`notifications.radar.<key>.guardZone.<n>` and raises an OpenCPN notification
for each new one, which is where the operator already looks for alerts. The
server fires a fresh delta per target, not just on the zone's first bogey, so
a second vessel entering an already-alarming zone is announced too — the
plugin used to dedupe purely on the zone's inactive → active edge and
swallow every target after the first; it now tracks the message last shown
per (radar, zone) and notifies again whenever that changes.

**Audible alarm.** OpenCPN's own notification icon proved too easy to miss in
practice — it carries no sound of its own, and nothing else in a
chartplotter's usual layout draws the eye to it, exactly the case this
document flagged as worth an audible alarm "if its behaviour proves too
quiet". `data/alarm.wav` is radar_pi's own guard-zone alarm sound, carried
over as-is (people already know that voice), played once per newly-raised
alarm alongside the OpenCPN notification. A bell lozenge under
Power/Orientation on every picture — same idea and the same colours as the
web GUI's speaker lozenge, hand-drawn as a bell rather than a speaker — mutes
it with one click; a "Play a sound" checkbox in Display settings does the
same. Both toggle one plugin-wide setting, not per radar, matching the web
GUI (which only ever shows one). An alarm already standing when OpenCPN
starts, or when the client reconnects, is seeded silently rather than
announced as freshly raised.

Still missing next to radar_pi: a blob-count threshold and a re-warn timeout.
The threshold turned out to already live server-side — a target only alarms
once "promoted" (confirmed across several sweeps), not on first acquisition —
and the re-warn timeout stopped looking necessary once per-target
notification was fixed, so it stays unbuilt until proven otherwise.

Confirmed against a live HALO A: the server publishes the delta on its own
stream (`:6502`) and it also reaches the upstream Signal K server (`:3000`).
mayara-server did not relay these to its own stream clients at first; that was
fixed server-side once the two endpoints were compared.

## Chart overlay

- **Per-canvas overlay** (`CT_OVERLAY_CANVAS`) — done, and further than
  radar_pi takes it: the canvas context menu picks *which* radar that canvas
  overlays (None / each radar by name / All), so two charts can carry one radar
  each, the same one, or both nested. The View toggle still acts on every
  canvas, since a panel button has no canvas of its own.
- **Nest the second radar** — done. Off by default, but picking "All" for a
  canvas turns it on, since that is the ask for it; switching it off again is
  the operator's call. With a canvas set to "All", the second radar is held at
  the settable range nearest a quarter of the first's, so the inner picture
  stays worth looking at. Each radar is drawn
  as an annulus from the next-shorter radar's range out to its own, so the
  shorter radar owns the inner circle outright rather than blending with the
  longer one there.
- **Which radar a PPI window shows** — one at a time by default: the radar
  chosen in the selector at the top of its controls, remembered per window by
  radar id. The View section's "All radars" puts every radar the window hosts
  side by side instead, also remembered per window. A server with several radars (a dual-range Furuno
  counts as two) used to fill the window with a grid of all of them, with no
  way to choose.
- **Range Auto** — done, per radar rather than per canvas or a single global
  toggle: a plain "Auto" button next to Range in the controls, shown only
  while that radar is actually on some canvas's overlay, drives it to the
  shortest range that still covers the canvas. This is what radar_pi's own
  range control gets for free from its `RCS_AUTO_1` auto state (auto-range
  applies for any radar on the highest canvas where it is the only overlaid
  one) — mayara-server's `range` control has no such state to key off, so
  the "per radar, not global" property is reintroduced directly in the
  plugin instead, tracking each canvas's own last-asked-for value so two
  canvases sharing a radar settle rather than fight. Off by default, like
  anything that writes to the hardware unasked. Picking a range manually
  turns a radar's Auto back off, so it does not silently undo the choice on
  the next zoom.
- **Transmit on selection** — picking a radar to overlay takes it out of
  standby, since a standby radar draws nothing.
- **Overlay opacity** — done, 25/50/75/100% in the View section.
- **Guard zones on the overlay** — done, in the PPI's colours.
- **Trails on overlay** — not applicable. mayara-server bakes trails into the
  spoke legend as history colours, so they are part of the echo texture and
  cannot be drawn or suppressed separately.
- **Overlay on standby** — not applicable as radar_pi means it. Standby clears
  the picture (`RadarState::Clear`), so there is nothing to keep showing; the
  guard zones now drawn on the chart cover the case it existed for.

## Feeding OpenCPN

- **Radar heading → NMEA HDT** — done, and seen arriving in OpenCPN as `$RAHDT`.
  Settings → Feed OpenCPN. The radar's own heading, not OpenCPN's fix
  fed back to it, at 1 Hz. Off by
  default: on most boats another source already provides heading, and two
  disagreeing sources is worse than one.
- **ARPA targets → TTM** — done, same place. TTM's target number is two digits
  and target ids are not, so numbers are handed out and held for the life of a
  target; a target that goes lost is reported once as `L` and gives its number
  back.
- **ARPA targets → AIVDM** — not done. TTM is what OpenCPN's own target list
  wants; AIVDM would mean minting AIS identities for radar contacts, which
  makes them indistinguishable from real AIS traffic downstream.
- **OpenCPN's navigation → the local mayara-server** — done, needs
  mayara-server 3.21 or later. radar_pi reads OpenCPN's position, heading and
  AIS itself; mayara-server normally finds its own. When the plugin runs the
  server here, it now passes OpenCPN's own-ship fix on as Signal K deltas once
  a second, and its AIS targets when new or changed (and every 30 s, to keep
  them alive); the server uses them only while it has
  no Signal K or NMEA source of its own -- so a GPS or AIS receiver on a USB
  port is enough. Not OpenCPN's heading while "Send heading to OpenCPN" is on
  (that is the radar's own), and never ARPA targets (ours among them).
- **The local mayara-server for other computers** — done, needs
  mayara-server 3.22 or later. radar_pi serves only its own computer. The
  server the plugin runs here used to as well: it listens on 127.0.0.1 only.
  "Let other computers use this server" in Settings starts it with `--share`,
  so a tablet or a second plotter on the boat finds it too. It still stops
  with OpenCPN, and only this computer may stop it or send it navigation. With
  an older server the checkbox is greyed and says an update is needed.
- **Target-mixer address** — not done. Forwarding to another host is
  mayara-server's business: it already serves every client on the network,
  which is the same job done once instead of per plugin.

## Colours

Done, and answering radar_pi issue
[#294](https://github.com/opencpn-radar-pi/radar_pi/issues/294) ("Color palette
templates") rather than radar_pi's own eleven separate colour settings.

A palette re-colours the server's legend **by role** instead of replacing it:
the legend says which indices are the echo-strength ramp, which is the static
background, which two are Doppler and where the trail history starts, so eight
colours cover any radar whatever legend length it reports. Anything the layout
does not account for is left exactly as the server sent it.

Five profiles ship, in Settings → Colours:

1. **Standard Mayara** — the ramp mayara-server computes in `default_legend()`
   (blue at a third, green at two thirds, red at the top), untouched.
2. **Red**, 3. **Yellow**, 4. **Green**, 5. **Blue** — single-hue ramps, dark at
   the weakest return through full colour to a pale tint of the same hue at the
   strongest, so echo strength reads as brightness alone.

Emulating maker palettes was tried and dropped. Their manuals document what
their colours *mean* (Furuno: "red, yellow or green, corresponding to strong,
medium and weak echoes"; Navico: diverging blue on every image palette; Garmin:
green away, red toward) but none publish RGB values, so a profile called
"Furuno" could only ever be an impression wearing a maker's name. A hue is
honest about what it is.

Doppler is mayara's own magenta/green on every profile, because a Doppler mark
has to be the one thing that cannot be mistaken for an echo. The green ramp is
the exception, where green would be exactly that; there receding is cyan.
Trails stay neutral white-to-grey, which contrasts with every hue.

None of the built-ins can be edited in place: changing a colour copies the
profile to one of your own first. Profiles of your own can be renamed and
deleted. They are stored in the OpenCPN config; the built-ins are rebuilt from
code each start, so improving one reaches everybody.

Not covered: ARPA edge and AIS text (drawn from the UI theme, not the legend)
and the PPI background (black, and the picture is designed against it).

## Diagnostics and testing

Done, as a Diagnostics page in Settings. It opens with a live readout of the
heading and position the drawing code would use *this instant*, and where each
came from — because "why is the picture in the wrong place" is nearly always
one of those two, and until now nothing said which.

- **Heading source** — Automatic (OpenCPN, else the radar) / OpenCPN only /
  Radar only. Covers radar_pi's *ignore-radar-heading*.
- **COG as heading** — off by default. COG is not heading; it differs by leeway
  and set, so it is a last resort and the readout says when it is being used.
- **Heading timeout** — a heading older than this is not used (0 = never
  expires). Radar headings are now timestamped for this. It matters more than
  it looks: a radar that stops transmitting keeps its last heading for ever,
  and a stale heading points the picture the wrong way with no sign that
  anything is wrong.
- **Log level** — Off / Problems / Verbose, into OpenCPN's own log. Worker
  threads never call `wxLog` (its deferred cross-thread flush can dereference
  an unloaded plugin dylib), so the client queues its lines and the UI thread
  drains them each heartbeat. Turning logging up writes the whole configuration
  in one line, so a log sent by a user explains itself.

Turning it on immediately earned its keep: it showed OpenCPN was handing the
plugin no position fix at all. `SendPositionFixToAllPlugIns()` gates both
`SetPositionFix` and `SetPositionFixEx` on `WANTS_NMEA_EVENTS`, which this
plugin never declared — so COG, SOG, heading and position from OpenCPN had
never arrived, and everything had been running on what the radar stamps into
its own spokes. `INSTALLS_CONTEXTMENU_ITEMS` was missing too, which is what
`PrepareAllPluginContextMenus()` checks before calling `PrepareContextMenu`;
the menu items appear without it, so the only symptom was labels that never
updated.

Two behaviour fixes came out of it. Heading was previously taken as "0 means
missing", which is a lie on a boat heading due north; and a missing heading now
means the chart overlay is not drawn at all rather than drawn at north.

The PPI reaches the same resolver through a provider, so the heading source
and the timeout mean the same thing on the picture as on the chart. It does
not share the second fix: a picture with no heading is still
drawn, because a PPI is bow-relative to begin with and head-up needs no heading
at all. Its orientation lozenge says which input is missing when north-up or
course-up cannot be honoured.

**Skew-factor correction** is not a gap: it corrects a brand's wire protocol,
which is mayara-server's side of the line. **Radar description text** is already
there — name, model, firmware and serial are in the Info section, with the
server URL.

### Automated tests

Not a radar_pi gap — radar_pi has none either — but the same problem the
Diagnostics page addresses from the other end. The wx-free core (the spoke
decoder, the polar raster and CPU renderer, the palettes, the control schema
and the wire protocol) has unit tests under `test/`, run by `make test` and by
CI on every pull request; see `test/README.md`. They pin the things a user
cannot report usefully: that spoke 0 points at the bow and angles run
clockwise, that an echo's distance follows the cell count of the spoke it
arrived in, that a truncated frame off the socket is refused rather than read
past, and that a control or target arrives from the server meaning what the
plugin thinks it means.

The last of those needs stating carefully. The fixtures were written by
reading mayara-server's own serialisation — `ControlDefinition` and
`AutomaticValue` in its `src/lib/radar/settings.rs`, `ArpaTargetApi` in
`src/lib/radar/target/mod.rs` — but they are copies of that shape, checked in
here. Nothing reads the server at test time, so a field renamed over there
goes on passing here. What the fixtures pin is the contract this plugin
believes in: they catch the parser drifting away from it, not the server
drifting away from the parser. Catching that needs the replay test below.

Still untested from this side: everything that needs wx or a running OpenCPN,
and the connection itself — sockets, reconnection, discovery. The latter wants
an end-to-end test against `mayara-server --replay` over one of its recorded
pcaps, which would give a deterministic radar to run a headless client
against.

## PPI orientation

Already per radar before this work (`m_orient`, keyed by radar id): Head up,
North up, Course up, in the View section. What was missing is that the picture
never said which one it was in, and in a two-radar window the controls follow
whichever picture has focus, so the setting looked global.

Each picture now carries an orientation lozenge under the power one, clicking it
cycles that radar's own orientation, and the View rows name the radar they act
on ("Orientation (Halo A)"). The lozenge dims and says "no heading" when the
picture is head-up because nothing reports a heading — course-up also needs a
course, and claiming "CU" without one would be a lie.

## Translations

radar_pi's control names live in its own source (`ControlType.inc`) and go
through `_()`, so its catalog covers them. mayara_pi's control panel is built
from the schema mayara-server sends, in English, so wrapping our own strings in
`_()` left every control name and enum label untranslated.

Server text is now translated on the client: the server publishes its UI
strings as `docs/ui-strings.json`, the plugin turns them into `.pot` entries and
looks them up at run time (see CONTRIBUTING.md, Translations). Each control
also shows the server's description of it as a tooltip. Still open: no
`.po` files exist yet for any language, and error text in control values
(`ControlValue.error`) is a free-form English sentence, which needs the server
to send a code before it can be translated.

## Rendering: measured, not assumed

Whether the PPI should be duplicated in OpenGL was asked and answered with
numbers rather than opinion. The picture is now cached and only rasterised when
something about it changes (spoke generation, size, zoom, rotation, off-centre,
intensity, threshold), and with verbose logging on each picture reports what it
costs:

```
PPI radar 0: 420x503, rasterise 1.6 ms + convert 0.2 ms, 288 rasterised / 12 blitted
```

Two things that says. The cost is small — under 2 ms per picture per frame at
this size on an M-series Mac, so ~3% of one core for two radars at 10 Hz. And
the cache almost never hits while a radar is transmitting: the generation bumps
with every spoke batch, so the picture really is new nearly every frame. The
"nineteen frames in twenty" that motivated the cache was wrong; it pays only in
standby, when paused, or between batches.

The number to watch is not this Mac's. A full-screen 1080p PPI samples ten
times as many pixels, and a Raspberry Pi is a good deal slower per pixel, so
that is where the measurement should be repeated before anyone writes a second
renderer. If it does turn out to be too slow there, the cheaper fix comes first:
`EnsureDisc()` rebuilds the whole cached disc (1024²) on every generation change
even when the window sampling it is 420×503, which is most of the 1.6 ms.

The translucent shapes over the PPI (guard zones, the handles of a zone being
edited, VRM/EBL lines, rings and dots) are drawn into that same
picture by a small wx-free rasterizer (`Raster.h`) before it becomes a bitmap,
and are part of its cache key. They used to need a `wxGraphicsContext`, which
OpenCPN's Android build (wxQt) does not have, and which is the only way GDI on
Windows gets smooth edges. Text is still drawn with a plain `wxDC` on top, and
so are the VRM/EBL readouts, box and text together, so that no range ring or
target label drawn over the picture can cover them. The
zone shape and colours come from one place (`GuardZone.h`) for the PPI and both
chart overlays. What still uses a graphics context (the lozenges' smoothing and
the wxDC chart overlay) is fenced with `wxUSE_GRAPHICS_CONTEXT`; without one
the wxDC overlay draws nothing, which costs nothing on Android, where OpenCPN
always draws the chart with OpenGL.

That OpenGL is ES 2 on Android: no `glBegin`, no matrix stack, no fixed
colours. The OpenGL chart overlay therefore works out every vertex on the CPU
(`OverlayGeometry.h`, unit tested) and draws them through two small shaders of
its own with a canvas-pixel projection (`GlOverlay.h`), as OpenCPN's piDC does
for plugins. Desktop OpenGL 2.0+ runs the same shaders, so the Android path is
the one tested everywhere; only a desktop limited to OpenGL 1.x falls back to
fixed-function vertex arrays, drawing the same vertices.

Plugins for OpenCPN on Android compile against OpenCPN's own wxQt, which is
still wxWidgets 3.1.0 (OCPNAndroidCommon; OpenCPN's core links the same 3.1
libraries). `WxCompat.h` covers what that lacks -- `FromDIP` (scaled by the
display's density), `wxDisplay(window)`, and the SVG toolbar icon, drawn with
the rasterizer instead -- and is inert on every other platform. There is no
local mayara-server on Android: Android has no server build, and apps may not
start downloaded executables. The code that downloads, updates and runs one
is left out of that build altogether (`MAYARA_LOCAL_SERVER`), and Settings →
Server shows only the network address. The plugin needs OpenCPN 5.14 or later,
the first release with plugin API 1.21 (5.12 stops at 1.20); without it the
plugin does not load at all. Tested in OpenCPN 5.14.2 from Google Play on an
Android 14 emulator: wxQt there fills very large circles even with a
transparent brush (range rings are drawn as polylines), and its fonts are
sized in pixels, so font sizes go through `PointSizeOf`/`SetPointSizeOf`. Its `wxPopupWindow` is an empty stub, so the dropdowns and the angle slider use `TransientPopup`, a plain child window there; and window colours never reach the Qt widgets, so `SyncQtPalette` copies them. Checked against the lab's Raymarine Quantum Q24D on mayara-server 3.19.0, with Rijkswaterstaat's Waddenzee inland ENC: the overlay lines up with the Harlingen breakwater. OpenCPN for Android hardly repaints a chart that isn't moving, so the plugin now asks for a chart repaint whenever new spokes have come in. OpenCPN for Android gives every touch inside its window to the chart, so a docked pane can't be used there; the Android build always uses the floating window and hides the Docked switch, and the Full screen switch too: the floating window already fills OpenCPN's screen there.

64-bit OpenCPN for Windows (5.15 and later; 5.14 is 32-bit) gets its own
build, target `msvc-64`, linked against the official wxWidgets 3.4.0 x64
binaries as OpenCPN's core is. Those DLLs export their `std::vector<wxString>`
without the newer MSVC STL's `_Unchecked_begin`/`_Unchecked_end`, so a plain
vector of `wxString` does not link: the plugin uses `WxStringVector`, which
has an allocator of its own and so is compiled into the plugin. The 32-bit
`msvc-x86-wx32` build carries on unchanged for 5.14. Tested in OpenCPN
5.15.0+319 x64 on Windows 11 on ARM (x64 emulation, VMware): the plugin
loads, the chart overlay draws with shaders, and the local mayara-server
(always the x86_64 build) downloads and starts.

## Radars that skip angles

A Furuno DRS4D-NXT reports 8192 angles but sends about 880 spokes a revolution,
at uneven steps of 4 to 14 angles (measured on a recording). Drawing only the
angles received left gaps that showed as moiré (#147). `RadarState` now follows
the server's *Spoke Processing* control, with the same four methods as mayara's
web GUI: Clean, Fill, Reduce (the server's default for Furuno) and Smooth.

Two of them differ from the web GUI of mayara-server 3.18.0. The same changes
are proposed there in MarineYachtRadar/mayara-server#987 and #988:

- **Reduce** also fills the rows passed over. With uneven steps 4 to 10% of them
  got no spoke in a given revolution, and kept an old echo. It draws in Fill
  fashion while it counts, rather than showing nothing.
- **Smooth** works on the reduced rows. On the reported angles most neighbours
  are empty, so there is nothing to smooth with. Doppler and trail colours stay
  as they are.

Smoothing between the spokes of a low-resolution radar is something else, and
still open (#142).

## Not gaps, despite appearances

- **Brand receivers and hardware controls** — mayara-server's job. The
  schema-driven `ControlsPanel` covers them generically, and the server exposes
  several radar_pi lacks (BirdMode, ScanAverage, PulseWidth, STC curves).
- **ARPA tracking, trails, guard-zone detection** — server-side by design.
  Trails are baked into the spoke legend as history colours, so they already
  render.
- **Timed idle/run, antenna offsets, no-transmit zones** — present as server
  controls (`TimedIdle`, `AntennaForward`, …), surfaced automatically.
  Every angle among them (guard zone and no-transmit sector bounds, the
  bearing alignment) is shown and entered in degrees, though the server keeps
  radians: a tap on one opens a tall vertical slider over the control's own
  range and step, sized for a touch screen, with - / + for single steps and
  typed digits still accepted.
- **wxDC (non-GL) overlay** — was listed here as "not a gap" because radar_pi's
  own `RenderOverlay` is a no-op that only flips a GL flag. That was wrong for
  us: with OpenCPN's hardware acceleration off, our overlay simply vanished
  while the PPI carried on (it never used GL — it is a `wxPanel` blitting a
  CPU-rendered bitmap). `RenderOverlayMultiCanvas(wxDC&, …)` is now
  implemented: same geometry, same cached disc, drawn through
  `wxGraphicsContext` because a plain `wxDC` has no alpha. The disc is
  rasterised at up to 1536 px and scaled up by the blit beyond that, and cached
  against picture generation, size, rotation and the occluded middle — there is
  no GPU on this path to waste work on.
