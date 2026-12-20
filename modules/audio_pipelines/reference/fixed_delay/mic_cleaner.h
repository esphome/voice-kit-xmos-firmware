/* Two microphone canceller with deferred coefficients, after "Hotword Cleaner" (Huang et al.,
 * ICASSP 2019).
 *
 * In each frequency band a filter predicts microphone 0 from microphone 1. It adapts all the
 * time, also on speech. The output is microphone 0 minus the prediction, with the coefficients
 * of 0.8 to 1.2 seconds ago: they hold the sound of the room (TV, music) from before a short
 * utterance, so a wake word stays and the room sound goes.
 *
 * A long utterance, such as a command after the wake word, would go as the room sound does.
 * So the host holds the canceller from the wake word to the end of the command (see
 * mic_cleaner_hold()).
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
/* Sets of coefficients of different age: one that waits, one in use, one for a hold */
#define MIC_CLEANER_SETS    (4)
/* Longest hold in steps (20 s). A hold ends by itself, for a host that sends no release. */
#define MIC_CLEANER_HOLD_STEPS (667)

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
    /* coef[3] is the newest. A band moves one place at each solve of it. coef[1] is in use: it
     * is 26 to 39 steps old. In a hold coef[0] is in use: it is 39 to 52 steps old (1.2 to 1.6 s),
     * so it is from before a wake word that the host found. */
    complex_float_t coef[MIC_CLEANER_SETS][MIC_CLEANER_BINS][MIC_CLEANER_TAPS];
    float __attribute__((aligned(8))) work[MIC_CLEANER_FFT];
    /* Second half of the last output window */
    float tail[MIC_CLEANER_HOP];
    int32_t out[MIC_CLEANER_HOP];
    float forget;
    float floor;
    unsigned newest;
    unsigned next_solve;
    unsigned frames;
    /* Steps that are left of a hold. 0: no hold. */
    unsigned hold;
} mic_cleaner_state_t;

void mic_cleaner_init(mic_cleaner_state_t *state);

/* hold != 0: start a hold, or start the time limit of a hold again. In a hold the canceller does
 * not learn, and it uses the oldest coefficients that it has. The host starts a hold when it
 * finds a wake word: these coefficients are from before the wake word, and the speech that
 * follows does not change them.
 * hold == 0: release. The canceller forgets what it learned before the hold, because that has the
 * wake word in it. It uses the coefficients of the hold until it has new ones. */
void mic_cleaner_hold(mic_cleaner_state_t *state, unsigned hold);

/* One frame of both microphones in, one frame out. output may be mic0. */
void mic_cleaner_process(mic_cleaner_state_t *state,
                         const int32_t mic0[MIC_CLEANER_FRAME],
                         const int32_t mic1[MIC_CLEANER_FRAME],
                         int32_t output[MIC_CLEANER_FRAME]);

#endif /* MIC_CLEANER_H_ */
