/* Probe-only. Independent expected values for the PSO/111 + VSO/120
 * presentation contract. No engine/shader function generates these values.
 * Include after the cw/xc helpers, before window_present_fixture.inc, and
 * call wf_filter_oracle_after_ready() only in its spawned, ready GL helper.
 *
 * The adapter reads native GL bottom-up RGBA8. We test gfx_swap through
 * wp_present_capture(), then inspect the complete target. Phase/edge cases
 * inject viewport inputs. Fit cases instead call gfx_update_screen_scale()
 * after setting the fake drawable and check the actual production viewport.
 * NPOT source cases use the port's real unpadded texture. Original power-of-two
 * padding bytes are not established, and no black padding is invented here.
 * No context creation, fork/spawn framework, assets, or product symbols here.
 */
#ifndef WINDOW_FILTER_ORACLE_INC
#define WINDOW_FILTER_ORACLE_INC
#include "window_probe_api.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>

struct wf_rect { int target_w, target_h, x, y, w, h; };

/* Expanded polynomials are independent of the GLSL factored implementation.
 * The fixed rational table below guards the reference itself. */
static void wf_weights(double t, double w[4])
{
    double t2 = t * t, t3 = t2 * t;
    w[0] = -t3 + 2.0 * t2 - t;
    w[1] = t3 - 2.0 * t2 + 1.0;
    w[2] = -t3 + t2 + t;
    w[3] = t3 - t2;
}

static int wf_clamp_index(int n, int size)
{
    return n < 0 ? 0 : n >= size ? size - 1 : n;
}

static double wf_texel(const unsigned char *rgba, int sw, int sh,
                       int x, int y, int channel)
{
    x = wf_clamp_index(x, sw); y = wf_clamp_index(y, sh);
    return rgba[((size_t)y * sw + x) * 4 + channel];
}

/* Numeric domain is 0..255. Saturation/UNORM8 quantization happens only once,
 * after summation; individual negative lobes must not be clipped. */
static void wf_expected(const unsigned char *rgba, int sw, int sh,
                         int effective, double u, double v, double rgb[3])
{
    double qx = u * sw, qy = v * sh;
    rgb[0] = rgb[1] = rgb[2] = 0.0;
    if (effective != 0 && effective != 1) {
        for (int c = 0; c < 3; c++)
            rgb[c] = wf_texel(rgba, sw, sh, (int)floor(qx), (int)floor(qy), c);
        return;
    }
    if (effective == 0) {
        /* GL/D3D linear texture coordinates place texel centers at i+0.5. */
        double px = qx - 0.5, py = qy - 0.5;
        int ix = (int)floor(px), iy = (int)floor(py);
        double tx = px - floor(px), ty = py - floor(py);
        for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) {
            double weight = (x ? tx : 1.0 - tx) * (y ? ty : 1.0 - ty);
            for (int c = 0; c < 3; c++)
                rgb[c] += wf_texel(rgba, sw, sh, ix + x, iy + y, c) * weight;
        }
        return;
    }
    /* Native Bicubic phase is frac(uv*N), with NO half-texel subtraction. */
    int ix = (int)floor(qx), iy = (int)floor(qy);
    double wx[4], wy[4];
    wf_weights(qx - floor(qx), wx); wf_weights(qy - floor(qy), wy);
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++)
        for (int c = 0; c < 3; c++)
            rgb[c] += wf_texel(rgba, sw, sh, ix + x - 1, iy + y - 1, c) * wx[x] * wy[y];
}

static int wf_unorm8(double value)
{
    if (value <= 0.0) return 0;
    if (value >= 255.0) return 255;
    return (int)floor(value + 0.5);
}

static void wf_reference_checks(void)
{
    static const double t[4] = {0.0, 0.25, 0.5, 0.75};
    static const int numerator[4][4] = {
        {0, 64, 0, 0}, {-9, 57, 19, -3},
        {-8, 40, 40, -8}, {-3, 19, 57, -9}
    };
    for (int i = 0; i < 4; i++) {
        double w[4], sum = 0;
        wf_weights(t[i], w);
        for (int k = 0; k < 4; k++) {
            XC_CHECK(fabs(w[k] - numerator[i][k] / 64.0) < 1e-12,
                     "filter reference t=%g coefficient %d was %.12g", t[i], k, w[k]);
            sum += w[k];
        }
        XC_CHECK(fabs(sum - 1.0) < 1e-12, "filter coefficients did not sum to one");
    }
    /* An impulse at (2,2), q=(2.25,2.25), distinguishes a=-1 from the
     * common a=-0.5 kernel even before byte quantization. */
    unsigned char impulse[4 * 4 * 4] = {0};
    for (int p = 0; p < 16; p++) impulse[p * 4 + 3] = 255;
    for (int c = 0; c < 3; c++) impulse[(2 * 4 + 2) * 4 + c] = 255;
    double rgb[3];
    wf_expected(impulse, 4, 4, 1, 2.25 / 4, 2.25 / 4, rgb);
    XC_CHECK(fabs(rgb[0] / 255.0 - 3249.0 / 4096) < 1e-12,
             "a=-1 impulse reference was %.12g", rgb[0] / 255);
    XC_CHECK(fabs(rgb[0] / 255.0 - 12321.0 / 16384) > 0.04,
             "a=-1 oracle collapsed to a=-0.5");
    wf_expected(impulse, 4, 4, 0, 2.25 / 4, 2.25 / 4, rgb);
    XC_CHECK(fabs(rgb[0] / 255.0 - 9.0 / 16) < 1e-12,
             "linear impulse reference was %.12g", rgb[0] / 255);
    wf_expected(impulse, 4, 4, -1, 2.25 / 4, 2.25 / 4, rgb);
    XC_CHECK(rgb[0] == 255, "unknown-int reference was not point sampled");
}

static void wf_pattern(unsigned char *rgba, int sw, int sh, bool impulse)
{
    for (int y = 0; y < sh; y++) for (int x = 0; x < sw; x++) {
        unsigned char *p = rgba + ((size_t)y * sw + x) * 4;
        if (impulse) {
            p[0] = p[1] = p[2] = x == 2 && y == 2 ? 255 : 0;
        } else {
            /* Non-symmetric in both axes and at all four edges. */
            p[0] = (17 + x * 61 + y * 29) & 255;
            p[1] = (5 + x * 37 + y * 83) & 255;
            p[2] = (213 + x * 11 + y * 47) & 255;
        }
        p[3] = 255;
    }
}

static void wf_check_frame_state(const char *name, struct wp_frame f, int sw, int sh)
{
    XC_CHECK(f.swaps == 1, "%s had %d swaps", name, f.swaps);
    XC_CHECK(f.framebuffer_after == 1, "%s failed to restore main framebuffer", name);
    XC_CHECK(f.viewport_after[0] == 0 && f.viewport_after[1] == 0 &&
             f.viewport_after[2] == sw && f.viewport_after[3] == sh,
             "%s restored viewport %d,%d %dx%d instead of 0,0 %dx%d", name,
             f.viewport_after[0], f.viewport_after[1], f.viewport_after[2], f.viewport_after[3], sw, sh);
    XC_CHECK(f.source_min_before == f.source_min_after &&
             f.source_mag_before == f.source_mag_after &&
             f.source_wrap_s_before == f.source_wrap_s_after &&
             f.source_wrap_t_before == f.source_wrap_t_after,
             "%s changed persistent source texture parameters", name);
}

/* Exact rational texel boundaries are ambiguous after floating-point
 * interpolation. Only at those boundaries may point sampling choose either
 * adjacent texel. Require one whole RGB tuple, never a per-channel mixture;
 * all nonboundary coordinates retain the ordinary one-code-point check. */
static bool wf_point_boundary_match(const unsigned char *actual,
                                    const unsigned char *rgba, int sw, int sh,
                                    struct wf_rect r, int x, int y)
{
    if (x < r.x || x >= r.x + r.w || y < r.y || y >= r.y + r.h)
        return false;
    int nx = (2 * (x - r.x) + 1) * sw, dx = 2 * r.w;
    int ny = (2 * r.h - 2 * (y - r.y) - 1) * sh, dy = 2 * r.h;
    int bx = nx % dx == 0, by = ny % dy == 0;
    if ((!bx && !by) || actual[3] != 255)
        return false;
    int ix = nx / dx, iy = ny / dy;
    for (int oy = 0; oy <= by; oy++) for (int ox = 0; ox <= bx; ox++) {
        bool match = true;
        for (int c = 0; c < 3; c++)
            if (abs(actual[c] - (int)wf_texel(rgba, sw, sh, ix - ox, iy - oy, c)) > 1)
                match = false;
        if (match) return true;
    }
    return false;
}

static void wf_check_target(const char *name, const unsigned char *rgba, int sw, int sh,
                            int effective, struct wf_rect r)
{
    unsigned char pixels[32 * 32 * 4];
    XC_CHECK(r.target_w > 0 && r.target_w <= 32 && r.target_h > 0 && r.target_h <= 32,
             "%s target exceeded oracle buffer", name);
    if (r.target_w < 1 || r.target_w > 32 || r.target_h < 1 || r.target_h > 32) return;
    bool read_ok = wp_present_read_pixels(pixels, sizeof pixels);
    XC_CHECK(read_ok, "%s could not read the complete target", name);
    if (!read_ok) return;
    int mismatches = 0, first_x = -1, first_y = -1, first_c = -1, first_got = 0, first_want = 0;
    for (int y = 0; y < r.target_h; y++) for (int x = 0; x < r.target_w; x++) {
        double expected[3] = {0, 0, 0};
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            double u = (x + 0.5 - r.x) / r.w;
            double v = 1.0 - (y + 0.5 - r.y) / r.h;
            wf_expected(rgba, sw, sh, effective, u, v, expected);
        }
        const unsigned char *actual = pixels + ((size_t)y * r.target_w + x) * 4;
        if (effective != 0 && effective != 1 &&
                wf_point_boundary_match(actual, rgba, sw, sh, r, x, y))
            continue;
        for (int c = 0; c < 4; c++) {
            int want = c == 3 ? 255 : wf_unorm8(expected[c]);
            int got = pixels[((size_t)y * r.target_w + x) * 4 + c];
            /* FBO is RGBA8 linear; one code point allows GL quantization. */
            if (abs(got - want) > 1 ||
                    (c == 3 && effective != 0 && effective != 1 && got != 255)) {
                if (!mismatches) {
                    first_x = x; first_y = y; first_c = c; first_got = got; first_want = want;
                }
                mismatches++;
            }
        }
    }
    XC_CHECK(!mismatches, "%s mode=%d: %d channel mismatches; first GL(%d,%d).%d=%d wanted %d (+/-1)",
             name, effective, mismatches, first_x, first_y, first_c, first_got, first_want);
}

static void wf_prepare(const unsigned char *rgba, int sw, int sh, bool alternate,
                        int stored, struct wf_rect r)
{
    unsigned char rgb[4 * 4 * 3];
    for (int p = 0; p < sw * sh; p++)
        for (int c = 0; c < 3; c++) rgb[p * 3 + c] = rgba[p * 4 + c];
    wp_present_rgb_main(sw, sh, rgb); /* production RGB main-surface creation */
    if (alternate) wp_present_alt_rgba(sw, sh, rgba);
    XC_CHECK(cw_set_window(1, stored), "could not set stored filter %d", stored);
    int got = -99;
    XC_CHECK(cw_get_window(1, &got) && got == stored,
             "filter Get returned %d after setting %d", got, stored);
    wp_present_target(r.target_w, r.target_h, r.x, r.y, r.w, r.h);
}

static void wf_draw_case(const char *name, int sw, int sh, int stored,
                         bool alternate, bool impulse, struct wf_rect r)
{
    unsigned char rgba[4 * 4 * 4];
    wf_pattern(rgba, sw, sh, impulse);
    wf_prepare(rgba, sw, sh, alternate, stored, r);
    wf_check_frame_state(name, wp_present_capture(), sw, sh);
    /* Native +0x54 compares the complete target to logical source, not the
     * fitted viewport. Equal dimensions take direct presentation, even when
     * stored=1 or the stored integer would otherwise select nearest. */
    int effective = r.target_w == sw && r.target_h == sh ? 0 : stored;
    wf_check_target(name, rgba, sw, sh, effective, r);
    wp_present_end();
}

static void wf_fit_case(int stored, struct wf_rect expected)
{
    unsigned char rgba[4 * 3 * 4];
    wf_pattern(rgba, 4, 3, false);
    /* Start deliberately wrong (full target), so removing the production
     * update is a behavioral failure instead of retaining a correct fixture. */
    wf_prepare(rgba, 4, 3, false, stored, (struct wf_rect){
        expected.target_w, expected.target_h, 0, 0, expected.target_w, expected.target_h
    });
    gfx_update_screen_scale();
    XC_CHECK(sdl.viewport.x == expected.x && sdl.viewport.y == expected.y &&
             sdl.viewport.w == expected.w && sdl.viewport.h == expected.h,
             "4x3 -> %dx%d production fit was %d,%d %dx%d; wanted %d,%d %dx%d",
             expected.target_w, expected.target_h, sdl.viewport.x, sdl.viewport.y,
             sdl.viewport.w, sdl.viewport.h, expected.x, expected.y, expected.w, expected.h);
    wf_check_frame_state("production fit", wp_present_capture(), 4, 3);
    wf_check_target("production fit", rgba, 4, 3, stored, expected);
    wp_present_end();
}

static void wf_failure_and_recovery(void)
{
    unsigned char rgba[4 * 4 * 4];
    struct wf_rect r = {10, 10, 1, 2, 8, 8};
    wf_pattern(rgba, 4, 4, true);
    wf_prepare(rgba, 4, 4, false, 1, r);
    wp_present_resource_failure(true); /* load I/O only; real selector still executes */
    wf_check_frame_state("resource fallback", wp_present_capture(), 4, 4);
    wf_check_target("resource fallback", rgba, 4, 4, 0, r);
    int got = -99;
    XC_CHECK(cw_get_window(1, &got) && got == 1, "resource failure changed stored filter to %d", got);
    XC_CHECK(wp_present_resource_attempts() == 2,
             "resource failure did not cover both relative and data-directory loads");
    wp_present_resource_failure(false); /* adapter clears cache; no setter needed */
    wf_check_frame_state("resource recovery", wp_present_capture(), 4, 4);
    wf_check_target("resource recovery", rgba, 4, 4, 1, r);
    XC_CHECK(cw_get_window(1, &got) && got == 1, "resource recovery changed stored filter to %d", got);
    int attempts = wp_present_resource_attempts();
    XC_CHECK(attempts >= 1 && attempts <= 2, "resource recovery had %d load attempts", attempts);
    wf_check_frame_state("resource cached", wp_present_capture(), 4, 4);
    wf_check_target("resource cached", rgba, 4, 4, 1, r);
    XC_CHECK(wp_present_resource_attempts() == attempts, "successful shader reloaded on the next frame");
    wp_present_end();
}

static void wf_filter_oracle_after_ready(void)
{
    XC_CHECK(xc_is_ready, "filter oracle ran before its GL control became ready");
    if (!xc_is_ready) return;
    wf_reference_checks();
    wf_draw_case("stored Bicubic 1:1 direct identity", 4, 4, 1, false, false,
                 (struct wf_rect){4, 4, 0, 0, 4, 4});
    wf_draw_case("unknown stored 1:1 direct identity", 4, 4, -1, false, false,
                 (struct wf_rect){4, 4, 0, 0, 4, 4});
    wf_draw_case("only width matches: still scaled", 4, 4, 1, false, false,
                 (struct wf_rect){4, 6, 0, 0, 4, 6});
    wf_draw_case("only height matches: still scaled", 4, 4, 1, false, false,
                 (struct wf_rect){6, 4, 0, 0, 6, 4});
    static const int modes[] = {0, 1, -1, 2};
    static const struct wf_rect phases[] = {
        {10, 10, 1, 1, 6, 6}, /* center q=(3,1), fractions (0,0) */
        {10, 10, 1, 2, 8, 8}, /* center q=(2.25,2.25) */
        {6, 6, 1, 1, 4, 4},   /* center q=(2.5,1.5) */
        {10, 10, 2, 1, 8, 8}  /* center q=(1.75,1.75) */
    };
    for (size_t m = 0; m < sizeof modes / sizeof modes[0]; m++)
        for (size_t i = 0; i < sizeof phases / sizeof phases[0]; i++)
            wf_draw_case("phase/asymmetric", 4, 4, modes[m], false, false, phases[i]);
    static const struct wf_rect edges[] = {
        {18, 6, 9, 1, 8, 4}, {18, 6, 2, 1, 8, 4},
        {6, 18, 1, 2, 4, 8}, {6, 18, 1, 9, 4, 8}
    };
    for (size_t i = 0; i < sizeof edges / sizeof edges[0]; i++) {
        wf_draw_case("four asymmetric edges", 4, 4, 1, false, false, edges[i]);
        wf_draw_case("linear asymmetric edges", 4, 4, 0, false, false, edges[i]);
    }
    for (size_t m = 0; m < sizeof modes / sizeof modes[0]; m++) {
        wf_fit_case(modes[m], (struct wf_rect){11, 7, 1, 0, 9, 7});
        wf_fit_case(modes[m], (struct wf_rect){11, 9, 0, 0, 11, 8});
    }
    wf_draw_case("native a=-1 impulse", 4, 4, 1, false, true, phases[1]);
    wf_draw_case("RGBA alternate view", 4, 4, 1, true, false, phases[1]);
    wf_failure_and_recovery();
    XC_CHECK(cw_set_window(1, 0), "could not reset the probe's stored filter");
}
#endif
