#ifndef FW_MODULE_H
#define FW_MODULE_H
// The module interface. Every module, current and future, is:
//
//   - a static FwModuleClass describing it (name, ports, params, process),
//   - a struct whose FIRST member is an FwModule, followed by its own state.
//
// Signals flow in blocks of up to FW_BLOCK samples. Each output port owns a
// buffer of FW_BLOCK floats; each input port is a pointer to some module's
// output buffer, or to a shared all-zero buffer when unpatched (never NULL).
// So a module's process() reads m->in[i][s] and writes m->out[j][s] with no
// checks, no allocation and no locks.
//
// All signals are volts (see dsp_math.h for the conventions).

#include <stddef.h>

#include "dsp/param.h"

#define FW_BLOCK 64
#define FW_MAX_IN 8
#define FW_MAX_OUT 8
#define FW_MAX_PARAMS 16

typedef enum {
    FW_PORT_AUDIO, // ~ +/-5 V
    FW_PORT_CV,    // modulation, 0..10 V or +/-5 V
    FW_PORT_PITCH, // 1 V/oct
    FW_PORT_GATE   // 0 / 10 V
} FwPortKind;

typedef struct {
    const char* name;
    FwPortKind kind;
} FwPortDesc;

typedef struct FwModule FwModule;

typedef struct FwModuleClass {
    const char* name; // type name, e.g. "VCO"
    int n_in, n_out, n_params;
    const FwPortDesc* inputs;
    const FwPortDesc* outputs;
    const FwParamDesc* params;
    // Clear internal state (silence). Called from init; safe to call before
    // the audio thread starts.
    void (*reset)(FwModule* m);
    // Render n (1..FW_BLOCK) samples. Audio thread: no allocation, no locks.
    void (*process)(FwModule* m, int n);
} FwModuleClass;

struct FwModule {
    const FwModuleClass* cls;
    const char* label; // instance name shown on the panel, e.g. "FILTER ENV"
    float sample_rate;
    const float* in[FW_MAX_IN];
    float out[FW_MAX_OUT][FW_BLOCK];
    FwParam params[FW_MAX_PARAMS];
};

// Shared read-only zeros for unpatched inputs.
const float* fw_zero_buffer(void);

// Set up the base part of a module: params at defaults, inputs unpatched,
// outputs zeroed, then cls->reset().
void fw_module_init(FwModule* m, const FwModuleClass* cls, const char* label, float sample_rate);

// Patch: dst.in[dst_in] <- src.out[src_out]. Returns 0 on success, -1 on a
// bad port index. Do this before the audio thread starts (milestone 1 is
// hard-wired; live repatching comes with the patching UI).
int fw_connect(FwModule* src, int src_out, FwModule* dst, int dst_in);
void fw_disconnect(FwModule* dst, int dst_in);
int fw_input_connected(const FwModule* m, int in);

// Look up ports / params by name (-1 if missing).
int fw_find_input(const FwModule* m, const char* name);
int fw_find_output(const FwModule* m, const char* name);
int fw_find_param(const FwModule* m, const char* name);

static inline void fw_module_process(FwModule* m, int n) { m->cls->process(m, n); }

#endif
