# Foldables: what the platforms allow, and what ge does with it (🎯T227)

ge's job on a foldable is to know what each platform can and cannot do, report
every change to the app, and give it the levers the platform actually has. The
decision about what a game does when it is folded or unfolded is the game's.
For games that want a sensible default with no code, one declarative flag
covers the common case.

## The app's view

| Surface | What it gives |
|---|---|
| `RunConfig::onLayoutChange(const Context&, LayoutChange)` | Called on the game thread before `onRender` whenever size, safe insets, `deviceClass`, `pixelsPerPt`, orientation, display size or the fold changed, and once at start (`LayoutChange::Initial`). The bits say what changed. Under render-on-demand a change always renders a frame. |
| `Context::orientation()` | `ScreenOrientation` of the surface right now. On a screen that ignores locks it can disagree with `SessionHostConfig.orientation`. |
| `Context::fold()` | `Fold{state, vertical, separating, angleDeg, boundsInPts}`: the hinge crossing the surface, the crease in surface points. |
| `Context::displaySizeInPts()` | The screen the app is on (the largest window the platform would give it there). Bigger than `fullRectInPts()` means the app is boxed in: multi-window or letterboxing. |
| `Context::deviceClass()` | Judged on the screen, not the surface: Tablet when the platform says so or the screen's short side is at least 600 pt (sw600dp). A foldable's inner screen is a Tablet, its cover screen a Phone. |
| `Context::layoutGeneration()` | Advances with each layout pass, for polling or `renderWhenStateChanges`. |
| `Context::requestOrientation(wire::kOrientation*)` | Change the lock at run time (0 releases it). Returns false where no lock can be applied (desktop, stream). |
| `SessionHostConfig.largeScreenOrientation` | `Lock` (default): keep the lock on every screen. `Free`: lock on phone-sized screens, drop it on tablet-sized ones so the game follows the device. `Rotate` (🎯T231): never show the game in the other aspect; see "Rotated presentation" below. |
| `Context::presentRotation()` | 🎯T231 `None`, or which surface edge the frame's bottom is on while ge presents it rotated. Everything else on the Context is already in the frame. |

`sample/tiltbuggy` is the reference: its layout work (rebuilding the arena to
the playfield's aspect) lives in `onLayoutChange`, it publishes everything the
game was told in a `layout` state slice, and its renderer switches from a
2× follow camera on a Phone to the whole arena on a Tablet, so folding it
changes the view the way the 2013 iPhone and iPad builds differed.
`TILTBUGGY_LARGE_SCREEN=free` selects the `Free` policy.

## Android

**Fold events.** A fold resizes the window and changes the configuration. ge's
manifest template lists `orientation|screenLayout|screenSize|smallestScreenSize|density`
in `configChanges`, so the activity is never recreated: SDL resizes the
surface in place and ge's layout pass reports it. `density` matters on
foldables whose two screens differ in density.

**The hinge.** Jetpack WindowManager (`androidx.window` 1.5.1) is the only
public API for it. `ge.GeWindowLayout` (source set
`android-shared/src/window/java`, which the template's Gradle file adds with
the dependency) listens to `WindowInfoTracker` and forwards the
`FoldingFeature`: state (`FLAT` / `HALF_OPENED`), orientation (vertical /
horizontal), `isSeparating`, and bounds in window pixels. Jetpack reports a
feature only while a hinge crosses the app's window, so a closed foldable is
`FoldState::None` (on the cover screen, no hinge crosses it); Android does not
distinguish "closed" from "not a foldable". There is no angle in Jetpack
(`angleDeg` stays negative). An app built without the source set still
compiles; `GeActivity` finds the class by reflection and reports no hinge.

**Orientation locks on large screens.** Android 16 (target SDK 36) ignores
`screenOrientation`, `setRequestedOrientation`, `resizeableActivity` and the
aspect-ratio limits on screens at least 600 dp wide: tablets and the inner
screens of book foldables. Target SDK 36 could opt out with
`PROPERTY_COMPAT_ALLOW_RESTRICTED_RESIZABILITY`; target SDK 37 (Android 17)
removes the opt-out, and Play requires target 37 from August 2027. **Games are
exempt**, by `android:appCategory="game"`, which ge's manifest template
declares. The user can still override any app from the system's aspect-ratio
settings.

Observed on the `spyder_fold` AVD (Pixel Fold, API 37.1) with tiltbuggy
locked to landscape:

- Folded: the cover screen (1080×2092 natural portrait) rotates to the lock,
  2092×1080.
- Unfolded with the device in its natural landscape: the inner screen fills
  (2208×1840), and turning the device does not turn the game — the lock holds.
- Unfolded with the inner screen held portrait: Android does **not** rotate
  a large screen for an app, game or not. It honours the game's lock by
  letterboxing it, a 4:3 landscape box (1840×1380) inside the portrait
  screen, until the user turns the device; then the game fills it again.
  This is the usual path, not a corner case: the lock turned the cover
  screen sideways, the player turned the phone to match, and unfolding a
  book foldable held that way leaves its inner screen portrait.
  `displaySizeInPts()` then exceeds the surface, `deviceClass()` stays
  Tablet, and the crease reported to the game runs across the box
  (horizontal) because the screen is turned. With
  `largeScreenOrientation = Free` ge drops the lock on the large screen and
  the game fills it in portrait instead; a game that keeps its lock can
  detect the letterbox (`displaySizeInPts()` larger than the surface) and
  ask the player to turn the device.

Spyder drives all of this on the AVD: `posture` (folded / unfolded /
half_open) and `rotate`.

### Sensor framing on every screen (🎯T232)

**The rule.** Android reports accelerometer, gyroscope and rotation-vector
axes in the device's *natural* orientation, the same for every display of a
foldable. A screen whose `Display.getRotation()` is `r` quarter turns sees
those axes turned back by `r`: screen = (x, y, z) for 0, (−y, x, z) for 1,
(−x, −y, z) for 2, (y, −x, z) for 3. This is the mapping
`SensorManager.remapCoordinateSystem` documents for `getRotation()`
(developer.android.com, "Sensor coordinate system" and
`SensorManager.remapCoordinateSystem`). ge applies it per frame from the
display the app is on (`androidDisplayRotation()` → `sensorOrientation` →
`rotateAccelToScreen` in `src/render/DirectRenderHost.mm`), so the cover and
inner screens of a book foldable, and a landscape-natural tablet, use the
same rule with their own rotation. It is not inferred from one emulator.

**What has been checked (2026-12-11).** `tools/tilt-cell.py` compares each
`sensor_frame` sample with the rule:

| Device | Steps | Framing (rule) | "Gravity down the frame" |
|---|---|---|---|
| Fold emulator `ge_fold_10pro`, folded and unfolded, rotated by spyder | 6 | all match | not judgeable: the emulator's display rotation and its virtual accelerometer disagree after `rotate` (rotation 1 with the sensor reading portrait upright) |
| Pixel Tablet (landscape-natural, Android 17), lying flat | 2 | all match | not judgeable: gravity is along z |

Still owed, by hand: a real book foldable (cover screen portrait, inner
screen both ways) and the Pixel Tablet held upright, each giving tiltbuggy
gravity straight down its frame.

## iOS (iPhone Duo)

**What the SDK offers (27.1).** `UIHingeInteraction` reports the hinge's
status (`Closed`, `PartiallyOpen`, `FullyOpen`, `Unknown`) and its angle, to a
view in a hierarchy that has a hinge. `UIView.reservedRegionsOfKind:` returns
reserved regions: `divisionRegionKind` is the crease (active while partly
folded), `occlusionRegionKind` the camera. ge attaches a `UIHingeInteraction`
to SDL's root view and reads the division region for `Fold::boundsInPts`.
Both need iOS 27.1 and the 27.1 SDK; older OSes and SDKs compile them out and
report `FoldState::None`.

**Orientation.** Apple's guidance (as reported by third parties; Apple's own
page was not readable at the time of writing) is that the Duo's inner screen
does not honour supported interface orientations: apps are expected to be
resizable, as on iPadOS 26. There is no game exemption. ge's lock swizzle
(`tools/player_orientation_ios.mm`, the iPadOS 26 workaround) is untested on
the inner screen. Plan for the inner screen to take whatever shape the device
is held in, and lay out from `fullRectInPts()` / `orientation()`.
`requestOrientation(0)` releases a lock (`playerReleaseOrientation`).

**Lifecycle.** UIKit resizes the same window scene; SDL reports the resize and
ge's layout pass follows, with `deviceClass()` switching on screen size (the
Duo is the phone idiom on both screens: cover 466×678 pt, inner 669×951 pt).

**What could be checked here.** The iPhone Duo simulator (iOS 27.2 runtime)
boots folded and cannot be unfolded from the command line: Simulator.app is
not installed on this Mac, spyder's `posture` fails closed on it, and
`simctl io … screenConfig power` changes a panel's power without changing the
hinge (the app stays on the cover screen, hinge `Closed`). On the folded
simulator tiltbuggy runs on the cover screen in its landscape lock
(2034×1398 px, 678×466 pt @3x), as a Phone, with `UIHingeInteraction`
reporting `Closed`, angle 0. The unfold path on iOS — the resize, the Tablet
switch, the hinge going to `FullyOpen`, the crease region — is the same code
as Android's resize path plus the UIKit hinge glue, and has not been seen
running.

## Rotated presentation (🎯T231)

Some games keep one aspect whatever the screen: MultiMaze is a portrait
game. On a screen that ignores the lock (the iPhone Duo's inner screen) or
letterboxes it (an Android large screen), `LargeScreenOrientation::Rotate`
keeps the game in its aspect by turning the frame instead of the screen.

**When.** The surface is against the lock's aspect by at least
`SessionHostConfig.rotateMinAspect` (long side over short side, default
1.25). Near-square screens fit the game either way and stay unrotated:

| Screen | Aspect | At 1.25 |
|---|---|---|
| Pixel Fold inner | 1.20 | unrotated (the game gets a near-square landscape frame) |
| Galaxy Z TriFold unfolded | 1.36 | rotated |
| iPhone Duo inner | 1.42 | rotated |

**How.** The game's swapchain pass is an offscreen target at the frame's
size, with the swapchain's own formats and sample count, so every pipeline
the game made is valid in it. At the end of the frame ge draws it onto the
real swapchain turned a quarter (one full-screen textured quad; the target
is allocated on the first rotated frame and freed when the rotation stops).
No restart either way.

**What the game sees.** The frame, everywhere ge speaks to it: the Context
(size, the three rects, insets, orientation, display size, the crease),
pointer and sensor events (including AccelSynth's and scripted input),
`parallax()`, the presentation tilt. `onLayoutChange` fires with
`LayoutChange::Presentation` when the rotation starts, stops or changes
side, alongside `Size` when the frame's shape changed. Raw SDL calls in game
code are covered too: ge's build force-includes
`ge/present_sdl_redirect.h`, which routes `SDL_GetWindowSize`,
`SDL_GetWindowSizeInPixels`, `SDL_GetWindowSafeArea`,
`SDL_GetCurrentDisplayOrientation`, the display bounds and modes, mouse and
touch-finger state, the text-input area and mouse warping through the
frame. `SDL_GetSensorData` passes through in the device's frame; framed by
the (wrapped) display orientation it comes out in the frame's axes.

**Render-on-demand games.** While rotated, ge checks the side on every
event pump and asks for a frame when it should change, so an idle game
still turns with the device. After any layout pass that resizes or turns
the frame, the run loop draws three settling frames before idling again:
on Android a resized window's surface is swapped in over several frames,
and a game that drew only one left the compositor showing pieces of the old
surface (MultiMaze on the AVD).

**Dev tools speak the frame too.** App-channel screenshots are turned back
into the frame, and fingers injected over the app channel (`input_inject`)
or by the hint input driver are taken as frame coordinates, so an agent's
hit targets, screenshots and taps agree. Injected accelerometer samples are
device-frame, like real ones. Device screenshots (spyder `screenshot`, the
OS) are the physical screen.

**What it does not cover.** System UI is laid out by the OS on the physical
window, so the keyboard, alerts, the share and purchase sheets and the
review prompt appear sideways to a rotated game. Screenshots (spyder, the
app channel, the OS) show the physical screen. Code that must deal with the
OS in its own frame calls the real SDL by putting the name in parentheses
— `(SDL_GetWindowSize)(win, &w, &h)` — and converts with
`ge/presentation.h` (`frameToSurface`, `surfaceToFrame`,
`surfaceSizeInPts`, `rotation`).

**Which way.** The frame's bottom goes on the edge gravity points to, so the
frame is upright once the player turns the device. The side changes only
when the accelerometer's in-plane reading is within 30° of the surface's
long axis and at least half a g; an upright landscape grip, a device lying
flat or one being swung keeps the current side. Before any such reading the
bottom is on the right edge: the side a clockwise turn makes upright. ge
reads the app's accelerometer, or opens one privately when the app asked for
none (its samples never reach the app).

**Per platform.**

- *Android large screens:* a large screen letterboxes a locked game instead
  of turning (see above), so under Rotate ge asks, on tablet-sized screens,
  for the shape the screen already has (`USER_LANDSCAPE` or `USER_PORTRAIT`,
  read from the maximum window metrics): the screen fills, may flip 180°,
  and never turns a quarter while the player turns the device, so ge turns
  the frame by gravity. `SCREEN_ORIENTATION_LOCKED` does not do this: it
  means the app's current orientation, which for a game launched letterboxed
  is the letterbox. When a frame still comes out letterboxed (Android can
  re-apply the launch lock after ge's request) ge asks again. Phone-sized
  screens (the cover screen) keep the game's lock; folding back restores it.
  Observed on the `spyder_fold` AVD: a portrait game *launched* on the
  unfolded screen gets the display turned portrait for it (the game
  exemption), so nothing rotates; *unfolding* with the game running leaves
  the inner screen in the shape the device is held, which is where the
  rotation does its work.
- *iOS:* the lock stays (it holds on iPad). The iPhone Duo's inner screen
  ignores it, so there the surface follows the device and ge rotates
  whenever it comes out landscape. Untested on the Duo itself (the
  simulator cannot unfold, 🎯T229).
- *Desktop:* off. `GE_PRESENT_ROTATE=1` turns it on for a window resized
  against the lock, which exercises the same render path.
- *Stream:* off; the glass presents.

**Android sensor axes (fixed with this work).** Android reports the
accelerometer relative to the display's natural orientation, and SDL's
display orientation already folds the natural orientation in (a
landscape-natural screen at rotation 0 reads `LANDSCAPE`), reading it once
at startup. ge used SDL's value, so on landscape-natural screens — tablets,
a book foldable's inner screen — tilt came out a quarter turn wrong, and a
foldable that unfolded after launch kept the stale natural orientation. ge
now frames sensor data by the display's raw rotation
(`GeActivity.getDisplayRotation`). On the Pixel Fold AVD the sensor's axes
follow the inner screen in both postures, so on the cover screen tilt is
still off there; whether real hardware does the same is untested
(🎯T232). The rotate cell judges gravity on rotated frames only.

**Checks.** `src/PresentRotation_test.cpp` (every conversion, the blit
matrix on both texture origins, the side picker's hysteresis, frame-space
fingers, capture un-rotation); `tools/fold-cell.sh rotate` runs
`tools/rotate-cell.py` on the `spyder_fold` AVD, which drives
`tools/rotate-check.star` and `tools/edge-marker-probe.py` through three
cases: the Pixel Fold as it is (unrotated at 1.2); unfolding with the game
running at `rotateMinAspect` 1.1 with the emulator's gravity set to turn the
device clockwise and anticlockwise; and the inner screen resized with the
game running to the TriFold's aspect, turned both ways. tiltbuggy
`TILTBUGGY_ORIENTATION=portrait TILTBUGGY_LARGE_SCREEN=rotate
TILTBUGGY_EDGE_MARKER=1` is the subject: its frame bottom is red and top
blue, and its `scene` slice reports gravity in its frame.

## Stream sessions

The stream wire carries neither orientation nor a hinge. Under stream,
`orientation()` follows the glass's aspect, `fold()` is `None`, and
`displaySizeInPts()` is the glass's window. A glass that folds still resizes,
so `onLayoutChange` fires with `Size` (and `DeviceClass` when it crosses
600 pt).

**Mid-session resize (🎯T205.2).** The player resends `DeviceInfo` whenever
its surface changes (fold, unfold, rotation, window resize). The session's
server adopts the new size on the next frame on the same rung, in the same
per-glass child process: the command-stream swapchain pass is at the new
size and `onLayoutChange` fires with `Size`. Checked 2026-12-11 on the Pixel
Tablet (Android player, command stream): display rotation changes moved the
glass 1600×2560 → 1200×1600 → 1600×2560, giving layout passes #2 and #3 in
one child with no reconnect.

**A lock the glass does not honour (🎯T204.5).** One rule, from the game's
side: a game that locks one aspect is drawn in that aspect.

- Android glass (spyder's player): the player requests the game's
  orientation; Android either turns the display or letterboxes the player
  into that aspect (also with `wm set-ignore-orientation-request true` and
  the `OVERRIDE_ANY_ORIENTATION_TO_USER` compat change). The game gets a
  surface of its own aspect, and input maps 1:1. Checked on the Pixel Tablet:
  portrait-locked tiltbuggy got 1600×2560 or a letterboxed 1200×1600,
  landscape tiltbuggy on the portrait-held tablet a letterboxed 1600×1200;
  taps reached the server in each.
- A glass that hands over a surface against the lock anyway (an Android
  user's per-app full-screen override, the iPhone Duo's inner screen): a
  command-stream server applies the rotated presentation (🎯T231) under
  `LargeScreenOrientation::Rotate`, so the frame keeps the game's aspect and
  is turned onto the glass, bottom on the right edge (the glass sends no
  gravity). The H.264 rung lays out to the glass's aspect instead. No lab
  glass produces this case on demand; the path is the direct host's
  rotation code applied to the recorded frame.

## Checks

| Check | What it proves |
|---|---|
| `src/LayoutState_test.cpp` (`make unit-test`) | Change bits per setter; angle-only changes do not fire; orientation from surface shape; device class across fold sizes; hinge report → `Fold`. |
| `make cell.android-emu-fold-dist` | On the Pixel Fold AVD: folded, unfolded, half-open, rotated; same pid throughout; a layout pass after each change; surface fills the display; class, orientation and fold as expected; the lock holds on the inner screen. |
| `make cell.ios-sim-duo-dist` | On the iPhone Duo simulator as it boots (folded): surface fills the cover display, Phone, orientation, hinge `Closed`; screenshots of both displays. |
| `tools/fold-check.star` | The spyder script both cells run; `expect_large=free` with `TILTBUGGY_LARGE_SCREEN=free` checks the `Free` policy. |
