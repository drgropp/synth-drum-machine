# Fernwire

A virtual modular synthesizer and drum machine, written in C17. See
[VISION.md](VISION.md) for what it is meant to become and
[ROADMAP.md](ROADMAP.md) for the plan. **Milestones 1** (engine, core
modules, WAV recording), **2** (kick module v1) **and 3** (MIDI input) are
complete.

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
notes and a kick through the MIDI path, connects the built-in MIDI test
player, records it all, saves a screenshot, exits; it never touches the
MIDI settings file):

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
| `1` or the KICK pad | hit the kick (higher on the pad = harder) |
| TEST CLOCK `RUN` | temporary four-on-the-floor clock for the kick, `BPM` knob |
| Space or the REC button | start/stop recording (24-bit 48 kHz stereo WAV) |
| Knobs | drag vertically (Shift = fine), mouse wheel, double-click = default |
| Right-click a knob | menu: MIDI learn / clear mapping / reset to default |
| Esc | cancel MIDI learn |
| Any MIDI input | see [MIDI](#midi) |

The keyboard is mono with last-note priority. RETRIG on means every new
key restarts the envelopes; with it off, legato playing doesn't.

## The kick

| Knob | What it does |
|---|---|
| PITCH | where the pitch sweep ends (the note of the kick), 25–200 Hz; the `pitch` input adds 1 V/oct |
| P DEPTH | how far above PITCH the sweep starts, in octaves |
| P CURVE | sweep shape: 0% smooth glide … 100% fast, snappy drop |
| P DECAY | time for the sweep to land on PITCH |
| ATTACK / HOLD / LENGTH | raised-cosine fade-in, time held at full level, decay to -60 dB |
| PHASE | start phase of the body: 0° starts at zero (soft), 90° starts at the peak (built-in click) |
| TRS LVL / TRS DEC / TRS TONE | transient layer: click + band-passed noise burst, its level, decay and brightness |
| DRIVE | clean → saturated, 2x oversampled, level-matched |
| ACCENT | how much the accent CV (or pad velocity) changes the level |
| LEVEL | output level |

A hit that arrives while the previous one rings fades the old one out over
4 ms (raised cosine): no clicks, no cut-off tails. The sound engine is a
*model* (`dsp/kick_model.h`), a table of functions behind the same knobs;
milestone 6 adds more models.

## MIDI

Pick an input in the MIDI panel (click a port, then CONNECT, or click it
twice). RESCAN lists newly plugged devices.

| MIDI | Goes to |
|---|---|
| Notes on the SYNTH CHANNEL (default 1, or OMNI) | the keyboard: pitch, gate, velocity |
| Velocity | VCA level, scaled by its `VEL AMT` knob (square law; 0% = no effect) |
| Pitch bend | ± `BEND` semitones (KEYBOARD panel, default 2) |
| Mod wheel (CC 1) | VCF cutoff through the VCF's `MOD AMT` (default: full wheel = +3 octaves), unless a knob has MIDI-learned CC 1 |
| CC 120 / 123 | all notes off |
| KICK NOTE (default 36) on the KICK CHANNEL (default 10) | kick hit; velocity acts like the accent CV (through `ACCENT`) |
| Clock, Start, Stop, Continue (CLOCK SOURCE = MIDI) | the TEST CLOCK follows: tempo from the clock, beats locked to every 24th tick; with no clock for 0.5 s it returns to its own RUN / BPM |
| Any CC | knobs that learned it |

**MIDI learn:** right-click a knob → *MIDI learn* → move a controller. The
knob shows `CC74` (or whichever) from then on. Right-click it again →
*Clear CC…* to forget it. One controller can drive several knobs.

**Settings file:** the device, channels, kick note, clock source and all
mappings are saved as plain text to `fernwire-midi.txt` next to the exe
(`build/` when run with `make run`), on every change and on exit, and
loaded at start. You can edit it by hand: `map 1 74 VCF / CUTOFF`.

**Timing:** the computer keys, the on-screen piano and the pad send MIDI
messages into the same timestamped queue as the MIDI device. Every event is
played exactly one audio period later (5–10 ms) at its exact sample in the
block, so the timing between events is kept, whatever the block size.

### Testing without a MIDI keyboard

1. **The built-in test player.** The last port in the list is always
   *Fernwire test player (built-in)*. Connect it: it streams a 4-bar loop at
   118 BPM as raw MIDI bytes through the same parser a device uses: clock
   and Start (the kick locks to it, the MIDI panel shows `clock: 118.0 bpm`),
   a bass line on channel 1 with running status and velocity-0 note-offs,
   a mod-wheel sweep, a pitch-bend scoop, extra soft kicks on note 36 /
   channel 10, and a sysex message that must be (and is) ignored. Watch
   the MONITOR. Try MIDI learn with it: right-click any knob → *MIDI learn*,
   and the next mod-wheel message (CC 1) maps it.
2. **The computer keyboard, the piano and the pad** already go through the
   MIDI path: their messages show up in the MONITOR as `UI`.
3. **A virtual MIDI cable**, to drive Fernwire from a DAW or a software
   keyboard: install a loopback driver (e.g. loopMIDI), send to it from
   your DAW or a virtual piano app (e.g. VMPK), RESCAN, and connect to the
   loopback port. Set the DAW to send MIDI clock to test external sync.
4. **The unit tests** (`make test`) include a fake MIDI device that feeds
   the test player's bytes, with timing jitter, through the full patch.

## The patch (hard-wired until milestone 4)

```
MIDI / keys / piano / pad ──► inbox ──► router ──► KEYBOARD, KICK, TEST CLOCK, learned knobs
KEYBOARD.pitch ──► VCO.pitch            KEYBOARD.pitch ──► VCF.pitch (keytrack)
KEYBOARD.vel ──► VCA.vel               KEYBOARD.mod (mod wheel) ──► VCF.mod
VCO.saw / pulse / tri + NOISE.white ──► MIXER ──► VCF ──► VCA ──► MIX.synth
KEYBOARD.gate/trig ──► FILTER ENV ──► VCF.cv
KEYBOARD.gate/trig ──► AMP ENV ───► VCA.cv
TEST CLOCK.trig/accent ──► KICK ──► MIX.kick       (+ kick-note hits)
MIX ──► OUTPUT (L, normalled to R)
```

## Architecture

```
src/dsp       all sound code: plain C17, no raylib, no allocation, no locks
src/midi      MIDI parser, timestamped inbox, router, learn table: same rules as dsp
src/io        WAV writer + recorder, MIDI settings text file
src/engine    patch + recorder + MIDI path behind one render callback
src/platform  miniaudio audio device, WinMM MIDI input, monotonic clock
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
  through the MIDI inbox (one lock-free SPSC ring per source: MIDI driver
  thread, UI thread), recording goes back through another ring, and the
  meters are atomics that are read and reset by the UI.
- **MIDI**: the driver thread parses bytes (running status, sysex skipped,
  realtime anywhere), stamps each message on one monotonic clock and pushes
  it to its ring. The audio callback collects the events of the previous
  period, splits its block at each event's sample and lets the router apply
  them there. MIDI clock goes through a least-squares tempo tracker and a
  gentle phase lock, so the kick is steadier than the incoming ticks.
- **Sound quality**: PolyBLEP saw/pulse, PolyBLAMP triangle, a TPT
  (zero-delay-feedback) state-variable filter recomputed every sample, RC-style
  exponential envelopes, slow analog drift on the VCO, a 2x oversampled
  soft limiter (127-tap Kaiser half-band, polyphase), a DC blocker, TPDF
  dither to 24 bits, and FTZ/DAZ on the audio thread. Per-sample math uses
  inline `exp2`/`sin`/`tan`/`tanh` that are tested against libm to within
  a few ulp. MinGW's libm versions are several times slower.
- `make test` also runs `check-dsp`, which fails the build if `src/dsp` or
  `src/midi` references raylib/miniaudio/windows.h or calls
  malloc/free/mutex functions.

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
| `src/dsp/kick_model.h` | Kick model interface (param snapshot + voice init/trigger/render table) |
| `src/dsp/kick_model_classic.c` | CLASSIC kick model: phase-reset sine body, curved pitch sweep, attack/hold/decay, click + noise transient |
| `src/dsp/kick.h/.c` | KICK module: trig/accent/pitch inputs, voice pool with raised-cosine retrigger fade, oversampled DRIVE, DC blocker, lock-free manual hits |
| `src/dsp/tempclock.h/.c` | TEMPORARY four-on-the-floor test clock with accent CV (replaced in milestone 5) |
| `src/dsp/mixbus.h/.c` | MIX bus: synth + kick with separate levels |
| `src/dsp/patch.h/.c` | The hard-wired patch and the interleaved stereo render loop |
| `src/io/wav_writer.h/.c` | 24-bit PCM WAV writer with TPDF dither |
| `src/io/recorder.h/.c` | Real-time-safe recorder: audio thread → ring → WAV file on the UI thread |
| `src/io/midi_settings.h/.c` | MIDI settings + learn mappings as a plain text file (save/load, tolerant parser) |
| `src/midi/midi.h/.c` | MIDI message types, decoding (vel-0 note-on = off, 14-bit bend), constructors, monitor text |
| `src/midi/midi_parser.h/.c` | Byte-stream parser: running status, realtime anywhere, sysex skipped, Windows packed messages |
| `src/midi/midi_inbox.h/.c` | Timestamped per-source SPSC queues; places events on their sample in the block (smoothed block clock) |
| `src/midi/midi_learn.h/.c` | Lock-free CC → knob table, learn capture |
| `src/midi/midi_router.h/.c` | Applies MIDI to the patch: synth channel, kick note, bend, mod wheel, clock, learned CCs; monitor ring |
| `src/midi/midi_demo.h/.c` | The built-in test player's 4-bar MIDI loop as raw bytes |
| `src/engine/engine.h/.c` | Patch + recorder + MIDI inbox/router behind one render callback (block split at event samples) |
| `src/platform/audio_out.h/.c` | miniaudio playback device (private static copy), FTZ/DAZ on the audio thread |
| `src/platform/clock.h/.c` | One monotonic clock (QueryPerformanceCounter) for all timestamps |
| `src/platform/midi_in.h/.c` | MIDI ports: platform-neutral API (in/out listing), WinMM input backend, built-in test player port |
| `src/app/ui.h/.c` | raylib widgets: knob, on/off toggle, buttons, segmented dB meter, palette, input blocking for popups |
| `src/app/midi_ui.h/.c` | MIDI panel (ports, channels, kick note, clock source), monitor, learn menu and knob badges, settings autosave |
| `src/app/main.c` | App: window, panel layout, piano / keys / pad as MIDI messages, record toggle, meters, smoke mode |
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
| `tests/test_kick.c` | Kick pitch sweep/timing/curve, amp shape, accent, DC, clicks at trigger/retrigger, drive aliasing, level vs limiter, CPU; test clock; MIX bus |
| `tests/test_midi.c` | Parser cases, event placement (incl. callback jitter), keyboard/VCA/VCF MIDI CVs, tempo tracking with jitter, external clock, router, learn + settings round trip, fake MIDI device through the full patch |
