/* Copyright (C) 2019 Nunuhara Cabbage <nunuhara@haniwa.technology>
 * Copyright (C) 2000- Fumihiko Murata <fmurata@p1.tcnet.ne.jp>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://gnu.org/licenses/>.
 */

#include <SDL.h>
#include "gfx/gl.h"
#include <cglm/cglm.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <math.h>

#include "system4.h"
#include "system4/ain.h"
#include "system4/cg.h"
#include "system4/file.h"
#include "system4/utfsjis.h"

#include "gfx/gfx.h"
#include "gfx/private.h"
#include "gfx/host.h"
#include "icon.h"
#include "input.h"
#include "perf_trace.h"
#include "xsystem4.h"
#include "vm.h"

struct sdl_private sdl;

static const GLchar glsl_preamble[] =
#ifdef USE_GLES
	"#version 300 es\n"
	"precision highp float;\n"
	"precision highp int;\n";
#else
	"#version 140\n";
#endif

/*
 * Transform from the window coordinate system -> clip-space.
 *
 * Window CS:  x= 0..w, y= 0..h (+y down)
 * clip-space: x=-1..1, y=-1..1 (+y up)
 *
 * +-                 -+
 * | 2/w   0    0   -1 |
 * |  0   -2/h  0    1 |
 * |  0    0    2   -1 |
 * |  0    0    0    1 |
 * +-                 -+
 */
static mat4 world_view_transform = MAT4(
	0, 0, 0, -1,
	0, 0, 0, -1,
	0, 0, 1, -1,
	0, 0, 0,  1);

static struct shader default_shader;
static struct shader present_shader;
static GLint present_scaling_uniform;
static GLint standard_opaque_uniform;

static GLuint main_surface_fb;
static struct texture main_surface;
static struct texture *view = &main_surface;
static GLint max_texture_size;
static SDL_Color clear_color = { 0, 0, 0, 255 };
static float frame_rate;
static bool wait_vsync = false;
static bool vsync_active = false;

/* Stored settings and per-frame presentation choices are separate. */
static bool window_aspect = true;
static int window_scaling = 1;
static bool window_reset_pending;
static bool window_reset_wait_restore;
static bool fullscreen_moved_window;
static int fullscreen_window_x, fullscreen_window_y;

static bool window_settings_active(void)
{
	return ain && ain->version == 14;
}

static GLchar *read_shader_file(const char *path)
{
	GLchar *source = SDL_LoadFile(path, NULL);
	if (!source) {
		char full_path[PATH_MAX];
		snprintf(full_path, PATH_MAX, XSYS4_DATA_DIR "/%s", path);
		source = SDL_LoadFile(full_path, NULL);
		if (!source)
			ERROR("Failed to load shader file %s", full_path, strerror(errno));
	}
	return source;
}

GLuint gfx_load_shader_file(const char *path, GLenum type, const char *defines)
{
	GLint shader_compiled;
	GLuint shader;
	const GLchar *source[3] = {
		glsl_preamble,
		defines ? defines : "",
		read_shader_file(path)
	};
	shader = glCreateShader(type);
	glShaderSource(shader, 3, source, NULL);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &shader_compiled);
	if (!shader_compiled) {
		GLint len;
		glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
		char *infolog = xmalloc(len + 1);
		glGetShaderInfoLog(shader, len, NULL, infolog);
		ERROR("Failed to compile shader %s: %s", path, infolog);
	}
	SDL_free((char*)source[2]);
	return shader;
}

void gfx_load_shader(struct shader *dst, const char *vertex_shader_path, const char *fragment_shader_path)
{
	GLuint program = glCreateProgram();
	GLuint vertex_shader = gfx_load_shader_file(vertex_shader_path, GL_VERTEX_SHADER, NULL);
	GLuint fragment_shader = gfx_load_shader_file(fragment_shader_path, GL_FRAGMENT_SHADER, NULL);

	glAttachShader(program, vertex_shader);
	glAttachShader(program, fragment_shader);
	glLinkProgram(program);

	GLint link_success;
	glGetProgramiv(program, GL_LINK_STATUS, &link_success);
	if (!link_success)
		ERROR("Failed to link shader: %s, %s", vertex_shader_path, fragment_shader_path);

	dst->program = program;
	dst->world_transform = glGetUniformLocation(program, "world_transform");
	dst->view_transform = glGetUniformLocation(program, "view_transform");
	dst->texture = glGetUniformLocation(program, "tex");
	dst->vertex_pos = glGetAttribLocation(program, "vertex_pos");
	dst->vertex_uv = glGetAttribLocation(program, "vertex_uv");
	dst->prepare = NULL;
}

/* Reading and building are each reported once: the build steps (creating
 * the shader, compiling, finding the vertex shader, creating the program,
 * linking) share one flag, so only the first build failure is printed. The
 * setup is still retried on every frame, so that a later frame can recover. */
static bool present_shader_warned_read, present_shader_warned_build;

static void present_shader_build_failed(const char *what, GLuint shader, GLuint program)
{
	if (present_shader_warned_build)
		return;
	present_shader_warned_build = true;
	GLchar log[512] = "";
	if (shader)
		glGetShaderInfoLog(shader, sizeof log, NULL, log);
	else if (program)
		glGetProgramInfoLog(program, sizeof log, NULL, log);
	WARNING("shaders/present.f.glsl: %s failed; using the standard presentation%s%s",
		what, log[0] ? ": " : "", log);
}

/* Presentation is optional: a failed resource setup selects the standard
 * path for this frame only, without rewriting the user's stored setting. */
static bool prepare_present_shader(void)
{
	if (present_shader.program)
		return true;
	GLchar *fragment_source = SDL_LoadFile("shaders/present.f.glsl", NULL);
	if (!fragment_source)
		fragment_source = SDL_LoadFile(XSYS4_DATA_DIR "/shaders/present.f.glsl", NULL);
	if (!fragment_source) {
		if (!present_shader_warned_read) {
			present_shader_warned_read = true;
			WARNING("Cannot read shaders/present.f.glsl; using the standard presentation");
		}
		return false;
	}
	const GLchar *source[] = { glsl_preamble, fragment_source };
	GLuint fragment = glCreateShader(GL_FRAGMENT_SHADER);
	if (!fragment) {
		SDL_free(fragment_source);
		present_shader_build_failed("creating the shader", 0, 0);
		return false;
	}
	glShaderSource(fragment, 2, source, NULL);
	glCompileShader(fragment);
	SDL_free(fragment_source);
	GLint compiled = GL_FALSE;
	glGetShaderiv(fragment, GL_COMPILE_STATUS, &compiled);
	if (!compiled) {
		present_shader_build_failed("compiling", fragment, 0);
		glDeleteShader(fragment);
		return false;
	}
	GLuint attached[2], vertex = 0;
	GLsizei count = 0;
	glGetAttachedShaders(default_shader.program, 2, &count, attached);
	for (GLsizei i = 0; i < count; i++) {
		GLint type;
		glGetShaderiv(attached[i], GL_SHADER_TYPE, &type);
		if (type == GL_VERTEX_SHADER)
			vertex = attached[i];
	}
	if (!vertex) {
		glDeleteShader(fragment);
		present_shader_build_failed("finding the vertex shader", 0, 0);
		return false;
	}
	GLuint program = glCreateProgram();
	if (!program) {
		glDeleteShader(fragment);
		present_shader_build_failed("creating the program", 0, 0);
		return false;
	}
	glAttachShader(program, vertex);
	glAttachShader(program, fragment);
	glLinkProgram(program);
	glDeleteShader(fragment);
	GLint linked = GL_FALSE;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	if (!linked) {
		present_shader_build_failed("linking", 0, program);
		glDeleteProgram(program);
		return false;
	}
	present_shader = (struct shader){
		.program = program,
		.world_transform = glGetUniformLocation(program, "world_transform"),
		.view_transform = glGetUniformLocation(program, "view_transform"),
		.texture = glGetUniformLocation(program, "tex"),
		.vertex_pos = glGetAttribLocation(program, "vertex_pos"),
		.vertex_uv = glGetAttribLocation(program, "vertex_uv")
	};
	present_scaling_uniform = glGetUniformLocation(program, "scaling");
	return true;
}

static void prepare_present_job(struct gfx_render_job *job, void *data)
{
	glUniform1i(present_scaling_uniform, *(int *)data);
}

static void prepare_standard_present_job(struct gfx_render_job *job, void *data)
{
	glUniform1i(standard_opaque_uniform, 1);
}

static int gl_initialize(void)
{
	gfx_load_shader(&default_shader, "shaders/render.v.glsl", "shaders/render.f.glsl");
	standard_opaque_uniform = glGetUniformLocation(default_shader.program, "opaque");

	const struct gfx_vertex vertex_data[] = {
		//  x,   y,   z,   w,   u,   v
		{ 0.f, 0.f, 0.f, 1.f, 0.f, 0.f },
		{ 1.f, 0.f, 0.f, 1.f, 1.f, 0.f },
		{ 0.f, 1.f, 0.f, 1.f, 0.f, 1.f },
		{ 1.f, 1.f, 0.f, 1.f, 1.f, 1.f }
	};

	const GLuint rect_index_data[] = { 0, 1, 3, 2 };
	const GLuint line_index_data[] = { 0, 3 };

	glGenVertexArrays(1, &sdl.gl.vao);
	glBindVertexArray(sdl.gl.vao);

	glGenBuffers(1, &sdl.gl.vbo);
	glBindBuffer(GL_ARRAY_BUFFER, sdl.gl.vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(vertex_data), vertex_data, GL_STATIC_DRAW);
	glGenBuffers(1, &sdl.gl.quad_vbo);

	glGenBuffers(1, &sdl.gl.rect_ibo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sdl.gl.rect_ibo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, 4 * sizeof(GLuint), rect_index_data, GL_STATIC_DRAW);

	glGenBuffers(1, &sdl.gl.line_ibo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sdl.gl.line_ibo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, 2 * sizeof(GLuint), line_index_data, GL_STATIC_DRAW);

	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

	glBindVertexArray(0);

	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);

	return 0;
}

static void set_window_title(void)
{
	char title[1024] = { [1023] = 0 };
	char *game_name = game_to_utf8(config.game_name, 0);
	snprintf(title, 1023, "%s - XSystem4", game_name);
	free(game_name);

	SDL_SetWindowTitle(sdl.window, title);
}

static bool gfx_initialized = false;

/*
 * Reduce window size if the display resolution is smaller than the game
 * resolution.
 */
static void init_window_size(void)
{
#ifndef __ANDROID__
	int display_id = SDL_GetWindowDisplayIndex(sdl.window);
	if (display_id < 0)
		return;

	SDL_Rect bounds;
	if (SDL_GetDisplayUsableBounds(display_id, &bounds) < 0)
		return;

	int w, h;
	SDL_GetWindowSize(sdl.window, &w, &h);
	if (bounds.w > w && bounds.h > h)
		return;

	int border_top, border_bot;
	if (SDL_GetWindowBordersSize(sdl.window, &border_top, NULL, &border_bot, NULL) < 0)
		return;

	int scaled_h = bounds.h - (border_top + border_bot);
	int scaled_w = ((float)scaled_h / h) * w;
	int scaled_x = bounds.w / 2 - scaled_w / 2;

	SDL_SetWindowSize(sdl.window, scaled_w, scaled_h);
	SDL_SetWindowPosition(sdl.window, bounds.x + scaled_x, bounds.y + border_top);
#endif
}

int gfx_init(void)
{
	if (gfx_initialized)
		return true;

	uint32_t flags = SDL_INIT_VIDEO | SDL_INIT_AUDIO;
	if (config.joypad)
		flags |= SDL_INIT_GAMECONTROLLER;
	if (SDL_Init(flags) < 0)
		ERROR("SDL_Init failed: %s", SDL_GetError());

#ifdef USE_GLES
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif

	sdl.format = SDL_AllocFormat(SDL_PIXELFORMAT_RGBA32);
	sdl.window =  SDL_CreateWindow("XSystem4",
				       SDL_WINDOWPOS_UNDEFINED,
				       SDL_WINDOWPOS_UNDEFINED,
				       config.view_width,
				       config.view_height,
				       SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
	if (!sdl.window)
		ERROR("SDL_CreateWindow failed: %s", SDL_GetError());
#ifdef __APPLE__
	/* Native geometry for the window reset only; SDL keeps its focus handling. */
	if (window_settings_active() && !gfx_host_attach(sdl.window))
		WARNING("Native window controls unavailable");
#endif

	set_window_title();

	sdl.gl.context = SDL_GL_CreateContext(sdl.window);
	if (!sdl.gl.context)
		ERROR("SDL_GL_CreateContext failed: %s", SDL_GetError());

#ifndef USE_GLES
	glewExperimental = GL_TRUE;
	GLenum err = glewInit();
	if (err != GLEW_OK && err != GLEW_ERROR_NO_GLX_DISPLAY)
		ERROR("glewInit failed");
#endif

	SDL_GL_SetSwapInterval(wait_vsync ? 1 : 0);
	vsync_active = SDL_GL_GetSwapInterval() != 0;
	gl_initialize();
	gfx_draw_init();
	gfx_set_window_logical_size(config.view_width, config.view_height);
	init_window_size();
	atexit(gfx_fini);
	gfx_clear();
	icon_init();
	gfx_initialized = true;
	return 0;
}

void gfx_fini(void)
{
	gfx_host_detach(sdl.window);
	glDeleteProgram(present_shader.program);
	glDeleteProgram(default_shader.program);
	SDL_DestroyWindow(sdl.window);
	SDL_FreeFormat(sdl.format);
	SDL_Quit();
}

Texture *gfx_main_surface(void)
{
	return &main_surface;
}

static void main_surface_init(int w, int h)
{
	gfx_delete_texture(&main_surface);

	glGenTextures(1, &main_surface.handle);
	glBindTexture(GL_TEXTURE_2D, main_surface.handle);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glBindTexture(GL_TEXTURE_2D, 0);

	main_surface.w = w;
	main_surface.h = h;

	glGenFramebuffers(1, &main_surface_fb);
	glBindFramebuffer(GL_FRAMEBUFFER, main_surface_fb);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, main_surface.handle, 0);
}

void gfx_set_window_logical_size(int w, int h)
{
	sdl.w = w;
	sdl.h = h;
	world_view_transform[0][0] = 2.0 / w;
	world_view_transform[1][1] = 2.0 / h;
	gfx_update_screen_scale();
	main_surface_init(w, h);
}

/* Display mode for exclusive fullscreen (type 0 == 0). The rule is the one
 * of the original's EnumDisplaySettings enumerator (0x730fc0): among the
 * modes at least as large as the logical size, starting from 9999x9999, a
 * mode replaces the best one only when BOTH its width and its height are
 * smaller. That enumerator is the original's fallback; its usual path is
 * probably another selector (internal mode 0), which is not reproduced.
 * The original applies the rule in the order Windows lists the modes, and
 * that order has not been verified, so this is the port's counterpart of
 * the rule, not an equivalent of it.
 * SDL lists the modes from large to small (width, then height). Walked in
 * that order the rule skips a mode equal to the logical size when the best
 * mode so far already has the same width or the same height (1280x800 taken
 * as the best before 1280x720 is reached); a taller mode that comes first
 * without becoming the best does no harm. So SDL's list is walked
 * backwards, from small to large. Of the size that
 * wins, the mode SDL lists first is used (SDL orders equal sizes by bit
 * depth, then refresh rate, highest first). */
static bool window_fullscreen_mode(SDL_DisplayMode *selected)
{
	int best_w = 9999, best_h = 9999;
	bool found = false;
	int count = SDL_GetNumDisplayModes(0);
	SDL_DisplayMode mode;
	for (int i = count - 1; i >= 0; i--) {
		if (SDL_GetDisplayMode(0, i, &mode) < 0)
			continue;
		if (mode.w >= sdl.w && mode.h >= sdl.h &&
				mode.w < best_w && mode.h < best_h) {
			best_w = mode.w;
			best_h = mode.h;
			found = true;
		}
	}
	for (int i = 0; found && i < count; i++) {
		if (SDL_GetDisplayMode(0, i, &mode) == 0 &&
				mode.w == best_w && mode.h == best_h) {
			*selected = mode;
			return true;
		}
	}
	return false;
}

/* The system's own full screen (v14, macOS). The window's green button, the
 * View menu or Ctrl+Cmd+F put the window in a fullscreen Space without SDL:
 * SDL 2.32.10 keeps its window flags without a fullscreen bit, so
 * gfx_is_fullscreen (IsFullScreen) is false and the config page shows
 * "window". Asking exclusive fullscreen then (ratio "standard") is not
 * possible: SDL does not take the Space path for it and clears the window's
 * fullscreen style directly, and AppKit throws an exception for a style
 * cleared outside a fullscreen transition, which ends the game.
 *
 * So the port treats the user's own Space as the desktop fullscreen of the
 * "fixed" ratio, whatever ratio is stored:
 *  - Adopt: once the native window is in a Space and settled while SDL's
 *    flags have no fullscreen bit, ask SDL for desktop fullscreen. SDL finds
 *    the window already in the Space and changes only its flags; the native
 *    window does not move. From then on IsFullScreen is true, and "window",
 *    "standard" and F11 go through SDL's own desktop fullscreen paths (SDL
 *    leaves the Space first, waiting for it, before exclusive fullscreen).
 *    SDL took the Space's frame as the windowed rect meanwhile; give it back
 *    the rect from before the Space, so leaving exclusive fullscreen later
 *    returns to that size (in fullscreen these two calls only store it).
 *  - Sync back: when the user leaves a desktop fullscreen Space the same
 *    way (also the game's own), SDL keeps the desktop bit; clear it, already
 *    while the exit animates. SDL then waits for the exit (a few hundred ms)
 *    and changes only its flags. Left alone, SDL 2.32.10 itself tries to put
 *    a window with the desktop bit back into its Space after such an exit,
 *    pumping events for about 14 s in its wait loop (the public head froze
 *    that long, and the window may end up in the Space again).
 * Requests while a native transition animates are refused in
 * gfx_set_fullscreen.
 *
 * When: between two frames (gfx_sync_system_full_screen, from
 * SystemService.UpdateView), and first thing in each request of the game's
 * own (fullscreen, window, ratio, F11, window reset). Never from the event
 * pump: HLLs pump events in the middle of a frame, and the config page sets
 * its window/full boxes from IsFullScreen when a frame begins and asks
 * for the box's state when it ends; IsFullScreen changing between the two
 * makes it ask to leave the Space just adopted (or, after the user left it,
 * to enter fullscreen again, exclusive with ratio standard). */
/* SDL ticks when a native transition was last seen going on (an event pump,
 * a refused request), or when a call that SDL made wait for one returned; 0
 * never. An F11 key event stamped before then is refused even when the game
 * handles it after the transition (the frame end follows the user's exit and
 * waits for it while SDL's wait loop takes the key; toggling then would enter
 * fullscreen again). The stamp is when SDL took the key from the system (its
 * event pump), not when it was pressed. So around a long frame that spans
 * the end of a transition, one F11 can be refused although it came after the
 * end (the pump that takes it still sees the transition), or let through
 * although it came before (taken after the Did notice). */
static uint32_t native_transition_seen;

static void native_transition_note(void)
{
	native_transition_seen = SDL_GetTicks();
	if (!native_transition_seen)
		native_transition_seen = 1;
}

static void window_sync_native_space(void)
{
	static bool warned;
	bool in_space;
	if (!window_settings_active() || !sdl.window || !gfx_host_space_state(sdl.window, &in_space))
		return;
	uint32_t flags = SDL_GetWindowFlags(sdl.window);
	uint32_t target;
	if (in_space && !(flags & SDL_WINDOW_FULLSCREEN))
		target = SDL_WINDOW_FULLSCREEN_DESKTOP;
	else if (!in_space && (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP)
		target = 0;
	else
		return;
	bool waits = gfx_host_native_transition(sdl.window);
	uint64_t perf_start = perf_trace_on() ? perf_trace_now() : 0;
	int result = SDL_SetWindowFullscreen(sdl.window, target);
	gfx_host_fullscreen_call_finished(sdl.window);
	if (waits)
		native_transition_note();
	if (perf_start)
		perf_trace_slow_call("follow-system-full-screen", target, result, perf_trace_now() - perf_start);
	if (result < 0) {
		if (!warned)
			WARNING("Cannot follow the system full screen: %s", SDL_GetError());
		warned = true;
		return;
	}
	/* Taken only once adopted: a failed attempt keeps it for the next. */
	SDL_Rect windowed;
	bool have_windowed = target && gfx_host_take_space_windowed(sdl.window, &windowed);
	if (have_windowed && windowed.w > 0 && windowed.h > 0) {
		SDL_SetWindowSize(sdl.window, windowed.w, windowed.h);
		SDL_SetWindowPosition(sdl.window, windowed.x, windowed.y);
	}
}

void gfx_sync_system_full_screen(void)
{
	window_sync_native_space();
}

/* After window_sync_native_space: the native window is still in a Space SDL
 * does not know (adopting it failed). A request that goes on from here takes
 * the path that ends as described above (exclusive), or resizes the window
 * inside the Space (the window reset); refuse it. Warn once until a request
 * passes this check again. */
static bool window_refuse_unadopted_space(void)
{
	static bool warned;
	bool in_space;
	if (!gfx_host_space_state(sdl.window, &in_space) || !in_space ||
			(SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_FULLSCREEN)) {
		warned = false;
		return false;
	}
	if (!warned)
		WARNING("Window change refused: the window is in the system full screen and could not follow it");
	warned = true;
	return true;
}

bool gfx_set_fullscreen(bool enable)
{
	static bool refusal_warned;
	uint32_t flags = enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0;
	bool v14 = window_settings_active();
	if (v14 && !sdl.window)
		return false;
	if (v14) {
		/* During the user's own transition SDL's flags and AppKit's state
		 * disagree, and an exclusive request ends as above. Refuse every
		 * request; the config page sets its boxes from IsFullScreen each
		 * frame, so it does not ask again. Warn once per transition. */
		if (gfx_host_native_transition(sdl.window)) {
			native_transition_note();
			if (!refusal_warned)
				WARNING("Full screen change refused: the window is entering or leaving the system full screen");
			refusal_warned = true;
			return false;
		}
		refusal_warned = false;
		window_sync_native_space();
		if (window_refuse_unadopted_space())
			return false;
	}
	if (v14 && enable) {
		/* A newer fullscreen request supersedes an unfinished window reset. */
		window_reset_pending = window_reset_wait_restore = false;
		if (!window_aspect) {
			SDL_DisplayMode mode;
			if (!window_fullscreen_mode(&mode) ||
					SDL_SetWindowDisplayMode(sdl.window, &mode) < 0) {
				WARNING("No usable fullscreen display mode");
				return false;
			}
			flags = SDL_WINDOW_FULLSCREEN;
		}
		/* The native fullscreen target is the primary display. Keep the
		 * previous window position when SDL must move there first. */
		if (!gfx_is_fullscreen() && SDL_GetWindowDisplayIndex(sdl.window) > 0) {
			SDL_GetWindowPosition(sdl.window,
					&fullscreen_window_x, &fullscreen_window_y);
			fullscreen_moved_window = true;
			SDL_SetWindowPosition(sdl.window,
					SDL_WINDOWPOS_CENTERED_DISPLAY(0),
					SDL_WINDOWPOS_CENTERED_DISPLAY(0));
		}
	}
	uint64_t perf_start = perf_trace_on() ? perf_trace_now() : 0;
	int result = SDL_SetWindowFullscreen(sdl.window, flags);
	if (v14)
		gfx_host_fullscreen_call_finished(sdl.window);
	if (perf_start)
		perf_trace_slow_call("set-full-screen", flags, result, perf_trace_now() - perf_start);
	if (result < 0) {
		WARNING("Failed to set fullscreen mode: %s", SDL_GetError());
		if (v14 && fullscreen_moved_window && !gfx_is_fullscreen()) {
			SDL_SetWindowPosition(sdl.window, fullscreen_window_x,
					fullscreen_window_y);
			fullscreen_moved_window = false;
		}
		return false;
	}
	if (v14 && !enable && fullscreen_moved_window) {
		SDL_SetWindowPosition(sdl.window, fullscreen_window_x,
				fullscreen_window_y);
		fullscreen_moved_window = false;
	}
	return true;
}

bool gfx_is_fullscreen(void)
{
	if (window_settings_active() && !sdl.window)
		return false;
	return SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_FULLSCREEN_DESKTOP;
}

void gfx_set_window_settings(bool aspect, int scaling)
{
	if (!window_settings_active())
		return;
	bool aspect_changed = aspect != window_aspect;
	window_aspect = aspect;
	window_scaling = scaling;
	if (aspect_changed)
		window_sync_native_space();
	if (aspect_changed && sdl.window && gfx_is_fullscreen()) {
		/* The native setter (0x4c1520) stores the new value first and
		 * ignores whether leaving and re-entering fullscreen succeed; it
		 * re-enters even when leaving failed. Here SystemService has
		 * stored the new value as well, but fullscreen is re-entered only
		 * after leaving it succeeded. */
		if (gfx_set_fullscreen(false))
			gfx_set_fullscreen(true);
	}
}

static void window_reset_geometry(void)
{
	struct gfx_host_geometry geometry;
	window_reset_pending = false;
	if (!gfx_host_get_geometry(sdl.window, &geometry))
		return;
	/* The port's configured initial client size stands in for the native
	 * settings service. Do not shrink it to the desktop's usable area. */
	int width = config.view_width, height = config.view_height;
	if (width <= 0 || height <= 0)
		return;
	double outer_w = geometry.outer.w + width - geometry.client.w;
	double outer_h = geometry.outer.h + height - geometry.client.h;
	double x = geometry.primary.x + trunc((geometry.primary.w - outer_w) / 2);
	double y = geometry.primary.y + fmax(trunc((geometry.primary.h - outer_h) / 2), 0);
	SDL_SetWindowSize(sdl.window, width, height);
	gfx_host_set_outer_position(sdl.window, x, y);
}

bool gfx_init_main_window_pos_size(void)
{
	if (!window_settings_active() || !sdl.window)
		return true;
	window_reset_pending = window_reset_wait_restore = false;
	/* In the user's own Space, leave it as from any desktop fullscreen
	 * instead of resizing the window inside the Space. */
	window_sync_native_space();
	if (window_refuse_unadopted_space())
		return true;
	if (SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_MINIMIZED) {
		SDL_RestoreWindow(sdl.window);
		if (SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_MINIMIZED) {
			/* Cocoa may notify SDL after this call returns. Keep the
			 * request until restoration, replacement, or window teardown. */
			window_reset_pending = window_reset_wait_restore = true;
			return true;
		}
	}
	if (gfx_is_fullscreen() && !gfx_set_fullscreen(false))
		return true;
	SDL_RestoreWindow(sdl.window);
	if (gfx_host_transitioning(sdl.window)) {
		window_reset_pending = true;
		return true;
	}
	window_reset_geometry();
	return true;
}

void gfx_flush_window_events(void)
{
	if (!window_settings_active() || !sdl.window) {
		window_reset_pending = window_reset_wait_restore = false;
		return;
	}
	if (gfx_host_native_transition(sdl.window))
		native_transition_note();
	if (SDL_HasEvent(SDL_WINDOWEVENT))
		return;
	if (window_reset_pending && window_reset_wait_restore) {
		if (SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_MINIMIZED)
			return;
		gfx_init_main_window_pos_size();
	}
	if (window_reset_pending) {
		if (gfx_host_transitioning(sdl.window))
			return;
		/* The user's own Space counts as fullscreen here as well: a reset
		 * still waiting when the user entered one (the green button pressed
		 * while it waited for a transition) is dropped like one waiting
		 * when fullscreen was entered, never done inside the Space. This is
		 * the event pump, so it does not adopt the Space (see above). */
		bool in_space = false;
		if (gfx_is_fullscreen() ||
				(SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_MINIMIZED) ||
				(gfx_host_space_state(sdl.window, &in_space) && in_space))
			window_reset_pending = false;
		else
			window_reset_geometry();
	}
}

void gfx_toggle_fullscreen(void)
{
	gfx_toggle_fullscreen_at(0);
}

void gfx_toggle_fullscreen_at(uint32_t pressed_at)
{
	static bool late_warned;
	/* Stamped before a native transition was last seen (native_transition_seen). */
	if (window_settings_active() && sdl.window && pressed_at && native_transition_seen &&
			(int32_t)(native_transition_seen - pressed_at) >= 0) {
		if (!late_warned)
			WARNING("F11 ignored: pressed while the window was entering or leaving the system full screen");
		late_warned = true;
		return;
	}
	late_warned = false;
	/* F11 in the user's own Space leaves it (adopted first). During a native
	 * transition gfx_set_fullscreen refuses it; following an exit first
	 * would turn it into a request to enter again. */
	if (!(window_settings_active() && sdl.window && gfx_host_native_transition(sdl.window)))
		window_sync_native_space();
	gfx_set_fullscreen(!gfx_is_fullscreen());
}

void gfx_update_screen_scale(void)
{
	int display_w, display_h;
	SDL_GL_GetDrawableSize(sdl.window, &display_w, &display_h);
	if (window_settings_active()) {
		if (display_w <= 0 || display_h <= 0 || sdl.w <= 0 || sdl.h <= 0) {
			sdl.viewport = (SDL_Rect){ 0, 0, 0, 0 };
			return;
		}
		/* 0x4c4c60 fits width first, truncates, then tests the height. */
		int64_t fit_h = (int64_t)display_w * sdl.h / sdl.w;
		int w = display_w;
		if (fit_h > display_h) {
			fit_h = display_h;
			w = (int64_t)display_h * sdl.w / sdl.h;
		}
		int h = fit_h;
		sdl.viewport = (SDL_Rect){ max((display_w - w) / 2, 0),
			max((display_h - h) / 2, 0), w, h };
		return;
	}

	if (display_w * sdl.h == display_h * sdl.w) {
		// The aspect ratios are the same, just scale appropriately.
		sdl.viewport.x = 0;
		sdl.viewport.y = 0;
		sdl.viewport.w = display_w;
		sdl.viewport.h = display_h;
		return;
	}

	double logical_aspect = (double)sdl.w / sdl.h;
	double display_aspect = (double)display_w / display_h;
	if (logical_aspect > display_aspect) {
		// letterbox
		sdl.viewport.w = display_w;
		sdl.viewport.h = sdl.h * display_w / sdl.w;
		sdl.viewport.x = 0;
		sdl.viewport.y = (display_h - sdl.viewport.h) / 2;
	} else {
		// pillarbox (side bars)
		sdl.viewport.w = sdl.w * display_h / sdl.h;
		sdl.viewport.h = display_h;
		sdl.viewport.x = (display_w - sdl.viewport.w) / 2;
		sdl.viewport.y = 0;
	}
}

void gfx_set_wait_vsync(bool wait)
{
	wait_vsync = wait;
	if (gfx_initialized) {
		SDL_GL_SetSwapInterval(wait ? 1 : 0);
		vsync_active = SDL_GL_GetSwapInterval() != 0;
	}
}

void gfx_flush(void)
{
	uint64_t perf_start = perf_trace_on() ? perf_trace_now() : 0;
	glFlush();
	if (perf_start)
		perf_trace_draw(perf_trace_now() - perf_start);
}

bool gfx_vsync_active(void)
{
	return vsync_active;
}

bool gfx_window_active(void)
{
	return gfx_initialized && (SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_INPUT_FOCUS);
}

// The window a modal box belongs to; NULL while there is none on the screen.
SDL_Window *gfx_dialog_window(void)
{
	if (!gfx_initialized || !sdl.window || (SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_HIDDEN))
		return NULL;
	return sdl.window;
}

void gfx_set_clear_color(int r, int g, int b, int a)
{
	clear_color.r = max(0, min(255, r));
	clear_color.g = max(0, min(255, g));
	clear_color.b = max(0, min(255, b));
	clear_color.a = max(0, min(255, a));
}

void gfx_clear(void)
{
	glClearColor(clear_color.r / 255.f, clear_color.g / 255.f, clear_color.b / 255.f, clear_color.a / 255.f);
	glClear(GL_COLOR_BUFFER_BIT);
}

static mat4 mw_transform = GLM_MAT4_IDENTITY_INIT;

void gfx_set_view_offset(int x, int y)
{
	glm_mat4_identity(mw_transform);
	if (!x && !y)
		return;
	vec3 off = { (float)x / config.view_width, (float)y / config.view_height, 0 };
	glm_translate(mw_transform, off);
}

float gfx_get_frame_rate(void)
{
	return frame_rate;
}

static void gfx_update_frame_rate_counter(void)
{
	static uint64_t timestamp;
	static int frame_count;

	frame_count++;
	uint64_t current_time = SDL_GetTicks64();
	if (current_time > timestamp + 1000) {
		frame_rate = frame_count * 1000.f / (current_time - timestamp);
		timestamp = current_time;
		frame_count = 0;
	}
}


/* Opt-in wall-time telemetry. A sample is recorded only after SwapWindow
 * returns, never for an update/render call that did not present. */
#define STAGE2_PERF_SAMPLES 4096
static struct {
	bool initialized, enabled;
	uint64_t frequency, previous_present, window_start;
	uint64_t frames, total_swap, max_interval, max_swap;
	unsigned samples, over33, over50;
	uint64_t intervals[STAGE2_PERF_SAMPLES], swaps[STAGE2_PERF_SAMPLES];
} stage2_perf;

static uint64_t gfx_stage2_perf_begin_swap(void)
{
	if (!stage2_perf.initialized) {
		stage2_perf.initialized = true;
		const char *value = getenv("XSYS4_STAGE2_PERF");
		stage2_perf.enabled = value && *value && strcmp(value, "0");
		if (stage2_perf.enabled) {
			stage2_perf.frequency = SDL_GetPerformanceFrequency();
			if (!stage2_perf.frequency)
				stage2_perf.enabled = false;
		}
	}
	return stage2_perf.enabled ? SDL_GetPerformanceCounter() : 0;
}

static int gfx_stage2_perf_compare(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

static void gfx_stage2_perf_presented(uint64_t swap_start, uint64_t presented)
{
	if (!stage2_perf.previous_present) {
		stage2_perf.previous_present = stage2_perf.window_start = presented;
		return;
	}
	uint64_t interval = presented - stage2_perf.previous_present;
	uint64_t swap = presented - swap_start;
	stage2_perf.previous_present = presented;
	stage2_perf.frames++;
	stage2_perf.total_swap += swap;
	stage2_perf.max_interval = max(stage2_perf.max_interval, interval);
	stage2_perf.max_swap = max(stage2_perf.max_swap, swap);
	perf_trace_presented(interval, swap);
	// Long intervals: more than 33 ms / 50 ms between two presents.
	if (interval * 1000 > stage2_perf.frequency * 33)
		stage2_perf.over33++;
	if (interval * 1000 > stage2_perf.frequency * 50)
		stage2_perf.over50++;
	if (stage2_perf.samples < STAGE2_PERF_SAMPLES) {
		stage2_perf.intervals[stage2_perf.samples] = interval;
		stage2_perf.swaps[stage2_perf.samples++] = swap;
	}
	uint64_t elapsed = presented - stage2_perf.window_start;
	if ((double)elapsed / stage2_perf.frequency < 5.0)
		return;

	qsort(stage2_perf.intervals, stage2_perf.samples, sizeof(uint64_t), gfx_stage2_perf_compare);
	qsort(stage2_perf.swaps, stage2_perf.samples, sizeof(uint64_t), gfx_stage2_perf_compare);
	// Nearest-rank p95; expose sample count if an unusually fast caller caps it.
	unsigned p95 = (stage2_perf.samples * 95 + 99) / 100 - 1;
	double ms_per_tick = 1000.0 / stage2_perf.frequency;
	// Input, wait and mode fields of the opt-in diagnostics (perf_trace.h).
	char extra[512];
	perf_trace_window_fields(extra, sizeof extra);
	NOTICE("STAGE2_PERF t_ms=%llu window_ms=%.3f presents=%llu samples=%u avg_fps=%.3f p95_interval_ms=%.3f max_interval_ms=%.3f avg_swap_ms=%.3f p95_swap_ms=%.3f max_swap_ms=%.3f gt33=%u gt50=%u window_flags=0x%x vsync=%d%s",
		(unsigned long long)SDL_GetTicks64(), elapsed * ms_per_tick,
		(unsigned long long)stage2_perf.frames, stage2_perf.samples,
		stage2_perf.frames * (double)stage2_perf.frequency / elapsed,
		stage2_perf.intervals[p95] * ms_per_tick, stage2_perf.max_interval * ms_per_tick,
		stage2_perf.total_swap * ms_per_tick / stage2_perf.frames,
		stage2_perf.swaps[p95] * ms_per_tick, stage2_perf.max_swap * ms_per_tick,
		stage2_perf.over33, stage2_perf.over50, SDL_GetWindowFlags(sdl.window), SDL_GL_GetSwapInterval(), extra);
	perf_trace_window_end(gfx_host_occluded(sdl.window), gfx_host_native_transition(sdl.window));
	stage2_perf.window_start = presented;
	stage2_perf.frames = stage2_perf.total_swap = 0;
	stage2_perf.max_interval = stage2_perf.max_swap = 0;
	stage2_perf.samples = stage2_perf.over33 = stage2_perf.over50 = 0;
}

void gfx_swap(void)
{
	// Drawing up to the swap counts for the opt-in split (perf_trace.h).
	uint64_t perf_draw_start = perf_trace_on() ? perf_trace_now() : 0;
	// Test facility: periodically dump the main surface when
	// XSYS4_SCREENSHOT_DIR is set (framebuffer capture; unaffected by
	// window occlusion). Used by the port's runtime gates.
	// XSYS4_SCREENSHOT_SCHEDULE="start,step,count" (ms) replaces the
	// default of one shot every 2 s from 2 s on, 40 shots.
	{
		static const char *shot_dir = NULL;
		static bool shot_checked = false;
		static uint32_t next_shot = 2000;
		static uint32_t shot_step = 2000;
		static int shot_max = 40;
		static int shot_count = 0;
		if (!shot_checked) {
			shot_dir = getenv("XSYS4_SCREENSHOT_DIR");
			const char *sched = getenv("XSYS4_SCREENSHOT_SCHEDULE");
			unsigned start, step;
			int count;
			if (sched && sscanf(sched, "%u,%u,%d", &start, &step, &count) == 3
					&& step > 0 && count > 0 && count <= 1000) {
				next_shot = start;
				shot_step = step;
				shot_max = count;
			}
			shot_checked = true;
		}
		if (shot_dir && shot_count < shot_max && SDL_GetTicks() > next_shot) {
			char path[PATH_MAX];
			snprintf(path, sizeof(path), "%s/xsys4_t%02d.png", shot_dir, shot_count);
			// Read back here; compress and write on a worker thread.
			Texture *t = gfx_main_surface();
			gfx_write_pixels_async(gfx_get_pixels(t), t->w, t->h, path, ALCG_PNG);
			// The cursor is not in the shot: where the program read it
			// then, so that the hover a shot shows can be told apart
			// (a scheduled pointer, a move, or the real mouse).
			int mx, my;
			enum mouse_pos_source source = mouse_peek_pos(&mx, &my);
			NOTICE("S2 shot xsys4_t%02d.png ms=%u cursor=%d,%d (%s%s)", shot_count, SDL_GetTicks(),
					mx, my, mouse_pos_source_name(source),
					source == MOUSE_POS_SDL && !mouse_focus ? ", outside the window" : "");
			if (unlikely(input_state_on)) {
				char name[32];
				snprintf(name, sizeof(name), "xsys4_t%02d.png", shot_count);
				input_state_shot(name);
			}
			shot_count++;
			next_shot += shot_step;
		}
		// A shot that XSYS4_AUTO_INPUT_FILE asked for (src/input.c).
		const char *path;
		if (unlikely(input_auto_shots_waiting > 0) && (path = input_auto_shot_next())) {
			Texture *t = gfx_main_surface();
			gfx_write_pixels_async_atomic(gfx_get_pixels(t), t->w, t->h, path, ALCG_PNG);
			int mx, my;
			enum mouse_pos_source source = mouse_peek_pos(&mx, &my);
			const char *name = strrchr(path, '/');
			NOTICE("S2 shot %s ms=%u cursor=%d,%d (%s%s)", name ? name + 1 : path, SDL_GetTicks(),
					mx, my, mouse_pos_source_name(source),
					source == MOUSE_POS_SDL && !mouse_focus ? ", outside the window" : "");
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(sdl.viewport.x, sdl.viewport.y, sdl.viewport.w, sdl.viewport.h);
	gfx_clear();

	static mat4 wv_transform = MAT4(
		2,  0, 0, -1,
		0, -2, 0,  1,
		0,  0, 1,  0,
		0,  0, 0,  1);
	struct gfx_render_job job = {
		.shader = &default_shader,
		.shape = GFX_RECTANGLE,
		.texture = view->handle,
		.world_transform = mw_transform[0],
		.view_transform = wv_transform[0],
		.data = view
	};
	bool v14 = window_settings_active();
	GLint min_filter = GL_LINEAR, mag_filter = GL_LINEAR;
	GLint wrap_s = GL_REPEAT, wrap_t = GL_REPEAT;
	int effective_scaling = window_scaling;
	struct shader standard_present_shader = default_shader;
	bool standard_fallback = false;
	if (v14) {
		int drawable_w = 0, drawable_h = 0;
		SDL_GL_GetDrawableSize(sdl.window, &drawable_w, &drawable_h);
		/* 0x4c4050 bypasses the scaling pass when the complete target
		 * matches the logical size (0x4c4c60), even with Bicubic stored.
		 * Compare the target, not the fitted content rectangle. */
		if (drawable_w <= 0 || drawable_h <= 0 ||
				(drawable_w == sdl.w && drawable_h == sdl.h))
			effective_scaling = 0;
		if (prepare_present_shader()) {
			present_shader.prepare = prepare_present_job;
			job.shader = &present_shader;
			job.data = &effective_scaling;
		} else {
			if (effective_scaling == 1)
				effective_scaling = 0;
			/* The standard native presentation ignores source alpha.
			 * Reuse the already linked shader without another allocation. */
			standard_present_shader.prepare = prepare_standard_present_job;
			job.shader = &standard_present_shader;
			standard_fallback = true;
		}
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, view->handle);
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &min_filter);
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &mag_filter);
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &wrap_s);
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &wrap_t);
		/* Only effective zero selects linear; unknown integers retain the
		 * standard shader with point sampling, as does the native selector. */
		GLint filter = effective_scaling == 0 ? GL_LINEAR : GL_NEAREST;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	gfx_render(&job);
	if (standard_fallback) {
		glUseProgram(default_shader.program);
		glUniform1i(standard_opaque_uniform, 0);
		glUseProgram(0);
	}
	if (v14) {
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_filter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_s);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_t);
	}

	uint64_t perf_swap_start = gfx_stage2_perf_begin_swap();
	if (perf_draw_start && perf_swap_start)
		perf_trace_draw(perf_swap_start - perf_draw_start);
	SDL_GL_SwapWindow(sdl.window);
	if (stage2_perf.enabled)
		gfx_stage2_perf_presented(perf_swap_start, SDL_GetPerformanceCounter());
	glBindFramebuffer(GL_FRAMEBUFFER, main_surface_fb);
	glViewport(0, 0, sdl.w, sdl.h);

	gfx_update_frame_rate_counter();
}

void gfx_set_view(struct texture *t)
{
	view = t;
}

void gfx_reset_view(void)
{
	view = &main_surface;
}

/*
 * Set up mandatory shader arguments.
 */
void gfx_prepare_job(struct gfx_render_job *job)
{
	glUseProgram(job->shader->program);

	glUniformMatrix4fv(job->shader->world_transform, 1, GL_FALSE, job->world_transform);
	glUniformMatrix4fv(job->shader->view_transform, 1, GL_FALSE, job->view_transform);

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, job->texture);
	glUniform1i(job->shader->texture, 0);

	if (job->shader->prepare)
		job->shader->prepare(job, job->data);
}

/*
 * Execute a render job set up previously with gfx_prepare_job.
 */
void gfx_run_job(struct gfx_render_job *job)
{
	glBindVertexArray(sdl.gl.vao);
	glEnableVertexAttribArray(job->shader->vertex_pos);
	glEnableVertexAttribArray(job->shader->vertex_uv);

	glBindBuffer(GL_ARRAY_BUFFER, job->shape == GFX_QUADRILATERAL ? sdl.gl.quad_vbo : sdl.gl.vbo);
	glVertexAttribPointer(job->shader->vertex_pos, 4, GL_FLOAT, GL_FALSE, sizeof(struct gfx_vertex), NULL);
	glVertexAttribPointer(job->shader->vertex_uv, 2, GL_FLOAT, GL_FALSE, sizeof(struct gfx_vertex), (void*)offsetof(struct gfx_vertex, u));

	switch (job->shape) {
	case GFX_RECTANGLE:
	case GFX_QUADRILATERAL:
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sdl.gl.rect_ibo);
		glDrawElements(GL_TRIANGLE_FAN, 4, GL_UNSIGNED_INT, NULL);
		break;
	case GFX_LINE:
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sdl.gl.line_ibo);
		glDrawElements(GL_LINES, 2, GL_UNSIGNED_INT, NULL);
		break;
	}

	glDisableVertexAttribArray(job->shader->vertex_pos);
	glDisableVertexAttribArray(job->shader->vertex_uv);
	glBindVertexArray(0);
	glUseProgram(0);
}

void gfx_render(struct gfx_render_job *job)
{
	if (!job->shader) {
		job->shader = &default_shader;
		gfx_prepare_job(job);
		gfx_run_job(job);
		job->shader = NULL;
	} else {
		gfx_prepare_job(job);
		gfx_run_job(job);
	}
}

void _gfx_render_texture(struct shader *s, struct texture *t, Rectangle *r, void *data)
{
	if (!t->handle) {
		WARNING("Attempted to render uninitialized texture");
		return;
	}

	mat4 world_transform = WORLD_TRANSFORM(t->w, t->h, r ? r->x : 0, r ? r->y : 0);

	struct gfx_render_job job = {
		.shader = s,
		.shape = GFX_RECTANGLE,
		.texture = t->handle,
		.world_transform = world_transform[0],
		.view_transform = world_view_transform[0],
		.data = data
	};
	gfx_render(&job);
}

void gfx_render_texture(struct texture *t, Rectangle *r)
{
	_gfx_render_texture(&default_shader, t, r, t);
}

void gfx_render_quadrilateral(struct texture *t, struct gfx_vertex vertices[4])
{
	if (!t->handle) {
		WARNING("Attempted to render uninitialized texture");
		return;
	}

	// Normalize the texture coordinates to [0, 1]
	struct gfx_vertex buf[4];
	memcpy(buf, vertices, sizeof(struct gfx_vertex) * 4);
	for (int i = 0; i < 4; i++) {
		buf[i].u /= t->w;
		buf[i].v /= t->h;
	}

	glBindBuffer(GL_ARRAY_BUFFER, sdl.gl.quad_vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(buf), buf, GL_DYNAMIC_DRAW);

	mat4 world_transform = GLM_MAT4_IDENTITY_INIT;
	struct gfx_render_job job = {
		.shader = &default_shader,
		.shape = GFX_QUADRILATERAL,
		.texture = t->handle,
		.world_transform = world_transform[0],
		.view_transform = world_view_transform[0],
		.data = t
	};
	gfx_render(&job);
}

static void init_texture(struct texture *t, int w, int h)
{
	glGenTextures(1, &t->handle);
	glBindTexture(GL_TEXTURE_2D, t->handle);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	t->w = w;
	t->h = h;
}

void gfx_init_texture_with_pixels(struct texture *t, int w, int h, void *pixels)
{
	init_texture(t, w, h);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

void gfx_update_texture_with_pixels(struct texture *t, void *pixels)
{
	glBindTexture(GL_TEXTURE_2D, t->handle);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t->w, t->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

void gfx_init_texture_with_cg(struct texture *t, struct cg *cg)
{
	gfx_init_texture_with_pixels(t, cg->metrics.w, cg->metrics.h, cg->pixels);
}

void gfx_init_texture_rgba(struct texture *t, int w, int h, SDL_Color color)
{
	if (w > max_texture_size) {
		WARNING("Texture width %d exceeds maximum texture size %d", w, max_texture_size);
		w = max_texture_size;
	}
	if (h > max_texture_size) {
		WARNING("Texture height %d exceeds maximum texture size %d", h, max_texture_size);
		h = max_texture_size;
	}
	gfx_init_texture_blank(t, w, h);
	if (w <= 0 || h <= 0)
		return;
	GLuint fbo = gfx_set_framebuffer(GL_DRAW_FRAMEBUFFER, t, 0, 0, w, h);
	glClearColor(color.r / 255.f, color.g / 255.f, color.b / 255.f, color.a / 255.f);
	glClear(GL_COLOR_BUFFER_BIT);
	gfx_reset_framebuffer(GL_DRAW_FRAMEBUFFER, fbo);
}

void gfx_init_texture_rgb(struct texture *t, int w, int h, SDL_Color color)
{
	if (w > max_texture_size) {
		WARNING("Texture width %d exceeds maximum texture size %d", w, max_texture_size);
		w = max_texture_size;
	}
	if (h > max_texture_size) {
		WARNING("Texture height %d exceeds maximum texture size %d", h, max_texture_size);
		h = max_texture_size;
	}
	init_texture(t, w, h);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
	if (w <= 0 || h <= 0)
		return;
	GLuint fbo = gfx_set_framebuffer(GL_DRAW_FRAMEBUFFER, t, 0, 0, w, h);
	glClearColor(color.r / 255.f, color.g / 255.f, color.b / 255.f, 255.f);
	glClear(GL_COLOR_BUFFER_BIT);
	gfx_reset_framebuffer(GL_DRAW_FRAMEBUFFER, fbo);
}

void gfx_init_texture_amap(struct texture *t, int w, int h, uint8_t *amap, SDL_Color color)
{
	uint32_t *pixels = xmalloc(sizeof(uint32_t) * w * h);
	for (int i = 0; i < w*h; i++) {
		uint32_t c = SDL_MapRGBA(sdl.format, color.r, color.g, color.b, amap[i]);
		pixels[i] = c;
	}

	gfx_init_texture_with_pixels(t, w, h, pixels);
	free(pixels);
}

void gfx_init_texture_rmap(struct texture *t, int w, int h, uint8_t *rmap)
{
	init_texture(t, w, h);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, rmap);
}

void gfx_init_texture_blank(struct texture *t, int w, int h)
{
	gfx_init_texture_with_pixels(t, w, h, NULL);
}

void gfx_copy_main_surface(struct texture *dst)
{
	init_texture(dst, main_surface.w, main_surface.h);
	glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, main_surface.w, main_surface.h, 0);
}

void gfx_delete_texture(struct texture *t)
{
	if (t->handle)
		glDeleteTextures(1, &t->handle);
	t->handle = 0;
}

GLuint gfx_set_framebuffer(GLenum target, Texture *t, int x, int y, int w, int h)
{
	GLuint fbo;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(target, fbo);
	glFramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->handle, 0);
	glViewport(x, y, w, h);

	if (glCheckFramebufferStatus(target) != GL_FRAMEBUFFER_COMPLETE)
		ERROR("Incomplete framebuffer");
	return fbo;
}

void gfx_reset_framebuffer(GLenum target, GLuint fbo)
{
	glBindFramebuffer(target, main_surface_fb);
	glDeleteFramebuffers(1, &fbo);
	glViewport(0, 0, sdl.w, sdl.h);
}

SDL_Color gfx_get_pixel(Texture *t, int x, int y)
{
	GLuint fbo = gfx_set_framebuffer(GL_READ_FRAMEBUFFER, t, 0, 0, t->w, t->h);

	uint8_t pixel[4];
	uint64_t perf_start = perf_trace_on() ? perf_trace_now() : 0;
	glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
	if (perf_start)
		perf_trace_read_pixels(perf_trace_now() - perf_start);

	gfx_reset_framebuffer(GL_READ_FRAMEBUFFER, fbo);

	return (SDL_Color) {
		.r = pixel[0],
		.g = pixel[1],
		.b = pixel[2],
		.a = pixel[3],
	};
}

void *gfx_get_pixels(Texture *t)
{
	GLuint fbo = gfx_set_framebuffer(GL_READ_FRAMEBUFFER, t, 0, 0, t->w, t->h);
	void *pixels = xmalloc(t->w * t->h * 4);
	uint64_t perf_start = perf_trace_on() ? perf_trace_now() : 0;
	glReadPixels(0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	if (perf_start)
		perf_trace_read_pixels(perf_trace_now() - perf_start);
	gfx_reset_framebuffer(GL_READ_FRAMEBUFFER, fbo);
	return pixels;
}

int gfx_save_texture(Texture *t, const char *path, enum cg_type format)
{
	void *pixels = gfx_get_pixels(t);
	int r = gfx_write_pixels(pixels, t->w, t->h, path, format);
	free(pixels);
	return r;
}

int gfx_write_pixels(void *pixels, int w, int h, const char *path, enum cg_type format)
{
	struct cg cg = {
		.type = ALCG_UNKNOWN,
		.metrics = {
			.w = w,
			.h = h,
			.bpp = 24,
			.has_pixel = true,
			.has_alpha = true,
			.pixel_pitch = w * 3,
			.alpha_pitch = 1
		},
		.pixels = pixels
	};
	FILE *fp = file_open_utf8(path, "wb");
	if (!fp) {
		WARNING("Failed to open %s: %s", display_utf0(path), strerror(errno));
		return 0;
	}
	int r = cg_write(&cg, format, fp);
	fclose(fp);
	return r;
}

/*
 * Background writes (the XSYS4_SCREENSHOT_DIR test facility): a 1280x720
 * framebuffer PNG took 174-220 ms, nearly all of it compression, and held up
 * the frame it was taken in (research/gui-visual/pacing.md). One write at a
 * time, in call order; a new one waits for the previous one. The engine
 * exits through sys_exit, which is _exit and skips atexit handlers, so
 * vm_exit, VM errors, sys_error's handler and the end of main call
 * gfx_wait_pixels_writes explicitly; the atexit registration only covers a
 * plain exit(). A kill signal (SIGTERM at a runner's time limit) still loses
 * a write in progress.
 */
struct pixels_write {
	void *pixels;
	int w, h;
	enum cg_type format;
	char *path;
	char *final_path;	// renamed to once whole (NULL: written in place)
};

static SDL_Thread *pixels_write_thread;

static int pixels_write_main(void *data)
{
	struct pixels_write *job = data;
	int r = gfx_write_pixels(job->pixels, job->w, job->h, job->path, job->format);
	if (job->final_path) {
#ifdef _WIN32
		if (r)
			remove(job->final_path);
#endif
		if (!r || rename(job->path, job->final_path)) {
			WARNING("Shot not written: %s", display_utf0(job->final_path));
			remove(job->path);
		}
	}
	free(job->pixels);
	free(job->path);
	free(job->final_path);
	free(job);
	return 0;
}

void gfx_wait_pixels_writes(void)
{
	// An error on the writer thread itself must not wait for itself.
	if (pixels_write_thread && SDL_GetThreadID(pixels_write_thread) != SDL_ThreadID()) {
		SDL_WaitThread(pixels_write_thread, NULL);
		pixels_write_thread = NULL;
	}
}

static void write_pixels_async(void *pixels, int w, int h, const char *path, const char *final_path,
		enum cg_type format)
{
	static bool at_exit_registered = false;
	gfx_wait_pixels_writes();
	if (!at_exit_registered) {
		atexit(gfx_wait_pixels_writes);
		at_exit_registered = true;
	}
	struct pixels_write *job = xmalloc(sizeof(struct pixels_write));
	*job = (struct pixels_write) {
		.pixels = pixels,
		.w = w,
		.h = h,
		.format = format,
		.path = xstrdup(path),
		.final_path = final_path ? xstrdup(final_path) : NULL,
	};
	pixels_write_thread = SDL_CreateThread(pixels_write_main, "xsys4-pixels-write", job);
	if (!pixels_write_thread)
		pixels_write_main(job);
}

void gfx_write_pixels_async(void *pixels, int w, int h, const char *path, enum cg_type format)
{
	write_pixels_async(pixels, w, h, path, NULL, format);
}

// The same, written to "<path>.part" and renamed to path once whole, so that
// path is there only when the whole file is.
void gfx_write_pixels_async_atomic(void *pixels, int w, int h, const char *path, enum cg_type format)
{
	size_t n = strlen(path) + 6;
	char *part = xmalloc(n);
	snprintf(part, n, "%s.part", path);
	write_pixels_async(pixels, w, h, part, path, format);
	free(part);
}
