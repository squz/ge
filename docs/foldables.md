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
| `SessionHostConfig.largeScreenOrientation` | `Lock` (default): keep the lock on every screen. `Free`: lock on phone-sized screens, drop it on tablet-sized ones so the game follows the device. |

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

## Stream sessions

The stream wire carries neither orientation nor a hinge. Under stream,
`orientation()` follows the glass's aspect, `fold()` is `None`, and
`displaySizeInPts()` is the glass's window. A glass that folds still resizes,
so `onLayoutChange` fires with `Size` (and `DeviceClass` when it crosses
600 pt).

## Checks

| Check | What it proves |
|---|---|
| `src/LayoutState_test.cpp` (`make unit-test`) | Change bits per setter; angle-only changes do not fire; orientation from surface shape; device class across fold sizes; hinge report → `Fold`. |
| `make cell.android-emu-fold-dist` | On the Pixel Fold AVD: folded, unfolded, half-open, rotated; same pid throughout; a layout pass after each change; surface fills the display; class, orientation and fold as expected; the lock holds on the inner screen. |
| `make cell.ios-sim-duo-dist` | On the iPhone Duo simulator as it boots (folded): surface fills the cover display, Phone, orientation, hinge `Closed`; screenshots of both displays. |
| `tools/fold-check.star` | The spyder script both cells run; `expect_large=free` with `TILTBUGGY_LARGE_SCREEN=free` checks the `Free` policy. |
