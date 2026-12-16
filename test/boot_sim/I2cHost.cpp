/*
 * xsim plugin: the I2C host of the board (the ESP32).
 *
 * It reads the firmware version with the DFU_GETVERSION command, as the ESP32
 * does after an update: a write of 3 bytes, then a read of 4 bytes. It does
 * this again at an interval until the device answers.
 *
 * Run xsim with --weak-external-drive. The plugin then acts as the pull-up
 * resistors of the bus: it drives a released line high, and the device can
 * pull it low.
 *
 * Arguments: <tile> <scl port> <sda port> <time of first read in us> <interval in us>
 *
 * Log line, one for each read:
 *   I2C <time in us> no answer
 *   I2C <time in us> status=<status> version=<major>.<minor>.<patch>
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

/* One call of plugin_clock for each quarter of a 100 kHz bit. */
static const double PLUGIN_MHZ = 0.4;

static const unsigned DEVICE_ADDRESS = 0x42;
static const unsigned char REQUEST[] = {240 /* DFU resource */, 88 | 0x80 /* DFU_GETVERSION, read */, 4};
static const unsigned RESPONSE_LEN = 4; /* status, major, minor, patch */

/* The level of each line for one quarter of a bit. A released line is high. */
struct Step {
  unsigned scl, sda;
  bool sample; /* keep the level of SDA */
};

static XsiCallbacks *g_xsi;
static char g_tile[32], g_scl[32], g_sda[32];
static unsigned long long g_tick, g_next_start, g_interval;
static std::vector<Step> g_steps;
static std::vector<unsigned> g_samples;
static size_t g_pos;
static bool g_active, g_done;
static unsigned g_scl_out = 1, g_sda_out = 1;

static void start() {
  g_steps.push_back({1, 1, false});
  g_steps.push_back({1, 0, false});
}

static void stop() {
  g_steps.push_back({0, 0, false});
  g_steps.push_back({1, 0, false});
  g_steps.push_back({1, 1, false});
}

/* The host changes SDA while SCL is low, and the receiver samples SDA while SCL is high. */
static void bit(unsigned sda, bool sample) {
  g_steps.push_back({0, sda, false});
  g_steps.push_back({1, sda, false});
  g_steps.push_back({1, sda, sample});
  g_steps.push_back({0, sda, false});
}

static void write_byte(unsigned value) {
  for (int i = 7; i >= 0; i--) bit((value >> i) & 1, false);
  bit(1, true); /* acknowledge bit from the device */
}

static void read_byte(bool last) {
  for (int i = 0; i < 8; i++) bit(1, true);
  bit(last ? 1 : 0, false); /* the host does not acknowledge the last byte */
}

static void build_steps() {
  start();
  write_byte(DEVICE_ADDRESS << 1);
  for (unsigned char value : REQUEST) write_byte(value);
  stop();
  start();
  write_byte((DEVICE_ADDRESS << 1) | 1);
  for (unsigned i = 0; i < RESPONSE_LEN; i++) read_byte(i == RESPONSE_LEN - 1);
  stop();
}

/* A line is low when the host or the device pulls it low. */
static unsigned line(const char *port, unsigned host_level) {
  XsiPortData driving = 0, level = 1;
  g_xsi->is_port_pins_driving(g_tile, port, &driving);
  if (driving & 1) g_xsi->sample_port_pins(g_tile, port, 1, &level);
  return host_level & level & 1;
}

static void report() {
  /* The samples are: 5 acknowledge bits (2 addresses, 3 request bytes in bus order), then the data bits. */
  size_t n = 0;
  bool answered = true;
  unsigned char response[RESPONSE_LEN] = {0};
  for (size_t i = 0; i < 1 + sizeof(REQUEST) + 1; i++) answered = answered && g_samples[n++] == 0;
  for (unsigned i = 0; i < RESPONSE_LEN; i++)
    for (int b = 0; b < 8; b++) response[i] = (response[i] << 1) | g_samples[n++];
  if (answered) {
    printf("I2C %.1f status=%u version=%u.%u.%u\n", g_tick / PLUGIN_MHZ, response[0], response[1], response[2], response[3]);
    g_done = response[0] == 0;
  } else {
    printf("I2C %.1f no answer\n", g_tick / PLUGIN_MHZ);
  }
  fflush(stdout);
}

XsiStatus plugin_create(void **instance, XsiCallbacks *xsi, const char *arguments) {
  double first_us, interval_us;
  if (sscanf(arguments, "%31s %31s %31s %lf %lf", g_tile, g_scl, g_sda, &first_us, &interval_us) != 5) {
    fprintf(stderr, "I2cHost: bad arguments\n");
    return XSI_STATUS_INVALID_ARGS;
  }
  g_next_start = (unsigned long long)(first_us * PLUGIN_MHZ);
  g_interval = (unsigned long long)(interval_us * PLUGIN_MHZ);
  build_steps();
  g_xsi = xsi;
  *instance = 0;
  return xsi->set_mhz(PLUGIN_MHZ);
}

XsiStatus plugin_clock(void *instance) {
  g_tick++;
  if (!g_active && !g_done && g_tick >= g_next_start) {
    g_active = true;
    g_pos = 0;
    g_samples.clear();
    g_next_start = g_tick + g_interval;
  }
  /* The device holds SCL low when it needs more time. Wait until it releases SCL. */
  if (g_active && !(g_scl_out && !line(g_scl, 1))) {
    const Step &step = g_steps[g_pos];
    if (step.sample) g_samples.push_back(line(g_sda, g_sda_out));
    g_scl_out = step.scl;
    g_sda_out = step.sda;
    if (++g_pos == g_steps.size()) {
      g_active = false;
      report();
    }
  }
  g_xsi->drive_port_pins(g_tile, g_scl, 1, g_scl_out);
  g_xsi->drive_port_pins(g_tile, g_sda, 1, g_sda_out);
  return XSI_STATUS_OK;
}

XsiStatus plugin_notify(void *instance, int type, unsigned arg1, unsigned arg2) { return XSI_STATUS_OK; }
XsiStatus plugin_terminate(void *instance) { return XSI_STATUS_OK; }
