# IAP Testing — studio-wide protocol

Cross-portfolio sandbox + license-tester setup for the `ge::iap` stack (🎯T65).
Same pattern as the studio-wide match repo (🎯T64.1): one tester pool per platform,
shared across every squz + minicadesmobile game, credentials in the shared password
manager.

## Migrating Restore journeys to UserGesture

Bind only the Restore action with `ge::UserGesture::bind`. Pass the gesture
by const reference to `ge::iap::restore` during the same input dispatch.
Startup reconciliation remains automatic. GE still delivers app-channel
and demo touches to buttons, but they cannot start a restore.

In Your World 2, step 5 of `tests/journeys/paywall.py` (lines 314–339)
uses `tap_item` for `restore_purchase` at line 323. Its `tap_norm` helper
(lines 221–224) sends `input_inject`. After migration the button can
highlight and release without opening a store operation. Waiting for
`store_result` then fails with “Restore purchase showed no outcome”
(lines 418–419).

For the positive journey, use an OS-level tap on the reserved lab device
for that action. Map the item centre to the displayed screen, resume the
app to process the tap, and keep checking the result against store ownership.
Keep app-channel navigation for the other steps. If the run can only inject
input, make this a rejection check instead. Verify that no restore starts,
no result appears and the upgrade menu stays usable. Dismiss it before
continuing. Keep positive store coverage in a separate device run.

## iOS — sandbox testers

Sandbox testers are synthetic Apple IDs created in App Store Connect with no real
payment methods. Signed in via **Settings → App Store → Sandbox Account** on the
device. Purchases are signature-verified by Apple's sandbox infrastructure;
subscriptions tick at ~5 min per month for testing. No card is ever charged.

**Pool location**: App Store Connect → Users and Access → Sandbox Testers.

**Naming convention** (one per engineer, plus one shared rotating account for
multi-device testing):

| Tester | Apple ID | Notes |
|---|---|---|
| `marcelo+sb@…` | (in password manager) | Marcelo's primary |
| `<engineer>+sb@…` | (in password manager) | Per-engineer primary |
| `shared+sb@…` | (in password manager) | Multi-device QA |

**On-device setup** (per engineer, per device, one-time):
1. Settings → App Store → Sandbox Account.
2. Sign in with the assigned sandbox Apple ID.
3. Confirm via two-factor prompt sent to the assigned recovery email.
4. The account stays signed in until manually changed; production purchases
   continue to use the device's main Apple ID.

**Adding a new game**: register the SKUs (`com.squz.<game>.<sku>`) in App Store
Connect → My Apps → <game> → Monetization → In-App Purchases. Sandbox testers
work against any registered SKU automatically; no per-game tester setup.

## Android — license testers

License testers are real Google accounts on an allowlist in Play Console. Test
purchases run the full Play Billing flow (UI, "Buy" button, order created) but
are tagged as test purchases — the card is **never charged** at any point.
Holds on internal, closed, open, and production tracks.

**Pool location**: Play Console → Setup → License testing (top-level, applies
to every app in the organisation).

**Naming convention** (one per engineer; same Google account as the engineer
uses for development, no synthetic accounts):

| Tester | Google account | Notes |
|---|---|---|
| `marcelo@…` | (in password manager) | Marcelo's primary |
| `<engineer>@…` | (in password manager) | Per-engineer primary |

**Onboarding order matters** — add the account to license testers in Play
Console *before* the engineer installs the build. An installed-then-added
flow leaves a window where a real charge can occur if the engineer purchases
something. Defensive default: never tap "Buy" on Android until you've
confirmed your Google account is on the license tester list for the
target track.

**Adding a new game**: register the SKUs (`com.squz.<game>.<sku>`) in
Play Console → <app> → Monetize → Products → In-app products (or
Subscriptions). License testers work against any registered SKU
automatically; no per-game tester setup. First-session Console
walkthrough (create app, listing, product activation, Internal
testing): [`play-console.md`](play-console.md).

## TestFlight / Play Internal — production-grade with free purchases

Both tester pools above also work against TestFlight builds (iOS) and Play
Internal Testing builds (Android). These are the canonical end-to-end
verification path before a build promotes to external beta or production.

**iOS**: build → upload to TestFlight via fastlane (🎯T64.6) → install via
TestFlight app → sign in to sandbox account → buy product → receipt is
signature-verified, entitlement persists in Keychain (🎯T65.5).

**Android**: build → upload AAB to Play Internal Testing via fastlane →
install via Play Store opt-in URL → log in with a license tester Google
account → buy product → receipt is signature-verified, entitlement persists
in EncryptedSharedPreferences (🎯T65.5).

### Play checkout on a physical device (🎯T65.8, 🎯T250)

Use a Play-installed release and an unowned non-consumable. Confirm the
product, test card and explicit no-charge notice on the sheet. Keep
logcat from both the app and Android's events buffer. Record the PID,
operation ID, sheet, return screen and authoritative ownership result.

1. Dismiss the sheet with Back. Require one `USER_CANCELED`, one game
   callback with `ok=false` and `userCancelled`, zero owned and a usable
   retry in the same process. Restart and check that it stays locked.
2. On separate attempts, kill the game with the sheet up and relaunch,
   then interrupt connectivity with the sheet up and reconnect. Check for
   a leftover Play task after the kill. Verify that the device lost its
   default network during the interruption. Dismiss and retry.
3. Change font scale behind the sheet before cancelling, then restore it
   behind a fresh sheet before approving. Record the original value first.
   On the S21 use 1.0 and 1.1 since Play locks rotation. Require SDL
   `onConfigurationChanged()` in the same PID. A `wm_relaunch_activity`
   for the billing proxy is possible. One for `ge.GeActivity` is a failure.
   Require one matching game callback per operation, correct ownership on
   resume and acknowledgement after approval. Check that the unlocked
   level opens without a restart or Restore. For a clean-install check,
   reinstall from Play last and only once to avoid a second full download.
4. During play change font scale, night mode and app locale one at a time.
   Verify the activity's effective configuration, the same PID and game
   state, and working input. Restore all original settings.

Existing games keep their own manifest after `make ge/android-init`.
Copy the full `android:configChanges` value for `ge.GeActivity` from
`tools/android-template/app/src/main/AndroidManifest.xml.in` when upgrading.
The 19 SDK 36 flags are `mcc`, `mnc`, `locale`, `touchscreen`, `keyboard`,
`keyboardHidden`, `navigation`, `orientation`, `screenLayout`, `uiMode`,
`screenSize`, `smallestScreenSize`, `density`, `layoutDirection`, `colorMode`,
`grammaticalGender`, `fontScale`, `fontWeightAdjustment` and `assetsPaths`.
For older pins, add `density` too and upgrade to GE 57e1b4e (🎯T227) or
later so layout changes are handled in process.

`make ge/android-bundle` checks the compiled mask (`0xd000ffff`) with
`bundletool`. For a custom pipeline run `python3 ge/tools/check_android_config.py
path/to/app-release.aab` before upload. SDL quits the native game on
destruction, so a missing flag can also end a game with billing disabled.

On Your World 4.0.0 (11), GE 9893371, Play internal (cv 6588), S21
Ultra, Android 15, 2026-12-21, ordinary cancellation passed. Both
recreation attempts returned to the Play Store. SDL logged
`SDL main() finished` on the new activity's startup, the VM exited
with status 0 and Android discarded the billing proxy. Neither game
callback ran. Manual launch recovered the correct ownership in both
cases. Count that as recovery only. The live flow failed 🎯T250.

On the same S21 with Play internal 4.0.0 (12), Your World 51a8c63,
GE 3daa638 (cv 6597), both changes relaunched the billing proxy only.
SDL delivered both configuration callbacks in PID 11045. Back returned
one `userCancelled` (op 1) and zero owned. The no-charge retry returned
one success (op 2), one owned and one acknowledgement. Alaska opened
immediately. Font scale, night mode and French app locale each preserved
the running level and input. Your World's `make play-checkout-check`
(e652e08) rejects the two build 11 logs and passes both build 12 logs.
This verifies prevention of configuration-driven game recreation. It
does not exercise forced destruction or process death.

## Local-only dev iteration

For inner-loop work, neither sandbox nor license testers are needed. Use
the in-engine debug panel (🎯T65.6) to toggle entitlements directly —
long-press the top-right corner of a debug build, tap a product to flip
its owned state. Compiled out of release builds.

If you specifically want to validate the platform framework path without
sandbox credentials, use `GE_IAP_MODE=local` (🎯T65.4): iOS reads from a
committed `.storekit` file, Android uses the reserved `android.test.*` SKUs.

### LocalStore mode (🎯T65.4)

`GE_IAP_MODE=local` activates the LocalStore backend on iOS and Android.
Desktop falls back to stub (with a log warning) because there is no local
platform equivalent.

**iOS LocalStore** — `SKTestSession` + `.storekit` file

1. Run `make ge/storekit-init` to copy `ge/ios/StoreKit.storekit` into your
   app's `ios/StoreKit.storekit`.

2. Customise `ios/StoreKit.storekit`: set `productID` to match the SKUs
   that `ge::iap::setCatalogue()` will register (remember: ge auto-prefixes
   local IDs with the bundle ID, so `"pro"` becomes `"com.squz.tiltbuggy.pro"`).

3. In Xcode, add `StoreKit.storekit` to the target's **Build Phases →
   Copy Bundle Resources** so it lands in the app bundle at runtime.

4. In Xcode, add `StoreKitTest.framework` to **Build Phases → Link Binary
   With Libraries** and set it to **Optional**.

5. Set `GE_IAP_MODE=local` in the Xcode scheme's environment variables
   (Edit Scheme → Run → Arguments → Environment Variables) or export it
   before launching from a shell.

6. Build and run. `products()` returns the products defined in the
   `.storekit` file. `buy()` exercises the real StoreKit 2 signature-
   verification path (fake product, real framework flow).

**Note on purchase dialogs**: `GEStoreKit2LocalBridgeImpl` sets
`SKTestSession.disableDialogs = true`, suppressing the confirmation sheet.
Purchases complete programmatically — ideal for unit-style iteration. If
you want to exercise the full UI flow, set `disableDialogs = false` in
`iap_apple_local.swift`.

**iOS fallback — missing StoreKit.storekit**: if the `.storekit` file is
absent from the bundle, the engine logs a warning and falls back to the
production StoreKit bridge (which will find no products). The app continues
to function; `buy()` returns `ok=false` with `error = "product not yet
fetched from store"`.

**Android LocalStore** — `android.test.*` reserved SKUs

No `.storekit` file or Xcode setup is needed. Google Play Billing
recognises a fixed set of reserved product IDs for testing without registering
real products in Play Console:

| Reserved SKU | Simulates |
|---|---|
| `android.test.purchased` | Successful purchase |
| `android.test.canceled` | User-cancelled |
| `android.test.refunded` | Immediately refunded |
| `android.test.item_unavailable` | Product unavailable |

When `GE_IAP_MODE=local` is active, `AndroidLocalStore` substitutes the
platform SKU for every product:

- **Default**: all products map to `android.test.purchased` (the happy path).
- **Override**: set `SkuMapping.android` to one of the reserved SKUs to test
  failure paths:

  ```cpp
  ge::iap::setCatalogue({
      {.id = "pro", .type = iap::Type::NonConsumable},   // → android.test.purchased
      {
          .id   = "test_cancel",
          .type = iap::Type::NonConsumable,
          .sku  = ge::iap::SkuMapping{.android = "android.test.canceled"},
      },
  });
  ```

`products()` in local Android mode returns synthetic localised entries
(price `"$0.99"`, currency `"USD"`) because Play Billing does not return
product metadata for `android.test.*` SKUs.

Set `GE_IAP_MODE=local` via `adb shell setprop` or the app's launch environment
before starting the process.

**Worked example — iOS local mode session**

```bash
# 1. Copy the template (once per app)
make ge/storekit-init

# 2. Edit ios/StoreKit.storekit — set productID to match your catalogue.
#    Example: "com.squz.mygame.pro", "com.squz.mygame.hints_10"

# 3. Set up in Xcode (Copy Bundle Resources + StoreKitTest.framework)

# 4. Launch with local mode
GE_IAP_MODE=local make ge/ios    # build
# Then set GE_IAP_MODE=local in the Xcode scheme and run

# The debug panel (🎯T65.6) shows products from the .storekit file.
# buy("pro", cb) exercises StoreKit 2 flow against the fake product.
```

## Credentials

All sandbox Apple IDs and license tester Google account credentials live in
the shared 1Password vault under **"IAP testers — studio-wide"**. Vault
access is per-engineer; ask Marcelo for the invite link. Never check
credentials into a repo, including ge.

## Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| iOS sandbox sign-in fails with "Cannot connect to iTunes Store" | Sandbox tester was created less than ~30 min ago | Wait; Apple's sandbox propagation takes time |
| iOS purchase prompt asks for production Apple ID password | No sandbox tester signed in | Settings → App Store → Sandbox Account → sign in |
| Android "Authentication is required" loop | Google account not on the license tester list | Add the account in Play Console → Setup → License testing |
| Android "Item not found" | SKU not registered in Play Console, OR app not uploaded to a track that the tester account can install | Register the SKU; upload at least one build to Internal Testing |
| `owned()` returns false right after a successful `buy()` callback | Cache write hasn't completed yet | T65.5 makes this synchronous; if pre-T65.5, re-query after the next render frame |
