// Drives the real src/console.cpp on the Mac: feeds it the characters a
// terminal would send, prints what it answers, and checks what the settings
// ended up as. The parser is the part worth testing and it needs no hardware,
// so this runs without flashing anything.
//
//   tools/consoletest/build.sh

#include <stdio.h>
#include <string.h>

#include <string>

#include <Arduino.h>

#include "config.h"
#include "console.h"
#include "fw_version.h"   // declares FW_VERSION extern, so the definition below is the one console.cpp links to
#include "imu.h"
#include "obd.h"
#include "settings.h"
#include "webconfig.h"

// ---- what the console reads off the rest of the firmware --------------------

const char *const FW_VERSION = "consoletest";
const char *fw_lastRestart() { return "power on"; }
extern "C" uint32_t millis() { return 125000; }   // 2m 5s up, so ages read as something

float board_batteryVolts() { return 4.07f; }

Telemetry obd_snapshot() {
  Telemetry t;
  t.state = ObdState::Live;
  snprintf(t.adapter, sizeof t.adapter, "OBDLink CX");
  t.boostPsi = 7.4f, t.coolantF = 196, t.oilF = 212, t.intakeF = 88, t.volts = 14.1f;
  t.rpm = 2450, t.speedMph = 61, t.fuelPct = 43, t.altitudeFt = 1120;
  t.boostAt = t.coolantAt = t.oilAt = t.voltsAt = t.rpmAt = t.speedAt = t.fuelAt = 124500;
  t.altitudeAt = 121000;   // the car updates the barometer slowly
  t.intakeAt = 0;          // never read, to see how that prints
  t.faultAt = 124000, t.dtcCount = 1;
  snprintf(t.dtcCodes, sizeof t.dtcCodes, "P0301");
  return t;
}
void obd_setFocus(Focus) {}

Tilt imu_tilt() {
  Tilt t;
  t.ok = true, t.calibrated = false, t.roll = -1.4f, t.pitch = 2.8f;
  return t;
}
bool levelAsked = false;
void imu_requestLevel() { levelAsked = true; }

// Starting is asynchronous on the gauge: the BLE radio is handed over first.
// Model that here, so the console's "starting" path is the one under test.
bool wifiUp = false, wifiStarting = false;
void webconfig_start() { wifiStarting = !wifiUp; }
void webconfig_stop() { wifiUp = wifiStarting = false; }
bool webconfig_active() { return wifiUp; }
bool webconfig_starting() { return wifiStarting; }
bool webconfig_failed() { return false; }
void wifiFinishStarting() { wifiStarting = false, wifiUp = true; }   // what the server task would do
bool webconfig_waitingForClient() { return false; }
int webconfig_updatePercent() { return -1; }
uint32_t webconfig_secondsLeft() { return 9 * 60 + 12; }
const char *webconfig_ssid() { return "OutbackGauge"; }
const char *webconfig_password() { return "gaugeAB12"; }
const char *webconfig_url() { return "http://192.168.4.1"; }

// ---- the harness -----------------------------------------------------------

int failures = 0;

void check(const char *what, bool ok) {
  if (!ok) failures++;
  printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
}

// One line, the way a terminal sends it: character by character, ending in CR.
// Then what loop() does, so a staged change is in force before the next line.
void send(const char *cmd) {
  Serial.feed(std::string(cmd) + "\r");
  while (Serial.available()) {
    console_poll();
    settings_apply();
  }
}

int main() {
  settings_load();   // nothing saved in the shim, so this is the factory state
  Serial.quiet = false;
  console_begin();

  send("help");
  send("get coolant");
  send("set coolant 225");
  check("coolant took the value", settings().coolantWarnF == 225);

  send("set cool 999");
  check("coolant clamped to its top", settings().coolantWarnF == 260);
  send("set cool 225");

  send("set backl 60");
  check("an abbreviated key lands", settings().backlight == 60);
  send("set backlight 2");
  check("backlight clamped to its floor", settings().backlight == 5);
  send("set backlight 70");

  send("set theme light");
  check("theme switched", settings().lightTheme);
  send("set rotate off");
  check("auto-rotate off", !settings().autoRotate);
  send("set rotate-secs 4.5");
  check("rotate seconds took", settings().autoRotateSecs == 4.5f);

  send("set shown -altitude");
  check("altitude dropped out of the rotation", !(settings().pageMask >> 9 & 1));
  send("set shown +alt");
  check("and came back", settings().pageMask >> 9 & 1);
  send("set shown boost, coolant, oil temperature");
  check("a list replaces the lot", settings().pageMask == 0x007);
  send("set shown all");

  send("set alerts none");
  check("the gauges that never warn keep their bits", settings().alertMask == NO_WARNING_PAGES);
  send("set alerts all");

  send("set start fuel");
  check("start is fuel, not fuel economy", settings().startPage == 7);
  send("set start last");
  check("start is back to the last gauge", settings().startPage == START_LAST);

  send("set order boost,coolant");
  check("a short order is refused", settings().order[0] == settings_defaults().order[0]);   // still the alphabetical default
  send("set order boost,coolant,oil,intake,battery,speed,tach,fuel,clinometer,altitude,fuel economy,turn rate,cornering,acceleration");
  check("a whole order lands", settings().order[0] == 0 && settings().order[GAUGE_PAGES - 1] == GAUGE_PAGES - 1);

  send("pages");
  send("status");
  send("wifi");
  send("wifi on");
  check("wifi was asked to start", webconfig_starting() && !webconfig_active());
  send("wifi");
  wifiFinishStarting();
  send("wifi");
  check("wifi came up", webconfig_active());
  send("wifi off");
  check("wifi went away", !webconfig_active() && !webconfig_starting());
  send("level");
  check("level was asked for", levelAsked);

  send("get volts-low");
  send("set volts-low 15");
  check("the low warning is held to its own range", settings().voltsLowWarn == 14);
  send("set volts-high 13");
  send("set volts-low 14");
  check("and pushed under the high one when that is low too", settings().voltsLowWarn == 12.5f);

  // Things typed wrong.
  send("set nonsense 1");
  send("set s 1");
  send("set coolant warm");
  send("set shown nothing");
  send("frobnicate");
  send("s");
  send("");
  send("get");

  send("defaults");
  check("defaults restored", settings().coolantWarnF == COOLANT_WARN_F && !settings().lightTheme);

  printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
  return failures ? 1 : 0;
}
