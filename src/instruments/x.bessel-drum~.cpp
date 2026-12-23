#include "../xlab.h"

#include <algorithm>
#include <boost/math/special_functions/bessel.hpp>
#include <cmath>
#include <cstring>
#include <limits>

static t_class *besseldrum_tilde_class = nullptr;

// The spatial modes below remain the zeros of J_m, which are exact for an
// ideal fixed circular membrane. Adding D*k^4 gives useful stiff-membrane
// dispersion, but it does not change those mode shapes or boundary conditions.
// When bending dominates, this is therefore an approximation to a circular
// plate, not an exact plate solution.
// ─────────────────────────────────────
struct Candidate {
    double alpha;
    int m;
    int n;
};

// ─────────────────────────────────────
struct Mode {
    int m;
    int n;
    int active;

    double alpha;
    double ratio;
    double frequency;
    double decay_rate;

    // Complex resonator state z = re + i*im.
    double re;
    double im;
    double a;
    double b;
    double coupling;
    double pickup_radial;
    double spatial_scale;
    double modal_scale;
};

// Material presets (approximate starting points, not exact measurements).
// Values vary considerably with formulation, processing, humidity, and gauge.
// Keep this table together so the defaults are easy to audit and edit.
// loss0, loss1, and loss2 produce an amplitude decay rate in s^-1:
// gamma(f) = loss0 + loss1*f + loss2*f^2, with f measured in Hz.
// ─────────────────────────────────────
struct MaterialPreset {
    const char *name;
    double density;   // kg/m^3
    double thickness; // m
    double young;     // Pa
    double poisson;
    double loss0;
    double loss1;
    double loss2;
};

// ─────────────────────────────────────
static constexpr MaterialPreset kMaterialPresets[] = {
    {"mylar",    1390.0, 0.000250, 4.0e9,  0.38, 0.70, 1.5e-4, 2.0e-8},
    {"calfskin", 1200.0, 0.000400, 1.0e8,  0.35, 1.50, 1.2e-3, 1.0e-7},
    {"kevlar",   1440.0, 0.000250, 7.0e10, 0.36, 0.45, 1.0e-4, 1.0e-8},
    {"paper",    800.0,  0.000300, 3.0e9,  0.30, 2.00, 1.0e-3, 1.0e-7},
    {"metal",    7850.0, 0.000300, 2.0e11, 0.30, 0.20, 5.0e-5, 5.0e-9},
};

// ─────────────────────────────────────
typedef struct _besseldrum_tilde {
    t_object x_obj;
    t_outlet *outlet;

    double sample_rate;
    double radius;
    double density;
    double thickness;
    double tension;
    double young;
    double poisson;
    double loss0;
    double loss1;
    double loss2;
    double gain;

    t_symbol *material;

    double strike_x;
    double strike_y;
    double pickup_x;
    double pickup_y;

    int normalize;
    int num_modes;
    int capacity;
    Mode *modes;
} t_besseldrum_tilde;

// ─────────────────────────────────────
static bool besseldrum_later(const Candidate &a, const Candidate &b) {
    return a.alpha > b.alpha;
}

// ─────────────────────────────────────
static double bessel_j(int order, double x) {
    return boost::math::cyl_bessel_j(order, x);
}

// ─────────────────────────────────────
static bool besseldrum_initialize_modes(t_besseldrum_tilde *x) {
    const size_t bytes = x->capacity * sizeof(Candidate);
    Candidate *pending = static_cast<Candidate *>(getbytes(bytes));
    if (!pending) {
        return false;
    }

    // Merge the increasing sequences of radial zeros. First zeros increase
    // with order, so order m+1 only enters the heap after (m, 1) is selected.
    pending[0] = {boost::math::cyl_bessel_j_zero(0.0, 1), 0, 1};
    int count = 1;
    for (int i = 0; i < x->capacity; ++i) {
        std::pop_heap(pending, pending + count, besseldrum_later);
        const Candidate c = pending[--count];
        Mode &mode = x->modes[i];
        mode.m = c.m;
        mode.n = c.n;
        mode.alpha = c.alpha;
        mode.ratio = c.alpha / x->modes[0].alpha;
        // Nonzero angular orders have both sine and cosine eigenfunctions.
        const double j_next = bessel_j(c.m + 1, c.alpha);
        mode.spatial_scale = (c.m == 0 ? 1.0 : 2.0) / (j_next * j_next);

        if (i + 1 == x->capacity) {
            break;
        }
        pending[count++] = {boost::math::cyl_bessel_j_zero(double(c.m), c.n + 1), c.m, c.n + 1};
        std::push_heap(pending, pending + count, besseldrum_later);
        if (c.n == 1) {
            pending[count++] = {boost::math::cyl_bessel_j_zero(double(c.m + 1), 1), c.m + 1, 1};
            std::push_heap(pending, pending + count, besseldrum_later);
        }
    }
    freebytes(pending, bytes);
    return true;
}

// ─────────────────────────────────────
static void project_to_membrane(double &x, double &y) {
    const double r = std::hypot(x, y);

    if (r > 1.0) {
        x /= r;
        y /= r;
    }
}

// ─────────────────────────────────────
static void besseldrum_clear(t_besseldrum_tilde *x) {
    for (int i = 0; i < x->num_modes; ++i) {
        x->modes[i].re = 0.0;
        x->modes[i].im = 0.0;
    }
}

// ─────────────────────────────────────
static bool finite_positive(double value) {
    return std::isfinite(value) && value > 0.0;
}

// ─────────────────────────────────────
static bool finite_nonnegative(double value) {
    return std::isfinite(value) && value >= 0.0;
}

// ─────────────────────────────────────
static long double besseldrum_areal_density(const t_besseldrum_tilde *x) {
    return static_cast<long double>(x->density) * x->thickness;
}

// ─────────────────────────────────────
static long double besseldrum_bending_stiffness(const t_besseldrum_tilde *x) {
    const long double h = x->thickness;
    const long double nu = x->poisson;
    return x->young * h * h * h / (12.0L * (1.0L - nu * nu));
}

// ─────────────────────────────────────
static double besseldrum_mode_frequency(const t_besseldrum_tilde *x, double alpha,
                                        long double sigma, long double bending) {
    const long double k = static_cast<long double>(alpha) / x->radius;
    const long double k2 = k * k;
    const long double omega2 =
        (static_cast<long double>(x->tension) / sigma) * k2 + (bending / sigma) * k2 * k2;

    if (std::isnan(omega2) || omega2 <= 0.0L) {
        return 0.0;
    }

    const long double frequency = std::sqrt(omega2) / (2.0L * M_PI);
    if (!std::isfinite(frequency) ||
        frequency > static_cast<long double>(std::numeric_limits<double>::max())) {
        return std::numeric_limits<double>::infinity();
    }

    return static_cast<double>(frequency);
}

// ─────────────────────────────────────
static void besseldrum_update_coefficients(t_besseldrum_tilde *x) {
    const double sr = (x->sample_rate > 1.0) ? x->sample_rate : 44100.0;
    const double nyquist = 0.5 * sr;
    const long double sigma = besseldrum_areal_density(x);
    const long double bending = besseldrum_bending_stiffness(x);

    for (int i = 0; i < x->num_modes; ++i) {
        Mode &mode = x->modes[i];
        mode.frequency = besseldrum_mode_frequency(x, mode.alpha, sigma, bending);
        const double fundamental = x->modes[0].frequency;
        mode.decay_rate = std::isfinite(mode.frequency)
                              ? x->loss0 + mode.frequency * (x->loss1 + x->loss2 * mode.frequency)
                              : std::numeric_limits<double>::infinity();
        if (!std::isfinite(mode.decay_rate)) {
            mode.decay_rate = std::numeric_limits<double>::infinity();
        }
        mode.modal_scale = (std::isfinite(mode.frequency) && mode.frequency > 0.0 &&
                            std::isfinite(fundamental) && fundamental > 0.0)
                               ? mode.spatial_scale * fundamental / mode.frequency
                               : 0.0;

        if (!std::isfinite(mode.frequency) || mode.frequency <= 0.0 || mode.frequency >= nyquist) {
            mode.active = 0;
            mode.a = 0.0;
            mode.b = 0.0;
            mode.re = 0.0;
            mode.im = 0.0;
            continue;
        }

        mode.active = 1;
        const double omega = 2.0 * M_PI * mode.frequency / sr;
        const double decay = std::isfinite(mode.decay_rate) ? std::exp(-mode.decay_rate / sr) : 0.0;
        mode.a = decay * std::cos(omega);
        mode.b = decay * std::sin(omega);
    }
}

// ─────────────────────────────────────
static void besseldrum_update_pickup(t_besseldrum_tilde *x) {
    double px = x->pickup_x;
    double py = x->pickup_y;
    project_to_membrane(px, py);
    x->pickup_x = px;
    x->pickup_y = py;
    const double r = std::hypot(px, py);
    for (int i = 0; i < x->num_modes; ++i) {
        Mode &mode = x->modes[i];
        mode.pickup_radial = bessel_j(mode.m, mode.alpha * r);
    }
}

// ─────────────────────────────────────
static void besseldrum_rebuild_modes(t_besseldrum_tilde *x, double requested) {
    x->num_modes = static_cast<int>(xlab_clamp(requested, 1, x->capacity));
    besseldrum_clear(x);
    besseldrum_update_pickup(x);
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_do_strike(t_besseldrum_tilde *x, double sx, double sy, double velocity) {
    if (!std::isfinite(sx) || !std::isfinite(sy) || !finite_positive(velocity)) {
        if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(velocity)) {
            pd_error(x, "x.bessel-drum~: strike values must be finite");
        }
        return;
    }
    project_to_membrane(sx, sy);
    const double strike_r = std::hypot(sx, sy);
    const double strike_theta = std::atan2(sy, sx);
    const double pickup_theta = std::atan2(x->pickup_y, x->pickup_x);
    const double delta_theta = pickup_theta - strike_theta;
    double energy = 0.0;
    double absolute_sum = 0.0;

    for (int i = 0; i < x->num_modes; ++i) {
        Mode &mode = x->modes[i];
        if (!mode.active) {
            mode.coupling = 0.0;
            continue;
        }
        const double strike_radial = bessel_j(mode.m, mode.alpha * strike_r);
        const double angular = (mode.m == 0) ? 1.0 : std::cos(mode.m * delta_theta);
        const double c = mode.modal_scale * strike_radial * mode.pickup_radial * angular;
        mode.coupling = c;
        energy += c * c;
        absolute_sum += std::abs(c);
    }

    double scale = x->gain * velocity;
    if (x->normalize && energy > 1.0e-24) {
        scale /= std::sqrt(energy);
    }
    // Reject an unrepresentable impulse before it can mask later strikes.
    if (!std::isfinite(scale) || scale * absolute_sum > std::numeric_limits<t_sample>::max()) {
        pd_error(x, "x.bessel-drum~: strike exceeds the signal range");
        return;
    }
    for (int i = 0; i < x->num_modes; ++i) {
        Mode &mode = x->modes[i];
        const double next = mode.re + scale * mode.coupling;
        if (std::isfinite(next)) {
            mode.re = next;
        }
    }
}

// ─────────────────────────────────────
static void besseldrum_bang(t_besseldrum_tilde *x) {
    besseldrum_do_strike(x, x->strike_x, x->strike_y, 1.0);
}

// ─────────────────────────────────────
static void besseldrum_float(t_besseldrum_tilde *x, t_floatarg velocity) {
    besseldrum_do_strike(x, x->strike_x, x->strike_y, static_cast<double>(velocity));
}

// ─────────────────────────────────────
static void besseldrum_strike(t_besseldrum_tilde *x, t_symbol *, int argc, t_atom *argv) {
    if (argc == 1) {
        const double velocity = atom_getfloat(argv);
        besseldrum_do_strike(x, x->strike_x, x->strike_y, velocity);
        return;
    }

    if (argc == 3) {
        const double sx = atom_getfloat(argv + 0);
        const double sy = atom_getfloat(argv + 1);
        const double velocity = atom_getfloat(argv + 2);
        besseldrum_do_strike(x, sx, sy, velocity);
        return;
    }
    pd_error(x, "x.bessel-drum~: strike expects "
                "'strike velocity' or "
                "'strike x y velocity'");
}

// ─────────────────────────────────────
static void besseldrum_strikepos(t_besseldrum_tilde *x, t_floatarg fx, t_floatarg fy) {
    double px = static_cast<double>(fx);
    double py = static_cast<double>(fy);
    if (!std::isfinite(px) || !std::isfinite(py)) {
        pd_error(x, "x.bessel-drum~: strikepos values must be finite");
        return;
    }
    project_to_membrane(px, py);
    x->strike_x = px;
    x->strike_y = py;
}

// ─────────────────────────────────────
static void besseldrum_pickup(t_besseldrum_tilde *x, t_floatarg fx, t_floatarg fy) {
    const double px = static_cast<double>(fx);
    const double py = static_cast<double>(fy);
    if (!std::isfinite(px) || !std::isfinite(py)) {
        pd_error(x, "x.bessel-drum~: pickup values must be finite");
        return;
    }
    x->pickup_x = px;
    x->pickup_y = py;
    besseldrum_update_pickup(x);
}

// ─────────────────────────────────────
static void besseldrum_tune(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_positive(value)) {
        pd_error(x, "x.bessel-drum~: tune must be a finite value > 0 Hz");
        return;
    }

    const long double sigma = besseldrum_areal_density(x);
    const long double bending = besseldrum_bending_stiffness(x);
    const long double k = static_cast<long double>(x->modes[0].alpha) / x->radius;
    const long double k2 = k * k;
    const long double target_omega = 2.0L * M_PI * value;
    long double tension = sigma * target_omega * target_omega / k2 - bending * k2;
    const long double minimum_frequency = std::sqrt((bending / sigma) * k2 * k2) / (2.0L * M_PI);

    if (!std::isfinite(tension) ||
        tension > static_cast<long double>(std::numeric_limits<double>::max())) {
        pd_error(x, "x.bessel-drum~: tune produced a non-finite tension");
        return;
    }
    if (tension < 0.0L) {
        const long double tolerance = 1.0e-12L * std::max(1.0L, bending * k2);
        if (tension >= -tolerance) {
            tension = 0.0L;
        } else {
            pd_error(x,
                     "x.bessel-drum~: %.3f Hz is below the zero-tension bending "
                     "frequency %.3f Hz",
                     value, static_cast<double>(minimum_frequency));
            return;
        }
    }

    x->tension = static_cast<double>(tension);
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_radius(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_positive(value)) {
        pd_error(x, "x.bessel-drum~: radius must be a finite value > 0 meters");
        return;
    }
    x->radius = value;
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_density(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_positive(value)) {
        pd_error(x, "x.bessel-drum~: density must be a finite value > 0 kg/m3");
        return;
    }
    x->density = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_thickness(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_positive(value)) {
        pd_error(x, "x.bessel-drum~: thickness must be a finite value > 0 meters");
        return;
    }
    x->thickness = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_tension(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_nonnegative(value)) {
        pd_error(x, "x.bessel-drum~: tension must be a finite value >= 0 N/m");
        return;
    }
    x->tension = value;
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_young(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_nonnegative(value)) {
        pd_error(x, "x.bessel-drum~: young must be a finite value >= 0 Pa");
        return;
    }
    x->young = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_poisson(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!std::isfinite(value) || value <= -1.0 || value >= 0.5) {
        pd_error(x, "x.bessel-drum~: poisson must be finite and satisfy -1 < nu < 0.5");
        return;
    }
    x->poisson = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_loss0(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_nonnegative(value)) {
        pd_error(x, "x.bessel-drum~: loss0 must be finite and >= 0");
        return;
    }
    x->loss0 = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_loss1(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_nonnegative(value)) {
        pd_error(x, "x.bessel-drum~: loss1 must be finite and >= 0");
        return;
    }
    x->loss1 = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_loss2(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_nonnegative(value)) {
        pd_error(x, "x.bessel-drum~: loss2 must be finite and >= 0");
        return;
    }
    x->loss2 = value;
    x->material = gensym("custom");
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_material(t_besseldrum_tilde *x, t_symbol *symbol) {
    if (!symbol || !symbol->s_name) {
        pd_error(x, "x.bessel-drum~: material expects a preset name");
        return;
    }

    const MaterialPreset *preset = nullptr;
    for (const MaterialPreset &candidate : kMaterialPresets) {
        if (std::strcmp(symbol->s_name, candidate.name) == 0) {
            preset = &candidate;
            break;
        }
    }

    if (!preset) {
        pd_error(x,
                 "x.bessel-drum~: unknown material '%s' "
                 "(use mylar, calfskin, kevlar, paper, or metal)",
                 symbol->s_name);
        return;
    }

    x->density = preset->density;
    x->thickness = preset->thickness;
    x->young = preset->young;
    x->poisson = preset->poisson;
    x->loss0 = preset->loss0;
    x->loss1 = preset->loss1;
    x->loss2 = preset->loss2;
    x->material = gensym(preset->name);
    // Tension is deliberately not part of a material preset.
    besseldrum_update_coefficients(x);
}

// ─────────────────────────────────────
static void besseldrum_gain(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!finite_nonnegative(value)) {
        pd_error(x, "x.bessel-drum~: gain must be finite and >= 0");
        return;
    }
    x->gain = value;
}

// ─────────────────────────────────────
static void besseldrum_modes(t_besseldrum_tilde *x, t_floatarg f) {
    const double value = static_cast<double>(f);
    if (!std::isfinite(value)) {
        pd_error(x, "x.bessel-drum~: modes must be finite");
        return;
    }
    besseldrum_rebuild_modes(x, value);
}

// ─────────────────────────────────────
static void besseldrum_normalize(t_besseldrum_tilde *x, t_floatarg f) {
    x->normalize = (f != 0.0f);
}

// ─────────────────────────────────────
static void besseldrum_print(t_besseldrum_tilde *x) {
    const double sigma = besseldrum_areal_density(x);
    const double bending = besseldrum_bending_stiffness(x);
    post("x.bessel-drum~:");
    post("  material: %s (preset values are approximate)",
         x->material ? x->material->s_name : "custom");
    post("  radius: %.6g m", x->radius);
    post("  density: %.6g kg/m3", x->density);
    post("  thickness: %.6g m", x->thickness);
    post("  tension: %.6g N/m", x->tension);
    post("  Young's modulus: %.6g Pa", x->young);
    post("  Poisson ratio: %.6g", x->poisson);
    post("  areal density sigma: %.6g kg/m2", sigma);
    post("  bending stiffness D: %.6g N*m", bending);
    post("  losses: gamma(f) = %.6g + %.6g*f + %.6g*f^2 [1/s]", x->loss0, x->loss1, x->loss2);
    if (x->num_modes > 0) {
        post("  fundamental: %.3f Hz", x->modes[0].frequency);
    }
    post("  modes: %d of %d", x->num_modes, x->capacity);
    post("  gain: %.3f", x->gain);
    post("  normalize: %s", x->normalize ? "on" : "off");
    post("  strike position: %.3f %.3f", x->strike_x, x->strike_y);
    post("  pickup position: %.3f %.3f", x->pickup_x, x->pickup_y);
    post("  model note: Bessel membrane modes with a bending dispersion term; "
         "when bending dominates this is not an exact circular-plate solution");
    const int count = std::min(x->num_modes, 8);

    for (int i = 0; i < count; ++i) {
        const Mode &mode = x->modes[i];
        const char *status = "";
        if (!mode.active) {
            const double nyquist = 0.5 * ((x->sample_rate > 1.0) ? x->sample_rate : 44100.0);
            status = (std::isfinite(mode.frequency) && mode.frequency >= nyquist)
                         ? " [above Nyquist]"
                         : " [inactive: invalid physical result]";
        }

        post("  mode %d: "
             "(m=%d n=%d) "
             "alpha=%.6f ratio=%.4f "
             "f=%.2f Hz gamma=%.4g/s%s",
             i + 1, mode.m, mode.n, mode.alpha, mode.ratio, mode.frequency, mode.decay_rate,
             status);
    }
}

// ─────────────────────────────────────
static t_int *besseldrum_perform(t_int *w) {
    auto *x = reinterpret_cast<t_besseldrum_tilde *>(w[1]);
    auto *out = reinterpret_cast<t_sample *>(w[2]);
    const int n = static_cast<int>(w[3]);

    for (int sample = 0; sample < n; ++sample) {
        double sum = 0.0;
        for (int i = 0; i < x->num_modes; ++i) {
            Mode &mode = x->modes[i];
            if (!mode.active) {
                continue;
            }

            const double re = mode.re;
            const double im = mode.im;
            const double new_re = mode.a * re - mode.b * im;
            const double new_im = mode.b * re + mode.a * im;

            mode.re = new_re;
            mode.im = new_im;
            sum += new_im;
        }
        // Reject overflow before narrowing to Pd's sample format.
        out[sample] =
            std::abs(sum) <= std::numeric_limits<t_sample>::max() ? static_cast<t_sample>(sum) : 0;
    }

    // Kill tiny denormal values after long decays.
    for (int i = 0; i < x->num_modes; ++i) {
        Mode &mode = x->modes[i];
        if (std::abs(mode.re) < 1.0e-20 && std::abs(mode.im) < 1.0e-20) {
            mode.re = 0.0;
            mode.im = 0.0;
        }
    }

    return w + 4;
}

// ─────────────────────────────────────
static void besseldrum_dsp(t_besseldrum_tilde *x, t_signal **sp) {
    x->sample_rate = static_cast<double>(sp[0]->s_sr);
    besseldrum_update_coefficients(x);
    dsp_add(besseldrum_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────
static void *besseldrum_new(t_symbol *, int argc, t_atom *argv) {
    auto *x = reinterpret_cast<t_besseldrum_tilde *>(pd_new(besseldrum_tilde_class));

    x->sample_rate = sys_getsr();

    if (!std::isfinite(x->sample_rate) || x->sample_rate <= 1.0) {
        x->sample_rate = 44100.0;
    }

    // Defaults: the first material preset plus independent geometry/tension.
    const MaterialPreset &default_material = kMaterialPresets[0];
    x->radius = 0.20;
    x->density = default_material.density;
    x->thickness = default_material.thickness;
    x->tension = 800.0;
    x->young = default_material.young;
    x->poisson = default_material.poisson;
    x->loss0 = default_material.loss0;
    x->loss1 = default_material.loss1;
    x->loss2 = default_material.loss2;
    x->material = gensym(default_material.name);
    x->gain = 0.20;
    x->normalize = 1;
    x->num_modes = 0;

    x->strike_x = -0.25;
    x->strike_y = 0.0;

    x->pickup_x = 0.30;
    x->pickup_y = 0.20;

    // [x.bessel-drum~ fundamental modes capacity]
    const double requested_tuning = argc > 0 ? atom_getfloat(argv) : 0;
    const double requested_modes = argc > 1 ? atom_getfloat(argv + 1) : 32;
    const double capacity = argc > 2 ? atom_getfloat(argv + 2) : 128;
    // Mode indices must fit in int and both allocation sizes must fit in size_t.
    if (!finite_positive(capacity) || capacity > std::numeric_limits<int>::max() ||
        capacity > SIZE_MAX / sizeof(Mode) || capacity > SIZE_MAX / sizeof(Candidate)) {
        pd_error(x, "x.bessel-drum~: invalid mode capacity");
        pd_free(&x->x_obj.ob_pd);
        return nullptr;
    }
    x->capacity = std::max(1, static_cast<int>(capacity));
    x->modes = static_cast<Mode *>(getbytes(x->capacity * sizeof(Mode)));
    if (!x->modes || !besseldrum_initialize_modes(x)) {
        pd_error(x, "x.bessel-drum~: unable to allocate mode storage");
        pd_free(&x->x_obj.ob_pd);
        return nullptr;
    }
    x->outlet = outlet_new(&x->x_obj, &s_signal);
    besseldrum_rebuild_modes(x, std::isfinite(requested_modes) ? requested_modes : 32);
    if (finite_positive(requested_tuning)) {
        besseldrum_tune(x, static_cast<t_floatarg>(requested_tuning));
    }
    return x;
}

// ─────────────────────────────────────
static void besseldrum_free(t_besseldrum_tilde *x) {
    if (x->modes) {
        freebytes(x->modes, x->capacity * sizeof(Mode));
    }
    if (x->outlet) {
        outlet_free(x->outlet);
    }
}

// ─────────────────────────────────────
extern "C" void setup_x0x2ebessel0x2ddrum_tilde(void) {
    besseldrum_tilde_class =
        class_new(gensym("x.bessel-drum~"), reinterpret_cast<t_newmethod>(besseldrum_new),
                  reinterpret_cast<t_method>(besseldrum_free), sizeof(t_besseldrum_tilde),
                  CLASS_DEFAULT, A_GIMME, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_dsp),
                    gensym("dsp"), A_CANT, 0);

    class_addbang(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_bang));
    class_addfloat(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_float));

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_strike),
                    gensym("strike"), A_GIMME, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_strikepos),
                    gensym("strikepos"), A_FLOAT, A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_pickup),
                    gensym("pickup"), A_FLOAT, A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_tune),
                    gensym("tune"), A_FLOAT, 0);

    // Compatibility alias: unlike the old implementation, freq changes
    // tension and never overrides the physical frequency calculation.
    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_tune),
                    gensym("freq"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_radius),
                    gensym("radius"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_density),
                    gensym("density"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_thickness),
                    gensym("thickness"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_tension),
                    gensym("tension"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_young),
                    gensym("young"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_poisson),
                    gensym("poisson"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_loss0),
                    gensym("loss0"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_loss1),
                    gensym("loss1"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_loss2),
                    gensym("loss2"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_material),
                    gensym("material"), A_SYMBOL, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_gain),
                    gensym("gain"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_modes),
                    gensym("modes"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_normalize),
                    gensym("normalize"), A_FLOAT, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_clear),
                    gensym("clear"), A_NULL, 0);

    class_addmethod(besseldrum_tilde_class, reinterpret_cast<t_method>(besseldrum_print),
                    gensym("print"), A_NULL, 0);
}
