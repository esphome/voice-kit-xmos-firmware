/*
 * xsim plugin: watches the microphone clock and one I2S output.
 *
 * Arguments: <tile> <PDM clock port> <tile> <I2S BCLK port> <I2S LRCLK port> <I2S data port>
 *
 * Log lines at the end of the simulation:
 *   PDM clock_changes=<count>
 *   I2S frames=<count> different=<count of frames that are not equal to the frame before>
 */
#include <stdio.h>
#include "xsiplugin.h"

extern "C" {
XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments);
XsiStatus plugin_clock(void *instance);
XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2);
XsiStatus plugin_terminate(void *instance);
}

/* More than two samples in each period of the PDM clock (3.072 MHz) and of BCLK (1.024 MHz). */
static const double PLUGIN_MHZ = 16;

static XsiCallbacks *g_xsi;
static char g_pdm_tile[32], g_pdm_clk[32], g_i2s_tile[32], g_bclk[32], g_lrclk[32], g_data[32];
static unsigned g_pdm_prev, g_bclk_prev, g_lrclk_prev;
static unsigned long g_pdm_changes, g_frames, g_different;
static unsigned g_word, g_frame[2], g_frame_prev[2];

static unsigned sample(const char *tile, const char *port) {
  XsiPortData level = 0;
  g_xsi->sample_port_pins(tile, port, 1, &level);
  return level & 1;
}

XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments) {
  if (sscanf(arguments, "%31s %31s %31s %31s %31s %31s", g_pdm_tile, g_pdm_clk, g_i2s_tile, g_bclk, g_lrclk, g_data) != 6) {
    fprintf(stderr, "AudioMonitor: bad arguments\n");
    return XSI_STATUS_INVALID_ARGS;
  }
  g_xsi = xsi;
  *instance = 0;
  return xsi->set_mhz(PLUGIN_MHZ);
}

XsiStatus plugin_clock(void *instance) {
  unsigned pdm = sample(g_pdm_tile, g_pdm_clk);
  if (pdm != g_pdm_prev) g_pdm_changes++;
  g_pdm_prev = pdm;

  unsigned bclk = sample(g_i2s_tile, g_bclk);
  if (bclk && !g_bclk_prev) {
    /* The last bit of a channel comes one BCLK period after the change of LRCLK. LRCLK is low for the first channel. */
    unsigned lrclk = sample(g_i2s_tile, g_lrclk);
    g_word = (g_word << 1) | sample(g_i2s_tile, g_data);
    if (lrclk != g_lrclk_prev) {
      g_frame[g_lrclk_prev] = g_word;
      g_word = 0;
      if (!lrclk) {
        if (g_frame[0] != g_frame_prev[0] || g_frame[1] != g_frame_prev[1]) g_different++;
        g_frame_prev[0] = g_frame[0];
        g_frame_prev[1] = g_frame[1];
        g_frames++;
      }
    }
    g_lrclk_prev = lrclk;
  }
  g_bclk_prev = bclk;
  return XSI_STATUS_OK;
}

XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2) { return XSI_STATUS_OK; }

XsiStatus plugin_terminate(void *instance) {
  printf("PDM clock_changes=%lu\n", g_pdm_changes);
  printf("I2S frames=%lu different=%lu\n", g_frames, g_different);
  return XSI_STATUS_OK;
}
