// x.resonance~ — Pure Data wrapper for Mutable Instruments Rings.
// The Rings DSP sources are Copyright (c) Emilie Gillet, MIT licensed.
// Include their original copyright and license notices when distributing.
extern "C" {
#include "m_pd.h"
}

#include <cstring>
#include <xmmintrin.h>

#include <rings/dsp/part.h>
#include <rings/dsp/strummer.h>
#include <rings/dsp/string_synth_part.h>

#include <rings/dsp/string.h>
#include <rings/dsp/dsp.h>
#include <rings/dsp/limiter.h>

#define MAX_STRINGS 16
static t_class *resonance_class;
static const size_t kReverbSamples = 32768;
using namespace rings;

typedef struct _resonance {
    t_object obj;
    t_float x_f;
    t_outlet *out_l;
    t_outlet *out_r;

    rings::Part *part;
    rings::Strummer *strummer;
    uint16_t *reverb_buffer;
    rings::Patch patch;
    rings::PerformanceState performance;

    float input_block[rings::kMaxBlockSize];
    float left_block[rings::kMaxBlockSize];
    float right_block[rings::kMaxBlockSize];
    int input_fill;
    int output_pos;
    int output_remaining;

    float wet;
    float gain;
    int autostrum;
    int pending_strum;
    int ready;
    int sample_rate_ok;

    rings::String *strings;
    int num_notes;
    float notes[MAX_STRINGS];
    float excitation_block[rings::kMaxBlockSize];
    rings::Limiter *limiter;
} t_resonance;

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯
static float resonance_limit(float value, float low, float high) {
    if (value < low) {
        return low;
    }
    if (value > high) {
        return high;
    }
    return value;
}

static void resonance_notes(t_resonance *x, t_symbol *s, int argc, t_atom *argv) {
    if (argc < 1 || argc > MAX_STRINGS) {
        pd_error(x, "[x.ressonance~] expected 1 to %d notes", MAX_STRINGS);
        return;
    }

    for (int i = 0; i < argc; i++) {
        if (argv[i].a_type != A_FLOAT) {
            pd_error(x, "[x.ressonance~] expected MIDI notes");
            return;
        }
    }

    for (int i = 0; i < argc; i++) {
        float note = atom_getfloat(argv + i);
        float frequency = 440.0f * powf(2.0f, (note - 69.0f) / 12.0f);

        x->notes[i] = note;
        x->strings[i].set_frequency(frequency / rings::kSampleRate);
    }

    x->num_notes = argc;
}

static void resonance_note(t_resonance *x, t_floatarg value) {
    x->performance.note = resonance_limit(value, 0.0f, 127.0f);
}

static void resonance_chord(t_resonance *x, t_floatarg value) {
    int chord = static_cast<int>(value);
    if (chord < 0) {
        chord = 0;
    }
    if (chord > 10) {
        chord = 10;
    }
    x->performance.chord = chord;
}

static void resonance_structure(t_resonance *x, t_floatarg value) {
    x->patch.structure = resonance_limit(value, 0.0f, 1.0f);
}

static void resonance_brightness(t_resonance *x, t_floatarg value) {
    x->patch.brightness = resonance_limit(value, 0.0f, 1.0f);
}

static void resonance_damping(t_resonance *x, t_floatarg value) {
    x->patch.damping = resonance_limit(value, 0.0f, 1.0f);
}

static void resonance_position(t_resonance *x, t_floatarg value) {
    x->patch.position = resonance_limit(value, 0.0f, 1.0f);
}

static void resonance_wet(t_resonance *x, t_floatarg value) {
    x->wet = resonance_limit(value, 0.0f, 1.0f);
}

static void resonance_gain(t_resonance *x, t_floatarg value) {
    x->gain = resonance_limit(value, 0.0f, 4.0f);
}

static void resonance_autostrum(t_resonance *x, t_floatarg value) {
    x->autostrum = value != 0.0f;
}

static void resonance_exciter(t_resonance *x, t_floatarg value) {
    x->performance.internal_exciter = value != 0.0f;
}

static void resonance_strum(t_resonance *x) {
    x->pending_strum = 1;
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯

static t_int *resonance_perform(t_int *w) {
    t_resonance *x = reinterpret_cast<t_resonance *>(w[1]);
    t_sample *in = reinterpret_cast<t_sample *>(w[2]);
    t_sample *out_l = reinterpret_cast<t_sample *>(w[3]);
    t_sample *out_r = reinterpret_cast<t_sample *>(w[4]);
    int n = static_cast<int>(w[5]);

    if (!x->ready || !x->sample_rate_ok) {
        for (int i = 0; i < n; ++i) {
            out_l[i] = 0;
            out_r[i] = 0;
        }
        return w + 6;
    }

    for (int i = 0; i < n; ++i) {
        if (x->output_remaining > 0) {
            out_l[i] = x->left_block[x->output_pos];
            out_r[i] = x->right_block[x->output_pos];

            ++x->output_pos;
            --x->output_remaining;
        } else {
            out_l[i] = 0;
            out_r[i] = 0;
        }

        x->input_block[x->input_fill++] = static_cast<float>(in[i]);

        if (x->input_fill == rings::kMaxBlockSize) {
            const size_t size = rings::kMaxBlockSize;

            if (x->num_notes > 0) {
                // Sympathetic strings.
                const float input_gain = 1.0f / sqrtf(2.0f * static_cast<float>(x->num_notes));

                for (size_t j = 0; j < size; ++j) {
                    x->excitation_block[j] = x->input_block[j] * input_gain;
                    x->left_block[j] = 0.0f;
                    x->right_block[j] = 0.0f;
                }

                for (int j = 0; j < x->num_notes; ++j) {
                    rings::String &string = x->strings[j];

                    string.set_damping(x->patch.damping);
                    string.set_brightness(x->patch.brightness);
                    string.set_position(x->patch.position);

                    string.Process(x->excitation_block, x->left_block, x->right_block, size);
                }

                // Normalize and limit the string outputs.
                const float output_gain = 1.0f / sqrtf(static_cast<float>(x->num_notes));

                x->limiter->Process(x->left_block, x->right_block, size, output_gain);

                x->pending_strum = 0;
            } else {
                // Original Rings processing.
                x->performance.strum = false;
                x->performance.internal_strum = x->autostrum != 0;

                if (x->autostrum) {
                    x->strummer->Process(x->input_block, size, &x->performance);
                }

                if (x->pending_strum) {
                    x->performance.strum = true;
                    x->pending_strum = 0;
                }

                x->part->Process(x->performance, x->patch, x->input_block, x->left_block,
                                 x->right_block, size);
            }

            // Dry/wet mixing.
            const float wet = x->wet * x->gain;
            const float dry = 1.0f - x->wet;

            for (size_t j = 0; j < size; ++j) {
                const float direct = x->input_block[j] * dry;
                x->left_block[j] = direct + x->left_block[j] * wet;
                x->right_block[j] = direct + x->right_block[j] * wet;
            }

            x->input_fill = 0;
            x->output_pos = 0;
            x->output_remaining = size;
        }
    }

    return w + 6;
}

// ─────────────────────────────────────
static void resonance_dsp(t_resonance *x, t_signal **sp) {
    x->sample_rate_ok = std::fabs(sp[0]->s_sr - rings::kSampleRate) < 0.5f;
    if (!x->sample_rate_ok) {
        pd_error(x, "[x.resonance~] Rings requires 48000 Hz (current: %.0f Hz)",
                 static_cast<double>(sp[0]->s_sr));
    }
    dsp_add(resonance_perform, 5, x, sp[0]->s_vec, sp[1]->s_vec, sp[2]->s_vec, sp[0]->s_n);
}

// ╭─────────────────────────────────────╮
// │            Instantiation            │
// ╰─────────────────────────────────────╯
static void *resonance_new(t_symbol *, int argc, t_atom *argv) {
    t_resonance *x = reinterpret_cast<t_resonance *>(pd_new(resonance_class));

    x->part = nullptr;
    x->strummer = nullptr;
    x->reverb_buffer = nullptr;
    x->out_l = nullptr;
    x->out_r = nullptr;
    x->ready = 0;
    x->sample_rate_ok = 1;
    x->input_fill = 0;
    x->output_pos = 0;
    x->output_remaining = 0;
    x->autostrum = 0;
    x->pending_strum = 0;
    x->wet = 1.0f;
    x->gain = 1.0f;

    x->patch.structure = 0.5f;
    x->patch.brightness = 0.7f;
    x->patch.damping = 0.7f;
    x->patch.position = 0.5f;

    x->performance.strum = false;
    x->performance.internal_exciter = false;
    x->performance.internal_strum = false;
    x->performance.internal_note = true;
    x->performance.tonic = 0.0f;
    x->performance.note = argc > 0 && argv[0].a_type == A_FLOAT
                              ? resonance_limit(atom_getfloat(argv), 0.0f, 127.0f)
                              : 60.0f;
    x->performance.fm = 0.0f;
    x->performance.chord = 0;

    x->strings = new rings::String[MAX_STRINGS];
    for (int i = 0; i < MAX_STRINGS; i++) {
        x->strings[i].Init(false);
    }

    x->num_notes = 0;

    int polyphony =
        argc > 1 && argv[1].a_type == A_FLOAT ? static_cast<int>(atom_getfloat(argv + 1)) : 1;
    if (polyphony != 1 && polyphony != 2 && polyphony != 4) {
        pd_error(x, "[x.resonance~] polyphony must be 1, 2 or 4; using 1");
        polyphony = 1;
    }

    std::memset(x->input_block, 0, sizeof(x->input_block));
    std::memset(x->left_block, 0, sizeof(x->left_block));
    std::memset(x->right_block, 0, sizeof(x->right_block));

    x->out_l = outlet_new(&x->obj, &s_signal);
    x->out_r = outlet_new(&x->obj, &s_signal);

    x->part = new (std::nothrow) rings::Part;
    x->strummer = new (std::nothrow) rings::Strummer;
    x->reverb_buffer = static_cast<uint16_t *>(getbytes(kReverbSamples * sizeof(uint16_t)));

    if (!x->part || !x->strummer || !x->reverb_buffer) {
        pd_error(x, "[x.resonance~] unable to allocate Rings DSP");
        return x;
    }

    std::memset(x->reverb_buffer, 0, kReverbSamples * sizeof(uint16_t));
    x->part->Init(x->reverb_buffer);
    x->part->set_polyphony(polyphony);
    x->part->set_model(rings::RESONATOR_MODEL_SYMPATHETIC_STRING_QUANTIZED);
    x->strummer->Init(0.01f, rings::kSampleRate / rings::kMaxBlockSize);

    // Force the expensive lazy initialization before the audio callback.
    float zero[rings::kMaxBlockSize] = {};
    float left[rings::kMaxBlockSize] = {};
    float right[rings::kMaxBlockSize] = {};
    x->part->Process(x->performance, x->patch, zero, left, right, rings::kMaxBlockSize);

    x->limiter = new rings::Limiter;
    x->limiter->Init();

    x->ready = 1;
    return x;
}

static void resonance_free(t_resonance *x) {
    delete x->part;
    delete x->strummer;
    if (x->reverb_buffer) {
        freebytes(x->reverb_buffer, kReverbSamples * sizeof(uint16_t));
    }
    if (x->out_l) {
        outlet_free(x->out_l);
    }
    if (x->out_r) {
        outlet_free(x->out_r);
    }

    delete x->limiter;
    delete[] x->strings;
}

// setup_x0x2eressonance_tilde
extern "C" void setup_x0x2eresonance_tilde(void) {
    resonance_class = class_new(
        gensym("x.resonance~"), reinterpret_cast<t_newmethod>(resonance_new),
        reinterpret_cast<t_method>(resonance_free), sizeof(t_resonance), CLASS_DEFAULT, A_GIMME, 0);

    CLASS_MAINSIGNALIN(resonance_class, t_resonance, x_f);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_dsp), gensym("dsp"),
                    A_CANT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_note), gensym("note"),
                    A_FLOAT, 0);
    class_addmethod(resonance_class, (t_method)resonance_chord, gensym("chord"), A_FLOAT, 0);
    class_addmethod(resonance_class, (t_method)resonance_notes, gensym("notes"), A_GIMME, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_structure),
                    gensym("structure"), A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_brightness),
                    gensym("brightness"), A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_damping),
                    gensym("damping"), A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_position),
                    gensym("position"), A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_wet), gensym("wet"),
                    A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_gain), gensym("gain"),
                    A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_autostrum),
                    gensym("autostrum"), A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_exciter),
                    gensym("exciter"), A_FLOAT, 0);
    class_addmethod(resonance_class, reinterpret_cast<t_method>(resonance_strum), gensym("strum"),
                    A_NULL, 0);
}
