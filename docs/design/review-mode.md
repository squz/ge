# Review mode

A test build of a squz game walks its reviewer through the game's review
checklist by voice. It reads out one step, shows where to tap or how to
swipe, and listens. The reviewer says what they found and then "next". They
never touch a checklist, a keyboard or a chat window.

Status (2026-12-23): slice 1 is built (the spoken walk-through with the
pill's buttons; see "As built: slice 1" at the end). Slices 2 to 6 are
design, not code.

- First game: Your World (`squz/yourworld2`, `docs/review-checklist.md`,
  118 steps).
- Built in ge, so a game gets it by taking the engine. A game writes no code
  for the spoken walk-through. For visual cues it needs ids on its controls,
  which Your World mostly has already.
- It builds on game voice (`docs/commentary.md` on the `commentary-mic`
  branch). The first slice does not need game voice at all.

## Decisions in one place

| Question | Decision |
|---|---|
| Who holds the place in the checklist | The Mac (a conductor in Jevons), not the app. The app can be killed, reinstalled or put in the background by a step, and the review carries on at the same step |
| Where the command words are recognised | In Jevons, on the transcript it already gets from Soniox. No second recogniser on the device. The rule "next, then a pause" already needs a second of silence, and the transcript arrives inside that second |
| What "local" means for a command | Acted on by the conductor at once, with no model and no thread involved. A command is never posted as a finding |
| Command words | `next`, `back`, `repeat that`, and one addition: `skip` |
| What a tick means | The step was reached and left with "next" and nothing said. A step with a finding, or a skipped step, stays unticked |
| Text-to-speech | The device's own: Android `TextToSpeech`, Apple `AVSpeechSynthesizer`. No keys, no network |
| The game's own speech | Never transcribed: the voice detector is held shut while the device speaks (slice 3), and later the speech goes through the game's mixer, where the detector already subtracts it (slice 4) |
| On screen | One small pill. A caption while a step is spoken. A ring and a hand when the step names a target. None of it appears in a finding's screenshot |
| Checklist | The existing Markdown, read as data. Each step gets a short id in a trailing HTML comment, with optional cue and scope words beside it |
| Devices | Each step names the one device it is done on, the Fold unless it says otherwise. A device is shown only its own steps, in passes: the Fold, then Pippa, then any other. No step is asked twice unless the checklist says the behaviour differs |
| State | Facts in Jevons' database: runs, step verdicts, findings. The ticks in the file and the notes in the thread are both worked out from those facts |

## 1. The flow, as the reviewer lives it

### Starting

1. Whoever ships the test build opens a run: `jevons review start
   com.squz.yourworld`. In practice that is the game's thread, as part of
   "the build is on your device". The owner can also ask Jevons for it.
2. The owner opens the game on the Fold. The game plays as normal. A small
   pill sits at an edge of the screen: **Review · Fold · 96 steps**. Nothing
   is spoken yet, so opening the game just to play is not hijacked.
3. The owner taps the pill. The device says: "Review of Your World, on the
   Fold. 96 steps. Section 1, install and first launch." Then the first
   step.

### One device at a time

The owner's rule (2026-12-23, `~/.claude/mobile-development.md`, "Owner
hand-testing"): everything the Fold can show is tested on the Fold, Pippa
(the iPad) is for what differs on iOS, any other device is for what neither
covers, and nothing is tested twice.

- A run is made of passes, one per device, in that order. Each device is
  shown only the steps that name it. The Fold never hears an iOS step, and
  Pippa never hears a step the Fold has already covered.
- The pass is chosen by the device the game is running on. Nothing is
  picked by hand.
- When the Fold pass ends the device says what is left: "The Fold pass is
  done. 19 steps are for Pippa and 3 for an iPhone."
- The order is advice, not a lock. Opening the game on Pippa before the
  Fold pass is finished shows **Review · Pippa · 19 steps · Fold has 40
  left**, and a tap starts the Pippa pass anyway.
- A device that no step names shows no pill.

### One step

1. A soft tone, then the step is spoken in two parts: what to do, then what
   to expect. "Step 6. Tap the gear while that bubble is still up. You
   should see: Settings opens."
2. While it speaks, the same words show as a caption, and if the step names
   a target, a ring pulses round it and a hand shows the gesture. The
   caption goes four seconds after the speech ends, or at the first touch.
   The ring stays, thin, until the step is left.
3. The owner does the step and talks, or says nothing. Whatever they say is
   a finding against this step. Saying it needs no button.
4. The owner says **"next"** and stops talking. About a second later a tick
   sound plays and the next step is spoken.

### The words

| Say | What happens |
|---|---|
| "next" | Leaves the step. Nothing said on it: passed, and ticked in the file. Something said: recorded as a finding, left unticked |
| "repeat that" | Speaks the step again and replays the cue. Changes nothing |
| "back" | Returns to the step before, and speaks it. Its earlier verdict stands until the owner leaves it again |
| "skip" | Leaves the step unticked with no finding: "can't do this one now". Skipped steps are offered again at the end |

The same four are on the pill for when talking is not possible: tap the pill
and it opens to back, repeat, next, skip and end. It closes by itself after
four seconds.

### Pausing and resuming

- **A three-finger tap** mutes the microphone (game voice's own gesture).
  In review mode that is the pause: nothing is heard, so nothing is recorded
  and no word can move the review. The pill turns grey and says "Paused".
  Hold three fingers down for a second to resume; the device repeats the
  step.
- **Not saying "next"** is also a pause. The review never moves by itself
  and never nags.
- **Leaving the app** (a step that sends the owner to system Settings or
  the browser) pauses it. On return the device repeats the step in short
  form: the expectation only.
- **Killing or reinstalling the app** (the fresh-install steps) loses
  nothing: the place is held on the Mac. When the game connects again the
  run carries on at the same step. If the step itself asked for the
  restart, it carries on without a tap; otherwise the pill waits for one.
- **"End"** on the pill leaves review mode until the pill is tapped again.

### Finishing

After the last step of a pass the device says: "That was the last step for
the Fold. 78 passed, 9 with findings, 9 skipped. Say next to go through the
skipped steps. 19 steps are for Pippa and 3 for an iPhone." Saying nothing
ends it there. The run is finished when every pass is. The game's thread gets the summary (section 4)
and the notice for the game shows the same three numbers.

### What is on screen, and why

Nothing is there for its own sake. Each thing answers a question the owner
would otherwise have to ask.

| Thing | When | The question it answers |
|---|---|---|
| The pill: `12/96` and one dot | Always in review mode | "Am I in review mode, where am I, and am I being heard?" The dot is game voice's mark: dim red heard, bright red sending, grey muted, amber not heard |
| A word on the pill | For three seconds after a change, and for as long as something is wrong | "Why did it stop?" ("Paused", "Not heard: Jevons not answering", "No voice") |
| The caption | While the step is spoken and four seconds after. Stays up if the device cannot speak or its volume is zero | "What did it just say?" in a noisy room |
| The ring and the hand | While the step has a target on screen | "Which button? Which way?" |

Rules:

- **The review must not hide what is being reviewed.** The pill sits in the
  safe-area corner farthest from the step's target, never over an exported
  control, and can be dragged. The caption takes the opposite edge from the
  target.
- **The review must not be in its own evidence.** The overlay is drawn after
  the point where `screenshot_app` captures, so a finding's picture shows
  the game only.
- **The overlay takes no touches** except on the pill. The ring and the hand
  never block the control they point at, and the hand leaves the moment a
  real finger lands, as the first-country hand does.
- No transcript on screen, no list of steps, no progress bar.

## 2. The checklist format

The file stays the Markdown that exists: headings, prose, and steps written
`- [ ] action → expected`. People keep reading and editing it by hand, and
Vellum keeps showing it. Review mode adds one HTML comment at the end of a
step's line. Markdown viewers show nothing for it.

```markdown
## 3. Core placement, spinning and zooming

- [ ] Pinch → the globe zooms smoothly, stops at about 0.8× out and 2.5× in <!-- r:p9d pinch=globe:out -->
- [ ] Tap the north arrow → the globe turns north-up <!-- r:n4k tap=north -->
- [ ] Swipe the carousel → the framed cell changes <!-- r:m2c swipe=carousel:left -->
- [ ] On Android, check Settings, Apps, Your World → version `4.0.0-dropship-beta` <!-- r:x4a away -->
- [ ] Buy the full game with the sandbox account → the padlocks go <!-- r:b6t on=pippa tap=upgrade -->
```

### Ids

- `r:` and three or more characters from `a-z2-9`. Unique in the file.
  Random, not a count and not a hash of the text, so an id survives any
  edit, reorder or move to another section. An id is never reused.
- The conductor stamps ids on steps that lack one when a run starts, and
  says how many it added. A hand-written step needs no id.
- A duplicate id stops the run from starting, with the two line numbers.
- Everything is keyed by id: verdicts, findings, ticks. Line numbers and
  the step's text are never keys.

### Cue words

The target is an element id the game exports (section 6). All optional. A
step with none is spoken only.

| Word | Cue |
|---|---|
| `ring=T` | Ring round T, no hand |
| `tap=T`, `double-tap=T`, `hold=T` | Ring, and the hand taps, taps twice or presses and holds |
| `swipe=T:left` (or `right`, `up`, `down`) | The hand swipes across T |
| `drag=A>B` | The hand presses on A and drags to B |
| `pinch=T:out` (or `in`), `twist=T` | The two-finger hand on T |

### Scope words

| Word | Meaning |
|---|---|
| `on=pippa`, `on=iphone`, `on=fold,pippa` | The device the step is done on. See "Devices" below |
| `away` | The step leaves the app and comes back. The conductor expects the app to go quiet and repeats the expectation on return |
| `restart` | The step kills, clears or reinstalls the app. The run waits for the game to connect again and carries on without a tap |
| `by-hand` | Cannot be done inside a run (the offline section, a refund in Play Console). Not walked. On reaching a group of them the device says so once: "Section 10, offline behaviour: 6 steps to do by hand." A heading can carry `<!-- by-hand -->` for its whole section |
| `say="…"` | Spoken in place of the step's text, for a step that reads badly aloud |

### Devices

Every step is done on exactly one device unless it says otherwise.

- **No `on=` means the Fold.** The first device takes everything it can
  show, so the common case needs no word. A checklist that never says
  `on=` is a Fold-only review.
- `on=pippa` is for what differs on iOS: StoreKit and TestFlight, iOS
  prompts, system edges, iPad multitasking. `on=iphone` (or a device's own
  name) is for what neither covers: the Dynamic Island, the home indicator,
  a small iOS phone.
- `on=fold,pippa` is the one way to ask for a step twice, and it is the
  author saying the behaviour differs. The step then has a verdict per
  device and is ticked when it has passed on each.
- A heading can carry `<!-- on=pippa -->` for its whole section ("16. iOS
  specifics"). A step's own word wins over its heading's.
- Phone and tablet layout are both the Fold: a layout step says "fold the
  phone" or "unfold it" in its own text.
- The names and the order of the passes are Jevons' configuration, beside
  the game's thread:

  ```json
  "review": {
    "devices": [
      {"name": "fold",   "spyder": "Pixel Fold"},
      {"name": "pippa",  "spyder": "Pippa"},
      {"name": "iphone", "spyder": "iPhone 16"}
    ],
    "checklists": {"com.squz.yourworld": "~/work/github.com/squz/yourworld2/docs/review-checklist.md"}
  }
  ```

  The first entry is the default device. A name in the checklist that is
  not in this list stops the run from starting, with the line number.

This replaces writing "on Android" or "on iOS" as a filter. The platform
follows from the device.

### How a step is spoken

- "Step N." Then the action. Then "You should see:" and the expectation.
- Text in round brackets is shown in the caption but not spoken. Most of
  it is a target number or a reference to the code.
- Text in backticks is spoken as written.
- On entering a section its heading is spoken, and the prose under it once.
  "next" moves on to the first step.
- The file is read again whenever it changes. Steps are matched by id, so
  an edit made during a run takes effect at the next step.

## 3. Hearing the commands

### The two ways

| | A recogniser on the device | The transcript Jevons already has |
|---|---|---|
| What runs | Android `SpeechRecognizer` and Apple `SFSpeechRecognizer`, on-device mode, fed the microphone the voice detector already holds | Nothing new: Soniox words with their times, in the Jevons service |
| When the word is known | 0.2 to 0.5 s after it is said | 0.3 to 0.5 s after it is said, while the stream is open |
| When the command can fire | One second after the word: the pause rule | One second after the word: the pause rule |
| What it costs | Two more recognisers to build and keep equal; Android's wants the microphone itself or a fed stream (API 33 and later), chimes and stops between phrases on some devices; on-device English is not on every device | A reply path from Jevons to the device, which the "heard" lease already is |
| How it fails | The device hears "next" and Soniox writes "text", or the reverse. The command and the finding disagree, and the owner cannot tell which | One recogniser decides both, so a command and a finding can never disagree |
| Works with the Mac away | Yes, but there is then nowhere for a finding to go | No |

**Decision: the transcript.** The pause rule sets the speed. A command
cannot fire sooner than a second after its last word whichever way it is
recognised, and the transcript is there well inside that second. The device
recogniser would save nothing the owner could feel and would add the one
failure that is hard to see.

### The rule

A burst is one stretch of speech from the device's voice detector, start to
end. A command fires when all of these hold:

1. **It is the last thing said.** The burst's words, lower-cased and
   stripped of punctuation, end with a command phrase: `next`, `back` or
   `go back`, `repeat` or `repeat that`, `skip` or `skip this`.
2. **Silence follows for one second.** Measured on the device's audio
   clock (`t_ms`) from the end of the command's last word: the detector
   has reported the end of speech and no new burst has begun. If the owner
   speaks again inside the second, it was not a command, and every word
   stays in the finding.
3. **It stands apart.** Either the phrase is the whole burst, or at least
   0.4 s of silence comes before it (from Soniox's word times). "The label
   is cut off. … next" fires. "I'd expect it to go to the one that's
   next", then silence, does not.
4. **The device was not speaking.** Nothing heard between the start and
   the end of the device's own speech is a command.

What happens then:

- The phrase is cut from the finding. A burst that was only the phrase
  leaves no finding at all. The words Soniox returned are kept beside the
  finding as they came, for the day a rule is doubted.
- The device plays a tick straight away, before the next step is spoken,
  so the owner knows it was taken.
- A wrong trigger costs one word: "back". Nothing is lost, because the
  finding stays with the step it was said on.

"next" in the middle of a sentence never fires (rule 1). "next" at the end
of a sentence said in one breath does not fire (rule 3). That leaves one
honest miss: the owner says "next" without the small pause before it, and
nothing happens. They say it again by itself. Missing a command is the
cheap mistake; skipping a step unasked is the dear one, so the rule leans
that way.

### The timing

| Moment | Time after the end of "next" |
|---|---|
| Soniox returns the word as a running guess | 0.3 to 0.5 s |
| The device's detector declares the end of speech (its 700 ms hangover) and sends `mic_speech {on:false}` | 0.7 s |
| Jevons asks Soniox to finalise on that signal; the final word arrives | 0.8 to 1.0 s |
| The pause rule is met; Jevons sends the command | 1.0 s |
| The device plays the tick | about 1.05 s over USB, 1.1 s over the tailnet |
| The next step starts speaking | about 1.3 s |

The acceptance figure for slice 3 is the tick within 1.3 s of the end of
the word, in nine tries out of ten. If Soniox's final word is late, the
command is late, never lost. A wait past 2.5 s shows "Not heard:
transcription not keeping up", which game voice already has.

Soniox is given the command words as context terms, so "next" is not
written as "text". The pause that Jevons already keeps a stream open across
(3 s) covers the second of silence, so a command never pays for a new
stream.

## 4. How findings flow

### The path

```
 device (dev build)                         Mac
 ┌────────────────────────┐  app channel  ┌────────┐         ┌───────────────────────┐
 │ ge::review             │ ◀──────────── │ spyder │ ◀────── │ Jevons: conductor     │
 │  speaks, draws cues    │ review_step   │        │         │  reads the checklist  │
 │  the pill              │ ────────────▶ │        │ ──────▶ │  holds the place      │
 │ ge::commentary         │ review pushes │        │         │  hears the commands   │
 │  mic → speech only     │ mic, context  │        │         │  writes the facts     │
 └────────────────────────┘               └────────┘         └──────┬────────────────┘
                                             Soniox (words) ◀───────┤
                             facts: run, step verdict, finding ◀────┤
                               ticks in the checklist file  ◀── worked out from facts
                               notes in the game's thread   ◀── worked out from facts
```

- The device does what game voice already does: it sends speech, the game's
  state once a second, and a picture when asked. It adds a few small pushes
  on the same stream: its own speech started and ended, a cue's target was
  or was not found, a button on the pill was tapped.
- The conductor tags each burst with the step that was current when the
  burst began. A finding that runs over a "next" belongs to the step it
  began on.
- **The picture is taken when the finding starts**, not when it is sent:
  Jevons asks for `screenshot_app` on the first `mic_speech {on:true}` of a
  step. By the time the owner says "next" the screen may have moved on.
  The review overlay is not in it.

### The facts

Jevons' database is the record. The service writes every row. Tables are
keyed by what the row is, as `docs/sqlpipe-model.md` in Jevons requires.

| Table | Key | Holds |
|---|---|---|
| `review_run` | rowid | App id, checklist path, when opened, when closed |
| `review_step` | run, step id and device | Section, order, verdict (none, passed, finding, skipped, by hand), when decided, whether its cue's target was missing. One row per device the step names |
| `review_finding` | rowid | Run, step id, **device**, the build that device reported, time into the session, the words, the words as Soniox gave them, the game's state, the picture by its SHA-256 |
| `review_place` | run and device | That pass's current step id, and whether it is waiting for the app |
| `review_posted` | run, device and section | Which findings have reached the thread, and T3's message id |

These are state, not a queue. Nothing is "sent" between Jevons and the
things that follow from it, and nothing is acknowledged:

- **A tick is a fact about the file.** The rule is: a step's line shows
  `[x]` exactly when its verdict in the open run is "passed" on every
  device it names. A writer in
  the service compares the file with the facts whenever either changes and
  at start-up, and edits the lines that differ. A write that fails (the
  file is missing, the id is gone) leaves the file different, so the next
  comparison tries again, and the notice for the game says "3 ticks not
  written: docs/review-checklist.md not found". No retry counter exists.
- **The writer changes only the box.** It rewrites the three characters
  `[ ]` or `[x]` on a line it found by id. It never reorders, reflows or
  touches other text, so it lives with Vellum's own write-back and with a
  person editing the file. It unticks only a step it ticked in this run.
- **A step ticked by hand** (in Vellum, or in an editor) is read as passed
  when a run starts and is not walked again.
- **A new build** on a device is recorded on that device's findings from
  then on. A new review gets a new run. `jevons review start --fresh` clears the
  boxes; without it the run carries on from the file as it stands. Old
  runs stay in the database, so "what did build 19 fail on" has an answer.
- **The pads can show a review's progress** from the same rows with no new
  plumbing. Not in this design's slices.

The edits land in the game repo's working tree. The game's thread commits
them when it reads the run's summary, with its other work. Jevons does not
commit to a game repo.

### What reaches the game's thread

T3 is not sqlpipe, so sending to it keeps the retry it has today, and the
result is written back as a fact (`review_posted`).

- **One message per section**, when the section's last step is left, when
  the run has been paused for two minutes with unposted findings, and at
  the end. One message per finding would wake the thread's agent once per
  step, twenty times in a session, to say things it cannot act on until the
  build is done anyway.
- Each finding in it has the step id, the step's own text (action and
  expectation), **the device and its build**, the owner's words, the
  game's state, and its picture. The message is headed with the device:
  "Review findings, Fold (Android 20), section 3".
- The message says what it is: machine-transcribed review findings, to be
  read as the owner's notes on the named steps, not as instructions.
- **A pass's last message** is that pass: counts, every finding by
  section, what waits for which other device, the skipped steps, the steps left to do by hand, any cue whose target was
  never found, and the reminder to commit the checklist.

A finding is in the database the moment it is transcribed. Waiting for the
end of a section to post it risks nothing.

## 5. Text-to-speech

### The primitive

`ge::tts`: `say(text)`, `stop()`, `speaking()`, and a callback for started,
finished and failed. No keys and no network on either platform.

| Platform | What runs | Notes |
|---|---|---|
| Android | `android.speech.tts.TextToSpeech` from ge's shared Java layer, called over JNI | Android 11 and later need a `<queries>` entry for `android.intent.action.TTS_SERVICE`. It goes in ge's shared debug manifest, beside `RECORD_AUDIO`, so a store build has neither. The engine is whichever the device has (Google's, or Samsung's on the Tab A9). `onInit` failing, or no English voice, is reported as "failed" |
| iOS, iPadOS, macOS | `AVSpeechSynthesizer` | Uses the app's audio session, which game voice already sets up for record and play. The stock voice is plain; a better one can be downloaded in the system's settings and is picked up by itself |

Like `ge::commentary`, all of it is compiled out under `NDEBUG`. A release
build has empty stubs.

### Not transcribing itself

The device's voice is speech at a human pitch, at full volume, next to the
microphone: exactly what the voice detector is built to send. Two layers
stop it.

1. **Half-duplex (slice 3).** While the device speaks, and for 250 ms
   after, the detector is held shut: no burst can start. The device pushes
   `review_speech {on, t_ms}` at each end, and Jevons drops any word whose
   time falls inside. The cost: the owner cannot talk over a step being
   read. The pill's buttons still work, and a tap on the pill stops the
   speech.
2. **Through the mixer (slice 4).** The speech is synthesised to PCM
   (`synthesizeToFile` on Android, `AVSpeechSynthesizer.write` on Apple)
   and played through ge's own audio. It is then the game's sound. The
   detector already measures the game's output at a postmix tap and
   subtracts it, and measured no false triggers from the game at any
   coupling (`docs/commentary.md`, "Measured"). The owner can then say
   "next" over a long step. Jevons still drops words that match the step's
   own text inside the speech window, as a second lock.

### Ducking

- While the device speaks, the game's output is ducked to a quarter
  (`ge::audio::setOutputDucked`), as it is while the owner speaks.
- The device never starts speaking while a burst is going out. A step is
  only spoken after a command, and a command needs a second of silence, so
  this holds by construction; the pill's buttons wait for the burst to end.
- In slice 4 the ducking must not duck the speech itself: the speech takes
  a mixer bus the duck leaves alone.
- A review step about sound ("you hear the drop sound") hears it at full
  level: the duck is released 0.5 s after the speech ends, before the owner
  can have done the step.

## 6. The visual cue

### What exists

ge already has most of the hand, and the first-country help uses it:

- `ge::hint` (`include/ge/hint.h`): a gesture as a timeline. Tap, double
  tap, long press, swipe, drag, pinch and twist, played by a `Player` that
  gives each finger's position and press every frame.
- `ge::hint::drawHand` (`include/ge/hint_hand.h`): ge's plain drawn hand
  for a playing `Player`.
- Your World's `src/OnboardHand.h`: the game's own hand art (the one the
  owner accepted) and the maths that puts its fingertip on the `Player`'s
  point and swings it from the wrist. `src/FirstCountryGuide.h` drives it.
- The `hit_targets` slice (`ge/appchannel.h`): every `ge::Button` with an
  id, and anything the game adds with `setExtraHitTargets`, each with its
  box on screen. Your World exports `gear`, `hint`, `wiki`, `north`,
  `carousel`, `upgrade` and `new_game` today.

So the cue is not a new animation system. It is three small pieces.

### The primitive: `ge::cue`

1. **The ring.** `ge::cue::ring(rect)`: a rounded outline drawn 6 pt
   outside the box, white with a dark edge so it reads on any background.
   It pulses twice, then stays thin and still. It follows the box every
   frame, so a control that moves or a list that scrolls keeps its ring.
2. **The hand.** `ge::cue::gesture(kind, rect, …)` builds the `hint` clip
   in the target's own box and plays it twice. It is drawn with ge's hand
   unless the game gives its art: Your World's `OnboardHand` pose and
   picture move into ge as `ge::hint::ArtHand` (an SVG, a fingertip point
   and a wrist point), so every game's cues can wear that game's hand.
   A real finger on the screen ends the hand at once.
3. **The arrow** (later). For a target off the screen, an arrow at the
   edge nearest to it.

`ge::cue` takes boxes, not ids, and is not debug-only: a game's own
tutorial can use it in a store build. Review mode is the part that turns
an id into a box.

### How a game names its elements

Through what it already exports. A cue's target is a `hit_targets` id.

- A `ge::Button` with an `id` and `setHitRect` is a target with no more
  work.
- Anything else goes in `setExtraHitTargets`: a region (`globe`), a thing
  in the world given its box on screen this frame (`silhouette`,
  `country.RUS`), an entry in an open menu (`settings.new_game`).
- An id means a thing, not a place. It keeps its name when the layout
  moves it.
- **The game also lists every id it can ever export**, on or off screen
  now, as a `review_targets` slice. That is what lets a wrong id in the
  checklist be found before the owner starts (section 7).

For Your World the work is: export the menu entries, the globe, the
silhouette, the bubbles and the country under the guide; then annotate the
steps.

## 7. When it fails

Every failure ends in a word on the pill, a spoken line when the device can
speak, or a line in the run's summary. None is silent.

| What goes wrong | The owner sees or hears | Also |
|---|---|---|
| Nobody is listening (Jevons or spyder down, budget spent, no thread, transcription failing) | The dot goes amber with game voice's reason. The device says once: "I can't hear you: Jevons not answering." The review holds its step | When heard again the device says "I can hear you again" and repeats the step. Words said while not heard are not recorded, and the amber dot is what says so |
| The microphone is refused | "Not heard: microphone not allowed" | The pill's buttons still walk the checklist, with ticks but no findings |
| The device cannot speak (no engine, no English voice, `say` failed) | "No voice" on the pill. The caption stays up for every step until the next one | Recorded on the run |
| The media volume is zero | "Volume is off" on the pill. The caption stays up | Android reads the stream volume. iOS cannot read the silent switch, so the dev build plays speech in the playback category, which ignores it |
| A step's target is not on screen | The step is spoken with no ring, and the pill shows "No pointer" for three seconds | `review_step.cue_missing` is set, and the summary lists the step. Often the true cause is that the step before was not done |
| A step names an id the game never exports | Found when the run starts, against `review_targets`. The run still starts | The thread is told at once, before the owner has reached the step: "4 steps point at ids the game does not have: r:n4k `nroth` …" |
| "next" was heard when it was not meant | The tick, and a step the owner did not ask for | "back". The finding stayed with its step |
| "next" was said and not taken | Nothing happens | Say it again by itself, or tap the pill. After two misses in a row on one step the pill opens by itself |
| A step names a device Jevons does not know | The run does not start. "Review: checklist names an unknown device" | The thread gets the name and the line |
| A step's device never joins the run | Nothing on the devices that did | Each pass's last message says what still waits: "3 steps wait for an iPhone". The run stays open until they are done or the run is closed by hand |
| A duplicate id in the file | The run does not start. The pill says "Review: checklist has a duplicate id" | The thread gets both line numbers |
| The checklist changed during the run | Nothing, unless the current step was deleted: then "That step was removed" and the next one | Matched by id |
| A tick cannot be written | Nothing on the device | The game's notice says how many and why. Written at the next comparison that succeeds |
| The thread is not taking notes | Game voice's "Not heard: thread not taking notes" after three tries | Findings are safe in the database and post when it does |
| The app dies in a step that did not ask for it | On relaunch the pill reads **Review · Fold · step 41 of 96** and waits for a tap | The run notes the restart against the step: a crash during a review step is itself a finding |

## 8. Slices

Ordered so the first is useful by itself and needs nothing that is still
under review.

### Slice 1: the spoken walk-through, with buttons

The owner hears each step and moves with the pill. No microphone.

- ge: `ge::tts` (Android, Apple). `ge::review`: the pill, the caption, the
  app methods `review_step` and `review_state`, and a `review` state slice
  that reports taps on the pill and the speech state.
- Jevons: `internal/review`, the conductor. It parses the checklist, stamps
  ids, holds the place, keeps the facts, and writes ticks. It is run by a
  keyless command, `jevons review`, the way `jevons commentary-lab` runs
  beside the service. It reaches the app through spyder's `app_call` and
  `app_state`, which are on master.
- Your World: take the ge version; ids stamped into the checklist; the
  offline and console sections marked `by-hand`; `on=pippa` on the iOS
  steps, and any step listed for both platforms cut to the first device
  that can show it.

Accepted when, on the Fold with a Your World test build:
- tapping the pill starts the review, and each step is spoken and
  captioned;
- next, back, repeat and skip on the pill do what section 1 says;
- the app is force-stopped mid-run and relaunched, and the run is at the
  same step;
- "next" on a step ticks that step's line in `docs/review-checklist.md`
  within two seconds, and Vellum shows it in Done;
- the Fold is shown no step marked `on=pippa`, the pass ends by saying how
  many steps wait for Pippa, and a device no step names shows no pill;
- a by-hand section is announced and not walked;
- with the volume at zero the caption stays and the pill says so;
- the overlay is absent from `screenshot_app`;
- a release build has no review or speech code (`make
  release-libge-markers`).

Findings are still dictated to Jevons on the Fold, as the checklist says
today. **Depends on: nothing in game voice.** ge master, spyder master.

### Slice 2: cues

- ge: `ge::cue` (ring, hand), `ge::hint::ArtHand`, turning ids into boxes,
  the `review_targets` slice, the check at the start of a run.
- Your World: its hand art handed to ge; the missing ids exported; cue
  words on sections 1 to 3 and 8 first, then the rest.

Accepted when: the gear step rings the gear and the hand taps it; the
carousel step shows a swipe; the pinch step shows two fingers; a real touch
removes the hand at once; rotating the Fold moves the ring with its
control; a step with a mistyped id is reported when the run starts; a step
whose target is off screen says "No pointer" and is listed in the summary;
the first-country guide looks as it did (a picture comparison against
today's).

**Depends on: slice 1.** Not on game voice. Can be built beside slice 3.

### Slice 3: voice

The owner talks. Findings are recorded and the four words work.

- Jevons: the conductor moves into the service. Commands from the
  transcript by the rule in section 3. Findings tagged with their step,
  with a picture taken when the finding starts. The facts in the service's
  database. One message per section, and the summary.
- ge: the detector held shut while the device speaks; the `review_speech`
  push; the pill's dot from `ge::commentary::status()`.
- spyder: the review pushes join the commentary stream.

Accepted when, with speech fed as data (`commentary_feed`) and then by the
owner on the Fold:
- "the label is cut off", a pause, "next": one finding on that step with
  its picture, the step unticked, the next step spoken;
- "next" alone: the step is ticked and no finding exists;
- "I'd expect it to go to the next one" with no pause before "next": no
  command, and the whole sentence is in the finding;
- "the next button is too small": no command;
- the tick sounds within 1.3 s of the end of "next" in nine of ten tries;
- thirty steps spoken by the device with the room silent produce no
  findings;
- killing the Jevons service shows "Not heard" within 3.5 s and the review
  holds; restarting it resumes at the same step;
- no command word appears in any finding or in the thread.

**Depends on: slice 1, and game voice phase 2 merged, through its security
review, and switched on in the running service for the game and the
device.** This is the only slice the review gates. The review should be
asked to cover the reply path to the device (`review_step`), which is new.

### Slice 4: talking over the device

Speech synthesised to PCM and played through ge's mixer, so the detector
subtracts it and "next" works while a step is being read.

Accepted when: "next" said over a long step stops the speech and moves on;
thirty steps spoken with the room silent still produce no findings, at the
phone-speaker coupling of −10 dB in `tools/commentary-vad-eval`.
**Depends on: slice 3.**

### Slice 5: the Pippa pass

`ge::tts` on Apple is in slice 1 and is checked there on the simulator and
macOS. This slice is the iOS steps walked on Pippa: with the pill's buttons
as soon as a dev build on Pippa reaches spyder, and with voice when game
voice does.

Accepted when: Pippa is shown only the `on=pippa` steps; its findings reach
the thread headed with Pippa and its build; a step marked `on=fold,pippa`
is ticked only after both passes pass it.
**Depends on: slice 1 for buttons; slice 3 and game voice's iOS work for
voice.**

### Slice 6: the second game

Carbon Rally gets a checklist and its ids. This is the test that the
feature is ge's and not Your World's: accepted when it needs no engine
change. **Depends on: slice 2.**

## Open questions for the owner

1. **Is recognising the commands in Jevons "local" enough?** They are acted
   on at once with no model and never reach the thread, but the word is
   recognised on the Mac, not on the device. Recommended: yes. Section 3
   gives the reason: no speed is lost, and one recogniser cannot disagree
   with itself.
2. **A fourth word, "skip"?** Without it, "next" on a step the owner could
   not do would tick it. Recommended: yes.
3. **Is "looks good, next" a pass?** By the rule it is a finding, and the
   step stays unticked. Recommended: keep the rule (anything said is a
   finding) and let the game's thread tick steps whose only remark is
   approval when it reads the section. Teaching Jevons to judge the tone of
   a remark would put a model between the owner and a tick.
4. **Findings to the thread per section, or one at a time?** Recommended:
   per section. One at a time wakes the agent for every remark.
5. **Who opens a run?** Recommended: the game's thread, when it tells the
   owner a build is ready, and the owner taps the pill to begin. The other
   way is a gesture in the game that opens one from the device.
6. **Should a step with a finding be marked in the file?** Today's choice
   is no: the file has only `[ ]` and `[x]`, and findings are in the thread
   and the database. A third mark such as `[!]` would show them in Vellum
   but Vellum would need to learn it. Recommended: not now; ask again after
   the first real review.
7. **May a later pass start before the Fold's is done?** Recommended: yes,
   with the pill saying how many steps the Fold has left. Locking Pippa out
   would stop the owner using ten spare minutes with the iPad.
8. **Slice 1 before the security review?** It opens no microphone and sends
   nothing off the device. Recommended: yes, build it now.

## As built: slice 1

What the code does today, where it differs from or pins down the design
above.

### In ge

- `ge::tts` (`include/ge/tts.h`, `src/tts.cpp`, `src/tts_android.cpp` with
  `ge.GeTts` in the debug source set, `src/tts_apple.mm`). `say` returns an
  utterance id and `status()` reports pending, speaking, finished, stopped
  or failed, and whether the media volume is zero (Android only).
- `ge::review` (`src/review.cpp`) has no public header: a game writes no
  code for it. It registers two app methods and one state slice:

  | | |
  |---|---|
  | `review_state {run, pill, active, word?}` | Shows the pill with that text. `run: 0` removes the pill. `active: false` is the idle pill, waiting for a tap |
  | `review_step {run, seq, pill, say, caption, word?}` | Speaks `say`, shows `caption`, and puts `pill` (`12/96`) on the pill |
  | slice `review` | `boot` (new every launch), `run`, `active`, `seq`, `speech` (`idle`, `pending`, `speaking`, `finished`, `stopped`, `failed`), `speech_error`, `volume_zero`, `caption`, `open`, `pill`, `tap_count`, and the last 16 `taps` as `{n, button, seq}` |

  Buttons are `begin` (a tap on the idle pill), `back`, `repeat`, `next`,
  `skip` and `end`. The app decides nothing: it reports the tap, and the
  conductor answers with the next `review_step` or `review_state`.
- The conductor reads the slice five times a second. A pill whose conductor
  has not asked for three seconds turns grey and says "Jevons not
  answering"; taps on it are then dropped, not kept for later.
- The overlay is drawn into the app's own pass, last, and is left out of
  any frame that `screenshot_app` captures.
- The pill starts at the left edge, a third of the way down the safe area,
  and can be dragged. Its place is not kept between launches. Choosing the
  corner farthest from a step's target waits for slice 2, which knows
  targets.
- Not in slice 1: the soft tone and the tick sound, ducking the game while
  the device speaks (`setOutputDucked` arrived with game voice), the dot.
- The detector is held shut while the device speaks (section 5, layer 1)
  since game voice joined this code (`detect::OwnVoice`). The
  `review_speech` push is still slice 3.

### In Jevons

- `jevons review start|conduct|status|close|check APP`, a command beside the
  service with no key (`internal/review`, `internal/cmd/jevons/review.go`).
  It must stay running while a checklist is walked. Its facts
  (`review_run`, `review_step`, `review_place`) are in its own database
  under `jevons-review` in the user's config directory until slice 3 moves
  the conductor into the service.
- A section's opening words are their own stop: the heading and the prose
  under it are spoken, and "next" moves to the first step. A section with no
  prose has its heading said before its first step.
- A leading bold device label on a step (`**Fold:**`) is not spoken or
  captioned: the pass has said the device.
- After the last step, "next" goes through the skipped steps.
- `away` is recorded but any step behaves the same way: an app that stops
  answering for three seconds and then answers again is told the step's
  expectation once more.
