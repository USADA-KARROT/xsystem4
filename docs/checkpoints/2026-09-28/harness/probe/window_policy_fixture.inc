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

static int test_window_policy(void)
{
	static const struct xc_case cases[] = {
		{ "WP-C7", wp_c7_v14 }, { "WP-C7-EDGES", wp_c7_edges }, { "WP-C7-TRANSITION", wp_c7_transition },
		{ "WP-C7-DELAYED", wp_c7_delayed_restore },
		{ "WP-ASPECT", wp_aspect_v14 }, { "WP-V13", wp_v13 }, { "WP-V15", wp_v15 },
		{ "WP-TYPE2-INERT", wp_type2_inert },
		{ "WP-C7-ENGINE-PUMP", wp_c7_engine_pump }, { "WP-ASPECT-FAILURES", wp_aspect_failures },
		{ "WP-FILTER-FULLSCREEN", wp_filter_in_fullscreen }, { "WP-LOAD-APPLY", wp_load_apply },
	};
	return xc_run("WINDOW-POLICY", cases, sizeof cases / sizeof cases[0], 60);
}
