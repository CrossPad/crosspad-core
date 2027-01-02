# Changelog

Notable changes to crosspad-core. The version is the triple in
`include/crosspad/CrosspadCoreVersion.hpp` (bump rules there; `library.json`
carries the same number) and consumers gate on it with
`crosspad/RequireVersion.hpp`. This file starts at 1.45.0; earlier releases
are described in their `chore: X.Y.Z` commits.

## 2.69.1 — 2027-01-02

### Fixed

- A take starts at once, also in a folder with a hundred of them: the next free
  name comes from one read of the folder, not from a walk of it for every name
  tried. The first half second was lost to that.
- A take ends at the request to stop, not when the worker gets to it.

## 2.69.0 — 2026-12-30

### Added

- `ISongEngine::saveState()`: whether the open song and its scenes are on the
  card -- `Saved`, `Waiting`, `Failing`, `OtherSong` when the card holds another
  song under the name, `ScenesNotRead`, `ScenesWait` when another song's scenes
  are in memory until their card is back, `LastScenesUp` when the last song's
  could not make room for this one's -- for a screen to say.
- `ISongEngine::openError()`: why the song asked for did not open. `openState()`
  is then Ready again, with the song that stayed open.
- `OwnFile` (`crosspad/platform/OwnFile.hpp`): what a file may hold and still be
  its writer's own. `AudioSong::save()` and `SequenceStore::save()` take one and
  leave any other file alone.

### Changed

- Opening another song while the open one cannot be saved fails once and says so;
  the same request again, with nothing edited since, opens it without those edits.
- `requestDeleteElement()` fails once when a song cannot be read and may use the
  element; the same request again deletes it.

### Fixed

- A card that does not answer, a full card or no memory no longer costs a song,
  its scenes, a kit, a take or an export that was good.
- Scenes the card does not take are kept in memory when another song opens, and
  written when it does. Every song has its own scenes up meanwhile.
- A song renamed right after its scenes changed keeps the change, and a new song
  under a deleted one's name starts without its scenes.

## 2.68.0 — 2026-12-30

### Fixed

- A press without pressure lights its pad by its velocity. It took the last
  press's pressure, so a hard hit after a soft one came up dark.
- `PadManager::pressSource()` and `pressPerformance()` answer, inside a pad
  callback, for that callback's own press or release. A finger and a take on
  the same pad overwrote each other's.
- A channel message is not sent back to the port it came from, over USB, BLE
  or the STM32. A platform says which port's message a thread is handling with
  `MidiPortScope`; `MidiInputHandler` leaves that port out.
- Pressure goes to BLE on the note and channel its hit went out with:
  `MidiInputHandler::beginPadPress()` before the press, `handlePadPressure()`
  after it.

### Added

- `Stm32PadInput`: whose a note on the STM32's link is, a finger's on the pads
  or an instrument's on MIDI IN, on all 16 channels; and which pads to let go
  after the link lost bytes.
- `WholeMessageMidiOutput`: an `IMidiOutput` that hands each message over in
  one write, for a wire several threads send on.

### Deprecated

- `IEventBus::sendNoteOn()` / `sendNoteOff()`: the board's bus queued them all
  along, and dropped them when full. Use `postNoteOn()` / `postNoteOff()`.
- Without a caller in any CrossPad repository: `PadManager` `notifySamplePlay`,
  `togglePadPlay`, `getPadPan`, `getRGBCallbackManager`, `setChordNote`,
  `getChordNote`, `setPadChannel`, `setPadNote`, `setInputSuppressed`,
  `allNotesOff`; `PadLedController` `setAnimationMode`, `setNoteOnCallback`,
  `setAftertouchCallback`, `setAnimationCompleteCallback`; `MidiInputHandler`
  `handleSampleNoteOn`, `handleSampleNoteOff`.

## 2.67.0 — 2026-12-30

### Added

- `crosspad/util/HeapRoom.hpp`: `heapHasRoom()`, asked before a container grows
  by what a card holds.

### Changed

- Nothing in core throws or catches any more, so a board can be built without
  C++ exceptions (their tables were 264 kB of its image, and of its PSRAM). The
  kit scan asks for memory first and lists what fits, as before.
- `RGBCallbackManager` calls its callbacks directly: one that throws is no
  longer swallowed.

### Fixed

- `CardServer`: a computer that leaves in the middle of a file no longer holds
  the card worker, the open file and about 50 kB.

## 2.65.1 — 2026-12-30

### Fixed

- A `kit.json` could name a sample outside its kit's folder with `..`, and a
  pad with pitch or a filter then had its rendered copy written there too.
  `resolveKitSamplePath()` now resolves the `..` itself, taking both `/` and
  `\` as separators, and looks for the sample inside the kit; a name without a
  `..` segment is passed on unchanged. On the
  CrossPad itself such a path never opened (FAT there has no `..`); a program
  that opens kits on a computer followed it. The tidy after a rate conversion
  still keeps a file that another kit names this way.

## 2.65.0 — 2026-12-23

### Added

- `crosspad/live/`: a computer that follows a CrossPad learns what no input
  tells it -- transport, song, kit, background work, the pads' LEDs, meters and
  the device itself.
  - `LiveState.hpp`: ten sections, each a whole value with its bytes, and the
    frame they travel in (SysEx `7D 1F 0C`). Every number is checked where it is
    read.
  - `StateFeed`: the CrossPad's side. Sends a section when it changed, each at
    its own pace, all of them again when asked.
  - `BoardModel`: the computer's side. Keeps the newest section, notices a
    missing frame, and runs the transport on between two of them.
  - `LiveSongEngine`, `LiveSequencer`, `LiveSampleTools`: `ISongEngine`, the
    pattern sequencer and the sample tools as a model of the board shows them,
    so the same apps run on them unchanged. What would change something is
    refused.
  - `CardWire.hpp`, `CardServer`: the card's files for that computer (SysEx
    `7D 1F 0E`): listed, read in parts with a CRC, and every change told. A
    platform calls `written()` / `removed()` where files are closed. No message
    writes. 50 kB of PSRAM, only while a computer follows.
  - `InputWire.hpp`: that computer's pointer, encoder, power button and pads as
    frames (SysEx `7D 1F 0D`), one an input, each checked where it is read.
  - `Place`: where in an app the CrossPad is, up to 170 bytes of the app's own, for
    a computer that did not see how it got there. `Sockets` (with `LiveSockets`):
    its jacks, microphones and their levels behind the interfaces the Mixer reads.
    `Apps`: what its home screens offer.
  - `CardServer` answers for one file that is not on the card, the firmware's Help
    (`/crosspad/help.md`).
  - `writeDraft()`: the open kit's edits, as a file of their own
    (`/crosspad/.live/kit.json`), for a computer that did not see them made.
  - `setCardReadOnly()`: kits, songs, patterns and their backgrounds write
    nothing to the card. Off unless a program sets it.
- `CrosspadSettings::computerControl` (on): whether a computer that follows this
  CrossPad may operate it. One for every firmware on the device.
- `IKitManager::writeKitCopy()`, `SongScenes::reread()`,
  `ISongEngine::clipsCame()`: what a program needs whose card is written by
  another.
- `ILedStrip::getPixel()`: the colour last set. Black where a platform does not
  keep it.

### Fixed

- A song's waveform on a read-only card: a take without its `.pk` stopped every
  waveform behind it.

## 2.64.0 — 2026-12-22

### Added

- `NoteTime`, `RenderClock` and `NoteQueue` (`crosspad/audio/`): a note begins
  at its own frame of the render instead of with the next block. A platform
  whose device pulls the engine reports each pass to `RenderClock::main()`; an
  engine takes its notes through a `NoteQueue`, which splits the block at each.
  `PitchedInstrument::setNoteQueue()` does it for the pitched engine.
- `MetronomeNode::setLead()`: the clock runs ahead of what is heard, so the
  pattern names the frame of every hit beforehand and each is on the click to
  the sample. `leadPosition()`, `stamp()` and `barSamples()` with it; everything
  else about the position is still what is heard.
- `PatternSequencer` stamps a played pad with its frame, not with the block.

A platform that sets none of these (no lead, no queue, no render clock) plays
as before. `CROSSPAD_NOTE_TIME` leaves the code out where nothing sets them: 0
on ESP-IDF, 1 elsewhere, and a build may define it.

### Fixed

- A pattern's first hit is not lost at the start. `PatternSequencer` read the
  position off the clock it had just started; a block rendered in between (MIDI
  Start was on its way out) had moved it past beat one. A bounce of a scene
  could miss its first hit. `MetronomeNode::startAt()` and `startCountIn()`
  return the position they start from.

## 2.63.0 — 2026-12-22

### Added

- `AsyncResampler::lacking()` and `readPulled()`: a reader that can have the
  writer write (a device whose callback renders the engine) keeps nothing
  waiting in the ring. No delay at equal rates, the filter's otherwise.
  `read()` is as it was, and a reader may change between the two.
- `PadManager::withPadsHeld()`: runs a change with no pad callback under way,
  for a platform that frees its kit list while notes arrive on another thread.

### Fixed

- `PadManager`'s note lookups read its own map, not the loaded kit's pads: a
  note that arrived while the kit list was scanned again read freed memory.

## 2.62.0 — 2026-12-22

### Added

- `crosspad/audio/AsyncResampler.hpp`: a stereo ring between two clocks. The
  reader converts the rate (polyphase windowed sinc) and steers the ring's fill
  level, so two devices that disagree by some ppm neither run dry nor over.
  `write()`/`read()` are lock-free and allocate nothing; silence costs next to
  nothing. Header only; nothing in the library uses it yet.
- `ISampleToolsPlatform::fineOverview()` and `WaveOverview::lo16` / `hi16`: an
  overview's columns in 16 bits, asked for by a platform whose display is finer
  than the board's. False by default; the 8-bit columns stay as they were.
- `AppRegistry::unregisterApp()`, for a platform that installs and removes apps
  while it runs, and `CROSSPAD_MAX_APPS` (24 unless the build defines another
  number). A build that uses neither is as it was.
- `SamplerEngineBase::replacePad()`: one pad of the published kit replaced under
  a performance; a note takes all of the old pad or all of the new. `SamplerKit`
  holds a spare pad for it (164 bytes); `kit.pad[p]` reads and writes as before.

### Fixed

- `PitchedInstrument`: a note, a release, a steal, the cap and a new bank no
  longer write a voice the render is in; `installBank()` waits for a note under
  way before it calls the old bank free.
- The pads' LED flags, the transport's state, the battery reading and
  `PortableKitLoader`'s current kit are atomics: other tasks read them.

## 2.61.0 — 2026-12-22

### Added

- `PadManager::lastPlayerPress()`: the last press a player made (what the
  input tap sees, whatever pad logic is active), as a stamp that changes with
  every press -- the Sequencer polls it for the pad hit last.

## 2.60.2 — 2026-12-20

### Fixed

- Note repeat's repeats go through what a finger's hit goes through
  (`PatternSequencer::fireRepeats()` / `fireRepeatsStopped()` struck and
  recorded every repeat as a plain hit of the pad held):
  - **16 levels.** A repeat carries the press's `PadPerformance` (kept beside
    its velocity in `noteIn()`), so a roll on a level pad plays the source pad
    at that level and the take keeps it. It played, and recorded, the held
    pad's own sample.
  - **Quantise.** A take keeps a repeat on its line of the quantise grid only
    when this pad has no note there yet (in a Record pass: none written by
    this pass). A rate finer than the grid (1/32 under the default 1/16) put
    two notes on one line, 16 notes on 9 lines for two beats; a roll held
    round the loop was recorded again on every pass. Every repeat still
    sounds.
  - **ERASE.** No repeat sounds or is recorded while ERASE is held, and a pad
    pressed under ERASE stays an erase until it is pressed again. ERASE + pad
    in DUB took the pad's notes out and wrote new ones in their place.
  - Repeats sound on the scene's route (`sceneRoute()`), where the notes they
    record play back, not always on route 0.
- `setNoteRepeat()` from `Off` to a rate forgets the pads held so far: only a
  press made from then on repeats. A press whose release never reached
  `noteOut()` (the Sampler's on-screen pads: the platforms call `noteOut()` by
  hand on three input paths) rolled on its own the next time note repeat was
  switched on. With note repeat already on, such a press still rolls until the
  pad is pressed and released on a path that does call `noteOut()`: releases
  need a tap in `PadManager` like the presses have.
  `tests/test_PatternSequencer.cpp` `[noterepeat]`.

## 2.60.1 — 2026-12-20

### Fixed

- `SongEngine`: a freeze or bounce whose result is out is over, also in the
  moment the worker has published Done or Failed and not yet let go of the
  job. `freezeState()` no longer says Freezing then, so a leave that read
  Done finds the track Frozen instead of failing "track N did not freeze";
  a request in that moment waits for the worker (up to 20 ms) instead of
  being refused; and `yieldFreeze()` neither cancels that finished freeze
  nor holds the next one off for `kYieldHoldUs`.

## 2.60.0 — 2026-12-20

### Added

- `crosspad/input/HidHostInput.hpp`: a USB mouse and keyboard hosted by the board itself,
  turned into the STM's own `CROSSPAD_CMD_MOUSE`, `CROSSPAD_CMD_KEY` and
  `CROSSPAD_CMD_KEY_PAD` frames, which the platform hands to
  `Stm32MessageHandler::handleMessage()`. It covers the report-descriptor parse, the
  cursor, the wheel, key translation (US and Polish AltGr), auto-repeat and the pad block.
  `backHeld()` reports the right button or Escape, the power button's bit. It is a port
  of the STM firmware's `hid_mouse.c`, `hid_keyboard.c`, `mouse.c` and `keyboard.c`,
  with their test cases (`[hid]`).
- `CROSSPAD_USB_HOST_NOTICE_ESP_ON` / `_ESP_OFF` (0x02 / 0x03 of `CROSSPAD_CMD_USB_HOST_NOTICE`):
  on PCB r21 the STM powers a sink plugged into the ESP port from a 5 V source on the STM
  port and tells the ESP to host it, and when it has gone.
- `REG_PWR_ESP_PORT` (0x0235): the ESP port's source state machine. `REG_CTL_USB_HOST` is a
  mask now, b0 the STM port, b1 the ESP port. `STM32_PROTO_VERSION` 0x0014 (STM 1.29 and later).

## 2.59.0 — 2026-12-20

### Added

- `MidiClock` clock source: `Mode` (Auto, Internal, Usb, MidiIn, Ble), `Port`,
  `setMode(mode, fallbackUs, now)`, `accepts(Port)`, `hostPort()` and the
  `Waiting` source. A fixed mode follows only its port; Internal follows nothing.
  The fallback (`kFallbackUs`, 1 s to 30 s or `kNever`) replaces the fixed 1 s
  hand-back; with Never a fixed mode waits instead of generating. Auto behaves
  as before (USB only, 1 s).
- `hostTick/Start/Continue/Stop` take the port (default Usb) and return whether
  the byte was taken.
- Settings: `midiClockSource`, `midiClockFallback` (NVS `cfg_midi_clk`, settings
  export).
- `hostTick/Start/Continue/Stop(nowUs)` keep their `void` one-argument form
  (the USB host), so a platform holding them as member pointers builds as
  before; the two-argument form takes the port and returns whether the byte
  was taken.

### Fixed (review of the clock source, before release)

- A source that lets go (`setMode`) or a fixed input that falls silent with
  fallback Never (`poll`) leaves `running()` false: the host's transport is not
  the device's, and while Waiting nothing else could clear it. `setMode`
  returns true when it stopped a running transport, so the platform sends FC.
- `internalStop()` works while Waiting too; only `internalStart()` needs the
  internal source.
- The clock source and fallback are kept across a firmware switch
  (`SharedSettingsSnapshot`), as the global settings they are.

## 2.58.0 — 2026-12-19

### Added

- Note editing on `ISequencerEngine` / `SequencerController`, in ticks
  (`SequencerLimits::PPQ`, 96 to the quarter): `sceneNote()`, `addSceneNote()`,
  `removeSceneNote()`, `setSceneNote()` (position, velocity, length). `PatternSequencer`
  edits under its edit lock; an added note plays the next time the head reaches it.
- Per-pad mute and solo of the scene's playback: `setPadMuted()` / `padMuted()`,
  `setSoloPad()` / `soloPad()` (`SequencerLimits::NO_SOLO` for none). Not saved; a kit
  change clears them.
- Quantize strength: `setQuantizeStrength()` 0..100 %, how far a recorded hit moves
  towards its grid line (100, the default, puts it on the line).
- Swing on chosen pads only: `setSwingPads()` (a bit a pad) of the scene on show,
  `PatternSequencer::setSceneSwingPads()` for any scene; saved as `swing_pads` when not
  every pad. Swing on thirty-seconds: `setSwingPerBeat(8)`.
- Metronome sounds: `ClickSound` (Click, Wood, Hat), `MetronomeNode::setSound()`,
  `setClickSound()` on the engine and controller, `transportClickSound()` /
  `transportSetClickSound()`, kept in `cfg_click/sound` and restored by
  `transportRestoreClick()`.
- A live freeze: `ISongEngine::freezeTrackLive()` records a seq track's next
  pass of the loop region while the song plays on, as it is heard (the track's
  fader taken out, its pan not), and installs it as the track's freeze at the
  pass's end. The worker writes it a few chunks a poll beside the song's
  streams; a stop, PLAY, a take or an open cancels it, and the freeze before it
  stands. The platform taps the track's engine alone and keeps it on the
  outputs: `ISongEnginePlatform::beginRouteListen()` (default
  `beginPadsCapture()`).

- `SongTransport::setLocked()` / `locked()`: while locked, PLAY, REC and DUB
  do nothing and STOP still stops -- Arrange's ARM while the tracks it left
  freeze.

### Fixed

- The seq view and its block stay one: a block changed from outside the view
  (Arrange's REC or DUB landing in it, an undo) is loaded into the view's scene
  on the next `syncSeqEdit()` instead of the scene's older copy being written
  back over it -- a DUB made with the view open, or while it was left open
  behind Arrange, was lost at the next sync or CLIP EDIT.
- A sequence made longer or shorter (`AudioSong::seqSetBars()`, Arrange's
  EDIT) takes its loop with it: a loop round the whole sequence stays round
  it (1 bar to 4: a 4-bar loop), one on a sequence pushed later moves with
  it, one inside it is cut to the new end. Arrange's OPEN took the old
  1-bar loop for a region drawn inside and kept it. Played live or in song
  mode, its passes not over yet take the new length at once
  (`planRelength()`, the ring mixed again from where they changed); they
  went round at the old length for the 4 s already planned. A loop moved
  under a playing timeline is mixed again once it rests.
- A hit made as REC was pressed, while the song still primed its ring (~0.1 s,
  no count-in), was lost: the sequencer was not running yet. The hits of a take
  onto the song now wait in the input ring until it starts (`Hit::before`), and
  are its beat one; made before a count-in they are still not part of the take.
- A REC round a loop: what was played on beat one of a lap was not heard on the
  next lap, only the one after. A lap lands when the loop comes round, on the
  song's worker a little after the wrap, and the head was already past beat one.
  The map now goes to the sequencer as the lap lands, and what of that lap the
  head passed meanwhile, at most 120 ms ago (`kPassedStrikeMs`), is struck late
  (`PatternSequencer::strikePassed()`) instead of a lap later.
- A take round a loop (a region, or the whole song) came out a bar longer than
  the loop when a hit in the last moment of the loop's last bar was quantised
  forward onto the loop's end: it was kept a bar past the region, and the REC
  block was stretched to hold it instead of going round the loop. Such a hit is
  now the next lap's beat one (`PatternSequencer::takeSongHit()`), as a scene's
  hit rounded onto its loop end is; a note held from it is not ended at that wrap.
- `planArrangement()` copied the song (2 kB) onto the caller's stack: a
  commit while sequences played live or in song mode from a CDC verb
  (`ASEQS BARS`, 4 kB main task) overflowed it. The copy is on the heap;
  the frame went from 2064 to 288 bytes.
- A song take's DUB lands in its blocks 150 ms after the hits (`kDubLandUs`), and
  so does a REC after its first replaced pass, instead of at the loop's wrap or
  at STOP: Arrange and the seq view showed a dub only a lap later.

## 2.57.0 — 2026-12-19

### Added

- Sequences: sixteen named parts of a song on the pads (`AudioSong::seqs`,
  `SongSeq`), each a range of bars of the one timeline with a colour, a
  LAUNCH (now, beat, bar, end) and a THEN (loop, next, stop), and the song's
  order (`AudioSong::order`, `SongEntry`, repeats 1-16). Create, length
  (clips past a shortened end are hidden and come back), copy, clear, swap;
  `insertBars`/`deleteBars` move them; song.json `seqs`, `order`,
  `seq_bars`; an old song opens as one sequence "SONG".
- `ISongEngine::seqLaunch()`, `seqCancel()`, `seqPlaySong()`, `seqState()`:
  live mode (a launch lands on its line on the sample: the ring is mixed
  again from it; THEN kept ahead of the ring) and song mode (the order with
  its repeats, then stop), both a plan laid over the flattened timeline.
  `positionBars()` maps back to the timeline.
- `SongTransport::setPlayHook()`: a screen that starts the song its own way;
  the transport's position counts the sequence's or the song's bars in live
  and song mode.
## 2.56.1 — 2026-12-18

### Fixed

- Settings import (`settingsImportAll`, so **Settings → Backup → Import** and the
  per-firmware import that runs at the first boot after a switch back to a firmware)
  clamped `RGBbrightness` to 0..100. The field is the 0..255 factor the pad LEDs dim by,
  and the sliders set it up to 255, so any pad brightness above 100 came back as 100 and
  was saved. The import now takes 0..`kPadBrightnessMax` (255, new in
  `CrosspadSettings.hpp`); a value outside it is clamped rather than wrapped into a byte.

## 2.56.0 — 2026-12-16

### Added

- `synth/DrumSynth.hpp`: an analog-style drum voice -- oscillator (sine, triangle or
  band-limited square) with a pitch envelope, white noise through a state-variable
  filter (LP/BP/HP, stable at any setting), an exponential level envelope on each, a
  clap's repeated noise strikes and a soft-clip drive. `DrumSynthParams` (hertz,
  milliseconds, semitones, percent; ~24 bytes) with presets `Kick`, `Snare`,
  `ClosedHat`, `OpenHat`, `Tom`, `Clap`; `DrumVoice` works its coefficients out when the
  note starts and renders with multiplies and adds only.
- A pad can play the drum synth instead of its samples: `Pad::synth` / `Pad::drum`, in
  kit.json `"source": "synth"` and a `"synth": {"preset": "snare", ...}` block (any key
  over the preset; the block is kept while the pad plays its samples). `TakePad` carries
  them, copying no layers for a synth pad; `KitPad::synth` / `KitPad::drum` and
  `KitPad::playable()`.
- `SamplerEngine` plays a synth pad: no sample, no card, no pool; velocity, pad volume
  and pan, PITCH and a hit's transpose (16 levels of pitch), choke groups, the pad's
  retrigger, steals and a Hold pad's release apply as to a sample. A Loop synth pad
  plays one-shots. A synth hit is not armed (`arm()` returns false) -- it starts in
  `noteOn()`. Platforms copy `TakePad::synth`/`drum` into their `KitPad` and count a
  pad as ready by `KitPad::playable()`.

## 2.55.0 — 2026-12-13

### Added

- `CROSSPAD_CMD_MOUSE` (0x23): a USB mouse on the STM port (PCB r21). Its wheel is added
  to the encoder steps; `Stm32MessageHandler::setMouseCallback()` gets whether one is
  attached, the left and middle buttons and the cursor position the STM keeps.
- `CROSSPAD_CMD_KEY` (0x25): a key typed on a USB keyboard on the STM port, already
  translated there (ASCII, an LVGL key code or a Unicode code point);
  `setKeyCallback()`.
- `CROSSPAD_CMD_KEY_PAD` (0x26): a key of the keyboard's 4x4 block (1-4, Q-R, A-F, Z-V;
  Z is pad 0) went down or up, for playing the pads from the keyboard;
  `setKeyPadCallback()`.
- `CROSSPAD_CMD_USB_HOST_NOTICE` (0x24) with `CROSSPAD_USB_HOST_NOTICE_AUDIO`: the device
  on the STM port streams audio, which that port does not carry;
  `setUsbHostNoticeCallback()`.
- `CROSSPAD_CMD_PEER_TRANSPORT` (0x27, `CROSSPAD_PEER_*`): two CrossPads, one on the
  other's STM port. The board whose clock the other follows announces itself once a
  second; the follower sends it tempo, PLAY and STOP requests;
  `setPeerTransportCallback()`.
- `transportSetRequestSink()` / `transportTempoRequestable()`: while the tempo comes from
  a host that takes requests, `transportSetTempo()` asks the host instead of moving the
  local clock, and `transportPlay()` / `transportStop()` ask it besides acting here.

## 2.54.0 — 2026-12-13

### Added

- `FEAT_USB_POWER_MONITOR` (default 1, ESP-IDF): the platform's Settings -> USB power
  panel (PCB r21 power readings on a chart). Schema entry, `Configuration.h` block and
  a 0/1 `SanityCheck.h` guard; a kit profile switches it off with `false`.

## 2.53.0 — 2026-12-13

### Added

- STM register map 0x0013 (PCB r21): `REG_PWR_ILM_STM/ESP`, `REG_PWR_KEYS_MV`,
  `REG_PWR_USB_FLT`, `REG_PWR_USB_FLT_N`, `REG_PWR_OTG`, `REG_POWER_LEN` 0x35,
  and `REG_CTL_USB_OTG`. `STM32_PROTO_VERSION` is 0x0013.

## 2.52.0 — 2026-12-12

### Added

- `kLcdBrightnessMinPct` / `kLcdBrightnessMaxPct` (`crosspad/settings/CrosspadSettings.hpp`):
  the panel's floor as one shared constant, at **10** rather than the 5 it was. Measured on
  a v2 bench board with platform-idf's `tools/panel_ladder.py` (webcam frames, panel over a
  same-frame desk reference so the camera's gain cancels, plus p95-p5 inside the panel
  rectangle): 5, 3 and 0 read the same (panel/desk 0.090 / 0.089 / 0.094) and the internal
  spread collapses from 172 at 100 and 49 at 10 to 18-19 -- i.e. the bottom of the old
  slider range is a screen nobody can read. That spread of 18 is what an unlit panel looks
  like, so a UI that stops at 5 offers a device that appears broken.

### Fixed

- The two places that clamp the panel level **disagreed**: `loadFrom` enforced 5..100 while
  `SettingsIo`'s import allowed 0..100, so an imported backup (or a hand-written one) could
  put a value into RAM that the loader itself refuses to load — and the import applies
  brightness live, so it reached the backlight immediately. Both now clamp to the shared
  floor, so an old backup with `0` in it heals to the floor instead of dimming the panel to
  nothing.

### Notes

- Nothing here stops the board from *briefly* showing darker: the boot splash's fade, the
  dim state's `min(8, ...)` cap and the forced-dark writes before soft-off stay as they
  are — the floor bounds what a user can be left with, not what a power transition may do.
  platform-idf documents that split and applies the same floor at its own write path
  (`IGuiPlatform::setLcdBrightness`) as defence in depth.
- crosspad-gui's two slider ranges (`Settings -> Display`, the quick-settings drawer) are
  still literals; moving them onto this constant is a crosspad-gui change of its own.

## 2.51.1 — 2026-12-11

### Fixed

- Sequencer: a scene made shorter while it plays, with the playhead past the
  new end (**/2**, **−**, the bars readout, `SEQ HALF`), could strike every
  note of the shortened pattern in one poll. `applySceneBars()` put the
  sequencer's window at zero while the clock kept its old position until the
  next audio block; a poll that ran first fired everything from bar one to
  the stale playhead (3 of 8 `SEQ HALF` on a board). The clock now never
  reports a position outside its loop: `MetronomeNode::positionSamples()`
  and the next `mix()` both fold it into the shorter loop, so the scene plays
  on from the same beat (bar 3 beat 3 of four bars is bar 1 beat 3 of two)
  instead of jumping to bar one off the bar line, and the click and the MIDI
  clock keep their beat. A tempo raised under the playhead leaves the
  position inside the loop the same way. `tests/test_PatternSequencer.cpp` `[bars]`,
  `tests/test_MetronomeNode.cpp`.

## 2.51.0 — 2026-12-04

### Added

- Store shelves: `FwCategory` (`Music`, `Tools`, `Games`), `fwCategoryName()`
  / `fwCategoryFromName()` and `FwStoreKit::category`, read from the catalog
  kit's `"category"` (kept by the card-cache filter). A kit without one, or
  with a name this device does not know, is Music.
- Per-app versions on a kit card: `FwKitDetail::appVersions` (beside `apps`,
  `kFwAppVersionMax` 24 bytes), read from `"app_versions": {"<id>":
  "<version>"}` in a kit-detail version entry and in `manifest.json`, a
  leading `v` dropped, "" when the kit does not say. `fwKitDetailMerge()`
  fills an app's missing version from the other side by app id.
- `AppVersion::version`, the last member: `git describe --tags --always` of
  the app's directory without a leading `v`, "" when git fails or the
  directory is not its own repo (nullptr from an older generator's table).
  `crosspad_generate_app_versions(... JSON <path>)` also writes
  `{"apps": {"<appId>": "<version>"}}` for the packaging tools.
  `tests/test_fw_store.cpp`.

## 2.50.0 — 2026-12-04

### Added

- Note repeat in `PatternSequencer` (`NoteRepeat` in `SequencerTypes.hpp`:
  `Off`, 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T; `setNoteRepeat()` /
  `noteRepeat()` on `ISequencerEngine` and `SequencerController`, default
  no-ops). A pad held through the pad manager's input tap plays again on every
  line of the rate: on the clock's grid while the transport runs, timed from
  the press while it is stopped. Each repeat sounds half a line; under REC/DUB
  it is a note of the take on its line, that long, and the press itself is
  taken one line long. A grid line closer than
  2/5 of a step to the press is skipped, so a press just before a line is not
  a flam. `noteRepeatActive()` tells the platform's poll loop that a held pad
  needs the fast poll while the transport is stopped.
  `tests/test_PatternSequencer.cpp` `[noterepeat]`.

## 2.49.1 — 2026-12-03

### Fixed

- `SequencerController::eraseSeq(idx)` empties the scene asked for, whichever
  of the engine's scenes it is. It compared the index with
  `SequencerLimits::MAX_SEQ_INDEX` (3, the controller's own four-slot
  bookkeeping) and sent anything above it to `clearAll()`, so the Sequencer's
  CLEAR on scene 5, 6, 7 or 8 of a `PatternSequencer` (8 scene slots) emptied
  every scene of the kit. Now only a negative index (the default argument)
  means "all"; an index the engine has no scene for clears nothing.
  `tests/test_SequencerErase.cpp`.

## 2.49.0 — 2026-12-02

### Added

- `EncoderAccel` (`CrosspadSettings::encoderAccel`, NVS `cfg_display/enc_accel`,
  `encoderAccel` in the settings JSON): where a fast turn of the navigation
  encoder steps further than one unit a detent -- `Off`, `Edit` (only while a
  value is being edited; the default) or `Everywhere` (the focus walk too).
  The rule itself is crosspad-gui's.

## 2.48.0 — 2026-11-25

### Added

- `IFxBus` (`crosspad/audio/IFxBus.hpp`, `PlatformServices::fxBus`): one
  effects bus as an insert for a performance FX app -- sources (`FxSource`:
  line 1/2, line 3/4, the mics, USB) sent to it at a level, pre- or
  post-fader, the app's processor (an `IAudioNode`, `process()` in place,
  every block) over their sum, and the result returned to the outputs picked
  (`FxOutput`: Out 1/2, Out 3/4, USB). While attached, a source with a send
  is off its own routes, so the processor carries the dry signal too. Null
  where the platform has no mixer.

## 2.47.0 — 2026-11-25

- `ISettingsUI::leaveStm32Dfu()`: bring the STM32 back from DFU mode (a
  hardware reset of the co-processor). The Settings DFU screen calls it when
  the player taps it; the ROM bootloader reads neither the encoder nor the
  power button. Default no-op.
- Settings > MIDI "Send CC" now sends a Control Change for each pad instead
  of its note (controller = the pad's note number, value = the press
  velocity, at least 1, and 0 on release; same channel and outputs). Before,
  the switch only muted the pads' notes and sent nothing in their place.

## 2.46.0 — 2026-11-08

- `InstrumentLoadNote` (`crosspad/instrument/InstrumentLoadNote.hpp`, header
  only): when and how a song's Pitch sound that would not load is told to the
  player, for every caller that asks the instrument host for it. Said only
  after `kSayAfter` (2) failed tries: the first one often fails only while
  Arrange's auto-freeze bounce holds the PSRAM the beside-kits build keeps
  back, and the retry 2 s later takes. A failure for memory (`no memory`,
  `budget`) reads "Pitch sound needs more memory: remove a track"; another
  reason keeps "Pitch sound did not load: <reason>".
- `SongSounds` follows it: the song's instrument is said only when the retry
  failed too.

## 2.45.1 — 2026-11-08

- `SongSounds`: "Pitch sound did not load" is said only where the song's Pitch
  track is heard (Arrange, the Sequencer, PitchPlay) -- not over a game or
  another app, where the sound plays anyway once the instrument is up.

## 2.45.0 — 2026-11-07

- `SongSounds`: a kit loaded away from Arrange onto a song with kit tracks is
  no longer written into the song. The kit track it would replace keeps its
  kit and plays its freeze (`AudioSong::liveKit` -1), `step()` does not load
  the song's kit back over it, and the player chooses on the way into Arrange:
  `kitChoiceTrack()` / `kitChoiceKit()`, `resolveKitChoice(replace)` (the
  track takes the kit, or the song stays as it was and `takeNewTrackKit()`
  hands the kit to Arrange for a kit track of its own). A pick made from the
  track's seq view (`ArrangeFocus`) is still that track's at once. Another
  song opening drops the choice.

## 2.44.4 — 2026-11-07

- `kit_parse_pads`: a pad sample given as an object with no `"sample"`, or
  with a `"sample"` that is not a string (`{"start":0,"end":100}`,
  `{"sample":5}`), is skipped. It used to assign a null `const char*` to a
  `std::string` (strlen(NULL)), so a hand-edited or third-party kit.json
  panicked the board (LoadProhibited) when the kit was loaded.

## 2.44.3 — 2026-11-06

- `Stm32Settings::sanitizeLongPressMs`: an imported (`fromJson`) or stored
  (`load`) power-off hold above the STM's 3700 ms becomes the 2400 ms
  default, one under 1000 ms becomes 1000. Backups from v1.1.1 and the
  Founders firmware carry the old 4000 default, which the import kept and
  saved under `long_press2`, undoing the 2.44.2 migration.

## 2.44.2 — 2026-11-06

- `Stm32Settings::longPressMs` (the power-off hold) defaults to 2400 ms, not
  4000, and is stored under `long_press2`: a board that saved 4000 under
  `long_press` starts at the new default instead of keeping the old hold.

## 2.44.1 — 2026-11-04

- `InfoRowTable` holds 32 rows, not 24. A firmware with 14 apps already
  needed 25 (firmware, libraries, the apps, MAC and the STM32 identity), so
  the last STM32 row was silently dropped from Settings → Info.

## 2.44.0 — 2026-10-31

- `IInputPairs::inputOn(codec)`: the input a converter hears in the current
  pair ("Mic", "Line 1/2", "Line 3/4"), so a take names what it records; a
  default of null keeps every implementation building. `RecInput::Mic` and
  `Line` are the first and second converter, whatever the pair puts there.
- SNAP: `ISampleTools::requestSnapped(file, starts)` / `snapped()` move each
  cut onto the zero crossing of L+R nearest before it (up to 20 ms back,
  1 ms ahead when there is none, never back over the cut before), so a slice
  does not start mid-wave and click while the hit keeps its attack
  (`SliceMath::zeroCrossing()`, `SampleToolsEngine` job `Snap`). Defaults
  refuse, so other implementations build.
- `SliceKit::perf`: the slices exported as a PERF kit of the user's own
  (`/crosspad/kits/<name>`, category `user`, `own`) -- a WAV per slice,
  `SAMPLES/01.wav`.., with the attack (and its fades) and the pitch written
  into each, so a plain sampler kit plays what the Slice kit plays live. Off,
  the export is the Slice kit as before.

## 2.43.0 — 2026-10-29

- Swing is a scene's own, and so a song's seq track's: `PatternSequencer::
  setSceneSwing()` / `sceneSwing()` / `sceneSwingPerBeat()`; `setSwing()` and
  `swing()` (and the per-beat pair) are the scene on show's. A song's block
  plays with its track's scene's swing (`SongSpan::swingScene`, set by
  SongEngine), a take onto the song comes back off it (`beginSongTake(capacity,
  scene)`), and it is in the freeze key (`SceneLookup::swing`,
  `pieceKey()`) -- left out straight, so a freeze from before still fits.
  `sequences.json` keeps it per scene (`swing`, `swing_per_beat`, only where
  it is not straight). It was one setting for every scene, and never saved.

## 2.42.0 — 2026-10-29

- One kits' engine for every kit track, in place of the kit slots (2.32-2.41).
  Each kit track keeps its own kit (`SongTrack::kit`; a song from before gets
  the song's on the track that played it); `AudioSong::liveKit` (was
  `kitSlots`) is the one the engine plays now, and its kit is
  `AudioSong::kit` -- what the pads play and the Sampler edits. The others
  play their freeze, a stale one standing in (`liveRoute()` -1).
  `setLiveKit()`, `setTrackKit()` and `kitHeld()` keep the two in step;
  `SongSounds::kitLoaded()` gives a kit loaded while a song is open to its
  live kit track. Kit tracks are route 0 (`seqRoute()`), Pitch stays 2.
- Removed with the kit slots' engines: `ISecondKit`, `SecondKitPadLogic`,
  `PlatformServices::secondKit`/`thirdKit`, `SeqTrackSound::kit2`,
  `AudioSong::kitSlots`/`kitSlotOf()`/`slotRoute()`, `kitSlotsNext()`,
  `SmallSamplerEngine`, `ISongEnginePlatform::setKitGain()`/`setKitPan()` (a
  kit track's fader is `setSeqGain(Kit)`), and the harvest
  (`ISongEngine::harvestTrack()`, `ISongEnginePlatform::beginHarvest()`,
  `SongEngine::rtHarvest()`), which only ever ran on a slot's engine. Only
  this firmware's Arrange and platform used them, so this is a minor version
  despite the removals.
- `KitInfo::own` ("own" in kit.json, written only when true): a kit made on
  the board whatever its category. `isUser()` is true for it, so a drum kit
  made from scratch keeps category "drums" (`isDrums()`, its 12 voices) and
  is still the user's to rename and delete.
- `IInputGain::minDbOf()` / `maxDbOf()`: an input's own gain range, within
  which `setGainDb()` clamps. Default 0..`maxDb()` for every input, as before;
  the board's line inputs go -24..+24 dB.

## 2.41.1 — 2026-10-28

- `PadLedController`: `setPadColor()`, `setPadPressedColor()`,
  `setPadPlayingColor()` and `clearPadColor()` repaint the pad whatever it is
  doing. They repainted only while they guessed the colour was on show, and
  the guess was wrong for a sounding pad (it shows its resting colour unless
  `lightsOnNoteOn`/`Off` are set), a muted Loop pad and a held one losing its
  own pressed colour: the new colour waited for the next repaint of the pad,
  usually the finger's release.

## 2.31.0 — 2026-10-27

- A playing track reads the card through a read-ahead
  (`ClipReader::setAhead()`, `kAheadBytes` 16 kB each, from
  `allocRingSegment()` while the song plays): a run of whole sectors instead of
  a 4 kB chunk at the WAV header's odd offset, which was three card commands.
  Eight tracks went from ~700 card reads a second to ~100 (SD_TRACE).
- `ISongEngine::streamAheadFrames()` (new): what the song's ring holds while it
  streams, for a reader of the card that gives way to it.
- PLAY, REC or an open that cancels a freeze no longer waits for it twice: a
  freeze is refused for `kYieldHoldUs` after one gave way (Arrange asks again),
  and a freeze gives way between its pieces, before the next one's setup.
  REC under a running freeze held its caller up to 6 s.
- A take under playback does not wait for the song's lock: a screen holding it
  to draw kept the worker off the ring until it ran dry (PUNCH over eight
  tracks). The notes wait in the sequencer for the next pass.
- ASONG_DBG (`debugLine()`): `yield_max_us`, `fz_setup_max_us`,
  `fz_tail_max_us`, `fz_lock_max_us`, `fill_max_us`, `bg_max_us`,
  `open_max_us`, and `under_at` -- the song's underruns by what its worker was
  doing when the render found the ring empty (wait, fill, read, open, yield,
  background, take, other).

## 2.30.0 — 2026-10-27

- A bounced seq track's audio survives the song being opened again. BOUNCE
  leaves the track's blocks on its renders in `clips/.freeze/`, and `load()`
  emptied every block name with a '/' in it -- the blocks went, and the next
  save wrote the song without them. `is_song_clip_name()` (new): a clip name,
  or one in the freeze folder; `load()` and an element made from a region
  (which copies such a file into its own freeze folder) take both.
- A BOUNCE asked for while the pads play the engine it renders waits for
  them to stop instead of failing with "waiting: ..." (2.29.0); a press
  during the render starts the piece again once they are quiet. Arrange's
  automatic freeze still gives way and is tried again later.

## 2.29.0 — 2026-10-27

- A freeze is never heard. `ISongEnginePlatform::beginRouteCapture()` now
  also keeps the captured engine off the outputs (the board: the mixer's
  tap-only channel), so a freeze that cannot go off the clock -- someone just
  played, a USB host streams -- renders in real time in silence instead of
  playing the track through the speakers. One that would silence the player
  -- its engine is the one the pads play, and they were pressed just now
  (`ISongEnginePlatform::padsPlayedRecently()`, new, default false) -- waits:
  refused, or given up at a press mid-take, with "waiting: ...", and Arrange
  tries it again later.

## 2.28.0 — 2026-10-27

- `SampleFx::keepLength`: with `semitones`, a rendered copy
  (`ISampleTools::requestRendered()`) is transposed without its tempo --
  `TimeStretch::run` to the pitch's ratio, then `repitch` back to the frames it
  had, filters on the way out, reverse on the way in. Two passes over the card,
  the working memory (`TimeStretch::workBytes()`) borrowed from
  `allocRingSegment()` for the run. What the Recorder's FX puts on a clip in a
  song, whose bars must not move. `renderedSamplePath()` names it `_p+3k`.

## 2.27.0 — 2026-10-27

More tracks in a song, kits filed by folder, instruments by group.

### Added

- `AudioSong::kitSlot`, `AudioSong::liveRoute()`: any number of kit tracks
  with a kit of their own take turns on the one second kit engine; the others
  play their freeze. `kSeqScenes` (8): a seq track plays a scene of its own.
  `kTracksV5` (4): what firmware before song `version` 6 holds.
- `KitFolders` (`kit/KitFolders.hpp`): `/crosspad/kits`, `/crosspad/drums`,
  `/crosspad/slicer` -- the kit browser's PERF, DRUMS and SLICE.
- `PortableKitLoader::scanKitFolders()`: one kit list from several folders.
- `InstrumentGroups` (`instrument/InstrumentGroups.hpp`): an instrument's group
  from its name ("BASS_Reese" -> BASS) and its name inside the group.

### Changed

- `AudioSong::kTracks` 4 -> 8. A song with more than four tracks, or more than
  one kit of its own, is written as `version` 6; firmware before refuses it.
- `ISongEngine::requestMerge()` takes a `uint32_t` track mask.
- `autoFreezeNext()` takes a `uint32_t` skip mask and passes over a track whose
  engine is not playing it (`liveRoute()` -1).
- The Slicer's KIT writes to `/crosspad/slicer` (was `/crosspad/kits`).

## 2.26.0 — 2026-10-26

A beat made from nothing on the screen (crosspad-hil beat_session and
beat_to_song): what the two runs found.

### Added

- `ISongEngine::openGeneration()`: moves on every song read in.
- `ISongEngine::elementClipRebakes()` / `ResolvedElement::rebakes`: a block not
  Fresh for a reason of its element's own that a rebake (entered and left)
  mends -- not a cycle, an unreadable song.json, an undecided edit or a child.
- `autoFreezeNext()` (`song/AutoFreeze.hpp`): the seq track to freeze next with
  the song stopped -- every one ARM is not on that is not frozen as it is.
- `RetryBackoff` (`util/RetryBackoff.hpp`): at once, 2 s after a failure,
  doubling to a minute.
- `AudioSong::seqPlaysNothing()`: a seq track of blocks with none left.

### Changed

- With LOOP on (no region), a take that starts inside a song with something
  in it goes round the whole song: its passes are laps, the first with notes
  replaces to the bar of its last note, the next are dubbed. LOOP off, a take
  from past the end and a new song's first take run the song on, as before.
- `SongTransport`'s held bar belongs to the open song (by
  `openGeneration()`): another song, a NEW after a delete under the same
  name included, starts on its bar one.

### Fixed

- A REC punched out while the song played on was silent until the next stop:
  the sequencer's map stayed past the song's new end (`fireSong()` wraps it).
- An element made from a region of kit tracks never baked: it writes the
  song's scenes, `SongScenes` never gives an element the card's old shared
  file, and a render of a track whose blocks hold their notes no longer needs
  its scene (`renderScene()`, mends elements made by 2.25.0).
- Entering an element froze the song's emptied kit tracks (seconds of
  silence each time); an emptied track needs no freeze to be mixed either.
- An element from a region keeps ARM on the track it was on.
- `SongSounds` asked for a song instrument that would not load on every step;
  now on a `RetryBackoff`, and the failure is said once.

## 2.25.0 — 2026-10-25

Elements, stages 1b-4: an element made from a region or a song, the song
around the one being edited, copy or replace for a shared one, and bakes that
never make the player wait.

The v2.24.0 tag already holds the first part of this work -- an element from a
region or a song, the baked view, the resolver, disk bakes with the relink
pass, and the context stem -- though its entry names only TRS MIDI OUT. It is
described here, with the rest.

### Added

- An element from a region or a song: `ISongEngine::requestElementFromRegion()`
  writes [from, to) of the open song as a new element of the library (blocks,
  track settings, kit and instrument, recordings; seq blocks that played their
  scene given its notes; no freezes), `requestElementFromSong()` copies a
  project in, `requestElementDiscard()`, `elementMade()`.
  `ElementNav::makeFromRegion()` lays it where the region was (cleared with
  `AudioSong::clearRange()`, one block on a neutral host track, baked and
  linked); `insertSong()`. `song_copy_file()` / `song_copy_tree()` /
  `song_list_dirs()` (`SongFiles.hpp`). Clip names read from song.json are one
  plain path component (`is_clip_file_name()`).
- Disk bakes and the relink pass: `baked_view()` (`BakedView.hpp`) says what a
  song on the card sounds like from files already rendered; `ElementResolver`
  names each element's bake as it is now, children first, and whether it is on
  the card or can be mixed from it. After every open and every commit that
  moves an element block or the tempo, a relink pass links each block to its
  element's bake where it exists and mixes one from the card where it can, in
  the background (`elementClipState()` Fresh / Stale / Baking / Missing,
  `elementClipWhy()`, `backgroundBusy()`, `backgroundProgress()`).
- The context stem: inside an element the song around it -- every occurrence
  of the element silent -- over the chosen pass, mixed from the card into
  `.bake/C*.wav` and played under it (`requestContext()`, `contextSolo()`,
  `contextState()`, `contextWhy()`, `context_bake_key()`); an element whose
  bake is not made yet plays the older bake its block holds. `ElementNav`
  keeps the parent's blocks and every pass of the focus (`Level::parentBlocks`,
  `Level::occurrences`, `chooseOccurrence()`).
- Copy or replace: leaving an element edited inside that something else plays
  asks (`ElementNav::asking()`, `question()`, `choose()`); Replace keeps the
  edit for everyone, Copy forks it (`requestCopyElements()`,
  `elementsCopied()`, `plan_element_copies()`, `element_copy_title()`) and
  puts the original back from its snapshot (`requestSnapshot()`,
  `requestRestore()`, `requestDropSnapshot()`, `snapshotPending()`). A
  snapshot found on entering is a draft (`draftWaiting()`, `resolveDraft()`).
  Uses of an element (`requestUses()`, `usesOf()`, `usesIndex()`,
  `usesPending()`), whether it changed (`element_edit_hash()`,
  `requestEditHash()`, `ElementNav::changed()`), `requestDeleteElement()`
  refused while anything plays it, `ElementNav::Result::calledOff`.
- Never wait: disk bakes run while the song plays, a piece at a time with
  playback's ring first; a leave whose seq tracks play their freezes and whose
  recordings are fitted opens the parent at once, its blocks on the old bake
  until relinked; with `idleBaking(true)` (stopped, no pad for `kIdleBakeMs`)
  the other songs that play a changed element are relinked on the card.
- The bake cache stays inside min(`kBakeCapBytes`, `kBakeCapShare` percent of
  the card's free room), least recently used first (`.bake/usage.json`); what
  the open song's tree plays and each element's newest bake
  (`AudioSong::newestBake`) are never evicted.
  `ISongEnginePlatform::freeStorageBytes()`.
- A kit saved under its own name makes the freezes that play it stale
  (`kit_saved_notify()`, `kit_saved_generation()`, `KitSaved.hpp`; the
  freeze salt is in the element key). A freeze is stamped with what it was
  rendered through, `SongTrack::freezeKit` (`sound_identity()`, the kit's or
  instrument's files as the element key hears them; `kit` in the freeze's
  song.json object, written only where set), so a kit changed on the
  card in any boot is told: the resolver does not bake from such a freeze, an
  open unfreezes it, and an engine bake that finds one unfreezes it and fails
  -- `ElementNav` freezes it again, once. `seq_track_sound()`.
- An edit not decided yet is no other song's: an element holding a snapshot
  (`AudioSong::snapshotFileName()`, `AudioSong::load(dir, file)`) is resolved,
  baked and linked everywhere from the snapshot (`ResolvedElement::kept`),
  except in the song it was just left to (`ElementResolver`'s `heardDraft`);
  the element open in the engine is never baked or linked from its song.json
  by idle work (`editing`). The snapshot's newest bake is kept by the cache.
- Stale bakes played varispeed: `SongClip::bakeBpm` (song.json, written only
  where set) is the tempo a block's bake was made at; after a tempo change the
  old bake plays resampled, its passes the element's beats at the song's tempo
  (`varispeed_frames()`, `varispeed_step()`), until the bake at the new tempo
  is linked. A block linked before bakes kept their tempo plays as before.

### Changed

- An element's bake key names its folder; a heard track's pan is in it and
  in the bake.
- The worker runs a request made during another; a save due while the song
  streams does not keep the worker from waiting.
- An element's newest bake noted while the song streams is written into its
  song.json once it stops (the open element's in memory, with its next save);
  a usage book the card will not take is given up until the next use, so the
  worker never retries it without waiting.
- `element_edit_hash()` counts each track's stretch mode: a stretch the player
  changes inside an element is an edit (the enter's own fit comes before the
  hash it is compared with).
- `contextState()` is Incomplete, with `contextWhy()` naming the tempo, while
  the song plays at another tempo than its stem was made at.

### Fixed

- A song opened lets go of the last one's seq notes: the engine's cache of
  notes as samples kept the patterns of every song opened (each element enter
  and leave is one) until 32 had piled up, about 18 small blocks of internal
  RAM a song_elements run on the board.

## 2.24.0 — 2026-10-25

TRS MIDI OUT on the STM (STM 1.14, register map 0x0012).

### Added

- `REG_CTL_MIDI_OUT_TYPE` and `Stm32Settings::midiOutType` (NVS
  `cfg_stm/midi_out`, pushed by `Stm32ConfigSync`): Type A or B wiring of the
  jack.
- Loop-test hooks: `REG_CTL_MIDI_TX_SKEW`, `REG_CTL_MIDI_FLIP_SEG` /
  `_FLIP_B3..B0` with `MIDI_SEG_*`, `REG_CMD_MIDI_STATS_RESET` and the
  per-segment counters at `REG_DEBUG_MIDI`.
- `STMRoutingSettings::unpack()`: the two routing bytes back into the bools.

## 2.23.0 — 2026-10-25

Elements: an arrangement inside an arrangement. A block of a song can be
another song, kept as a project of its own in the library and played from a
bake of it.

### Added

- `SongClip::element` and `AudioSong::title` (song.json version 5): a block
  that names an element ref (`.elements/E%08X`, `make_element_id()`,
  `is_element_ref()`, `AudioSong::elementsDir()`) plays the element's bake,
  one pass of it round the block's bars, from the cache in `.bake/`.
- `ISongEngine::requestOpenElement()` opens an element as the song without
  making it the project a boot opens; `requestElements()` / `elements()`
  list the library (title, bars, the elements each uses);
  `requestBakeElement()` / `bakeResult()` mix the open song down into the
  cache, named by what it was mixed from (`ElementHash.hpp`), and find a
  bake that is already there. Core refuses to rename an open element.
- `ElementNav` (`crosspad/song/ElementNav.hpp`, `elementNav()`): Arrange's
  breadcrumb and the jobs behind it, driven by `poll()` from its timer --
  `enter()`, `leave()`, `leaveTo()`, `insertNew()` and `insertExisting()`.
  Entering fits an element made at another tempo to its parent's
  (`StretchMode::KeepPitch` on audio tracks that kept their speed); leaving
  freezes the seq tracks that are not frozen, waits for the fitted copies,
  bakes and links the bake into every block of the element in the parent.
  An element cannot hold itself, directly or through another. Every element
  is fitted to and baked at the song's tempo: a tempo turned inside one is
  put back before its bake. A song opened behind its back (the kit browser,
  `ASONG OPEN`) starts the breadcrumb over, and stops a job before it freezes,
  bakes or links anything in that song.
- `PlatformServices::songSounds` and `SongSounds::settled()`: a leave waits
  for the open level's kit and instrument before it freezes anything.

### Changed

- The elements' list waits for the stop while the song streams, as the save
  does.
- An element block whose pass is shorter than a bar of one beat at the
  fastest tempo plays nothing (a corrupt song.json) instead of becoming a
  segment a frame.
- The element hash reads a kit or instrument named from the card's root
  where the card is mounted (`kitFsPath()`).
- A bake -- the open song's and one mixed from the card -- pans each track
  as the song's render does (`SongTrack::pan`, 2.21.0; `pan_side_gains()`,
  `BakedPiece::pan`), and a heard track's pan is in the element hash.

## 2.22.0 — 2026-10-25

### Added

- Pad meters: `PadMeters` (`crosspad/pad/PadMeters.hpp`), each pad's peak
  as an engine renders it -- linear, after the pad's volume and pan, before
  the mixer's channel. `SamplerEngine::padMeters()` and
  `PitchedInstrument::padMeters()` measure only while enabled: the native
  engine then renders each voice into a scratch block and sums it into the
  bus from there (the same sums, so the output does not change by a bit),
  the pitched one reads the mono render it already makes. `IPadMix` gains
  `setMetering()` and `takePeaks()`, with defaults that report no meters,
  so an existing implementation builds unchanged. What the Pad Mixer shows.

## 2.21.0 — 2026-10-24

### Added

- `SongTrack::pan` (-1 left .. +1 right, 0 centre): a balance as the Mixer's
  pan -- the side it moves away from turned down. Saved in song.json as
  `"pan"` (left out at centre) and in the undo steps. An audio track's clips
  are panned in the song's render, before its meter; a seq track's pan goes
  to the engine its notes play through, as its fader does, through the new
  `ISongEnginePlatform::setSeqPan()` / `setKitPan()` (0 when the song stops;
  a platform without a mixer leaves them alone). A merge puts each track's
  pan into the clip, the target's own excepted while it keeps blocks. The
  Live export carries it (`Mixer/Pan`).

## 2.20.0 — 2026-10-24

### Added

- `IInputMonitor` (`crosspad/audio/IInputMonitor.hpp`,
  `PlatformServices::inputMonitor`): an input heard live, by the `RecInput`
  an app records it as -- its mixer channel sent to every heard output or to
  none, the Mixer's MONITOR at "all" or "off". What Arrange's audio track
  offers beside its input. Null where the platform has no mixer.

## 2.19.0 — 2026-10-24

### Added

- `ArrangeAudioTake` round a loop: with LOOP on, the take is cut into its
  passes and every complete one is imported as a clip of its own, in turn --
  the last is on the track, the others are in the song's clips. The first
  pass runs from the bar the take went in at to the loop's end, each after
  it the whole loop (the region, or the whole song); what was sung after the
  last complete pass is dropped. `Result::passes` says how many.

## 2.18.0 — 2026-10-24

Arrange records audio itself: REC onto an armed audio track takes its input
over the song, and the take lands on the track.

### Added

- `ArrangeAudioTake` (`crosspad/song/ArrangeAudioTake.hpp`, `arrangeAudioTake()`):
  the armed audio track's input recorded with the song from a bar
  (`ISampleTools::startRecordingWithSong`, after the count-in; on its own in
  an empty song), and on STOP laid on the track as one block from the bar it
  went in at (`ISongEngine::requestImport`). `poll()` lands it.
- `SongTransport` drives it: with an audio track armed REC starts and ends
  the take (from the next bar line while the song plays), STOP and PLAY end
  it, and there is no DUB.
- `SongTrack::input` (song.json `"input"`, written when not the mics) and
  `AudioSong::armedAudioTrack()`: `armed` may name an audio track.
- `RecInput::MicLine`: the mics and the line-in summed into one take, both
  codecs' ADCs held. `RecInput` has its own header,
  `crosspad/sampletools/RecInput.hpp`.

## 2.17.0 — 2026-10-24

The metronome's options: how loud, how dense, how long the count-in.

### Added

- `MetronomeNode::setDivision()` / `division()`: 1, 2 or 4 clicks a beat;
  the clicks between the beats play at `kSubdivisionGain`, on the first
  sample of each subdivision (no tick a few samples before a beat that does
  not divide evenly). `MetronomeNode::level()` reads `setLevel()` back.
- `ISequencerEngine::setCountInBars()` / `countInBars()` (1 or 2, default 1,
  `PatternSequencer::kMaxCountInBars`): `countInBeats()` is that many bars of
  the metre; the length is kept while the count-in is off.
  `setClickLevel()` / `clickLevel()`, `setClickDivision()` /
  `clickDivision()` forward to the clock; `SequencerController` forwards all
  six.
- `transportClickLevel()`, `transportClickDivision()`,
  `transportCountInBars()` (0 = off) and their setters, for the top bar's
  metronome options.

## 2.16.1 — 2026-10-24

### Fixed

- `AudioSong::addSeqTrack()`: every new seq track is empty and plays only
  under its blocks (`seqBlocks`), as the second kit's already did. The first
  kit track and a Pitch track used to start as a track from before blocks
  had notes -- their scene over the whole song -- which Arrange drew as one
  empty block from the first bar to the last. Songs saved that way still
  load as they were.

## 2.16.0 — 2026-10-23

The sampler's render: pitched loops on every lap, kernels out of line, a
voice shed when the render cannot keep up.

### Added

- `IAudioNode::lastMixSilent()` (default false): a node says its last
  `mix()` added nothing, and the mixer meters the channel without a pass
  over it. `SamplerEngine` and `PitchedInstrument` answer it.
- `SamplerEngine::shedOne()`: the oldest sounding voice let go (faded, as a
  steal; counted in `sheds`), for a board's audio task to call while its
  pass stays longer than the block.

### Fixed

- A streamed loop stepping a fraction a frame lost its run walk after its
  first lap and read frame by frame (~170 us a voice a block): sixteen
  pitched loops held core 1 until the task watchdog fired. `SampleCursor::
  runAt()` takes the lap offset as `read()` does.
- A voice's step is held to 256 frames a frame: a WAV header claiming
  gigahertz on a pad pitched to the top overflowed the step and the run's
  64-bit phase sums (undefined conversion, a walk past the buffer).

### Changed

- The pitched run is `walkPitched<Ch, Loud>()` and the unit-rate run
  `walkLevel<Ch, Loud>()`: counted once a run, loudness settled once a run
  (none for a loop, whose quiet nothing reads); `hermite4i()` works the
  Catmull-Rom coefficients out in integers (exact for int16 taps, the same
  number to the bit). Steps derived from the parameters are computed when
  they change (`refreshSteps()`), a trimmed one-shot's tail at the note.
  `SampleCursor::readRun()` is gone (its loop is the kernel). Board, 16
  stereo loops: pitched +7 1043-1267 us rising to saturation -> 680 us;
  unpitched 408 -> 354 us. Host digests unchanged.

## 2.15.0 — 2026-10-23

Sixteen streaming voices; a kit's samples resolved from one listing.

### Added

- `forgetKitListings()`: `resolveKitSamplePath()` now answers from a listing
  of the kit's folder and its `SAMPLES/` (two kits, 3 s each) and falls back
  to the stats only for a name the listing lacks. A kit load resolves each
  sample three or four times, and each stat walked the card's path from the
  root: one 16-sample kit was 466 single-sector directory reads.

### Changed

- `SamplerEngine::Params::maxStreamingVoices` 10 -> 16, measured on a v2
  with the board's sector bounce and 32 kB I-cache (platform-idf).
- `dsp::AlignedVector` allocates from internal RAM first on ESP-IDF (the
  render's per-block buffers), PSRAM when internal RAM is short.

## 2.14.0 — 2026-10-23

A seq track's bounce is a freeze turned into audio.

### Changed

- `bounceSeqTrack()` renders the track as `freezeTrack()` does -- a looping
  block's two passes, each render found on the card where it is (a track
  frozen as it is bounces with nothing rendered), off the clock -- and the
  renders become the track's audio blocks, offsets and all; the track turns
  audio and its seq slot is free, as before. Renders a bounced track plays are
  kept by a freeze's clean-up.
- Every bounce, a scene's too, renders off the clock where the platform can
  (`beginOffline()`).

## 2.13.0 — 2026-10-23

A freeze off the clock.

### Added

- `ISongEnginePlatform::beginOffline()` / `endOffline()`: a freeze's render
  runs off the clock where the platform can -- the outputs silent, the clock
  and the captured channels only, as fast as the card keeps up -- and in real
  time where it cannot (default).
- `SongEngine::captureBacklogged()`: the capture's ring past half full, for
  an offline render to wait on.
- `SamplerEngine::streamLead()`: the fewest frames any streaming voice has
  delivered ahead of where it plays, for the same.

## 2.12.0 — 2026-10-23

A freeze renders only what changed.

### Added

- Each freeze render is named by what it plays (`pieceKey()`: the window's
  notes where they fall, run-in and length, the sound and its
  `SongTrack::freezeSalt`, route, tempo) in `clips/.freeze/`. A block the
  same as another in the track, or as it was at the last freeze, is found on
  the card instead of rendered: 18 passes of one pattern and one with an
  overdub render two blocks' worth. A render is written as `.part` and named
  only once whole, so one cut short is never taken for done; renders that
  finished stay when a later one is cancelled, and the next freeze renders
  only the rest. Renders no track names any more are removed at a freeze.
- `BounceStatus::pieces` / `piecesDone`: a freeze's renders, needed and
  through (found or made).
- `SongTrack::freezeSalt` (song.json `fsalt`): moved by an instrument saved
  from edits, so renders of the old sound are not found again.

## 2.11.0 — 2026-10-23

A freeze renders a looping block's two passes, not the whole track.

### Changed

- `SongTrack::freeze` is a list of audio blocks over files (`SongClip` with
  `offset`), not one file. A block whose notes go round is rendered for two
  passes -- the first as it starts, the second as every later one sounds,
  tails of the one before included -- and the second plays as often as the
  block goes round; a block no longer than two passes is rendered whole.
  Each render runs a bar in before what it records (what rings into it) and
  a block followed by a gap gets a bar of what rings on. A 2-bar take round
  64 bars freezes in 4 bars of real time instead of 64. song.json keeps
  `"freeze": {"key", "clips": [...]}`; 2.9's one-file form still loads.

## 2.10.1 — 2026-10-23

### Fixed

- A freeze gives way to everything asked of the song worker, not only PLAY:
  REC and DUB (a new track armed and recorded at once was refused while the
  track ARM had left was freezing), opening a song, an edit (an import waited
  out the whole freeze) and a bounce. PLAY and a take wait for the cancelled
  freeze to put the sequencer back first (`yieldFreeze()`).

## 2.10.0 — 2026-10-23

A pitched sampler voice in a third less, and the pads tap only when wanted.

### Added

- `SampleCursor::readRun()`: read() over a run of one buffer, frame by
  frame the same interpolation. `SamplerEngine` renders a pitched voice's
  steady part with it (no fade, release or trim tail): a Slice kit's voice
  went from ~167 to ~124 us a block on the board, bit for bit the same
  output (the kernel digests hold).
- `SamplerEngine::Counters::pitchedRunFrames` / `pitchedSlowFrames`.
- `SongEngine::capturing()` and `SampleToolsEngine::wantsBus()`: whether the
  pads tap is needed this block, so a platform need not mix it otherwise
  (~48 us a block on the board).

## 2.9.0 — 2026-10-22

A seq track can be frozen.

### Added

- `ISongEngine::freezeTrack()` / `freezeState()` (`FreezeState`): the seq
  track's engine alone, bounced into one clip the song plays in its place
  while the track is not armed (`SongTrack::freeze`, `freezeKey`, kept in
  song.json). The track keeps its notes and stays a Drums, Slice or Pitch
  track. The key is the track's bars, notes, sound and the tempo; anything
  that moves it plays the track live again until it is frozen anew.
- `ISongEnginePlatform::beginRouteCapture(route)`: a freeze records only the
  engine on its track's route, so fingers on the armed track's engine stay
  out of it (default: the pads, as a bounce).
- `SongSounds::keepInstrument(..., changed)`: an instrument built or saved
  from edits makes the Pitch track's freeze stale.

### Changed

- PLAY during a freeze cancels it and plays (the track live); a bounce still
  owns the transport.

## 2.8.0 — 2026-10-22

Every seq track keeps a scene of its own.

### Fixed

- A seq track made while the transport ran took the sequencer's *active*
  scene after `addScene()` -- which, playing, is still the old one until the
  loop ends: another track's. A Slice track added beside a Drums track got
  the Drums scene, its seq view cleared it, and the Drums notes landed as a
  block on the Slice track (22.10.2026). `AudioSong::addSeqTrack()` now
  refuses a scene another seq track plays, and the take that makes a track
  (SongEngine) uses the scene just added.

### Added

- `AudioSong::sceneUsed()`, `sceneForNewSeq(sceneCount, justAdded)`: the
  scene a new seq track takes -- the one just added, else the lowest no seq
  track plays.

## 2.7.0 — 2026-10-22

A logic of buttons lets the notes through.

### Added

- `IPadLogicHandler::buttonsOnly()`: a pad logic whose pads are buttons (the
  MODE map). Only a finger's press and release reach it, and that press is not
  the loop recorder's input; every other note -- the recorder playing back, a
  host's MIDI, an app -- goes to the logic it was pushed over
  (`PadManager::handlePadPress()`/`handlePadRelease()` with their source), so a
  pattern and a DAW keep sounding under the map.

## 2.6.0 — 2026-10-22

Drums, Slice, Pitch and audio in one song.

### Added

- A Pitch track has a route of its own: `AudioSong::seqRoute()` is 2 for it
  (0 the pads' kit, 1 the second kit), `kMaxSeqTracks` 3, and
  `freeSeqRoute()` offers a Pitch track beside two kit tracks.
  `PatternSequencer::kRoutes` 3; its held-note masks are 64-bit.
- `SeqTrackSound::playPitch()`: a sink's route-2 note on the instrument.
- A Pitch track playing its scene over the whole song lays it as notes on
  route 2 (flatten(), a bounce), since the clock's scene is the pads' kit's;
  every such track counts in a song's length.
- `IKitPicker::open(..., KitList)`: the browser opened on Perf, Drums or
  Slice; the two-argument open() is unchanged.

### Changed

- Song files: a Pitch track beside kit tracks is `version` 4 (older firmware
  keeps a Pitch track only alone). Loading keeps the first seq track on each
  route.
- `SeqTrackSound::routePitch` / `route()` are no longer set by this line's
  Arrange; kept for consumers built against 2.5 (route 0 to the instrument
  while set).

## 2.5.0 — 2026-10-21

The Slice kit: one WAV in regions, a pad each, played with one voice.

### Added

- `KitEngine::Slice` (kit.json `"engine": "slice"`): a kit whose pads are
  regions of one WAV (`{sample, start, end}`), played by the sampler engine
  with every pad in choke group 1 -- a hit cuts the one sounding.
- `KitInfo::pitch` (kit.json `"pitch"`, -24..+24): the whole kit's transpose
  on top of each pad's, realtime. `Pad::attack` (`"attack"`, ms) and
  `KitPad::attackMs`: a pad's own fade-in; 0 / < 0 is the engine's.
- `KitInfo::isDrums()`, `voiceCap()` (`kDrumVoices` 12 for a drum kit),
  `playsOnSampler()`; `TakeSpec::voiceCap`, `TakePad::attack`.
- The Slicer's KIT (`SampleToolsEngine`) writes a Slice kit: the loop once,
  as it is, as `SAMPLES/loop.wav`, each pad a region of it, the kit's pitch
  and each pad's attack -- not a WAV per slice with both written into it.
- `SamplerEngine::kTrimFadeMs`: a one-shot whose trim ends inside its file
  fades out over its last 5 ms instead of stopping on a click -- what the
  Slicer used to write into a file per slice. The block render's recorded
  digest moves with it (its pad 6 is such a trim); with the fade off it is
  the old one.

## 2.4.0 — 2026-10-21
### Added

- `REG_CTL_SIM_PADS_HI`/`_LO`/`_SECS` (0x0352..0x0354): pads held without a
  finger for a bench test -- a mask OR'ed into `REG_IN_PADS_*` for SECS
  seconds, kept across an ESP reset (CrossPad/CrossPad_STM32_r2
  `feat/console-hold-pad16`). Lets a bench boot the ESP with pad 16 held,
  the return to the main firmware. Test registers: `STM32_PROTO_VERSION`
  stays 0x0011, and an STM without them ignores the writes.

## 2.3.0 — 2026-10-21

The 1.x line's adaptive hit window (1.71.0 there, CrossPad/crosspad-core#42).

### Added

- Adaptive hit window (STM 1.12, proto 0x0011): `REG_CTL_BTN_HIT_MODE`
  (0x034E, 0 fixed / 1 adaptive), `_HIT_MIN_MS` (0x034F), `_HIT_PEAK_DROP`
  (0x0350, raw ADC counts) and `_HIT_PEAK_SAMPLES` (0x0351). Adaptive sends
  the note-on once the press has peaked -- that many samples in a row that
  much shallower than the deepest -- not before the minimum and never after
  `pressDebounceMs`. `Stm32Settings::hitMode`/`hitMinMs`/`hitPeakDrop`/
  `hitPeakSamples` (NVS `hit_mode`, `hit_min_ms`, `hit_drop`, `hit_samples`;
  JSON in the pad tuning, clamped 0..1, 0..15, 0..255, 1..8), defaults the
  STM's own (fixed, 2 ms, 32, 2); `Stm32ConfigSync::pushAll` writes them.
  `STM32_PROTO_VERSION` 0x0011; an STM 1.11 ignores the writes.

## 2.2.0 — 2026-10-20

UX 2000 from the 1.x line (Steve's 1.71.0 and 1.72.0 there, 5b0d106 on the
board): two kit tracks in a song, the Chord Designer, and seq takes that fill
their loop. STOP keeps 2.1.0's rule.

### Added

- `AudioSong`: up to two seq tracks (`kMaxSeqTracks` 2) -- two kit tracks, or
  one Pitch track alone. `seqRoute()` says which engine a seq track plays
  through: 0 the pads' (the song's kit, or the instrument), 1 the second kit
  engine, for a kit track with a kit of its own (`SongTrack::kit`).
  `freeSeqRoute()`, `seqTrackOnRoute()`; `addSeqTrack()` takes the kit (the
  song's on route 0, the track's own on route 1). `armed` and
  `armedSeqTrack()`: the seq track REC and DUB take onto. A file with two
  seqs or a track's own kit is `version` 3; one with seqs that cannot all
  play keeps those that can.
- `PatternSequencer`: routes. `SongSpan::route`, a `RoutedSink` that gets the
  route with every note, per-route held notes (the same pad on both kits),
  `setSongRoutesMuted()` (a REC on one kit track leaves the other playing),
  `setSceneRoute()` for the scene on its own clock. A sink that knows only
  the pads plays route 0 and nothing else.
- `ISecondKit` (`crosspad/sampler/ISecondKit.hpp`) and
  `PlatformServices::secondKit`: the second kit, held by path, played by
  note. `SecondKitPadLogic` (in `SeqTrackSound::kit2`): the fingers on it.
- `IKitPicker` (`crosspad/kit/IKitPicker.hpp`) and
  `PlatformServices::kitPicker`: the platform's kit browser, opened by an app
  for a kit of its own -- handed back, not loaded.
- `ISongEnginePlatform::setKitGain()` and `seqLevel()` (defaults keep a
  one-kit platform as it was); `IKitManager::readKitCopy()` (a kit's copy,
  the list and the current kit untouched).
- `crosspad/music/ChordDesigner.hpp` (`crosspad::chords`): a progression of
  up to sixteen chords -- root, quality (maj, min, 7, maj7, m7, 9, m9, 13,
  dim, sus4), inversion -- voiced close, open or wide by `notes()`; twelve
  genre presets (FUNK .. POP, INIT); the edits (root, sharp, quality,
  inversion, add, append, remove, move) and `valid()` for a stored copy.
  Absolute chords, not degrees: MusicTheory's progressions are untouched.
- `PlaySettings::padSilent`: pads that make no sound, for a chord list
  shorter than sixteen. `rebuildPadMap()` clears it; `InstrumentPadLogic`
  plays nothing on such a pad (it used to fall back to the pad's own note).
- `instrumentOpenRequest()` / `instrumentTakeOpenRequest()`
  (`InstrumentPlayState.hpp`): an instrument another screen picked for Pitch
  Play, taken once as it starts. For the kit browser's PITCH list.
- `SamplerEngine::ringsWaiting()`: voices the last `serviceIo()` pass could
  not give a ring. For a platform that grows its stream pool on demand.
- `SongSounds` holds the song's second kit (`PlatformServices::secondKit`)
  every step and says once when it would not load.

### Changed

- `SongEngine` lays every seq track on the sequencer's map on its route, takes
  a REC or DUB onto the armed track, mutes and fades each route on its own,
  meters each from its engine (`seqLevel()`), and plays the seq view of a
  second kit's block on that kit (`setSceneRoute()`). A track's kit is part of
  an undo step. Playing with the seq view open runs the scene it edits, so a
  part recorded there with SYNC goes into its block, on either kit track.
- A voice whose ring the pool cannot give is no longer refused at once: it
  asks again on every `serviceIo()` pass while its head plays, and is
  refused (`streamRefused`) only `kRingRetryFrames` before the head ends.
- A seq track's bounce (`bounceSeqTrack()`) takes only the bars its blocks
  play, first block to last, and the clip lands on the first block's bar:
  the take runs in real time, and a one-bar block in a 64-bar song was 64
  bars of waiting.
- A REC shorter than the loop it was played in goes round to the loop's end
  -- the region, or a looping song's end over bars the track has free --
  as one block whose pattern is the shortest that holds the notes and
  divides the loop: one bar played into four is that bar four times, not a
  bar and silence. `AudioSong::putSeqTake()` takes the block's length.
- The seq view's x2 lengthens a block its notes go round in once they
  outgrow it, so x2 always lengthens the block in Arrange too.
- `FrameRing` holds up to 64 segments (1 MB) and asks for those past its
  minimum with `missingSegs` 0, which a platform may refuse sooner. The ring
  sizes stay the platform's (`SongEngineSizes`); the board asks for a 1 MB
  bounce ring, where card stalls of ~0.5 s failed 2-minute bounces "card too
  slow" at 128 kB.
- `SongSounds`: a kit given to the song after it settled (Arrange's kit
  track) is loaded as an opening song's is, and a kit load that finishes
  after the song was given a newer kit no longer writes over it -- the newer
  pick wins.

### Not taken from the 1.x line

- "STOP is back to bar one at once" (`SongTransport::stop()`,
  `SequencerTransport::stop()`): 2.1.0's rule stays -- a STOP that ends a
  take rewinds, a STOP while playing stops in place and a second one rewinds.

## 2.1.0 — 2026-10-19

The 1.x line's 1.71.0 on top of 2.0.0.

### Added

- A Loop pad is a launch/mute toggle (platform-idf#82): a hit starts it, on
  the next bar line while the clock runs (to the frame, in the render) and at
  once while it is stopped; a hit while it sounds mutes it with the clock
  running -- the voice keeps advancing and streaming -- or stops it with the
  clock stopped; a hit while muted unmutes it at its current phase; a hit on
  a launch still waiting cancels it; the clock stopping ends every loop.
  `SamplerEngine::setBarClock()`, `loopState()`, `Params::muteMs`, counters
  `loopsQueued`/`loopsLaunched`; `MetronomeNode::framesToBar()`;
  `PadLedController::notifyNoteDimmed()` for a muted or waiting loop.
  The dimmed colour keeps the playing colour's hue at half its brightness,
  its brightest channel between an eighth and a quarter of full scale.
- `transportSetHome()` / `transportGoHome()`: a home target the transport
  returns to when the holder that claimed it is left stopped (the pattern on
  the board and the simulator), so the top bar's REC/PLAY never stay greyed
  after an app that claimed them.

### Changed

- `SequencerTransport::stop()`: a STOP that ends a take -- recording,
  overdubbing, or armed and counting in -- goes back to bar one, so PLAY plays
  the take from its start. A STOP while only playing still stops in place,
  and a second one rewinds.
- `KitInfo::pads` is a lazy `KitPads`: a listed kit costs a pointer, not
  `KIT_PADS` pads (1176 -> ~220 B a kit); the block, once there, keeps its
  address for the kit's life.

### Fixed

- `PortableKitLoader::scanKits()` lists every kit on the card: it counts them
  first and reserves the list once, at the count plus `kSpareKits`. Grown by
  doubling from a guess, a card of 88 kits needed a 64 kB and a 128 kB block
  at once; on a boot with the update check on WiFi that copy threw and the
  list stopped at 64 kits. Short of one block that big, the spare goes first,
  then whole kits, and the scan says how many it left out. `addKit()` takes
  the slot of a kit removed since the scan once the spare room is used up.
- The first take survives its STOP: the song opens at start, and the scenes
  store keeps a take played before a song was open. A song with nothing in
  it takes the loaded kit.
- The pad input tap skips `EventSource::App`: an app playing the pads itself
  (a kit preview) is not recorded into a take.
- Sample tools: a take borrows lent arena memory and a reclaim ends it written
  out; no new take while a cut one is closing; a take that got nothing leaves
  no file.

## 2.0.0 — 2026-10-18

The open-source baseline: core holds no ESP-IDF, FreeRTOS or board-revision
code any more, and builds as a plain CMake library. Contains every release
from 1.54.1 to 1.70.0 below (1.56.0..1.62.0 and 1.70.0 are described in their
commits).

### Removed

- `EspEventBus`, `Drv2605Driver` and `EspDspFft` (now in
  crosspad-platform-idf) and `FreeRtosEventBus` (now in crosspad-pc). Core
  keeps the interfaces (`IEventBus`, `IVibration`, `IFft`) and `SyncEventBus`.
- Board profiles: `crosspad/config/boards.h`, `crosspad/config/board/*.h`,
  `CROSSPAD_BOARD`, `BOARD_CROSSPAD_V1`/`V2`/`PC` and the `board` group of
  `features.schema.json`. The `BOARD_*_DEF` defaults keep their names and
  values in `Configuration_adv.h`, each overridable with `-D`.
- `CROSSPAD_HAS_ESP_DSP`, `CROSSPAD_HAS_ESP_DSP_FFT` and the PUBLIC
  `CROSSPAD_USE_ESP_DSP=1` and `CROSSPAD_SIMD_PIE=1` definitions; a consumer
  that uses esp-dsp itself defines its own. The ESP-IDF component requires
  only ArduinoJson.
- `CROSSPAD_DSP_PIE` and `dsp::pie::*` (the S3's EE.LDF.128 / EE.STF.128
  loops) and the TRUNC.S / CLAMPS steps of `dsp::floatToInt16()`: the
  ESP-IDF platform registers them with `dsp::setAudioKernels()`.
- `crosspad/fw/FwCardActions.hpp`: the kit card's action table is in
  crosspad-gui (`crosspad-gui/fw/FwCardActions.hpp`).
- `Stm32Manager::checkDfuMode()`, `setResetCallback()`,
  `setDfuButtonCheckCallback()` and their typedefs.
- `PadAnimator::stop()` without a token (use `stopAll()`).

### Changed
- `CrosspadSettings::launcherStyle` defaults to `LauncherStyle::List` (was Grid), in the constructor and in `load()`.

- `dsp::mac()`, `macPanned()`, `scaleStereo()`, `peakStereo()`,
  `clampPeakStereo()`, `biquadStereo()` and `floatToInt16()` keep their
  names and results; each runs the kernel the platform registered, or the
  portable one (`dsp::fast::*`).
- `WavLayout::parse()` without a chunk list stops once it has the data;
  the results are the same. `WavLayout::fileBytes` is 0 after an unclamped
  `wavReadLayout()`.
- `control::readMixerLevels()` takes the mixer non-const (the limiter
  readings are taken) and needs its `getChannelTrim()`,
  `getOutputCeiling()`, `takeOutputLimit()` and `kTapLimit`.
- `IKitConvertHost::makeDir()` defaults to `IFileSystem::makeDir()`, and
  `KitRateConverter` lists, stats and removes folders through
  `getFileSystem()`.
- `SampleToolsEngine`: a take with the song while the song already plays
  goes in at its next bar line instead of restarting it
  (`RecStatus::fromBar` is that bar).
- `Stm32Manager::init()` takes an `IClock&` instead of a `CrosspadStatus*`.
  `start()`/`stop()` no longer create or end a task: the platform calls
  `tick()` every `Stm32Manager::kTickPeriodMs`.
- `PadAnimator`: every starter (`startProgress()`, `showFrame()`,
  `playSuccess()`, `playError()`, `playBootAnim()`, `startCharging()`)
  returns an `AnimToken`; `stop(AnimToken)` stops only that animation and
  returns `bool`. `showFrame()` always starts a new frame; repaint a running
  one with `updateFrame(token, colors)`.
- `IPadLogicHandler::onPadPan()` (and `PadManager::notifyPadPan()`) carry
  -64..63, as every producer always sent, documented as -127..127 before.
- `PadManager`: once `onDeactivate()` returns, no pad-logic callback is in
  flight. Changing the active logic may therefore block for the length of a
  callback on another thread; do not change it from inside a pad callback.
- `IEventBus::unsubscribe()`: after it returns the handler is not running
  and is never called again -- except a handler unsubscribing itself from
  inside its call, which completes. Handlers may subscribe, unsubscribe and
  post on the bus that called them.
- An app's `destroyLVGL` may be called with `nullptr` when its root is
  already gone.

### Added

- A plain CMake target `crosspad-core` from the same `CMakeLists.txt` as the
  ESP-IDF component; `CROSSPAD_CORE_USE_LVGL` sets `USE_LVGL` for core and
  its consumers alike.
- `cmake/crosspad_app_registry.cmake` (`crosspad_generate_app_registry()`,
  the `REGISTER_APP` scan) and `cmake/crosspad_git_rev.cmake`
  (`crosspad_git_rev()`), shared by the CMake platforms.
- `FftBackend` and `setFftBackend()`: a platform registers its accelerated
  FFT; `createFft()` falls back to `PortableFft`.
- `dsp::AudioKernelTable` and `dsp::setAudioKernels()`: a platform registers
  its render kernels; `dsp::fast::floatToInt16With()`, `fast::truncSat()`
  and `fast::clampS16()`, the int16 loop a platform instantiates with its
  own steps.
- `SongEngineSizes` and `ISongEnginePlatform::sizes()`: ring and card-access
  sizes come from the platform.
- `SampleToolsEngine` behind `ISampleToolsPlatform`: the Recorder's and
  Slicer's engine, portable, with `requestNormalized()`.
- `IFileSystem` (list, stat, make/remove directories, rename, unbuffered
  reads), `PosixFileSystem` (the default), `getFileSystem()` and
  `PlatformServices::fileSystem`; it replaces crosspad-gui's own.
- `SubscriptionTable`: a subscriber list with the `unsubscribe()` contract,
  for event-bus implementations.
- `InfoRowTable`: the Settings -> Info rows.
- `dsp/SpectrumBars.hpp`: a spectrum analyser's Hann window, log-frequency
  bar mapping and dBFS levels (`dsp::spectrumHann()`, `spectrumMapBars()`,
  `spectrumBarHz()`, `spectrumLevels()`), from crosspad-gui's scope view.
- `wavReadLayout()` and `WavLayout::blockAlign`: one RIFF walk for every
  WAV reader -- the engine's rules in `WavLayout::parse()`, the lenient
  ones (either chunk order, declared sizes unless clamped) here.
- `FwDownloader` (with `IHttpStream`, `ISha256`, `FwBlocklist`): the
  resumable, signature- and SHA-256-checked package download.
- `crosspad/fw/FwPackage.hpp`: `fwPackageName()`, `FwPkgVerdict`,
  `FwSlotState`, `FwSlotInfo`; the kit icon format constants
  (`kFwIconSide`, `kFwIconBytes`, ...) in `FwCatalog.hpp`.
- `crosspad/control/*`: the device-control verbs read into plain structs
  once for every platform -- `KitStatus`, `KitList`, `LedState`,
  `MixerLevels` (with `MixerTapLevel`, each channel's `trim`, each output's
  `limit` and `ceiling`), `PitchedStatus`, `WaveStatus`, `PadInput`,
  `AudioLevel`, `AppName`.
- `IPadLogicHandler::kPanMin`, `kPanCentre`, `kPanMax`, `kPanWireCentre`
  and `panFromWire()`.
- `PadAnimator::AnimToken`, `kNoAnim`, `owns()`, `updateFrame()`,
  `stopAll()`; `Stm32Manager::tick()` and `kTickPeriodMs`.

### Fixed

- `SyncEventBus` called handlers with its mutex held: a handler that
  subscribed, unsubscribed or posted on the same bus deadlocked.
- A pad press or touch racing an app's teardown could reach the handler
  after `onDeactivate()`, starting or arming a note nothing would release.
- `MetronomeNode`: during the block that took a transport move,
  `positionSamples()` and `countInSamples()` still returned the old position.

## 1.69.0 — 2026-10-17

### Added

- `SamplerEngine::Params::streamBlocks`: blocks in a streaming voice's ring
  (`StreamWindow::kDefaultBlocks`, 4, by default). The board sets six: with
  four (279 ms of lookahead at 44.1 kHz stereo) a streamer stalled behind a
  kit load's directory walks ran voices dry -- 10 underruns in 18 swaps at
  20 hits/s; with six, 1 in 30.

## 1.68.0 — 2026-10-17

Merge of the kit-rate line (1.66.0 there) into the touch-preload line
(1.66.0 and 1.67.0 below): both sets of additions, one version.

### Added

- `crosspad/kit/KitRateConvert.hpp`: a kit's samples converted for good to
  the engine's rate. `KitRateConverter` plans (every sample's header, the
  free space, what a stopped run already wrote), writes each file into
  `<kit>/<rate>/` (`44k1/`) through `.part` and a read-back, then retargets
  the kit's JSON in one atomic save with the trims scaled; `tidyKit()`
  removes the originals that nothing names any more, `.originals` keeping
  the list across a power cut. Metadata keeps its meaning: `smpl` loops,
  `cue `, `ltxt`, `bext`, `fact` are scaled, `PEAK` and padding dropped.
  The board's I/O, memory and pacing behind `IKitConvertHost`.
- `KitInfo::keepRate` (JSON `keep_rate`): the kit is played at its own rate
  on purpose -- nothing offers to convert it. Read and written with the kit.
- `FftResamplerStream::begin(..., oversample)`: the read-out's zero-pad
  factor, 2 as before by default. The converter reads at 8x: images of a
  19 kHz tone at -69 dB instead of -30.
- `crosspad/audio/WavLayout.hpp`: the one RIFF/WAVE parser, with the
  native engine's rules (a `fmt ` of 16 bytes or more before the `data`, at
  most 64 chunk headers, the tag not looked at for 16-bit). The engine's
  `describe()` and the kit rate converter both read their headers through
  it, so a file one plays is a file the other accepts.

## 1.67.0 — 2026-10-16

A pad's voice made ready while its velocity is still being measured.

### Added

- `SamplerEngine::arm()` / `fire()` / `disarm()` and `kArmTimeoutMs`: a touch
  claims and fills a voice (sample, trim, cursor, pitch, envelope start) and
  leaves it Armed -- unheard, cutting and stealing nothing; the velocity
  fires it (level, choke and own-pad cut, room under the caps, the layer
  again where it splits by velocity or the sample was swapped). A touch that
  leaves, a hit other than the armed one, a mutation or the timeout end it.
  `Counters::armed/armFired/armCancelled/armExpired`.
- `IPadLogicHandler::onPadTouch()` (default: nothing) and
  `PadManager::handlePadTouch()`.
- `CROSSPAD_CMD_PAD_TOUCH` 0x22 (STM->ESP `[pad, touching]`), decoded by
  `Stm32MessageHandler` into `PadManager::handlePadTouch()`. An STM that does
  not send it changes nothing.

### Changed

- `SamplerEngine::noteOn()` in steps it shares with `fire()` (layer, plan,
  cut, room, fill, start); same order of effects, same output to the bit.

## 1.66.0 — 2026-10-16

The A/B switch of the audio kernels goes, now that the board has chosen
(16.10.2026: PIE fastest, and exact where it must be).

### Removed

- `dsp::KernelMode`, `kernelMode()`, `setKernelMode()` and
  `crosspad/dsp/AudioKernelsRef.hpp` (`dsp::ref::*`): a kernel runs PIE
  where it is compiled in and its buffers are on 16 bytes, the portable loop
  otherwise. Introduced in 1.64.0 for measuring and never released, so a
  minor bump: nothing outside this line called them.
- `SamplerEngine`'s frame-by-frame render (`renderVoiceRef`).
- `dsp::macPanned()`'s scratch argument, and `PitchedInstrument`'s scratch
  block for it.

### Changed

- `dsp::Biquad` lives in `AudioKernels.hpp`.
- The host tests keep the old loops as a test-local oracle; what the old
  sampler render and EQ chain played is kept as digests recorded through them.

## 1.65.0 — 2026-10-16

Merge of the note-latency line (1.63.1, 1.64.0 there) and the audio-SIMD
line (1.64.0 below): both sets of additions, one version.

### Added

- `IAudioBuffer` (`crosspad/audio/IAudioBuffer.hpp`) and
  `PlatformServices::audioBuffer`: the render block and how far ahead of the
  DAC it renders, chosen live from the choices the platform offers.
- `AudioEngineSettings::queueFrames` (NVS `cfg_audio_eng/q_frames`, JSON
  `audioEngine.queueFrames`, 0 = the platform's default, at most 4096).
- `SamplerEngine::setOverloaded()` and `Counters::sheds`: while the platform
  says its render is over budget, a note takes the oldest voice's place
  instead of adding one -- what `PitchedInstrument::setOverloaded()` does.

### Fixed

- A Loop pad longer than its head and stream ring keeps playing: the window
  numbers a looping voice's laps one after another and streams the lap's
  streamed part again; before, the voice went silent after one lap and one
  head. `SampleCursor::span()` and the block render follow the laps too.

## 1.64.0 — 2026-10-16

### Added

- `crosspad/dsp/AudioKernels.hpp`: the render's float loops -- `mac`,
  `macPanned`, `scaleStereo`, `peakStereo`, `clampPeakStereo`,
  `biquadStereo` -- branchless and one pass each, with the ESP32-S3's
  128-bit float loads and stores (`EE.LDF.128` / `EE.STF.128`) where
  `CROSSPAD_SIMD_PIE` is set (core's CMakeLists sets it for esp32s3).
  `AudioKernelsRef.hpp` keeps the loops they replace; host tests hold the
  kernels to their bits. `dsp::setKernelMode()` picks reference, portable or
  PIE at run time -- a prototype's switch, for timing both on the board.
  The dispatching functions are out of line (`src/dsp/AudioKernels.cpp`): one
  copy of each kernel in an image, not three inlined into every caller.
- `crosspad/dsp/AlignedVector.hpp`: a vector on 16 bytes, for buffers the
  PIE kernels should take.
- `SampleCursor::span()`: the frames `sample()` would read straight from one
  run, and where they are.

### Changed

- `SamplerEngine` renders a voice's block in runs with its state in locals:
  the same samples, bit for bit, in a fraction of the time.
- `EqChain` runs both channels of a section in one pass; `PitchedInstrument`
  adds a voice into the bus in one pass instead of four.
- `PitchedInstrument.hpp` no longer defines `detail::accumulatePanned()` or
  `CROSSPAD_HAS_ESP_DSP`; it is `dsp::macPanned()`.

## 1.63.0 — 2026-10-13

Merge of main's 1.55.0 line into the native-engine line (1.56.0..1.62.0, see
their `feat`/`fix` commits): both sets of features, one version.

### Changed

- `PatternSequencer`: a recorded press carries its performance (`perf`) and
  its unwrapped clock count (`elapsed`) both; `strike()` holds a note for
  what is left of its length after the poll it sounds in, for a scene's
  notes and a song block's alike.
- The audition (`previewStart()`) pans through `SamplerKit::panGains()`, so
  it plays centred at unity like a pad on the native-engine line, not 3 dB
  under.

## 1.55.0 — 2026-10-12

### Added

- `IOutputLevels` (`crosspad/audio/IOutputLevels.hpp`) and
  `PlatformServices::outputLevels`: the board's physical outputs -- speakers,
  jacks -- each with its own hardware level after the DAC and its own mute,
  and the mixer output each one carries. Null where the board has none.

## 1.54.1 — 2026-10-12

### Fixed

- A rev 1.x encoder (5-byte `CMD_ENCODER_COUNTER`, raw LPTIM count) stepped
  every second click: its steps came from A/B lines made up from the count
  on the assumption of 4 counts a click resting at 1 mod 4. Measured on
  PCB 1.9 it is 2 counts a click, and the count runs 0..60 (the STM passes
  `TIM_CHANNEL_ALL`, 0x3C, as the LPTIM period), so every wrap moved the
  detents to the other parity. The count is now unwrapped and a step taken
  where the knob lands in a detent; a wobble in one is no step.

## 1.54.0 — 2026-10-11

### Added

- `Stm32MessageHandler::setPadEdgeCallback()`: pad presses and releases from
  `CMD_BUTTONS_DIGITAL` go to the platform. A rev 1.x board's UART-only STM
  sends no note-on, so these frames are its only pad events; unset, the
  handler keeps dropping presses and releasing through `PadManager`.
- `Stm32MessageHandler::setVersionReplyCallback()`: `CMD_VERSION_REPLY`
  (`[pcb_rev, api_version]`, the rev 1.x STM's answer to a version request)
  reaches the platform instead of being dropped. So does the reply of a
  PCB 1.9 STM built before that command existed, `[F0 7D 13 api F7]` (the
  PCB number in the command byte), which read as a short status frame.

## 1.53.0 — 2026-10-09

Merge of the native sampler engine (1.49–1.52 on its branch) and WiFi remote
(RemoteFrame, enableRemote). Both lines were numbered on their own branches;
this is the first number above every one either of them used.

### Fixed (pitched crash, 2026-10-09)

- Memory generations for the pitched bank: `SampleBank` takes an optional
  `MemoryGenerationFn` (a counter its owner bumps on every wholesale wipe of
  the allocator's memory -- the device's engine arena reset), stamps itself
  with it, and once it is `stale()` carves nothing more and its destructor
  *forgets* its blocks instead of freeing them into the heap that replaced
  them ("CORRUPT HEAP: Bad head", in kit_churn). `generation()`,
  `stale()` are new. `PitchedLoadEnv::generation` stamps the bank; a build
  that sees the generation change fails with "memory reset during the build"
  and frees no transient block from before the wipe. Source-compatible (the
  parameter and the field default to null). Tests: `[generation]` in
  `tests/test_SampleBank.cpp` and `tests/test_PitchedKitLoader.cpp`.

### Fixed (merge review, 2026-10-09)

- `SamplerEngine::serviceIo()` let two callers walk the voices at once (the
  streaming task and a teardown's wait); only the audition's half was
  guarded. One pass at a time now: it returns `bool`, false for the pass
  that was turned away (source-compatible for callers that ignore it).
  `ioIdle()` says no pass is in the voices or the audition.
- `SamplerEngine::abandonVoices()`: a teardown whose render is parked (the
  USB audio profile) had voices that never ended and windows that stayed
  open on freed heads. It closes every voice's ring once (Finished ones
  too), frees the voices and clears the pad bits; refused while a pass is in
  the voices. Tests: `tests/test_SamplerTeardown.cpp`.
- `crosspad/sampler/KitTake.hpp`: `TakeSpec`/`TakePadSpec`, a plain-data copy
  of what a native take or a pad rebuild reads from a kit, made on the thread
  that asks (no I/O) so the worker never reads a `KitInfo` the UI may free;
  `WorkerGate`, start-or-queue for that worker with no request lost to a
  worker on its way out; `arenaLendKeep()`/`arenaMayLend()`, the arena loan
  judged on the largest free block. Tests: `tests/test_KitTake.cpp`.
- `LatestWork<T>` (`KitTake.hpp`): the take's hand-over -- newest copy,
  `WorkerGate`, and a state derived from the gate (busy from the request to
  the worker's last pass, then the last outcome), so a retake folded into the
  pass before it can no longer leave the state "taking" for good.
- `ScopeTap`'s count is 32-bit (`written()` returns `uint32_t`): a 64-bit
  atomic is not lock-free on the board and the tap is written by the render.

### Added (audition, 2026-10-09)

- `SamplerEngine` plays one file outside the kit as an audition:
  `setPreviewSource()`, `previewStart(path, first, last, gain, balance)`,
  `previewStop()`, `previewBusy()`, and `mixPreview()` to render it on a
  channel of its own. The streaming thread (`serviceIo()`) reads the header,
  takes the voice's ring from the pool and feeds it; the note thread only
  writes a sequence-locked request. A card that falls behind is a gap, not
  the end -- for `kPreviewGapMaxMs` (2 s); a first block that never comes
  is given up after `kPreviewPrimeMaxPasses`; a stop in a gap, a header no
  engine plays, an empty pool and a kit swap (`beginMutation()`) all leave
  it idle with its ring back. `previewAbandon()` for a teardown whose render
  is parked. What the prebuilt streamer's spare voice did for the file
  browser and the start-up sound. Tests: `tests/test_SamplerPreview.cpp`
  (22, nine of them failure paths).

### Changed (image size, 2026-10-09)

- The set-up, take and report functions of the files a board builds `-O2`
  for their render (`SamplerEngine`, `BlockPool`, `PitchedInstrument`) are
  marked `CROSSPAD_COLD` (GCC `cold`: built for size, behaviour unchanged).
  The render, note and refill paths are untouched.

### Added (WiFi remote, feat/remote-frame — numbered 1.48.0 on its branch)

- `crosspad/net/RemoteFrame.hpp`: `parseRemoteRequest()`, `formatRemoteReply()` — the `<id> <line>` frame of the WiFi remote (MQTT `cp/{serial}/req|rsp`), limits `kRemoteCommandMax` 512 / `kRemoteReplyMax` 4096. Tests: `tests/test_remote_frame.cpp`.
- `WirelessSettings::enableRemote` — WiFi remote management (default on; NVS cfg_wireless/remote, JSON enableRemote)

### Added (native sampler engine, feat/native-sampler-engine — 1.49–1.52 on its branch, 1.40–1.48 before that)

- `crosspad/sampler/*`: a streaming sampler engine of our own -- `BlockPool`,
  `SampleStore`, `StreamWindow`, `SamplerKit`, `SamplerEngine` (voices, kit,
  card streaming budget, per-note transpose and hit key).
- Instrument host (`IInstrumentHost`, `InstrumentPlayState`,
  `InstrumentPadLogic`), the looper (`LooperEngine`, `LooperAccess`),
  `OutputEq`, more scales (Lydian, Phrygian), ninth chords and progressions.
- Song: clip sets, a live transport, four tracks with a seq track, edit by
  bars, seq blocks laid on the song map, one transport tempo.
- `IEventBus::postSamplePlayback` takes a transpose and a key.

### Merge notes

- `PatternSequencer` note lengths were written twice: main's (bc0789a,
  `noteRelease`) and the engine branch's (80f1a25, `noteOut`, plus the song
  map and Record-replaces). The engine branch's sequencer is kept;
  `noteRelease()` stays as an alias of `noteOut()`, and main's refinements are
  carried over: lengths measured on `MetronomeNode::elapsedSamples` (a hold
  over the loop end is not short, longer than the loop is the loop),
  `sceneEventLength` of a pad still down grows while it is held, a held
  note's release is counted from where it sounds, and the poll's press
  buffer is in the object, sized for a release per note.
- `EspEventBus::postSamplePlayback`: the engine's own voice reports
  (`EventSource::SamplePlayback`) are still not posted (main, 054d14e).
- `SongEngine`: the ring is the engine branch's 16384 frames with a 4096
  prime; a bounce's first piece still fills the WAV header's 4 kB (main);
  merge leaves out muted, silent and seq tracks; `requestImport` checks its
  target track before it claims the edit.

## 1.48.1 — 2026-10-08

### Fixed

- `KitJsonParser`: kits made on crosspad.app carry a per-pad `"mode"`
  (tap / hold / toggle / cycle) instead of `playbackMode` / `cycle`; the
  parser dropped it and every pad played one-shot. An explicit
  `playbackMode` or `cycle` still wins.

## 1.48.0 — 2026-10-08

Linking a board to a crosspad.app account (from 341857b on feat/cloud-builder,
without the custom tier): `crosspad/fw/FwAccount.hpp` -- `fwAccountUrlAllowed`
(the device token goes only under the compile-time account base, byte for
byte), pairing code and device token shapes, and the `pair/start` /
`pair/token` reply parsers. Tests: `tests/test_fw_account.cpp`.

## 1.47.0 — 2026-10-08

### Added

- `TouchSensitivity` (Low / Medium / High) and
  `CrosspadSettings::touchSensitivity`, NVS `cfg_display/touch_sens`
  (default Low = the threshold the panel always ran at, out-of-range
  values clamp), carried by the settings
  backup as `touchSensitivity`. The platform maps a level to its touch
  controller's threshold.

## 1.46.1 — 2026-10-07

Review fixes (fix/steve-review: 802e51a, 3ed896d).

### Fixed

- `SongEngine`: opening another project while a commit waits out the save
  delay first saves that commit to the song it was made in. The edit used to
  be lost, and the delayed save wrote the newly opened song.
- `SongEngine` merge: when the target track keeps blocks outside the range,
  its volume stays and the clip is mixed relative to it; it used to go to
  unity and change the loudness of those blocks. Tracks at volume 0 are left
  out like muted ones. (The mix still saturates at 16 bits, so a quiet target
  merged with loud tracks can clip.)
- `SongEngine` edits run one at a time: a rename, delete, tempo, merge,
  import or export requested while `editState()` is Busy is refused, and the
  parameters of the edit in flight are no longer overwritten by the next
  request.

### Removed

- `PadAnimator::setProgressColor()`: no caller left (the boot splash draws
  with `showFrame()` since 1.36.0; nothing in platform-idf, crosspad-pc or
  the apps calls it).

## 1.46.0 — 2026-10-07

The sequencer note length (#21, bc0789a/bc4e3ef), which was merged into
release/core-1.41.0 after that branch had gone to main and so never reached it.

### Added

- A recorded note is as long as its pad was held. `PatternSequencer::noteRelease()`
  (wait-free, like `noteIn()`) closes the note its press opened; a note whose pad
  is still down grows under the finger. Playback holds the pad down for the
  length and releases it inside the window it runs out in; a tap still gets one
  poll of gate.
- `ISequencerEngine::sceneEventLength()` and
  `SequencerController::getSceneEventLength()`: an event's length as a fraction
  of the scene's loop (0 for a tap), for drawing.
- `PatternSequencer::eventLength()`, `eventLengthTicks()`, and a `lenTicks`
  argument to `addEventTicks()` (default 0, a tap).
- `MetronomeNode::elapsedSamples()`: samples rendered while running, never
  wrapped or reset -- what a hold is measured on.

### Changed

- Scene files: a held note is saved as `[ticks, pad, vel, len]`; a tap stays a
  triple, and files without lengths load as taps.
- A scene change or a new bar count releases every pad held by a length;
  `stop()` closes the notes of pads still down.
- `poll()` collects its presses in a member buffer (`2 * kMaxEvents + 32`)
  instead of on the poll task's stack.

## 1.45.0 — 2026-10-07

The firmware release line -- 1.42.0, 1.43.0 and the press debounce
(fix/latency, 8903372) -- merged onto main's 1.44.1 (Firmware Store,
IInputPairs).

### Added

- `Stm32Settings::pressDebounceMs`: how long a pad must stay pressed before
  the STM sends its note-on, which is also the velocity window. 6 ms on every
  board profile (`BOARD_PRESS_DEBOUNCE_MS_DEF`) where the STM builds 15 ms;
  NVS key `press_db`, JSON `pressDebounceMs` clamped to 2..15.
  `Stm32ConfigSync::pushAll` writes it (`REG_CTL_BTN_PRESS_DB_MS`, 0x033C) on
  boot and after every STM reset; release debounce stays the STM's.
- `CrosspadStatus::batteryLow` and the SoC flags `REG_SOC_FLAG_NO_BATTERY` /
  `REG_SOC_FLAG_LOW_BATTERY`; a negative `batteryPct` means no battery fitted.
- `PitchedInstrument::setVoiceCap()` / `voiceCap()` / `maxVoices()`: the
  platform's ceiling on polyphony, applied by every `setParams()`.
  `setOverloaded()` / `overloaded()` / `shedCount()`: while the render is over
  its budget a new note takes a sounding voice's place instead of adding one.
- `ISongEnginePlatform::writeIo()` (default: `fwrite`), `WavWriter::kHeaderBytes`,
  `stream()` and `advance()`; `BounceStatus` reports `chunks`, `chunkAvgUs`,
  `chunkMaxUs` and `drainKBps`.
- `SpeakerAmpGate::signalWithin()`: output carried signal recently, whether or
  not the speaker amp may run.

### Changed

- A bounce writes whole 4 kB pieces that end on 4 kB boundaries of the file,
  through `writeIo()`; "card too slow" also reports the drain rate.
- A stolen voice fades over 5 ms (`kStealFadeMs`, was 2 ms), and a voice
  already in its release is stolen before a held one.
- `PadLedController`, coalesced: `notifyNotePlay()` from the audio render only
  records the state; `update()` paints it under the strip lock.
- `EspEventBus` no longer posts the engine's voice reports
  (`EventSource::SamplePlayback`); requests to play are still posted.
- `Stm32Manager`: audible playback (speaker or headphones) counts as user
  activity for the STM's dim/sleep timers, at most every 5 s; the LCD
  brightness is resent after an STM reset.

### Fixed

- `Stm32ConfigSync::pushAll` no longer writes `REG_CTL_EN_3V3_HOLD`, which
  released the ESP rail to HiZ on every push.

### Version numbers

1.42.0 (release/core-1.42.0, 62ba0ba) and 1.43.0 (release/core-1.43.0,
c693ad9) were released only on the release line while main went from 1.41.0 to
1.44.1, so 1.44.x does not contain them. A second, different tree is also
labelled 1.43.0: bc4e3ef on feat/seq-note-length (sequencer note length).
Gate on >= 1.45.0 for anything listed above.
