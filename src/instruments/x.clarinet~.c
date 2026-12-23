// See x.clarinet~.md for the equations, assumptions and listening examples.
#include "../xlab.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

static t_class *clarinet_tilde_class;

// ─────────────────────────────────────

typedef struct {
    double r;
    double i;
} t_clarinet_complex;

// ─────────────────────────────────────

typedef struct {
    // Continuous-time pole and residue parameters are converted to
    // z[k+1] = a z[k] + b U[k].
    t_clarinet_complex a;
    t_clarinet_complex b;
    t_clarinet_complex z;
    t_clarinet_complex free_state;

    double ratio;
    double q;
    double residue_re; // normalized to 4*f0
    double residue_im;
    double frequency;
    bool custom;
    bool active;
} t_clarinet_bore_mode;

// ─────────────────────────────────────

typedef struct {
    double ratio;
    double compliance;
    double free_x;
    double free_v;
    double x; // tip-displacement modal contribution [m]
    double v; // tip velocity contribution [m/s]

    // Exact ZOH transition of the unforced damped oscillator.
    double p11;
    double p12;
    double p21;
    double p22;

    // Contribution per Pascal of pressure difference for one sample.
    double x_gain;
    double v_gain;

    double frequency;
    double q;
    bool active;
} t_clarinet_reed_mode;

// ─────────────────────────────────────

typedef struct _clarinet_tilde {
    t_object x_obj;
    t_outlet *out;
    int bore_capacity;
    int reed_capacity;
    double sample_rate;
    double inv_sample_rate;

    double temperature;
    double sound_speed;
    double air_density;

    double fundamental;
    double bore_radius;
    int bore_modes;
    double bore_q0;
    double bore_q_loss;
    double stretch;
    double characteristic_impedance;
    double bore_feedthrough;

    t_clarinet_bore_mode *bore;

    double reed_frequency;
    double reed_q;
    int reed_modes;
    double opening;
    double close_pressure;
    double reed_width;
    double reed_area;
    double reed_motion;
    double discharge;
    double contact_restitution;

    t_clarinet_reed_mode *reed;
    double reed_h_gain;
    double reed_v_gain;

    double max_pressure;
    double pressure_target;
    double mouth_pressure;
    double attack_ms;
    double release_ms;
    double attack_coeff;
    double release_coeff;

    double noise;
    double gain;

    double last_delta_p;
    double dc_r;
    double dc_x1;
    double dc_y1;

    uint32_t rng;
} t_clarinet_tilde;

// ─────────────────────────────────────

static t_clarinet_complex cadd(t_clarinet_complex a, t_clarinet_complex b) {
    return (t_clarinet_complex){a.r + b.r, a.i + b.i};
}

// ─────────────────────────────────────
static t_clarinet_complex cmul(t_clarinet_complex a, t_clarinet_complex b) {
    return (t_clarinet_complex){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r};
}

// ─────────────────────────────────────
static t_clarinet_complex cscale(t_clarinet_complex a, double s) {
    return (t_clarinet_complex){a.r * s, a.i * s};
}

// ─────────────────────────────────────
static t_clarinet_complex cdiv(t_clarinet_complex a, t_clarinet_complex b) {
    const double d = b.r * b.r + b.i * b.i;
    if (d < 1.0e-30) {
        return (t_clarinet_complex){0.0, 0.0};
    }
    return (t_clarinet_complex){(a.r * b.r + a.i * b.i) / d, (a.i * b.r - a.r * b.i) / d};
}

// ─────────────────────────────────────
static t_clarinet_complex cexp_complex(t_clarinet_complex z) {
    const double e = exp(z.r);
    return (t_clarinet_complex){e * cos(z.i), e * sin(z.i)};
}

// ─────────────────────────────────────

static void clarinet_tilde_update_air(t_clarinet_tilde *x) {
    x->sound_speed = 331.3 + 0.606 * x->temperature;
    // Ideal-gas approximation around 1 atmosphere.
    x->air_density = 1.2929 * 273.15 / (273.15 + x->temperature);
    const double area = M_PI * x->bore_radius * x->bore_radius;
    x->characteristic_impedance = x->air_density * x->sound_speed / area;
}

// ─────────────────────────────────────

static void clarinet_tilde_update_envelope(t_clarinet_tilde *x) {
    const double attack_s = fmax(x->attack_ms * 0.001, 1.0e-6);
    const double release_s = fmax(x->release_ms * 0.001, 1.0e-6);
    x->attack_coeff = exp(-1.0 / (attack_s * x->sample_rate));
    x->release_coeff = exp(-1.0 / (release_s * x->sample_rate));
}

// ─────────────────────────────────────

static void clarinet_tilde_update_reed(t_clarinet_tilde *x) {
    x->reed_h_gain = 0.0;
    x->reed_v_gain = 0.0;
    double sum_compliance = 0.0;
    for (int i = 0; i < x->reed_modes; ++i) {
        const double f = x->reed_frequency * x->reed[i].ratio;
        if (f < 0.45 * x->sample_rate) {
            sum_compliance += x->reed[i].compliance;
        }
    }
    if (fabs(sum_compliance) < 1.0e-12) {
        sum_compliance = x->reed[0].compliance;
    }

    for (int i = 0; i < x->reed_capacity; ++i) {
        t_clarinet_reed_mode *m = &x->reed[i];
        m->frequency = x->reed_frequency * x->reed[i].ratio;
        m->q = fmax(0.55, x->reed_q / (1.0 + 0.12 * i));
        m->active = i < x->reed_modes && m->frequency < 0.45 * x->sample_rate;

        if (!m->active) {
            m->x = m->v = 0.0;
            continue;
        }

        const double w = 2.0 * M_PI * m->frequency;
        const double zeta = 1.0 / (2.0 * m->q);
        const double sigma = zeta * w;
        const double inside = fmax(1.0e-12, 1.0 - zeta * zeta);
        const double wd = w * sqrt(inside);
        const double e = exp(-sigma * x->inv_sample_rate);
        const double s = sin(wd * x->inv_sample_rate);
        const double c = cos(wd * x->inv_sample_rate);
        const double inv_wd = 1.0 / wd;

        m->p11 = e * (c + sigma * inv_wd * s);
        m->p12 = e * (inv_wd * s);
        m->p21 = e * (-w * w * inv_wd * s);
        m->p22 = e * (c - sigma * inv_wd * s);

        // Static tip displacement caused by dp.  The scale is chosen so
        // that dp = close_pressure gives, in static equilibrium, a total
        // reed displacement of -x->opening.
        const double static_gain =
            -(x->opening / x->close_pressure) * (x->reed[i].compliance / sum_compliance);

        m->x_gain = (1.0 - m->p11) * static_gain;
        m->v_gain = -m->p21 * static_gain;
        x->reed_h_gain += m->x_gain;
        x->reed_v_gain += m->v_gain;
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_update_bore(t_clarinet_tilde *x) {
    clarinet_tilde_update_air(x);

    const double base_residue = 4.0 * x->fundamental; // c/L for L=c/(4 f0)
    x->bore_feedthrough = 0.0;

    for (int i = 0; i < x->bore_capacity; ++i) {
        t_clarinet_bore_mode *m = &x->bore[i];

        if (!m->custom) {
            const double odd = 2.0 * i + 1.0;
            m->ratio = odd * (1.0 + x->stretch * i);
            m->q = fmax(2.0, x->bore_q0 / (1.0 + x->bore_q_loss * i));
            m->residue_re = 1.0;
            m->residue_im = 0.0;
        }

        m->frequency = x->fundamental * m->ratio;
        m->active = i < x->bore_modes && m->frequency > 5.0 && m->frequency < 0.47 * x->sample_rate;

        if (!m->active) {
            m->z = (t_clarinet_complex){0};
            continue;
        }

        const double alpha = M_PI * m->frequency / m->q;
        const double omega = 2.0 * M_PI * m->frequency;
        const t_clarinet_complex pole = {-alpha, omega};
        const t_clarinet_complex a = cexp_complex(cscale(pole, x->inv_sample_rate));
        const t_clarinet_complex a_minus_one = {a.r - 1.0, a.i};
        const t_clarinet_complex integral = cdiv(a_minus_one, pole);

        const t_clarinet_complex residue = {base_residue * m->residue_re,
                                            base_residue * m->residue_im};

        m->a = a;
        m->b = cscale(cmul(residue, integral), x->characteristic_impedance);
        x->bore_feedthrough += 2.0 * m->b.r;
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_set_sample_rate(t_clarinet_tilde *x, double sr) {
    if (!(sr > 1000.0) || !isfinite(sr)) {
        sr = 48000.0;
    }
    x->sample_rate = sr;
    x->inv_sample_rate = 1.0 / sr;
    x->dc_r = exp(-2.0 * M_PI * 15.0 * x->inv_sample_rate);
    clarinet_tilde_update_envelope(x);
    clarinet_tilde_update_reed(x);
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_clear(t_clarinet_tilde *x) {
    for (int i = 0; i < x->bore_capacity; ++i) {
        x->bore[i].z = (t_clarinet_complex){0};
    }
    for (int i = 0; i < x->reed_capacity; ++i) {
        x->reed[i].x = 0.0;
        x->reed[i].v = 0.0;
    }
    x->mouth_pressure = 0.0;
    x->last_delta_p = 0.0;
    x->dc_x1 = x->dc_y1 = 0.0;
}

// ─────────────────────────────────────

static void clarinet_tilde_list(t_clarinet_tilde *x, t_symbol *selector, int argc, t_atom *argv) {
    (void)selector;
    if (argc != 2 || argv[0].a_type != A_FLOAT || argv[1].a_type != A_FLOAT) {
        pd_error(x, "[x.clarinet~] list expects: <midi-pitch> <velocity 0..127>");
        return;
    }
    const double midi = atom_getfloat(argv);
    const double velocity = atom_getfloat(argv + 1);
    if (!isfinite(midi) || !isfinite(velocity)) {
        return;
    }
    if (velocity <= 0.0) {
        x->pressure_target = 0.0;
        return;
    }
    x->fundamental = mtof((t_float)xlab_clamp(midi, 0.0, 127.0));
    clarinet_tilde_update_bore(x);
    x->pressure_target = x->max_pressure * pow(fmin(velocity / 127.0, 1.0), 1.20);
}

// ─────────────────────────────────────

static void clarinet_tilde_freq(t_clarinet_tilde *x, t_floatarg f) {
    if (!(f > 10.0) || !isfinite(f)) {
        return;
    }
    x->fundamental = f;
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_breath(t_clarinet_tilde *x, t_floatarg amount) {
    if (!isfinite(amount)) {
        return;
    }
    x->pressure_target = x->max_pressure * xlab_clamp(amount, 0.0, 1.0);
}

// ─────────────────────────────────────

static void clarinet_tilde_pressure(t_clarinet_tilde *x, t_floatarg p) {
    if (!isfinite(p)) {
        return;
    }
    x->pressure_target = xlab_clamp(p, 0.0, 20000.0);
}

// ─────────────────────────────────────

static void clarinet_tilde_maxpressure(t_clarinet_tilde *x, t_floatarg p) {
    if (p > 100.0 && isfinite(p)) {
        x->max_pressure = fmin(p, 20000.0);
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_attack(t_clarinet_tilde *x, t_floatarg ms) {
    if (!isfinite(ms)) {
        return;
    }
    x->attack_ms = xlab_clamp(ms, 0.1, 5000.0);
    clarinet_tilde_update_envelope(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_release(t_clarinet_tilde *x, t_floatarg ms) {
    if (!isfinite(ms)) {
        return;
    }
    x->release_ms = xlab_clamp(ms, 0.1, 5000.0);
    clarinet_tilde_update_envelope(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_temperature(t_clarinet_tilde *x, t_floatarg celsius) {
    if (!isfinite(celsius)) {
        return;
    }
    x->temperature = xlab_clamp(celsius, -20.0, 50.0);
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_reedfreq(t_clarinet_tilde *x, t_floatarg f) {
    if (f > 50.0 && isfinite(f)) {
        x->reed_frequency = fmin(f, 18000.0);
        clarinet_tilde_update_reed(x);
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_reedq(t_clarinet_tilde *x, t_floatarg q) {
    if (!isfinite(q)) {
        return;
    }
    x->reed_q = xlab_clamp(q, 0.55, 30.0);
    clarinet_tilde_update_reed(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_reedmodes(t_clarinet_tilde *x, t_floatarg n) {
    if (!isfinite(n)) {
        return;
    }
    x->reed_modes = (int)(xlab_clamp(n, 1, x->reed_capacity));
    clarinet_tilde_update_reed(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_opening(t_clarinet_tilde *x, t_floatarg metres) {
    if (metres > 1.0e-6 && metres < 0.005 && isfinite(metres)) {
        x->opening = metres;
        clarinet_tilde_update_reed(x);
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_closepressure(t_clarinet_tilde *x, t_floatarg pa) {
    if (pa > 100.0 && pa < 30000.0 && isfinite(pa)) {
        x->close_pressure = pa;
        clarinet_tilde_update_reed(x);
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_reedwidth(t_clarinet_tilde *x, t_floatarg metres) {
    if (metres > 1.0e-4 && metres < 0.05 && isfinite(metres)) {
        x->reed_width = metres;
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_reedarea(t_clarinet_tilde *x, t_floatarg m2) {
    if (m2 >= 0.0 && m2 < 0.01 && isfinite(m2)) {
        x->reed_area = m2;
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_reedmotion(t_clarinet_tilde *x, t_floatarg amount) {
    if (!isfinite(amount)) {
        return;
    }
    x->reed_motion = xlab_clamp(amount, 0.0, 2.0);
}

// ─────────────────────────────────────

static void clarinet_tilde_discharge(t_clarinet_tilde *x, t_floatarg cd) {
    if (!isfinite(cd)) {
        return;
    }
    x->discharge = xlab_clamp(cd, 0.05, 1.2);
}

// ─────────────────────────────────────

static void clarinet_tilde_contact(t_clarinet_tilde *x, t_floatarg r) {
    if (!isfinite(r)) {
        return;
    }
    x->contact_restitution = xlab_clamp(r, 0.0, 0.5);
}

// ─────────────────────────────────────

static void clarinet_tilde_boreradius(t_clarinet_tilde *x, t_floatarg r) {
    if (r > 0.001 && r < 0.05 && isfinite(r)) {
        x->bore_radius = r;
        clarinet_tilde_update_bore(x);
    }
}

// ─────────────────────────────────────

static void clarinet_tilde_modes(t_clarinet_tilde *x, t_floatarg n) {
    if (!isfinite(n)) {
        return;
    }
    x->bore_modes = (int)(xlab_clamp(n, 1, x->bore_capacity));
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_boreq(t_clarinet_tilde *x, t_floatarg q) {
    if (!isfinite(q)) {
        return;
    }
    x->bore_q0 = xlab_clamp(q, 2.0, 200.0);
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_qloss(t_clarinet_tilde *x, t_floatarg amount) {
    if (!isfinite(amount)) {
        return;
    }
    x->bore_q_loss = xlab_clamp(amount, 0.0, 1.0);
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_stretch(t_clarinet_tilde *x, t_floatarg amount) {
    if (!isfinite(amount)) {
        return;
    }
    // Generic frequency-dependent shortening correction.  It is not a
    // substitute for fitted measured impedance poles.
    x->stretch = xlab_clamp(amount, -0.01, 0.02);
    clarinet_tilde_update_bore(x);
}

// ─────────────────────────────────────

static void clarinet_tilde_noise(t_clarinet_tilde *x, t_floatarg n) {
    if (!isfinite(n)) {
        return;
    }
    x->noise = xlab_clamp(n, 0.0, 1.0);
}

// ─────────────────────────────────────

static void clarinet_tilde_gain(t_clarinet_tilde *x, t_floatarg g) {
    if (!isfinite(g)) {
        return;
    }
    x->gain = xlab_clamp(g, 0.0, 0.01);
}

// ─────────────────────────────────────

static bool clarinet_tilde_set_mode(t_clarinet_tilde *x, double index1, double ratio, double q,
                                    double cre, double cim) {
    if (!(index1 >= 1 && index1 < x->bore_capacity + 1.0)) {
        return false;
    }
    if (!(ratio > 0.1) || !(q > 0.5) || !isfinite(ratio) || !isfinite(q) || !isfinite(cre) ||
        !isfinite(cim)) {
        return false;
    }

    const int i = (int)index1 - 1;
    x->bore[i].ratio = ratio;
    x->bore[i].q = q;
    x->bore[i].residue_re = cre;
    x->bore[i].residue_im = cim;
    x->bore[i].custom = true;
    clarinet_tilde_update_bore(x);
    return true;
}

// ─────────────────────────────────────

static void clarinet_tilde_mode(t_clarinet_tilde *x, t_symbol *selector, int argc, t_atom *argv) {
    (void)selector;
    if (argc != 5) {
        pd_error(x, "[x.clarinet~] mode expects: <index> <ratio> <Q> <residue-re> <residue-im>");
        return;
    }
    for (int i = 0; i < argc; ++i) {
        if (argv[i].a_type != A_FLOAT) {
            pd_error(x, "[x.clarinet~] mode expects five numbers");
            return;
        }
    }
    const double index = atom_getfloat(argv);
    const double ratio = atom_getfloat(argv + 1);
    const double q = atom_getfloat(argv + 2);
    const double cre = atom_getfloat(argv + 3);
    const double cim = atom_getfloat(argv + 4);
    if (!clarinet_tilde_set_mode(x, index, ratio, q, cre, cim)) {
        pd_error(x, "[x.clarinet~] invalid mode parameters");
    }
}

// ─────────────────────────────────────

static double clarinet_tilde_deterministic_flow(t_clarinet_tilde *x, double dp, double h_free,
                                                double v_free) {
    const double opening = fmax(0.0, h_free + x->reed_h_gain * dp);
    const double velocity = v_free + x->reed_v_gain * dp;

    double jet = 0.0;
    const double adp = fabs(dp);
    if (opening > 0.0 && adp > 1.0e-12) {
        const double speed = sqrt(2.0 * adp / x->air_density);
        jet = x->discharge * x->reed_width * opening * speed;
        if (dp < 0.0) {
            jet = -jet;
        }
    }

    // Positive tip velocity opens the reed. The original sound uses a plus
    // sign here, opposite to Karkar et al. (2012), Eq. 6. See x.clarinet~.md.
    const double reed_flow = x->reed_motion * x->reed_area * velocity;
    return xlab_clip_nan_high(jet + reed_flow, -0.003, 0.003);
}

// ─────────────────────────────────────

static double clarinet_tilde_tick(t_clarinet_tilde *x) {
    // Smooth the player's mouth pressure.
    const bool rising = x->pressure_target > x->mouth_pressure;
    const double c = rising ? x->attack_coeff : x->release_coeff;
    x->mouth_pressure = c * x->mouth_pressure + (1.0 - c) * x->pressure_target;

    // Propagate the acoustic modes without this sample's volume flow.
    double p_free = 0.0;
    for (int i = 0; i < x->bore_modes; ++i) {
        t_clarinet_bore_mode *m = &x->bore[i];
        if (!m->active) {
            continue;
        }
        m->free_state = cmul(m->a, m->z);
        p_free += 2.0 * m->free_state.r;
    }

    // Predict the dynamic reed as an affine function of pressure drop:
    // H(dp) = H_free + H_gain * dp
    // V(dp) = V_free + V_gain * dp
    double h_free = x->opening;
    double v_free = 0.0;

    for (int i = 0; i < x->reed_modes; ++i) {
        t_clarinet_reed_mode *m = &x->reed[i];
        if (!m->active) {
            break;
        }
        m->free_x = m->p11 * m->x + m->p12 * m->v;
        m->free_v = m->p21 * m->x + m->p22 * m->v;
        h_free += m->free_x;
        v_free += m->free_v;
    }

    const double target = x->mouth_pressure - p_free;

    // Solve dp + K*U(dp) = Pm - p_free.
    double dp = isfinite(x->last_delta_p) ? x->last_delta_p : target;
    dp = xlab_clip_nan_high(dp, -20000.0, 20000.0);

    for (int iteration = 0; iteration < 8; ++iteration) {
        const double u = clarinet_tilde_deterministic_flow(x, dp, h_free, v_free);
        const double f = dp + x->bore_feedthrough * u - target;
        if (fabs(f) < 1.0e-5) {
            break;
        }

        const double eps = 0.1 + 1.0e-4 * fabs(dp);
        const double up = clarinet_tilde_deterministic_flow(x, dp + eps, h_free, v_free);
        const double um = clarinet_tilde_deterministic_flow(x, dp - eps, h_free, v_free);
        double deriv = 1.0 + x->bore_feedthrough * (up - um) / (2.0 * eps);

        if (!isfinite(deriv) || fabs(deriv) < 1.0e-7) {
            deriv = 1.0;
        }
        double step = f / deriv;
        step = xlab_clip_nan_high(step, -4000.0, 4000.0);
        dp = xlab_clip_nan_high(dp - step, -20000.0, 20000.0);
    }

    x->last_delta_p = dp;

    // Commit the last pressure estimate, even if the iteration limit was reached.
    double actual_opening = x->opening;
    double tip_velocity = 0.0;
    for (int i = 0; i < x->reed_modes; ++i) {
        t_clarinet_reed_mode *m = &x->reed[i];
        if (!m->active) {
            break;
        }
        m->x = m->free_x + m->x_gain * dp;
        m->v = m->free_v + m->v_gain * dp;
        actual_opening += m->x;
        tip_velocity += m->v;
    }

    // Unilateral lay contact.  This is a stable projection/contact
    // approximation: the channel cannot have negative height, and inward
    // tip velocity is reflected with a small restitution.
    if (actual_opening < 0.0 && x->reed[0].active) {
        x->reed[0].x += -actual_opening;
        if (tip_velocity < 0.0) {
            x->reed[0].v += -(1.0 + x->contact_restitution) * tip_velocity;
        }
    }

    double flow = clarinet_tilde_deterministic_flow(x, dp, h_free, v_free);

    // Turbulence is proportional to the combined flow and is injected
    // after the implicit junction solve, so Newton iteration remains deterministic.
    if (x->noise > 0.0) {
        const double r = 2.0 * ((double)xlab_xorshift32(&x->rng) / UINT32_MAX) - 1.0;
        flow += x->noise * 0.08 * fabs(flow) * r;
    }
    flow = xlab_clip_nan_high(flow, -0.003, 0.003); // 3 L/s safety bound

    // Commit the acoustic modal states.
    double pressure = 0.0;
    bool stable = true;
    for (int i = 0; i < x->bore_modes; ++i) {
        t_clarinet_bore_mode *m = &x->bore[i];
        if (!m->active) {
            continue;
        }
        m->z = cadd(m->free_state, cscale(m->b, flow));
        pressure += 2.0 * m->z.r;
        if (!isfinite(m->z.r) || !isfinite(m->z.i) || fabs(m->z.r) > 1.0e7 ||
            fabs(m->z.i) > 1.0e7) {
            stable = false;
        }
    }

    if (!stable || !isfinite(pressure)) {
        clarinet_tilde_clear(x);
        return 0.0;
    }

    // Block DC below 15 Hz.
    const double hp = pressure - x->dc_x1 + x->dc_r * x->dc_y1;
    x->dc_x1 = pressure;
    x->dc_y1 = hp;

    const double out = hp * x->gain;
    return isfinite(out) ? out : 0.0;
}

// ─────────────────────────────────────

static t_int *clarinet_tilde_perform(t_int *w) {
    t_clarinet_tilde *x = (t_clarinet_tilde *)(w[1]);
    t_sample *out = (t_sample *)(w[2]);
    const int n = (int)(w[3]);

    for (int i = 0; i < n; ++i) {
        out[i] = (t_sample)(clarinet_tilde_tick(x));
    }

    return w + 4;
}

// ─────────────────────────────────────

static void clarinet_tilde_dsp(t_clarinet_tilde *x, t_signal **sp) {
    clarinet_tilde_set_sample_rate(x, sp[0]->s_sr);

    dsp_add(clarinet_tilde_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────

static void *clarinet_tilde_new(t_symbol *selector, int argc, t_atom *argv) {
    (void)selector;
    const double bore_capacity = argc > 2 ? atom_getfloat(argv + 2) : 32;
    const double reed_capacity = argc > 3 ? atom_getfloat(argv + 3) : 4;
    // Guard against accidental multi-gigabyte allocations from malformed patches.
    const size_t memory_budget = 1024 * 1024;
    if (!(bore_capacity >= 1 && reed_capacity >= 1 &&
          floor(bore_capacity) * sizeof(t_clarinet_bore_mode) +
                  floor(reed_capacity) * sizeof(t_clarinet_reed_mode) <=
              memory_budget)) {
        pd_error(NULL, "[x.clarinet~] capacities must be positive and fit in 1 MiB combined");
        return NULL;
    }

    t_clarinet_bore_mode *bore = calloc((size_t)bore_capacity, sizeof(*bore));
    t_clarinet_reed_mode *reed = calloc((size_t)reed_capacity, sizeof(*reed));
    if (!bore || !reed) {
        free(bore);
        free(reed);
        pd_error(NULL, "[x.clarinet~] could not allocate physical model");
        return NULL;
    }
    t_clarinet_tilde *x = (t_clarinet_tilde *)pd_new(clarinet_tilde_class);
    x->bore = bore;
    x->reed = reed;
    x->bore_capacity = (int)bore_capacity;
    x->reed_capacity = (int)reed_capacity;
    x->temperature = 20.0;
    x->fundamental = 146.832;
    x->bore_radius = 0.0075;
    x->bore_modes = (int)fmin(16, bore_capacity);
    x->bore_q0 = 42.0;
    x->bore_q_loss = 0.075;
    x->stretch = 0.0012;
    x->reed_frequency = 2200.0;
    x->reed_q = 2.8;
    x->reed_modes = (int)fmin(2, reed_capacity);
    x->opening = 0.00040;
    x->close_pressure = 7000.0;
    x->reed_width = 0.012;
    x->reed_area = 8.0e-5;
    x->reed_motion = 0.20;
    x->discharge = 0.72;
    x->contact_restitution = 0.03;
    x->max_pressure = 6500.0;
    x->attack_ms = 12.0;
    x->release_ms = 70.0;
    x->noise = 0.06;
    x->gain = 0.00012;
    x->rng = 0x7f4a7c15u;

    const double frequency = argc > 0 ? atom_getfloat(argv) : 0;
    if (frequency > 10 && isfinite(frequency)) {
        x->fundamental = frequency;
    }
    const double modes = argc > 1 ? atom_getfloat(argv + 1) : 0;
    if (isfinite(modes) && modes >= 1) {
        x->bore_modes = (int)fmin(modes, bore_capacity);
    }

    // Cantilever frequency ratios and static compliances for the first four modes.
    static const double ratios[] = {1.0, 6.266893025770666, 17.547481936808445, 34.38606115720301};
    static const double compliance[] = {1.5659835096336976, -0.0220978999865532, 0.0016525730933614,
                                        -0.0003076756238552};
    for (int i = 0; i < x->reed_capacity; ++i) {
        if (i < (int)(sizeof(ratios) / sizeof(ratios[0]))) {
            x->reed[i].ratio = ratios[i];
            x->reed[i].compliance = compliance[i];
        } else {
            // Higher cantilever roots approach half-integer multiples of pi.
            // Distributed loading gives alternating tip compliance proportional to beta^-5.
            const double first_root = 1.875104068711961;
            const double beta = (i + 0.5) * M_PI;
            const double ratio = (beta / first_root) * (beta / first_root);
            x->reed[i].ratio = ratio;
            x->reed[i].compliance = (i % 2 ? -4.0 : 4.0) / (beta * ratio * ratio);
        }
    }

    clarinet_tilde_set_sample_rate(x, sys_getsr());
    x->out = outlet_new(&x->x_obj, &s_signal);
    return x;
}

// ─────────────────────────────────────

static void clarinet_tilde_free(t_clarinet_tilde *x) {
    free(x->bore);
    free(x->reed);
    outlet_free(x->out);
}

// ─────────────────────────────────────

void setup_x0x2eclarinet_tilde(void) {
    clarinet_tilde_class = class_new(gensym("x.clarinet~"), (t_newmethod)clarinet_tilde_new,
                                     (t_method)clarinet_tilde_free, sizeof(t_clarinet_tilde),
                                     CLASS_DEFAULT, A_GIMME, 0);

    class_addmethod(clarinet_tilde_class, (t_method)clarinet_tilde_dsp, gensym("dsp"), A_CANT, 0);

    class_addlist(clarinet_tilde_class, (t_method)clarinet_tilde_list);

#define ADD_FLOAT_METHOD(name, fn)                                                                 \
    class_addmethod(clarinet_tilde_class, (t_method)fn, gensym(name), A_FLOAT, 0)

    ADD_FLOAT_METHOD("freq", clarinet_tilde_freq);
    ADD_FLOAT_METHOD("breath", clarinet_tilde_breath);
    ADD_FLOAT_METHOD("pressure", clarinet_tilde_pressure);
    ADD_FLOAT_METHOD("maxpressure", clarinet_tilde_maxpressure);
    ADD_FLOAT_METHOD("attack", clarinet_tilde_attack);
    ADD_FLOAT_METHOD("release", clarinet_tilde_release);
    ADD_FLOAT_METHOD("temperature", clarinet_tilde_temperature);
    ADD_FLOAT_METHOD("reedfreq", clarinet_tilde_reedfreq);
    ADD_FLOAT_METHOD("reedq", clarinet_tilde_reedq);
    ADD_FLOAT_METHOD("reedmodes", clarinet_tilde_reedmodes);
    ADD_FLOAT_METHOD("opening", clarinet_tilde_opening);
    ADD_FLOAT_METHOD("closepressure", clarinet_tilde_closepressure);
    ADD_FLOAT_METHOD("reedwidth", clarinet_tilde_reedwidth);
    ADD_FLOAT_METHOD("reedarea", clarinet_tilde_reedarea);
    ADD_FLOAT_METHOD("reedmotion", clarinet_tilde_reedmotion);
    ADD_FLOAT_METHOD("discharge", clarinet_tilde_discharge);
    ADD_FLOAT_METHOD("contact", clarinet_tilde_contact);
    ADD_FLOAT_METHOD("boreradius", clarinet_tilde_boreradius);
    ADD_FLOAT_METHOD("modes", clarinet_tilde_modes);
    ADD_FLOAT_METHOD("boreq", clarinet_tilde_boreq);
    ADD_FLOAT_METHOD("qloss", clarinet_tilde_qloss);
    ADD_FLOAT_METHOD("stretch", clarinet_tilde_stretch);
    ADD_FLOAT_METHOD("noise", clarinet_tilde_noise);
    ADD_FLOAT_METHOD("gain", clarinet_tilde_gain);

#undef ADD_FLOAT_METHOD

    class_addmethod(clarinet_tilde_class, (t_method)clarinet_tilde_mode, gensym("mode"), A_GIMME,
                    0);
}
