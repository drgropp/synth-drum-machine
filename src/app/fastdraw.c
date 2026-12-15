#include "app/fastdraw.h"

#include <math.h>
#include <stddef.h>

#include "rlgl.h"

#define FD_BATCH_BUFFERS 4
#define FD_BATCH_QUADS 16384 // per buffer: 65536 vertices
#define FD_MAX_SEGS 64

static rlRenderBatch g_batch;
static bool g_have_batch;

void fd_init(void) {
    g_batch = rlLoadRenderBatch(FD_BATCH_BUFFERS, FD_BATCH_QUADS);
    rlSetRenderBatchActive(&g_batch);
    g_have_batch = true;
}

void fd_shutdown(void) {
    if (!g_have_batch) return;
    rlSetRenderBatchActive(NULL);
    rlUnloadRenderBatch(g_batch);
    g_have_batch = false;
}

// Segments for an arc of `deg` degrees at radius r (pixels): about one per
// 3.5 pixels of arc length, so small circles stay cheap and big ones round.
static int segs_for(float r, float deg) {
    const float len = r * deg * (3.14159265f / 180.0f);
    int n = (int)ceilf(len / 3.5f);
    const int lo = (int)ceilf(deg / 45.0f);
    if (n < lo) n = lo;
    if (n < 3) n = 3;
    if (n > FD_MAX_SEGS) n = FD_MAX_SEGS;
    return n;
}

void fd_circle(Vector2 c, float r, Color col) {
    if (r <= 0.25f) return;
    const int n = segs_for(r, 360.0f);
    const float step = 6.2831853f / (float)n, cs = cosf(step), sn = sinf(step);
    float x = r, y = 0.0f;
    rlBegin(RL_TRIANGLES);
    rlColor4ub(col.r, col.g, col.b, col.a);
    for (int i = 0; i < n; ++i) {
        const float nx = x * cs - y * sn, ny = x * sn + y * cs;
        rlVertex2f(c.x, c.y);
        rlVertex2f(c.x + nx, c.y + ny);
        rlVertex2f(c.x + x, c.y + y);
        x = nx, y = ny;
    }
    rlEnd();
}

void fd_ring(Vector2 c, float r0, float r1, float deg0, float deg1, Color col) {
    if (deg1 <= deg0 || r1 <= r0) return;
    const int n = segs_for(r1, deg1 - deg0);
    const float a0 = deg0 * (3.14159265f / 180.0f);
    const float step = (deg1 - deg0) * (3.14159265f / 180.0f) / (float)n, cs = cosf(step), sn = sinf(step);
    float ux = cosf(a0), uy = sinf(a0);
    rlBegin(RL_TRIANGLES);
    rlColor4ub(col.r, col.g, col.b, col.a);
    for (int i = 0; i < n; ++i) {
        const float vx = ux * cs - uy * sn, vy = ux * sn + uy * cs;
        rlVertex2f(c.x + ux * r0, c.y + uy * r0);
        rlVertex2f(c.x + vx * r0, c.y + vy * r0);
        rlVertex2f(c.x + ux * r1, c.y + uy * r1);
        rlVertex2f(c.x + vx * r0, c.y + vy * r0);
        rlVertex2f(c.x + vx * r1, c.y + vy * r1);
        rlVertex2f(c.x + ux * r1, c.y + uy * r1);
        ux = vx, uy = vy;
    }
    rlEnd();
}

// A strip of points: p[2i] / p[2i+1] are the two edges at step i.
static void strip(const Vector2* p, int count, Color col) {
    rlBegin(RL_TRIANGLES);
    rlColor4ub(col.r, col.g, col.b, col.a);
    for (int i = 2; i < count; ++i) {
        if (i % 2 == 0) {
            rlVertex2f(p[i].x, p[i].y);
            rlVertex2f(p[i - 2].x, p[i - 2].y);
            rlVertex2f(p[i - 1].x, p[i - 1].y);
        } else {
            rlVertex2f(p[i].x, p[i].y);
            rlVertex2f(p[i - 1].x, p[i - 1].y);
            rlVertex2f(p[i - 2].x, p[i - 2].y);
        }
    }
    rlEnd();
}

void fd_line(Vector2 a, Vector2 b, float thick, Color col) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy);
    if (len <= 0.0f) return;
    const float s = 0.5f * thick / len;
    const Vector2 p[4] = {{a.x + dy * s, a.y - dx * s}, {a.x - dy * s, a.y + dx * s}, {b.x + dy * s, b.y - dx * s},
                          {b.x - dy * s, b.y + dx * s}};
    strip(p, 4, col);
}

void fd_bezier(Vector2 a, Vector2 c1, Vector2 c2, Vector2 b, float thick, Color col) {
    // Segments from the control polygon's length: ~ one per 9 pixels.
    const float poly = hypotf(c1.x - a.x, c1.y - a.y) + hypotf(c2.x - c1.x, c2.y - c1.y) + hypotf(b.x - c2.x, b.y - c2.y);
    int n = (int)ceilf(poly / 9.0f);
    n = n < 6 ? 6 : n > FD_MAX_SEGS ? FD_MAX_SEGS : n;
    Vector2 p[2 * FD_MAX_SEGS + 2];
    Vector2 prev = a;
    for (int i = 1; i <= n; ++i) {
        const float t = (float)i / (float)n, u = 1.0f - t;
        const float k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
        const Vector2 cur = {k0 * a.x + k1 * c1.x + k2 * c2.x + k3 * b.x, k0 * a.y + k1 * c1.y + k2 * c2.y + k3 * b.y};
        const float dx = cur.x - prev.x, dy = cur.y - prev.y, len = sqrtf(dx * dx + dy * dy);
        const float s = len > 0.0f ? 0.5f * thick / len : 0.0f;
        if (i == 1) {
            p[0] = (Vector2){prev.x + dy * s, prev.y - dx * s};
            p[1] = (Vector2){prev.x - dy * s, prev.y + dx * s};
        }
        p[2 * i] = (Vector2){cur.x + dy * s, cur.y - dx * s};
        p[2 * i + 1] = (Vector2){cur.x - dy * s, cur.y + dx * s};
        prev = cur;
    }
    strip(p, 2 * n + 2, col);
}
