#include <math.h>
#include <string.h>

#include "mic_cleaner.h"

/* Only tile 1 runs it. A build for the host has no tile. */
#if !defined(THIS_XCORE_TILE) || (THIS_XCORE_TILE == 1)

#define SAMPLE_RATE         (16000.0f)
/* Time constant of the statistics */
#define MEMORY_S            (0.5f)
/* Level of white noise, in dB relative to full scale, below which the room sound stays */
#define FLOOR_DB            (-90.0f)
/* Diagonal loading relative to the mean power of the taps */
#define LOADING             (1e-3f)
#define PI                  (3.14159265358979f)

/* Square root of a Hann window: applied before the FFT and after the inverse FFT, the
 * windows of two steps add up to 1. window_half[n] = sin(pi n / WINDOW), n = 0..HOP. */
static float window_half[MIC_CLEANER_HOP + 1];
static int window_ready;

static inline float window(unsigned n)
{
    return n <= MIC_CLEANER_HOP ? window_half[n] : window_half[MIC_CLEANER_WINDOW - n];
}

void mic_cleaner_init(mic_cleaner_state_t *state)
{
    if (!window_ready) {
        for (unsigned n = 0; n <= MIC_CLEANER_HOP; n++) {
            window_half[n] = sinf(PI * (float)n / (float)MIC_CLEANER_WINDOW);
        }
        window_ready = 1;
    }
    memset(state, 0, sizeof(*state));
    state->next_solve = 1;
    state->forget = expf(-(float)MIC_CLEANER_HOP / (MEMORY_S * SAMPLE_RATE));
    /* What the statistics of a band hold for white noise at the floor level */
    state->floor = powf(10.0f, FLOOR_DB / 10.0f) * (MIC_CLEANER_WINDOW / 2) / (1.0f - state->forget);
}

/* Solve (R + load I) w = p for one band. R is Hermitian and positive, so L D L^H works
 * without a pivot. */
static void solve_band(mic_cleaner_state_t *state, unsigned k)
{
    const float *diag = state->corr_diag[k];
    const complex_float_t *off = state->corr_off[k];
    const complex_float_t *p = state->cross[k];
    const float load = LOADING * (diag[0] + diag[1] + diag[2]) / MIC_CLEANER_TAPS + state->floor;

    /* Lower triangle: a10 = conj(r01), a20 = conj(r02), a21 = conj(r12) */
    const float d0 = diag[0] + load;
    const float l10_re = off[0].re / d0, l10_im = -off[0].im / d0;
    const float l20_re = off[1].re / d0, l20_im = -off[1].im / d0;
    const float d1 = diag[1] + load - (l10_re * l10_re + l10_im * l10_im) * d0;
    /* a21 - l20 conj(l10) d0 */
    const float t_re = off[2].re - (l20_re * l10_re + l20_im * l10_im) * d0;
    const float t_im = -off[2].im - (l20_im * l10_re - l20_re * l10_im) * d0;
    const float l21_re = t_re / d1, l21_im = t_im / d1;
    const float d2 = diag[2] + load - (l20_re * l20_re + l20_im * l20_im) * d0
                     - (l21_re * l21_re + l21_im * l21_im) * d1;

    /* L y = p */
    const float y0_re = p[0].re, y0_im = p[0].im;
    const float y1_re = p[1].re - (l10_re * y0_re - l10_im * y0_im);
    const float y1_im = p[1].im - (l10_re * y0_im + l10_im * y0_re);
    const float y2_re = p[2].re - (l20_re * y0_re - l20_im * y0_im) - (l21_re * y1_re - l21_im * y1_im);
    const float y2_im = p[2].im - (l20_re * y0_im + l20_im * y0_re) - (l21_re * y1_im + l21_im * y1_re);

    /* D z = y, L^H w = z */
    const float w2_re = y2_re / d2, w2_im = y2_im / d2;
    const float z1_re = y1_re / d1, z1_im = y1_im / d1;
    const float w1_re = z1_re - (l21_re * w2_re + l21_im * w2_im);
    const float w1_im = z1_im - (l21_re * w2_im - l21_im * w2_re);
    const float z0_re = y0_re / d0, z0_im = y0_im / d0;
    const float w0_re = z0_re - (l10_re * w1_re + l10_im * w1_im) - (l20_re * w2_re + l20_im * w2_im);
    const float w0_im = z0_im - (l10_re * w1_im - l10_im * w1_re) - (l20_re * w2_im - l20_im * w2_re);

    for (unsigned set = 0; set + 1 < MIC_CLEANER_SETS; set++) {
        memcpy(state->coef[set][k], state->coef[set + 1][k], sizeof(state->coef[set][k]));
    }
    complex_float_t *newest = state->coef[MIC_CLEANER_SETS - 1][k];
    newest[0].re = w0_re; newest[0].im = w0_im;
    newest[1].re = w1_re; newest[1].im = w1_im;
    newest[2].re = w2_re; newest[2].im = w2_im;
}

static void release(mic_cleaner_state_t *state)
{
    state->hold = 0;
    for (unsigned set = 1; set < MIC_CLEANER_SETS; set++) {
        memcpy(state->coef[set], state->coef[0], sizeof(state->coef[0]));
    }
    memset(state->corr_diag, 0, sizeof(state->corr_diag));
    memset(state->corr_off, 0, sizeof(state->corr_off));
    memset(state->cross, 0, sizeof(state->cross));
}

void mic_cleaner_hold(mic_cleaner_state_t *state, unsigned hold)
{
    if (hold) {
        state->hold = MIC_CLEANER_HOLD_STEPS;
    } else if (state->hold) {
        release(state);
    }
}

static void step(mic_cleaner_state_t *state)
{
    const float forget = state->forget;
    const unsigned hold = state->hold;

    state->newest = (state->newest + MIC_CLEANER_TAPS - 1) % MIC_CLEANER_TAPS;
    float *x_time = (float *)state->past[state->newest];
    for (unsigned n = 0; n < MIC_CLEANER_WINDOW; n++) {
        const float w = window(n);
        state->work[n] = state->mic[0][n] * w;
        x_time[n] = state->mic[1][n] * w;
    }
    memset(&state->work[MIC_CLEANER_WINDOW], 0, (MIC_CLEANER_FFT - MIC_CLEANER_WINDOW) * sizeof(float));
    memset(&x_time[MIC_CLEANER_WINDOW], 0, (MIC_CLEANER_FFT - MIC_CLEANER_WINDOW) * sizeof(float));
    complex_float_t *d = fft_f32_forward(state->work, MIC_CLEANER_FFT);
    fft_f32_forward(x_time, MIC_CLEANER_FFT);

    const complex_float_t *x0 = state->past[state->newest];
    const complex_float_t *x1 = state->past[(state->newest + 1) % MIC_CLEANER_TAPS];
    const complex_float_t *x2 = state->past[(state->newest + 2) % MIC_CLEANER_TAPS];

    /* Band 0 holds the DC and the Nyquist band of the real FFT: no speech there */
    d[0].re = 0.0f;
    d[0].im = 0.0f;
    for (unsigned k = 1; k < MIC_CLEANER_BINS; k++) {
        const complex_float_t a = x0[k], b = x1[k], c = x2[k], y = d[k];
        const complex_float_t *w = state->coef[hold ? 0 : 1][k];

        /* d - sum conj(w[i]) x[i], with coefficients that do not know this step */
        d[k].re = y.re - (w[0].re * a.re + w[0].im * a.im) - (w[1].re * b.re + w[1].im * b.im)
                  - (w[2].re * c.re + w[2].im * c.im);
        d[k].im = y.im - (w[0].re * a.im - w[0].im * a.re) - (w[1].re * b.im - w[1].im * b.re)
                  - (w[2].re * c.im - w[2].im * c.re);

        if (hold) {
            continue;
        }
        float *diag = state->corr_diag[k];
        diag[0] = forget * diag[0] + a.re * a.re + a.im * a.im;
        diag[1] = forget * diag[1] + b.re * b.re + b.im * b.im;
        diag[2] = forget * diag[2] + c.re * c.re + c.im * c.im;
        complex_float_t *off = state->corr_off[k];
        off[0].re = forget * off[0].re + a.re * b.re + a.im * b.im;
        off[0].im = forget * off[0].im + a.im * b.re - a.re * b.im;
        off[1].re = forget * off[1].re + a.re * c.re + a.im * c.im;
        off[1].im = forget * off[1].im + a.im * c.re - a.re * c.im;
        off[2].re = forget * off[2].re + b.re * c.re + b.im * c.im;
        off[2].im = forget * off[2].im + b.im * c.re - b.re * c.im;
        complex_float_t *p = state->cross[k];
        p[0].re = forget * p[0].re + a.re * y.re + a.im * y.im;
        p[0].im = forget * p[0].im + a.im * y.re - a.re * y.im;
        p[1].re = forget * p[1].re + b.re * y.re + b.im * y.im;
        p[1].im = forget * p[1].im + b.im * y.re - b.re * y.im;
        p[2].re = forget * p[2].re + c.re * y.re + c.im * y.im;
        p[2].im = forget * p[2].im + c.im * y.re - c.re * y.im;
    }

    if (hold) {
        if (hold == 1) {
            release(state);
        } else {
            state->hold = hold - 1;
        }
    } else {
        for (unsigned n = 0; n < MIC_CLEANER_SOLVES; n++) {
            solve_band(state, state->next_solve);
            if (++state->next_solve == MIC_CLEANER_BINS) {
                state->next_solve = 1;
            }
        }
    }

    const float *y_time = fft_f32_inverse(d, MIC_CLEANER_FFT);
    for (unsigned n = 0; n < MIC_CLEANER_HOP; n++) {
        float v = (state->tail[n] + y_time[n] * window(n)) * 2147483648.0f;
        if (v > 2147483520.0f) v = 2147483520.0f;
        if (v < -2147483648.0f) v = -2147483648.0f;
        state->out[n] = (int32_t)v;
        state->tail[n] = y_time[MIC_CLEANER_HOP + n] * window(MIC_CLEANER_HOP + n);
    }
}

void mic_cleaner_process(mic_cleaner_state_t *state,
                         const int32_t mic0[MIC_CLEANER_FRAME],
                         const int32_t mic1[MIC_CLEANER_FRAME],
                         int32_t output[MIC_CLEANER_FRAME])
{
    const int32_t *in[2] = {mic0, mic1};
    for (unsigned ch = 0; ch < 2; ch++) {
        memmove(state->mic[ch], &state->mic[ch][MIC_CLEANER_FRAME],
                (MIC_CLEANER_WINDOW - MIC_CLEANER_FRAME) * sizeof(float));
        float *fresh = &state->mic[ch][MIC_CLEANER_WINDOW - MIC_CLEANER_FRAME];
        for (unsigned n = 0; n < MIC_CLEANER_FRAME; n++) {
            fresh[n] = (float)in[ch][n] * (1.0f / 2147483648.0f);
        }
    }
    /* A step at each second frame gives two frames of output */
    if (state->frames++ & 1) {
        step(state);
        memcpy(output, state->out, MIC_CLEANER_FRAME * sizeof(int32_t));
    } else {
        memcpy(output, &state->out[MIC_CLEANER_FRAME], MIC_CLEANER_FRAME * sizeof(int32_t));
    }
}

#endif
