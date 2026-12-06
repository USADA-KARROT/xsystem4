/* Probe-only: isolated GL helper mode. The shadow
 * hooks below alter the destination/swap boundary only, then call gfx_swap
 * itself. They exist in an old-source shadow as well as a changed one. */
#include "window_probe_api.h"
#include <poll.h>
#include <time.h>

static void wp_fill_rgb(unsigned char *pixels, int w, int h, int r, int g, int b)
{
	for (int i = 0; i < w * h; i++) {
		pixels[i * 3] = r; pixels[i * 3 + 1] = g; pixels[i * 3 + 2] = b;
	}
}
static void wp_fill_rgba(unsigned char *pixels, int w, int h, int r, int g, int b)
{
	for (int i = 0; i < w * h; i++) {
		pixels[i * 4] = r; pixels[i * 4 + 1] = g; pixels[i * 4 + 2] = b; pixels[i * 4 + 3] = 255;
	}
}
static void wp_frame_check(const char *name, struct wp_frame f, int r, int g, int b)
{
	XC_CHECK(f.center[0] == r && f.center[1] == g && f.center[2] == b,
		 "%s presented (%u,%u,%u), wanted (%d,%d,%d)", name,
		 f.center[0], f.center[1], f.center[2], r, g, b);
	XC_CHECK(f.outside[0] == 0 && f.outside[1] == 0 && f.outside[2] == 0,
		 "%s did not clear target outside viewport", name);
	XC_CHECK(f.swaps == 1, "%s had %d swaps", name, f.swaps);
	/* 1 means the currently bound draw framebuffer equals the production
	 * main_surface_fb, as the pre-change gfx_swap already requires. */
	XC_CHECK(f.framebuffer_after == 1, "%s did not restore main framebuffer", name);
	XC_CHECK(f.viewport_after[0] == 0 && f.viewport_after[1] == 0 &&
		 f.viewport_after[2] == 4 && f.viewport_after[3] == 4,
		 "%s left viewport %d,%d %dx%d", name, f.viewport_after[0], f.viewport_after[1],
		 f.viewport_after[2], f.viewport_after[3]);
	XC_CHECK(f.source_min_before == f.source_min_after && f.source_mag_before == f.source_mag_after &&
		 f.source_wrap_s_before == f.source_wrap_s_after && f.source_wrap_t_before == f.source_wrap_t_after,
		 "%s changed persistent source texture parameters", name);
}

/* The default window size: the whole target equals the game's logical size
 * (1280x720), with the production fit. Whatever filter is stored, the final
 * presented image must equal the source byte for byte (0 tolerance), alpha
 * 255. The source is a generated hash pattern (no game asset) in which every
 * pixel differs from its neighbours, so a half-texel shift or any filtering
 * shows. This holds before this change as well. */
static void wp_present_native_size(void)
{
	enum { W = 1280, H = 720 };
	unsigned char *rgb = malloc((size_t)W * H * 3), *got = malloc((size_t)W * H * 4);
	if (!rgb || !got) { free(rgb); free(got); XC_CHECK(false, "native size: out of memory"); return; }
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u;
		h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
		unsigned char *p = rgb + ((size_t)y * W + x) * 3;
		p[0] = h & 255; p[1] = (h >> 8) & 255; p[2] = (h >> 16) & 255;
	}
	static const int stored[] = { 0, 1 };
	for (int s = 0; s < 2; s++) {
		XC_CHECK(cw_set_window(1, stored[s]), "native size: could not set filter %d", stored[s]);
		wp_present_rgb_main(W, H, rgb);
		wp_present_target(W, H, 5, 7, W - 10, H - 14); /* wrong on purpose; the product fit replaces it */
		gfx_update_screen_scale();
		XC_CHECK(sdl.viewport.x == 0 && sdl.viewport.y == 0 && sdl.viewport.w == W && sdl.viewport.h == H,
			 "native size filter %d: fit %d,%d %dx%d", stored[s], sdl.viewport.x, sdl.viewport.y,
			 sdl.viewport.w, sdl.viewport.h);
		wf_check_frame_state("native size", wp_present_capture(), W, H);
		bool read_ok = wp_present_read_pixels(got, (size_t)W * H * 4);
		XC_CHECK(read_ok, "native size filter %d: could not read the target", stored[s]);
		long mismatches = 0; int fx = -1, fy = -1, fc = -1, fgot = 0, fwant = 0;
		for (int y = 0; read_ok && y < H; y++) for (int x = 0; x < W; x++) for (int c = 0; c < 4; c++) {
			/* GL rows are bottom-up; source row 0 is the top of the view. */
			int want = c == 3 ? 255 : rgb[((size_t)(H - 1 - y) * W + x) * 3 + c];
			int have = got[((size_t)y * W + x) * 4 + c];
			if (have != want) {
				if (!mismatches) { fx = x; fy = y; fc = c; fgot = have; fwant = want; }
				mismatches++;
			}
		}
		XC_CHECK(!mismatches, "native size filter %d: %ld bytes differ from the source; first GL(%d,%d).%d=%d wanted %d",
			 stored[s], mismatches, fx, fy, fc, fgot, fwant);
		printf("  native size %dx%d filter %d: %ld differing bytes\n", W, H, stored[s], mismatches);
		wp_present_end();
	}
	free(rgb); free(got);
}

/* After a load, the first frame uses the filter of the settings file with no
 * setter in between, whatever was set in memory before the load. */
static void wp_present_load_first_frame(void)
{
	static const int setter[] = { 1, 0, 0 }, file[] = { 0, 1, -1 };
	const struct wf_rect r = {10, 10, 1, 2, 8, 8};
	unsigned char rgba[4 * 4 * 4], rgb[4 * 4 * 3];
	wf_pattern(rgba, 4, 4, false);
	for (int p = 0; p < 16; p++) for (int c = 0; c < 3; c++) rgb[p * 3 + c] = rgba[p * 4 + c];
	for (int i = 0; i < 3; i++) {
		char text[64];
		XC_CHECK(cw_set_window(1, setter[i]), "load first frame: setter %d failed", setter[i]);
		snprintf(text, sizeof text, "{\"v14\":{\"scaling_type\":%d}}", file[i]);
		cw_window_write(text);
		cw_window_reload();
		int got = -99;
		XC_CHECK(cw_get_window(1, &got) && got == file[i], "load first frame: loaded filter %d, file %d", got, file[i]);
		wp_present_rgb_main(4, 4, rgb);
		wp_present_target(r.target_w, r.target_h, r.x, r.y, r.w, r.h);
		char name[64];
		snprintf(name, sizeof name, "first frame after loading filter %d", file[i]);
		wf_check_frame_state(name, wp_present_capture(), 4, 4);
		wf_check_target(name, rgba, 4, 4, file[i], r);
		wp_present_end();
	}
	XC_CHECK(cw_set_window(1, 0), "load first frame: could not reset the filter");
}

/* Invoke as a newly spawned process, not a bare fork on macOS. A passing
 * wp_present_control establishes a 1:1 reference draw worked BEFORE ready;
 * after ready any failed assertion, signal or dropped gfx_swap is a failure.
 * This helper is wired to the same AIN and temporary save dir as its case. */
static void wp_present_one_to_one(void)
{
	unsigned char rgb[4 * 4 * 3], rgba[4 * 4 * 4];
	wp_clean_test_environment();
	ain->version = 14;
	cn_gl_setup(); /* Existing CGL/Parts initialization; the SystemService loads, settings and window reset of this probe run after ready. */
	cw_window_dir();
	wp_host_start(14, 0);
	cw_window_write("{\"v14\":{\"scaling_type\":0}}");
	if (cw_failures) xc_env_fail("cannot write the probe's own settings file");
	wp_fill_rgb(rgb, 4, 4, 31, 127, 223);
	wp_fill_rgba(rgba, 4, 4, 211, 83, 19);
	wp_present_rgb_main(4, 4, rgb);
	wp_present_target(6, 6, 1, 1, 4, 4);
	if (!wp_present_control())
		xc_env_fail("CGL/default-shader 1:1 control did not draw");
	xc_ready();
	br_input_setup();
	input_auto_load(NULL);
	cw_window_reload();
	int scaling = -9;
	XC_CHECK(cw_get_window(1, &scaling) && scaling == 0, "loaded scaling was %d", scaling);
	XC_CHECK(cw_set_window(1, 1) && cw_set_window(1, 0), "scaling setter failed");
	XC_CHECK(cw_get_window(1, &scaling) && scaling == 0, "final scaling was %d", scaling);
	/* br_input_setup initializes logical dimensions; restore only fixture
	 * input data after it, without rerunning or reclassifying the control. */
	wp_present_rgb_main(4, 4, rgb);
	wp_present_target(6, 6, 1, 1, 4, 4);
	wp_frame_check("RGB main", wp_present_capture(), 31, 127, 223);
	wp_present_alt_rgba(4, 4, rgba); /* production gfx_set_view */
	wp_frame_check("alternate view", wp_present_capture(), 211, 83, 19);
	wp_present_end();
	wf_filter_oracle_after_ready();
	wa_partial_alpha_after_ready();
	wp_present_load_first_frame();
	wp_present_native_size();
	wp_host_stop();
	cw_window_rmdir();
}

/* xc_run forks the small coordinator, but rendering starts in a fresh exec.
 * The helper writes its ready marker to a separate inherited pipe once the
 * independent control draw succeeded; helper failures before that point are
 * environment failures, after that point are semantic failures. */
/* Pure protocol fault injection shares the exact spawn coordinator, requires
 * no GL/window, and is opt-in only; wp_present_protocol_helper lists its exits. */
static int wp_present_protocol_helper(const char *mode)
{
	if (!strcmp(mode, "pre-exit")) return XC_ENV_EXIT;
	if (!strcmp(mode, "pre-hang")) { for (;;) pause(); }
	xc_ready();
	if (!strcmp(mode, "ready-hang")) { for (;;) pause(); }
	if (!strcmp(mode, "ready-signal")) { raise(SIGTERM); return 1; }
	if (!strcmp(mode, "ready-fail")) return 1;
	if (!strcmp(mode, "ready-exit")) return 0;
	return 1;
}
static int wp_present_helper(void)
{
	const char *fd = getenv("WP_READY_FD");
	if (!fd) return XC_ENV_EXIT;
	xc_fd = atoi(fd);
	xc_is_ready = false;
	xc_failures = xc_checks = 0;
	alarm(55); /* Secondary bound if the coordinator is forcibly terminated. */
	const char *protocol = getenv("WP_PROTOCOL_SELFTEST");
	if (protocol) return wp_present_protocol_helper(protocol);
	wp_present_one_to_one();
	fflush(NULL);
	return xc_failures || !xc_checks ? 1 : 0;
}

/* Only the spawned PID is touched: no pgrep, process-name matching, or GUI.
 * All error/deadline paths kill and reap before classifying the case. */
static volatile sig_atomic_t wp_spawn_pid;
static void wp_spawn_interrupted(int sig)
{
	pid_t pid = (pid_t)wp_spawn_pid;
	if (pid > 0) {
		int saved = errno, status;
		kill(pid, SIGKILL);
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
		errno = saved;
	}
	_exit(128 + sig);
}
static void wp_cleanup_signals(sigset_t *set)
{
	sigemptyset(set);
	sigaddset(set, SIGALRM); sigaddset(set, SIGTERM);
	sigaddset(set, SIGINT); sigaddset(set, SIGPIPE);
}
static pid_t wp_reap_now(pid_t pid, int *status)
{
	sigset_t set, saved; wp_cleanup_signals(&set);
	if (sigprocmask(SIG_BLOCK, &set, &saved)) return -1;
	pid_t w;
	do { w = waitpid(pid, status, WNOHANG); } while (w < 0 && errno == EINTR);
	if (w == pid) wp_spawn_pid = 0; /* Never signal a PID after it is reaped. */
	int error = errno;
	sigprocmask(SIG_SETMASK, &saved, NULL); errno = error;
	return w;
}
static bool wp_kill_reap(pid_t pid, int *status)
{
	sigset_t set, saved; wp_cleanup_signals(&set);
	if (sigprocmask(SIG_BLOCK, &set, &saved)) return false;
	bool killed = kill(pid, SIGKILL) == 0 || errno == ESRCH;
	pid_t w = -1;
	if (killed) do { w = waitpid(pid, status, 0); } while (w < 0 && errno == EINTR);
	if (w == pid) wp_spawn_pid = 0;
	sigprocmask(SIG_SETMASK, &saved, NULL);
	return w == pid;
}
static int64_t wp_monotonic_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void wp_spawn_helper_mode(const char *mode)
{
	wp_clean_test_environment();
	char exe[PATH_MAX], real[PATH_MAX], fd_text[32];
	uint32_t len = sizeof exe;
	if (_NSGetExecutablePath(exe, &len) || !realpath(exe, real))
		xc_env_fail("cannot find probe executable");
	int fd[2];
	if (pipe(fd)) xc_env_fail("cannot create render readiness pipe");
	if (fcntl(fd[0], F_SETFL, O_NONBLOCK) < 0) {
		close(fd[0]); close(fd[1]); xc_env_fail("cannot watch readiness pipe");
	}
	/* The spawned helper must not inherit xc_run's writer: its readiness is
	 * forwarded live by this coordinator, never held until helper exit. */
	posix_spawn_file_actions_t actions;
	int err = posix_spawn_file_actions_init(&actions);
	if (err) { close(fd[0]); close(fd[1]); xc_env_fail("cannot set spawn actions"); }
	err = posix_spawn_file_actions_addclose(&actions, fd[0]);
	if (!err && xc_fd >= 0) err = posix_spawn_file_actions_addclose(&actions, xc_fd);
	if (err) { posix_spawn_file_actions_destroy(&actions); close(fd[0]); close(fd[1]); xc_env_fail("cannot close inherited pipes"); }
	struct sigaction action = {0}, old[4];
	const int signals[] = { SIGALRM, SIGTERM, SIGINT, SIGPIPE };
	action.sa_handler = wp_spawn_interrupted; wp_cleanup_signals(&action.sa_mask);
	for (int i = 0; i < 4; i++) {
		if (sigaction(signals[i], &action, &old[i])) xc_env_fail("cannot protect spawned helper");
	}
	snprintf(fd_text, sizeof fd_text, "%d", fd[1]);
	if (setenv("WP_READY_FD", fd_text, 1)) xc_env_fail("cannot set readiness fd");
	char *args[] = { real, ain->ain_path, (char *)mode, NULL };
	pid_t pid = 0;
	fflush(NULL);
	/* Block cleanup signals across spawn and PID publication. The helper is
	 * explicitly spawned with an empty signal mask, so it cannot inherit it. */
	sigset_t block, saved_mask, empty;
	sigemptyset(&block); sigemptyset(&empty);
	for (int i = 0; i < 4; i++) sigaddset(&block, signals[i]);
	posix_spawnattr_t attr;
	err = posix_spawnattr_init(&attr);
	bool attr_initialized = !err;
	if (!err) err = posix_spawnattr_setsigmask(&attr, &empty);
	if (!err) err = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
	if (!err && sigprocmask(SIG_BLOCK, &block, &saved_mask)) err = errno;
	if (!err) {
		err = posix_spawn(&pid, real, &actions, &attr, args, environ);
		if (!err) wp_spawn_pid = (sig_atomic_t)pid;
		sigprocmask(SIG_SETMASK, &saved_mask, NULL);
	}
	if (attr_initialized) posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&actions);
	unsetenv("WP_READY_FD"); close(fd[1]);
	if (err) { close(fd[0]); xc_env_fail("cannot spawn render helper"); }
	int64_t start = wp_monotonic_ms(), limit = 45000;
	const char *selftest = getenv("WP_PROTOCOL_SELFTEST");
	if (selftest) limit = 5000; /* Pure sleep self-check, well within outer alarm. */
	int status = 0; bool ready = false, reaped = false, eof = false, timed_out = false;
	const char *failure = NULL;
	for (;;) {
		char markers[16]; ssize_t n;
		do { n = read(fd[0], markers, sizeof markers); } while (n < 0 && errno == EINTR);
		if (n > 0) {
			for (ssize_t i = 0; i < n; i++) {
				if (markers[i] != 'r') { failure = "invalid helper readiness marker"; break; }
				if (!ready) { xc_ready(); ready = true; }
			}
		} else if (n == 0) eof = true;
		else if (errno != EAGAIN && errno != EWOULDBLOCK) failure = "cannot read helper readiness";
		pid_t w = wp_reap_now(pid, &status);
		if (w == pid) {
			reaped = true;
			/* One final nonblocking read catches ready written immediately
			 * before exit, even if the first read raced with that write. */
			do { n = read(fd[0], markers, sizeof markers); } while (n < 0 && errno == EINTR);
			for (ssize_t i = 0; i < n; i++) {
				if (markers[i] != 'r') failure = "invalid final readiness marker";
				else if (!ready) { xc_ready(); ready = true; }
			}
			break;
		}
		if (w < 0) { failure = "cannot reap helper"; break; }
		int64_t now = wp_monotonic_ms();
		if (start < 0 || now < 0) { failure = "cannot read monotonic clock"; break; }
		if (now - start >= limit) { timed_out = true; break; }
		if (failure) break;
		struct pollfd watch = { fd[0], POLLIN | POLLHUP, 0 };
		int timeout = (int)(limit - (now - start)); if (timeout > 100) timeout = 100;
		int polled;
		do { polled = poll(eof ? NULL : &watch, eof ? 0 : 1, timeout); } while (polled < 0 && errno == EINTR);
		if (polled < 0 || (!eof && (watch.revents & (POLLERR | POLLNVAL)))) { failure = "cannot poll helper"; break; }
	}
	if (!reaped) reaped = wp_kill_reap(pid, &status);
	wp_spawn_pid = 0;
	close(fd[0]);
	for (int i = 0; i < 4; i++) sigaction(signals[i], &old[i], NULL);
	printf("  helper pid=%d ready=%d reaped=%d timeout=%d status=%d\n", (int)pid, ready, reaped, timed_out, status);
	if (!ready) xc_env_fail(failure ? failure : timed_out ? "render helper control timed out" : "render helper failed before control");
	XC_CHECK(reaped && !failure && !timed_out && WIFEXITED(status) && WEXITSTATUS(status) == 0,
		 "render helper failed after control: %s%s, reaped=%d status=%d", failure ? failure : "",
		 timed_out ? " deadline" : "", reaped, status);
}
static void wp_present_spawn(void) { wp_spawn_helper_mode("window-present-helper"); }
#include "window_host_fixture.inc"
static int test_window_present(void)
{
	static const struct xc_case cases[] = { { "WP-PRESENT", wp_present_spawn }, { "WP-HOST-NOTICES", wp_host_spawn } };
	return xc_run("WINDOW-PRESENT", cases, 2, 60);
}
