#include "app/analog.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/fastdraw.h"
#include "engine/registry.h"
#include "rlgl.h"

// ---------------------------------------------------------------- colours

static Color rgba(int r, int g, int b, int a) { return (Color){(unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a}; }
static Color mixc(Color a, Color b, float t) {
    return rgba((int)(a.r + (b.r - a.r) * t), (int)(a.g + (b.g - a.g) * t), (int)(a.b + (b.b - a.b) * t), (int)(a.a + (b.a - a.a) * t));
}
static Color with_a(Color c, float a) { return rgba(c.r, c.g, c.b, (int)(255 * fminf(1.0f, fmaxf(0.0f, a)))); }

#define AN_LEGEND rgba(226, 222, 206, 255) // printed text: warm off-white
#define AN_LEGEND_DIM rgba(196, 193, 180, 255)
#define AN_POINTER rgba(238, 234, 222, 255)
#define AN_HOLE rgba(9, 9, 10, 255)
#define AN_RACK rgba(11, 11, 12, 255)
#define AN_LCD rgba(255, 190, 96, 255) // backlit display text: amber
#define AN_LCD_DIM rgba(160, 112, 58, 255)

static uint32_t hash32(uint32_t x) {
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
    return x;
}
static float hash01(uint32_t x) { return (float)(hash32(x) >> 8) / 16777216.0f; }

// ---------------------------------------------------------------- textures and fonts

static Texture2D g_brushed, g_paint;
static bool g_have_tex;

// A white texture whose alpha is the grain: brushed = streaks along x,
// painted = a fine speckle. Drawn faintly over a panel (white, and black
// at another offset) it gives light and dark grain.
static Texture2D make_grain(int w, int h, bool brushed, uint32_t seed) {
    Color* px = MemAlloc((unsigned)(w * h) * sizeof *px);
    float* row = MemAlloc((unsigned)w * sizeof *row);
    for (int y = 0; y < h; ++y) {
        const float base = hash01(seed ^ (uint32_t)y * 0x9E3779B1u);
        for (int x = 0; x < w; ++x) row[x] = hash01(seed + (uint32_t)(y * w + x) * 0x85EBCA6Bu);
        for (int x = 0; x < w; ++x) {
            float v;
            if (brushed) { // blurred along x: streaks
                float acc = 0;
                for (int k = -12; k <= 12; ++k) acc += row[(x + k + w) % w];
                v = 0.5f * base + 0.5f * (acc / 25.0f - 0.5f) * 3.0f + 0.25f;
            } else {
                v = 0.65f * row[x] + 0.35f * base * 0.5f;
            }
            px[y * w + x] = rgba(255, 255, 255, (int)(255 * fminf(1.0f, fmaxf(0.0f, v))));
        }
    }
    Image im = {px, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    Texture2D t = LoadTextureFromImage(im);
    MemFree(px);
    MemFree(row);
    SetTextureWrap(t, TEXTURE_WRAP_REPEAT);
    SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
    return t;
}

#define AN_FONTS 24
typedef struct {
    int px;
    Font f;
    unsigned used;
} AnFont;
static AnFont g_fonts[AN_FONTS];
static unsigned g_font_clock;
static char g_font_path[512];
static int g_font_state; // 0 not looked for, 1 found, -1 none (default font)

static void find_font(void) {
    if (g_font_state) return;
    g_font_state = -1;
    const char* env = getenv("FERNWIRE_FONT");
    // An engineering-style sans first (it reads well small), then common ones.
    const char* const cand[] = {env, "C:/Windows/Fonts/bahnschrift.ttf", "C:/Windows/Fonts/segoeui.ttf",
                                "C:/Windows/Fonts/arial.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                "/System/Library/Fonts/Supplemental/Arial.ttf"};
    for (unsigned i = 0; i < sizeof cand / sizeof cand[0]; ++i)
        if (cand[i] && cand[i][0] && FileExists(cand[i])) {
            snprintf(g_font_path, sizeof g_font_path, "%s", cand[i]);
            g_font_state = 1;
            return;
        }
}

const char* an_font_name(void) {
    find_font();
    return g_font_state > 0 ? GetFileName(g_font_path) : "raylib default";
}

Font an_font(int px) {
    find_font();
    if (g_font_state < 0 || px < 4) return GetFontDefault();
    ++g_font_clock;
    AnFont* lru = &g_fonts[0];
    for (int i = 0; i < AN_FONTS; ++i) {
        if (g_fonts[i].px == px) {
            g_fonts[i].used = g_font_clock;
            return g_fonts[i].f;
        }
        if (g_fonts[i].used < lru->used) lru = &g_fonts[i];
    }
    // ASCII, Latin-1 and a few signs the labels use.
    static int cps[256 - 32 + 8];
    static int ncp;
    if (!ncp) {
        for (int c = 32; c < 256; ++c) cps[ncp++] = c;
        const int extra[] = {0x2212, 0x2013, 0x2014, 0x2192, 0x266F, 0x266D, 0x2026, 0x00B7};
        for (unsigned i = 0; i < sizeof extra / sizeof extra[0]; ++i) cps[ncp++] = extra[i];
    }
    Font f = LoadFontEx(g_font_path, px, cps, ncp);
    if (f.texture.id == 0) {
        g_font_state = -1; // unreadable: the default font from now on
        return GetFontDefault();
    }
    SetTextureFilter(f.texture, TEXTURE_FILTER_BILINEAR);
    if (lru->px) UnloadFont(lru->f);
    *lru = (AnFont){px, f, g_font_clock};
    return f;
}

// Whole-pixel spacing: every glyph lands on a pixel, so the 1x text stays sharp.
static float spacing_for(Font f, int px) { return f.texture.id == GetFontDefault().texture.id ? (float)(px / 10) : (px >= 14 ? 1.0f : 0.0f); }

float an_text_width(const char* t, int px) {
    const Font f = an_font(px);
    return MeasureTextEx(f, t, (float)px, spacing_for(f, px)).x;
}

void an_text(const char* t, float x, float y, int px, Color c) {
    if (!t || px < 4) return;
    const Font f = an_font(px);
    DrawTextEx(f, t, (Vector2){floorf(x + 0.5f), floorf(y + 0.5f)}, (float)px, spacing_for(f, px), c);
}

static void text_c(const char* t, float cx, float y, int px, Color c) { an_text(t, cx - an_text_width(t, px) / 2, y, px, c); }

void an_rack_free(void);

void an_init(void) {
    if (g_have_tex) return;
    g_brushed = make_grain(512, 256, true, 0xB2u);
    g_paint = make_grain(256, 256, false, 0x9Au);
    g_have_tex = true;
}

void an_shutdown(void) {
    if (g_have_tex) {
        UnloadTexture(g_brushed);
        UnloadTexture(g_paint);
        g_have_tex = false;
    }
    an_rack_free();
    for (int i = 0; i < AN_FONTS; ++i)
        if (g_fonts[i].px) UnloadFont(g_fonts[i].f);
    memset(g_fonts, 0, sizeof g_fonts);
}

// ---------------------------------------------------------------- static art

static const char* widget_text(const FwNode* n, const FwPanelWidget* w) {
    if (w->text) return w->text;
    const FwModuleClass* c = n->m->cls;
    switch (w->kind) {
    case FW_W_KNOB:
    case FW_W_KNOB_SMALL:
    case FW_W_SWITCH: return c->params[w->index].name;
    case FW_W_IN: return c->inputs[w->index].name;
    case FW_W_OUT: return c->outputs[w->index].name;
    default: return NULL;
    }
}

static Vector2 polar(Vector2 c, float rad, float deg) {
    const float a = deg * (3.14159265f / 180.0f);
    return (Vector2){c.x + cosf(a) * rad, c.y + sinf(a) * rad};
}

static void glow_at(Vector2 c, float r, Color inner, Color outer) { DrawCircleGradient(c, r, inner, outer); }

static void screw(Vector2 c, float s, uint32_t seed) {
    DrawCircleV((Vector2){c.x + 0.6f * s, c.y + 0.9f * s}, 4.3f * s, rgba(0, 0, 0, 120));
    DrawCircleV(c, 3.8f * s, rgba(96, 98, 102, 255));
    DrawCircleV(c, 3.3f * s, rgba(146, 148, 152, 255));
    glow_at((Vector2){c.x - 0.9f * s, c.y - 1.1f * s}, 2.3f * s, rgba(215, 217, 220, 200), rgba(146, 148, 152, 0));
    const float a = hash01(seed) * 180.0f; // the cross sits wherever it was screwed in
    for (int k = 0; k < 2; ++k) {
        const float d = a + k * 90.0f;
        DrawLineEx(polar(c, 2.4f * s, d), polar(c, 2.4f * s, d + 180), 0.95f * s, rgba(44, 44, 48, 255));
    }
}

static void recess(Rectangle r, float s, float round_, Color fill) {
    DrawRectangleRounded((Rectangle){r.x - 1.5f * s, r.y - 1.5f * s, r.width + 3 * s, r.height + 3 * s}, round_, 6, rgba(6, 6, 7, 255));
    DrawRectangleRounded(r, round_, 6, fill);
    DrawRectangleRec((Rectangle){r.x + 2 * s, r.y + r.height + 1.0f * s, r.width - 4 * s, 0.8f * s}, rgba(255, 255, 255, 26));
    DrawRectangleRec((Rectangle){r.x + 1 * s, r.y, r.width - 2 * s, 1.2f * s}, rgba(0, 0, 0, 120)); // shade at the top
}

// A small backlit display: dark amber glass in a recess, a faint gloss.
static void glass(Rectangle r, float s) {
    recess(r, s, 0.08f, rgba(14, 10, 6, 255));
    DrawRectangleGradientV((int)(r.x + 1 * s), (int)(r.y + 1 * s), (int)(r.width - 2 * s), (int)(r.height - 2 * s), rgba(40, 28, 14, 255),
                           rgba(20, 14, 8, 255));
    DrawRectangleRec((Rectangle){r.x + 2 * s, r.y + 1.5f * s, r.width - 4 * s, fminf(r.height * 0.35f, 6 * s)}, rgba(255, 230, 190, 10));
}

static void knob_art(Vector2 c, float s, FwKnobSize size) {
    const float r = fw_panel_knob_r(size);
    float t0, t1;
    fw_panel_knob_ring(size, &t0, &t1);
    // The printed scale: a groove for the value arc, and ticks.
    DrawRing(c, t0 * s, t1 * s, 135, 405, 48, rgba(10, 10, 11, 255));
    if (size != FW_KNOB_TRIM)
        for (int i = 0; i <= 10; ++i) {
            const float d = 135 + 27.0f * i;
            DrawLineEx(polar(c, (t1 + 0.8f) * s, d), polar(c, (t1 + (i % 5 == 0 ? 3.2f : 2.0f)) * s, d), 0.8f * s, rgba(150, 148, 138, 200));
        }
    // Soft shadow (light from the top left).
    DrawCircleV((Vector2){c.x + 1.2f * s, c.y + 2.0f * s}, (r + 2.6f) * s, rgba(0, 0, 0, 50));
    DrawCircleV((Vector2){c.x + 0.8f * s, c.y + 1.4f * s}, (r + 1.0f) * s, rgba(0, 0, 0, 120));
    if (size == FW_KNOB_TRIM) { // a small metal knob
        DrawCircleV(c, r * s, rgba(54, 56, 60, 255));
        DrawCircleV(c, (r - 1.2f) * s, rgba(88, 90, 95, 255));
        glow_at((Vector2){c.x - 0.25f * r * s, c.y - 0.3f * r * s}, 0.55f * r * s, rgba(170, 172, 178, 190), rgba(88, 90, 95, 0));
        DrawRing(c, (r - 1.2f) * s, r * s, 200, 340, 24, rgba(255, 255, 255, 36));
        return;
    }
    // Skirt, then the cap with its dome highlight.
    DrawCircleV(c, r * s, rgba(24, 25, 27, 255));
    DrawRing(c, (r - 1.2f) * s, r * s, 195, 345, 40, rgba(255, 255, 255, 34)); // the lip catching the light
    const float cap = r * 0.70f;
    DrawCircleV(c, (cap + 0.9f) * s, rgba(12, 12, 13, 255));
    DrawCircleV(c, cap * s, rgba(50, 52, 56, 255));
    for (int i = 0; i < 28; ++i) { // fluting round the cap's edge
        const float d = i * (360.0f / 28);
        DrawLineEx(polar(c, (cap - 1.6f) * s, d), polar(c, cap * s, d), 0.7f * s, rgba(30, 31, 34, 255));
    }
    DrawCircleV(c, (cap - 1.6f) * s, rgba(56, 58, 62, 255));
    glow_at((Vector2){c.x - 0.2f * cap * s, c.y - 0.25f * cap * s}, 0.6f * cap * s, rgba(112, 114, 120, 200), rgba(56, 58, 62, 0));
}

static void jack_art(Vector2 c, float s) {
    const float j = FW_JACK_R;
    DrawPoly((Vector2){c.x + 0.8f * s, c.y + 1.4f * s}, 6, (j + 2.6f) * s, 30, rgba(0, 0, 0, 110));
    DrawPoly(c, 6, (j + 2.2f) * s, 30, rgba(128, 131, 136, 255));
    DrawPolyLinesEx(c, 6, (j + 2.2f) * s, 30, 0.9f * s, rgba(70, 72, 76, 255));
    glow_at((Vector2){c.x - 2.5f * s, c.y - 3.0f * s}, (j - 1.0f) * s, rgba(196, 198, 202, 150), rgba(128, 131, 136, 0));
    DrawCircleV(c, (j - 1.6f) * s, rgba(84, 86, 90, 255)); // the threaded sleeve
    DrawRing(c, (j - 1.6f) * s, (j - 1.0f) * s, 0, 360, 40, rgba(60, 61, 64, 255));
    DrawCircleV(c, j * 0.56f * s, AN_HOLE);
    DrawRing(c, j * 0.30f * s, j * 0.38f * s, 0, 360, 24, rgba(40, 41, 44, 255));
}

void an_panel_art(const FwNode* n, float s, int w_px, int h_px, Color accent) {
    const FwPanelLayout* p = rk_panel(n->type);
    const FwFamily fam = fw_family_of(n->type);
    const float W = p->hp * FW_HP_PX, H = FW_PANEL_H;
    // Every translucent touch keeps the panel opaque: alpha = a + dst (1 - a).
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA, RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD, RL_FUNC_ADD);
    BeginBlendMode(BLEND_CUSTOM_SEPARATE);
    // The plate: dark paint with a hint of the family colour (utilities: brushed steel).
    const bool brushed = fam == FW_FAM_UTILITY;
    const Color base = brushed ? rgba(46, 48, 51, 255) : mixc(rgba(34, 35, 37, 255), accent, 0.07f);
    const Rectangle body = {1, 1, (float)w_px - 2, (float)h_px - 2};
    DrawRectangleGradientV((int)body.x, (int)body.y, (int)body.width, (int)body.height, mixc(base, WHITE, 0.035f), mixc(base, BLACK, 0.12f));
    const Texture2D g = brushed ? g_brushed : g_paint;
    const float gs = brushed ? 0.5f : 1.0f; // grain texels per texture pixel
    const float ox = hash01((uint32_t)n->id * 7u) * 400, oy = hash01((uint32_t)n->id * 13u) * 400;
    DrawTexturePro(g, (Rectangle){ox, oy, body.width * gs, body.height * (brushed ? 1.0f : gs)}, body, (Vector2){0, 0}, 0,
                   rgba(255, 255, 255, brushed ? 18 : 10));
    DrawTexturePro(g, (Rectangle){oy + 97, ox + 31, body.width * gs, body.height * (brushed ? 1.0f : gs)}, body, (Vector2){0, 0}, 0,
                   rgba(0, 0, 0, brushed ? 40 : 26));
    // Bevel: light top / left, dark bottom / right, a dark outline.
    DrawRectangleLinesEx(body, fmaxf(1.0f, 0.8f * s), rgba(8, 8, 9, 255));
    DrawRectangleRec((Rectangle){body.x + 1 * s, body.y + 0.8f * s, body.width - 2 * s, 0.9f * s}, rgba(255, 255, 255, 40));
    DrawRectangleRec((Rectangle){body.x + 0.8f * s, body.y + 1 * s, 0.9f * s, body.height - 2 * s}, rgba(255, 255, 255, 22));
    DrawRectangleRec((Rectangle){body.x + 1 * s, body.y + body.height - 1.7f * s, body.width - 2 * s, 0.9f * s}, rgba(0, 0, 0, 90));
    DrawRectangleRec((Rectangle){body.x + body.width - 1.7f * s, body.y + 1 * s, 0.9f * s, body.height - 2 * s}, rgba(0, 0, 0, 70));
    // The accent: a printed band under the title, and a thin line at the foot.
    DrawRectangleRec((Rectangle){15 * s, 27.2f * s, (W - 30) * s, 1.6f * s}, accent);
    DrawRectangleRec((Rectangle){15 * s, 28.8f * s, (W - 30) * s, 0.6f * s}, rgba(0, 0, 0, 90));
    DrawRectangleRec((Rectangle){15 * s, (H - 8.4f) * s, (W - 30) * s, 0.9f * s}, with_a(accent, 0.55f));
    // Mounting screws, on the rails.
    screw((Vector2){7.5f * s, 7.5f * s}, s, (uint32_t)n->id * 4u);
    screw((Vector2){(W - 7.5f) * s, 7.5f * s}, s, (uint32_t)n->id * 4u + 1);
    screw((Vector2){7.5f * s, (H - 7.5f) * s}, s, (uint32_t)n->id * 4u + 2);
    screw((Vector2){(W - 7.5f) * s, (H - 7.5f) * s}, s, (uint32_t)n->id * 4u + 3);

    for (int k = 0; k < p->n; ++k) {
        const FwPanelWidget* w = &p->w[k];
        const Vector2 c = {w->x * s, w->y * s};
        switch (w->kind) {
        case FW_W_KNOB:
        case FW_W_KNOB_SMALL: knob_art(c, s, fw_panel_knob_size(n->type, w)); break;
        case FW_W_SWITCH: {
            const Rectangle sr = {(w->x - FW_SWITCH_W / 2) * s, (w->y - FW_SWITCH_H / 2) * s, FW_SWITCH_W * s, FW_SWITCH_H * s};
            recess(sr, s, 0.35f, rgba(14, 14, 15, 255));
            break;
        }
        case FW_W_OUT: { // the darker inset plate (outputs stay boxed)
            const Rectangle box = {(w->x - FW_OUT_BOX_W / 2) * s, (w->y - FW_OUT_BOX_TOP) * s, FW_OUT_BOX_W * s,
                                   (FW_OUT_BOX_TOP + FW_OUT_BOX_BOTTOM) * s};
            recess(box, s, 0.22f, rgba(15, 15, 17, 255));
            DrawRectangleRoundedLinesEx(box, 0.22f, 6, 0.7f * s, with_a(accent, 0.45f));
            jack_art(c, s);
            break;
        }
        case FW_W_IN: jack_art(c, s); break;
        case FW_W_LIGHT:
            DrawCircleV(c, (FW_LIGHT_R + 2.4f) * s, rgba(96, 98, 102, 255)); // bezel
            DrawCircleV(c, (FW_LIGHT_R + 1.4f) * s, rgba(12, 12, 13, 255));
            break;
        case FW_W_METER:
        case FW_W_GRID:
        case FW_W_READOUT:
        case FW_W_GAMEPAD: {
            const float pad = w->kind == FW_W_GRID ? 3.0f : 0.0f;
            const Rectangle br = {(w->x - pad) * s, (w->y - pad) * s, (w->w + 2 * pad) * s, (w->h + 2 * pad) * s};
            if (w->kind == FW_W_READOUT || (w->kind == FW_W_GAMEPAD && w->index == FW_GPW_NAME)) {
                glass(br, s);
                break;
            }
            recess(br, s, w->kind == FW_W_GAMEPAD ? 0.12f : 0.05f, w->kind == FW_W_METER ? rgba(6, 6, 7, 255) : rgba(10, 11, 11, 255));
            if (w->kind == FW_W_GAMEPAD && (w->index == FW_GPW_LSTICK || w->index == FW_GPW_RSTICK)) {
                const Vector2 sc = {br.x + br.width / 2, br.y + br.height / 2};
                DrawRing(sc, br.width / 2 - 4 * s, br.width / 2 - 3 * s, 0, 360, 48, rgba(70, 72, 76, 255));
                DrawLineEx((Vector2){sc.x - 4 * s, sc.y}, (Vector2){sc.x + 4 * s, sc.y}, 0.8f * s, rgba(70, 72, 76, 255));
                DrawLineEx((Vector2){sc.x, sc.y - 4 * s}, (Vector2){sc.x, sc.y + 4 * s}, 0.8f * s, rgba(70, 72, 76, 255));
            }
            break;
        }
        case FW_W_SCALE: { // a chooser: a backlit display; RESEED: a push button with a bevel
            const Rectangle br = {w->x * s, w->y * s, w->w * s, w->h * s};
            if (w->index != FW_SCW_RESEED) {
                glass(br, s);
                break;
            }
            DrawRectangleRounded((Rectangle){br.x + 0.8f * s, br.y + 1.4f * s, br.width, br.height}, 0.25f, 6, rgba(0, 0, 0, 120));
            DrawRectangleRounded(br, 0.25f, 6, rgba(40, 42, 45, 255));
            DrawRectangleRounded((Rectangle){br.x + 1 * s, br.y + 1 * s, br.width - 2 * s, br.height * 0.5f}, 0.35f, 6, rgba(255, 255, 255, 16));
            DrawRectangleRoundedLinesEx(br, 0.25f, 6, 0.7f * s, rgba(8, 8, 9, 255));
            break;
        }
        case FW_W_PAD: { // a rubber pad
            const Rectangle pr = {w->x * s, w->y * s, w->w * s, w->h * s};
            DrawRectangleRounded((Rectangle){pr.x - 1.5f * s, pr.y - 1.5f * s, pr.width + 3 * s, pr.height + 3 * s}, 0.2f, 6, rgba(8, 8, 9, 255));
            DrawRectangleRounded((Rectangle){pr.x + 0.8f * s, pr.y + 1.6f * s, pr.width, pr.height}, 0.18f, 6, rgba(0, 0, 0, 110));
            DrawRectangleRounded(pr, 0.18f, 6, rgba(58, 55, 51, 255));
            DrawRectangleRounded((Rectangle){pr.x + 2 * s, pr.y + 1.5f * s, pr.width - 4 * s, pr.height * 0.45f}, 0.3f, 6, rgba(255, 255, 255, 14));
            DrawRectangleRec((Rectangle){pr.x + 4 * s, pr.y + pr.height - 2.2f * s, pr.width - 8 * s, 0.8f * s}, rgba(0, 0, 0, 60));
            break;
        }
        case FW_W_LABEL: break;
        }
    }
    EndBlendMode();
}

// ---------------------------------------------------------------- static text (1x)

// Where a widget's label goes (panel px: centre x, top y), 0 if it has none.
static int label_at(const FwNode* n, const FwPanelWidget* w, float* x, float* y) {
    if (!widget_text(n, w)) return 0;
    *x = w->x;
    switch (w->kind) {
    case FW_W_KNOB:
    case FW_W_KNOB_SMALL: {
        float t0, t1;
        fw_panel_knob_ring(fw_panel_knob_size(n->type, w), &t0, &t1);
        *y = w->y + t1 + 2.5f;
        return 1;
    }
    case FW_W_SWITCH: *y = w->y + FW_SWITCH_H / 2 + 3.5f; return 1;
    case FW_W_OUT: *y = w->y - FW_OUT_BOX_TOP + 2.0f; return 1;
    case FW_W_IN: *y = w->y - FW_JACK_R - 13; return 1;
    case FW_W_LIGHT: *y = w->y + FW_LIGHT_R + 4.5f; return 1;
    case FW_W_LABEL: *y = w->y - 4; return 1;
    default: return 0;
    }
}

// A label's size: 9 px at 100%, smaller (down to 7) where its neighbours on
// the same line are close, so dense panels don't run labels together.
static int label_px(const FwNode* n, const FwPanelLayout* p, int k, const char* t, float s) {
    float x, y;
    label_at(n, &p->w[k], &x, &y);
    float room = 1e9f; // panel px of width it may take
    const float W = p->hp * FW_HP_PX;
    room = fminf(room, 2 * fminf(x - 2, W - 2 - x));
    for (int j = 0; j < p->n; ++j) {
        float x2, y2;
        if (j == k || !label_at(n, &p->w[j], &x2, &y2) || fabsf(y2 - y) >= 9.0f) continue;
        room = fminf(room, fabsf(x2 - x) - 3.0f); // half the gap each, a little air between
    }
    int px = (int)lroundf(9 * s);
    const int lo = (int)lroundf(7 * s);
    while (px > lo && an_text_width(t, px) > room * s) --px;
    return px;
}

void an_panel_text(const FwNode* n, float s, Color accent) {
    const FwPanelLayout* p = rk_panel(n->type);
    const float W = p->hp * FW_HP_PX;
#define PX(sz) ((int)lroundf((sz) * s))
    // Engraved title: centred between the screws, shrunk to fit.
    float ts = 11.5f;
    while (ts > 7 && an_text_width(n->label, PX(ts)) > (W - 30) * s) ts -= 0.5f;
    const float tw = an_text_width(n->label, PX(ts)), tx = (W * s - tw) / 2, ty = 7.5f * s;
    an_text(n->label, tx, ty + fmaxf(1.0f, 0.8f * s), PX(ts), rgba(255, 255, 255, 34)); // the cut's lower edge catches light
    an_text(n->label, tx, ty - fmaxf(1.0f, 0.5f * s), PX(ts), rgba(0, 0, 0, 150));      // ... its upper edge is in shadow
    an_text(n->label, tx, ty, PX(ts), rgba(206, 202, 188, 255));
    if (p->tag) {
        const char* tag = p->tag(n->m);
        if (an_text_width(tag, PX(8)) < (W - 30) * s) text_c(tag, W / 2 * s, 18.5f * s, PX(8), accent);
    }
    for (int k = 0; k < p->n; ++k) {
        const FwPanelWidget* w = &p->w[k];
        const char* t = widget_text(n, w);
        float lx, ly;
        if (label_at(n, w, &lx, &ly)) { // knobs, switches, jacks, lights, labels
            int px = label_px(n, p, k, t, s);
            if (w->kind == FW_W_LIGHT || w->kind == FW_W_LABEL) px = px < PX(8) ? px : PX(8);
            text_c(t, lx * s, ly * s, px, w->kind == FW_W_OUT ? AN_LEGEND : AN_LEGEND_DIM);
            continue;
        }
        switch (w->kind) {
        case FW_W_KNOB:
        case FW_W_KNOB_SMALL:
        case FW_W_SWITCH:
        case FW_W_OUT:
        case FW_W_IN:
        case FW_W_LIGHT:
        case FW_W_LABEL: break;
        case FW_W_METER:
            text_c("L", (w->x + w->w * 0.25f) * s, (w->y + w->h + 3) * s, PX(8), AN_LEGEND_DIM);
            text_c("R", (w->x + w->w * 0.75f) * s, (w->y + w->h + 3) * s, PX(8), AN_LEGEND_DIM);
            break;
        case FW_W_GRID: {
            const char* hint = w->index == FW_GRID_STEP_SEQ ? "pitch / gate / accent / slide   (right-click a step: ratchet, probability)"
                               : w->index == FW_GRID_PADS
                                   ? "click: hit (higher = harder)   numpad: play, Ctrl = accent   right-click: MIDI learn, track"
                                   : "click: hit, drag: paint   right-click: accent, track length / mute / probability";
            const float hx = w->index == FW_GRID_PADS ? w->x + w->w / 2 + 70 : w->x + w->w / 2;
            text_c(hint, hx * s, (w->y + w->h + 6) * s, PX(7), AN_LEGEND_DIM);
            break;
        }
        case FW_W_GAMEPAD:
            if (w->index == FW_GPW_LSTICK || w->index == FW_GPW_RSTICK || w->index == FW_GPW_L2 || w->index == FW_GPW_R2) {
                const char* gt = w->index == FW_GPW_LSTICK ? "LEFT STICK" : w->index == FW_GPW_RSTICK ? "RIGHT STICK"
                                 : w->index == FW_GPW_L2   ? "L2" : "R2";
                text_c(gt, (w->x + w->w / 2) * s, (w->y + w->h + 3) * s, PX(7), AN_LEGEND_DIM);
            }
            break;
        case FW_W_SCALE: {
            const char* st = w->index == FW_SCW_RESEED ? "GROOVE" : w->index == FW_SCW_KBM ? "KEY MAPPING"
                             : strcmp(n->type->name, "TUNING") == 0 ? "TUNING" : "SCALE";
            text_c(st, (w->x + w->w / 2) * s, (w->y + w->h + 3) * s, PX(8), AN_LEGEND_DIM);
            break;
        }
        case FW_W_PAD:
            text_c(t ? t : "HIT", (w->x + w->w / 2) * s, (w->y + w->h / 2 - 7) * s, PX(12), AN_LEGEND);
            break;
        case FW_W_READOUT: break;
        }
    }
#undef PX
}

// ---------------------------------------------------------------- moving parts

void an_knob(const FwNode* n, const FwPanelWidget* w, Vector2 c, float z, float pos, float from, Color accent, bool hot) {
    const FwKnobSize size = fw_panel_knob_size(n->type, w);
    const float r = fw_panel_knob_r(size);
    float t0, t1;
    fw_panel_knob_ring(size, &t0, &t1);
    const float a0 = 135.0f + 270.0f * fminf(from, pos), a1 = 135.0f + 270.0f * fmaxf(from, pos);
    if (a1 - a0 > 0.5f) {
        fd_ring(c, (t0 - 0.8f) * z, (t1 + 0.8f) * z, a0, a1, with_a(accent, 0.22f)); // glow
        fd_ring(c, t0 * z, t1 * z, a0, a1, accent);
    }
    const float ang = 135.0f + 270.0f * pos;
    if (hot) fd_circle(c, r * z, rgba(255, 255, 255, 16));
    if (size == FW_KNOB_TRIM) {
        fd_line(polar(c, r * 0.15f * z, ang), polar(c, (r - 1.6f) * z, ang), fmaxf(1.4f, 2.0f * z), AN_POINTER);
        return;
    }
    // The pointer: printed on the cap and carried on down the skirt.
    const float cap = r * 0.70f, wl = fmaxf(1.5f, (size == FW_KNOB_LARGE ? 2.6f : 2.2f) * z);
    fd_line(polar(c, r * 0.22f * z, ang), polar(c, (cap - 1.8f) * z, ang), wl, AN_POINTER);
    fd_line(polar(c, (cap + 1.2f) * z, ang), polar(c, (r - 1.0f) * z, ang), wl * 0.8f, mixc(AN_POINTER, accent, 0.35f));
}

void an_switch(Vector2 c, float z, bool on, bool hot, Color accent) {
    const float w = FW_SWITCH_W * z, h = FW_SWITCH_H * z;
    const Rectangle slot = {c.x - w / 2, c.y - h / 2, w, h};
    if (on) DrawRectangleRec((Rectangle){slot.x + 1.5f * z, slot.y + 1.5f * z, w - 3 * z, h - 3 * z}, with_a(accent, 0.55f));
    // The slider: a ridged metal block at one end.
    const float bw = w * 0.52f;
    const Rectangle b = {on ? slot.x + w - bw - 1 * z : slot.x + 1 * z, slot.y + 1 * z, bw, h - 2 * z};
    DrawRectangleRec((Rectangle){b.x + 0.6f * z, b.y + 1.2f * z, b.width, b.height}, rgba(0, 0, 0, 110));
    DrawRectangleGradientV((int)b.x, (int)b.y, (int)b.width, (int)b.height, rgba(186, 188, 192, 255), rgba(104, 106, 110, 255));
    for (int i = 1; i <= 3; ++i) {
        const float x = b.x + b.width * i / 4.0f;
        DrawRectangleRec((Rectangle){x - 0.5f * z, b.y + 2 * z, fmaxf(1.0f, 0.9f * z), b.height - 4 * z}, rgba(60, 62, 66, 255));
    }
    if (hot) DrawRectangleLinesEx(slot, 1.0f, rgba(220, 220, 210, 120));
}

void an_light(Vector2 c, float z, float v, Color col) {
    const float R = FW_LIGHT_R * z;
    v = fminf(1.0f, fmaxf(0.0f, v));
    if (v > 0.03f) {
        fd_circle(c, R * 3.0f, with_a(col, 0.10f * v));
        fd_circle(c, R * 1.9f, with_a(col, 0.22f * v));
    }
    const Color off = mixc(rgba(16, 16, 17, 255), col, 0.22f);
    fd_circle(c, R, mixc(off, col, v));
    if (v > 0.5f) fd_circle(c, R * 0.5f, with_a(mixc(col, WHITE, 0.6f), (v - 0.5f) * 1.6f)); // the hot core
    fd_circle((Vector2){c.x - R * 0.35f, c.y - R * 0.38f}, R * 0.32f, rgba(255, 255, 255, 120)); // the lens
}

// ---------------------------------------------------------------- the rack

// A rail is static art too: one strip, the rack area's width plus a hole
// pitch, drawn into a texture when the zoom or the width changes and laid
// down at each rail (shifted by the scroll, modulo the pitch).
static RenderTexture2D g_rail;
static float g_rail_zoom;
static int g_rail_w, g_rail_h;

static void rail_strip(int w, float rail, float pitch, float z) {
    // (y from the top of the texture; drawn flipped back below)
    DrawRectangleGradientV(0, 0, w, (int)ceilf(rail), rgba(104, 106, 110, 255), rgba(58, 60, 64, 255));
    DrawRectangle(0, 0, w, (int)fmaxf(1, z), rgba(150, 152, 156, 255));
    DrawRectangle(0, (int)(rail - fmaxf(1, z)), w, (int)fmaxf(1, z), rgba(24, 25, 27, 255));
    DrawRectangle(0, (int)(rail * 0.5f - 0.5f * z), w, (int)fmaxf(1, 1.0f * z), rgba(40, 41, 44, 255));
    if (z < 0.3f) return;
    for (float x = pitch * 0.5f; x < w + pitch; x += pitch) {
        const Rectangle hole = {x - 2.4f * z, rail * 0.5f - 2.4f * z, 4.8f * z, 4.8f * z};
        DrawRectangleRec((Rectangle){hole.x, hole.y + 0.8f * z, hole.width, hole.height}, rgba(150, 152, 156, 140));
        DrawRectangleRec(hole, AN_HOLE);
    }
}

void an_rack_prepare(RkRect area, const RkView* v) {
    const float z = v->zoom, pitch = 2 * FW_HP_PX * z;
    const int w = (int)ceilf(area.w + 2 * pitch), h = (int)ceilf(13.0f * z);
    if (g_rail.id && g_rail_zoom == z && g_rail_w == w && g_rail_h == h) return;
    if (g_rail.id) UnloadRenderTexture(g_rail);
    g_rail = LoadRenderTexture(w, h > 0 ? h : 1);
    g_rail_zoom = z, g_rail_w = w, g_rail_h = h;
    BeginTextureMode(g_rail);
    ClearBackground(BLANK);
    rail_strip(w, 13.0f * z, pitch, z);
    EndTextureMode();
}

void an_rack(RkRect area, const RkView* v) {
    const float z = v->zoom;
    DrawRectangle((int)area.x, (int)area.y, (int)area.w, (int)area.h, AN_RACK);
    if (!g_rail.id) return;
    const float row_h = FW_PANEL_H * z, rail = 13.0f * z, pitch = 2 * FW_HP_PX * z;
    const RkVec top = rk_to_world(v, (RkVec){area.x, area.y});
    const int first = (int)floorf(top.y / FW_PANEL_H);
    // Holes every 2 HP, lined up with the panels' grid: the strip starts at a hole pitch boundary.
    const float gx = rk_to_screen(v, (RkVec){0, 0}).x;
    float x0 = gx + floorf((area.x - gx) / pitch) * pitch;
    for (int row = first < 0 ? 0 : first; row <= first + (int)(area.h / row_h) + 1; ++row) {
        const float y = rk_to_screen(v, (RkVec){0, row * FW_PANEL_H}).y;
        for (int e = 0; e < 2; ++e) {
            const float ry = e ? y + row_h - rail - 1 * z : y + 1 * z;
            DrawTextureRec(g_rail.texture, (Rectangle){0, 0, (float)g_rail_w, -(float)g_rail_h}, (Vector2){floorf(x0), floorf(ry)}, WHITE);
        }
    }
}

void an_rack_free(void) {
    if (g_rail.id) UnloadRenderTexture(g_rail);
    g_rail.id = 0;
}

// ---------------------------------------------------------------- cables

static Vector2 off(Vector2 p, float dx, float dy) { return (Vector2){p.x + dx, p.y + dy}; }

void an_cable_pass(int pass, Vector2 a, Vector2 c1, Vector2 c2, Vector2 b, float thick, float z, Color col, float opacity) {
    const unsigned char al = col.a;
    switch (pass) {
    case 0: { // a soft shadow on the panels below
        const Color sh = rgba(0, 0, 0, (int)(70 * opacity));
        const float dx = 2.0f * z, dy = 5.0f * z;
        fd_bezier(off(a, dx, dy), off(c1, dx, dy), off(c2, dx, dy), off(b, dx, dy), thick * 1.25f, sh);
        break;
    }
    case 1: fd_bezier(a, c1, c2, b, thick, rgba(col.r / 3, col.g / 3, col.b / 3, al)); break; // the jacket's edge
    case 2: fd_bezier(a, c1, c2, b, thick * 0.74f, col); break;
    case 3: { // gloss: a highlight along the upper side
        const Color hi = rgba(col.r + (255 - col.r) / 2, col.g + (255 - col.g) / 2, col.b + (255 - col.b) / 2, (int)(al * 0.55f));
        const float dy = -thick * 0.18f;
        fd_bezier(off(a, 0, dy), off(c1, 0, dy), off(c2, 0, dy), off(b, 0, dy), thick * 0.2f, hi);
        break;
    }
    case 4: // plug bodies at both ends
        for (int e = 0; e < 2; ++e) {
            const Vector2 p = e ? b : a;
            fd_circle(off(p, 1.2f * z, 2.2f * z), 9.4f * z, rgba(0, 0, 0, (int)(90 * opacity)));
            fd_circle(p, 8.6f * z, rgba(col.r / 3, col.g / 3, col.b / 3, al));
            fd_circle(p, 7.6f * z, col);
            fd_ring(p, 4.6f * z, 5.6f * z, 0, 360, rgba(col.r * 2 / 3, col.g * 2 / 3, col.b * 2 / 3, al));
            fd_circle(p, 4.6f * z, rgba(col.r * 5 / 6, col.g * 5 / 6, col.b * 5 / 6, al));
            fd_circle(off(p, -2.4f * z, -2.6f * z), 2.2f * z,
                      rgba(col.r + (255 - col.r) * 2 / 3, col.g + (255 - col.g) * 2 / 3, col.b + (255 - col.b) * 2 / 3, (int)(al * 0.7f)));
        }
        break;
    }
}

// ---------------------------------------------------------------- windows: steps, pads, meter, displays

static Color dim_of(Color c, float k) { return rgba((int)(c.r * k), (int)(c.g * k), (int)(c.b * k), c.a); }

void an_step_key(Rectangle c, float z, bool beat, bool in_length, Color lit, float lit_a, bool play) {
    // A small square key: bevelled body; lit, its face glows in the LED colour.
    const Color body = !in_length ? rgba(24, 25, 27, 255) : beat ? rgba(52, 54, 58, 255) : rgba(42, 44, 47, 255);
    DrawRectangleRec(c, body);
    DrawRectangleRec((Rectangle){c.x, c.y, c.width, fmaxf(1.0f, 1.0f * z)}, rgba(255, 255, 255, in_length ? 30 : 12));
    DrawRectangleRec((Rectangle){c.x, c.y + c.height - fmaxf(1.0f, 1.2f * z), c.width, fmaxf(1.0f, 1.2f * z)}, rgba(0, 0, 0, 110));
    if (lit_a > 0.01f) {
        const float in = fmaxf(1.0f, 1.6f * z);
        DrawRectangleRec((Rectangle){c.x - in, c.y - in, c.width + 2 * in, c.height + 2 * in}, with_a(lit, 0.16f * lit_a)); // glow
        DrawRectangleRec((Rectangle){c.x + in * 0.5f, c.y + in * 0.5f, c.width - in, c.height - in}, with_a(mixc(body, lit, 0.85f), lit_a));
        DrawRectangleRec((Rectangle){c.x + c.width * 0.25f, c.y + c.height * 0.22f, c.width * 0.5f, c.height * 0.3f},
                         with_a(mixc(lit, WHITE, 0.45f), 0.55f * lit_a)); // the hot middle
    }
    if (play) { // the playhead: a warm white LED edge
        const float t = fmaxf(1.0f, 1.6f * z);
        const Color pc = rgba(255, 240, 210, 230);
        DrawRectangleRec((Rectangle){c.x - t, c.y - t, c.width + 2 * t, t}, pc);
        DrawRectangleRec((Rectangle){c.x - t, c.y + c.height, c.width + 2 * t, t}, pc);
        DrawRectangleRec((Rectangle){c.x - t, c.y, t, c.height}, pc);
        DrawRectangleRec((Rectangle){c.x + c.width, c.y, t, c.height}, pc);
    }
}

void an_pitch_leds(Rectangle c, float z, int pitch, int pitch_max, bool on, float alpha, Color col, bool play) {
    // A column of LEDs up (or down) from the middle: one per step of a
    // fixed share of the range.
    DrawRectangleRec(c, rgba(14, 14, 15, 255));
    const float mid = c.y + c.height / 2, seg = fmaxf(2.0f, 3.0f * z), gap = fmaxf(1.0f, 1.0f * z);
    const int n = (int)((c.height / 2) / (seg + gap));
    const float frac = pitch_max ? (float)pitch / (float)pitch_max : 0.0f;
    const int lit = (int)ceilf(fabsf(frac) * n - 0.001f);
    for (int i = 0; i < n; ++i)
        for (int e = 0; e < 2; ++e) {
            const bool is = (e == 0) == (pitch >= 0) && i < lit;
            const float y = e == 0 ? mid - gap / 2 - (i + 1) * (seg + gap) + gap : mid + gap / 2 + i * (seg + gap);
            const Color cc = is ? with_a(on ? col : rgba(170, 168, 156, 255), on ? alpha : 0.5f) : rgba(30, 32, 30, 255);
            DrawRectangleRec((Rectangle){c.x + 2 * z, y, c.width - 4 * z, seg}, cc);
        }
    DrawRectangleRec((Rectangle){c.x, mid - 0.5f, c.width, 1}, rgba(90, 88, 80, 255));
    if (play) DrawRectangleLinesEx((Rectangle){c.x - 1, c.y - 1, c.width + 2, c.height + 2}, fmaxf(1.0f, 1.4f * z), rgba(255, 240, 210, 200));
}

void an_pad(Rectangle c, float z, bool jack, float flash, Color flash_col, int edge, float pulse) {
    // A rubber pad: soft body, a sheen at the top; hit, it lights from inside.
    DrawRectangleRounded((Rectangle){c.x + 0.6f * z, c.y + 1.4f * z, c.width, c.height}, 0.14f, 4, rgba(0, 0, 0, 120));
    const Color body = jack ? rgba(60, 57, 52, 255) : rgba(48, 47, 45, 255);
    DrawRectangleRounded(c, 0.14f, 4, body);
    DrawRectangleRounded((Rectangle){c.x + 2 * z, c.y + 1.5f * z, c.width - 4 * z, c.height * 0.4f}, 0.25f, 4, rgba(255, 255, 255, 12));
    if (flash > 0.01f) {
        DrawRectangleRounded(c, 0.14f, 4, with_a(flash_col, 0.75f * flash));
        DrawRectangleRounded((Rectangle){c.x + c.width * 0.2f, c.y + c.height * 0.2f, c.width * 0.6f, c.height * 0.6f}, 0.4f, 4,
                             with_a(mixc(flash_col, WHITE, 0.5f), 0.45f * flash));
    }
    const Color ec = edge == 2 ? with_a(rgba(127, 184, 224, 255), 0.4f + 0.6f * pulse) : edge == 1 ? rgba(255, 244, 220, 255) : rgba(20, 20, 21, 255);
    DrawRectangleRoundedLinesEx(c, 0.14f, 4, edge ? 2.0f * z : fmaxf(1.0f, z), ec);
}

static float meter_frac(float db) {
    const float f = (db + 60.0f) / 60.0f; // -60 .. 0 dB (as the FLAT meter)
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

void an_meter(Rectangle r, float level, float hold, float z) {
    // An LED ladder: green to -12 dB, amber to -3, red above; the peak hold LED stays lit.
    const float f = meter_frac(level > 1e-6f ? 20.0f * log10f(level) : -120.0f);
    const float hf = hold > 1e-6f ? meter_frac(20.0f * log10f(hold)) : -1.0f;
    const int segs = 24;
    const float sh = r.height / segs, gap = fmaxf(1.0f, 1.4f * z);
    for (int i = 0; i < segs; ++i) {
        const float sf = (i + 0.5f) / segs, sdb = sf * 60.0f - 60.0f;
        const Color col = sdb > -3.0f ? rgba(240, 70, 56, 255) : sdb > -12.0f ? rgba(244, 184, 64, 255) : rgba(110, 222, 110, 255);
        const bool on = sf <= f || (hf >= 0 && fabsf(sf - hf) < 0.5f / segs);
        const Rectangle led = {r.x + 1.5f * z, r.y + r.height - (i + 1) * sh + gap / 2, r.width - 3 * z, sh - gap};
        if (on) {
            DrawRectangleRec((Rectangle){led.x - 1.2f * z, led.y - 1.0f * z, led.width + 2.4f * z, led.height + 2.0f * z}, with_a(col, 0.18f));
            DrawRectangleRec(led, col);
            DrawRectangleRec((Rectangle){led.x, led.y, led.width, fmaxf(1.0f, led.height * 0.35f)}, with_a(mixc(col, WHITE, 0.5f), 0.6f));
        } else {
            DrawRectangleRec(led, dim_of(col, 0.16f));
        }
    }
}

void an_display_text(const char* t, float cx, float y, int px, bool bright) {
    if (!t) return;
    an_text(t, cx - an_text_width(t, px) / 2, y, px, bright ? AN_LCD : AN_LCD_DIM);
}

void an_value_tag(Vector2 knob, float above, const char* t, Color accent) {
    // A small hardware display on a stalk over the knob: bezel, amber glass, digits.
    const int px = 12;
    const float tw = an_text_width(t, px), w = tw + 12, h = 18;
    const Rectangle r = {floorf(knob.x - w / 2), floorf(knob.y - above - h - 5), w, h};
    DrawTriangle((Vector2){knob.x, r.y + h + 5}, (Vector2){knob.x + 5, r.y + h - 0.5f}, (Vector2){knob.x - 5, r.y + h - 0.5f}, rgba(6, 6, 7, 240));
    DrawRectangleRec((Rectangle){r.x - 2, r.y - 2, r.width + 4, r.height + 4}, rgba(6, 6, 7, 240));
    DrawRectangleGradientV((int)r.x, (int)r.y, (int)r.width, (int)r.height, rgba(44, 31, 15, 255), rgba(22, 15, 8, 255));
    DrawRectangleRec((Rectangle){r.x, r.y + r.height - 2, r.width, 2}, with_a(accent, 0.8f));
    an_text(t, r.x + 6, r.y + 2, px, AN_LCD);
}

// ---------------------------------------------------------------- label check (smoke)

typedef struct {
    float x0, y0, x1, y1;
    int widget;
    const char* what;
} LRect;

static const char* type_widget_text(const FwModuleType* t, const FwPanelWidget* w) {
    if (w->text) return w->text;
    const FwModuleClass* c = t->cls;
    switch (w->kind) {
    case FW_W_KNOB:
    case FW_W_KNOB_SMALL:
    case FW_W_SWITCH: return c->params[w->index].name;
    case FW_W_IN: return c->inputs[w->index].name;
    case FW_W_OUT: return c->outputs[w->index].name;
    default: return NULL;
    }
}

// The longest of a choice param's names ("|before|after|both").
static void longest_choice(const char* unit, char* out, int len) {
    out[0] = '\0';
    if (!unit || unit[0] != '|') return;
    const char* p = unit + 1;
    while (*p) {
        const char* e = strchr(p, '|');
        const int n = e ? (int)(e - p) : (int)strlen(p);
        if (n < len && n > (int)strlen(out)) memcpy(out, p, (size_t)n), out[n] = '\0';
        if (!e) break;
        p = e + 1;
    }
}

int an_check_labels(int flat, char* report, int cap) {
    static LRect lr[256];
    static char choice_buf[64][24];
    int problems = 0, used = 0;
    if (cap > 0) report[0] = '\0';
    for (int ti = 0; ti < fw_registry_count(); ++ti) {
        const FwModuleType* t = fw_registry_at(ti);
        const FwPanelLayout* p = rk_panel(t);
        const FwNode fake = {.type = t, .m = NULL};
        FwModule mod = {.cls = t->cls};
        FwNode node = fake;
        node.m = &mod;
        const float W = p->hp * FW_HP_PX;
        int nl = 0, nc = 0;
        // Text: labels and choice names, as drawn at 100%.
        for (int k = 0; k < p->n && nl < 250; ++k) {
            const FwPanelWidget* w = &p->w[k];
            const char* txt = type_widget_text(t, w);
            float x = 0, y = 0, px = 8, tw = 0;
            if (txt && label_at(&node, w, &x, &y)) {
                if (flat) { // FLAT: the default font at 8 (lights 7), drawn at 2x
                    px = w->kind == FW_W_LIGHT ? 7 : 8;
                    tw = MeasureText(txt, (int)(px * 2)) / 2.0f;
                    if (w->kind == FW_W_KNOB || w->kind == FW_W_KNOB_SMALL) {
                        float t0, t1;
                        fw_panel_knob_ring(fw_panel_knob_size(t, w), &t0, &t1);
                        y = w->y + t1 + 3;
                    } else if (w->kind == FW_W_SWITCH) y = w->y + FW_SWITCH_H / 2 + 4;
                    else if (w->kind == FW_W_OUT) y = w->y - FW_OUT_BOX_TOP + 3;
                    else if (w->kind == FW_W_IN) y = w->y - FW_JACK_R - 11;
                    else if (w->kind == FW_W_LIGHT) y = w->y + FW_LIGHT_R + 4;
                    else y = w->y - 4;
                } else {
                    const int ip = label_px(&node, p, k, txt, 1.0f);
                    px = (float)((w->kind == FW_W_LIGHT || w->kind == FW_W_LABEL) && ip > 8 ? 8 : ip);
                    tw = an_text_width(txt, (int)px);
                }
                lr[nl++] = (LRect){x - tw / 2, y, x + tw / 2, y + px * 0.8f, k, txt};
            }
            if (w->kind == FW_W_SCALE && nl < 250) { // the caption under a chooser / RESEED (both themes: 8 px at y + h + 3)
                const char* st = w->index == FW_SCW_RESEED ? "GROOVE" : w->index == FW_SCW_KBM ? "KEY MAPPING"
                                 : strcmp(t->name, "TUNING") == 0 ? "TUNING" : "SCALE";
                const float sw = flat ? MeasureText(st, 16) / 2.0f : an_text_width(st, 8);
                const float sx = w->x + w->w / 2.0f, sy = w->y + w->h + 3;
                lr[nl++] = (LRect){sx - sw / 2, sy, sx + sw / 2, sy + 8 * 0.8f, k, st};
            }
            // A choice param's current name, over its knob / switch (the longest it can be).
            const FwParamDesc* d = (w->kind == FW_W_KNOB || w->kind == FW_W_KNOB_SMALL || w->kind == FW_W_SWITCH) ? &t->cls->params[w->index] : NULL;
            const bool shows = d && ((w->kind == FW_W_SWITCH && d->unit && d->unit[0] == '|') || w->show_choice);
            if (shows && nc < 64) {
                longest_choice(d->unit, choice_buf[nc], sizeof choice_buf[nc]);
                if (choice_buf[nc][0]) {
                    const float cpx = flat ? 7.0f : 8.0f; // (7.5 rounds to 8 at 100%)
                    const float cw = flat ? MeasureText(choice_buf[nc], 7) : an_text_width(choice_buf[nc], 8);
                    float top;
                    if (w->kind == FW_W_SWITCH) top = w->y - FW_SWITCH_H / 2 - cpx - (flat ? 2 : 3);
                    else {
                        float t0, t1;
                        fw_panel_knob_ring(fw_panel_knob_size(t, w), &t0, &t1);
                        top = w->y - (t1 + 3) - cpx;
                    }
                    float cx0 = w->x - cw / 2; // (knobs: kept inside the panel, as drawn)
                    if (w->kind != FW_W_SWITCH) cx0 = fmaxf(2.0f, fminf(cx0, W - 2 - cw));
                    lr[nl++] = (LRect){cx0, top, cx0 + cw, top + cpx * 0.8f, k, choice_buf[nc]};
                    ++nc;
                }
            }
        }
        const int n_text = nl;
        // Widgets, as far as they're drawn (knobs to their ring).
        for (int k = 0; k < p->n && nl < 256; ++k) {
            const FwPanelWidget* w = &p->w[k];
            float x, y, wd, ht;
            fw_panel_widget_rect(t, w, &x, &y, &wd, &ht);
            if (w->kind == FW_W_KNOB || w->kind == FW_W_KNOB_SMALL) {
                float t0, t1;
                fw_panel_knob_ring(fw_panel_knob_size(t, w), &t0, &t1);
                x = w->x - t1, y = w->y - t1, wd = ht = 2 * t1;
            } else if (w->kind == FW_W_IN) {
                x = w->x - (FW_JACK_R + 2.2f), y = w->y - (FW_JACK_R + 2.2f), wd = ht = 2 * (FW_JACK_R + 2.2f);
            } else if (w->kind == FW_W_LABEL) {
                continue;
            }
            lr[nl++] = (LRect){x, y, x + wd, y + ht, k, NULL};
        }
        for (int i = 0; i < n_text; ++i) {
            const LRect* a = &lr[i];
            char line[160] = "";
            if (a->x0 < 1.5f || a->x1 > W - 1.5f) snprintf(line, sizeof line, "%s: \"%s\" leaves the panel\n", t->name, a->what);
            for (int j = 0; j < nl && !line[0]; ++j) {
                const LRect* b = &lr[j];
                if (j == i || b->widget == a->widget || (j < n_text && j < i)) continue;
                const float ox = fminf(a->x1, b->x1) - fmaxf(a->x0, b->x0), oy = fminf(a->y1, b->y1) - fmaxf(a->y0, b->y0);
                if (ox > 0.5f && oy > 0.5f) {
                    const FwPanelWidget* bw = &p->w[b->widget];
                    const char* bn = b->what ? b->what : type_widget_text(t, bw);
                    snprintf(line, sizeof line, "%s: \"%s\" on %s \"%s\"\n", t->name, a->what, b->what ? "text" : "widget", bn ? bn : "?");
                }
            }
            if (line[0]) {
                ++problems;
                const int l = (int)strlen(line);
                if (used + l < cap) memcpy(report + used, line, (size_t)l + 1), used += l;
            }
        }
    }
    return problems;
}
