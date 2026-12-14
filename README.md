# Fernwire

A virtual modular synthesizer and drum machine, written in C17. See
[VISION.md](VISION.md) for what it is meant to become and
[ROADMAP.md](ROADMAP.md) for the plan. **Milestone 1** (engine, core modules,
WAV recording) is complete.

## Build and run (Windows, MinGW gcc)

Requirements:
- gcc + make (w64devkit or MSYS2 MinGW-w64)
- raylib built as `libraylib.a`, by default at `C:/raylib/raylib/src`
  (miniaudio's header is used from raylib's `external/` folder)

```sh
make test      # build and run all unit tests (no window, no audio device)
make           # build build/fernwire.exe
make run       # build and start it
make RAYLIB_PATH=D:/path/to/raylib/src   # if raylib lives elsewhere
```

The exe is statically linked and can be run from anywhere. Recordings go to
`./recordings/` relative to the current directory.

Smoke test of the live app (opens the window and audio device, plays two
notes, records them, saves a screenshot, exits):

```sh
FERNWIRE_SMOKE=build/smoke.png ./build/fernwire.exe
```

## Playing

| Input | Action |
|---|---|
| `Z S X D C V G B H N J M` | C3 … B3 |
| `Q 2 W 3 E R 5 T 6 Y 7 U I` | C4 … C5 |
| Mouse on the on-screen piano | play notes |
| Up / Down | octave shift |
| Space or the REC button | start/stop recording (24-bit 48 kHz stereo WAV) |
| Knobs | drag vertically (Shift = fine), mouse wheel, double-click or right-click = default |

The keyboard is mono with last-note priority. RETRIG on means every new
key restarts the envelopes; with it off, legato playing doesn't.

## The patch (hard-wired in milestone 1)

```
KEYBOARD.pitch ──► VCO.pitch            KEYBOARD.pitch ──► VCF.pitch (keytrack)
VCO.saw / pulse / tri + NOISE.white ──► MIXER ──► VCF ──► VCA ──► OUTPUT (L, normalled to R)
KEYBOARD.gate/trig ──► FILTER ENV ──► VCF.cv
KEYBOARD.gate/trig ──► AMP ENV ───► VCA.cv
```

## Architecture

```
src/dsp       all sound code: plain C17, no raylib, no allocation, no locks
src/io        WAV writer + recorder (ring-buffered from the audio thread)
src/engine    patch + recorder behind one render callback
src/platform  miniaudio audio device (its own audio thread)
src/app       raylib window, knobs, meters, piano: the only code that sees raylib
tests         unit tests for every module, linked without raylib or miniaudio
```

- **Module interface** (`dsp/module.h`): every module is a static
  `FwModuleClass` (name, input/output port descriptors, param descriptors,
  `reset`, `process`) plus a struct that begins with an `FwModule`. Inputs
  point at another module's output buffer, or at a shared zero buffer when
  unpatched. Signals are volts: 1 V/oct pitch (0 V = C4), 0/10 V gates, ±5 V
  audio, 0–10 V envelopes. Processing runs in blocks of up to 64 samples.
- **UI → audio**: each param's target is a single atomic word. The audio
  thread smooths the knob *position* with a one-pole filter and maps it
  through the param's curve, so exponential params glide evenly. Notes go
  through a lock-free SPSC ring, recording goes back through another, and
  the meters are atomics that are read and reset by the UI.
- **Sound quality**: PolyBLEP saw/pulse, PolyBLAMP triangle, a TPT
  (zero-delay-feedback) state-variable filter recomputed every sample, RC-style
  exponential envelopes, slow analog drift on the VCO, a 2x oversampled
  soft limiter (127-tap Kaiser half-band, polyphase), a DC blocker, TPDF
  dither to 24 bits, and FTZ/DAZ on the audio thread. Per-sample math uses
  inline `exp2`/`sin`/`tan`/`tanh` that are tested against libm to within
  a few ulp. MinGW's libm versions are several times slower.
- `make test` also runs `check-dsp`, which fails the build if `src/dsp`
  references raylib/miniaudio or calls malloc/free/mutex functions.

## Files

| File | What it does |
|---|---|
| `VISION.md` | Product vision and priorities |
| `ROADMAP.md` | Milestones 1–8 and future work |
| `README.md` | This file: build, play, architecture, file list |
| `Makefile` | Builds the app and tests; enforces the dsp rules (`check-dsp`) |
| `.gitignore` | Ignores `build/`, `recordings/`, screenshots |
| `src/dsp/dsp_math.h` | Voltage conventions, clamps, fast inline exp2/sin/tan/tanh, gate Schmitt trigger |
| `src/dsp/rng.h` | Deterministic xorshift32 random generator and seed mixing |
| `src/dsp/param.h/.c` | Param descriptors, curves (lin/exp/square/step), atomic UI hand-off, smoothing, value formatting |
| `src/dsp/module.h/.c` | The module interface: ports, params, process(); connect/disconnect, lookup by name |
| `src/dsp/rack.h/.c` | Ordered list of modules processed each block |
| `src/dsp/spsc_ring.h/.c` | Lock-free single-producer/single-consumer ring (ported from instrument-lab) |
| `src/dsp/polyblep.h` | PolyBLEP and PolyBLAMP band-limiting residuals |
| `src/dsp/drift.h/.c` | Smooth random wander for analog drift (ported from instrument-lab) |
| `src/dsp/vco.h/.c` | VCO: saw, pulse+PWM, triangle, sine; 1 V/oct, coarse/fine, expo FM, drift |
| `src/dsp/vcf.h/.c` | VCF: TPT state-variable resonant filter (LP/BP/HP), cutoff CV, keytracking |
| `src/dsp/adsr.h/.c` | ADSR: analog-style exponential envelope with gate + retrigger inputs |
| `src/dsp/vca.h/.c` | VCA: gain knob + CV, linear-to-exponential response blend |
| `src/dsp/mixer.h/.c` | 4-input mixer with per-channel and master levels |
| `src/dsp/noise.h/.c` | White and pink noise source |
| `src/dsp/keyboard.h/.c` | Keyboard module: note events → 1 V/oct + gate + trigger, last-note priority, glide |
| `src/dsp/oversample.h/.c` | 2x polyphase half-band up/down sampler for nonlinear stages |
| `src/dsp/output.h/.c` | Output stage: volts → full scale, DC blocker, oversampled soft limiter, peak meters |
| `src/dsp/patch.h/.c` | The hard-wired milestone-1 patch and the interleaved stereo render loop |
| `src/io/wav_writer.h/.c` | 24-bit PCM WAV writer with TPDF dither |
| `src/io/recorder.h/.c` | Real-time-safe recorder: audio thread → ring → WAV file on the UI thread |
| `src/engine/engine.h/.c` | Patch + recorder behind one render callback |
| `src/platform/audio_out.h/.c` | miniaudio playback device (private static copy), FTZ/DAZ on the audio thread |
| `src/app/ui.h/.c` | raylib widgets: knob, button, segmented dB meter, palette |
| `src/app/main.c` | App: window, panel layout, computer-keyboard and mouse piano, record toggle, meters, smoke mode |
| `tests/test.h` | Minimal CHECK / CHECK_NEAR test macros |
| `tests/test_util.h/.c` | Test helpers: render a module, RMS/peak/DFT, sine-gain measurement |
| `tests/test_main.c` | Test runner listing every test |
| `tests/test_core.c` | Fast math accuracy, params/smoothing, ring, module interface, rack, drift |
| `tests/test_vco.c` | VCO pitch accuracy, 1 V/oct, levels, PW/PWM, measured anti-aliasing, extremes, drift |
| `tests/test_vcf.c` | VCF frequency response, resonance peak, cutoff CV + keytracking, stability torture |
| `tests/test_env.c` | ADSR stage timing, retrigger, smoothed sustain; VCA; mixer; noise spectrum |
| `tests/test_keyboard.c` | Last-note priority, voltages, octave, trigger/retrig, glide |
| `tests/test_output.c` | Limiter curve, oversampler passband/stopband, DC blocker, metering, limiter aliasing |
| `tests/test_io.c` | WAV format/bytes, dither bounds, recorder, full patch + engine integration |
