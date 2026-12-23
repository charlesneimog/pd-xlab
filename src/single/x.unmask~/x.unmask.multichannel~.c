#include <m_pd.h>

#include <math.h>
#include <string.h>

#ifndef CLASS_MULTICHANNEL
#error "x.unmask.multichannel~ requires Pure Data 0.54 or newer"
#endif

enum {
    MTEQ_CHANNELS = 64,
    MTEQ_BANDS = 10,
    MTEQ_ESSENTIAL = 3,
    MTEQ_CUTS = 5,
    MTEQ_HOP = 512,
    MTEQ_WINDOW = 2 * MTEQ_HOP
};

static const double mteq_centers[MTEQ_BANDS] = {31.25, 62.5, 125,  250,  500,
                                                1000,  2000, 4000, 8000, 16000};
static const double mteq_pi = 3.14159265358979323846;
static const double mteq_gate = 0.003;
static const double mteq_max_cut = 24.0;
static t_class *mteq_class;

/* Every section here has a numerator of the form b0 * (1 - z^-2). */
typedef struct {
    double b0, a1, a2;
} t_mteq_coeff;

typedef struct {
    double z1, z2;
} t_mteq_state;

typedef struct {
    t_mteq_state analysis[2];
    double power[2];
    t_mteq_state eq;
    t_mteq_coeff current, target, step;
    double cut;
} t_mteq_band;

typedef struct {
    t_mteq_band band[MTEQ_BANDS];
    double power[2];
} t_mteq_track;

typedef struct _mteq {
    t_object obj;
    t_float signal;
    double sample_rate;
    double strength, q, smoothing;
    int channels, bands;
    int hop_position, hop_index, have_previous_hop;
    int priority[MTEQ_CHANNELS];
    double cosine[MTEQ_BANDS], sine[MTEQ_BANDS];
    t_mteq_coeff analysis[MTEQ_BANDS][2];
    t_mteq_track track[MTEQ_CHANNELS];
} t_mteq;

static inline double mteq_biquad(t_mteq_coeff coeff, t_mteq_state *state, double input) {
    const double feedforward = coeff.b0 * input;
    const double output = feedforward + state->z1;
    state->z1 = state->z2 - coeff.a1 * output;
    state->z2 = -feedforward - coeff.a2 * output;
    return output;
}

static inline void mteq_flush_state(t_mteq_state *state) {
    if (fabs(state->z1) < 1e-20) {
        state->z1 = 0;
    }
    if (fabs(state->z2) < 1e-20) {
        state->z2 = 0;
    }
}

static t_mteq_coeff mteq_analysis_section(double real, double imaginary, double center_squared) {
    const double pole_squared = real * real + imaginary * imaginary;
    const double denominator = 1 - 2 * real + pole_squared;
    const double center = sqrt(center_squared);
    const double gain = hypot(pole_squared - center_squared, 2 * real * center) / center;
    return (t_mteq_coeff){gain / denominator, 2 * (pole_squared - 1) / denominator,
                          (1 + 2 * real + pole_squared) / denominator};
}

/* The same fourth-order Butterworth bandpass as butter(2, edges, 'bandpass').
   Prewarp the edges, transform the prototype poles and apply the bilinear map.
   Each conjugate pole pair forms a section with unity gain at the warped center. */
static void mteq_butterworth(t_mteq_coeff sections[2], double low, double high,
                             double sample_rate) {
    const double lower = tan(mteq_pi * low / sample_rate);
    const double upper = tan(mteq_pi * high / sample_rate);
    const double center_squared = lower * upper;
    const double pole_scale = (upper - lower) / (2 * sqrt(2.0));
    const double discriminant = hypot(center_squared, 2 * pole_scale * pole_scale);
    const double root_imaginary = sqrt((discriminant + center_squared) / 2);
    const double real = -pole_scale - pole_scale * pole_scale / root_imaginary;
    const double imaginary = pole_scale + root_imaginary;
    const double reciprocal = center_squared / (real * real + imaginary * imaginary);

    sections[0] = mteq_analysis_section(real, imaginary, center_squared);
    sections[1] = mteq_analysis_section(real * reciprocal, -imaginary * reciprocal, center_squared);
}

/* A peaking EQ is the dry input plus this bandpass correction. */
static t_mteq_coeff mteq_peak(const t_mteq *x, int band, double cut) {
    const double amplitude = pow(10, -cut / 40);
    const double alpha = x->sine[band] / (2 * x->q);
    const double damping = alpha / amplitude;
    const double denominator = 1 + damping;
    return (t_mteq_coeff){(alpha * amplitude - damping) / denominator,
                          -2 * x->cosine[band] / denominator, (1 - damping) / denominator};
}

static unsigned int mteq_essential_bands(const double *power, int bands) {
    unsigned int essential = 0;
    for (int rank = 0; rank < MTEQ_ESSENTIAL; ++rank) {
        double greatest = MTEQ_WINDOW * 1e-12; /* Ignore residue below -120 dBFS RMS. */
        int strongest = -1;
        for (int band = 0; band < bands; ++band) {
            if (!(essential & (1u << band)) && power[band] > greatest) {
                strongest = band;
                greatest = power[band];
            }
        }
        if (strongest < 0) {
            break;
        }
        essential |= 1u << strongest;
    }
    return essential;
}

static void mteq_update_eq(t_mteq *x) {
    double power[MTEQ_CHANNELS][MTEQ_BANDS];
    double reference[MTEQ_CHANNELS + 1][MTEQ_BANDS];
    unsigned int essential[MTEQ_CHANNELS] = {0};
    const double gate_power = MTEQ_WINDOW * mteq_gate * mteq_gate;

    for (int rank = 0; rank <= MTEQ_CHANNELS; ++rank) {
        for (int band = 0; band < x->bands; ++band) {
            reference[rank][band] = INFINITY;
        }
    }

    for (int channel = 0; channel < x->channels; ++channel) {
        const t_mteq_track *track = &x->track[channel];
        const double track_power = track->power[0] + track->power[1];
        if (!isfinite(track_power) || track_power <= gate_power) {
            continue;
        }
        for (int band = 0; band < x->bands; ++band) {
            const double band_power = track->band[band].power[0] + track->band[band].power[1];
            power[channel][band] = isfinite(band_power) ? band_power : 0;
        }
        essential[channel] = mteq_essential_bands(power[channel], x->bands);
        const int rank = x->priority[channel];
        for (int band = 0; band < x->bands; ++band) {
            if (essential[channel] & (1u << band)) {
                reference[rank][band] = fmin(reference[rank][band], power[channel][band]);
            }
        }
    }

    /* The quietest eligible essential band gives the largest masking amount.
       Accumulate the minima in priority order, including peers of each rank. */
    for (int rank = 1; rank <= MTEQ_CHANNELS; ++rank) {
        for (int band = 0; band < x->bands; ++band) {
            reference[rank][band] = fmin(reference[rank][band], reference[rank - 1][band]);
        }
    }

    for (int channel = 0; channel < x->channels; ++channel) {
        double masking[MTEQ_BANDS] = {0};
        double selected[MTEQ_BANDS] = {0};
        if (essential[channel]) {
            const double *eligible = reference[x->priority[channel]];
            for (int band = 0; band < x->bands; ++band) {
                if (!(essential[channel] & (1u << band)) && power[channel][band] > eligible[band]) {
                    masking[band] = 10 * (log10(power[channel][band]) - log10(eligible[band]));
                }
            }
        }
        for (int filter = 0; filter < MTEQ_CUTS; ++filter) {
            int strongest = 0;
            for (int band = 1; band < x->bands; ++band) {
                if (masking[band] > masking[strongest]) {
                    strongest = band;
                }
            }
            if (masking[strongest] == 0) {
                break;
            }
            selected[strongest] = fmin(x->strength * masking[strongest], mteq_max_cut);
            masking[strongest] = 0;
        }
        for (int band = 0; band < x->bands; ++band) {
            t_mteq_band *state = &x->track[channel].band[band];
            state->cut += x->smoothing * (selected[band] - state->cut);
            const double cut = state->cut > 0.001 ? state->cut : 0;
            state->current = state->target;
            state->target = mteq_peak(x, band, cut);
            state->step = (t_mteq_coeff){(state->target.b0 - state->current.b0) / MTEQ_HOP,
                                         (state->target.a1 - state->current.a1) / MTEQ_HOP,
                                         (state->target.a2 - state->current.a2) / MTEQ_HOP};
        }
    }
}

static void mteq_process_track(const t_mteq *x, t_mteq_track *track, const t_sample *input,
                               t_sample *output, int count) {
    double samples[MTEQ_HOP];
    const int hop = x->hop_index;
    double power = track->power[hop];
    for (int i = 0; i < count; ++i) {
        const double sample = PD_BIGORSMALL(input[i]) ? 0 : input[i];
        samples[i] = sample;
        power += sample * sample;
    }
    track->power[hop] = power;

    for (int band = 0; band < x->bands; ++band) {
        t_mteq_band *state = &track->band[band];
        const t_mteq_coeff first = x->analysis[band][0];
        const t_mteq_coeff second = x->analysis[band][1];
        t_mteq_state first_state = state->analysis[0];
        t_mteq_state second_state = state->analysis[1];
        double band_power = state->power[hop];
        for (int i = 0; i < count; ++i) {
            const double pass = mteq_biquad(first, &first_state, samples[i]);
            const double sample = mteq_biquad(second, &second_state, pass);
            band_power += sample * sample;
        }
        mteq_flush_state(&first_state);
        mteq_flush_state(&second_state);
        state->analysis[0] = first_state;
        state->analysis[1] = second_state;
        state->power[hop] = band_power;
    }

    for (int band = 0; band < x->bands; ++band) {
        t_mteq_band *state = &track->band[band];
        if (state->current.b0 == 0 && state->target.b0 == 0 && state->eq.z1 == 0 &&
            state->eq.z2 == 0) {
            continue;
        }
        t_mteq_coeff coeff = state->current;
        const t_mteq_coeff step = state->step;
        t_mteq_state eq = state->eq;
        for (int i = 0; i < count; ++i) {
            samples[i] += mteq_biquad(coeff, &eq, samples[i]);
            coeff.b0 += step.b0;
            coeff.a1 += step.a1;
            coeff.a2 += step.a2;
        }
        mteq_flush_state(&eq);
        state->eq = eq;
        state->current = coeff;
    }

    for (int i = 0; i < count; ++i) {
        output[i] = (t_sample)samples[i];
    }
}

static t_int *mteq_perform(t_int *w) {
    t_mteq *x = (t_mteq *)w[1];
    const t_sample *input = (const t_sample *)w[2];
    t_sample *output = (t_sample *)w[3];
    const int length = (int)w[4];

    for (int offset = 0; offset < length;) {
        int count = MTEQ_HOP - x->hop_position;
        if (count > length - offset) {
            count = length - offset;
        }
        for (int channel = 0; channel < x->channels; ++channel) {
            const size_t start = (size_t)channel * length + offset;
            mteq_process_track(x, &x->track[channel], input + start, output + start, count);
        }
        offset += count;
        x->hop_position += count;
        if (x->hop_position == MTEQ_HOP) {
            if (x->have_previous_hop) {
                mteq_update_eq(x);
            }
            x->have_previous_hop = 1;
            x->hop_position = 0;
            x->hop_index ^= 1;
            for (int channel = 0; channel < x->channels; ++channel) {
                t_mteq_track *track = &x->track[channel];
                track->power[x->hop_index] = 0;
                for (int band = 0; band < x->bands; ++band) {
                    track->band[band].power[x->hop_index] = 0;
                }
            }
        }
    }
    return w + 5;
}

static void mteq_configure(t_mteq *x, int channels, double sample_rate) {
    x->channels = channels;
    x->sample_rate = sample_rate;
    x->hop_position = x->hop_index = x->have_previous_hop = 0;
    x->smoothing = 1 - pow(0.99, 48000.0 / sample_rate);
    memset(x->track, 0, (size_t)channels * sizeof(x->track[0]));

    const double nyquist = sample_rate / 2;
    const double limit = fmin(nyquist - 1, nyquist * 0.9999);
    int band;
    for (band = 0; band < MTEQ_BANDS && mteq_centers[band] < limit; ++band) {
        const double low = band == 0 ? 1 : mteq_centers[band - 1];
        const double high = band + 1 == MTEQ_BANDS ? limit : fmin(limit, mteq_centers[band + 1]);
        mteq_butterworth(x->analysis[band], low, high, sample_rate);

        const double omega = 2 * mteq_pi * mteq_centers[band] / sample_rate;
        x->cosine[band] = cos(omega);
        x->sine[band] = sin(omega);
        const t_mteq_coeff flat = mteq_peak(x, band, 0);
        for (int channel = 0; channel < channels; ++channel) {
            x->track[channel].band[band].current = flat;
            x->track[channel].band[band].target = flat;
        }
    }
    x->bands = band;
}

static void mteq_dsp(t_mteq *x, t_signal **sp) {
    const int channels = sp[0]->s_nchans;
    const int length = sp[0]->s_length;
    const double sample_rate = sp[0]->s_sr;
    t_sample *input = sp[0]->s_vec;

    if (channels > MTEQ_CHANNELS) {
        pd_error(x, "x.unmask.multichannel~: received %d channels (maximum is %d)", channels,
                 MTEQ_CHANNELS);
        signal_setmultiout(&sp[1], MTEQ_CHANNELS);
        dsp_add_zero(sp[1]->s_vec, MTEQ_CHANNELS * length);
        x->channels = 0;
        return;
    }

    signal_setmultiout(&sp[1], channels);
    if (channels != x->channels || sample_rate != x->sample_rate) {
        mteq_configure(x, channels, sample_rate);
    }
    if (channels == 1 || x->bands <= MTEQ_ESSENTIAL) {
        dsp_add_copy(input, sp[1]->s_vec, channels * length);
        return;
    }
    dsp_add(mteq_perform, 4, (t_int)x, (t_int)input, (t_int)sp[1]->s_vec, (t_int)length);
}

static void mteq_priority(t_mteq *x, t_symbol *selector, int argc, t_atom *argv) {
    int priority[MTEQ_CHANNELS];
    (void)selector;
    for (int channel = 0; channel < MTEQ_CHANNELS; ++channel) {
        priority[channel] = MTEQ_CHANNELS;
    }
    if (argc > MTEQ_CHANNELS) {
        goto invalid;
    }
    for (int rank = 0; rank < argc; ++rank) {
        if (argv[rank].a_type != A_FLOAT) {
            goto invalid;
        }
        const t_float value = atom_getfloat(&argv[rank]);
        if (!(value >= 1 && value <= MTEQ_CHANNELS)) {
            goto invalid;
        }
        const int channel = (int)value - 1;
        if (value != channel + 1 || priority[channel] != MTEQ_CHANNELS) {
            goto invalid;
        }
        priority[channel] = rank;
    }
    memcpy(x->priority, priority, sizeof(priority));
    return;

invalid:
    pd_error(x, "x.unmask.multichannel~: priority expects distinct channel numbers from 1 to %d",
             MTEQ_CHANNELS);
}

static void mteq_strength(t_mteq *x, t_floatarg value) {
    if (value >= 0 && value <= 4) {
        x->strength = value;
    } else {
        pd_error(x, "x.unmask.multichannel~: strength must be between 0 and 4");
    }
}

static void mteq_q(t_mteq *x, t_floatarg value) {
    if (value >= 0.25 && value <= 20) {
        x->q = value;
    } else {
        pd_error(x, "x.unmask.multichannel~: q must be between 0.25 and 20");
    }
}

static void *mteq_new(void) {
    t_mteq *x = (t_mteq *)pd_new(mteq_class);
    x->strength = 1;
    x->q = 3;
    mteq_priority(x, NULL, 0, NULL);
    outlet_new(&x->obj, &s_signal);
    return x;
}

#ifdef _WIN32
__declspec(dllexport)
#endif
void setup_x0x2eunmask0x2emultichannel_tilde(void) {
    mteq_class = class_new(gensym("x.unmask.multichannel~"), mteq_new, 0, sizeof(t_mteq),
                           CLASS_DEFAULT | CLASS_MULTICHANNEL, A_NULL);
    CLASS_MAINSIGNALIN(mteq_class, t_mteq, signal);
    class_addmethod(mteq_class, (t_method)mteq_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(mteq_class, (t_method)mteq_priority, gensym("priority"), A_GIMME, 0);
    class_addmethod(mteq_class, (t_method)mteq_strength, gensym("strength"), A_FLOAT, 0);
    class_addmethod(mteq_class, (t_method)mteq_q, gensym("q"), A_FLOAT, 0);
}
