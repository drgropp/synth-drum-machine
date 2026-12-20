# Fernwire

A virtual modular synthesizer and drum machine, written in C17. See
[VISION.md](VISION.md) for what it is meant to become and
[ROADMAP.md](ROADMAP.md) for the plan. **Milestones 1** (engine, core
modules, WAV recording), **2** (kick module v1), **3** (MIDI input), **4a**
(the patch engine: patches as graphs, saved as text files), **4b** (the
rack UI: panels, cables, module browser, undo) **and 5** (movement and the
drum machine core: LFO, clock divider, sample & hold, quantizer, step and
drum sequencers with patterns, SNARE and HAT) are complete. 6 (character:
drift, ladder filter, more kick models, effects) is next.

## Build and run (Windows, MinGW gcc)

Requirements:
- gcc + make (w64devkit or MSYS2 MinGW-w64)
- raylib built as `libraylib.a`, by default at `C:/raylib/raylib/src`
  (miniaudio's header is used from raylib's `external/` folder)

```sh
make test      # build and run all unit tests (no window, no audio device)
make           # build build/fernwire.exe
make run       # build and start build/fernwire.exe
make verify    # clean-room check: rebuild everything in build/verify, run the tests, link the app
build/fernwire_tests.exe ladder   # (after make test) only the tests whose name contains "ladder"
make RAYLIB_PATH=D:/path/to/raylib/src   # if raylib lives elsewhere
```

**The app is always `build/fernwire.exe`.** Plain `make` and `make run`
build and run that one (`make run` does even if `BUILD=` is given). Builds
anywhere else (`make verify`, `make BUILD=build/x ...`) link the app as
`fernwire.linkcheck`: proof that it links, but no stale exe there to start
by mistake. Their `fernwire_tests.exe` only runs the unit tests.

The exe is statically linked and can be run from anywhere. Recordings go to
`./recordings/` relative to the current directory. Patches are read from and
saved to `./patches/` (or `patches/` next to the exe's folder, which is what
`make run` finds); at start Fernwire loads `patches/default.fwp`, or its
built-in copy of it if that file is missing (`patches/mine/default.fwp`, if
there, wins: your own saved default). LOAD lists the `.fwp` files in
sections: `patches/` itself (the shipped patches), `patches/mine/` (yours),
every other subfolder of `patches/` (A–Z, nested ones too), then the
built-in patches (*default*, *keys and drums*, *sync lead*, *poly pad*
and *unison lead*), which load
even without the folder; the wheel scrolls a long list.

**Your patches live in `patches/mine/`.** SAVE AS always writes there.
SAVE (Ctrl+S) saves a patch loaded from a subfolder in place; a shipped
patch from `patches/` itself or a built-in is saved to `patches/mine/`
under its name instead, so the shipped files are never overwritten.

Smoke test of the live app (opens the window and audio device with the
default beat playing, plays notes and a kick through the MIDI path,
connects the built-in MIDI test player (the CLOCK follows its MIDI clock),
saves the patch to `build/smoke-patch.fwp` and loads it back while it
plays, then edits the rack through the same calls the mouse uses: adds an
LFO and cables it to the VCF, adds a module and undoes it, paints steps on
the drum grid and sets a ratchet from the step menu, moves a module so its
row is pushed aside, and drags a cable with a scripted pointer. It records
it all, saves four screenshots (`build/smoke.png` mid cable drag,
`build/smoke-browser.png` with the module browser searching "seq",
`build/smoke-graph.png` with the F12 graph list, `build/smoke-steps.png`
zoomed on the sequencers with a step menu open; last, it loads the built-in
sync lead, plays a note and saves `build/smoke-synclead.png`;
`build/smoke-load.png` shows the LOAD dialog's sections; after the 6b and
GAMEPAD steps it loads the built-in poly pad, plays a four-note chord and
saves `build/smoke-polypad.png` with the poly cables) and exits; it never
touches the MIDI settings file or `patches/`):

```sh
FERNWIRE_SMOKE=build/smoke.png ./build/fernwire.exe
FERNWIRE_SMOKE_MODULES=30 ./build/fernwire.exe   # frame times with a 30-module patch
```

## Playing

| Input | Action |
|---|---|
| `Z S X D C V G B H N J M` | C3 … B3 |
| `Q 2 W 3 E R 5 T 6 Y 7 U I` | C4 … C5 |
| Mouse on the on-screen piano | play notes |
| Up / Down | octave shift |
| `1` or the KICK pad | hit the kick (higher on the pad = harder) |
| SNARE `HIT`, HAT `CH` / `OH` pads | hit the snare, the closed or the open hat |
| `PLAY  <  SYNTH  >` (top bar) | which instrument the keyboard, the piano and MIDI notes play: SYNTH (the MIDI-CV voice) or EPIANO. Right-click `<` / `>` to MIDI-learn them. See [Instruments](#instruments-play-and-epiano) |
| Numeric keypad | the 16 pads of the first PADS module, in the keypad's shape (NumLock on or off); `KEY VEL` sets the velocity, Ctrl = accent (127). See [PADS](#pads) |
| CLOCK `RUN` | start / stop the beat (the default patch starts running), `BPM` knob (`MIDI SYNC` on: MIDI clock takes over when it arrives) |
| Step grids | click a step, drag to paint, right-click for its menu (see [Sequencers](#sequencers-and-the-drum-machine)) |
| QUANTIZER scale box | click for the next scale, right-click for the previous |
| TUNING (top bar) | the global tuning: scale, A4, ROOT, KEY MAPPING, ADAPTIVE JI. See [Tuning](#tuning-and-free-pitch-milestone-8) |
| Ctrl+R or the REC button | start/stop recording (24-bit 48 kHz stereo WAV). Space now pans the rack |
| Knobs | drag vertically (Shift = fine), mouse wheel, double-click = default |
| Right-click a knob | menu: MIDI learn / clear mapping / reset to default |
| Esc | cancel MIDI learn, a cable drag, a menu or dialog; deselect |
| LOAD / SAVE / SAVE AS, Ctrl+O / Ctrl+S / Ctrl+Shift+S | patch files in `patches/` (the top bar shows the patch name and `(modified)`) |
| KEYS or F2 | show / hide the piano strip |
| F12 | debug list: modules in processing order, every cable, feedback cables marked |
| Any MIDI input | see [MIDI](#midi) |

Note keys never fire while Ctrl is held (Ctrl+Z, Ctrl+D … are editing
shortcuts) or while a text field (the browser, Save As) has the keyboard.

## The rack

Modules sit in rows, like a eurorack case: each panel is 380 px tall and
some number of HP wide (1 HP = 15 px at 100% zoom; VCO 10 HP, KICK 20 HP,
NOISE 4 HP). Positions snap to whole HP columns and rows, and panels never
overlap: dragging one into a row pushes its neighbours aside (the ones on
its left go left, the rest go right); adding or duplicating one inserts it
and pushes the rest of the row to the right.

| Input | Action |
|---|---|
| Ctrl+wheel | zoom (25%–300%) around the mouse |
| Ctrl + / Ctrl −, top bar ZOOM − / + | zoom in 10% steps around the rack's centre (they stop at 100% on the way) |
| Middle-drag, Space+drag, wheel / Shift+wheel | pan |
| Scroll bars (bottom and right of the rack) | drag the thumb, or click the track to move a page; the wheel over a bar scrolls that way |
| Ctrl+0, top bar FIT | fit the whole patch |
| Drag a panel (not a control) | move it; click selects it |
| Drag from a jack to a jack | patch a cable (an input takes one cable: plugging a second one replaces it) |
| Drag from a patched input | pick that cable up (re-plug it, or drop it on empty space to remove it) |
| Drag from a patched output | pick up its newest cable by the output end; **Ctrl**+drag adds another cable instead |
| Hover a jack | a tooltip lists where its cables go (`-> VCF pitch`, `-> AMP ENV gate`), or where an input's cable comes from (`<- MIDI-CV pitch`) |
| Ctrl+drag from a patched input | a new cable from the same output |
| Right-click or double-click empty rack | module browser: type to search (name, category, description), arrows + Enter or click to add the module there |
| Right-click a panel | module menu: reset knobs, duplicate, delete |
| Delete / Backspace, Ctrl+D | delete / duplicate the selected module |
| Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z) | undo / redo: adding, removing, moving modules, cables, knobs (one step per drag or wheel gesture) |
| CABLES − / + | cable opacity (20–100%, not saved) |

While a cable is dragged, the jacks it can go to are ringed in its colour.
Hovering a cable or a jack highlights its cables, and the status line under
the top bar tells what is under the mouse (a knob's value, a jack's cable).
New cables cycle through six colours; a cable that is picked up and
re-plugged keeps its colour.

The layout follows the conventions of software modular racks (HP widths,
rows, boxed outputs and plain inputs, sagging cables), drawn in Fernwire's
own style; no panel art, names or code are taken from any product (see
[VISION.md](VISION.md)).

**Top bar:** LOAD, SAVE, SAVE AS, REC (with the recording time), CPU (the
audio callback's render time as a share of its period, average bar and
peak tick), quality ECO / HIGH (see Synth character), latency (the device
buffer; MIDI plays one period later), the
MIDI device picker (ports, RESCAN, CONNECT / DISCONNECT, clock status, the
monitor), PLAY, KEYS, cable opacity, zoom (− / % / + and FIT), THEME
(ANALOG / FLAT, see [The look](#the-look-analog-and-flat-milestone-10)), ON TOP and
the patch name.

**Window:** resize it freely (down to 640 x 400, small enough to sit beside other
windows) or maximize it; the rack
fills the space. At narrow widths the top bar condenses - shorter labels
first (the logo as FW, latency on one line, the CPU bar without its label,
the patch name cut short), then the least used items move into a **...**
menu at its right end (SAVE AS, latency, KEYS, cables, ON TOP, the patch
name; LOAD / SAVE, REC and PLAY always stay). The piano strip's help text
shortens, then hides; the strip itself gives way when the rack would be
too low. A view fitted to the window (FIT, Ctrl+0, a patch load, untouched
since) is fitted again once a resize settles, so dragging the window's edge
stays smooth (panels are re-rendered once, after; the cable layer has room
to grow and isn't reallocated while dragging). The window's size, position
and maximized state are remembered in the settings file and restored at
start; a position no monitor shows any more (one unplugged) opens centred
instead. **ON TOP** keeps Fernwire above other windows (BandLab, Cardinal),
saved too.

**MIDI device:** click a port in the picker to connect it. The button
always shows the real state: the device's name when it is open,
`AKM320: not plugged in` when it is remembered but absent, `AKM320: in use
elsewhere` when another program holds it (Windows MIDI inputs are
exclusive: close the other program, e.g. another synth or DAW, or replug
the keyboard if its driver is stuck), or `no MIDI input`. Fernwire checks
once a second and reconnects the remembered device as soon as it can,
after plugging it back in too. DISCONNECT forgets it.

The keyboard is mono with last-note priority. RETRIG on means every new
key restarts the envelopes; with it off, legato playing doesn't.

## The look: ANALOG and FLAT (milestone 10)

The **THEME** button in the top bar switches the rack between two looks,
one click each way; the choice is saved in the settings file (`theme
ANALOG` / `theme FLAT`; missing or unknown = ANALOG). `FERNWIRE_THEME=FLAT`
sets it for one run without saving.

**ANALOG** (the default) draws the panels as hardware faceplates, an
original design:
- **Faceplates**: dark paint with a faint grain (utilities: brushed steel),
  a light bevel, four mounting screws on the rails, an engraved title
  (its tag, e.g. the kick model, under it) and an accent band in the
  module's family colour: oscillators orange, filters green, modulation
  (envelopes, LFOs, clocks) amber, drums rose, effects blue, utilities
  steel, instruments brass.
- **Knobs** in three sizes, chosen per param in the registry
  (`FwModuleType.knobs`; otherwise a panel's KNOB is MEDIUM and its small
  knob a TRIM): a skirt and a fluted cap with a soft shadow, a printed
  scale, a pointer line, and the value arc lit in the accent colour. LARGE
  so far: VCO COARSE, VCF and LADDER CUTOFF, OUTPUT LEVEL. The size is
  layout (hit area, label place) in both themes.
- **Jacks**: metal sockets with a hex nut; outputs sit on a darker inset
  plate (the output box, as before). Plugged cables end in a plug body.
- **Cables**: thicker, with a dark jacket, a glossy highlight and a soft
  shadow, hanging a little lower; poly cables twice as thick (with their
  channel count). CABLES opacity and hiding work as before.
- **Lights** are LEDs with a bezel and a soft glow; **switches** are metal
  sliders in a slot (the slot lights in the accent colour when on); pads
  and the chooser buttons are rubber / bevelled buttons.
- **Rack**: near-black, with a rail along the top and bottom of every row,
  holes every 2 HP (the panels' screws sit on them).
- **Text** is a TrueType font (Bahnschrift on Windows, else Segoe UI /
  Arial; `FERNWIRE_FONT=path.ttf` picks another; raylib's own font if none
  loads), rendered at the exact pixel size for the zoom and put on the
  screen pixel for pixel, so it stays crisp; a label shrinks (9 px down to
  7 at 100%) where its neighbours are close.

What doesn't move is cached: each panel's art (2x supersampled) and,
separately, its text (1x), redrawn only on a zoom, theme or tag change;
the rail strip too. Pointers, arcs, LEDs and sliders are drawn each frame.

**FLAT** is the look before milestone 10, with the new knob sizes.

Frame times, the 30-module bench patch (32 modules, 58 cables:
`FERNWIRE_SMOKE_MODULES=30 ./build/fernwire.exe`), on the development
laptop (capped at 60 fps):

| Theme | Zoom | Frame, avg | UI work, avg | UI work, p99 |
|---|---|---|---|---|
| ANALOG | fit (0.40) | 17.0–17.1 ms | 7.3–7.5 ms | 16–17 ms |
| FLAT | fit (0.40) | 17.0–17.2 ms | 5.2–5.6 ms | 12 ms |
| ANALOG | 100% | 17.8–17.9 ms | 8.6–9.1 ms | 23–28 ms |
| FLAT | 100% | 17.2 ms | 6.3–6.5 ms | 21–23 ms |

(Two runs each, after the milestone 10 polish; p99 varies run to run on
this machine.) A denser view, 100% over the all-types patch's grids,
PADS and displays, runs at 18.2–18.8 ms (FLAT) and 19.2–22.1 ms (ANALOG):
there the step grids cost about the same in both themes (about 2 ms) and
ANALOG's extra is mostly the knob arcs' glow.
`FERNWIRE_BENCH_VIEW="zoom x y"` and `FERNWIRE_BENCH_PATCH=file.fwp` aim the
bench (and its screenshot, `build/bench-N.png`) at a view or a patch.

Inside the recessed windows (milestone 10 polish): STEP SEQ and DRUM SEQ
steps are lit keys with a warm playhead edge, STEP SEQ's pitch row a
column of LEDs from the middle line; PADS are rubber pads that light from
inside; the OUTPUT meter is an LED ladder (green to -12 dB, amber to -3,
red above, a peak-hold LED); the scale and tuning choosers, PITCH READOUT
(with a row of tuning LEDs), FREE TIME's LATENCY / EARLY CLIPPED and
GAMEPAD's name bar are small amber backlit displays. A knob's hover value
is a little display tag on a stalk. All text is Bahnschrift.

Labels: every smoke run measures every panel's labels and choice names
(the longest each can show) at 100% in both themes, against each other,
the other widgets and the panel edges (choosers' captions too), and prints any overlap
(`FERNWIRE_LABEL_CHECK=1 ./build/fernwire.exe` runs just that). It found,
and the polish fixed: FREE TIME's GHOST SIDE choice on GHOST AT's label
(VELOCITY / GHOST AT up 6 px) and its GROOVE caption on the poly outputs
(outputs down 4 px); MERGE's CHANNELS label on its jacks' labels
(knob up 6 px); MIDI-CV's DETUNE / SPREAD labels on the outputs' boxes
(outputs down); MIXER's MODE choice on LEVEL 4's label (MODE and MASTER
down 8 px); LFO's POLY PHASE and EPIANO's TREM DEPTH choice name leaving
the panel (knobs moved in; choice names over a knob are kept inside the
panel).

## Synth character (milestone 6a)

**LADDER** (10 HP, SHAPE): a 4-pole transistor-ladder-style lowpass of
Fernwire's own design. Four one-pole stages, each with a soft algebraic
saturation (its slope taken from the stage's last output, so the loop is
still solved in closed form: zero-delay feedback, no unit delay in the
resonance path), all of it oversampled (see Quality). Inputs `in`, `cv`
(cutoff, CV AMT oct/V), `pitch` (KEYTRK). Knobs CUTOFF, RES, DRIVE (input
level into the stages: clean to growling), CV AMT, KEYTRK, ANALOG;
switches BASS (feeds the input up by the resonance amount so lows survive
high RES) and POLES (2-POLE taps the second stage: 12 dB/oct). At the top
of RES it self-oscillates into a sine; with KEYTRK at 100% and a MIDI-CV
pitch, it plays in tune (+5.6 cents at ECO, +2.1 cents at HIGH, worst over
5 octaves). A 1 V jump retunes it within a cent. It stays finite and below
14 V at full resonance with audio-rate cutoff modulation.

**VCO:** new inputs `sync` (hard sync: the phase restarts on each rising
crossing of 0.5 V of the master), `soft` (soft sync: a restart only near
the end or start of the cycle, which locks a slightly sharp slave), `lin`
(linear FM: through zero, the phase can run backwards and stays
band-limited) with its LIN FM knob, and ANALOG. The jumps and corners of
the waveforms, the sync restarts included, are corrected at their exact
sub-sample time by band-limited step (BLEP) and ramp (BLAMP: triangle
corners) residuals. HIGH uses a 6-sample Kaiser-windowed kernel (2 samples
of delay), ECO the 2-sample polynomial one (the sound of earlier versions).
Measured at D7 (2349 Hz), aliases below the fundamental:

| | all aliases, ECO → HIGH | below 15 kHz, ECO → HIGH |
|---|---|---|
| saw | 16.0 → 21.5 dB | 27.4 → 63.8 dB |
| pulse | 15.1 → 19.6 dB | 26.0 → 67.1 dB |
| triangle | 12.2 → 16.4 dB | 23.7 → 67.4 dB |
| hard sync (vs naive sync) | 14.4 → 18.3 dB better | 24.9 → 56.9 dB better |

HIGH is also brighter at the top (saw at 14.1 kHz −2.5 → −0.8 dB).

**VCF:** a DRIVE knob. At 0 (the default, and older patches) it is the
same clean filter as before. Above 0, the filter runs oversampled with
saturation at its input and soft compression of its resonance, crossfaded
in over 10 ms; back at 0 it is the clean filter again, sample for sample.

**ANALOG** (VCO, VCF, LADDER, VCA, MIXER): the imperfections of real
circuits, one knob per module, 0 = perfectly clean (bit-identical to the
module without it), 15% for new modules:

- **15%:** a well-kept vintage synth: a cent or so of slow wander, notes
  about 2 cents apart, barely-there filter and saturation differences.
- **50%:** warm and alive: audible slow pitch drift, notes several cents
  apart, filters a little different per module and per note, gentle
  saturation (VCA at 5 V: 2.6% THD).
- **100%:** a worn-out old synth: pitch wandering by more than ten cents,
  and faster; notes scattered by 20+ cents; every filter its own (cutoff
  ±3.6 semitones per module, ±4 per note); VCA / MIXER saturating early
  (VCA at 5 V: 10% THD).

The parts: fixed tolerances per module, derived from its seed (saved in
the patch as `seed=0x..`, so a patch always sounds the same and two VCOs
never match): VCO tuning ±12 cents, 1 V/oct scale ±0.8%, pulse width ±6%;
VCF / LADDER cutoff ±3.6 semitones, resonance ±12–20%; VCA gain ±1 dB,
MIXER levels ±0.8 dB (all at full, linear in the knob). A wander (a slow
drift, 0.15–0.75 Hz, plus a 5 Hz flutter): VCO pitch ±20 cents, filter
cutoff ±150 cents. Per-note variation: every new note gets a fresh random
offset, VCO pitch ±10 cents, filter brightness ±4 semitones; a new note is
a jump of the module's pitch input, or (filters) a new envelope attack at
its cv input. The VCO also has a `gate` input (6b): patch a gate into it
and every rising edge is a new strike with its own offset, so repeating
the same key varies too, like a real analog voice (2.8 cents of spread
from strike to strike at 50%); unpatched (older patches) it changes
nothing, and at ANALOG 0 the gate changes nothing at all. The built-in
patches patch it (STEP SEQ or MIDI-CV gate → VCO gate). Wander and
per-note depths follow the knob as ANALOG^1.3, so 15% stays subtle. The VCA
(from 10 V) and the MIXER (from 12 V) saturate softly, oversampled, with
the headroom falling to 40% at full. Patches saved before 6a load with
ANALOG at 0 everywhere, so they sound as they did: turn it up per module.

Measured on the classic voice (MIDI-CV → VCO → MIXER → VCF → VCA, 8
notes and a 3 s held note, against ANALOG 0): note-to-note tuning spread
2.0 / 10.0 / 25.5 cents, held-note wander 0.5 / 3.5 / 13.5 cents,
brightness (harmonics above the filter) moving 0.4 / 1.2 / 2.8 dB on
average and 1.7 / 3.6 / 7.7 dB from note to note, at 15 / 50 / 100%.

**Quality** (top bar, ECO / HIGH): the oversampling of the 6a nonlinear
stages (LADDER, VCF drive, VCA / MIXER saturation: 2x at ECO, 4x at HIGH)
and the VCO's correction kernel. HIGH is the default; the choice is saved
in this computer's settings file. The kick, drums and EPIANO keep their
own fixed 2x. With ANALOG at 0 and quality ECO, the default and classic
patches render bit-identically to milestone 5. The oversamplers add
delay: about 31 samples (0.65 ms) at 2x, 38 (0.8 ms) at 4x.

CPU per module on this laptop (A8-7410, % of one core, cold):

| module | ECO | HIGH |
|---|---|---|
| VCO | 1.2–1.7 | 1.7–2.5 |
| VCO, sync patched | 1.5–1.9 | 1.7–2.1 |
| VCF, DRIVE 0 | 1.1–1.2 | 1.1–1.2 |
| VCF, DRIVE 0.5 | 3.1–4.0 | 4.5–4.9 |
| LADDER | 3.0–3.2 | 4.8–5.6 |
| VCA, ANALOG 0 / 0.15 | 0.6–0.8 / 1.3–1.4 | 0.7–0.8 / 1.9–2.0 |
| MIXER, ANALOG 0 / 0.15 | 0.5–0.6 / 1.1–1.4 | 0.5–0.6 / 1.7–2.0 |

**Sync lead** (built-in patch, LOAD → *sync lead*): KEYBOARD → MASTER VCO,
whose saw hard-syncs a SLAVE VCO an octave up; an LFO slowly sweeps the
slave's pitch (FM), so the timbre screams and moves while the note stays
the master's. Then LADDER (RES 0.62, DRIVE, BASS on, filter envelope,
keytracking) → VCA (amp envelope, velocity) → OUTPUT.

## The kick

Five models behind the same knobs (MODEL, also shown in the panel's
header): each one reads PITCH, the sweep, the envelope and the transient
its own way.

| Model | Sound |
|---|---|
| CLASSIC | the original: phase-reset sine body, curved sweep, click + noise transient |
| ANALOG BOOM | a long, round sine body through a soft saturator, a slow and deep sweep (2.6x the time, 1.25x the depth, a softer curve), longer hold and decay (1.9x), a gentle transient: the big analog-machine boom left to ring |
| PUNCH CLICK | a short body (0.42x) pushed into a smooth clipper (a near-square knock), a fast, sharp sweep and a loud clipped click: cuts through a mix |
| FM | the body phase-modulated by a second sine at an inharmonic ratio (√2): metallic, hard-techno tones. P DEPTH also sets the FM index (0.5 + 1.1 x P DEPTH), which falls with its own envelope: a bright, clangy attack, a ringing body |
| RUMBLE | a plain body that also feeds the kick's dark internal tail: a small feedback delay network behind a 220 Hz low-pass, damped at 350 Hz, ringing for 0.8 s + 1.5 x LENGTH and ducked at every new hit: the rolling rumble of hypnotic techno |

Measured with the same knobs on every model (`tests/test_kick_models.c`):
their punch (RMS of the first 100 ms) is within 1.7 dB of each other; each
pair's fingerprints (third-octave spectra in four time slices: the click,
the punch, the body, the tail, loudness matched) differ by at least 6 dB on
average (closest: ANALOG BOOM vs RUMBLE, 7.0 dB; CLASSIC against itself two
semitones higher, a change anyone hears, is 5.8 dB).

| Knob | What it does |
|---|---|
| MODEL | CLASSIC, ANALOG BOOM, PUNCH CLICK, FM, RUMBLE; a new model plays from the next hit, a ringing hit finishes with its own |
| COLOUR | analog-warm (0: a tube-like asymmetric curve and a 2-pole high cut down to 2.25 kHz) … neutral (50%, the default: exactly bypassed) … digital-hard (100%: the top lifted into a hard clipper, 3x harder, and a brighter top after it); inside the oversampled drive, on every model. Above 2 kHz: warm 7–17 dB darker, hard 5–13 dB brighter |
| WIDTH | stereo on the tail: the part above 150 Hz (24 dB/oct), delayed 9 ms, added to L and taken from R, faded in over the first 50 ms of each hit. The attack and the low end stay mono (side below 100 Hz: 30–48 dB under the mid); 0 (the default) = `r` is `out` exactly |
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

Outputs `out` (mono, or left) and `r` (right: the same as `out` while
WIDTH is 0). A hit that arrives while the previous one rings fades the old
one out over 4 ms (raised cosine): no clicks, no cut-off tails, on every
model. The sound engine is a *model* (`dsp/kick_model.h`), a table of
functions behind the same knobs. Patches from before 6b load with CLASSIC,
COLOUR 50% and WIDTH 0: the same kick, sample for sample.

## Effects (milestone 6b)

Four stereo modules in the EFFECTS category. Each has `l` and `r` inputs
(`r` unpatched copies `l`) and outputs. Wherever they are nonlinear they
run oversampled (ECO 2x, HIGH 4x).

**DELAY** (12 HP): tape-style. TIME (20 ms – 2.5 s) or, with SYNC on, DIV x
the beat of a clock at the `clock` input (1/16, 1/8T, 1/8, 1/8D, 1/4,
1/4D, 1/2, 1 bar; the beat measured between pulses, so any CLOCK output at
one pulse per beat works); the `time` CV scales it (+1 V = twice as long).
A new time glides like a tape machine (the pitch bends). In the loop:
TONE (a low-pass from dark to open, 700 Hz – 19 kHz), a 40 Hz high-pass,
and a soft tape saturator, so FEEDBACK past 100% (it goes to 110%) builds
into saturated self-oscillation that stays bounded by the tape's ceiling
(7 V; peaks reach 8.5 V with the filters' ring) instead of running away.
WOW: a slow wobble with a random wander, plus 6.3 Hz flutter (±2.5 /
±0.25 ms at full). PING: the mono sum goes left, and each side feeds the
other: echoes alternate left, right, left. The saturator's oversampling
delay is taken off the read time, so the echoes land exactly on time
(within 0.13 samples at ECO and HIGH; synced, within 0.002% of the
clock).

**CHORUS** (8 HP): in the manner of bucket-brigade (BBD) units: the mono
sum through an anti-aliasing low-pass (9 kHz, 2-pole), a short delay
swept by a triangle LFO, a reconstruction low-pass, the chip's soft
saturation and a faint hiss (about −70 dB). MODE SOFT: one delay per side,
the right swept in opposite phase (7 ms ± up to 3.5 ms): gentle and wide.
DEEP: three delays 120° apart (12 ms ± up to 6 ms, 1.6x the rate), mixed
into both sides: thicker and more seasick. RATE, DEPTH, MIX (at 100%, dry
and wet at equal level; at 0, exactly dry).

**REVERB** (12 HP): algorithmic, MODE PLATE (lines of 21–44 ms, denser
diffusion, bright) or HALL (40–94 ms, a softer onset). The mono sum →
PRE-DELAY (0–250 ms) → four allpass diffusers → an 8-line feedback delay
network mixed by a Householder matrix, each line damped (DAMPING: a
low-pass from 20 kHz down to about 1 kHz) and set to fall 60 dB in DECAY
seconds (0.2–20 s); two lines slowly modulated so long tails don't ring
metallic. SIZE scales the lines 0.5–1.5x. Left and right take the lines
with orthogonal signs: decorrelated (correlation −0.1 to −0.2). Measured
RT60 at DAMPING 0: 4–17% short of DECAY (plate and hall, 0.8 – 6 s). No DC
reaches the wet output (a 20 Hz high-pass at its input).

**DRIVE** (8 HP): saturation / distortion. DRIVE (0–36 dB into the curve),
CURVE (SOFT: smooth, odd; HARD: a flat ceiling with a short rounded knee;
FOLD: a sine wavefolder; TUBE: asymmetric, even harmonics, its DC
removed), TONE (a tilt around 800 Hz after the curve, flat at 50%), MIX
(the dry signal delayed to match the oversampler, so blends don't comb),
LEVEL. A full-scale input stays near its level as DRIVE goes up; at DRIVE
0 a small signal passes at unity. The curves live in `dsp/shaper.h` as
plain inline functions (slope 1 at 0, bounded), ready to be reused by the
multiband distortion module (milestone 14).

Measured (`tests/test_fx.c`), a 2.9 kHz sine driven hard, strongest alias
re the fundamental: DRIVE HARD −20.3 dB at 1x → −45.6 dB at ECO and HIGH
(what is left is harmonics just above 24 kHz in the oversampler's
transition band); CHORUS (10 V into the BBD) −53.3 dB → −73.2 / −75.7 dB.

CPU per module, % of one core (this laptop, best of 3, inside the full
test run):

| module | ECO | HIGH |
|---|---|---|
| DELAY (wow on) | 3.2 | 4.0 |
| CHORUS | 2.2 | 3.1 |
| REVERB | 2.7 | 2.7 |
| DRIVE | 2.2 | 3.3 |
| KICK, any model (a hit every 0.5 s) | 2.0–2.2 | 2.0–2.3 |
| KICK + COLOUR 100% / WIDTH 100% | 2.0 | 2.0–2.1 |

(KICK keeps its own fixed 2x oversampling at both qualities.)

## Polyphony (milestone 7a)

A cable carries **1 to 16 channels**. Channel 1 is the plain signal a cable
always carried, so every mono patch is exactly what it was (the null test
renders every pre-7a built-in and saved patch bit for bit the same). A
cable carrying more than one channel is drawn **thicker**, its channel
count on it.

**The rules**
- A **poly-aware** module processes each channel on its own, with its own
  state (a voice per channel). Its channel count is the most any of its
  inputs carries; a mono cable into one of its inputs feeds every channel
  (one LFO on every voice's cutoff), a poly cable with fewer channels than
  the module has gives 0 V on the rest.
- A **mono-only** module (CLOCK, the sequencers, the drums, EPIANO, DELAY,
  CHORUS, REVERB, MIX ...) given a poly cable uses **channel 1**.
- **Mixers and OUTPUT sum all channels**: MIXER in MODE SUM (the default)
  and OUTPUT add a poly cable's channels into their mono mix; MIXER in MODE
  POLY mixes channel by channel (two poly VCOs into one poly mix).

**Poly-aware modules**: VCO, VCF, LADDER, ADSR, VCA, NOISE (CHANNELS: that
many independent noises), LFO (CHANNELS, and POLY PHASE: *same* = in
step, *spread* = phases spread evenly across the channels, *random* = a
random phase per channel), QUANTIZER, S&H, DRIVE, MIXER, and MIDI-CV.
**ANALOG is per voice**: channel 1 is the module's own part (so mono is
unchanged) and every other channel gets its own tolerances, drift and
per-note scatter from the seed, so a chord sounds like separate analog
voices, not one voice copied.

**New modules** (browser section POLY)
- **MERGE**: up to 16 mono cables into one poly cable, input *k* = channel
  *k*. CHANNELS 0 = auto (up to the highest patched input), or exactly
  1-16 (unpatched inputs 0 V).
- **SPLIT**: a poly cable back into 16 mono outputs (outputs past its
  channel count are 0 V); a light shows the count.
- **POLY SUM**: a poly cable down to `mono` (all channels summed, x LEVEL)
  and stereo `l` / `r`: each channel placed equal-power, by the `pan` input
  if patched (MIDI-CV's per-voice pan, for unison) or spread by channel
  number (channel 1 left ... the last right), SPREAD scaling either.

**MIDI-CV poly mode**
- **CHANNELS** 1-16: 1 is the mono module exactly as before (old patches
  load unchanged); more makes `pitch`, `gate`, `retrig`, `vel` and the new
  `pan` output poly cables. `mod` and `bend` stay one channel (every voice
  reads it).
- **ALLOC** chooses the voice for a new note: *rotate* (the next one round
  the ring), *reuse* (the voice that last played that note, else the one
  released longest ago), *lowest* (the lowest free one). A key already
  sounding restarts its own voice. With every voice busy the oldest note is
  **stolen**, a note held only by the pedal first.
- **Stealing without clicks**: the stolen voice's gate drops for 1 ms at
  its old pitch, then pitch, gate and retrig move together; envelopes go on
  from where they are and the oscillator's phase never jumps (measured: the
  largest sample step during a steal is the new note's own sine slope).
- **UNISON** *U* stacks *U* channels on every note (CHANNELS / *U* notes at
  once), spread over ±**DETUNE** cents and, on `pan`, over ±**SPREAD** of
  the stereo field. With room for one note only (CHANNELS = UNISON) it
  plays like a mono lead: last-note priority, legato, RETRIG, GLIDE.
- **Pitch bend** and the **mod wheel** act on every voice; the **sustain
  pedal** (CC 64) holds released voices until it comes up (CHANNELS 1
  ignores the pedal, as the mono module always did).

**Built-in patches**: **poly pad** (MIDI-CV 8 voices -> two VCOs detuned
±7 cents -> MIXER POLY -> LADDER -> ADSR / VCA per voice -> POLY SUM ->
CHORUS -> REVERB) and **unison lead** (one note x 7 unison voices, DETUNE
18, SPREAD 85% -> VCO -> LADDER -> VCA -> POLY SUM by MIDI-CV's pan).

**SIMD.** `src/dsp/simd.h` is a four-float vector type with SSE2 (x86-64),
NEON (AArch64: padapp, a Daisy / Teensy pedal later) and plain C back ends,
chosen at compile time (`-DFW_SIMD_PLAIN` forces plain C). Its operations
are the IEEE ones the scalar code does, in the same order, and C17 mode
does not fuse multiply-adds, so a lane computes bit for bit what the plain C
code computes. LADDER (filter, oversampler), the VCO and the analog
saturator (VCA, MIXER POLY) run four voices per lane group in poly; mono
stays on the plain path. The VCO puts pitch, frequency (`fw_exp2f` on four
lanes, `dsp/simd_math.h`), PW and its waveforms on the lanes and keeps per
voice only what is stateful or branchy (the ANALOG note watch, the double
phase, sync and threshold crossings with their BLEP corrections). **SIMD vs
plain C: worst difference 0** over 2 / 5 / 8 / 16 voices (LADDER at 1x, 2x
and 4x; the VCO on its pre-6a, event and HIGH paths with sync, linear FM,
fast PWM and ANALOG; stated tolerance 1e-6 V, for other back ends).
Speed-up at 16 voices, interleaved best-of runs: LADDER 1.95x (ECO) / 2.4x
(HIGH), VCO 1.6x / 1.4x, the saturator 2.0x.

**Voice skipping.** A poly voice that can't be heard costs (almost)
nothing: once its amp envelope has finished and its gate is off, the engine
skips that channel in the voice chain - VCO, MIXER POLY, VCF, LADDER - which
keeps its state as it was, and the VCA passes it as 0 V without its gain
curve or (once its tail has died) its saturator. It works out, each
sub-block and before each of those modules runs, which channels anything
downstream will hear: an ADSR says which voices have finished and stay
silent this sub-block (idle, gate below the on threshold throughout), a VCA
with GAIN at exactly 0 doesn't hear its input on those voices, a voice-chain
module hears what its consumers hear, anything else hears every channel. A
release always rings out; the next note wakes the voice in the sub-block its
gate rises, under an envelope starting from 0, so there is no click. Up to a
wake the output is the same as without skipping, sample for sample (tests:
5 notes of 16 held, released, ringing out, at ECO and HIGH); after it a woken
voice's VCOs are elsewhere in their cycles than they would have been (as a
real synth's free-running oscillators are anywhere): the same level within
the beat of the two detuned VCOs, the same largest sample step. Nothing is
skipped while a cable to the voice chain is crossfading, through a feedback
cable, with the VCA's GAIN knob open, with its cv unpatched, or in a mono
patch.

**CPU** (`fernwire_tests cpu_table`), % of one core on this laptop at
48 kHz, whole engine, best of three 1-second runs. *All sounding*: every
voice a held note. *4 / 6 held*: KEYBOARD at 16 voices, typical playing,
the other voices asleep. Measured with no other Fernwire running, two
runs; 7a's build measured the same way gives 11.1 / 33.3 / 60.1% at ECO and
15.3 / 47.6 / 87.9% at HIGH for 1 / 8 / 16 voices.

| | ECO | HIGH |
|---|---|---|
| poly pad, 1 voice | 11% | 15% |
| poly pad, 8 voices, all sounding | 31% | 44% |
| poly pad, 16 voices, all sounding | 55% | 80% |
| poly pad, 16 voices, 4 held | 23% | 30% |
| poly pad, 16 voices, 6 held | 33% | 46% |
| poly pad, 16 voices, nothing held | 12% | 13% |
| (4 / 6 held without skipping) | 50 / 51% | 73 / 75-76% |
| LADDER alone, 16 voices, SSE2 / plain C | 18 / 33% | 26 / 60% |
| VCO alone, 16 voices, SSE2 / plain C | 5.4 / 8.4% | 10 / 14% |

With skipping, the poly pad costs what the voices you play cost: 4 or 6
notes held of 16 are about half of what they were, and an idle 16-voice
patch costs what its effects do. Per sounding voice the cost is mostly its
two VCOs, then LADDER, VCA and MIXER. **16 voices all sounding fit in real
time at ECO and at HIGH** on this laptop (80% of one core at HIGH: little
headroom left for the rest of a patch).

## Sequencers and the drum machine

The default patch plays a beat as soon as it opens: CLOCK's `16th` output
steps a **DRUM SEQ** (kick on track 1, snare on 2, closed hat on 3, open hat
on 4) and a **STEP SEQ** whose bass line goes through a **QUANTIZER** into
the synth voice. RUN on the CLOCK stops and starts both; with MIDI SYNC on
they follow a MIDI clock instead (Start restarts the pattern, Continue
carries on, Stop stops).

**Clock and reset.** A sequencer moves one step on every rising edge of its
`clock` input (patch CLOCK `16th` for 16th notes, or any division from
CLOCK DIV). A rising edge on `reset` makes the next clock edge step 1 of
the pattern; CLOCK fires `reset` on the very sample of its first beat, so
step 1 lands on the downbeat. Steps are sample-accurate: a step starts on
the sample its clock edge arrives. If the clock stops, held gates close.

**STEP SEQ** (melody): 16 steps, each with a pitch (−24…+24 semitones; 0 V
= C4 out of `pitch`), a gate, an accent (10 V on `accent` for the step), a
slide (the gate is held into the next step and the pitch glides there over
`SLIDE` seconds, without a new trigger), a ratchet (1–4 notes in the step)
and a probability (rolled with a seeded random generator, so a patch plays
the same every time it starts). Knobs: `LENGTH` (1–16), `DIRECTION`
(forward, reverse, ping-pong, random), `GATE` (length as a share of the
step), `SLIDE`, `PATTERN` (A–D). Outputs: `pitch`, `gate`, `accent`,
`trig` (2 ms at every note, ratchets included).

**DRUM SEQ**: 6 tracks × 16 steps. Each step is on or off and may be
accented; each track has its own length (tracks of different lengths drift
against each other and meet again), mute and probability. `SWING` (50–75%)
delays every second step by (SWING − 50%) × 2 steps. Outputs per track:
`trigN` (2 ms) and `accN` (10 V on an accented hit, 6.5 V otherwise, held
until the next hit) for the drum's `accent` input.

**Patterns.** Each sequencer holds 4 patterns, A–D, chosen with `PATTERN`.
A change waits for the end of the bar (16 clock steps from the last reset,
whatever the pattern's length), so the new pattern starts on the downbeat;
after a reset it starts at once. The grid shows and edits the pattern the
knob selects. All steps and patterns are saved in the patch (`data` lines).

**The grids** (in the panels):

| Where | Click | Drag | Right-click |
|---|---|---|---|
| STEP SEQ pitch row | set the step's pitch from the height (middle line = 0) | set pitches along the row | the step menu |
| STEP SEQ gate / accent / slide rows | toggle | paint the same state | step menu: accent, slide, ratchet x1–x4, probability 100/75/50/25%, reset pattern |
| DRUM SEQ cell | toggle a hit | paint hits on or off | accent, mute track, track length (ends at this step, or 16), track probability, clear track |

The step playing is outlined in white; steps past a length are dark, muted
tracks and low-probability steps are dimmed, accents are amber, slides
blue, ratchets show one dot per note. Every edit is one undo step (a whole
drag included).

**Movement modules.**

| Module | What it does |
|---|---|
| **LFO** | sine, triangle, saw, square, smooth random, stepped random. `RATE` 0.01–50 Hz (+1 V/oct on `rate`), or `SYNC` to the clock input with `DIV` from 1/16 note to 4 bars; `PHASE`, `BIPOLAR` (±5 V) or unipolar (0–10 V), `reset` restarts the cycle |
| **CLOCK DIV** | one clock in → /2 /3 /4 /8 /16 and x2 x4 (the multiplied pulses are spaced by the measured input period); `reset` realigns the divisions |
| **S&H** | samples `in` on each `trig`; with `in` unpatched it samples its own white noise (±5 V) |
| **QUANTIZER** | snaps `in` (1 V/oct) to the nearest note of a scale, with a little hysteresis; `ROOT` (C–B), `TRANSPOSE` (in scale steps); `trig` patched = quantize only on triggers; `changed` pulses on every new note |

**Scales.** The QUANTIZER offers the built-in chromatic, major, minor,
major pentatonic and minor pentatonic scales, then every `.scl` file in
`scales/` (Scala format: a description line, the number of notes, then one
pitch per line in cents like `701.955` or as a ratio like `3/2`; the last
one is the period, usually `2/1`). Four come with Fernwire: dorian,
just major, blues, 19-EDO. The scale itself, not its file name, is saved in
the patch, so a patch keeps its scale even where the file is missing.

**SNARE** and **HAT** use the kick's model system (`dsp/drum_voice.h`):
a voice pool where a new hit fades the old one out over 4 ms (raised
cosine), `ACCENT` (velocity from the `accent` input), `DRIVE` 2x
oversampled, a DC blocker and `LEVEL`. SNARE v1: two sine modes (1 : 1.59)
whose pitch drops from +60% to `TUNE`, decaying over `BODY`, and noise
through a band from `COLOR` decaying over `SNAP`; `TONE` balances body
against wires. HAT v1: six band-limited square waves at inharmonic ratios
of `TUNE` plus a little noise, band-passed at `TONE` and high-passed,
decaying over `CLOSED` or `OPEN` depending on the input that fired. A
closed hit chokes a ringing open hat with the same 4 ms fade: no click.

## FREE TIME and micro-timing (milestone 9)

**FREE TIME** moves triggers and gates off the grid, the way a drummer
plays around the beat. Patch the DRUM SEQ's `trigN` (and `accN`) into its
`in` / `acc` lanes and its `out` / `vel` lanes into the drums' `trig` /
`accent`. Eight lanes, or one poly cable into `in1` (`acc1`): its channels
feed lanes 2.. whose own jack is free; `poly` / `poly vel` carry all eight.

| Control | What it does |
|---|---|
| NUDGE 1–8 | a fixed offset per lane, ±50 ms (− early, + late) |
| DRIFT 1–8 | a slow wander per lane, up to ± that many ms, drifting over a few seconds (a new random point every 2 s, smoothly joined) |
| JITTER 1–8 | a random offset per hit, up to ± that many ms |
| FEEL | every lane: − pushed (ahead of the beat) … + laid back, ±30 ms |
| LOOKAHEAD | 0–100 ms (default 0: no added latency, only late / laid-back shifts): everything is delayed this much so hits can come early; the panel shows it as **LATENCY**. A hit the settings want earlier than that is played as early as it can be and lights **EARLY CLIPPED** on the panel (for a second after each one): raise LOOKAHEAD to let it through. Patches keep their saved LOOKAHEAD |
| VELOCITY | each hit's level varies by up to ±50% at 100% (`vel` out; `acc` unpatched counts as 8 V, room both ways) |
| GHOST, GHOST LVL, GHOST AT, GHOST SIDE | the chance of a quiet extra hit per main hit, its level (share of the hit's), its distance (10–250 ms) and side (before / after / both). A ghost before needs the lookahead: it never comes before the hit came in |
| RESEED | a new groove (the random part: jitter, drift, velocity, ghosts); one undo step |
| `reset` | the groove starts again (patch CLOCK `reset`): every playback from the start is the same |

Gates keep their length (the fall moves with its rise). The random numbers
are a hash of the seed, the lane and the hit's number since `reset` (DRIFT:
of the time since reset), not a running generator, so a groove sounds the
same every time; the seed is the module's own (on its `module` line) mixed
with its `data` word 0, which RESEED rewrites and the patch saves. Route
every lane of a groove through one FREE TIME: with LOOKAHEAD above 0,
lanes that skip it are that much earlier.

**Micro-timing in the sequencers.** Right-click a DRUM SEQ cell or a STEP
SEQ step: **Nudge early** / **Nudge late** move it 1/32 of a step (about
4 ms on 16ths at 120 BPM) each time, up to half a step either way; **On the
grid** puts it back. A nudged step shows a small yellow mark from its middle
toward the side it moves (on the STEP SEQ's gate row), and the hover text
gives the amount. The nudge is saved in the patch (1/256 of a step) and
kept by every other edit of the step; DRUM SEQ's **Clear track** clears it
too. It adds to the swing. A late step waits; an early one plays where the
next clock edge is due (the last edge plus the step period), so it needs a
steady clock: the first step after a start, or a step a reset or tempo
change cuts short, plays on its edge instead. STEP SEQ moves the whole step
(gate, trig, pitch, ratchets).

**PADS FREE.** With RECORD and **FREE** on, a hit goes to the nearest step
with its real distance from it kept as that step's nudge (to 1/256 of a
step), so the take plays back with the timing it was played with. FREE
overrides QUANTIZE; off, recording works as before. The status line says
how far off the grid a FREE hit was. (Right after the clock starts, before
it has measured a step, a hit records on the grid.)

## PADS

**PADS** is a 4 x 4 grid of finger drum pads (`midi/pads.h`, UI logic in
`rack/pads.h`). Pads are numbered 1-16 from the bottom-left, left to right
then up, and the numeric keypad plays them in its own shape:

| keypad | pads |
|---|---|
| `7 8 9 -` | 13 14 15 16 |
| `4 5 6 +` | 9 10 11 12 |
| `1 2 3 Enter` | 5 6 7 8 |
| `0 . / *` | 1 2 3 4 |

- **Hitting.** Click a pad: higher on the pad = harder (127 at the top, 38
  at the bottom). Keypad keys hit at the `KEY VEL` knob's velocity; hold
  Ctrl for an accent (127). Ctrl, not Shift: with NumLock on, Windows turns
  Shift + keypad into the navigation keys and sends a false Shift release.
  The keypad works with NumLock on or off, and plays the first PADS module in
  the patch. The keypad's + and - no longer zoom (Ctrl+= / Ctrl+- still do).
- **MIDI.** Each pad has a note (General MIDI drums by default: 36 kick,
  38 snare, 42 / 46 hats, 39 clap ...) on `CHANNEL` (default 10; 0 = any).
  A pad's note is claimed: the synth's MIDI-CV doesn't also play it. Right-
  click a pad, **MIDI learn**, then play a note on any channel: the pad
  takes it, and `CHANNEL` moves to that channel unless it is 0 (undoable;
  Esc or the menu item again cancels). **Default note** puts it back.
- **Outputs.** Pads 1-8 each have a `trig` (2 ms, 10 V) and an `acc`
  output (velocity / 127 x 10 V, held until the next hit) that patch
  straight into KICK / SNARE / HAT `trig` and `accent`.
- **Note repeat.** Patch `clock` (the CLOCK's 16th) and `reset`, and turn
  `REPEAT` to 1/8, 1/16, 1/32 or a triplet: a held pad (mouse, key or MIDI
  note) hits again on every point of that grid, counted from the reset, so
  it stays on the beat. No clock running: no repeats.
- **Live record.** With `RECORD` on, every hit is written into the current
  pattern of the first DRUM SEQ (the one its `PATTERN` knob shows), on the
  track the pad records into: pads 1-6 into tracks 1-6 by default; right-
  click any pad (all 16) for **Record into: DRUM SEQ track 1-6** or none.
  `QUANTIZE` on: the nearest step (swing-aware, the way DRUM SEQ plays it);
  off: the step that is playing. A hit at velocity 110 or more is an accent.
  A hit just before its step is already heard, so DRUM SEQ skips that step
  once rather than playing it twice. A whole pass, from switching `RECORD`
  on to switching it off, is one undo step (Ctrl+Z takes the take out);
  another edit in the middle of a pass starts a new step after it. No clock cable needed: with PADS clocked from the same output as
  the DRUM SEQ a hit is placed to the sample; otherwise (no cable, or another
  CLOCK) it goes where the DRUM SEQ is when the screen next updates (within a
  frame). A hit that can't be recorded says why on the status line (the pad
  records into no track, no DRUM SEQ, the DRUM SEQ isn't running). Note
  repeat does need the `clock` cable. **FREE** (milestone 9) records off
  the grid instead: see [FREE TIME and micro-timing](#free-time-and-micro-timing-milestone-9).
- **Faces.** Each pad shows its key, what it is patched to (`KICK`,
  `HAT open +1` = and one more cable, or for a pad without a cable the DRUM
  SEQ track and what that plays: `T3 HAT closed`), its note, and its track.
  Pads light on a hit (brighter = harder, accents in amber); a pad waiting
  for MIDI learn glows blue.

## GAMEPAD

**GAMEPAD** (`midi/gamepad.h`, in the INSTRUMENTS category) turns a game
controller (a PS4 controller over USB or Bluetooth, or any controller
Windows sees as a gamepad) into an instrument.

- **Which controller.** The strip at the top of the panel shows it; click it
  for the picker: *Auto* (the first connected) or one by name. The choice is
  remembered on this computer (a `gamepad` line in the settings file, next
  to the MIDI device). Hot-plug safe, like the MIDI device: unplug it and the
  panel says `not connected`, every held button is released (no stuck
  notes) and the sticks centre; plug it back in (any USB port, or Bluetooth)
  and it is picked up again on the next frame. Buttons already held when it
  comes back are not hits.
- **Buttons → triggers.** Triangle, circle, square, cross and the d-pad each
  have a trigger jack (`tri`, `cir`, `sqr`, `x`, `up`, `dn`, `lt`, `rt`: a
  2 ms 10 V pulse per press, never two for one press) and an accent jack
  (`tri.a` ... : velocity as 0–10 V, held until the next hit). Velocity is
  the `KEY VEL` knob; holding **R2 past halfway** makes a hit accented (127,
  10 V; the red mark on the R2 bar is the threshold).
- **Sticks → CV.** `lx ly rx ry`: bipolar, up and right positive. Per stick:
  `DEAD` (a round deadzone; outside it the travel is rescaled, so there is
  no jump at its edge), `SLEW` (smoothing, 2 ms – 1 s), `RANGE` (0–5 V at
  full throw), `INV` (X, Y or both) and `QUANT` (X, Y or both to whole
  semitones, 1 V/oct, with hysteresis so a resting stick doesn't flicker
  between two notes). Point a quantized stick into a VCO's pitch to play
  melodies with it.
- **L2 / R2 → CV.** `l2`, `r2`: 0–10 V, pressure / expression (lightly
  smoothed, 5 ms).
- **OPTIONS / SHARE.** OPTIONS starts and stops the transport (every
  CLOCK's `RUN`), SHARE arms and disarms PADS `RECORD` — one toggle per
  press, each an undo step, each with its own switch on the panel to turn it
  off. **L1 is not used for anything.**
- **TO PADS.** With it on, the 8 buttons also play the PADS module's pads
  1–8 (cross 1, circle 2, square 3, triangle 4, d-pad down 5, right 6,
  left 7, up 8; at PADS's `KEY VEL`, R2 = accent), so you can finger-drum and
  live-record into DRUM SEQ from the controller; holding a button
  note-repeats like holding a pad.
- **Panel.** The stick positions as they leave the jacks (after deadzone,
  invert, range; the deadzone as a ring), the L2 / R2 levels and a light for
  every button.

**Timing.** The app reads the controller once a frame, timestamps every
press with that frame's time and puts it on the audio thread the way MIDI
is: through its own inbox queue, placed on its sample exactly one audio
period later, so presses keep their spacing as they were read. What is not
exact is the reading itself: a press waits for the next frame to be seen.
Measured on this laptop (smoke run, 512 frames, 60 fps): frames 16.8 ms
apart on average, 20.4 ms p99, 24.4 ms worst (39 ms in another run): a
press is seen 8.4 ms after it happens on average, 16.7 ms p99, 23 ms worst —
**about 17 ms of press-to-sound jitter normally, more on a slow frame** (plus
a fixed one audio period, 10 ms here). That is above the 4 ms where fast
finger drumming starts to feel loose; the cure is reading the controller on
its own fast thread (see ROADMAP). A tap shorter than one frame (~17 ms)
can be missed between two frames.

## Instruments: PLAY and EPIANO

An *instrument* is a module the keyboard plays: **SYNTH** (MIDI-CV, the
synth voice it drives) and **EPIANO** so far. The top bar's `PLAY` chooses
which one gets the notes, from the computer keys, the on-screen piano and
MIDI. Switching lets go of what the old instrument was playing at the next
block (the synth's gate drops, the piano's notes are damped and its pedal
released: no stuck notes, no clicks). Right-click `<` or `>` for MIDI learn:
a button (CC going above 63) then steps PLAY. `PLAY` and its MIDI mappings
are saved in the patch (`play EPIANO`, `map 1 20 play "NEXT"`); an older
patch plays SYNTH. A new instrument module joins the list on its own (its
class names itself an instrument; `dsp/module.h`).

Each instrument has `LISTEN`: **PLAY** (the default) = notes only while
PLAY selects it; **OWN** = always, on its own `CHANNEL`, whatever PLAY says
- for layers (two instruments on one channel) and splits (one each on two
channels). MIDI-CV's `CHANNEL` (default 1) keeps working as before in PLAY
mode; EPIANO's defaults to 0 = any.

**EPIANO** is a physically modeled electric piano: no samples, 12 voices,
stereo out (`l`, `r`). Two models behind the same knobs (`MODEL` switch):

- **REED**: warm, thick and percussive. A felt-struck steel reed (a
  cantilever: its fundamental loses part of its energy at once, a short
  metallic tick at x6.27) in an electrostatic pickup comb. The pickup's
  response is symmetric and saturating, so a hard hit squares the
  waveform off: an odd-harmonic **bark**. Softer hits keep a reedy edge, and
  the 1 / gap offset adds warmth (2nd harmonic). The preamp and speaker add
  a midrange bump (700 Hz) and a top that opens with velocity, so the sustain
  goes dark as the note dies. Shorter decay than TINE.
- **TINE**: bell-like and round. A tine on a tone bar: a clear high **ping**
  (the tine's own modes at x6.27 and x17.55, struck by its hard tip, so it
  is there even when played softly) over a nearly pure, long sustain (the
  bar holds its energy: two-stage decay). The electromagnetic pickup reads
  the change of a saturating flux, clean when soft; played hard the swing
  runs into the saturation and the tone **growls** (that drive rises with
  velocity squared). A scooped midrange (−10 dB at 550 Hz) keeps it glassy.

The two are voiced to differ by ear and are tested for it (see
`tests/test_epiano.c`). The same notes on each, loudness-matched: the
spectra differ by 11 dB on average (third-octave bands relative to the
pitch, attack and sustain), and at least 3.6 dB on every note tested. The
models' levels stay within 2.3 dB of each other.

| Knob | What it does |
|---|---|
| MODEL | REED / TINE: the panel header shows which (a new note uses the model; ringing notes keep theirs) |
| TONE | lowpass, 900 Hz – 18 kHz |
| DRIVE | how hard the pickup is driven: REED's bark, TINE's growl |
| DECAY | ring time, x0.25 – x2 (low notes ring longest) |
| HAMMER | soft – hard hammer: how much of the upper partials a hit excites |
| SPREAD | per-key tuning spread, up to ±12 cents (fixed per key, like a real instrument) |
| TREM RATE / TREM DEPTH | tremolo: REED level, TINE auto-pan (equal power) |
| LEVEL | output level |
| CHANNEL / LISTEN | see above |
| BEND | pitch bend range, 0 – 12 semitones (default ±2) |
| MOD DEST | what the mod wheel (CC 1) adds to: TREM DEPTH (default), DRIVE, TONE or VIBRATO (±½ semitone at full wheel, at TREM RATE). The panel shows the choice |

Velocity shortens the hammer's contact (brighter: more upper partials),
louder attack noise and a bigger swing at the pickup (more bark / growl).
**Bend and the wheel.** Pitch bend bends every sounding voice (and the
next ones) by up to ±`BEND` semitones. It glides between MIDI's steps
(5 ms), and each voice is retuned every 8 samples with its waveform
carrying on, so there's no zipper and no click. TINE's level stays the
same bent up or down. The mod wheel glides too (10 ms) and adds on top of
its destination's knob, up to the knob's top: TREM DEPTH 0.3 with the wheel
at 0.4 plays like TREM DEPTH 0.7. Both follow `CHANNEL` (PLAY or OWN). When
PLAY switches away from an instrument, its bend and wheel glide back to
rest along with its notes (SYNTH too), so nothing is left bent. CC 121
(reset all controllers) does the same, and lifts the pedal.

The sustain pedal is CC 64; CC 123 lets go of the keys (the pedal still
holds them), CC 120 damps everything. A 13th note steals a voice (a
released one, the quietest, else the oldest), which fades out over 5 ms
while the new note starts at once; a repeated key restrikes the same way.
The voices run at 2x the sample rate, so the pickups' nonlinearity is
oversampled, and are brought back down with the half-band decimator; then
TONE, a 2-stage DC blocker, tremolo and LEVEL. 12 voices take about 4% of
one core here.

## Tuning and free pitch (milestone 8)

**The global tuning.** The top bar's TUNING button shows the current
tuning's name (purple when it isn't standard 12-TET at A = 440); click it
for the menu:

| Setting | What it does |
|---|---|
| the list | 12-TET, then every `scales/*.scl` (wheel scrolls); the period is shown when it isn't the octave |
| A4 = | concert pitch, 380–500 Hz (`-` / `+` 1 Hz, Shift 0.1 Hz; `432` and `440` buttons) |
| ROOT | the key of degree 0 (C … B). It sits at its 12-TET pitch at that A; a 12-TET ROOT changes nothing you hear |
| KEY MAPPING | none (every key the next note of the scale) or a `scales/*.kbm` mapping |
| ADAPTIVE JI | held chords glide to pure intervals (below) |

It is saved in the patch (two lines, only when it isn't the standard) and
a patch without them loads in 12-TET at A = 440, so every older patch
plays exactly as before. It applies to everything that turns notes into
pitch: MIDI-CV (mono and every poly voice; notes held while you change it
follow at once), EPIANO, STEP SEQ (step pitches are keys of the tuning),
QUANTIZER (below), the computer keys and the on-screen piano, which shows
each key's scale degree (0 in purple) and marks keys the mapping leaves
unplayed with an `x`. PADS sends triggers, not pitch, so it has nothing
to retune. Keys the tuning leaves unmapped play nothing.

**Scale files.** Standard Scala files from `scales/`: `.scl` (a
description, the note count, then each degree as cents `701.955` or a ratio
`3/2`, the last one the period; up to 32 notes, any period: Bohlen-Pierce
repeats at 3/1) and `.kbm` (size, first and last key, the middle key that
plays degree 0, the reference key and its frequency, the degree a pattern
repeat moves by, then the pattern: a degree or `x` for unplayed). `!`
lines are comments. A mapping's reference frequency is scaled by A4 / 440.
Included: 12-TET, just major (5-limit), Pythagorean, quarter-comma
meantone, 19-, 22-, 24- (quarter tones) and 31-EDO, Bohlen-Pierce (just
and equal), slendro-style, harmonics 8–16, Werckmeister III, a just
chromatic scale, the instrument-lab originals (Nine, Seven-Sixth, Wide
Eleven, Bell), blues, dorian; `white-keys-7.kbm` puts a 7-note scale on
the white keys. Bad files are left out of the list (the parser reports the
line and why).

**TUNING module.** The same settings on a panel (scale and mapping
choosers, A, ROOT, JI). Patch its `tuning` output into an instrument's
`tuning` input (MIDI-CV, EPIANO, STEP SEQ, QUANTIZER, FREE PITCH, PITCH
READOUT) and that instrument uses it instead of the global tuning: two
keyboards in two tunings, say. The cable carries no signal.

**Adaptive just intonation.** With JI on, the notes a poly MIDI-CV or
EPIANO holds are retuned toward 5-limit pure intervals (5/4 thirds, 3/2
fifths, 6/5, 9/5 …, within 25 cents of the tuning's note), measured from
the held note that makes the simplest ratios; the corrections average to
zero, so the chord doesn't drift. Held notes glide to their new place over
about 60 ms, so a note added to a chord never makes the others jump; a new
note starts at its JI place. Intervals far from every pure ratio are left
alone. Off, nothing is added (bit for bit the plain tuning).

**MIDI-CV BEND** goes up to ±48 semitones for big continuous slides
(EPIANO's stays 0–12).

**FREE PITCH** — unquantized pitch, 1 V/oct out:

| Control | What it does |
|---|---|
| PITCH, FINE | ±48 semitones, ±100 cents (0 V = C4) |
| `cv` | added, 1 V/oct |
| `mod` + MOD AMT | a 0–10 V wheel (MIDI-CV `mod`): semitones at full |
| `x`, `y` + X AMT, Y AMT | GAMEPAD stick CVs (±5 V): semitones at full deflection |
| SNAP | 0% fully free … 100% on the nearest note of the tuning; in between, that far toward it |
| GLIDE, CURVE | portamento time (0–5 s) and its shape: linear (constant rate, there in exactly GLIDE) to exponential (95% of the way in GLIDE) |

Knob moves are smoothed per sample, so a turn is a slide, not steps.

**PITCH READOUT** — a tuner: the incoming pitch as a note name and cents
(12-TET at the tuning's A), a needle, Hz, A, and its scale degree in the
current tuning with the cents off it.

MPE (per-note bend) is for later; each voice already carries its own pitch
offset for it.

## MIDI

Pick an input with the MIDI button in the top bar (click a port, then
CONNECT, or click it twice). RESCAN lists newly plugged devices.

MIDI enters the patch through **MIDI modules**; what each note or CC does
is then a matter of cables, like any other signal:

| Module | Outputs | MIDI it uses |
|---|---|---|
| **MIDI-CV** (the KEYBOARD panel) | `pitch` (1 V/oct + bend), `gate`, `retrig` (pulse on each new note), `vel` (0–10 V), `mod` (wheel, 0–10 V), `bend` (±5 V) | notes, pitch bend (± `BEND` semitones), CC 1, CC 120/121/123 on its `CHANNEL` (0 = omni; default 1), while PLAY is SYNTH (or `LISTEN` OWN); bend and the wheel return to rest when PLAY switches away |
| **EPIANO** | `l`, `r` (audio) | notes, pitch bend (± `BEND` semitones), CC 1 (to `MOD DEST`), CC 64 / 120 / 121 / 123 on its `CHANNEL` (0 = any, the default), while PLAY is EPIANO (or `LISTEN` OWN). See [Instruments](#instruments-play-and-epiano) |
| **MIDI-TRIG** (KICK NOTE) | `trig` (2 ms pulse), `accent` (velocity, 0–10 V) | its `NOTE` (default 36) on its `CHANNEL` (default 10). It *claims* that note: other MIDI modules don't see it. Its `trig` / `accent` inputs are passed through, so the clock and the note can share one kick |
| **PADS** | `trig1-8` (2 ms pulse), `acc1-8` (velocity, 0–10 V) | each of its 16 pads has a note (GM drums by default) on its `CHANNEL` (default 10, 0 = any), claimed like MIDI-TRIG's; right-click a pad to MIDI learn it. See [PADS](#pads) |
| **CLOCK** | `clock` (quarter notes), `16th` (16th notes, for the sequencers), `reset` (pulse on start), `run` (10 V while running), `accent` (downbeat CV) | with `MIDI SYNC` on: Clock, Start, Stop, Continue. Tempo from the clock, beats locked to every 24th tick; with no clock for 0.5 s it returns to its own `RUN` / `BPM` |

The default patch is driven by its sequencers and has no MIDI-CV; add one
(and cable it to the VCO) to play the synth from a keyboard. In the
milestone 1–3 patch (`fw_classic_patch_text` in `engine/patch_file.c`, the
one most engine tests play) MIDI-CV drives the VCO, the envelopes, the
VCF's keytracking and mod input (full wheel = +3 octaves through `MOD AMT`)
and the VCA's velocity input (`VEL AMT`, square law); MIDI-TRIG and the
CLOCK both drive the kick. Any CC also moves the knobs that learned it (a learned
CC goes only to its knobs).

Channels, the kick note and the clock source are knobs and switches on the
MIDI-CV, MIDI-TRIG and CLOCK panels. The computer keys and the piano send on
the first MIDI-CV's channel (channel 1 when it is omni); a KICK panel's pad
sends the note of the MIDI-TRIG that feeds its `trig` input (else the first
MIDI-TRIG's note), so hitting it is the same as a MIDI kick.

**MIDI learn:** right-click a knob → *MIDI learn* → move a controller. The
knob shows `CC74` (or whichever) from then on. Right-click it again →
*Clear CC…* to forget it. One controller can drive several knobs. Mappings
are keyed by module id + param, so they belong to the patch and are saved
in it (`map 1 74 7 "CUTOFF"`).

**Settings file:** the MIDI device is saved as plain text to
`%APPDATA%\Fernwire\fernwire-midi.txt` (`~/.config/fernwire/` elsewhere),
the same for every copy of the exe, and reconnected at start. (Until this
fix it lived next to the exe, so each build folder remembered its own
device; on the first start the old file is read, from the exe's folder
or the one above it, and moved over.) Everything else (channels, kick note, clock source,
mappings) is part of the patch.

**Timing:** the computer keys, the on-screen piano and the pad send MIDI
messages into the same timestamped queue as the MIDI device. Every event is
played exactly one audio period later (5–10 ms) at its exact sample in the
block, so the timing between events is kept, whatever the block size.

### Testing without a MIDI keyboard

1. **The built-in test player.** The last port in the list is always
   *Fernwire test player (built-in)*. Connect it: it streams a 4-bar loop at
   118 BPM as raw MIDI bytes through the same parser a device uses: clock
   and Start (the kick locks to it, the MIDI picker shows `clock: 118.0 bpm`),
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
   Another fake device (`tests/test_midi_conn.c`) is plugged, unplugged,
   renumbered and held "by another program" to test connecting,
   reconnecting and that the label always tells the real state.

## The patch

A patch is a graph: modules with stable ids, and cables from any output to
any input. The default patch (`patches/default.fwp`, and built into the exe):

```
CLOCK.16th / reset ──► DRUMS (DRUM SEQ).clock / reset, BASS SEQ (STEP SEQ).clock / reset
DRUMS.trig1/acc1 ──► KICK ──────────────────────────────────► MIX.kick
DRUMS.trig2/acc2 ──► SNARE ─────────► DRUM MIX (MIXER).in1 ─┐
DRUMS.trig3/acc3 ──► HAT.closed ┐                            │
DRUMS.trig4 ──────► HAT.open    ┴──► DRUM MIX.in2            ├─► MIX.synth
BASS SEQ.pitch ──► QUANTIZER ──► VCO.pitch, VCF.pitch        │
VCO.saw ──► VCF ──► VCA ─────────────► DRUM MIX.in3 ─────────┘
BASS SEQ.gate/trig ──► FILTER ENV ──► VCF.cv; AMP ENV ──► VCA.cv; BASS SEQ.accent ──► VCA.vel
MIX ──► OUTPUT (L, normalled to R)
```

**Keys and drums** (`patches/keys-and-drums.fwp`, also built in): the
default beat with the bass voice played by a MIDI keyboard. The drums run
from the drum sequencer as above; the bass sequencer and quantizer stay in
the rack (clocked) but are not patched to the voice:

```
MIDI-CV.pitch ──► VCO.pitch, VCF.pitch
MIDI-CV.gate ──► FILTER ENV.gate, AMP ENV.gate;  MIDI-CV.retrig ──► FILTER ENV.trig, AMP ENV.trig
MIDI-CV.vel ──► VCA.vel
MIX ──► MIXER.in2 ──► OUTPUT (L, normalled to R)
```

Its CLOCK is saved stopped with MIDI SYNC on: press RUN (or send MIDI
Start) for the drums.

**Normalling.** An input without a cable reads its port's default: 0 V for
most, 10 V for VCA `vel` and KICK `accent` (full level), and OUTPUT `R`
follows `L`.

### Patch files (`.fwp`)

Plain text, one item per line, `#` starts a comment:

```
fernwire-patch 3
module 7 VCF 30 0 "VCF"                    # id, type, x (HP column), y (rack row), label [seed=0x..]
param 7 "CUTOFF" 400                       # value in the param's units
cable 1 pitch 7 pitch                      # from id, output -> to id, input
map 1 74 7 "CUTOFF"                        # MIDI channel, CC -> id, param (MIDI learn)
map 1 20 play "NEXT"                       # ... or the PLAY buttons (NEXT / PREV)
play EPIANO                                # what the keyboard plays (SYNTH if missing)
data 9 0 00011111 00001010 ...             # id, first word, then up to 8 hex words
tuning 432 0 1                             # the global tuning: A4 Hz, ROOT (0 = C), adaptive JI
tuning_data 0 0000000C ...                 # ... its scale and mapping, as words (like a TUNING module's data)
```

The `tuning` lines are written only when the tuning isn't the standard;
without them a patch loads in 12-TET at A = 440.

`data` lines hold a module's own state beyond its knobs: a sequencer's
steps and patterns, a quantizer's scale. A word's meaning is in the
module's header: STEP SEQ (`dsp/step_seq.h`) has one word per step,
pattern p step i at p × 16 + i (pitch + 64 in bits 0–6, gate 7, accent 8,
slide 9, ratchet − 1 in 10–11, probability % in 12–18, the nudge in 19–26:
signed, 1/256 of a step); DRUM SEQ
(`dsp/drum_seq.h`) has one word per pattern and track at p × 6 + k (bit i =
step i on, bit 16 + i = accented), then 6 track words (length − 1, mute,
probability), then 96 micro-timing words at 30 + (p × 6 + k) × 4 + i / 4
(byte i % 4 = step i's nudge); FREE TIME's word 0 is its groove (RESEED); QUANTIZER (`dsp/scale.h`) stores the scale (note count,
period and degrees in cents as float bits, name). Type names with a space are quoted
(`module 9 "DRUM SEQ" 8 1 "DRUMS"`). Data edits are undoable like knobs
and travel to the audio thread through atomics (a sequence lock keeps a
multi-word scale consistent).

Loading is forgiving: modules are read first, so lines may come in any
order; an unknown type, a bad number, a cable to a missing module or port,
an unknown param, a duplicate id or a second cable into one input skips
that line only (the status bar says how many and why). Values are clamped
to the param's range, and missing params keep their defaults. A file with
nothing recognisable (or a newer major version) is refused and the current
patch keeps playing. Saving writes a temporary file and renames it, so a
crash can't leave half a patch.

Loading while playing crossfades from the old patch to the new one over
5 ms; held notes and a running clock carry over to the new patch's MIDI-CV
and CLOCK.

**Versions.** Version 2 (4b) stores rack positions as HP column and row.
Version-1 files (4a) stored pixel positions of the temporary UI: they still
load, and their modules are laid out in rows in file order. After any load,
overlapping or off-grid positions are fixed (snapped, then pushed right).
Version 3 (6a) adds the ANALOG knobs: a file older than version 3 loads
with every ANALOG at 0 (the sound it was saved with), and the seeds the
part tolerances come from are saved on the module lines.

## Architecture

```
src/dsp       all sound code: plain C17, no raylib, no allocation, no locks
src/midi      MIDI parser, timestamped inbox, router, learn table, MIDI modules: same rules as dsp
src/io        WAV writer + recorder, MIDI settings text file
src/engine    module registry, patch graph, plan hand-off, patch files, render callback; the only
              code (besides the UI) that allocates
src/rack      rack UI logic without raylib: view/zoom, hit-testing, layout, cable drags, undo,
              browser search (tested in tests/test_rack_ui.c)
src/platform  miniaudio audio device, WinMM MIDI input, monotonic clock
src/app       raylib window, rack drawing and input, top bar, piano: the only code that sees raylib
tests         unit tests for every module, linked without raylib or miniaudio
```

- **Module interface** (`dsp/module.h`): every module is a static
  `FwModuleClass` (name, input/output port descriptors, param descriptors,
  `reset`, `process`, optional `midi` and `carry`) plus a struct that
  begins with an `FwModule`. Inputs point at another module's output buffer,
  or at the port's normal value when unpatched. Signals are volts: 1 V/oct pitch (0 V = C4), 0/10 V gates, ±5 V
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
- **Patch engine** (`src/engine`): see [below](#the-patch-engine).
- **Sound quality**: PolyBLEP saw/pulse, PolyBLAMP triangle, a TPT
  (zero-delay-feedback) state-variable filter recomputed every sample, RC-style
  exponential envelopes, slow analog drift on the VCO, a 2x oversampled
  soft limiter (127-tap Kaiser half-band, polyphase), a DC blocker, TPDF
  dither to 24 bits, and FTZ/DAZ on the audio thread. Per-sample math uses
  inline `exp2`/`sin`/`tan`/`tanh` that are tested against libm to within
  a few ulp. MinGW's libm versions are several times slower.
- **Rack UI** (`src/rack` + `app/rack_ui.c`): see [below](#the-rack-ui-internals).
- `make test` also runs `check-dsp`, which fails the build if `src/dsp` or
  `src/midi` references raylib/miniaudio/windows.h or calls
  malloc/free/mutex functions, or if `src/engine` or `src/rack` references
  raylib.

## The patch engine

**Registry** (`engine/registry.c`): one table of module types: name,
create/destroy, a category, a colour, a default label and a one-line
description (for 4b's module browser); ports and params come from the
module's class. All 12 modules are registered: MIDI-CV, MIDI-TRIG, CLOCK,
VCO, NOISE, MIXER, ADSR, VCF, VCA, KICK, MIX, OUTPUT.

**Graph** (`engine/graph.c`): the UI thread's model of the patch: nodes
(id, type, label, x/y, seed, the module) and cables. An output can feed any
number of inputs; an input takes one cable (connecting a new one replaces
it). Cables carry a channel count, always 1 for now: polyphonic cables (up
to 16 channels, `FW_MAX_CHANNELS`) are milestone 7.

**Execution order.** Each edit compiles a *plan*: the modules in
topological order (Kahn's algorithm, ties broken by insertion order, so the
order is stable). A feedback loop has no topological order; then the
compiler picks, from a loop that nothing else feeds, the module with the
fewest inputs still unplaced, and the cables that point backwards in the
final order become *feedback cables*. Modules downstream of a loop are
still placed after it (no extra delay for them).

**Sub-blocks and feedback: the trade-off.** Each audio callback runs in
sub-blocks of 32 samples (`FW_SUB_BLOCK_DEFAULT`). A feedback cable reads
what its source wrote one sub-block earlier, so every loop has exactly 32
samples of delay (0.67 ms at 48 kHz); all other cables have none. Smaller
sub-blocks make loops tighter (FM feedback, filter self-patching, Karplus-
style delays need short loops) but cost more per-call overhead; larger ones
are cheaper but turn loops into audible echoes and comb filters. 32 is the
middle: under a millisecond, and the measured overhead against 64 is
1–2% of one core with 30 modules (table below). Sub-block size is an
atomic (`engine.sub_block`, 1..64), so it can become a setting later.

CPU, 30 modules (the default patch plus four more voices of VCO, VCF,
ADSR and VCA, and a mixer for them; a held note, the clock running the
kick), share of one core's real time at 48 kHz on this laptop (`make test`,
`test_graph_cpu`):

| Buffer | sub-block 16 | **32** | 64 |
|---|---|---|---|
| 64 | 18.2% | **14.0%** | 12.3% |
| 128 | 14.5% | **12.9%** | 12.8% |
| 256 | 14.6% | **13.6%** | 12.1% |
| 512 | 13.6% | **12.5%** | 11.7% |
| 1024 | 15.2% | **16.4%** | 12.1% |

(Run-to-run noise is about ±2%.)

**Thread safety.** The UI thread owns the graph: it adds, removes, connects
and loads, and after each edit publishes a fully built plan (buffers,
bindings, MIDI targets, all allocated on the UI thread) with one atomic
exchange. The audio thread takes it at the start of a callback and
publishes which plan it is using; it never allocates, frees or locks. Old
plans and removed modules go back to the UI thread, which frees them in
`fw_engine_pump()` once the audio thread has moved past them. Removing a
module is two-phase: its cables are faded out first, and only after the
audio thread has run the fade is the module taken out of the plan. Every
allocation goes through `fw_alloc` / `fw_free`, which count calls made on
the audio thread: the tests check that the count stays 0 while a second
thread renders through hundreds of random live edits and patch loads.

**No clicks.** Connecting or disconnecting a cable crossfades that input
between the old and new source (raised cosine, 5 ms). Loading a patch
crossfades the whole output from the old plan to the new one over 5 ms.

**Null test.** The default patch through the graph is compared with the
milestone-3 hard-wired patch (reference: `tests/data/null_ref_m3.f32`, 1.25 s
of notes, bend, mod wheel, kick hits). With 64-sample sub-blocks it is
**bit-identical**. With the default 32 the largest difference is 3.5e-5
(-113 dB below the signal), and 2.1e-5 at 16. That comes only from the VCO's
analog drift being evaluated once per (sub-)block: with drift at 0 all three
sizes are bit-identical. The test allows 1e-4. The reference was made by
`tools/make_null_ref_m3.c`, built against commit 5e88ca3 (see its header).

## The rack UI internals

**Panels** are data: every registry entry points at an `FwPanelLayout`
(`engine/panels.c`): width in HP, and widgets (knob, small knob, switch,
input, output, light, label, meter, pad) at positions in panel pixels, each
bound to a param or port index; lights read a function of the module (gate,
trigger and beat counters, kick hits). A type without a layout gets a
generated one. `src/rack` does all the geometry on these without raylib:
world ↔ screen at any zoom, hit-testing (closest control wins, jacks
slightly preferred, never smaller than 6 screen pixels), the no-overlap
layout, the cable drag state machine, undo / redo and browser search.

**Undo** records actions, not snapshots of the whole patch: a module
added or removed (with its params, cables and MIDI mappings), a cable
change on one input, a param change, a move. Undoing a delete brings the
module back under its old id when it is free (else a fresh id, which later
steps are remapped to).

**Drawing.** Each panel's static art (background, labels, knob bodies,
jack sockets, output boxes) is drawn once into a texture at 2x the screen
resolution and re-drawn only when the zoom changes; textures of panels off
screen are dropped on a zoom change. Every frame draws the textures and
then only what moves: knob value arcs and pointers, switch states, lights,
meters, the pad flash, selection. All cables go into one more texture
(shadows, cables, plugs, 2x supersampled), re-drawn only when the patch,
the view, the hover or the opacity changes; a cable being dragged is drawn
live on top. The moving parts are emitted as triangles into one large
multi-buffered batch (`app/fastdraw.c`): raylib's own circle and ring
calls alternate quads and triangles (a new draw call each time) and use a
fixed segment count, and here every flush otherwise waited for the GPU.
There is no MSAA (it cost ~4 ms of GPU time per frame here); the
supersampled textures keep edges smooth.

Frame times on this laptop (AMD Radeon R5 integrated graphics, other apps
running; `FERNWIRE_SMOKE_MODULES=n`: the default patch, minus modules for
10, plus voices of VCO / VCF / ADSR / VCA with a mixer per four voices;
packed in rows and fitted to the window; 300 frames at the 60 fps cap with a
note held and the clock running). *UI work* is the CPU time from the start
of the frame until the frame is handed to the GPU:

| Modules | Cables | Zoom | Frame avg | p99 | worst | UI work avg | p99 |
|---|---|---|---|---|---|---|---|
| 10 | 18 | 100% | 16.75 ms | 18.6 ms | 19.8 ms | 2.6 ms | 5.2 ms |
| 30 | 51 | 54% | 16.86 ms | 20.6 ms | 28.1 ms | 3.5 ms | 7.3 ms |
| 60 | 100 | 27% | 16.79 ms | 18.8 ms | 23.2 ms | 4.2 ms | 9.3 ms |

Before the cable layer, the batch and dropping MSAA, the same 30-module
patch ran at 42 ms per frame (24 fps). Panning and zooming re-draw the cable
layer every frame (about 5 ms more for 50 cables), and a zoom change
re-renders the visible panels once.

## Files

| File | What it does |
|---|---|
| `VISION.md` | Product vision and priorities |
| `ROADMAP.md` | Milestones 1–14 and future work |
| `README.md` | This file: build, play, architecture, file list |
| `Makefile` | Builds the app and tests; enforces the dsp rules (`check-dsp`) |
| `.gitignore` | Ignores `build/`, `recordings/`, screenshots |
| `src/dsp/dsp_math.h` | Voltage conventions, clamps, fast inline exp2/sin/tan/tanh, gate Schmitt trigger |
| `src/dsp/rng.h` | Deterministic xorshift32 random generator and seed mixing |
| `src/dsp/param.h/.c` | Param descriptors, curves (lin/exp/square/step), atomic UI hand-off, smoothing, value formatting |
| `src/dsp/module.h/.c` | The module interface: ports (with normal values), params, process(), MIDI and carry hooks, the voice-skipping hooks (quiet / deaf, the skip mask); connect/disconnect, normalling, lookup by name |
| `src/dsp/rack.h/.c` | Ordered list of modules processed each block (used by tests) |
| `src/dsp/spsc_ring.h/.c` | Lock-free single-producer/single-consumer ring (ported from instrument-lab) |
| `src/dsp/polyblep.h` | PolyBLEP and PolyBLAMP band-limiting residuals |
| `src/dsp/drift.h/.c` | Smooth random wander for analog drift (ported from instrument-lab) |
| `src/dsp/vco.h/.c` | VCO: saw, pulse+PWM, triangle, sine; 1 V/oct, coarse/fine, expo + through-zero linear FM, hard / soft sync, event-timed BLEP/BLAMP corrections, drift, ANALOG; poly: four voices per SIMD lane group |
| `src/dsp/vcf.h/.c` | VCF: TPT state-variable resonant filter (LP/BP/HP), cutoff CV, keytracking, oversampled DRIVE mode, ANALOG |
| `src/dsp/ladder.h/.c` | LADDER: 4-pole ladder-style lowpass, ZDF with per-stage saturation, oversampled; RES to self-oscillation, DRIVE, BASS, 2/4 poles, CV, keytrack, ANALOG; poly: four voices per SIMD lane group |
| `src/dsp/blep.h/.c` | Band-limited step / ramp residual tables (6-sample Kaiser kernel; the 2-sample polynomial one for ECO) |
| `src/dsp/analog.h/.c` | ANALOG: per-module part tolerances from the seed, wander, per-note variation, the knob curve and headroom |
| `src/dsp/saturator.h/.c` | Oversampled soft saturation with exact bypass at 0 and a click-free fade (VCA, MIXER, CHORUS); four voices per SIMD lane group in poly |
| `src/dsp/simd.h` | 7a: four-float vectors, SSE2 / NEON / plain C back ends, bit-identical to scalar code |
| `src/dsp/simd_math.h` | `fw_exp2f`, `fw_sin2pi` on four lanes, bit for bit the scalar ones (the VCO) |
| `src/dsp/poly_utils.h/.c` | 7a: MERGE, SPLIT, POLY SUM (equal-power placement by pan input or by channel) |
| `src/dsp/quality.h/.c` | Global ECO / HIGH quality: oversampling factor, names, parsing |
| `src/dsp/adsr.h/.c` | ADSR: analog-style exponential envelope with gate + retrigger inputs; says which voices have finished (voice skipping) |
| `src/dsp/vca.h/.c` | VCA: gain knob + CV, linear-to-exponential response blend, ANALOG (gain tolerance, headroom saturation); closed voices cost almost nothing |
| `src/dsp/mixer.h/.c` | 4-input mixer with per-channel and master levels, ANALOG (level tolerances, headroom saturation) |
| `src/dsp/noise.h/.c` | White and pink noise source |
| `src/dsp/oversample.h/.c` | 2x polyphase half-band up/down sampler for nonlinear stages; the 2x / 4x two-stage oversampler of the 6a stages and its latency |
| `src/dsp/output.h/.c` | Output stage: volts → full scale, DC blocker, oversampled soft limiter, peak meters |
| `src/dsp/kick_model.h` | Kick model interface (param snapshot + voice init/trigger/render table) |
| `src/dsp/kick_model_classic.c` | CLASSIC kick model: phase-reset sine body, curved pitch sweep, attack/hold/decay, click + noise transient |
| `src/dsp/kick_models.c` | The 6b kick models (ANALOG BOOM, PUNCH CLICK, FM, RUMBLE) on one shared voice, and the MODEL list |
| `src/dsp/kick.h/.c` | KICK module: trig/accent/pitch inputs, MODEL (per-slot model), voice pool with raised-cosine retrigger fade, RUMBLE's tail network, oversampled DRIVE + COLOUR, DC blocker, WIDTH (stereo tail), lock-free manual hits |
| `src/dsp/shaper.h/.c` | The shared saturation curves (SOFT, HARD, FOLD, TUBE): inline, slope 1 at 0, bounded; used by DRIVE and KICK COLOUR, meant for the multiband module too |
| `src/dsp/drive.h/.c` | DRIVE: stereo oversampled saturation with the shaper curves, tilt TONE, latency-matched MIX, LEVEL |
| `src/dsp/delay.h/.c` | DELAY: tape-style stereo delay, Hermite reads, gliding time, clock sync, saturated + filtered feedback loop (latency-compensated), wow / flutter, ping-pong |
| `src/dsp/chorus.h/.c` | CHORUS: BBD-style stereo chorus (pre/post low-pass, triangle-swept delays, oversampled chip saturation, hiss), SOFT / DEEP |
| `src/dsp/reverb.h/.c` | REVERB: pre-delay, allpass diffusers, 8-line Householder FDN with damping and RT60 gains, PLATE / HALL |
| `src/dsp/clock.h/.c` | CLOCK module: internal BPM or MIDI clock → clock, reset, run and accent outputs |
| `src/dsp/tempo_tracker.h/.c` | Least-squares MIDI clock tempo tracker |
| `src/dsp/mixbus.h/.c` | MIX bus: synth + kick with separate levels |
| `src/dsp/lfo.h/.c` | LFO: six shapes, free rate or clock-synced divisions, phase, bipolar/unipolar, reset, rate CV |
| `src/dsp/clock_div.h/.c` | CLOCK DIV: /2 /3 /4 /8 /16 and x2 x4 from one clock, reset |
| `src/dsp/sample_hold.h/.c` | S&H: sample and hold with noise normalled to the input |
| `src/dsp/scale.h/.c` | Scales: built-ins, data-word encoding, nearest-degree quantizing |
| `src/dsp/quantizer.h/.c` | QUANTIZER: pitch CV to a scale (root, transpose, hysteresis, trig, changed) |
| `src/dsp/seq_transport.h/.c` | Shared sequencer transport: clock / reset edges, step period, bars, pattern change at the bar |
| `src/dsp/step_seq.h/.c` | STEP SEQ: 16 steps of pitch, gate, accent, slide, ratchet, probability; length, direction, 4 patterns; 9: per-step micro-timing |
| `src/dsp/drum_seq.h/.c` | DRUM SEQ: 6 tracks x 16 steps, accents, per-track length / mute / probability, swing, 4 patterns; 9: per-step micro-timing (late waits, early plays at the predicted edge) |
| `src/dsp/free_time.h/.c` | 9: FREE TIME: 8 lanes of nudge / drift / jitter, feel, lookahead (latency), velocity, ghost notes; hashed, seeded randomness, RESEED word, poly lanes |
| `src/dsp/epiano.h/.c` | EPIANO: 12 voices + 4 fading, stealing, sustain, 2x rate and decimation, TONE, DC blocker, tremolo / auto-pan, MIDI |
| `src/dsp/epiano_model.h`, `epiano_models.c` | EPIANO's model system and its two models, REED and TINE (modes, hammer, pickups) |
| `src/dsp/drum_voice.h/.c` | Model system for SNARE and HAT: voice pool with raised-cosine fades (and choke), oversampled drive, DC blocker, manual hits |
| `src/dsp/snare.h/.c` | SNARE module and its v1 model (two-mode body with pitch drop, band-passed noise wires) |
| `src/dsp/hat.h/.c` | HAT module and its v1 model (six PolyBLEP squares + noise, band-pass / high-pass; closed, open, choke) |
| `src/io/scale_file.h/.c` | Scala `.scl` scale and `.kbm` keyboard-mapping parsers (cents and ratios, `x` keys), with line-numbered errors |
| `scales/*.scl`, `scales/*.kbm` | Scale files and keyboard mappings (the TUNING list and the QUANTIZER's scales) |
| `src/dsp/tuning.h/.c` | 8: the tuning table (volts and degree per key, sorted keys, nearest note), the global tuning (seqlock hand-off), the per-module key copy, the data-word encoding, adaptive JI offsets |
| `src/dsp/tuning_mod.h/.c` | 8: TUNING module (scale + mapping words, A, ROOT, JI) and `fw_tuning_of` (an input's tuning: a patched TUNING module or the global one) |
| `src/dsp/free_pitch.h/.c` | 8: FREE PITCH: unquantized pitch, CV / wheel / stick inputs, GLIDE with CURVE, SNAP to the tuning |
| `src/dsp/pitch_readout.h/.c` | 8: PITCH READOUT: smoothed pitch to the UI (note, cents, degree) |
| `src/io/wav_writer.h/.c` | 24-bit PCM WAV writer with TPDF dither |
| `src/io/recorder.h/.c` | Real-time-safe recorder: audio thread → ring → WAV file on the UI thread |
| `src/io/patch_list.h/.c` | The LOAD dialog's sections (patches/, mine/, other subfolders) and where SAVE / SAVE AS write |
| `src/io/midi_settings.h/.c` | This computer's settings as a plain text file: the MIDI device, the quality, the game controller (other lines kept) |
| `src/io/gamepad_input.h/.c` | Game controller reading (UI thread, no OS calls): which controller by name, hot-plug, button edges, OPTIONS / SHARE actions, the untouched-trigger fix, poll timing and the press-delay model |
| `src/io/midi_conn.h/.c` | The MIDI input connection: wanted device by name, real state and label, reconnect polling (ports through a function table; a fake in the tests) |
| `src/midi/midi.h/.c` | MIDI message types, decoding (vel-0 note-on = off, 14-bit bend), constructors, monitor text |
| `src/midi/midi_parser.h/.c` | Byte-stream parser: running status, realtime anywhere, sysex skipped, Windows packed messages |
| `src/midi/midi_inbox.h/.c` | Timestamped per-source SPSC queues; places events on their sample in the block (smoothed block clock) |
| `src/midi/midi_learn.h/.c` | Lock-free CC → (module id, param) table, learn capture |
| `src/midi/midi_router.h/.c` | Sends MIDI to the patch's MIDI modules (note claiming, clock), learned CCs to knobs; monitor ring |
| `src/midi/midi_cv.h/.c` | MIDI-CV module: pitch, gate, retrig, velocity, mod wheel, bend; channel, last-note priority, glide; 7a: CHANNELS 1-16, ALLOC rotate / reuse / lowest, click-free stealing, UNISON (DETUNE, SPREAD, pan output), sustain pedal |
| `src/midi/midi_trig.h/.c` | MIDI-TRIG module: one note + channel → trigger and accent, with trig/accent thru |
| `src/midi/gamepad.h/.c` | GAMEPAD module: button events (status 0xF4, through the inbox like MIDI) → trig + accent, stick shaping (deadzone, invert, range, slew, semitone quantize with hysteresis), L2 / R2 CV, the PADS mapping |
| `src/midi/pads.h/.c` | PADS module: 16 pads hit from the UI (atomics) or MIDI notes, trig + accent jacks for pads 1-8, note repeat on the clock, MIDI learn, a hit log for live record |
| `src/midi/midi_demo.h/.c` | The built-in test player's 4-bar MIDI loop as raw bytes |
| `src/engine/alloc.h/.c` | Counting allocator: flags any allocation made on the audio thread |
| `src/engine/registry.h/.c` | Module type registry: create/destroy, category, colour, default label, description |
| `src/engine/graph.h/.c` | Patch graph (modules, cables), topological sort with feedback, plan compile and lock-free hand-off, two-phase removal, garbage return |
| `src/engine/engine.h/.c` | Render callback: plan adoption with load crossfade, sub-blocks, cable crossfades, feedback history, MIDI events at their sample, voice skipping, recorder |
| `src/engine/patch_file.h/.c` | `.fwp` patch text format (version 3: rack positions, ANALOG): save (atomic rename), tolerant load, the built-in patches (default, keys and drums, sync lead, poly pad, unison lead) |
| `src/engine/panel.h`, `src/engine/panels.c` | Panel layout data (HP width, knobs, jacks, lights, labels, meter, pads, step grids, scale box) for every module, referenced from the registry |
| `src/rack/theme.h/.c` | 10: THEME (ANALOG / FLAT): names, parse, the settings line; family accent colours |
| `src/rack/view.h/.c` | Rack view: world ↔ screen, zoom around a point, fit, panel geometry (incl. generated layouts), hit-testing |
| `src/rack/window.h/.c` | The window's layout as plain arithmetic: top bar condensing and its "..." menu, the piano strip at small sizes, the minimum size, saved geometry and the off-screen fallback |
| `src/rack/layout.h/.c` | Grid snapping, no-overlap placement (push neighbours aside), insert, layout check / fix, packing into rows |
| `src/rack/undo.h/.c` | Undo / redo history: module add/remove snapshots, cable, param and move actions, id remapping |
| `src/rack/edit.h/.c` | Rack edits as undoable steps: add, delete, duplicate, reset, move, knob gestures, the cable drag state machine and cable colours, patch hash, pad note |
| `src/rack/browser.h/.c` | Module browser search: words over name, label, category and description, ranked |
| `src/rack/steps.h/.c` | Step grids: cell geometry, what a cell shows, the playhead, click / drag painting and the step menus as undoable data edits (9: Nudge early / late) |
| `patches/default.fwp` | The default patch, loaded at start (unless `patches/mine/default.fwp` exists) |
| `patches/mine/*.fwp` | The user's own patches (where SAVE / SAVE AS write) |
| `patches/keys-and-drums.fwp` | The second built-in patch: MIDI keyboard on the bass voice, drums from the sequencer |
| `patches/keys-and-drums-original.fwp` | The same patch as first patched by hand, kept for its sound (MIDI-CV gate also into a MIXER, right channel only) |
| `src/rack/jack_info.h/.c` | The jack tooltip's text: where a jack's cables go (module + jack) |
| `src/rack/pads.h/.c` | PADS UI logic: pad / grid / keypad mapping, click and key velocity, live record into DRUM SEQ (quantize, swing, skip-once, undo), applying MIDI learn, pad labels |
| `src/platform/audio_out.h/.c` | miniaudio playback device (private static copy), FTZ/DAZ on the audio thread |
| `src/platform/clock.h/.c` | One monotonic clock (QueryPerformanceCounter) for all timestamps |
| `src/platform/midi_in.h/.c` | MIDI ports: platform-neutral API (in/out listing), WinMM input backend, built-in test player port, open errors (busy / missing) and unplug notices |
| `src/platform/paths.h/.c` | The per-user settings folder (`%APPDATA%\Fernwire\`) |
| `src/app/ui.h/.c` | raylib widgets: knob, on/off toggle, buttons, segmented dB meter, palette, input blocking for popups |
| `src/app/gamepad_ui.h/.c` | The controller in the app: raylib adapter, edges into the engine (timestamped), the sticks to every GAMEPAD, OPTIONS → CLOCK RUN, SHARE → PADS RECORD, the choice saved |
| `src/app/midi_ui.h/.c` | MIDI device picker (ports, monitor, clock status), learn menu and knob badges, device autosave |
| `src/app/rack_ui.h/.c` | The rack: cached panel textures, moving parts, cable layer, drag / pan / zoom / knob / pad input, module browser and menu |
| `src/app/analog.h/.c` | 10: the ANALOG theme's drawing: faceplate art and 1x text for the panel caches, knobs, switches, LEDs, rails (cached strip), glossy cables and plugs; the TrueType panel font per pixel size |
| `src/app/fastdraw.h/.c` | Batched triangle circles, rings, lines and cable curves; the large multi-buffered render batch |
| `src/app/main.c` | App: top bar (Load / Save / Save As, REC, CPU, quality, latency, MIDI, PLAY, TUNING and its menu, keys, cable opacity), status line, piano strip, keys / piano / pad as MIDI messages, F12 graph list, smoke and frame-time modes |
| `tools/make_null_ref_m3.c` | Generates the null-test reference from the milestone-3 sources (not built by default) |
| `tests/test.h` | Minimal CHECK / CHECK_NEAR test macros |
| `tests/test_util.h/.c` | Test helpers: render a module, RMS/peak/DFT, sine-gain measurement |
| `tests/test_main.c` | Test runner listing every test |
| `tests/test_core.c` | Fast math accuracy, params/smoothing, ring, module interface, rack, drift |
| `tests/test_vco.c` | VCO pitch accuracy, 1 V/oct, levels, PW/PWM, measured anti-aliasing at ECO and HIGH, hard / soft sync anti-aliasing and locking, linear FM through zero, extremes, drift |
| `tests/test_vcf.c` | VCF frequency response, resonance peak, cutoff CV + keytracking, stability torture |
| `tests/test_ladder.c` | LADDER self-oscillation pitch tracking over 5 octaves (cents), response (slopes, BASS, 2-pole), stability at full resonance under audio-rate modulation, drive aliasing at 1x / 2x / 4x |
| `tests/test_analog.c` | Null test with ANALOG 0 at ECO; tolerances reproduced from the patch file (seeds, reload, a changed seed); VCO tuning and drift vs the knob; VCF DRIVE (harmonics, aliasing, click-free fade back to clean); VCA / MIXER saturation and its aliasing |
| `tests/test_analog_ear.c` | ANALOG reaches the engine (panel edit, undo, patch file, pre-6a file) against an untouched twin; by ear: tuning spread, wander and brightness at 15 / 50 / 100% against thresholds |
| `tests/test_osn.c` | The 2x / 4x oversampler: passband, folds, latency |
| `tests/test_cpu6a.c` | CPU per module at ECO and HIGH |
| `tests/test_kick_models.c` | KICK models: pitch sweep of each, levels within 6 dB, no DC and back to silence, click-free retrigger and model change, every pair different by ear (fingerprint threshold 6 dB); COLOUR warmer / harder on every model; WIDTH mono at 0, mono attack and low end; the VCO gate input (a new offset every strike, nothing when unpatched or at ANALOG 0) |
| `tests/test_fx.c` | DELAY time accuracy (ECO / HIGH), sync against a CLOCK at two tempos, FEEDBACK 110% bounded, ping-pong; REVERB RT60 vs DECAY, no DC, stereo; the shaper curves; DRIVE no DC, unity at 0; DRIVE / CHORUS aliasing with and without oversampling; CHORUS no DC, both modes, MIX 0 dry; CPU of every 6b module at ECO and HIGH |
| `tests/test_robust6a.c` | VCO and LADDER under extreme / random inputs: bounded, finite |
| `tests/test_env.c` | ADSR stage timing, retrigger, smoothed sustain; VCA; mixer; noise spectrum |
| `tests/test_midi_cv.c` | MIDI-CV: last-note priority, voltages, octave, retrig, glide, bend output |
| `tests/test_free_time.c` | 9: FREE TIME offsets to the sample, LOOKAHEAD 0 by default and EARLY CLIPPED (lit exactly when the hash says a hit is clipped, out after a second; saved LOOKAHEAD kept) (nudge, feel, lookahead and its clamp), latency, gate length, jitter / drift / velocity ranges (drift slow), ghost count against the seeded hash, place and level, poly lanes, reset repeating the groove, RESEED and the patch reproducing it; DRUM SEQ / STEP SEQ nudges late and early to the sample, through the step menu, kept by other edits, undo, save / load, Clear track; PADS FREE recording the real timing and playing it back |
| `tests/test_tuning.c` | 8: the standard table bit for bit, cents across 128 keys (A 432, 19- and 31-EDO, ROOT, just major, Bohlen-Pierce, a mapping), A and ROOT changes, `.scl` / `.kbm` parsing (comments, CRLF, sizes 1 / 32 / 33, bad files, short maps, `x`), MIDI-CV / EPIANO / QUANTIZER following it, the TUNING module override (also through the engine), JI ratios of common chords and a smooth retune, FREE PITCH (continuous, SNAP 0 / 50 / 100%, glide timing), PITCH READOUT, the patch lines |
| `tests/data/null_8.txt` | Milestone-8 null reference: every patch hashed before the tuning work (`test_null_8`) |
| `tests/tu_engine.h/.c` | Test helpers for engines with patches: default/empty patch, module by label, route MIDI |
| `tests/null_scenario.h` | The fixed MIDI scenario shared by the null test and its reference generator |
| `tests/data/null_ref_m3.f32` | Milestone-3 output for that scenario (raw float32) |
| `tests/test_graph.c` | Null test vs milestone 3, registry, topological order, feedback delay, normalling, cable crossfades, live edits without clicks, two-phase removal, live edits from a second thread (no audio-thread allocation), CPU with 30 modules |
| `tests/test_patch_list.c` | LOAD sections and order (mixed separators, nested folders, non-patches left out) and the SAVE / SAVE AS targets |
| `tests/test_patch_file.c` | Default patch file, save/load round trip, malformed files, loading while playing (crossfade, held notes and clock carried over), the sync lead (wiring, plays from MIDI in the master's pitch, the sweep moves the timbre) |
| `tests/test_output.c` | Limiter curve, oversampler passband/stopband, DC blocker, metering, limiter aliasing |
| `tests/test_io.c` | WAV format/bytes, dither bounds, recorder, default patch + engine integration |
| `tests/test_kick.c` | Kick pitch sweep/timing/curve, amp shape, accent, DC, clicks at trigger/retrigger, drive aliasing, level vs limiter, CPU; CLOCK; MIX bus |
| `tests/test_window.c` | Top bar condensing at six widths (nothing past the edge, kept items stay, short forms before the menu), the piano strip and help at small sizes, the settings value, the geometry fallback (monitor unplugged, off the edge, too big, too small, first run) |
| `tests/test_theme.c` | 10: the THEME setting (names, parse, default, settings round trip next to the other settings); families and colours of every type; knob sizes from the registry (picks name real knobs, defaults, AUTO), rects and hit areas following the size |
| `tests/test_rack_ui.c` | Panel layouts, hit-testing at six zoom levels, no-overlap layout (random drags), cable drag rules, undo / redo sequences (also while rendering), browser search, positions through `.fwp`, pad note |
| `tests/test_movement.c` | LFO frequency and shapes, clock sync, divider ratios, S&H, quantizer with built-in and file scales |
| `tests/test_seq.c` | Sequencers against CLOCK: sample-accurate steps, swing, ratchets, slide, seeded probability, pattern switch at the bar, lengths and directions, MIDI clock Start / Stop / Continue |
| `tests/test_epiano.c` | EPIANO: pitch bend (range 2/7/12 st both ways and models, glide of a coarse bend, no click on a full jump, channel, CC 121), the mod wheel (each destination, knob + wheel = knob, glide), bend and wheel on both instruments and their reset when PLAY switches (LISTEN OWN kept); the two models differ (spectra of the same notes, threshold 6 dB mean / 3 dB least; each model's character: REED's odd bark, dark sustain, thick middle; TINE's ping, pure sustain, growl, long decay), MODEL reaches the engine (edit, undo, patch load) and the header, pitch A0–C8 both models, velocity -> brightness and drive, sustain, click-free stealing and restrike, no DC, tremolo, CPU at 12 voices; PLAY switching with notes held, LISTEN OWN, learned PLAY buttons, PLAY in the patch |
| `tests/test_drums.c` | SNARE and HAT: levels, accent, timing, no DC, click-free choke, manual hits |
| `tests/test_pads.c` | PADS: click / key velocity, keypad layout, MIDI note mapping, channel, claiming, learn + undo, the pad menu, note repeat timing against the clock (every rate, two tempos, to the sample), live record quantize (swing, skip-once), recording without a PADS clock, one undo step per record pass, pad labels |
| `tests/test_gamepad.c` | GAMEPAD: button edges (a hold is one press, every one-frame tap seen, chords), hot-plug (unplug releases held buttons, replug in another slot by name, held-at-connect not a hit, a named controller waits, auto moves on), the untouched-trigger fix, OPTIONS / SHARE (one toggle per press, switches off), deadzone / curve / invert / range, semitone quantize with hysteresis, accent threshold (exactly halfway is not), the module's trig / accent / CV outputs and slew, events placed like MIDI, routing (GAMEPAD and PADS only, a stray 0xF4 dropped), the settings line, poll timing and press delay |
| `tests/test_null_7a.c` | 7a null test: every built-in and saved patch (patches/, patches/mine/) rendered at ECO and HIGH with a MIDI scenario, hashed bit for bit against the pre-7a reference in `tests/data/null_7a.txt`; `test_null_8` the same against the pre-8 reference in `tests/data/null_8.txt`; `test_null_9` against the pre-9 one in `tests/data/null_9.txt` |
| `tests/test_poly.c` | 7a: channel propagation through every poly-aware module (with ANALOG 0, channel *c* equals a mono module fed channel *c* bit for bit; channel 1 always), per-voice ANALOG, NOISE / LFO channels, VCO voice pitches, summing (OUTPUT, MIXER, POLY SUM), MERGE / SPLIT, MIDI-CV allocation in each mode, stealing without clicks, unison detune / spread, sustain / bend / wheel, the built-in poly patches, the mono rule and feedback through the engine, a live poly-cable edit without a click, 16 voices without allocation, LADDER, VCO and saturator SIMD vs plain C (and simd_math vs dsp_math, bit for bit), voice skipping (the same output up to a wake, releases included; no click and the same level after; the cases where voices must not sleep), the CPU table |
| `tests/test_steps.c` | Step grid hit-testing, click / drag / menu edits and their undo, playhead, sequencer data through `.fwp` |
| `tests/test_midi.c` | Parser cases, event placement (incl. callback jitter), keyboard/VCA/VCF MIDI CVs, tempo tracking with jitter, external clock, MIDI-TRIG, router, learn by module id, settings round trip (device, quality), fake MIDI device through the default patch |
