#ifndef FW_GAMEPAD_H
#define FW_GAMEPAD_H
// GAMEPAD: a game controller (made for a PS4-style pad, any mapped pad
// works) as a playable module.
//
//   outputs: 8 buttons (triangle, circle, square, cross, d-pad up, down,
//            left, right), each a trigger (2 ms, 10 V) and an accent jack
//            (the hit's velocity as 0..10 V, held until the next hit: KEY
//            VEL, or full when R2 is past halfway at the press); the sticks
//            as CV (lx, ly, rx, ry: bipolar, ±RANGE volts, up and right
//            positive); L2 and R2 as unipolar 0..10 V (pressure).
//   knobs  : KEY VEL; per stick DEAD (deadzone), SLEW, RANGE, INV (invert X,
//            Y or both) and QUANT (semitone steps for pitch, on X, Y or
//            both); switches OPTIONS (OPTIONS = transport start / stop),
//            SHARE (SHARE = arm / disarm PADS RECORD), TO PADS (the 8
//            buttons also hit PADS pads 1-8, for finger drumming and live
//            record). L1 is used for nothing.
//
// Which controller, and reading it, is the UI's job (io/gamepad_input.h: it
// polls once a frame, finds edges and follows hot-plugging). Button edges
// arrive here like MIDI: timestamped, through the MIDI inbox (source
// FW_MIDI_SRC_GAMEPAD), placed on their sample by the router (messages with
// status FW_GAMEPAD_STATUS go only to modules flagged FW_MODF_GAMEPAD:
// GAMEPAD and PADS). The sticks and triggers come as atomics, written each
// frame, and are smoothed here (SLEW for the sticks, 5 ms for L2 / R2).
//
// Stick math, per stick (fw_gp_stick): the raw pair (-1..1, as controllers
// report it: y down is +) gets y flipped (up = +), a round deadzone (inside
// DEAD: 0; outside, rescaled so the edge of the deadzone is 0 and full
// throw is still 1, so there is no jump), clamped to the unit circle,
// inverted per INV, times RANGE volts, slewed, then (QUANT) rounded to
// semitones (1/12 V) with a little hysteresis so it doesn't flicker on a
// boundary (fw_gp_quantize).

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"

struct FwMidiMsg;

typedef enum {
    FW_GP_TRIANGLE,
    FW_GP_CIRCLE,
    FW_GP_SQUARE,
    FW_GP_CROSS,
    FW_GP_UP,
    FW_GP_DOWN,
    FW_GP_LEFT,
    FW_GP_RIGHT,
    FW_GP_OPTIONS,
    FW_GP_SHARE,
    FW_GP_NUM_BUTTONS
} FwGpButton;
#define FW_GP_HIT_BUTTONS 8 // the buttons with jacks (and pads)

enum { FW_GP_AXIS_LX, FW_GP_AXIS_LY, FW_GP_AXIS_RX, FW_GP_AXIS_RY, FW_GP_AXIS_L2, FW_GP_AXIS_R2, FW_GP_NUM_AXES };

#define FW_GP_ACCENT_AT 0.5f // R2 past this at a press: an accent
#define FW_GP_TRIG_MS 2.0f
#define FW_GP_TRIGGER_SMOOTH_MS 5.0f
#define FW_GP_QUANT_HYST 0.15f // semitones past the halfway point before a quantized stick moves

enum { FW_GP_NUM_IN = 0 };
#define FW_GP_OUT_TRIG(k) (2 * (k))
#define FW_GP_OUT_ACC(k) (2 * (k) + 1)
enum {
    FW_GP_OUT_LX = 2 * FW_GP_HIT_BUTTONS,
    FW_GP_OUT_LY,
    FW_GP_OUT_RX,
    FW_GP_OUT_RY,
    FW_GP_OUT_L2,
    FW_GP_OUT_R2,
    FW_GP_NUM_OUT
};
enum {
    FW_GP_P_KEY_VEL,
    FW_GP_P_L_DEAD,
    FW_GP_P_L_SLEW,
    FW_GP_P_L_RANGE,
    FW_GP_P_L_INV,   // FW_GP_AXES_*
    FW_GP_P_L_QUANT, // FW_GP_AXES_*
    FW_GP_P_R_DEAD,
    FW_GP_P_R_SLEW,
    FW_GP_P_R_RANGE,
    FW_GP_P_R_INV,
    FW_GP_P_R_QUANT,
    FW_GP_P_OPTIONS, // OPTIONS button = transport, on/off
    FW_GP_P_SHARE,   // SHARE button = PADS RECORD, on/off
    FW_GP_P_TO_PADS, // the 8 buttons also hit PADS 1-8, on/off
    FW_GP_NUM_PARAMS
};
// INV / QUANT choices: which axes of the stick (bit 0 = X, bit 1 = Y).
enum { FW_GP_AXES_OFF, FW_GP_AXES_X, FW_GP_AXES_Y, FW_GP_AXES_XY };

// ------------------------------------------------------------ pure helpers

// A stick: raw controller pair in, shaped pair out (-1..1, up = +y).
void fw_gp_stick(float raw_x, float raw_y, float dead, int invert, float* out_x, float* out_y);
// Semitone quantize with hysteresis; *state holds the current semitone
// (start it at 0). Returns volts (a multiple of 1/12).
float fw_gp_quantize(float volts, int* state);
static inline int fw_gp_accented(float r2) { return r2 > FW_GP_ACCENT_AT; }
// Velocity of a hit: key_vel (1..127), or 127 when accented.
int fw_gp_velocity(int key_vel, int accented);
// PADS pad (0..7) a hit button plays: cross 1 (kick), circle 2 (snare),
// square 3 (closed hat), triangle 4 (open hat), d-pad down 5, right 6,
// left 7, up 8. -1 for the others.
int fw_gp_pad_of(int button);

// The event message (status FW_GAMEPAD_STATUS): button, press or release,
// whether it also hits PADS, R2 at that moment (0..1, 7 bits) and whether
// that was past halfway (its own bit, decided before the 7-bit rounding, so
// the threshold is exact).
struct FwMidiMsg fw_gp_msg(int button, int pressed, int to_pads, float r2);
typedef struct {
    int button, pressed, to_pads, accent;
    float r2;
} FwGpMsg;
// 0 if msg isn't a game-controller event.
int fw_gp_msg_decode(const struct FwMidiMsg* msg, FwGpMsg* out);

// ------------------------------------------------------------ the module

typedef struct {
    FwModule m;
    // UI thread -> audio thread (each frame)
    atomic_uint axis_bits[FW_GP_NUM_AXES]; // float bits: sticks raw -1..1, triggers 0..1
    atomic_uint held;                      // buttons down (bit = FwGpButton), for the lights
    atomic_int connected;
    char status[64];                       // UI thread only: the controller's label
    // audio thread
    float slew[4], trig_s[2];
    int quant[4];
    int trig_left[FW_GP_HIT_BUTTONS], gap[FW_GP_HIT_BUTTONS];
    float acc_v[FW_GP_HIT_BUTTONS];
    // audio thread -> UI
    atomic_uint out_bits[FW_GP_NUM_AXES]; // the CV outputs now (volts), for the panel
    atomic_uint hits;
} FwGamepad;

extern const FwModuleClass fw_gamepad_class;
void fw_gamepad_init(FwGamepad* g, const char* label, float sample_rate);
int fw_gamepad_midi(FwModule* m, const struct FwMidiMsg* msg);

// UI thread: this frame's controller state (axes: sticks raw, triggers 0..1).
void fw_gamepad_set_frame(FwGamepad* g, const float axes[FW_GP_NUM_AXES], unsigned held, int connected);
// UI thread: the panel.
float fw_gamepad_out(const FwGamepad* g, int axis); // volts
unsigned fw_gamepad_held(const FwGamepad* g);

#endif
