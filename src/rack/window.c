#include "rack/window.h"

#include <stdio.h>

static float width_of(const RkBarItem* it, const RkBarSlot* s) { return s->brief ? it->brief : it->full; }

static float total(const RkBarItem* it, const RkBarSlot* out, int n) {
    float t = 0;
    for (int i = 0; i < n; ++i)
        if (out[i].show) t += width_of(&it[i], &out[i]);
    return t;
}

// The next item to give way: the lowest priority, the rightmost of equals.
static int next_to(const RkBarItem* it, const RkBarSlot* out, int n, int hiding) {
    int pick = -1;
    for (int i = 0; i < n; ++i) {
        if (!out[i].show) continue;
        if (hiding ? it[i].prio >= RK_BAR_KEEP : (out[i].brief || it[i].brief <= 0)) continue;
        if (pick < 0 || it[i].prio <= it[pick].prio) pick = i;
    }
    return pick;
}

int rk_bar_layout(const RkBarItem* it, int n, float x0, float x1, float more_w, RkBarSlot* out, float* more_x) {
    for (int i = 0; i < n; ++i) out[i] = (RkBarSlot){1, 0, 0};
    const float room = x1 - x0;
    int hidden = 0;
    while (total(it, out, n) > room) { // shorter forms first
        const int k = next_to(it, out, n, 0);
        if (k < 0) break;
        out[k].brief = 1;
    }
    if (total(it, out, n) > room) // then the "..." button needs its room too
        while (total(it, out, n) > room - more_w) {
            const int k = next_to(it, out, n, 1);
            if (k < 0) break;
            out[k].show = 0;
            out[k].brief = 0; // shown in full in the menu
            ++hidden;
        }
    float x = x0;
    for (int i = 0; i < n; ++i) {
        out[i].x = x;
        if (out[i].show) x += width_of(&it[i], &out[i]);
    }
    if (more_x) *more_x = x;
    return hidden;
}

RkBottom rk_bottom_layout(float win_w, float win_h, float top_h, float piano_h, int want, float help_full,
                          float help_brief) {
    RkBottom b = {0, 40.0f, 0, 0};
    if (!want || win_h - top_h - piano_h < RK_RACK_MIN_H) return b;
    b.piano = 1;
    // 15 white keys from x 16, 40 px each when there is room, down to 24.
    const float kw = (win_w - 32.0f) / 15.0f;
    b.key_w = kw >= 40.0f ? 40.0f : (kw < 24.0f ? 24.0f : kw);
    b.help_x = 16.0f + 15.0f * b.key_w + 24.0f;
    const float room = win_w - b.help_x - 12.0f;
    b.help = room >= help_full ? 2 : room >= help_brief ? 1 : 0;
    return b;
}

int rk_win_parse(const char* s, RkWinGeom* g) {
    int x, y, w, h, m;
    if (!s || sscanf(s, "%d %d %d %d %d", &x, &y, &w, &h, &m) != 5 || w <= 0 || h <= 0) return -1;
    *g = (RkWinGeom){x, y, w, h, m != 0};
    return 0;
}

void rk_win_format(const RkWinGeom* g, char* buf, int len) {
    snprintf(buf, (size_t)len, "%d %d %d %d %d", g->x, g->y, g->w, g->h, g->maximized ? 1 : 0);
}

static int overlap(int a0, int a1, int b0, int b1) {
    const int lo = a0 > b0 ? a0 : b0, hi = a1 < b1 ? a1 : b1;
    return hi > lo ? hi - lo : 0;
}

#define GRAB_W 120 // this much of the top strip must be on one monitor
#define GRAB_H 24

int rk_win_reachable(const RkWinGeom* g, const RkMonitor* mon, int n_mon) {
    if (g->w <= 0 || g->h <= 0) return 0;
    const int need = g->w < GRAB_W ? g->w : GRAB_W;
    for (int i = 0; i < n_mon; ++i) {
        const RkMonitor* m = &mon[i];
        if (overlap(g->x, g->x + g->w, m->x, m->x + m->w) >= need &&
            overlap(g->y, g->y + GRAB_H, m->y, m->y + m->h) >= GRAB_H)
            return 1;
    }
    return 0;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// The monitor that holds most of the window's top strip (-1: none).
static int monitor_of(const RkWinGeom* g, const RkMonitor* mon, int n_mon) {
    int best = -1, best_a = 0;
    for (int i = 0; i < n_mon; ++i) {
        const int a = overlap(g->x, g->x + g->w, mon[i].x, mon[i].x + mon[i].w) *
                      overlap(g->y, g->y + GRAB_H, mon[i].y, mon[i].y + mon[i].h);
        if (a > best_a) best = i, best_a = a;
    }
    return best;
}

RkWinGeom rk_win_place(const RkWinGeom* saved, const RkMonitor* mon, int n_mon, int home, int def_w, int def_h) {
    RkWinGeom g = {0, 0, def_w, def_h, 0};
    if (saved && saved->w > 0 && saved->h > 0) g = *saved;
    g.w = g.w < RK_WIN_MIN_W ? RK_WIN_MIN_W : g.w;
    g.h = g.h < RK_WIN_MIN_H ? RK_WIN_MIN_H : g.h;
    if (n_mon <= 0) return g;
    int on = saved && saved->w > 0 && rk_win_reachable(&g, mon, n_mon) ? monitor_of(&g, mon, n_mon) : -1;
    const RkMonitor* m = &mon[on >= 0 ? on : clampi(home, 0, n_mon - 1)];
    // Not bigger than its monitor (leave room for the title bar).
    const int max_w = m->w > RK_WIN_MIN_W ? m->w : RK_WIN_MIN_W;
    const int max_h = m->h - 40 > RK_WIN_MIN_H ? m->h - 40 : RK_WIN_MIN_H;
    g.w = clampi(g.w, RK_WIN_MIN_W, max_w);
    g.h = clampi(g.h, RK_WIN_MIN_H, max_h);
    if (on < 0) { // off-screen (a monitor gone): centred
        g.x = m->x + (m->w - g.w) / 2;
        g.y = m->y + (m->h - g.h) / 2;
    }
    return g;
}
