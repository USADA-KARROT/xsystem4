/* Probe-only: the macOS host layer itself (src/video_macos.m, linked as the
 * game links it; window-policy replaces it with a shadow). A spawned helper
 * (as window-present's: Cocoa must start in a fresh process, not a fork)
 * makes a real SDL window, hidden, with no app activation, attaches the host
 * to it and posts AppKit's full screen notices for that window itself. No
 * transition happens: the window never enters a Space, so its style mask
 * never has the full screen bit. SDL is the window's delegate and does not
 * see posted notices. What is checked is what the host answers video.c:
 * gfx_host_native_transition, gfx_host_space_state, gfx_host_transitioning
 * and gfx_host_take_space_windowed, and how a transition without a Did
 * notice ends (a time and a number of spaced queries; see video_macos.m). */
#include <objc/runtime.h>
#include <objc/message.h>
#include <SDL_syswm.h>
#include "gfx/host.h"

extern id const NSWindowWillEnterFullScreenNotification, NSWindowDidEnterFullScreenNotification;
extern id const NSWindowWillExitFullScreenNotification, NSWindowDidExitFullScreenNotification;
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

static SDL_Window *wh_window;
static id wh_native;

static void wh_post(id name)
{
	void *pool = objc_autoreleasePoolPush();
	id center = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("NSNotificationCenter"),
						    sel_registerName("defaultCenter"));
	((void (*)(id, SEL, id, id))objc_msgSend)(center, sel_registerName("postNotificationName:object:"),
						  name, wh_native);
	objc_autoreleasePoolPop(pool);
}
/* A notice AppKit has no public name for (SDL listens under this name). */
static void wh_post_named(const char *name)
{
	void *pool = objc_autoreleasePoolPush();
	id str = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"),
							      sel_registerName("stringWithUTF8String:"), name);
	wh_post(str);
	objc_autoreleasePoolPop(pool);
}
static bool wh_native_transition(void) { return gfx_host_native_transition(wh_window); }
/* -1: no answer; else whether the window is in a Space. */
static int wh_space(void)
{
	bool in_space = false;
	return gfx_host_space_state(wh_window, &in_space) ? in_space : -1;
}
static double wh_now(void) { return SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency(); }
static void wh_sleep_ms(unsigned ms) { SDL_Delay(ms); }

static void wh_checks(void)
{
	int x, y, w, h;
	SDL_GetWindowPosition(wh_window, &x, &y);
	SDL_GetWindowSize(wh_window, &w, &h);
	SDL_Rect r;

	/* Settled, outside any Space. */
	XC_CHECK(!wh_native_transition() && wh_space() == 0 && !gfx_host_transitioning(wh_window) &&
		 !gfx_host_take_space_windowed(wh_window, &r),
		 "at rest: transition=%d space=%d", wh_native_transition(), wh_space());

	/* The user's own entry (SDL's flags have no full screen bit): animating,
	 * no answer about the Space, SDL's rect recorded. */
	wh_post(NSWindowWillEnterFullScreenNotification);
	XC_CHECK(wh_native_transition() && wh_space() == -1 && gfx_host_transitioning(wh_window),
		 "entering: transition=%d space=%d transitioning=%d", wh_native_transition(), wh_space(),
		 gfx_host_transitioning(wh_window));
	wh_post(NSWindowDidEnterFullScreenNotification);
	XC_CHECK(!wh_native_transition() && wh_space() == 0 && !gfx_host_transitioning(wh_window),
		 "entered: transition=%d space=%d (the style mask has no full screen bit here)", wh_native_transition(),
		 wh_space());
	bool took = gfx_host_take_space_windowed(wh_window, &r);
	XC_CHECK(took && r.x == x && r.y == y && r.w == w && r.h == h,
		 "the rect from before the Space: took=%d %d,%d %dx%d, want %d,%d %dx%d", took, r.x, r.y, r.w, r.h, x, y, w, h);
	XC_CHECK(!gfx_host_take_space_windowed(wh_window, &r), "the rect was given twice");

	/* Leaving: a Space being left counts as left, and there is an answer. */
	wh_post(NSWindowWillEnterFullScreenNotification);
	wh_post(NSWindowDidEnterFullScreenNotification);
	wh_post(NSWindowWillExitFullScreenNotification);
	XC_CHECK(wh_native_transition() && wh_space() == 0,
		 "leaving: transition=%d space=%d (want an answer: not in a Space)", wh_native_transition(), wh_space());
	wh_post(NSWindowDidExitFullScreenNotification);
	XC_CHECK(!wh_native_transition() && !gfx_host_take_space_windowed(wh_window, &r),
		 "left: transition=%d, or the rect from before survived the exit", wh_native_transition());

	/* A failed entry, reported only under SDL's notice name: over at once. */
	wh_post(NSWindowWillEnterFullScreenNotification);
	wh_post_named("NSWindowDidFailToEnterFullScreenNotification");
	XC_CHECK(!wh_native_transition() && wh_space() == 0 && !gfx_host_transitioning(wh_window) &&
		 !gfx_host_take_space_windowed(wh_window, &r),
		 "after a failed entry: transition=%d space=%d transitioning=%d", wh_native_transition(), wh_space(),
		 gfx_host_transitioning(wh_window));

	/* A failed exit, reported only under SDL's notice name: over at once. */
	wh_post(NSWindowWillEnterFullScreenNotification);
	wh_post(NSWindowDidEnterFullScreenNotification);
	wh_post(NSWindowWillExitFullScreenNotification);
	bool exiting = wh_native_transition();
	wh_post_named("NSWindowDidFailToExitFullScreenNotification");
	XC_CHECK(exiting && !wh_native_transition() && wh_space() == 0 && !gfx_host_transitioning(wh_window),
		 "after a failed exit: exiting=%d transition=%d space=%d transitioning=%d", exiting, wh_native_transition(),
		 wh_space(), gfx_host_transitioning(wh_window));

	/* An entry whose end is never reported: still animating after a busy main
	 * thread (6 s without queries, then 60 queries at once, then 1.5 s of
	 * queries 60 ms apart; queries closer than 50 ms count as one), with no
	 * warning; over once both the time and the queries are enough, with one
	 * warning; the style mask then says where the window is. A late Did
	 * notice changes nothing. */
	wp_capture_begin();
	wh_post(NSWindowWillEnterFullScreenNotification);
	double t0 = wh_now();
	wh_sleep_ms(6000);
	bool busy = wh_native_transition();
	for (int i = 0; i < 60; i++) busy = busy && wh_native_transition();
	bool dense = busy;
	for (int i = 0; i < 25; i++) { wh_sleep_ms(60); busy = busy && wh_native_transition(); }
	char *out = wp_capture_end();
	XC_CHECK(dense, "60 queries at once after a busy main thread ended the transition");
	XC_CHECK(busy, "the transition was taken as over after a busy main thread (%.1f s)", wh_now() - t0);
	XC_CHECK(!wp_count(out, "did not report its end"), "%d warnings while the transition still counted: %.300s",
		 wp_count(out, "did not report its end"), out);
	free(out);
	wh_post(NSWindowDidEnterFullScreenNotification);
	XC_CHECK(!wh_native_transition(), "the Did notice after a busy main thread did not end the transition");

	/* The limit: at least 5 s and 60 queries 50 ms apart. A loaded machine
	 * may take longer than that, so time has no upper bound here but the
	 * loop's own. The number of queries has one: each loop sleeps at least
	 * 60 ms, so 5 s holds at most 85 of them whatever the load (load can make
	 * loops longer, so fewer queries, the 60 still counting; it cannot make a
	 * sleep shorter). More than 100 means the limit itself got longer. */
	wp_capture_begin();
	wh_post(NSWindowWillEnterFullScreenNotification);
	t0 = wh_now();
	double over = -1;
	int queries = 0;
	while (wh_now() - t0 < 25.0) {
		queries++;
		if (!wh_native_transition()) { over = wh_now() - t0; break; }
		wh_sleep_ms(60);
	}
	int space = wh_space();
	bool transitioning = gfx_host_transitioning(wh_window);
	wh_post(NSWindowDidEnterFullScreenNotification);
	bool late = wh_native_transition();
	out = wp_capture_end();
	bool in_bounds = over >= 4.9 && queries > 60 && queries <= 100;
	XC_CHECK(in_bounds, "an unreported entry ended after %.2f s and %d queries (want 5 s and 60 spaced queries, "
		 "at most 100 queries)", over, queries);
	if (in_bounds)
		printf("  host: an unreported entry ended after %.2f s (%d queries)\n", over, queries);
	XC_CHECK(space == 0 && !transitioning && !late && !gfx_host_take_space_windowed(wh_window, &r),
		 "after it ended: space=%d transitioning=%d late Did transition=%d", space, transitioning, late);
	XC_CHECK(wp_count(out, "did not report its end") == 1, "%d warnings for the unreported entry (want 1): %.300s",
		 wp_count(out, "did not report its end"), out);
	free(out);
}

static void wh_run(void)
{
	wp_clean_test_environment();
	SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
	if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
		xc_env_fail("cannot start SDL video");
	wh_window = SDL_CreateWindow("probe host", 40, 60, 320, 200, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
	if (!wh_window)
		xc_env_fail("cannot make a hidden window");
	SDL_SysWMinfo info;
	SDL_VERSION(&info.version);
	if (!SDL_GetWindowWMInfo(wh_window, &info) || info.subsystem != SDL_SYSWM_COCOA || !info.info.cocoa.window)
		xc_env_fail("no Cocoa window");
	wh_native = (id)info.info.cocoa.window;
	if (!gfx_host_attach(wh_window))
		xc_env_fail("the host did not attach");
	xc_ready();
	wh_checks();
	gfx_host_detach(wh_window);
	SDL_DestroyWindow(wh_window);
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static int wp_host_helper(void)
{
	const char *fd = getenv("WP_READY_FD");
	if (!fd) return XC_ENV_EXIT;
	xc_fd = atoi(fd);
	xc_is_ready = false;
	xc_failures = xc_checks = 0;
	alarm(55);
	wh_run();
	fflush(NULL);
	return xc_failures || !xc_checks ? 1 : 0;
}

static void wp_host_spawn(void) { wp_spawn_helper_mode("window-host-helper"); }
