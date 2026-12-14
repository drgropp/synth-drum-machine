// Fernwire app: window, knob panels, computer-keyboard piano, kick pad,
// record button, output meter. The UI thread only talks to the audio thread
// through lock-free paths: param atomics, the keyboard and kick event rings,
// the recorder ring and the output meter / kick hit atomics.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/ui.h"
#include "engine/engine.h"
#include "platform/audio_out.h"
#include "raylib.h"

#define WIN_W 1400
#define WIN_H 800 // fits a 1600x900 screen with the title bar and taskbar
#define KNOB_R 18.0f
#define CELL_W 74
#define CELL_H 80
#define PAD_W 96
#define PANEL_HEAD 34
#define PANEL_GAP 14
#define PERIOD_FRAMES 256 // 5.3 ms at 48 kHz

static FwEngine g_engine; // large (recorder ring): static, never on the stack

// Two-octave computer keyboard, tracker style: Z row = C3..B3, Q row = C4..C5.
static const int k_note_keys[FW_KB_NOTES] = {
    KEY_Z, KEY_S, KEY_X, KEY_D, KEY_C, KEY_V, KEY_G, KEY_B, KEY_H, KEY_N, KEY_J, KEY_M,
    KEY_Q, KEY_TWO, KEY_W, KEY_THREE, KEY_E, KEY_R, KEY_FIVE, KEY_T, KEY_SIX, KEY_Y, KEY_SEVEN, KEY_U,
    KEY_I,
};
static const char* k_note_key_names[FW_KB_NOTES] = {
    "Z", "S", "X", "D", "C", "V", "G", "B", "H", "N", "J", "M",
    "Q", "2", "W", "3", "E", "R", "5", "T", "6", "Y", "7", "U", "I",
};

typedef struct {
    FwModule* m;
    Color accent;
    Rectangle rect;
    int cols;
    bool row_break; // start a new row with this panel
    bool has_pad;   // draw the kick pad after the knobs
    const char* tag; // small text at the right of the header
} Panel;

typedef struct {
    UiState ui;
    Panel panels[16];
    int n_panels;
    bool key_down[FW_KB_NOTES]; // held on the computer keyboard
    int mouse_note;             // held with the mouse on the piano, -1 = none
    bool sounding[FW_KB_NOTES]; // what we've told the engine is held
    float meter[2], hold[2];
    double hold_time[2];
    double limit_lamp_until;
    char status[600];
    bool audio_ok;
    unsigned kick_hits_seen;
    float pad_flash;
} App;

// ---------------------------------------------------------------- layout

static Panel* add_panel(App* a, FwModule* m, Color accent) {
    Panel* p = &a->panels[a->n_panels++];
    memset(p, 0, sizeof *p);
    p->m = m;
    p->accent = accent;
    if (strcmp(m->label, m->cls->name) != 0) p->tag = m->cls->name; // e.g. "ADSR"
    const int n = m->cls->n_params;
    // Up to 4 knobs in a row; 5-6 in rows of 3; more in two rows.
    p->cols = n <= 4 ? n : (n <= 6 ? 3 : (n + 1) / 2);
    const int rows = (n + p->cols - 1) / p->cols;
    p->rect.width = (float)(p->cols * CELL_W + 20);
    p->rect.height = (float)(PANEL_HEAD + rows * CELL_H + 6);
    return p;
}

static void layout_panels(App* a, float x0, float y0, float max_x) {
    float x = x0, y = y0, row_h = 0;
    for (int i = 0; i < a->n_panels; ++i) {
        Panel* p = &a->panels[i];
        if ((p->row_break || x + p->rect.width > max_x) && x > x0) {
            x = x0;
            y += row_h + PANEL_GAP;
            row_h = 0;
        }
        p->rect.x = x;
        p->rect.y = y;
        x += p->rect.width + PANEL_GAP;
        if (p->rect.height > row_h) row_h = p->rect.height;
    }
}

// ---------------------------------------------------------------- notes

static void sync_notes(App* a) {
    FwKeyboard* kb = &g_engine.patch.kb;
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        const bool want = a->key_down[n] || a->mouse_note == n;
        if (want && !a->sounding[n]) fw_keyboard_note_on(kb, n);
        if (!want && a->sounding[n]) fw_keyboard_note_off(kb, n);
        a->sounding[n] = want;
    }
}

static void handle_note_keys(App* a) {
    if (!IsWindowFocused()) {
        // Keys released while unfocused never arrive: drop everything.
        memset(a->key_down, 0, sizeof a->key_down);
        a->mouse_note = -1;
        return;
    }
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        if (IsKeyPressed(k_note_keys[n])) a->key_down[n] = true;
        if (IsKeyReleased(k_note_keys[n])) a->key_down[n] = false;
    }
    FwParam* oct = &g_engine.patch.kb.m.params[FW_KB_P_OCTAVE];
    const float step = 1.0f / 6.0f; // the octave knob spans -3..+3
    if (IsKeyPressed(KEY_UP)) fw_param_set_norm(oct, fw_param_get_norm(oct) + step);
    if (IsKeyPressed(KEY_DOWN)) fw_param_set_norm(oct, fw_param_get_norm(oct) - step);
    if (IsKeyPressed(KEY_ONE)) fw_kick_trigger(&g_engine.patch.kick, 1.0f);
}

// ---------------------------------------------------------------- record

static void toggle_record(App* a) {
    FwRecorder* rec = &g_engine.rec;
    if (fw_recorder_is_recording(rec)) {
        const double secs = fw_recorder_seconds(rec);
        if (fw_recorder_stop(rec) == 0)
            snprintf(a->status, sizeof a->status, "Saved %s  (%.1f s, 24-bit 48 kHz stereo)", rec->path, secs);
        else
            snprintf(a->status, sizeof a->status, "Error finishing %s", rec->path);
        return;
    }
    char path[512];
    if (fw_recorder_make_path(path, sizeof path, "recordings") != 0 || fw_recorder_start(rec, path) != 0) {
        snprintf(a->status, sizeof a->status, "Could not open a WAV file in ./recordings");
        return;
    }
    snprintf(a->status, sizeof a->status, "Recording to %s", path);
}

// ---------------------------------------------------------------- drawing

static void draw_panel(App* a, Panel* p, int panel_index) {
    FwModule* m = p->m;
    DrawRectangleRounded(p->rect, 0.06f, 6, UI_PANEL);
    DrawRectangleRoundedLinesEx(p->rect, 0.06f, 6, 1.0f, UI_PANEL_EDGE);
    DrawRectangle((int)p->rect.x + 10, (int)p->rect.y + 10, 4, 14, p->accent);
    DrawText(m->label, (int)p->rect.x + 20, (int)p->rect.y + 10, 10, UI_TEXT);
    if (p->tag) {
        int w = MeasureText(p->tag, 10);
        DrawText(p->tag, (int)(p->rect.x + p->rect.width - 10 - w), (int)p->rect.y + 10, 10, UI_TEXT_DIM);
    }
    for (int i = 0; i < m->cls->n_params; ++i) {
        const int col = i % p->cols, row = i / p->cols;
        Vector2 c = {p->rect.x + 10 + col * CELL_W + CELL_W / 2.0f,
                     p->rect.y + PANEL_HEAD + row * CELL_H + KNOB_R + 8};
        FwParam* prm = &m->params[i];
        if (prm->desc->unit && strcmp(prm->desc->unit, "on/off") == 0)
            ui_toggle(c, KNOB_R, prm, p->accent);
        else
            ui_knob(&a->ui, (panel_index + 1) * 100 + i + 1, c, KNOB_R, prm, p->accent);
    }
}

// The kick pad: click to hit; higher on the pad = harder (velocity 0.3..1).
// It flashes on every hit, whatever started it (pad, 1 key, test clock).
static void draw_kick_pad(App* a, Panel* p) {
    FwKick* kick = &g_engine.patch.kick;
    Rectangle r = {p->rect.x + 10 + p->cols * CELL_W + 4, p->rect.y + PANEL_HEAD, PAD_W,
                   p->rect.height - PANEL_HEAD - 12};
    const Vector2 mouse = GetMousePosition();
    const bool over = CheckCollisionPointRec(mouse, r);
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && a->ui.active == 0) {
        const float rel = (mouse.y - r.y) / r.height; // 0 top .. 1 bottom
        fw_kick_trigger(kick, 1.0f - 0.7f * rel);
    }
    const unsigned hits = fw_kick_hits(kick);
    if (hits != a->kick_hits_seen) {
        a->kick_hits_seen = hits;
        a->pad_flash = 1.0f;
    }
    a->pad_flash = fmaxf(0.0f, a->pad_flash - GetFrameTime() * 6.0f);
    Color base = over ? (Color){62, 58, 50, 255} : (Color){50, 47, 41, 255};
    DrawRectangleRounded(r, 0.12f, 6, base);
    if (a->pad_flash > 0.0f) DrawRectangleRounded(r, 0.12f, 6, Fade(UI_WARN, 0.75f * a->pad_flash));
    DrawRectangleRoundedLinesEx(r, 0.12f, 6, 1.0f, UI_PANEL_EDGE);
    ui_text_centered("KICK", r.x + r.width / 2, r.y + r.height / 2 - 14, 20, UI_TEXT);
    ui_text_centered("click or 1", r.x + r.width / 2, r.y + r.height / 2 + 10, 10, UI_TEXT_DIM);
    ui_text_centered("loud", r.x + r.width / 2, r.y + 6, 10, UI_TEXT_DIM);
    ui_text_centered("soft", r.x + r.width / 2, r.y + r.height - 16, 10, UI_TEXT_DIM);
}

static bool is_black(int note) {
    const int k = note % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

static void draw_piano(App* a, float x0, float y0) {
    const float ww = 42, wh = 110, bw = 26, bh = 68;
    const int sounding = fw_keyboard_sounding(&g_engine.patch.kb);
    const int octave = (int)lroundf(fw_param_target_value(&g_engine.patch.kb.m.params[FW_KB_P_OCTAVE]));
    Rectangle rects[FW_KB_NOTES];
    int white = 0;
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        if (!is_black(n)) {
            rects[n] = (Rectangle){x0 + white * ww, y0, ww - 2, wh};
            ++white;
        } else {
            rects[n] = (Rectangle){x0 + white * ww - bw / 2 - 1, y0, bw, bh};
        }
    }
    // Mouse: black keys sit on top, so test them first.
    const Vector2 mouse = GetMousePosition();
    int hover = -1;
    for (int pass = 0; pass < 2 && hover < 0; ++pass)
        for (int n = 0; n < FW_KB_NOTES; ++n)
            if (is_black(n) == (pass == 0) && CheckCollisionPointRec(mouse, rects[n])) {
                hover = n;
                break;
            }
    if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && a->ui.active == 0) {
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || a->mouse_note >= 0) a->mouse_note = hover;
    } else {
        a->mouse_note = -1;
    }

    for (int pass = 0; pass < 2; ++pass) {
        for (int n = 0; n < FW_KB_NOTES; ++n) {
            if (is_black(n) != (pass == 1)) continue;
            const bool held = a->sounding[n];
            const bool lead = n == sounding;
            Color body = is_black(n) ? (Color){28, 30, 29, 255} : (Color){226, 228, 218, 255};
            if (held) body = is_black(n) ? (Color){70, 120, 66, 255} : (Color){168, 220, 160, 255};
            if (lead) body = UI_FERN;
            DrawRectangleRounded(rects[n], 0.08f, 4, body);
            const Color label = is_black(n) ? UI_TEXT_DIM : (Color){90, 96, 88, 255};
            ui_text_centered(k_note_key_names[n], rects[n].x + rects[n].width / 2,
                             rects[n].y + rects[n].height - 20, 10, label);
            if (n % 12 == 0) {
                char name[16];
                snprintf(name, sizeof name, "C%d", 3 + n / 12 + octave);
                ui_text_centered(name, rects[n].x + rects[n].width / 2, rects[n].y + rects[n].height - 36, 10,
                                 (Color){120, 126, 116, 255});
            }
        }
    }
}

static void update_meters(App* a) {
    float pk[2], pre;
    fw_output_take_peaks(&g_engine.patch.out, &pk[0], &pk[1], &pre);
    const double now = GetTime();
    const float fall = powf(10.0f, -26.0f * GetFrameTime() / 20.0f); // 26 dB/s fall
    for (int c = 0; c < 2; ++c) {
        a->meter[c] = fmaxf(pk[c], a->meter[c] * fall);
        if (pk[c] >= a->hold[c] || now > a->hold_time[c]) {
            a->hold[c] = pk[c];
            a->hold_time[c] = now + 1.5;
        }
    }
    if (pre > FW_OUT_KNEE) a->limit_lamp_until = now + 0.25;
}

static void draw_meters(App* a, float x, float y, float h) {
    ui_meter((Rectangle){x, y, 22, h}, a->meter[0], a->hold[0]);
    ui_meter((Rectangle){x + 28, y, 22, h}, a->meter[1], a->hold[1]);
    ui_text_centered("L", x + 11, y + h + 6, 10, UI_TEXT_DIM);
    ui_text_centered("R", x + 39, y + h + 6, 10, UI_TEXT_DIM);
    const int ticks[] = {0, -6, -12, -24, -48};
    for (int i = 0; i < 5; ++i) {
        float ty = y + h * (-(float)ticks[i] / 60.0f);
        DrawText(TextFormat("%d", ticks[i]), (int)x + 56, (int)ty - 4, 10, UI_TEXT_DIM);
    }
    const float peak_db = 20.0f * log10f(fmaxf(fmaxf(a->hold[0], a->hold[1]), 1e-6f));
    DrawText(peak_db > -99 ? TextFormat("%+.1f dB", peak_db) : "-inf dB", (int)x, (int)(y + h + 22), 10, UI_TEXT);
    const bool limiting = GetTime() < a->limit_lamp_until;
    DrawCircle((int)x + 6, (int)(y + h + 46), 5, limiting ? UI_WARN : (Color){60, 56, 44, 255});
    DrawText("LIMIT", (int)x + 16, (int)(y + h + 41), 10, limiting ? UI_WARN : UI_TEXT_DIM);
}

static void draw_top_bar(App* a) {
    DrawRectangle(0, 0, WIN_W, 56, (Color){24, 27, 25, 255});
    DrawText("FERNWIRE", 20, 14, 30, UI_FERN);
    DrawText("modular synth + kick  /  milestone 2", 20 + MeasureText("FERNWIRE", 30) + 14, 26, 10, UI_TEXT_DIM);

    FwRecorder* rec = &g_engine.rec;
    const bool recording = fw_recorder_is_recording(rec);
    Rectangle btn = {440, 12, 110, 32};
    if (ui_button(btn, recording ? "STOP" : "REC", recording ? (Color){90, 30, 28, 255} : (Color){44, 48, 46, 255},
                  recording ? UI_TEXT : UI_REC))
        toggle_record(a);
    if (recording) {
        const bool blink = fmod(GetTime(), 1.0) < 0.6;
        DrawCircle(574, 28, 8, blink ? UI_REC : Fade(UI_REC, 0.25f));
        const double s = fw_recorder_seconds(rec);
        DrawText(TextFormat("REC  %02d:%04.1f", (int)(s / 60), fmod(s, 60.0)), 590, 14, 20, UI_REC);
        if (fw_recorder_dropped(rec) > 0)
            DrawText(TextFormat("%u frames dropped", fw_recorder_dropped(rec)), 760, 18, 10, UI_WARN);
    } else {
        DrawCircle(574, 28, 8, (Color){60, 40, 38, 255});
    }
    DrawText(a->status, 590, 38, 10, recording ? UI_TEXT_DIM : UI_TEXT);
    const char* dev = fw_audio_description();
    DrawText(dev, WIN_W - 20 - MeasureText(dev, 10), 14, 10, a->audio_ok ? UI_TEXT_DIM : UI_REC);
}

// ---------------------------------------------------------------- main

int main(void) {
    static App app;
    App* a = &app;
    memset(a, 0, sizeof *a);
    a->mouse_note = -1;
    snprintf(a->status, sizeof a->status, "Press SPACE or REC to record a 24-bit WAV");

    fw_engine_init(&g_engine, FW_SAMPLE_RATE);
    FwPatch* p = &g_engine.patch;
    // Row 1: the synth voice. Row 2: its envelopes and the main mix.
    // Row 3: drums.
    add_panel(a, &p->kb.m, UI_FERN);
    add_panel(a, &p->vco.m, (Color){240, 170, 80, 255});
    add_panel(a, &p->noise.m, (Color){190, 190, 176, 255});
    add_panel(a, &p->mixer.m, (Color){120, 180, 225, 255});
    add_panel(a, &p->vcf.m, (Color){86, 204, 192, 255});
    add_panel(a, &p->fenv.m, (Color){182, 146, 232, 255})->row_break = true;
    add_panel(a, &p->vca.m, (Color){232, 124, 156, 255});
    add_panel(a, &p->aenv.m, (Color){182, 146, 232, 255});
    add_panel(a, &p->bus.m, UI_FERN)->tag = "SYNTH + KICK";
    Panel* kickp = add_panel(a, &p->kick.m, (Color){240, 122, 84, 255});
    kickp->row_break = true;
    kickp->tag = p->kick.model->name; // the sound model behind the knobs
    Panel* clockp = add_panel(a, &p->clock.m, UI_WARN);
    clockp->tag = "TEMPORARY";
    clockp->has_pad = true;
    clockp->rect.width += PAD_W + 8;
    clockp->rect.height = kickp->rect.height;
    layout_panels(a, 20, 72, WIN_W - 150);
    // OUTPUT: a tall column on the right, holding its knob and the meters.
    add_panel(a, &p->out.m, UI_FERN);
    Panel* outp = &a->panels[a->n_panels - 1];
    float bottom = 0;
    for (int i = 0; i < a->n_panels - 1; ++i)
        bottom = fmaxf(bottom, a->panels[i].rect.y + a->panels[i].rect.height);
    outp->rect = (Rectangle){WIN_W - 126, 72, 106, bottom - 72};
    const float piano_y = bottom + 24;

    // No VSYNC hint: on some drivers it fights SetTargetFPS and halves the
    // frame rate (measured 45 ms frames vs a steady 16.7 ms without it).
    SetConfigFlags(FLAG_MSAA_4X_HINT);
    InitWindow(WIN_W, WIN_H, "Fernwire");
    SetExitKey(KEY_NULL); // Esc must not quit mid-performance
    SetTargetFPS(60);

    a->audio_ok = fw_audio_start(FW_SAMPLE_RATE, PERIOD_FRAMES, fw_engine_render, &g_engine) == 0;

    // Smoke-test mode (FERNWIRE_SMOKE=shot.png): hold a note, record, save a
    // screenshot after ~1.5 s and exit. Exercises the whole live path.
    const char* smoke = getenv("FERNWIRE_SMOKE");
    int frame = 0;
    double t10 = 0.0, worst = 0.0;

    while (!WindowShouldClose()) {
        ui_begin(&a->ui);
        handle_note_keys(a);
        if (smoke) {
            if (frame == 10) toggle_record(a);
            a->key_down[12] = frame >= 10 && frame < 70; // C4
            a->key_down[19] = frame >= 30 && frame < 70; // G4 (last-note priority)
            if (frame == 12) fw_kick_trigger(&g_engine.patch.kick, 1.0f);
            if (frame == 40) fw_param_set_value(&g_engine.patch.clock.m.params[FW_CLOCK_P_RUN], 1.0f);
        }
        if (IsKeyPressed(KEY_SPACE)) toggle_record(a);
        fw_recorder_pump(&g_engine.rec);
        update_meters(a);

        BeginDrawing();
        ClearBackground(UI_BG);
        draw_top_bar(a);
        for (int i = 0; i < a->n_panels; ++i) {
            draw_panel(a, &a->panels[i], i);
            if (a->panels[i].has_pad) draw_kick_pad(a, &a->panels[i]);
        }
        draw_piano(a, 20, piano_y);
        sync_notes(a); // after the piano so mouse notes count this frame
        draw_meters(a, outp->rect.x + 16, outp->rect.y + 150, outp->rect.height - 222);

        const float tx = 20 + 15 * 42 + 24; // text to the right of the piano
        DrawText("PATCH", (int)tx, (int)piano_y, 10, UI_TEXT);
        DrawText("keyboard -> VCO (saw/pulse/tri) + noise -> mixer -> VCF -> VCA -> MIX", (int)tx,
                 (int)piano_y + 16, 10, UI_TEXT_DIM);
        DrawText("filter env -> VCF cutoff,  amp env -> VCA,  keyboard pitch -> VCF keytrack", (int)tx,
                 (int)piano_y + 30, 10, UI_TEXT_DIM);
        DrawText("test clock (trig + accent) -> KICK -> MIX -> OUTPUT", (int)tx, (int)piano_y + 44, 10,
                 UI_TEXT_DIM);
        DrawText("PLAY", (int)tx, (int)piano_y + 66, 10, UI_TEXT);
        DrawText("Z..M = C3..B3,  Q..I = C4..C5,  UP/DOWN octave,  1 = kick,  SPACE = record", (int)tx,
                 (int)piano_y + 82, 10, UI_TEXT_DIM);
        DrawText("knobs: drag (Shift = fine), wheel, double/right-click = default", (int)tx, (int)piano_y + 96,
                 10, UI_TEXT_DIM);
        if (!a->audio_ok) DrawText("No audio device: running silent.", (int)tx, (int)piano_y + 116, 20, UI_REC);
        EndDrawing();
        if (smoke && ++frame == 10) t10 = GetTime();
        if (smoke && frame > 10 && GetFrameTime() > worst) worst = GetFrameTime();
        if (smoke && frame == 90) TakeScreenshot(smoke);
        if (smoke && frame == 89)
            printf("smoke: frames 10..89 averaged %.2f ms (worst %.2f ms)\n", (GetTime() - t10) * 1000.0 / 79.0,
                   worst * 1000.0);
        if (smoke && frame == 100) {
            toggle_record(a);
            printf("smoke: audio=%s | %s\n", a->audio_ok ? "ok" : "FAILED", fw_audio_description());
            printf("smoke: %s\n", a->status);
            break;
        }
    }

    fw_audio_stop();
    if (fw_recorder_is_recording(&g_engine.rec)) fw_recorder_stop(&g_engine.rec);
    CloseWindow();
    return 0;
}
