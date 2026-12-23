#include "../xlab.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// Miklavcic, Zita & Arvidsson, DAFx 2004, pp. 169–172, P_169.pdf.
// Equation numbers below refer ONLY to that paper. See rain~.md for limitations.
static t_class *rain_tilde_class;
constexpr double PI = 3.14159265358979323846;
constexpr int MAX_VOICES = 512, MAX_KERNEL = 128, MAX_PINCH = 2048, MAX_WATER = 16384;
constexpr double MAX_DENSITY = 10000;
constexpr int DROP_BINS = 2048;

// Sound-design layers below are perceptual additions, NOT DAFx equations.
struct Ring {
    double y1, y2, a1, a2;
};

struct TextureBand {
    double lo, hi, a, b, normalization;
};
constexpr int TEXTURE_BANDS = 6;
// Bed envelope time constants: 95% of a transition takes about 3 * tau.
constexpr double BED_ATTACK_SECONDS = 1.0, BED_RELEASE_SECONDS = 2.0;

// Artistic material responses, not measured coefficients or paper equations.
// Keep ground/leaf for existing patches. Roof denotes a resonant metal sheet.
struct RainMaterial {
    const char *name;
    double frequencies[3];
    double damping, tone_gain, splash_gain, splash_seconds, attack_seconds;
    double cutoff, highpass, crinkle, impact_gain;
    double bed_weights[TEXTURE_BANDS];
};

static constexpr RainMaterial RAIN_MATERIALS[] = {
    {
     "ground",  // Material name
        {470, 1130, 2190}, // Three resonance frequencies, in Hz
        1, // Damping: multiplier of resonance decay time
        1, // Tone gain: resonance amplitude multiplier
        1, // Splash gain: noise splash amplitude multiplier
        0.003, // Splash decay time: 3 ms
        0.0007, // Attack time: 0.7 ms
        0.8, // Splash low-pass cutoff multiplier
        0, // Splash high-pass cutoff, in Hz
        0, // Crinkle amount
        1, // Initial impact amplitude multiplier
        {1, 1, 1, 1, 1, 1} // Background noise weights, low to high frequencies
    },
    {"leaf",
     {1300, 2700, 4300},
     0.7,                                          0.8,
     1,                                                                0.003,
     0.0007,                                                                                        1.2,
     350,                                                                                                                 0.3,
     0.8,                                                                                                                                     {0.3, 0.5, 0.8, 1, 1, 0.8}                                                    },
    {"roof",
     {310, 830, 1870},
     2.5,                                          5,
     0.4,                                                              0.002,
     0.00015,                                                                                       1.1,
     600,                                                                                                                 0,
     0.8,                                                                                                                                     {1.2, 1.3, 1, 0.7, 0.45, 0.25}                                                },
    {"plastic",
     {680, 1540, 3260},
     0.65,                                         1.6,
     1.1,                                                              0.010,
     0.0002,                                                                                        1.4,
     1100,                                                                                                                0.9,
     1,                                                                                                                                       {0.2, 0.4, 0.8, 1.2, 1.2, 1}                                                  },
    {"wood",
     {240, 560, 1210},
     1.1,                                          5,
     0.35,                                                             0.002,
     0.00035,                                                                                       0.5,
     100,                                                                                                                 0,
     0.45,                                                                                                                                    {1, 1.1, 0.8, 0.4, 0.2, 0.1}                                                  },
    {"dirt",
     {180, 390, 780},
     0.35,                                         0.25,
     0.65,                                                             0.004,
     0.0018,                                                                                        0.3,
     70,                                                                                                                  0,
     0.12,                                                                                                                                    {0.8, 1, 0.65, 0.25, 0.1, 0.05}                                               },
    {"asphalt",
     {730, 1690, 3510},
     0.3,                                          0.45,
     1,                                                                0.005,
     0.00035,                                                                                       1.15,
     750,                                                                                                                 0,
     0.65,                                                                                                                                    {0.3, 0.55, 0.9, 1.1, 1, 0.7}                                                 },
};

// ─────────────────────────────────────
constexpr int MATERIAL_COUNT = sizeof(RAIN_MATERIALS) / sizeof(RAIN_MATERIALS[0]);
struct RainVoice {
    double hard[MAX_KERNEL], water[MAX_KERNEL];
    int hard_size, water_size, hard_start, water_start, age, end;
    double amplitude, size_gain;
    Ring rings[3], plink;
    double splash_env, splash_decay, splash_lp, splash_coeff;
    double splash_low, splash_highpass_coeff, crinkle, flutter, flutter_coeff, impact_gain;
    double attack, attack_step;
    int detail_start, detail_end, plink_start;
    uint32_t noise_rng;
};

// ─────────────────────────────────────
// Control ramps advance once per rain_perform call, in seconds rather than
// ticks, so changing sample rate or DSP block size preserves the ramp duration.
struct RainRamp {
    double current, target, remaining;
    void reset(double value) {
        current = target = value;
        remaining = 0;
    }
    void aim(double value, double seconds) {
        if (value != target) {
            target = value;
            remaining = seconds;
        }
    }
    void advance(double seconds) {
        if (remaining <= 0) {
            return;
        }
        if (seconds >= remaining - 1e-12) {
            current = target;
            remaining = 0;
        } else {
            current += (target - current) * (seconds / remaining);
            remaining -= seconds;
        }
    }
};

#define RAIN_CONTROLS(X)                                                                           \
    X(density)                                                                                     \
    X(radius_min)                                                                                  \
    X(radius_max)                                                                                  \
    X(inner)                                                                                       \
    X(outer)                                                                                       \
    X(height)                                                                                      \
    X(rain_rate)                                                                                   \
    X(collection_area)                                                                             \
    X(drop_lambda)                                                                                 \
    X(rho)                                                                                         \
    X(c)                                                                                           \
    X(amplitude)                                                                                   \
    X(gain)                                                                                        \
    X(cone_length)                                                                                 \
    X(opening_radius)                                                                              \
    X(splay)                                                                                       \
    X(impact)                                                                                      \
    X(splash)                                                                                      \
    X(tone)                                                                                        \
    X(plinks)                                                                                      \
    X(bed)                                                                                         \
    X(brightness)                                                                                  \
    X(resonance)

struct RainControls {
#define RAIN_DECLARE(name) RainRamp name;
    RAIN_CONTROLS(RAIN_DECLARE)
#undef RAIN_DECLARE
};

struct t_rain_tilde {
    t_object x_obj;
    t_outlet *out;
    t_outlet *drop_out;
    t_outlet *drop_amplitude_out;
    t_clock *drop_clock;
    t_float drop_amplitude;
    RainControls smoothed;
    double ramp_seconds;
    bool smoothing_ready;
    RainRamp model_mix, surface_mix, material_mix, cdf_mix, water_mix;
    RainMaterial material_from, material_live;
    double cdf_from[DROP_BINS + 1], cdf_live[DROP_BINS + 1];
    double water_from[MAX_WATER], water_live[MAX_WATER];
    int water_from_size, water_live_size;
    double sample_rate, density, count_fraction;
    double radius_min, radius_max, inner, outer, height;
    double rain_rate, collection_area, drop_lambda, drop_flux, drop_cdf[DROP_BINS + 1];
    bool automatic_density;
    double rho, c, amplitude, gain;
    double cone_length, opening_radius, splay;
    double pinch_rate, pinch[MAX_PINCH], water_delta[MAX_WATER];
    int pinch_size, water_size, active, pending;
    bool water_surface;
    uint32_t rng, texture_rng, bed_rng;
    double bed_envelope;
    bool hybrid;
    int material;
    double hybrid_mix, impact, splash, tone, plinks, bed, brightness, resonance;
    double arrival_hazard;
    double impact_smooth, splash_smooth, tone_smooth, plinks_smooth, bed_smooth;
    double brightness_smooth, intensity_smooth;
    TextureBand texture[TEXTURE_BANDS];
    uint64_t dropped;
    RainVoice voices[MAX_VOICES];
};

// Numeric input fields remain targets. Only the DSP copies below are used
// for synthesis; retargeting continues from the current interpolated value.
static void rain_advance_controls(t_rain_tilde *x, int frames) {
    const double seconds = frames / x->sample_rate;
#define RAIN_ADVANCE(name)                                                                         \
    x->smoothed.name.aim(x->name, x->ramp_seconds);                                                \
    x->smoothed.name.advance(seconds);
    RAIN_CONTROLS(RAIN_ADVANCE)
#undef RAIN_ADVANCE
    x->model_mix.aim(x->hybrid ? 1 : 0, x->ramp_seconds);
    x->surface_mix.aim(x->water_surface ? 1 : 0, x->ramp_seconds);
    x->model_mix.advance(seconds);
    x->surface_mix.advance(seconds);
    x->hybrid_mix = x->model_mix.current;
    x->impact_smooth = x->smoothed.impact.current;
    x->splash_smooth = x->smoothed.splash.current;
    x->tone_smooth = x->smoothed.tone.current;
    x->plinks_smooth = x->smoothed.plinks.current;
    x->bed_smooth = x->smoothed.bed.current;
    x->brightness_smooth = x->smoothed.brightness.current;
    x->intensity_smooth = std::sqrt(x->smoothed.density.current / 800);

    if (x->material_mix.remaining > 0) {
        x->material_mix.advance(seconds);
        const double t = x->material_mix.current;
        const auto &from = x->material_from;
        const auto &to = RAIN_MATERIALS[x->material];
        auto &live = x->material_live;
#define RAIN_MATERIAL_BLEND(name) live.name = xlab_lerp(from.name, to.name, t);
        RAIN_MATERIAL_BLEND(damping)
        RAIN_MATERIAL_BLEND(tone_gain)
        RAIN_MATERIAL_BLEND(splash_gain)
        RAIN_MATERIAL_BLEND(splash_seconds)
        RAIN_MATERIAL_BLEND(attack_seconds)
        RAIN_MATERIAL_BLEND(cutoff)
        RAIN_MATERIAL_BLEND(highpass)
        RAIN_MATERIAL_BLEND(crinkle)
        RAIN_MATERIAL_BLEND(impact_gain)
#undef RAIN_MATERIAL_BLEND
        for (int i = 0; i < 3; ++i) {
            live.frequencies[i] = xlab_lerp(from.frequencies[i], to.frequencies[i], t);
        }
        for (int i = 0; i < TEXTURE_BANDS; ++i) {
            live.bed_weights[i] = xlab_lerp(from.bed_weights[i], to.bed_weights[i], t);
        }
    }
    if (x->cdf_mix.remaining > 0) {
        x->cdf_mix.advance(seconds);
        for (int i = 0; i <= DROP_BINS; ++i) {
            x->cdf_live[i] = xlab_lerp(x->cdf_from[i], x->drop_cdf[i], x->cdf_mix.current);
        }
    }
    if (x->water_mix.remaining > 0) {
        x->water_mix.advance(seconds);
        x->water_live_size = x->water_mix.remaining > 0
                                 ? std::max(x->water_from_size, x->water_size)
                                 : x->water_size;
        for (int i = 0; i < std::max(x->water_from_size, x->water_size); ++i) {
            x->water_live[i] = xlab_lerp(x->water_from[i], x->water_delta[i], x->water_mix.current);
        }
    }
}

// Marshall-Palmer: N(D)=8000 exp(-Lambda D), Lambda=4.1 R^-0.21.
// D is diameter in mm, R is mm/hour. Surface arrivals sample v(D)N(D),
// not the airborne number distribution. Atlas fall speed is in m/s.
// Sources and truncation/collection-area assumptions are in rain~.md.
static double rain_fall_speed(double diameter) {
    return std::max(0.0, 9.65 - 10.3 * std::exp(-0.6 * diameter));
}

static void rain_update_density(t_rain_tilde *x) {
    if (x->automatic_density) {
        x->density = std::min(MAX_DENSITY, x->collection_area * x->drop_flux);
    }
}

// Build only on control changes; DSP sampling uses a bounded binary search.
// Integrate the exponential exactly per bin, with midpoint fall speed.
static void rain_prepare_drops(t_rain_tilde *x) {
    std::copy_n(x->cdf_live, DROP_BINS + 1, x->cdf_from);
    double lo = 2000 * x->radius_min;
    double step = 2000 * (x->radius_max - x->radius_min) / DROP_BINS;
    double total = 0;
    x->drop_cdf[0] = 0;
    for (int i = 0; i < DROP_BINS; ++i) {
        total += rain_fall_speed(lo + (i + 0.5) * step) * std::exp(-x->drop_lambda * i * step) *
                 (-std::expm1(-x->drop_lambda * step)) / x->drop_lambda;
        x->drop_cdf[i + 1] = total;
    }
    x->drop_flux = x->rain_rate > 0 ? 8000 * std::exp(-x->drop_lambda * lo) * total : 0;
    // Even a zero-width/zero-flux endpoint needs a normalized CDF while
    // crossfading. Otherwise upper_bound could sample beyond its last bin.
    for (int i = 1; i <= DROP_BINS; ++i) {
        x->drop_cdf[i] = total > 0 ? x->drop_cdf[i] / total : double(i) / DROP_BINS;
    }
    rain_update_density(x);
    if (x->smoothing_ready) {
        x->cdf_mix.reset(0);
        x->cdf_mix.aim(1, x->ramp_seconds);
    } else {
        std::copy_n(x->drop_cdf, DROP_BINS + 1, x->cdf_live);
        x->cdf_mix.reset(1);
    }
}

static double rain_drop_radius(t_rain_tilde *x) {
    double u = xlab_random_uniform(&x->rng);
    if (x->smoothed.radius_min.current == x->smoothed.radius_max.current ||
        x->cdf_live[DROP_BINS] == 0) {
        return x->smoothed.radius_min.current;
    }
    const double *upper = std::upper_bound(x->cdf_live, x->cdf_live + DROP_BINS + 1, u);
    int bin = std::min(DROP_BINS - 1, int(upper - x->cdf_live) - 1);
    double fraction = (u - x->cdf_live[bin]) / (x->cdf_live[bin + 1] - x->cdf_live[bin]);
    // Invert the exponential within the bin (the speed is held at its midpoint).
    double step =
        2000 * (x->smoothed.radius_max.current - x->smoothed.radius_min.current) / DROP_BINS;
    double offset = -std::log1p(fraction * std::expm1(-x->smoothed.drop_lambda.current * step)) /
                    x->smoothed.drop_lambda.current;
    return std::min(x->smoothed.radius_max.current,
                    x->smoothed.radius_min.current + (bin * step + offset) / 2000);
}

// ─────────────────────────────────────
static void rain_ring(Ring &r, double frequency, double seconds, double amplitude, double sr) {
    // Here I implement a normalized, strongly damped surface resonance.
    // This oscillator and its damping are sound-design additions, not Eq. 2.
    frequency = std::min(frequency, 0.42 * sr);
    double omega = 2 * PI * frequency / sr, radius = std::exp(-1 / (seconds * sr));
    r.a1 = 2 * radius * std::cos(omega);
    r.a2 = -radius * radius;
    r.y1 = amplitude * std::sin(omega);
    r.y2 = 0;
}

// ─────────────────────────────────────
static double rain_ring_sample(Ring &r) {
    double y = r.a1 * r.y1 + r.a2 * r.y2;
    r.y2 = r.y1;
    r.y1 = y;
    return y;
}

// ─────────────────────────────────────
static void rain_texture_prepare(t_rain_tilde *x) {
    const double edges[] = {120, 300, 700, 1500, 3000, 6000, 10000};
    for (int j = 0; j < TEXTURE_BANDS; ++j) {
        auto &b = x->texture[j];
        b = TextureBand{};
        b.a = std::exp(-2 * PI * std::min(edges[j], 0.45 * x->sample_rate) / x->sample_rate);
        b.b = std::exp(-2 * PI * std::min(edges[j + 1], 0.45 * x->sample_rate) / x->sample_rate);
        double variance = (1 - b.a) / (1 + b.a) + (1 - b.b) / (1 + b.b) -
                          2 * (1 - b.a) * (1 - b.b) / (1 - b.a * b.b);
        b.normalization = variance > 1e-9 ? 1 / std::sqrt(variance) : 0;
    }
}

// ─────────────────────────────────────
static double rain_background(t_rain_tilde *x) {
    // Continuous stationary noise: no random amplitude modulation or drop gate.
    // Its own PRNG/filter history keeps the bed independent of individual drops.
    double result = 0;
    for (int j = 0; j < TEXTURE_BANDS; ++j) {
        auto &b = x->texture[j];
        double noise = 2 * xlab_random_uniform(&x->bed_rng) - 1;
        b.lo += (1 - b.a) * (noise - b.lo);
        b.hi += (1 - b.b) * (noise - b.hi);
        double high = double(j) / (TEXTURE_BANDS - 1);
        double weight = 1 - high * (1 - x->brightness_smooth) * 0.9;
        weight *= x->material_live.bed_weights[j];
        result += (b.hi - b.lo) * b.normalization * weight;
    }
    return result * 0.07;
}

// ─────────────────────────────────────
// This implements Equation 2, with A(vterm) = 1. tau = t - Rs/c.
// Eq. 2 is the analytic evaluation of Equation 1 for a circular, uniform
// step-velocity source (Section 2.1). The full pressure is A(vterm)*this value.
// We require x0 > a: the printed expression is singular on the listener axis
// and its stated Rs does not cover a source disk containing that axis.
static double rain_eq2(double tau, double a, double x0, double H, double rho, double c) {
    double Rs = std::hypot(x0 - a, H), Rl = std::hypot(x0 + a, H);
    // Algebraic rationalization of Rl-Rs avoids cancellation for small drops.
    double duration = 4 * x0 * a / ((Rl + Rs) * c);
    if (tau <= 0 || tau >= duration) {
        return 0;
    }
    // c^2*t^2-H^2 = (x0-a)^2 + c*tau*(2*Rs+c*tau).
    double radial2 = (x0 - a) * (x0 - a) + c * tau * (2 * Rs + c * tau);
    double cosine = (radial2 + x0 * x0 - a * a) / (2 * x0 * std::sqrt(radial2));
    // Roundoff guard only; this does not introduce a different pressure model.
    cosine = xlab_clip_nan_low(cosine, -1.0, 1.0);
    return rho * c / PI * std::acos(cosine);
}

// ─────────────────────────────────────
// Numerical sampling note: millimeter drops produce pulses shorter than an
// audio sample. Integrate Eq. 2 over each sample interval instead of missing
// a pulse between sample points. Eight-point Gauss-Legendre quadrature is a
// numerical approximation, NOT an extra equation claimed to be in the paper.
static double rain_bin(double lo, double hi, double a, double x0, double H, double rho, double c,
                       double sr) {
    double Rs = std::hypot(x0 - a, H), Rl = std::hypot(x0 + a, H);
    double duration = 4 * x0 * a / ((Rl + Rs) * c);
    lo = std::max(0.0, lo);
    hi = std::min(duration, hi);
    if (hi <= lo) {
        return 0;
    }
    static constexpr double nodes[] = {0.1834346424956498, 0.5255324099163290, 0.7966664774136267,
                                       0.9602898564975363};
    static constexpr double weights[] = {0.3626837833783620, 0.3137066458778873, 0.2223810344533745,
                                         0.1012285362903763};
    double mid = (lo + hi) / 2, half = (hi - lo) / 2, sum = 0;
    for (int i = 0; i < 4; ++i) {
        sum += weights[i] * (rain_eq2(mid - half * nodes[i], a, x0, H, rho, c) +
                             rain_eq2(mid + half * nodes[i], a, x0, H, rho, c));
    }
    return sum * half * sr;
}

// ─────────────────────────────────────
static int rain_kernel(double *out, double fraction, double a, double x0, const t_rain_tilde *x) {
    double Rs = std::hypot(x0 - a, x->smoothed.height.current),
           Rl = std::hypot(x0 + a, x->smoothed.height.current);
    double duration = 4 * x0 * a / ((Rl + Rs) * x->smoothed.c.current);
    int count = static_cast<int>(std::ceil(duration * x->sample_rate + fraction));
    if (count > MAX_KERNEL) {
        return 0;
    }
    for (int i = 0; i < count; ++i) {
        out[i] = rain_bin((i - fraction) / x->sample_rate, (i + 1 - fraction) / x->sample_rate, a,
                          x0, x->smoothed.height.current, x->smoothed.rho.current,
                          x->smoothed.c.current, x->sample_rate);
    }
    return count;
}

// ─────────────────────────────────────
// This implements Equation 3's exponential convolution using a supplied v0.
// z(t)=integral_0^t v0(t-tau)*exp(-c*tau/(s-l)) d tau.
// u=(1-l/s)*v0 - c*l/s^2*z. The l/c delay is applied when creating a voice.
// The recurrence is the EXACT integral update for piecewise-constant v0.
static double rain_eq3(double v0, double &z, double l, double s, double c, double dt) {
    double u = (1 - l / s) * v0 - c * l / (s * s) * z;
    double k = c / (s - l), decay = std::exp(-k * dt);
    z = decay * z + v0 * (-std::expm1(-k * dt)) / k;
    return u;
}

// ─────────────────────────────────────
static bool rain_prepare_water(t_rain_tilde *x) {
    std::copy_n(x->water_live, MAX_WATER, x->water_from);
    x->water_from_size = x->water_live_size;
    std::fill_n(x->water_delta, MAX_WATER, 0.0);
    x->water_mix.reset(0);
    x->water_mix.aim(1, x->ramp_seconds);
    x->water_size = 0;
    if (!x->pinch_size || x->cone_length <= 0) {
        return false;
    }
    // Section 2.2: s=sqrt(A/pi)/lambda; A=pi*opening_radius^2.
    double s = x->opening_radius / x->splay;
    double z = 0, previous = 0, scale = 0;
    for (int i = 0; i < x->pinch_size; ++i) {
        scale = std::max(scale, std::fabs(x->pinch[i]));
    }
    int source_frames = static_cast<int>(std::ceil(x->pinch_size * x->sample_rate / x->pinch_rate));
    if (source_frames > MAX_WATER - 2) {
        return false;
    }
    for (int n = 0; n < MAX_WATER - 1; ++n) {
        int index = static_cast<int>(std::floor(n * x->pinch_rate / x->sample_rate));
        double v0 = index < x->pinch_size ? x->pinch[index] : 0;
        double u = rain_eq3(v0, z, x->cone_length, s, x->c, 1 / x->sample_rate);
        // This implements Equation 1 via superposition of Equation 2:
        // approximate u by sample-held steps; each jump Delta-u excites the
        // circular unit-step pressure response. No sinusoid is substituted.
        x->water_delta[n] = u - previous;
        previous = u;
        if (n >= source_frames && std::fabs(u) <= scale * 1e-9) {
            // Numerical tail tolerance, not an additional physical decay.
            x->water_delta[n + 1] = -u;
            x->water_size = n + 2;
            return true;
        }
    }
    std::fill_n(x->water_delta, MAX_WATER, 0.0);
    return false; // Refuse a waveform we cannot represent within storage limits.
}

// ─────────────────────────────────────
static void rain_clear(t_rain_tilde *x) {
    //
    x->active = 0;
}

// ─────────────────────────────────────
static void rain_trigger(t_rain_tilde *x, double arrival, bool manual = false) {
    if (x->active == MAX_VOICES) {
        ++x->dropped;
        return;
    }
    // Section 3.1: positions uniform in an annulus. Inverse area CDF is derived
    // from that specification: x0=sqrt(inner^2+U*(outer^2-inner^2)).
    const double inner = std::max(
        x->smoothed.inner.current,
        std::nextafter(std::max(x->smoothed.radius_max.current, x->smoothed.opening_radius.current),
                       INFINITY));
    const double outer = std::max(inner, x->smoothed.outer.current);
    double x0 = std::sqrt(xlab_lerp(inner * inner, outer * outer, xlab_random_uniform(&x->rng)));

    // Empirical scene input added to Section 3.1; equal limits still fix size.
    double a = rain_drop_radius(x);
    RainVoice &v = x->voices[x->active];
    v = RainVoice{};
    const auto &material = x->material_live;
    v.impact_gain = material.impact_gain;
    const bool water_enabled = x->surface_mix.current > 0 && x->water_live_size > 0;
    double hard_time = std::hypot(x0 - a, x->smoothed.height.current) / x->smoothed.c.current;
    double water_time =
        water_enabled
            ? (std::hypot(x0 - x->smoothed.opening_radius.current, x->smoothed.height.current) +
               x->smoothed.cone_length.current) /
                  x->smoothed.c.current
            : hard_time;
    double first = std::min(hard_time, water_time);
    double hard_arrival = arrival + (hard_time - first) * x->sample_rate;
    v.hard_start = static_cast<int>(std::floor(hard_arrival));
    v.hard_size = rain_kernel(v.hard, hard_arrival - v.hard_start, a, x0, x);
    v.amplitude = x->smoothed.amplitude.current;

    // Here I soften the radius-dependent gain in hybrid mode. Above a 1 mm
    // radius, the approximately quadratic excitation approaches twice the
    // reference level smoothly. This is event-level sound design, not clipping
    // or a change to Equation 2. Smaller drops and model paper are unchanged.
    double relative_area = (a / 0.001) * (a / 0.001);
    v.size_gain = relative_area <= 1 ? 1 : (2 - 1 / relative_area) / relative_area;
    v.water_size = 0;
    v.water_start = 0;
    v.end = v.hard_start + v.hard_size;
    if (water_enabled) {
        double water_arrival = arrival + (water_time - first) * x->sample_rate;
        v.water_start = static_cast<int>(std::floor(water_arrival));
        v.water_size = rain_kernel(v.water, water_arrival - v.water_start,
                                   x->smoothed.opening_radius.current, x0, x);
        v.end = std::max(v.end, v.water_start + v.water_size + x->water_live_size - 1);
    }
    if (!v.hard_size || (water_enabled && !v.water_size)) {
        ++x->dropped;
        return;
    }

    // Here I add perceptual detail to selected impacts. All paper impacts still
    // render; at dense rates only ~800/s receive longer tails to bound CPU use.
    // Manual bangs always receive detail. Selection uses a separate PRNG so
    // enabling these layers never changes paper-event positions or sizes.
    if (x->hybrid_mix > 0 &&
        (manual || xlab_random_uniform(&x->texture_rng) <
                       std::min(1.0, 800 / std::max(1.0, x->smoothed.density.current)))) {
        v.detail_start = v.hard_start;
        double pulse_area = 0;
        for (int k = 0; k < v.hard_size; ++k) {
            pulse_area += v.hard[k] / x->sample_rate;
        }
        // Artistic excitation gain from pulse area, referenced to 48 kHz;
        // it is not a calibrated pressure/energy relationship from the paper.
        double body = pulse_area * 48000 * v.amplitude * 5 * v.size_gain;
        double size = std::min(1.0, a / 0.003);
        // Sparse drops expose the noise envelope. Give them a shorter splash
        // and more resonant body, fading smoothly to the original mix at 150/s.
        // This is event-level sound design; layer controls still apply.
        double sparse = 1 - std::min(1.0, x->smoothed.density.current / 150);
        sparse = sparse * sparse * (3 - 2 * sparse);
        v.noise_rng = xlab_xorshift32(&x->texture_rng);
        if (!v.noise_rng) {
            v.noise_rng = 1;
        }
        v.splash_env = body * material.splash_gain * (1 - 0.35 * sparse);
        double splash_seconds = material.splash_seconds * (1 + 1.667 * size) * (1 - 0.6 * sparse);
        v.splash_decay = std::exp(-1 / (splash_seconds * x->sample_rate));
        double cutoff = (1500 + 6500 * x->brightness_smooth) * material.cutoff;
        v.splash_coeff =
            std::exp(-2 * PI * std::min(cutoff, 0.45 * x->sample_rate) / x->sample_rate);
        v.splash_highpass_coeff =
            std::exp(-2 * PI * std::min(material.highpass, 0.45 * x->sample_rate) / x->sample_rate);
        v.crinkle = material.crinkle;
        v.flutter_coeff = std::exp(-2 * PI * 900 / x->sample_rate);
        v.attack_step =
            1 / std::max(1.0, material.attack_seconds * (1 - 0.5 * sparse) * x->sample_rate);
        // Here I vary each drop's resonances instead of repeating a nearly
        // fixed chord. Larger drops emphasize lower, more damped modes. These
        // frequency/decay distributions are perceptual choices, not paper math.
        double size_pitch = 1 / std::sqrt(std::max(0.5, a / 0.001));
        double jitter = 0.75 + 0.5 * xlab_random_uniform(&x->texture_rng);
        double decay = x->smoothed.resonance.current * 0.001 * material.damping *
                       (0.65 + 0.55 * xlab_random_uniform(&x->texture_rng));
        double longest_decay = 0;
        for (int k = 0; k < 3; ++k) {
            double mode_jitter = 0.85 + 0.3 * xlab_random_uniform(&x->texture_rng);
            double mode_decay =
                decay * (0.7 + 0.3 * xlab_random_uniform(&x->texture_rng)) / (1 + 0.6 * k);
            mode_decay /= std::sqrt(std::max(1.0, a / 0.001));
            longest_decay = std::max(longest_decay, mode_decay);
            double strength = body * material.tone_gain * (1 + 1.5 * sparse) *
                              (0.45 + 0.35 * xlab_random_uniform(&x->texture_rng)) / (1 + k);
            if (xlab_random_uniform(&x->texture_rng) < 0.5) {
                strength = -strength;
            }
            rain_ring(v.rings[k], material.frequencies[k] * size_pitch * jitter * mode_jitter,
                      mode_decay, strength, x->sample_rate);
        }
        v.detail_end =
            v.detail_start + int(7 * std::max(splash_seconds, longest_decay) * x->sample_rate);
        // Here I implement an optional, rare water plink. It is deliberately
        // quiet, short and low pitched; it is NOT the paper's Eq. 3 cone model.
        // Explicit plinks level enables it independently of surface water.
        if (x->smoothed.plinks.current > 0 && xlab_random_uniform(&x->texture_rng) < 0.08) {
            v.plink_start =
                v.detail_start +
                int((0.004 + 0.008 * xlab_random_uniform(&x->texture_rng)) * x->sample_rate);
            rain_ring(v.plink, 650 + 950 * xlab_random_uniform(&x->texture_rng), 0.004, body * 0.3,
                      x->sample_rate);
            v.detail_end = std::max(v.detail_end, v.plink_start + int(0.028 * x->sample_rate));
        }
        v.end = std::max(v.end, v.detail_end);
    }
    v.age = 0;
    ++x->active;
}

// ─────────────────────────────────────
static t_int *rain_perform(t_int *w) {
    auto *x = reinterpret_cast<t_rain_tilde *>(w[1]);
    auto *left = reinterpret_cast<t_sample *>(w[2]);
    int n = static_cast<int>(w[3]);
    rain_advance_controls(x, n);
    bool drop_played = false;
    double drop_peak = 0;
    if (x->hybrid) {
        // Here I randomize the x.rhythm with exponential arrival intervals
        // (a Poisson process), allowing both clusters and gaps at the requested
        // mean density. Unlike the paper buffer-count scheme below, sparse rain
        // no longer repeats at nearly fixed intervals. This is a hybrid addition.
        if (x->smoothed.density.current > 0) {
            if (x->arrival_hazard < 0) {
                x->arrival_hazard = -std::log1p(-xlab_random_uniform(&x->rng));
            }
            double duration = n / x->sample_rate, elapsed = 0;
            while (x->arrival_hazard < x->smoothed.density.current * (duration - elapsed)) {
                elapsed += x->arrival_hazard / x->smoothed.density.current;
                rain_trigger(x, elapsed * x->sample_rate);
                x->arrival_hazard = -std::log1p(-xlab_random_uniform(&x->rng));
            }
            x->arrival_hazard -= x->smoothed.density.current * (duration - elapsed);
        }
    } else {
        // Section 3.1 / Fig. 3: the strict paper path retains uniform arrivals
        // within each buffer and fractional bookkeeping for the event count.
        x->count_fraction += x->smoothed.density.current * n / x->sample_rate;
        int count = static_cast<int>(x->count_fraction);
        x->count_fraction -= count;
        for (int i = 0; i < count; ++i) {
            rain_trigger(x, xlab_random_uniform(&x->rng) * n);
        }
    }
    while (x->pending > 0) {
        rain_trigger(x, 0, true);
        --x->pending;
    }
    // Smooth the combined bed level, not just its individual multipliers.
    // A short density/bed gap must not empty the background in 100 ms.
    const double bed_target = x->hybrid_mix * x->bed_smooth * x->intensity_smooth;
    const double bed_begin = x->bed_envelope;
    const double bed_tau = bed_target > bed_begin ? BED_ATTACK_SECONDS : BED_RELEASE_SECONDS;
    const double bed_follow = -std::expm1(-n / (bed_tau * x->sample_rate));
    x->bed_envelope += bed_follow * (bed_target - x->bed_envelope);
    if (bed_target == 0 && x->bed_envelope < 1e-12) {
        x->bed_envelope = 0;
    }
    const double bed_step = (x->bed_envelope - bed_begin) / n;
    for (int i = 0; i < n; ++i) {
        double l = 0;
        for (int j = 0; j < x->active;) {
            RainVoice &v = x->voices[j];
            if (v.water_size && x->water_live_size) {
                v.end = std::max(v.end, v.water_start + v.water_size + x->water_live_size - 1);
            }
            // Track only drops whose first layer starts in this block.
            // v.age - i is this voice's age at the beginning of the block;
            // later water arrivals and tails from older drops are excluded.
            const int first = v.water_size ? std::min(v.hard_start, v.water_start) : v.hard_start;
            const bool new_drop = x->drop_out && first >= v.age - i && first <= v.age;
            drop_played = drop_played || new_drop;
            double p = 0;
            int hard = v.age - v.hard_start;
            if (hard >= 0 && hard < v.hard_size) {
                p = v.amplitude * v.hard[hard];
            }
            int water = v.age - v.water_start;
            if (water >= 0 && v.water_size) {
                int begin = std::max(0, water - x->water_live_size + 1);
                int end = std::min(v.water_size - 1, water);
                for (int k = begin; k <= end; ++k) {
                    p += x->surface_mix.current * v.water[k] * x->water_live[water - k];
                }
            }
            // Here I implement the short filtered-noise splash, with a soft
            // attack and exponential tail. It is a perceptual layer, NOT Eq. 2.
            double detail = 0;
            if (v.age >= v.detail_start && v.age < v.detail_end) {
                double noise = 2 * xlab_random_uniform(&v.noise_rng) - 1;
                v.splash_lp += (1 - v.splash_coeff) * (noise - v.splash_lp);
                v.splash_low += (1 - v.splash_highpass_coeff) * (v.splash_lp - v.splash_low);
                // Irregular amplitude flutter gives thin plastic a crinkly tail.
                // All voices consume the same random sequence for material comparisons.
                double motion = 2 * xlab_random_uniform(&v.noise_rng) - 1;
                v.flutter += (1 - v.flutter_coeff) * (motion - v.flutter);
                double texture =
                    (v.splash_lp - v.splash_low) *
                    (1 - v.crinkle + v.crinkle * std::min(2.0, 6 * std::fabs(v.flutter)));
                v.attack = std::min(1.0, v.attack + v.attack_step);
                detail = x->splash_smooth * texture * v.splash_env * v.attack;
                v.splash_env *= v.splash_decay;
                // Here I mix the quiet surface resonances separately from splash.
                for (auto &ring : v.rings) {
                    detail += x->tone_smooth * rain_ring_sample(ring) * v.attack;
                }
                if (v.age >= v.plink_start) {
                    detail += x->plinks_smooth * rain_ring_sample(v.plink);
                }
            }
            // Here I blend the paper transient with the perceptual layers.
            // model paper restores its full level and removes all added layers.
            p = p * (1 + x->hybrid_mix * (x->impact_smooth * v.size_gain * v.impact_gain - 1)) +
                x->hybrid_mix * detail;
            // Linear absolute peak of the strongest new drop in this block,
            // including output gain, but excluding the bed and other drops.
            if (new_drop) {
                drop_peak = std::max(drop_peak, std::fabs(p * x->smoothed.gain.current));
            }
            l += p; // Section 3.1: linear superposition at the mono listener.
            ++v.age;
            if (v.age >= v.end) {
                --x->active;
                if (j < x->active) {
                    v = x->voices[x->active];
                }
            } else {
                ++j;
            }
        }
        // Advance the noise even at zero volume. Interpolate the envelope
        // within this DSP block so the continuous bed has no boundary steps.
        l += (bed_begin + bed_step * (i + 1)) * rain_background(x);
        // Output gain is playback conversion, NOT part of Equations 1–3.
        // Hybrid additions are artistic levels; only model paper is pressure-only.
        left[i] = static_cast<t_sample>(l * x->smoothed.gain.current);
    }
    // Defer Pd messages until after DSP, with at most one per block.
    if (drop_played) {
        x->drop_amplitude = static_cast<t_float>(drop_peak);
        clock_delay(x->drop_clock, 0);
    }
    return w + 4;
}

// ─────────────────────────────────────
static void rain_density(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->automatic_density = false;
        x->density = xlab_clamp(value, 0.0, MAX_DENSITY);
    }
}

static void rain_rainrate(t_rain_tilde *x, t_floatarg value) {
    if (!std::isfinite(value) || value < 0 || value > 1000) {
        pd_error(x, "x.rain~: rainrate must be 0..1000 mm/hour");
        return;
    }
    const bool changed = x->rain_rate != value;
    x->rain_rate = value;
    // Dry weather keeps the last wet size law available for manual bangs.
    if (value > 0) {
        x->drop_lambda = 4.1 * std::pow(double(value), -0.21);
    }
    x->automatic_density = true;
    if (changed) {
        rain_prepare_drops(x);
    } else {
        rain_update_density(x);
    }
}

static void rain_collection(t_rain_tilde *x, t_floatarg value) {
    if (!std::isfinite(value) || value < 0 || value > 1000) {
        pd_error(x, "x.rain~: collection must be 0..1000 square meters");
        return;
    }
    x->collection_area = value;
    rain_update_density(x);
}

// ─────────────────────────────────────
static void rain_bang(t_rain_tilde *x) {
    if (x->pending < MAX_VOICES) {
        ++x->pending;
    } else {
        pd_error(x, "x.rain~: pending drop capacity exceeded");
    }
}

// ─────────────────────────────────────
static void rain_seed(t_rain_tilde *x, t_floatarg value) {
    if (!std::isfinite(value)) {
        return;
    }
    double v = std::fmod(std::trunc(double(value)), 4294967296.0);
    if (v < 0) {
        v += 4294967296.0;
    }
    x->arrival_hazard = -1;
    x->rng = static_cast<uint32_t>(v);
    if (!x->rng) {
        x->rng = 1;
    }
    x->texture_rng = x->rng ^ 0x9e3779b9u;
    if (!x->texture_rng) {
        x->texture_rng = 1;
    }
    x->bed_rng = x->rng ^ 0x85ebca6bu;
    if (!x->bed_rng) {
        x->bed_rng = 1;
    }
}

// ─────────────────────────────────────
static void rain_radius(t_rain_tilde *x, t_floatarg lo, t_floatarg hi) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || lo <= 0 || hi < lo || hi > 0.02 ||
        hi >= x->inner) {
        pd_error(x,
                 "x.rain~: radius min max in meters: 0 < min <= max <= 0.02, max < inner radius");
        return;
    }
    if (x->radius_min == lo && x->radius_max == hi) {
        return;
    }
    x->radius_min = lo;
    x->radius_max = hi;
    rain_prepare_drops(x);
}

// ─────────────────────────────────────
static void rain_area(t_rain_tilde *x, t_floatarg inner, t_floatarg outer) {
    if (!std::isfinite(inner) || !std::isfinite(outer) ||
        inner <= std::max(x->radius_max, x->opening_radius) || outer < inner || outer > 1000) {
        pd_error(
            x, "x.rain~: area inner outer in meters: inner > source radii, inner <= outer <= 1000");
        return;
    }
    x->inner = inner;
    x->outer = outer;
}

// ─────────────────────────────────────
static void rain_height(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value) && value > 0 && value <= 1000) {
        x->height = value;
    } else {
        pd_error(x, "x.rain~: height must be in (0, 1000] meters");
    }
}

// ─────────────────────────────────────
static void rain_amplitude(t_rain_tilde *x, t_floatarg value) {
    // Section 2.1 names A(vterm) but DOES NOT give its function of velocity.
    // Accept A itself (surface step velocity), rather than inventing a law.
    if (std::isfinite(value) && value >= 0 && value <= 1000) {
        x->amplitude = value;
    } else {
        pd_error(x, "x.rain~: amplitude A(vterm) must be in [0,1000] m/s");
    }
}

// ─────────────────────────────────────
static void rain_gain(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value) && value >= 0 && value <= 1000000) {
        x->gain = value;
    } else {
        pd_error(x, "x.rain~: gain must be in [0,1000000]");
    }
}

// ─────────────────────────────────────
static void rain_surface(t_rain_tilde *x, t_symbol *name) {
    if (!std::strcmp(name->s_name, "hard")) {
        x->water_surface = false;
    } else if (!std::strcmp(name->s_name, "water") && x->water_size) {
        x->water_surface = true;
    } else {
        pd_error(x, "x.rain~: use surface hard, or configure cone and pinch before surface water");
    }
}

// ─────────────────────────────────────
static void rain_cone(t_rain_tilde *x, t_floatarg l, t_floatarg radius, t_floatarg splay) {
    if (!std::isfinite(l) || !std::isfinite(radius) || !std::isfinite(splay) || l <= 0 || l > 1 ||
        radius <= 0 || radius > 0.02 || radius >= x->inner || splay <= 0 || radius / splay <= l) {
        pd_error(
            x, "x.rain~: cone l radius lambda requires l>0, radius<=0.02 m and s=radius/lambda>l");
        return;
    }
    x->cone_length = l;
    x->opening_radius = radius;
    x->splay = splay;
    if (!rain_prepare_water(x)) {
        x->water_surface = false;
        if (x->pinch_size) {
            pd_error(x, "x.rain~: cone response exceeds water buffer capacity");
        }
    }
}

// ─────────────────────────────────────
static void rain_pinch(t_rain_tilde *x, t_symbol *name, t_floatarg rate) {
    auto *array = reinterpret_cast<t_garray *>(pd_findbyclass(name, garray_class));
    int size = 0;
    t_word *words = nullptr;
    if (!array || !garray_getfloatwords(array, &size, &words) || size < 1 || size > MAX_PINCH ||
        !std::isfinite(rate) || rate < 0) {
        pd_error(x,
                 "x.rain~: pinch requires a float array of 1..2048 velocity samples and optional "
                 "sample rate");
        return;
    }
    double input_rate = rate > 0 ? rate : x->sample_rate;
    if (input_rate < 1000 || input_rate > 384000) {
        pd_error(x, "x.rain~: pinch sample rate must be 1000..384000 Hz");
        return;
    }
    for (int i = 0; i < size; ++i) {
        if (!std::isfinite(words[i].w_float) || std::fabs(words[i].w_float) > 1000) {
            pd_error(x, "x.rain~: pinch samples must be finite velocities within +/-1000 m/s");
            return;
        }
    }
    x->pinch_size = size;
    x->pinch_rate = input_rate;
    for (int i = 0; i < size; ++i) {
        x->pinch[i] = words[i].w_float;
    }
    if (!rain_prepare_water(x)) {
        x->water_surface = false;
        pd_error(x, "x.rain~: configure cone; waveform plus tail must fit the water buffer");
    }
}

// ─────────────────────────────────────
static void rain_air(t_rain_tilde *x, t_floatarg rho, t_floatarg c) {
    if (!std::isfinite(rho) || !std::isfinite(c) || rho <= 0 || rho > 10 || c < 250 || c > 450) {
        pd_error(x, "x.rain~: air rho c requires 0<rho<=10 kg/m^3 and 250<=c<=450 m/s");
        return;
    }
    x->rho = rho;
    x->c = c;
    if (x->pinch_size && !rain_prepare_water(x)) {
        x->water_surface = false;
        pd_error(x, "x.rain~: water response exceeds buffer capacity");
    }
}

// ─────────────────────────────────────
static void rain_status(t_rain_tilde *x) {
    post("x.rain~: DAFx 2004 Eq. 1/2/3; %d active; %llu capacity-dropped events", x->active,
         static_cast<unsigned long long>(x->dropped));
    post("x.rain~: Marshall-Palmer %.6g mm/hour; collection %.6g m^2; %.6g drops/s (%s); "
         "uncapped flux %.6g drops/s",
         x->rain_rate, x->collection_area, x->density,
         x->automatic_density ? "rainrate" : "manual density", x->collection_area * x->drop_flux);
}

// ─────────────────────────────────────
static void rain_model(t_rain_tilde *x, t_symbol *name) {
    if (!std::strcmp(name->s_name, "hybrid")) {
        x->hybrid = true;
    } else if (!std::strcmp(name->s_name, "paper")) {
        x->hybrid = false;
    } else {
        pd_error(x, "x.rain~: model must be hybrid or paper");
    }
}

// ─────────────────────────────────────
static void rain_material(t_rain_tilde *x, t_symbol *name) {
    const char *selected = name->s_name;
    if (!std::strcmp(selected, "plastic-bag")) {
        selected = "plastic";
    }
    if (!std::strcmp(selected, "dirt-floor")) {
        selected = "dirt";
    }
    if (!std::strcmp(selected, "asphalt-floor")) {
        selected = "asphalt";
    }
    for (int i = 0; i < MATERIAL_COUNT; ++i) {
        if (!std::strcmp(selected, RAIN_MATERIALS[i].name)) {
            if (x->material != i) {
                x->material_from = x->material_live;
                x->material_mix.reset(0);
                x->material_mix.aim(1, x->ramp_seconds);
                x->material = i;
            }
            return;
        }
    }
    pd_error(x, "x.rain~: material must be plastic, roof, wood, dirt, asphalt, ground or leaf");
}

// ─────────────────────────────────────
// Independent layer levels; clamps are UI limits, not paper equations.
static void rain_impact(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->impact = xlab_clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void rain_splash(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->splash = xlab_clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void rain_tone(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->tone = xlab_clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void rain_plinks(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->plinks = xlab_clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void rain_bed(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->bed = xlab_clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void rain_brightness(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->brightness = xlab_clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void rain_resonance(t_rain_tilde *x, t_floatarg value) {
    if (std::isfinite(value)) {
        x->resonance = xlab_clamp(value, 1.0, 30.0);
    }
}

// ─────────────────────────────────────
// [smooth 100( sets the duration of subsequent target changes (milliseconds).
static void rain_smooth(t_rain_tilde *x, t_floatarg milliseconds) {
    if (std::isfinite(milliseconds) && milliseconds >= 1 && milliseconds <= 10000) {
        x->ramp_seconds = milliseconds / 1000.0;
    } else {
        pd_error(x, "x.rain~: smooth expects 1..10000 milliseconds");
    }
}

static void rain_legacy(t_rain_tilde *x, t_symbol *, int, t_atom *) {
    pd_error(
        x,
        "x.rain~: unsupported control; use impact/splash/tone/plinks/bed or radius, area, height, "
        "amplitude and gain (see rain~.md)");
}

// ─────────────────────────────────────
static void rain_dsp(t_rain_tilde *x, t_signal **sp) {
    if (x->drop_clock) {
        clock_unset(x->drop_clock);
    }
    double sr = sp[0]->s_sr;
    if (!std::isfinite(sr) || sr < 1000 || sr > 384000) {
        pd_error(x, "x.rain~: supported sample rates are 1000..384000 Hz");
        return;
    }
    if (sr != x->sample_rate) {
        rain_clear(x);
        x->sample_rate = sr;
        rain_texture_prepare(x);
        if (x->pinch_size && !rain_prepare_water(x)) {
            x->water_surface = false;
            pd_error(x, "x.rain~: resampled water response exceeds buffer capacity");
        }
    }
    dsp_add(rain_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────
static void rain_drop_tick(t_rain_tilde *x) {
    // Right-to-left: update the amplitude before triggering downstream logic.
    outlet_float(x->drop_amplitude_out, x->drop_amplitude);
    outlet_bang(x->drop_out);
}

static void rain_free(t_rain_tilde *x) {
    if (x->drop_clock) {
        clock_free(x->drop_clock);
    }
}

// [x.rain~], [x.rain~ 100], [x.rain~ -bang], [x.rain~ 100 -bang].
// Missing or zero density starts silent; rainrate enables automatic density.
// -bang adds bang and amplitude outlets after the existing signal outlet.
// Amplitude is the strongest new drop's linear peak in its onset DSP block.
static void *rain_new(t_symbol *, int argc, t_atom *argv) {
    t_float density = 0;
    bool has_density = false, bang_outlet = false;
    for (int i = 0; i < argc; ++i) {
        if (argv[i].a_type == A_SYMBOL && atom_getsymbol(argv + i) == gensym("-bang") &&
            !bang_outlet) {
            bang_outlet = true;
        } else if (argv[i].a_type == A_FLOAT && !has_density &&
                   std::isfinite(atom_getfloat(argv + i))) {
            density = atom_getfloat(argv + i);
            has_density = true;
        } else {
            pd_error(nullptr, "x.rain~: expected an optional density and -bang flag");
            return nullptr;
        }
    }
    auto *x = reinterpret_cast<t_rain_tilde *>(pd_new(rain_tilde_class));
    x->drop_out = nullptr;
    x->drop_amplitude_out = nullptr;
    x->drop_clock = nullptr;
    x->drop_amplitude = 0;
    x->ramp_seconds = 0.1;
    x->smoothing_ready = false;
    x->sample_rate = sys_getsr();
    if (x->sample_rate < 1000 || x->sample_rate > 384000 || !std::isfinite(x->sample_rate)) {
        x->sample_rate = 44100;
    }
    // Scene/playback defaults, NOT measured values supplied by the paper.
    x->radius_min = 0.0001;
    x->radius_max = 0.003; // Truncated empirical range: diameter 0.2..6 mm.
    x->collection_area = 0.1;
    // Prepare the default drop-size distribution, then apply the requested
    // density (zero when omitted) before initializing the DSP control ramps.
    rain_rainrate(x, 5);
    rain_density(x, density);
    x->inner = 0.5;
    x->outer = 5;
    x->height = 1.7;
    x->rho = 1.2;
    x->c = 343;
    x->amplitude = 1;
    x->gain = 1;
    x->cone_length = 0;
    x->opening_radius = 0.001;
    x->splay = 1;
    x->pinch_rate = x->sample_rate;
    x->pinch_size = x->water_size = 0;
    x->water_surface = false;
    x->active = x->pending = 0;
    x->count_fraction = 0;
    x->dropped = 0;
    x->rng = 0x12345678u ^ static_cast<uint32_t>(reinterpret_cast<uintptr_t>(x));
    if (!x->rng) {
        x->rng = 1;
    }
    x->texture_rng = x->rng ^ 0x9e3779b9u;
    if (!x->texture_rng) {
        x->texture_rng = 1;
    }
    x->bed_rng = x->rng ^ 0x85ebca6bu;
    if (!x->bed_rng) {
        x->bed_rng = 1;
    }
    x->bed_envelope = 0;
    x->hybrid = true;
    x->arrival_hazard = -1;
    x->hybrid_mix = 1;
    x->material = 0;
    x->impact = x->impact_smooth = 0.25;
    x->splash = x->splash_smooth = 0.8;
    x->tone = x->tone_smooth = 0.06;
    x->plinks = x->plinks_smooth = 0;
    x->bed = x->bed_smooth = 0.12;
    x->brightness = x->brightness_smooth = 0.45;
    x->resonance = 6;
    x->intensity_smooth = std::sqrt(x->density / 800);
    rain_texture_prepare(x);
#define RAIN_INITIALIZE(name) x->smoothed.name.reset(x->name);
    RAIN_CONTROLS(RAIN_INITIALIZE)
#undef RAIN_INITIALIZE
    x->model_mix.reset(x->hybrid ? 1 : 0);
    x->surface_mix.reset(0);
    x->material_mix.reset(1);
    x->water_mix.reset(1);
    x->material_from = x->material_live = RAIN_MATERIALS[x->material];
    x->smoothing_ready = true;
    x->out = outlet_new(&x->x_obj, &s_signal);
    if (bang_outlet) {
        x->drop_out = outlet_new(&x->x_obj, &s_bang);
        x->drop_amplitude_out = outlet_new(&x->x_obj, &s_float);
        x->drop_clock = clock_new(x, reinterpret_cast<t_method>(rain_drop_tick));
    }
    return x;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2erain_tilde() {
    rain_tilde_class = class_new(gensym("x.rain~"), reinterpret_cast<t_newmethod>(rain_new),
                                 reinterpret_cast<t_method>(rain_free), sizeof(t_rain_tilde),
                                 CLASS_DEFAULT, A_GIMME, 0);
    class_addbang(rain_tilde_class, reinterpret_cast<t_method>(rain_bang));
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_smooth), gensym("smooth"),
                    A_FLOAT, 0);

    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_dsp), gensym("dsp"), A_CANT,
                    0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_density), gensym("density"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_rainrate), gensym("rainrate"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_collection),
                    gensym("collection"), A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_seed), gensym("seed"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_radius), gensym("radius"),
                    A_FLOAT, A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_area), gensym("area"),
                    A_FLOAT, A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_height), gensym("height"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_amplitude),
                    gensym("amplitude"), A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_gain), gensym("gain"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_surface), gensym("surface"),
                    A_SYMBOL, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_cone), gensym("cone"),
                    A_FLOAT, A_FLOAT, A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_pinch), gensym("pinch"),
                    A_SYMBOL, A_DEFFLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_air), gensym("air"), A_FLOAT,
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_model), gensym("model"),
                    A_SYMBOL, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_material), gensym("material"),
                    A_SYMBOL, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_impact), gensym("impact"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_splash), gensym("splash"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_tone), gensym("tone"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_plinks), gensym("plinks"),
                    A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_bed), gensym("bed"), A_FLOAT,
                    0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_brightness),
                    gensym("brightness"), A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_resonance),
                    gensym("resonance"), A_FLOAT, 0);
    class_addmethod(rain_tilde_class, reinterpret_cast<t_method>(rain_status), gensym("status"),
                    A_NULL);
}
