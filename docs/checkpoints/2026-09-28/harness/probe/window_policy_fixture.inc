/* Probe-only boundary facts; the real HLL, video policy and input pumps
 * compute all decisions. It must also compile against the engine as it was before these features. In case names and messages, C7 is short for SystemService.InitMainWindowPosAndSize (the window reset). */
#include "window_probe_api.h"

/* What the window was asked while SystemService loaded its settings file in
 * wp_policy_setup, before the actions are cleared for the case itself. */
static struct wp_actions wp_load_actions;

/* input.c is a real, unremapped object. Disable inherited test controls
 * BEFORE its first pump so the dummy video window never reaches true SDL. */
static void wp_clean_test_environment(void)
{
	extern char **environ;
	for (size_t i = 0; environ[i]; ) {
		const char *entry = environ[i];
		if (!strncmp(entry, "XSYS4_AUTO_", 11) || !strncmp(entry, "XSYS4_SCREENSHOT", 16) ||
		    !strncmp(entry, "XSYS4_HOLD_KEYS=", 16) || !strncmp(entry, "XSYS4_STAGE2_TRACE=", 19) ||
		    !strncmp(entry, "XSYS4_STAGE2_PERF=", 18) || !strncmp(entry, "XSYS4_NO_DESKTOP_WARP=", 22)) {
			const char *eq = strchr(entry, '=');
			if (!eq) xc_env_fail("malformed test environment");
			char *name = strndup(entry, (size_t)(eq - entry));
			if (!name || unsetenv(name)) xc_env_fail("cannot clear test environment");
			free(name);
		} else i++;
	}
}

static void wp_policy_setup(int version, unsigned flags, const char *settings)
{
	wp_clean_test_environment();
	ain->version = version;
	cw_window_dir();
	if (SDL_InitSubSystem(SDL_INIT_EVENTS) != 0)
		xc_env_fail("cannot initialize SDL event queue");
	SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
	if (settings) {
		cw_window_write(settings);
		if (cw_failures) xc_env_fail("cannot write the probe's own settings file");
	}
	/* Everything after this point, including postlink and the real module
	 * loader, is product behavior and must fail as a case, not environment. */
	xc_ready();
	br_input_setup();
	input_auto_load(NULL);
	wp_host_start(version, flags);
	cw_window_reload();
	wp_load_actions = wp_host_actions();
	wp_host_clear_actions();
}
static bool wp_c7_call(void)
{ return bu_call("SystemService", "InitMainWindowPosAndSize", 0, 0, 0, NULL).i; }
static void wp_policy_end(void) { wp_host_stop(); cw_window_rmdir(); }

static void wp_c7_v14(void)
{
	wp_policy_setup(14, 0, NULL);
	config.view_width = 1280; config.view_height = 720;
	bool ok = wp_c7_call();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(ok && a.geometries == 1 && a.resizes == 1 && a.positions == 1,
		 "C7 result=%d geometry=%d resize=%d position=%d", ok, a.geometries, a.resizes, a.positions);
	XC_CHECK(a.resize_w == 1280 && a.resize_h == 720 && a.x == 312 && a.y == 160,
		 "C7 client %dx%d outer %.3f,%.3f", a.resize_w, a.resize_h, a.x, a.y);
	XC_CHECK(!strcmp(a.order, "RGZP"), "C7 action order %s", a.order);
	wp_host_flags(SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_MINIMIZED);
	wp_host_clear_actions(); ok = wp_c7_call(); a = wp_host_actions();
	XC_CHECK(ok && !strcmp(a.order, "RFRGZP"), "C7 restore/fullscreen result=%d order=%s", ok, a.order);
	XC_CHECK(a.fullscreen_finished == 1 && !a.finish_out_of_order,
		 "C7 fullscreen exit: %d finish notices, %d out of order", a.fullscreen_finished, a.finish_out_of_order);
	wp_policy_end();
}
static void wp_c7_edges(void)
{
	wp_policy_setup(14, 0, NULL);
	/* Fixed host facts: primary (-37,23,1000,600), old outer 816x639,
	 * client 800x600. Desired 1281x721 yields width 1297; -297/2 must
	 * truncate toward zero. Only Y is clamped to the primary origin. */
	config.view_width = 1281; config.view_height = 721;
	wp_host_geometry_fixture(true);
	bool ok = wp_c7_call(); struct wp_actions a = wp_host_actions();
	XC_CHECK(ok && a.x == -185 && a.y == 23 && a.resize_w == 1281 && a.resize_h == 721,
		 "C7 negative odd: result=%d position=%.3f,%.3f size=%dx%d", ok, a.x, a.y, a.resize_w, a.resize_h);
	wp_host_window(false); wp_host_clear_actions(); ok = wp_c7_call(); a = wp_host_actions();
	XC_CHECK(ok && !a.order[0], "C7 without window result=%d order=%s", ok, a.order);
	wp_host_window(true);
	wp_host_flags(SDL_WINDOW_MINIMIZED); wp_host_restore_result(false);
	wp_host_clear_actions(); ok = wp_c7_call(); a = wp_host_actions();
	XC_CHECK(ok && !strcmp(a.order, "R"), "C7 failed restore result=%d order=%s", ok, a.order);
	wp_host_restore_result(true); wp_host_flags(SDL_WINDOW_FULLSCREEN_DESKTOP);
	wp_host_fullscreen_result(-1); wp_host_clear_actions(); ok = wp_c7_call(); a = wp_host_actions();
	XC_CHECK(ok && !strcmp(a.order, "F"), "C7 failed fullscreen exit result=%d order=%s", ok, a.order);
	wp_host_fullscreen_result(0); wp_host_flags(0); wp_host_geometry_result(false);
	wp_host_clear_actions(); ok = wp_c7_call(); a = wp_host_actions();
	XC_CHECK(ok && !strcmp(a.order, "RG") && !a.resizes && !a.positions,
		 "C7 failed geometry result=%d order=%s", ok, a.order);
	/* A configured size of zero or less is not applied. (Non-finite native
	 * rectangles are refused by video_macos.m itself, outside this probe.) */
	wp_host_geometry_result(true); wp_host_geometry_fixture(false);
	static const int bad[][2] = { {0, 720}, {1280, 0}, {-1, 720}, {1280, -5} };
	for (int i = 0; i < 4; i++) {
		config.view_width = bad[i][0]; config.view_height = bad[i][1];
		wp_host_clear_actions(); ok = wp_c7_call(); a = wp_host_actions();
		XC_CHECK(ok && !strcmp(a.order, "RG") && !a.resizes && !a.positions,
			 "C7 invalid size %dx%d: result=%d order=%s", bad[i][0], bad[i][1], ok, a.order);
	}
	wp_policy_end();
}
static void wp_c7_transition(void)
{
	wp_policy_setup(14, 0, NULL);
	config.view_width = 1281; config.view_height = 721;
	wp_host_transition(true);
	XC_CHECK(wp_c7_call(), "C7 pending returned false");
	XC_CHECK(!strcmp(wp_host_actions().order, "R"), "C7 did geometry during transition");
	handle_window_events();
	XC_CHECK(wp_host_actions().geometries == 0, "pump did geometry during transition");
	wp_host_geometry_fixture(true); wp_host_transition(false);
	handle_window_events(); struct wp_actions a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "RGZP") && a.x == -185 && a.y == 23,
		 "C7 did not remeasure after transition: %s at %.3f,%.3f", a.order, a.x, a.y);
	handle_window_events(); au_pump();
	XC_CHECK(wp_host_actions().geometries == 1 && wp_host_actions().positions == 1,
		 "C7 repeated completed request");
	wp_policy_end();
}
static void wp_c7_delayed_restore(void)
{
	wp_policy_setup(14, SDL_WINDOW_MINIMIZED, NULL);
	config.view_width = 1280; config.view_height = 720;
	/* SDL_RestoreWindow is a request: its MINIMIZED flag may clear only
	 * after a later native event. The stub supplies that timing fact. */
	wp_host_restore_result(false);
	XC_CHECK(wp_c7_call(), "delayed C7 returned false");
	handle_window_events(); au_pump(); handle_window_events();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "R") && !a.geometries && !a.resizes && !a.positions,
		 "C7 did geometry while restore was pending: %s", a.order);
	wp_host_flags(0); wp_host_restore_result(true);
	au_window_event(SDL_WINDOWEVENT_RESTORED); handle_window_events();
	a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "RRGZP") && a.geometries == 1 && a.resizes == 1 && a.positions == 1,
		 "restored C7 did not finish once: %s geometry=%d", a.order, a.geometries);
	handle_window_events(); au_pump();
	XC_CHECK(wp_host_actions().geometries == 1 && wp_host_actions().positions == 1,
		 "completed delayed C7 repeated geometry");

	/* A newer fullscreen request cancels the preceding pending C7. If
	 * stale work survives it would exit fullscreen during the later pump. */
	wp_host_flags(SDL_WINDOW_MINIMIZED); wp_host_restore_result(false);
	wp_host_clear_actions(); XC_CHECK(wp_c7_call(), "second delayed C7 returned false");
	XC_CHECK(cw_set_window(0, 1), "could not select desktop fullscreen");
	XC_CHECK(bu_call("SystemService", "ChangeFullScreen", 0, 0, 0, NULL).i,
		 "new fullscreen request failed");
	wp_host_flags(SDL_WINDOW_FULLSCREEN_DESKTOP); wp_host_restore_result(true);
	au_window_event(SDL_WINDOWEVENT_RESTORED); handle_window_events(); au_pump();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && !a.fullscreen_exits && !a.geometries && !a.positions,
		 "fullscreen request retained stale C7: order=%s geometry=%d", a.order, a.geometries);

	XC_CHECK(bu_call("SystemService", "ChangeNormalScreen", 0, 0, 0, NULL).i,
		 "return to window before teardown case failed");
	wp_host_flags(SDL_WINDOW_MINIMIZED); wp_host_restore_result(false);
	wp_host_clear_actions(); XC_CHECK(wp_c7_call(), "teardown delayed C7 returned false");
	wp_host_window(false); handle_window_events();
	wp_host_window(true); wp_host_flags(0); wp_host_restore_result(true);
	au_window_event(SDL_WINDOWEVENT_RESTORED); handle_window_events(); au_pump();
	a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "R") && !a.geometries && !a.positions,
		 "window disappearance retained stale C7: order=%s geometry=%d", a.order, a.geometries);
	wp_policy_end();
}

static bool wp_change_full(void)
{ return bu_call("SystemService", "ChangeFullScreen", 0, 0, 0, NULL).i; }
static bool wp_change_normal(void)
{ return bu_call("SystemService", "ChangeNormalScreen", 0, 0, 0, NULL).i; }
static bool wp_is_full(void)
{ return bu_call("SystemService", "IsFullScreen", 0, 0, 0, NULL).i; }

/* One exclusive fullscreen entry with a mode table; the selection as w,h,hz. */
static void wp_mode_select(const char *name, enum wp_mode_table table, int want_w, int want_h, int want_hz)
{
	wp_host_mode_table(table); wp_host_clear_actions();
	bool changed = wp_change_full();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(changed && a.display_mode_sets == 1 && a.selected_w == want_w && a.selected_h == want_h &&
		 a.selected_hz == want_hz && a.fullscreen_enters == 1 && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN,
		 "%s selected %dx%d@%d (sets=%d enters=%d), want %dx%d@%d", name, a.selected_w, a.selected_h,
		 a.selected_hz, a.display_mode_sets, a.fullscreen_enters, want_w, want_h, want_hz);
	XC_CHECK(wp_change_normal(), "%s: return to window failed", name);
}

/* Mode tables are in SDL's order (large to small). The rule is the native
 * fallback's (both axes must be strictly smaller than the best so far), and
 * the product walks SDL's list from small to large, then takes SDL's first
 * mode of the winning size. Logical size 1280x720 throughout.
 *  - four: 1600x900 1400x1000 1280x800 1280x720. Large to small the rule
 *    would end at 1280x800 (1280x720 does not narrow the width).
 *  - refresh: adds 1920x1080@60/50, 1024x768 and 1280x720@50 after @60;
 *    large to small gives 1280x800, small to large without the second step
 *    gives the 50 Hz mode.
 *  - axes: 1344x756 1280x1024. From small, 1280x1024 is best; 1344x756
 *    improves only the height, so either-axis would take it.
 *  - lower: 1440x900 1280x719 1279x720; one pixel short in one axis. */
static void wp_aspect_v14(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":0}}");
	int v = -9;
	XC_CHECK(cw_get_window(0, &v) && v == 0, "type 0 loader read %d", v);
	wp_mode_select("four-mode", WP_MODES_FOUR, 1280, 720, 60);
	wp_mode_select("refresh-mode", WP_MODES_REFRESH, 1280, 720, 60);
	wp_mode_select("two-mode", WP_MODES_AXES, 1280, 1024, 60);
	wp_mode_select("lower-bound-mode", WP_MODES_LOWER, 1440, 900, 60);
	wp_host_mode_table(WP_MODES_FOUR); wp_host_clear_actions();
	bool changed = wp_change_full(); struct wp_actions a = wp_host_actions();
	XC_CHECK(changed && a.fullscreen_enters == 1 && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN, "type0 false not exclusive");
	wp_host_clear_actions(); XC_CHECK(cw_set_window(0, 1), "type 0 desktop setter failed"); a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && a.fullscreen_enters == 1 &&
		 a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP, "aspect change did not restart fullscreen");
	XC_CHECK(cw_get_window(0, &v) && v == 1, "type 0 stored value %d", v);
	wp_host_clear_actions(); XC_CHECK(cw_set_window(0, 1), "same type 0 failed"); a = wp_host_actions();
	XC_CHECK(!a.fullscreen_exits && !a.fullscreen_enters, "same value toggled fullscreen");
	XC_CHECK(bu_call("SystemService", "ChangeNormalScreen", 0, 0, 0, NULL).i, "return to window failed");
	XC_CHECK(cw_set_window(0, 0), "restore mode1 failed");
	wp_host_mode_count(0); wp_host_clear_actions();
	changed = bu_call("SystemService", "ChangeFullScreen", 0, 0, 0, NULL).i; a = wp_host_actions();
	XC_CHECK(!changed && !a.fullscreen_enters, "empty modes entered fullscreen");
	XC_CHECK(cw_get_window(0, &v) && v == 0, "empty modes changed stored value");
	/* SDL refuses the selected mode: no fullscreen, stored value kept. */
	wp_host_mode_table(WP_MODES_FOUR); wp_host_display_mode_result(-1); wp_host_clear_actions();
	changed = wp_change_full(); a = wp_host_actions();
	XC_CHECK(!changed && a.display_mode_sets == 1 && !a.fullscreen_enters && !wp_is_full(),
		 "refused display mode: result=%d sets=%d enters=%d fullscreen=%d", changed,
		 a.display_mode_sets, a.fullscreen_enters, wp_is_full());
	XC_CHECK(cw_get_window(0, &v) && v == 0, "refused display mode changed stored value to %d", v);
	wp_policy_end();
}

/* Fullscreen with type 0 == 1, then type 0 set to 0. The original
 * (0x4c1520) stores the new value first, leaves, waits 200 ms and enters
 * again, ignoring both results, and returns true. The port stores the new
 * value too and returns true, but enters again only when leaving
 * succeeded: when leaving fails it stays in the old fullscreen. These are
 * the port's expectations; that one difference is the port's choice. */
static void wp_aspect_failures(void)
{
	wp_policy_setup(14, 0, NULL);
	int v = -9;
	wp_host_mode_table(WP_MODES_FOUR);
	XC_CHECK(wp_change_full() && wp_is_full(), "desktop fullscreen failed");
	wp_host_fullscreen_results(-1, 0); wp_host_clear_actions();
	bool ok = cw_set_window(0, 0); struct wp_actions a = wp_host_actions();
	XC_CHECK(ok && cw_get_window(0, &v) && v == 0, "leave failure: setter=%d stored %d", ok, v);
	XC_CHECK(!strcmp(a.order, "F") && !a.display_mode_sets && wp_is_full() &&
		 (wp_host_current_flags() & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP,
		 "leave failure: order=%s sets=%d fullscreen=%d", a.order, a.display_mode_sets, wp_is_full());
	XC_CHECK(a.fullscreen_finished == 1 && !a.finish_out_of_order,
		 "leave failure: %d finish notices, %d out of order", a.fullscreen_finished, a.finish_out_of_order);

	wp_host_fullscreen_results(0, 0);
	XC_CHECK(cw_set_window(0, 1), "back to desktop type failed");
	XC_CHECK(wp_change_normal() && wp_change_full() && wp_is_full(), "desktop fullscreen again failed");
	wp_host_fullscreen_results(0, -1); wp_host_clear_actions();
	ok = cw_set_window(0, 0); a = wp_host_actions();
	XC_CHECK(ok && cw_get_window(0, &v) && v == 0, "re-enter failure: setter=%d stored %d", ok, v);
	XC_CHECK(!strcmp(a.order, "FE") && a.display_mode_sets == 1 &&
		 a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN && !wp_is_full(),
		 "re-enter failure: order=%s sets=%d flags=%#x fullscreen=%d", a.order, a.display_mode_sets,
		 a.last_fullscreen_flags, wp_is_full());
	XC_CHECK(a.fullscreen_finished == 2 && !a.finish_out_of_order,
		 "re-enter failure: %d finish notices, %d out of order", a.fullscreen_finished, a.finish_out_of_order);
	wp_policy_end();
}

/* The video side guards v14 by itself as well: called directly at another
 * version, bypassing SystemService's own check, it must do nothing. */
static void wp_video_guard(int version)
{
	wp_host_flags(SDL_WINDOW_FULLSCREEN_DESKTOP); wp_host_clear_actions();
	(void)wp_video_direct_c7();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.order[0] && !a.geometries && !a.resizes && !a.positions,
		 "v%d video C7 acted: order=%s", version, a.order);
	wp_video_direct_settings(false, 1);
	a = wp_host_actions();
	XC_CHECK(!a.order[0] && !a.display_mode_sets, "v%d video settings acted: order=%s", version, a.order);
	wp_host_flags(0); wp_host_clear_actions();
	(void)wp_change_full(); a = wp_host_actions();
	XC_CHECK(!a.display_mode_sets && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP,
		 "v%d video fullscreen used v14 modes: sets=%d flags=%#x", version, a.display_mode_sets,
		 a.last_fullscreen_flags);
}
static void wp_v13(void)
{
	wp_policy_setup(13, 0, NULL);
	int v = -9;
	XC_CHECK(cw_set_window(2, 1) && cw_get_window(2, &v) && v == 1 && cw_older_vsync() == 1, "v13 vsync on failed");
	XC_CHECK(cw_set_window(2, 0) && cw_get_window(2, &v) && v == 0 && cw_older_vsync() == 0, "v13 vsync off failed");
	(void)wp_c7_call(); struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.geometries && !a.resizes && !a.positions && !a.minimizes, "v13 acquired v14 behavior");
	wp_video_guard(13);
	wp_policy_end();
}
static void wp_v15(void)
{
	wp_policy_setup(15, SDL_WINDOW_FULLSCREEN_DESKTOP, NULL);
	int v = -9;
	XC_CHECK(cw_set_window(2, 0) && cw_set_window(2, 1) && cw_get_window(2, &v) && v == 1, "v15 storage changed");
	au_window_event(SDL_WINDOWEVENT_FOCUS_LOST); au_pump();
	(void)wp_c7_call(); struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.geometries && !a.resizes && !a.positions && !a.minimizes, "v15 acquired v14 behavior");
	wp_video_guard(15);
	wp_policy_end();
}
/* For now type 2 (minimize when fullscreen is inactive) is only stored, as
 * before this change. Its setter and loader must ask nothing of the window,
 * and focus loss in fullscreen must not minimize through the engine. The
 * minimize hint is SDL's own; this case only shows the HLL and both pumps
 * leave it as they found it (gfx_init, which this probe does not run, is
 * covered by reading the code). */
static void wp_type2_inert(void)
{
	const char *hint = SDL_GetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS);
	char *before = hint ? strdup(hint) : NULL;
	wp_policy_setup(14, SDL_WINDOW_FULLSCREEN_DESKTOP,
		"{\"v14\":{\"minimize_by_full_screen_inactive\":0}}");
	int v = -9;
	XC_CHECK(cw_get_window(2, &v) && v == 0, "loaded type 2 was %d", v);
	/* wp_policy_setup clears the actions after the load; what the load
	 * asked is kept in wp_load_actions (it was always empty before). */
	struct wp_actions a = wp_load_actions;
	XC_CHECK(!a.order[0] && !a.minimizes && !a.modes && !a.display_mode_sets,
		 "type 2 load asked the window: order=%s modes=%d", a.order, a.modes);
	/* The module loader may have read the same file before the fake window
	 * existed, so reload files whose type 2 differs, in fullscreen: a load
	 * that let type 2 reach the window would now have something to change. */
	static const char *const files[] = {
		"{\"v14\":{\"minimize_by_full_screen_inactive\":1}}",
		"{\"v14\":{\"minimize_by_full_screen_inactive\":0}}",
		"{\"v14\":{\"minimize_by_full_screen_inactive\":1}}",
	};
	for (int i = 0; i < 3; i++) {
		cw_window_write(files[i]);
		wp_host_clear_actions(); cw_window_reload(); a = wp_host_actions();
		XC_CHECK(cw_get_window(2, &v) && v == (i != 1), "reloaded type 2 was %d", v);
		XC_CHECK(!a.order[0] && !a.minimizes && !a.modes && !a.display_mode_sets,
			 "type 2 load asked the window: reload %d order=%s modes=%d", i, a.order, a.modes);
	}
	cw_window_write("{\"v14\":{\"minimize_by_full_screen_inactive\":0}}");
	cw_window_reload();
	static const int values[] = { 1, 0, 2, -1, 0, 1 };
	static const int stored[] = { 1, 0, 1, 1, 0, 1 };
	for (int i = 0; i < 6; i++) {
		wp_host_clear_actions();
		XC_CHECK(cw_set_window(2, values[i]) && cw_get_window(2, &v) && v == stored[i],
			 "type 2 set %d stored %d", values[i], v);
		a = wp_host_actions();
		XC_CHECK(!a.order[0] && !a.minimizes && !a.fullscreen_enters && !a.fullscreen_exits,
			 "type 2 setter asked the window: set=%d order=%s", values[i], a.order);
		for (int pump = 0; pump < 2; pump++) {
			au_window_event(SDL_WINDOWEVENT_FOCUS_LOST);
			if (pump) au_pump(); else handle_window_events();
			au_window_event(SDL_WINDOWEVENT_FOCUS_GAINED);
			if (pump) au_pump(); else handle_window_events();
		}
		a = wp_host_actions();
		XC_CHECK(!a.minimizes && !a.restores, "focus loss with type 2 = %d: minimizes=%d order=%s",
			 stored[i], a.minimizes, a.order);
	}
	hint = SDL_GetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS);
	XC_CHECK((!before && !hint) || (before && hint && !strcmp(before, hint)),
		 "minimize hint changed: %s -> %s", before ? before : "(unset)", hint ? hint : "(unset)");
	free(before);
	wp_policy_end();
}

/* The game pumps with handle_events every frame; handle_window_events is
 * only the debugger's. A pending C7 (waiting for restore, or for a native
 * transition) must complete through handle_events alone. */
static void wp_c7_engine_pump(void)
{
	wp_policy_setup(14, SDL_WINDOW_MINIMIZED, NULL);
	config.view_width = 1280; config.view_height = 720;
	wp_host_restore_result(false);
	XC_CHECK(wp_c7_call(), "engine-pump delayed C7 returned false");
	au_pump(); au_pump();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "R") && !a.geometries, "engine pump measured while minimized: %s", a.order);
	wp_host_flags(0); wp_host_restore_result(true);
	au_window_event(SDL_WINDOWEVENT_RESTORED); au_pump();
	a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "RRGZP") && a.geometries == 1 && a.positions == 1,
		 "engine pump did not finish restored C7: %s", a.order);
	au_pump(); au_pump();
	XC_CHECK(wp_host_actions().geometries == 1, "engine pump repeated restored C7");

	wp_host_clear_actions(); wp_host_transition(true);
	XC_CHECK(wp_c7_call(), "engine-pump transition C7 returned false");
	au_pump();
	XC_CHECK(!strcmp(wp_host_actions().order, "R"), "engine pump measured during transition: %s",
		 wp_host_actions().order);
	wp_host_transition(false); au_pump(); a = wp_host_actions();
	XC_CHECK(!strcmp(a.order, "RGZP") && a.x == 312 && a.y == 160,
		 "engine pump did not finish C7 after transition: %s at %.3f,%.3f", a.order, a.x, a.y);
	au_pump();
	XC_CHECK(wp_host_actions().geometries == 1, "engine pump repeated C7 after transition");
	wp_policy_end();
}

/* Only a changed type 0 restarts fullscreen. Changing the filter (type 1)
 * in fullscreen, desktop or exclusive, and reloading the same type 0 must
 * neither leave nor enter it again, nor pick a display mode again. */
static void wp_filter_in_fullscreen(void)
{
	wp_policy_setup(14, 0, NULL);
	static const int filters[] = { 0, 1, -1, 2, 1 };
	for (int exclusive = 0; exclusive < 2; exclusive++) {
		if (exclusive)
			XC_CHECK(wp_change_normal() && cw_set_window(0, 0), "could not select exclusive fullscreen");
		XC_CHECK(wp_change_full() && wp_is_full(), "fullscreen %d failed", exclusive);
		for (int i = 0; i < 5; i++) {
			wp_host_clear_actions();
			XC_CHECK(cw_set_window(1, filters[i]), "filter setter %d failed", filters[i]);
			struct wp_actions a = wp_host_actions();
			XC_CHECK(!a.fullscreen_exits && !a.fullscreen_enters && !a.display_mode_sets && wp_is_full(),
				 "filter change in fullscreen restarted it: exclusive=%d set=%d order=%s",
				 exclusive, filters[i], a.order);
		}
	}
	cw_window_write("{\"v14\":{\"aspect_ratio\":0,\"scaling_type\":0}}");
	wp_host_clear_actions(); cw_window_reload();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.fullscreen_exits && !a.fullscreen_enters && !a.display_mode_sets && wp_is_full(),
		 "reload with the same type 0 restarted fullscreen: order=%s", a.order);
	wp_policy_end();
}

/* The settings file's type 0 is used by the first fullscreen after a load,
 * whatever the setter left in memory before it. */
static void wp_load_apply(void)
{
	wp_policy_setup(14, 0, NULL);
	int v = -9;
	XC_CHECK(cw_set_window(0, 0), "type 0 setter failed");
	cw_window_write("{\"v14\":{\"aspect_ratio\":1}}");
	cw_window_reload();
	XC_CHECK(cw_get_window(0, &v) && v == 1, "reloaded type 0 was %d", v);
	wp_host_clear_actions();
	XC_CHECK(wp_change_full(), "fullscreen after loading type 0 = 1 failed");
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.display_mode_sets && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP,
		 "loaded type 0 = 1 not used: sets=%d flags=%#x", a.display_mode_sets, a.last_fullscreen_flags);
	XC_CHECK(wp_change_normal() && cw_set_window(0, 1), "return to window failed");
	cw_window_write("{\"v14\":{\"aspect_ratio\":0}}");
	cw_window_reload();
	XC_CHECK(cw_get_window(0, &v) && v == 0, "reloaded type 0 was %d", v);
	wp_host_clear_actions();
	XC_CHECK(wp_change_full(), "fullscreen after loading type 0 = 0 failed");
	a = wp_host_actions();
	XC_CHECK(a.display_mode_sets == 1 && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN,
		 "loaded type 0 = 0 not used: sets=%d flags=%#x", a.display_mode_sets, a.last_fullscreen_flags);
	wp_policy_end();
}

/* stdout and stderr of the engine, captured around a run (warnings, the
 * opt-in diagnostics). */
#include <unistd.h>
static FILE *wp_capture_file;
static int wp_capture_fd[2];
static void wp_capture_begin(void)
{
	fflush(stdout); fflush(stderr);
	wp_capture_file = tmpfile();
	if (!wp_capture_file) xc_env_fail("cannot make a capture file");
	wp_capture_fd[0] = dup(1); wp_capture_fd[1] = dup(2);
	dup2(fileno(wp_capture_file), 1); dup2(fileno(wp_capture_file), 2);
}
static char *wp_capture_end(void)
{
	fflush(stdout); fflush(stderr);
	dup2(wp_capture_fd[0], 1); dup2(wp_capture_fd[1], 2);
	close(wp_capture_fd[0]); close(wp_capture_fd[1]);
	long n = ftell(wp_capture_file);
	char *s = calloc(1, (size_t)(n > 0 ? n : 0) + 1);
	if (!s) xc_env_fail("out of memory");
	rewind(wp_capture_file);
	if (n > 0 && fread(s, 1, (size_t)n, wp_capture_file) != (size_t)n) xc_env_fail("cannot read the capture");
	fclose(wp_capture_file);
	return s;
}
static int wp_count(const char *s, const char *what)
{
	int n = 0;
	for (const char *p = s; (p = strstr(p, what)); p += strlen(what))
		n++;
	return n;
}

/* ------------------------------------------------------------------------
 * The system's own full screen (the window's green button or Ctrl+Cmd+F).
 * SDL 2.32.10 adds no fullscreen bit to its flags for the user's own Space.
 * The space model of window_video_shadow.inc applies SDL's and AppKit's
 * rules to the SDL stubs; an exclusive request for a window in a Space SDL
 * does not know counts as appkit_exceptions (AppKit ends the process), a call
 * made while a native transition animates as transition_calls.
 * Expectations (the port's semantics): the user's own Space is treated as
 * the desktop fullscreen of the "fixed" ratio, whatever ratio is stored. */
static void wp_space_setup(int version, const char *settings)
{
	wp_policy_setup(version, 0, settings);
	wp_host_space_model(true);
	/* The process's very first handle_events sees SDL's clock start at 0, its
	 * own throttle value, and returns at once; pump once before the Space. */
	au_pump();
	wp_host_user_space(true);
	wp_host_clear_actions();
}
/* One game frame's end: the pump, then SystemService.UpdateView's sync. */
static void wp_frame_end(void) { au_pump(); wp_video_direct_sync(); }
static bool wp_space_safe(const char *what)
{
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.appkit_exceptions && !a.transition_calls && !a.space_resizes,
		 "%s: AppKit exceptions=%d calls during a native transition=%d resizes inside the Space=%d order=%s",
		 what, a.appkit_exceptions, a.transition_calls, a.space_resizes, a.order);
	return !a.appkit_exceptions && !a.transition_calls && !a.space_resizes;
}
static bool wp_rect_is(struct wp_rect r, int x, int y, int w, int h)
{ return r.x == x && r.y == y && r.w == w && r.h == h; }

/* Adopting the Space: one desktop request at the next frame end (never from
 * a pump inside a frame), nothing native
 * moves, IsFullScreen is true; SDL's windowed rect is the one from before
 * the Space. Then "window" leaves it, and an exclusive fullscreen entered
 * from an adopted Space returns to the size from before the Space. */
static void wp_space_adopt(void)
{
	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":0}}");
	XC_CHECK(!wp_is_full(), "before the first pump IsFullScreen was already true");
	/* An event pump happens in the middle of a frame (between the config
	 * page's begin and end events): it must not change IsFullScreen. */
	wp_host_clear_actions();
	au_pump();
	XC_CHECK(!wp_host_actions().fullscreen_enters && !wp_is_full(),
		 "a pump inside a frame adopted the Space: order=%s", wp_host_actions().order);
	wp_video_direct_sync();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && !a.fullscreen_exits && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP &&
		 !a.display_mode_sets && wp_host_native_space() && a.fullscreen_finished == 1 && !a.finish_out_of_order,
		 "adopt: enters=%d exits=%d flags=%#x sets=%d native=%d finished=%d order=%s", a.fullscreen_enters,
		 a.fullscreen_exits, a.last_fullscreen_flags, a.display_mode_sets, wp_host_native_space(),
		 a.fullscreen_finished, a.order);
	XC_CHECK(wp_rect_is(wp_host_window_rect(), 0, 0, 1920, 1080) && !a.resizes && !a.positions,
		 "adopt moved the native window: resizes=%d positions=%d", a.resizes, a.positions);
	struct wp_rect w = wp_host_windowed();
	XC_CHECK(wp_rect_is(w, 10, 20, 800, 600) && a.windowed_sets == 2,
		 "adopt windowed rect %d,%d %dx%d (stores %d), want 10,20 800x600", w.x, w.y, w.w, w.h, a.windowed_sets);
	XC_CHECK(wp_is_full(), "IsFullScreen false in the adopted system full screen");
	wp_space_safe("adopt");
	wp_host_clear_actions(); wp_frame_end(); wp_frame_end();
	XC_CHECK(!wp_host_actions().fullscreen_enters && !wp_host_actions().fullscreen_exits,
		 "adopt repeated: order=%s", wp_host_actions().order);

	wp_host_clear_actions();
	XC_CHECK(wp_change_normal(), "\"window\" in the adopted Space failed");
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && !wp_host_native_space() && !wp_is_full() &&
		 wp_rect_is(wp_host_window_rect(), 10, 20, 800, 600),
		 "\"window\" did not leave the Space: exits=%d native=%d full=%d", a.fullscreen_exits,
		 wp_host_native_space(), wp_is_full());
	wp_space_safe("leave by \"window\"");

	/* Adopted again, then exclusive (ratio standard) and back. */
	wp_host_user_space(true); wp_frame_end();
	XC_CHECK(wp_is_full(), "second adopt failed");
	wp_host_clear_actions();
	XC_CHECK(wp_change_full(), "exclusive from the adopted Space failed");
	a = wp_host_actions();
	XC_CHECK(a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN && a.display_mode_sets == 1 && !wp_host_native_space(),
		 "exclusive from the adopted Space: flags=%#x sets=%d native=%d order=%s", a.last_fullscreen_flags,
		 a.display_mode_sets, wp_host_native_space(), a.order);
	wp_space_safe("exclusive from the adopted Space");
	XC_CHECK(wp_change_normal(), "leaving exclusive failed");
	struct wp_rect r = wp_host_window_rect();
	XC_CHECK(wp_rect_is(r, 10, 20, 800, 600),
		 "after exclusive the window is %d,%d %dx%d, want the size from before the Space 10,20 800x600",
		 r.x, r.y, r.w, r.h);
	wp_policy_end();
}

/* The requests that reach the engine in the Space before any pump took it
 * over ("full" with ratio standard, which ended the game before; F11; "window"). */
static void wp_space_requests(void)
{
	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":0}}");
	bool ok = wp_change_full();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(wp_space_safe("\"full\" with ratio standard in the Space"),
		 "exclusive request in the Space: \"full\" with ratio standard in the system full screen");
	XC_CHECK(ok && wp_is_full(), "\"full\" in the Space: result=%d full=%d order=%s", ok, wp_is_full(), a.order);
	wp_policy_end();

	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":0}}");
	wp_video_direct_toggle();
	a = wp_host_actions();
	XC_CHECK(wp_space_safe("F11 in the Space"), "F11 with ratio standard in the system full screen");
	XC_CHECK(!wp_host_native_space() && !wp_is_full(),
		 "F11 in the Space did not leave it: native=%d full=%d order=%s", wp_host_native_space(), wp_is_full(), a.order);
	wp_policy_end();

	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":1}}");
	ok = wp_change_full();
	a = wp_host_actions();
	XC_CHECK(ok && wp_is_full() && wp_host_native_space() && !a.display_mode_sets && wp_space_safe("\"full\" fixed"),
		 "\"full\" with ratio fixed in the Space: result=%d full=%d native=%d order=%s", ok, wp_is_full(),
		 wp_host_native_space(), a.order);
	wp_policy_end();

	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":0}}");
	ok = wp_change_normal();
	a = wp_host_actions();
	XC_CHECK(ok && !wp_host_native_space() && !wp_is_full() && wp_space_safe("\"window\""),
		 "\"window\" in the Space did not leave it: result=%d native=%d full=%d order=%s", ok,
		 wp_host_native_space(), wp_is_full(), a.order);
	wp_policy_end();
}

/* Ratio changes in the Space: fixed -> standard restarts fullscreen as from
 * any fixed fullscreen (exclusive), standard -> fixed enters desktop (a
 * Space of SDL's own), and none of it ends the game. */
static void wp_space_ratio(void)
{
	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":1}}");
	int v = -9;
	XC_CHECK(cw_set_window(0, 0) && cw_get_window(0, &v) && v == 0, "ratio standard in the Space: stored %d", v);
	struct wp_actions a = wp_host_actions();
	XC_CHECK(wp_space_safe("fixed -> standard in the Space"), "fixed -> standard in the system full screen");
	XC_CHECK(wp_is_full() && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN && a.display_mode_sets == 1 &&
		 !wp_host_native_space(),
		 "fixed -> standard in the Space: full=%d flags=%#x sets=%d native=%d order=%s", wp_is_full(),
		 a.last_fullscreen_flags, a.display_mode_sets, wp_host_native_space(), a.order);
	wp_host_clear_actions();
	XC_CHECK(cw_set_window(0, 1), "ratio fixed failed");
	a = wp_host_actions();
	XC_CHECK(wp_is_full() && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP && wp_host_native_space() &&
		 wp_space_safe("standard -> fixed"),
		 "standard -> fixed: full=%d flags=%#x native=%d order=%s", wp_is_full(), a.last_fullscreen_flags,
		 wp_host_native_space(), a.order);
	wp_policy_end();
}

/* Leaving by the system's own button: IsFullScreen follows (one exit
 * request that only clears SDL's flags), and a ratio change afterwards
 * only stores the value instead of entering exclusive fullscreen. */
static void wp_space_user_leave(void)
{
	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_frame_end();
	XC_CHECK(wp_is_full(), "not adopted before the user left");
	wp_host_user_space(false);
	wp_host_clear_actions(); au_pump();
	XC_CHECK(!wp_host_actions().fullscreen_exits && wp_is_full(),
		 "a pump inside a frame followed the user's exit: order=%s", wp_host_actions().order);
	wp_video_direct_sync();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && !a.fullscreen_enters && !wp_is_full() && !wp_host_native_space() &&
		 wp_rect_is(wp_host_window_rect(), 10, 20, 800, 600),
		 "after the user left the adopted Space: exits=%d enters=%d full=%d order=%s", a.fullscreen_exits,
		 a.fullscreen_enters, wp_is_full(), a.order);
	wp_policy_end();

	/* The game's own fixed fullscreen, left by the button. */
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	XC_CHECK(wp_change_full() && wp_host_native_space(), "the game's fixed fullscreen failed");
	wp_host_user_space(false);
	wp_host_clear_actions(); wp_frame_end();
	XC_CHECK(!wp_is_full(), "IsFullScreen still true after the user left the game's own Space");
	wp_host_clear_actions();
	XC_CHECK(cw_set_window(0, 0), "ratio standard after leaving failed");
	a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.display_mode_sets && !wp_is_full(),
		 "ratio standard after leaving by the button entered fullscreen: enters=%d sets=%d order=%s",
		 a.fullscreen_enters, a.display_mode_sets, a.order);
	wp_policy_end();
}

/* While a native transition animates (the user's own; SDL waits for its
 * own before returning), every request is refused and the pump adopts
 * nothing; once it settled the pump adopts once. */
static void wp_space_transition(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":0}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	wp_host_user_space(true); /* the style mask already has the bit while entering */
	wp_host_set_native_transition(true);
	wp_host_clear_actions();
	wp_frame_end();
	bool full = wp_change_full();
	wp_video_direct_toggle();
	bool normal = wp_change_normal();
	XC_CHECK(cw_set_window(0, 1) && cw_set_window(0, 0), "ratio setters during the transition failed");
	struct wp_actions a = wp_host_actions();
	XC_CHECK(wp_space_safe("requests during a native transition"), "requests during the user's transition");
	XC_CHECK(!full && !a.fullscreen_enters && !a.fullscreen_exits && !a.display_mode_sets,
		 "requests during the transition reached SDL: full=%d normal=%d enters=%d exits=%d sets=%d order=%s",
		 full, normal, a.fullscreen_enters, a.fullscreen_exits, a.display_mode_sets, a.order);
	wp_host_set_native_transition(false);
	wp_host_clear_actions(); wp_frame_end();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP && wp_is_full(),
		 "no adopt after the transition settled: enters=%d order=%s", a.fullscreen_enters, a.order);
	wp_policy_end();
}

/* The user leaves a desktop fullscreen Space by the green button: the
 * game's own (fixed ratio) and an adopted one. The frame end tells SDL while
 * the exit animates (SDL waits for it), so IsFullScreen follows and SDL does
 * not try to put the window back; a request of the game's meanwhile is
 * refused. */
static void wp_space_user_exit(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	XC_CHECK(wp_change_full() && wp_host_native_space() && wp_is_full(), "the game's fixed fullscreen failed");
	wp_host_set_native_transition(true); wp_host_native_leaving(true);
	wp_host_clear_actions();
	bool full = wp_change_full(), normal = wp_change_normal();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && !full && !normal,
		 "a request during the user's exit reached SDL: full=%d normal=%d order=%s", full, normal, a.order);
	au_pump();
	XC_CHECK(!wp_host_actions().fullscreen_exits && wp_is_full(),
		 "a pump inside a frame followed the user's exit: order=%s", wp_host_actions().order);
	wp_video_direct_sync();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && !a.fullscreen_enters && !wp_is_full() && !wp_host_native_space() &&
		 wp_rect_is(wp_host_window_rect(), 10, 20, 800, 600) && wp_space_safe("the user's exit"),
		 "the user's exit of the game's Space: exits=%d enters=%d full=%d native=%d order=%s",
		 a.fullscreen_exits, a.fullscreen_enters, wp_is_full(), wp_host_native_space(), a.order);
	wp_host_clear_actions(); wp_frame_end();
	XC_CHECK(!wp_host_actions().order[0], "after the exit the frame end acted again: order=%s", wp_host_actions().order);
	wp_policy_end();

	wp_space_setup(14, NULL);
	wp_frame_end();
	XC_CHECK(wp_is_full(), "not adopted before the user's exit");
	wp_host_set_native_transition(true); wp_host_native_leaving(true);
	wp_host_clear_actions(); wp_frame_end();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && !wp_is_full() && !wp_host_native_space() &&
		 wp_rect_is(wp_host_window_rect(), 10, 20, 800, 600) && wp_space_safe("the user's exit of the adopted Space"),
		 "the user's exit of the adopted Space: exits=%d full=%d order=%s", a.fullscreen_exits, wp_is_full(), a.order);
	wp_policy_end();
}

/* The window reset (C7) in the Space leaves it first, then resets the
 * window outside it; it never resizes the window inside the Space. */
static void wp_space_c7(void)
{
	wp_space_setup(14, NULL);
	config.view_width = 1280; config.view_height = 720;
	bool ok = wp_c7_call();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(wp_space_safe("C7 in the Space"), "C7 resized the window inside the system full screen");
	XC_CHECK(ok && !strcmp(a.order, "EwvFRGZP") && !wp_host_native_space() && a.x == 312 && a.y == 160,
		 "C7 in the Space: result=%d order=%s native=%d at %.3f,%.3f", ok, a.order, wp_host_native_space(), a.x, a.y);
	wp_policy_end();
}

/* Versions other than 14 keep the old behavior: nothing is adopted. */
static void wp_space_versions(void)
{
	static const int versions[] = { 13, 15 };
	for (int i = 0; i < 2; i++) {
		wp_space_setup(versions[i], NULL);
		wp_frame_end(); wp_frame_end();
		struct wp_actions a = wp_host_actions();
		XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && !a.windowed_sets,
			 "v%d adopted the system full screen: order=%s", versions[i], a.order);
		wp_policy_end();
	}
}

/* C7 pressed while the user's own entry into a Space animates: video.c
 * waits for the transition, and when it is over the window is in the Space.
 * The waiting reset is dropped (the Space counts as fullscreen, as for a
 * reset waiting when fullscreen was entered); it never resizes the window
 * inside the Space. The frame end then adopts the Space as usual. */
static void wp_space_c7_entering(void)
{
	wp_policy_setup(14, 0, NULL);
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	config.view_width = 1280; config.view_height = 720;
	wp_host_user_space(true); /* the style mask already has the bit while entering */
	wp_host_set_native_transition(true); wp_host_transition(true);
	wp_host_clear_actions();
	XC_CHECK(wp_c7_call(), "C7 during the user's entry returned false");
	au_pump();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.resizes && !a.positions && !a.geometries, "C7 during the entry acted at once: order=%s", a.order);
	wp_host_set_native_transition(false); wp_host_transition(false);
	au_pump(); au_pump();
	a = wp_host_actions();
	XC_CHECK(wp_space_safe("C7 waiting for the user's entry"), "the waiting C7 resized the window inside the system full screen");
	XC_CHECK(!a.resizes && !a.positions && !a.geometries && wp_host_native_space(),
		 "the waiting C7 acted in the Space: resizes=%d positions=%d native=%d order=%s", a.resizes, a.positions,
		 wp_host_native_space(), a.order);
	wp_host_clear_actions(); wp_frame_end();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && wp_is_full() && !a.resizes && wp_space_safe("adopt after the dropped C7"),
		 "no adopt after the dropped C7: enters=%d full=%d order=%s", a.fullscreen_enters, wp_is_full(), a.order);
	wp_policy_end();
}

/* F11 while the user's exit from the game's own Space animates: refused like
 * every request then (nothing reaches SDL; following the exit first would
 * turn F11 into a request to enter again). The frame end follows the exit. */
static void wp_space_f11_leaving(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	XC_CHECK(wp_change_full() && wp_host_native_space() && wp_is_full(), "the game's fixed fullscreen failed");
	wp_host_set_native_transition(true); wp_host_native_leaving(true);
	wp_host_clear_actions();
	wp_video_direct_toggle();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && !a.order[0],
		 "F11 during the user's exit reached SDL: enters=%d exits=%d order=%s", a.fullscreen_enters,
		 a.fullscreen_exits, a.order);
	wp_video_direct_sync();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && !a.fullscreen_enters && !wp_is_full() && !wp_host_native_space() &&
		 wp_space_safe("F11 during the exit"),
		 "after F11 during the exit: exits=%d enters=%d full=%d native=%d order=%s", a.fullscreen_exits,
		 a.fullscreen_enters, wp_is_full(), wp_host_native_space(), a.order);
	wp_policy_end();
}

/* F11 pressed while the user's exit animates but taken only after it: the
 * frame end follows the exit (SDL waits for the transition), then the next
 * pump takes the key. Refused (it would enter fullscreen again), one
 * warning; F11 pressed afterwards toggles as usual. */
static void wp_space_f11_late(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	XC_CHECK(wp_change_full() && wp_host_native_space() && wp_is_full(), "the game's fixed fullscreen failed");
	wp_host_set_native_transition(true); wp_host_native_leaving(true);
	SDL_GetTicks(); /* SDL's clock starts at its first reading: no key is pressed at 0 */
	SDL_Delay(5);
	uint32_t pressed = SDL_GetTicks();
	SDL_Delay(2);
	wp_video_direct_sync(); /* the frame end: follows the exit while it animates */
	wp_host_set_native_transition(false); wp_host_native_leaving(false);
	XC_CHECK(!wp_is_full() && !wp_host_native_space(), "the exit was not followed: full=%d native=%d", wp_is_full(),
		 wp_host_native_space());
	wp_host_clear_actions();
	wp_capture_begin();
	wp_video_direct_toggle_at(pressed);
	struct wp_actions a = wp_host_actions();
	SDL_Delay(5);
	wp_video_direct_toggle_at(SDL_GetTicks());
	struct wp_actions b = wp_host_actions();
	char *out = wp_capture_end();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && !a.order[0] && !wp_count(out, "Full screen change refused") &&
		 wp_count(out, "F11 ignored") == 1,
		 "F11 pressed during the exit, taken after it: enters=%d exits=%d order=%s, %d warnings: %.300s",
		 a.fullscreen_enters, a.fullscreen_exits, a.order, wp_count(out, "F11 ignored"), out);
	XC_CHECK(b.fullscreen_enters == 1 && wp_is_full() && wp_space_safe("F11 after the exit"),
		 "F11 pressed after the exit did not enter fullscreen: enters=%d full=%d order=%s", b.fullscreen_enters,
		 wp_is_full(), b.order);
	free(out);
	wp_policy_end();
}

/* Requests during one native transition: one warning, not one per request. */
static void wp_space_refuse_once(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":0}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	wp_host_user_space(true);
	wp_host_set_native_transition(true);
	wp_host_clear_actions();
	wp_capture_begin();
	bool full = wp_change_full();
	wp_video_direct_toggle();
	bool normal = wp_change_normal();
	char *out = wp_capture_end();
	int n = wp_count(out, "Full screen change refused");
	XC_CHECK(!full && n == 1, "three requests during a transition: full=%d normal=%d, %d refusal warnings (want 1)",
		 full, normal, n);
	free(out);
	wp_policy_end();
}

/* Adopting fails (SDL refuses): one warning in all, nothing adopted, the
 * window is not resized; the next frame end tries again, and once it works
 * SDL's windowed rect is still the one from before the Space. */
static void wp_space_sync_fails(void)
{
	wp_space_setup(14, NULL);
	wp_host_fullscreen_results(0, -1);
	wp_capture_begin();
	wp_frame_end(); wp_frame_end();
	char *out = wp_capture_end();
	struct wp_actions a = wp_host_actions();
	int n = wp_count(out, "Cannot follow the system full screen");
	XC_CHECK(n == 1 && !wp_is_full() && !a.windowed_sets && !a.resizes && !a.positions && wp_space_safe("a failed adopt"),
		 "failed adopt: %d warnings (want 1) full=%d windowed stores=%d resizes=%d order=%s", n, wp_is_full(),
		 a.windowed_sets, a.resizes, a.order);
	free(out);
	wp_host_fullscreen_results(0, 0);
	wp_host_clear_actions(); wp_frame_end();
	a = wp_host_actions();
	struct wp_rect w = wp_host_windowed();
	XC_CHECK(a.fullscreen_enters == 1 && wp_is_full() && wp_rect_is(w, 10, 20, 800, 600),
		 "adopt after a failed one: enters=%d full=%d windowed %d,%d %dx%d (want 10,20 800x600)", a.fullscreen_enters,
		 wp_is_full(), w.x, w.y, w.w, w.h);
	wp_policy_end();
}

/* Adopting fails while the window is in the user's Space (here SDL refuses
 * the desktop request, while an exclusive one would go through): "full" with
 * ratio standard, F11, the window reset (C7) and "window" are refused, with
 * one warning in all; none of them reaches the exclusive path (AppKit ends
 * the process) or resizes the window inside the Space. Once adopting works
 * again, the frame end adopts the Space as usual. A request that passes the
 * check lets a later refusal warn again. */
static void wp_space_unadopted(void)
{
	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":0}}");
	wp_host_fullscreen_desktop_result(-1);
	config.view_width = 1280; config.view_height = 720;
	wp_capture_begin();
	bool full = wp_change_full();
	wp_video_direct_toggle();
	bool c7 = wp_c7_call();
	bool normal = wp_change_normal();
	char *out = wp_capture_end();
	struct wp_actions a = wp_host_actions();
	int n = wp_count(out, "Window change refused");
	XC_CHECK(!a.appkit_exceptions && !a.space_resizes && !a.display_mode_sets && !a.resizes && !a.positions &&
		 !a.geometries && wp_host_native_space(),
		 "requests in a Space not adopted: AppKit exceptions=%d resizes inside the Space=%d display modes=%d "
		 "resizes=%d positions=%d native=%d order=%s", a.appkit_exceptions, a.space_resizes, a.display_mode_sets,
		 a.resizes, a.positions, wp_host_native_space(), a.order);
	XC_CHECK(!full && !normal && c7 && n == 1 && !wp_is_full(),
		 "requests in a Space not adopted: full=%d normal=%d c7=%d full screen=%d, %d warnings (want 1): %.300s",
		 full, normal, c7, wp_is_full(), n, out);
	free(out);
	wp_host_fullscreen_desktop_result(0);
	wp_host_clear_actions(); wp_frame_end();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && wp_is_full() && wp_space_safe("adopt after the refusals"),
		 "no adopt once it works again: enters=%d full=%d order=%s", a.fullscreen_enters, wp_is_full(), a.order);
	/* The warning comes back after a request that passed the check: "window"
	 * leaves the adopted Space; then the user's Space again, adopting fails
	 * again, and the next refusal warns once more. */
	XC_CHECK(wp_change_normal() && !wp_host_native_space() && !wp_is_full(),
		 "\"window\" in the adopted Space failed: native=%d full=%d", wp_host_native_space(), wp_is_full());
	wp_host_fullscreen_desktop_result(-1);
	wp_host_user_space(true);
	wp_host_clear_actions(); wp_frame_end();
	wp_capture_begin();
	bool normal_again = wp_change_normal();
	char *again = wp_capture_end();
	int n_again = wp_count(again, "Window change refused");
	XC_CHECK(!normal_again && n_again == 1 && wp_host_native_space() && !wp_is_full() &&
		 wp_space_safe("refused again after a request passed"),
		 "refused again after a request passed: normal=%d native=%d full=%d, %d warnings (want 1): %.300s",
		 normal_again, wp_host_native_space(), wp_is_full(), n_again, again);
	free(again);
	wp_policy_end();
}

/* F11 as input.c takes it from SDL's queue (SDL stamps the key when it is
 * queued). Two presses while the user's exit animates, taken by the pump
 * after the frame end followed the exit: refused, one warning. A press
 * afterwards enters fullscreen. */
static void wp_push_f11(int repeat)
{
	SDL_Event e = { .type = SDL_KEYDOWN };
	e.key.keysym.scancode = SDL_SCANCODE_F11; e.key.state = SDL_PRESSED; e.key.repeat = (Uint8)repeat;
	SDL_PushEvent(&e);
	if (repeat)
		return;
	e.type = SDL_KEYUP; e.key.state = SDL_RELEASED;
	SDL_PushEvent(&e);
}
static void wp_space_f11_input(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	XC_CHECK(wp_change_full() && wp_host_native_space() && wp_is_full(), "the game's fixed fullscreen failed");
	wp_host_set_native_transition(true); wp_host_native_leaving(true);
	SDL_Delay(5);
	wp_push_f11(0);
	SDL_Delay(2);
	wp_push_f11(0);
	SDL_Delay(2);
	wp_video_direct_sync(); /* the frame end: follows the exit while it animates */
	wp_host_set_native_transition(false); wp_host_native_leaving(false);
	XC_CHECK(!wp_is_full() && !wp_host_native_space(), "the exit was not followed: full=%d native=%d", wp_is_full(),
		 wp_host_native_space());
	wp_host_clear_actions();
	wp_capture_begin();
	au_pump();
	char *out = wp_capture_end();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && !wp_count(out, "Full screen change refused") &&
		 wp_count(out, "F11 ignored") == 1,
		 "two F11 pressed during the exit, taken after it: enters=%d exits=%d order=%s, %d warnings (want 1): %.300s",
		 a.fullscreen_enters, a.fullscreen_exits, a.order, wp_count(out, "F11 ignored"), out);
	free(out);
	SDL_Delay(5);
	wp_host_clear_actions();
	wp_push_f11(0);
	au_pump();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && wp_is_full() && wp_space_safe("F11 after the exit"),
		 "F11 pressed after the exit did not enter fullscreen: enters=%d full=%d order=%s", a.fullscreen_enters,
		 wp_is_full(), a.order);
	wp_policy_end();
}
/* F11 held down: one press, then auto-repeated key downs; one toggle. */
static void wp_f11_repeat(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	SDL_Delay(5);
	wp_push_f11(0);
	au_pump();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && wp_is_full(), "F11 did not enter fullscreen: enters=%d full=%d order=%s",
		 a.fullscreen_enters, wp_is_full(), a.order);
	wp_host_clear_actions();
	wp_push_f11(1); wp_push_f11(1); wp_push_f11(1);
	au_pump();
	a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && wp_is_full(),
		 "auto-repeated F11 key downs toggled: enters=%d exits=%d full=%d order=%s", a.fullscreen_enters,
		 a.fullscreen_exits, wp_is_full(), a.order);
	wp_policy_end();
}

/* Each place that notes a native transition's time on its own (no other
 * note in between): an F11 stamped before it is refused once the transition
 * is over. The event pump during the transition, and a request refused
 * during it. */
static void wp_space_note_points(void)
{
	wp_policy_setup(14, 0, "{\"v14\":{\"aspect_ratio\":1}}");
	wp_host_space_model(true);
	au_pump(); /* the process's first handle_events returns at once (wp_space_setup) */
	wp_host_set_native_transition(true);
	SDL_Delay(5);
	uint32_t before_pump = SDL_GetTicks();
	SDL_Delay(2);
	au_pump();
	wp_host_set_native_transition(false);
	wp_host_clear_actions();
	wp_capture_begin();
	wp_video_direct_toggle_at(before_pump);
	char *out = wp_capture_end();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && wp_count(out, "F11 ignored") == 1,
		 "F11 stamped before a pump during a transition: enters=%d exits=%d order=%s: %.300s", a.fullscreen_enters,
		 a.fullscreen_exits, a.order, out);
	free(out);
	SDL_Delay(5);
	wp_video_direct_toggle_at(SDL_GetTicks()); /* passes: the next warning is printed again */
	XC_CHECK(wp_is_full(), "F11 after the pump's note did not enter fullscreen");

	wp_host_set_native_transition(true);
	SDL_Delay(5);
	uint32_t before_refusal = SDL_GetTicks();
	SDL_Delay(2);
	XC_CHECK(!wp_change_normal(), "\"window\" during a transition was not refused");
	wp_host_set_native_transition(false);
	wp_host_clear_actions();
	wp_capture_begin();
	wp_video_direct_toggle_at(before_refusal);
	out = wp_capture_end();
	a = wp_host_actions();
	XC_CHECK(!a.fullscreen_enters && !a.fullscreen_exits && wp_is_full() && wp_count(out, "F11 ignored") == 1,
		 "F11 stamped before a refused request: enters=%d exits=%d full=%d order=%s: %.300s", a.fullscreen_enters,
		 a.fullscreen_exits, wp_is_full(), a.order, out);
	free(out);
	wp_policy_end();
}

/* The frame end is SystemService.UpdateView itself (here a message-skip frame
 * whose parts already advanced: no drawing, no present, which the probe
 * cannot do). It adopts the user's Space and follows the user's exit. */
#include "frame_pacing.h"
static void wp_update_view_skipped(void)
{
	frame_pacing_parts_updated();
	frame_pacing_set_frame(FRAME_PACING_SKIPPED);
	bu_call("SystemService", "UpdateView", 0, 0, 0, NULL);
}
static void wp_space_update_view(void)
{
	wp_space_setup(14, "{\"v14\":{\"aspect_ratio\":0}}");
	wp_update_view_skipped();
	struct wp_actions a = wp_host_actions();
	XC_CHECK(a.fullscreen_enters == 1 && a.last_fullscreen_flags == SDL_WINDOW_FULLSCREEN_DESKTOP && wp_is_full() &&
		 wp_space_safe("UpdateView in the Space"),
		 "UpdateView did not adopt the Space: enters=%d flags=%#x full=%d order=%s", a.fullscreen_enters,
		 a.last_fullscreen_flags, wp_is_full(), a.order);
	wp_host_set_native_transition(true); wp_host_native_leaving(true);
	wp_host_clear_actions();
	wp_update_view_skipped();
	a = wp_host_actions();
	XC_CHECK(a.fullscreen_exits == 1 && !wp_is_full() && !wp_host_native_space() && wp_space_safe("UpdateView in the exit"),
		 "UpdateView did not follow the user's exit: exits=%d full=%d native=%d order=%s", a.fullscreen_exits,
		 wp_is_full(), wp_host_native_space(), a.order);
	wp_policy_end();
}

/* A save file deleted by the script: one SAVE_DELETE line (base name, the
 * way, the result), whatever XSYS4_STAGE2_PERF is; the file is gone.
 * Deleting a file that is not there prints nothing. */
#include <sys/stat.h>
#include "savedata.h"
#if __has_include("perf_trace.h")
#include "perf_trace.h"
#endif
static bool wp_write_file(const char *path)
{
	FILE *f = fopen(path, "wb");
	return f && fputs("probe", f) >= 0 && !fclose(f);
}
static void wp_save_delete_trace(void)
{
	wp_policy_setup(14, 0, NULL); /* clears XSYS4_STAGE2_PERF */
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/ProbeDelete.asd", config.save_dir);
	XC_CHECK(wp_write_file(path), "cannot write %s", path);
	union vm_value d[1] = { { .i = heap_alloc_string(make_string("ProbeDelete.asd", 15)) } };
	wp_capture_begin();
	bool ok = bu_call("system", "DeleteSaveFile", 1, 0, 1, d).i == 1;
	char *first = wp_capture_end();
	wp_capture_begin();
	bool again = bu_call("system", "DeleteSaveFile", 1, 0, 1, d).i == 1;
	char *second = wp_capture_end();
	XC_CHECK(ok && !again && access(path, F_OK) != 0, "DeleteSaveFile: first=%d second=%d", ok, again);
	XC_CHECK(wp_count(first, "SAVE_DELETE via=system.DeleteSaveFile file=ProbeDelete.asd ok=1 stack=") == 1 &&
		 wp_count(first, "SAVE_DELETE") == 1, "deleting the file: SAVE_DELETE lines as not wanted in: %.300s", first);
	XC_CHECK(!wp_count(second, "SAVE_DELETE"), "deleting a file that is not there printed: %.300s", second);
	XC_CHECK(!strstr(first, config.save_dir), "SAVE_DELETE printed the save folder");
	free(first); free(second);
	wp_policy_end();
}

/* The VM's own system.DeleteSaveFile (the syscall; the game uses the system
 * library's DeleteSaveFile instead, checked by the case above) and
 * FileOperation.DeleteFolder: one line each per file deleted, under their
 * own names; a file that cannot be deleted (a read-only folder) is ok=0 and
 * its errno is still there after the line (the warning after it names it);
 * a file that is not there prints nothing. */
static void wp_save_delete_ways(void)
{
	wp_policy_setup(14, 0, NULL);
	char path[PATH_MAX], dir[PATH_MAX], inner[PATH_MAX];
	snprintf(path, sizeof path, "%s/ProbeVm.asd", config.save_dir);
	snprintf(dir, sizeof dir, "%s/ProbeFolder", config.save_dir);
	snprintf(inner, sizeof inner, "%s/ProbeFolder/ProbeInner.asd", config.save_dir);
	XC_CHECK(wp_write_file(path) && !mkdir(dir, 0755) && wp_write_file(inner), "cannot make the probe's files");

	wp_capture_begin();
	int vm_ok = delete_save_file("ProbeVm.asd");
	char *vm = wp_capture_end();
	wp_capture_begin();
	int vm_again = delete_save_file("ProbeVm.asd");
	char *vm_absent = wp_capture_end();
	XC_CHECK(vm_ok == 1 && !vm_again && access(path, F_OK) != 0, "VM DeleteSaveFile: first=%d second=%d", vm_ok, vm_again);
	XC_CHECK(wp_count(vm, "SAVE_DELETE via=vm.DeleteSaveFile file=ProbeVm.asd ok=1 stack=") == 1 &&
		 wp_count(vm, "SAVE_DELETE") == 1, "VM DeleteSaveFile: SAVE_DELETE lines as not wanted in: %.300s", vm);
	XC_CHECK(!wp_count(vm_absent, "SAVE_DELETE"), "VM DeleteSaveFile of a file that is not there printed: %.300s",
		 vm_absent);

	/* A read-only folder: the file stays. */
	XC_CHECK(!chmod(dir, 0555), "cannot make the folder read-only");
	wp_capture_begin();
	int ro = delete_save_file("ProbeFolder/ProbeInner.asd");
	char *ro_out = wp_capture_end();
	XC_CHECK(!ro && access(inner, F_OK) == 0, "VM DeleteSaveFile in a read-only folder: result=%d", ro);
	XC_CHECK(wp_count(ro_out, "SAVE_DELETE via=vm.DeleteSaveFile file=ProbeInner.asd ok=0 stack=") == 1 &&
		 wp_count(ro_out, strerror(EACCES)) == 1 && !wp_count(ro_out, strerror(0)),
		 "a file that cannot be deleted: want ok=0 and the warning with \"%s\": %.400s", strerror(EACCES), ro_out);
	/* The line itself keeps errno whatever it prints. */
	wp_capture_begin();
#if __has_include("perf_trace.h")
	errno = EACCES;
	save_delete_trace("probe", inner, false);
	int kept = errno;
	errno = ENOENT;
	save_delete_trace("probe", inner, false);
	int kept_absent = errno;
#else
	int kept = 0, kept_absent = 0;
#endif
	char *direct = wp_capture_end();
	XC_CHECK(kept == EACCES && kept_absent == ENOENT && wp_count(direct, "SAVE_DELETE via=probe ") == 1,
		 "save_delete_trace: errno %d then %d (want %d, %d), %d lines (want 1)", kept, kept_absent, EACCES, ENOENT,
		 wp_count(direct, "SAVE_DELETE via=probe "));
	XC_CHECK(!chmod(dir, 0755), "cannot make the folder writable again");

	union vm_value f[1] = { { .i = heap_alloc_string(make_string(dir, strlen(dir))) } };
	wp_capture_begin();
	bool folder = bu_call("FileOperation", "DeleteFolder", 1, 0, 1, f).i == 1;
	char *folder_out = wp_capture_end();
	XC_CHECK(folder && access(dir, F_OK) != 0, "DeleteFolder: result=%d", folder);
	XC_CHECK(wp_count(folder_out, "SAVE_DELETE via=FileOperation.DeleteFolder file=ProbeInner.asd ok=1 stack=") == 1 &&
		 wp_count(folder_out, "SAVE_DELETE") == 1, "DeleteFolder: SAVE_DELETE lines as not wanted in: %.300s",
		 folder_out);
	/* ro_out also holds the engine's own warning, which names the path. */
	char *all[] = { vm, vm_absent, direct, folder_out };
	for (size_t i = 0; i < sizeof all / sizeof *all; i++) {
		XC_CHECK(!strstr(all[i], config.save_dir), "SAVE_DELETE printed the save folder");
		free(all[i]);
	}
	free(ro_out);
	chmod(dir, 0755);
	wp_policy_end();
}

/* ------------------------------------------------------------------------
 * Opt-in diagnostics (perf_trace.h): nothing at all while XSYS4_STAGE2_PERF
 * is off; with it on, the 5 s fields count the input and the rare-event
 * lines appear. stdout and stderr are captured around each run. */
#if __has_include("perf_trace.h")
#include "perf_trace.h"
static void wp_push_key(SDL_Scancode code, int repeat)
{
	SDL_Event e = { .type = SDL_KEYDOWN };
	e.key.keysym.scancode = code; e.key.state = SDL_PRESSED; e.key.repeat = (Uint8)repeat;
	SDL_PushEvent(&e);
	e.type = SDL_KEYUP; e.key.state = SDL_RELEASED; e.key.repeat = 0;
	SDL_PushEvent(&e);
}
static void wp_push_mouse(Uint8 button)
{
	SDL_Event e = { .type = SDL_MOUSEBUTTONDOWN };
	e.button.button = button; e.button.state = SDL_PRESSED;
	SDL_PushEvent(&e);
	e.type = SDL_MOUSEBUTTONUP; e.button.state = SDL_RELEASED;
	SDL_PushEvent(&e);
}
static uint64_t wp_ms_ticks(unsigned ms) { return (uint64_t)ms * SDL_GetPerformanceFrequency() / 1000; }
/* Hooks an engine before them does not have: the probe still links, the
 * checks for their lines fail. */
static bool wp_perf_hooks_missing;
__attribute__((weak)) void perf_trace_hll(int lib, int fn, uint64_t ticks)
{ (void)lib; (void)fn; (void)ticks; wp_perf_hooks_missing = true; }
__attribute__((weak)) void perf_trace_read_pixels(uint64_t ticks) { (void)ticks; wp_perf_hooks_missing = true; }
/* A wheel event as SDL 2.32 gives it (precise value, direction). */
static void wp_push_wheel_precise(int y, float precise, Uint32 direction)
{
	SDL_Event e = { .type = SDL_MOUSEWHEEL };
	e.wheel.y = y; e.wheel.preciseY = precise; e.wheel.direction = direction;
	SDL_PushEvent(&e);
}
/* The same input, mode changes, a long frame with a file write and a window end. */
static void wp_perf_drive(void)
{
	au_push_wheel(0, 2); au_push_wheel(0, -1);
	/* Natural scrolling (SDL flips the sign, input.c turns it back): forward
	 * on the wheel counts as back here, as the engine reads it; a trackpad's
	 * small step has y 0 and a precise value only. */
	wp_push_wheel_precise(1, 1.0f, SDL_MOUSEWHEEL_FLIPPED);
	wp_push_wheel_precise(0, 0.25f, SDL_MOUSEWHEEL_NORMAL);
	wp_push_mouse(SDL_BUTTON_LEFT); wp_push_mouse(SDL_BUTTON_RIGHT); wp_push_mouse(SDL_BUTTON_MIDDLE);
	wp_push_key(SDL_SCANCODE_S, 0); wp_push_key(SDL_SCANCODE_S, 1); wp_push_key(SDL_SCANCODE_A, 0);
	wp_push_key(SDL_SCANCODE_RETURN, 0); wp_push_key(SDL_SCANCODE_ESCAPE, 0);
	wp_push_key(SDL_SCANCODE_SPACE, 0); wp_push_key(SDL_SCANCODE_LCTRL, 0);
	au_window_event(SDL_WINDOWEVENT_FOCUS_LOST); au_window_event(SDL_WINDOWEVENT_FOCUS_GAINED);
	au_pump(); au_pump();
	/* A short frame first, so the long one holds only the times given here. */
	perf_trace_presented(wp_ms_ticks(16), 0);
	perf_trace_message(1234);
	perf_trace_read_skip(false); perf_trace_read_skip(true); perf_trace_read_skip(true);
	perf_trace_draw(wp_ms_ticks(3)); perf_trace_sleep(10, wp_ms_ticks(12));
	perf_trace_file_write("/probe/dir/AFInfo.asd", wp_ms_ticks(5));
	perf_trace_pump(wp_ms_ticks(7));
	perf_trace_slow_call("probe-fast", 1, 0, wp_ms_ticks(50));
	perf_trace_slow_call("probe-slow", 0x1001, -1, wp_ms_ticks(150));
	int lib = bu_lib("SystemService"), fn = sf_find(lib, "UpdateView", 0);
	perf_trace_hll(lib, fn, wp_ms_ticks(150));
	perf_trace_hll(lib, fn, wp_ms_ticks(250));
	perf_trace_read_pixels(wp_ms_ticks(2)); perf_trace_read_pixels(wp_ms_ticks(2)); perf_trace_read_pixels(wp_ms_ticks(2));
	perf_trace_presented(wp_ms_ticks(1500), wp_ms_ticks(1));
}
/* A failed write's errno is reported after perf_trace_file_write. */
static int wp_perf_write_errno(void)
{
	errno = EIO;
	perf_trace_file_write("/probe/dir/Errno.asd", wp_ms_ticks(1));
	return errno;
}
static void wp_perf_off(void)
{
	wp_policy_setup(14, 0, NULL); /* clears XSYS4_STAGE2_PERF */
	perf_trace_init();
	wp_capture_begin();
	wp_perf_drive();
	char fields[512];
	int n = perf_trace_window_fields(fields, sizeof fields);
	perf_trace_window_end(false, false);
	char *out = wp_capture_end();
	XC_CHECK(!perf_trace_on() && n == 0 && !fields[0], "perf off: on=%d fields=\"%s\"", perf_trace_on(), fields);
	XC_CHECK(!strstr(out, "STAGE2_"), "perf off printed: %.200s", strstr(out, "STAGE2_"));
	free(out);
	wp_policy_end();
}
static void wp_perf_on(void)
{
	wp_policy_setup(14, 0, NULL);
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	wp_capture_begin();
	wp_perf_drive();
	char fields[512], after[512];
	perf_trace_window_fields(fields, sizeof fields);
	perf_trace_window_end(false, false);
	perf_trace_window_fields(after, sizeof after);
	int saved_errno = wp_perf_write_errno();
	char *out = wp_capture_end();
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	static const char *const want_fields[] = {
		" wheel_fwd=2/2.25 ", " wheel_back=2/2.00 ", " lbutton=1 ", " rbutton=1 ", " mbutton=1 ", " enter=1 ",
		" ctrl=1 ", " key_s=1 ", " key_a=1 ", " space=1 ", " esc=1 ", " focus=+1/-1 ", " wait_click=0 ",
		" drawing_text=0 ", " read_skip=1 ", " msg=1234 ", " read_pixels=3 read_pixels_ms=6.0",
	};
	XC_CHECK(!wp_perf_hooks_missing, "perf on: the engine has no perf_trace_hll or perf_trace_read_pixels");
	XC_CHECK(saved_errno == EIO, "perf on: perf_trace_file_write changed errno to %d", saved_errno);
	XC_CHECK(wp_count(out, "STAGE2_LONG_FRAME t_ms=") == 1, "perf on: %d long frame lines (want 1: the 16 ms frame is short)",
		 wp_count(out, "STAGE2_LONG_FRAME t_ms="));
	const char *split = strstr(out, "STAGE2_SPLIT t_ms=");
	/* Two real pumps (handle_events, timed in input.c) and the direct call. */
	unsigned pumps = 0;
	const char *pp = split ? strstr(split, " pumps=") : NULL;
	XC_CHECK(pp && sscanf(pp, " pumps=%u", &pumps) == 1 && pumps >= 3,
		 "perf on: the event pumps were not timed (want 3, 2 of them by handle_events): %.300s",
		 split ? split : "(no split line)");
	XC_CHECK(wp_count(out, "STAGE2_SLOW_HLL t_ms=") == 1 && strstr(out, " call=SystemService.UpdateView ms=250.0 "),
		 "perf on: slow library calls: %d lines (want the 250 ms one only)", wp_count(out, "STAGE2_SLOW_HLL t_ms="));
	for (size_t i = 0; i < sizeof want_fields / sizeof *want_fields; i++)
		XC_CHECK(strstr(fields, want_fields[i]) != NULL, "perf on: no \"%s\" in \"%s\"", want_fields[i], fields);
	XC_CHECK(strstr(after, " lbutton=0 ") && strstr(after, " key_s=0 ") && strstr(after, " msg=1234"),
		 "perf on: counts not cleared by the window end: \"%s\"", after);
	static const char *const want_lines[] = {
		"STAGE2_MODE t_ms=", " key=S msg=", " key=A msg=", " key=middle msg=", " read_skip=1 msg=1234",
		"STAGE2_LONG_FRAME t_ms=", " interval_ms=1500.0 ", " pump_ms=7.0 draw_ms=3.0 sleep_ms=12.0 swap_ms=1.0",
		" writes=1 msg=1234 read_skip=1", "STAGE2_SLOW_CALL t_ms=", " call=probe-slow value=0x1001 result=-1 ms=150.0",
		" pump_ms=",
		"STAGE2_LONG_FRAME  write AFInfo.asd ms=5.0", "STAGE2_SPLIT t_ms=", " frames=2 ",
		" occluded=0 transition=0",
	};
	for (size_t i = 0; i < sizeof want_lines / sizeof *want_lines; i++)
		XC_CHECK(strstr(out, want_lines[i]) != NULL, "perf on: no \"%s\" in the output", want_lines[i]);
	XC_CHECK(!strstr(out, "/probe/dir"), "perf on: the written file's directory is in the output");
	XC_CHECK(!strstr(out, "probe-fast"), "perf on: a call under 100 ms was printed");
	const char *k = strstr(out, " key=S msg=");
	XC_CHECK(k && !strstr(k + 1, " key=S msg="), "perf on: the repeated S was printed again");
	free(out);
	wp_policy_end();
}
/* XSYS4_STAGE2_PERF=0 is off, as for video.c's STAGE2_PERF lines. */
static void wp_perf_zero(void)
{
	wp_policy_setup(14, 0, NULL);
	if (setenv("XSYS4_STAGE2_PERF", "0", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	wp_capture_begin();
	wp_perf_drive();
	char fields[512];
	int n = perf_trace_window_fields(fields, sizeof fields);
	perf_trace_window_end(false, false);
	char *out = wp_capture_end();
	unsetenv("XSYS4_STAGE2_PERF");
	XC_CHECK(!perf_trace_on() && n == 0 && !fields[0], "perf \"0\": on=%d fields=\"%s\"", perf_trace_on(), fields);
	XC_CHECK(!strstr(out, "STAGE2_"), "perf \"0\" printed: %.200s", strstr(out, "STAGE2_"));
	perf_trace_init();
	free(out);
	wp_policy_end();
}
/* The dialogue detectors read the script's call stack (here frames pushed by
 * the probe, of the game's own functions) and the frame clock (the
 * intervals given to perf_trace_presented). The message view waits for the
 * click inside its Draw: only Draw without the wait is drawing letters, and
 * only a wait inside Draw is a dialogue's. */
static int wp_fno(const char *name)
{
	for (int i = 0; i < ain->nr_functions; i++)
		if (ain->functions[i].name && !strcmp(ain->functions[i].name, name))
			return i;
	return -1;
}
static void wp_stack_push(int fno)
{
	memset(&call_stack[call_stack_ptr], 0, sizeof call_stack[call_stack_ptr]);
	call_stack[call_stack_ptr++].fno = fno;
}
static void wp_perf_detect(void)
{
	wp_policy_setup(14, 0, NULL);
	int draw = wp_fno("message::detail::CMessageTextView@Draw"), wait = wp_fno("parts::detail::WaitForClick");
	XC_CHECK(draw >= 0 && wait >= 0, "the game has no Draw (%d) or WaitForClick (%d)", draw, wait);
	if (draw < 0 || wait < 0) { wp_policy_end(); return; }
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	int base = call_stack_ptr;
	char f1[512], f2[512], f3[512];
	wp_capture_begin();
	/* Letters being drawn for 10.5 s: one MSG_SLOW. */
	wp_stack_push(draw);
	perf_trace_presented(wp_ms_ticks(16), 0);
	perf_trace_window_fields(f1, sizeof f1);
	perf_trace_presented(wp_ms_ticks(10500), 0);
	perf_trace_presented(wp_ms_ticks(16), 0);
	char *mark1 = wp_capture_end();
	/* Then the next sentence: its letters drawn at once, then the click
	 * wait inside Draw: 61 s without input in a dialogue gives one
	 * CLICK_WAIT and no MSG_SLOW. */
	call_stack_ptr = base;
	perf_trace_presented(wp_ms_ticks(16), 0); /* the sentence before is over */
	wp_capture_begin();
	wp_stack_push(draw);
	perf_trace_presented(wp_ms_ticks(16), 0);
	wp_stack_push(wait);
	perf_trace_presented(wp_ms_ticks(16), 0);
	perf_trace_window_fields(f2, sizeof f2);
	perf_trace_presented(wp_ms_ticks(11000), 0);
	perf_trace_presented(wp_ms_ticks(50000), 0);
	char *mark2 = wp_capture_end();
	/* A menu's wait (WaitForClick without Draw): 61 s quiet is nothing; a
	 * left click that does not end the wait is reported 3 s later. */
	call_stack_ptr = base;
	perf_trace_presented(wp_ms_ticks(16), 0); /* out of the dialogue's wait */
	wp_capture_begin();
	wp_stack_push(wait);
	perf_trace_presented(wp_ms_ticks(16), 0);
	perf_trace_window_fields(f3, sizeof f3);
	perf_trace_presented(wp_ms_ticks(61000), 0);
	wp_push_mouse(SDL_BUTTON_LEFT); au_pump();
	perf_trace_presented(wp_ms_ticks(3500), 0);
	char *mark3 = wp_capture_end();
	call_stack_ptr = base;
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	XC_CHECK(strstr(f1, " wait_click=0 drawing_text=1 ") != NULL, "drawing letters: fields \"%s\"", f1);
	XC_CHECK(wp_count(mark1, "STAGE2_MSG_SLOW t_ms=") == 1 && strstr(mark1, " drawing_ms=10500 "),
		 "drawing letters 10.5 s: %d MSG_SLOW lines (want 1)", wp_count(mark1, "STAGE2_MSG_SLOW t_ms="));
	XC_CHECK(strstr(f2, " wait_click=1 drawing_text=0 ") != NULL, "the dialogue's wait: fields \"%s\"", f2);
	XC_CHECK(!strstr(mark2, "STAGE2_MSG_SLOW"), "the click wait inside Draw was reported as drawing letters");
	XC_CHECK(wp_count(mark2, "STAGE2_CLICK_WAIT t_ms=") == 1 && strstr(mark2, " no_input_ms=61000"),
		 "the dialogue's wait 61 s: %d CLICK_WAIT lines (want 1): %.300s", wp_count(mark2, "STAGE2_CLICK_WAIT t_ms="),
		 mark2);
	XC_CHECK(strstr(f3, " wait_click=1 drawing_text=0 ") != NULL, "the menu's wait: fields \"%s\"", f3);
	XC_CHECK(!strstr(mark3, "no_input_ms="), "a menu's quiet wait was reported: %.300s", mark3);
	XC_CHECK(wp_count(mark3, " after_click ") == 1 && strstr(mark3, " in=menu"),
		 "the menu's click without effect: %.300s", mark3);
	free(mark1); free(mark2); free(mark3);
	wp_policy_end();
}
/* A menu opened from a dialogue runs inside the dialogue's wait (the
 * clicked part's handler, UpdateMessage, runs in it): with a wait of its own,
 * it is a menu's wait; a page without a wait of its own (the handler is the
 * innermost) is no wait at all. Neither is reported as the dialogue's wait
 * or as letters being drawn after 61 s without input. */
static void wp_perf_nested(void)
{
	wp_policy_setup(14, 0, NULL);
	int draw = wp_fno("message::detail::CMessageTextView@Draw"), wait = wp_fno("parts::detail::WaitForClick");
	int handler = wp_fno("parts::detail::UpdateMessage");
	XC_CHECK(draw >= 0 && wait >= 0 && handler >= 0, "the game has no Draw (%d), WaitForClick (%d) or UpdateMessage (%d)",
		 draw, wait, handler);
	if (draw < 0 || wait < 0 || handler < 0) { wp_policy_end(); return; }
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	int base = call_stack_ptr;
	char f1[512], f2[512];
	/* The dialogue's wait, then its menu with a wait of its own. */
	wp_stack_push(draw); wp_stack_push(wait);
	perf_trace_presented(wp_ms_ticks(16), 0);
	wp_capture_begin();
	wp_stack_push(handler); wp_stack_push(wait);
	perf_trace_presented(wp_ms_ticks(16), 0);
	perf_trace_window_fields(f1, sizeof f1);
	perf_trace_presented(wp_ms_ticks(61000), 0);
	perf_trace_presented(wp_ms_ticks(16), 0);
	char *menu = wp_capture_end();
	/* Out of every wait, then the dialogue's wait again and a page of the
	 * menu without a wait of its own. */
	call_stack_ptr = base;
	perf_trace_presented(wp_ms_ticks(16), 0);
	wp_stack_push(draw); wp_stack_push(wait);
	perf_trace_presented(wp_ms_ticks(16), 0);
	wp_capture_begin();
	wp_stack_push(handler);
	perf_trace_presented(wp_ms_ticks(16), 0);
	perf_trace_window_fields(f2, sizeof f2);
	perf_trace_presented(wp_ms_ticks(11000), 0);
	perf_trace_presented(wp_ms_ticks(50000), 0);
	char *page = wp_capture_end();
	call_stack_ptr = base;
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	XC_CHECK(strstr(f1, " wait_click=1 drawing_text=0 ") != NULL, "a menu's wait from a dialogue: fields \"%s\"", f1);
	XC_CHECK(!strstr(menu, "STAGE2_CLICK_WAIT") && !strstr(menu, "STAGE2_MSG_SLOW"),
		 "a menu opened from a dialogue was reported as the dialogue: %.300s", menu);
	XC_CHECK(strstr(f2, " wait_click=0 drawing_text=0 ") != NULL, "a page opened from a dialogue: fields \"%s\"", f2);
	XC_CHECK(!strstr(page, "STAGE2_CLICK_WAIT") && !strstr(page, "STAGE2_MSG_SLOW"),
		 "a page opened from a dialogue was reported as the dialogue: %.300s", page);
	free(menu); free(page);
	wp_policy_end();
}
/* A whole notch of the wheel back goes on in a dialogue (as a left click):
 * a wait still there 3 s after it is reported. v14 counts whole notches in
 * units of 120 with the remainder kept, as input.c does: a forward notch and
 * half a notch back are not one, the second half is. */
static void wp_perf_wheel_advance(void)
{
	wp_policy_setup(14, 0, NULL);
	int wait = wp_fno("parts::detail::WaitForClick");
	XC_CHECK(wait >= 0, "the game has no WaitForClick");
	if (wait < 0) { wp_policy_end(); return; }
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	int base = call_stack_ptr;
	wp_stack_push(wait);
	perf_trace_presented(wp_ms_ticks(16), 0);
	wp_capture_begin();
	wp_push_wheel_precise(1, 1.0f, SDL_MOUSEWHEEL_NORMAL);
	wp_push_wheel_precise(0, -0.5f, SDL_MOUSEWHEEL_NORMAL);
	au_pump();
	perf_trace_presented(wp_ms_ticks(3500), 0);
	char *half = wp_capture_end();
	wp_capture_begin();
	wp_push_wheel_precise(0, -0.5f, SDL_MOUSEWHEEL_NORMAL);
	au_pump();
	perf_trace_presented(wp_ms_ticks(3500), 0);
	char *whole = wp_capture_end();
	call_stack_ptr = base;
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	XC_CHECK(!strstr(half, "after_click"), "a forward notch and half a notch back went on: %.300s", half);
	XC_CHECK(wp_count(whole, " after_click ") == 1 && strstr(whole, " in=menu"),
		 "a whole notch back was not taken as going on: %.300s", whole);
	free(half); free(whole);
	wp_policy_end();
}
/* Enter (the keypad's too) and Down go on in a dialogue as a left click
 * does: a wait still there 3 s after one of them is reported, each in a wait
 * of its own. Space does not go on: nothing is reported after it. */
static void wp_perf_keys(void)
{
	wp_policy_setup(14, 0, NULL);
	int wait = wp_fno("parts::detail::WaitForClick");
	XC_CHECK(wait >= 0, "the game has no WaitForClick");
	if (wait < 0) { wp_policy_end(); return; }
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	static const SDL_Scancode keys[] = {
		SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_DOWN, SDL_SCANCODE_SPACE,
	};
	static const char *const names[] = { "Enter", "keypad Enter", "Down", "Space" };
	enum { NKEYS = sizeof keys / sizeof *keys };
	char *out[NKEYS];
	int base = call_stack_ptr;
	for (int i = 0; i < NKEYS; i++) {
		call_stack_ptr = base;
		perf_trace_presented(wp_ms_ticks(16), 0); /* out of the wait before */
		wp_stack_push(wait);
		perf_trace_presented(wp_ms_ticks(16), 0);
		wp_capture_begin();
		wp_push_key(keys[i], 0);
		au_pump();
		perf_trace_presented(wp_ms_ticks(3500), 0);
		out[i] = wp_capture_end();
	}
	call_stack_ptr = base;
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	for (int i = 0; i < NKEYS - 1; i++)
		XC_CHECK(wp_count(out[i], " after_click ") == 1 && strstr(out[i], " in=menu"),
			 "%s in a wait was not taken as going on: %.300s", names[i], out[i]);
	XC_CHECK(!strstr(out[NKEYS - 1], "after_click"), "%s in a wait was taken as going on: %.300s", names[NKEYS - 1],
		 out[NKEYS - 1]);
	for (int i = 0; i < NKEYS; i++)
		free(out[i]);
	wp_policy_end();
}
/* The diagnostics are on or off for the whole run: decided by the
 * perf_trace_init at start, not by the first hook that runs. */
static void wp_perf_start(void)
{
	wp_policy_setup(14, 0, NULL);
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_state = -1; /* as before the start's perf_trace_init */
	wp_capture_begin();
	wp_perf_drive();
	char fields[512];
	int n = perf_trace_window_fields(fields, sizeof fields);
	perf_trace_window_end(false, false);
	char *out = wp_capture_end();
	bool on_before = perf_trace_on();
	int state_before = perf_trace_state;
	perf_trace_init();
	bool on = perf_trace_on();
	if (setenv("XSYS4_STAGE2_PERF", "0", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	bool still = perf_trace_on();
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	XC_CHECK(!on_before && state_before == -1 && n == 0 && !strstr(out, "STAGE2_"),
		 "before the start's perf_trace_init a hook turned the diagnostics on: on=%d state=%d fields=\"%s\": %.200s",
		 on_before, state_before, fields, out);
	XC_CHECK(on && still, "the start's perf_trace_init: on=%d, after the variable changed %d (want 1, 1)", on, still);
	free(out);
	wp_policy_end();
}
/* The VM times a library call (CALLHLL) while the diagnostics are on: the
 * game's own system.Sleep instruction run with 300 ms is one line, with 20
 * ms none. */
static void wp_perf_hll_vm(void)
{
	wp_policy_setup(14, 0, NULL);
	int lib = bu_lib("system"), fn = sf_find(lib, "Sleep", 1);
	size_t at = 0;
	bool found = false;
	for (size_t a = 0; fn >= 0 && a + 2 <= ain->code_size; ) {
		int op = get_opcode(a);
		if (op < 0 || op >= NR_OPCODES)
			break;
		if (op == CALLHLL && LittleEndian_getDW(ain->code, a + 2) == lib &&
				LittleEndian_getDW(ain->code, a + 6) == fn) {
			at = a;
			found = true;
			break;
		}
		a += instruction_width(op);
	}
	XC_CHECK(found, "the game has no CALLHLL system.Sleep");
	if (!found) { wp_policy_end(); return; }
	if (setenv("XSYS4_STAGE2_PERF", "1", 1)) xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	size_t ip = instr_ptr;
	int sp = stack_ptr;
	wp_capture_begin();
	stack_push(300);
	instr_ptr = at;
	execute_instruction(CALLHLL);
	instr_ptr = ip; stack_ptr = sp;
	stack_push(20);
	instr_ptr = at;
	execute_instruction(CALLHLL);
	instr_ptr = ip; stack_ptr = sp;
	char *out = wp_capture_end();
	unsetenv("XSYS4_STAGE2_PERF");
	perf_trace_init();
	XC_CHECK(wp_count(out, "STAGE2_SLOW_HLL t_ms=") == 1 && strstr(out, " call=system.Sleep ms="),
		 "the VM's slow library call: %d lines (want 1, system.Sleep): %.300s", wp_count(out, "STAGE2_SLOW_HLL t_ms="),
		 out);
	free(out);
	wp_policy_end();
}
#else
static void wp_perf_missing(void)
{
	wp_policy_setup(14, 0, NULL);
	XC_CHECK(false, "perf_trace.h does not exist");
	wp_policy_end();
}
static void wp_perf_off(void) { wp_perf_missing(); }
static void wp_perf_on(void) { wp_perf_missing(); }
static void wp_perf_zero(void) { wp_perf_missing(); }
static void wp_perf_detect(void) { wp_perf_missing(); }
static void wp_perf_nested(void) { wp_perf_missing(); }
static void wp_perf_wheel_advance(void) { wp_perf_missing(); }
static void wp_perf_keys(void) { wp_perf_missing(); }
static void wp_perf_start(void) { wp_perf_missing(); }
static void wp_perf_hll_vm(void) { wp_perf_missing(); }
#endif

static int test_window_policy(void)
{
	static const struct xc_case cases[] = {
		{ "WP-C7", wp_c7_v14 }, { "WP-C7-EDGES", wp_c7_edges }, { "WP-C7-TRANSITION", wp_c7_transition },
		{ "WP-C7-DELAYED", wp_c7_delayed_restore },
		{ "WP-ASPECT", wp_aspect_v14 }, { "WP-V13", wp_v13 }, { "WP-V15", wp_v15 },
		{ "WP-TYPE2-INERT", wp_type2_inert },
		{ "WP-C7-ENGINE-PUMP", wp_c7_engine_pump }, { "WP-ASPECT-FAILURES", wp_aspect_failures },
		{ "WP-FILTER-FULLSCREEN", wp_filter_in_fullscreen }, { "WP-LOAD-APPLY", wp_load_apply },
		{ "WP-SPACE-ADOPT", wp_space_adopt }, { "WP-SPACE-REQUESTS", wp_space_requests },
		{ "WP-SPACE-RATIO", wp_space_ratio }, { "WP-SPACE-LEAVE", wp_space_user_leave },
		{ "WP-SPACE-TRANSITION", wp_space_transition }, { "WP-SPACE-C7", wp_space_c7 },
		{ "WP-SPACE-VERSIONS", wp_space_versions }, { "WP-SPACE-USER-EXIT", wp_space_user_exit },
		{ "WP-PERF-OFF", wp_perf_off }, { "WP-PERF-ON", wp_perf_on },
		{ "WP-SPACE-C7-ENTERING", wp_space_c7_entering }, { "WP-SPACE-F11-LEAVING", wp_space_f11_leaving },
		{ "WP-SPACE-F11-LATE", wp_space_f11_late },
		{ "WP-SPACE-REFUSE-ONCE", wp_space_refuse_once }, { "WP-SPACE-SYNC-FAILS", wp_space_sync_fails },
		{ "WP-SPACE-UPDATEVIEW", wp_space_update_view }, { "WP-SAVE-DELETE", wp_save_delete_trace },
		{ "WP-PERF-ZERO", wp_perf_zero }, { "WP-PERF-DETECT", wp_perf_detect },
		{ "WP-SPACE-UNADOPTED", wp_space_unadopted }, { "WP-SPACE-F11-INPUT", wp_space_f11_input },
		{ "WP-F11-REPEAT", wp_f11_repeat },
		{ "WP-SPACE-NOTE-POINTS", wp_space_note_points }, { "WP-SAVE-DELETE-WAYS", wp_save_delete_ways },
		{ "WP-PERF-NESTED", wp_perf_nested }, { "WP-PERF-WHEEL", wp_perf_wheel_advance },
		{ "WP-PERF-START", wp_perf_start }, { "WP-PERF-HLL-VM", wp_perf_hll_vm },
		{ "WP-PERF-KEYS", wp_perf_keys },
	};
	return xc_run("WINDOW-POLICY", cases, sizeof cases / sizeof cases[0], 60);
}
