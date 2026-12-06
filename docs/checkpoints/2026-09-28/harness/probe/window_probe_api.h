#ifndef WINDOW_PROBE_API_H
#define WINDOW_PROBE_API_H
#include <stdbool.h>
#include <stddef.h>
#include <SDL.h>
struct wp_actions {
    int restores, fullscreen_exits, geometries, resizes, positions, minimizes;
    int resize_w, resize_h;
    double x, y;
    int displays, modes, display_mode_sets, fullscreen_enters;
    int selected_w, selected_h, selected_hz;
    unsigned last_fullscreen_flags;
    char order[64]; int order_n;
    int fullscreen_finished, finish_out_of_order;
    /* Space model (wp_host_space_model): an exclusive request that AppKit
     * answers with an exception, SDL fullscreen calls made while a native
     * transition animates, windowed rects stored while fullscreen, and
     * window resizes made inside a fullscreen Space SDL does not know. */
    int appkit_exceptions, transition_calls, windowed_sets, space_resizes;
};
struct wp_rect { int x, y, w, h; };
enum wp_mode_table { WP_MODES_FOUR, WP_MODES_REFRESH, WP_MODES_AXES, WP_MODES_LOWER };
struct wp_frame {
    unsigned char center[4], outside[4];
    int framebuffer_after, viewport_after[4];
    int source_min_before, source_mag_before, source_min_after, source_mag_after;
    int source_wrap_s_before, source_wrap_t_before, source_wrap_s_after, source_wrap_t_after;
    int swaps;
};
void wp_host_start(int version, int flags);
void wp_host_clear_actions(void);
void wp_host_mode_count(int count);
void wp_host_mode_table(enum wp_mode_table table);
/* Host facts only: no product geometry or focus policy is computed here. */
void wp_host_flags(unsigned flags);
unsigned wp_host_current_flags(void);
void wp_host_window(bool present);
void wp_host_restore_result(bool succeeds);
void wp_host_fullscreen_result(int result);
void wp_host_fullscreen_results(int exit_result, int enter_result);
/* A desktop fullscreen request (adopting the user's Space) returns this when
 * negative; exclusive requests are not affected. */
void wp_host_fullscreen_desktop_result(int result);
void wp_host_display_mode_result(int result);
/* video.c's own v14 entry points, without SystemService's version check. */
bool wp_video_direct_c7(void);
void wp_video_direct_settings(bool aspect, int scaling);
void wp_host_geometry_result(bool succeeds);
void wp_host_transition(bool transitioning);
void wp_host_geometry_fixture(bool negative_odd);
struct wp_actions wp_host_actions(void);
void wp_host_stop(void);
/* The system's own full screen (green button), with SDL 2.32.10's and
 * AppKit's rules applied by the SDL stubs; off unless a case turns it on.
 * user_space(true): the user entered a Space and it settled (SDL flags keep
 * no fullscreen bit; SDL's windowed rect becomes the Space's frame; the
 * rect from before is recorded as video_macos.m records it); false: the
 * user left it the same way. native_transition: a native transition
 * animates (the window is already in the Space while entering). */
void wp_host_space_model(bool on);
void wp_host_user_space(bool enter);
void wp_host_set_native_transition(bool animating);
/* With a transition animating: it leaves the Space (else it enters one). */
void wp_host_native_leaving(bool leaving);
bool wp_host_native_space(void);
struct wp_rect wp_host_window_rect(void);
struct wp_rect wp_host_windowed(void);
/* gfx_toggle_fullscreen (F11), straight. */
void wp_video_direct_toggle(void);
/* gfx_toggle_fullscreen_at (F11 with its key event's SDL time). */
void wp_video_direct_toggle_at(uint32_t pressed_at);
/* gfx_sync_system_full_screen (between two frames); nothing without it. */
void wp_video_direct_sync(void);
void wp_present_rgb_main(int w, int h, const unsigned char *rgb);
void wp_present_alt_rgba(int w, int h, const unsigned char *rgba);
void wp_present_target(int w, int h, int x, int y, int view_w, int view_h);
struct wp_frame wp_present_capture(void);
bool wp_present_control(void);
/* RGBA8, native GL bottom-up rows; preserves read FBO and viewport. */
bool wp_present_read_pixels(unsigned char *rgba, size_t capacity);
/* Only present.f.glsl loads fail; each toggle clears the optional cache. */
void wp_present_resource_failure(bool fail);
int wp_present_resource_attempts(void);
/* One ordinary production default-shader draw of the existing RGBA source
 * into a separate 1x1 target; no opaque uniform is inspected or changed. */
bool wp_present_default_rgba(unsigned char pixel[4]);
void wp_present_end(void);
#endif
