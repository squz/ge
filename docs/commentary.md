# Play-test commentary

Talk while you play a development build. What you say reaches the thread
that works on that game as play-test notes, each with the moment it was
said, what the game was doing, and a small picture of the screen.

A few short phrases ("take a screenshot", "show game stats") are commands
instead: the device hears those itself and acts at once. See "Spoken
commands".

It is commentary, not a chat: nothing comes back to the device, and there is
no transcript on screen. There is nothing to turn on: a debug build listens
whenever someone on the Mac is listening, and sends audio only while you
speak.

Status (2026-12-25): on branches, installed once on the owner's Fold in Your
World Dev. A security review asked for changes; they are made (the app proves
who it is talking to, the mute is kept) and wait for the confirming review.
Spoken commands (Android only) are built beside it, and add nothing to what
leaves the device except the pictures asked for.

## The path

```
 device (dev build)                    Mac
 ┌──────────────────────┐ app channel ┌─────────┐ loopback HTTP  ┌──────────────┐
 │ ge::commentary       │ ──────────▶ │ spyder  │ ─────────────▶ │ Jevons       │
 │ mic → voice detector │ mic_speech  │ bounded │ stream         │ service      │
 │ → speech only, 16 kHz│ mic, context│ stream  │ (owner only)   │              │
 │ mark, duck           │ ◀────────── │         │ ◀───────────── │ lease 1/s    │
 └──────────────────────┘ heard lease └─────────┘ heard, picture └──────┬───────┘
                                                    Soniox (words) ◀────┤
                                                    T3 thread (notes) ◀─┤
                                                    notice (count)  ◀───┘
```

| Where | What runs | What it must never hold |
|---|---|---|
| The app (ge, debug builds only) | Opens the microphone while it holds a lease, detects speech, sends only speech as 16 kHz mono PCM in 100 ms frames with the game's state, ducks the game while sending, hears spoken commands with the device's own recogniser | A speech key, a transcription library, a network connection of its own |
| spyder | Files the pushes in a bounded in-memory stream; forwards the listener's lease and screenshot requests to the app | A speech key. It does not transcribe |
| Jevons service | Reads the stream, leases each device it can hear, sends speech to Soniox with the service's key and monthly budget, sends notes with a picture to the game's thread, keeps one notice per game | Nothing new: the key and the T3 sign-in are the ones it already has |

Transcription lives in the Jevons service (owner's decision, 2026-12-23), so
the Soniox key stays in one place. Voice detection lives on the device
(owner's decision, the same day): "Anytime I talk, send it through."

## One signal: heard

The mark on screen means "being heard", not "the microphone is open". Every
way the path can fail ends in the same place:

- Jevons renews a lease on each session every second:
  `commentary_heard {ready: true, ttl_ms: 3500}`, through spyder's
  `POST /api/v1/commentary_heard`. The app opens its microphone only while
  the lease holds.
- When Jevons knows why it cannot listen, it says so:
  `{ready: false, reason}`. Reasons: no thread for this game, device not set
  up, budget spent, no speech key, transcription failing, thread not taking
  notes, transcription not keeping up.
- When Jevons or spyder is down, the lease lapses within 3.5 s. The app
  closes the microphone and shows "Jevons not answering" (or "spyder not
  connected" when the app channel itself is down).
- A refused or failed microphone shows the same way: "microphone not
  allowed", "microphone failed".

So nothing on the path needs its own check on the device: whatever breaks,
the device is told, or stops being told, that it is heard.

## The app side (ge)

`include/ge/commentary.h`, `src/commentary.cpp`, `src/commentary_detect.*`.
All of it is compiled out under `NDEBUG`: a release build has empty stubs,
never asks for the microphone, and its objects carry none of the strings:
`commentary_heard` and `mic_speech` are in both release marker lists, so
`make release-libge-markers`, the Android release check and the iOS cook
phase fail a release that holds them. `RECORD_AUDIO` is in ge's shared debug
manifest (`android-shared/src/debug/AndroidManifest.xml`, which is merged into every
game's debug build, beside any debug manifest of its own), and `tools/check_android_release_clean.py` fails a
release APK or AAB that holds it unless the game itself declares it.
`NSMicrophoneUsageDescription` is written into dev Info.plists only
(`tools/ios-build/build_project.rb`). A Debug build made for another purpose
has the capture code and no usage string, and iOS kills an app that opens the
microphone without one, so the app looks for the key first and shows
"microphone not allowed" when it is missing.

- **On by default** in debug builds, whenever the app's own dial-in is up and
  its peer has proved itself ("Who may open it"). While nobody holds
  a lease, the app announces `mic_state: ready` every 3 s and keeps the
  microphone closed.
- **Mute** with a three-finger tap: three fingers down together (within
  250 ms), barely moving, and up again. **Unmute** by holding three fingers
  down for a second. A tap never unmutes, so a brush of the hand cannot open
  a microphone its owner closed. From the third finger's landing the touch is
  the gesture's: the game gets a cancel for the two fingers it had seen and
  nothing more until the last one lifts. Muting closes the microphone at once.
- **The mute is the owner's, and it is kept.** It outlives the run: a file in
  the app's own data directory (`ge-commentary-muted`) exists while it is
  muted, so the reopen after a self-update, a spyder relaunch and a crash all
  come back muted. Until that file has been looked for, and when there is
  nowhere to keep it, the microphone stays closed. `commentary_set
  {on: false}` mutes from the Mac and is kept the same way; nothing on the Mac
  unmutes: `commentary_set {on: true}` on a muted app is refused, and a
  gesture injected through `input_inject` can mute but not unmute
  (`detect::MuteControl`).
- **Off screen, off.** Entering the background closes the microphone
  whatever lease is held (`commentaryBackground`). The lease is also checked
  on the audio thread for every buffer, so a stalled or stopped game thread
  cannot keep a microphone open past it.
- **Voice detection**, every 10 ms frame (`detect::Vad`), all three must
  hold:
  - loud enough: 9 dB over the room's floor (the quietest of the last 3 s)
    and over −45 dBFS, so talk across the room is not taken for the owner
    talking to the device;
  - voiced: a pitch between 70 and 400 Hz (YIN at 8 kHz);
  - not the game: the game's own output level, measured by a postmix tap on
    its audio device, times the learned speaker-to-mic coupling, plus 8 dB,
    is below the frame.
  Speech starts after 3 such frames in 5 and ends 700 ms after the last.
  400 ms before the start (pre-roll) is sent too, so the first syllable is
  kept.
- **Not the device's own voice**: while review mode reads a step aloud
  (`ge::tts`), and for 250 ms after, no burst starts and one going out ends
  (`detect::OwnVoice`). That speech does not pass through the game's audio,
  so the output level cannot explain it. The cost is that the owner is not
  heard over a step being read; `commentary_status` says `held`. One
  utterance holds the microphone for at most a minute. Meanwhile the mark is
  `Held` ("reading aloud"), not `Listening`.
- **One clock**: `t_ms` starts at the first open and runs on across a
  closed microphone, so two listens in one run of the app never share a
  time.
- **Sending**: while speech lasts, 100 ms frames go out as `mic` pushes,
  bracketed by `mic_speech {on}` pushes. The game's state rides along once a
  second (`mic_context`): its `commentary` state slice if it registered one,
  else its `game` slice.
- **Ducking**: while speech goes out, the game's output is turned down to a
  quarter (`ge::audio::setOutputDucked`), in about 100 ms, and comes back
  over about half a second.
- **The mark** is the engine's (`src/commentary_mark.*`): a dot drawn over the
  game's finished frame, from ge's own microphone. Dim red: heard, quiet.
  Bright and larger: speech going out. Grey, "MIC OFF": muted. Amber, "NOT
  HEARD: <reason>": nobody is listening. An amber ring, "MIC WAITS: reading
  aloud": the device is speaking and drops what is said over it. Red in an
  amber ring, "VOICE COMMANDS OFF: <reason>": notes are heard, spoken commands
  are not; the word comes back each time speech goes out. No dot: the
  first 5 s while Jevons is asked, a desktop build, or a run spyder opened.
  An Android dev build with no spyder address (so no app channel) shows amber
  "NOT HEARD: build has no spyder address" from its first frame and keeps the
  dot; one whose spyder has not answered in 10 s shows "NOT HEARD: spyder not
  connected". A build with no address cannot be unmuted, so a mute kept from
  an earlier build does not hide the reason. `make ge/android` refuses to make
  a build with no address unless `GE_SPYDER_DIAL=` asks for one. A word shows for a few
  seconds after a change; then only the dot. A game cannot show, hide or query
  it. It may say where it goes, once, at startup:

  ```cpp
  ge::run(factory, {
      .micDot = {ge::SessionHostConfig::MicDot::Corner::TopRight, 28.0f, 121.0f},
  });
  ```

  The corner is one of the safe area's, and the two numbers are how far in the
  middle of the dot is, in points. The default is the bottom left corner,
  14 pt in. The word goes on the side with the room.
- **"Take a screenshot" flashes the screen white** the moment the command is
  heard, fading over ten frames, before the picture is there. The flash means
  only that. The picture a note takes by itself, and `screenshot_app`, are
  silent. Two within half a second share a flash. In a stream there is none.
- **"Take a video ten seconds" flashes the same way** when it is heard, shows
  a red disc and `REC 0:07` at the top of the safe area, counting down, while
  it films, and flashes again when it ends. The mark, the dot and any line on
  screen are in the clip: it is the frame the player saw.
- **Neither is in a screenshot**, nor is the line that says a command was
  heard: the frame that is captured is drawn without them. (A picture taken by
  the device itself, or a screen recording, has them.)
- **What they cost**: nothing in a release build, which has none of this. In a
  debug build with neither showing, a few comparisons a frame: no draw, no
  pass, no allocation. They are drawn at the end of the game's own swapchain
  pass (`src/engine_overlay.h`), so there is never a second pass.
  Measured in Carbon Rally on a Galaxy A23, the slowest lab phone, at
  2408x1080 (2026-12-26): 2 µs of CPU a frame with neither showing; 0.12 ms for
  the dot; 0.04 ms of CPU and about 0.6 ms of GPU for each of the ten frames of
  a flash. None of it could be told from the frame time's own wander (15 to
  18 ms with or without); the GPU figure is from drawing forty and eighty
  flashes in one frame.
- **Pictures**: `screenshot_app {max_side, format: "jpeg", quality}` returns
  a box-filtered, downscaled JPEG.
- **Checks without a room**: over a proved dial-in, from a caller with
  spyder's local credential,
  `commentary_set {on: true, source: "feed"}` opens no device;
  `commentary_feed {pcm}` then takes audio through the same detector, so
  silence in it sends nothing.

Pushes (app to spyder):

| Method | Params |
|---|---|
| `mic_state` | `state` (`ready`, `listening`, `off`, `denied`, `error`), `source`, `rate`, `frame_ms`, `wall_ms`, `error` |
| `mic_speech` | `on`, `t_ms` |
| `mic` | `seq`, `t_ms`, `pcm` (3200 bytes: 100 ms) |
| `mic_context` | `t_ms`, `state` (the slice's value) |

Methods (Mac to app): `commentary_heard`, `commentary_set`,
`commentary_status`, `commentary_feed`, `commentary_command`,
`commentary_clip` (the last video, or the named one while its file is
kept, or the part of it that `{name, offset, limit}` ask for: `format: "mp4"`, `name`, `t_ms`, `seconds`, `ms`, `width`,
`height`, `bytes` in all, `offset`, `data`), `screenshot_app`.

## Spoken commands

`src/commentary_commands.*` (which words are a command, and when),
`src/commentary_ears*` and `android-shared/src/debug/java/ge/GeCommandEars.java`
(the recogniser), 🎯T257. Debug builds only, like the rest.

Say one while playing. It acts within about half a second of the last word,
with no network, and a line near the bottom of the screen says what it did.
**"What can I say"** lists every command there is.

| Say | What it does |
|---|---|
| take a screenshot | Keeps the frame, at full size on the device and for the next note (below) |
| take a video ten seconds (or "take a ten second video", "record ten seconds"; any number, said or in digits; "take a video" alone is 10 s) | Films the game's own frames for that long, 30 s at most (it says so when more was asked), as H.264 in an MP4 no wider than 960 px, and sends it to the listener when it ends (below). One at a time |
| stop recording | Ends the video now and keeps what there is |
| show / hide game stats | The performance HUD: frame time, fps, and the line the game gives `ge::debug::setHudProvider`. Works in a game that never draws `ge::debug` |
| show / hide debug drawing (or "wireframe", "physics shapes") | `ge::debug`'s overlay. A game that draws none is told so |
| pause / resume the game; next frame | The engine's time control, the same as `app_pause` and `app_step` |
| slow motion; double speed; normal speed | Quarter speed, twice, and back |
| mute / unmute the game | The game's sound |
| microphone off | Mutes the microphone. Only holding three fingers down for a second turns it on again, and it stays off across launches until then |
| what can I say | The list, five lines at a time, "(1 of 2)" after the first, each up long enough to read |

Each has a few other wordings: `engineCommands()` in `src/commentary.cpp`, or
`commentary_command {}` over the app channel, which lists the game's too.

### A game's own

```cpp
#include <ge/commentary.h>

ge::commentary::addCommand({
    .id = "go_to_lava",
    .phrases = {"go to lava", "take me to the lava"},
    .run = [&] { game.warpToLava(); return "Beside the lava"; },
});
```

- `run` is called on the game thread, between frames. What it returns is
  shown on screen; an empty string shows the first phrase.
- What `run` captures must live until the command is removed or replaced, or
  `ge::run` ends: the host clears the game's commands just before
  `onShutdown`. When `removeCommand` returns, the handler is not running and
  will not run again. A handler that uses what the factory makes must allow
  for a game that is not there yet.
- `.disruptive = true` for one that moves the player or ends the run: it acts
  only once the speaker has plainly finished (below).
- Phrases are two words or more, or one of at least seven letters. Choose
  ones nobody says by themselves while talking about the game.
- A refused command (too short, or a phrase another command has) returns
  false and says why in the log and on screen.
- The id of an engine command replaces it. `removeCommand(id)` takes one
  away, and `commands()` lists them.
- `ge::commentary::toast(text)` shows a line for something else.
- In a release build all of it is empty; put the registration under
  `#ifndef NDEBUG` so the phrases are not in the binary either.

Carbon Rally's are in `addVoiceCommands` in its `src/main.cpp`.

### How a command is told from talk

Speech is held on the device while the device's own recogniser writes it
down, and settles one of three ways:

- **A command**: the words are a whole phrase, and there have been 300 ms
  without a voice. "Take a screenshot" is one; "take a screenshot of the
  bridge" is a note. Case, articles, a leading "okay" or "can you" and a
  trailing "please" do not matter; a leading "so", "and" or "right" does,
  because it joins a remark to the one before. It acts at once, and none of
  its audio is sent.
- **A command whose words begin another** ("take a video" ... "five seconds",
  "slow motion" ... "off") waits for the end of the speech, 700 ms after the
  last voice, so a pause in the middle does not run the wrong one. So does a
  phrase that ends in a number ("level twenty" ... "five"). The rule is
  `mayGoOn` in `src/commentary_commands.cpp`; it holds for a game's phrases too.
- **A disruptive command** (restart, the warps, a change of stage, microphone
  off) waits for the end of the speech, 700 ms after the last voice, so
  "restart the game ... takes too long" is a note unless the pause is longer
  than that.
- **Another reading**: the recogniser gives up to five, likeliest first. In
  its final answer, one of the others that is a whole phrase, letter for
  letter, counts too. An empty final answer keeps the readings already given.
- **Misheard**: the recogniser has given a final reading, no reading is a phrase, and the
  likeliest is one letter off one: eight letters or more, the same first
  letter, and nearer to it than to any other command. Two letters may be off
  in a phrase of twelve or more, one of them at most in its last word, which
  is where commands differ. "Paused the game" pauses; "give me a boat" is a
  note.
- **A note**: the recogniser's words describe something else, the speaker
  carries on after the recogniser stops, the speech has reached 3.5 s, or
  capture stops before a command is complete. The held audio goes out with
  its own times. When capture stops between frames, the last frame is padded
  with silence.
- **Not made out**: the recogniser failed, wrote nothing, or got no further
  than "take a". It is sent as a note, so no remark is lost, and the screen says
  "No command heard: sent as a note" if it was short enough to have been one.

**Commands have no fallback** (owner's ruling, 2026-12-26). A command is heard
by the device's own recogniser or not at all: nothing on the Mac, and no other
model, ever acts on one. **Notes do not depend on it**: they go out on every
platform, and in silence. While the device has no recogniser, the availability
check is pending, or three recognition attempts in a row failed or timed out, commands are off: the dot
has an amber ring, "VOICE COMMANDS OFF: no on-device speech recogniser" is
beside it whenever speech goes out, and a line says it once. "Take a screenshot"
said then does nothing on the device, and does not flash. Nothing there can tell
it from a remark, so it is sent as one, like everything said.

The flash means "heard" for the same reason: on the Fold a note's own picture
flashed eight seconds after "take a screenshot", and the owner took it for the
answer.

Android 11 and later hide the recogniser from an app whose manifest does not
name it: ge's shared debug manifest has the `RecognitionService` query. Without
it some phones showed it all the same (Android lets two apps see each other for
a while once one has touched the other), and others said they had none.

What the device itself says (review mode reading a step aloud) is never a
command, nor a note: the detector is held shut meanwhile.

### What the agent sees

- The next note's state line begins with what was done:
  `Voice commands=00:42 show game stats, 00:51 take a screenshot`.
- **A screenshot goes with the next note**, in place of the picture that
  note would have had, captioned "Asked for at 00:51". Up to three share one
  picture. If nothing more is said it stays on the device, as
  `playtest-shot-N.jpg` in the app's own files (the last 20).
  `screenshot_app {fresh: true}` skips it and takes one now.
- **A video goes with the next note** too. While any wait, the note's
  state carries `Video clip`: each one waiting, oldest first, `; ` between
  ("playtest-clip-20261228-221442-9f3a01c7.mp4, 10 s, asked for at 00:51").
  A second video made before the first was fetched does not take its place.
  A listener that sees it fetches each clip with `commentary_clip`
  and posts it with that note as an MP4 attachment. `{offset, limit}` ask for
  a part (spyder caps what a dial-in app may answer at 256 KiB a call, so a
  listener asks in parts of 160 KiB), and `{name}` says
  which video it is: no two share a name, in one run of the app or another,
  any of the last 5 made is given by its name (a name no longer kept is
  refused), and past the first byte the name must be given. Once its last byte has been given it is not told again.
  It is also kept on the device under that name in the app's own files (the
  last 5, by date); if nothing more is said, or nobody is
  listening, it stays there, and the line on screen says so. The clip is
  as long as was asked by the clock: a game that drew little has its last
  frame held. It has no sound yet. `src/commentary_clip*` and
  `android-shared/src/debug/java/ge/GeClipRecorder.java` (MediaCodec and
  MediaMuxer); a platform without an encoder (iOS, desktop, web) answers
  "Video failed: no video encoder here yet".
- **One recording is one object** (`Recorder::Recording`): what was asked for,
  its unique name, its frames and its encoder live in it from the command until
  its file has been told of, and nothing about a recording is kept elsewhere.
  Until then another is refused, so no answer can be taken for another's. It
  removes only a file it made itself.
- **A capture is a row**: "take a screenshot" and "take a video" are the two
  rows of `captures()` in `src/commentary.cpp`, which share the date, the
  flash and the number said. A phrase holds a number as `{n}`
  (`Command::runWith`), for a game's commands too.
- The device log says what was heard, and how long it took:
  `commentary: command pause at 00:42, heard as "Pause the game", "Paws the
  game", acted on 303 ms after the last word`, or `commentary: a note at 00:42,
  heard here as "..."`, with every reading. `commentary_status` has the last of
  each.

### From the last word to the flash

2026-12-26, "take a screenshot" and its variants in six macOS `say` voices, fed
as data to Carbon Rally's dev build, cold starts included:

| Last word to | S24 (Android 17), 22 phrases: median | slowest | Tab A9, 21 phrases: median | slowest |
|---|---|---|---|---|
| recognised | 0.32 s | 0.77 s | 0.35 s | 0.77 s |
| flash on screen | 0.35 s | 0.80 s | 0.48 s | 0.95 s |
| picture saved | 0.39 s | 0.84 s | 0.45 s | 0.90 s |

300 ms of it is the quiet that shows the phrase is finished. The frame after
the command is the picture's, drawn without the flash, and the flash is on the
next one.

### Which devices

Android 13 and later, with the system's on-device recogniser
(`SpeechRecognizer.createOnDeviceSpeechRecognizer`; Google's on Pixels and
on the lab's Samsung and ASUS devices). It is fed the audio the detector
already has, so it never opens the microphone itself, chimes, or sends
anything anywhere. The commands are English.

**iPhone, iPad and Mac have no commands yet**: everything said there is a note,
as on any device without that recogniser. `commentary_status` says why under
`commands`.

A command needs the open microphone, and that needs a listener: while the
mark says "not heard", nothing is heard here either.

## Who may open it

The app channel is a plain TCP connection to an address. A dev build dials
its baked address, a tailnet name, from whatever network the phone is on:
with the tailnet down, that name is looked up through a stranger's DNS, and
whoever answers can say it is spyder. So the app takes nothing on the
answerer's word (`src/peer_proof.h`, spyder's `internal/appchannel/peerproof.go`):

- Each Mac's spyder has an Ed25519 key pair. The private half is
  `~/.spyder/app-channel-key`, mode 0600, made once and never leaving the
  Mac. `make ge/android` bakes the public half (`spyder app-channel-key`) into
  the debug build beside the address, as the resource `ge_spyder_key`; a
  build with an address and no key fails. A release build has neither, and
  the release checks look for both.
- The app's hello carries 32 fresh random bytes. Spyder's answer signs them,
  with the app's bundle id and the connection's role: `dial-in:tailnet` (a
  device spyder knows by its tailnet identity), `dial-in:local` (loopback, or
  an address its owner listed) or `launch`.
- The app judges the first answer only, once per connection. Another key's
  signature, one seen on an earlier connection, and one for another role are
  all no proof.

It is a signature and not a shared key with a MAC because the app's half sits
in an APK, which every other app on the phone can read: a MAC key there would
let any of them, or anyone the APK was passed to, answer as spyder. The proof
is on the connection and not on each lease because the same peer is served
more than the lease, and one gate covers every method, those a game registers
itself included.

| What the channel serves | Dial-in, `dial-in:tailnet` | Dial-in, `dial-in:local` | Dial-in, no proof | Launch, build with a key | Launch, build without one |
|---|---|---|---|---|---|
| `commentary_heard`, `_set`, `_feed`, and any `commentary_*` added later | yes | no | no | no | no |
| Everything else: `input_inject`, sensors, `screenshot_app`, `state_query`, `save_state`, `restore_state`, tweaks, metrics, time control, lifecycle, `quit`, audio mute, review mode, `commentary_status`, the game's own methods | yes | yes | no | with a `launch` proof | yes |
| What the app pushes: log, perf, `mic_*` | yes | yes | no | with a `launch` proof | yes |
| `ping` | yes | yes | yes | yes | yes |
| The self-updater (`build_offer`, `build_chunk`) | yes | yes | yes | no | no |

- **A launch never gets the microphone**, as it never gets the self-updater:
  it may name any listener. The game shows "opened by spyder, reopen to talk".
- **A launch to a build without a key** (desktop, simulator, a lab iPhone)
  keeps the other powers unproved: whoever can start a dev build with an
  address (adb's shell, the parent process) can already send it input and
  take its picture.
- **The self-updater needs no proof** because the update has its own: Android
  installs only an APK by the same signer with a higher version
  (`ge.GeDevUpdate`). It is also how a build with an old key is replaced
  after the key changes. An unproved peer can waste a download, no more.
- The hello itself (app name, version, bundle id, device model, method and
  slice names) goes to whoever answers.
- The connection is not encrypted by the app. The tailnet encrypts it, and a
  peer that is not on it cannot get a `dial-in:tailnet` signature to relay:
  spyder signs that only for a device Tailscale itself vouches for.

A phone whose spyder is too old to sign, or that was built by another Mac,
shows "Mac not recognised", and every method answers -32005 (spyder's own refusal of a
caller without the owner's credential is -32004).

## The road (spyder)

`internal/appchannel/commentary.go`, `internal/rest/commentary.go`.

- A session's `mic*` pushes are appended to one ordered, bounded stream
  (4 MiB, about two minutes of one app's speech). A reader that falls behind
  past that is told how many events it missed.
- `GET /api/v1/commentary_stream`, `POST /api/v1/commentary_heard` and
  `GET /api/v1/commentary_screenshot` answer only a caller that sends the
  daemon's local credential (`X-Spyder-Local-Auth`, from the owner-only
  file `~/.spyder/local-auth`); anyone else gets 403.
- Audio is taken only from peers the Mac can vouch for: a loopback listener
  or a dial-in from a tailnet node. A LAN listener is refused. Of the two the
  app now asks for a listener only on the second, so an app that never dials
  in (a simulator, a desktop build, an iPhone build today) is not heard.
- Its answer to the app's hello carries the proof above.

## The service (Jevons)

`internal/service/commentary.go`; Jevons' `docs/design/commentary.md`. Off
unless `jevons.json` has:

```json
"commentary": {
  "threads": { "com.squz.carbonrally": "<T3 thread id>" },
  "devices": ["A9 tablet"],
  "pause_seconds": 6,
  "hold_seconds": 45
}
```

- **Destination.** One thread per game, by app id. A game with no entry is
  told "no thread for this game". `devices`, when set, names the only devices
  that may be heard, so a lab device running a dev build does not send its
  room anywhere.
- **Streams.** Soniox bills the whole time a stream is open, so a stream
  opens when speech starts and ends when a pause passes 3 s (fed silence in
  between, so a mid-thought pause does not pay for a new stream's start).
- **Batches.** Notes go out after a pause of `pause_seconds` (6), or once the
  oldest has waited `hold_seconds` (45) of continuous talk. Each send
  carries a request id from the session and the first note's time.
- **Pictures.** The first attempt at each batch carries a JPEG of the game
  taken at that moment (480 px on the long side, quality 60), uploaded as a
  T3 attachment, so the thread's agent sees it. A retry is text only (an
  attachment send has no request id to make it safe to repeat).
- **Notes.** Each has its time into the session and the game's state at the
  moment it began, as one line of the slice's plain values.
- **Notice.** One keyed notice per game (`notice:commentary/<app id>`),
  counting the comments and naming the thread.
- **Budget.** Audio, and each stream's start message, are charged to the
  month's Soniox budget, the one dictation uses ($30).

## When it fails

| What goes wrong | The device shows | Also |
|---|---|---|
| Jevons down or restarting | Not heard: Jevons not answering, within 3.5 s; microphone closed | It reads on from `commentary.json` when back |
| spyder down | Not heard: spyder not connected | Every app reconnects when it is back |
| No thread for the game | Not heard: no thread for this game | Warning notice naming the app id |
| Device not in `devices` | Not heard: device not set up | |
| Budget spent, or no Soniox key | Not heard: budget spent / no speech key | Warning notice |
| Soniox unreachable or refusing | Not heard: transcription failing | Retried, further apart each time |
| Soniox falling behind by 6 s | Not heard: transcription not keeping up | |
| T3 not taking notes (3 tries) | Not heard: thread not taking notes | Notes kept and retried under the same id |
| Microphone refused or failed | Not heard: microphone not allowed / failed | Muting and unmuting asks again |
| What answered the dial is not the owner's spyder | Not heard: Mac not recognised | A warning in the app's own log says which way the proof failed |
| Spyder launched the app | Not heard: opened by spyder, reopen to talk | |
| The mute cannot be saved | Muted for this run | An error in the log and in `commentary_status` |
| Owner mutes | Muted | The words already said are sent |
| The device has no recogniser | Voice commands off: no on-device speech recogniser | Everything said is a note; asked again every 3 s |
| The device's recogniser fails | "No command heard: sent as a note" | Three times in a row: Voice commands off: speech recognition is failing. Everything said is a note; tried again after 10 s |
| The device's recogniser does not say whether it is there | Voice commands off: speech recogniser not answering | The microphone opens after 1 s all the same |
| A screenshot cannot be taken | "Screenshot failed" | |
| A video cannot be made (no encoder, the encoder fails, nothing was drawn for 3 s) | "Video failed: " and the reason, for 5 s | No file is kept; `commentary_status` has the reason in `clip.error` |
| The screen folds or turns while a video is filmed | "Video 4 s (ended early: the screen changed shape): ..." | What was filmed is kept and sent |
| The game leaves the screen while a video is filmed | On return: "Video 4 s (ended early: the game left the screen): ..." | The file is finished at once, up to the last frame, and sent with the next note |
| The encoder will not hold the last frame to the end | "Video 4 s (ended early: " and its reason | The shorter clip is kept and sent |
| A video grows to 11 MiB | "Video 22 s (ended early: it is as big as can be sent): ..." | What was filmed is kept and sent: 12 MiB is the most that is |
| A video is asked for while one is filmed | "Already recording: 6 s left" | |
| A video is asked for while the last is being saved | "Still saving the last video: say it again" | |
| A video is over 12 MiB all the same | "... too big to send, kept on the device" | |
| Two numbers are said for one ("ten twenty seconds", "1.5 seconds") | "No command heard: sent as a note", or just a note | Neither is guessed at |
| The game was stopped for more than 5 s when a command was heard | `Too late for "restart the game": say it again` | It is not run |
| A game's command throws | "Failed: go to lava" | The reason is in the log |
| Nobody listens any more while the game is paused or slowed by voice | "Normal speed: nobody is listening", under what ended it ("Microphone off") | The game goes back to normal speed: no spoken "resume" could be heard |

## Measured

### Voice detection

`tools/commentary-vad-eval.cpp` mixes speech clips with squz game audio at a
given speaker-to-microphone coupling and runs the device's exact path
(detector, framing, pre-roll, duck) over 30 minutes a scene. The speech is
ten macOS `say` sentences, not the owner's voice; the game audio is eight
squz music and effect files plus a synthetic engine buzz. Utterances are
8–25 s apart.

| Scene | Speech missed | Play time sent | Bursts a minute |
|---|---|---|---|
| Quiet room, owner talking | 0.0% | 17.5% | 3.5 |
| Quiet room, owner talking softly (−32 dBFS) | 0.0% | 15.7% | 3.2 |
| Game only, speaker −30 dB at the mic | — | 0.0% | 0 |
| Game only, speaker −20 dB | — | 0.0% | 0 |
| Game only, speaker −10 dB (phone speaker near the mic) | — | 0.0% | 0 |
| Game only, −20 dB, without the output reference | — | 77% | 36 |
| Game and owner, −30 dB | 0.0% | 15.9% | 3.2 |
| Game and owner, −20 dB | 0.2% | 16.5% | 3.2 |
| Game and owner, −10 dB | 10.9% | 13.9% | 2.9 |
| Game and owner softly, −20 dB | 33.6% | 10.7% | 2.5 |

- **False triggers from the game: none** at any coupling, as long as the
  detector knows the game's output level. Without that reference the game's
  sound is sent three quarters of the time: the postmix tap is what makes
  "on by default" affordable.
- **Misses** grow when the owner is quiet against a loud game: speaking
  softly over a game at −20 dB coupling loses a third of the speech (mostly
  the quiet ends of words). Ducking helps only after speech is detected.
- Pre-roll and hangover cover the first and last syllables: in quiet scenes
  nothing is missed.

### Spoken commands

2026-12-25, Carbon Rally's dev build, two lab devices reserved through
spyder at media volume 0, speech injected as data (`commentary_feed`) in real
time. The speech is six macOS `say` voices (Australian, British, American,
Irish, Indian, South African), **not the owner's voice and not through a
microphone**; on the A9 it has steady noise under it. 468 utterances a
device.

"Before" is the same utterances under the first rules: one reading, a quarter
of the letters wrong allowed, 300 ms for every command.

| | ASUS phone (Snapdragon 8 Elite), clean: before | now | Tab A9 (cheap tablet), noise: before | now |
|---|---|---|---|---|
| Commands heard, of 168 | 157 (93%) | 159 (95%) | 157 (93%) | 156 (93%) |
| Taken for another command | 0 | 0 | 0 | 0 |
| Last word to action, median | 0.33 s | 0.39 s | 0.40 s | 0.49 s |
| the slowest tenth, from | 0.66 s | 0.79 s | 0.74 s | 0.81 s |
| slowest | 0.82 s | 0.81 s | 0.92 s | 0.86 s |
| False triggers: play-test talk, of 120 | 0 | 0 | 0 | 0 |
| False triggers: talk that holds a command's words, of 72 | 0 | 0 | 0 | 0 |
| False triggers: short remarks, of 90 | 3 | 0 | 1 | 0 |
| False triggers: a command, a half-second pause, then more talk, of 18 | 16 | 13 | 18 | 13 |

- 300 ms of the time is the quiet that shows the phrase is finished. The
  median is up because the restart, the warps and the stages now take about
  0.8 s; the others are at 0.31 s on the phone and 0.40 s on the tablet.
- The other readings make up for the stricter spelling: "Close the game" was
  also read "Pause the game", "Hey go to lover" also "Hey go to lava". A
  command still missed ("Restock the game", "Hard stats") goes out as a note,
  and can be said again or in another of its wordings.
- The short remarks were chosen to sound like commands. "Give me a boat",
  the one that used to give a boost, is a note in all six cases.
- **A pause in the middle of a sentence can still fire a command**: "Slow
  motion ... would be good there" did, after half a second (since then "slow
  motion" waits 700 ms, as it begins "slow motion off"). Of those that
  move the player or restart, "restart the game" fell from five of the six to two
  and "go to lava" from five to none; "next stage ... has the wrong colour",
  with a pause of 600 ms and a soft "h" after it, still fires in all six. The rest goes
  out as a note, and the note says the command was done.
- A note's audio now leaves the device about 2.7 s after the words begin (at
  most 4.5 s), where it used to leave at once. Its times are unchanged.

### Cost

Soniox at Jevons' prices (`voicebudget.go`: audio $0.12 an hour of stream;
text 0.3 tokens a character at $4 a million; a commentary stream's start
message is 306 characters, about $0.00037, or 11 s of audio), per hour of
play:

| Scene | Always streaming | A stream per burst | Stream kept over pauses < 3 s (built) |
|---|---|---|---|
| Quiet room, owner talking | $0.120 | $0.097 | $0.118 |
| Game and owner, −20 dB | $0.120 | $0.091 | $0.110 |
| Game only (nobody talking) | $0.120 | $0.000 | $0.000 |

- A quiet game costs nothing; always streaming costs $0.12 an hour whether
  anyone talks or not.
- While the owner talks, the cost is dominated by start messages, not
  audio (about 10 s of audio a minute is sent). The test sentences have
  long gaps, so keeping a stream over 3 s pauses costs a little more here;
  real talk has mid-thought pauses of a second or two, each of which would
  otherwise open a new stream.
- Jevons charges the whole start message (configuration included) as
  context. Soniox's own charge is probably for the context alone; the
  figures above are what the budget sees.
- An hour of play a day with talk throughout is about $3.50 a month of the
  $30 budget; the thread's agent taking a turn per batch costs far more.

### The real room

30 s of the device lab's room on the Tab A9's microphone, game at volume
0, measured as levels and pitch and never played: −60 to −40 dBFS, a quarter
of the 10 ms frames voiced at 70–230 Hz, which is talk or media across the
room. With the first floor (−62 dBFS) the detector was active 93% of the
time and sent 307 frames in 30 s. At −45 dBFS the same capture is active
14% of the time, the speech clips above are unchanged, and the next two
minutes of the live room sent nothing. How loud the owner's own voice
reads on each device is not measured yet; −45 is the knee of this one
capture.

### Pictures

480 px on the long side at JPEG quality 60, box-filtered by a whole factor:
446×266 on the Tab A9's 1340×800 screen, 5.2–6.9 KB a note, measured over
nine notes. The 190 KB limit is far off.

## Seen working

2026-12-23, Samsung Tab A9 (SM-X110, USB), reserved through spyder,
media volume 0, a spyder built from the branch on its own port and data
directory, and the keyless `jevons commentary-lab` beside it. Speech was
injected as data (`commentary_feed`, macOS `say` clips); the real
microphone was measured, never played.

| What | Seen |
|---|---|
| No listener | Amber dot under the restart button, "NOT HEARD: Jevons not answering"; microphone closed |
| Listener starts | Leased in 0.2–0.6 s; dim red dot, "MIC ON" for 2.5 s |
| Speech fed | Bright red dot; game ducked to 0.25 while sending; 3 s of silence fed sent nothing |
| Two sentences 2 s apart | One stream, one note; times right across the pause |
| Sentences 9 s apart | A note each, written 7.4 s after the speech ended (0.7 s hangover, 6 s pause) |
| Each note | Time into the session, the game's `commentary` slice, a 5–7 KB JPEG |
| Listener killed | "NOT HEARD: Jevons not answering" 3.4 s later; microphone closed |
| Listener refuses (`-refuse "budget spent"`) | "NOT HEARD: budget spent" at once; feeding refused |
| Three-finger tap, before the hold to unmute (as SDL finger events through `input_inject`) | Muted in 0.05 s, grey dot, "MIC OFF"; a second tap unmutes |
| Real microphone, lab room | 0 frames in 2 minutes at the −45 dBFS floor (307 in 30 s at −62) |

2026-12-25, Galaxy S21 Ultra (SM-G9980, USB), Your World Dev built with a
throwaway key, media volume 0, a lab peer made of spyder's own app-channel
code at the baked address. What Android itself says of the microphone is
`appops get <package> RECORD_AUDIO`.

| What | Seen |
|---|---|
| Peer signs with another key; peer sends no proof; peer replays the proof of an earlier connection | Lease, `commentary_status`, `screenshot_app` refused by the app (wrong key: also `input_inject`, `state_query`, `commentary_set`); Android records no use of the microphone; "NOT HEARD: Mac not recognised" |
| Peer relays a genuine launch proof | The same refusals |
| The right key | Leased; Android: running |
| The peer changes to an impostor while the microphone is open | Android: stopped |
| Home, then back | Android: stopped, then running again |
| Three real fingers tapped; tapped again; held 1.3 s | Muted; still muted; listening |
| Muted, updated to a higher version, reopened | Still muted, microphone closed under a live lease; a hold unmutes |
| A review step read aloud (at volume 0) | Amber ring, "MIC WAITS: reading aloud" |

Found on the device and fixed: the audio clock restarted at every open, so
notes from two listens shared times and game states; RECORD_AUDIO was in
the game template's own debug manifest, which existing games never had (and
which, by the init script's rule, would have dropped the shared one); a
stream kept over a pause restarted the pause timer; a white label was
unreadable on snow (it now has a dark backing); the room fired the
detector (the −45 dBFS floor).

Not seen on a device: iOS (the usage string is tested in the plist
builder; no lab iPhone run), the real T3 attachment reaching a thread's
agent (the lab writes files; Jevons' send path is tested against a fake
T3), and real Soniox (the lab's recogniser is a stand-in).

## Owner's voice

Jevons 2583e85cb checks that a dictation is the owner's voice by pitch. The
detector here computes pitch for every voiced frame already, so running the
same check on the device would cost nothing. It is not worth running as a
gate there: a borderline frame would clip or delay the owner's own words,
and the check cannot tell the owner from someone of a similar pitch. What is
worth doing is to send each burst's median pitch along with it, so Jevons can
label speakers it doubts. That is a small change and not built.

## What is built

| Repo | Branch | Commits |
|---|---|---|
| ge | `commentary-mic` (on `master`) | capture, docs; voice detection, lease, duck, pictures; detector compiled out of store builds; device fixes (one clock, the floor, the shared permission) |
| ge | `voice-commands` (on `integrate/commentary-mic`) | spoken commands, their screenshots and on-screen lines |
| carbonrally | `commentary-mic` (on `master`) | the mark and the `commentary` slice, ge pinned to the branch |
| carbonrally | `voice-commands` (on `shield-pickup`) | its own spoken commands, where the game stats go |
| spyder | `commentary-mic` (on `master`) | stream, endpoint, trust rule; heard and screenshot calls, `mic_speech` |
| jevons | `jevons/commentary` (from `jevons/live`) | transcriber, config, tests; leases, bursts, pictures, keyless lab; linger |

## Before it goes live

Needs a security review. Phase 1 listed seven items; their state:

1. **Words from a microphone become text in a thread whose agent has
   tools.** Open. The microphone now listens by default in a dev build, so
   anyone in the room can be transcribed when they speak. Mitigated: the
   message says it is machine-transcribed play-test notes; `devices`
   limits which devices are heard; the game's own sound is not sent.
2. **The remote microphone switch.** Narrowed: the microphone opens only
   while Jevons holds a lease, the mark shows it, and the app takes a lease
   only from the spyder whose key it was built with, on its own dial-in, over
   the tailnet ("Who may open it"). Still open, by design: a process that can
   read `~/.spyder` (the owner's own account) can send a lease through spyder
   or sign as it.
3. **A new audio endpoint.** Open, now with two more calls (heard,
   screenshot), all behind the local credential.
4. **Jevons reads spyder's local credential file.** Open, unchanged.
5. **The second key holder.** Closed: `jevons commentary-lab` holds no keys
   (stand-in recogniser, notes to files); a test fails if its source reads
   one.
6. **The shared budget.** Changed: silence costs nothing; talk costs as
   above.
7. **The Android permission.** Narrowed: `RECORD_AUDIO` is in ge's shared
   debug manifest only, and the release check now fails a store APK or AAB
   that holds it without the game declaring it. iOS adds the usage string
   to dev plists only (tested both ways).
