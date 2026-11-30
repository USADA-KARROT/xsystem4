/* Probe-only focused regression. Independent of the filter oracle's math.
 * Run only in the existing spawned GL helper after control/ready and HLL
 * setup. Constant RGB isolates source-alpha handling from filter phase. */
#include "window_probe_api.h"

static void wa_default_check(const char *name, int alpha)
{
	unsigned char pixel[4] = {0};
	bool drawn = wp_present_default_rgba(pixel);
	XC_CHECK(drawn, "%s ordinary default draw could not be read", name);
	if (!drawn) return;
	XC_CHECK(abs(pixel[0] - 200) <= 1 && abs(pixel[1] - 100) <= 1 &&
		 abs(pixel[2] - 50) <= 1 && abs(pixel[3] - alpha) <= 1,
		 "%s ordinary default draw RGBA=%u,%u,%u,%u wanted 200,100,50,%d",
		 name, pixel[0], pixel[1], pixel[2], pixel[3], alpha);
}
static bool wa_present_check(const char *name, unsigned char pixels[4 * 4 * 4], int expected_stored)
{
	struct wp_frame f = wp_present_capture();
	XC_CHECK(f.swaps == 1 && f.framebuffer_after == 1 &&
		 f.viewport_after[0] == 0 && f.viewport_after[1] == 0 &&
		 f.viewport_after[2] == 2 && f.viewport_after[3] == 2,
		 "%s did not return from one production presentation", name);
	bool read = wp_present_read_pixels(pixels, 4 * 4 * 4);
	XC_CHECK(read, "%s complete RGBA target read failed", name);
	if (!read) return false;
	int misses = 0;
	for (int p = 0; p < 16; p++) {
		misses += abs(pixels[p * 4] - 200) > 1;
		misses += abs(pixels[p * 4 + 1] - 100) > 1;
		misses += abs(pixels[p * 4 + 2] - 50) > 1;
		misses += pixels[p * 4 + 3] != 255;
	}
	XC_CHECK(!misses, "%s had %d channel mismatches; first RGBA=%u,%u,%u,%u wanted 200,100,50,255",
		 name, misses, pixels[0], pixels[1], pixels[2], pixels[3]);
	int stored = -9;
	XC_CHECK(cw_get_window(1, &stored) && stored == expected_stored,
		 "%s changed stored filter from %d to %d", name, expected_stored, stored);
	return true;
}
static void wa_partial_alpha_after_ready(void)
{
	XC_CHECK(xc_is_ready, "partial-alpha fixture ran before GL control ready");
	if (!xc_is_ready) return;
	static const int alphas[] = {64, 128, 192};
	for (size_t k = 0; k < sizeof alphas / sizeof alphas[0]; k++) {
		unsigned char rgb[2 * 2 * 3], rgba[2 * 2 * 4];
		unsigned char successful[4 * 4 * 4], fallback[4 * 4 * 4];
		for (int p = 0; p < 4; p++) {
			rgb[p * 3] = rgba[p * 4] = 200;
			rgb[p * 3 + 1] = rgba[p * 4 + 1] = 100;
			rgb[p * 3 + 2] = rgba[p * 4 + 2] = 50;
			rgba[p * 4 + 3] = alphas[k];
		}
		wp_present_rgb_main(2, 2, rgb);
		wp_present_alt_rgba(2, 2, rgba);
		/* Full drawable 4x4 differs from logical 2x2: this must execute
		 * the optional/fallback selector, not the direct-size bypass. */
		wp_present_target(4, 4, 0, 0, 4, 4);
		/* Compare native standard output (stored 0) with the standard
		 * fallback selected when stored 1 cannot load its resource.
		 * A successful Bicubic pass preserves source alpha instead. */
		XC_CHECK(cw_set_window(1, 0), "partial-alpha could not select standard filter");
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		wp_present_resource_failure(false);
		bool success_read = wa_present_check("partial-alpha optional standard", successful, 0);
		XC_CHECK(wp_present_resource_attempts() >= 1 && wp_present_resource_attempts() <= 2,
			 "partial-alpha optional path made %d resource attempts", wp_present_resource_attempts());
		wa_default_check("after optional presentation", alphas[k]);

		XC_CHECK(cw_set_window(1, 1), "partial-alpha could not set stored filter 1");
		wp_present_resource_failure(true);
		bool fallback_read = wa_present_check("partial-alpha fallback", fallback, 1);
		XC_CHECK(wp_present_resource_attempts() == 2,
			 "partial-alpha fallback made %d resource attempts, wanted both paths", wp_present_resource_attempts());
		if (success_read && fallback_read)
			XC_CHECK(!memcmp(successful, fallback, sizeof successful),
				 "partial-alpha %d optional/fallback RGB or alpha differed", alphas[k]);
		/* Same context and live default program, immediately after the
		 * failed optional setup. The adapter never resets opaque itself. */
		wa_default_check("after fallback presentation", alphas[k]);
		wp_present_resource_failure(false);
		wp_present_end();
	}
	/* Exact-v14 presentation must not turn legacy RGBA into opaque RGB.
	 * Keep the v14 stored selector at 1, then use the real final draw under
	 * versions 13 and 15; ordinary alpha blending remains the old behavior. */
	unsigned char rgb[12], rgba[16], pixels[64];
	for (int p = 0; p < 4; p++) {
		rgb[p * 3] = rgba[p * 4] = 200;
		rgb[p * 3 + 1] = rgba[p * 4 + 1] = 100;
		rgb[p * 3 + 2] = rgba[p * 4 + 2] = 50;
		rgba[p * 4 + 3] = 128;
	}
	XC_CHECK(cw_set_window(1, 1), "could not prepare legacy selector boundary");
	for (int version = 13; version <= 15; version += 2) {
		wp_present_rgb_main(2, 2, rgb);
		wp_present_alt_rgba(2, 2, rgba);
		wp_present_target(4, 4, 0, 0, 4, 4);
		wp_present_resource_failure(false);
		ain->version = version;
		(void)wp_present_capture();
		XC_CHECK(wp_present_resource_attempts() == 0,
			"v%d entered the v14 presentation resource path", version);
		bool read = wp_present_read_pixels(pixels, sizeof pixels);
		XC_CHECK(read, "v%d legacy target read failed", version);
		if (read) for (int p = 0; p < 16; p++)
			XC_CHECK(abs(pixels[p * 4] - 100) <= 1 &&
				abs(pixels[p * 4 + 1] - 50) <= 1 &&
				abs(pixels[p * 4 + 2] - 25) <= 1 &&
				abs(pixels[p * 4 + 3] - 191) <= 1,
				"v%d legacy alpha behavior changed at pixel %d: %u,%u,%u,%u",
				version, p, pixels[p * 4], pixels[p * 4 + 1], pixels[p * 4 + 2], pixels[p * 4 + 3]);
		ain->version = 14;
		wp_present_end();
	}
	glDisable(GL_BLEND);
	XC_CHECK(cw_set_window(1, 0), "partial-alpha could not reset the probe's stored filter");
}
