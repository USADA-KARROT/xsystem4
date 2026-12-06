/* Probe-only tail appended to an exact copy of video.c. Not production code. */
#include "window_probe_api.h"
#undef SDL_LoadFile
#undef SDL_GetWindowFlags
#undef SDL_SetWindowFullscreen
#undef SDL_GetWindowDisplayIndex
#undef SDL_GetDisplayBounds
#undef SDL_GetDisplayUsableBounds
#undef SDL_GetWindowSize
#undef SDL_SetWindowSize
#undef SDL_SetWindowPosition
#undef SDL_GetWindowPosition
#undef SDL_GetWindowBordersSize
#undef SDL_RestoreWindow
#undef SDL_MinimizeWindow
#undef SDL_GL_GetDrawableSize
#undef SDL_GetNumDisplayModes
#undef SDL_GetDisplayMode
#undef SDL_GetDesktopDisplayMode
#undef SDL_GetCurrentDisplayMode
#undef SDL_SetWindowDisplayMode
#undef SDL_GL_SetSwapInterval
#undef SDL_GL_GetSwapInterval
/* SDL.h was included with these names remapped; restore declarations for the
 * inactive pass-through branch without including SDL's guarded header again. */
extern void *SDL_LoadFile(const char *, size_t *);
extern Uint32 SDL_GetWindowFlags(SDL_Window *);
extern int SDL_SetWindowFullscreen(SDL_Window *, Uint32);
extern int SDL_GetWindowDisplayIndex(SDL_Window *);
extern int SDL_GetDisplayBounds(int, SDL_Rect *);
extern int SDL_GetDisplayUsableBounds(int, SDL_Rect *);
extern void SDL_GetWindowSize(SDL_Window *, int *, int *);
extern void SDL_SetWindowSize(SDL_Window *, int, int);
extern void SDL_SetWindowPosition(SDL_Window *, int, int);
extern void SDL_GetWindowPosition(SDL_Window *, int *, int *);
extern int SDL_GetWindowBordersSize(SDL_Window *, int *, int *, int *, int *);
extern void SDL_RestoreWindow(SDL_Window *);
extern void SDL_MinimizeWindow(SDL_Window *);
extern void SDL_GL_GetDrawableSize(SDL_Window *, int *, int *);
extern int SDL_GetNumDisplayModes(int);
extern int SDL_GetDisplayMode(int, int, SDL_DisplayMode *);
extern int SDL_GetDesktopDisplayMode(int, SDL_DisplayMode *);
extern int SDL_GetCurrentDisplayMode(int, SDL_DisplayMode *);
extern int SDL_SetWindowDisplayMode(SDL_Window *, const SDL_DisplayMode *);
extern int SDL_GL_SetSwapInterval(int);
extern int SDL_GL_GetSwapInterval(void);

static bool wp_host_active;
static SDL_Window *wp_saved_window;
static bool wp_saved_initialized;
static unsigned wp_flags;
static int wp_window_w, wp_window_h, wp_window_x, wp_window_y;
static int wp_drawable_w, wp_drawable_h;
static bool wp_fail_present_resource;
static int wp_resource_attempts;
static struct wp_actions wp_events;
static int wp_swap_interval;
static bool wp_restore_ok, wp_geometry_ok, wp_transition, wp_negative_odd;
static int wp_fullscreen_exit_result, wp_fullscreen_enter_result;
static int wp_fullscreen_desktop_result; /* desktop requests only (adopting a Space) */
static int wp_display_mode_result;
static int wp_fullscreen_calls;
/* Space model (wp_host_space_model): off for every case written before it. */
static bool wp_space_model, wp_native_space, wp_native_anim, wp_native_leaving, wp_space_rect_valid;
static struct wp_rect wp_space_rect, wp_windowed, wp_native_saved;
/* Mode tables in SDL's own order (SDL_video.c cmpmodes: width, then
 * height, then bit depth, then refresh rate, each from high to low). */
#define WP_MODE(w, h, hz) { SDL_PIXELFORMAT_RGBA32, w, h, hz, NULL }
static const SDL_DisplayMode wp_modes_four[] = {
    WP_MODE(1600, 900, 60), WP_MODE(1400, 1000, 60), WP_MODE(1280, 800, 60), WP_MODE(1280, 720, 60),
};
/* Same width taller first, and one size at two refresh rates. */
static const SDL_DisplayMode wp_modes_refresh[] = {
    WP_MODE(1920, 1080, 60), WP_MODE(1920, 1080, 50), WP_MODE(1600, 900, 60), WP_MODE(1280, 800, 60),
    WP_MODE(1280, 720, 60), WP_MODE(1280, 720, 50), WP_MODE(1024, 768, 60),
};
/* Walking from small to large, the wider 1344x756 improves only the
 * height of 1280x1024; both axes must improve. */
static const SDL_DisplayMode wp_modes_axes[] = {
    WP_MODE(1344, 756, 60), WP_MODE(1280, 1024, 60),
};
/* One pixel short in either axis is too small (logical 1280x720). */
static const SDL_DisplayMode wp_modes_lower[] = {
    WP_MODE(1440, 900, 60), WP_MODE(1280, 719, 60), WP_MODE(1279, 720, 60),
};
static const SDL_DisplayMode *wp_modes = wp_modes_four;
static int wp_modes_count = 4;

void wp_host_start(int version, int flags)
{
    (void)version;
    wp_saved_window = sdl.window;
    wp_saved_initialized = gfx_initialized;
    wp_host_active = true;
    wp_flags = (unsigned)flags;
    wp_window_w = wp_drawable_w = 800; wp_window_h = wp_drawable_h = 600;
    wp_window_x = 10; wp_window_y = 20;
    wp_restore_ok = wp_geometry_ok = true;
    wp_transition = wp_negative_odd = false;
    wp_fullscreen_exit_result = wp_fullscreen_enter_result = 0;
    wp_fullscreen_desktop_result = 0;
    wp_display_mode_result = 0;
    wp_fullscreen_calls = 0;
    wp_space_model = wp_native_space = wp_native_anim = wp_native_leaving = wp_space_rect_valid = false;
    wp_windowed = wp_native_saved = (struct wp_rect){ 10, 20, 800, 600 };
    wp_modes = wp_modes_four;
    wp_modes_count = (int)(sizeof wp_modes_four / sizeof *wp_modes_four);
    memset(&wp_events, 0, sizeof wp_events);
    /* Never dereferenced: every SDL window API reached by these cases must be
     * remapped. Runtime sync must check this remains true in new video.c. */
    sdl.window = (SDL_Window *)(uintptr_t)0x1;
    gfx_initialized = true;
}
void wp_host_stop(void)
{
    wp_host_active = false;
    sdl.window = wp_saved_window;
    gfx_initialized = wp_saved_initialized;
}
static void wp_mark(char c)
{
    if (wp_events.order_n < (int)sizeof wp_events.order - 1) {
        wp_events.order[wp_events.order_n++] = c;
        wp_events.order[wp_events.order_n] = 0;
    }
}
void wp_host_clear_actions(void) { memset(&wp_events, 0, sizeof wp_events); wp_fullscreen_calls = 0; }
/* The first n modes of the four-mode table (0 to 4). */
void wp_host_mode_count(int n)
{
    wp_modes = wp_modes_four;
    wp_modes_count = n >= 0 && n <= 4 ? n : 0;
}
void wp_host_mode_table(enum wp_mode_table table)
{
#define WP_TABLE(t) do { wp_modes = t; wp_modes_count = (int)(sizeof t / sizeof *t); } while (0)
    switch (table) {
    case WP_MODES_REFRESH: WP_TABLE(wp_modes_refresh); break;
    case WP_MODES_AXES: WP_TABLE(wp_modes_axes); break;
    case WP_MODES_LOWER: WP_TABLE(wp_modes_lower); break;
    default: WP_TABLE(wp_modes_four); break;
    }
#undef WP_TABLE
}
void wp_host_flags(unsigned flags) { wp_flags = flags; }
unsigned wp_host_current_flags(void) { return wp_flags; }
void wp_host_window(bool present) { sdl.window = present ? (SDL_Window *)(uintptr_t)0x1 : NULL; }
void wp_host_restore_result(bool succeeds) { wp_restore_ok = succeeds; }
void wp_host_fullscreen_result(int result) { wp_fullscreen_exit_result = wp_fullscreen_enter_result = result; }
void wp_host_fullscreen_results(int exit_result, int enter_result)
{ wp_fullscreen_exit_result = exit_result; wp_fullscreen_enter_result = enter_result; }
void wp_host_fullscreen_desktop_result(int result) { wp_fullscreen_desktop_result = result; }
void wp_host_display_mode_result(int result) { wp_display_mode_result = result; }
void wp_host_geometry_result(bool succeeds) { wp_geometry_ok = succeeds; }
void wp_host_transition(bool transitioning) { wp_transition = transitioning; }
void wp_host_geometry_fixture(bool negative_odd) { wp_negative_odd = negative_odd; }
struct wp_actions wp_host_actions(void) { return wp_events; }

static struct wp_rect wp_rect_now(void) { return (struct wp_rect){ wp_window_x, wp_window_y, wp_window_w, wp_window_h }; }
static void wp_rect_set(struct wp_rect r) { wp_window_x = r.x; wp_window_y = r.y; wp_window_w = r.w; wp_window_h = r.h; }
void wp_host_space_model(bool on) { wp_space_model = on; }
void wp_host_set_native_transition(bool animating) { wp_native_anim = animating; }
void wp_host_native_leaving(bool leaving) { wp_native_leaving = leaving; }
bool wp_host_native_space(void) { return wp_native_space; }
struct wp_rect wp_host_window_rect(void) { return wp_rect_now(); }
struct wp_rect wp_host_windowed(void) { return wp_windowed; }
/* The user's own toggle, settled. Entering: SDL 2.32.10 adds no fullscreen
 * bit, and its resize/move events (flags without a fullscreen bit) make the
 * Space's frame its windowed rect; video_macos.m records the rect from
 * before at WillEnter. Leaving: AppKit restores the frame from before. */
void wp_host_user_space(bool enter)
{
    if (enter && !wp_native_space) {
        wp_space_rect_valid = !(wp_flags & SDL_WINDOW_FULLSCREEN);
        if (wp_space_rect_valid) {
            wp_space_rect = wp_rect_now();
            wp_windowed = (struct wp_rect){ 0, 0, 1920, 1080 };
        }
        wp_native_saved = wp_rect_now();
        wp_rect_set((struct wp_rect){ 0, 0, 1920, 1080 });
        wp_native_space = true;
    } else if (!enter && wp_native_space) {
        wp_native_space = false;
        wp_space_rect_valid = false;
        wp_rect_set(wp_native_saved);
        if (!(wp_flags & SDL_WINDOW_FULLSCREEN))
            wp_windowed = wp_native_saved;
    }
}
/* AppKit's own exit from a Space restores the frame from before it. */
static void wp_space_leave(void) { wp_native_space = false; wp_rect_set(wp_native_saved); }
/* SDL_SetWindowFullscreen in SDL 2.32.10 (SDL_video.c, SDL_cocoawindow.m)
 * as far as these cases need it; the result injection was applied first. */
static void wp_space_fullscreen(Uint32 f)
{
    Uint32 cur = wp_flags & SDL_WINDOW_FULLSCREEN_DESKTOP;
    if (f == cur)
        return; /* SDL's own early return: nothing changes */
    if (wp_native_anim && wp_native_leaving && !f && cur == SDL_WINDOW_FULLSCREEN_DESKTOP) {
        /* Leaving while the user's exit animates: SDL finds the window
         * already leaving and waits, pumping, until the exit is done. */
        wp_native_anim = wp_native_leaving = false;
        wp_space_leave();
        return;
    }
    if (wp_native_anim)
        wp_events.transition_calls++;
    if (f == SDL_WINDOW_FULLSCREEN) {
        if (wp_native_space && cur != SDL_WINDOW_FULLSCREEN_DESKTOP) {
            /* Not SDL's Space: setStyleMask:Borderless clears the full
             * screen style outside a transition; AppKit throws (the game
             * ends there). */
            wp_mark('X'); wp_events.appkit_exceptions++;
        } else if (wp_native_space) {
            wp_space_leave(); /* SDL leaves its Space first and waits */
        }
        wp_rect_set((struct wp_rect){ 0, 0, wp_events.selected_w, wp_events.selected_h });
    } else if (f == SDL_WINDOW_FULLSCREEN_DESKTOP) {
        if (cur == SDL_WINDOW_FULLSCREEN)
            wp_rect_set(wp_windowed);
        if (!wp_native_space) { /* SDL enters a Space; flags were set first */
            wp_native_saved = wp_rect_now();
            wp_rect_set((struct wp_rect){ 0, 0, 1920, 1080 });
            wp_native_space = true;
        } /* else: already in the Space, nothing native changes */
    } else if (cur == SDL_WINDOW_FULLSCREEN_DESKTOP) {
        if (wp_native_space)
            wp_space_leave();
    } else {
        wp_rect_set(wp_windowed); /* out of exclusive: SDL's windowed rect */
    }
}

Uint32 wp_sdl_GetWindowFlags(SDL_Window *w) { return wp_host_active ? wp_flags : SDL_GetWindowFlags(w); }
int wp_sdl_SetWindowFullscreen(SDL_Window *w, Uint32 f)
{
    if (!wp_host_active) return SDL_SetWindowFullscreen(w, f);
    if (f) { wp_mark('E'); wp_events.fullscreen_enters++; wp_events.last_fullscreen_flags = f; }
    else { wp_mark('F'); wp_events.fullscreen_exits++; }
    wp_fullscreen_calls++;
    int result = f ? wp_fullscreen_enter_result : wp_fullscreen_exit_result;
    if (f == SDL_WINDOW_FULLSCREEN_DESKTOP && wp_fullscreen_desktop_result < 0) result = wp_fullscreen_desktop_result;
    if (result < 0) return result;
    if (wp_space_model) wp_space_fullscreen(f);
    wp_flags = (wp_flags & ~SDL_WINDOW_FULLSCREEN_DESKTOP) | f;
    return result;
}
int wp_sdl_GetWindowDisplayIndex(SDL_Window *w) { return wp_host_active ? 0 : SDL_GetWindowDisplayIndex(w); }
int wp_sdl_GetDisplayBounds(int i, SDL_Rect *r)
{
    if (!wp_host_active) return SDL_GetDisplayBounds(i, r);
    if (i != 0 || !r) return -1;
    *r = (SDL_Rect){0, 0, 1920, 1080}; wp_events.displays++; return 0;
}
int wp_sdl_GetDisplayUsableBounds(int i, SDL_Rect *r)
{
    if (!wp_host_active) return SDL_GetDisplayUsableBounds(i, r);
    if (i != 0 || !r) return -1;
    *r = (SDL_Rect){0, 0, 1920, 1040}; return 0;
}
void wp_sdl_GetWindowSize(SDL_Window *w, int *x, int *y)
{
    if (!wp_host_active) { SDL_GetWindowSize(w, x, y); return; }
    if (x) *x = wp_window_w; if (y) *y = wp_window_h;
}
void wp_sdl_SetWindowSize(SDL_Window *w, int x, int y)
{
    if (!wp_host_active) { SDL_SetWindowSize(w, x, y); return; }
    if (wp_space_model) {
        /* SDL stores the windowed size; in fullscreen that is all it does. */
        wp_windowed.w = x; wp_windowed.h = y;
        if (wp_flags & SDL_WINDOW_FULLSCREEN) { wp_mark('w'); wp_events.windowed_sets++; return; }
        if (wp_native_space) wp_events.space_resizes++;
    }
    wp_mark('Z'); wp_events.resizes++; wp_events.resize_w = wp_window_w = x; wp_events.resize_h = wp_window_h = y;
}
void wp_sdl_SetWindowPosition(SDL_Window *w, int x, int y)
{
    if (!wp_host_active) { SDL_SetWindowPosition(w, x, y); return; }
    if (wp_space_model) {
        if (wp_flags & SDL_WINDOW_FULLSCREEN) {
            wp_windowed.x = x; wp_windowed.y = y; wp_mark('v'); wp_events.windowed_sets++; return;
        }
        wp_windowed.x = x; wp_windowed.y = y;
        if (wp_native_space) wp_events.space_resizes++;
    }
    wp_mark('P'); wp_events.positions++; wp_events.x = wp_window_x = x; wp_events.y = wp_window_y = y;
}
void wp_sdl_GetWindowPosition(SDL_Window *w, int *x, int *y)
{
    if (!wp_host_active) { SDL_GetWindowPosition(w, x, y); return; }
    if (x) *x = wp_window_x; if (y) *y = wp_window_y;
}
int wp_sdl_GetWindowBordersSize(SDL_Window *w, int *t, int *l, int *b, int *r)
{
    if (!wp_host_active) return SDL_GetWindowBordersSize(w, t, l, b, r);
    if (t) *t = 31; if (l) *l = 8; if (b) *b = 8; if (r) *r = 8; return 0;
}
void wp_sdl_RestoreWindow(SDL_Window *w)
{
    if (!wp_host_active) { SDL_RestoreWindow(w); return; }
    wp_mark('R'); wp_events.restores++; if (wp_restore_ok) wp_flags &= ~SDL_WINDOW_MINIMIZED;
}
void wp_sdl_MinimizeWindow(SDL_Window *w)
{
    if (!wp_host_active) { SDL_MinimizeWindow(w); return; }
    wp_mark('M'); wp_events.minimizes++; wp_flags |= SDL_WINDOW_MINIMIZED;
}
void wp_sdl_GL_GetDrawableSize(SDL_Window *w, int *x, int *y)
{
    if (!wp_host_active) { SDL_GL_GetDrawableSize(w, x, y); return; }
    if (x) *x = wp_drawable_w; if (y) *y = wp_drawable_h;
}
int wp_sdl_GetNumDisplayModes(int display)
{
    if (!wp_host_active) return SDL_GetNumDisplayModes(display);
    return display == 0 ? wp_modes_count : -1;
}
int wp_sdl_GetDisplayMode(int display, int index, SDL_DisplayMode *mode)
{
    if (!wp_host_active) return SDL_GetDisplayMode(display, index, mode);
    if (display != 0 || index < 0 || index >= wp_modes_count || !mode) return -1;
    *mode = wp_modes[index]; wp_events.modes++; return 0;
}
int wp_sdl_GetDesktopDisplayMode(int display, SDL_DisplayMode *mode)
{
    if (!wp_host_active) return SDL_GetDesktopDisplayMode(display, mode);
    if (display != 0 || !mode) return -1;
    *mode = (SDL_DisplayMode){ SDL_PIXELFORMAT_RGBA32, 1920, 1080, 60, NULL }; return 0;
}
int wp_sdl_GetCurrentDisplayMode(int display, SDL_DisplayMode *mode)
{
    if (!wp_host_active) return SDL_GetCurrentDisplayMode(display, mode);
    return wp_sdl_GetDesktopDisplayMode(display, mode);
}
int wp_sdl_GL_SetSwapInterval(int interval)
{
    if (!wp_host_active) return SDL_GL_SetSwapInterval(interval);
    wp_swap_interval = interval; return 0;
}
int wp_sdl_GL_GetSwapInterval(void)
{ return wp_host_active ? wp_swap_interval : SDL_GL_GetSwapInterval(); }
int wp_sdl_SetWindowDisplayMode(SDL_Window *w, const SDL_DisplayMode *m)
{
    if (!wp_host_active) return SDL_SetWindowDisplayMode(w, m);
    wp_events.display_mode_sets++;
    if (m) { wp_events.selected_w = m->w; wp_events.selected_h = m->h; wp_events.selected_hz = m->refresh_rate; }
    return wp_display_mode_result;
}

/* The engine source before these features does not include host.h, so this entire section is
 * absent there; policy tests still compile and fail by missing actions. */
#ifdef SYSTEM4_GFX_HOST_H
#undef gfx_host_attach
#undef gfx_host_detach
#undef gfx_host_get_geometry
#undef gfx_host_set_outer_position
#undef gfx_host_transitioning
#undef gfx_host_fullscreen_call_finished
extern __typeof__(wp_host_attach) gfx_host_attach;
extern __typeof__(wp_host_detach) gfx_host_detach;
extern __typeof__(wp_host_get_geometry) gfx_host_get_geometry;
extern __typeof__(wp_host_set_outer_position) gfx_host_set_outer_position;
extern __typeof__(wp_host_transitioning) gfx_host_transitioning;
extern __typeof__(wp_host_fullscreen_call_finished) gfx_host_fullscreen_call_finished;
bool wp_host_attach(SDL_Window *w)
{ return wp_host_active ? true : gfx_host_attach(w); }
void wp_host_detach(SDL_Window *w)
{ if (!wp_host_active) gfx_host_detach(w); }
bool wp_host_get_geometry(SDL_Window *w, struct gfx_host_geometry *out)
{
    if (!wp_host_active) return gfx_host_get_geometry(w, out);
    if (!out) return false;
    wp_mark('G'); wp_events.geometries++;
    if (!wp_geometry_ok) return false;
    *out = (struct gfx_host_geometry){
        .outer = { 10, 20, 816, 639 }, .client = { 18, 51, 800, 600 },
        .primary = { 0, 0, 1920, 1080 }
    };
    if (wp_negative_odd)
        out->primary = (struct gfx_host_rect){ -37, 23, 1000, 600 };
    return true;
}
bool wp_host_set_outer_position(SDL_Window *w, double x, double y)
{
    if (!wp_host_active) return gfx_host_set_outer_position(w, x, y);
    if (wp_space_model && wp_native_space) wp_events.space_resizes++;
    wp_mark('P'); wp_events.positions++; wp_events.x = x; wp_events.y = y; return true;
}
bool wp_host_transitioning(SDL_Window *w)
{ return wp_host_active ? wp_transition : gfx_host_transitioning(w); }
/* Each SDL_SetWindowFullscreen call, failed or not, must be followed by
 * exactly one finish notice before the next call (video_macos.m uses it to
 * hold C7 until the native state settles). */
void wp_host_fullscreen_call_finished(SDL_Window *w)
{
    if (!wp_host_active) { gfx_host_fullscreen_call_finished(w); return; }
    if (wp_fullscreen_calls != wp_events.fullscreen_finished + 1) wp_events.finish_out_of_order++;
    wp_events.fullscreen_finished++;
}
/* The four queries about the system's own full screen. The probe never
 * attaches a native window (gfx_init is not run), so outside the window
 * cases the real functions would answer false as well; they are not called,
 * which keeps this shadow linkable against an engine without them. */
bool wp_host_space_state(SDL_Window *w, bool *in_space)
{
    (void)w;
    if (!wp_host_active || !wp_space_model || !in_space || (wp_native_anim && !wp_native_leaving) ||
        (wp_flags & SDL_WINDOW_MINIMIZED))
        return false;
    *in_space = !wp_native_anim && wp_native_space; /* a Space being left counts as left */
    return true;
}
bool wp_host_native_transition(SDL_Window *w)
{ (void)w; return wp_host_active && wp_space_model && wp_native_anim; }
bool wp_host_take_space_windowed(SDL_Window *w, SDL_Rect *out)
{
    (void)w;
    if (!wp_host_active || !wp_space_model || !out || !wp_space_rect_valid) return false;
    *out = (SDL_Rect){ wp_space_rect.x, wp_space_rect.y, wp_space_rect.w, wp_space_rect.h };
    wp_space_rect_valid = false;
    return true;
}
bool wp_host_occluded(SDL_Window *w) { (void)w; return false; }
#endif

/* Direct calls into video.c's own v14 policy, bypassing SystemService's
 * version check, so that the video side's guard is tested by itself. The
 * functions do not exist before this change; there both are no-ops. */
bool wp_video_direct_c7(void)
{
#ifdef SYSTEM4_GFX_HOST_H
    return gfx_init_main_window_pos_size();
#else
    return true;
#endif
}
void wp_video_direct_toggle(void) { gfx_toggle_fullscreen(); }
/* Before gfx_toggle_fullscreen_at, F11 had no time: toggled now. */
void wp_video_direct_toggle_at(uint32_t pressed_at)
{
#ifdef WP_HAVE_TOGGLE_AT
    gfx_toggle_fullscreen_at(pressed_at);
#else
    (void)pressed_at;
    gfx_toggle_fullscreen();
#endif
}
void wp_video_direct_sync(void)
{
#ifdef WP_HAVE_SYSTEM_SPACE_SYNC
    gfx_sync_system_full_screen();
#endif
}
void wp_video_direct_settings(bool aspect, int scaling)
{
#ifdef SYSTEM4_GFX_HOST_H
    gfx_set_window_settings(aspect, scaling);
#else
    (void)aspect; (void)scaling;
#endif
}

void *wp_sdl_LoadFile(const char *path, size_t *size)
{
    const char *suffix = "present.f.glsl";
    size_t n = path ? strlen(path) : 0, k = strlen(suffix);
    if (wp_host_active && n >= k && !strcmp(path + n - k, suffix)) {
        wp_resource_attempts++;
        if (wp_fail_present_resource) { if (size) *size = 0; return NULL; }
    }
    return SDL_LoadFile(path, size);
}
void wp_present_resource_failure(bool fail)
{
    wp_fail_present_resource = fail;
    wp_resource_attempts = 0;
#ifdef WP_HAVE_PRESENT_SHADER
    if (present_shader.program) glDeleteProgram(present_shader.program);
    present_shader = (struct shader){0};
#endif
}
int wp_present_resource_attempts(void) { return wp_resource_attempts; }

static GLuint wp_target_texture, wp_target_fbo;
static Texture wp_alt;
static int wp_target_w, wp_target_h, wp_swaps;
/* Used solely at the two replaced host-boundary lines in gfx_swap. */
static void wp_bind_present_target(void) { glBindFramebuffer(GL_FRAMEBUFFER, wp_host_active ? wp_target_fbo : 0); }
static void wp_swap_window(SDL_Window *w) { if (wp_host_active) wp_swaps++; else SDL_GL_SwapWindow(w); }

void wp_present_rgb_main(int w, int h, const unsigned char *rgb)
{
    sdl.w = w; sdl.h = h;
    world_view_transform[0][0] = 2.0 / w;
    world_view_transform[1][1] = 2.0 / h;
    main_surface_init(w, h);
    glBindTexture(GL_TEXTURE_2D, main_surface.handle);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gfx_reset_view();
    gfx_set_clear_color(0, 0, 0, 255);
}
void wp_present_alt_rgba(int w, int h, const unsigned char *rgba)
{
    if (wp_alt.handle) gfx_delete_texture(&wp_alt);
    gfx_init_texture_with_pixels(&wp_alt, w, h, (void *)rgba);
    gfx_set_view(&wp_alt);
}
void wp_present_target(int w, int h, int x, int y, int vw, int vh)
{
    if (wp_target_fbo) glDeleteFramebuffers(1, &wp_target_fbo);
    if (wp_target_texture) glDeleteTextures(1, &wp_target_texture);
    wp_target_w = wp_drawable_w = w; wp_target_h = wp_drawable_h = h;
    sdl.viewport = (SDL_Rect){ x, y, vw, vh };
    glGenTextures(1, &wp_target_texture);
    glBindTexture(GL_TEXTURE_2D, wp_target_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &wp_target_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, wp_target_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, wp_target_texture, 0);
}
static void wp_texture_params(GLuint texture, int *v)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &v[0]);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &v[1]);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &v[2]);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &v[3]);
}
bool wp_present_control(void)
{
    while (glGetError() != GL_NO_ERROR) {}
    glBindFramebuffer(GL_FRAMEBUFFER, wp_target_fbo);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    glViewport(1, 1, 4, 4);
    glClearColor(1, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT);
    gfx_render_texture(&main_surface, NULL);
    unsigned char px[4]; glReadPixels(3, 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return glGetError() == GL_NO_ERROR && px[0] == 31 && px[1] == 127 && px[2] == 223;
}
struct wp_frame wp_present_capture(void)
{
    struct wp_frame f = {0}; int before[4], after[4];
    wp_texture_params(view->handle, before);
    glBindFramebuffer(GL_FRAMEBUFFER, wp_target_fbo);
    glDisable(GL_SCISSOR_TEST); glClearColor(1, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT);
    wp_swaps = 0;
    gfx_swap();
    GLint fb = 0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    f.framebuffer_after = fb == (GLint)main_surface_fb;
    glGetIntegerv(GL_VIEWPORT, f.viewport_after);
    wp_texture_params(view->handle, after);
    f.source_min_before = before[0]; f.source_mag_before = before[1];
    f.source_wrap_s_before = before[2]; f.source_wrap_t_before = before[3];
    f.source_min_after = after[0]; f.source_mag_after = after[1];
    f.source_wrap_s_after = after[2]; f.source_wrap_t_after = after[3];
    glBindFramebuffer(GL_FRAMEBUFFER, wp_target_fbo);
    glReadPixels(wp_target_w / 2, wp_target_h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, f.center);
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, f.outside);
    glBindFramebuffer(GL_FRAMEBUFFER, main_surface_fb);
    f.swaps = wp_swaps;
    return f;
}
bool wp_present_read_pixels(unsigned char *rgba, size_t capacity)
{
    if (!rgba || wp_target_w <= 0 || wp_target_h <= 0 ||
        (size_t)wp_target_w > SIZE_MAX / (size_t)wp_target_h / 4 ||
        capacity < (size_t)wp_target_w * wp_target_h * 4) return false;
    GLint saved = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &saved);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, wp_target_fbo);
    bool ok = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) glReadPixels(0, 0, wp_target_w, wp_target_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    ok = glGetError() == GL_NO_ERROR && ok;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)saved);
    return glGetError() == GL_NO_ERROR && ok;
}
bool wp_present_default_rgba(unsigned char pixel[4])
{
    if (!pixel || !wp_alt.handle) return false;
    Texture dst = {0};
    gfx_init_texture_blank(&dst, 1, 1);
    GLuint fb = gfx_set_framebuffer(GL_FRAMEBUFFER, &dst, 0, 0, 1, 1);
    GLboolean blended = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);
    /* Sentinel detects a dropped ordinary draw independently of the
     * presentation target. Do not set/reset the product opaque uniform. */
    glClearColor(9.0f / 255, 17.0f / 255, 29.0f / 255, 37.0f / 255);
    glClear(GL_COLOR_BUFFER_BIT);
    gfx_render_texture(&wp_alt, NULL);
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    bool ok = glGetError() == GL_NO_ERROR;
    gfx_reset_framebuffer(GL_FRAMEBUFFER, fb);
    gfx_delete_texture(&dst);
    if (blended) glEnable(GL_BLEND);
    return glGetError() == GL_NO_ERROR && ok;
}
void wp_present_end(void)
{
    gfx_reset_view();
    if (wp_alt.handle) gfx_delete_texture(&wp_alt);
    glDeleteFramebuffers(1, &wp_target_fbo); glDeleteTextures(1, &wp_target_texture);
    wp_target_fbo = wp_target_texture = 0;
}
