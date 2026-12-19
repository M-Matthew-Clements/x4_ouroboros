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
- [ ] Stage 1: 4 tracks, mixer, per-track gain/pan
- [ ] Stage 2: sequencer (host tempo sync in plugin mode)
- [ ] Stage 3: ADSR, filter, slicing, sidechain
- [ ] Stage 4: FX, simplest first (filter, EQ, drive, tremolo), then delay,
      chorus, reverb, lo-fi, granular
- [ ] Stage 5: touch-friendly UI polish, state save/load, VST3 testing in a DAW

## Known scaffold limits
- MIDI trigger is not sample-accurate yet
- Sample is capped at 5 minutes; whole file loaded to RAM
