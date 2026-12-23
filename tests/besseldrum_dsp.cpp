// Standalone Linux test. Build with c++ -std=c++17 -O2 -ffunction-sections
// -fdata-sections tests/besseldrum_dsp.cpp -Wl,--gc-sections -o /tmp/besseldrum_dsp
#include "../src/instruments/x.bessel-drum~.cpp"
#include <cassert>
#include <cstdlib>

static t_besseldrum_tilde storage;
static int allocations;
static int fail_after = -1;
static int errors;
t_symbol s_signal;

// ─────────────────────────────────────
extern "C" void *getbytes(size_t bytes) {
    if (fail_after == allocations) {
        return nullptr;
    }
    ++allocations;
    return std::calloc(1, bytes);
}

// ─────────────────────────────────────
extern "C" void freebytes(void *ptr, size_t) {
    --allocations;
    std::free(ptr);
}

// ─────────────────────────────────────
extern "C" t_pd *pd_new(t_class *) {
    storage = {};
    return &storage.x_obj.ob_pd;
}

// ─────────────────────────────────────
extern "C" void pd_free(t_pd *) {
    besseldrum_free(&storage);
}

// ─────────────────────────────────────
extern "C" t_float atom_getfloat(const t_atom *a) {
    return a->a_w.w_float;
}

// ─────────────────────────────────────
extern "C" t_float sys_getsr() {
    return 48000;
}

// ─────────────────────────────────────
extern "C" t_symbol *gensym(const char *) {
    return nullptr;
}

// ─────────────────────────────────────
extern "C" t_outlet *outlet_new(t_object *, t_symbol *) {
    return nullptr;
}

// ─────────────────────────────────────
extern "C" void outlet_free(t_outlet *) {
}

// ─────────────────────────────────────
extern "C" void pd_error(const void *, const char *, ...) {
    ++errors;
}

// ─────────────────────────────────────
static bool render(t_besseldrum_tilde *x) {
    t_sample out[64];
    t_int w[] = {0, reinterpret_cast<t_int>(x), reinterpret_cast<t_int>(out), 64};
    assert(besseldrum_perform(w) == w + 4);
    bool audible = false;
    for (t_sample sample : out) {
        assert(std::isfinite(sample));
        audible |= sample != 0;
    }
    return audible;
}

// ─────────────────────────────────────
int main() {
    t_besseldrum_tilde *x = &storage;
    assert(besseldrum_new(nullptr, 0, nullptr) == x);
    assert(x->capacity == 128 && x->num_modes == 32);
    besseldrum_bang(x);
    assert(render(x));
    besseldrum_modes(x, 256);
    assert(x->num_modes == 128 && !render(x));
    besseldrum_free(x);
    assert(!allocations);

    t_atom args[3];
    SETFLOAT(args, 110);
    SETFLOAT(args + 1, 200.9);
    SETFLOAT(args + 2, 256);
    assert(besseldrum_new(nullptr, 3, args) == x);
    assert(x->num_modes == 200 && x->capacity == 256);
    assert(std::abs(x->modes[0].frequency - 110) < 1e-8);
    assert(std::abs(x->modes[0].alpha - 2.4048255577) < 1e-9);
    assert(x->modes[3].m == 0 && x->modes[3].n == 2);
    for (int i = 1; i < x->capacity; ++i) {
        const Mode &mode = x->modes[i];
        assert(mode.alpha > x->modes[i - 1].alpha);
        assert(std::abs(bessel_j(mode.m, mode.alpha)) < 1e-10);
    }
    besseldrum_modes(x, 0);
    assert(x->num_modes == 1);
    besseldrum_modes(x, 300);
    assert(x->num_modes == 256 && allocations == 1);
    besseldrum_bang(x);
    assert(render(x));
    besseldrum_clear(x);
    besseldrum_gain(x, std::numeric_limits<t_sample>::max());
    besseldrum_float(x, 1e20);
    assert(!render(x) && errors == 1);
    besseldrum_free(x);
    assert(!allocations);

    for (fail_after = 0; fail_after < 2; ++fail_after) {
        assert(!besseldrum_new(nullptr, 3, args));
        assert(!allocations);
    }
    assert(errors == 3);
}
