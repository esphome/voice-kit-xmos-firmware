/*
 * xsim plugin: model of the QSPI flash of the board (ZB25VQ32D).
 *
 * It answers the read commands that the boot ROM, the loader and the firmware
 * send, and it logs each command. It does not change its content or its
 * status registers: it logs a write, erase or program command and ignores it.
 * The quad enable bit is always on, and the flash is never busy.
 *
 * Arguments: <tile> <cs port> <clk port> <sio port> <flash image file>
 *
 * Log line, one for each command (CS low to CS high):
 *   FLASH <time in us> cmd=<command> in=<bytes after the command> out=<count of bytes sent>
 * The line shows no more than the first 7 bytes after the command.
 */

#include <stdio.h>
#include <vector>
#include "xsiplugin.h"

extern "C" {
XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments);
XsiStatus plugin_clock(void *instance);
XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2);
XsiStatus plugin_terminate(void *instance);
}

/* The system clock of the chip. The fastest flash clock is 50 MHz. */
static const double PLUGIN_MHZ = 600;

static const unsigned char JEDEC_ID[3] = {0x5E, 0x40, 0x16};
static const unsigned char STATUS_1 = 0x00;
static const unsigned char STATUS_2 = 0x02; /* quad enable */

/* The firmware reads the quad enable method and the size from this table. */
static const unsigned char SFDP[] = {
    /* 00 */ 0x53, 0x46, 0x44, 0x50, 0x08, 0x01, 0x01, 0xFF,
    /* 08 */ 0x00, 0x07, 0x01, 0x10, 0x30, 0x00, 0x00, 0xFF,
    /* 10 */ 0x5E, 0x00, 0x01, 0x03, 0x70, 0x00, 0x00, 0xFF,
    /* 18 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    /* 20 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    /* 28 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    /* 30 */ 0xE5, 0x20, 0xF9, 0xFF, 0xFF, 0xFF, 0xFF, 0x01,
    /* 38 */ 0x44, 0xEB, 0x08, 0x6B, 0x08, 0x3B, 0x80, 0xBB,
    /* 40 */ 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    /* 48 */ 0xFF, 0xFF, 0x44, 0xEB, 0x0C, 0x20, 0x0F, 0x52,
    /* 50 */ 0x10, 0xD8, 0x00, 0xFF, 0x11, 0x3A, 0xA5, 0xFE,
    /* 58 */ 0x82, 0x67, 0x14, 0xC2, 0xEC, 0x63, 0x16, 0x33,
    /* 60 */ 0x7A, 0x75, 0x7A, 0x75, 0xF7, 0xA2, 0xD5, 0x5C,
    /* 68 */ 0x19, 0xF6, 0xDD, 0xFF, 0xE8, 0x30, 0xC0, 0x80,
};

static XsiCallbacks *g_xsi;
static char g_tile[32], g_cs[32], g_clk[32], g_sio[32];
static std::vector<unsigned char> g_image;

static unsigned long long g_tick;
static unsigned g_cs_prev = 1, g_clk_prev = 0;

/* State of one command. */
static unsigned long long g_t_start;
static std::vector<unsigned char> g_in; /* bytes from the host, command first */
static unsigned g_out_count;
static unsigned g_shift, g_nbits;
static bool g_quad_in, g_quad_out, g_single_out;
static unsigned g_addr, g_out_byte, g_out_bits_left;
static unsigned g_dummy_clocks;
static unsigned g_drive_mask, g_drive_val;

static unsigned char next_out_byte() {
  unsigned char v = 0xFF;
  switch (g_in[0]) {
    case 0x9F: v = JEDEC_ID[g_out_count % 3]; break;
    case 0x05: v = STATUS_1; break;
    case 0x35: v = STATUS_2; break;
    case 0x5A: v = g_addr < sizeof(SFDP) ? SFDP[g_addr] : 0xFF; g_addr++; break;
    case 0x0B: case 0xEB: v = g_addr < g_image.size() ? g_image[g_addr] : 0xFF; g_addr++; break;
  }
  g_out_count++;
  return v;
}

static void byte_received() {
  size_t n = g_in.size();
  switch (g_in[0]) {
    case 0x9F: case 0x05: case 0x35:
      g_single_out = true;
      break;
    case 0x5A: case 0x0B:
      /* Address, then one dummy byte, then data on one line. */
      if (n == 4) g_addr = (g_in[1] << 16) | (g_in[2] << 8) | g_in[3];
      if (n == 5) g_single_out = true;
      break;
    case 0xEB:
      /* Address and mode byte on four lines, then four dummy clocks, then data on four lines. */
      if (n == 1) g_quad_in = true;
      if (n == 5) {
        g_addr = (g_in[1] << 16) | (g_in[2] << 8) | g_in[3];
        g_quad_in = false;
        g_dummy_clocks = 4;
      }
      break;
  }
}

static void log_command() {
  if (g_in.empty()) return;
  printf("FLASH %.1f cmd=%02X in=", g_t_start / PLUGIN_MHZ, g_in[0]);
  for (size_t i = 1; i < g_in.size() && i < 8; i++) printf("%02X", g_in[i]);
  printf(" out=%u\n", g_out_count);
  fflush(stdout);
}

XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments) {
  char image[512];
  if (sscanf(arguments, "%31s %31s %31s %31s %511s", g_tile, g_cs, g_clk, g_sio, image) != 5) {
    fprintf(stderr, "FlashModel: bad arguments\n");
    return XSI_STATUS_INVALID_ARGS;
  }
  FILE *f = fopen(image, "rb");
  if (!f) {
    fprintf(stderr, "FlashModel: cannot open %s\n", image);
    return XSI_STATUS_INVALID_ARGS;
  }
  unsigned char buf[4096];
  size_t r;
  while ((r = fread(buf, 1, sizeof buf, f)) > 0) g_image.insert(g_image.end(), buf, buf + r);
  fclose(f);
  g_xsi = xsi;
  *instance = 0;
  return xsi->set_mhz(PLUGIN_MHZ);
}

XsiStatus plugin_clock(void *instance) {
  XsiPortData cs = 1, clk = 0, sio = 0;
  g_tick++;
  g_xsi->sample_port_pins(g_tile, g_cs, 1, &cs);
  g_xsi->sample_port_pins(g_tile, g_clk, 1, &clk);
  cs &= 1; clk &= 1;

  if (cs) {
    if (!g_cs_prev) {
      log_command();
      g_drive_mask = 0;
      /* A sample of all pins removes the drive of the model. */
      g_xsi->sample_port_pins(g_tile, g_sio, 0xF, &sio);
    }
    g_cs_prev = 1; g_clk_prev = clk;
    return XSI_STATUS_OK;
  }
  if (g_cs_prev) {
    g_t_start = g_tick;
    g_in.clear(); g_out_count = 0; g_shift = 0; g_nbits = 0;
    g_quad_in = g_quad_out = g_single_out = false;
    g_out_bits_left = 0; g_dummy_clocks = 0; g_drive_mask = 0;
  }
  g_cs_prev = 0;

  if (clk && !g_clk_prev) {
    /* Rising edge: the flash samples its inputs. */
    if (g_dummy_clocks) {
      if (--g_dummy_clocks == 0) g_quad_out = true;
    } else if (!g_single_out && !g_quad_out) {
      g_xsi->sample_port_pins(g_tile, g_sio, g_quad_in ? 0xF : 0x1, &sio);
      if (g_quad_in) { g_shift = (g_shift << 4) | (sio & 0xF); g_nbits += 4; }
      else { g_shift = (g_shift << 1) | (sio & 1); g_nbits += 1; }
      if (g_nbits == 8) {
        g_in.push_back(g_shift & 0xFF);
        g_shift = 0; g_nbits = 0;
        byte_received();
      }
    }
  } else if (!clk && g_clk_prev) {
    /* Falling edge: the flash changes its outputs. */
    if (g_single_out) {
      if (g_out_bits_left == 0) { g_out_byte = next_out_byte(); g_out_bits_left = 8; }
      g_drive_mask = 0x2;
      g_drive_val = ((g_out_byte >> 7) & 1) << 1;
      g_out_byte <<= 1; g_out_bits_left--;
    } else if (g_quad_out) {
      if (g_out_bits_left == 0) { g_out_byte = next_out_byte(); g_out_bits_left = 8; }
      g_drive_mask = 0xF;
      g_drive_val = (g_out_byte >> 4) & 0xF;
      g_out_byte <<= 4; g_out_bits_left -= 4;
    }
  }
  g_clk_prev = clk;
  if (g_drive_mask) g_xsi->drive_port_pins(g_tile, g_sio, g_drive_mask, g_drive_val);
  return XSI_STATUS_OK;
}

XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2) { return XSI_STATUS_OK; }
XsiStatus plugin_terminate(void *instance) { return XSI_STATUS_OK; }
