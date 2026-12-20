/* Two microphone canceller with deferred coefficients, after "Hotword Cleaner" (Huang et al.,
 * ICASSP 2019).
 *
 * In each frequency band a filter predicts microphone 0 from microphone 1. It adapts all the
 * time, also on speech. The output is microphone 0 minus the prediction, with the coefficients
 * of 0.8 to 1.2 seconds ago: they hold the sound of the room (TV, music) from before a short
 * utterance, so a wake word stays and the room sound goes.
 *
 * The output is 3 frames (45 ms) later than the input. */

#ifndef MIC_CLEANER_H_
#define MIC_CLEANER_H_

#include <stdint.h>
#include "xmath/xmath.h"

#define MIC_CLEANER_FRAME   (240)
/* Two frames for each step, a window of two steps, zeros up to the FFT length */
#define MIC_CLEANER_HOP     (2 * MIC_CLEANER_FRAME)
#define MIC_CLEANER_WINDOW  (2 * MIC_CLEANER_HOP)
#define MIC_CLEANER_FFT     (1024)
#define MIC_CLEANER_BINS    (MIC_CLEANER_FFT / 2)
/* Steps of microphone 1 that predict a band of microphone 0 */
#define MIC_CLEANER_TAPS    (3)
/* Bands that get new coefficients in a step. All bands take 13 steps (0.39 s). */
#define MIC_CLEANER_SOLVES  (40)

typedef struct {
    /* The last window of each microphone, 1.0 = full scale */
    float mic[2][MIC_CLEANER_WINDOW];
    /* Spectra of microphone 1. past[(newest + i) % TAPS] is i steps old. */
    complex_float_t __attribute__((aligned(8))) past[MIC_CLEANER_TAPS][MIC_CLEANER_BINS];
    /* Statistics with exponential memory. x[i] is the band of microphone 1, i steps old; d is
     * the band of microphone 0.
     * corr_diag[i] = sum |x[i]|^2; corr_off = sum x[0] conj(x[1]), x[0] conj(x[2]), x[1] conj(x[2]);
     * cross[i] = sum x[i] conj(d) */
    float corr_diag[MIC_CLEANER_BINS][MIC_CLEANER_TAPS];
    complex_float_t corr_off[MIC_CLEANER_BINS][3];
    complex_float_t cross[MIC_CLEANER_BINS][MIC_CLEANER_TAPS];
    /* coef[0] is in use. coef[2] is the newest. A band moves one place at each solve of it, so
     * the coefficients in use are 26 to 39 steps old. */
    complex_float_t coef[3][MIC_CLEANER_BINS][MIC_CLEANER_TAPS];
    float __attribute__((aligned(8))) work[MIC_CLEANER_FFT];
    /* Second half of the last output window */
    float tail[MIC_CLEANER_HOP];
    int32_t out[MIC_CLEANER_HOP];
    float forget;
    float floor;
    unsigned newest;
    unsigned next_solve;
    unsigned frames;
} mic_cleaner_state_t;

void mic_cleaner_init(mic_cleaner_state_t *state);

/* One frame of both microphones in, one frame out. output may be mic0. */
void mic_cleaner_process(mic_cleaner_state_t *state,
                         const int32_t mic0[MIC_CLEANER_FRAME],
                         const int32_t mic1[MIC_CLEANER_FRAME],
                         int32_t output[MIC_CLEANER_FRAME]);

#endif /* MIC_CLEANER_H_ */
