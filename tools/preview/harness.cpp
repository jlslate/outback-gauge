// Desktop harness for build.sh: drives ui.cpp with sample telemetry and saves
// each page, masked to the round panel, into one contact sheet.

#include <lvgl.h>
#include "ui.h"
#include "obd.h"
#include "imu.h"
#include "settings.h"
#include "webconfig.h"
#include <vector>

static uint32_t now_ms = 10000;
extern "C" uint32_t millis() { return now_ms; }
void obd_setFocus(Focus) {}
static Tilt fakeTilt;
Tilt imu_tilt() { return fakeTilt; }

// No radio here; the settings page just needs something to lay out. The real
// start is asynchronous -- the access point comes up a second or so after the
// hold, once BLE has let go of the radio -- but for a still picture it is up at
// once, and the "starting" state is never drawn.
static bool apUp = false;
void webconfig_start() { apUp = true; }
void webconfig_stop() { apUp = false; }
bool webconfig_active() { return apUp; }
bool webconfig_starting() { return false; }
bool webconfig_failed() { return false; }
bool webconfig_waitingForClient() { return false; }
static int fakeUpdate = -1;
int webconfig_updatePercent() { return fakeUpdate; }
uint32_t webconfig_secondsLeft() { return 9 * 60 + 47; }
const char *webconfig_ssid() { return "OutbackGauge"; }
const char *webconfig_password() { return "gauge4F2A"; }
const char *webconfig_url() { return "http://192.168.4.1"; }

static const int N = 412;
static uint16_t fb[N * N];
static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *px) {
  int w = a->x2 - a->x1 + 1;
  for (int y = a->y1; y <= a->y2; y++) { memcpy(fb + y * N + a->x1, px, w * 2); px += w; }
  lv_disp_flush_ready(d);
}

static std::vector<uint8_t> sheet;
static const int COLS = 7, ROWS = 3, GAP = 24, W = COLS * N + (COLS + 1) * GAP, H = ROWS * N + (ROWS + 1) * GAP;
static void capture(int slot) {
  lv_obj_invalidate(lv_scr_act());
  lv_refr_now(nullptr);
  int ox = GAP + (slot % COLS) * (N + GAP), oy = GAP + (slot / COLS) * (N + GAP);
  for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
    float dx = x - N / 2 + 0.5f, dy = y - N / 2 + 0.5f;
    uint8_t *p = &sheet[((oy + y) * W + ox + x) * 3];
    if (dx * dx + dy * dy > (N / 2.0f) * (N / 2.0f)) continue;  // round panel
    uint16_t c = fb[y * N + x];
    p[0] = ((c >> 11) & 0x1F) * 255 / 31; p[1] = ((c >> 5) & 0x3F) * 255 / 63; p[2] = (c & 0x1F) * 255 / 31;
  }
}

int main() {
  sheet.assign(W * H * 3, 0);
  for (size_t i = 0; i < sheet.size(); i += 3) { sheet[i] = 38; sheet[i+1] = 40; sheet[i+2] = 44; }
  settings_load();  // the shim has nothing saved, so this is the factory state
  lv_init();
  static lv_color_t buf[N * 40];
  static lv_disp_draw_buf_t db; lv_disp_draw_buf_init(&db, buf, nullptr, N * 40);
  static lv_disp_drv_t drv; lv_disp_drv_init(&drv);
  drv.hor_res = N; drv.ver_res = N; drv.flush_cb = flush; drv.draw_buf = &db;
  lv_disp_drv_register(&drv);
  ui_init();

  Telemetry t; t.state = ObdState::Live;
  uint32_t s = now_ms - 10;
  t.boostPsi = 14.8f; t.boostAt = s; ui_update(t);   // sets the peak
  t.oilF = 236; t.intakeF = 131; t.volts = 10.9f; t.oilAt = t.intakeAt = t.voltsAt = s;   // the highs and the low
  t.speedMph = 96; t.rpm = 5400; t.fuelPct = 38; t.speedAt = t.rpmAt = t.fuelAt = s;
  ui_update(t);
  t.speedMph = 63; t.rpm = 2300;
  t.boostPsi = 12.4f; t.coolantF = 203; t.oilF = 221; t.intakeF = 97; t.volts = 14.2f;
  t.altitudeFt = 5280; t.altitudeAt = s; t.fuelLph = 6.0f; t.fuelRateAt = s; t.speedMph = 63;
  t.coolantAt = t.oilAt = t.intakeAt = t.voltsAt = s;

  fakeTilt.ok = fakeTilt.calibrated = true;
  fakeTilt.roll = 14; fakeTilt.pitch = 9; fakeTilt.turnRate = 47;          // the maximums
  fakeTilt.latG = 0.62f; fakeTilt.accelG = 0.38f; ui_update(t);
  fakeTilt.roll = -11; fakeTilt.pitch = -6; fakeTilt.turnRate = -31;
  fakeTilt.latG = -0.51f; fakeTilt.accelG = -0.74f; ui_update(t);
  fakeTilt.roll = 12; fakeTilt.pitch = 5; fakeTilt.turnRate = 24;
  fakeTilt.latG = 0.42f; fakeTilt.accelG = -0.31f;
  for (int page = 0; page < GAUGE_PAGES; page++) {
    ui_update(t); capture(page); ui_nextPage();
  }
  // Boost page again while still searching for the adapter.
  Telemetry idle; idle.state = ObdState::Scanning;
  ui_update(idle); capture(14);

  // Settings page with the access point up, which is the crowded layout.
  ui_longPress();
  ui_update(t); capture(15);

  fakeUpdate = 45; ui_update(t); capture(16);   // a firmware update arriving
  fakeUpdate = -1; ui_update(t);

  // The car reports a stored fault: the whole screen first, then the small tag once it is dismissed.
  ui_longPress();  // back to a gauge
  t.faultAt = now_ms; t.milOn = true; t.dtcCount = 2; strcpy(t.dtcCodes, "P0301 P0420");
  ui_update(t); capture(17);
  ui_tap(); ui_update(t); capture(18);
  strcpy(t.pendingCodes, "P0171");   // stored and pending together
  ui_update(t); capture(19);
  ui_tap(); t.milOn = false; t.dtcCount = 0; t.dtcCodes[0] = 0;   // only a pending code
  ui_update(t); capture(20);

  FILE *f = fopen("gauges.ppm", "wb");
  fprintf(f, "P6\n%d %d\n255\n", W, H); fwrite(sheet.data(), 1, sheet.size(), f); fclose(f);
  return 0;
}
