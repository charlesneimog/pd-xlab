// Standalone test for the shared header. Compile as C or C++ with Pd headers, -lpd and -lm.
#include "../src/xlab.h"
#include <assert.h>
#include <limits.h>

// ─────────────────────────────────────
int main(void) {
    assert(xlab_clampi(INT_MIN, -1, 1) == -1);
    assert(xlab_clampi(INT_MAX, -1, 1) == 1);
    assert(xlab_clampf(0.25f, 0.f, 1.f) == 0.25f);
    assert(xlab_clamp(-INFINITY, -1, 1) == -1);
    assert(xlab_clamp(INFINITY, -1, 1) == 1);
    assert(isnan(xlab_clamp(NAN, 0, 1)));
    assert(isnan(xlab_clampf(NAN, 0, 1)));
    assert(xlab_clip_nan_low(NAN, -1, 1) == -1);
    assert(xlab_clip_nan_high(NAN, -1, 1) == 1);
    assert(xlab_lerp(-1, 1, 0.5) == 0);
    assert(xlab_lerpf(1.f, 3.f, 0.25f) == 1.5f);
    assert(xlab_db_to_gain(0) == 1);
    assert(fabs(xlab_db_to_gain(20) - 10) < 1e-5);
    assert(xlab_db_to_gain(-100) == 0);
    assert(xlab_gain_to_db(0) == -100);
    assert(xlab_gain_to_db(1) == 0);
    assert(fabs(xlab_gain_to_db(xlab_db_to_gain(-6)) + 6) < 1e-4);

    assert(!xlab_is_power_of_two(0));
    assert(xlab_is_power_of_two(1));
    assert(xlab_power_of_two_arg(256, 256, 32768) == 256);
    assert(xlab_power_of_two_arg(32768, 256, 32768) == 32768);
    assert(!xlab_power_of_two_arg(128, 256, 32768));
    assert(!xlab_power_of_two_arg(257, 256, 32768));
    assert(!xlab_power_of_two_arg(256.5, 256, 32768));
    assert(!xlab_power_of_two_arg(NAN, 1, INT_MAX));
    assert(!xlab_power_of_two_arg(INFINITY, 1, INT_MAX));
    assert(xlab_ceil_power_of_two(17) == 32);
    assert(xlab_ceil_power_of_two(32) == 32);
    assert(!xlab_ceil_power_of_two(SIZE_MAX));
    assert(xlab_round_power_of_two(23) == 16);
    assert(xlab_round_power_of_two(24) == 32);

    uint32_t seed = 1;
    assert(xlab_xorshift32(&seed) == 270369);
    assert(seed == 270369);
    assert(xlab_random_uniform(&seed) == 67634689.0 / 4294967296.0);
    return 0;
}
