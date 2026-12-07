#include <m_pd.h>

#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "Constants.h"

static t_class *mask_class;

// ─────────────────────────────────────
typedef struct {
    double b0, b1, b2, a1, a2;
} t_biquad;

// ─────────────────────────────────────
typedef struct {
    double z1, z2;
} t_biquad_state;

// ─────────────────────────────────────
typedef struct {
    double value, target, step;
    int remaining;
} t_gain_ramp;

// ─────────────────────────────────────
typedef struct {
    t_biquad_state highpass[2], lowpass[2];
    t_gain_ramp gain;
} t_band_state;

// ─────────────────────────────────────
typedef struct {
    t_sample main_frame[FFT_SIZE], sidechain_frame[FFT_SIZE];
    t_band_state bands[BAND_COUNT];
    t_gain_ramp mean_gain;
    t_biquad_state correction[CORRECTION_FILTERS];
} t_masker_channel;

// ─────────────────────────────────────
typedef struct {
    int bin;
    double fraction;
} t_spectrum_point;

// ─────────────────────────────────────
typedef struct {
    double sample_rate;
    int frame_offset, rise_samples, fall_samples;
    t_masker_channel channel[MAX_CHANNELS];
    t_sample window[FFT_SIZE], fft[FFT_SIZE];
    t_spectrum_point grid[SPECTRUM_POINTS];
    double band_weights[BAND_COUNT][SPECTRUM_POINTS];
    double quiet_position[BAND_COUNT];
    double spreading[2 * BAND_COUNT - 1];
    double static_gain[BAND_COUNT];
    t_biquad highpass[BAND_COUNT - 1], lowpass[BAND_COUNT - 1];
    t_biquad correction[CORRECTION_FILTERS];
    int correction_count;
} t_masker_dsp;

// ─────────────────────────────────────
typedef struct _xmasker {
    t_object obj;
    t_float signal;
    int main_channels, sidechain_channels;
    double masked, clear, cleanup, stereo, mix;
    double input_gain, output_gain, sidechain_gain;
    t_masker_dsp *dsp;
} t_xmasker;

// ─────────────────────────────────────
/* Calibration from MultiBandMod.h and staticEqCorrector.h. */
static const double low_band_correction[] = {-17.526, -15.276, -3.418, -1.460, -0.643, -0.441,
                                             -0.316,  -0.341,  -0.297, -0.340, -0.328};

// ─────────────────────────────────────
static const double high_band_correction[] = {-0.377, -0.338, -0.232, -0.472, -0.176, -0.291,
                                              -0.341, -0.396, -1.177, -3.307, -17.526};

// ─────────────────────────────────────
static const double gain_kernel[2][2 * KERNEL_RADIUS + 1] = {
    {0.02180, 0.01490, 0.05240, 0.03850, -0.07520, 0.54150, -0.07520, 0.03850, 0.05240, 0.01490,
     0.02180},
    {0.00770, 0.12950, -0.02030, 0.09970, -0.12750, 0.67900, -0.12750, 0.09970, -0.02030, 0.12950,
     0.00770}};

// ─────────────────────────────────────
typedef struct {
    double frequency, q, gain_db;
} t_eq_band;

// ─────────────────────────────────────
static const struct {
    double sample_rate;
    t_eq_band bands[CORRECTION_FILTERS];
} correction_presets[] = {{44100,
                           {{71, 1.40, -0.670},
                            {123.7, 2.45, 4.070},
                            {189.8, 1.80, -3.930},
                            {274.4, 1.45, 0.850},
                            {15460, 5.00, 1.022},
                            {15600, 1.00, 3.450},
                            {17520, 0.99, -8.050},
                            {20000, 1.0, 0.0}}},
                          {48000,
                           {{71, 1.40, -0.670},
                            {123.7, 2.45, 4.070},
                            {189.8, 1.80, -3.930},
                            {274.4, 1.45, 0.850},
                            {7600, 0.70, 0.300},
                            {17000, 1.20, 0.600},
                            {17705, 1.00, -7.400},
                            {20000, 1.0, 0.0}}},
                          {96000,
                           {{71, 1.40, -0.670},
                            {123.7, 2.41, 3.900},
                            {189.8, 1.80, -3.930},
                            {274.4, 1.45, 0.850},
                            {6000, 0.92, 3.200},
                            {11500, 1.10, -1.600},
                            {16940, 0.69, -11.300},
                            {31740, 0.80, 1.600}}},
                          {192000,
                           {{71, 1.40, -0.670},
                            {123.7, 2.45, 4.000},
                            {189.8, 1.80, -3.930},
                            {274.4, 1.45, 0.850},
                            {5800, 0.80, 6.200},
                            {16152, 0.50, -14.850},
                            {29000, 1.00, 0.800},
                            {41500, 0.66, 3.600}}}};

// ─────────────────────────────────────
static double clamp(double value, double low, double high) {
    return fmin(fmax(value, low), high);
}

// ─────────────────────────────────────
static double db_to_gain(double db) {
    return pow(10.0, db / 20.0);
}

// ─────────────────────────────────────
static double magnitude_to_db(double magnitude) {
    return magnitude > 0.0 ? fmax(_mindBFS, 20.0 * log10(magnitude)) : _mindBFS;
}

// ─────────────────────────────────────
static double hz_to_bark(double hz) {
    return 6.0 * asinh(hz / 600.0);
}

// ─────────────────────────────────────
static double bark_to_hz(double bark) {
    return 600.0 * sinh(bark / 6.0);
}

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯

static double shape_amount(double value) {
    const double amount = clamp(value, -1.0, 1.0);
    return 0.5 * (amount * amount * amount + amount);
}

// ─────────────────────────────────────
static void xmasker_masked(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->masked = shape_amount(value);
    }
}

// ─────────────────────────────────────
static void xmasker_clear(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->clear = shape_amount(value);
    }
}

// ─────────────────────────────────────
static void xmasker_cleanup(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        const double amount = clamp(value, 0.0, 1.0);
        x->cleanup = fmin(1.0, 0.91 * (sqrt(amount) + 0.1 * amount));
    }
}

// ─────────────────────────────────────
static void xmasker_stereo(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->stereo = clamp(value, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void xmasker_mix(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->mix = clamp(value, 0.0, 2.0);
    }
}

// ─────────────────────────────────────
static void xmasker_input(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->input_gain = db_to_gain(clamp(value, -40.0, 40.0));
    }
}

// ─────────────────────────────────────
static void xmasker_output(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->output_gain = db_to_gain(clamp(value, -40.0, 40.0));
    }
}

// ─────────────────────────────────────
static void xmasker_sidechain(t_xmasker *x, t_floatarg value) {
    if (isfinite(value)) {
        x->sidechain_gain = db_to_gain(clamp(value, -40.0, 40.0));
    }
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯

static void prepare_correction(t_masker_dsp *dsp, double max_frequency) {
    const double rate = dsp->sample_rate;
    size_t preset = 0;
    for (size_t i = 1; i < sizeof(correction_presets) / sizeof(correction_presets[0]); ++i) {
        if (fabs(rate - correction_presets[i].sample_rate) <
            fabs(rate - correction_presets[preset].sample_rate)) {
            preset = i;
        }
    }

    for (int i = 0; i < CORRECTION_FILTERS; ++i) {
        const t_eq_band band = correction_presets[preset].bands[i];
        if (band.frequency > max_frequency || band.gain_db == 0.0) {
            continue;
        }
        const double omega = 2.0 * M_PI * band.frequency / rate;
        const double alpha = sin(omega) / (2.0 * band.q);
        const double gain = db_to_gain(band.gain_db * 0.5);
        const double scale = 1.0 / (1.0 + alpha / gain);
        const double middle = -2.0 * cos(omega) * scale;
        dsp->correction[dsp->correction_count++] =
            (t_biquad){(1.0 + alpha * gain) * scale, middle, (1.0 - alpha * gain) * scale, middle,
                       (1.0 - alpha / gain) * scale};
    }
}

// ─────────────────────────────────────
static void prepare_crossover(t_masker_dsp *dsp, int index, double frequency) {
    /* Two identical Butterworth sections form each fourth-order Linkwitz–Riley filter. */
    const double k = tan(M_PI * frequency / dsp->sample_rate);
    const double k_squared = k * k;
    const double damping = sqrt(2.0) * k;
    const double scale = 1.0 / (1.0 + damping + k_squared);
    const double a1 = 2.0 * (k_squared - 1.0) * scale;
    const double a2 = (1.0 - damping + k_squared) * scale;
    const double low = k_squared * scale;
    dsp->lowpass[index] = (t_biquad){low, 2.0 * low, low, a1, a2};
    dsp->highpass[index] = (t_biquad){scale, -2.0 * scale, scale, a1, a2};
}

// ─────────────────────────────────────
static void prepare_bands(t_masker_dsp *dsp, double max_frequency) {
    const double high_bark = hz_to_bark(fmin(maxFreq, max_frequency));
    const double low_bark = hz_to_bark(fmin(minFreq, max_frequency * 0.5));
    const double bandwidth = (high_bark - low_bark) / (double)BAND_COUNT;
    const double bin_scale = (double)FFT_SIZE / dsp->sample_rate;
    double frequencies[SPECTRUM_POINTS];
    double previous_center = 0.0;

    for (int i = 0; i < SPECTRUM_POINTS; ++i) {
        frequencies[i] = bark_to_hz(low_bark + (high_bark - low_bark) * i / (SPECTRUM_POINTS - 1));
        const double bin = frequencies[i] * bin_scale;
        dsp->grid[i] = (t_spectrum_point){(int)bin, bin - (int)bin};
    }

    for (int band = 0; band < BAND_COUNT; ++band) {
        const double center_bark = low_bark + bandwidth * (band + 0.5);
        const double center = bark_to_hz(center_bark);
        const double lower = bark_to_hz(center_bark - bandwidth);
        const double upper = bark_to_hz(center_bark + bandwidth);

        for (int i = 0; i < SPECTRUM_POINTS; ++i) {
            const double frequency = frequencies[i];
            const double rising = band == 0 ? 1.0 : (frequency - lower) / (center - lower);
            const double falling =
                band == BAND_COUNT - 1 ? 1.0 : (upper - frequency) / (upper - center);
            dsp->band_weights[band][i] = clamp(fmin(rising, falling), 0.0, 1.0);
        }

        if (band > 0) {
            prepare_crossover(dsp, band - 1, 0.5 * (previous_center + center));
        }
        previous_center = center;

        const double khz = center / 1000.0;
        const double distance = khz - 3.3;
        dsp->quiet_position[band] =
            8.5 / sqrt(khz) - 6.5 * exp(-0.6 * distance * distance) + 0.57 * pow(khz, 1.61);
        dsp->static_gain[band] = db_to_gain(-0.32);
    }

    double quiet_min = dsp->quiet_position[0];
    double quiet_max = quiet_min;
    for (int band = 1; band < BAND_COUNT; ++band) {
        quiet_min = fmin(quiet_min, dsp->quiet_position[band]);
        quiet_max = fmax(quiet_max, dsp->quiet_position[band]);
    }
    for (int band = 0; band < BAND_COUNT; ++band) {
        dsp->quiet_position[band] =
            (dsp->quiet_position[band] - quiet_min) / (quiet_max - quiet_min);
    }

    for (size_t i = 0; i < sizeof(low_band_correction) / sizeof(low_band_correction[0]); ++i) {
        dsp->static_gain[i] = db_to_gain(low_band_correction[i]);
    }
    const size_t high_band_count = sizeof(high_band_correction) / sizeof(high_band_correction[0]);
    for (size_t i = 0; i < high_band_count; ++i) {
        dsp->static_gain[BAND_COUNT - high_band_count + i] = db_to_gain(high_band_correction[i]);
    }

    /* The two slopes describe masking toward lower and higher Bark bands. */
    const double bark_span = hz_to_bark(maxFreq);
    const double lower_slope = -7.5 * bark_span;
    const double upper_slope = -26.0 * bark_span;
    for (int i = 0; i < 2 * BAND_COUNT - 1; ++i) {
        const double db = i < BAND_COUNT
                              ? lower_slope + (-2.5 - lower_slope) * i / (BAND_COUNT - 1)
                              : 1.0 + (upper_slope - 1.0) * (i - BAND_COUNT) / (BAND_COUNT - 1);
        dsp->spreading[i] = db_to_gain((db - 26.5) * _spreadExp);
    }
}

// ─────────────────────────────────────
static void prepare_dsp(t_masker_dsp *dsp, double rate) {
    memset(dsp, 0, sizeof(*dsp));
    dsp->sample_rate = rate;
    dsp->rise_samples = (int)clamp(floor(rate * _atkSmoothingSeconds), 1, INT_MAX);
    dsp->fall_samples = (int)clamp(floor(rate * _relSmoothingSeconds), 1, INT_MAX);

    for (int i = 0; i < FFT_SIZE; ++i) {
        const double phase = 2.0 * M_PI * i / (FFT_SIZE - 1);
        dsp->window[i] = (t_sample)(1.0 - 1.93 * cos(phase) + 1.29 * cos(2.0 * phase) -
                                    0.388 * cos(3.0 * phase) + 0.028 * cos(4.0 * phase));
    }

    const double max_frequency = 0.49 * rate;
    prepare_bands(dsp, max_frequency);
    prepare_correction(dsp, max_frequency);
    for (int ch = 0; ch < MAX_CHANNELS; ++ch) {
        dsp->channel[ch].mean_gain = (t_gain_ramp){.value = 1.0, .target = 1.0};
        for (int band = 0; band < BAND_COUNT; ++band) {
            dsp->channel[ch].bands[band].gain = (t_gain_ramp){.value = 1.0, .target = 1.0};
        }
    }

    /* Prime Pd's FFT backend while building the DSP graph. */
    mayer_realfft(FFT_SIZE, dsp->fft);
}

// ─────────────────────────────────────
static void measure_bands(t_masker_dsp *dsp, const t_sample *frame, double *magnitudes) {
    for (int i = 0; i < FFT_SIZE; ++i) {
        dsp->fft[i] = frame[i] * dsp->window[i];
    }
    mayer_realfft(FFT_SIZE, dsp->fft);

    /* Pd packs the real bins first and the imaginary bins in reverse order. */
    double bins[FFT_BINS];
    const double scale = 1.0 / (double)FFT_SIZE;
    bins[0] = fabs(dsp->fft[0]) * scale;
    bins[FFT_BINS - 1] = fabs(dsp->fft[FFT_BINS - 1]) * scale;
    for (int i = 1; i < FFT_BINS - 1; ++i) {
        bins[i] = hypot(dsp->fft[i], dsp->fft[FFT_SIZE - i]) * scale;
    }

    double spectrum[SPECTRUM_POINTS];
    for (int i = 0; i < SPECTRUM_POINTS; ++i) {
        const int bin = dsp->grid[i].bin;
        spectrum[i] = bins[bin] + dsp->grid[i].fraction * (bins[bin + 1] - bins[bin]);
    }
    for (int band = 0; band < BAND_COUNT; ++band) {
        double magnitude = 0.0;
        for (int i = 0; i < SPECTRUM_POINTS; ++i) {
            magnitude += dsp->band_weights[band][i] * spectrum[i];
        }
        magnitudes[band] = magnitude;
    }
}

// ─────────────────────────────────────
static void set_gain_target(t_gain_ramp *ramp, double target, const t_masker_dsp *dsp) {
    if (target == ramp->target) {
        return;
    }
    ramp->target = target;
    ramp->remaining = target >= ramp->value ? dsp->rise_samples : dsp->fall_samples;
    ramp->step = (target - ramp->value) / ramp->remaining;
}

// ─────────────────────────────────────
static void update_gain_targets(t_masker_dsp *dsp, int ch, const double *curve) {
    t_masker_channel *channel = &dsp->channel[ch];
    double mean = 0.0;
    if (OFFSET_CORRECTION) {
        for (int band = 0; band < BAND_COUNT; ++band) {
            mean += curve[band];
        }
        mean /= (double)BAND_COUNT;
        set_gain_target(&channel->mean_gain, db_to_gain(mean), dsp);
    }

    for (int band = 0; band < BAND_COUNT; ++band) {
        double corrected;
        if (ENABLE_CORRECTION) {
            corrected = 0.0;
            for (int k = -KERNEL_RADIUS; k <= KERNEL_RADIUS; ++k) {
                const int source = band + k;
                if (source >= 0 && source < BAND_COUNT) {
                    corrected +=
                        (curve[source] - mean) * gain_kernel[curve[source] >= 0][k + KERNEL_RADIUS];
                }
            }
        } else {
            corrected = curve[band] - mean;
        }
        set_gain_target(&channel->bands[band].gain, db_to_gain(corrected), dsp);
    }
}

// ─────────────────────────────────────
static double gate_weight(double db) {
    return 0.5 * (1.0 + tanh((db - _gateThresh) / _gateKnee));
}

// ─────────────────────────────────────
static void analyze_frame(t_xmasker *x, int sidechain_streams) {
    t_masker_dsp *dsp = x->dsp;
    double main_db[MAX_CHANNELS][BAND_COUNT];
    double sidechain_db[MAX_CHANNELS][BAND_COUNT];
    double difference[MAX_CHANNELS][BAND_COUNT];

    for (int ch = 0; ch < sidechain_streams; ++ch) {
        double sidechain[BAND_COUNT];
        measure_bands(dsp, dsp->channel[ch].sidechain_frame, sidechain);
        for (int band = 0; band < BAND_COUNT; ++band) {
            double spread = sidechain[band];
            for (int source = 0; source < BAND_COUNT; ++source) {
                spread += sidechain[source] * dsp->spreading[BAND_COUNT - 1 - band + source];
            }
            sidechain_db[ch][band] = magnitude_to_db(spread) + _relThreshLift;
        }
    }

    for (int ch = 0; ch < x->main_channels; ++ch) {
        const double *sc_db = sidechain_db[sidechain_streams == 1 ? 0 : ch];
        measure_bands(dsp, dsp->channel[ch].main_frame, main_db[ch]);
        for (int band = 0; band < BAND_COUNT; ++band) {
            main_db[ch][band] = magnitude_to_db(main_db[ch][band]) - 6.0;
            difference[ch][band] = main_db[ch][band] - (sc_db[band] + _relThreshBoost);
        }
    }

    if (x->main_channels == 2 && x->stereo > 0.0) {
        for (int band = 0; band < BAND_COUNT; ++band) {
            const double average = 0.5 * (difference[0][band] + difference[1][band]);
            difference[0][band] += x->stereo * (average - difference[0][band]);
            difference[1][band] += x->stereo * (average - difference[1][band]);
        }
    }

    for (int ch = 0; ch < x->main_channels; ++ch) {
        const double *sc_db = sidechain_db[sidechain_streams == 1 ? 0 : ch];
        for (int band = 0; band < BAND_COUNT; ++band) {
            const double gap = difference[ch][band];
            const double amount = gap > 0.0 ? x->clear : x->masked;
            const double weight =
                fmax(0.0, 1.0 - dsp->quiet_position[band] * (0.5 + 3.3 * x->cleanup));
            const double delta = fabs(gap) * amount * (amount > 0.0 ? 0.5 : 1.0) * weight;
            difference[ch][band] = _maxGain * tanh(delta / _maxGain) * x->mix * _mixMultiplier *
                                   gate_weight(main_db[ch][band]) * gate_weight(sc_db[band]);
        }
        update_gain_targets(dsp, ch, difference[ch]);
    }
}

// ─────────────────────────────────────
static inline double next_gain(t_gain_ramp *ramp) {
    if (ramp->remaining > 0) {
        if (--ramp->remaining == 0) {
            ramp->value = ramp->target;
        } else {
            ramp->value += ramp->step;
        }
    }
    return ramp->value;
}

// ─────────────────────────────────────
static inline double biquad_sample(const t_biquad *filter, t_biquad_state *state, double input) {
    const double output = filter->b0 * input + state->z1;
    state->z1 = filter->b1 * input - filter->a1 * output + state->z2;
    state->z2 = filter->b2 * input - filter->a2 * output;
    return output;
}

// ─────────────────────────────────────
static double filter_sample(t_masker_dsp *dsp, int ch, double input, double output_gain) {
    t_masker_channel *channel = &dsp->channel[ch];
    double sum = 0.0;
    for (int band = 0; band < BAND_COUNT; ++band) {
        t_band_state *state = &channel->bands[band];
        double filtered = input;
        if (band > 0) {
            const t_biquad *hp = &dsp->highpass[band - 1];
            filtered = biquad_sample(hp, &state->highpass[0], filtered);
            filtered = biquad_sample(hp, &state->highpass[1], filtered);
        }
        if (band < BAND_COUNT - 1) {
            const t_biquad *lp = &dsp->lowpass[band];
            filtered = biquad_sample(lp, &state->lowpass[0], filtered);
            filtered = biquad_sample(lp, &state->lowpass[1], filtered);
        }
        sum += filtered * next_gain(&state->gain) * dsp->static_gain[band];
    }

    double output = sum * next_gain(&channel->mean_gain) * output_gain;
    for (int i = 0; i < dsp->correction_count; ++i) {
        output = biquad_sample(&dsp->correction[i], &channel->correction[i], output);
    }
    return output;
}

// ─────────────────────────────────────
static inline void flush_biquad_state(t_biquad_state *state) {
    if (fabs(state->z1) < 1e-20) {
        state->z1 = 0.0;
    }
    if (fabs(state->z2) < 1e-20) {
        state->z2 = 0.0;
    }
}

// ─────────────────────────────────────
static void flush_filter_states(t_masker_dsp *dsp, int channels) {
    for (int ch = 0; ch < channels; ++ch) {
        t_masker_channel *channel = &dsp->channel[ch];
        for (int band = 0; band < BAND_COUNT; ++band) {
            for (int stage = 0; stage < 2; ++stage) {
                flush_biquad_state(&channel->bands[band].highpass[stage]);
                flush_biquad_state(&channel->bands[band].lowpass[stage]);
            }
        }
        for (int i = 0; i < dsp->correction_count; ++i) {
            flush_biquad_state(&channel->correction[i]);
        }
    }
}

// ─────────────────────────────────────
static inline t_sample clean_sample(t_sample sample) {
    return PD_BIGORSMALL(sample) || !isfinite(sample) ? 0 : sample;
}

// ─────────────────────────────────────
enum {
    DSP_OBJECT = 1,
    DSP_LENGTH,
    DSP_INPUT_L,
    DSP_INPUT_R,
    DSP_SIDECHAIN_L,
    DSP_SIDECHAIN_R,
    DSP_OUTPUT_L,
    DSP_OUTPUT_R,
    DSP_END
};

// ─────────────────────────────────────
static t_int *xmasker_perform(t_int *w) {
    t_xmasker *x = (t_xmasker *)w[DSP_OBJECT];
    const int length = (int)w[DSP_LENGTH];
    const t_sample *main[] = {(const t_sample *)w[DSP_INPUT_L], (const t_sample *)w[DSP_INPUT_R]};
    const t_sample *sc_left = (const t_sample *)w[DSP_SIDECHAIN_L];
    const t_sample *sc_right = (const t_sample *)w[DSP_SIDECHAIN_R];
    t_sample *out[] = {(t_sample *)w[DSP_OUTPUT_L], (t_sample *)w[DSP_OUTPUT_R]};
    t_masker_dsp *dsp = x->dsp;
    const int channels = x->main_channels == MAX_CHANNELS ? MAX_CHANNELS : 1;
    const int sidechain_streams = channels == 2 && sc_right ? 2 : 1;
    const double input_gain = x->input_gain;
    const double sidechain_gain = x->sidechain_gain * (channels == 1 ? sqrt(0.5) : 1.0);
    const double output_gain = x->output_gain * _outExtraGain;

    for (int i = 0; i < length; ++i) {
        const int offset = dsp->frame_offset;
        t_sample delayed[MAX_CHANNELS];

        /* The main analysis frame also acts as the 2,048-sample delay line. */
        for (int ch = 0; ch < channels; ++ch) {
            t_sample *frame = dsp->channel[ch].main_frame;
            delayed[ch] = frame[offset];
            frame[offset] = (t_sample)(clean_sample(main[ch][i]) * input_gain);
        }

        double sidechain = clean_sample(sc_left[i]);
        if (sc_right) {
            const t_sample right = clean_sample(sc_right[i]);
            if (channels == 1) {
                sidechain += right;
            } else {
                dsp->channel[1].sidechain_frame[offset] = (t_sample)(right * sidechain_gain);
            }
        }
        dsp->channel[0].sidechain_frame[offset] = (t_sample)(sidechain * sidechain_gain);

        /* Pd may reuse an inlet vector for an outlet. Read all inputs first. */
        for (int ch = 0; ch < channels; ++ch) {
            out[ch][i] = (t_sample)filter_sample(dsp, ch, delayed[ch], output_gain);
        }

        if (++dsp->frame_offset == FFT_SIZE) {
            analyze_frame(x, sidechain_streams);
            dsp->frame_offset = 0;
        }
    }
    flush_filter_states(dsp, channels);
    return w + DSP_END;
}

// ─────────────────────────────────────
static void xmasker_dsp(t_xmasker *x, t_signal **sp) {
    const int main_channels = x->main_channels;
    const int sidechain_channels = x->sidechain_channels;
    const int first_out = main_channels + sidechain_channels;
    const int length = sp[0]->s_n;
    const double rate = sp[0]->s_sr;
    if (!isfinite(rate) || rate <= 0.0) {
        for (int ch = 0; ch < main_channels; ++ch) {
            dsp_add_zero(sp[first_out + ch]->s_vec, length);
        }
        return;
    }
    if (rate != x->dsp->sample_rate) {
        prepare_dsp(x->dsp, rate);
    }

    const t_sample *main_right = main_channels == 2 ? sp[1]->s_vec : NULL;
    const t_sample *sc_left = sidechain_channels ? sp[main_channels]->s_vec : sp[0]->s_vec;
    const t_sample *sc_right = sidechain_channels == 2 ? sp[main_channels + 1]->s_vec : NULL;
    if (sidechain_channels == 0) {
        sc_right = main_right;
    }
    t_int args[DSP_END - 1] = {(t_int)x,
                               (t_int)length,
                               (t_int)sp[0]->s_vec,
                               (t_int)main_right,
                               (t_int)sc_left,
                               (t_int)sc_right,
                               (t_int)sp[first_out]->s_vec,
                               main_channels == 2 ? (t_int)sp[first_out + 1]->s_vec : 0};
    dsp_addv(xmasker_perform, DSP_END - 1, args);
}

// ╭─────────────────────────────────────╮
// │            Instantiation            │
// ╰─────────────────────────────────────╯

static void xmasker_free(t_xmasker *x) {
    if (x->dsp) {
        freebytes(x->dsp, sizeof(*x->dsp));
    }
}

// ─────────────────────────────────────
static void *xmasker_new(t_symbol *selector, int argc, t_atom *argv) {
    (void)selector;
    const t_float main = argc > 0 ? atom_getfloat(argv) : 2;
    const t_float sidechain = argc > 1 ? atom_getfloat(argv + 1) : main;
    if (argc > 2 || (argc > 0 && argv[0].a_type != A_FLOAT) ||
        (argc > 1 && argv[1].a_type != A_FLOAT) || (main != 1 && main != 2) ||
        (sidechain != 0 && sidechain != 1 && sidechain != 2)) {
        pd_error(0, "x.unmask~ expects [main-channels (1 or 2)] [sidechain-channels (0, 1 or 2)]");
        return NULL;
    }

    t_xmasker *x = (t_xmasker *)pd_new(mask_class);
    x->dsp = getbytes(sizeof(*x->dsp));
    if (!x->dsp) {
        pd_error(x, "x.unmask~ could not allocate DSP state");
        pd_free(&x->obj.ob_pd);
        return NULL;
    }
    x->dsp->sample_rate = 0.0;
    x->signal = 0;
    x->main_channels = (int)main;
    x->sidechain_channels = (int)sidechain;
    xmasker_masked(x, DEFAULT_MASKEDF);
    xmasker_clear(x, DEFAULT_CLEARF);
    xmasker_cleanup(x, DEFAULT_ATQ);
    xmasker_stereo(x, DEFAULT_SL);
    xmasker_mix(x, DEFAULT_MIX);
    xmasker_input(x, DEFAULT_IN);
    xmasker_output(x, DEFAULT_OUT);
    xmasker_sidechain(x, DEFAULT_SC);

    for (int i = 1; i < x->main_channels + x->sidechain_channels; ++i) {
        signalinlet_new(&x->obj, 0);
    }
    for (int i = 0; i < x->main_channels; ++i) {
        outlet_new(&x->obj, &s_signal);
    }
    return x;
}

// ─────────────────────────────────────
#ifdef _WIN32
__declspec(dllexport)
#endif
void setup_x0x2eunmask_tilde(void) {
    mask_class = class_new(gensym("x.unmask~"), (t_newmethod)xmasker_new, (t_method)xmasker_free,
                           sizeof(t_xmasker), CLASS_DEFAULT, A_GIMME, 0);
    CLASS_MAINSIGNALIN(mask_class, t_xmasker, signal);
    class_addmethod(mask_class, (t_method)xmasker_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(mask_class, (t_method)xmasker_masked, gensym("masked"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_clear, gensym("clear"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_cleanup, gensym("cleanup"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_stereo, gensym("stereo"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_mix, gensym("mix"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_input, gensym("input"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_output, gensym("output"), A_FLOAT, 0);
    class_addmethod(mask_class, (t_method)xmasker_sidechain, gensym("sidechain"), A_FLOAT, 0);
}
