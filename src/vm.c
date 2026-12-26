/* Copyright (C) 2019 Nunuhara Cabbage <nunuhara@haniwa.technology>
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

#define VM_PRIVATE

#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <math.h>
#include <setjmp.h>
#include <assert.h>
#include <signal.h>
#include <execinfo.h>
#include <pthread.h>
#include <SDL.h> // for system.MsgBox

#include "system4.h"
#include "system4/ain.h"
#include "system4/instructions.h"
#include "system4/file.h"
#include "system4/little_endian.h"
#include "system4/string.h"
#include "system4/utfsjis.h"

#include "debugger.h"
#include "frame_pacing.h"
#include "gfx/gfx.h"
#include "gfx/font.h"
#include "input.h"
#include "parts.h"
#include "perf_trace.h"
#include "savedata.h"
#include "serialize_struct.h"
#include "vm.h"
#include "vm/heap.h"
#include "vm/page.h"
#include "scene.h"
#include "sprite.h"
#include "xsystem4.h"

/* free_deferred_strings() lived in the fork's libsys4 (submodule pin 7f8d5298,
 * now GC'd/unrecoverable). That build deferred string frees during the alloc
 * phase and flushed them here. The current libsys4 (d9f4a138) frees strings
 * immediately and downgrades double-free to a warning, so there is nothing to
 * defer or flush — a no-op preserves the original observable behavior. */
static void free_deferred_strings(void) {}

static inline int32_t lint_clamp(int64_t n)
{
	if (n < 0)
		return 0;
	if (n > INT32_MAX)
		return INT32_MAX;
	return (int32_t)n;
}

#define INITIAL_STACK_SIZE 4096

// When the IP is set to VM_RETURN, the VM halts
#define VM_RETURN 0xFFFFFFFF

static unsigned long long insn_count = 0;

// ---- v14 message system (MSG + R/A fallback when delegates empty) ----
// In v14, MSG opcode has no MSGF callback. The game expects delegates in
// global[103]/[104] to handle R (render line) / A (advance/wait for click).
// If those delegates are never registered (the AFL init chain is broken),
// we implement the display + wait at the engine level.
static int vm_msg_idx = -1;              // last MSG index
static struct string *vm_msg_text = NULL; // last MSG text (borrowed ref, do not free)
// Accumulated lines for the current page (R adds lines, A displays + waits)
#define VM_MSG_MAX_LINES 8
static char *vm_msg_lines[VM_MSG_MAX_LINES];
static int vm_msg_line_count = 0;
// Function numbers resolved at init
static int vm_msg_fn_R = -1;   // "R"
static int vm_msg_fn_A = -1;   // "A"

static void vm_msg_init(void)
{
	vm_msg_fn_R = ain_get_function(ain, "R");
	vm_msg_fn_A = ain_get_function(ain, "A");
	if (vm_msg_fn_R >= 0 && vm_msg_fn_A >= 0)
		NOTICE("v14 MSG fallback enabled (R=%d A=%d)", vm_msg_fn_R, vm_msg_fn_A);
}

// Check if delegate in global[slot] is empty
static bool vm_msg_delegate_empty(int slot)
{
	int dg = heap[global_page_slot].page->values[slot].i;
	if (dg <= 0 || (size_t)dg >= heap_size)
		return true;
	if (!heap[dg].page || heap[dg].page->nr_vars == 0)
		return true;
	return false;
}

// Draw dialogue overlay: semi-transparent box with text lines
static void vm_msg_draw_overlay(void)
{
	if (vm_msg_line_count <= 0)
		return;
	Texture *surface = gfx_main_surface();
	if (!surface)
		return;

	// Draw semi-transparent black box at bottom (matching game's style)
	int box_h = 160;
	int box_y = 720 - box_h;
	gfx_fill_with_alpha(surface, 0, box_y, 1280, box_h, 0, 0, 0, 180);

	// Render text lines
	struct text_style ts = {
		.face = FONT_GOTHIC,
		.size = 24,
		.bold_width = 0,
		.weight = FW_NORMAL,
		.color = { .r = 255, .g = 255, .b = 255, .a = 255 },
		.edge_color = { .r = 0, .g = 0, .b = 0, .a = 255 },
		.scale_x = 1.0f,
		.space_scale_x = 1.0f,
		.font_spacing = 0,
		.font_size = NULL,
	};
	text_style_set_edge_width(&ts, 1.5f);

	int y = box_y + 16;
	for (int i = 0; i < vm_msg_line_count; i++) {
		if (vm_msg_lines[i]) {
			gfx_render_text(surface, 40, y, vm_msg_lines[i], &ts, true);
		}
		y += 32;
	}
}

// Wait for left click or enter key, drawing overlay each frame
static void vm_msg_wait_click(void)
{
	key_clear_flag(false);

	uint32_t start = SDL_GetTicks();
	while (!key_is_down(VK_LBUTTON) && !key_is_down(VK_RETURN)) {
		handle_events();
		vm_msg_draw_overlay();
		gfx_swap();
		SDL_Delay(16);
		// Auto-advance after 500ms when msgskip is active (ctrl held)
		// or after a longer timeout for automated testing
		if (key_is_down(VK_CONTROL) && SDL_GetTicks() - start > 50)
			break;
	}
	// Wait for release
	while (key_is_down(VK_LBUTTON) || key_is_down(VK_RETURN)) {
		handle_events();
		SDL_Delay(8);
	}
}

static bool vm_msg_a_was_called = false;

// R handler: accumulate a line from the last MSG
static void vm_msg_handle_R(void)
{
	if (!vm_msg_text || vm_msg_text->size <= 0)
		return;
	// If A was previously called, this R starts a new page — clear old lines
	if (vm_msg_a_was_called) {
		for (int i = 0; i < vm_msg_line_count; i++) {
			free(vm_msg_lines[i]);
			vm_msg_lines[i] = NULL;
		}
		vm_msg_line_count = 0;
		vm_msg_a_was_called = false;
	}
	if (vm_msg_line_count < VM_MSG_MAX_LINES) {
		vm_msg_lines[vm_msg_line_count] = strdup(vm_msg_text->text);
		vm_msg_line_count++;
	}
	vm_msg_text = NULL;
	vm_msg_idx = -1;
}

// A handler (full): display accumulated lines, wait for click, then clear
static void vm_msg_handle_A(void)
{
	// Add the last line (MSG before A)
	if (vm_msg_text && vm_msg_text->size > 0 && vm_msg_line_count < VM_MSG_MAX_LINES) {
		vm_msg_lines[vm_msg_line_count] = strdup(vm_msg_text->text);
		vm_msg_line_count++;
	}
	vm_msg_text = NULL;
	vm_msg_idx = -1;

	if (vm_msg_line_count > 0) {
		vm_msg_wait_click();
		// Clear lines
		for (int i = 0; i < vm_msg_line_count; i++) {
			free(vm_msg_lines[i]);
			vm_msg_lines[i] = NULL;
		}
		vm_msg_line_count = 0;
	}
}

// A handler (overlay only): accumulate last line, don't wait
// (game's own WaitForClick handles the wait)
static void vm_msg_handle_A_overlay(void)
{
	if (vm_msg_text && vm_msg_text->size > 0 && vm_msg_line_count < VM_MSG_MAX_LINES) {
		vm_msg_lines[vm_msg_line_count] = strdup(vm_msg_text->text);
		vm_msg_line_count++;
	}
	vm_msg_text = NULL;
	vm_msg_idx = -1;
	vm_msg_a_was_called = true;
	// Lines will be drawn by vm_msg_draw_overlay() during gfx_swap
	// and cleared when the next R starts a new page
}

// Called from gfx_swap to render the text overlay
void vm_msg_render_overlay(void)
{
	vm_msg_draw_overlay();
}
// ---- end v14 message system ----

// v14 vtable dispatch: maps funcno → vtable index for virtual method resolution.
// Built at AIN load time; used by CALLMETHOD to resolve overrides.
// v14 vtable dispatch removed — bytecode handles it (see notes/language-update.md)

// Per-function flags, precomputed at init to avoid strstr in hot paths.
#define FUNC_FLAG_LAMBDA     0x01  // name contains "<lambda"
#define FUNC_FLAG_CDEBUG     0x02  // name contains "CDebug"
#define FUNC_FLAG_CASTIMER_MGR  0x04  // CASTimerManager methods
#define FUNC_FLAG_CASTIMER_INST 0x08  // CASTimer@Get, CASTimer@Reset, CASTimer@GetScaled
#define FUNC_FLAG_SKIP_TITLE    0x10  // RunResult<SceneTitle or Run<SceneLogo>
static uint8_t *func_flags = NULL;

#define STRUCT_FLAG_CDEBUG      0x01
#define STRUCT_FLAG_MEMBER_CTOR 0x02  // has member structs with no-arg constructors
static uint8_t *struct_flags = NULL;

static void init_func_flags(void)
{
	// They depend on the program alone: a restart keeps them.
	if (func_flags)
		return;
	func_flags = xcalloc(ain->nr_functions, sizeof(uint8_t));
	for (int i = 0; i < ain->nr_functions; i++) {
		const char *name = ain->functions[i].name;
		if (!name) continue;
		if (ain->functions[i].is_lambda || strstr(name, "<lambda"))
			func_flags[i] |= FUNC_FLAG_LAMBDA;
		if (strstr(name, "CDebug"))
			func_flags[i] |= FUNC_FLAG_CDEBUG;
		// Only intercept CASTimerManager/CASTimer, NOT RCASTimerManager/RCASTimer.
		// RCASTimer uses bytecode delegates for time accumulation and must run
		// through the VM. Intercepting it breaks Motion system timers.
		if (strstr(name, "CASTimerManager") && !strstr(name, "RCASTimerManager"))
			func_flags[i] |= FUNC_FLAG_CASTIMER_MGR;
		else if ((strstr(name, "CASTimer@Get") || strstr(name, "CASTimer@Reset")
				|| strstr(name, "CASTimer@GetScaled"))
				&& !strstr(name, "RCASTimer"))
			func_flags[i] |= FUNC_FLAG_CASTIMER_INST;
		if (strstr(name, "RunResult<SceneTitle") || strstr(name, "Run<SceneLogo>"))
			func_flags[i] |= FUNC_FLAG_SKIP_TITLE;
	}
	struct_flags = xcalloc(ain->nr_structures, sizeof(uint8_t));
	for (int i = 0; i < ain->nr_structures; i++) {
		if (ain->structures[i].name && strstr(ain->structures[i].name, "CDebug"))
			struct_flags[i] |= STRUCT_FLAG_CDEBUG;
		// Check if any member struct needs singleton registration via its ctor.
		// Only flag structs whose member has a timer-like ctor (RCASTimer,
		// VariableTimer) that registers with a singleton manager.
		if (ain->version >= 14) {
			for (int m = 0; m < ain->structures[i].nr_members; m++) {
				if (ain->structures[i].members[m].type.data == AIN_STRUCT) {
					int ms = ain->structures[i].members[m].type.struc;
					if (ms >= 0 && ms < ain->nr_structures
					    && ain->structures[ms].constructor > 0
					    && ain->structures[ms].constructor < ain->nr_functions
					    && ain->functions[ain->structures[ms].constructor].nr_args == 0
					    && ain->structures[ms].name
					    && (strstr(ain->structures[ms].name, "RCASTimer")
					        || strstr(ain->structures[ms].name, "VariableTimer"))) {
						struct_flags[i] |= STRUCT_FLAG_MEMBER_CTOR;
						break;
					}
				}
			}
		}
	}
}

// Native CASTimer: intercept broken CASTimer method_call skips with real timers.
// CASTimerManager's struct page gets corrupted (LOCAL_PAGE instead of STRUCT_PAGE)
// during v14 init, causing all timer calls to be skipped and return 0.
#define CAS_TIMER_MAX 2048
static struct {
	struct timespec epoch;
	bool active;
} cas_timers[CAS_TIMER_MAX];
static int cas_next_handle = 1;
static int cas_timer_rate = 1;  // Time scale factor (integer; ITOF'd by script)

static bool native_cas_timer_intercept(int fno, int struct_page, union vm_value *ret)
{
	const char *fname = ain->functions[fno].name;
	if (!(func_flags[fno] & (FUNC_FLAG_CASTIMER_MGR | FUNC_FLAG_CASTIMER_INST)))
		return false;
	// CASTimerManager methods
	if (strstr(fname, "CASTimerManager")) {
		if (strstr(fname, "CreateHandle")) {
			int h = cas_next_handle++;
			if (h > 0 && h < CAS_TIMER_MAX) {
				clock_gettime(CLOCK_MONOTONIC, &cas_timers[h].epoch);
				cas_timers[h].active = true;
			}
			ret->i = h;
			return true;
		}
		if (strstr(fname, "GetObject")) {
			// Read handle from first argument in local page
			int pg_slot = call_stack[call_stack_ptr-1].page_slot;
			int handle = 1;
			if (pg_slot > 0 && heap_index_valid(pg_slot) && heap[pg_slot].page
				&& heap[pg_slot].page->nr_vars > 0) {
				handle = heap[pg_slot].page->values[0].i;
			}
			// Return negative handle as fake struct_page identifier
			ret->i = -(handle > 0 ? handle : 1);
			return true;
		}
		if (strstr(fname, "Rate::get")) {
			ret->i = cas_timer_rate;
			return true;
		}
		if (strstr(fname, "Rate::set")) {
			// Read new rate from first argument in local page
			int pg_slot = call_stack[call_stack_ptr-1].page_slot;
			if (pg_slot > 0 && heap_index_valid(pg_slot) && heap[pg_slot].page
				&& heap[pg_slot].page->nr_vars > 0) {
				cas_timer_rate = heap[pg_slot].page->values[0].i;
			}
			ret->i = 0;
			return true;
		}
		// Other Manager methods: default return
		ret->i = 0;
		return true;
	}

	// CASTimer / CASTimerImp instance methods.
	// Negative struct_page = handle from CASTimerManager::GetObject (direct index).
	// Positive struct_page = heap page of embedded CASTimer struct (unique per instance).
	// Use abs(struct_page) % CAS_TIMER_MAX to give each instance a distinct slot.
	// Slot 0 is reserved as a safe fallback; handles start at 1.
	int timer_id = abs(struct_page) % CAS_TIMER_MAX;
	if (timer_id <= 0) timer_id = 1;

	if (!cas_timers[timer_id].active) {
		clock_gettime(CLOCK_MONOTONIC, &cas_timers[timer_id].epoch);
		cas_timers[timer_id].active = true;
	}

	if (strstr(fname, "@Get") && !strstr(fname, "GetScaled") && !strstr(fname, "GetObject")) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		int elapsed = (int)((now.tv_sec - cas_timers[timer_id].epoch.tv_sec) * 1000
			+ (now.tv_nsec - cas_timers[timer_id].epoch.tv_nsec) / 1000000);
		if (elapsed < 0) elapsed = 0;
		ret->i = elapsed;
		return true;
	}
	if (strstr(fname, "GetScaled")) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		int elapsed = (int)((now.tv_sec - cas_timers[timer_id].epoch.tv_sec) * 1000
			+ (now.tv_nsec - cas_timers[timer_id].epoch.tv_nsec) / 1000000);
		if (elapsed < 0) elapsed = 0;
		ret->i = elapsed;
		return true;
	}
	if (strstr(fname, "@Reset")) {
		clock_gettime(CLOCK_MONOTONIC, &cas_timers[timer_id].epoch);
		ret->i = 0;
		return true;
	}

	// Constructor: reset the slot's epoch. Timer slots are keyed by
	// abs(struct_page) % CAS_TIMER_MAX, so a freshly constructed timer
	// that hashes onto a slot used earlier (e.g. by SceneLogo) inherited
	// the old epoch and reported tens of seconds already elapsed —
	// TimerCallback fired immediately, called EndWaitForClick, and every
	// dialogue key-wait self-advanced (heap-layout dependent, which is
	// why runs alternated between waiting and fast-forwarding).
	if (strstr(fname, "@0") || strstr(fname, "@1") || strstr(fname, "@2")) {
		clock_gettime(CLOCK_MONOTONIC, &cas_timers[timer_id].epoch);
		cas_timers[timer_id].active = true;
	}
	ret->i = 0;
	return true;
}

// vm_call timeout: when >0, vm_execute will bail out if insn_count exceeds this
static unsigned long long vm_call_insn_limit = 0;

/*
 * NOTE: The current implementation is a simple bytecode interpreter.
 *       System40.exe uses a JIT compiler, and we should too.
 */

// The stack
union vm_value *stack = NULL; // the stack
int32_t stack_ptr = 0;        // pointer to the top of the stack
static size_t stack_size;     // current size of the stack

// Stack of function call frames (v14 games use deeper call chains)
struct function_call call_stack[4096];
int32_t call_stack_ptr = 0;
// Number of VM_RETURN frames on the call stack (excluding frame 0).
// Used to quickly check if we're inside a vm_call without scanning.
static int vm_call_depth = 0;

struct ain *ain;

// Accessors for page.c debug checks (avoids incomplete type)
size_t instr_ptr = 0;

bool vm_reset_once = false;
// Set by system.Reset; the CALLHLL handler takes the restart.
bool vm_reset_pending = false;
// Set by system.Exit; the CALLHLL handler ends the program.
bool vm_exit_pending = false;
bool vm_in_alloc_phase = false;

/* Optional, bounded call tracing for the stage-2 dialogue investigation. */
#define STAGE2_TRACE_TARGETS 32
static bool stage2_trace_initialized;
static bool stage2_trace_enabled;
static int stage2_trace_watch_fno = -1;
static unsigned stage2_trace_watch_hits;
static unsigned stage2_trace_after_ms;
static int stage2_trace_from_msg = -1;
static int stage2_trace_last_msg = -1;
static bool stage2_trace_msg_ready = true;
static unsigned stage2_trace_per_fno = 8;
static int stage2_trace_fnos[STAGE2_TRACE_TARGETS] = {
	9196, 9197, 27031, 27033, 27034, 36081, 36084, 36085,
	36086, 27001, 27005, 27038, 27253, 27257, 27258
};
static unsigned stage2_trace_nr_fnos = 15;
static unsigned stage2_trace_hits[STAGE2_TRACE_TARGETS];
static int stage2_trace_busy_global = -1;
static int stage2_trace_busy_number_global = -1;
static struct {
	bool pending;
	bool active;
	unsigned hit;
	unsigned started_ms;
} stage2_trace_frames[4096];

static void stage2_trace_init(void)
{
	if (stage2_trace_initialized)
		return;
	stage2_trace_initialized = true;
	const char *enabled = getenv("XSYS4_STAGE2_TRACE");
	stage2_trace_enabled = enabled && *enabled && strcmp(enabled, "0");
	if (!stage2_trace_enabled)
		return;
	const char *from_msg = getenv("XSYS4_STAGE2_FROM_MSG");
	if (from_msg && *from_msg) {
		char *end;
		long n = strtol(from_msg, &end, 10);
		if (end != from_msg && !*end && n >= 0 && n < ain->nr_messages) {
			stage2_trace_from_msg = n;
			stage2_trace_msg_ready = false;
		}
	}
	const char *value = getenv("XSYS4_STAGE2_AFTER_MS");
	const char *watch = getenv("XSYS4_STAGE2_WATCH_FNO");
	if (watch) {
		char *end;
		long n = strtol(watch, &end, 10);
		if (end != watch && !*end && n >= 0 && n < ain->nr_functions)
			stage2_trace_watch_fno = n;
	}
	if (value) {
		long n = strtol(value, NULL, 10);
		if (n >= 0 && n <= 3600000)
			stage2_trace_after_ms = n;
	}
	value = getenv("XSYS4_STAGE2_PER_FNO");
	if (value) {
		long n = strtol(value, NULL, 10);
		if (n >= 1 && n <= 64)
			stage2_trace_per_fno = n;
	}
	value = getenv("XSYS4_STAGE2_FNOS");
	if (value && *value) {
		stage2_trace_nr_fnos = 0;
		while (*value && stage2_trace_nr_fnos < STAGE2_TRACE_TARGETS) {
			char *end;
			long n = strtol(value, &end, 10);
			if (end == value || n < 0 || n >= ain->nr_functions)
				break;
			stage2_trace_fnos[stage2_trace_nr_fnos++] = n;
			value = end;
			if (*value != ',')
				break;
			value++;
		}
	}
	for (int i = 0; i < ain->nr_globals; i++) {
		if (!strcmp(ain->globals[i].name, "parts::detail::g_EndPartsBusyLoop"))
			stage2_trace_busy_global = i;
		if (!strcmp(ain->globals[i].name, "parts::detail::g_EndPartsBusyLoopNumber"))
			stage2_trace_busy_number_global = i;
	}
	NOTICE("STAGE2 trace: targets=%u per_fno=%u after_ms=%u from_msg=%d (raw slots; h64 is a string prefix hash)",
		stage2_trace_nr_fnos, stage2_trace_per_fno, stage2_trace_after_ms, stage2_trace_from_msg);
}

static void stage2_trace_on_message(int msg_idx)
{
	stage2_trace_last_msg = msg_idx;
	if (!stage2_trace_msg_ready && msg_idx >= stage2_trace_from_msg) {
		stage2_trace_msg_ready = true;
		memset(stage2_trace_hits, 0, sizeof(stage2_trace_hits));
		NOTICE("STAGE2 armed msg=%d ms=%u", msg_idx, SDL_GetTicks());
	}
}

static const struct page *stage2_trace_page(int slot, enum page_type type)
{
	if (!heap || slot <= 0 || (size_t)slot >= heap_size || HEAP_REF(slot) <= 0
	    || heap[slot].type != VM_PAGE || !heap[slot].page)
		return NULL;
	const struct page *p = heap[slot].page;
	return p->type == type && p->nr_vars >= 0 && p->nr_vars <= 100000 ? p : NULL;
}

/* A bounded watch of a selected active local page, including premature frees. */
void vm_stage2_trace_page_event(const char *event, int slot, int index, int value, int width)
{
	if (!stage2_trace_enabled || !stage2_trace_msg_ready || stage2_trace_watch_fno < 0
	    || stage2_trace_watch_hits >= 32)
		return;
	for (int i = call_stack_ptr - 1; i >= 0; i--) {
		if (call_stack[i].fno != stage2_trace_watch_fno || call_stack[i].page_slot != slot)
			continue;
		const struct page *p = stage2_trace_page(slot, LOCAL_PAGE);
		int current = p && index >= 0 && index < p->nr_vars ? p->values[index].i : -999;
		int ref = slot > 0 && (size_t)slot < heap_size ? HEAP_REF(slot) : -1;
		NOTICE("STAGE2 watch event=%s ms=%u msg=%d target_f=%d slot=%d ref=%d page_f=%d vars=%d index=%d value=%d current=%d width=%d caller=%d caller2=%d ip=%zx",
			event, SDL_GetTicks(), stage2_trace_last_msg, call_stack[i].fno, slot, ref,
			p ? p->index : -1, p ? p->nr_vars : -1, index, value, current, width,
			call_stack_ptr > 0 ? call_stack[call_stack_ptr-1].fno : -1,
			call_stack_ptr > 1 ? call_stack[call_stack_ptr-2].fno : -1, instr_ptr);
		stage2_trace_watch_hits++;
		return;
	}
}

static void stage2_trace_append(char *line, size_t size, const char *fmt, ...)
{
	size_t used = strlen(line);
	if (used >= size - 1)
		return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line + used, size - used, fmt, ap);
	va_end(ap);
}

static void stage2_trace_string(char *line, size_t size, int slot)
{
	if (!heap || slot <= 0 || (size_t)slot >= heap_size || HEAP_REF(slot) <= 0
	    || heap[slot].type != VM_STRING || !heap[slot].s)
		return;
	const struct string *s = heap[slot].s;
	if (s->size < 0 || s->size > 1048576)
		return;
	uint32_t hash = 2166136261u;
	for (int i = 0; i < s->size && i < 64; i++)
		hash = (hash ^ (unsigned char)s->text[i]) * 16777619u;
	stage2_trace_append(line, size, "/len%d/h64=%08x", s->size, hash);
}

static void stage2_trace_array(char *line, size_t size, const char *label, int slot)
{
	const struct page *p = stage2_trace_page(slot, ARRAY_PAGE);
	stage2_trace_append(line, size, " %s=%d", label, slot);
	if (!p) {
		stage2_trace_append(line, size, "/not-array");
		return;
	}
	stage2_trace_append(line, size, "/seq%u/slots%d/type%d[", heap[slot].seq, p->nr_vars, p->a_type);
	for (int i = 0; i < p->nr_vars && i < 4; i++) {
		stage2_trace_append(line, size, "%s%d", i ? "," : "", p->values[i].i);
		if (p->a_type == AIN_STRING)
			stage2_trace_string(line, size, p->values[i].i);
	}
	stage2_trace_append(line, size, "]");
}

static bool stage2_trace_member(int slot, const char *type, const char *name, int *value)
{
	const struct page *p = stage2_trace_page(slot, STRUCT_PAGE);
	if (!p || p->index < 0 || p->index >= ain->nr_structures)
		return false;
	const struct ain_struct *s = &ain->structures[p->index];
	if (!s->name || strcmp(s->name, type))
		return false;
	for (int i = 0; i < s->nr_members && i < p->nr_vars; i++) {
		if (s->members[i].name && !strcmp(s->members[i].name, name)) {
			*value = p->values[i].i;
			return true;
		}
	}
	return false;
}

static void stage2_trace_locals(char *line, size_t size, const char *label, int slot)
{
	const struct page *p = stage2_trace_page(slot, LOCAL_PAGE);
	stage2_trace_append(line, size, " %s=%d", label, slot);
	if (!p || p->index < 0 || p->index >= ain->nr_functions)
		return;
	const struct ain_function *f = &ain->functions[p->index];
	stage2_trace_append(line, size, "/f%d[", p->index);
	for (int i = 0; i < p->nr_vars && i < f->nr_vars && i < 5; i++) {
		stage2_trace_append(line, size, "%s%d", i ? "," : "", p->values[i].i);
		if (f->vars[i].type.data == AIN_STRING)
			stage2_trace_string(line, size, p->values[i].i);
	}
	stage2_trace_append(line, size, "]");
}

static void stage2_trace_emit(bool returning, int raw_sp, int raw_top, int expected_return)
{
	int depth = call_stack_ptr - 1;
	struct function_call *frame = &call_stack[depth];
	unsigned now = SDL_GetTicks();
	char line[1536] = "";
	stage2_trace_append(line, sizeof(line),
		"STAGE2 %s ms=%u msg=%d f=%d hit=%u depth=%d this=%d env=%d ip=%zx caller=%d caller2=%d sp=%d base=%d",
		returning ? "return" : "enter", now, stage2_trace_last_msg, frame->fno, stage2_trace_frames[depth].hit,
		call_stack_ptr, frame->struct_page, frame->env_page, instr_ptr,
		depth > 0 ? call_stack[depth-1].fno : -1,
		depth > 1 ? call_stack[depth-2].fno : -1, stack_ptr, frame->base_sp);
	if (returning) {
		stage2_trace_append(line, sizeof(line), " elapsed=%u raw_sp=%d raw_top=%d ret_slots=%d ret_top=%d",
			now - stage2_trace_frames[depth].started_ms, raw_sp, raw_top,
			expected_return, expected_return > 0 && stack_ptr > 0 ? stack[stack_ptr-1].i : 0);
		if (expected_return > 0 && stack_ptr > 0
		    && ain->functions[frame->fno].return_type.data == AIN_STRING)
			stage2_trace_string(line, sizeof(line), stack[stack_ptr-1].i);
	}
	stage2_trace_locals(line, sizeof(line), "locals", frame->page_slot);
	stage2_trace_locals(line, sizeof(line), "envlocals", frame->env_page);
	const struct page *g = stage2_trace_page(global_page_slot, GLOBAL_PAGE);
	if (g && stage2_trace_busy_global >= 0 && stage2_trace_busy_global < g->nr_vars)
		stage2_trace_append(line, sizeof(line), " busy=%d", g->values[stage2_trace_busy_global].i);
	if (g && stage2_trace_busy_number_global >= 0 && stage2_trace_busy_number_global < g->nr_vars)
		stage2_trace_append(line, sizeof(line), " busy_number=%d", g->values[stage2_trace_busy_number_global].i);
	int value, timer;
	if (stage2_trace_member(frame->struct_page, "Motion::ExecuterCollection", "m_motions", &value))
		stage2_trace_array(line, sizeof(line), "motions", value);
	if (stage2_trace_member(frame->struct_page, "Motion::ExecuterCollection", "m_joinSectionNames", &value))
		stage2_trace_array(line, sizeof(line), "join_names", value);
	if (stage2_trace_member(frame->struct_page, "Motion::Executer", "m_isFinish", &value))
		stage2_trace_append(line, sizeof(line), " motion_finish=%d", value);
	if (stage2_trace_member(frame->struct_page, "Motion::Executer", "m_motion", &value))
		stage2_trace_append(line, sizeof(line), " motion_ref=%d", value);
	if (stage2_trace_member(frame->struct_page, "ExecuterTask", "m_span", &value))
		stage2_trace_append(line, sizeof(line), " task_span=%d", value);
	if (stage2_trace_member(frame->struct_page, "ExecuterTask", "m_end", &value))
		stage2_trace_append(line, sizeof(line), " task_end=%d", value);
	if (stage2_trace_member(frame->struct_page, "ExecuterTask", "m_timer", &timer)) {
		stage2_trace_append(line, sizeof(line), " task_timer=%d", timer);
		if (stage2_trace_member(timer, "RCASTimer", "m_time", &value))
			stage2_trace_append(line, sizeof(line), " task_timer_time=%d", value);
	}
	if (stage2_trace_member(frame->struct_page, "RCASTimer", "m_time", &value))
		stage2_trace_append(line, sizeof(line), " timer_time=%d", value);
	NOTICE("%s", line);
}

static void stage2_trace_prepare(void)
{
	stage2_trace_init();
	if (!stage2_trace_enabled)
		return;
	int depth = call_stack_ptr - 1;
	stage2_trace_frames[depth].pending = false;
	stage2_trace_frames[depth].active = false;
	if (!stage2_trace_msg_ready)
		return;
	for (unsigned i = 0; i < stage2_trace_nr_fnos; i++) {
		if (stage2_trace_fnos[i] != call_stack[depth].fno
		    || stage2_trace_hits[i] >= stage2_trace_per_fno)
			continue;
		unsigned now = SDL_GetTicks();
		if (now < stage2_trace_after_ms)
			return;
		stage2_trace_frames[depth].pending = true;
		stage2_trace_frames[depth].hit = ++stage2_trace_hits[i];
		stage2_trace_frames[depth].started_ms = now;
		return;
	}
}

// Read the opcode at ADDR.
static int16_t get_opcode(size_t addr)
{
	return LittleEndian_getW(ain->code, addr);
}

static const char *current_instruction_name(void)
{
	int16_t opcode = get_opcode(instr_ptr);
	if (opcode >= 0 && opcode < NR_OPCODES)
		return instructions[opcode].name;
	return "UNKNOWN OPCODE";
}

static int local_page_slot(void)
{
	return call_stack[call_stack_ptr-1].page_slot;
}

struct page *local_page(void)
{
	return heap[local_page_slot()].page;
}

struct page *get_local_page(int frame_no)
{
	if (frame_no < 0 || frame_no >= call_stack_ptr)
		return NULL;
	int slot = call_stack[call_stack_ptr - (frame_no + 1)].page_slot;
	return slot < 1 ? NULL : heap[slot].page;
}

union vm_value local_get(int varno)
{
	return local_page()->values[varno];
}

static void local_set(int varno, int32_t value)
{
	local_page()->values[varno].i = value;
}

static union vm_value *local_ptr(int varno)
{
	return local_page()->values + varno;
}

struct page *global_page(void)
{
	return heap[global_page_slot].page;
}

union vm_value global_get(int varno)
{
	return heap[global_page_slot].page->values[varno];
}

void global_set(int varno, union vm_value val, bool call_dtors)
{
	switch (ain->globals[varno].type.data) {
	case AIN_STRING:
	case AIN_STRUCT:
	case AIN_ARRAY_TYPE:
		if (heap[global_page_slot].page->values[varno].i > 0) {
			if (call_dtors)
				heap_unref(heap[global_page_slot].page->values[varno].i);
			else
				exit_unref(heap[global_page_slot].page->values[varno].i);
		}
	default:
		break;
	}
	heap[global_page_slot].page->values[varno] = val;
}

static int32_t struct_page_slot(void)
{
	return call_stack[call_stack_ptr-1].struct_page;
}

static struct page *struct_page(void)
{
	return heap[struct_page_slot()].page;
}

struct page *get_struct_page(int frame_no)
{
	if (frame_no < 0 || frame_no >= call_stack_ptr)
		return NULL;
	int slot = call_stack[call_stack_ptr - (frame_no + 1)].struct_page;
	return slot < 1 ? NULL : heap[slot].page;
}

union vm_value member_get(int varno)
{
	return struct_page()->values[varno];
}

static void member_set(int varno, int32_t value)
{
	struct_page()->values[varno].i = value;
}

// Diagnostics for engine images (XSYS4_RESUME_TRACE=1): see vm_resume_trace.
static int resume_trace = -1;
static int resume_trace_frames;	// frames of the image read back last that are still there
static unsigned resume_trace_underflows, resume_trace_unbalanced, resume_trace_no_env;

static bool resume_trace_on(void)
{
	if (!ain || ain->version < 14)
		return false;
	if (resume_trace < 0) {
		const char *v = getenv("XSYS4_RESUME_TRACE");
		resume_trace = v && *v && strcmp(v, "0");
	}
	return resume_trace > 0;
}

union vm_value stack_peek(int n)
{
	return stack[stack_ptr - (1 + n)];
}

union vm_value stack_pop(void)
{
	stack_ptr--;
	if (unlikely(stack_ptr < 0)) {
		static int underflow_count = 0;
		if (underflow_count++ < 1) {
			WARNING("STACK UNDERFLOW: sp=%d fno=%d '%s'",
				stack_ptr,
				call_stack_ptr > 0 ? call_stack[call_stack_ptr-1].fno : -1,
				(call_stack_ptr > 0 && call_stack[call_stack_ptr-1].fno >= 0
				 && call_stack[call_stack_ptr-1].fno < ain->nr_functions)
				 ? display_game0(ain->functions[call_stack[call_stack_ptr-1].fno].name) : "?");
		}
		if (unlikely(resume_trace != 0) && resume_trace_on() && resume_trace_underflows++ < 50)
			NOTICE("RTRACE underflow n=%u fno=%d frames=%d", resume_trace_underflows,
				call_stack_ptr > 0 ? call_stack[call_stack_ptr-1].fno : -1, call_stack_ptr);
		stack_ptr = 0;
		return (union vm_value){.i = 0};
	}
	return stack[stack_ptr];
}

static union vm_value *stack_peek_ptr(int n)
{
	return &stack[stack_ptr - (1 + n)];
}

// Pop a reference off the stack, returning the address of the referenced object.
// dummy_var is a buffer (not a single element) because X_ASSIGN can write
// var[0..n-1] for multi-slot assignments. A single element would corrupt memory.
static union vm_value dummy_var[64];
static union vm_value *stack_pop_var(void)
{
	int32_t page_index = stack_pop().i;
	int32_t heap_index = stack_pop().i;
	if (unlikely(!heap_index_valid(heap_index))) {
		dummy_var[0].i = 0;
		return dummy_var;
	}
	// Check heap type — must be VM_PAGE for page access
	if (unlikely(heap[heap_index].type != VM_PAGE)) {
		dummy_var[0].i = 0;
		return dummy_var;
	}
	if (unlikely(!heap[heap_index].page || page_index < 0)) {
		dummy_var[0].i = 0;
		return dummy_var;
	}
	// v14: auto-grow arrays on OOB write access
	if (unlikely(page_index >= heap[heap_index].page->nr_vars)) {
		struct page *p = heap[heap_index].page;
		if (p->type == ARRAY_PAGE && ain->version >= 14) {
			int new_size = page_index + 1;
			p = xrealloc(p, sizeof(struct page) + sizeof(union vm_value) * new_size);
			for (int _g = p->nr_vars; _g < new_size; _g++)
				p->values[_g].i = 0;
			p->nr_vars = new_size;
			heap[heap_index].page = p;
		} else {
			dummy_var[0].i = 0;
			return dummy_var;
		}
	}
	return &heap[heap_index].page->values[page_index];
}

union vm_value *stack_peek_var(void)
{
	int32_t page_index = stack_peek(0).i;
	int32_t heap_index = stack_peek(1).i;
	if (unlikely(!heap_index_valid(heap_index) || heap[heap_index].type != VM_PAGE)) {
		dummy_var[0].i = 0;
		return dummy_var;
	}
	if (unlikely(!heap[heap_index].page || page_index < 0 || page_index >= heap[heap_index].page->nr_vars)) {
		dummy_var[0].i = 0;
		return dummy_var;
	}
	return &heap[heap_index].page->values[page_index];
}

static void stack_push_string(struct string *s)
{
	int32_t heap_slot = heap_alloc_slot(VM_STRING);
	heap[heap_slot].s = s;
	heap[heap_slot].ref |= HEAP_TEMP_FLAG;  // mark as stack-owned temporary
	stack[stack_ptr++].i = heap_slot;
}

static struct string *stack_peek_string(int n)
{
	int slot = stack_peek(n).i;
	if (slot < 0 || (size_t)slot >= heap_size)
		return &EMPTY_STRING;
	if (heap[slot].type != VM_STRING || !heap[slot].s)
		return &EMPTY_STRING;
	struct string *s = heap[slot].s;
	// Guard against corrupted pointers (must be 4-byte aligned, valid range)
	if ((uintptr_t)s < 0x100000 || ((uintptr_t)s & 0x3) != 0) {
		heap[slot].s = NULL;
		return &EMPTY_STRING;
	}
	return s;
}

int vm_string_ref(struct string *s)
{
	int slot = heap_alloc_slot(VM_STRING);
	heap[slot].s = string_ref(s);
	return slot;
}

int vm_copy_page(struct page *page)
{
	int slot = heap_alloc_slot(VM_PAGE);
	struct page *dst = copy_page(page);
	if (!dst && page) {
		// copy_page returned NULL (circular ref or corrupted) — create empty placeholder
		dst = alloc_page(page->type, page->index, page->nr_vars);
	}
	heap_set_page(slot, dst);
	return slot;
}

/*
 * v14 A_REF of a struct whose members are all plain numbers (CASColor,
 * CASPos, CASSize, ...). The original's A_REF ("PageCopy", 0x66b790 ->
 * 0x6794d0, case 4 at 0x67959a) allocates a new struct page and copies the
 * members, for every struct. Sharing the page instead made a copy an alias:
 * `return CASColor::BLACK;` handed out the global itself, and once a
 * caller's "copy" was written or released the constant read as another
 * colour (PlayerFrameView@GetAddColor then returned the acting unit's
 * focus colour for every other unit). A struct with reference members
 * keeps sharing its page, as before.
 *
 * A plain number is what the original's member copy (0x656d60, table
 * 0x657004) moves as one word: int, float, bool and the enum type 92. A
 * long int (55) and type 91 take its failing branch there (0x656fc8), so a
 * struct with one is not copied here; this game has no such member.
 */
static bool v14_struct_is_plain_value(struct page *p)
{
	if (p->type != STRUCT_PAGE || p->index < 0 || p->index >= ain->nr_structures)
		return false;
	struct ain_struct *s = &ain->structures[p->index];
	if (s->nr_members != p->nr_vars || p->nr_vars <= 0)
		return false;
	for (int i = 0; i < s->nr_members; i++) {
		switch (s->members[i].type.data) {
		case AIN_INT:
		case AIN_FLOAT:
		case AIN_BOOL:
		case AIN_ENUM:
			break;
		default:
			return false;
		}
	}
	return true;
}

/*
 * v14 A_REF of an array. The original copies (0x66b790 -> 0x6794d0: a new
 * array, filled by 0x67ffb0, which copies int/float/bool/long elements as
 * values and shares wrap/interface elements with a reference each,
 * 0x656d60 -> 0x656f7c), so `result = source; result.Reverse()` leaves
 * source alone (ArrayExtensions::GetReverse, TitleCharacterView@FadeIn).
 * v14 arrays here are type-erased, so the copy follows what the page's own
 * teardown does: number and string arrays are copied as copy_page copies
 * them (a new string slot per element); a generic array (wrap, interface,
 * option elements) gets a new page holding the same values, each value the
 * teardown would release retained once more, so the elements are shared as
 * the original shares wrap/interface elements. Struct-value and nested
 * arrays keep sharing the page, as before. Returns the new slot, or -1.
 */
static int v14_array_value_copy(struct page *p)
{
	if (p->array.rank > 1)
		return -1;
	switch (p->a_type) {
	case AIN_ARRAY_INT:
	case AIN_ARRAY_FLOAT:
	case AIN_ARRAY_BOOL:
	case AIN_ARRAY_LONG_INT:
	case AIN_ARRAY_STRING:
		return vm_copy_page(p);
	case AIN_ARRAY:
	case AIN_REF_ARRAY: {
		struct page *dst = alloc_page(ARRAY_PAGE, p->a_type, p->nr_vars);
		dst->array = p->array;
		for (int i = 0; i < p->nr_vars; i++) {
			dst->values[i] = p->values[i];
			// delete_page_vars releases every value of a generic
			// array that variable_type calls a reference (AIN_STRUCT):
			// all of them, or only the first slot of each element when
			// the page has a multi-slot layout.
			if (variable_type(p, i, NULL, NULL) != AIN_VOID
			    && p->values[i].i > 1 && heap_index_valid(p->values[i].i))
				heap_ref(p->values[i].i);
		}
		return heap_alloc_page(dst);
	}
	default:
		return -1;
	}
}

/*
 * v14: a slot that vm_copy is to copy as a page can hold a string: the payload
 * of an option or a wrap of a string, or an element of a generic array, which
 * array_type calls AIN_STRUCT. heap_get_page has no page for it, so the copy
 * was a page slot without a page: it reads as an empty string, and a save
 * refuses it. The original copies a payload by its declared type (0x656d60);
 * copy_page does so for a member declared as an option or a wrap of a
 * string. Where no declaration is known, the text is copied into a new string
 * of the copy's own, as for a string member (0x656e4f).
 */
static bool v14_copy_as_string(int slot)
{
	return ain->version >= 14 && heap[slot].type == VM_STRING;
}

union vm_value vm_copy(union vm_value v, enum ain_data_type type)
{
	switch (type) {
	case AIN_STRING:
		return (union vm_value) { .i = vm_string_ref(heap_get_string(v.i)) };
	case AIN_STRUCT:
	case AIN_DELEGATE:
	case AIN_ARRAY_TYPE:
	case AIN_ARRAY:
		if (v.i <= 0 || !heap_index_valid(v.i))
			return v; // null, empty, or type-mismatch (e.g. float in struct slot)
		if (v14_copy_as_string(v.i))
			return vm_copy(v, AIN_STRING);
		return (union vm_value) { .i = vm_copy_page(heap_get_page(v.i)) };
	case AIN_WRAP:
	case AIN_OPTION:
	case AIN_IFACE_WRAP:
	case AIN_IFACE:
		// v14 types: deep copy the heap page (wrap/option/iface_wrap are 1-element pages)
		if (v.i <= 0 || !heap_index_valid(v.i))
			return v;
		if (v14_copy_as_string(v.i))
			return vm_copy(v, AIN_STRING);
		return (union vm_value) { .i = vm_copy_page(heap_get_page(v.i)) };
	case AIN_REF_TYPE:
		heap_ref(v.i);
		return v;
	default:
		return v;
	}
}

static int get_function_by_name(const char *name)
{
	for (int i = 0; i < ain->nr_functions; i++) {
		if (!strcmp(name, ain->functions[i].name))
			return i;
	}
	return -1;
}

static int scenario_label_addr(const char *lname)
{
	for (int i = 0; i < ain->nr_scenario_labels; i++) {
		if (!strcmp(ain->scenario_labels[i].name, lname)) {
			return ain->scenario_labels[i].address;
		}
	}
	VM_ERROR("Invalid scenario label: %s", display_sjis0(lname));
}

// The value a local starts with on a new local page (a call frame or a scenario
// page). The original makes the page with 0x679970, which writes each variable
// with 0x656b10 -> 0x656970: in v14 a string, an array and an option are -1, and
// a wrap (type 82, branch 0x6569b8) is -1 in its first slot and 0 in the others
// (its own void variables here), with no object made. X_ASSIGN (0x66f080) and
// X_A_INIT overwrite a local without releasing it, and the bytecode often stores
// the first value with no DELETE before, so anything made here for these types
// leaked once per call. The bytecode never reads one of them, or hands it on,
// before it stored a value. A delegate's first store always has the DELETE: it
// keeps the empty page this VM gives it. Before v14 every type keeps the value
// variable_initval makes. A value option starts -1 in its first slot, as it
// was. The original (0x656a44) writes -1 to every slot but the last and sets
// that last slot, the flag, to no value (0x653610() + 1); here the slots after
// the first stay 0, so the flag reads as a value. Old difference; not changed.
static union vm_value local_initval(const struct ain_type *t)
{
	if (ain_option_type_is_value(t))
		return (union vm_value){ .i = -1 };
	if (ain->version >= 14) {
		switch (t->data) {
		case AIN_WRAP:
		case AIN_STRING:
		case AIN_ARRAY_TYPE:
		case AIN_ARRAY:
		case AIN_OPTION:
			return (union vm_value){ .i = -1 };
		default:
			break;
		}
	}
	return variable_initval(t->data);
}

static int alloc_scenario_page(const char *fname)
{
	int fno, slot;
	struct ain_function *f;

	if ((fno = get_function_by_name(fname)) < 0)
		VM_ERROR("Invalid scenario function: %s", display_sjis0(fname));
	f = &ain->functions[fno];

	slot = heap_alloc_slot(VM_PAGE);
	heap_set_page(slot, alloc_page(LOCAL_PAGE, fno, f->nr_vars));
	for (int i = 0; i < f->nr_vars; i++) {
		heap[slot].page->values[i] = local_initval(&f->vars[i].type);
	}
	return slot;
}

// Keep-alive applies to v6.1..v13 (upstream 9ed1f52, for Rance 9): hold a
// ref on `this` for the duration of a method call. v14 is excluded — the
// v14 port's refcount model balances ownership itself (verified in the
// reference fork, which never had keep-alive), and stacking both caused
// use-after-free of struct pages under GC in episode 1.
static inline bool keep_alive_enabled(void)
{
	return AIN_VERSION_GTE(ain, 6, 1) && ain->version < 14;
}

static void set_struct_page(int slot)
{
	call_stack[call_stack_ptr-1].struct_page = slot;
	if (slot > 0 && keep_alive_enabled())
		heap_ref(slot);
}

static void unref_call_frame(struct function_call *frame)
{
	// Destructors may reenter the VM and overwrite a call-stack slot.
	struct function_call owned = *frame;
	frame->delegate_obj_ref = frame->delegate_env_ref = 0;
	if (owned.delegate_obj_ref > 0)
		heap_unref(owned.delegate_obj_ref);
	if (owned.delegate_env_ref > 0)
		heap_unref(owned.delegate_env_ref);
	if (owned.struct_page > 0 && keep_alive_enabled())
		heap_unref(owned.struct_page);
	heap_unref(owned.page_slot);
}

static void scenario_jump(int address)
{
	// flush call stack
	for (int i = call_stack_ptr - 1; i >= 0; i--) {
		unref_call_frame(&call_stack[i]);
	}
	call_stack_ptr = 0;
	vm_call_depth = 0;
	instr_ptr = address;
}

static void scenario_call(int slot)
{
	int fno = heap[slot].page->index;
	// flush call stack
	for (int i = call_stack_ptr - 1; i >= 0; i--) {
		unref_call_frame(&call_stack[i]);
	}
	call_stack[0] = (struct function_call) {
		.fno = fno,
		.call_address = instr_ptr,
		.return_address = VM_RETURN,
		.page_slot = slot,
		.struct_page = -1,
	};
	call_stack_ptr = 1;
	vm_call_depth = 0;
	instr_ptr = ain->functions[fno].address;
}

/*
 * System 4 calling convention:
 *   - caller pushes arguments, in order
 *   - CALLFUNC creates stack frame, pops arguments into local page
 *   - callee pushes return value on the stack
 *   - RETURN jumps to return address (saved in stack frame)
 */
static int _function_call(int fno, int return_address)
{
	// C stack overflow guard: check remaining stack space
	{
		volatile char stack_var;
		static void *stack_base = NULL;
		if (!stack_base) {
			pthread_t self = pthread_self();
			stack_base = pthread_get_stackaddr_np(self);
		}
		size_t stack_used = (size_t)((char*)stack_base - (char*)&stack_var);
		size_t stack_limit = 8 * 1024 * 1024; // 8MB default
		if (stack_used > stack_limit - 64*1024) { // 64KB safety margin
			static int cstack_warn = 0;
			if (cstack_warn++ < 5) {
				WARNING("_function_call: C stack nearly full! used=%zu/%zu fno=%d '%s' csp=%d ved=%d",
					stack_used, stack_limit, fno,
					// raw name: no iconv this close to the end of the C stack
					(fno >= 0 && fno < ain->nr_functions) ? ain->functions[fno].name : "?",
					call_stack_ptr, 0);
			}
			return -1;
		}
	}
	if (unlikely(fno < 0 || fno >= ain->nr_functions)) {
		WARNING("_function_call: invalid fno=%d (nr_functions=%d)", fno, ain->nr_functions);
		return -1;
	}
	if (unlikely(call_stack_ptr >= 4090)) {
		static int cso_warn = 0;
		if (cso_warn++ < 3) {
			WARNING("_function_call: call stack overflow (csp=%d) fno=%d '%s'",
				call_stack_ptr, fno, display_game0(ain->functions[fno].name));
			// Dump bottom 10 + top 30 frames with struct pages
			WARNING("=== Call stack (bottom 10 + top 30) ===");
			for (int ci = 0; ci < 10 && ci < call_stack_ptr; ci++) {
				int cfno = call_stack[ci].fno;
				WARNING("  [%d] fno=%d page=%d '%s'", ci, cfno,
					call_stack[ci].struct_page,
					(cfno >= 0 && cfno < ain->nr_functions) ? display_game0(ain->functions[cfno].name) : "?");
			}
			if (call_stack_ptr > 40)
				WARNING("  ... (%d frames omitted) ...", call_stack_ptr - 40);
			int start = call_stack_ptr > 30 ? call_stack_ptr - 30 : 0;
			if (start < 10) start = 10;
			for (int ci = start; ci < call_stack_ptr; ci++) {
				int cfno = call_stack[ci].fno;
				WARNING("  [%d] fno=%d page=%d '%s'", ci, cfno,
					call_stack[ci].struct_page,
					(cfno >= 0 && cfno < ain->nr_functions) ? display_game0(ain->functions[cfno].name) : "?");
			}
		}
		return -1;
	}
	struct ain_function *f = &ain->functions[fno];

	// Reject functions with invalid addresses (sentinel/unimplemented functions)
	if (unlikely(f->address >= ain->code_size)) {
		static int bad_addr = 0;
		if (bad_addr++ < 3) {
			int caller_fno = (call_stack_ptr > 0) ? call_stack[call_stack_ptr-1].fno : -1;
			WARNING("_function_call: invalid address 0x%lX for fno=%d '%s' (code_size=0x%lX)"
				" caller=%d '%s' ip=0x%lX",
				(unsigned long)f->address, fno, display_game0(f->name), (unsigned long)ain->code_size,
				caller_fno,
				(caller_fno >= 0 && caller_fno < ain->nr_functions) ?
					display_game1(ain->functions[caller_fno].name) : "?",
				(unsigned long)instr_ptr);
		}
		return -1;
	}

	// Validate nr_vars
	if (unlikely(f->nr_vars < 0 || f->nr_vars > 100000)) {
		WARNING("_function_call: suspicious nr_vars=%d for fno=%d '%s'",
			f->nr_vars, fno, display_game0(f->name));
		return -1;
	}

	int slot = heap_alloc_slot(VM_PAGE);
	struct page *new_page = alloc_page(LOCAL_PAGE, fno, f->nr_vars);
	if (!new_page) {
		WARNING("_function_call: alloc_page returned NULL for fno=%d '%s' nr_vars=%d",
			fno, display_game0(f->name), f->nr_vars);
		return -1;
	}
	heap_set_page(slot, new_page);
	heap[slot].page->local.struct_ptr = -1;

	call_stack[call_stack_ptr++] = (struct function_call) {
		.fno = fno,
		.call_address = instr_ptr,
		.return_address = return_address,
		.page_slot = slot,
		.struct_page = -1,
		.base_sp = stack_ptr,  // default; callers may override after args
	};
	stage2_trace_prepare();
	if (return_address == VM_RETURN && call_stack_ptr > 1)
		vm_call_depth++;
	// initialize local variables
	for (int i = f->nr_args; i < f->nr_vars; i++) {
		if (unlikely(f->vars[i].type.data < 0 || f->vars[i].type.data > 120)) {
			WARNING("_function_call: bad var type data=%d for fno=%d '%s' var[%d]",
				f->vars[i].type.data, fno, display_game0(f->name), i);
			break;
		}
		// Most v14 locals start as -1: a slot for them leaked whenever the
		// first store had no DELETE before it (see local_initval).
		union vm_value initv = local_initval(&f->vars[i].type);
		heap[slot].page->values[i] = initv;
		if (ain->version <= 1 && f->vars[i].type.data == AIN_STRUCT) {
			create_struct(f->vars[i].type.struc, &heap[slot].page->values[i]);
		}
	}
	// jump to function start
	instr_ptr = ain->functions[fno].address;

	return slot;
}

// Upper bound on the slots of a function result. The largest is three: an
// option of an interface wrap, [object, vtable offset, flag].
#define RETURN_SLOTS_MAX 4

static int ain_return_slots_type(struct ain_type *type)
{
	if (ain->version < 14) {
		return (type->data != AIN_VOID) ? 1 : 0;
	}
	switch (type->data) {
	case AIN_VOID:
		return 0;
	// v14 2-slot types (return):
	case AIN_IFACE:      // [struct_page, vtable_offset]
	case AIN_IFACE_WRAP: // "2-value representation" per ain.h comment
		return 2;
	// An option returns the slots of its payload and then the flag:
	// [value, flag], or [object, vtable offset, flag] when the payload is
	// an interface wrap (native 0x653420, which ss_type_slot_count
	// follows). The 13 functions of the second kind push three slots
	// before RETURN (PlayerAction@InnerAction::get, AchievementCollection
	// @Create) and their callers take three (X_ASSIGN 3). Native RETURN
	// (0x66cb20) does not look at the result at all; this count only
	// serves the balance check in function_return and the default results
	// of a call that cannot be made.
	// Not as the original: ss_type_slot_count strips type 87 as an option
	// layer too, where 0x653452 strips only type 86 (an option of an 87 is
	// three slots natively and two here); no function of this AIN returns
	// one. And the default result of a call that cannot be made has 0 in
	// its last slot, the flag, which a caller reads as "has a value" (none
	// is 1). The two-slot options were answered that way before; neither
	// is changed here.
	case AIN_OPTION:
		return ss_type_slot_count(type);
	// AIN_REF_TYPE as RETURN type = 1-slot (heap reference/struct page).
	// As a PARAMETER, REF_TYPE is 2-slot (page+slot), but return values
	// only carry the object reference, not a variable binding.
	case AIN_REF_TYPE:
		return 1;
	case AIN_WRAP:
		// v14: wrap<T> slot count varies.
		// Reference wraps (wrap<struct>) = 1 slot (heap ref, -1 for none).
		// Value wraps (wrap<int>, etc.) = 2 slots [value, has_value].
		if (type->struc >= 0)
			return 1;
		if (type->array_type) {
			switch (type->array_type->data) {
			case AIN_STRUCT: case AIN_STRING: case AIN_ARRAY_TYPE:
			case AIN_ARRAY: case AIN_DELEGATE: case AIN_WRAP:
			case AIN_IFACE: case AIN_IFACE_WRAP: case AIN_REF_TYPE:
				return 1;
			default:
				return 2;
			}
		}
		return 2; // default: assume value type (2 slots)
	default:
		return 1;
	}
}

// Check if a delegate argument type occupies 2 stack slots.
// v14 interface/option/iface_wrap types (and structs with is_interface flag) are
// 2-slot inline values [struct_page, vtable_offset] on the stack.
static bool delegate_arg_is_2slot(struct ain_type *type)
{
	switch (type->data) {
	case AIN_IFACE:
	case AIN_OPTION:
	case AIN_IFACE_WRAP:
		return true;
	// v14: ref value types are 2-slot [page, index] on the stack.
	// Only include primitive ref types here — AIN_REF_STRUCT etc. may
	// use 1-slot (heap ref) semantics depending on delegate encoding.
	case AIN_REF_BOOL:
	case AIN_REF_INT:
	case AIN_REF_FLOAT:
	case AIN_REF_LONG_INT:
		return true;
	case AIN_STRUCT:
		return type->struc >= 0 && type->struc < ain->nr_structures
		       && ain->structures[type->struc].is_interface;
	default:
		return false;
	}
}

// Count total stack slots for delegate parameters.
// Most args are 1 slot; v14 interface/option/iface_wrap types are 2 slots.
static int delegate_param_slots(struct ain_function_type *dg)
{
	int slots = 0;
	for (int i = 0; i < dg->nr_arguments; i++) {
		// v14: a 2-slot arg (interface/option) is followed by a void
		// companion slot in the variable list. The bytecode pushes only
		// the 2-slot value (no separate void push), so skip the void
		// companion to match the actual push count.
		if (dg->variables[i].type.data == AIN_VOID
		    && i > 0 && delegate_arg_is_2slot(&dg->variables[i-1].type))
			continue;
		slots += delegate_arg_is_2slot(&dg->variables[i].type) ? 2 : 1;
	}
	return slots;
}

// DG_CALLBEGIN (native 0x66db38 -> 0x671e90) and DG_CALL (0x66dd7c ->
// 0x672150) use the declared return type. A wrap of an object is one slot;
// scalar references and interface wraps are two (0x6537e0). Keep unknown
// wrap shapes on the previous path rather than guessing their ABI.
static int delegate_return_slots(struct ain_type *type)
{
	if (type->data == AIN_WRAP) {
		if (ain->version >= 14 && type->array_type) {
			switch (type->array_type->data) {
			case AIN_STRUCT: case AIN_STRING: case AIN_DELEGATE: case AIN_ARRAY:
				return 1;
			default:
				break;
			}
		}
		return 2;
	}
	return ain_return_slots_type(type);
}

// The value A_REF makes of a page, with a reference of its own: a copy of a
// delegate, an array or a struct of plain numbers, one more reference of
// anything else (reference semantics).
static int v14_page_value_ref(int slot)
{
	struct page *p = heap[slot].page;
	if (p && p->type == DELEGATE_PAGE) {
		// Game code expects that copying a delegate to a local produces
		// an independent copy, so that clearing the original doesn't
		// destroy the copy.
		int copy = heap_alloc_slot(VM_PAGE);
		heap_set_page(copy, copy_page(p));
		return copy;
	}
	if (p && p->type == ARRAY_PAGE) {
		int copy = v14_array_value_copy(p);
		if (copy > 0)
			return copy;
	} else if (p && v14_struct_is_plain_value(p)) {
		return vm_copy_page(p);
	}
	heap_ref(slot);
	return slot;
}

/*
 * v14 argument ownership. Callers push interface and option arguments
 * borrowed (X_REF 2; a temporary stays alive in a <dummy> local that the
 * caller releases with .LOCALDELETE after the call), while the callee's local
 * page releases every reference variable when it is freed (variable_fini).
 * The original copies the arguments into the new page with 0x657430 (called
 * at 0x66a082, 0x66a166 and 0x66a45b), whose type table (0x657508 ->
 * 0x6574fc) retains the value with 0x679f10 for REF 18-21/51/67/80,
 * WRAP 82, 87, IFACE 89 and REF_ENUM 93, and stores string (12), struct
 * (13), delegate (63) and array (79) values without a retain. An option (86)
 * whose last slot is 0 holds a value and is dispatched on its payload type
 * (0x6535e0 strips every option layer and maps wrap<T> to the matching
 * reference type, all of which are retained); an empty option is stored as
 * is. The page then releases every variable of those types alike when the
 * function returns (0x6570f0 -> 0x656cf0 -> 0x656c10, table 0x656c88).
 *
 * So a string, struct, delegate or array argument is handed over: the value
 * on the stack carries a reference of its own and the callee's page gives it
 * back. The bytecode always produces such a value: A_REF, NEW, DG_NEW,
 * DG_NEW_FROM_METHOD, the result of a script or library function, a string
 * expression, or an array literal whose local it sets to -1 before the call.
 * A_REF here gives a struct one more reference (natively a copy of the page,
 * 0x66b790 -> 0x6794d0; a struct of plain numbers gets that copy here too,
 * v14_struct_is_plain_value), an array a copy and a delegate a copy (one more
 * reference when its page is null), so function_call must not retain these
 * again: it did, and every such call left one reference behind. A delegate that is a lambda owns the local page
 * it was made in (its third slot), so the locals of a function that passed a
 * lambda were never destroyed (FrameImageCache@Join's SceneContext kept its
 * layer for good).
 *
 * A string argument is told apart by the temporary flag instead, as before.
 * Type 87 is neither retained nor released here (natively both). Arguments
 * pushed by C code through vm_call stay borrowed: the caller keeps them, so
 * the page takes its own reference (function_call_args_borrowed; natively
 * the C entry 0x66a1a0 goes through 0x657430 as well and hands them over).
 * The flag is read by the next function_call, so nothing between vm_call
 * setting it and that call may enter the VM. _MSG pushes its arguments and
 * calls function_call itself, so those are handed over.
 *
 * DG_CALL (delegate_call) keeps the handed-over arguments on the stack for the
 * whole call. As natively (0x66dce0), each entry gets a copy of them (0x6722e0)
 * and the values themselves are released when there is no further entry
 * (0x672490), so it does not matter how many entries the delegate has.
 */
static bool function_call_args_borrowed;

static bool v14_option_payload_retained(const struct ain_type *t)
{
	while (t && (t->data == AIN_OPTION || t->data == AIN_UNKNOWN_TYPE_87))
		t = t->array_type;
	if (!t)
		return false;
	switch (t->data) {
	case AIN_REF_TYPE:
	case AIN_REF_ENUM:
	case AIN_WRAP:
	case AIN_IFACE:
		return true;
	default:
		return false;
	}
}

/* Does the option argument at values[index] hold a value that 0x657430 retains? */
static bool v14_option_arg_retained(const struct ain_type *t, const union vm_value *values, int index, int nr_values)
{
	if (ain->version < 14 || !t || t->data != AIN_OPTION)
		return false;
	int slots = ss_type_slot_count(t);
	if (slots < 2 || index + slots - 1 >= nr_values || values[index + slots - 1].i != 0)
		return false;
	return v14_option_payload_retained(t->array_type);
}

/* Retain a borrowed argument value that the callee's local page will release. */
static void v14_retain_arg(int value)
{
	if (value > 0 && heap_index_valid(value))
		heap_ref(value);
}

static void function_call(int fno, int return_address)
{
	// v14: a struct, delegate or array argument comes with its own
	// reference (see above), unless C code pushed it for vm_call.
	// Upstream e8bd5ab transfers by-value arguments. Keep that rule
	// below v11 only: v11-v13 have X_REF and lack a tested game baseline.
	bool handed_over = ain->version < 11 ||
		(ain->version >= 14 && !function_call_args_borrowed);
	function_call_args_borrowed = false;
	int slot = _function_call(fno, return_address);
	if (unlikely(slot < 0))
		return;

	// pop arguments, store in local page
	struct ain_function *f = &ain->functions[fno];

	for (int i = f->nr_args - 1; i >= 0; i--) {
		heap[slot].page->values[i] = stack_pop();
		switch (f->vars[i].type.data) {
		case AIN_STRUCT:
		case AIN_DELEGATE:
		case AIN_ARRAY:
			if (!handed_over && heap[slot].page->values[i].i != -1)
				heap_ref(heap[slot].page->values[i].i);
			break;
		case AIN_ARRAY_TYPE:
			if (ain->version < 11)
				break;
			// fallthrough
		case AIN_REF_TYPE:
		case AIN_WRAP:
			if (heap[slot].page->values[i].i != -1)
				heap_ref(heap[slot].page->values[i].i);
			break;
		case AIN_IFACE:
			// [object, vtable offset]: the object is borrowed (see above).
			v14_retain_arg(heap[slot].page->values[i].i);
			break;
		case AIN_OPTION:
			if (v14_option_arg_retained(&f->vars[i].type, heap[slot].page->values, i, f->nr_args))
				v14_retain_arg(heap[slot].page->values[i].i);
			break;
		case AIN_STRING: {
			// v14 leak fix: use "temp" flag to distinguish owned vs shared slots.
			// Temp slots (from stack_push_string) don't need heap_ref — ownership
			// transfers from stack to local page. Shared slots (from X_REF) need
			// heap_ref because the source page also references them.
			int vi = heap[slot].page->values[i].i;
			if (vi > 0 && (size_t)vi < heap_size) {
				if (heap[vi].ref & HEAP_TEMP_FLAG) {
					heap[vi].ref &= ~HEAP_TEMP_FLAG;
				} else if (ain->version >= 11) {
					// Preserve borrowed X_REF strings in v11-v13 too.
					// Below v11, follow upstream's argument transfer.
					heap_ref(vi);
				}
			}
			break;
		}
		default:
			break;
		}
	}

	// Record base_sp for stack balance check
	call_stack[call_stack_ptr-1].base_sp = stack_ptr;

	// traces removed

	// v14 lambda closure: when a lambda is called via CALLFUNC (not HLL),
	// set struct_page to the enclosing method's object page so PUSHSTRUCTPAGE works.
	// Without this, lambdas inside ArrayExtensions::Select etc. can't access
	// the enclosing class's members (e.g. ExTable.m_keyFormatName).
	if (ain->version >= 14 && call_stack_ptr >= 2
	    && (func_flags[fno] & FUNC_FLAG_LAMBDA)) {
		// Search up the call stack for the nearest frame with a valid struct_page
		for (int fr = call_stack_ptr - 2; fr >= 0; fr--) {
			if (call_stack[fr].struct_page > 0
			    && (size_t)call_stack[fr].struct_page < heap_size) {
				set_struct_page(call_stack[fr].struct_page);
				break;
			}
		}
	}
}

/* Whether slot INDEX of the arguments of script function FNO is a string that
 * function_call will store in the callee's local page. */
static bool is_string_argument(int fno, int index)
{
	if (fno < 0 || fno >= ain->nr_functions)
		return false;
	const struct ain_function *f = &ain->functions[fno];
	return f->address != 0xFFFFFFFF && f->address < ain->code_size
		&& index >= 0 && index < f->nr_args && f->vars[index].type.data == AIN_STRING;
}

/*
 * v14: whether the string that the current instruction (S_MOD, or a CALLHLL
 * that returns a string) is about to push goes straight into a string argument
 * of a script function: the code up to the call only pushes or combines the
 * arguments after it, or returns the string from the function it was made in.
 *
 * function_call takes over the reference of an argument that has the temporary
 * flag and adds one to any other, so a new string without the flag would keep
 * its own reference for good. Every other consumer does the same with that
 * reference whether the flag is set or not, and those that keep the string
 * with the flag (X_ASSIGN, S_ASSIGN) must not get one: a variable lent to a
 * function later would then lose its own reference. So the answer is
 * false for them, and wherever this does not follow the code.
 */
bool vm_string_result_is_argument(void)
{
	if (ain->version < 14 || instr_ptr + 2 > ain->code_size)
		return false;
	int op = get_opcode(instr_ptr);
	if (op != S_MOD && op != CALLHLL)
		return false;
	size_t ip = instr_ptr + instruction_width(op);
	int pos = stack_ptr;	// the stack slot of the string
	int above = 0;		// values pushed after it
	int frame = call_stack_ptr - 1;
	for (int n = 0; n < 64 && ip + 2 <= ain->code_size; n++) {
		op = get_opcode(ip);
		if (op < 0 || op >= NR_OPCODES || ip + instruction_width(op) > ain->code_size)
			return false;
		int arg = instructions[op].nr_args ? LittleEndian_getDW(ain->code, ip + 2) : 0;
		ip += instruction_width(op);
		switch (op) {
		case PUSH:
		case F_PUSH:
		case S_PUSH:
		case PUSHLOCALPAGE:
		case PUSHSTRUCTPAGE:
		case PUSHGLOBALPAGE:
			above++;
			break;
		case REF:
		case ADD:
		case SUB:
		case MUL:
		case S_ADD:
		case S_MOD:
			if (above < 2)
				return false;
			above--;
			break;
		case X_REF:
			if (above < 2 || arg < 1)
				return false;
			above += arg - 2;
			break;
		case A_REF:
		case ITOF:
		case FTOI:
			if (above < 1)
				return false;
			break;
		case JUMP:
			ip = (uint32_t)arg;
			break;
		case CALLFUNC:
			return arg >= 0 && arg < ain->nr_functions
				&& is_string_argument(arg, ain->functions[arg].nr_args - 1 - above);
		case CALLMETHOD: {
			// [object, function, arguments]
			int index = arg - 1 - above;
			int fno_pos = pos - index - 1;
			if (index < 0 || fno_pos < 1)
				return false;
			int fno = stack[fno_pos].i;
			return is_string_argument(fno, index) && ain->functions[fno].nr_args == arg;
		}
		case RETURN: {
			if (above || frame < 1)
				return false;
			const struct function_call *f = &call_stack[frame--];
			if (f->is_delegate_call || f->resumed || f->return_address == VM_RETURN
			    || f->base_sp != pos || f->fno < 0 || f->fno >= ain->nr_functions
			    || ain->functions[f->fno].return_type.data != AIN_STRING)
				return false;
			// a method's result takes the place of its object
			pos -= f->is_method;
			ip = f->return_address;
			break;
		}
		default:
			return false;
		}
	}
	return false;
}

static void function_return(void);

static void method_call(int fno, int return_address)
{
	function_call(fno, return_address);

	if (ain->version >= 14) {
		// v14: struct_page stays on stack below base_sp.
		int struct_page = stack[stack_ptr - 1].i;

		// Skip CDebug methods — their struct state is corrupted (constructor skipped).
		if (func_flags[fno] & FUNC_FLAG_CDEBUG) {
			stack_pop(); // struct_page
			call_stack[call_stack_ptr-1].base_sp = stack_ptr;
			int ret_slots = ain_return_slots_type(&ain->functions[fno].return_type);
			for (int i = 0; i < ret_slots; i++)
				stack_push((union vm_value){.i = 0});
			function_return();
			return;
		}

		// Force-intercept CASTimerManager methods with native implementation.
		// The Manager's struct members are corrupted even when page type is
		// valid, so we must intercept BEFORE the script code runs.
		if (func_flags[fno] & FUNC_FLAG_CASTIMER_MGR) {
			union vm_value native_ret = {.i = 0};
			native_cas_timer_intercept(fno, struct_page, &native_ret);
			stack_pop(); // remove struct_page
			call_stack[call_stack_ptr-1].base_sp = stack_ptr;
			call_stack[call_stack_ptr-1].is_method = false;
			int ret_slots = ain_return_slots_type(&ain->functions[fno].return_type);
			for (int i = 0; i < ret_slots; i++) {
				if (i == 0) stack_push(native_ret);
				else stack_push((union vm_value){.i = 0});
			}
			function_return();
			return;
		}

		// Force-intercept CASTimer instance methods (Get, GetScaled, Reset).
		// CASTimer@Get calls CASTimerManager@GetObject which returns a fake
		// negative struct_page, then calls func#432 on it → crash/garbage.
		// Intercept here: read timer handle from struct field0, compute natively.
		if (func_flags[fno] & FUNC_FLAG_CASTIMER_INST) {
			int handle = 0;
			if (struct_page > 0 && heap_index_valid(struct_page)
				&& heap[struct_page].page && heap[struct_page].page->nr_vars > 0) {
				handle = heap[struct_page].page->values[0].i;
			}
			// Auto-allocate timer handle for uninitialized RCASTimer/CASTimer
			// instances (handle=0). This happens when the CASTimerManager is
			// corrupt and CreateHandle was never properly called.
			if (handle <= 0 && struct_page > 0 && heap_index_valid(struct_page)
				&& heap[struct_page].page && heap[struct_page].page->nr_vars > 0) {
				int h = cas_next_handle++;
				if (h > 0 && h < CAS_TIMER_MAX) {
					clock_gettime(CLOCK_MONOTONIC, &cas_timers[h].epoch);
					cas_timers[h].active = true;
				}
				heap[struct_page].page->values[0].i = h;
				handle = h;
			}
			union vm_value native_ret = {.i = 0};
			native_cas_timer_intercept(fno, -(handle > 0 ? handle : 1), &native_ret);
			stack_pop(); // remove struct_page
			call_stack[call_stack_ptr-1].base_sp = stack_ptr;
			call_stack[call_stack_ptr-1].is_method = false;
			int ret_slots = ain_return_slots_type(&ain->functions[fno].return_type);
			for (int i = 0; i < ret_slots; i++) {
				if (i == 0) stack_push(native_ret);
				else stack_push((union vm_value){.i = 0});
			}
			function_return();
			return;
		}

		bool valid = struct_page > 0 && heap_index_valid(struct_page)
			&& heap[struct_page].type == VM_PAGE  // Must be a page, not a string
			&& heap[struct_page].page && heap[struct_page].page->type == STRUCT_PAGE;

		// v14 wrap unwrap: when struct_page is a wrap page (STRUCT_PAGE with
		// index==-1, nr_vars==1), follow the inner reference in values[0].
		// Wrap pages are created by variable_initval(AIN_WRAP) as a level
		// of indirection. Methods must be called on the inner struct, not
		// the wrap page itself.
		if (valid && heap[struct_page].page->index == -1
			&& heap[struct_page].page->nr_vars == 1) {
			int inner = heap[struct_page].page->values[0].i;
			if (inner > 0 && heap_index_valid(inner)
				&& heap[inner].type == VM_PAGE
				&& heap[inner].page
				&& heap[inner].page->type == STRUCT_PAGE) {
				struct_page = inner;
				stack[stack_ptr - 1].i = inner;
			} else {
				// Inner is null (-1) or invalid: auto-allocate inner struct
				// based on method's struct name.
				int stype = -1;
				const char *fname = ain->functions[fno].name;
				const char *at = fname ? strchr(fname, '@') : NULL;
				if (at && at > fname) {
					size_t len = at - fname;
					char buf[256];
					if (len < sizeof(buf)) {
						memcpy(buf, fname, len);
						buf[len] = '\0';
						stype = ain_get_struct(ain, buf);
					}
				}
				if (stype >= 0 && stype < ain->nr_structures) {
					int new_slot = alloc_struct(stype);
					heap_ref(new_slot);
					heap[struct_page].page->values[0].i = new_slot;
					struct_page = new_slot;
					stack[stack_ptr - 1].i = new_slot;
					}
				valid = struct_page > 0 && heap_index_valid(struct_page)
					&& heap[struct_page].type == VM_PAGE
					&& heap[struct_page].page
					&& heap[struct_page].page->type == STRUCT_PAGE;
			}
		}

		// v14 auto-allocate: when struct_page=0 (null object), allocate a
		// new struct page so the method can execute.  This handles cases
		// where array elements or pool objects weren't properly initialized
		// (e.g. CPartsFunctionSet from CPartsMessageManager pool).
		if (!valid && struct_page <= 0) {
			// Parse struct name from "StructName@MethodName" in function name
			int stype = -1;
			const char *fname = ain->functions[fno].name;
			const char *at = fname ? strchr(fname, '@') : NULL;
			if (at && at > fname) {
				size_t len = at - fname;
				// Check for namespace prefix (e.g. "parts::detail::CPartsFunctionSet")
				// Use the full prefix before @
				char buf[256];
				if (len < sizeof(buf)) {
					memcpy(buf, fname, len);
					buf[len] = '\0';
					stype = ain_get_struct(ain, buf);
				}
			}
			if (stype >= 0 && stype < ain->nr_structures) {
				int new_slot = alloc_struct(stype);
				heap_ref(new_slot);
				stack[stack_ptr - 1].i = new_slot;
				struct_page = new_slot;
				valid = true;
			}
		}

		if (unlikely(!valid)) {
			// Invalid struct_page: pop it, push default return, bail out.
			stack_pop(); // remove struct_page
			call_stack[call_stack_ptr-1].base_sp = stack_ptr;
			call_stack[call_stack_ptr-1].is_method = false; // popped already

			// Try native CASTimer interception for broken instances
			union vm_value native_ret = {.i = 0};
			bool intercepted = native_cas_timer_intercept(fno, struct_page, &native_ret);

			int ret_slots = ain_return_slots_type(&ain->functions[fno].return_type);
			for (int i = 0; i < ret_slots; i++) {
				if (i == 0 && intercepted)
					stack_push(native_ret);
				else if (i == 0 && ain->functions[fno].return_type.data == AIN_STRING)
					stack_push(vm_string_ref(string_ref(&EMPTY_STRING)));
				else
					// Slot 0 is a null guard page that safely absorbs writes
					stack_push((union vm_value){.i = 0});
			}
			function_return();
			return;
		}
		set_struct_page(struct_page);
		call_stack[call_stack_ptr-1].is_method = true;
		// base_sp stays as function_call set it (above struct_page)

		heap[call_stack[call_stack_ptr-1].page_slot].page->local.struct_ptr = struct_page;
		return;
	}

	// Pre-v14: pop struct_page and update base_sp
	int struct_page = stack_pop().i;
	bool valid = struct_page > 0 && heap_index_valid(struct_page)
		&& heap[struct_page].page && heap[struct_page].page->type == STRUCT_PAGE;
	if (unlikely(!valid)) {
		call_stack[call_stack_ptr-1].base_sp = stack_ptr;
		int ret_slots = ain_return_slots_type(&ain->functions[fno].return_type);
		for (int i = 0; i < ret_slots; i++)
			stack_push((union vm_value){.i = 0});
		function_return();
		return;
	}
	set_struct_page(struct_page);
	call_stack[call_stack_ptr-1].base_sp = stack_ptr;
	heap[call_stack[call_stack_ptr-1].page_slot].page->local.struct_ptr = struct_page;
}

static void vm_execute(void);

static union vm_value delegate_copy_argument(union vm_value value, enum ain_data_type type)
{
	// Delegate arguments remain on the caller's stack. A v14 callee local
	// page owns its reference parameters, which variable_fini releases on
	// return. Retain the referenced page, preserving the [page, index] alias.
	// A value handed over (delegate_argument_owned) is copied as A_REF does.
	if (ain->version >= 14) {
		switch (type) {
		case AIN_STRING:
			if (string_index_valid(value.i))
				value.i = vm_string_ref(heap_get_string(value.i));
			break;
		case AIN_STRUCT:
		case AIN_ARRAY_TYPE:
		case AIN_ARRAY:
		case AIN_DELEGATE:
			if (value.i > 0 && page_index_valid(value.i))
				value.i = v14_page_value_ref(value.i);
			break;
		case AIN_REF_TYPE:
		case AIN_WRAP:
		case AIN_IFACE:
			// A wrapped delegate or an interface object is also a
			// borrowed heap value here (0x657430 retains 82 and 89). The
			// callback's local page releases it on return, so it needs its
			// own reference while the caller/optional field still owns it.
			if (value.i > 0 && heap_index_valid(value.i))
				heap_ref(value.i);
			break;
		default:
			break;
		}
	}
	return value;
}

// v14: whether a delegate argument of this type comes with a reference of its
// own, which the call releases at its end (see "v14 argument ownership").
static bool delegate_argument_owned(enum ain_data_type type)
{
	switch (type) {
	case AIN_STRING:
	case AIN_STRUCT:
	case AIN_ARRAY_TYPE:
	case AIN_ARRAY:
	case AIN_DELEGATE:
		return ain->version >= 14;
	default:
		return false;
	}
}

// Trace (XSYS4_STAGE2_TRACE): the delegate in heap slot `slot` is changed, or
// called again, while a DG_CALL is going through it. The stack of a call in
// progress is [..., dg_page, dg_index] below its handler frame's base_sp.
static void delegate_trace_in_call(const char *what, int slot)
{
	static unsigned traced;
	if (!stage2_trace_enabled || traced >= 60 || slot <= 1)
		return;
	for (int i = call_stack_ptr - 1; i >= 0; i--) {
		if (!call_stack[i].is_delegate_call || call_stack[i].base_sp < 2
				|| stack[call_stack[i].base_sp - 2].i != slot)
			continue;
		struct page *dg = heap_get_delegate_page(slot);
		int fno = call_stack[call_stack_ptr-1].fno;
		traced++;
		WARNING("S2 delegate: %s delegate %d during its call (handler fno %d; cursor %d, limit %d, %d entries) in fno %d '%s'",
			what, slot, call_stack[i].fno, dg ? dg->dg.cursor : -1, dg ? dg->dg.limit : -1,
			dg ? dg->nr_vars / 3 : 0, fno,
			fno >= 0 && fno < ain->nr_functions ? display_game0(ain->functions[fno].name) : "?");
		return;
	}
}

static void delegate_call(int dg_no, int return_address)
{
	if (dg_no < 0 || dg_no >= ain->nr_delegates)
		VM_ERROR("Invalid delegate index");
	// stack: [arg0, ..., dg_page, dg_index, [return_value(s)]]
	// v14 2-slot types (AIN_IFACE, AIN_OPTION, AIN_WRAP) use 2 return slots.
	int return_values = delegate_return_slots(&ain->delegates[dg_no].return_type);
	int dg_page = stack_peek(1 + return_values).i;
	int dg_index = stack_peek(0 + return_values).i;
	int obj, fun, env = 0;
	struct page *dg_pg = heap_get_delegate_page(dg_page);
	// v14: the delegate itself knows which entry is next (0x66df92 ->
	// 0x652a30, page.c); the index on the stack only counts the calls.
	// Older engines: the index on the stack.
	bool more = ain->version >= 14
		? delegate_call_next(dg_pg, &obj, &fun, &env)
		: delegate_get(dg_pg, dg_index, &obj, &fun);
	if (more) {
		// Guard: skip invalid function numbers
		if (fun < 0 || fun >= ain->nr_functions) {
			// Pop return value(s) first (like the success path does) so
			// we increment dg_index, not the return value slot.
			for (int i = 0; i < return_values; i++)
				stack_pop();
			// increment dg_index to advance past this entry
			stack[stack_ptr - 1].i++;
			// Push back dummy return value(s) to keep stack balanced
			for (int i = 0; i < return_values; i++)
				stack_push(0);
			return;
		}
		// pop previous return value(s)
		for (int i = 0; i < return_values; i++)
			stack_pop();
		// increment dg_index
		stack[stack_ptr - 1].i++;

		int slot = _function_call(fun, instr_ptr + instruction_width(DG_CALL));
		if (unlikely(slot < 0)) return;
		// Set base_sp so function_return won't destroy delegate stack state
		call_stack[call_stack_ptr-1].base_sp = stack_ptr;
		call_stack[call_stack_ptr-1].is_delegate_call = true;
		call_stack[call_stack_ptr-1].dg_return_slots = return_values;
		// Copy the arguments into the local page: one stack slot per
		// argument variable, as function_call does. A v14 two-slot
		// argument (interface, option, ref int, ...) is followed by a void
		// companion variable, which receives its second slot. The original
		// DG_CALL handler (0x66dce0) takes nr_arguments values off the
		// stack and 0x657430 stores value i in variable i, retaining by the
		// type of variable i. DG_CALLBEGIN pushed delegate_param_slots()
		// slots, which equals nr_arguments for every delegate of the game.
		struct ain_function_type *dg = &ain->delegates[dg_no];
		struct page *local = heap[slot].page;
		if (local) {
			int arg_slots = delegate_param_slots(dg);
			int n = arg_slots;
			if (n > dg->nr_arguments)
				n = dg->nr_arguments;
			if (n > local->nr_vars)
				n = local->nr_vars;
			for (int i = 0; i < n; i++)
				local->values[i] = delegate_copy_argument(stack_peek(arg_slots + 1 - i), dg->variables[i].type.data);
			// An option holding a wrap/interface value is retained like a
			// plain argument of that type (0x657430); decide once its
			// discriminant slot has been copied.
			for (int i = 0; i < n; i++) {
				if (dg->variables[i].type.data == AIN_OPTION
				    && v14_option_arg_retained(&dg->variables[i].type, local->values, i, n))
					v14_retain_arg(local->values[i].i);
			}
		}

		set_struct_page(obj);
		// v14: the closure environment is the entry's 3rd slot.
		call_stack[call_stack_ptr-1].env_page = ain->version >= 14 ? env : 0;
		// v14 lambda closure via delegate: if obj is invalid (-1/0),
		// search up the call stack for the enclosing method's struct_page.
		if (ain->version >= 14 && obj <= 0) {
			if (func_flags[fun] & FUNC_FLAG_LAMBDA) {
				for (int fr = call_stack_ptr - 2; fr >= 0; fr--) {
					if (call_stack[fr].struct_page > 0
					    && (size_t)call_stack[fr].struct_page < heap_size) {
						set_struct_page(call_stack[fr].struct_page);
						break;
					}
				}
			}
		}
		if (ain->version >= 14) {
			struct function_call *frame = &call_stack[call_stack_ptr-1];
			if (heap_index_valid(frame->struct_page)) {
				frame->delegate_obj_ref = frame->struct_page;
				heap_ref(frame->delegate_obj_ref);
			}
			if (heap_index_valid(frame->env_page)) {
				frame->delegate_env_ref = frame->env_page;
				heap_ref(frame->delegate_env_ref);
			}
		}
	} else {
		// Save return value(s) — 2 or 3 slots for v14 multi-slot types
		union vm_value r[RETURN_SLOTS_MAX] = {{0}};
		for (int i = return_values - 1; i >= 0; i--)
			r[i] = stack_pop();
		stack_pop(); // dg_index
		stack_pop(); // dg_page
		uint32_t next = get_argument(1);
		// Pop delegate arguments. Pop exactly delegate_param_slots()
		// values to match DG_CALLBEGIN's push count, and release those
		// that were handed over; the others are borrowed.
		struct ain_function_type *dg = &ain->delegates[dg_no];
		for (int i = delegate_param_slots(dg) - 1; i >= 0; i--) {
			int value = stack_pop().i;
			if (i < dg->nr_arguments && delegate_argument_owned(dg->variables[i].type.data))
				heap_unref(value);
		}
		for (int i = 0; i < return_values; i++)
			stack_push(r[i]);
		instr_ptr = next;
	}
}

/*
 * Diagnostics for engine images (XSYS4_RESUME_TRACE=1; off by default, and
 * then none of this prints and nothing changes). The base frame record
 * stores the function, return address, local page and struct page.
 * v14 images additionally store frame metadata through resume.c.
 * vm_resume_trace prints the runtime frame fields, together with values
 * inferred from call instructions and delegate entries for comparison:
 * the call instruction ending at the return address (CALLMETHOD: a
 * method; DG_CALL: a delegate call and its expected result slots), and
 * the delegate entry naming the frame's function and object (its closure
 * environment, the cursor just past it and the delegate's entries).
 * After a read-back it also prints returns from restored frames.
 * These diagnostics describe the available state without changing it.
 * At any time it reports stack underflows, X_GETENV in a frame
 * without an environment, and returns whose stack does not hold what the
 * function returns (the balance function_return enforces).
 */

struct resume_rule {
	const char *op;
	int matches;	// call opcodes that end at the return address
	int method, dg, dg_ret;
	int dg_page, entry, entries, entry_hits, env;
};

static void resume_rule_frame(int i, struct resume_rule *r)
{
	static const enum opcode ops[] = {
		DG_CALL, CALLMETHOD, CALLFUNC, CALLFUNC2, SH_STRUCTREF_CALLMETHOD_NO_PARAM,
		SH_STRUCTREF2_CALLMETHOD_NO_PARAM, THISCALLMETHOD_NOPARAM, _MSG,
	};
	struct function_call *f = &call_stack[i];
	*r = (struct resume_rule){ .op = "-", .dg_page = -1, .entry = -1, .env = -1 };
	if (i == 0) {
		r->op = "bottom";
	} else if (f->return_address == VM_RETURN) {
		r->op = "c-entry";
	} else {
		for (unsigned k = 0; k < sizeof ops / sizeof ops[0]; k++) {
			int w = instruction_width(ops[k]);
			uint32_t ret = f->return_address;
			if (ret < (uint32_t)w || ret > ain->code_size
			    || LittleEndian_getW(ain->code, ret - w) != ops[k])
				continue;
			if (!r->matches++) {
				r->op = instructions[ops[k]].name;
				r->method = ain->version >= 14 && ops[k] == CALLMETHOD;
				r->dg = ops[k] == DG_CALL;
				if (r->dg) {
					int dg_no = LittleEndian_getDW(ain->code, ret - w + 2);
					r->dg_ret = dg_no >= 0 && dg_no < ain->nr_delegates
						? delegate_return_slots(&ain->delegates[dg_no].return_type) : -1;
				}
			}
		}
	}
	if (!r->dg)
		return;
	for (size_t s = 1; s < heap_size; s++) {
		if (!heap[s].ref || heap[s].type != VM_PAGE || !heap[s].page
		    || heap[s].page->type != DELEGATE_PAGE)
			continue;
		struct page *d = heap[s].page;
		for (int e = 0; e + 2 < d->nr_vars; e += 3) {
			if (d->values[e].i != f->struct_page || d->values[e+1].i != f->fno)
				continue;
			if (!r->entry_hits++) {
				r->dg_page = s;
				r->entry = e / 3;
				r->entries = d->nr_vars / 3;
				r->env = d->values[e+2].i;
			}
		}
	}
}

void vm_resume_trace(const char *tag, const char *path)
{
	if (!resume_trace_on())
		return;
	int in_call = 0;
	for (size_t s = 1; s < heap_size; s++) {
		if (heap[s].ref && heap[s].type == VM_PAGE && heap[s].page
		    && heap[s].page->type == DELEGATE_PAGE && heap[s].page->dg.limit)
			in_call++;
	}
	NOTICE("RTRACE %s path=%s frames=%d sp=%d ip=%zu delegates-in-call=%d underflows=%u unbalanced=%u no-env=%u",
		tag, display_sjis0(path), call_stack_ptr, stack_ptr, instr_ptr, in_call,
		resume_trace_underflows, resume_trace_unbalanced, resume_trace_no_env);
	for (int i = 0; i < call_stack_ptr; i++) {
		struct function_call *f = &call_stack[i];
		struct resume_rule r;
		resume_rule_frame(i, &r);
		int dgp = -1, dgi = -1, cur = -1, lim = -1, phantom = -1;
		if (f->is_delegate_call && f->base_sp >= 2 && f->base_sp <= stack_ptr) {
			dgp = stack[f->base_sp - 2].i;
			dgi = stack[f->base_sp - 1].i;
			struct page *d = heap_index_valid(dgp) && heap[dgp].type == VM_PAGE
				? heap[dgp].page : NULL;
			if (d && d->type == DELEGATE_PAGE) {
				cur = d->dg.cursor;
				lim = d->dg.limit;
			}
		}
		if (f->is_method && f->base_sp >= 1 && f->base_sp <= stack_ptr)
			phantom = stack[f->base_sp - 1].i == f->struct_page;
		int rcur = -1, rlim = -1;
		if (r.dg_page > 0 && heap[r.dg_page].page) {
			rcur = heap[r.dg_page].page->dg.cursor;
			rlim = heap[r.dg_page].page->dg.limit;
		}
		NOTICE("RTRACE %s f=%d fno=%d ret=%d page=%d struct=%d | bs=%d m=%d dg=%d dr=%d env=%d pin=%d,%d"
			" | dgp=%d dgi=%d cur=%d lim=%d phantom=%d | op=%s ops=%d rm=%d rdg=%d rdr=%d"
			" rdgp=%d rentry=%d rentries=%d rhits=%d renv=%d rcur=%d rlim=%d | res=%d pend=%d rpage=%d",
			tag, i, f->fno, (int)f->return_address, f->page_slot, f->struct_page,
			f->base_sp, f->is_method, f->is_delegate_call, f->dg_return_slots, f->env_page,
			f->delegate_obj_ref, f->delegate_env_ref,
			dgp, dgi, cur, lim, phantom,
			r.op, r.matches, r.method, r.dg, r.dg_ret,
			r.dg_page, r.entry, r.entries, r.entry_hits, r.env, rcur, rlim,
			f->resumed, f->dg_resume_pending, f->resume_dg_page);
	}
	if (!strcmp(tag, "load"))
		resume_trace_frames = call_stack_ptr;
}

/*
 * The port's own call frame fields, once an engine image is back.
 *
 * The base image record stores four fields of a frame: function,
 * return address, local page and struct page. v14 loads restore the
 * port's additional runtime fields from optional metadata and the
 * available call opcodes. Images without metadata use the limited
 * fallbacks below; those fallbacks cannot recover every call shape.
 * Metadata also distinguishes supported non-delegate C method entries.
 * Such entries have VM_RETURN rather than a caller bytecode address.
 *
 * - is_method, is_delegate_call, dg_return_slots: the instruction that
 *   ends at the return address in the caller's code, walked from the
 *   caller's start. CALLMETHOD (v14) leaves the object below the
 *   arguments (method_call); DG_CALL identifies a delegate call, whose
 *   delegate type supplies the expected result slots (delegate_call).
 *   Supported C method entries instead use their saved method metadata.
 * - base_sp is not stored. A restored frame derives its base from the
 *   declared result slot count when it returns. For supported v14
 *   delegate results, function_return adapts the handler's result to
 *   the delegate's expected result. Wrap results have no reliable count.
 *   This reconstruction does not prove that every image is balanced.
 *   Frames called above a restored frame use the ordinary return path.
 *   See function_return for the result adaptation and method checks.
 * - env_page and the two references a delegate call holds (delegate_obj_ref
 *   on its object, delegate_env_ref on its environment): written into the
 *   image (resume.c), with the delegate a delegate call goes through and
 *   that delegate's cursor and limit. The references are counted in the
 *   image's heap already (the frame held them when it was written), so
 *   they are taken back as they were and released when the frame returns.
 * - An image with none of that (written by an earlier build): the object
 *   reference is the frame's object, as delegate_call takes it; the
 *   environment is the third slot of the delegate entry for the frame's
 *   object and function, when the delegates of the image have exactly one
 *   such environment (otherwise none,
 *   as before); the cursor and limit are set when the frame returns: the
 *   cursor is the call index below the frame (DG_CALL counts it up with
 *   the cursor), the limit the delegate's entries,
 *   unless the delegate has been called again since (its cursor or limit
 *   is no longer 0: a nested call of a delegate ends the outer one).
 */

// The opcode of the instruction that ends at frame i's return address in
// its caller's code, and its first argument; -1 if there is none.
static int resume_call_opcode(int i, int32_t *arg0)
{
	struct function_call *f = &call_stack[i];
	if (i == 0 || f->return_address == VM_RETURN)
		return -1;
	int caller = call_stack[i-1].fno;
	if (caller < 0 || caller >= ain->nr_functions)
		return -1;
	uint32_t a = ain->functions[caller].address, ret = f->return_address;
	if (a >= ain->code_size || ret > ain->code_size || ret <= a)
		return -1;
	while (a < ret) {
		uint16_t op = LittleEndian_getW(ain->code, a);
		if (op >= NR_OPCODES)
			return -1;
		uint32_t w = instruction_width(op);
		if (a + w == ret) {
			if (arg0)
				*arg0 = instructions[op].nr_args > 0 ? LittleEndian_getDW(ain->code, a + 2) : 0;
			return op;
		}
		a += w;
	}
	return -1;
}

// The delegate frame f goes through, if that is known: [..., dg_page,
// dg_index] are below its base (delegate_call), or the image named it.
static struct page *resume_frame_delegate(struct function_call *f, int *slot)
{
	int s = 0;
	if (f->resumed)
		s = f->resume_dg_page;
	else if (f->base_sp >= 2 && f->base_sp <= stack_ptr)
		s = stack[f->base_sp - 2].i;
	struct page *d = s > 0 && heap_index_valid(s) && heap[s].type == VM_PAGE ? heap[s].page : NULL;
	if (!d || d->type != DELEGATE_PAGE)
		return NULL;
	*slot = s;
	return d;
}

void vm_resume_frame_extra(int i, struct resume_frame_extra *out)
{
	struct function_call *f = &call_stack[i];
	*out = (struct resume_frame_extra) {
		.present = true,
		.fno = f->fno,
		.env_page = f->env_page,
		.delegate_obj_ref = f->delegate_obj_ref,
		.delegate_env_ref = f->delegate_env_ref,
		.c_method_present = true,
		.c_method = f->return_address == VM_RETURN && f->is_method,
	};
	int slot;
	struct page *d;
	if (f->is_delegate_call && (d = resume_frame_delegate(f, &slot))) {
		out->dg_page = slot;
		out->dg_cursor = d->dg.cursor;
		out->dg_limit = d->dg.limit;
	} else if (ain->version >= 14 && !f->is_delegate_call
		   && f->return_address == VM_RETURN && f->is_method)
		out->dg_page = RESUME_C_METHOD_MARKER;
}

// An image without the environment: the one environment that the
// delegate entries for the frame's object and function have, or 0. A
// lambda entry with no object runs on an enclosing frame's object
// (delegate_call), so for a lambda an entry with no object counts too.
static int resume_env_by_entry(struct function_call *f)
{
	int env = 0, found = 0;
	bool lambda = func_flags[f->fno] & FUNC_FLAG_LAMBDA;
	for (size_t s = 1; s < heap_size; s++) {
		if (!heap[s].ref || heap[s].type != VM_PAGE || !heap[s].page
		    || heap[s].page->type != DELEGATE_PAGE)
			continue;
		struct page *d = heap[s].page;
		for (int e = 0; e + 2 < d->nr_vars; e += 3) {
			int obj = d->values[e].i;
			if (d->values[e+1].i != f->fno
			    || (obj != f->struct_page && !(lambda && obj <= 0)))
				continue;
			if (found++ && d->values[e+2].i != env)
				return 0;
			env = d->values[e+2].i;
		}
	}
	return env;
}

void vm_resume_frames_loaded(const struct resume_frame_extra *extra)
{
	if (!ain || ain->version < 14)
		return;
	for (int i = 0; i < call_stack_ptr; i++) {
		struct function_call *f = &call_stack[i];
		int32_t arg0 = 0;
		int op = resume_call_opcode(i, &arg0);
		f->base_sp = 0;
		f->resumed = true;
		f->is_method = ain->version >= 14 && op == CALLMETHOD;
		f->is_delegate_call = op == DG_CALL;
		f->dg_return_slots = f->is_delegate_call && arg0 >= 0 && arg0 < ain->nr_delegates
			? delegate_return_slots(&ain->delegates[arg0].return_type) : 0;
		f->env_page = f->delegate_obj_ref = f->delegate_env_ref = 0;
		f->dg_resume_pending = false;
		f->resume_dg_page = 0;
		const struct resume_frame_extra *x = extra && extra[i].present
			&& extra[i].fno == f->fno ? &extra[i] : NULL;
		if (x) {
			/* RSM keeps its existing seven fields; non-delegate C methods
			 * mark the unused delegate-page field. JSON may also name the
			 * flag explicitly. Old images have neither and are not guessed. */
			bool c_method = x->c_method_present ? x->c_method
				: x->dg_page == RESUME_C_METHOD_MARKER;
			if (!f->is_delegate_call && f->return_address == VM_RETURN && c_method) {
				int object = f->struct_page;
				f->is_method = object > 0 && heap_index_valid(object)
					&& heap[object].type == VM_PAGE && heap[object].page
					&& heap[object].page->type == STRUCT_PAGE;
			}
			int env = x->env_page;
			if (env > 0 && heap_index_valid(env) && heap[env].type == VM_PAGE
			    && heap[env].page && (heap[env].page->type == LOCAL_PAGE
				|| heap[env].page->type == STRUCT_PAGE))
				f->env_page = env;
			if (x->delegate_obj_ref > 0 && heap_index_valid(x->delegate_obj_ref))
				f->delegate_obj_ref = x->delegate_obj_ref;
			if (x->delegate_env_ref > 0 && heap_index_valid(x->delegate_env_ref))
				f->delegate_env_ref = x->delegate_env_ref;
			if (f->is_delegate_call) {
				struct page *d = x->dg_page > 0 && heap_index_valid(x->dg_page)
					&& heap[x->dg_page].type == VM_PAGE ? heap[x->dg_page].page : NULL;
				if (d && d->type == DELEGATE_PAGE) {
					d->dg.cursor = x->dg_cursor;
					d->dg.limit = x->dg_limit;
					f->resume_dg_page = x->dg_page;
				} else {
					f->dg_resume_pending = true;
				}
			}
			continue;
		}
		if (!f->is_delegate_call)
			continue;
		// an image of an earlier build (see above)
		if (heap_index_valid(f->struct_page))
			f->delegate_obj_ref = f->struct_page;
		f->env_page = resume_env_by_entry(f);
		if (heap_index_valid(f->env_page))
			f->delegate_env_ref = f->env_page;
		f->dg_resume_pending = true;
	}
}

void vm_call(int fno, int struct_page)
{
	if (unlikely(fno < 0 || fno >= ain->nr_functions)) return;
	if (unlikely(ain->functions[fno].address >= ain->code_size
			|| ain->functions[fno].address == 0xFFFFFFFF))
		return;
	size_t saved_ip = instr_ptr;
	unsigned long long saved_limit = vm_call_insn_limit;
	vm_call_insn_limit = 0;
	// The caller keeps the arguments it pushed (see function_call).
	function_call_args_borrowed = true;
	if (struct_page < 0) {
		function_call(fno, VM_RETURN);
	} else {
		stack_push(struct_page);
		method_call(fno, VM_RETURN);
	}
	function_call_args_borrowed = false;
	vm_execute();
	vm_call_insn_limit = saved_limit;
	instr_ptr = saved_ip;
}

/*
 * Build a v14 struct at run time the way NEW does when the bytecode names no
 * constructor (vm.c NEW, orig_ctor == -1, outside the allocation phase):
 * create_struct, the no-argument constructors of flagged member structs, then
 * the struct's own no-argument STRT constructor (skipped for CDebug structs).
 * Used by initialized X_A_INIT value arrays and by system.DeserializeStruct
 * for members and elements the destination does not have yet; the native
 * loader (0x679d60 -> 0x679b30(index, 1)) constructs such objects as well.
 * A struct without a STRT constructor is default-initialized the native way
 * (construct_default_members). NEW itself is unchanged; it still leaves such
 * members null. Returns a slot with one reference, or -1.
 */
#define CONSTRUCT_DEFAULT_MAX_DEPTH 16

/*
 * 0x679b30(index, 0) -> 0x656970(member, 0): members of a struct that has no
 * constructor get defaults instead of staying null. Struct members become new
 * objects initialized the same way (their constructors are not called),
 * strings become empty strings, delegates new empty delegates and options
 * none. Arrays, wraps, interfaces and references keep what create_struct set.
 */
static void construct_fill_vtable(struct page *page, struct ain_struct *s)
{
	// 0x679c9e..0x679d05: after the members, a first member named
	// "<vtable>" is resized to the struct's method list and filled with it.
	if (s->nr_members <= 0 || s->nr_vmethods <= 0 || !s->vmethods || page->nr_vars <= 0
	    || !s->members[0].name || strcmp(s->members[0].name, "<vtable>"))
		return;
	int arr = page->values[0].i;
	if (arr <= 0 || !heap_index_valid(arr) || heap[arr].type != VM_PAGE)
		return;
	struct page *old = heap[arr].page;
	if (old && old->nr_vars > 0)
		return; // already filled: leave it alone
	union vm_value dim = { .i = s->nr_vmethods };
	struct page *np = alloc_array(1, &dim, old ? old->a_type : AIN_ARRAY_INT,
				      old ? old->array.struct_type : -1, false);
	for (int k = 0; k < s->nr_vmethods; k++)
		np->values[k].i = s->vmethods[k];
	heap_set_page(arr, np);
	if (old)
		free_page(old);
}

static void construct_default_members(int slot, int struct_type, int depth)
{
	if (depth > CONSTRUCT_DEFAULT_MAX_DEPTH || !heap_index_valid(slot) || !heap[slot].page)
		return;
	struct ain_struct *s = &ain->structures[struct_type];
	struct page *page = heap[slot].page;
	int n = s->nr_members < page->nr_vars ? s->nr_members : page->nr_vars;
	construct_fill_vtable(page, s);
	for (int mi = 0; mi < n; mi++) {
		const struct ain_type *t = &s->members[mi].type;
		switch (t->data) {
		case AIN_STRUCT:
			if (page->values[mi].i == -1 && t->struc >= 0 && t->struc < ain->nr_structures) {
				union vm_value child;
				create_struct(t->struc, &child);
				construct_default_members(child.i, t->struc, depth + 1);
				page->values[mi] = child;
			}
			break;
		case AIN_STRING:
			if (page->values[mi].i == -1)
				page->values[mi] = variable_initval(AIN_STRING);
			break;
		case AIN_DELEGATE:
			if (page->values[mi].i == -1)
				page->values[mi] = variable_initval(AIN_DELEGATE);
			break;
		case AIN_OPTION: {
			// 0x656a44: none is -1 in every slot but the last, which holds
			// the number of option layers (1 for option<T>). option<int>
			// is [value, flag]; option<wrap<iwrap<T>>> is [value, vtable
			// offset, flag]. create_struct left the value at -1, so
			// nothing is owned yet.
			int slots = ss_type_slot_count(t);
			int layers = 0;
			for (const struct ain_type *o = t; o && (o->data == AIN_OPTION
			     || o->data == AIN_UNKNOWN_TYPE_87); o = o->array_type)
				layers++;
			if (slots >= 2 && mi + slots - 1 < n && page->values[mi].i == -1) {
				for (int k = 0; k < slots - 1; k++)
					page->values[mi + k].i = -1;
				page->values[mi + slots - 1].i = layers;
				mi += slots - 1;
			}
			break;
		}
		default:
			break;
		}
	}
}

int vm_construct_struct(int struct_type)
{
	if (ain->version < 14 || struct_type < 0 || struct_type >= ain->nr_structures)
		return -1;
	union vm_value v;
	create_struct(struct_type, &v);
	if (v.i <= 0 || !heap_index_valid(v.i) || !heap[v.i].page)
		return -1;
	struct ain_struct *s = &ain->structures[struct_type];
	if (struct_flags[struct_type] & STRUCT_FLAG_MEMBER_CTOR) {
		for (int mi = 0; mi < s->nr_members; mi++) {
			if (s->members[mi].type.data != AIN_STRUCT)
				continue;
			int mst = s->members[mi].type.struc;
			if (mst < 0 || mst >= ain->nr_structures || ain->structures[mst].constructor <= 0
			    || ain->structures[mst].constructor >= ain->nr_functions
			    || ain->functions[ain->structures[mst].constructor].nr_args != 0)
				continue;
			int member_slot = heap[v.i].page->values[mi].i;
			if (member_slot > 0 && heap_index_valid(member_slot)) {
				heap_ref(member_slot);
				vm_call(ain->structures[mst].constructor, member_slot);
				if (heap_index_valid(member_slot) && heap[member_slot].ref > 1)
					heap_unref(member_slot);
			}
		}
	}
	int ctor = s->constructor;
	if (ctor <= 0 || ctor >= ain->nr_functions)
		construct_default_members(v.i, struct_type, 0);
	if (ctor > 0 && ctor < ain->nr_functions && !(struct_flags[struct_type] & STRUCT_FLAG_CDEBUG)) {
		if (ain->functions[ctor].nr_args == 0) {
			heap_ref(v.i);
			vm_call(ctor, v.i);
			if (v.i > 0 && (size_t)v.i < heap_size && heap[v.i].ref > 1)
				heap_unref(v.i);
		} else {
			static int warned;
			if (warned++ < 8)
				WARNING("vm_construct_struct: constructor of '%s' takes %d arguments; not called",
					display_game0(s->name), ain->functions[ctor].nr_args);
		}
	}
	return heap_index_valid(v.i) ? v.i : -1;
}

unsigned long long vm_call_get_insn_count(void)
{
	return insn_count;
}

// Call a function with args already on the stack, WITHOUT popping them.
// The args are copied into the local page but remain on the stack for
// the bytecode to consume directly (used by v14 HLL callback calling convention).
void vm_call_nopop(int fno, int nargs)
{
	if (unlikely(fno < 0 || fno >= ain->nr_functions)) return;
	struct ain_function *f = &ain->functions[fno];
	// Skip sentinel functions (unimplemented/stub entries)
	if (unlikely(f->address >= ain->code_size || f->address == 0xFFFFFFFF))
		return;
	size_t saved_ip = instr_ptr;
	int slot = _function_call(fno, VM_RETURN);
	if (unlikely(slot < 0)) { instr_ptr = saved_ip; return; }
	call_stack[call_stack_ptr-1].base_sp = stack_ptr;

	// Set struct_page for lambda/method callbacks invoked from HLL functions.
	// For closures (lambdas), X_GETENV accesses struct_page to read captured
	// variables from the enclosing scope.
	extern int hll_func_obj;
	bool is_lambda = (func_flags[fno] & FUNC_FLAG_LAMBDA);
	if (is_lambda) {
		// Lambda closure: struct_page is the 'this' object (for PUSHSTRUCTPAGE),
		// env_page is the parent frame's local page (for X_GETENV closure access).
		if (hll_func_obj >= 0)
			set_struct_page(hll_func_obj);
		if (call_stack_ptr >= 2) {
			call_stack[call_stack_ptr-1].env_page = call_stack[call_stack_ptr-2].page_slot;
		}
	} else if (hll_func_obj >= 0) {
		// Non-lambda method callback: struct_page = the 'this' object
		set_struct_page(hll_func_obj);
	}

	// Copy args from stack to local page WITHOUT popping
	// Stack layout: [arg0, arg1, ..., argN-1] with arg0 at sp-nargs
	for (int i = 0; i < nargs && i < f->nr_args; i++) {
		heap[slot].page->values[i] = stack[stack_ptr - nargs + i];
		// heap_ref for ref types
		switch (f->vars[i].type.data) {
		case AIN_REF_TYPE:
		case AIN_STRING:
		case AIN_STRUCT:
		case AIN_DELEGATE:
		case AIN_ARRAY_TYPE:
		case AIN_ARRAY:
		case AIN_WRAP:
		case AIN_IFACE:
		case AIN_IFACE_WRAP:
			if (heap[slot].page->values[i].i != -1)
				heap_ref(heap[slot].page->values[i].i);
			break;
		default:
			break;
		}
	}
	// Option arguments are [value, flag]: decide once both slots are copied
	// (0x657430 retains a present reference payload, as in function_call).
	// HLL callbacks such as Array.Where/First pass option<wrap<T>> elements
	// to lambdas (ItemStock@ToItem, MapView@GetNode, ...).
	int copied = nargs < f->nr_args ? nargs : f->nr_args;
	for (int i = 0; i < copied; i++) {
		if (f->vars[i].type.data == AIN_OPTION
		    && v14_option_arg_retained(&f->vars[i].type, heap[slot].page->values, i, copied))
			v14_retain_arg(heap[slot].page->values[i].i);
	}

	vm_execute();
	instr_ptr = saved_ip;
}

/*
 * A handler that was running when an image was written returns to its DG_CALL,
 * which releases the handed-over arguments when the call is over. An image of
 * an earlier build has one reference for an argument in both places, the
 * stack and the handler's local page, which gives it back now: the stack gets
 * its own. (In an image of this build a struct that is not copied looks the
 * same and keeps that one reference too many.)
 */
static void resume_delegate_arguments(int page_slot, size_t ret_addr, int base_sp)
{
	size_t at = ret_addr - instruction_width(DG_CALL);
	if (ain->version < 14 || ret_addr > ain->code_size || at >= ret_addr
	    || LittleEndian_getW(ain->code, at) != DG_CALL || !page_index_valid(page_slot))
		return;
	int dg_no = LittleEndian_getDW(ain->code, at + 2);
	if (dg_no < 0 || dg_no >= ain->nr_delegates)
		return;
	struct ain_function_type *dg = &ain->delegates[dg_no];
	struct page *local = heap[page_slot].page;
	int slots = delegate_param_slots(dg), first = base_sp - 2 - slots;
	for (int i = 0; first >= 0 && local && i < slots && i < dg->nr_arguments && i < local->nr_vars; i++) {
		if (delegate_argument_owned(dg->variables[i].type.data)
		    && stack[first + i].i == local->values[i].i)
			heap_ref(local->values[i].i);
	}
}

static void function_return(void)
{
	int trace_raw_sp = stack_ptr;
	int trace_raw_top = stack_ptr > 0 ? stack[stack_ptr-1].i : 0;
	int page_slot = call_stack[call_stack_ptr-1].page_slot;
	size_t ret_addr = call_stack[call_stack_ptr-1].return_address;
	int fno = call_stack[call_stack_ptr-1].fno;

	int base_sp = call_stack[call_stack_ptr-1].base_sp;

	// v14 2-valued types (AIN_IFACE, AIN_OPTION) push 2 slots on return.
	int expected_return = 0;
	if (fno >= 0 && fno < ain->nr_functions)
		expected_return = ain_return_slots_type(&ain->functions[fno].return_type);


	// Enforce stack balance: ensure exactly expected_return values above base_sp.
	bool is_dg = call_stack[call_stack_ptr-1].is_delegate_call;
	int delta = stack_ptr - base_sp;

	// Determine return type for enforcement decisions.
	enum ain_data_type ret_data = (fno >= 0 && fno < ain->nr_functions)
		? ain->functions[fno].return_type.data : AIN_INT;

	// AIN_WRAP: slot count varies and can't be reliably determined from type alone.
	// For non-delegate calls, skip enforcement and trust the bytecode.
	bool skip_enforce = (ret_data == AIN_WRAP && !is_dg);

	// For delegate-called functions: enforce stack balance to match the
	// delegate's expected return count (stored in dg_return_slots).
	// This handles WRAP mismatches: the function may push 2 values but
	// the delegate framework needs exactly dg_return_slots values.
	if (is_dg) {
		int dg_ret = call_stack[call_stack_ptr-1].dg_return_slots;
		if (dg_ret > 0)
			expected_return = dg_ret;
	}

	// A frame read back from an image has no base (vm_resume_frames_loaded):
	// what it returns is on top of the stack, the values below are its
	// caller's. Then a delegate call whose delegate's cursor and limit the
	// image did not have gets them from the stack, before the caller's
	// DG_CALL reads them.
	if (unlikely(call_stack[call_stack_ptr-1].resumed)) {
		struct function_call *rf = &call_stack[call_stack_ptr-1];
		/* A v14 delegate handler can return a different number of slots
		 * from its delegate. Recover the base from the handler's declared
		 * result, then let the existing delegate balance check below adapt
		 * that result to the delegate. Wrap results have no reliable count. */
		int returned = expected_return;
		if (ain->version >= 14 && is_dg && ret_data != AIN_WRAP
		    && fno >= 0 && fno < ain->nr_functions)
			returned = ain_return_slots_type(&ain->functions[fno].return_type);
		base_sp = stack_ptr - returned;
		if (base_sp < 0)
			base_sp = 0;
		/* A saved C method flag is optional metadata. A damaged image may
		 * not have its object at the inferred position; never shift through
		 * a missing or unrelated stack slot in that case. */
		if (rf->is_method && rf->return_address == VM_RETURN
		    && (base_sp < 1 || stack[base_sp - 1].i != rf->struct_page))
			rf->is_method = false;
		rf->base_sp = base_sp;
		delta = stack_ptr - base_sp;
		if (rf->dg_resume_pending && base_sp >= 2) {
			int dgp = stack[base_sp - 2].i;
			struct page *d = heap_index_valid(dgp) && heap[dgp].type == VM_PAGE
				? heap[dgp].page : NULL;
			if (d && d->type == DELEGATE_PAGE && d->dg.cursor <= 0 && d->dg.limit <= 0) {
				d->dg.cursor = stack[base_sp - 1].i;
				d->dg.limit = d->nr_vars / 3;
			}
		}
		rf->dg_resume_pending = false;
		if (is_dg)
			resume_delegate_arguments(page_slot, ret_addr, base_sp);
	}

	if (unlikely(resume_trace != 0) && resume_trace_on()) {
		if (delta != expected_return && !skip_enforce && resume_trace_unbalanced++ < 40)
			NOTICE("RTRACE unbalanced n=%u fno=%d delta=%d expected=%d dg=%d frames=%d",
				resume_trace_unbalanced, fno, delta, expected_return, is_dg, call_stack_ptr);
		if (resume_trace_frames && call_stack_ptr <= resume_trace_frames) {
			NOTICE("RTRACE return f=%d fno=%d sp=%d bs=%d delta=%d expected=%d m=%d dg=%d",
				call_stack_ptr - 1, fno, stack_ptr, base_sp, delta, expected_return,
				call_stack[call_stack_ptr-1].is_method, is_dg);
			resume_trace_frames = call_stack_ptr - 1;
		}
	}

	if (is_dg && delta != expected_return && delta >= 0) {
		if (delta > expected_return) {
			// Too many values: keep only the return value(s) at the top
			union vm_value retvals[RETURN_SLOTS_MAX] = {{0}};
			for (int i = 0; i < expected_return && i < RETURN_SLOTS_MAX; i++)
				retvals[i] = stack[stack_ptr - expected_return + i];
			stack_ptr = base_sp + expected_return;
			for (int i = 0; i < expected_return && i < RETURN_SLOTS_MAX; i++)
				stack[base_sp + i] = retvals[i];
		} else {
			// Too few values: push defaults
			enum ain_data_type rtype = (fno >= 0 && fno < ain->nr_functions)
				? ain->functions[fno].return_type.data : AIN_INT;
			while (stack_ptr < base_sp + expected_return) {
				if (rtype == AIN_STRING)
					stack_push(vm_string_ref(string_ref(&EMPTY_STRING)));
				else
					stack_push((union vm_value){.i = 0});
			}
		}
		delta = expected_return; // updated for downstream checks
	}

	if (!is_dg && !skip_enforce && delta > expected_return) {
		// Too many values: save return value(s) and pop extras.
		union vm_value retvals[RETURN_SLOTS_MAX] = {{0}};
		for (int i = 0; i < expected_return && i < RETURN_SLOTS_MAX; i++)
			retvals[i] = stack[stack_ptr - expected_return + i];
		stack_ptr = base_sp + expected_return;
		for (int i = 0; i < expected_return && i < RETURN_SLOTS_MAX; i++)
			stack[base_sp + i] = retvals[i];
	} else if (!is_dg && !skip_enforce && delta < expected_return) {
		// Too few values: push default return values to fill the gap.
		// CRITICAL: if stack_ptr < base_sp (underflow), jump to base_sp first.
		// Values below base_sp belong to the caller and must NOT be overwritten.
		// Without this, padding zeros corrupt the caller's stack frame.
		if (stack_ptr < base_sp) {
			stack_ptr = base_sp;  // skip caller's values
		}
		while (stack_ptr < base_sp + expected_return) {
			if (ret_data == AIN_STRING)
				stack_push(vm_string_ref(string_ref(&EMPTY_STRING)));
			else
				stack_push((union vm_value){.i = 0});
		}
	}

	// v14 method return: handle the struct_page phantom slot below base_sp.
	// The callee's struct_page was left on the stack (not popped by method_call).
	//
	// ALWAYS consume struct_page: shift return values (if any) down over the
	// struct_page slot and decrement stack_ptr. The calling bytecode does NOT
	// expect struct_page to remain — void methods like setters are followed
	// by DELETE which cleans up a different value (e.g., a duplicated string).
	// Leaving struct_page on stack causes DELETE to unref it incorrectly.
	//
	// Constructors called via NEW are handled separately by the NEW handler
	// which explicitly sets the stack after the constructor returns.
	if (call_stack[call_stack_ptr-1].is_method) {
		int actual_count = stack_ptr - base_sp;
		if (actual_count < 0) actual_count = 0;
		if (actual_count > 0) {
			// Shift return values down to consume struct_page
			for (int i = 0; i < actual_count; i++) {
				stack[base_sp - 1 + i] = stack[base_sp + i];
			}
		}
		stack_ptr--;  // always consume struct_page
	}

	if (unlikely(stage2_trace_enabled) && stage2_trace_frames[call_stack_ptr-1].active) {
		stage2_trace_emit(true, trace_raw_sp, trace_raw_top, expected_return);
		stage2_trace_frames[call_stack_ptr-1].active = false;
	}
	// Decrement call_stack_ptr BEFORE heap_unref so that LIVE_PAGE_FREE
	// protection can check all active frames (including what was the top).
	// The current frame's page_slot is no longer "active" after return.
	if (ret_addr == VM_RETURN && call_stack_ptr > 1)
		vm_call_depth--;
	// Release the keep-alive ref on `this` taken by set_struct_page
	// (upstream 9ed1f52), then the local page, after the frame is popped.
	struct function_call finished_frame = call_stack[call_stack_ptr-1];
	call_stack_ptr--;
	unref_call_frame(&finished_frame);
	instr_ptr = ret_addr;
}

static const SDL_MessageBoxButtonData ok_cancel_buttons[] = {
	{ SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK" },
	{ SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel" },
};

static const SDL_MessageBoxButtonData stop_continue_buttons[] = {
	{ SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Stop" },
	{ 0, 0, "Continue" },
};

/*
 * For the headless probe, which has no window and must not depend on the
 * machine's language; never set otherwise (the probe finds it by name).
 * show stands in for SDL_ShowMessageBox in show_two_button_box(), and with
 * it set vm_ask() asks without a window as well. language and country stand
 * in for the first of the system's preferred locales.
 */
struct {
	int (*show)(const SDL_MessageBoxData *box, int *button);
	const char *language, *country;
} vm_ask_test;

// Shows a modal box with two buttons and stores the ID of the chosen one in
// *button; false when the box could not be shown, which is not an answer.
static bool show_two_button_box(SDL_Window *window, const char *title, const char *text,
		const SDL_MessageBoxButtonData *buttons, int *button)
{
	const SDL_MessageBoxData mbox = {
		SDL_MESSAGEBOX_INFORMATION,
		window,
		title,
		text,
		2,
		buttons,
		NULL
	};
	if (vm_ask_test.show)
		return !vm_ask_test.show(&mbox, button);
	return !SDL_ShowMessageBox(&mbox, button);
}

/*
 * The words of vm_ask() in the user's language. The original shows Windows'
 * own boxes, whose buttons follow the language of the system, and has the
 * question it asks when its window is closed in the executable, in the
 * game's language whatever the system's is. The questions here are ours
 * and are worded differently from the game's own on purpose.
 */
struct ask_words {
	const char *ok, *cancel, *yes, *no, *quit;
	const char *unreadable;	// vm_image_unreadable; %s is the file
	const char *last_box;	// vm_tell, under the text of its last box for a text
};

static const struct ask_words *ask_words_for(const char *lang, const char *country)
{
	static const struct ask_words en = { "OK", "Cancel", "Yes", "No",
		"The game is about to close.\n\nProgress that has not been saved will not be kept. Close it?",
		"The resume data \"%s\" could not be read.\n\nThe game will now close.",
		"The same message will only be written to the log from now on." };
	static const struct ask_words ja = { "OK", "キャンセル", "はい", "いいえ",
		"ゲームを閉じようとしています。\n\nセーブしていない進行状況は保持されません。閉じますか？",
		"再開用のデータ「%s」を読み込めませんでした。\n\nゲームを終了します。",
		"同じメッセージは、これ以降はログにのみ記録されます。" };
	static const struct ask_words zh_hant = { "確定", "取消", "是", "否",
		"即將關閉遊戲。\n\n還沒有存檔的進度不會保留，是否關閉？",
		"無法讀取續玩資料「%s」。\n\n遊戲即將關閉。",
		"同樣的訊息之後只寫進紀錄。" };
	static const struct ask_words zh_hans = { "确定", "取消", "是", "否",
		"即将关闭游戏。\n\n还没有存档的进度不会保留，是否关闭？",
		"无法读取续玩数据「%s」。\n\n游戏即将关闭。",
		"同样的消息之后只写入日志。" };
	if (!strncmp(lang, "ja", 2))
		return &ja;
	if (strncmp(lang, "zh", 2))
		return &en;
	// The script decides where the locale names one, the region otherwise.
	// SDL 2.32 on macOS gives "zh-Hant-TW" as "zh-Hant" and "TW", and
	// "zh-Hant" as "zh" and "Hant".
	if (strstr(lang, "Hans") || !strcmp(country, "Hans"))
		return &zh_hans;
	if (strstr(lang, "Hant") || !strcmp(country, "Hant") || !strcmp(country, "TW")
			|| !strcmp(country, "HK") || !strcmp(country, "MO"))
		return &zh_hant;
	return &zh_hans;
}

static const struct ask_words *ask_words(void)
{
	if (vm_ask_test.language)
		return ask_words_for(vm_ask_test.language, vm_ask_test.country ? vm_ask_test.country : "");
	const struct ask_words *words = ask_words_for("en", "");
#if SDL_VERSION_ATLEAST(2, 0, 14)
	SDL_Locale *locales = SDL_GetPreferredLocales();
	if (locales && locales->language)
		words = ask_words_for(locales->language, locales->country ? locales->country : "");
	SDL_free(locales);
#endif
	return words;
}

/*
 * Asks the user a question with two buttons and waits for the answer: true
 * for OK (or Yes). A NULL text asks whether to quit the game.
 *
 * The original's system.MsgBoxOkCancel (0x728810) is a MessageBoxA on the
 * game window with the game's name as the caption, and so is the question
 * its window procedure asks before it closes (0x4be920).
 *
 * Nobody is asked when XSYS4_AUTO_MSGBOX is "ok" or "cancel", which is then
 * the answer, and when there is no window to put the box on: the answer is
 * OK (SDL would still show a box of its own without a window). The original
 * has such a mode as well: started with the option "C" it shows no box and
 * answers OK (0x4b54af sets the flag that 0x7288be reads).
 *
 * A box that SDL could not show is not an answer either: the caller says
 * what it is taken as. The original takes a failed MessageBoxA, which
 * returns 0, as Cancel and as "do not close".
 */
bool vm_ask(enum vm_ask_type type, const char *text, bool unshown)
{
	const struct ask_words *words = ask_words();
	if (!text)
		text = words->quit;

	// the text on one line, for the log
	char *line = xstrdup(text);
	for (char *p = line; *p; p++) {
		if (*p == '\n')
			*p = ' ';
	}

	const char *automatic = getenv("XSYS4_AUTO_MSGBOX");
	if (automatic && !*automatic)
		automatic = NULL;
	if (automatic && strcmp(automatic, "ok") && strcmp(automatic, "cancel")) {
		WARNING("XSYS4_AUTO_MSGBOX=%s is neither \"ok\" nor \"cancel\"", automatic);
		automatic = NULL;
	}
	SDL_Window *window = gfx_dialog_window();
	if (!automatic && !window && !vm_ask_test.show)
		automatic = "ok";
	if (automatic) {
		NOTICE("Message box answered without asking (%s): %s", automatic, line);
		if (unlikely(input_state_on))
			input_state_box(line, automatic);
		free(line);
		return !strcmp(automatic, "ok");
	}

	const SDL_MessageBoxButtonData buttons[] = {
		{ SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, type == VM_ASK_YES_NO ? words->yes : words->ok },
		{ SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, type == VM_ASK_YES_NO ? words->no : words->cancel },
	};
	char *title = game_to_utf8(config.game_name, strlen(config.game_name));
	int button = 0;
	if (unlikely(input_state_on))
		input_state_box(line, NULL);
	bool shown = show_two_button_box(window, title, text, buttons, &button);
	free(title);
	if (!shown) {
		WARNING("Message box could not be shown (%s), taken as %s: %s", SDL_GetError(),
				unshown ? "ok" : "cancel", line);
		if (unlikely(input_state_on))
			input_state_box(line, unshown ? "ok, not shown" : "cancel, not shown");
		free(line);
		return unshown;
	}
	bool ok = button == 1;
	// The box had the keyboard and the mouse while it was open.
	input_modal_closed();
	NOTICE("Message box answered (%s): %s", ok ? "ok" : "cancel", line);
	if (unlikely(input_state_on))
		input_state_box(line, ok ? "ok" : "cancel");
	free(line);
	return ok;
}

/*
 * Tells the player something in a box with one button (OK, for Return and
 * Escape alike) and waits until it is closed; the program then goes on.
 * text is UTF-8. last_box adds a line under it saying that the same message
 * will only be logged from now on. error picks the error icon instead of
 * the information one. The caption is the game's name, as with vm_ask().
 *
 * The box is shown when vm_ask() would ask; when it would answer by itself
 * (XSYS4_AUTO_MSGBOX, no window) only a line goes to the log. With
 * XSYS4_INPUT_TRACE a line is written when a box opens and when it closes:
 * "S2 box ms= kind= event=shown|closed|failed" (kind as given; not the text).
 */
void vm_tell(const char *kind, const char *text, bool last_box, bool error)
{
	const struct ask_words *words = ask_words();
	char *line = xstrdup(text);
	for (char *p = line; *p; p++) {
		if (*p == '\n')
			*p = ' ';
	}

	const char *automatic = getenv("XSYS4_AUTO_MSGBOX");
	if (automatic && strcmp(automatic, "ok") && strcmp(automatic, "cancel"))
		automatic = NULL;
	SDL_Window *window = gfx_dialog_window();
	if (automatic || (!window && !vm_ask_test.show)) {
		NOTICE("Message box not shown (%s): %s", automatic ? "XSYS4_AUTO_MSGBOX" : "no window", line);
		if (unlikely(input_state_on))
			input_state_box(line, "ok, not shown");
		free(line);
		return;
	}

	char *message = NULL;
	if (last_box) {
		size_t n = strlen(text) + strlen(words->last_box) + 3;
		message = xmalloc(n);
		snprintf(message, n, "%s\n\n%s", text, words->last_box);
	}
	const SDL_MessageBoxButtonData button = {
		SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 1, words->ok
	};
	const char *game = config.game_name ? config.game_name : "";
	char *title = game_to_utf8(game, strlen(game));
	const SDL_MessageBoxData mbox = {
		error ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_INFORMATION,
		window, title, message ? message : text, 1, &button, NULL
	};
	int pressed = 0;
	if (unlikely(input_state_on))
		input_state_box(line, NULL);
	if (unlikely(input_trace()))
		NOTICE("S2 box ms=%u kind=%s event=shown", SDL_GetTicks(), kind);
	bool shown = vm_ask_test.show ? !vm_ask_test.show(&mbox, &pressed) : !SDL_ShowMessageBox(&mbox, &pressed);
	free(title);
	free(message);
	if (unlikely(input_trace()))
		NOTICE("S2 box ms=%u kind=%s event=%s", SDL_GetTicks(), kind, shown ? "closed" : "failed");
	if (shown) {
		// The box had the keyboard and the mouse while it was open.
		input_modal_closed();
		NOTICE("Message box shown: %s", line);
	} else {
		WARNING("Message box could not be shown (%s): %s", SDL_GetError(), line);
	}
	if (unlikely(input_state_on))
		input_state_box(line, shown ? "ok" : "ok, not shown");
	free(line);
}

/*
 * An engine image (system.ResumeLoad) that cannot be read back: the player
 * is told which file it is, in a box with one button, and the program ends
 * the way system.Exit ends it (vm_exit). The words are the port's own.
 *
 * In the original's executable (the release this port runs; others were
 * not compared), ResumeLoad (0x672960) calls 0x668d30 when the read fails
 * for any reason but a function checksum that does not match, and pushes no
 * result. 0x668d30 shows a message box naming the file and clears the VM's
 * run flag, so the script does not go on, unless a field of the VM is 2
 * (0x668d5c; what that state is was not read), when it does neither. A
 * checksum that does not match goes instead to the box system.Error shows
 * (0x668e90), after which the original can go back to the script or, when
 * the player chooses to end there, stop.
 * The port ends the program in that case too (the port's own handling).
 *
 * The box is shown when vm_ask() would ask; when it would answer by itself
 * (XSYS4_AUTO_MSGBOX, no window) the text only goes to the log.
 */
_Noreturn void vm_image_unreadable(const char *path)
{
	const struct ask_words *words = ask_words();
	char *name = game_to_utf8(path ? path : "", path ? strlen(path) : 0);
	size_t n = strlen(words->unreadable) + strlen(name) + 1;
	char *text = xmalloc(n);
	snprintf(text, n, words->unreadable, name);
	free(name);
	char *line = xstrdup(text);
	for (char *p = line; *p; p++) {
		if (*p == '\n')
			*p = ' ';
	}

	const char *automatic = getenv("XSYS4_AUTO_MSGBOX");
	if (automatic && strcmp(automatic, "ok") && strcmp(automatic, "cancel"))
		automatic = NULL;
	SDL_Window *window = gfx_dialog_window();
	if (automatic || (!window && !vm_ask_test.show)) {
		WARNING("Message box not shown: %s", line);
	} else {
		const SDL_MessageBoxButtonData button = {
			SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 1, words->ok
		};
		const char *game = config.game_name ? config.game_name : "";
		char *title = game_to_utf8(game, strlen(game));
		const SDL_MessageBoxData mbox = { SDL_MESSAGEBOX_ERROR, window, title, text, 1, &button, NULL };
		int pressed = 0;
		bool shown = vm_ask_test.show ? !vm_ask_test.show(&mbox, &pressed) : !SDL_ShowMessageBox(&mbox, &pressed);
		free(title);
		if (shown)
			NOTICE("Message box shown: %s", line);
		else
			WARNING("Message box could not be shown (%s): %s", SDL_GetError(), line);
	}
	free(line);
	free(text);
	vm_exit(1);
}

static struct string *get_func_stack_name(int index)
{
	int i = call_stack_ptr - (1 + index);
	if (i < 0 || i >= call_stack_ptr) {
		return string_ref(&EMPTY_STRING);
	}
	struct function_call *call = &call_stack[i];
	struct ain_function *fun = &ain->functions[call->fno];
	return cstr_to_string(fun->name);
}

static void system_call(enum syscall_code code)
{
	switch (code) {
	case SYS_EXIT: {// system.Exit(int nResult)
		vm_exit(stack_pop().i);
		break;
	}
	case SYS_GLOBAL_SAVE: { // system.GlobalSave(string szKeyName, string szFileName)
		int filename = stack_pop().i;
		int keyname = stack_pop().i;
		stack_push(save_globals(heap_get_string(keyname)->text, heap_get_string(filename)->text, NULL, NULL));
		heap_unref(filename);
		heap_unref(keyname);
		break;
	}
	case SYS_GLOBAL_LOAD: { // system.GlobalLoad(string szKeyName, string szFileName)
		int filename = stack_pop().i;
		int keyname = stack_pop().i;
		stack_push(load_globals(heap_get_string(keyname)->text, heap_get_string(filename)->text, NULL, NULL));
		heap_unref(filename);
		heap_unref(keyname);
		break;
	}
	case SYS_LOCK_PEEK: // system.LockPeek(void)
	case SYS_UNLOCK_PEEK: {// system.UnlockPeek(void)
		stack_push(1);
		break;
	}
	case SYS_RESET: {
		vm_reset();
		break;
	}
	case SYS_OUTPUT: {// system.Output(string szText)
		struct string *str = stack_peek_string(0);
		log_message("stdout", "%s", display_sjis0(str->text));
		// XXX: caller S_POPs
		break;
	}
	case SYS_MSGBOX: {
		struct string *str = stack_peek_string(0);
		char *utf = game_to_utf8(str->text, str->size);
		SDL_ShowSimpleMessageBox(0, "xsystem4", utf, NULL);
		free(utf);
		// XXX: caller S_POPs
		break;
	}
	case SYS_MSGBOX_OK_CANCEL: {
		int result = 0;
		struct string *str = stack_peek_string(0);
		char *utf = game_to_utf8(str->text, str->size);
		if (!show_two_button_box(NULL, "xsystem4", utf, ok_cancel_buttons, &result)) {
			WARNING("Error displaying message box");
		}
		free(utf);
		heap_unref(stack_pop().i);
		stack_push(result);
		break;
	}
	case SYS_RESUME_SAVE: {
		union vm_value *success = stack_pop_var();
		struct string *filename = stack_peek_string(0);
		struct string *keyname = stack_peek_string(1);
		success->i = vm_save_image(keyname->text, filename->text);
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(1);
		break;
	}
	case SYS_RESUME_LOAD: {
		int filename_slot = stack_pop().i;
		int key_slot = stack_pop().i;
		// Read back: the VM goes on from the save, result false (the strings
		// went with the old heap). Not read (a version the port does not read):
		// no result (void in libsys4's system call table), strings released.
		if (vm_load_image(heap_get_string(key_slot)->text, heap_get_string(filename_slot)->text))
			stack_push(0);
		else { heap_unref(filename_slot); heap_unref(key_slot); }
		break;
	}
	case SYS_EXISTS_FILE: { // system.ExistsFile(string szFileName)
		int str = stack_pop().i;
		char *path = gamedir_path(heap_get_string(str)->text);
		int len = strlen(path);
		// Return true for directories, but false if the path ends with a directory separator.
		if (len > 0 && (path[len-1] == '/' || path[len-1] == '\\')) {
			stack_push(0);
		} else {
			stack_push(file_exists(path));
		}
		heap_unref(str);
		free(path);
		break;
	}
	case SYS_OPEN_WEB: {
#if !SDL_VERSION_ATLEAST(2, 0, 14)
		WARNING("SDL_OpenURL not available");
#else
		struct string *url = stack_peek_string(0);
		if (SDL_OpenURL(url->text) < 0) {
			WARNING("SDL_OpenURL failed: %s", SDL_GetError());
		}
#endif
		heap_unref(stack_pop().i);
		break;
	};
	case SYS_GET_SAVE_FOLDER_NAME: {// system.GetSaveFolderName(void)
		if (config.save_dir) {
			char *sjis = utf8_to_game(config.save_dir, strlen(config.save_dir));
			stack_push_string(make_string(sjis, strlen(sjis)));
			free(sjis);
		} else {
			stack_push_string(string_ref(&EMPTY_STRING));
		}
		break;
	}
	case SYS_GET_TIME: {// system.GetTime(void)
		stack_push(vm_time());
		break;
	}
	case SYS_GET_GAME_NAME: {// system.GetGameName(void)
		stack_push_string(make_string(config.game_name, strlen(config.game_name)));
		break;
	}
	case SYS_ERROR: {// system.Error(string szText)
		int result = 0;
		struct string *str = stack_peek_string(0);
		char *utf = game_to_utf8(str->text, str->size);
		sys_warning("*GAME ERROR*: %s\n", utf);
		const SDL_MessageBoxData mbox = {
			SDL_MESSAGEBOX_ERROR,
			NULL,
			"Game Error - xsystem4",
			utf,
			SDL_arraysize(stop_continue_buttons),
			stop_continue_buttons,
			NULL
		};
		if (SDL_ShowMessageBox(&mbox, &result)) {
			WARNING("Error displaying message box");
		}
		free(utf);
		if (result == 1) {
			// stop execution
			vm_exit(1);
		}
		// XXX: caller S_POPs
		break;
	}
	case SYS_EXISTS_SAVE_FILE: {
		int slot = stack_pop().i;
		char *path = savedir_path(heap_get_string(slot)->text);
		stack_push(file_exists(path));
		heap_unref(slot);
		free(path);
		break;
	}
	case SYS_IS_DEBUG_MODE: {// system.IsDebugMode(void)
		stack_push(0);
		break;
	}
	case SYS_GET_FUNC_STACK_NAME: { // system.GetFuncStackName(int nIndex)
		stack_push_string(get_func_stack_name(stack_pop().i));
		break;
	}
	case SYS_PEEK: {// system.Peek(void)
		handle_events();
		break;
	}
	case SYS_SLEEP: {// system.Sleep(int nSleep)
		int ms = stack_pop().i;
		vm_sleep(ms);
		break;
	}
	case SYS_RESUME_READ_COMMENT: {// system.ResumeReadComment(string szKeyName, string szFileName, ref array@string aszComment)
		int success;
		int comment = stack_pop().i;
		int filename = stack_pop().i;
		int keyname = stack_pop().i;
		// FIXME: free ref'd array if allocated
		heap_set_page(comment, vm_load_image_comments(heap_get_string(keyname)->text,
							      heap_get_string(filename)->text,
							      &success));
		heap_unref(filename);
		heap_unref(keyname);
		stack_push(success);
		break;
	}
	case SYS_RESUME_WRITE_COMMENT: { // system.ResumeWriteComment(string szKeyName, string szFileName, ref array@string aszComment)
		int comment = stack_pop().i;
		int filename = stack_pop().i;
		int keyname = stack_pop().i;
		stack_push(vm_write_image_comments(heap_get_string(keyname)->text,
						   heap_get_string(filename)->text,
						   heap_get_page(comment)));
		heap_unref(filename);
		heap_unref(keyname);
		break;
	}
	case SYS_GROUP_SAVE: { // system.GroupSave(string szKeyName, string szFileName, string szGroupName, ref int nNumofLoad)
		union vm_value *n = stack_pop_var();
		int groupname = stack_pop().i;
		int filename = stack_pop().i;
		int keyname = stack_pop().i;
		stack_push(save_globals(heap_get_string(keyname)->text,
				      heap_get_string(filename)->text,
				      heap_get_string(groupname)->text,
				      &n->i));
		heap_unref(groupname);
		heap_unref(filename);
		heap_unref(keyname);
		break;
	}
	case SYS_GROUP_LOAD: { // system.GroupLoad(string szKeyName, string szFileName, string szGroupName, ref int nNumofLoad)
		union vm_value *n = stack_pop_var();
		int groupname = stack_pop().i;
		int filename = stack_pop().i;
		int keyname = stack_pop().i;
		stack_push(load_globals(heap_get_string(keyname)->text,
					heap_get_string(filename)->text,
					heap_get_string(groupname)->text,
					&n->i));
		heap_unref(groupname);
		heap_unref(filename);
		heap_unref(keyname);
		break;
	}
	case SYS_DELETE_SAVE_FILE: { // system.DeleteSaveFile(string szFileName)
		int filename = stack_pop().i;
		stack_push(delete_save_file(heap_get_string(filename)->text));
		heap_unref(filename);
		break;
	}
	case SYS_EXIST_FUNC: { // system.ExistFunc(string szFuncName)
		int funcname = stack_pop().i;
		stack_push(ain_get_function(ain, heap_get_string(funcname)->text) > 0);
		heap_unref(funcname);
		break;
	}
	case SYS_COPY_SAVE_FILE: { // system.CopySaveFile(string szDestFileName, string szSourceFileName)
		int src = stack_pop().i;
		int dst = stack_pop().i;
		char *u_src = savedir_path(heap_get_string(src)->text);
		char *u_dst = savedir_path(heap_get_string(dst)->text);
		stack_push(file_copy(u_src, u_dst));
		free(u_src);
		free(u_dst);
		heap_unref(src);
		heap_unref(dst);
		break;
	}
	default:
		// xsystem4-specific system calls (used for hacks)
		switch ((enum vm_extra_syscall)code) {
		case VM_XSYS_KEY_IS_DOWN:
			stack_push(key_is_down(stack_pop().i));
			break;
		default:
			VM_ERROR("Unimplemented syscall: 0x%X", code);
		}
	}
}

uint32_t get_switch_address(int no, int val)
{
	struct ain_switch *s = &ain->switches[no];
	for (int i = 0; i < s->nr_cases; i++) {
		if (s->cases[i].value == val)
			return s->cases[i].address;
	}
	if (s->default_address > 0)
		return s->default_address;
	else
		return instr_ptr + instruction_width(SWITCH);
}

uint32_t get_strswitch_address(int no, struct string *str)
{
	struct ain_switch *s = &ain->switches[no];
	for (int i = 0; i < s->nr_cases; i++) {
		if (!strcmp(str->text, ain->strings[s->cases[i].value]->text)) {
			return s->cases[i].address;
		}
	}
	if (s->default_address > 0)
		return s->default_address;
	else
		return instr_ptr + instruction_width(STRSWITCH);
}

static void echo_message(int i)
{
	NOTICE("MSG %d: %s", i, display_sjis0(ain->messages[i]->text));
}

static inline __attribute__((always_inline)) enum opcode execute_instruction(enum opcode opcode)
{
	if (unlikely(stage2_trace_enabled) && call_stack_ptr > 0
	    && stage2_trace_frames[call_stack_ptr-1].pending) {
		stage2_trace_frames[call_stack_ptr-1].pending = false;
		stage2_trace_frames[call_stack_ptr-1].active = true;
		stage2_trace_emit(false, 0, 0, 0);
	}
	switch (opcode) {
	//
	// --- Stack Management ---
	//
	case PUSH: {
		stack_push(get_argument(0));
		break;
	}
	case POP: {
		stack_pop();
		break;
	}
	case F_PUSH: {
		stack_push(get_argument_float(0));
		break;
	}
	case REF: {
		// Dereference a reference to a value.
		stack_push(stack_pop_var()->i);
		break;
	}
	case REFREF: {
		// Dereference a reference to a reference.
		union vm_value *ref = stack_pop_var();
		stack_push(ref[0].i);
		stack_push(ref[1].i);
		break;
	}
	case DUP: {
		// A -> AA
		stack_push(stack_peek(0).i);
		break;
	}
	case DUP2: {
		// AB -> ABAB
		int a = stack_peek(1).i;
		int b = stack_peek(0).i;
		stack_push(a);
		stack_push(b);
		break;
	}
	case DUP_X2: {
		// ABC -> CABC
		int a = stack_peek(2).i;
		int b = stack_peek(1).i;
		int c = stack_peek(0).i;
		stack_set(2, c);
		stack_set(1, a);
		stack_set(0, b);
		stack_push(c);
		break;
	}
	case DUP2_X1: {
		// ABC -> BCABC
		int a = stack_peek(2).i;
		int b = stack_peek(1).i;
		int c = stack_peek(0).i;
		stack_set(2, b);
		stack_set(1, c);
		stack_set(0, a);
		stack_push(b);
		stack_push(c);
		break;
	}
	case DUP_U2: {
		// AB -> ABA
		stack_push(stack_peek(1).i);
		break;
	}
	case SWAP: {
		int a = stack_peek(1).i;
		stack_set(1, stack_peek(0));
		stack_set(0, a);
		break;
	}
	//
	// --- Variables ---
	//
	case PUSHGLOBALPAGE: {
		stack_push(global_page_slot);
		break;
	}
	case PUSHLOCALPAGE: {
		stack_push(local_page_slot());
		break;
	}
	case PUSHSTRUCTPAGE: {
		int sp_slot = struct_page_slot();
		stack_push((union vm_value){.i = sp_slot});
		break;
	}
	case ASSIGN:
	case F_ASSIGN: {
		union vm_value val = stack_pop();
		if (ain->version < 11) {
			// Match upstream e8bd5ab's store-only assignment. AIN v5
			// measurements support this; v11-v13 remain on the prior
			// path because their X_ instruction ownership is unverified.
			stack_pop_var()[0] = val;
			stack_push(val);
			break;
		}
		// Peek at var ref for type-aware ref counting
		int32_t assign_pidx = stack_peek(0).i;
		int32_t assign_hidx = stack_peek(1).i;
		union vm_value *assign_var = stack_pop_var();
		if (assign_var && assign_var != dummy_var &&
		    heap_index_valid(assign_hidx) && heap[assign_hidx].type == VM_PAGE &&
		    heap[assign_hidx].page) {
			struct page *assign_page = heap[assign_hidx].page;
			enum ain_data_type assign_vtype = variable_type(assign_page, assign_pidx, NULL, NULL);
			if (assign_vtype == AIN_OPTION && variable_option_is_value(assign_page, assign_pidx))
				assign_vtype = AIN_INT; // plain value payload: no ref counting
			switch (assign_vtype) {
			case AIN_STRING:
			case AIN_STRUCT:
			case AIN_DELEGATE:
			case AIN_FUNC_TYPE:
			case AIN_ARRAY_TYPE:
			case AIN_ARRAY:
			case AIN_WRAP:
			case AIN_IFACE_WRAP:
			case AIN_OPTION:
			case AIN_REF_TYPE:
			case AIN_IFACE: {
				int old_slot = assign_var[0].i;
				if (val.i > 0 && heap_index_valid(val.i))
					heap_ref(val.i);
				if (old_slot > 0 && heap_index_valid(old_slot))
					heap_unref(old_slot);
				break;
			}
			default:
				break;
			}
		}
		assign_var[0] = val;
		stack_push(val);
		break;
	}
	case SH_GLOBALREF: { // VARNO
		stack_push(global_get(get_argument(0)).i);
		break;
	}
	case SH_LOCALREF: { // VARNO
		stack_push(local_get(get_argument(0)).i);
		break;
	}
	case _EOF: // In Ain v0, opcode 0x62 is not EOF but SH_STRUCTREF
		if (ain->version != 0)
			VM_ERROR("Illegal opcode: 0x%04x", opcode);
		// fallthrough
	case SH_STRUCTREF: { // VARNO
		stack_push(member_get(get_argument(0)));
		break;
	}
	case SH_LOCALASSIGN: { // VARNO, VALUE
		local_set(get_argument(0), get_argument(1));
		break;
	}
	case SH_LOCALINC: { // VARNO
		int varno = get_argument(0);
		local_set(varno, local_get(varno).i+1);
		break;
	}
	case SH_LOCALDEC: { // VARNO
		int varno = get_argument(0);
		local_set(varno, local_get(varno).i-1);
		break;
	}
	case SH_LOCALDELETE: {
		int slot = local_get(get_argument(0)).i;
		if (slot != -1) {
			heap_unref(slot);
			local_set(get_argument(0), -1);
		}
		break;
	}
	case SH_LOCALCREATE: { // VARNO, STRUCTNO
		create_struct(get_argument(1), local_ptr(get_argument(0)));
		break;
	}
	case R_ASSIGN: {
		int src_var = stack_pop().i;
		int src_page = stack_pop().i;
		int dst_var = stack_pop().i;
		struct page *dst = heap_get_page(stack_pop().i);
		page_set_var(dst, dst_var, src_page);
		page_set_var(dst, dst_var+1, src_var);
		stack_push(src_page);
		stack_push(src_var);
		break;
	}
	case R_EQUALE: {
		int rhs_var = stack_pop().i;
		int rhs_page = stack_pop().i;
		int lhs_var = stack_pop().i;
		int lhs_page = stack_pop().i;
		stack_push(lhs_page == rhs_page && lhs_var == rhs_var ? 1 : 0);
		break;
	}
	case R_NOTE: {
		int rhs_var = stack_pop().i;
		int rhs_page = stack_pop().i;
		int lhs_var = stack_pop().i;
		int lhs_page = stack_pop().i;
		stack_push(lhs_page == rhs_page && lhs_var == rhs_var ? 0 : 1);
		break;
	}
	case NEW: {
		union vm_value v;
		int new_sp_before = stack_ptr;
		if (ain->version >= 11) {
			int struct_type = get_argument(0);
			int ctor_func = get_argument(1);
			int orig_ctor = ctor_func;  // track original bytecode value
			// Determine effective constructor BEFORE allocating.
			// v14: NEW x, -1 means "no explicit ctor in bytecode" — use the
			// STRT-defined one, in the alloc function too. The original
			// (0x66bb90) allocates and runs the struct's own constructor
			// right there (0x679b30(type, 1) -> 0x669cb0) whenever the
			// operand is negative, and the alloc function "0" is just the
			// first function it runs: nothing constructs the globals after
			// it. (This VM used to leave such objects unconstructed during
			// the alloc function and run every global's no-argument
			// constructor afterwards, which also reset the globals the
			// alloc function had built with NEW x, ctor and the ones it
			// had filled from function results: BattleBackground::Size
			// became (0, 0).)
			// Before v14 nothing changes: init_struct calls the constructor at
			// the NEW and vm_init_globals runs init_struct on every struct
			// global once more (upstream behaviour).
			{
				int strt_ctor = (struct_type >= 0 && struct_type < ain->nr_structures)
					? ain->structures[struct_type].constructor : -99;
				bool allow = (ain->version >= 14) || !vm_in_alloc_phase;
				if (ctor_func <= 0 && strt_ctor > 0 && allow) {
					ctor_func = strt_ctor;
				}
			}
			// Allocate the struct. In v14 create_struct equals alloc_struct:
			// init_struct calls constructors only before v14, and a struct
			// member stays -1 until the constructor's bytecode makes it.
			create_struct(struct_type, &v);
			// v14: call no-arg STRT constructors for member structs.
			// alloc_struct creates nested struct pages but doesn't call
			// constructors (e.g. RCASTimer@0 which registers with its
			// manager singleton). Only check struct types that have
			// members needing construction (precomputed in struct_flags).
			if (ain->version >= 14 && struct_type >= 0
			    && struct_type < ain->nr_structures
			    && (struct_flags[struct_type] & STRUCT_FLAG_MEMBER_CTOR)
			    && v.i > 0 && heap_index_valid(v.i) && heap[v.i].page) {
				struct ain_struct *s = &ain->structures[struct_type];
				for (int mi = 0; mi < s->nr_members; mi++) {
					if (s->members[mi].type.data == AIN_STRUCT) {
						int mst = s->members[mi].type.struc;
						if (mst >= 0 && mst < ain->nr_structures
						    && ain->structures[mst].constructor > 0
						    && ain->functions[ain->structures[mst].constructor].nr_args == 0) {
							int member_slot = heap[v.i].page->values[mi].i;
							if (member_slot > 0 && heap_index_valid(member_slot)) {
								heap_ref(member_slot);
								vm_call(ain->structures[mst].constructor, member_slot);
								if (heap_index_valid(member_slot) && heap[member_slot].ref > 1)
									heap_unref(member_slot);
							}
						}
					}
				}
			}
			if (ctor_func > 0 && ain->version >= 14) {
				// Skip known-broken constructors (debug features with corrupted struct state)
				if (struct_type >= 0 && struct_type < ain->nr_structures
				    && (struct_flags[struct_type] & STRUCT_FLAG_CDEBUG)) {
					stack_push(v);
					break;
				}
				int nr_ctor_args = ain->functions[ctor_func].nr_args;
				// Case 1: Resolved from bytecode -1 → STRT constructor (no args on stack).
				// Use vm_call for clean stack management — it pushes struct_page,
				// method_call sets up the frame, function_return consumes struct_page.
				// Net stack effect: zero. Then we push v as the NEW result.
				if (orig_ctor == -1) {
					heap_ref(v.i);
					vm_call(ctor_func, v.i);
					if (v.i > 0 && (size_t)v.i < heap_size && heap[v.i].ref > 1)
						heap_unref(v.i);
					stack_push(v);
					break;
				}
				// Case 2: Explicit constructor in bytecode — args are on the stack.
				// Save args, insert struct_page below, call via method_call.
				union vm_value saved[64];
				for (int i = nr_ctor_args - 1; i >= 0; i--) {
					saved[i] = stack_pop();
				}
				stack_push(v);
				for (int i = 0; i < nr_ctor_args; i++) {
					stack_push(saved[i]);
				}
				heap_ref(v.i);
				size_t saved_ip = instr_ptr;
				method_call(ctor_func, VM_RETURN);
				vm_execute();
				instr_ptr = saved_ip;
				if (v.i > 0 && (size_t)v.i < heap_size && heap[v.i].ref > 1) {
					heap_unref(v.i);
				}
				{
					int expected_sp = new_sp_before - nr_ctor_args + 1;
					stack_ptr = expected_sp;
					stack[stack_ptr - 1] = v;
				}
				break;
			}
		} else {
			create_struct(stack_pop().i, &v);
		}
		stack_push(v);
		break;
	}
	case DELETE: {
		int slot = stack_pop().i;
		if (slot != -1)
			heap_unref(slot);
		break;
	}
	case SP_INC: {
		heap_ref(stack_pop().i);
		break;
	}
	case OBJSWAP: {
		if (ain->version < 11)
			stack_pop(); // pre-v11: type on stack
		// v11+: type in bytecode arg (get_argument(0)), ignored
		union vm_value *b = stack_pop_var();
		union vm_value *a = stack_pop_var();
		union vm_value tmp = *a;
		*a = *b;
		*b = tmp;
		break;
	}
	//
	// --- Control Flow ---
	//
	case CALLFUNC: {
		int _fno = get_argument(0);
		// v14 MSG: let the game's native R and A functions handle
		// message display.  The engine overlay is kept as a visual
		// fallback (drawn during gfx_swap) but does not block or
		// skip any game code.
		if (ain->version >= 14 && ain->msgf < 0 && vm_msg_fn_R >= 0) {
			if (_fno == vm_msg_fn_R) {
				vm_msg_handle_R();
				// Let game's R run too (it does window management)
			} else if (_fno == vm_msg_fn_A) {
				// Clear overlay lines so they don't persist over
				// the native message window.
				for (int _i = 0; _i < vm_msg_line_count; _i++)
					free(vm_msg_lines[_i]);
				vm_msg_line_count = 0;
				// Let game's A run normally
			}
		}
		// --skip-title: bypass SceneLogo and SceneTitle
		if (config.skip_title && _fno >= 0 && _fno < ain->nr_functions
				&& ain->functions[_fno].name) {
			bool _skip = false;
			int _retval = 0;
			bool _has_ret = false;
			if (func_flags[_fno] & FUNC_FLAG_SKIP_TITLE) {
				if (strstr(ain->functions[_fno].name, "RunResult<SceneTitle")) {
					_skip = true; _has_ret = true; _retval = 0;
				} else {
					_skip = true; _has_ret = false;
				}
			}
			if (_skip) {
				// Pop arguments that were pushed for this call
				struct ain_function *_f = &ain->functions[_fno];
				for (int _a = _f->nr_args - 1; _a >= 0; _a--) {
					stack_pop();
					// 2-slot types need an extra pop
					switch (_f->vars[_a].type.data) {
					case AIN_REF_INT: case AIN_REF_FLOAT: case AIN_REF_BOOL:
					case AIN_REF_LONG_INT: case AIN_REF_STRING:
					case AIN_REF_STRUCT: case AIN_REF_ARRAY_TYPE:
					case AIN_REF_DELEGATE: case AIN_REF_HLL_PARAM:
					case AIN_IFACE: case AIN_IFACE_WRAP: case AIN_OPTION:
						stack_pop(); break;
					default: break;
					}
				}
				if (_has_ret)
					stack_push((union vm_value){.i = _retval});
				instr_ptr += instruction_width(CALLFUNC);
				break;
			}
			// ADV scenes now handled by ADVEngine stub (NumofStep=0 → empty loop)
		}
		if (_fno >= 0 && _fno < ain->nr_functions
				&& (ain->functions[_fno].address == 0xFFFFFFFF
				    || ain->functions[_fno].address >= ain->code_size)) {
			// Sentinel function: skip call, push default return value.
			// Cannot use function_call + function_return because
			// _function_call rejects sentinels → function_return
			// would unwind the wrong frame.
			int ret = ain_return_slots_type(&ain->functions[_fno].return_type);
			for (int i = 0; i < ret; i++)
				stack_push((union vm_value){.i = (i == 0) ? -1 : 0});
		} else {
			function_call(_fno, instr_ptr + instruction_width(CALLFUNC));
		}
		break;
	}
	case CALLFUNC2: {
		stack_pop(); // function-type index (only needed for compilation)
		int _fno2 = stack_pop().i;
		if (_fno2 >= 0 && _fno2 < ain->nr_functions
				&& (ain->functions[_fno2].address == 0xFFFFFFFF
				    || ain->functions[_fno2].address >= ain->code_size)) {
			// Sentinel function: same as CALLFUNC above.
			int ret = ain_return_slots_type(&ain->functions[_fno2].return_type);
			for (int i = 0; i < ret; i++)
				stack_push((union vm_value){.i = (i == 0) ? -1 : 0});
		} else {
			function_call(_fno2, instr_ptr + instruction_width(CALLFUNC2));
		}
		break;
	}
	case CALLMETHOD: {
		if (ain->version >= 14) {
			// ain v14: bytecode arg = nargs (not function number)
			// Stack: [struct_page, funcno, arg0, ..., argN-1]
			int nargs = get_argument(0);
			// Save args, extract funcno from beneath them, restore args
			union vm_value small_args[64];
			union vm_value *saved_args = (nargs <= 64) ? small_args : malloc(nargs * sizeof(union vm_value));
			for (int i = 0; i < nargs; i++) {
				saved_args[i] = stack_pop();
			}
			int funcno = stack_pop().i;
			// v14: bytecode already resolves vtable dispatch via
			// X_REF/ADD instructions before CALLMETHOD. No VM-level
			// vtable lookup needed — doing it here would double-dispatch.
			// Handle nargs vs function's nr_args mismatch
			if (funcno >= 0 && funcno < ain->nr_functions) {
				// Skip sentinel functions (address == code_size or 0xFFFFFFFF).
				if (ain->functions[funcno].address >= ain->code_size
				    || ain->functions[funcno].address == 0xFFFFFFFF) {
					if (saved_args != small_args) free(saved_args);
					stack_pop(); // struct_page
					instr_ptr += instruction_width(CALLMETHOD);
					// Infer expected return slots from upcoming bytecode
					// (the caller's expectations, not the sentinel's return type).
					// struct_page already consumed; scan for patterns that
					// consume return values:
					//   SP_INC → 2 slots (ref + void)
					//   X_MOV followed by X_ASSIGN → X_ASSIGN's n value
					//   POP → skip (ambiguous: could be for return value
					//     or for a pre-call X_DUP'd value; safer to assume void)
					{
						int ret_slots = 0;
						int prev_op = -1;
						for (int scan = instr_ptr; scan + 2 <= (int)ain->code_size && scan < instr_ptr + 80; ) {
							int16_t op = LittleEndian_getW(ain->code, scan);
							if (op == POP && prev_op != X_ASSIGN) {
								// Don't infer return slots from POP for
								// CALLMETHOD sentinels.  POP after a void
								// method often pops a value that was X_DUP'd
								// before the call, not a return value.
								break;
							} else if (op == SP_INC) {
								ret_slots = 2;
								break;
							} else if (op == X_ASSIGN && scan + 6 <= (int)ain->code_size) {
								if (prev_op == X_MOV) {
									// X_MOV + X_ASSIGN = return value consumption
									ret_slots = LittleEndian_getDW(ain->code, scan + 2);
									if (ret_slots < 0 || ret_slots > 4) ret_slots = 0;
									break;
								}
								// X_ASSIGN not after X_MOV = cleanup, continue scanning
							} else if (op == JUMP || op == IFZ || op == IFNZ
								|| op == RETURN || op == CALLFUNC || op == CALLMETHOD) {
								// Control flow: stop scanning
								break;
							}
							prev_op = op;
							scan += instruction_width(op);
						}
						for (int i = 0; i < ret_slots; i++)
							stack_push((union vm_value){.i = 0});
					}
					break;
				}
				// v14: bytecode already resolves vtable dispatch via
			// REFREF/REF/ADD instructions. No VM-level vtable lookup needed.
			// (See notes/language-update.md: interface call convention)
		// --skip-title: intercept SceneLogo and SceneTitle via CALLMETHOD too
				if (config.skip_title && (func_flags[funcno] & FUNC_FLAG_SKIP_TITLE)) {
					const char *fn = ain->functions[funcno].name;
					if (strstr(fn, "RunResult<SceneTitle")) {
						NOTICE("--skip-title: CALLMETHOD skipping %s (NewGame)", display_game0(fn));
						if (saved_args != small_args) free(saved_args);
						stack_pop(); // struct_page
						instr_ptr += instruction_width(CALLMETHOD);
						stack_push((union vm_value){.i = 0});
						break;
					}
					// Must be Run<SceneLogo>
					{
						// Void function — do NOT push a return value.
						NOTICE("--skip-title: CALLMETHOD skipping %s (void)", display_game0(fn));
						if (saved_args != small_args) free(saved_args);
						stack_pop(); // struct_page
						instr_ptr += instruction_width(CALLMETHOD);
						break;
					}
				}
				// Early null struct_page check: if the object reference is
				// -1 (null), skip the call entirely.  Only catch truly null
				// references; sp>=0 may need method_call's auto-alloc.
				{
					int sp_chk = stack_peek(0).i;
					if (sp_chk < 0) {
						if (saved_args != small_args) free(saved_args);
						stack_pop(); // struct_page
						instr_ptr += instruction_width(CALLMETHOD);
						// Push correct return slots based on function's return type.
						// Use -1 for the first slot of reference types (null ref),
						// 0 for everything else.
						{
							int ret_slots = ain_return_slots_type(&ain->functions[funcno].return_type);
							enum ain_data_type rtype = ain->functions[funcno].return_type.data;
							for (int i = 0; i < ret_slots; i++) {
								int null_val = 0;
								if (i == 0) {
									switch (rtype) {
									case AIN_STRUCT: case AIN_IFACE: case AIN_WRAP:
									case AIN_OPTION: case AIN_IFACE_WRAP: case AIN_STRING:
									case AIN_ARRAY_TYPE: case AIN_ARRAY: case AIN_DELEGATE:
										null_val = -1;
										break;
									default:
										break;
									}
								}
								stack_push((union vm_value){.i = null_val});
							}
						}
						break;
					}
				}
				int fnr_args = ain->functions[funcno].nr_args;
				if (nargs != fnr_args) {
					// nargs mismatch: vtable resolved to a wrong function.
					if (saved_args != small_args) free(saved_args);
					stack_pop(); // struct_page
					instr_ptr += instruction_width(CALLMETHOD);
					// Infer expected return slots from next opcode rather than
					// using the wrong function's return type (which may differ
					// from the intended function).
					{
						int ret_slots = 0;
						int pv_op = -1;
						for (int scan = instr_ptr; scan + 2 <= (int)ain->code_size && scan < instr_ptr + 80; ) {
							int16_t op2 = LittleEndian_getW(ain->code, scan);
							if (op2 == POP && pv_op != X_ASSIGN) {
								// POP after sentinel CALLMETHOD is ambiguous;
								// assume void (see sentinel path comment above)
								break;
							} else if (op2 == SP_INC) {
								ret_slots = 2;
								break;
							} else if (op2 == X_ASSIGN && scan + 6 <= (int)ain->code_size) {
								if (pv_op == X_MOV) {
									ret_slots = LittleEndian_getDW(ain->code, scan + 2);
									if (ret_slots < 0 || ret_slots > 4) ret_slots = 0;
									break;
								}
							} else if (op2 == JUMP || op2 == IFZ || op2 == IFNZ
								|| op2 == RETURN || op2 == CALLFUNC || op2 == CALLMETHOD) {
								break;
							}
							pv_op = op2;
							scan += instruction_width(op2);
						}
						for (int i = 0; i < ret_slots; i++)
							stack_push((union vm_value){.i = 0});
					}
				} else {
					// nargs matches: push args back and call normally.
					for (int i = nargs - 1; i >= 0; i--)
						stack_push(saved_args[i]);
					if (saved_args != small_args) free(saved_args);
					if (ain->functions[funcno].address == 0xFFFFFFFF
				    || ain->functions[funcno].address >= ain->code_size) {
						method_call(funcno, instr_ptr + instruction_width(CALLMETHOD));
						function_return();
					} else {
						method_call(funcno, instr_ptr + instruction_width(CALLMETHOD));
					}
				}
			} else {
				// Invalid funcno: skip call.
				// Scan forward for return-value-consuming pattern.
				if (saved_args != small_args) free(saved_args);
				stack_pop(); // struct_page
				instr_ptr += instruction_width(CALLMETHOD);
				int ret_slots = 0;
				{
					int pv = -1;
					for (int scan = instr_ptr; scan + 2 <= (int)ain->code_size && scan < instr_ptr + 80; ) {
						int16_t op3 = LittleEndian_getW(ain->code, scan);
						if (op3 == POP && pv != X_ASSIGN) {
							// POP after sentinel CALLMETHOD is ambiguous;
							// assume void (see sentinel path comment above)
							break;
						} else if (op3 == SP_INC) {
							ret_slots = 2;
							break;
						} else if (op3 == X_ASSIGN && scan + 6 <= (int)ain->code_size) {
							if (pv == X_MOV) {
								ret_slots = LittleEndian_getDW(ain->code, scan + 2);
								if (ret_slots < 0 || ret_slots > 4) ret_slots = 0;
								break;
							}
						} else if (op3 == JUMP || op3 == IFZ || op3 == IFNZ
							|| op3 == RETURN || op3 == CALLFUNC || op3 == CALLMETHOD) {
							break;
						}
						pv = op3;
						scan += instruction_width(op3);
					}
				}
				for (int i = 0; i < ret_slots; i++)
					stack_push((union vm_value){.i = 0});
			}
		} else {
			// Pre-v14: bytecode arg = function number
			method_call(get_argument(0), instr_ptr + instruction_width(CALLMETHOD));
		}
		break;
	}
	case CALLHLL: {
		int hll_arg2 = (ain->version >= 11) ? get_argument(2) : -1;
		int hll_lib = get_argument(0), hll_fn = get_argument(1);
		if (unlikely(perf_trace_state > 0)) {
			// Opt-in diagnostics (perf_trace.h): slow library calls.
			uint64_t perf_start = perf_trace_now();
			hll_call(hll_lib, hll_fn, hll_arg2);
			perf_trace_hll(hll_lib, hll_fn, perf_trace_now() - perf_start);
		} else {
			hll_call(hll_lib, hll_fn, hll_arg2);
		}
		// Check for pending ResumeLoad (deferred from system.ResumeLoad HLL).
		// vm_load_image replaces the entire VM state; must be called AFTER
		// hll_call completes its write-back and cleanup.
		extern char *resume_load_key_pending, *resume_load_path_pending;
		if (resume_load_key_pending) {
			char *key = resume_load_key_pending;
			char *path = resume_load_path_pending;
			resume_load_key_pending = NULL;
			resume_load_path_pending = NULL;
			bool loaded = vm_load_image(key, path);
			free(key);
			free(path);
			// vm_load_image restored instr_ptr to the save point's CALLHLL addr.
			// ip_inc (14 for CALLHLL v11+) will advance to the next instruction.
			// Push bool false (0) as ResumeSave's return value (= "loaded").
			// Not read, the script goes on after ResumeLoad (void).
			if (loaded)
				stack_push(0);
		}
		// system.Reset: the original runs no instruction after the call
		// (its instruction handler 0x667ef0 only waits on the host once
		// 0x693e80 has cleared the run flag; see system_Reset).
		if (vm_reset_pending)
			vm_reset();
		// system.Exit: nothing runs after the call either (0x693e30
		// clears [vm+0x2a0], and 0x667e80 executes no instruction while
		// that is clear; see system_Exit).
		if (vm_exit_pending) {
			vm_exit_pending = false;
			vm_exit(0);
		}
		break;
	}
	case RETURN: {
		function_return();
		break;
	}
	case CALLSYS: {
		system_call(get_argument(0));
		break;
	}
	case CALLONJUMP: {
		int str = stack_pop().i;
		if (ain->scenario_labels) {
			stack_push(scenario_label_addr(heap_get_string(str)->text));
		} else {
			// XXX: I am GUESSING that the VM pre-allocates the scenario function's
			//      local page here. It certainly pushes what appears to be a page
			//      index to the stack.
			stack_push(alloc_scenario_page(heap_get_string(str)->text));
		}
		heap_unref(str);
		break;
	}
	case SJUMP: {
		if (ain->scenario_labels) {
			scenario_jump(stack_pop().i);
			if (unlikely(input_trace()))
				NOTICE("S2 scene ms=%u addr=%zu", SDL_GetTicks(), instr_ptr);
		} else {
			scenario_call(stack_pop().i);
			if (unlikely(input_trace()))
				NOTICE("S2 scene ms=%u fno=%d name=%s", SDL_GetTicks(), call_stack[0].fno,
						display_sjis0(ain->functions[call_stack[0].fno].name));
		}
		break;
	}
	case _MSG: {
		int msg_idx = get_argument(0);
		if (unlikely(stage2_trace_enabled))
			stage2_trace_on_message(msg_idx);
		if (config.echo)
			echo_message(msg_idx);
		if (unlikely(input_state_on))
			input_state_message(msg_idx);
		if (unlikely(perf_trace_state > 0))
			perf_trace_message(msg_idx);
		if (ain->msgf <= 0) {
			// v14 (Dohna Dohna CN): the AIN header declares msgf=0, but
			// the game ships the standard handler as a plain function
			// named "message" with the msgf signature
			// (nMsgNum, nNumofMsg, szText). This is the only path that
			// carries dialogue text into CMessageTextModel — the inline
			// scenario code is just "MSG n / CALLFUNC R / CALLFUNC A"
			// with no text on the stack (the ADV path calls S(text)
			// by hand, and S() forwards to message()). Dispatch MSG
			// through it like a regular msgf call.
			static int v14_msg_fn = -2;
			if (v14_msg_fn == -2)
				v14_msg_fn = ain_get_function(ain, "message");
			if (v14_msg_fn > 0 && msg_idx >= 0 && msg_idx < ain->nr_messages) {
				stack_push(msg_idx);
				stack_push(ain->nr_messages);
				stack_push_string(string_ref(ain->messages[msg_idx]));
				function_call(v14_msg_fn, instr_ptr + instruction_width(_MSG));
				break;
			}
			// Fallback (no "message" function): keep the overlay path.
			vm_msg_idx = msg_idx;
			vm_msg_text = (msg_idx >= 0 && msg_idx < ain->nr_messages)
				? ain->messages[msg_idx] : NULL;
			instr_ptr += instruction_width(_MSG);
			break;
		}
		stack_push(msg_idx);
		stack_push(ain->nr_messages);
		stack_push_string(string_ref(ain->messages[msg_idx]));
		function_call(ain->msgf, instr_ptr + instruction_width(_MSG));
		break;
	}
	case JUMP: { // ADDR
		instr_ptr = get_argument(0);
		break;
	}
	case IFZ: { // ADDR
		int ifz_val = stack_pop().i;
		if (!ifz_val)
			instr_ptr = get_argument(0);
		else
			instr_ptr += instruction_width(IFZ);
		break;
	}
	case IFNZ: { // ADDR
		int ifnz_val = stack_pop().i;
		if (ifnz_val)
			instr_ptr = get_argument(0);
		else
			instr_ptr += instruction_width(IFNZ);
		break;
	}
	case SWITCH: {
		int sw_no = get_argument(0);
		int sw_val = stack_pop().i;
		instr_ptr = get_switch_address(sw_no, sw_val);
		break;
	}
	case STRSWITCH: {
		int str = stack_pop().i;
		instr_ptr = get_strswitch_address(get_argument(0), heap_get_string(str));
		heap_unref(str);
		break;
	}
	case ASSERT: {
		int line = stack_pop().i; // line number
		int file = stack_pop().i; // filename
		int expr = stack_pop().i; // expression
		if (!stack_pop().i) {
			static int assert_count = 0;
			struct string *file_s = heap_get_string(file);
			struct string *expr_s = heap_get_string(expr);
			if (assert_count++ < 3) {
				WARNING("ASSERT FAILED: %s:%d: %s",
					display_game0(file_s ? file_s->text : "?"), line,
					display_game1(expr_s ? expr_s->text : "?"));
				sys_message("Assertion failed at %s:%d: %s\n",
						display_sjis0(file_s ? file_s->text : "?"),
						line,
						display_sjis1(expr_s ? expr_s->text : "?"));
			} else if (assert_count == 4) {
				WARNING("(suppressing further assert warnings)");
			}
			// v14 asserts: continue execution (non-fatal)
		}
		heap_unref(file);
		heap_unref(expr);
		break;
	}
	//
	// --- Arithmetic ---
	//
	case INV: {
		stack[stack_ptr-1].i = -stack[stack_ptr-1].i;
		break;
	}
	case NOT: {
		stack[stack_ptr-1].i = !stack[stack_ptr-1].i;
		break;
	}
	case COMPL: {
		stack[stack_ptr-1].i = ~stack[stack_ptr-1].i;
		break;
	}
	case ADD: {
		stack[stack_ptr-2].i += stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case SUB: {
		stack[stack_ptr-2].i -= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case MUL: {
		stack[stack_ptr-2].i *= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case DIV: {
		if (!stack[stack_ptr-1].i) {
			stack[stack_ptr-2].i = 0;
		} else {
			stack[stack_ptr-2].i /= stack[stack_ptr-1].i;
		}
		stack_ptr--;
		break;
	}
	case MOD: {
		if (!stack[stack_ptr-1].i) {
			stack[stack_ptr-2].i = 0;
		} else {
			stack[stack_ptr-2].i %= stack[stack_ptr-1].i;
		}
		stack_ptr--;
		break;
	}
	case AND: {
		stack[stack_ptr-2].i &= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case OR: {
		stack[stack_ptr-2].i |= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case XOR: {
		stack[stack_ptr-2].i ^= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case LSHIFT: {
		stack[stack_ptr-2].i <<= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	case RSHIFT: {
		stack[stack_ptr-2].i >>= stack[stack_ptr-1].i;
		stack_ptr--;
		break;
	}
	// Numeric Comparisons
	case LT: {
		int32_t b = stack_pop().i;
		int32_t a = stack_pop().i;
		stack_push(a < b ? 1 : 0);
		break;
	}
	case GT: {
		int32_t b = stack_pop().i;
		int32_t a = stack_pop().i;
		stack_push(a > b ? 1 : 0);
		break;
	}
	case LTE: {
		int32_t b = stack_pop().i;
		int32_t a = stack_pop().i;
		stack_push(a <= b ? 1 : 0);
		break;
	}
	case GTE: {
		int32_t b = stack_pop().i;
		int32_t a = stack_pop().i;
		stack_push(a >= b ? 1 : 0);
		break;
	}
	case NOTE: {
		int32_t b = stack_pop().i;
		int32_t a = stack_pop().i;
		stack_push(a != b ? 1 : 0);
		break;
	}
	case EQUALE: {
		int32_t b = stack_pop().i;
		int32_t a = stack_pop().i;
		stack_push(a == b ? 1 : 0);
		break;
	}
	// +=, -=, etc.
	case PLUSA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i += n);
		break;
	}
	case MINUSA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i -= n);
		break;
	}
	case MULA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i *= n);
		break;
	}
	case DIVA: {
		int32_t n = stack_pop().i;
		stack_push(n ? stack_pop_var()->i /= n : 0);
		break;
	}
	case MODA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i %= n);
		break;
	}
	case ANDA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i &= n);
		break;
	}
	case ORA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i |= n);
		break;
	}
	case XORA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i ^= n);
		break;
	}
	case LSHIFTA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i <<= n);
		break;
	}
	case RSHIFTA: {
		int32_t n = stack_pop().i;
		stack_push(stack_pop_var()->i >>= n);
		break;
	}
	case INC: {
		union vm_value *v = stack_pop_var();
		v[0].i++;
		break;
	}
	case DEC: {
		union vm_value *v = stack_pop_var();
		v[0].i--;
		break;
	}
	case ITOB: {
		stack_set(0, !!stack_peek(0).i);
		break;
	}
	//
	// --- 64-bit integers ---
	//
	case ITOLI: {
		stack_set(0, lint_clamp(stack_peek(0).i));
		break;
	}
	case LI_ADD: {
		int64_t a = stack[stack_ptr-2].i;
		int64_t b = stack[stack_ptr-1].i;
		stack[stack_ptr-2].i = lint_clamp(a + b);
		stack_ptr--;
		break;
	}
	case LI_SUB: {
		int64_t a = stack[stack_ptr-2].i;
		int64_t b = stack[stack_ptr-1].i;
		stack[stack_ptr-2].i = lint_clamp(a - b);
		stack_ptr--;
		break;
	}
	case LI_MUL: {
		int64_t a = stack[stack_ptr-2].i;
		int64_t b = stack[stack_ptr-1].i;
		stack[stack_ptr-2].i = lint_clamp(a * b);
		stack_ptr--;
		break;
	}
	case LI_DIV: {
		int64_t a = stack[stack_ptr-2].i;
		int64_t b = stack[stack_ptr-1].i;
		stack[stack_ptr-2].i = b ? lint_clamp(a / b) : 0;
		stack_ptr--;
		break;
	}
	case LI_MOD: {
		int64_t a = stack[stack_ptr-2].i;
		int64_t b = stack[stack_ptr-1].i;
		stack[stack_ptr-2].i = lint_clamp(a % b);
		stack_ptr--;
		break;
	}
	case LI_ASSIGN: {
		int64_t v = stack_pop().i;
		stack_push(stack_pop_var()->i = lint_clamp(v));
		break;
	}
	case LI_PLUSA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i + n));
		break;
	}
	case LI_MINUSA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i - n));
		break;
	}
	case LI_MULA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i * n));
		break;
	}
	case LI_DIVA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = (n ? lint_clamp((int64_t)v->i / n) : 0));
		break;
	}
	case LI_MODA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i % n));
		break;
	}
	case LI_ANDA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i & n));
		break;
	}
	case LI_ORA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i | n));
		break;
	}
	case LI_XORA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i ^ n));
		break;
	}
	case LI_LSHIFTA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i << n));
		break;
	}
	case LI_RSHIFTA: {
		int64_t n = stack_pop().i;
		union vm_value *v = stack_pop_var();
		stack_push(v->i = lint_clamp((int64_t)v->i >> n));
		break;
	}
	case LI_INC: {
		union vm_value *v = stack_pop_var();
		v->i = lint_clamp((int64_t)v->i + (int64_t)1);
		break;
	}
	case LI_DEC: {
		union vm_value *v = stack_pop_var();
		v->i = lint_clamp((int64_t)v->i - (int64_t)1);
		break;
	}
	//
	// --- Floating Point Arithmetic ---
	//
	case FTOI: {
		// NaN/inf to int is UB; the original VM yields 0 for NaN.
		float _fv = stack_peek(0).f;
		stack_set(0, isnan(_fv) ? 0 : (int32_t)_fv);
		break;
	}
	case ITOF: {
		stack_set(0, (float)stack_peek(0).i);
		break;
	}
	case F_INV: {
		stack_set(0, -stack_peek(0).f);
		break;
	}
	case F_ADD: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f + f);
		break;
	}
	case F_SUB: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f - f);
		break;
	}
	case F_MUL: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f * f);
		break;
	}
	case F_DIV: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f / f);
		break;
	}
	// floating point comparison
	case F_LT: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f < f ? 1 : 0);
		break;
	}
	case F_GT: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f > f ? 1 : 0);
		break;
	}
	case F_LTE: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f <= f ? 1 : 0);
		break;
	}
	case F_GTE: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f >= f ? 1 : 0);
		break;
	}
	case F_NOTE: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f != f ? 1 : 0);
		break;
	}
	case F_EQUALE: {
		float f = stack_pop().f;
		stack_set(0, stack_peek(0).f == f ? 1 : 0);
		break;
	}
	case F_PLUSA: {
		float n = stack_pop().f;
		stack_push(stack_pop_var()->f += n);
		break;
	}
	case F_MINUSA: {
		float n = stack_pop().f;
		stack_push(stack_pop_var()->f -= n);
		break;
	}
	case F_MULA: {
		float n = stack_pop().f;
		stack_push(stack_pop_var()->f *= n);
		break;
	}
	case F_DIVA: {
		float n = stack_pop().f;
		stack_push(stack_pop_var()->f /= n);
		break;
	}
	//
	// --- Strings ---
	//
	case S_PUSH: {
		if (ain->version == 0)
			stack_push_string(string_ref(ain->messages[get_argument(0)]));
		else
			stack_push_string(string_ref(ain->strings[get_argument(0)]));
		break;
	}
	case S_POP: {
		heap_unref(stack_pop().i);
		break;
	}
	case S_REF: {
		// Dereference a reference to a string
		int str = stack_pop_var()->i;
		stack_push_string(string_ref(heap_get_string(str)));
		break;
	}
	//case S_REFREF: // ???: why/how is this different from regular REFREF?
	case S_ASSIGN: { // A = B
		if (ain->version >= 14) {
			// v14: stack = [heap_idx, var_idx, string_slot]
			// 2-slot var ref + string value, like X_ASSIGN but for strings
			int rval = stack_pop().i;
			union vm_value *var = stack_pop_var();
			if (var) {
				int lval = var->i;
				if (lval > 0 && string_index_valid(lval)) {
					heap_string_assign(lval, heap_get_string(rval));
				} else {
					// Uninitialized member: ref and store the string slot directly
					heap_ref(rval);
					if (lval > 0) heap_unref(lval);
					var->i = rval;
				}
			}
			stack_push(rval);
		} else {
			int rval = stack_peek(0).i;
			int lval = stack_peek(1).i;
			heap_string_assign(lval, heap_get_string(rval));
			// remove A from the stack, but leave B
			stack_set(1, rval);
			stack_pop();
		}
		break;
	}
	case S_PLUSA:
	case S_PLUSA2: {
		// Newer AIN instructions leave an lvalue as [page, variable], as
		// with S_ASSIGN. The legacy form has only the string heap slot.
		// Both opcodes return an owned string value for the caller's DELETE.
		if (instructions[CALLMETHOD].args[0] == T_INT) {
			int rhs = stack_pop().i;
			union vm_value *ref = stack_pop_var();
			int lhs = ref->i;
			struct string *result = &EMPTY_STRING;
			if (string_index_valid(lhs) && heap[lhs].s) {
				string_append(&heap[lhs].s, heap_get_string(rhs));
				result = heap[lhs].s;
			}
			// Retain the result before consuming the RHS, including aliases.
			result = string_ref(result);
			heap_unref(rhs);
			stack_push_string(result);
			break;
		}
		int a = stack_peek(1).i;
		int b = stack_peek(0).i;
		struct string *sb = heap_get_string(b);
		if (string_index_valid(a) && heap[a].s) {
			string_append(&heap[a].s, sb);
		}
		heap_unref(b);
		stack_pop();
		stack_pop();
		if (string_index_valid(a) && heap[a].s)
			stack_push_string(string_ref(heap[a].s));
		else
			stack_push_string(string_ref(&EMPTY_STRING));
		break;
	}
	case S_ADD: {
		int b = stack_pop().i;
		int a = stack_pop().i;
		struct string *sa = heap_get_string(a);
		struct string *sb = heap_get_string(b);
		if (!sa) sa = &EMPTY_STRING;
		if (!sb) sb = &EMPTY_STRING;
		stack_push_string(string_concatenate(sa, sb));
		heap_unref(a);
		heap_unref(b);
		break;
	}
	case S_LT: {
		bool lt = strcmp(stack_peek_string(1)->text, stack_peek_string(0)->text) < 0;
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(lt);
		break;
	}
	case S_GT: {
		bool gt = strcmp(stack_peek_string(1)->text, stack_peek_string(0)->text) > 0;
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(gt);
		break;
	}
	case S_LTE: {
		bool lte = strcmp(stack_peek_string(1)->text, stack_peek_string(0)->text) <= 0;
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(lte);
		break;
	}
	case S_GTE: {
		bool gte = strcmp(stack_peek_string(1)->text, stack_peek_string(0)->text) >= 0;
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(gte);
		break;
	}
	case S_NOTE: {
		struct string *sn1 = stack_peek_string(1);
		struct string *sn0 = stack_peek_string(0);
		bool noteq = (sn1 && sn0) ? !!strcmp(sn1->text, sn0->text) : (sn1 != sn0);
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(noteq);
		break;
	}
	case S_EQUALE: {
		struct string *s1 = stack_peek_string(1);
		struct string *s0 = stack_peek_string(0);
		bool eq = !strcmp(s1->text, s0->text);
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(eq);
		break;
	}
	case S_LENGTH: {
		int str = stack_pop_var()->i;
		stack_push(mbcs_count_char(heap_get_string(str)->text));
		break;
	}
	case S_LENGTH2: {
		int str = stack_pop().i;
		stack_push(mbcs_count_char(heap_get_string(str)->text));
		heap_unref(str);
		break;
	}
	case S_LENGTHBYTE: {
		int str = stack_pop_var()->i;
		stack_push(heap_get_string(str)->size);
		break;
	}
	case S_EMPTY: {
		bool empty = !stack_peek_string(0)->size;
		heap_unref(stack_pop().i);
		stack_push(empty);
		break;
	}
	case S_FIND: {
		int i = string_find(stack_peek_string(1), stack_peek_string(0));
		heap_unref(stack_pop().i);
		heap_unref(stack_pop().i);
		stack_push(i);
		break;
	}
	case S_GETPART: {
		int len = stack_pop().i; // length
		int i = stack_pop().i; // index
		struct string *s = string_copy(stack_peek_string(0), i, len);
		heap_unref(stack_pop().i);
		stack_push_string(s);
		break;
	}
	//case S_PUSHBACK: // ???
	case S_PUSHBACK2: {
		int c = stack_pop().i;
		int str = stack_pop().i;
		string_push_back(&heap[str].s, c);
		break;
	}
	//case S_POPBACK: // ???
	case S_POPBACK2: {
		int str = stack_pop().i;
		string_pop_back(&heap[str].s);
		break;
	}
	//case S_ERASE: // ???
	case S_ERASE2: {
		stack_pop(); // ???
		int i = stack_pop().i; // index
		int str = stack_pop().i;
		string_erase(&heap[str].s, i);
		break;
	}
	case S_MOD: {
		int type;
		if (ain->version >= 11)
			type = get_argument(0); // v14: type in bytecode arg
		else
			type = stack_pop().i;   // pre-v11: type on stack
		union vm_value val = stack_pop();
		int fmt = stack_pop().i;
		int dst = heap_alloc_slot(VM_STRING);
		heap[dst].s = string_format(heap[fmt].s, val, type);
		heap_unref(fmt);
		if (vm_string_result_is_argument())
			heap[dst].ref |= HEAP_TEMP_FLAG;
		stack_push(dst);
		break;
	}
	case I_STRING: {
		stack_push_string(integer_to_string(stack_pop().i));
		break;
	}
	case FTOS: {
		int precision = stack_pop().i;
		stack_push_string(float_to_string(stack_pop().f, precision));
		break;
	}
	case STOI: {
		int str = stack_pop().i;
		stack_push(string_to_integer(heap[str].s));
		heap_unref(str);
		break;
	}
	case FT_ASSIGNS: {
		//int functype = stack_pop().i;
		stack_pop();
		int str = stack_pop().i;
		int fno = get_function_by_name(heap_get_string(str)->text);
		stack_pop_var()->i = fno > 0 ? fno : 0;
		stack_push(str);
		break;
	}
	// --- Characters ---
	case C_REF: {
		int i = stack_pop().i;
		int str = stack_pop().i;
		int32_t ch = string_get_char(heap_get_string(str), i);
		// 'é' for EN Rance Quest
		if (game_rance8_mg && ch == -91)
			stack_push(165);
		else
			stack_push(ch);
		break;
	}
	case C_ASSIGN: {
		int c = stack_pop().i;
		int i = stack_pop().i;
		int str = stack_pop().i;
		string_set_char(&heap[str].s, i, c);
		stack_push(c);
		break;
	}
	//
	// --- Structs/Classes ---
	//
	case SR_REF: {
		stack_push(vm_copy_page(heap[stack_pop_var()->i].page));
		break;
	}
	case SR_REF2: {
		stack_push(vm_copy_page(heap[stack_pop().i].page));
		break;
	}
	case SR_POP: {
		heap_unref(stack_pop().i);
		break;
	}
	case SR_ASSIGN: {
		if (ain->version >= 14) {
			// v14: stack = [heap_idx, page_idx, rval]
			// 2-slot ref points to the struct field to assign
			int rval = stack_pop().i;
			union vm_value *var = stack_pop_var();
			int old_slot = var->i;
			if (old_slot > 0 && (size_t)old_slot < heap_size) {
				heap_struct_assign(old_slot, rval);
			} else {
				// Field uninitialized (-1): alloc new slot, copy data, update field
				int new_slot = heap_alloc_slot(VM_PAGE);
				if (rval > 0 && (size_t)rval < heap_size && heap[rval].page)
					heap_set_page(new_slot, copy_page(heap[rval].page));
				var->i = new_slot;
			}
			stack_push(rval);
		} else {
			if (ain->version > 1)
				stack_pop(); // struct type
			int rval = stack_pop().i;
			int lval = stack_pop().i;
			heap_struct_assign(lval, rval);
			stack_push(rval);
		}
		break;
	}
	//
	// -- Arrays --
	//
	case A_ALLOC: {
		int struct_type;
		int rank = stack_pop().i;
		int varno = stack_peek(rank).i;
		int pageno = stack_peek(rank+1).i;
		int array = heap[pageno].page->values[varno].i;
		enum ain_data_type data_type = variable_type(heap[pageno].page, varno, &struct_type, NULL);
		if (heap[array].page) {
			delete_page_vars(heap[array].page);
			free_page(heap[array].page);
		}
		heap_set_page(array, alloc_array(rank, stack_peek_ptr(rank-1), data_type, struct_type, true));
		stack_ptr -= rank + 2;
		break;
	}
	case A_REALLOC: {
		int struct_type;
		int rank = stack_pop().i; // rank
		int varno = stack_peek(rank).i;
		int pageno = stack_peek(rank+1).i;
		int array = heap[pageno].page->values[varno].i;
		enum ain_data_type data_type = variable_type(heap[pageno].page, varno, &struct_type, NULL);
		heap_set_page(array, realloc_array(heap[array].page, rank, stack_peek_ptr(rank-1), data_type, struct_type, true));
		stack_ptr -= rank + 2;
		break;
	}
	case A_FREE: {
		int array = stack_pop_var()->i;
		if (heap[array].page) {
			delete_page_vars(heap[array].page);
			free_page(heap[array].page);
			heap_set_page(array, NULL);
		}
		break;
	}
	case A_REF: {
		int array = stack_pop().i;
		if (array < 0 || (size_t)array >= heap_size || heap[array].ref <= 0) {
			stack_push(-1);
		} else if (heap[array].type == VM_STRING) {
			stack_push_string(string_ref(heap[array].s ? heap[array].s : &EMPTY_STRING));
		} else if (heap[array].type == VM_PAGE) {
			struct page *p = heap[array].page;
			if (p && (p->type >= NR_PAGE_TYPES || p->nr_vars < 0 || p->nr_vars > 1000000)) {
				{ static int aref_warn = 0; if (aref_warn++ < 5)
				WARNING("A_REF: corrupted page at slot %d (ptype=%d nr_vars=%d)", array, p->type, p->nr_vars); }
				stack_push(-1);
			} else if (ain->version >= 14 && p && p->type == STRUCT_PAGE
				   && p->index == -1 && p->nr_vars >= 1) {
				// v14 wrap<T> box: unwrap to get inner value
				int inner = p->values[0].i;
				if (inner > 0 && (size_t)inner < heap_size
				    && heap[inner].ref > 0 && heap[inner].type == VM_STRING) {
					stack_push_string(string_ref(
						heap[inner].s ? heap[inner].s : &EMPTY_STRING));
				} else if (inner > 0 && (size_t)inner < heap_size
					   && heap[inner].ref > 0) {
					heap_ref(inner);
					stack_push(inner);
				} else {
					stack_push(inner);
				}
			} else if (ain->version >= 14) {
				stack_push(v14_page_value_ref(array));
			} else {
				int slot = heap_alloc_slot(VM_PAGE);
				heap_set_page(slot, copy_page(p));
				stack_push(slot);
			}
		} else {
			WARNING("A_REF: unknown type %d at slot %d", heap[array].type, array);
			stack_push(-1);
		}
		break;
	}
	case A_NUMOF: {
		int rank = stack_pop().i; // rank
		int array = stack_pop_var()->i;
		stack_push(array_numof(heap[array].page, rank));
		break;
	}
	case A_COPY: {
		int n = stack_pop().i;
		int src_i = stack_pop().i;
		int src = stack_pop().i;
		int dst_i = stack_pop().i;
		int dst = stack_pop_var()->i;
		array_copy(heap[dst].page, dst_i, heap[src].page, src_i, n);
		stack_push(n);
		break;
	}
	case A_FILL: {
		union vm_value val = stack_pop();
		int n = stack_pop().i;
		int i = stack_pop().i;
		int array = stack_pop_var()->i;
		stack_push(array_fill(heap[array].page, i, n, val));
		break;
	}
	case A_PUSHBACK: {
		int struct_type;
		union vm_value val = stack_pop();
		int varno = stack_pop().i;
		int pageno = stack_pop().i;
		int array = heap[pageno].page->values[varno].i;
		enum ain_data_type data_type = variable_type(heap[pageno].page, varno, &struct_type, NULL);
		heap_set_page(array, array_pushback(heap[array].page, val, data_type, struct_type));
		break;
	}
	case A_POPBACK: {
		int array = stack_pop_var()->i;
		heap_set_page(array, array_popback(heap[array].page));
		break;
	}
	case A_EMPTY: {
		struct page *array = heap_get_page(stack_pop_var()->i);
		stack_push(!array || !array->nr_vars);
		break;
	}
	case A_ERASE: {
		int i = stack_pop().i;
		int array = stack_pop_var()->i;
		bool success = false;
		heap_set_page(array, array_erase(heap[array].page, i, &success));
		stack_push(success);
		break;
	}
	case A_INSERT: {
		int struct_type;
		union vm_value val = stack_pop();
		int i = stack_pop().i;
		int varno = stack_pop().i;
		int pageno = stack_pop().i;
		int array = heap[pageno].page->values[varno].i;
		enum ain_data_type data_type = variable_type(heap[pageno].page, varno, &struct_type, NULL);
		heap_set_page(array, array_insert(heap[array].page, i, val, data_type, struct_type));
		break;
	}
	case A_SORT: {
		int fno = stack_pop().i;
		int array = stack_pop_var()->i;
		array_sort(heap[array].page, fno);
		break;
	}
	case A_FIND: {
		int fno = stack_pop().i;
		union vm_value v = stack_pop();
		int end = stack_pop().i;
		int start = stack_pop().i;
		struct page *array = heap_get_page(stack_pop_var()->i);
		stack_push(array_find(array, start, end, v, fno));
		// FIXME: string key isn't freed if array is empty
		if (array && array_type(array->a_type) == AIN_STRING) {
			heap_unref(v.i);
		}
		break;
	}
	case A_REVERSE: {
		int array = stack_pop_var()->i;
		array_reverse(heap[array].page);
		break;
	}
	//
	// -- Shorthand Instructions (added in Alice 2010) ---
	//
	case SH_SR_ASSIGN: {
		int rval = stack_pop_var()->i;
		int lval = stack_pop().i;
		heap_struct_assign(lval, rval);
		break;
	}
	case SH_MEM_ASSIGN_LOCAL: {
		member_set(get_argument(0), local_get(get_argument(1)).i);
		break;
	}
	case A_NUMOF_GLOB_1: {
		int array = global_get(get_argument(0)).i;
		stack_push(array_numof(heap_get_page(array), 1));
		break;
	}
	case A_NUMOF_STRUCT_1: {
		int array = member_get(get_argument(0)).i;
		stack_push(array_numof(heap_get_page(array), 1));
		break;
	}
	case SH_MEM_ASSIGN_IMM: {
		member_set(get_argument(0), get_argument(1));
		break;
	}
	case SH_LOCALREFREF: {
		stack_push(local_get(get_argument(0)));
		stack_push(local_get(get_argument(0)+1));
		break;
	}
	case SH_LOCALASSIGN_SUB_IMM: {
		int n = get_argument(0);
		local_set(n, local_get(n).i - get_argument(1));
		break;
	}
	case SH_IF_LOC_LT_IMM: {
		if (local_get(get_argument(0)).i < get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_LOC_LT_IMM);
		break;
	}
	case SH_IF_LOC_GE_IMM: {
		if (local_get(get_argument(0)).i >= get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_LOC_GE_IMM);
		break;
	}
	case SH_LOCREF_ASSIGN_MEM: {
		struct page *page = heap_get_page(local_get(get_argument(0)).i);
		int index = local_get(get_argument(0)+1).i;
		page_set_var(page, index, member_get(get_argument(1)));
		break;
	}
	case PAGE_REF: {
		struct page *page = heap_get_page(stack_pop().i);
		stack_push(page_get_var(page, get_argument(0)));
		break;
	}
	case SH_GLOBAL_ASSIGN_LOCAL: {
		global_set(get_argument(0), local_get(get_argument(1)), true);
		break;
	}
	case SH_STRUCTREF_GT_IMM: {
		stack_push(member_get(get_argument(0)).i > get_argument(1) ? 1 : 0);
		break;
	}
	case SH_STRUCT_ASSIGN_LOCALREF_ITOB: {
		member_set(get_argument(0), !!local_get(get_argument(1)).i);
		break;
	}
	case SH_LOCAL_ASSIGN_STRUCTREF: {
		local_set(get_argument(0), member_get(get_argument(1)).i);
		break;
	}
	case SH_IF_STRUCTREF_NE_LOCALREF: {
		if (member_get(get_argument(0)).i != local_get(get_argument(1)).i)
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_STRUCTREF_NE_LOCALREF);
		break;
	}
	case SH_IF_STRUCTREF_GT_IMM: {
		if (member_get(get_argument(0)).i > get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_STRUCTREF_GT_IMM);
		break;
	}
	case SH_STRUCTREF_CALLMETHOD_NO_PARAM: {
		int _fno = get_argument(1);
		if (_fno >= 0 && _fno < ain->nr_functions
				&& (ain->functions[_fno].address == 0xFFFFFFFF
					|| ain->functions[_fno].address >= ain->code_size)) {
			int ret = ain_return_slots_type(&ain->functions[_fno].return_type);
			for (int i = 0; i < ret; i++)
				stack_push((union vm_value){.i = (i == 0) ? -1 : 0});
			instr_ptr += instruction_width(SH_STRUCTREF_CALLMETHOD_NO_PARAM);
			break;
		}
		int memb_page = member_get(get_argument(0)).i;
		function_call(_fno, instr_ptr + instruction_width(SH_STRUCTREF_CALLMETHOD_NO_PARAM));
		set_struct_page(memb_page);
		break;
	}
	case SH_STRUCTREF2: {
		int memb = member_get(get_argument(0)).i;
		stack_push(page_get_var(heap_get_page(memb), get_argument(1)));
		break;
	}
	case SH_REF_STRUCTREF2: {
		int page = stack_pop().i;
		int memb = page_get_var(heap_get_page(page), get_argument(0)).i;
		stack_push(page_get_var(heap_get_page(memb), get_argument(1)));
		break;
	}
	case SH_STRUCTREF3: {
		int memb0 = member_get(get_argument(0)).i;
		int memb1 = page_get_var(heap_get_page(memb0), get_argument(1)).i;
		stack_push(page_get_var(heap_get_page(memb1), get_argument(2)));
		break;
	}
	case SH_STRUCTREF2_CALLMETHOD_NO_PARAM: {
		int _fno2c = get_argument(2);
		if (_fno2c >= 0 && _fno2c < ain->nr_functions
				&& (ain->functions[_fno2c].address == 0xFFFFFFFF
					|| ain->functions[_fno2c].address >= ain->code_size)) {
			int ret = ain_return_slots_type(&ain->functions[_fno2c].return_type);
			for (int i = 0; i < ret; i++)
				stack_push((union vm_value){.i = (i == 0) ? -1 : 0});
			instr_ptr += instruction_width(SH_STRUCTREF2_CALLMETHOD_NO_PARAM);
			break;
		}
		int memb1 = member_get(get_argument(0)).i;
		int memb2 = page_get_var(heap_get_page(memb1), get_argument(1)).i;
		function_call(_fno2c, instr_ptr + instruction_width(SH_STRUCTREF2_CALLMETHOD_NO_PARAM));
		set_struct_page(memb2);
		break;
	}
	case SH_IF_STRUCTREF_Z: {
		if (!member_get(get_argument(0)).i)
			instr_ptr = get_argument(1);
		else
			instr_ptr += instruction_width(SH_IF_STRUCTREF_Z);
		break;
	}
	case SH_IF_STRUCT_A_NOT_EMPTY: {
		struct page *array = heap_get_page(member_get(get_argument(0)).i);
		if (array && array->nr_vars)
			instr_ptr = get_argument(1);
		else
			instr_ptr += instruction_width(SH_IF_STRUCT_A_NOT_EMPTY);
		break;
	}
	case SH_IF_LOC_GT_IMM: {
		if (local_get(get_argument(0)).i > get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_LOC_GT_IMM);
		break;
	}
	case SH_IF_STRUCTREF_NE_IMM: {
		if (member_get(get_argument(0)).i != get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_STRUCTREF_NE_IMM);
		break;
	}
	case THISCALLMETHOD_NOPARAM: {
		int _fno_tc = get_argument(0);
		if (_fno_tc >= 0 && _fno_tc < ain->nr_functions
				&& (ain->functions[_fno_tc].address == 0xFFFFFFFF
					|| ain->functions[_fno_tc].address >= ain->code_size)) {
			int ret = ain_return_slots_type(&ain->functions[_fno_tc].return_type);
			for (int i = 0; i < ret; i++)
				stack_push((union vm_value){.i = (i == 0) ? -1 : 0});
			instr_ptr += instruction_width(THISCALLMETHOD_NOPARAM);
			break;
		}
		int this_page = struct_page_slot();
		function_call(_fno_tc, instr_ptr + instruction_width(THISCALLMETHOD_NOPARAM));
		set_struct_page(this_page);
		break;
	}
	case SH_IF_LOC_NE_IMM: {
		if (local_get(get_argument(0)).i != get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_LOC_NE_IMM);
		break;
	}
	case SH_IF_STRUCTREF_EQ_IMM: {
		if (member_get(get_argument(0)).i == get_argument(1))
			instr_ptr = get_argument(2);
		else
			instr_ptr += instruction_width(SH_IF_STRUCTREF_EQ_IMM);
		break;
	}
	case SH_GLOBAL_ASSIGN_IMM: {
		global_set(get_argument(0), (union vm_value) { .i = get_argument(1) }, false);
		break;
	}
	case SH_LOCALSTRUCT_ASSIGN_IMM: {
		struct page *page = heap_get_page(local_get(get_argument(0)).i);
		page_set_var(page, get_argument(1), get_argument(2));
		break;
	}
	case SH_STRUCT_A_PUSHBACK_LOCAL_STRUCT: {
		int struct_type;
		int array = member_get(get_argument(0)).i;
		union vm_value val = vm_copy(local_get(get_argument(1)), AIN_STRUCT);
		enum ain_data_type data_type = variable_type(struct_page(), get_argument(0), &struct_type, NULL);
		heap_set_page(array, array_pushback(heap_get_page(array), val, data_type, struct_type));
		break;
	}
	case SH_GLOBAL_A_PUSHBACK_LOCAL_STRUCT: {
		int struct_type;
		int array = global_get(get_argument(0)).i;
		union vm_value val = vm_copy(local_get(get_argument(1)), AIN_STRUCT);
		enum ain_data_type data_type = variable_type(global_page(), get_argument(0), &struct_type, NULL);
		heap_set_page(array, array_pushback(heap_get_page(array), val, data_type, struct_type));
		break;
	}
	case SH_LOCAL_A_PUSHBACK_LOCAL_STRUCT: {
		int struct_type;
		int array = local_get(get_argument(0)).i;
		union vm_value val = vm_copy(local_get(get_argument(1)), AIN_STRUCT);
		enum ain_data_type data_type = variable_type(local_page(), get_argument(0), &struct_type, NULL);
		heap_set_page(array, array_pushback(heap_get_page(array), val, data_type, struct_type));
		break;
	}
	case SH_IF_SREF_NE_STR0: {
		struct string *a = heap_get_string(stack_pop_var()->i);
		struct string *b = ain->strings[get_argument(0)];
		if (strcmp(a->text, b->text))
			instr_ptr = get_argument(1);
		else
			instr_ptr += instruction_width(SH_IF_SREF_NE_STR0);
		break;
	}
	case SH_S_ASSIGN_REF: {
		int rval = stack_pop_var()->i;
		int lval = stack_pop().i;
		heap_string_assign(lval, heap_get_string(rval));
		break;
	}
	case SH_A_FIND_SREF: {
		union vm_value *v = stack_pop_var();
		int end = stack_pop().i;
		int start = stack_pop().i;
		int array = stack_pop_var()->i;
		stack_push(array_find(heap_get_page(array), start, end, *v, 0));
		break;
	}
	case SH_SREF_EMPTY: {
		stack_push(!heap_get_string(stack_pop_var()->i)->size);
		break;
	}
	case SH_STRUCTSREF_EQ_LOCALSREF: {
		struct string *a = heap_get_string(member_get(get_argument(0)).i);
		struct string *b = heap_get_string(local_get(get_argument(1)).i);
		stack_push(!strcmp(a->text, b->text));
		break;
	}
	case SH_LOCALSREF_EQ_STR0: {
		struct string *a = heap_get_string(local_get(get_argument(0)).i);
		struct string *b = ain->strings[get_argument(1)];
		stack_push(!strcmp(a->text, b->text));
		break;
	}
	case SH_STRUCTSREF_NE_LOCALSREF: {
		struct string *a = heap_get_string(member_get(get_argument(0)).i);
		struct string *b = heap_get_string(local_get(get_argument(1)).i);
		stack_push(!!strcmp(a->text, b->text));
		break;
	}
	case SH_LOCALSREF_NE_STR0: {
		struct string *a = heap_get_string(local_get(get_argument(0)).i);
		struct string *b = ain->strings[get_argument(1)];
		stack_push(!!strcmp(a->text, b->text));
		break;
	}
	case SH_STRUCT_SR_REF: {
		int sr = member_get(get_argument(0)).i;
		stack_push(vm_copy_page(heap_get_page(sr)));
		// NOTE: argument 1 (struct type) not used
		break;
	}
	case SH_STRUCT_S_REF: {
		int str = member_get(get_argument(0)).i;
		stack_push_string(string_ref(heap_get_string(str)));
		break;
	}
	case S_REF2: {
		struct page *page = heap_get_page(stack_pop().i);
		struct string *s = heap_get_string(page_get_var(page, get_argument(0)).i);
		stack_push_string(string_ref(s));
		break;
	}
	case SH_REF_LOCAL_ASSIGN_STRUCTREF2: {
		struct page *memb = heap_get_page(member_get(get_argument(0)).i);
		int page = local_get(get_argument(1)).i;
		int var = local_get(get_argument(1) + 1).i;
		page_set_var(heap_get_page(page), var, page_get_var(memb, get_argument(2)));
		break;
	}
	case SH_GLOBAL_S_REF: {
		int str = global_get(get_argument(0)).i;
		stack_push_string(string_ref(heap_get_string(str)));
		break;
	}
	case SH_LOCAL_S_REF: {
		int str = local_get(get_argument(0)).i;
		stack_push_string(string_ref(heap_get_string(str)));
		break;
	}
	case SH_LOCALREF_SASSIGN_LOCALSREF: {
		int lval = local_get(get_argument(0)).i;
		int rval = local_get(get_argument(1)).i;
		heap_string_assign(lval, heap_get_string(rval));
		break;
	}
	case SH_LOCAL_APUSHBACK_LOCALSREF: {
		int array = local_get(get_argument(0)).i;
		union vm_value val = vm_copy(local_get(get_argument(1)), AIN_STRING);
		heap_set_page(array, array_pushback(heap_get_page(array), val, AIN_ARRAY_STRING, -1));
		break;
	}
	case SH_S_ASSIGN_CALLSYS19: {
		struct string *name = get_func_stack_name(stack_pop().i);
		heap_string_assign(stack_pop().i, name);
		free_string(name);
		break;
	}
	case SH_S_ASSIGN_STR0: {
		int lval = stack_pop().i;
		heap_string_assign(lval, ain->strings[get_argument(0)]);
		break;
	}
	case SH_SASSIGN_LOCALSREF: {
		int lval = stack_pop().i;
		struct string *rval = heap_get_string(local_get(get_argument(0)).i);
		heap_string_assign(lval, rval);
		break;
	}
	case SH_STRUCTREF_SASSIGN_LOCALSREF: {
		int lval = member_get(get_argument(0)).i;
		int rval = local_get(get_argument(1)).i;
		heap_string_assign(lval, heap_get_string(rval));
		break;
	}
	case SH_LOCALSREF_EMPTY: {
		stack_push(!heap_get_string(local_get(get_argument(0)).i)->size);
		break;
	}
	case SH_GLOBAL_APUSHBACK_LOCALSREF: {
		int array = global_get(get_argument(0)).i;
		union vm_value val = vm_copy(local_get(get_argument(1)), AIN_STRING);
		heap_set_page(array, array_pushback(heap_get_page(array), val, AIN_ARRAY_STRING, -1));
		break;
	}
	case SH_STRUCT_APUSHBACK_LOCALSREF: {
		int array = member_get(get_argument(0)).i;
		union vm_value val = vm_copy(local_get(get_argument(1)), AIN_STRING);
		heap_set_page(array, array_pushback(heap_get_page(array), val, AIN_ARRAY_STRING, -1));
		break;
	}
	case SH_STRUCTSREF_EMPTY: {
		stack_push(!heap_get_string(member_get(get_argument(0)).i)->size);
		break;
	}
	case SH_GLOBALSREF_EMPTY: {
		stack_push(!heap_get_string(global_get(get_argument(0)).i)->size);
		break;
	}
	case SH_SASSIGN_STRUCTSREF: {
		int lval = stack_pop().i;
		int rval = member_get(get_argument(0)).i;
		heap_string_assign(lval, heap_get_string(rval));
		break;
	}
	case SH_SASSIGN_GLOBALSREF: {
		int lval = stack_pop().i;
		int rval = global_get(get_argument(0)).i;
		heap_string_assign(lval, heap_get_string(rval));
		break;
	}
	case SH_STRUCTSREF_NE_STR0: {
		struct string *a = heap_get_string(member_get(get_argument(0)).i);
		struct string *b = ain->strings[get_argument(1)];
		stack_push(!!strcmp(a->text, b->text));
		break;
	}
	case SH_GLOBALSREF_NE_STR0: {
		struct string *a = heap_get_string(global_get(get_argument(0)).i);
		struct string *b = ain->strings[get_argument(1)];
		stack_push(!!strcmp(a->text, b->text));
		break;
	}
	case SH_LOC_LT_IMM_OR_LOC_GE_IMM: {
		int i = local_get(get_argument(0)).i;
		stack_push(i < get_argument(1) || i >= get_argument(2));
		break;
	}
	case A_SORT_MEM: {
		int mno = stack_pop().i;
		int array = stack_pop_var()->i;
		array_sort_mem(heap[array].page, mno);
		break;
	}
	case DG_SET: {
		int fun = stack_pop().i;
		int obj = stack_pop().i;
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int dg_i = var->i;
				struct page *new_dg = delegate_new_from_method(obj, fun);
			if (dg_i > 0 && (size_t)dg_i < heap_size && heap[dg_i].ref > 0) {
				delete_page(dg_i);
				heap_set_page(dg_i, new_dg);
			} else {
				int new_slot = heap_alloc_page(new_dg);
				var->i = new_slot;
			}
		} else {
			int dg_i = stack_pop().i;
			if (dg_i > 0)
				delete_page(dg_i);
			else
				dg_i = heap_alloc_slot(VM_PAGE);
			heap_set_page(dg_i, delegate_new_from_method(obj, fun));
		}
		break;
	}
	case DG_ADD: {
		int fun = stack_pop().i;
		int obj = stack_pop().i;
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int dg_i = var->i;
			if (dg_i > 0 && (size_t)dg_i < heap_size && heap[dg_i].ref > 0) {
				struct page *dg = heap_get_delegate_page(dg_i);
				heap_set_page(dg_i, delegate_append(dg, obj, fun));
			} else {
				struct page *new_dg = delegate_append(NULL, obj, fun);
				int new_slot = heap_alloc_page(new_dg);
				var->i = new_slot;
			}
		} else {
			int dg_i = stack_pop().i;
			if (dg_i <= 0)
				dg_i = heap_alloc_slot(VM_PAGE);
			struct page *dg = heap_get_delegate_page(dg_i);
			heap_set_page(dg_i, delegate_append(dg, obj, fun));
		}
		break;
	}
	case DG_CALL: { // DG_TYPE, ADDR
		delegate_call(get_argument(0), get_argument(1));
		break;
	}
	case DG_NUMOF: {
		int dg = stack_pop().i;
		stack_push(delegate_numof(heap_get_delegate_page(dg)));
		break;
	}
	case DG_EXIST: {
		int fun = stack_pop().i;
		int obj = stack_pop().i;
		int dg_i = stack_pop().i;
		stack_push(delegate_contains(heap_get_delegate_page(dg_i), obj, fun));
		break;
	}
	case DG_ERASE: {
		int fun = stack_pop().i;
		int obj = stack_pop().i;
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int dg_i = var->i;
			if (dg_i > 0 && (size_t)dg_i < heap_size && heap[dg_i].ref > 0)
				delegate_erase(heap_get_delegate_page(dg_i), obj, fun);
		} else {
			int dg_i = stack_pop().i;
			delegate_erase(heap_get_delegate_page(dg_i), obj, fun);
		}
		break;
	}
	case DG_CLEAR: {
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int slot = var->i;
			if (slot > 0 && (size_t)slot < heap_size && heap[slot].ref > 0)
				heap_set_page(slot, delegate_clear(heap_get_delegate_page(slot)));
		} else {
			int slot = stack_pop().i;
			if (!slot)
				break;
			heap_set_page(slot, delegate_clear(heap_get_delegate_page(slot)));
		}
		break;
	}
	case DG_COPY: {
		stack_push(vm_copy_page(heap_get_delegate_page(stack_pop().i)));
		break;
	}
	case DG_ASSIGN: {
		// v14: destination is a 2-slot variable reference (heap_idx, page_idx)
		// Stack: [dst_ref(2-slot), src_delegate_slot]
		int set_i = stack_pop().i;
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int dst_i = var->i;
			struct page *set = heap_get_delegate_page(set_i);
			struct page *new_dg = copy_page(set);
			delegate_trace_in_call("DG_ASSIGN to", dst_i);
			if (dst_i > 0 && (size_t)dst_i < heap_size && heap[dst_i].ref > 0) {
				// The original clears the delegate and adds the source's
				// entries to it (0x66fc27, 0x66fc2c); a new page likewise
				// has no call in progress, so a call of dst ends here.
				delete_page(dst_i);
				heap_set_page(dst_i, new_dg);
			} else {
				// Uninitialized delegate slot — allocate and write back
				int new_slot = heap_alloc_page(new_dg);
				var->i = new_slot;
			}
		} else {
			int dst_i = stack_pop().i;
			struct page *set = heap_get_delegate_page(set_i);
			struct page *new_dg = copy_page(set);
			delete_page(dst_i);
			heap_set_page(dst_i, new_dg);
		}
		stack_push(set_i);
		break;
	}
	case DG_PLUSA: {
		// v14: destination is a 2-slot variable reference (heap_idx, page_idx)
		// Stack: [dst_ref(2-slot), src_delegate_slot]
		int add_i = stack_pop().i;
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int dst_i = var->i;
			struct page *add = heap_get_delegate_page(add_i);
			struct page *dst = heap_get_delegate_page(dst_i);
			delegate_trace_in_call("DG_PLUSA to", dst_i);
			struct page *result = delegate_plusa(dst, add);
			if (dst_i > 0 && (size_t)dst_i < heap_size && heap[dst_i].ref > 0) {
				heap_set_page(dst_i, result);
			} else {
				// Uninitialized delegate slot — allocate and write back
				int new_slot = heap_alloc_page(result);
				var->i = new_slot;
			}
		} else {
			int dst_i = stack_pop().i;
			struct page *add = heap_get_delegate_page(add_i);
			struct page *dst = heap_get_delegate_page(dst_i);
			heap_set_page(dst_i, delegate_plusa(dst, add));
		}
		stack_push(add_i);
		break;
	}
	case DG_MINUSA: {
		// v14: destination is a 2-slot variable reference (heap_idx, page_idx)
		// Stack: [dst_ref(2-slot), src_delegate_slot]
		int minus_i = stack_pop().i;
		if (ain->version >= 14) {
			union vm_value *var = stack_pop_var();
			int dst_i = var->i;
			struct page *minus = heap_get_delegate_page(minus_i);
			struct page *dst = heap_get_delegate_page(dst_i);
			delegate_trace_in_call("DG_MINUSA from", dst_i);
			struct page *result = delegate_minusa(dst, minus);
			if (dst_i > 0 && (size_t)dst_i < heap_size && heap[dst_i].ref > 0) {
				heap_set_page(dst_i, result);
			} else {
				int new_slot = heap_alloc_page(result);
				var->i = new_slot;
			}
		} else {
			int dst_i = stack_pop().i;
			struct page *minus = heap_get_delegate_page(minus_i);
			struct page *dst = heap_get_delegate_page(dst_i);
			heap_set_page(dst_i, delegate_minusa(dst, minus));
		}
		stack_push(minus_i);
		break;
	}
	case DG_POP: {
		heap_unref(stack_pop().i);
		break;
	}
	case DG_NEW_FROM_METHOD: {
		int fun = stack_pop().i;
		int obj = stack_pop().i;
		// v14: Do NOT resolve JUMP+FUNC thunks here.  The method's
		// body lives at the JUMP target and may read struct members,
		// create inner delegates, etc.  Resolving to the inner lambda
		// bypasses the outer method's logic and breaks delegate dispatch.
		if (fun < 0 && ain->version >= 14) {
			// v14: null method name → create empty delegate.
			// Game code checks Delegate.Empty() and skips null delegates.
			int slot = heap_alloc_slot(VM_PAGE);
			heap_set_page(slot, NULL);
			stack_push(slot);
			break;
		}
		// v14: only a lambda keeps the creating frame's local page as
		// its environment (X_GETENV); the original (0x6522c0) passes
		// the current local page when the function descriptor's lambda
		// flag is set and -1 otherwise. Lambdas without the flag never
		// use X_GETENV. The object is not retained (delegate_page_register).
		int env = 0;
		if (ain->version >= 14 && fun < ain->nr_functions
				&& ain->functions[fun].is_lambda) {
			env = local_page_slot();
		}
		if (obj == -1 && ain->version >= 14) {
			obj = local_page_slot();
		}
		int slot = heap_alloc_page(delegate_new_from_method_env(obj, fun, env));
		stack_push(slot);
		break;
	}
	case DG_CALLBEGIN: { // DG_TYPE
		int dg_no = get_argument(0);
		if (dg_no < 0 || dg_no >= ain->nr_delegates)
			VM_ERROR("Invalid delegate index");
		struct ain_function_type *dg = &ain->delegates[dg_no];
		// Stack before: [dg_page, arg_slot0, ..., arg_slotN]
		// Stack after:  [arg_slot0, ..., arg_slotN, dg_page, 0(dg_index)]
		int arg_slots = delegate_param_slots(dg);
		int dg_page = stack_peek(arg_slots).i;
		for (int i = 0; i < arg_slots; i++) {
			int pos = (stack_ptr - arg_slots) + i;
			stack[pos-1] = stack[pos];
		}
		stack[stack_ptr-1].i = dg_page;
		stack_push(0);
		// v14: the call starts at the first entry and covers the entries
		// there are now (0x66daf3-0x66db08, page.c).
		if (ain->version >= 14) {
			delegate_trace_in_call("DG_CALLBEGIN of", dg_page);
			delegate_call_begin(heap_get_delegate_page(dg_page));
		}

		// XXX: If the delegate has a return value, we push dummy value(s)
		//      so that DG_CALL can replace them.
		//      v14 2-slot types (AIN_IFACE, AIN_OPTION, etc.) need 2 slots.
		{
			int ret_slots = delegate_return_slots(&dg->return_type);
			for (int i = 0; i < ret_slots; i++)
				stack_push(0);
		}
		break;
	}
	case DG_NEW: {
		// DG_NEW: create empty delegate, push slot.
		// v14: use a proper DELEGATE_PAGE (nr_vars=0) instead of NULL page.
		// heap_get_delegate_page rejects non-DELEGATE_PAGE, so NULL would
		// cause delegate operations (Empty, numof, assign) to malfunction.
		stack_push(heap_alloc_page(alloc_page(DELEGATE_PAGE, 0, 0)));
		break;
	}
	case DG_STR_TO_METHOD: {
		// Resolve method name string to function index
		// v14: stack has [obj_page, string_slot], arg = delegate type
		int str_slot = stack_pop().i;
		struct string *name = heap_get_string(str_slot);

		int fno = -1;
		if (name && name->size > 0) {
			fno = ain_get_function(ain, name->text);
			if (fno < 0 && ain->version >= 14) {
				int obj_page = stack_peek(0).i;
				if (obj_page <= 0) {
					for (int fr = call_stack_ptr - 1; fr >= 0 && obj_page <= 0; fr--) {
						if (call_stack[fr].struct_page > 0)
							obj_page = call_stack[fr].struct_page;
					}
				}
				if (obj_page > 0 && heap_index_valid(obj_page) && heap[obj_page].page
				    && heap[obj_page].page->type == STRUCT_PAGE) {
					int sidx = heap[obj_page].page->index;
					if (sidx >= 0 && sidx < ain->nr_structures) {
						char buf[512];
						snprintf(buf, sizeof(buf), "%s@%s",
							ain->structures[sidx].name, name->text);
						fno = ain_get_function(ain, buf);
						if (fno < 0 && ain->structures[sidx].nr_members > 0
						    && ain->structures[sidx].members[0].type.data == AIN_WRAP) {
							int parent = ain->structures[sidx].members[0].type.struc;
							if (parent >= 0 && parent < ain->nr_structures) {
								snprintf(buf, sizeof(buf), "%s@%s",
									ain->structures[parent].name, name->text);
								fno = ain_get_function(ain, buf);
							}
						}
					}
				}
			}
			// fno may be -1 if the method wasn't found; caller handles it.
		}
		heap_unref(str_slot);
		stack_push(fno);
		break;
	}
	case X_MOV: {
		// X_MOV n, offset: rotate top n stack slots.
		// Top `offset` values move to the bottom of the n-slot window.
		// Stack size does NOT change. Equivalent to SWAP when n=2,offset=1.
		int n = get_argument(0);
		int offset = get_argument(1);
		if (n > 1 && offset > 0 && offset < n) {
			union vm_value tmp_buf[16];
			union vm_value *buf = (n <= 16) ? tmp_buf : malloc(n * sizeof(union vm_value));
			for (int i = 0; i < n; i++) {
				buf[i] = stack[stack_ptr - n + i];
			}
			for (int i = 0; i < n; i++) {
				stack[stack_ptr - n + i] = buf[(i + n - offset) % n];
			}
			if (buf != tmp_buf) free(buf);
		}
		break;
	}
	case X_REF: {
		// X_REF n: dereference a 2-slot variable reference and push n consecutive values.
		// n=0 is valid: just consume the 2-slot reference (discard without reading).
		int n = get_argument(0);
		if (n < 0) n = 0;
		if (n == 0) {
			stack_pop(); // var_idx
			stack_pop(); // heap_idx
			break;
		}
		int32_t var_idx = stack_pop().i;
		int32_t heap_idx = stack_pop().i;
		struct page *page = NULL;
		// heap[0] is the guard page — never read from it (it absorbs
		// stray writes and contains garbage data).
		if (heap_idx > 0 && (size_t)heap_idx < heap_size && heap[heap_idx].ref > 0
		    && heap[heap_idx].type == VM_PAGE)
			page = heap[heap_idx].page;
		// v14: auto-unwrap wrap<T> boxes
		// If heap_idx points to a wrap box (STRUCT_PAGE, index==-1),
		// dereference to the inner value and read from that page instead.
		if (ain->version >= 14 && page && page->type == STRUCT_PAGE
		    && page->index == -1 && page->nr_vars >= 1) {
			int inner = page->values[0].i;
			page = NULL;
			if (inner >= 0 && (size_t)inner < heap_size
			    && heap[inner].ref > 0 && heap[inner].type == VM_PAGE)
				page = heap[inner].page;
		}
		if (page && var_idx >= 0 && var_idx + n <= page->nr_vars) {
			// read from resolved page
			for (int i = 0; i < n; i++) {
				stack_push(page->values[var_idx + i]);
			}
			// v14: track null-array source for FFI ref-array write-back.
			// When X_REF pushes a null value (<=0) from a struct member,
			// save the source so FFI can allocate a slot and write it back.
			// Both -1 (uninitialized) and 0 (guard page) are invalid array refs.
			if (ain->version >= 14 && n == 1 && page->values[var_idx].i <= 0
			    && page->type == STRUCT_PAGE) {
				extern int xref_null_src_page;
				extern int xref_null_src_var;
				xref_null_src_page = heap_idx;
				xref_null_src_var = var_idx;
			}
		} else if (ain->version >= 14 && page && page->type == STRUCT_PAGE
			   && page->index >= 0 && page->index < ain->nr_structures
			   && n > 0 && var_idx >= page->nr_vars) {
			// v14 virtual method table lookup.
			// var_idx >= nr_vars means it's an interface method call.
			// method_idx is relative to the struct's own fields:
			//   method_idx = var_idx - nr_vars
			// Note: page->values[0].i is the vtable ARRAY heap ref (a large
			// heap index), NOT a vtbase offset — do not subtract it.
			struct ain_struct *s = &ain->structures[page->index];
			int method_idx = var_idx - page->nr_vars;
			if (s->nr_vmethods > 0 && method_idx >= 0
			    && method_idx + n <= s->nr_vmethods) {
				for (int i = 0; i < n; i++)
					stack_push((union vm_value){.i = s->vmethods[method_idx + i]});
			} else if (s->nr_vmethods > 0 && var_idx >= 0
				   && var_idx + n <= s->nr_vmethods) {
				// Fallback: var_idx directly as vmethods index
				for (int i = 0; i < n; i++)
					stack_push((union vm_value){.i = s->vmethods[var_idx + i]});
			} else {
				for (int i = 0; i < n; i++)
					stack_push(0);
			}
		} else {
			// When heap_idx <= 0 (guard page or null ref), push -1 to
			// propagate null consistently. Bytecode null checks use
			// "== -1", so pushing 0 would bypass them and cause garbage
			// reads from the guard page. Only do this for null refs;
			// other fallback cases (valid heap but bad var_idx) push 0.
			int null_val = (heap_idx <= 0) ? -1 : 0;
			for (int i = 0; i < n; i++) {
				stack_push(null_val);
			}
		}
		break;
	}
	case X_ASSIGN: {
		// X_ASSIGN n: stack = [..., heap_idx, page_idx, v0..v(n-1)]
		// Pop n values, pop 2-slot ref, write values, push values back.
		// n=0 is valid: just pop the 2-slot ref (cleanup after X_A_INIT).
		int n = get_argument(0);
		if (n < 0) n = 0;
		if (n == 0) {
			// n=0: just consume the 2-slot reference, no values to write.
			stack_pop(); // page_index
			stack_pop(); // heap_index
			break;
		}
		union vm_value small_buf[64];
		union vm_value *vals = (n <= 64) ? small_buf : malloc(n * sizeof(union vm_value));
		for (int i = n - 1; i >= 0; i--) {
			vals[i] = stack_pop();
		}
		// Peek at stack to get page info for ref counting before pop_var consumes it
		int32_t xa_page_index = stack_peek(0).i;
		int32_t xa_heap_index = stack_peek(1).i;
		if (unlikely(stage2_trace_enabled) && stage2_trace_watch_fno >= 0)
			vm_stage2_trace_page_event("assign-before", xa_heap_index, xa_page_index, vals[0].i, n);
		union vm_value *var = stack_pop_var();
		if (var && var != dummy_var) {
			// Get page for type-aware ref counting (v14 fix)
			struct page *xa_page = NULL;
			if (heap_index_valid(xa_heap_index) && heap[xa_heap_index].type == VM_PAGE)
				xa_page = heap[xa_heap_index].page;
			// Clamp to the page: v14 bytecode occasionally issues X_ASSIGN
			// past the end of a small page (heap-buffer-overflow on both the
			// old-value read and the write). Skip the out-of-bounds tail;
			// the stack pushes below still restore all n values.
			int writable = n;
			if (xa_page && xa_page_index >= 0 && xa_page_index + n > xa_page->nr_vars) {
				writable = xa_page->nr_vars - xa_page_index;
				if (writable < 0) writable = 0;
				WARNING("X_ASSIGN %d past end of page (page_index=%d nr_vars=%d); clamping to %d",
				        n, xa_page_index, xa_page->nr_vars, writable);
			}
			// In v14 the compiler emits DELETE for the previous owner and
			// SP_INC/A_REF for shared values. X_ASSIGN transfers that prepared
			// ownership; adding another ref leaks, and dropping the old value
			// here repeats the bytecode's DELETE (possibly after slot reuse).
			for (int i = 0; i < writable; i++) {
				if (ain->version < 14 && xa_page) {
					enum ain_data_type vtype = variable_type(xa_page, xa_page_index + i, NULL, NULL);
					switch (vtype) {
					case AIN_FUNC_TYPE:
						if (ain->version < 11)
							break;
						// fallthrough: preserve the v11-v13 path
					case AIN_STRING:
					case AIN_STRUCT:
					case AIN_DELEGATE:
					case AIN_ARRAY_TYPE:
					case AIN_ARRAY:
					case AIN_WRAP:
					case AIN_IFACE_WRAP:
					case AIN_OPTION:
					case AIN_REF_TYPE:
					case AIN_IFACE: {
						int new_slot = vals[i].i;
						int old_slot = var[i].i;
						// Ref new BEFORE unref old (safe for self-assignment)
						if (new_slot > 0 && heap_index_valid(new_slot))
							heap_ref(new_slot);
						if (old_slot > 0 && heap_index_valid(old_slot))
							heap_unref(old_slot);
						break;
					}
					default:
						break;
					}
				}
				var[i] = vals[i];
			}
		}
		if (unlikely(stage2_trace_enabled) && stage2_trace_watch_fno >= 0)
			vm_stage2_trace_page_event("assign-after", xa_heap_index, xa_page_index, vals[0].i, n);
		for (int i = 0; i < n; i++) {
			stack_push(vals[i]);
		}
		if (vals != small_buf) free(vals);
		break;
	}
	case X_DUP: {
		// X_DUP n: duplicate top n values on stack
		int n = get_argument(0);
		if (n <= 0) n = 1;
		int base = stack_ptr - n;
		for (int i = 0; i < n; i++) {
			stack_push(stack[base + i]);
		}
		break;
	}
	case X_GETENV: {
		// X_GETENV: replace PUSHLOCALPAGE with parent environment page.
		int env_result;
		if (ain->version >= 14 && call_stack[call_stack_ptr-1].env_page > 0) {
			env_result = call_stack[call_stack_ptr-1].env_page;
		} else {
			env_result = struct_page_slot();
			if (unlikely(resume_trace != 0) && ain->version >= 14 && resume_trace_on()
			    && resume_trace_no_env++ < 40)
				NOTICE("RTRACE no-env n=%u fno=%d frame=%d", resume_trace_no_env,
					call_stack[call_stack_ptr-1].fno, call_stack_ptr - 1);
		}
		stack[stack_ptr - 1].i = env_result;
		break;
	}
	case X_SET: {
		// X_SET: assign value to variable reference (like X_ASSIGN 1 but no argument)
		// Unlike X_ASSIGN, X_SET is followed by DELETE (not SP_INC), so it must
		// handle ref counting internally for ref-counted types.
		// stack: [..., heap_idx, page_idx, value]
		union vm_value val = stack_pop();
		int32_t page_index = stack_pop().i;
		int32_t heap_index = stack_pop().i;
		if (heap_index_valid(heap_index) && heap[heap_index].page
		    && page_index >= 0 && page_index < heap[heap_index].page->nr_vars) {
			struct page *page = heap[heap_index].page;
			// Check if variable is ref-counted type
			enum ain_data_type dtype = variable_type(page, page_index, NULL, NULL);
			switch (dtype) {
			case AIN_STRING:
			case AIN_STRUCT:
			case AIN_DELEGATE:
			case AIN_ARRAY_TYPE:
			case AIN_ARRAY:
			case AIN_WRAP:
			case AIN_REF_TYPE:
				// Unref old value
				if (page->values[page_index].i != -1)
					heap_unref(page->values[page_index].i);
				// Ref new value
				if (val.i != -1)
					heap_ref(val.i);
				break;
			default:
				break;
			}
			page->values[page_index] = val;
		}
		stack_push(val);
		break;
	}
	case X_ICAST: {
		// X_ICAST target_type: interface cast (v14), original 0x66c540.
		// The object stays on the stack (TOS is read, not popped) and two
		// slots are pushed after it:
		//   same type (0x66c727):        [obj, 0, 0]
		//   interface pair hit (0x66c752): [obj, vtable offset, 0]
		//   failure (0x66c6bc..0x66c6d3): TOS itself is rewritten to -1,
		//                                then push 0, push 1 -> [-1, 0, 1]
		// i.e. [object or -1, vtable offset, failure flag], net +2. The
		// bytecode either POPs the flag and stores [obj, vtoff] into an
		// interface variable (X_MOV 4 2; X_ASSIGN 2), or tests the flag
		// with X_MOV 2 1; POP; PUSH 1; GTE ("x as I ?? null", e.g.
		// CSpriteParts@Get#1). A null object (-1) fails silently. A slot
		// >= 0 that is not a struct page (0x67ac30 checks the page type 4
		// at 0x67ac8e: a string, an array, a local or a delegate page, a
		// freed slot) logs "構造体ページの取得に失敗" and fails; so does a
		// struct page without type information (a wrap box here).
		int target_type = get_argument(0);
		int32_t page_idx = stack_peek(0).i;
		int vtoff = 0;
		bool found = false;
		if (heap_index_valid(page_idx) && heap[page_idx].type == VM_PAGE
		    && heap[page_idx].page && heap[page_idx].page->type == STRUCT_PAGE) {
			struct page *p = heap[page_idx].page;
			int sidx = p->index;
			if (sidx >= 0 && sidx < ain->nr_structures) {
				// Direct type match: struct IS the target type
				if (sidx == target_type) {
					found = true;
					vtoff = 0;
				}
				// Interface check: struct implements target interface
				if (!found) {
					struct ain_struct *s = &ain->structures[sidx];
					for (int i = 0; i < s->nr_interfaces; i++) {
						if (s->interfaces[i].struct_type == target_type) {
							vtoff = s->interfaces[i].vtable_offset;
							found = true;
							break;
						}
					}
				}
			}
		} else if (page_idx >= 0) {
			// 0x66c5ad: "構造体ページの取得に失敗" (not fatal)
			static int icast_warn = 0;
			if (icast_warn++ < 5)
				WARNING("X_ICAST: slot %d is not a struct page (heap type %d, page type %d)",
					page_idx, heap_index_valid(page_idx) ? heap[page_idx].type : -1,
					heap_index_valid(page_idx) && heap[page_idx].type == VM_PAGE && heap[page_idx].page
					? heap[page_idx].page->type : -1);
		}
		if (found) {
			stack_push((union vm_value){.i = vtoff});
			stack_push((union vm_value){.i = 0});
		} else {
			stack[stack_ptr - 1].i = -1;
			stack_push((union vm_value){.i = 0});
			stack_push((union vm_value){.i = 1});
		}
		break;
	}
	case X_OP_SET: {
		// X_OP_SET arg: assign to multi-slot variable
		// 0x66fcb0: operands 0x10001 and 0x10003 carry three slots
		// [object, vtable offset, flag] (0x66fd1d sets the three-slot
		// mark for exactly those two); every other operand carries two
		// [value, flag]. The low word of 0x10001 is 1, so masking it
		// would read one slot. The game only emits 1, 2, 0x10002, 0x10003.
		int arg = get_argument(0);
		int n = (arg == 0x10001 || arg == 0x10003) ? 3 : 2;
		union vm_value vals[8];
		for (int i = n - 1; i >= 0; i--) {
			vals[i] = stack_pop();
		}
		// Peek at 2-slot ref to determine variable types for ref counting
		int32_t peek_page_idx = stack_peek(0).i;
		int32_t peek_heap_idx = stack_peek(1).i;
		struct page *target_page = NULL;
		if (peek_heap_idx >= 0 && (size_t)peek_heap_idx < heap_size
		    && heap[peek_heap_idx].ref > 0 && heap[peek_heap_idx].type == VM_PAGE)
			target_page = heap[peek_heap_idx].page;
		union vm_value *var = stack_pop_var();
		if (var && target_page) {
			for (int i = 0; i < n; i++) {
				// Check variable type for ref counting
				enum ain_data_type dtype = variable_type(target_page, peek_page_idx + i, NULL, NULL);
				if (dtype == AIN_OPTION && variable_option_is_value(target_page, peek_page_idx + i))
					dtype = AIN_INT; // plain value payload: no ref counting
				switch (dtype) {
				case AIN_STRING:
				case AIN_STRUCT:
				case AIN_DELEGATE:
				case AIN_ARRAY_TYPE:
				case AIN_ARRAY:
				case AIN_WRAP:
				case AIN_OPTION:
				case AIN_IFACE:
				case AIN_IFACE_WRAP:
				case AIN_REF_TYPE:
					// Ref new value, unref old value
					if (vals[i].i > 0) heap_ref(vals[i].i);
					if (var[i].i > 0 && var[i].i != -1) heap_unref(var[i].i);
					break;
				default:
					break;
				}
				var[i] = vals[i];
			}
		} else if (var) {
			for (int i = 0; i < n; i++) {
				var[i] = vals[i];
			}
		}
		for (int i = 0; i < n; i++) {
			stack_push(vals[i]);
		}
		break;
	}
	case X_A_INIT: {
		// X_A_INIT arg: stack=[page, idx, size] → create array, assign to (page,idx), push slot
		// arg is NOT the data type — get actual type from variable definition
		int arg = get_argument(0);
		int size = stack_pop().i;
		int var_idx = stack_pop().i;
		int heap_idx = stack_pop().i;
		// Get data type from variable definition
		int struct_type = -1;
		enum ain_data_type data_type = AIN_ARRAY_INT; // fallback
		if (heap_idx == 0 && var_idx >= 0 && var_idx < ain->nr_globals) {
			data_type = ain->globals[var_idx].type.data;
			struct_type = ain->globals[var_idx].type.struc;
		} else if (heap_index_valid(heap_idx) && heap[heap_idx].page) {
			data_type = variable_type(heap[heap_idx].page, var_idx, &struct_type, NULL);
		}
		// X_A_INIT's immediate controls default initialization, not element
		// width (native 0x66e697 -> 0x67f4a0 / 0x67fee0). Width and type come
		// from the declaration (0x679432 -> 0x653420).
		const struct ain_type *decl = NULL;
		if (heap_idx == 0 && var_idx >= 0 && var_idx < ain->nr_globals)
			decl = &ain->globals[var_idx].type;
		else if (heap_index_valid(heap_idx) && heap[heap_idx].page)
			decl = variable_decltype(heap[heap_idx].page, var_idx);
		if ((arg == 0 || ain->version >= 14) && decl && decl->array_type &&
		    (data_type == AIN_ARRAY || data_type == AIN_REF_ARRAY)) {
			const struct ain_type *elem = decl->array_type;
			enum ain_data_type value = array_value_page_type(elem);
			if (value != AIN_VOID) {
				data_type = value;
			} else if (elem->data == AIN_STRING) {
				data_type = AIN_ARRAY_STRING;
			} else if (elem->data == AIN_STRUCT) {
				data_type = AIN_ARRAY_STRUCT; struct_type = elem->struc;
			}
		}
		// The concrete cases above have one slot per element. An element
		// that stays generic takes the slots of its declared type: an
		// interface or a wrap of one is (object, vtable offset), an option
		// its payload and a flag. Native 0x679432 -> 0x653420 stores that
		// count in the page (+0x48) from the declaration; the immediate
		// only chooses whether the elements are default-initialized
		// (0x66e697). A literal is "PUSH size; X_A_INIT 0; ...; X_ASSIGN
		// size * slots", so a sized page needs size * slots slots
		// (0x67fee0): FrameInfo@GetParams stores 19 two-slot elements with
		// X_ASSIGN 38. Such a page also records its layout (elem_slots), so
		// that only the first slot of an element is counted as a reference.
		// Not as the original:
		//  - An empty page keeps the immediate + 1 it always had. Nothing
		//    can be read from it, and the Array library gives it its stride
		//    and layout with the first multi-slot element it stores.
		//  - The immediate + 1 also remains for a sized page whose
		//    declaration cannot be resolved; that page keeps the older rule,
		//    every slot a reference.
		//  - The elements of a sized page start as -1 in every slot. Natively
		//    immediate 0 leaves them unset (a literal: the X_ASSIGN after it
		//    stores every slot) and a non-zero one default-initializes them
		//    (0x67f4a0 -> 0x67fe20 -> 0x656970). Of those defaults only the
		//    option's is made here (none, below). An interface element
		//    natively starts as (-1, 0) (0x6569b8) and is (-1, -1) here; a
		//    string, delegate or nested array element that stays generic
		//    natively gets its object (0x6569fc, 0x656a2e, 0x6569dd) and is
		//    -1 here.
		// This AIN has 32 sized multi-slot X_A_INIT with immediate 0, all
		// literals, and three with immediate 1 that no X_ASSIGN follows:
		// MatchingInfo@2 (FrontWorker, 3 option<wrap<Worker>>) and
		// AdvTransition@2 (m_partsBg and m_partsMask, 2 ICGParts each). For
		// these the declared count equals immediate + 1, so their pages have
		// the slots they always had and gain the layout. MatchingInfo's page
		// is replaced at once by the only constructor in use (MatchingInfo@0
		// with two arguments); AdvTransition@0 reads the first slot of each
		// element, whose -1 makes its DELETE do nothing, and then stores both
		// slots.
		// A one-slot element that stays generic (a ref struct, a nested
		// array, a delegate, a wrap of a struct) takes its declared count
		// too: size slots whatever the immediate is, where immediate 1 gave
		// size * 2 before. elkeditor::detail::CEmitterTimeLine@2 (11 ref
		// structs) is the one such place in this AIN.
		int elem_slots = arg + 1;
		int sized_slots = elem_slots, multi_slots = 0;
		if (ain->version >= 14 && decl && decl->array_type
		    && (data_type == AIN_ARRAY || data_type == AIN_REF_ARRAY)) {
			sized_slots = ss_type_slot_count(decl->array_type);
			if (sized_slots > 1)
				multi_slots = sized_slots;
		}
		// Allocate array slot and page
		int slot = heap_alloc_slot(VM_PAGE);
		if (size > 0) {
			if (data_type == AIN_ARRAY || data_type == AIN_REF_ARRAY) {
				// Generic array (v14 type erasure) — create flat value array.
				int phys_size = size * sized_slots;
				struct page *page = alloc_page(ARRAY_PAGE, data_type, phys_size);
				for (int i = 0; i < phys_size; i++)
					page->values[i].i = -1;
				// A non-zero immediate: an option element starts as none,
				// its value slots -1 and its last slot the number of option
				// layers (0x656a44: 0x653610 + 1), 1 for option<T>, which
				// is what Array.Alloc gives it (array_option_resize).
				if (arg && multi_slots && decl->array_type->data == AIN_OPTION) {
					int none = 0;
					for (const struct ain_type *t = decl->array_type;
					     t && (t->data == AIN_OPTION || t->data == AIN_UNKNOWN_TYPE_87);
					     t = t->array_type)
						none++;
					for (int i = sized_slots - 1; i < phys_size; i += sized_slots)
						page->values[i].i = none;
				}
				// Store the stride in struct_type for X_A_SIZE to use
				page->array.struct_type = sized_slots;
				page->array.rank = 1;
				page->array.elem_slots = multi_slots;
				heap_set_page(slot, page);
			} else if (ain->version >= 14 && arg == 0 && data_type == AIN_ARRAY_STRING) {
				// A literal: natively immediate 0 leaves the elements unset
				// (0x67fee0). The X_ASSIGN after it stores every element
				// and releases nothing, so a string made here would never
				// be released.
				struct page *page = alloc_page(ARRAY_PAGE, data_type, size);
				for (int i = 0; i < size; i++)
					page->values[i].i = -1;
				page->array.struct_type = struct_type;
				page->array.rank = 1;
				heap_set_page(slot, page);
			} else {
				union vm_value dim = { .i = size };
				heap_set_page(slot, alloc_array(1, &dim, data_type, struct_type, false));
				if (ain->version >= 14 && arg && data_type == AIN_ARRAY_STRUCT
				    && struct_type >= 0 && struct_type < ain->nr_structures) {
					// 0x67fe20 -> 0x656a12 -> 0x679b30(type, 1) constructs
					// every value object, including its no-argument ctor.
					// Reacquire the heap page after each reentrant VM call.
					for (int i = 0; i < size; i++) {
						int value = vm_construct_struct(struct_type);
						heap[slot].page->values[i].i = value;
					}
				}
			}
		} else {
			// size=0: create an empty array page to preserve type metadata
			// (struct_type, data_type) for later EmplaceBack calls.
			struct page *page = alloc_page(ARRAY_PAGE,
				data_type, 0);
			page->array.rank = 1;
			// For generic arrays, store elem_slots (not the struct index)
			// so X_A_SIZE can correctly compute logical size.
			if (data_type == AIN_ARRAY || data_type == AIN_REF_ARRAY)
				page->array.struct_type = elem_slots;
			else
				page->array.struct_type = struct_type;
			heap_set_page(slot, page);
		}
		// Install the fresh array; v14 bytecode already DELETEd the old owner.
		if (heap_index_valid(heap_idx) && heap[heap_idx].page &&
		    var_idx >= 0 && var_idx < heap[heap_idx].page->nr_vars) {
			int old_slot = heap[heap_idx].page->values[var_idx].i;
			heap[heap_idx].page->values[var_idx].i = slot;
			// The fresh slot ownership transfers to the variable.
			// X_A_INIT leaves a borrowed result consumed by POP.
			if (ain->version < 14 && old_slot > 0 && heap_index_valid(old_slot))
				heap_unref(old_slot);
		}
		stack_push(slot);
		break;
	}
	case X_A_SIZE: {
		// X_A_SIZE: push logical element count
		// For generic arrays (AIN_ARRAY) with multi-slot elements,
		// divide nr_vars by elem_slots (stored in array.struct_type).
		int slot = stack_pop().i;
		struct page *page = (heap_index_valid(slot) && heap[slot].page) ? heap[slot].page : NULL;
		int size = page ? page->nr_vars : 0;
		// For generic arrays with multi-slot elements, return logical size
		if (page && (page->a_type == AIN_ARRAY || page->a_type == AIN_REF_ARRAY)
		    && page->array.struct_type > 1) {
			size = size / page->array.struct_type;
		}
		stack_push(size);
		break;
	}
	case X_TO_STR: {
		// X_TO_STR type: convert top of stack value to string
		int type = get_argument(0);
		union vm_value val = stack_pop();
		struct string *s;
		switch (type) {
		case AIN_INT:
		case AIN_LONG_INT:
			s = integer_to_string(val.i);
			break;
		case AIN_BOOL:
			// 0x66c1a6: type 47 is the literal "true" / "false"
			// (0x7e3c28 / 0x7e3c30), not "%d". Used by the ToString
			// methods of CASAnchor, ShopDisplayUnit, Worker, ... and
			// by SaveObjectParam@Encode.
			s = cstr_to_string(val.i ? "true" : "false");
			break;
		case AIN_FLOAT:
			s = float_to_string(val.f, 6);
			break;
		case AIN_STRING:
			// Already a string — ref it
			s = string_ref(heap_get_string(val.i));
			heap_unref(val.i);
			break;
		default:
			s = integer_to_string(val.i);
			break;
		}
		stack_push_string(s);
		break;
	}
	// -- NOOPs ---
	case FUNC: {
		break;
	}
	default:
#ifdef DEBUGGER_ENABLED
		if ((opcode & OPTYPE_MASK) == BREAKPOINT) {
			dbg_handle_breakpoint();
			return execute_instruction(opcode & ~OPTYPE_MASK);
		}
#endif
		VM_ERROR("Illegal opcode: 0x%04x", opcode);
	}
	return opcode;
}

static int vm_execute_depth = 0;

static void vm_execute(void)
{
	vm_execute_depth++;
	if (vm_execute_depth > 10) {
		static int ved_warn = 0;
		if (ved_warn++ < 3)
			WARNING("vm_execute: recursion depth %d (ip=0x%lX csp=%d)",
				vm_execute_depth, (unsigned long)instr_ptr, call_stack_ptr);
		vm_execute_depth--;
		return;
	}
	for (;;) {
		uint16_t opcode;
		if (instr_ptr == VM_RETURN) {
			vm_execute_depth--;
			return;
		}
		if (unlikely(instr_ptr >= ain->code_size)) {
			VM_ERROR("Illegal instruction pointer: 0x%08lX", instr_ptr);
		}
		opcode = get_opcode(instr_ptr);
		insn_count++;
		// Debug: single-function opcode trace. Set XSYS4_TRACE_FNO=<fno>
		// to log every instruction executed inside that function (address,
		// opcode, top two stack values), gated to >42s so startup noise
		// doesn't exhaust the budget. Used to walk bytecode against the
		// ain dump when a script-visible value goes wrong.
		{
			static int trace_fno = -2;
			static int trace_left = 6000;
			if (unlikely(trace_fno == -2)) {
				const char *tf = getenv("XSYS4_TRACE_FNO");
				trace_fno = tf ? atoi(tf) : -1;
			}
			if (unlikely(trace_fno >= 0) && trace_left > 0 && call_stack_ptr > 0
			    && call_stack[call_stack_ptr-1].fno == trace_fno
			    && SDL_GetTicks() > 42000) {
				WARNING("T %05lX %04x s[%d]=%d,%d", instr_ptr, opcode, stack_ptr,
					stack_ptr > 0 ? stack[stack_ptr-1].i : 0,
					stack_ptr > 1 ? stack[stack_ptr-2].i : 0);
				trace_left--;
			}
		}
		// Heartbeat: log current function every 50M instructions
		if (unlikely((insn_count & 0x2FFFFFF) == 0)) {
			int cfno = (call_stack_ptr > 0) ? call_stack[call_stack_ptr-1].fno : -1;
			WARNING("heartbeat: %lluM insns fno=%d depth=%d ip=0x%X op=0x%X",
				insn_count/1000000, cfno, call_stack_ptr, instr_ptr, opcode);
			if (call_stack_ptr > 1) {
				static int _deep_dump = 0;
				int dump_n = (call_stack_ptr > 100 && _deep_dump < 1) ? call_stack_ptr : 4;
				if (dump_n > 4) _deep_dump++;
				for (int _h = call_stack_ptr-1; _h >= 0 && _h >= call_stack_ptr-dump_n; _h--) {
					int _hfno = call_stack[_h].fno;
					WARNING("  stack[%d]: fno=%d '%s'", _h, _hfno,
						(_hfno >= 0 && _hfno < ain->nr_functions && ain->functions[_hfno].name) ? display_game0(ain->functions[_hfno].name) : "?");
				}
				// Show bottom frames (game scene context)
				if (call_stack_ptr > 6) {
					for (int _h = 0; _h < 6; _h++) {
						int _hfno = call_stack[_h].fno;
						WARNING("  base[%d]: fno=%d '%s'", _h, _hfno,
							(_hfno >= 0 && _hfno < ain->nr_functions && ain->functions[_hfno].name) ? display_game0(ain->functions[_hfno].name) : "?");
					}
				}
			}
		}
		// Periodically pump events (~every 256K instructions)
		// to prevent OS "not responding" and keep screen alive.
		if (unlikely((insn_count & 0x3FFFF) == 0)) {
			handle_events();
			// NOTE: no gfx_swap here — upstream's gfx_swap submits a
			// render job and crashes when pumped mid scene-transition;
			// presentation is driven by UpdateComponent/UpdateView.
			// Periodic GC every 10 seconds to collect cycle-garbage
			// (e.g. CParts with delegate reference cycles)
			{
				static uint32_t last_periodic_gc = 0;
				uint32_t now_gc = SDL_GetTicks();
				if (now_gc - last_periodic_gc >= 10000) {
					last_periodic_gc = now_gc;
					extern void heap_gc_periodic(void);
					heap_gc_periodic();
				}
			}
			// vm_call timeout: bail out if destructor/constructor takes too long
			if (vm_call_insn_limit > 0 && insn_count > vm_call_insn_limit) {
				// Find nearest VM_RETURN frame (skip frame 0 = initial entry)
				int vm_ret_frame = -1;
				for (int ci = call_stack_ptr - 1; ci > 0; ci--) {
					if (call_stack[ci].return_address == VM_RETURN) {
						vm_ret_frame = ci;
						break;
					}
				}
				if (vm_ret_frame > 0) {
					static int timeout_warn = 0;
					if (timeout_warn++ < 10) {
						int fno_t = call_stack[vm_ret_frame].fno;
						WARNING("VM_CALL_TIMEOUT: %llu insns in vm_call fno=%d '%s', unwinding %d frames",
							insn_count - (vm_call_insn_limit - 500000), fno_t,
							(fno_t >= 0 && fno_t < ain->nr_functions) ? display_game0(ain->functions[fno_t].name) : "?",
							call_stack_ptr - vm_ret_frame);
					}
					int target_sp = call_stack[vm_ret_frame].base_sp;
					while (call_stack_ptr > vm_ret_frame) {
						int ps = call_stack[call_stack_ptr-1].page_slot;
						int dg_obj = call_stack[call_stack_ptr-1].delegate_obj_ref;
						int dg_env = call_stack[call_stack_ptr-1].delegate_env_ref;
						if (call_stack[call_stack_ptr-1].return_address == VM_RETURN
								&& call_stack_ptr > 1)
							vm_call_depth--;
						call_stack_ptr--;
						if (dg_obj > 0) exit_unref(dg_obj);
						if (dg_env > 0) exit_unref(dg_env);
						exit_unref(ps);
					}
					stack_ptr = target_sp;
					instr_ptr = VM_RETURN;
					vm_call_insn_limit = 0;
					continue;
				}
			}
		}
		opcode = execute_instruction(opcode);
		instr_ptr += instructions[opcode].ip_inc;
	}
}

static void call_global_destructors(void)
{
	if (heap_size <= 0 || heap[global_page_slot].ref <= 0)
		return;
	struct page *global_page = heap_get_page(global_page_slot);
	if (!global_page) return;
	for (int i = global_page->nr_vars - 1; i >= 0; i--) {
		if (variable_type(global_page, i, NULL, NULL) != AIN_STRUCT)
			continue;
		int slot = global_page->values[i].i;
		struct page *p = heap_get_page(slot);
		if (p)
			delete_struct(p->index, slot);
	}
}

static void vm_free(void)
{
	if (game_dungeons_and_dolls) {
		// Dungeons & Dolls saves the game state in destructors of global variables
		call_global_destructors();
	}

	// call library exit routines
	exit_libraries();
	// flush call stack
	for (int i = call_stack_ptr - 1; i >= 0; i--) {
		if (call_stack[i].delegate_obj_ref > 0)
			exit_unref(call_stack[i].delegate_obj_ref);
		if (call_stack[i].delegate_env_ref > 0)
			exit_unref(call_stack[i].delegate_env_ref);
		if (call_stack[i].struct_page >= 0 && keep_alive_enabled())
			exit_unref(call_stack[i].struct_page);
		exit_unref(call_stack[i].page_slot);
	}
	// free globals
	if (heap_size > 0 && heap[global_page_slot].ref > 0)
		exit_unref(global_page_slot);

	vm_reset_once = true;
}

static jmp_buf reset_buf;

_Noreturn void vm_reset(void)
{
	vm_reset_pending = false;
	vm_free();
	longjmp(reset_buf, 1);
}

/*
 * What a restart has to put back by hand. vm_reset() leaves through a
 * longjmp, so every C frame is dropped where it stands and nothing that
 * counts its way in and out comes back down: vm_execute_depth would grow by
 * one with each restart and stop the VM at the tenth. On the first start
 * all of this already has these values. Exposed so the headless probe can
 * run the real restart; nothing else calls it.
 */
void vm_reset_runtime_state(void)
{
	// system.Exit's request is taken where it is made; it is not for the
	// run after a restart.
	vm_exit_pending = false;
	stack_ptr = 0;
	call_stack_ptr = 0;
	vm_call_depth = 0;
	vm_execute_depth = 0;
	vm_call_insn_limit = 0;
	vm_in_alloc_phase = false;
	function_call_args_borrowed = false;

	memset(cas_timers, 0, sizeof(cas_timers));
	cas_next_handle = 1;
	cas_timer_rate = 1;

	for (int i = 0; i < vm_msg_line_count; i++) {
		free(vm_msg_lines[i]);
		vm_msg_lines[i] = NULL;
	}
	vm_msg_line_count = 0;
	vm_msg_idx = -1;
	vm_msg_text = NULL;
	vm_msg_a_was_called = false;
}

static volatile sig_atomic_t in_signal_handler = 0;
static pthread_t main_thread_id;

static void sigabrt_handler(int sig)
{
	// macOS: ignore SIGSEGV from background threads (BoardServices/XPC crashes)
	if (sig == SIGSEGV && !pthread_equal(pthread_self(), main_thread_id)) {
		return;  // let the background thread die quietly
	}
	// Prevent re-entrant crashes (e.g., SIGSEGV inside this handler)
	if (in_signal_handler) {
		signal(sig, SIG_DFL);
		raise(sig);
		_exit(128 + sig);
	}
	in_signal_handler = 1;

	WARNING("=== SIGNAL %d received ===", sig);
	if (call_stack_ptr > 0) {
		int fno = call_stack[call_stack_ptr-1].fno;
		WARNING("Current function: fno=%d '%s' ip=0x%lX sp=%d",
			// raw names in the signal handler: no iconv or shared buffers here
			fno, (fno >= 0 && fno < ain->nr_functions) ? ain->functions[fno].name : "?",
			(unsigned long)instr_ptr, stack_ptr);
		WARNING("=== VM call stack (%d frames) ===", call_stack_ptr);
		for (int i = call_stack_ptr - 1; i >= 0 && i >= call_stack_ptr - 20; i--) {
			int f = call_stack[i].fno;
			WARNING("  [%d] fno=%d '%s'",
				i, f, (f >= 0 && f < ain->nr_functions) ? ain->functions[f].name : "?");
		}
	}
	// Print C backtrace
	void *bt[64];
	int n = backtrace(bt, 64);
	WARNING("=== C backtrace (%d frames) ===", n);
	char **syms = backtrace_symbols(bt, n);
	if (syms) {
		for (int i = 0; i < n; i++)
			WARNING("  [%d] %s", i, syms[i]);
		free(syms);
	}
	if (sig == SIGUSR1) {
		in_signal_handler = 0;
		signal(SIGUSR1, sigabrt_handler);
		return;
	}
	signal(sig, SIG_DFL);
	raise(sig);
	_exit(128 + sig);
}

/*
 * Initialize the globals: the AIN initvals, the alloc function "0" and
 * the v14 repairs. The global page (heap slot global_page_slot) must exist
 * with every v14 global at -1 (vm_execute_ain). Exposed so the headless
 * probe can run the real startup; nothing else calls it.
 */
void vm_init_globals(void)
{
	for (int i = 0; i < ain->nr_initvals; i++) {
		int32_t index;
		struct ain_initval *v = &ain->global_initvals[i];
		switch (v->data_type) {
		case AIN_STRING:
			index = heap_alloc_slot(VM_STRING);
			heap[global_page_slot].page->values[v->global_index].i = index;
			heap[index].s = make_string(v->string_value, strlen(v->string_value));
			break;
		default:
			heap[global_page_slot].page->values[v->global_index].i = v->int_value;
			break;
		}
	}

	NOTICE("VM: alloc=%d, main=%d, nr_globals=%d, nr_functions=%d, version=%d, nr_delegates=%d",
		ain->alloc, ain->main, ain->nr_globals, ain->nr_functions, ain->version, ain->nr_delegates);
	if (ain->alloc >= 0 && ain->functions[ain->alloc].address != 0xFFFFFFFF) {
		vm_in_alloc_phase = true;
		vm_call(ain->alloc, -1);
		vm_in_alloc_phase = false;
		free_deferred_strings();
	}
	// v14: after alloc, repair any global struct pages that were corrupted
	// during the alloc function (pages freed and reused as local pages).
	if (ain->version >= 14) {
		int repaired = 0;
		for (int i = 0; i < ain->nr_globals; i++) {
			if (ain->globals[i].type.data != AIN_STRUCT)
				continue;
			int slot = heap[global_page_slot].page->values[i].i;
			if (slot <= 0)
				continue;
			bool need_repair = !heap_index_valid(slot)
				|| heap[slot].type != VM_PAGE
				|| !heap[slot].page
				|| heap[slot].page->type != STRUCT_PAGE;
			if (need_repair) {
				WARNING("v14: repairing global[%d] '%s' struct=%d (slot %d had page_type=%d)",
					i, display_game0(ain->globals[i].name), ain->globals[i].type.struc,
					slot, (heap_index_valid(slot) && heap[slot].page) ? heap[slot].page->type : -1);
				int new_slot = alloc_struct(ain->globals[i].type.struc);
				heap[global_page_slot].page->values[i].i = new_slot;
				repaired++;
			}
		}
		if (repaired > 0)
			WARNING("v14: repaired %d global struct pages after alloc", repaired);

		for (int i = 0; i < ain->nr_globals; i++) {
			if (ain->globals[i].type.data != AIN_STRUCT)
				continue;
			int slot = heap[global_page_slot].page->values[i].i;
			if (slot <= 0) continue;
			int ptype = -1;
			if (heap_index_valid(slot) && heap[slot].page)
				ptype = heap[slot].page->type;
			if (ptype != STRUCT_PAGE)
				WARNING("v14: global[%d] '%s' slot=%d page_type=%d (expected 2)",
					i, display_game0(ain->globals[i].name), slot, ptype);
		}
	}

	// Global constructors must be called AFTER initializing non-struct variables
	if (ain->version >= 14) {
		// v14: the alloc function has run every constructor itself (NEW,
		// above): nothing is constructed here. The original engine does
		// not touch the globals between the alloc function and main
		// either (NEW 0x66bb90 constructs on the spot; RunMethod
		// 0x669cb0 is only reached from there, from a delegate Invoke
		// and from a destructor). This VM used to run the no-argument
		// constructor of every struct global again here, resetting the
		// ones built with arguments or filled from function results.
		// The v14 alloc pass pre-fills every global with -1 so DELETE on
		// uninitialized slots is safe, expecting the bytecode alloc
		// function to initialize the rest. Globals without an explicit
		// initializer (class statics like AdvModeSetter::m_skipMode) keep
		// that -1, but the original engine zero-fills the global area and
		// scripts test such flags by plain truthiness — RestoreState read
		// m_skipMode==-1 as true and turned on message skip, fast-
		// forwarding all dialogue. Zero the value-typed leftovers.
		for (int i = 0; i < ain->nr_globals; i++) {
			enum ain_data_type t = ain->globals[i].type.data;
			if ((t == AIN_INT || t == AIN_BOOL || t == AIN_LONG_INT
			     || t == AIN_FLOAT || t == AIN_ENUM || t == AIN_ENUM2)
			    && heap[global_page_slot].page->values[i].i == -1) {
				heap[global_page_slot].page->values[i].i = 0;
			}
		}
	} else {
		for (int i = 0; i < ain->nr_globals; i++) {
			if (ain->globals[i].type.data == AIN_STRUCT) {
				int slot = heap[global_page_slot].page->values[i].i;
				if (slot > 0 && heap_index_valid(slot))
					init_struct(ain->globals[i].type.struc, slot);
			}
		}
	}
	/* v14: after constructors, repair ALL heap slots that should be structs
	 * but have been overwritten (e.g. by delegate/local page reuse).
	 * We scan all heap struct pages and recursively check their members. */
	if (ain->version >= 14) {
		int deep_repaired = 0;
		// Recursive repair helper: checks struct members up to max_depth
		// Uses a simple iterative worklist to avoid C stack overflow.
		#define REPAIR_MAX_DEPTH 8
		struct { int slot; int depth; } worklist[4096];
		int wl_head = 0, wl_tail = 0;
		#define WL_PUSH(s, d) do { if (wl_tail < 4096) { worklist[wl_tail].slot = (s); worklist[wl_tail].depth = (d); wl_tail++; } } while(0)

		// Seed worklist with all struct pages on the heap
		for (int slot = 1; (size_t)slot < heap_size; slot++) {
			if (heap[slot].type != VM_PAGE || !heap[slot].page)
				continue;
			if (heap[slot].page->type != STRUCT_PAGE)
				continue;
			WL_PUSH(slot, 0);
		}

		while (wl_head < wl_tail) {
			int slot = worklist[wl_head].slot;
			int depth = worklist[wl_head].depth;
			wl_head++;

			if (!heap_index_valid(slot) || heap[slot].type != VM_PAGE || !heap[slot].page)
				continue;
			struct page *pg = heap[slot].page;
			if (pg->type != STRUCT_PAGE)
				continue;
			int struc = pg->index;
			if (struc < 0 || struc >= ain->nr_structures)
				continue;

			for (int m = 0; m < ain->structures[struc].nr_members; m++) {
				if (ain->structures[struc].members[m].type.data != AIN_STRUCT)
					continue;
				if (m >= pg->nr_vars) continue;
				int mslot = pg->values[m].i;
				if (mslot <= 0 || !heap_index_valid(mslot))
					continue;
				bool bad = heap[mslot].type != VM_PAGE
					|| !heap[mslot].page
					|| heap[mslot].page->type != STRUCT_PAGE;
				if (bad) {
					int mstruc = ain->structures[struc].members[m].type.struc;
					if (deep_repaired < 50)
						WARNING("v14: deep repair struct[%d].member[%d] '%s.%s' slot=%d (was page_type=%d) depth=%d",
							struc, m, display_game0(ain->structures[struc].name),
							display_game1(ain->structures[struc].members[m].name),
							mslot,
							(heap_index_valid(mslot) && heap[mslot].type == VM_PAGE && heap[mslot].page)
								? heap[mslot].page->type : -1,
							depth);
					int new_slot = alloc_struct(mstruc);
					pg->values[m].i = new_slot;
					deep_repaired++;
					// Queue newly allocated struct for recursive repair
					if (depth + 1 < REPAIR_MAX_DEPTH)
						WL_PUSH(new_slot, depth + 1);
				} else if (depth + 1 < REPAIR_MAX_DEPTH) {
					// Valid struct member — still recurse to check its members
					WL_PUSH(mslot, depth + 1);
				}
			}
		}
		#undef WL_PUSH
		#undef REPAIR_MAX_DEPTH
		if (deep_repaired > 0)
			WARNING("v14: deep repaired %d struct member pages after constructors (recursive)", deep_repaired);
	}
}

// The page of slot 0 (see vm_execute_ain); an image load puts a new one back
// (resume.c), so that slot 0 is the same after a load as after the start.
struct page *vm_alloc_guard_page(void)
{
	struct page *page = alloc_page(ARRAY_PAGE, AIN_VOID, 64);
	// a cached page keeps the array metadata of its last use (alloc_page)
	page->array.struct_type = 0;
	page->array.rank = 0;
	return page;
}

int vm_execute_ain(struct ain *program)
{
	ain = program;
	main_thread_id = pthread_self();

	// Install signal handlers to dump trace buffer and C backtrace
	signal(SIGABRT, sigabrt_handler);
	signal(SIGUSR1, sigabrt_handler);
	signal(SIGSEGV, sigabrt_handler);

	setjmp(reset_buf);

	// initialize VM state
	if (!stack) {
		stack_size = INITIAL_STACK_SIZE;
		stack = xmalloc(INITIAL_STACK_SIZE * sizeof(union vm_value));
	}
	vm_reset_runtime_state();

	initialize_instructions(ain->version);

	// Protect ain strings/messages from being realloc'd by cow_check.
	// The ain table holds a reference to each string, but the string's ref
	// count doesn't account for it. When all runtime refs are freed, ref
	// drops to 1, and cow_check(ref=1,cow=1) allows in-place realloc,
	// corrupting the ain table pointer. Fix: increment ref for ain's ownership.
	for (int i = 0; i < ain->nr_strings; i++) {
		if (ain->strings[i]) ain->strings[i]->ref++;
	}
	for (int i = 0; i < ain->nr_messages; i++) {
		if (ain->messages[i]) ain->messages[i]->ref++;
	}

	heap_init();
	init_libraries();
	init_func_flags();

	// Initialize v14 message system
	if (ain->version >= 14 && ain->msgf < 0) {
		vm_msg_init();
	}

	// Slot 0 = null guard page: absorbs accidental writes from null references
	// (method_call skips, failed lookups, etc.) without crashing or corrupting globals.
	// Use ARRAY_PAGE (not STRUCT_PAGE) so method_call validation rejects it.
	heap[0].ref = 1;
	heap[0].seq = heap_next_seq++;
	heap[0].type = VM_PAGE;
	heap[0].page = vm_alloc_guard_page();  // direct set, bypass heap_set_page guard

	// Initialize globals at slot 1 (not 0, so null refs don't alias global page)
	heap[global_page_slot].ref = 1;
	heap[global_page_slot].seq = heap_next_seq++;
	heap[global_page_slot].type = VM_PAGE;
	heap_set_page(global_page_slot, alloc_page(GLOBAL_PAGE, 0, ain->nr_globals));
	for (int i = 0; i < ain->nr_globals; i++) {
		if (ain->version >= 14) {
			// v14: alloc function handles all global initialization
			// Use -1 so DELETE on uninitialized globals is safely skipped
			heap[global_page_slot].page->values[i].i = -1;
		} else if (ain->globals[i].type.data == AIN_STRUCT) {
			// XXX: need to allocate storage for global structs BEFORE calling
			//      constructors.
			heap[global_page_slot].page->values[i].i = alloc_struct(ain->globals[i].type.struc);
		} else {
			heap[global_page_slot].page->values[i] = variable_initval(ain->globals[i].type.data);
		}
	}
	vm_init_globals();

	vm_call(ain->main, -1);
	return stack_pop().i;
}

void vm_stack_trace(void)
{
	for (int i = call_stack_ptr - 1; i >= 0; i--) {
		struct ain_function *f = &ain->functions[call_stack[i].fno];
		uint32_t addr = (i == call_stack_ptr - 1) ? instr_ptr : call_stack[i+1].call_address;
		sys_warning("\t0x%08x in %s\n", addr, display_sjis0(f->name));
	}
}

int vm_call_stack_fnos(int *out, int max)
{
	int n = 0;
	for (int i = call_stack_ptr - 1; i >= 0 && n < max; i--)
		out[n++] = call_stack[i].fno;
	return n;
}

/* Helper: return current top function name for debugging from HLL code */
const char *vm_get_func_name(void)
{
	if (call_stack_ptr <= 0) return "(none)";
	int fno = call_stack[call_stack_ptr - 1].fno;
	if (fno >= 0 && fno < ain->nr_functions)
		return ain->functions[fno].name;
	return "(unknown)";
}

_Noreturn void _vm_error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	sys_vwarning(fmt, ap);
	va_end(ap);
	sys_warning("at %s (0x%X) in:\n", current_instruction_name(), instr_ptr);
	vm_stack_trace();

	char msg[1024];
	va_start(ap, fmt);
	vsnprintf(msg, 1024, fmt, ap);
	va_end(ap);

	dbg_repl(DBG_STOP_ERROR, msg);
	// sys_exit is _exit, so atexit handlers never run: finish a pending
	// test-mode screenshot (XSYS4_SCREENSHOT_DIR) here, and an engine image
	// still being written.
	gfx_wait_pixels_writes();
	vm_wait_image_writes("exit");
	sys_exit(1);
}

int vm_time(void)
{
	return SDL_GetTicks();
}

void vm_sleep(int ms)
{
	SDL_Delay(ms);
}

_Noreturn void vm_exit(int code)
{
	// sys_exit is _exit (atexit handlers never run): finish a pending
	// test-mode screenshot (XSYS4_SCREENSHOT_DIR) and an engine image still
	// being written first.
	gfx_wait_pixels_writes();
	vm_wait_image_writes("exit");
	vm_free();
#ifdef DEBUG_HEAP
	for (size_t i = 0; i < heap_size; i++) {
		if (heap[i].ref > 0)
			heap_describe_slot(i);
	}
	sys_message("Number of free slots: %zu (leaked = %zu)\n", heap_free_count, heap_size - heap_free_count - 2);
#endif
	sys_exit(code);
}
