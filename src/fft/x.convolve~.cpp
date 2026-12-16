#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fftw3.h>
#include <limits>
#include <m_pd.h>

static t_class *xconv_class;

struct XConvInput {
    double *history;
    fftw_complex *spectra;
};

struct XConvFFT {
    int partitionCount;
    int partition;
    int bins;
    double scale;
    double *time;
    double *overlap;
    fftw_complex *binsBuffer;
    fftw_plan forward;
    fftw_plan inverse;
};

typedef struct _xconv {
    t_object x_obj;
    t_float x_f;
    int partitionSize;
    int filterSize;
    int position;
    XConvInput inputs[2];
    XConvFFT fft;
} t_xconv;

// ─────────────────────────────────────
static size_t xconv_round_power_of_two(size_t size) {
    size_t upper = 1;
    while (upper < size) {
        upper *= 2;
    }
    const size_t lower = upper / 2;
    return size - lower < upper - size ? lower : upper;
}

// ─────────────────────────────────────
static void xconv_free(t_xconv *x) {
    auto &fft = x->fft;
    if (fft.forward) {
        fftw_destroy_plan(fft.forward);
    }
    if (fft.inverse) {
        fftw_destroy_plan(fft.inverse);
    }
    fftw_free(fft.time);
    fftw_free(fft.binsBuffer);
    free(fft.overlap);
    for (auto &input : x->inputs) {
        free(input.history);
        free(input.spectra);
    }
}

// ─────────────────────────────────────
static bool xconv_alloc(t_xconv *x) {
    for (auto &input : x->inputs) {
        input.history = static_cast<double *>(calloc(x->filterSize, sizeof(double)));
        if (!input.history) {
            return false;
        }
    }
    const int partitionSize = x->partitionSize;
    if (partitionSize == 1) {
        return true;
    }

    auto &fft = x->fft;
    const int fftSize = 2 * partitionSize;
    fft.partitionCount = x->filterSize / partitionSize;
    fft.bins = partitionSize + 1;
    fft.scale = 1.0 / fftSize;

    const size_t historyBins = static_cast<size_t>(fft.partitionCount) * fft.bins;
    if (historyBins > std::numeric_limits<size_t>::max() / sizeof(fftw_complex)) {
        return false;
    }
    for (auto &input : x->inputs) {
        input.spectra = static_cast<fftw_complex *>(calloc(historyBins, sizeof(fftw_complex)));
        if (!input.spectra) {
            return false;
        }
    }
    fft.time = fftw_alloc_real(fftSize);
    fft.overlap = static_cast<double *>(calloc(partitionSize, sizeof(double)));
    fft.binsBuffer = fftw_alloc_complex(fft.bins);
    if (!fft.time || !fft.overlap || !fft.binsBuffer) {
        return false;
    }
    fft.forward = fftw_plan_dft_r2c_1d(fftSize, fft.time, fft.binsBuffer, FFTW_ESTIMATE);
    fft.inverse = fftw_plan_dft_c2r_1d(fftSize, fft.binsBuffer, fft.time, FFTW_ESTIMATE);
    std::fill_n(fft.time, fftSize, 0.0);
    return fft.forward && fft.inverse;
}

// ─────────────────────────────────────
static void xconv_finish_partition(t_xconv *x) {
    auto &fft = x->fft;
    const int partitionSize = x->partitionSize;
    const int sampleOffset = fft.partition * partitionSize;
    const size_t binOffset = static_cast<size_t>(fft.partition) * fft.bins;
    const size_t spectrumBytes = fft.bins * sizeof(fftw_complex);

    // Preserve the previous inverse transform's tail before reusing the buffer.
    std::copy_n(fft.time + partitionSize, partitionSize, fft.overlap);
    for (auto &input : x->inputs) {
        std::copy_n(input.history + sampleOffset, partitionSize, fft.time);
        std::fill_n(fft.time + partitionSize, partitionSize, 0.0);
        fftw_execute(fft.forward);
        memcpy(input.spectra + binOffset, fft.binsBuffer, spectrumBytes);
    }

    if (++fft.partition == fft.partitionCount) {
        fft.partition = 0;
    }
    memset(fft.binsBuffer, 0, spectrumBytes);
    // Pair the first history in time order with the second in reverse slot order.
    int first = fft.partition;
    for (int second = fft.partitionCount - 1; second >= 0; --second) {
        const auto *a = x->inputs[0].spectra + static_cast<size_t>(first) * fft.bins;
        const auto *b = x->inputs[1].spectra + static_cast<size_t>(second) * fft.bins;
        for (int k = 0; k < fft.bins; ++k) {
            fft.binsBuffer[k][0] += a[k][0] * b[k][0] - a[k][1] * b[k][1];
            fft.binsBuffer[k][1] += a[k][0] * b[k][1] + a[k][1] * b[k][0];
        }
        if (++first == fft.partitionCount) {
            first = 0;
        }
    }
    fftw_execute(fft.inverse);
}

// ─────────────────────────────────────
static t_int *xconv_perform(t_int *w) {
    auto *x = reinterpret_cast<t_xconv *>(w[1]);
    const auto *input1 = reinterpret_cast<const t_sample *>(w[2]);
    const auto *input2 = reinterpret_cast<const t_sample *>(w[3]);
    const auto *update1 = reinterpret_cast<const t_sample *>(w[4]);
    const auto *update2 = reinterpret_cast<const t_sample *>(w[5]);
    auto *out = reinterpret_cast<t_sample *>(w[6]);
    const int n = static_cast<int>(w[7]);
    auto *history1 = x->inputs[0].history;
    auto *history2 = x->inputs[1].history;

    if (x->partitionSize == 1) {
        for (int i = 0; i < n; ++i) {
            if (update1[i] > 0) {
                history1[x->position] = input1[i];
            }
            if (update2[i] > 0) {
                history2[x->position] = input2[i];
            }
            if (++x->position == x->filterSize) {
                x->position = 0;
            }

            // Start at the oldest sample in the first history and traverse the second backwards.
            double sum = 0;
            int tap = x->filterSize - 1;
            for (int index = x->position; index < x->filterSize; ++index) {
                sum += history1[index] * history2[tap--];
            }
            for (int index = 0; index < x->position; ++index) {
                sum += history1[index] * history2[tap--];
            }
            out[i] = static_cast<t_sample>(sum);
        }
    } else {
        auto &fft = x->fft;
        for (int i = 0; i < n; ++i) {
            const int index = fft.partition * x->partitionSize + x->position;
            if (update1[i] > 0) {
                history1[index] = input1[i];
            }
            if (update2[i] > 0) {
                history2[index] = input2[i];
            }
            out[i] = static_cast<t_sample>((fft.time[x->position] + fft.overlap[x->position]) *
                                           fft.scale);
            if (++x->position == x->partitionSize) {
                xconv_finish_partition(x);
                x->position = 0;
            }
        }
    }
    return w + 8;
}

// ─────────────────────────────────────
static void xconv_dsp(t_xconv *x, t_signal **sp) {
    dsp_add(xconv_perform, 7, x, sp[0]->s_vec, sp[1]->s_vec, sp[2]->s_vec, sp[3]->s_vec,
            sp[4]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────
static void *xconv_new(t_symbol *, int argc, t_atom *argv) {
    size_t sizes[] = {64, 1024};
    if (argc > 2) {
        pd_error(nullptr, "[x.convolve~] expected a partition size and an optional filter size");
        return nullptr;
    }
    for (int i = 0; i < argc; ++i) {
        const double size = atom_getfloat(argv + i);
        if (!(size >= 1 && size <= INT_MAX)) {
            pd_error(nullptr, "[x.convolve~] sizes must be between 1 and %d samples", INT_MAX);
            return nullptr;
        }
        sizes[i] = static_cast<size_t>(size);
    }
    size_t partitionSize = sizes[0];
    size_t filterSize = sizes[1];
    if (partitionSize > filterSize) {
        std::swap(partitionSize, filterSize);
    }
    if (partitionSize > 1) {
        partitionSize = xconv_round_power_of_two(partitionSize);
        filterSize = xconv_round_power_of_two(filterSize);
    }
    if (partitionSize > INT_MAX / 2 || filterSize > INT_MAX) {
        pd_error(nullptr, "[x.convolve~] partition or filter size is too large after rounding");
        return nullptr;
    }

    auto *x = reinterpret_cast<t_xconv *>(pd_new(xconv_class));
    x->x_f = 0;
    x->partitionSize = static_cast<int>(partitionSize);
    x->filterSize = static_cast<int>(filterSize);
    x->position = 0;
    x->inputs[0] = {};
    x->inputs[1] = {};
    x->fft = {};
    if (!xconv_alloc(x)) {
        pd_error(x, "[x.convolve~] could not initialize convolution buffers");
        pd_free(&x->x_obj.ob_pd);
        return nullptr;
    }

    signalinlet_new(&x->x_obj, 0);
    signalinlet_new(&x->x_obj, 1);
    signalinlet_new(&x->x_obj, 1);
    outlet_new(&x->x_obj, &s_signal);
    return x;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2econvolve_tilde(void) {
    xconv_class = class_new(gensym("x.convolve~"), (t_newmethod)xconv_new, (t_method)xconv_free,
                            sizeof(t_xconv), CLASS_DEFAULT, A_GIMME, 0);

    CLASS_MAINSIGNALIN(xconv_class, t_xconv, x_f);
    class_addmethod(xconv_class, (t_method)xconv_dsp, gensym("dsp"), A_CANT, 0);
}
