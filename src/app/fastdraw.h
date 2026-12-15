#ifndef FW_APP_FASTDRAW_H
#define FW_APP_FASTDRAW_H

// Batched 2D shapes for the parts of the rack drawn every frame (knob
// arcs, lights, cables, plugs). Everything is emitted as RL_TRIANGLES with
// the default texture, so consecutive shapes join one draw call; raylib's
// own circles and rings switch between quads and triangles (a new draw call
// each time) and use a fixed, high segment count. Here the segment count
// follows the size on screen, and angles come from one sin/cos per shape.

#include "raylib.h"

// A render batch larger than raylib's default (one 8192-quad buffer), with
// several buffers used round-robin, so a flush never waits for the GPU to
// release the buffer it is still drawing from.
void fd_init(void);
void fd_shutdown(void);

void fd_circle(Vector2 c, float r, Color col);
void fd_ring(Vector2 c, float r0, float r1, float deg0, float deg1, Color col); // deg1 > deg0
void fd_line(Vector2 a, Vector2 b, float thick, Color col);
void fd_bezier(Vector2 a, Vector2 c1, Vector2 c2, Vector2 b, float thick, Color col);

#endif
