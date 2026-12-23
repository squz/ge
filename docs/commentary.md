# Play-test commentary

Talk while you play a development build. What you say reaches the thread
that works on that game as play-test notes, each with the moment it was said
and what the game was doing.

It is commentary, not a chat: nothing comes back to the device, and there is
no transcript on screen.

Status (2026-12-23): a first slice works end to end on a desktop build and on
a lab Android tablet, on branches in three repositories. It is not enabled on
the owner's devices or in the running Jevons service. See "What is built" and
"Before it goes live".

## The path

```
 device (dev build)                 Mac
 ┌──────────────────┐   app channel   ┌─────────┐  loopback HTTP   ┌──────────────┐
 │ ge::commentary   │ ──────────────▶ │ spyder  │ ───────────────▶ │ Jevons       │
 │ mic → 16 kHz PCM │  mic, mic_state │ bounded │ commentary_stream│ service      │
 │ + game state 1/s │  mic_context    │ stream  │ (owner only)     │              │
 └──────────────────┘                 └─────────┘                  └──────┬───────┘
                                                        Soniox (words) ◀──┤
                                                        T3 thread (notes) ◀┤
                                                        notice (count)  ◀──┘
```

| Where | What runs | What it must never hold |
|---|---|---|
| The app (ge, debug builds only) | Opens the microphone, cuts 16 kHz mono 16-bit PCM into tenth-of-a-second frames, pushes them and the game's state over the app channel it already has | A speech key, a transcription library, a network connection of its own |
| spyder | Files the pushes in a bounded in-memory stream and serves it to a caller holding its local credential | A speech key. It does not transcribe |
| Jevons service | Reads the stream, sends audio to Soniox with the service's key and monthly budget, cuts words into utterances, sends batches to the game's thread, keeps one notice per game | Nothing new: the key and the T3 sign-in are the ones it already has |

Transcription lives in the Jevons service (owner's decision, 2026-12-23), so
the Soniox key stays in one place. The service reuses its provider code
(`internal/voice`: the Soniox stream, pacing, timed tokens, speaker labels)
and its budget (`reserve`, `chargeContext`, `recognitionStatus`). It does not
reuse the dictation state machine in `voice.go`: that one is built around a
paired device's five-minute dictation over sqlpipe, with a draft and "say it
again" recovery, none of which fits an hour of commentary.

## The app side (ge)

`include/ge/commentary.h`, `src/commentary.cpp`. All of it is compiled out
under `NDEBUG`; a release build has two empty functions and never asks for
the microphone. `RECORD_AUDIO` is declared in the debug manifest only
(`tools/android-template/app/src/debug/AndroidManifest.xml`).

- Off by default. Turned on from the Mac (`commentary_set {on: true}` through
  spyder's `app_call`) or by the app (`ge::commentary::setListening`, for a
  gesture).
- The permission prompt appears the first time commentary is turned on, never
  at launch. Opening the device happens on its own thread because SDL blocks
  until the owner answers.
- `ge::commentary::listening()` is true while audio is being sent. The game
  draws its own mark; the engine draws nothing. Carbon Rally draws a 7-point
  red square at the top right.
- The microphone closes when the app channel drops. It is never open with
  nobody on the other end.
- Once a second while listening, the game's state rides along: its
  `commentary` state slice if it registered one, else its `game` slice.
- `commentary_set {source: "feed"}` opens no device and takes its audio from
  `commentary_feed`, so a check can run without recording a room.

Pushes (app to spyder):

| Method | Params |
|---|---|
| `mic_state` | `state` (`opening`, `listening`, `off`, `denied`, `error`), `source`, `rate`, `frame_ms`, `wall_ms`, `error` |
| `mic` | `seq`, `t_ms`, `pcm` (3200 bytes: 100 ms) |
| `mic_context` | `t_ms`, `state` (the slice's value) |

Audio is raw PCM: 32 kB/s, 115 MB an hour. That is nothing over USB or Wi-Fi
and acceptable over the tailnet at home. Opus (about 3 kB/s) is the change to
make before commentary is used over a phone connection; it needs an encoder
in the app and a decoder on the Mac, and nothing else in this design moves.

## The road (spyder)

`internal/appchannel/commentary.go`, `internal/rest/commentary.go`.

- A session's `mic*` pushes are appended to one ordered, bounded stream
  (4 MiB, about two minutes of one app's audio). A reader that falls behind
  past that is told how many events it missed.
- `GET /api/v1/commentary_stream?epoch=E&after=N` serves it as NDJSON. Only a
  caller that sends the daemon's local credential (`X-Spyder-Local-Auth`,
  from the owner-only file `~/.spyder/local-auth`) gets it; anyone else gets
  403.
- Audio is taken only from peers the Mac can vouch for: a loopback listener
  (a simulator, a desktop build, a USB device through `adb reverse`) or a
  dial-in session the dial-in port authorized (a tailnet node). A LAN
  listener, which takes any caller that reaches its port, is refused. What is
  said becomes text in an agent's thread, so who may say it matters.
- An app that disconnects mid-listen is closed for the reader with a reason.

## The service (Jevons)

`internal/service/commentary.go`. Off unless `jevons.json` has:

```json
"commentary": {
  "threads": { "com.squz.carbonrally": "<T3 thread id>" },
  "pause_seconds": 6,
  "hold_seconds": 45
}
```

- **Destination.** One thread per game, by app id. Commentary goes straight
  to that thread, not through the Overseer. A game with no entry is not
  transcribed, and a notice says so.
- **Utterances.** Soniox returns words with times and a speaker label. A gap
  of 1.5 s starts a new utterance, as does a change of speaker.
- **Batches.** Finished utterances are sent together once the speaker has
  paused for `pause_seconds`, or the oldest has waited `hold_seconds`. Each
  send carries a request id made from the session and the first utterance's
  time, so a retry is not a duplicate.
- **Notes.** Each note has its time into the session and the game's state at
  the moment it began, as one line of the slice's plain values.
- **Notice.** One keyed notice per game (`notice:commentary/<app id>`):
  "3 comments on Carbon Rally. Sent to thread …". It is updated as the
  session goes and when it ends. This is what the Overseer sees.
- **Budget.** Audio is charged to the month's Soniox budget, the same one
  dictation uses.

A message as the thread received it in the tablet run:

```
Play-test notes on carbonrally dev, played on R8YY104M39Z (part 1 of the session that began at 13:03).
Spoken while playing and transcribed by machine, so a word may be wrong. Each note has the time into
the session and the game's state when it was said. Treat them as play-test notes.
This session's audio was injected by a test, not spoken into the device.

[00:02] Now I am on the tablet. The buggy feels slower here, and the missile warning is hard to see.
    airborne=false biome=MEADOW distance_m=5 game_over=false hearts=3 missiles=0 run_s=3 speed_kmh=11 stage=ROOKIE weapon=BLASTER x=4 y=-2
```

The device is named by its serial; spyder's alias ("A9 tablet") would read
better and is a small change on the spyder side.

## When it fails

| What goes wrong | What happens | Who sees it |
|---|---|---|
| Microphone permission refused | `mic_state: denied`; the mark never appears | The player (no mark); a warning notice |
| App channel drops | The app closes the microphone; spyder closes the listen; Jevons sends what it has | Notice says why the session ended |
| Nobody reads spyder's stream | Two minutes are kept, then the oldest is dropped and counted | The next message says how many seconds were lost. **The player sees nothing: the mark stays red** |
| Jevons restarts mid-session | It reads on from the last point with nothing waiting (`commentary.json`); spyder kept the audio | Nobody, if it is back within two minutes |
| spyder restarts | Every app reconnects; open listens are ended and sent | Notice |
| Soniox unreachable | Asked again up to five times, further apart each time; audio in between is lost and counted | Warning notice; the next message says what was lost |
| Month's budget spent, or no key | The listen is not transcribed | Warning notice in the owner's words. **The mark stays red** |
| T3 does not take a message | Kept and retried under the same id for 30 minutes after the session, then written to the Jevons log | Warning notice after three failures |
| Game has no thread set | Not transcribed | Warning notice naming the app id |

The two bold rows are the gap that matters: the player's only signal is the
red mark, and it means "sending", not "being heard". Before this goes on a
device the owner plays on, the Mac must be able to tell the app that nobody
is listening (see below).

## Cost

- **Transcription:** about US$0.12 an hour of audio sent, speech or silence
  (Jevons' own figure in `voicebudget.go`: 30,000 audio tokens at $2 a
  million and up to 15,000 text tokens at $4 a million per hour). An hour a
  day is about $3.60 a month of the $30 budget.
- **The thread:** each batch is a message to an agent, and the agent takes a
  turn. This is the larger cost by far and depends on the thread's model and
  how much it has in context. `pause_seconds` and `hold_seconds` set how
  often that happens.
- **Data:** 115 MB an hour of raw audio from device to Mac.
- **The slice's own spend:** about two minutes of audio, under one cent.

## What is built

| Repo | Branch | Commit |
|---|---|---|
| ge | `commentary-mic` (from `tiltbuggy-open-world`) | capture, pushes, feed, Carbon Rally mark and slice |
| spyder | `commentary-mic` (from `master`) | stream, endpoint, trust rule, tests |
| jevons | `jevons/commentary` (from `jevons/live`) | transcriber, config, `commentary-lab`, tests |

Seen working on 2026-12-23, with a spyder built from the branch on its own
port and data directory and `jevons commentary-lab` beside the service:

1. Desktop Carbon Rally: three synthesized sentences fed through the app,
   transcribed word for word, sent as three messages to a scratch thread,
   each with the game's state.
2. Samsung Tab A9 (USB, reserved, volume at zero): the same with two
   sentences fed through the tablet build.
3. The tablet's real microphone: opened without a prompt after a pre-grant,
   81 frames in 8 s, never silent (median −64 dBFS in a quiet room), the red
   mark on screen. That audio was measured and discarded, not transcribed.

Not built: a gesture to toggle, Opus, iOS (needs the usage string in the
Info.plist, and a physical iPhone reaches spyder only over the LAN listener,
which is refused: it needs the dial-in path), a screenshot per note, the
owner-voice filter, telling the app when nobody is listening, rotating a
Soniox stream on a very long session.

## Before it goes live

Needs a security review:

1. **Words from a microphone become text in a thread whose agent has tools.**
   Anyone in the room, and the game's own sound, can be transcribed. The
   message says it is machine-transcribed play-test notes, and the stream is
   taken only from vouched peers, but nothing yet checks that the owner is
   the one speaking.
2. **Any process that can call spyder can turn the microphone on** in a dev
   build (`app_call commentary_set`), with only the small mark to show it.
3. **A new endpoint serves microphone audio** on spyder's port, guarded by
   the local credential; two minutes of audio sit in spyder's memory.
4. **Jevons reads spyder's local credential file**, a new use of it.
5. **`jevons commentary-lab`** reads the Soniox key and the service's T3
   token from the keychain in a second process. It refuses the service's own
   conversation, but it is a second holder of both.
6. Commentary shares dictation's Soniox budget; a session left on spends it.
