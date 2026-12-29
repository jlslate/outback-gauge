#include "ui.h"

#include <Arduino.h>
#include <Preferences.h>
#include <lvgl.h>

#include "board.h"
#include "config.h"
#include "imu.h"
#include "settings.h"
#include "webconfig.h"

// Digits only, generated at a size the bundled fonts stop short of; see
// tools/gen_big_font.py.
extern "C" const lv_font_t font_big;

namespace {

constexpr lv_coord_t C = LCD_SIZE / 2;  // screen center
constexpr uint32_t WHITE = 0xFFFFFF, GREY = 0x9E9E9E, RED = 0xE53935, AMBER = 0xFB8C00, BLUE = 0x1E88E5;
constexpr uint32_t TEXT_GREEN = 0x4CAF50, TEXT_ORANGE = 0xFF9800, TEXT_BLUE = 0x42A5F5, TEXT_PINK = 0xFF4FA3,
                   TEXT_YELLOW = 0xFFEB3B, TEXT_PURPLE = 0xBA68C8, TEXT_TEAL = 0x26C6DA, TEXT_LIME = 0xC0CA33, TEXT_SILVER = 0xE0E0E0, TEXT_MINT = 0x80CBC4, TEXT_PEACH = 0xFFAB91, TEXT_SAND = 0xFFCC80,
                   TEXT_VIOLET = 0x9FA8DA, TEXT_CORAL = 0xFF7043;
#define DEG "\xC2\xB0"

// Dark: black screen, coloured readouts, white ticks, orange needle. Light: white
// screen with black numbers and needles. Fixed for the run; the settings page
// restarts the screen to change it.
struct Theme {
  uint32_t bg, fg, dim, peak, needle, dotOff;
  bool light;
};
Theme th = {0x000000, WHITE, GREY, WHITE, 0xFF6D00, 0x424242, false};

void setTheme(bool light) {
  th = light ? Theme{0xFFFFFF, 0x000000, 0x555555, 0x757575, 0x000000, 0xBDBDBD, true}
             : Theme{0x000000, WHITE, GREY, WHITE, 0xFF6D00, 0x424242, false};
}

// A coloured arc on the scale. One endpoint can be driven by a setting, so the
// warning band moves when the threshold is edited; the other stays put.
struct Band {
  float from, to;
  uint32_t color = 0;  // 0 means this gauge has no second band
  float Settings::*live = nullptr;
  bool liveIsFrom = true;
  float sign = 1;      // -1 puts the live endpoint on the other side of zero
};

struct GaugeCfg {
  const char *title, *unit, *fmt;
  int min, max, mul;      // scale in display units; mul lets the integer-only meter show tenths
  int ticks, majorEvery;  // tick count across the whole scale, label every Nth tick
  Band bands[2];
  Focus focus;
  uint32_t color;  // the readout's colour; red is kept for a warning
  int8_t track;    // +1: a thin needle holds the highest reading; -1: the lowest; 2: both; 0: none
};

const GaugeCfg BOOST = {"BOOST", "psi", "%.1f", -15, 20, 1, 36, 5, {{0, 20, RED, &Settings::boostWarnPsi}, {}}, Focus::Boost, TEXT_ORANGE, 1};
const GaugeCfg COOLANT = {"COOLANT", DEG "F", "%.0f", 100, 260, 1, 17, 2, {{100, 140, BLUE}, {0, 260, RED, &Settings::coolantWarnF}}, Focus::Coolant, TEXT_BLUE, 0};
const GaugeCfg OIL = {"OIL\nTEMP", DEG "F", "%.0f", 100, 300, 1, 21, 5, {{100, 140, BLUE}, {0, 300, RED, &Settings::oilWarnF}}, Focus::Oil, TEXT_PINK, 1};
const GaugeCfg INTAKE = {"INTAKE\nAIR", DEG "F", "%.0f", 0, 200, 1, 21, 5, {{0, 200, RED, &Settings::intakeWarnF}, {}}, Focus::Intake, TEXT_YELLOW, 1};
const GaugeCfg SPEED = {"SPEED", "mph", "%.0f", 0, 160, 1, 17, 2, {{0, 160, RED, &Settings::speedWarnMph}, {}}, Focus::Speed, TEXT_TEAL, 1};
const GaugeCfg TACH = {"TACH", "rpm", "%.0f", 0, 7000, 1, 15, 2, {{0, 7000, RED, &Settings::rpmWarn}, {}}, Focus::Rpm, TEXT_LIME, 1};
const GaugeCfg FUEL = {"FUEL", "%", "%.0f", 0, 100, 1, 11, 2, {{0, 0, RED, &Settings::fuelWarnPct, false}, {}}, Focus::Fuel, TEXT_SILVER, 0};
// The clinometer: roll is an ordinary dial (left of centre is a lean to the left, with a red band past
// each warning limit) with the artificial horizon for pitch in a window in the middle (see makeTilt).
const GaugeCfg TILT = {"", "", "%.0f", -45, 45, 1, 19, 3, {{-45, 0, RED, &Settings::rollWarnDeg, false, -1}, {0, 45, RED, &Settings::rollWarnDeg}}, Focus::None, TEXT_MINT, 2};
const GaugeCfg ALTITUDE = {"ALTITUDE", "ft", "%.0f", 0, 12000, 1, 13, 2, {{}, {}}, Focus::None, TEXT_PURPLE, 1};
const GaugeCfg ECONOMY = {"ECONOMY", "mpg", "%.0f", 0, 50, 1, 26, 5, {{}, {}}, Focus::Economy, TEXT_SAND, 0};
// Turn rate, off the board's gyroscope: how fast the car is coming round, left
// of centre for a left turn. Straight road reads zero, a highway curve a few, a
// roundabout tens; the scale runs to 90 a second, which is a turn sharper than
// the car will take on tarmac. The thin needles keep the sharpest turn each way.
// No warning band: one would pull the screen over mid-corner.
const GaugeCfg TURN = {"TURN\nRATE", DEG "/s", "%.0f", -90, 90, 1, 19, 3, {{}, {}}, Focus::None, TEXT_VIOLET, 2};
// The two g readings, from the same accelerometer as the clinometer with
// gravity taken out. Cornering reads right of centre in a right-hand corner, the
// way the turn rate does; acceleration reads right pulling away and left
// braking. A g lands past anything this car will do on dry tarmac, so the scale
// stops there. Thin needles hold the hardest each way, and neither warns: a
// warning here would pull the screen over mid-corner or mid-stop.
const GaugeCfg CORNER = {"CORNERING", "g", "%.2f", -1, 1, 100, 21, 5, {{}, {}}, Focus::None, TEXT_CORAL, 2};
const GaugeCfg ACCEL = {"ACCEL\nBRAKE", "g", "%.2f", -1, 1, 100, 21, 5, {{}, {}}, Focus::None, TEXT_TEAL, 2};
const GaugeCfg VOLTS = {"BATTERY", "V", "%.1f", 10, 16, 10, 13, 2, {{10, 0, AMBER, &Settings::voltsLowWarn, false}, {0, 16, RED, &Settings::voltsHighWarn}}, Focus::Volts, TEXT_GREEN, -1};

struct Gauge {
  const GaugeCfg *cfg = nullptr;
  lv_obj_t *screen = nullptr, *meter = nullptr, *value = nullptr, *status = nullptr;
  lv_meter_indicator_t *needle = nullptr, *peakNeedle = nullptr, *lowNeedle = nullptr;   // peakNeedle: the highest (or lowest) reading, where cfg->track asks for one; lowNeedle the lowest, for track 2
  lv_meter_indicator_t *arcs[2] = {nullptr, nullptr};
  int32_t needleAt = INT32_MIN, peakAt = INT32_MIN, lowAt = INT32_MIN;
  lv_obj_t *dots[GAUGE_PAGES] = {};
};

// The artificial horizon in the middle of the roll dial: the window turns with
// the car's roll so the horizon stays level with the world, with sky above, ground
// below, and a ladder of pitch lines read against fixed marks at the sides.
struct Face {
  static constexpr int LADDER = 19, NUMS = 9;   // a rung every 5 degrees of pitch from -45 to 45, a number every 10
  lv_obj_t *ground, *horizon, *rung[LADDER], *numL[NUMS], *numR[NUMS], *maxUp, *maxDown;
  lv_obj_t *pitch;   // the pitch readout
  lv_point_t groundPts[2], horizonPts[2], rungPts[LADDER][2], upPts[2], downPts[2];
  int shownRoll = INT_MIN, shownPitch = INT_MIN, shownMax = INT_MIN, shownWarn = INT_MIN;
  float pitchHigh = NAN, pitchLow = NAN;   // furthest nose up and down since the last reset (low is <= 0)
};

struct SettingsPage {
  lv_obj_t *screen, *caption, *headline, *caption2, *detail, *url, *foot;
};

enum : uint8_t { PAGE_BOOST, PAGE_COOLANT, PAGE_OIL, PAGE_INTAKE, PAGE_VOLTS, PAGE_SPEED, PAGE_TACH, PAGE_FUEL, PAGE_TILT, PAGE_ALTITUDE, PAGE_ECONOMY, PAGE_TURN, PAGE_CORNER, PAGE_ACCEL, PAGE_COUNT, PAGE_SETTINGS = PAGE_COUNT };

Gauge gauges[PAGE_COUNT];
Face face;
// Covers whatever page is up while a firmware update arrives over Wi-Fi.
struct UpdateOverlay {
  lv_obj_t *panel, *percent, *note;   // the big font has no '%', so the unit is a separate label
  int shown = INT_MIN;
};

SettingsPage settingsPage;
UpdateOverlay updateOverlay;
uint8_t page = PAGE_BOOST;
uint32_t shownAt = 0;  // when the current page came up, for auto-rotate
uint8_t cameFrom = PAGE_BOOST;    // the page before the last tap, for undoing it on a double tap
// Where the settings page goes back to. It is a wish, not a promise: the gauge
// it names may have been switched off from the settings page itself, so every
// way back runs it through visibleFrom().
uint8_t returnPage = PAGE_BOOST;
float extremeLow[PAGE_COUNT];   // the lowest reading, for gauges that track both ends
float extreme[PAGE_COUNT];   // highest or lowest reading since the last reset, per gauge that tracks one; NAN until there is one
uint32_t toastUntil = 0;
const char *toastText = "";
uint32_t toastColor = GREY;

// ---- helpers ---------------------------------------------------------------

lv_obj_t *newScreen() {
  lv_obj_t *s = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(s, lv_color_hex(th.bg), 0);
  lv_obj_clear_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  return s;
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, lv_coord_t x, lv_coord_t y) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(l, LV_ALIGN_CENTER, x, y);
  lv_label_set_text(l, "");
  return l;
}

// Skips the redraw when nothing changed.
void setText(lv_obj_t *l, const char *text) {
  if (strcmp(lv_label_get_text(l), text) != 0) lv_label_set_text(l, text);
}

void setColor(lv_obj_t *l, uint32_t color) {
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
}

// Row of dots along the bottom edge; updateDots lights the one for this page's place in the order.
void addPageDots(lv_obj_t *screen, lv_obj_t **dots, uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    lv_obj_t *dot = dots[i] = lv_obj_create(screen);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_align(dot, LV_ALIGN_CENTER, (i - (count - 1) / 2.0f) * 16, 190);
  }
}

bool fresh(uint32_t stamp) {
  return stamp && millis() - stamp < 3000;
}

const char *statusFor(const Telemetry &t, char *buf, size_t n) {
  switch (t.state) {
    case ObdState::Scanning: return "Searching for adapter";
    case ObdState::Connecting: snprintf(buf, n, "Connecting to %s", t.adapter); return buf;
    case ObdState::Initializing: return "Starting adapter";
    case ObdState::NoEcu: return "Adapter ready: start car";
    case ObdState::Simulated: return "SIMULATED DATA";
    case ObdState::RadioOff: return "Radio lent to the settings page";
    case ObdState::Live: break;
  }
  return "";
}

// ---- round gauges ----------------------------------------------------------

// The meter only knows integers, so scales with mul > 1 relabel their ticks; so does the tach, in thousands.
// LVGL 8.3 leaves text_length at 0 for meter ticks, so point the label at our
// own buffer instead of writing into theirs; it's drawn before the next tick.
void scaledTickLabels(lv_event_t *e) {
  lv_obj_draw_part_dsc_t *dsc = lv_event_get_draw_part_dsc(e);
  auto *cfg = (const GaugeCfg *)lv_event_get_user_data(e);
  if (dsc->class_p != &lv_meter_class || dsc->type != LV_METER_DRAW_PART_TICK || !dsc->text) return;
  static char buf[8];
  if (cfg->max >= 1000) {   // rpm and altitude are labelled in thousands
    lv_snprintf(buf, sizeof buf, "%d", (int)(dsc->value / 1000));
  } else if (cfg->mul >= 100) {   // a g scale, where whole numbers would leave three labels on the whole dial
    const int tenths = (int)(dsc->value / (cfg->mul / 10));
    lv_snprintf(buf, sizeof buf, "%s%d.%d", tenths < 0 ? "-" : "", abs(tenths) / 10, abs(tenths) % 10);
  } else {
    lv_snprintf(buf, sizeof buf, "%d", (int)(dsc->value / cfg->mul));
  }
  dsc->text = buf;
}

// Moves each band's arc to where the current thresholds put it.
void applyBands(Gauge &g) {
  const Settings &s = settings();
  for (int i = 0; i < 2; i++) {
    if (!g.arcs[i]) continue;
    const Band &b = g.cfg->bands[i];
    const float from = b.live && b.liveIsFrom ? b.sign * s.*(b.live) : b.from;
    const float to = b.live && !b.liveIsFrom ? b.sign * s.*(b.live) : b.to;
    lv_meter_set_indicator_start_value(g.meter, g.arcs[i], lroundf(from * g.cfg->mul));
    lv_meter_set_indicator_end_value(g.meter, g.arcs[i], lroundf(to * g.cfg->mul));
  }
}

Gauge makeGauge(const GaugeCfg &cfg) {
  Gauge g;
  g.cfg = &cfg;
  g.screen = newScreen();

  // Created before the meter so the needle sweeps over it.
  lv_obj_t *title = label(g.screen, &lv_font_montserrat_36, th.light ? th.fg : cfg.color, 0, -72);
  lv_obj_set_style_text_line_space(title, -4, 0);
  lv_label_set_text(title, cfg.title);

  g.meter = lv_meter_create(g.screen);
  lv_obj_set_size(g.meter, LCD_SIZE - 12, LCD_SIZE - 12);
  lv_obj_center(g.meter);
  lv_obj_set_style_bg_opa(g.meter, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(g.meter, 0, 0);
  lv_obj_set_style_pad_all(g.meter, 10, 0);
  lv_obj_set_style_text_color(g.meter, lv_color_hex(th.fg), LV_PART_TICKS);
  lv_obj_set_style_text_font(g.meter, &lv_font_montserrat_24, LV_PART_TICKS);
  lv_obj_set_style_bg_color(g.meter, lv_color_hex(0x424242), LV_PART_INDICATOR);  // needle hub
  lv_obj_set_style_size(g.meter, 24, LV_PART_INDICATOR);

  // 270 degree sweep starting at the lower left; the gap at the bottom holds the readout.
  lv_meter_scale_t *scale = lv_meter_add_scale(g.meter);
  lv_meter_set_scale_ticks(g.meter, scale, cfg.ticks, 2, 12, lv_color_hex(0x757575));
  lv_meter_set_scale_major_ticks(g.meter, scale, cfg.majorEvery, 4, 22, lv_color_hex(th.fg), 14);
  lv_meter_set_scale_range(g.meter, scale, cfg.min * cfg.mul, cfg.max * cfg.mul, 270, 135);

  for (int i = 0; i < 2; i++) {
    if (!cfg.bands[i].color) continue;
    g.arcs[i] = lv_meter_add_arc(g.meter, scale, 8, lv_color_hex(cfg.bands[i].color), 0);
  }
  applyBands(g);

  // A thin white needle at the highest (or lowest) reading since the last
  // reset; added first so the live needle is drawn over it.
  if (cfg.track) {
    g.peakNeedle = lv_meter_add_needle_line(g.meter, scale, 3, lv_color_hex(th.peak), -24);
    lv_meter_set_indicator_value(g.meter, g.peakNeedle, cfg.min * cfg.mul);
  }
  if (cfg.track == 2) {
    g.lowNeedle = lv_meter_add_needle_line(g.meter, scale, 3, lv_color_hex(th.peak), -24);
    lv_meter_set_indicator_value(g.meter, g.lowNeedle, cfg.min * cfg.mul);
  }
  g.needle = lv_meter_add_needle_line(g.meter, scale, 6, lv_color_hex(th.needle), -24);
  lv_meter_set_indicator_value(g.meter, g.needle, cfg.min * cfg.mul);
  if (cfg.mul > 1 || cfg.max >= 1000) lv_obj_add_event_cb(g.meter, scaledTickLabels, LV_EVENT_DRAW_PART_BEGIN, (void *)&cfg);

  g.value = label(g.screen, &font_big, th.fg, 0, 94);
  lv_label_set_text(label(g.screen, &lv_font_montserrat_24, th.dim, 0, 140), cfg.unit);
  g.status = label(g.screen, &lv_font_montserrat_18, th.dim, 0, 165);
  return g;
}

constexpr int WINDOW = 180;                    // the artificial horizon, centred on the dial
constexpr float SCALE = WINDOW / 130.0f;       // the window's sizes below were drawn for 130
constexpr float PX_PER_DEG = 3.5f * SCALE;     // pitch scale in the window
constexpr float LADDER_BAND = 50.0f * SCALE;   // rungs further than this from the middle are hidden
constexpr float NUM_BAND = 38.0f * SCALE;      // and the numbers, which need more room at the sides
constexpr float MAX_BAND = 58.0f * SCALE;      // the maximum marks may go a little further out

void windowLine(lv_obj_t *l, int w, uint32_t color) {
  lv_obj_set_size(l, WINDOW, WINDOW);
  lv_obj_set_pos(l, 0, 0);
  lv_obj_set_style_line_width(l, w, 0);
  lv_obj_set_style_line_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_line_rounded(l, true, 0);
}

// The clinometer page: the roll dial from makeGauge with the pitch window
// inside it (sent to the back so the needles sweep over it) and both readouts
// under the dial.
Gauge makeTilt(const GaugeCfg &cfg) {
  Gauge g = makeGauge(cfg);
  Face &f = face;

  lv_obj_t *win = lv_obj_create(g.screen);
  lv_obj_remove_style_all(win);
  lv_obj_set_size(win, WINDOW, WINDOW);
  lv_obj_center(win);
  lv_obj_set_style_radius(win, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_clip_corner(win, true, 0);
  lv_obj_set_style_bg_opa(win, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(win, lv_color_hex(0x1B5E8F), 0);   // the sky
  lv_obj_clear_flag(win, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_move_background(win);

  f.ground = lv_line_create(win);   // a very wide line is the ground half
  windowLine(f.ground, 300, 0x3B2E25);
  lv_obj_set_style_line_rounded(f.ground, false, 0);
  f.horizon = lv_line_create(win);
  windowLine(f.horizon, 2, WHITE);
  for (int i = 0; i < Face::LADDER; i++) {
    f.rung[i] = lv_line_create(win);
    windowLine(f.rung[i], 2, 0xE0E0E0);
  }
  for (int i = 0; i < Face::NUMS; i++) {
    f.numL[i] = label(win, &lv_font_montserrat_14, WHITE, 0, 0);
    f.numR[i] = label(win, &lv_font_montserrat_14, WHITE, 0, 0);
    lv_label_set_text_fmt(f.numL[i], "%d", abs((i - 4) * 10));
    lv_label_set_text_fmt(f.numR[i], "%d", abs((i - 4) * 10));
  }
  f.maxUp = lv_line_create(win);
  windowLine(f.maxUp, 3, WHITE);
  f.maxDown = lv_line_create(win);
  windowLine(f.maxDown, 3, WHITE);

  // The fixed marks the ladder is read against, at the sides of the window.
  static lv_point_t left[] = {{0, WINDOW / 2}, {(lv_coord_t)(16 * SCALE), WINDOW / 2}}, right[] = {{(lv_coord_t)(WINDOW - 16 * SCALE), WINDOW / 2}, {WINDOW, WINDOW / 2}};
  lv_obj_t *m = lv_line_create(win);
  windowLine(m, 4, 0xFF6D00);
  lv_line_set_points(m, left, 2);
  m = lv_line_create(win);
  windowLine(m, 4, 0xFF6D00);
  lv_line_set_points(m, right, 2);

  // makeGauge made one big readout for roll; make it, and a twin for pitch, smaller and side by side.
  lv_obj_set_style_text_font(g.value, &lv_font_montserrat_36, 0);
  lv_obj_align(g.value, LV_ALIGN_CENTER, -50, 114);
  f.pitch = label(g.screen, &lv_font_montserrat_36, th.light ? th.fg : TEXT_PEACH, 50, 114);
  lv_label_set_text(label(g.screen, &lv_font_montserrat_18, th.dim, -50, 142), "ROLL " DEG);
  lv_label_set_text(label(g.screen, &lv_font_montserrat_18, th.dim, 50, 142), "PITCH " DEG);
  return g;
}

// A line across the window parallel to the horizon: `off` px below it (along
// the window's own down), `half` px each way.
void faceLine(lv_obj_t *line, lv_point_t *pts, float rollRad, float off, float half) {
  const float dx = cosf(rollRad), dy = sinf(rollRad);   // along the horizon
  const float cx = WINDOW / 2 + (-dy) * off, cy = WINDOW / 2 + dx * off;
  pts[0] = {(lv_coord_t)(cx - dx * half), (lv_coord_t)(cy - dy * half)};
  pts[1] = {(lv_coord_t)(cx + dx * half), (lv_coord_t)(cy + dy * half)};
  lv_line_set_points(line, pts, 2);
}

bool faceVisible(lv_obj_t *obj, float off, float band) {
  const bool in = fabsf(off) <= band;
  if (in) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
  return in;
}

// Roll and pitch are the car's, in degrees (0 with no reading); the pitch maximums are positive numbers.
void updateFace(float roll, float pitch, float pitchUp, float pitchDown) {
  Face &f = face;
  const Settings &s = settings();
  const int sr = lroundf(roll * 2), sp = lroundf(pitch * 2), sm = lroundf(pitchUp) * 100 + lroundf(pitchDown), sw = lroundf(s.pitchWarnDeg);
  if (sr == f.shownRoll && sp == f.shownPitch && sm == f.shownMax && sw == f.shownWarn) return;
  f.shownRoll = sr, f.shownPitch = sp, f.shownMax = sm, f.shownWarn = sw;

  // The window turns opposite to the car, so the horizon stays level with the world.
  const float a = -roll * DEG_TO_RAD, shift = constrain(pitch, -45.0f, 45.0f) * PX_PER_DEG;
  faceLine(f.ground, f.groundPts, a, shift + 150, 300);
  faceLine(f.horizon, f.horizonPts, a, shift, 200);
  for (int i = 0; i < Face::LADDER; i++) {
    const float q = -45 + 5 * i, off = (pitch - q) * PX_PER_DEG;
    if (!faceVisible(f.rung[i], off, LADDER_BAND)) continue;
    faceLine(f.rung[i], f.rungPts[i], a, off, (i % 2 == 0 ? 22 : 11) * SCALE);
    lv_obj_set_style_line_color(f.rung[i], lv_color_hex(fabsf(q) >= s.pitchWarnDeg ? 0xFF5252 : 0xE0E0E0), 0);
  }
  for (int i = 0; i < Face::NUMS; i++) {
    const float q = (i - 4) * 10, off = (pitch - q) * PX_PER_DEG;
    const bool show = q != 0 && fabsf(off) <= NUM_BAND;
    faceVisible(f.numL[i], show ? 0 : 999, 1);
    faceVisible(f.numR[i], show ? 0 : 999, 1);
    if (!show) continue;
    const float dx = cosf(a), dy = sinf(a);
    lv_obj_align(f.numL[i], LV_ALIGN_CENTER, (lv_coord_t)(-dy * off - dx * 44 * SCALE), (lv_coord_t)(dx * off - dy * 44 * SCALE));
    lv_obj_align(f.numR[i], LV_ALIGN_CENTER, (lv_coord_t)(-dy * off + dx * 44 * SCALE), (lv_coord_t)(dx * off + dy * 44 * SCALE));
  }
  float off = (pitch - pitchUp) * PX_PER_DEG;
  if (faceVisible(f.maxUp, off, MAX_BAND)) faceLine(f.maxUp, f.upPts, a, off, 34 * SCALE);
  off = (pitch + pitchDown) * PX_PER_DEG;
  if (faceVisible(f.maxDown, off, MAX_BAND)) faceLine(f.maxDown, f.downPts, a, off, 34 * SCALE);
}

void setGauge(Gauge &g, bool isFresh, float v, bool warn, const char *status) {
  if (isFresh) {
    const int32_t at = lroundf(constrain(v, (float)g.cfg->min, (float)g.cfg->max) * g.cfg->mul);
    if (g.needle && at != g.needleAt) {
      lv_meter_set_indicator_value(g.meter, g.needle, at);
      g.needleAt = at;
    }
    char buf[16];
    // The big font has no '+', and a value a whisker below zero shouldn't read
    // "-0" or "-0.00". Rounding happens at the precision the number will be
    // shown to, which `mul` already carries, and +0.0f turns the negative zero
    // that leaves back into a positive one.
    if (g.cfg->track == 2) v = roundf(v * g.cfg->mul) / g.cfg->mul + 0.0f;
    snprintf(buf, sizeof buf, g.cfg->fmt, v);
    setText(g.value, buf);
  } else {
    setText(g.value, "--");
  }
  setColor(g.value, isFresh && warn ? RED : th.light ? th.fg : g.cfg->color);
  const bool toast = millis() < toastUntil;
  setText(g.status, toast ? toastText : status);
  setColor(g.status, toast ? toastColor : th.dim);
}

// ---- settings page ---------------------------------------------------------

void makeSettings() {
  SettingsPage &p = settingsPage;
  p.screen = newScreen();
  lv_label_set_text(label(p.screen, &lv_font_montserrat_24, th.dim, 0, -120), "SETTINGS");
  p.caption = label(p.screen, &lv_font_montserrat_18, th.dim, 0, -74);
  p.headline = label(p.screen, &lv_font_montserrat_32, th.fg, 0, -40);
  p.caption2 = label(p.screen, &lv_font_montserrat_18, th.dim, 0, 4);
  p.detail = label(p.screen, &lv_font_montserrat_32, th.fg, 0, 36);
  p.url = label(p.screen, &lv_font_montserrat_24, BLUE, 0, 82);
  p.foot = label(p.screen, &lv_font_montserrat_18, th.dim, 0, 122);
}

void updateSettings() {
  SettingsPage &p = settingsPage;
  if (!webconfig_active()) {
    setText(p.caption, "");
    setText(p.headline, webconfig_starting() ? "Wi-Fi starting..."
                        : webconfig_failed() ? "Wi-Fi didn't start"
                                             : "Wi-Fi off");
    setText(p.caption2, "");
    setText(p.detail, "");
    setText(p.url, "");
    setText(p.foot, webconfig_starting() ? "taking the radio off the adapter" : "hold 2s to go back");
    return;
  }
  const uint32_t left = webconfig_secondsLeft();
  char buf[40];
  snprintf(buf, sizeof buf, "%u:%02u left - hold 2s to stop", (unsigned)(left / 60), (unsigned)(left % 60));
  setText(p.caption, "JOIN THIS NETWORK");
  setText(p.headline, webconfig_ssid());
  setText(p.caption2, "PASSWORD");
  setText(p.detail, webconfig_password());
  setText(p.url, webconfig_url());
  setText(p.foot, buf);
}

// The fault warning: the whole screen with the code(s) when the car first reports one, until a tap; after
// that a small tag stays on every gauge (the codes are on the full screen; there is no room on the dial).
// Stored codes are red CHECK ENGINE; a code that is only pending is amber.
struct FaultAlert {
  lv_obj_t *panel, *title, *codes, *pending, *tag;
  int view = -1;          // 0 hidden, 1 full screen, 2 tag
  char key[96] = "";      // which faults are being shown, so a new one brings the screen back
  bool dismissed = false;
  char shown[96] = "";
};
FaultAlert fault;

constexpr uint32_t AMBER_WARN = 0xFFA000;

void makeFaultAlert() {
  FaultAlert &f = fault;
  f.panel = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(f.panel);
  lv_obj_set_size(f.panel, LCD_SIZE, LCD_SIZE);
  lv_obj_set_style_bg_opa(f.panel, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(f.panel, lv_color_hex(th.bg), 0);
  lv_obj_add_flag(f.panel, LV_OBJ_FLAG_HIDDEN);
  f.title = label(f.panel, &lv_font_montserrat_36, RED, 0, -100);
  f.codes = label(f.panel, &lv_font_montserrat_36, th.fg, 0, -20);
  lv_obj_set_width(f.codes, 300);
  f.pending = label(f.panel, &lv_font_montserrat_24, AMBER_WARN, 0, 50);
  lv_obj_set_width(f.pending, 300);
  lv_label_set_text(label(f.panel, &lv_font_montserrat_18, th.dim, 0, 110), "Tap to dismiss");
  f.tag = label(lv_layer_top(), &lv_font_montserrat_18, RED, 0, -112);
  lv_obj_add_flag(f.tag, LV_OBJ_FLAG_HIDDEN);
  f.view = -1;
  f.shown[0] = 0;
}

void updateFaultAlert(const Telemetry &t, bool live) {
  FaultAlert &f = fault;
  const bool reported = live && t.faultAt;
  const bool stored = reported && (t.milOn || t.dtcCount > 0 || t.dtcCodes[0]);
  const bool pending = reported && !stored && t.pendingCodes[0];
  const bool active = stored || pending;
  char key[96];
  snprintf(key, sizeof key, "%s%s|%s", t.milOn ? "!" : "", t.dtcCodes, t.pendingCodes);
  if (active) {
    if (strcmp(key, f.key) != 0) {   // different from what was dismissed
      strcpy(f.key, key);
      f.dismissed = false;
    }
  } else if (reported) {   // the car says it is clear again
    f.key[0] = 0;
    f.dismissed = false;
  }
  const int view = !active || page == PAGE_SETTINGS ? 0 : f.dismissed ? 2 : 1;
  if (active && strcmp(key, f.shown) != 0) {
    strcpy(f.shown, key);
    const bool pendingOnly = pending;
    lv_label_set_text(f.title, pendingOnly ? "CODE PENDING" : "CHECK ENGINE");
    lv_obj_set_style_text_color(f.title, lv_color_hex(pendingOnly ? AMBER_WARN : RED), 0);
    lv_label_set_text(f.codes, pendingOnly ? t.pendingCodes : t.dtcCodes[0] ? t.dtcCodes : "Code not read");
    char line[64];
    snprintf(line, sizeof line, "Pending %s", t.pendingCodes);
    lv_label_set_text(f.pending, !pendingOnly && t.pendingCodes[0] ? line : "");
    lv_label_set_text(f.tag, pendingOnly ? "CODE PENDING" : "CHECK ENGINE");
    lv_obj_set_style_text_color(f.tag, lv_color_hex(pendingOnly ? AMBER_WARN : RED), 0);
  }
  if (view == f.view) return;
  f.view = view;
  if (view == 1) lv_obj_clear_flag(f.panel, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(f.panel, LV_OBJ_FLAG_HIDDEN);
  if (view == 2) lv_obj_clear_flag(f.tag, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(f.tag, LV_OBJ_FLAG_HIDDEN);
}

// A touch or the button while the warning covers the screen only dismisses it.
bool dismissFaultAlert() {
  if (fault.view != 1) return false;
  fault.dismissed = true;
  lv_obj_add_flag(fault.panel, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(fault.tag, LV_OBJ_FLAG_HIDDEN);
  fault.view = 2;
  return true;
}

void makeUpdateOverlay() {
  UpdateOverlay &o = updateOverlay;
  o.panel = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(o.panel);
  lv_obj_set_size(o.panel, LCD_SIZE, LCD_SIZE);
  lv_obj_set_style_bg_opa(o.panel, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o.panel, lv_color_hex(th.bg), 0);
  lv_obj_add_flag(o.panel, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(label(o.panel, &lv_font_montserrat_36, th.light ? th.fg : AMBER, 0, -70), "UPDATING");
  o.percent = label(o.panel, &font_big, th.fg, 0, 0);
  lv_label_set_text(label(o.panel, &lv_font_montserrat_24, th.dim, 0, 56), "%");
  o.note = label(o.panel, &lv_font_montserrat_18, th.dim, 0, 100);
}

// -1 hides it; 0 to 99 is the upload, 100 the install and restart.
void showUpdate(int percent) {
  UpdateOverlay &o = updateOverlay;
  if (percent == o.shown) return;
  o.shown = percent;
  if (percent < 0) {
    lv_obj_add_flag(o.panel, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  char buf[8];
  snprintf(buf, sizeof buf, "%d", percent);
  setText(o.percent, buf);
  setText(o.note, percent < 100 ? "Keep the car powered" : "Installing, restarting soon");
  lv_obj_clear_flag(o.panel, LV_OBJ_FLAG_HIDDEN);
}

// ---- paging ----------------------------------------------------------------

lv_obj_t *screenFor(uint8_t p) {
  if (p == PAGE_SETTINGS) return settingsPage.screen;
  return gauges[p].screen;
}

bool shown(uint8_t p) {
  return p < PAGE_COUNT && (settings().pageMask >> p & 1);
}

// The first page at or after `from` that is switched on, going round; PAGE_BOOST
// if the mask somehow has none.
// Order is the chosen one from the settings page, not the page numbers.
uint8_t positionOf(uint8_t p) {
  for (uint8_t i = 0; i < PAGE_COUNT; i++)
    if (settings().order[i] == p) return i;
  return 0;
}

uint8_t visibleFrom(uint8_t from) {
  const uint8_t start = positionOf(from);
  for (uint8_t i = 0; i < PAGE_COUNT; i++) {
    const uint8_t p = settings().order[(start + i) % PAGE_COUNT];
    if (shown(p)) return p;
  }
  return PAGE_BOOST;
}

void updateDots() {
  for (uint8_t g = 0; g < PAGE_COUNT; g++)
    for (uint8_t i = 0; i < PAGE_COUNT; i++)
      lv_obj_set_style_bg_color(gauges[g].dots[i], lv_color_hex(i == positionOf(g) ? th.fg : th.dotOff), 0);
}

// The next gauge after p in the chosen order that is switched on.
uint8_t nextShown(uint8_t p) {
  return visibleFrom(settings().order[(positionOf(p) + 1) % PAGE_COUNT]);
}

// `remember` is for a page the person chose by tapping. The rotation and a
// warning's jump don't count: that would write flash every few seconds, and
// leave the gauge starting on whatever last warned.
void showPage(uint8_t p, bool remember = false) {
  page = p;
  shownAt = millis();
  lv_scr_load(screenFor(p));
  obd_setFocus(p < PAGE_COUNT ? gauges[p].cfg->focus : Focus::None);

  if (!remember || p == PAGE_SETTINGS || settings().startPage != START_LAST) return;
  Preferences prefs;
  prefs.begin("gauge", false);
  prefs.putUChar("page", p);
  prefs.end();
}

}  // namespace

// Builds every screen from the current theme. The readings (peaks, lows,
// maximums) live outside the screens, so a rebuild keeps them.
static void buildScreens() {
  gauges[PAGE_BOOST] = makeGauge(BOOST);
  gauges[PAGE_COOLANT] = makeGauge(COOLANT);
  gauges[PAGE_OIL] = makeGauge(OIL);
  gauges[PAGE_INTAKE] = makeGauge(INTAKE);
  gauges[PAGE_VOLTS] = makeGauge(VOLTS);
  gauges[PAGE_SPEED] = makeGauge(SPEED);
  gauges[PAGE_TACH] = makeGauge(TACH);
  gauges[PAGE_FUEL] = makeGauge(FUEL);
  gauges[PAGE_TILT] = makeTilt(TILT);
  gauges[PAGE_ALTITUDE] = makeGauge(ALTITUDE);
  gauges[PAGE_ECONOMY] = makeGauge(ECONOMY);
  gauges[PAGE_TURN] = makeGauge(TURN);
  gauges[PAGE_CORNER] = makeGauge(CORNER);
  gauges[PAGE_ACCEL] = makeGauge(ACCEL);
  makeSettings();
  makeFaultAlert();
  makeUpdateOverlay();
  for (uint8_t i = 0; i < PAGE_COUNT; i++) addPageDots(gauges[i].screen, gauges[i].dots, PAGE_COUNT);
  updateDots();
}

void ui_init() {
  setTheme(settings().lightTheme);
  for (float &e : extreme) e = NAN;
  for (float &e : extremeLow) e = NAN;
  {   // peaks used to be saved; they start fresh each time now
    Preferences prefs;
    prefs.begin("gauge", false);
    prefs.remove("peaks");
    prefs.end();
  }
  buildScreens();

  uint8_t start = settings().startPage;
  if (start == START_LAST) {
    Preferences prefs;
    prefs.begin("gauge", true);
    start = prefs.getUChar("page", PAGE_BOOST);
    prefs.end();
  }
  showPage(visibleFrom(start < PAGE_COUNT ? start : PAGE_BOOST));
}

// Light or dark changed: tear the screens down and build them again in the new
// colours, on the page that was up.
static void rebuildForTheme() {
  setTheme(settings().lightTheme);
  lv_obj_t *hold = lv_obj_create(nullptr);   // something to stand on while the real screens go
  lv_obj_set_style_bg_color(hold, lv_color_hex(th.bg), 0);
  lv_scr_load(hold);
  const float high = face.pitchHigh, low = face.pitchLow;
  for (uint8_t i = 0; i < PAGE_COUNT; i++) lv_obj_del(gauges[i].screen);
  lv_obj_del(settingsPage.screen);
  lv_obj_del(updateOverlay.panel);
  lv_obj_del(fault.panel);
  lv_obj_del(fault.tag);
  buildScreens();
  face.pitchHigh = high, face.pitchLow = low;
  face.shownRoll = face.shownPitch = face.shownMax = face.shownWarn = INT_MIN;   // new objects, so draw them all
  updateOverlay.shown = -1;
  toastColor = th.fg;
  lv_scr_load(screenFor(page));
  lv_obj_del(hold);
}

// The clinometer only counts as warning once it has stayed past a limit for a
// moment: picking the gauge up, or a hard corner, swings it past 25 degrees for
// an instant and shouldn't pull the screen over.
static constexpr uint32_t TILT_WARN_MS = 500;
static bool tiltWarning = false;
static uint32_t tiltOverSince = 0;

static void checkTiltWarning(const Tilt &lean, const Settings &s) {
  const bool over = lean.ok && lean.calibrated && (fabsf(lean.roll) >= s.rollWarnDeg || fabsf(lean.pitch) >= s.pitchWarnDeg);
  if (!over) {
    tiltOverSince = 0;
    tiltWarning = false;
    return;
  }
  if (!tiltOverSince) tiltOverSince = millis();
  tiltWarning = millis() - tiltOverSince >= TILT_WARN_MS;
}

// The pages the board reads off its own motion sensor: they need the level
// calibration, and nothing from the car.
static bool fromSensors(uint8_t p) {
  return p == PAGE_TILT || p == PAGE_TURN || p == PAGE_CORNER || p == PAGE_ACCEL;
}

// Whether a gauge's reading is fresh and past its warning threshold.
static bool warning(uint8_t p, const Telemetry &t, const Settings &s) {
  switch (p) {
    case PAGE_BOOST: return fresh(t.boostAt) && t.boostPsi >= s.boostWarnPsi;
    case PAGE_COOLANT: return fresh(t.coolantAt) && t.coolantF >= s.coolantWarnF;
    case PAGE_OIL: return fresh(t.oilAt) && t.oilF >= s.oilWarnF;
    case PAGE_INTAKE: return fresh(t.intakeAt) && t.intakeF >= s.intakeWarnF;
    case PAGE_VOLTS: return fresh(t.voltsAt) && (t.volts < s.voltsLowWarn || t.volts > s.voltsHighWarn);
    case PAGE_SPEED: return fresh(t.speedAt) && t.speedMph >= s.speedWarnMph;
    case PAGE_TACH: return fresh(t.rpmAt) && t.rpm >= s.rpmWarn;
    case PAGE_FUEL: return fresh(t.fuelAt) && t.fuelPct < s.fuelWarnPct;
    case PAGE_TILT: return tiltWarning;
  }
  return false;
}

// A gauge that goes into warning comes up on screen, and while any is in
// warning the auto-rotate waits. A warning counts as over only once it has
// stayed clear for ALARM_CLEAR_MS, so a reading hovering at its threshold
// doesn't keep pulling the screen back. Returns whether any warning is live.
static constexpr uint32_t ALARM_CLEAR_MS = 3000;
static constexpr uint32_t STARTUP_GRACE_MS = 20000;
static bool warned[PAGE_COUNT];
static uint32_t clearSince[PAGE_COUNT];
// Where the screen was when a warning pulled it away, so it can go back once every
// warning has cleared (unless you have moved on yourself in the meantime).
static constexpr uint8_t NO_PAGE = 255;
static uint8_t pageBeforeWarning = NO_PAGE, warningPage = NO_PAGE;
// A new warning holds the rotation for this long (when the setting says to stay), then it carries on
// even if the gauge is still warning, so a reading that never clears can't freeze the screen.
static constexpr uint32_t WARN_HOLD_MS = 10000;
static uint32_t warnHoldUntil = 0;

static bool checkAlarms(const Telemetry &t, const Settings &s) {
  bool any = false;
  for (uint8_t i = 0; i < PAGE_COUNT; i++) {
    // A gauge that is switched off stays off unless the setting lets it
    // through, and the first few seconds are skipped: starting the engine drags the battery down and would pull the
    // screen to the battery gauge every time.
    if ((shown(i) || s.warnHidden) && (s.alertMask >> i & 1) && millis() > STARTUP_GRACE_MS && warning(i, t, s)) {
      clearSince[i] = 0;
      if (!warned[i]) {
        warned[i] = true;
        warnHoldUntil = millis() + WARN_HOLD_MS;
        if (page != PAGE_SETTINGS && page != i) {
          if (pageBeforeWarning == NO_PAGE) pageBeforeWarning = page;
          warningPage = i;
          showPage(i);
        }
      }
    } else if (warned[i]) {
      if (!clearSince[i]) clearSince[i] = millis();
      else if (millis() - clearSince[i] >= ALARM_CLEAR_MS) warned[i] = false;
    }
    any |= warned[i];
  }
  if (!any && pageBeforeWarning != NO_PAGE) {
    // Back to what was on screen before, if the warning page is still the one up.
    if (page == warningPage) showPage(shown(pageBeforeWarning) ? pageBeforeWarning : visibleFrom(pageBeforeWarning));
    pageBeforeWarning = warningPage = NO_PAGE;
  }
  return any;
}

// Keeps each tracking gauge's needle where its extreme is; with none yet it rests at the start of the scale
// (at zero for the two-sided ones, which start from level).
static void moveExtremeNeedles() {
  for (uint8_t i = 0; i < PAGE_COUNT; i++) {
    Gauge &g = gauges[i];
    if (!g.cfg->track || !g.meter) continue;
    const float rest = g.cfg->track == 2 ? 0.0f : (float)g.cfg->min;
    auto place = [&](lv_meter_indicator_t *needle, int32_t &was, float value) {
      const float v = isnan(value) ? rest : constrain(value, (float)g.cfg->min, (float)g.cfg->max);
      const int32_t at = lroundf(v * g.cfg->mul);
      if (at == was) return;
      lv_meter_set_indicator_value(g.meter, needle, at);
      was = at;
    };
    place(g.peakNeedle, g.peakAt, extreme[i]);
    if (g.lowNeedle) place(g.lowNeedle, g.lowAt, extremeLow[i]);
  }
}

// A gauge's reading, and whether it is fresh.
static bool reading(uint8_t p, const Telemetry &t, float &v) {
  uint32_t at = 0;
  switch (p) {
    case PAGE_BOOST: v = t.boostPsi, at = t.boostAt; break;
    case PAGE_COOLANT: v = t.coolantF, at = t.coolantAt; break;
    case PAGE_OIL: v = t.oilF, at = t.oilAt; break;
    case PAGE_INTAKE: v = t.intakeF, at = t.intakeAt; break;
    case PAGE_VOLTS: v = t.volts, at = t.voltsAt; break;
    case PAGE_SPEED: v = t.speedMph, at = t.speedAt; break;
    case PAGE_TACH: v = t.rpm, at = t.rpmAt; break;
    case PAGE_FUEL: v = t.fuelPct, at = t.fuelAt; break;
    case PAGE_ECONOMY: {   // miles per gallon, eased so it doesn't leap about; blank when stopped or no fuel reading
      static float eased = NAN;
      const uint32_t stamp = t.fuelRateAt && t.speedAt ? (t.fuelRateAt < t.speedAt ? t.fuelRateAt : t.speedAt) : 0;
      if (!fresh(stamp) || t.speedMph < 2.0f) {
        eased = NAN;
        return false;
      }
      const float gph = t.fuelLph / 3.785f;
      const float raw = gph > 0.05f ? fminf(50.0f, t.speedMph / gph) : 50.0f;   // coasting on a closed throttle burns nothing
      eased = isnan(eased) ? raw : eased + (raw - eased) * 0.06f;
      v = eased;
      return true;
    }
    case PAGE_ALTITUDE:   // the car updates its barometer slowly, so a reading is held rather than going stale
      v = t.altitudeFt;
      at = t.altitudeAt && (t.state == ObdState::Live || t.state == ObdState::Simulated) ? millis() : 0;
      break;
    case PAGE_TILT: {   // the dial reads roll; pitch is read where the window is drawn
      const Tilt lean = imu_tilt();
      v = lean.roll;
      at = lean.ok && lean.calibrated ? millis() : 0;   // read afresh every frame, so a reading is never stale
      break;
    }
    case PAGE_TURN:     // off the board's own sensors, so the car need not be answering
    case PAGE_CORNER:
    case PAGE_ACCEL: {
      const Tilt lean = imu_tilt();
      v = p == PAGE_TURN ? lean.turnRate : p == PAGE_CORNER ? lean.latG : lean.accelG;
      at = lean.ok && lean.calibrated ? millis() : 0;
      break;
    }
  }
  return fresh(at);
}

void ui_update(const Telemetry &t) {
  const Settings &s = settings();
  showUpdate(webconfig_updatePercent());
  // Wi-Fi went off by itself (web page button or idle timeout): back to the gauges.
  // Starting is not off: the radio handover takes a few seconds, and this page
  // is what reports it, so leaving would take the message away before it could
  // be read -- and nothing would bring the page back when the access point came
  // up. A failure holds the page for a few seconds for the same reason.
  if (page == PAGE_SETTINGS && !webconfig_active() && !webconfig_starting() &&
      !(webconfig_failed() && millis() - shownAt < 4000))
    showPage(visibleFrom(returnPage));
  const Tilt lean = imu_tilt();
  checkTiltWarning(lean, s);
  const bool alarmed = checkAlarms(t, s);
  if (s.autoRotate && !(alarmed && s.stayOnWarning && (int32_t)(warnHoldUntil - millis()) > 0) && page != PAGE_SETTINGS && millis() - shownAt >= (uint32_t)(s.autoRotateSecs * 1000)) showPage(nextShown(page));
  const bool live = t.state == ObdState::Live || t.state == ObdState::Simulated;
  updateFaultAlert(t, live);
  for (uint8_t i = 0; i < PAGE_COUNT; i++) {
    float v;
    // Battery voltage is read by the adapter itself, so it counts without the engine answering.
    // The clinometer's sensor is on the board, so it counts without the car answering.
    if (!gauges[i].cfg->track || !(live || i == PAGE_VOLTS || fromSensors(i)) || !reading(i, t, v)) continue;
    const int8_t dir = gauges[i].cfg->track;
    if (dir == 2) {   // both ends, measured from level
      extreme[i] = isnan(extreme[i]) ? fmaxf(0, v) : fmaxf(extreme[i], v);
      extremeLow[i] = isnan(extremeLow[i]) ? fminf(0, v) : fminf(extremeLow[i], v);
      continue;
    }
    if (isnan(extreme[i]) || (dir > 0 ? v > extreme[i] : v < extreme[i])) {
      extreme[i] = v;
    }
  }
  moveExtremeNeedles();
  const bool leanOk = lean.ok && lean.calibrated;
  if (leanOk) {   // pitch's furthest each way, from level
    face.pitchHigh = isnan(face.pitchHigh) ? fmaxf(0, lean.pitch) : fmaxf(face.pitchHigh, lean.pitch);
    face.pitchLow = isnan(face.pitchLow) ? fminf(0, lean.pitch) : fminf(face.pitchLow, lean.pitch);
  }

  if (page == PAGE_SETTINGS) {
    updateSettings();
    return;
  }

  char buf[40];
  const char *status = statusFor(t, buf, sizeof buf);
  char held[32];
  const Gauge &g = gauges[page];
  if (fromSensors(page)) {   // the sensor's state, then how far it has gone each way
    held[0] = 0;
    if (!lean.ok) status = "Motion sensor not found";
    else if (!lean.calibrated) status = "Set level on the Wi-Fi page";
    else if (!isnan(extreme[page])) {
      const float lo = -extremeLow[page], hi = extreme[page];
      switch (page) {
        case PAGE_TILT: snprintf(held, sizeof held, "L %d R %d  DN %d UP %d", (int)lroundf(lo), (int)lroundf(hi), (int)lroundf(-face.pitchLow), (int)lroundf(face.pitchHigh)); break;
        case PAGE_TURN: snprintf(held, sizeof held, "L %d  R %d", (int)lroundf(lo), (int)lroundf(hi)); break;
        case PAGE_CORNER: snprintf(held, sizeof held, "L %.2f  R %.2f", lo, hi); break;
        default: snprintf(held, sizeof held, "BRK %.2f  ACC %.2f", lo, hi); break;
      }
      status = held;
    } else {
      status = held;
    }
  } else if (page == PAGE_ECONOMY && live) {
    if (!t.economyOk) status = "Car doesn't report fuel use";
    else if (fresh(t.fuelRateAt)) {
      snprintf(held, sizeof held, "%.1f gal/h", t.fuelLph / 3.785f);
      status = held;
    }
  } else if (g.cfg->track && !isnan(extreme[page]) && (live || page == PAGE_VOLTS)) {
    char num[16];
    snprintf(num, sizeof num, g.cfg->fmt, extreme[page]);
    snprintf(held, sizeof held, "%s %s%s", g.cfg->track > 0 ? "PEAK" : "LOW", num, t.state == ObdState::Simulated ? "  (SIM)" : "");
    status = held;
  }
  float v = 0;
  const bool ok = reading(page, t, v);
  setGauge(gauges[page], ok, v, warning(page, t, s), status);
  if (page == PAGE_TILT) {
    char num[8];
    snprintf(num, sizeof num, "%.0f", roundf(lean.pitch) + 0.0f);
    setText(face.pitch, leanOk ? num : "--");
    setColor(face.pitch, leanOk && fabsf(lean.pitch) >= s.pitchWarnDeg ? RED : th.light ? th.fg : TEXT_PEACH);
    setColor(gauges[page].value, leanOk && fabsf(lean.roll) >= s.rollWarnDeg ? RED : th.light ? th.fg : TEXT_MINT);   // each number warns on its own
    updateFace(leanOk ? lean.roll : 0, leanOk ? lean.pitch : 0, isnan(face.pitchHigh) ? 0 : face.pitchHigh, isnan(face.pitchLow) ? 0 : -face.pitchLow);
  }
}

void ui_applySettings() {
  if (th.light != settings().lightTheme) rebuildForTheme();
  for (uint8_t i = 0; i < PAGE_COUNT; i++) applyBands(gauges[i]);
  updateDots();
  face.shownWarn = INT_MIN;   // redraw the pitch ladder's red lines at the new limit
  if (page != PAGE_SETTINGS && !shown(page) && !(settings().warnHidden && warned[page])) showPage(visibleFrom(page));   // the page on screen was just switched off
}

void ui_nextPage() {
  if (page == PAGE_SETTINGS || dismissFaultAlert()) return;
  cameFrom = page;
  showPage(nextShown(page), true);
}

// While the gauges are cycling, a tap stops it on the gauge in front of you; with it off, a tap moves on.
void ui_tap() {
  if (page == PAGE_SETTINGS || dismissFaultAlert()) return;
  if (!settings().autoRotate) {
    ui_nextPage();
    return;
  }
  cameFrom = page;   // a double tap that follows then finds nothing to undo
  Settings s = settings();
  s.autoRotate = false;
  settings_stage(s);
  toastText = "Auto-rotate off";
  toastColor = RED;
  toastUntil = millis() + 3000;
}

// Two quick taps: the first already moved on a page, so go back to where it
// started, then flip auto-rotate and say so on the status line for a moment.
void ui_doubleTap() {
  if (page == PAGE_SETTINGS || dismissFaultAlert()) return;
  showPage(cameFrom);
  Settings s = settings();
  s.autoRotate = !s.autoRotate;
  settings_stage(s);
  toastText = s.autoRotate ? "Auto-rotate on" : "Auto-rotate off";
  toastColor = s.autoRotate ? TEXT_GREEN : RED;
  toastUntil = millis() + 3000;
}

// Swipe up for brighter, down for dimmer, one preset at a time. It goes through
// the same staging as the web page, so the level is saved and the page shows it.
void ui_brightness(int dir) {
  if (page == PAGE_SETTINGS) return;
  static const uint8_t steps[] = {5, 20, 40, 60, 80, 100};
  Settings s = settings();
  int pick = -1;
  for (int i = 0; i < (int)(sizeof steps); i++) {
    if (dir > 0 && steps[i] > s.backlight) { pick = i; break; }
    if (dir < 0 && steps[i] < s.backlight) pick = i;
  }
  if (pick >= 0) {
    s.backlight = steps[pick];
    settings_stage(s);
  }
  static char text[24];
  snprintf(text, sizeof text, "Brightness %u%%", pick >= 0 ? s.backlight : settings().backlight);
  toastText = text;
  toastColor = th.fg;
  toastUntil = millis() + 3000;
}

// A press held for a moment switches between the dark and light themes. The
// choice is saved like any other setting, so the Wi-Fi page's checkbox follows it.
void ui_hold() {
  if (page == PAGE_SETTINGS) return;
  Settings s = settings();
  s.lightTheme = !s.lightTheme;
  settings_stage(s);
  toastText = s.lightTheme ? "Light" : "Dark";
  toastColor = s.lightTheme ? 0x000000 : WHITE;
  toastUntil = millis() + 3000;
}

// Hold on any gauge opens the Wi-Fi page and starts the access point; hold on
// the Wi-Fi page stops it and goes back.
void ui_longPress() {
  if (page == PAGE_SETTINGS) {
    webconfig_stop();
    showPage(visibleFrom(returnPage));
    return;
  }
  webconfig_start();   // asks; the radio handover takes a few seconds
  returnPage = page;
  showPage(PAGE_SETTINGS);
}
