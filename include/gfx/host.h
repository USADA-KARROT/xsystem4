/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYSTEM4_GFX_HOST_H
#define SYSTEM4_GFX_HOST_H

#include <stdbool.h>
#include <SDL.h>

struct gfx_host_rect {
	double x, y, w, h;
};

struct gfx_host_geometry {
	/* Top-left screen coordinates in the SDL 2.32.10 Cocoa basis.
	 * These are not framebuffer pixels. */
	struct gfx_host_rect outer;
	struct gfx_host_rect client;
	struct gfx_host_rect primary;
};

#ifdef __APPLE__
/* All calls belong on the SDL video/main thread. One attached game window.
 * attach is idempotent for that window; detach before SDL_DestroyWindow.
 * Neither function initializes SDL/AppKit or creates a window. */
bool gfx_host_attach(SDL_Window *window);
void gfx_host_detach(SDL_Window *window);

/* No output write on failure. Geometry/position require attach and a stable,
 * nonminiaturized native window. A true position result means the request
 * was issued; remeasure to determine what the window server actually did. */
bool gfx_host_get_geometry(SDL_Window *window, struct gfx_host_geometry *out);
bool gfx_host_set_outer_position(SDL_Window *window, double x, double y);

/* NULL/unattached/preinit returns false. A pending native transition, or a
 * completed SDL call whose native/SDL state has not reconciled, returns true. */
bool gfx_host_transitioning(SDL_Window *window);

/* Call immediately after each SDL_SetWindowFullscreen returns, including
 * failures. The SDL call may pump native notifications internally. This
 * function does not pump, wait, or assert success. */
void gfx_host_fullscreen_call_finished(SDL_Window *window);

#else
static inline bool gfx_host_attach(SDL_Window *window)
{ (void)window; return false; }
static inline void gfx_host_detach(SDL_Window *window)
{ (void)window; }
static inline bool gfx_host_get_geometry(SDL_Window *window, struct gfx_host_geometry *out)
{ (void)window; (void)out; return false; }
static inline bool gfx_host_set_outer_position(SDL_Window *window, double x, double y)
{ (void)window; (void)x; (void)y; return false; }
static inline bool gfx_host_transitioning(SDL_Window *window)
{ (void)window; return false; }
static inline void gfx_host_fullscreen_call_finished(SDL_Window *window)
{ (void)window; }
#endif

#endif
