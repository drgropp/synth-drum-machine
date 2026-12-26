# Prophet-10 design (draft)

Source: SCI operation manual CM1016B, Sept 1981. Chip-level details still need
the service manual and datasheets before any DSP is written.

## Instrument
- Two 5-voice banks (UPPER, LOWER), each with its own program.
- One set of panel knobs; a switch picks which bank they edit.
- Key modes: NORMAL (one bank per manual), SINGLE (10 voices),
  DOUBLE (layered, 5 notes), ALTERNATE (banks take turns).
- Last-note priority; a repeated key reuses its voice.
- 64 programs: 32 upper, 32 lower.

## One voice
OSC A + OSC B + NOISE -> MIXER -> 4-pole lowpass -> VCA -> 3-band EQ -> bank volume
Filter ADSR and amp ADSR. Master: volume, upper/lower balance, tune, A-440.

## Controls
- OSC A: frequency (4 octaves, semitones), saw, pulse (stackable),
  width 1-99%, sync to B.
- OSC B: frequency, fine (+1 semitone), saw, triangle, pulse (stackable),
  width, LO FREQ (from about 0.4 Hz), KEYBOARD on/off (9 octaves when off).
- MIXER: A, B, noise.
- FILTER: cutoff, resonance (self-oscillates above about 7 of 10),
  env amount, ADSR, keyboard tracking on/off.
- AMP: ADSR. Attack/decay/release about 1 ms to 30 s, exponential knob.
- LFO (one per bank): about 0.04-20 Hz; saw, triangle, square (stackable);
  upper saw falls, lower saw rises; upper/lower mix.
  Destinations: freq A, freq B, PW A, PW B, filter. Amount + mod wheel + pedal 1.
- POLY-MOD (per voice): filter env and OSC B amounts -> freq A, PW A, filter.
- Other: RELEASE switch, DRONE, UNISON (high-note priority), GLIDE (unison only),
  bank tune, bank volume, pitch wheel (about a fifth), two pedals.

## Reuse in Fernwire
- VCO: band-limited shapes, hard sync, FM, drift. Needs stacked waves, wider PW.
- Poly engine (up to 16 channels), MIDI-CV, LFO, noise.
- VCF is 2-pole and LADDER is a different circuit: write a new CEM3320-style filter.
- ADSR: needs the hardware's curves and time range.

## Build order (each step tested before the next)
1. Filter  2. Oscillators  3. Envelopes and VCA  4. Poly-Mod, LFO
5. EQ  6. Voice assignment and key modes  7. Panel and programs
Polyphonic sequencer: after the rest works.

## Testing
- Unit tests per block: tuning, cutoff tracking, resonance onset, envelope times.
- Compare with recordings of a real 1981 unit at known settings. The manual's
  factory patch diagrams give settings; recordings still need to be found.
- A/B by ear. Note every known difference here.

## Decisions (2026-12-26)
- Same control names, switches and ranges, knobs on the same 0-10 scale, so
  real settings copy over. Layout and look are Fernwire's own.
- Keyboard option: SPLIT (octave shift per half) or TWO CHANNELS.
- Sequencer: wanted, as an on/off option, built after the synth.
- Faithful by default. Extras are switches in the module, off by default and
  saved with the patch: velocity (loudness, cutoff, both), more than 5 voices
  per program, glide while playing chords.
