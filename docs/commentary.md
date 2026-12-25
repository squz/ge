# Play-test commentary

Talk while you play a development build. What you say reaches the thread
that works on that game as play-test notes, each with the moment it was
said, what the game was doing, and a small picture of the screen.

It is commentary, not a chat: nothing comes back to the device, and there is
no transcript on screen. There is nothing to turn on: a debug build listens
whenever someone on the Mac is listening, and sends audio only while you
speak.

Status (2026-12-23): phase 2 (voice detection, the heard lease, ducking,
pictures) is on branches in four repositories and gated; see "What is
built". It is not enabled on the owner's devices or in the running Jevons
service, and needs a security review first ("Before it goes live").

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
| The app (ge, debug builds only) | Opens the microphone while it holds a lease, detects speech, sends only speech as 16 kHz mono PCM in 100 ms frames with the game's state, ducks the game while sending, draws nothing itself | A speech key, a transcription library, a network connection of its own |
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

- **On by default** in debug builds, whenever the app channel is up. While
  nobody holds a lease, the app announces `mic_state: ready` every 3 s and
  keeps the microphone closed.
- **Mute** with a three-finger tap (exactly three fingers, down and up
  within 600 ms, barely moving). Tap again to unmute. Muting closes the
  microphone at once. The mute is the owner's: `commentary_set {on: false}`
  mutes from the Mac, and nothing on the Mac unmutes. `commentary_set
  {on: true}` on a muted app is refused, and a three-finger tap injected
  through `input_inject` can mute but not unmute (`detect::MuteTap`). The
  mute lasts for the run of the app: a relaunch starts unmuted.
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
  utterance holds the microphone for at most a minute.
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
- **The mark** is the game's to draw, from `ge::commentary::status()`:
  `Muted`, `Listening` (heard, quiet), `Sending` (heard, speech going out),
  `NotHeard` with a reason, or `None` (no app channel, or the first 5 s
  while Jevons is asked). `age` is the time since the heard state last
  changed, for a word that shows briefly.
- **Pictures**: `screenshot_app {max_side, format: "jpeg", quality}` returns
  a box-filtered, downscaled JPEG.
- **Checks without a room**: `commentary_set {on: true, source: "feed"}`
  opens no device; `commentary_feed {pcm}` then takes audio through the same
  detector, so silence in it sends nothing.

Carbon Rally draws the mark under the restart button: a dim red dot while
heard and quiet, a bright, larger one while speech goes out, grey with
"MIC OFF" when muted, amber with "NOT HEARD: <reason>" when nobody is
listening. A word shows for a few seconds after a change; then only the dot.

Pushes (app to spyder):

| Method | Params |
|---|---|
| `mic_state` | `state` (`ready`, `listening`, `off`, `denied`, `error`), `source`, `rate`, `frame_ms`, `wall_ms`, `error` |
| `mic_speech` | `on`, `t_ms` |
| `mic` | `seq`, `t_ms`, `pcm` (3200 bytes: 100 ms) |
| `mic_context` | `t_ms`, `state` (the slice's value) |

Methods (Mac to app): `commentary_heard`, `commentary_set`,
`commentary_status`, `commentary_feed`, `screenshot_app`.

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
  (a simulator, a desktop build, a USB device through `adb reverse`) or a
  dial-in session the dial-in port authorized (a tailnet node; how a
  physical iPhone reaches the Mac). A LAN listener is refused.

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
| Budget spent, or no key | Not heard: budget spent / no speech key | Warning notice |
| Soniox unreachable or refusing | Not heard: transcription failing | Retried, further apart each time |
| Soniox falling behind by 6 s | Not heard: transcription not keeping up | |
| T3 not taking notes (3 tries) | Not heard: thread not taking notes | Notes kept and retried under the same id |
| Microphone refused or failed | Not heard: microphone not allowed / failed | Unmute asks again |
| Owner mutes | Muted | The words already said are sent |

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
| Three-finger tap (as SDL finger events through `input_inject`) | Muted in 0.05 s, grey dot, "MIC OFF"; a second tap unmutes |
| Real microphone, lab room | 0 frames in 2 minutes at the −45 dBFS floor (307 in 30 s at −62) |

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
| carbonrally | `commentary-mic` (on `master`) | the mark and the `commentary` slice, ge pinned to the branch |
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
   while Jevons holds a lease, and the mark shows it; a process that can
   call spyder with the local credential could still forge a lease.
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
