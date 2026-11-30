/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Compile with Objective-C ARC. Public AppKit/SDL APIs only. */
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

#include <math.h>
#include <SDL_syswm.h>

#include "gfx/host.h"

#if !__has_feature(objc_arc)
#error video_macos.m requires -fobjc-arc
#endif

@interface GfxHostObserver : NSObject {
@public
	SDL_Window *sdl_window; /* Borrowed, detached before SDL destruction. */
	__weak NSWindow *native_window;
	bool closing;
	bool transition;
	bool may_reconcile;
	bool spaces_allowed; /* Same unchanged hint policy as SDL video init. */
}
- (void)observe:(NSNotification *)note;
@end

static GfxHostObserver *host;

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
		return;
	}
	if ([name isEqualToString:NSWindowWillEnterFullScreenNotification] ||
			[name isEqualToString:NSWindowWillExitFullScreenNotification]) {
		transition = true;
		may_reconcile = false;
		return;
	}
	if ([name isEqualToString:NSWindowDidEnterFullScreenNotification] ||
			[name isEqualToString:NSWindowDidExitFullScreenNotification]) {
		transition = false;
		may_reconcile = false;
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
			NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification])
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
