/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Compile with Objective-C ARC. Public AppKit/SDL APIs only. */
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

#include <math.h>
#include <SDL_syswm.h>

#include "gfx/host.h"
#include "system4.h"

#if !__has_feature(objc_arc)
#error video_macos.m requires -fobjc-arc
#endif

/* A native transition whose end never arrives as a notice. AppKit tells only
 * the window's delegate (SDL) about a transition that failed
 * (windowDidFailToEnterFullScreen:); there is no public notice for it, and
 * the names below, which SDL also listens for, are normally never posted.
 * So a failed transition is ended by this limit, not by a notice; the
 * observer for the names is kept in case a system posts them. After a
 * Will notice the transition counts as over once both hold: this many
 * seconds passed, and this many queries were made at least TICK apart. The
 * queries come after the game's event pumps (every frame), and the Did
 * notice is delivered by a pump, so a main thread that was busy (a long
 * load) does not count: after it, the queries take TICKS * TICK seconds of
 * pumping, while a system animation lasts well under one second. */
#define TRANSITION_LIMIT_S 5.0
#define TRANSITION_LIMIT_TICKS 60
#define TRANSITION_TICK_S 0.05
static NSString *const fail_enter_notice = @"NSWindowDidFailToEnterFullScreenNotification";
static NSString *const fail_exit_notice = @"NSWindowDidFailToExitFullScreenNotification";

@interface GfxHostObserver : NSObject {
@public
	SDL_Window *sdl_window; /* Borrowed, detached before SDL destruction. */
	__weak NSWindow *native_window;
	bool closing;
	bool transition;
	bool may_reconcile;
	bool spaces_allowed; /* Same unchanged hint policy as SDL video init. */
	bool animating; /* From a native Will*FullScreen notice to its Did notice. */
	bool exiting; /* animating, and the notice was WillExitFullScreen. */
	bool space_windowed_valid;
	SDL_Rect space_windowed; /* SDL's windowed rect before the user's own Space. */
	double animating_since, tick_at; /* systemUptime */
	int ticks;
}
- (void)observe:(NSNotification *)note;
@end

static GfxHostObserver *host;

/* The transition ended without a Did notice (failed, or never reported):
 * the window's style mask tells where it is. The old transition flag is left
 * to reconcile_transition, which compares SDL's flags with that mask. */
static void transition_ended_unreported(NSWindow *window)
{
	host->animating = host->exiting = false;
	host->may_reconcile = true;
	if (!(window.styleMask & NSWindowStyleMaskFullScreen))
		host->space_windowed_valid = false;
}

@implementation GfxHostObserver
- (void)observe:(NSNotification *)note
{
	/* No window operations or SDL pumping from notification callbacks. */
	if (![NSThread isMainThread] || closing)
		return;
	NSWindow *window = native_window;
	if (!window)
		return;
	NSNotificationName name = note.name;
	if ([name isEqualToString:NSWindowWillCloseNotification]) {
		closing = true;
		transition = false;
		animating = exiting = false;
		return;
	}
	if ([name isEqualToString:NSWindowWillEnterFullScreenNotification]) {
		/* SDL sets its flags before it enters a Space itself; without a
		 * fullscreen bit this Space is the user's own. SDL will then take
		 * the Space's size and origin as the windowed rect (its resize and
		 * move events come while the flags have no fullscreen bit), so
		 * keep the rect it has now. Reading SDL's window, no operation. */
		space_windowed_valid = !(SDL_GetWindowFlags(sdl_window) & SDL_WINDOW_FULLSCREEN);
		if (space_windowed_valid) {
			SDL_GetWindowPosition(sdl_window, &space_windowed.x, &space_windowed.y);
			SDL_GetWindowSize(sdl_window, &space_windowed.w, &space_windowed.h);
		}
	}
	if ([name isEqualToString:NSWindowWillEnterFullScreenNotification] ||
			[name isEqualToString:NSWindowWillExitFullScreenNotification]) {
		transition = true;
		may_reconcile = false;
		animating = true;
		exiting = [name isEqualToString:NSWindowWillExitFullScreenNotification];
		animating_since = tick_at = NSProcessInfo.processInfo.systemUptime;
		ticks = 0;
		return;
	}
	/* Normally not posted (see TRANSITION_LIMIT_S above). */
	if ([name isEqualToString:fail_enter_notice] || [name isEqualToString:fail_exit_notice]) {
		if (animating)
			transition_ended_unreported(window);
		return;
	}
	if ([name isEqualToString:NSWindowDidEnterFullScreenNotification] ||
			[name isEqualToString:NSWindowDidExitFullScreenNotification]) {
		transition = false;
		may_reconcile = false;
		animating = exiting = false;
		if ([name isEqualToString:NSWindowDidExitFullScreenNotification])
			space_windowed_valid = false;
		return;
	}
}
@end

static NSWindow *attached_window(SDL_Window *window)
{
	if (!window || !host || host->closing || host->sdl_window != window ||
			![NSThread isMainThread] || NSApp == nil ||
			!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
		return nil;
	return host->native_window;
}

bool gfx_host_attach(SDL_Window *window)
{
	@autoreleasepool {
		if (!window || ![NSThread isMainThread] || NSApp == nil ||
				!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
			return false;
		if (host)
			return attached_window(window) != nil;
		SDL_SysWMinfo info = {0};
		SDL_VERSION(&info.version);
		if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_COCOA ||
				!info.info.cocoa.window)
			return false;
		GfxHostObserver *observer = [GfxHostObserver new];
		observer->sdl_window = window;
		observer->native_window = info.info.cocoa.window;
		observer->spaces_allowed = SDL_GetHintBoolean(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, SDL_TRUE);
		host = observer;
		NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
		for (NSNotificationName name in @[
			NSWindowWillCloseNotification,
			NSWindowWillEnterFullScreenNotification, NSWindowWillExitFullScreenNotification,
			NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification,
			fail_enter_notice, fail_exit_notice])
			[center addObserver:observer selector:@selector(observe:) name:name object:observer->native_window];
		return true;
	}
}

void gfx_host_detach(SDL_Window *window)
{
	@autoreleasepool {
		if (!window || !host || host->sdl_window != window || ![NSThread isMainThread])
			return;
		[NSNotificationCenter.defaultCenter removeObserver:host];
		host = nil;
	}
}

/* TRANSITION_LIMIT_* above. Called by every query; counts the query. */
static void expire_transition(NSWindow *window)
{
	if (!host->animating)
		return;
	double now = NSProcessInfo.processInfo.systemUptime;
	if (now - host->tick_at >= TRANSITION_TICK_S) {
		host->ticks++;
		host->tick_at = now;
	}
	if (now - host->animating_since < TRANSITION_LIMIT_S || host->ticks < TRANSITION_LIMIT_TICKS)
		return;
	bool exiting = host->exiting;
	transition_ended_unreported(window);
	WARNING("The system full screen %s did not report its end after %.1f s; following the window's state (%s)",
			exiting ? "exit" : "entry", now - host->animating_since,
			(window.styleMask & NSWindowStyleMaskFullScreen) ? "in the full screen" : "not in it");
}

static void reconcile_transition(NSWindow *window)
{
	if (!host->transition || !host->may_reconcile)
		return;
	Uint32 flags = SDL_GetWindowFlags(host->sdl_window);
	bool desktop = (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
	/* Exclusive fullscreen is borderless, not a native fullscreen Space. */
	bool expected_space = desktop && host->spaces_allowed;
	bool native_space = (window.styleMask & NSWindowStyleMaskFullScreen) != 0;
	if (native_space == expected_space) {
		host->transition = false;
		host->may_reconcile = false;
	}
}

bool gfx_host_transitioning(SDL_Window *window)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		if (!native)
			return false;
		expire_transition(native);
		reconcile_transition(native);
		return host->transition;
	}
}

void gfx_host_fullscreen_call_finished(SDL_Window *window)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		if (!native)
			return;
		/* Even a failed SDL call can finish with native/SDL state still
		 * disagreeing. Keep that pending until a later query reconciles it. */
		host->transition = true;
		host->may_reconcile = true;
		reconcile_transition(native);
	}
}

static struct gfx_host_rect sdl_rect(NSRect rect, double reference_y)
{
	return (struct gfx_host_rect) {
		rect.origin.x, reference_y - rect.origin.y - rect.size.height,
		rect.size.width, rect.size.height
	};
}

static bool valid_rect(struct gfx_host_rect rect)
{
	return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.w) &&
		isfinite(rect.h) && rect.w > 0 && rect.h > 0;
}

bool gfx_host_get_geometry(SDL_Window *window, struct gfx_host_geometry *out)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		if (!native || !out || native.isMiniaturized || gfx_host_transitioning(window))
			return false;
		SDL_Rect primary;
		if (SDL_GetDisplayBounds(0, &primary) < 0)
			return false;
		double reference_y = CGDisplayPixelsHigh(CGMainDisplayID());
		NSRect frame = native.frame;
		struct gfx_host_geometry result = {
			.outer = sdl_rect(frame, reference_y),
			.client = sdl_rect([native contentRectForFrameRect:frame], reference_y),
			.primary = { primary.x, primary.y, primary.w, primary.h }
		};
		if (!valid_rect(result.outer) || !valid_rect(result.client) || !valid_rect(result.primary))
			return false;
		*out = result;
		return true;
	}
}

bool gfx_host_space_state(SDL_Window *window, bool *in_space)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		if (native)
			expire_transition(native);
		if (!native || !in_space || !host->spaces_allowed || native.isMiniaturized ||
				(host->animating && !host->exiting))
			return false;
		*in_space = !host->animating && (native.styleMask & NSWindowStyleMaskFullScreen) != 0;
		return true;
	}
}

bool gfx_host_native_transition(SDL_Window *window)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		if (!native)
			return false;
		expire_transition(native);
		return host->animating;
	}
}

bool gfx_host_take_space_windowed(SDL_Window *window, SDL_Rect *out)
{
	@autoreleasepool {
		if (!attached_window(window) || !out || !host->space_windowed_valid)
			return false;
		*out = host->space_windowed;
		host->space_windowed_valid = false;
		return true;
	}
}

bool gfx_host_occluded(SDL_Window *window)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		return native && !(native.occlusionState & NSWindowOcclusionStateVisible);
	}
}

bool gfx_host_set_outer_position(SDL_Window *window, double x, double y)
{
	@autoreleasepool {
		NSWindow *native = attached_window(window);
		if (!native || !isfinite(x) || !isfinite(y) || native.isMiniaturized ||
				gfx_host_transitioning(window))
			return false;
		double reference_y = CGDisplayPixelsHigh(CGMainDisplayID());
		[native setFrameOrigin:NSMakePoint(x, reference_y - y - native.frame.size.height)];
		return true;
	}
}
