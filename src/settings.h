#pragma once

#include <stdint.h>

// Everything the Wi-Fi settings page can change. The compile-time values in
// config.h are the defaults; what's here is what's actually in force, loaded
// from NVS at boot.
//
// Reads happen on the UI task, writes on the web server's task, so the web
// side stages a whole struct and the UI task swaps it in at a safe point
// (settings_apply) rather than editing fields underneath a running frame.
constexpr int GAUGE_PAGES = 14;            // keep in step with the page list in ui.cpp and webpage.cpp
constexpr int MAX_GAUGES = 16;             // room in the saved order, so adding a gauge doesn't change the layout

// Gauges with nothing to warn about, so the settings page draws them no "warns
// at" and no Alert box, and their alert bits are simply left set: altitude,
// fuel economy, turn rate, cornering and acceleration. A warning on any of the
// last three would pull the screen over mid-corner or mid-stop, which is the
// last moment anyone should be looking at it.
constexpr uint16_t NO_WARNING_PAGES = (1u << 9) | (1u << 10) | (1u << 11) | (1u << 12) | (1u << 13);

struct Settings {
  uint8_t backlight;  // percent

  float boostWarnPsi;
  float coolantWarnF;
  float oilWarnF;
  float intakeWarnF;
  float voltsLowWarn;
  float voltsHighWarn;

  bool autoRotate;      // step through the gauges on a timer
  float autoRotateSecs;  // seconds each gauge stays up

  uint16_t pageMask;  // bit per gauge page, in the order of the pages in ui.cpp: set = shown
  uint8_t startPage;  // the page to come up on at power-up, or START_LAST for the last one tapped to

  float speedWarnMph;
  float rpmWarn;
  float fuelWarnPct;  // warns below this
  float rollWarnDeg;   // clinometer: warns at this much lean either way
  float pitchWarnDeg;  // and at this much nose up or down

  bool warnHidden;     // a gauge that is switched off still comes up when it warns
  uint8_t order[MAX_GAUGES];  // the gauges in the order the screen steps through them; the first GAUGE_PAGES are a permutation of 0..GAUGE_PAGES-1

  uint16_t alertMask;   // bit per gauge page: set = its warning pulls the screen over (clear = it only turns red)
  bool stayOnWarning;   // true: auto-rotate waits while a gauge warns; false: it carries on
  bool lightTheme;      // white background with black numbers and needles; a press and hold on a gauge flips it
};

constexpr uint8_t START_LAST = 255;

// The gauges, in the order of the pages in ui.cpp. Shared so the settings page
// and the serial console name them the same way.
extern const char *const PAGE_NAMES[GAUGE_PAGES];

Settings settings_defaults();
const Settings &settings();  // current values; safe to read every frame

void settings_load();               // call once, before anything reads settings()
Settings settings_clean(const Settings &s);  // a copy with every value clamped, as settings_stage would keep it
void settings_stage(const Settings &s);  // from the web task; clamped here
bool settings_apply();              // UI task: adopts and persists staged values
