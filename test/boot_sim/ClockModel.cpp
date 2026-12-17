/*
 * xsim plugin: the master clock of the board.
 *
 * On the board, the application PLL of the chip makes the 24.576 MHz master
 * clock on a pin of tile 1, and a trace connects that pin to a pin of tile 0.
 * xsim does not model the PLL output, and the firmware waits for this clock.
 * This plugin drives the clock on the given pins.
 *
 * Arguments: <tile> <port> <tile> <port>
 */
#include <stdio.h>
#include "xsiplugin.h"

extern "C" {
XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments);
XsiStatus plugin_clock(void *instance);
XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2);
XsiStatus plugin_terminate(void *instance);
}

static XsiCallbacks *g_xsi;
static char g_tile[2][32], g_port[2][32];
static unsigned g_level;

XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments) {
  if (sscanf(arguments, "%31s %31s %31s %31s", g_tile[0], g_port[0], g_tile[1], g_port[1]) != 4) {
    fprintf(stderr, "ClockModel: bad arguments\n");
    return XSI_STATUS_INVALID_ARGS;
  }
  g_xsi = xsi;
  *instance = 0;
  /* One call of plugin_clock for each half period. */
  return xsi->set_mhz(2 * 24.576);
}

XsiStatus plugin_clock(void *instance) {
  g_level ^= 1;
  for (int i = 0; i < 2; i++) g_xsi->drive_port_pins(g_tile[i], g_port[i], 1, g_level);
  return XSI_STATUS_OK;
}

XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2) { return XSI_STATUS_OK; }
XsiStatus plugin_terminate(void *instance) { return XSI_STATUS_OK; }
