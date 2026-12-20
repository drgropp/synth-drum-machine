# Fernwire — Roadmap

Each milestone ends with all tests passing and a commit.

## 1. Engine + core modules + WAV recording  ✅
- Module interface: inputs, outputs, params, `process()`. Eurorack-style CV
  (1 V/oct, gates 0/10 V).
- Knob values go from the UI to the audio thread lock-free (atomics), and
  every param is smoothed.
- Modules: VCO (saw, square/pulse + PW, triangle, sine; PolyBLEP; coarse/fine
  tune), VCF (TPT resonant lowpass, cutoff CV), ADSR, VCA, 4-in mixer, noise.
- Keyboard module: computer keys give 1 V/oct + gate (2 octaves, mono,
  last-note priority).
- Output: DC blocker, soft limiter, Record button that writes a 24-bit
  stereo WAV.
- The patch is hard-wired in code: keyboard → VCO → VCF → VCA, with ADSRs
  on the VCA and the filter.
- UI: a raylib knob panel per module, a record indicator, and an output meter.

## 2. Kick module v1  ✅
- Pitch envelope with an adjustable curve (start pitch, end pitch, time, shape).
- Transient click/noise layer with its own decay and tone.
- Attack / length / sustain shaping.
- Drive/color stage (oversampled).
- The sound engine is a swappable "model" (one model, CLASSIC, for now).
- Kick mixed with the synth on a MIX bus; pad, `1` key and a temporary
  four-on-the-floor test clock (replaced in milestone 5).

## 3. MIDI input  ✅
- Notes, CC, and clock (24 PPQN) in.
- MIDI learn for any knob.
- WinMM input behind a platform-neutral port API (ALSA and MIDI out later);
  driver thread → lock-free timestamped queue → events on their exact sample.
- Velocity → VCA (VEL AMT), pitch bend (BEND range), mod wheel → VCF (MOD AMT),
  kick note/channel with velocity → accent, MIDI clock drives the test clock.
- MIDI panel (ports, channels, kick note, clock source), monitor, learn menu,
  settings saved as plain text. Built-in test player port for testing
  without hardware.

## 4a. Patch engine  ✅
- A real patch graph replaces the hard-wired patch: modules added and
  removed at runtime, cables from any output to any input (an output feeds
  many inputs, an input takes one cable), normalled defaults on unpatched
  inputs. Room left for polyphonic (up to 16-channel) cables in milestone 7.
- Module registry (type name → create/destroy, ports, params, display info).
- Execution order by topological sort; feedback loops allowed with a short,
  fixed delay; processing in small sub-blocks.
- Lock-free hand-off of ready graphs to the audio thread; allocation and
  freeing only on the UI thread; cable changes crossfade (no clicks).
- MIDI as modules: MIDI-CV, MIDI trigger, and a clock module that replaces
  the temporary test clock. MIDI learn keyed by module id + param.
- Versioned plain-text patch files (modules, positions, params, cables,
  MIDI mappings); `patches/default.fwp` loaded at startup.
- Temporary UI: the existing panels bound to the loaded patch, Load / Save /
  Save As, and a debug list of modules and cables.

## 4b. Rack UI  ✅
- A scrollable, zoomable rack: rows of panels with widths in HP, snapped to
  a grid, dragged to move, neighbours pushed aside (no overlaps).
- Panel layouts (knobs, jacks, lights, labels, width) in each module's
  registry entry; boxed outputs, plain inputs.
- Cables dragged from jack to jack: pick up, re-plug, Ctrl-drag for another
  cable from an output, drop on empty space to remove. Sagging curves,
  colours cycling per cable, hover highlight, valid jacks lit while dragging,
  cable opacity setting.
- Module browser (searchable, by name and category), delete, duplicate,
  module menu, undo / redo for every edit (one step per knob drag).
- Top bar (Load, Save, Save As, REC, CPU, latency, MIDI device), piano strip
  with show/hide, graph debug list behind F12.
- Cached panel art and cable layer: a steady 60 fps with 60 modules on this
  laptop.

## 5. Movement + drum machine core  ✅
- LFO (sine, triangle, saw, square, smooth and stepped random; free in Hz
  or synced to the clock, 1/16 to 4 bars; phase, bipolar/unipolar, reset,
  rate CV), CLOCK DIV (/2 /3 /4 /8 /16, x2 x4, reset), SAMPLE & HOLD
  (noise normalled to the input), QUANTIZER (built-in major, minor,
  pentatonics, chromatic, plus Scala `.scl` files from `scales/`).
- STEP SEQ: 16 steps of pitch, gate, accent, slide, ratchet (1-4) and
  probability; length, direction (forward, reverse, ping-pong, random).
- DRUM SEQ: 6 tracks x 16 steps with accents, per-track length, mute and
  probability, global swing. The drum machine's brain.
- 4 patterns (A-D) per sequencer, switching at the end of the bar, saved
  in the patch. CLOCK gained a 16th-note output; starts, stops and resets
  (internal or MIDI clock, Continue included) stay sample-accurate.
- New drum voices: **SNARE v1** (two-mode tuned body with a pitch drop +
  band-passed noise wires) and **HAT v1** (six PolyBLEP squares at
  inharmonic ratios + noise through band-pass/high-pass; closed and open
  inputs, the closed hat chokes the open one with a 4 ms raised-cosine
  fade). Both use the kick's model system (voice pool, 2x oversampled
  drive, DC blocker), shared as `dsp/drum_voice`.
- Step grids edited with the mouse inside the panels, playing step lit,
  right-click menus for accent / slide / ratchet / probability and track
  length / mute / probability; undo for every edit.
- `patches/default.fwp` opens with a working beat: CLOCK -> DRUM SEQ ->
  KICK, SNARE, HAT, and STEP SEQ -> QUANTIZER -> the synth voice.

## 6a. Synth character  ✅
- **LADDER** (new): 4-pole transistor-ladder-style lowpass, zero-delay
  feedback with a soft nonlinearity in every stage, oversampled. CUTOFF,
  RES (self-oscillates at the top and tracks 1V/oct, playable as a sine),
  DRIVE, BASS compensation, 2-pole / 4-pole, cutoff CV + keytrack. Stable
  under audio-rate cutoff modulation at full resonance.
- **VCF**: a DRIVE knob (an oversampled nonlinear mode), 0 by default, so
  older patches sound the same.
- **VCO**: wider band-limited corrections (BLEP for saw / pulse steps,
  BLAMP for triangle corners), hard and soft SYNC inputs anti-aliased at
  the sync point, and a through-zero-safe linear FM input beside the
  exponential FM.
- **ANALOG**: each VCO, VCF, LADDER, VCA and MIXER gets its own fixed
  part tolerances (from its seed, saved in the patch) plus slow drift, one
  ANALOG knob per module (0 = clean, default low). VCA and MIXER saturate
  softly when driven hot, oversampled.
- **Quality**: ECO (2x) / HIGH (4x) oversampling, saved in the settings
  of this computer.
- Built-in **sync lead** patch: VCO hard sync swept by an LFO -> LADDER ->
  VCA, played from MIDI.

## 6b. Kick models + effects  ✅
- **KICK models**: ANALOG BOOM, PUNCH CLICK, FM (P DEPTH also sets the FM
  index) and RUMBLE (a dark internal tail) beside CLASSIC, behind the same
  knobs; MODEL on the panel and in its header. COLOUR (analog-warm …
  neutral … digital-hard) on every model, WIDTH (stereo on the tail, the
  low end mono) with a right output. The models measured apart by ear (a
  spectral fingerprint threshold).
- **DELAY**: tape-style, free or clock-synced, saturated and filtered
  feedback that stays bounded, wow / flutter, ping-pong.
- **CHORUS**: bucket-brigade-style stereo, SOFT / DEEP.
- **REVERB**: algorithmic plate / hall: SIZE, DECAY, DAMPING, PRE-DELAY,
  MIX.
- **DRIVE**: saturation / distortion (SOFT, HARD, FOLD, TUBE) with tone;
  its curves shared for the multiband module (milestone 14).
- **ANALOG**: a VCO `gate` input, so every new strike (the same key too)
  gets its own small offset; patched in the built-in patches.

## 7a. Polyphony  ✅
- **Poly cables**: a cable carries 1-16 channels (channel 1 is the mono
  signal it always was); a cable with more than one is drawn thicker, its
  channel count on it. Rules: a poly-aware module processes each channel on
  its own; a mono-only module given a poly cable uses channel 1; mixers and
  OUTPUT sum all channels.
- **Poly-aware**: VCO, VCF, LADDER, ADSR, VCA, NOISE, LFO (POLY PHASE:
  same / spread / random), QUANTIZER, S&H, DRIVE, MIXER (MODE SUM / POLY).
  Per-voice ANALOG: each channel its own part (tolerances, drift), so a
  chord sounds like separate analog voices.
- **MERGE**, **SPLIT**, **POLY SUM** (to mono and stereo, voices spread).
- **MIDI-CV poly**: CHANNELS 1-16 (1 = the mono module, unchanged); ALLOC
  rotate / reuse / lowest; click-free stealing; UNISON with DETUNE and
  SPREAD (a `pan` output per voice); bend and wheel on every voice; the
  sustain pedal (CC 64) holds voices.
- **SIMD**: `dsp/simd.h` (SSE2, NEON-ready, plain C fallback); LADDER and
  the analog saturator run four voices per lane group, bit-identical to
  their plain C path, about 2x faster.
- Built-in **poly pad** and **unison lead**. Every pre-7a patch renders
  bit-identically (the null test).

## 7a+. Perf pass ✅
- **VCO SIMD**: four voices per lane group (pitch, frequency, PW and the
  waveforms on the lanes; sync, threshold crossings and BLEP corrections
  per voice), bit-identical to its plain C path; `dsp/simd_math.h`.
- **Voice skipping**: a poly voice whose amp envelope has finished, gate
  off, is skipped in VCO / MIXER POLY / VCF / LADDER (frozen until its next
  note) and costs almost nothing in the VCA. The output is the same until a
  voice wakes; it wakes under an envelope rising from 0, so no click.

## 7b. Instrument-lab link
- Link to `../instrument-lab` over MIDI.

## 8. Global tuning + free pitch  ✅
- **Global TUNING** in the top bar (its name; click for the menu: the
  scale, A4 in Hz, ROOT, KEY MAPPING, ADAPTIVE JI), saved with the patch.
  12-TET at A = 440 is the default and every older patch renders bit for
  bit as before (the null test).
- **Scala files**: `.scl` scales (cents and ratios, any period, up to 32
  notes) and `.kbm` keyboard mappings (unmapped keys, reference key and
  frequency, octave degree) from `scales/`. Imported the instrument-lab
  set; added 22-EDO, Bohlen-Pierce (equal), harmonics 8-16, Werckmeister
  III, a just chromatic scale and a white-keys mapping.
- **Everything that turns notes into pitch follows it**: MIDI-CV (mono and
  poly), EPIANO, STEP SEQ, QUANTIZER (NOTES: its SCALE at the tuning's A,
  or the TUNING's own notes), the computer keys and the on-screen piano
  (each key shows its scale degree; unmapped keys are marked). PADS has no
  pitch outputs, so it has nothing to retune.
- **TUNING module**: its own scale, mapping, A, ROOT and JI; patched into
  an instrument's `tuning` input it overrides the global tuning there.
- **Adaptive just intonation**: held chords glide (60 ms) to 5-limit pure
  intervals around their simplest reference; a new note starts in place.
- **FREE PITCH**: unquantized pitch (PITCH, FINE, CV, mod wheel, two
  stick inputs), GLIDE with a linear-to-exponential CURVE, SNAP 0-100% to
  the current tuning. MIDI-CV BEND up to +/-48 semitones.
- **PITCH READOUT**: a tuner (note + cents at the tuning's A, Hz, the
  scale degree and cents off it).
- MPE (per-note bend) later: each voice already has its own pitch offset.

## 9. FREE TIME module  ✅
- **FREE TIME**: 8 trigger / gate lanes (or a poly cable) moved off the
  grid: per lane NUDGE (ms), DRIFT (a slow wander, like a drummer) and
  JITTER (random per hit); FEEL for all lanes (pushed .. laid back). A
  LOOKAHEAD (default 0, shown on the panel as LATENCY) lets hits come
  early; EARLY CLIPPED lights when one wants to be earlier than it allows. Humanize: VELOCITY variation and GHOST notes (chance, level,
  distance, before / after / both). Randomness is a hash of the seed, lane
  and hit number since `reset`: the same groove every playback; RESEED
  makes a new one (saved, undoable).
- **Micro-timing**: DRUM SEQ and STEP SEQ steps nudge early / late (right-
  click a step; 1/32 step per click, 1/256 resolution), shown as a mark on
  the step. Early steps play where the next clock edge is due.
- **PADS FREE**: records hits off the grid (the nearest step + the real
  offset as its nudge); playback keeps the timing.
- Older patches render bit for bit (test_null_9).

## 10. Analog UI restyle  ✅
- **THEME**: ANALOG (new default) and FLAT (the look before), a top-bar
  button, saved in the settings.
- **ANALOG**: original hardware faceplates - painted / brushed panels with
  a family accent (oscillators, filters, modulation, drums, effects,
  utilities, instruments), screws, engraved titles; knobs in three sizes
  (LARGE / MEDIUM / TRIM, per param in the registry) with skirt, shadow,
  pointer and value arc; hex-nut jacks, outputs on an inset plate, plug
  bodies; thick glossy sagging cables (poly thicker); LEDs with glow,
  slider switches, rubber pads; rails with holes; crisp 1x TrueType text.
- Static art cached (panel art 2x, text 1x, the rail strip): 32 modules /
  58 cables at 60 fps in both themes (README: frame times).
- Polish: grids, meter, choosers and readouts restyled (LED keys, LED
  ladder, backlit displays); the knob value tag; a label-overlap check in
  smoke (0 overlaps at 100% in both themes after fixing FREE TIME, MERGE,
  MIDI-CV, MIXER, LFO, EPIANO).

## 11. Recreation modules
- Modules that recreate the sound and behavior of instruments I like, with
  an original design and original names: never copied branding, code or
  samples.

## 12. SAMPLER
- Sample player (load, pitch, loop, envelope). Needed by TAPE KEYS.

## 13. TAPE KEYS
- Tape-replay keys on top of SAMPLER, using my own recorded samples: one
  tape per key, wow / flutter / wear, and a note time limit (a key plays
  until its tape runs out).

## 14. Multiband distortion module
- In the spirit of Ohmicide-style multiband distortion (a reference only:
  the module gets its own original name and design).
- Band splitting (phase-coherent crossovers).
- Per-band gate, dynamics, distortion, and feedback.
- Modulation of all of the above.

## Instruments
Playable instrument modules, each a module like any other (patchable,
MIDI-played, saved in the patch).
- **PADS** ✅: finger drum pads: a grid of pads that trigger the drum voices
  (or send gates and notes), velocity from where and how hard they are hit.
  Done: 4 x 4 pads (mouse, numpad, MIDI with learn), trig + accent jacks for
  pads 1-8, note repeat synced to a clock, live record into DRUM SEQ.
- **EPIANO** ✅: electric piano, physically modeled (no samples), with two
  models: **REED** (struck reed) and **TINE** (struck tine and tone bar).
  Done: 12 voices with click-free stealing, sustain pedal, velocity ->
  brightness / attack noise / pickup drive, oversampled pickups, tremolo
  (TINE: auto-pan), stereo. With it, **PLAY** in the top bar: which
  instrument the keyboard plays (instruments register themselves; LISTEN
  OWN for layers and splits; MIDI-learnable buttons; saved in the patch).
- **GAMEPAD** ✅: a game controller (PS4-style, USB or Bluetooth) as an
  instrument. Done: controller picker, hot-plug safe (unplug / replug, by
  name, like the MIDI device); 8 buttons (triangle, circle, square, cross,
  d-pad) as trig + accent jacks at KEY VEL, accent with R2 past halfway;
  the sticks as 4 bipolar ±5 V CVs with DEADZONE, SLEW, RANGE, INV and
  semitone QUANT per stick; L2 / R2 as 0-10 V; OPTIONS = transport, SHARE =
  PADS RECORD (each can be switched off; L1 not used); TO PADS plays pads
  1-8 for finger drumming and live record; live sticks, triggers and button
  lights on the panel. Read once a frame (press -> sound jitter measured:
  0-17 ms, worse on a slow frame); next step if wanted: a dedicated fast
  controller-reading thread.
- **SAMPLER**: milestone 12.
- **TAPE KEYS**: milestone 13 (on top of SAMPLER).
- **Recreations**: milestone 11.

## Future
- Plugin build (CLAP / VST3).
- More drum voices (toms, clap, rim, cymbal) and more models for SNARE and
  HAT, on the same model system as the kick.
- Hardware port (Daisy / Teensy).
- More SIMD (7a did LADDER and the analog saturator, the perf pass the
  VCO): the VCF and DRIVE poly loops; a NEON build (padapp, a Daisy /
  Teensy pedal).
