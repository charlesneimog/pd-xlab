#ifndef XLAB_H
#define XLAB_H

#include <m_pd.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// ─────────────────────────────────────
static inline t_float xlab_get_float_argument(int argc, t_atom *argv, const char *flag,
                                              t_float def) {
    for (int i = 0; i < argc - 1; i++) {
        if (argv[i].a_type == A_SYMBOL && strcmp(atom_getsymbol(argv + i)->s_name, flag) == 0 &&
            argv[i + 1].a_type == A_FLOAT) {
            return atom_getfloat(argv + i + 1);
        }
    }

    return def;
}

// ─────────────────────────────────────
static inline t_symbol *xlab_get_symbol_argument(int argc, t_atom *argv, t_symbol *flag,
                                                 const char *def) {
    for (int i = 0; i < argc - 1; i++) {
        if (argv[i].a_type == A_SYMBOL && atom_getsymbol(argv + i) == flag &&
            argv[i + 1].a_type == A_SYMBOL) {
            return atom_getsymbol(argv + i + 1);
        }
    }

    return gensym(def);
}

// ─────────────────────────────────────
// Inclusive bounds. Comparisons preserve NaN and the sign of an in-range zero.
static inline double xlab_clamp(double value, double low, double high) {
    return value < low ? low : (value > high ? high : value);
}

// ─────────────────────────────────────
static inline float xlab_clampf(float value, float low, float high) {
    return value < low ? low : (value > high ? high : value);
}

// ─────────────────────────────────────
static inline int xlab_clampi(int value, int low, int high) {
    return value < low ? low : (value > high ? high : value);
}

// ─────────────────────────────────────
// These signal paths require a numeric result for NaN. The order of min/max
// determines which endpoint is returned.
static inline double xlab_clip_nan_low(double value, double low, double high) {
    return fmin(fmax(value, low), high);
}

// ─────────────────────────────────────
static inline double xlab_clip_nan_high(double value, double low, double high) {
    return fmax(low, fmin(value, high));
}

// ─────────────────────────────────────
static inline double xlab_lerp(double a, double b, double fraction) {
    return a + fraction * (b - a);
}

// ─────────────────────────────────────
static inline float xlab_lerpf(float a, float b, float fraction) {
    return a + fraction * (b - a);
}

// ─────────────────────────────────────
// Pd uses 100 dB for unity. Object controls use 0 dB for unity.
static inline t_float xlab_db_to_gain(double db) {
    return dbtorms((t_float)(100.0 + db));
}

// ─────────────────────────────────────
static inline double xlab_gain_to_db(double gain) {
    return rmstodb((t_float)gain) - 100.0;
}

// ─────────────────────────────────────
static inline int xlab_is_power_of_two(size_t n) {
    return n != 0 && (n & (n - 1)) == 0;
}

// ─────────────────────────────────────
// The next power of two at or above n. Zero signals size_t overflow.
static inline size_t xlab_ceil_power_of_two(size_t n) {
    size_t size = 1;
    while (size < n) {
        if (size > SIZE_MAX / 2) {
            return 0;
        }
        size *= 2;
    }
    return size;
}

// ─────────────────────────────────────
// Round ties upward, preserving the convolution partition size convention.
static inline size_t xlab_round_power_of_two(size_t n) {
    const size_t upper = xlab_ceil_power_of_two(n);
    if (!upper) {
        return 0;
    }
    const size_t lower = upper / 2;
    return n - lower < upper - n ? lower : upper;
}

// ─────────────────────────────────────
// Return zero for fractional, out-of-range or non-power-of-two Pd arguments.
static inline int xlab_power_of_two_arg(double value, int low, int high) {
    if (!(value >= low && value <= high && value > 0)) {
        return 0;
    }
    const int n = (int)value;
    return value == n && xlab_is_power_of_two((size_t)n) ? n : 0;
}

// ─────────────────────────────────────
// Each DSP instance owns its nonzero seed.
static inline uint32_t xlab_xorshift32(uint32_t *state) {
    uint32_t r = *state;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    *state = r;
    return r;
}

// ─────────────────────────────────────
// Uniform in [0, 1). The upper endpoint must stay open for log1p(-u).
static inline double xlab_random_uniform(uint32_t *state) {
    return xlab_xorshift32(state) * (1.0 / (UINT32_MAX + 1.0));
}

#endif
