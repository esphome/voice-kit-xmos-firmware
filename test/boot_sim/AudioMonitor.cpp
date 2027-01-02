/*
 * xsim plugin: watches the microphone clock and the two I2S outputs.
 *
 * Arguments: <tile> <PDM clock port>, then for each I2S output: <tile> <BCLK port> <LRCLK port> <data port>
 *
 * Log lines at the end of the simulation:
 *   PDM clock_changes=<count>
 *   I2S<number> frames=<count> different=<count of frames that are not equal to the frame before>
 */
#include <stdio.h>
#include "xsiplugin.h"

extern "C" {
XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments);
XsiStatus plugin_clock(void *instance);
XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2);
XsiStatus plugin_terminate(void *instance);
}

/* More than two samples in each period of the PDM clock and of the fastest BCLK (3.072 MHz). */
static const double PLUGIN_MHZ = 16;

struct I2sOutput {
  char tile[32], bclk[32], lrclk[32], data[32];
  unsigned bclk_prev, lrclk_prev;
  unsigned long frames, different;
  unsigned word, frame[2], frame_prev[2];
};

static XsiCallbacks *g_xsi;
static char g_pdm_tile[32], g_pdm_clk[32];
static unsigned g_pdm_prev;
static unsigned long g_pdm_changes;
static I2sOutput g_i2s[2];

static unsigned sample(const char *tile, const char *port) {
  XsiPortData level = 0;
  g_xsi->sample_port_pins(tile, port, 1, &level);
  return level & 1;
}

static void watch(I2sOutput &i2s) {
  unsigned bclk = sample(i2s.tile, i2s.bclk);
  if (bclk && !i2s.bclk_prev) {
    /* The last bit of a channel comes one BCLK period after the change of LRCLK. LRCLK is low for the first channel. */
    unsigned lrclk = sample(i2s.tile, i2s.lrclk);
    i2s.word = (i2s.word << 1) | sample(i2s.tile, i2s.data);
    if (lrclk != i2s.lrclk_prev) {
      i2s.frame[i2s.lrclk_prev] = i2s.word;
      i2s.word = 0;
      if (!lrclk) {
        if (i2s.frame[0] != i2s.frame_prev[0] || i2s.frame[1] != i2s.frame_prev[1]) i2s.different++;
        i2s.frame_prev[0] = i2s.frame[0];
        i2s.frame_prev[1] = i2s.frame[1];
        i2s.frames++;
      }
    }
    i2s.lrclk_prev = lrclk;
  }
  i2s.bclk_prev = bclk;
}

XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments) {
  I2sOutput &a = g_i2s[0], &b = g_i2s[1];
  if (sscanf(arguments, "%31s %31s %31s %31s %31s %31s %31s %31s %31s %31s", g_pdm_tile, g_pdm_clk,
             a.tile, a.bclk, a.lrclk, a.data, b.tile, b.bclk, b.lrclk, b.data) != 10) {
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

  for (I2sOutput &i2s : g_i2s) watch(i2s);
  return XSI_STATUS_OK;
}

XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2) { return XSI_STATUS_OK; }

XsiStatus plugin_terminate(void *instance) {
  printf("PDM clock_changes=%lu\n", g_pdm_changes);
  for (int i = 0; i < 2; i++) printf("I2S%d frames=%lu different=%lu\n", i + 1, g_i2s[i].frames, g_i2s[i].different);
  return XSI_STATUS_OK;
}
