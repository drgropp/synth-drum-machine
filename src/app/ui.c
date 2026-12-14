#include "app/ui.h"

#include <math.h>
#include <stdio.h>

#define KNOB_START_DEG 135.0f
#define KNOB_SWEEP_DEG 270.0f
#define DRAG_PIXELS_FULL 220.0f // pixels of drag for the whole range
#define DOUBLE_CLICK_S 0.35

static bool s_blocked;

void ui_set_blocked(bool blocked) { s_blocked = blocked; }
bool ui_blocked(void) { return s_blocked; }

void ui_begin(UiState* ui) {
    ui->hot = 0;
    ui->context_id = 0;
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) ui->active = 0;
}

void ui_text_centered(const char* text, float x, float y, int size, Color c) {
    DrawText(text, (int)(x - MeasureText(text, size) / 2.0f), (int)y, size, c);
}

static Vector2 polar(Vector2 c, float r, float deg) {
    float a = deg * (3.14159265f / 180.0f);
    return (Vector2){c.x + cosf(a) * r, c.y + sinf(a) * r};
}

bool ui_knob(UiState* ui, int id, Vector2 c, float radius, FwParam* p, Color accent) {
    const FwParamDesc* d = p->desc;
    const Vector2 mouse = GetMousePosition();
    const float dx = mouse.x - c.x, dy = mouse.y - c.y;
    const bool over = !s_blocked && dx * dx + dy * dy <= (radius + 6) * (radius + 6);
    const bool fine = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    float pos = fw_param_get_norm(p);
    const float def_pos = fw_param_unmap(d, d->def);

    if (over) ui->hot = id;
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        const double now = GetTime();
        if (ui->last_click_id == id && now - ui->last_click_time < DOUBLE_CLICK_S) {
            pos = def_pos;
            ui->last_click_id = 0;
        } else {
            ui->active = id;
            ui->drag_last_y = mouse.y;
            ui->last_click_id = id;
            ui->last_click_time = now;
        }
    }
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) ui->context_id = id;
    if (ui->active == id) {
        const float delta = ui->drag_last_y - mouse.y;
        ui->drag_last_y = mouse.y;
        pos += delta / DRAG_PIXELS_FULL * (fine ? 0.1f : 1.0f);
    }
    if (over) {
        const float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            float step = fine ? 0.004f : 0.025f;
            if (d->curve == FW_CURVE_STEP) step = 1.0f / (d->max - d->min); // one notch
            pos += wheel * step;
        }
    }
    if (pos < 0.0f) pos = 0.0f;
    if (pos > 1.0f) pos = 1.0f;
    if (pos != fw_param_get_norm(p)) fw_param_set_norm(p, pos);

    // Draw: body, track, value arc (from zero for bipolar params), pointer.
    const bool lit = over || ui->active == id;
    DrawCircleV(c, radius + 3, (Color){12, 14, 13, 255});
    DrawCircleV(c, radius, lit ? (Color){54, 60, 56, 255} : (Color){46, 51, 48, 255});
    DrawRing(c, radius + 4, radius + 7, KNOB_START_DEG, KNOB_START_DEG + KNOB_SWEEP_DEG, 28, (Color){50, 55, 52, 255});
    float from = 0.0f;
    if (d->min < 0.0f && d->max > 0.0f && d->curve != FW_CURVE_EXP) from = fw_param_unmap(d, 0.0f);
    float a0 = KNOB_START_DEG + KNOB_SWEEP_DEG * fminf(from, pos);
    float a1 = KNOB_START_DEG + KNOB_SWEEP_DEG * fmaxf(from, pos);
    if (a1 - a0 > 0.5f) DrawRing(c, radius + 4, radius + 7, a0, a1, 28, accent);
    const float ang = KNOB_START_DEG + KNOB_SWEEP_DEG * pos;
    DrawLineEx(polar(c, radius * 0.25f, ang), polar(c, radius - 2, ang), 3.0f, UI_TEXT);

    // Label under the knob, value under that.
    ui_text_centered(d->name, c.x, c.y + radius + 10, 10, lit ? UI_TEXT : UI_TEXT_DIM);
    char buf[32];
    fw_param_format(d, fw_param_map(d, pos), buf, sizeof buf);
    ui_text_centered(buf, c.x, c.y + radius + 23, 10, lit ? accent : UI_TEXT_DIM);
    return lit;
}

bool ui_toggle(UiState* ui, int id, Vector2 c, float radius, FwParam* p, Color accent) {
    bool on = fw_param_get_norm(p) > 0.5f;
    Rectangle r = {c.x - radius - 4, c.y - radius * 0.6f, 2 * radius + 8, radius * 1.2f};
    const bool over = !s_blocked && CheckCollisionPointRec(GetMousePosition(), r);
    if (over) ui->hot = id;
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        on = !on;
        fw_param_set_norm(p, on ? 1.0f : 0.0f);
    }
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) ui->context_id = id;
    DrawRectangleRounded(r, 0.5f, 8, on ? Fade(accent, 0.85f) : (Color){46, 51, 48, 255});
    DrawRectangleRoundedLinesEx(r, 0.5f, 8, 1.0f, over ? UI_TEXT_DIM : UI_PANEL_EDGE);
    const float knob_x = on ? r.x + r.width - r.height / 2 : r.x + r.height / 2;
    DrawCircleV((Vector2){knob_x, r.y + r.height / 2}, r.height / 2 - 3, on ? UI_BG : UI_TEXT_DIM);
    ui_text_centered(p->desc->name, c.x, c.y + radius + 10, 10, over ? UI_TEXT : UI_TEXT_DIM);
    ui_text_centered(on ? "on" : "off", c.x, c.y + radius + 23, 10, on ? accent : UI_TEXT_DIM);
    return on;
}

static bool button(Rectangle r, const char* text, Color fill, Color text_color, int size) {
    const bool over = !s_blocked && CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded(r, 0.3f, 6, over ? ColorBrightness(fill, 0.15f) : fill);
    DrawRectangleRoundedLinesEx(r, 0.3f, 6, 1.0f, UI_PANEL_EDGE);
    ui_text_centered(text, r.x + r.width / 2, r.y + (r.height - size) / 2 + 1, size, text_color);
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

bool ui_button(Rectangle r, const char* text, Color fill, Color text_color) {
    return button(r, text, fill, text_color, 20);
}

bool ui_button_small(Rectangle r, const char* text, Color fill, Color text_color) {
    return button(r, text, fill, text_color, 10);
}

static float db_to_frac(float db) {
    // -60 dB .. 0 dB -> 0 .. 1
    float f = (db + 60.0f) / 60.0f;
    return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
}

void ui_meter(Rectangle r, float level, float hold) {
    DrawRectangleRec(r, (Color){10, 11, 10, 255});
    const float db = level > 1e-6f ? 20.0f * log10f(level) : -120.0f;
    const float f = db_to_frac(db);
    // Segmented bar: green below -12 dB, amber to -3 dB, red above.
    const int segs = 40;
    const float seg_h = r.height / segs;
    for (int i = 0; i < segs; ++i) {
        const float seg_frac = (i + 0.5f) / segs;
        const float seg_db = seg_frac * 60.0f - 60.0f;
        Color col = seg_db > -3.0f ? UI_REC : (seg_db > -12.0f ? UI_WARN : UI_FERN);
        if (seg_frac > f) col = Fade(col, 0.12f);
        DrawRectangle((int)r.x + 1, (int)(r.y + r.height - (i + 1) * seg_h + 1), (int)r.width - 2,
                      (int)seg_h - 1, col);
    }
    if (hold > 1e-6f) {
        const float hf = db_to_frac(20.0f * log10f(hold));
        const float y = r.y + r.height * (1.0f - hf);
        DrawRectangle((int)r.x, (int)y - 1, (int)r.width, 2, UI_TEXT);
    }
}
