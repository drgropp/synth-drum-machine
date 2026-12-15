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

## 5. Movement  (current)
- LFO, step sequencer, clock/divider, sample & hold.

## 6. Character
- Analog drift everywhere, ladder filter, multi-model kick.
- Oversampling options, delay / chorus / reverb.

## 7. Polyphony + instrument-lab link
- Polyphonic voices.
- Link to `../instrument-lab` over MIDI.

## 8. Multiband distortion module
- Band splitting (phase-coherent crossovers).
- Per-band gate, dynamics, distortion, and feedback.
- Modulation of all of the above.

## Future
- Plugin build (CLAP / VST3).
- More drum voices.
- Hardware port (Daisy / Teensy).
- SIMD optimization.
