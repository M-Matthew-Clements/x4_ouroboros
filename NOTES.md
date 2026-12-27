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
- [x] Stage 3: steps mode (16 steps, slices, rate, sync), region start/end (waveform handles + knobs),
      ADSR on loops and shots, per-track TPT filter (LP/HP/BP) with envelope, active-track editor panel
- [x] Stage 3a fixes: default stretch = Free play (new samples reset to it), stretch mode changes apply at the
      next bar, out-of-range time-stretch falls back to varispeed (and says so), live "what's engaged"
      readout, ADSR curve + live level meter
- [x] Stage 3b: sidechain duck/gate (key track, thresh/amount/attack/release/hold, per scene), reverse
      (loops, one-shots, steps, time-stretch), scene Copy/Paste (shared sample, counted once in the budget),
      instant pad hits option (APVTS 'hitnow', in the MIDI panel)
- [x] Stage 4a: FX core (Source/Fx.h), 4 buses x 2 stacked effects, per-scene sends A-D (MIDI bank 2/3 sliders live),
      bus limiter / return / sidechain, high-quality delay (stereo, ping-pong, tape, dub, sync, hold) and
      Dattorro-style reverb (room, hall, plate, bloom), FX page + bus-targeted sidechain page
- [x] Stage 4b: chorus/flanger/ensemble/vibrato, oversampled distortion, lo-fi (digital/tape/radio/vinyl)
- [x] Stage 4c: per-scene LFO (LFO tab on the track editor), tremolo / auto-pan / harmonic tremolo, slicer (gate/stutter/reverse), granular (cloud/scan/reverse)
- [x] Stage 4d: master EQ, compressor, limiter. Controls live on the FX BUSES page (a "MASTER" section), NOT on the tracks page.
- [x] Stage 5a: resample + WAV export
- [x] Stage 5b-1: CPU polish + display fix
- [x] Stage 5b-2: VST3 host tempo sync / transport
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

## Stage 3 notes
- Scene params added: mode (loop/one-shot/steps), start/end, slices, ratio (1/4,1/2,1,2,4), sync,
  16-bit step mask, ADSR, filter type/cutoff/res/env amount/env decay.
- Window layout: 4 compact strips (scenes, play, load, volume) + editor panel for the ACTIVE track.
- Steps: sample-accurate triggers inside each 256-sample chunk, up to 8 overlapping shots per track.
  Slice k plays on step m where k = m % slices. Shots use native rate x pitch (no time-stretch).
- Region: loops/one-shots/slices all work inside [start, end]; stretch + bars fit the REGION length.
- Filter bypasses when fully open (LP at max / HP at min, no env) to save CPU.
- MIDI controls now live: bank 1 knobs = Start / End, bank 2 knob 1 = filter cutoff, knob 2 = resonance.
  Still pending: bus sends A-D (bank 1/2 sliders), LFO (bank 3).
- Headless test harness lives outside the repo (sanitizer build of the real engine + editor).

## Stretch behaviour (as of 3a)
- Free play = native speed, loops inside the region, not locked to bars (best for long samples).
- Varispeed (fit) = speed set so the region lasts N bars; pitch follows; re-locks to the grid every N bars.
- Time-stretch (fit) = pitch kept; only works for fit ratios 0.25x-4x, otherwise falls back to varispeed.
- Editing happens on the scene shown in the editor panel (the pending scene if you have queued one).

## Stage 3b notes
- Editor panel has two pages: Sound and Sidechain (the page row is where FX pages will go in stage 4).
- Sidechain acts on the track's CURRENT scene settings; key level = key track's post-fader output peak.
  Gain smoothing uses the browser version's mapping (attack 1-100 ms, release 20-800 ms, hold 0-300 ms,
  threshold -60..0 dB with 3 dB hysteresis). Buses get the same sidechain in stage 4.
- Reverse: loops/one-shots play the region backwards; steps play slices last-to-first, each reversed.
  Toggling Rev on a time-stretched loop restarts it at the next bar.
- Copy/Paste: paste shares the SampleData pointer; memory budget counts each distinct sample once.
  Paste respects the LONG-track size cap and the 2 GB budget.
- Instant pad hits: bank 2 always starts right away when the option is on (even with the transport
  stopped); bank 3 starts right away only if that track is not already playing.

## Stage 4a notes
- Effects live in Source/Fx.h (plain C++, no JUCE). fx::def(type) holds names, modes and parameter ranges;
  add a new effect = add a Def + a DSP class + a case in X4Processor::renderBuses + a Type enum entry.
- Bus slots store parameters in REAL units (ms, Hz, dB...). Switching type resets that slot to defaults.
- Sends are per SCENE (copied/pasted with the scene) and tap the track after fader and sidechain.
- Bus slots default to 100% wet (they are send effects). Bus A = delay, bus B = reverb, C/D empty.
- Idle slots sleep after ~100 ms of silence in and out (zero CPU when a bus is not being used).
- Reverb decay measured within ~10% of its setting in every mode; delay echoes sample-exact; hold freezes perfectly.
- Remaining effect types (stage 4b/4c/4d): chorus/flanger, filter, distortion, lo-fi, granular, slicer, tremolo, comp, EQ.

## Stage 4a rework (replaces the 4a FX UI and DSP)
- Fixed: dropdowns reverting. The 30 Hz timer used to overwrite a combo before the user's async change reached the engine.
  `ComboSync` (PluginEditor.h) now pushes engine -> combo only when the engine value itself changed. Use it for every combo.
- New top-level pages (buttons under the title): TRACKS and FX BUSES. Track page "Sends" tab has just sends A-D per scene.
  FX BUSES page (class FxPage): bus tabs A-D, return + limiter, two effect slots with type/mode/mix and up to 16 full-width controls.
  Bus sidechain is still set on the track page's Sidechain tab (target "Bus A..D").
- Fx.h rewritten (plain C++, `kMaxParams = 16`).
  - Delay (modes Stereo / Ping-pong / Dual head): sync 1/1..1/32 incl. dotted/triplet or free time, ratio for head 2, feedback to 110%,
    cross-feed, feedback HP/LP, resonance, drive, modulation (rate/depth/shape sine-tri-random), filter mod, glide, hold.
  - Reverb (modes Plate = Dattorro / Hall / Room / Bloom, the last three a 16-line FDN): pre-delay, decay 0.2-30 s, size, diffusion,
    damping hi/lo, input cuts, modulation, width, freeze, bloom amount.
  - Planned later: tape / BBD / 12-bit (BIM-style) delay modes, BAM-style reverb modes.
- Old saved presets from 4a will not map onto the new parameter lists (effects reset to defaults on type change).
- Room mode is deliberately a bit ringy (small room).
- Stages 4b-4d unchanged (chorus/flanger, oversampled distortion, lo-fi; granular, slicer, tremolo, LFO; master EQ/comp/limiter).

## Stage 4b notes
- Fx.h now holds Delay, Reverb, Chorus / Flanger (modes Chorus|Flanger|Ensemble|Vibrato), Distortion (Soft|Tube|Fold|Fuzz,
  Off/2x/4x oversampling via half-band FIR), Lo-fi (Digital|Tape|Radio|Vinyl: bit depth, sample rate + aliasing control,
  saturation, wow/flutter, noise, tone, dropouts, clock jitter). Standalone test: fxtest3.cpp.
- Oversampling adds ~0.4 ms latency to the distortion wet signal (slight phase offset against the dry at mixed settings).
- Lo-fi noise never lets the slot go to sleep while Noise > 0 (it is always producing output).
- fmtFx() in PluginEditor.cpp formats the unit "bit"; add units there when new ones appear.

## Stage 4c notes
- LFO (per scene, LFO tab): targets filter (up to 2 oct), volume (tremolo), pitch (up to 1 semitone at normal depth range), sends A-D.
  Shapes sine/tri/square/saw/smooth random/S&H; free rate (Hz, range slow/normal/fast) or synced 4 bars..1/16 locked to the bar clock;
  depth + depth range. MIDI bank 3 knobs = rate / depth. Volume LFO is per-sample; filter is evaluated every 32 samples; pitch and sends per chunk.
  Pitch LFO affects loop/stretch voices continuously and steps shots when they are spawned.
- New bus effects in Fx.h: Tremolo (modes Tremolo|Auto-pan|Harmonic, synced or free), Slicer (Gate|Stutter|Reverse, 12 patterns,
  step 1/4..1/32, swing, probability), Granular (Cloud|Scan|Reverse; size, density, position, spray, pitch + pitch spray, grain shape,
  reverse chance, spread, feedback, freeze, buffer length, tone, scan speed). Tremolo and Slicer get a beat position from the
  bar clock (free-run when stopped): `fxFreeBeat` in the processor.
- Slicer Reverse plays the previous step backwards, so it is one step late by design.
- Standalone tests: /home/claude/fxtest3.cpp (4b), fxtest4.cpp (4c). Headless editor/engine test: /home/claude/test (rebuild if the workspace resets).
- Next: stage 5.

## Stage 4c revision (LFO feedback, granular rebuild)
- LFO: the rate-range and depth-range selectors are gone (fields remain in saved state but are ignored). Rate 0.05-50 Hz, depth 0-1 with
  per-target scaling: filter +/-3 oct, volume 0-100 %, pitch depth^2 x 12 st, sends +/-0.5. The LFO view shows the live value in the
  target's units, a moving cursor on the shape, the phase and a bipolar level bar (audio thread -> UI via Track::lfoVal/lfoPhase/lfoRA/lfoRB).
- Granular rebuilt (modes Cloud | Glitch | Looper), 16 parameters:
  - Cloud: Clouds-style. Density 0-1 (0.7-90 grains/s, timing gets random above 50 %), texture morphs the grain window gaussian -> hann -> near-rectangular,
    position/spray over an 8 s buffer, pitch + pitch spray with scale snap (octaves, octave+5th, major, minor, pentatonic), reverse chance, spread, feedback, freeze.
  - Glitch: Microcosm-style. Each tempo-synced step may fire a slice (looped 1/2/4/8 times, busier at high density) from the buffer, with reverse / pitch / snap.
  - Looper: Microcosm-style micro-loop. The last step-length slice is captured and looped; density sets how often it is refreshed (every 8 steps .. every step),
    spray shortens loops to 1/2 or 1/4, hold keeps the loop.
  - Space adds a built-in hall reverb, Tone filters the output.

## Stage 4d (master section)
- FX BUSES page has a 5th tab, MASTER, with three panels: EQ, COMPRESSOR, LIMITER (nothing added to the tracks page). Signal order after the master gain:
  EQ -> compressor -> limiter -> final hard clip at +/-1.
- EQ (on by default, flat): low cut 20-400 Hz, low shelf, two bells (freq / gain / Q), high shelf. Flat settings are bit-transparent.
- Compressor (off by default): stereo-linked, soft knee, threshold, ratio, attack, release, knee, make-up, dry/wet (parallel), sidechain low cut. GR meter in the header.
- Limiter (on by default): lookahead brick-wall, input gain 0-12 dB, ceiling (default -0.3 dB), release. GR meter in the header.
  Lookahead is a constant 6 ms (~288 samples at 48k), reported to the host through setLatencySamples. The per-bus limiters are separate.
- Master params saved in the <Master> state element (key = masterDefs()[k].key). Fields: proc.mst[], proc.mstGrComp/mstGrLim for the meters.
- Tests: /home/claude/fxtest5.cpp (master DSP), headless harness checks master page clicks, limiter ceiling and state.
- Known minor: limiter sample counter is an int (wraps after ~12 h at 48k; harmless in practice but should be made 64-bit in stage 5).
- Next: stage 5b.

## Stage 5a (resample + export)
- New row under the header: RESAMPLE [REC] [1/2/4/8/16 bars] [destination]. Destination = "WAV file only" (default) or any track/scene.
- REC arms; the take starts on the next bar line (transport must be running) and records the FINAL output (after master EQ/comp/limiter) for N bars.
  The start is delayed by the master chain latency (6 ms) so the loop lands bar-aligned. Press CANCEL to abort.
- Every take is saved as a 24-bit WAV in Documents\x4_ouroboros\resample_<date>_<time>_<n>bars.wav. If a scene was chosen it is also loaded there
  (bars set, region reset, free play, loop on) and its path points at the WAV, so it reloads with the project.
- Recorder is in PluginProcessor (startResample / cancelResample / pollResample; buffers swapped in under dataLock; audio thread writes only in state 2).
- Master limiter sample counter is now 64-bit.
- Next: touch-friendly UI polish, anything from testing.

## Stage 5b-1 (CPU polish, value display)
- Display fix: Hz parameters below 1 kHz were shown as whole Hz, so slow rates (0.05-5 Hz) looked stuck. Now 2 decimals under 10 Hz, 1 under 100 Hz.
- Time-stretch uses Signalsmith's "cheaper" preset (100 ms block, 40 ms hop, work split across audio blocks): ~45 % less CPU and no per-hop CPU spikes.
- Soft distortion shaper is tabulated (rebuilt only when Character/Bias change); halfband oversampling filters use ring buffers + 4-way sums;
  fast exp/log/tanh helpers (fastExp2, fastLog2, fastTanh, iround) replace libm calls in the audio path.
- CMake: /arch:AVX2 on MSVC (option X4_AVX2, turn OFF if a build must run on pre-2013 CPUs) and link-time optimisation (juce_recommended_lto_flags).
- Profile harness: PROFILE=1 ./x4test prints % of one core for 4 tracks + each effect (headless test in /home/claude/test).
- Reference numbers (Linux desktop core, 48k/256): 4 tracks looping ~1.7 %, +time-stretch ~4 %, reverb ~0.6-1.1 %, 4x soft distortion ~0.6 %, chorus ensemble ~1.3 %.

## Stage 5b-2 (host tempo / transport sync, plugin builds only)
- In the VST3 (not the standalone) the engine follows the host: tempo (effBpm replaces the BPM slider), play/stop, and bar position from the host PPQ.
  One "bar" is always 4 beats, whatever the host time signature says.
- Press play mid-bar and the engine waits for the next bar line, so launches stay on the host grid. A host loop or locate re-locks within one block.
- While synced the PLAY button is disabled and the BPM slider is replaced by "HOST nnn BPM". HOST SYNC (third row, right) turns it off to run on the internal clock.
- The switch is saved with the project. Standalone is unchanged. A host that gives no tempo falls back to the internal clock automatically.
- Tested headless with a fake play head (tempo, locate, stop, mid-bar start, sync off).

## Stage 5c (delay and reverb modes)
- Delay (same 15 parameters, three new modes):
  - Tape: slow wow + fast flutter on the delay time (independent per channel), each repeat loses highs (5 kHz loop filter) and is squashed by tanh saturation, light hiss.
  - BBD: bandwidth follows the clock (4096 stages, bandwidth about a third of clock/2 delay), so longer delays are darker. 2-pole filter before and after the line, input headroom, hiss.
  - 12-bit: BIM-style. 12-bit words, fixed 16384-word memory so the sample rate falls as delay time rises (above ~340 ms), anti-alias and reconstruction filters, so you get aliasing grit on long times.
- Reverb (same 13 parameters, three new modes):
  - Non-linear: dense Room network gated by the input. Decay = gate length (about a quarter of it, 40 ms to 1.2 s), Bloom / gate fade = how softly it closes.
  - Primitive: Schroeder reverb (4 combs + 2 all-passes per side) through 12-bit converters at 16 kHz. Dark, metallic, grainy.
  - Chorus: Hall with deep, faster modulation of the delay lines.
- Distinct-feeling to check by ear: tape wow amount (about +/-0.2 %), BBD hiss level, primitive brightness. All are easy constants in Fx.h.
- Tests: /home/claude/fxtest6.cpp (new delay and reverb modes), existing fxtests and the headless harness still pass.

## Stage 5d (feedback round, UI polish)
- Two-state options (Freeze, Hold, EQ / Compressor / Limiter on-off) are now toggle buttons (ToggleCombo: a 2-item ComboBox that flips on one tap and draws as a lit button). Combos with more items are unchanged.
- Trim button (track editor, top right of the waveform row): crops the scene's sample to the region between the start / end handles, frees the memory, resets the handles, re-estimates bars,
  and saves the cropped audio as Documents\x4_ouroboros\<name>_trim_<time>.wav so the project reloads the cropped version. The original file is never touched. Refuses when the region is the whole sample.
- Slider handles are bigger (radius up to 12 px) for touch.
- 12-bit delay made more distinct: 8192-word memory (sample rate starts falling from ~170 ms), looser converter filters so aliasing and images leak through.
- Non-linear reverb made more distinct: the gate now fires on each new hit (onset detector) instead of whenever the input is loud, gate length = Decay / 8 (50-600 ms), louder, quicker close.

## Stage 6a (master inserts, grit)
- FX BUSES page: new INSERTS tab (between BUS D and MASTER). Two effects in series on the whole mix, placed after the master gain and BEFORE the master EQ / compressor / limiter.
  Each insert has ON (latched) and HIT (heard only while held: SP-404 style). The wet amount ramps over a chunk, so no clicks; tails are cut when it drops out.
  Mix is the dry/wet balance (defaults 50 % for delay, reverb, chorus and granular, 100 % otherwise). An insert that is off sleeps (no CPU) and starts fresh when switched on.
  Same effects, modes and parameters as the buses. Stored in the project (buses[kBuses] as an extra <Bus i="4">, with the ON states).
- Bug fixed: projects saved with effect modes above 3 (new delay and reverb modes) were clamped to 3 on reload. Limit is now 9.
- Delay got a 16th parameter, Grit (12-bit mode only): bit depth falls from 12 towards ~7.5, converter noise is added, and the sample rate drops. Default 35 %.
- Idea list: MIDI-map the HIT buttons to Starry Pad pads, effect presets / project files.

## Stage 6b - panning, projects, FX presets (inserts parked)
- **Inserts parked**: `kShowInserts = false` in PluginEditor.h hides the INSERTS tab. Engine code (`renderInserts`, bus index `kBuses`) is intact; set true to bring it back.
- **Pan**: per scene (`Scene::pan`, -1..+1). Balance law: the far side is untouched, the near side is cos-faded (hard left = right channel silent). Applied before the sends, so FX sends follow the pan. Slider on each track strip edits the scene being edited; double-click = centre. Text: C / L30 / R50.
- **LFO target "Pan"** (ltgt 7): LFO swings pan around the slider position by +-min(1, depth).
- **Projects** (PROJECT button, header row 2): New / Open / Save / Save as. File = `.x4proj` (the plugin state XML, sample paths stored, samples reloaded on open). Default folder `Documents/x4_ouroboros/projects`. `newProject()` stops the transport, clears samples, resets tracks, scenes, buses (Delay on A, Reverb on B), master and host parameters. Project name shows under the title.
- **FX presets**: "Presets" button on every effect slot header. Menu lists `Documents/x4_ouroboros/presets/<Effect>/*.x4fx` for the slot's current effect, plus "Save current settings as..." and "Open the presets folder". A preset stores effect, mode, mix, all params; loading switches the effect type if different.
- Tests: pan hard-left, project round-trip (scene params, bus slot, sample), newProject reset, preset save/load. Harness and fxtest3-6 ALL OK.

## Stage 6c - project robustness
- **Portable copy**: PROJECT > "Save portable copy (with samples)..." copies every sample into `<project name> samples/` beside the `.x4proj` and stores relative paths. Move/zip the project file and that folder together.
- **Sample lookup on open**: relative to the project, else stored absolute path, else by file name beside the project or in `<name> samples/`. Anything not found is listed in the status line ("MISSING n samples: ...") and that scene opens empty with its settings kept.
- **Recent projects**: submenu (last 8, `Documents/x4_ouroboros/recent.txt`).
- **Autosave**: every 90 s, only if the state changed, to `Documents/x4_ouroboros/autosave.x4proj`. PROJECT > "Restore autosave (time)" loads it (shows as "autosave (unsaved)"; use Save as to keep it).
- Tests: portable copy + folder move + reload, missing-sample report, autosave (written once, quiet when unchanged), recents. All OK.
- Still parked: master inserts (`kShowInserts`); ideas: insert-role effects (tape saturator, DJ filter, tape stop), factory presets.
