/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYSTEM4_PERF_TRACE_H
#define SYSTEM4_PERF_TRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <SDL.h>

/*
 * Diagnostics that ride on the opt-in XSYS4_STAGE2_PERF lines (video.c), for
 * long pauses, dialogue that does not go on, a skip mode that does not stop,
 * and low frame rates. With the variable unset (the default) nothing is
 * counted or printed: every hook returns after one test.
 *
 * Nothing of the dialogue is recorded: only message numbers, times, counts,
 * file base names and script function names.
 *
 * Times are SDL performance counter ticks unless named _ms.
 */
/* Set once at start (main calls perf_trace_init before the game runs);
 * -1 before that, which counts as off. 0 off, 1 on. */
extern int perf_trace_state;

/* Reads XSYS4_STAGE2_PERF (on unless unset, empty or "0", as video.c's
 * STAGE2_PERF lines) and clears every count. */
void perf_trace_init(void);

static inline bool perf_trace_on(void)
{
	return perf_trace_state > 0;
}

uint64_t perf_trace_now(void);

/* Drawing between two presents (scene rendering, the present pass). */
void perf_trace_draw(uint64_t ticks);
/* frame_pacing_sleep: what was asked and how long it took. */
void perf_trace_sleep(uint32_t requested_ms, uint64_t ticks);
/* A file written on the main thread (saves, flags, volumes). */
void perf_trace_file_write(const char *path, uint64_t ticks);
/* Every SDL event the engine takes from the queue (input counts). */
void perf_trace_event(const SDL_Event *e);
/* The window gained or lost the keyboard focus. */
void perf_trace_focus(bool gained);
/* handle_events: taking the SDL events and following the window (pump). */
void perf_trace_pump(uint64_t ticks);
/* A window call that may wait (SDL_SetWindowFullscreen waits for a Space
 * transition): printed when it took more than 100 ms. */
void perf_trace_slow_call(const char *what, unsigned value, int result, uint64_t ticks);
/* A library call of the script (CALLHLL) and how long it took; printed
 * when it took more than 200 ms. The VM times it only while on: one test of
 * perf_trace_state on its path. */
void perf_trace_hll(int lib, int fn, uint64_t ticks);
/* A read of pixels back from the GPU (glReadPixels; waits for the GPU):
 * counted per 5 s window. */
void perf_trace_read_pixels(uint64_t ticks);
/* The script's MSG instruction (message number only); the VM calls it only
 * while on. */
void perf_trace_message(int msg);
/* The script's read-message skipping flag, set every frame. */
void perf_trace_read_skip(bool on);
/* PE_SetText: a text set; kept: the state showed that text already and
 * was not laid out again. Counted per 5 s window. */
void perf_trace_set_text(bool kept);

/* An engine image written in the rsm format (resume.c), every one, on the
 * thread that asked for it: its file's base name, whether the rest of it is
 * written in the background, the call's time, the copy of the VM's state in
 * it, the heap pages in the copy and the heap's slots; for an image written
 * in the call, its size (-1 if none) and whether it was written. */
void perf_trace_snapshot(const char *file, bool background, uint64_t ticks, uint64_t conv_ticks, int pages,
		int heap, long long bytes, bool ok);
/* An image written in the background, when it is waited for: the thread's
 * time, the size (-1 if none) and whether it was written. */
void perf_trace_snapshot_done(const char *file, uint64_t ticks, long long bytes, bool ok);
/* A wait (vm_wait_image_writes) that found the write still going: where
 * (at), and how long it waited. */
void perf_trace_snapshot_wait(const char *at, const char *file, uint64_t ticks);

/* The pages of an image's heap, counted by whether anything still leads to
 * them (image_count_pages, resume.c). An unreachable page is one the script
 * can no longer get at and that was not freed. Kinds are enum rsave_heap_tag
 * values, from RSAVE_GLOBALS to RSAVE_DELEGATE. */
#define IMAGE_PAGE_KINDS 6
#define IMAGE_PAGE_TOP 8
struct image_page_count {
	bool done;	/* false: not counted, nothing is printed */
	int pages;
	int unreachable;
	int unreachable_roots;	/* unreachable, and no unreachable page has them */
	struct { int reachable, unreachable; } kind[IMAGE_PAGE_KINDS];
	/* the structs with the most unreachable pages, most first; no is the
	 * struct's number, -1 for pages of no struct; pages 0 ends the list */
	struct { int no, pages; } top[IMAGE_PAGE_TOP];
	uint64_t ticks;	/* the count's time */
};
void perf_trace_snapshot_pages(const char *file, const struct image_page_count *count);
/* The pages of an image that was read back: how many it had, and how many of
 * them nothing led to and were dropped (drop_unreachable_pages, resume.c). */
void perf_trace_resume_prune(int pages, int dropped, uint64_t ticks);

/* One present: interval since the previous one and the swap's own time. */
void perf_trace_presented(uint64_t interval, uint64_t swap);
/* When video.c closes a 5 s window: the fields appended to its STAGE2_PERF
 * line (each " name=value"; empty when off), then the STAGE2_SPLIT line
 * (where the frames' time went) printed by perf_trace_window_end. */
int perf_trace_window_fields(char *buf, size_t size);
void perf_trace_window_end(bool occluded, bool transition);

/* Not part of the opt-in diagnostics, printed always (deleting a save file
 * is rare): one SAVE_DELETE line per attempt to delete a file from the save
 * folder, with the way (via), the file's base name, whether it was deleted
 * (ok=1; ok=0: the deletion failed, not because the file was not there),
 * and the 3 innermost script functions. Silent when the file was not there
 * (ok false with errno ENOENT). Only deletions: a save written over an older
 * one is not reported. Call it right after the deletion, with errno as the
 * deletion left it; changes nothing (errno is kept). */
void save_delete_trace(const char *via, const char *path, bool ok);

#endif /* SYSTEM4_PERF_TRACE_H */
