/* Copyright (C) 2026 xsystem4 contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * Opt-in diagnostics (perf_trace.h). Everything here runs only while
 * XSYS4_STAGE2_PERF is on; it adds a few fields to video.c's 5 s line, one
 * STAGE2_SPLIT line per 5 s, and lines for rare events:
 *
 *  STAGE2_SLOW_CALL    a window call (SDL_SetWindowFullscreen) over 100 ms
 *  STAGE2_SLOW_HLL     a library call of the script over 200 ms
 *                      (library.function, no arguments)
 *  STAGE2_LONG_FRAME   a present more than 1 s after the previous one: the
 *                      frame's split, the files written in it, the script's
 *                      call stack (vm_stack_trace)
 *  STAGE2_MODE         read-message skipping turned on or off (with the 3
 *                      innermost script functions), and each press of the
 *                      keys that toggle skipping or auto mode (S, A, middle
 *                      button), since auto mode has no engine-side state
 *  STAGE2_MSG_SLOW     one sentence still being drawn letter by letter after
 *                      10 s: CMessageTextView@Draw the innermost of the
 *                      watched functions all along (see stack_watch; the
 *                      message view also waits for the click inside Draw)
 *  STAGE2_CLICK_WAIT   in a dialogue (the innermost wait is the one inside
 *                      the message view's Draw), waiting 60 s without any
 *                      input; or, in a dialogue or a menu, still waiting 3 s
 *                      after a left click, Enter, Down or a whole wheel
 *                      notch back (the inputs that go on in a dialogue; not
 *                      Space or the wheel forward) was taken (a menu's line
 *                      has no call stack)
 *  STAGE2_SNAP         each engine image in the rsm format (resume.c): the
 *                      call's time, the copy of the VM's state in it, its
 *                      pages, written in the call (way=sync, with the size)
 *                      or on the background thread (way=bg)
 *  STAGE2_SNAP_BG      an image written in the background, when it is
 *                      waited for: the thread's time, the size, ok
 *  STAGE2_SNAP_WAIT    a wait for that write that found it still going
 *  STAGE2_SNAP_PAGES   the pages of an image that was written: how many the
 *                      script can still get at (reach) and cannot (unreach),
 *                      how many of these no other one has (unreach_roots),
 *                      each kind as reach/unreach, the structs with the most
 *                      unreachable pages as number:pages, the count's time
 *                      (count_ms; not in main_ms or bg_ms)
 * Each of STAGE2_MSG_SLOW and STAGE2_CLICK_WAIT is printed once per wait, the dialogue's with the call
 * stack. Their times are the sum of the intervals between presents (the
 * frame clock), which is the wall clock at each present.
 *
 * The STAGE2_SPLIT line ends with the texts set through PE_SetText in the
 * window, by a script or by the engine (set_text), and how many of them a
 * state already showed, so that they were not laid out again (set_text_kept).
 *
 * SAVE_DELETE (save_delete_trace) is not part of it: printed always.
 */

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>

#include "system4.h"
#include "system4/ain.h"
#include "system4/savefile.h"

#include "perf_trace.h"
#include "vm.h"
#include "xsystem4.h"

int perf_trace_state = -1;

#define FRAME_SAMPLES 4096
#define FRAME_WRITES 8
#define LONG_FRAME_MS 1000
#define MESSAGE_DRAW_MS 10000
#define CLICK_WAIT_MS 60000
#define CLICK_NO_ADVANCE_MS 3000
#define SLOW_CALL_MS 100
#define SLOW_HLL_MS 200

static uint64_t frequency;

/* The frame being made, since the previous present. */
static struct {
	uint64_t draw, sleep, pump;
	uint64_t sleep_requested_ms;
	unsigned writes_total;
	struct {
		char name[48];
		uint64_t ticks;
	} writes[FRAME_WRITES];
} frame;

/* The current 5 s window. */
static struct {
	unsigned n;
	uint64_t script[FRAME_SAMPLES], pump[FRAME_SAMPLES], draw[FRAME_SAMPLES], sleep[FRAME_SAMPLES], swap[FRAME_SAMPLES];
	uint64_t sleep_requested_ms, oversleep_max;
	unsigned long_frames, writes, pumps;
	unsigned wheel_forward_events, wheel_back_events;
	double wheel_forward, wheel_back;
	unsigned lbutton, rbutton, mbutton, enter, ctrl, key_s, key_a, space, escape;
	unsigned focus_gained, focus_lost;
	unsigned read_pixels;
	uint64_t read_pixels_ticks;
	unsigned set_text, set_text_kept;
} win;

/* What the detectors follow between presents. clock: the frame clock (sum
 * of the intervals between presents), from 1 so that 0 means unset. */
static uint64_t clock_ticks = 1;
static int current_msg = -1;
static int fno_wait_click = -2, fno_draw_text = -2, fno_handler = -2;
static uint64_t draw_since, wait_since, last_input, advance_at;
static bool draw_reported, wait_reported, advance_reported;
static int read_skip = -1;
static double wheel_remainder; /* perf_trace_event: v14's wheel, in units of 120 */

void perf_trace_init(void)
{
	const char *value = getenv("XSYS4_STAGE2_PERF");
	frequency = SDL_GetPerformanceFrequency();
	perf_trace_state = value && *value && strcmp(value, "0") && frequency ? 1 : 0;
	memset(&frame, 0, sizeof frame);
	memset(&win, 0, sizeof win);
	clock_ticks = 1;
	current_msg = -1;
	draw_since = wait_since = last_input = advance_at = 0;
	draw_reported = wait_reported = advance_reported = false;
	read_skip = -1;
	wheel_remainder = 0;
}

uint64_t perf_trace_now(void)
{
	return SDL_GetPerformanceCounter();
}

static double ms(uint64_t ticks)
{
	return ticks * 1000.0 / frequency;
}

static uint64_t ms_ticks(uint64_t milliseconds)
{
	return milliseconds * frequency / 1000;
}

void perf_trace_draw(uint64_t ticks)
{
	if (perf_trace_on())
		frame.draw += ticks;
}

void perf_trace_sleep(uint32_t requested_ms, uint64_t ticks)
{
	if (!perf_trace_on())
		return;
	frame.sleep += ticks;
	frame.sleep_requested_ms += requested_ms;
	uint64_t requested = ms_ticks(requested_ms);
	if (ticks > requested && ticks - requested > win.oversleep_max)
		win.oversleep_max = ticks - requested;
}

void perf_trace_pump(uint64_t ticks)
{
	if (!perf_trace_on())
		return;
	frame.pump += ticks;
	win.pumps++;
}

void perf_trace_slow_call(const char *what, unsigned value, int result, uint64_t ticks)
{
	if (!perf_trace_on() || ticks <= ms_ticks(SLOW_CALL_MS))
		return;
	NOTICE("STAGE2_SLOW_CALL t_ms=%llu call=%s value=0x%x result=%d ms=%.1f",
			(unsigned long long)SDL_GetTicks64(), what, value, result, ms(ticks));
}

void perf_trace_hll(int lib, int fn, uint64_t ticks)
{
	if (!perf_trace_on() || ticks <= ms_ticks(SLOW_HLL_MS))
		return;
	char name[128] = "?";
	if (ain && lib >= 0 && lib < ain->nr_libraries) {
		struct ain_library *l = &ain->libraries[lib];
		int n = snprintf(name, sizeof name, "%s", l->name ? display_sjis0(l->name) : "?");
		if (n >= 0 && (size_t)n < sizeof name)
			snprintf(name + n, sizeof name - n, ".%s", fn >= 0 && fn < l->nr_functions && l->functions[fn].name
					? display_sjis0(l->functions[fn].name) : "?");
	}
	NOTICE("STAGE2_SLOW_HLL t_ms=%llu call=%s ms=%.1f msg=%d",
			(unsigned long long)SDL_GetTicks64(), name, ms(ticks), current_msg);
}

void perf_trace_read_pixels(uint64_t ticks)
{
	if (!perf_trace_on())
		return;
	win.read_pixels++;
	win.read_pixels_ticks += ticks;
}

void perf_trace_set_text(bool kept)
{
	if (!perf_trace_on())
		return;
	win.set_text++;
	if (kept)
		win.set_text_kept++;
}

void perf_trace_file_write(const char *path, uint64_t ticks)
{
	if (!perf_trace_on())
		return;
	/* Callers report a failed write's errno after this. */
	int saved_errno = errno;
	unsigned i = frame.writes_total++;
	win.writes++;
	if (i < FRAME_WRITES) {
		const char *base = path ? strrchr(path, '/') : NULL;
		snprintf(frame.writes[i].name, sizeof frame.writes[i].name, "%s",
				base ? base + 1 : path ? path : "?");
		frame.writes[i].ticks = ticks;
	}
	errno = saved_errno;
}

void perf_trace_snapshot(const char *file, bool background, uint64_t ticks, uint64_t conv_ticks, int pages,
		int heap, long long bytes, bool ok)
{
	if (!perf_trace_on())
		return;
	if (background)
		NOTICE("STAGE2_SNAP t_ms=%llu file=%s way=bg main_ms=%.1f conv_ms=%.1f pages=%d heap=%d",
				(unsigned long long)SDL_GetTicks64(), file, ms(ticks), ms(conv_ticks), pages, heap);
	else
		NOTICE("STAGE2_SNAP t_ms=%llu file=%s way=sync main_ms=%.1f conv_ms=%.1f pages=%d heap=%d out=%lld ok=%d",
				(unsigned long long)SDL_GetTicks64(), file, ms(ticks), ms(conv_ticks), pages, heap, bytes, ok);
}

void perf_trace_snapshot_done(const char *file, uint64_t ticks, long long bytes, bool ok)
{
	if (!perf_trace_on())
		return;
	NOTICE("STAGE2_SNAP_BG t_ms=%llu file=%s bg_ms=%.1f out=%lld ok=%d", (unsigned long long)SDL_GetTicks64(),
			file, ms(ticks), bytes, ok);
}

void perf_trace_snapshot_wait(const char *at, const char *file, uint64_t ticks)
{
	if (!perf_trace_on())
		return;
	NOTICE("STAGE2_SNAP_WAIT t_ms=%llu at=%s file=%s waited_ms=%.1f", (unsigned long long)SDL_GetTicks64(), at,
			file, ms(ticks));
}

void perf_trace_snapshot_pages(const char *file, const struct image_page_count *count)
{
	static const char *const names[IMAGE_PAGE_KINDS] = {
		[RSAVE_GLOBALS] = "globals", [RSAVE_LOCALS] = "locals", [RSAVE_STRING] = "string",
		[RSAVE_ARRAY] = "array", [RSAVE_STRUCT] = "struct", [RSAVE_DELEGATE] = "delegate",
	};
	if (!perf_trace_on() || !count->done)
		return;
	char kinds[256] = "", top[256] = "";
	size_t n = 0;
	for (int i = 0; i < IMAGE_PAGE_KINDS; i++) {
		n += snprintf(kinds + n, sizeof kinds - n, " %s=%d/%d", names[i], count->kind[i].reachable,
				count->kind[i].unreachable);
	}
	n = 0;
	for (int i = 0; i < IMAGE_PAGE_TOP && count->top[i].pages > 0; i++) {
		n += snprintf(top + n, sizeof top - n, "%s%d:%d", i ? "," : "", count->top[i].no,
				count->top[i].pages);
	}
	NOTICE("STAGE2_SNAP_PAGES t_ms=%llu file=%s count_ms=%.1f pages=%d reach=%d unreach=%d unreach_roots=%d%s top=%s",
			(unsigned long long)SDL_GetTicks64(), file, ms(count->ticks), count->pages,
			count->pages - count->unreachable, count->unreachable, count->unreachable_roots, kinds,
			top[0] ? top : "none");
}

void perf_trace_resume_prune(int pages, int dropped, uint64_t ticks)
{
	if (!perf_trace_on())
		return;
	NOTICE("STAGE2_RESUME_PRUNE t_ms=%llu pages=%d kept=%d dropped=%d us=%.0f", (unsigned long long)SDL_GetTicks64(),
			pages, pages - dropped, dropped, ms(ticks) * 1000);
}

static void mode_key(const char *key)
{
	NOTICE("STAGE2_MODE t_ms=%llu key=%s msg=%d", (unsigned long long)SDL_GetTicks64(), key, current_msg);
}

/* The wheel as input.c's wheel_event reads it (v14: the precise value when
 * there is one, turned around for SDL_MOUSEWHEEL_FLIPPED; earlier versions:
 * y as given): notches forward (> 0) or back (< 0). */
static double wheel_notches(const SDL_MouseWheelEvent *w)
{
	if (!ain || ain->version < 14)
		return w->y;
	double notches = w->y;
#if SDL_VERSION_ATLEAST(2, 0, 18)
	if (w->preciseY != 0 || w->y == 0)
		notches = w->preciseY;
#endif
	if (w->direction == SDL_MOUSEWHEEL_FLIPPED)
		notches = -notches;
	return notches;
}

void perf_trace_event(const SDL_Event *e)
{
	if (!perf_trace_on())
		return;
	switch (e->type) {
	case SDL_MOUSEBUTTONDOWN:
		last_input = clock_ticks;
		if (e->button.button == SDL_BUTTON_LEFT) {
			win.lbutton++;
			if (wait_since && !advance_at)
				advance_at = last_input;
		} else if (e->button.button == SDL_BUTTON_RIGHT) {
			win.rbutton++;
		} else if (e->button.button == SDL_BUTTON_MIDDLE) {
			win.mbutton++;
			mode_key("middle");
		}
		break;
	case SDL_MOUSEWHEEL: {
		double notches = wheel_notches(&e->wheel);
		if (!isfinite(notches) || notches == 0) /* input.c ignores it as well */
			break;
		last_input = clock_ticks;
		if (notches > 0) {
			win.wheel_forward_events++;
			win.wheel_forward += notches;
		} else {
			win.wheel_back_events++;
			win.wheel_back -= notches;
		}
		/* A whole notch back goes on in a dialogue, as a left click does.
		 * v14 counts whole notches as input.c's wheel_add_notches does
		 * (units of 120 with the remainder kept); earlier versions take
		 * the direction of each event. */
		bool back = notches < 0;
		if (ain && ain->version >= 14) {
			double delta = wheel_remainder + notches * 120.0;
			back = trunc(delta / 120.0) < 0;
			wheel_remainder = fmod(delta, 120.0);
		}
		if (back && wait_since && !advance_at)
			advance_at = last_input;
		break;
	}
	case SDL_KEYDOWN:
		if (e->key.repeat)
			break;
		last_input = clock_ticks;
		switch (e->key.keysym.scancode) {
		case SDL_SCANCODE_RETURN:
		case SDL_SCANCODE_KP_ENTER:
			win.enter++;
			if (wait_since && !advance_at)
				advance_at = last_input;
			break;
		case SDL_SCANCODE_DOWN:
			if (wait_since && !advance_at)
				advance_at = last_input;
			break;
		case SDL_SCANCODE_LCTRL:
		case SDL_SCANCODE_RCTRL:
			win.ctrl++;
			break;
		case SDL_SCANCODE_S:
			win.key_s++;
			mode_key("S");
			break;
		case SDL_SCANCODE_A:
			win.key_a++;
			mode_key("A");
			break;
		case SDL_SCANCODE_SPACE:
			win.space++;
			break;
		case SDL_SCANCODE_ESCAPE:
			win.escape++;
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
}

void perf_trace_focus(bool gained)
{
	if (!perf_trace_on())
		return;
	if (gained)
		win.focus_gained++;
	else
		win.focus_lost++;
}

void perf_trace_message(int msg)
{
	if (perf_trace_on())
		current_msg = msg;
}

static void print_top_functions(const char *what, int n)
{
	int fnos[3];
	int count = vm_call_stack_fnos(fnos, n < 3 ? n : 3);
	for (int i = 0; i < count; i++) {
		if (fnos[i] >= 0 && fnos[i] < ain->nr_functions)
			NOTICE("%s  in %s", what, display_sjis0(ain->functions[fnos[i]].name));
	}
}

void perf_trace_read_skip(bool on)
{
	if (!perf_trace_on() || read_skip == (int)on)
		return;
	/* The first value only sets the baseline (the game sets it each frame). */
	if (read_skip >= 0) {
		NOTICE("STAGE2_MODE t_ms=%llu read_skip=%d msg=%d", (unsigned long long)SDL_GetTicks64(), on, current_msg);
		print_top_functions("STAGE2_MODE", 3);
	}
	read_skip = on;
}

static int find_function(const char *name)
{
	if (!ain)
		return -1;
	for (int i = 0; i < ain->nr_functions; i++) {
		if (ain->functions[i].name && !strcmp(ain->functions[i].name, name))
			return i;
	}
	return -1;
}

/* What the script does now, from the innermost of the watched functions on
 * its call stack. A wait for a click runs the clicked part's handler inside
 * it (UpdateMessage): a menu opened from a dialogue runs inside the
 * dialogue's wait, with a wait of its own or none (a page of its own). So
 * only the innermost counts. waiting: the innermost is a wait for a click
 * (not a handler run from one); dialogue: that wait is the message view's,
 * Draw is the next one out. drawing: the innermost is Draw (its letters,
 * before its wait). */
static void stack_watch(bool *waiting, bool *dialogue, bool *drawing)
{
	if (fno_wait_click == -2) {
		fno_wait_click = find_function("parts::detail::WaitForClick");
		fno_draw_text = find_function("message::detail::CMessageTextView@Draw");
		fno_handler = find_function("parts::detail::UpdateMessage");
	}
	*waiting = *dialogue = *drawing = false;
	if (fno_wait_click < 0 && fno_draw_text < 0)
		return;
	int fnos[64], seen[2], found = 0;
	int n = vm_call_stack_fnos(fnos, 64);
	for (int i = 0; i < n && found < 2; i++) {
		if (fnos[i] == fno_wait_click || fnos[i] == fno_draw_text || (fno_handler >= 0 && fnos[i] == fno_handler))
			seen[found++] = fnos[i];
	}
	if (!found)
		return;
	*drawing = seen[0] == fno_draw_text;
	*waiting = seen[0] == fno_wait_click;
	*dialogue = *waiting && found == 2 && seen[1] == fno_draw_text;
}

static void detectors(uint64_t now)
{
	bool waiting, dialogue, drawing_letters;
	stack_watch(&waiting, &dialogue, &drawing_letters);

	if (!drawing_letters) {
		draw_since = 0;
		draw_reported = false;
	} else if (!draw_since) {
		draw_since = now;
	} else if (!draw_reported && now - draw_since > ms_ticks(MESSAGE_DRAW_MS)) {
		draw_reported = true;
		NOTICE("STAGE2_MSG_SLOW t_ms=%llu msg=%d drawing_ms=%.0f read_skip=%d",
				(unsigned long long)SDL_GetTicks64(), current_msg, ms(now - draw_since), read_skip);
		vm_stack_trace();
	}

	if (!waiting) {
		wait_since = advance_at = 0;
		wait_reported = advance_reported = false;
		return;
	}
	if (!wait_since) {
		wait_since = now;
		advance_at = 0;
		return;
	}
	uint64_t quiet_from = last_input > wait_since ? last_input : wait_since;
	if (!wait_reported && dialogue && now - quiet_from > ms_ticks(CLICK_WAIT_MS)) {
		wait_reported = true;
		NOTICE("STAGE2_CLICK_WAIT t_ms=%llu msg=%d waiting_ms=%.0f no_input_ms=%.0f",
				(unsigned long long)SDL_GetTicks64(), current_msg, ms(now - wait_since), ms(now - quiet_from));
		vm_stack_trace();
	}
	if (!advance_reported && advance_at && now - advance_at > ms_ticks(CLICK_NO_ADVANCE_MS)) {
		advance_reported = true;
		NOTICE("STAGE2_CLICK_WAIT t_ms=%llu msg=%d still_waiting_ms=%.0f after_click read_skip=%d in=%s",
				(unsigned long long)SDL_GetTicks64(), current_msg, ms(now - advance_at), read_skip,
				dialogue ? "dialogue" : "menu");
		if (dialogue)
			vm_stack_trace();
	}
}

void perf_trace_presented(uint64_t interval, uint64_t swap)
{
	if (!perf_trace_on())
		return;
	clock_ticks += interval;
	uint64_t accounted = frame.draw + frame.sleep + frame.pump + swap;
	uint64_t script = interval > accounted ? interval - accounted : 0;
	if (win.n < FRAME_SAMPLES) {
		win.script[win.n] = script;
		win.pump[win.n] = frame.pump;
		win.draw[win.n] = frame.draw;
		win.sleep[win.n] = frame.sleep;
		win.swap[win.n] = swap;
		win.n++;
	}
	win.sleep_requested_ms += frame.sleep_requested_ms;
	if (interval > ms_ticks(LONG_FRAME_MS)) {
		win.long_frames++;
		NOTICE("STAGE2_LONG_FRAME t_ms=%llu interval_ms=%.1f script_ms=%.1f pump_ms=%.1f draw_ms=%.1f sleep_ms=%.1f swap_ms=%.1f writes=%u msg=%d read_skip=%d",
				(unsigned long long)SDL_GetTicks64(), ms(interval), ms(script), ms(frame.pump), ms(frame.draw),
				ms(frame.sleep), ms(swap), frame.writes_total, current_msg, read_skip);
		for (unsigned i = 0; i < frame.writes_total && i < FRAME_WRITES; i++)
			NOTICE("STAGE2_LONG_FRAME  write %s ms=%.1f", frame.writes[i].name, ms(frame.writes[i].ticks));
		vm_stack_trace();
	}
	memset(&frame, 0, sizeof frame);
	detectors(clock_ticks);
}

int perf_trace_window_fields(char *buf, size_t size)
{
	if (!size)
		return 0;
	buf[0] = '\0';
	if (!perf_trace_on())
		return 0;
	bool waiting, dialogue, drawing;
	stack_watch(&waiting, &dialogue, &drawing);
	int n = snprintf(buf, size,
			" wheel_fwd=%u/%.2f wheel_back=%u/%.2f lbutton=%u rbutton=%u mbutton=%u enter=%u ctrl=%u"
			" key_s=%u key_a=%u space=%u esc=%u focus=+%u/-%u wait_click=%d drawing_text=%d read_skip=%d msg=%d"
			" read_pixels=%u read_pixels_ms=%.1f",
			win.wheel_forward_events, win.wheel_forward, win.wheel_back_events, win.wheel_back,
			win.lbutton, win.rbutton, win.mbutton, win.enter, win.ctrl, win.key_s, win.key_a,
			win.space, win.escape, win.focus_gained, win.focus_lost, waiting, drawing, read_skip,
			current_msg, win.read_pixels, ms(win.read_pixels_ticks));
	return n < 0 ? 0 : n;
}

static int compare_ticks(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

/* "avg/p95/max" in ms of one part; sorts the samples. */
static void part(char *out, size_t size, uint64_t *v, unsigned n)
{
	if (!n) {
		snprintf(out, size, "0/0/0");
		return;
	}
	uint64_t total = 0;
	for (unsigned i = 0; i < n; i++)
		total += v[i];
	qsort(v, n, sizeof *v, compare_ticks);
	unsigned p95 = (n * 95 + 99) / 100 - 1;
	snprintf(out, size, "%.2f/%.2f/%.2f", ms(total) / n, ms(v[p95]), ms(v[n - 1]));
}

void perf_trace_window_end(bool occluded, bool transition)
{
	if (!perf_trace_on())
		return;
	char script[64], pump[64], draw[64], slept[64], swap[64];
	unsigned n = win.n;
	part(script, sizeof script, win.script, n);
	part(pump, sizeof pump, win.pump, n);
	part(draw, sizeof draw, win.draw, n);
	part(slept, sizeof slept, win.sleep, n);
	part(swap, sizeof swap, win.swap, n);
	NOTICE("STAGE2_SPLIT t_ms=%llu frames=%u script_ms=%s pump_ms=%s draw_ms=%s sleep_ms=%s sleep_asked_avg_ms=%.2f oversleep_max_ms=%.2f swap_ms=%s long=%u writes=%u pumps=%u occluded=%d transition=%d set_text=%u set_text_kept=%u",
			(unsigned long long)SDL_GetTicks64(), n, script, pump, draw, slept,
			n ? (double)win.sleep_requested_ms / n : 0.0, ms(win.oversleep_max), swap,
			win.long_frames, win.writes, win.pumps, occluded, transition, win.set_text, win.set_text_kept);
	memset(&win, 0, sizeof win);
}

void save_delete_trace(const char *via, const char *path, bool ok)
{
	int saved_errno = errno;
	/* The game deletes files that may not be there (it tidies the save
	 * folder at start): nothing was deleted, nothing to report. */
	if (!ok && saved_errno == ENOENT)
		return;
	const char *base = path ? strrchr(path, '/') : NULL;
	char stack[256] = "";
	size_t used = 0;
	int fnos[3];
	int count = ain ? vm_call_stack_fnos(fnos, 3) : 0;
	for (int i = 0; i < count && used < sizeof stack; i++) {
		if (fnos[i] < 0 || fnos[i] >= ain->nr_functions || !ain->functions[fnos[i]].name)
			continue;
		int n = snprintf(stack + used, sizeof stack - used, "%s%s", used ? " < " : "",
				display_sjis0(ain->functions[fnos[i]].name));
		if (n < 0)
			break;
		used += (size_t)n;
	}
	NOTICE("SAVE_DELETE via=%s file=%s ok=%d stack=%s", via, base ? base + 1 : path ? path : "?", ok,
			stack[0] ? stack : "-");
	errno = saved_errno;
}
