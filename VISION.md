# Fernwire — Vision

Fernwire is a virtual modular synthesizer with a built-in drum machine.

## What it is

- **A modular synth in the spirit of boutique analog systems.** These are
  small, characterful modules (oscillators, filters, envelopes, VCAs, mixers,
  noise) that you patch together with control voltages. They follow Eurorack
  conventions: 1 V/octave pitch, 0/10 V gates, ±5 V audio, 0–10 V envelopes.
- **A dedicated kick/drum machine.** It's a deep, focused kick synthesizer:
  a pitch envelope with an adjustable curve, a transient click/noise layer
  with its own decay and tone, attack/length/sustain shaping, and a
  drive/color stage. It's built for kicks that hit hard and sit right in a
  mix, and more drum voices come later.
- **MIDI-driven.** It takes notes, CC, and clock, with MIDI learn for any knob.
- **Later: a multiband distortion module.** This splits the signal into
  bands, each with its own gate, dynamics, distortion, and feedback, and all
  of it can be modulated.

## Priorities

1. **Professional sound comes first.** That means:
   - anti-aliased oscillators (PolyBLEP / PolyBLAMP, more later)
   - zero-delay-feedback (TPT) filters that stay stable at high resonance
     and under fast modulation
   - oversampling on every nonlinear stage
   - smoothing on every parameter, so there are no zipper noise or clicks
   - analog-style drift and imperfection, used on purpose and in small amounts
2. **Built to grow.** Every module implements the same small interface
   (inputs, outputs, parameters, `process()`). A new module plugs into the
   rack, the UI, and the tests without changes to anything else.
3. **Real-time safe.** The audio thread never allocates, locks, or blocks.
   The UI talks to it only through lock-free atomics and single-producer /
   single-consumer rings.
4. **Testable.** All sound code lives in `src/dsp`, which has no UI or audio
   device dependencies. Every module has unit tests.

## Technology

- C17 throughout, with no C++.
- miniaudio on its own audio thread, at 48 kHz and 32-bit float.
- raylib for the window and drawing only.
- A plain Makefile, built with MinGW gcc on Windows.

## Originality

Fernwire is an original design with its own name, look, and code. It
borrows ideas that are common knowledge in synthesis (subtractive
synthesis, Eurorack voltage conventions, well-known DSP techniques from the
literature). It does not copy any company's branding, panel designs,
product names, or code.
