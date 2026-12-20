# x4_ouroboros - project notes (paste this at the start of a new chat)

Goal: native 4-track sampler, standalone .exe + VST3, built with JUCE 8 (C++),
target machine Surface Go 2 (Core m3, touch, small screen). Port of the browser
prototype `x4_ouroboros.html`, which is the design spec.

## Browser prototype summary
- 4 tracks: loop / one-shot, slicing, per-track ADSR + filter, 16-step sequencer
- Sidechain, per-track FX sends, master inserts
- FX: reverb (convolver), delay, chorus/flanger, filter, distortion, lo-fi,
  granular, slicer, tremolo, compressor, EQ
- Perf problem in browser: 5 ScriptProcessorNodes on main thread + tight timers

## Build
Push to GitHub -> Actions builds on Windows -> download artifact
(Standalone exe + VST3). No local compiler needed.

## Stages
- [x] Stage 0: scaffold - one sample, trigger/stop/loop/gain, MIDI note retrigger
- [x] Stage 1: 4 tracks x 4 scenes, internal BPM clock, bar-quantised scene switching,
      loop/one-shot, stretch modes (Off / Varispeed / Time-stretch via Signalsmith Stretch),
      LONG tracks (tracks 1-2 default), 2 GB sample budget + meter, CPU meter, state save
- [x] Stage 2: Starry Pad MIDI: learn pads / sliders+knobs / transport per bank, 3 banks
      (1 select, 2 hit = play once/stop, 3 loop = play/stop), soft takeover, fade in/out,
      active-track highlight, MIDI panel. Volume + pitch controls live; start/end, sends,
      filter, LFO controls can be learned now and go live in later stages.
- [ ] Stage 2b: sequencer steps mode (host tempo sync in plugin mode)
- [ ] Stage 3: ADSR, filter, slicing, sidechain
- [ ] Stage 4: FX, simplest first (filter, EQ, drive, tremolo), then delay,
      chorus, reverb, lo-fi, granular
- [ ] Stage 5: touch-friendly UI polish, state save/load, VST3 testing in a DAW

## Known scaffold limits
- MIDI trigger is not sample-accurate yet
- Sample is capped at 5 minutes; whole file loaded to RAM

## Stage 1 design notes
- Scene = per-slot sample + loop / stretch mode / bars / pitch. Track = volume, mute, LONG, armed.
- Starts and scene changes are quantised to the next bar; one-shots disarm when finished.
- Varispeed = playback rate fits loop to N bars (pitch follows), re-locks every N bars.
- Time-stretch = Signalsmith Stretch, pitch preserved; ratio limited to 0.25x-4x else falls back to varispeed.
- Memory: 2 GB total, 120 MB/scene normal tracks, 450 MB/scene LONG tracks. Samples held as float.
- Audio thread: no allocation; sample swaps via shared_ptr under a try-lock.
- Standalone MIDI input: Options > Audio/MIDI Settings in the app window.

## Stage 2 notes
- MIDI: standalone opens all MIDI inputs itself (MIDI button > Rescan); duplicates from the
  wrapper are suppressed (25 ms window). In a plugin host, host MIDI is used.
- Pads: note = base + row*track + scene*step (learned from 3 pads). Banks have separate maps.
- Transport buttons (shared by all banks): Play/Stop, Fade in, Fade out (active track, fade time param).
- Pads/CC act on the ACTIVE track (last pad row hit, or the strip you tapped).
- Hit/loop banks are quantised to the next bar; no pause/resume yet (stop restarts from the top).
- Debug log: %TEMP%\x4_ouroboros_log.txt
