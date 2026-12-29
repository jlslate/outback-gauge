#include "console.h"

#include <Arduino.h>
#include <stddef.h>

#include "board.h"
#include "config.h"
#include "fw_version.h"
#include "imu.h"
#include "obd.h"
#include "settings.h"
#include "webconfig.h"

#if SERIAL_CONSOLE

namespace {

// Altitude and fuel economy warn of nothing, so their alert bits stay set; the
// Wi-Fi form leaves them out of its checkbox list for the same reason.
constexpr uint16_t NO_WARNING = 3u << 9;
constexpr uint16_t ALL_PAGES = (1u << GAUGE_PAGES) - 1;

// Long enough for the widest value: every gauge name in one list.
constexpr size_t VALUE_MAX = 220;

// ---- the settings `get` and `set` reach ------------------------------------

enum class Kind : uint8_t { Percent, Number, Flag, Theme, Mask, Start, Order };

struct Field {
  const char *key;
  Kind kind;
  uint16_t off;   // into Settings
  float lo, hi;   // the range sanitize() keeps, or 0,0 where it clamps some other way
  uint8_t dec;    // decimals to print
  const char *note;
};

#define AT(member) (uint16_t) offsetof(Settings, member)

const Field FIELDS[] = {
    {"backlight", Kind::Percent, AT(backlight), 5, 100, 0, "screen brightness, percent"},
    {"boost", Kind::Number, AT(boostWarnPsi), 0, 20, 1, "boost warns at or above, psi"},
    {"coolant", Kind::Number, AT(coolantWarnF), 150, 260, 0, "coolant warns at or above, F"},
    {"oil", Kind::Number, AT(oilWarnF), 180, 300, 0, "oil temperature warns at or above, F"},
    {"intake", Kind::Number, AT(intakeWarnF), 60, 200, 0, "intake air warns at or above, F"},
    {"volts-low", Kind::Number, AT(voltsLowWarn), 10, 14, 1, "battery warns at or below, volts"},
    {"volts-high", Kind::Number, AT(voltsHighWarn), 13, 16, 1, "battery warns at or above, volts"},
    {"speed", Kind::Number, AT(speedWarnMph), 20, 160, 0, "speed warns at or above, mph"},
    {"rpm", Kind::Number, AT(rpmWarn), 3000, 7000, 0, "the tachometer warns at or above"},
    {"fuel", Kind::Number, AT(fuelWarnPct), 5, 50, 0, "fuel warns at or below, percent"},
    {"roll", Kind::Number, AT(rollWarnDeg), 5, 45, 0, "clinometer warns at this much lean, degrees"},
    {"pitch", Kind::Number, AT(pitchWarnDeg), 5, 45, 0, "clinometer warns at this much nose up or down"},
    {"rotate", Kind::Flag, AT(autoRotate), 0, 0, 0, "step through the gauges on a timer"},
    {"rotate-secs", Kind::Number, AT(autoRotateSecs), 1, 60, 1, "seconds each gauge stays up"},
    {"start", Kind::Start, AT(startPage), 0, 0, 0, "the gauge at power-up, or `last`"},
    {"shown", Kind::Mask, AT(pageMask), 0, 0, 0, "the gauges in the rotation"},
    {"alerts", Kind::Mask, AT(alertMask), 0, 0, 0, "gauges whose warning pulls the screen over"},
    {"order", Kind::Order, AT(order), 0, 0, 0, "the order the screen steps through them"},
    {"warn-hidden", Kind::Flag, AT(warnHidden), 0, 0, 0, "a hidden gauge still comes up when it warns"},
    {"stay-on-warning", Kind::Flag, AT(stayOnWarning), 0, 0, 0, "auto-rotate waits while a gauge warns"},
    {"theme", Kind::Theme, AT(lightTheme), 0, 0, 0, "`light` or `dark`"},
};
constexpr int FIELD_COUNT = (int)(sizeof FIELDS / sizeof FIELDS[0]);

uint8_t *fieldAt(Settings &s, const Field &f) { return (uint8_t *)&s + f.off; }
const uint8_t *fieldAt(const Settings &s, const Field &f) { return (const uint8_t *)&s + f.off; }

// memcpy rather than a cast through uint8_t*: the offsets are aligned, but the
// cast is the kind of thing -O2 is allowed to take liberties with.
float getNum(const Settings &s, const Field &f) {
  float v;
  memcpy(&v, fieldAt(s, f), sizeof v);
  return v;
}
void setNum(Settings &s, const Field &f, float v) { memcpy(fieldAt(s, f), &v, sizeof v); }
uint16_t getMask(const Settings &s, const Field &f) {
  uint16_t v;
  memcpy(&v, fieldAt(s, f), sizeof v);
  return v;
}
void setMask(Settings &s, const Field &f, uint16_t v) { memcpy(fieldAt(s, f), &v, sizeof v); }

// ---- reading what was typed ------------------------------------------------

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

// Case, spaces, hyphens and underscores drop out, so "oiltemp", "Oil
// temperature" and "oil_temp" all land on the same gauge, and "voltslow" on
// the same setting as "volts-low".
void normalize(const char *s, char *out, size_t n) {
  size_t k = 0;
  for (; *s && k + 1 < n; s++)
    if (*s != ' ' && *s != '\t' && *s != '-' && *s != '_') out[k++] = lower(*s);
  out[k] = 0;
}

// The index in `names`, -1 for nothing like it, -2 for something that fits
// more than one. An exact name always wins, so "fuel" is fuel and not fuel economy.
int lookup(const char *const *names, int count, const char *word) {
  char want[32], have[32];
  normalize(word, want, sizeof want);
  if (!want[0]) return -1;
  const size_t len = strlen(want);
  int hit = -1, hits = 0;
  for (int i = 0; i < count; i++) {
    normalize(names[i], have, sizeof have);
    if (!strcmp(have, want)) return i;
    if (!strncmp(have, want, len)) hit = i, hits++;
  }
  return hits == 1 ? hit : hits ? -2 : -1;
}

int findField(const char *word) {
  const char *keys[FIELD_COUNT];
  for (int i = 0; i < FIELD_COUNT; i++) keys[i] = FIELDS[i].key;
  return lookup(keys, FIELD_COUNT, word);
}

// A gauge by number or by name.
int findGauge(const char *word) {
  if (*word >= '0' && *word <= '9') {
    char *end;
    const long v = strtol(word, &end, 10);
    return !*end && v >= 0 && v < GAUGE_PAGES ? (int)v : -1;
  }
  return lookup(PAGE_NAMES, GAUGE_PAGES, word);
}

// Cuts the first word off `s`, leaving it on the rest; an empty string at the end.
char *word(char *&s) {
  while (*s == ' ' || *s == '\t') s++;
  char *start = s;
  while (*s && *s != ' ' && *s != '\t') s++;
  if (*s) *s++ = 0;
  while (*s == ' ' || *s == '\t') s++;
  return start;
}

// The next comma-separated item, trimmed.
char *item(char *&s) {
  while (*s == ' ' || *s == ',') s++;
  char *start = s, *end = s;
  while (*s && *s != ',') s++;
  end = s;
  if (*s) *s++ = 0;
  while (end > start && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
  return start;
}

bool parseFlag(const char *w, bool &out) {
  char n[12];
  normalize(w, n, sizeof n);
  if (!strcmp(n, "on") || !strcmp(n, "yes") || !strcmp(n, "true") || !strcmp(n, "1")) return out = true;
  if (!strcmp(n, "off") || !strcmp(n, "no") || !strcmp(n, "false") || !strcmp(n, "0")) {
    out = false;
    return true;
  }
  return false;
}

bool parseNumber(const char *w, float &out) {
  char *end;
  const double v = strtod(w, &end);
  while (*end == ' ') end++;
  if (end == w || *end) return false;
  out = (float)v;
  return true;
}

// `all`, `none`, a hex value like 0x3FF, or a list of gauges. A list that
// starts with + or - adds to or takes from what is set now, so one gauge can be
// turned on without naming the other ten.
bool parseMask(const char *value, uint16_t cur, uint16_t &out) {
  char buf[VALUE_MAX];
  snprintf(buf, sizeof buf, "%s", value);
  char *p = buf;
  while (*p == ' ') p++;

  char n[12];
  normalize(p, n, sizeof n);
  if (!strcmp(n, "all")) return out = ALL_PAGES, true;
  if (!strcmp(n, "none") || !strcmp(n, "off")) return out = 0, true;
  if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
    char *end;
    const unsigned long v = strtoul(p + 2, &end, 16);
    while (*end == ' ') end++;
    if (*end || v > ALL_PAGES) return false;
    out = (uint16_t)v;
    return true;
  }

  const char sign = (*p == '+' || *p == '-') ? *p++ : 0;
  uint16_t m = sign ? cur : 0;
  bool any = false;
  while (*p) {
    char *one = item(p);
    if (!*one) continue;
    const int g = findGauge(one);
    if (g < 0) {
      Serial.printf("%s: %s\n", one, g == -2 ? "fits more than one gauge" : "no gauge of that name");
      return false;
    }
    if (sign == '-') m &= ~(uint16_t)(1u << g);
    else m |= (uint16_t)(1u << g);
    any = true;
  }
  if (!any) return false;
  out = m;
  return true;
}

// ---- printing a value ------------------------------------------------------

void appendName(char *out, size_t n, int &k, const char *name, bool first) {
  const int room = (int)n - k;
  if (room <= 1) return;
  k += snprintf(out + k, (size_t)room, "%s%s", first ? "" : ", ", name);
}

void maskText(uint16_t m, char *out, size_t n) {
  int k = snprintf(out, n, "0x%03X  ", m);
  if (m == ALL_PAGES) {
    snprintf(out + k, n - (size_t)k, "all");
    return;
  }
  if (!m) {
    snprintf(out + k, n - (size_t)k, "none");
    return;
  }
  bool first = true;
  for (int i = 0; i < GAUGE_PAGES; i++) {
    if (!(m >> i & 1)) continue;
    appendName(out, n, k, PAGE_NAMES[i], first);
    first = false;
  }
}

const char *gaugeName(uint8_t i) { return PAGE_NAMES[i < GAUGE_PAGES ? i : 0]; }

void formatValue(const Settings &s, const Field &f, char *out, size_t n) {
  const uint8_t *p = fieldAt(s, f);
  switch (f.kind) {
    case Kind::Percent: snprintf(out, n, "%u", (unsigned)*p); break;
    case Kind::Number: snprintf(out, n, "%.*f", f.dec, getNum(s, f)); break;
    case Kind::Flag: snprintf(out, n, "%s", *p ? "on" : "off"); break;
    case Kind::Theme: snprintf(out, n, "%s", *p ? "light" : "dark"); break;
    case Kind::Mask: maskText(getMask(s, f), out, n); break;
    case Kind::Start: snprintf(out, n, "%s", *p == START_LAST ? "last" : gaugeName(*p)); break;
    case Kind::Order: {
      int k = 0;
      out[0] = 0;
      for (int i = 0; i < GAUGE_PAGES; i++) appendName(out, n, k, gaugeName(s.order[i]), i == 0);
      break;
    }
  }
}

void printField(const Settings &s, const Field &f) {
  char v[VALUE_MAX];
  formatValue(s, f, v, sizeof v);
  Serial.printf("  %-16s %s\n", f.key, v);
}

// ---- commands --------------------------------------------------------------

struct Command {
  const char *name;
  const char *args;
  const char *help;
};

const Command COMMANDS[] = {
    {"help", "", "this list"},
    {"get", "[setting]", "every setting, or one of them with its range"},
    {"set", "<setting> <value>", "change one; it is saved and in force straight away"},
    {"pages", "", "the gauges: number, order and switches"},
    {"status", "", "link, readings, uptime, memory"},
    {"wifi", "[on|off]", "the settings access point"},
    {"level", "", "take the attitude the gauge is in now as level"},
    {"defaults", "", "every setting back to the built-in default"},
    {"reboot", "", "restart the gauge"},
};
constexpr int COMMAND_COUNT = (int)(sizeof COMMANDS / sizeof COMMANDS[0]);

void cmdHelp() {
  Serial.printf("Outback gauge  %s\n", FW_VERSION);
  for (int i = 0; i < COMMAND_COUNT; i++) {
    char use[40];
    snprintf(use, sizeof use, "%s %s", COMMANDS[i].name, COMMANDS[i].args);
    Serial.printf("  %-24s %s\n", use, COMMANDS[i].help);
  }
  Serial.println("A setting or gauge can be shortened to any unambiguous start: `set cool 225`.");
}

void cmdGet(const char *arg) {
  const Settings &s = settings();
  if (!*arg) {
    for (int i = 0; i < FIELD_COUNT; i++) printField(s, FIELDS[i]);
    return;
  }
  const int i = findField(arg);
  if (i < 0) {
    Serial.printf("%s: %s\n", arg, i == -2 ? "fits more than one setting" : "no setting of that name");
    return;
  }
  const Field &f = FIELDS[i];
  printField(s, f);
  Serial.printf("  %-16s %s\n", "", f.note);
  if (f.lo != f.hi) Serial.printf("  %-16s kept between %g and %g\n", "", f.lo, f.hi);
}

void cmdSet(char *arg) {
  char *key = word(arg);
  if (!*key || !*arg) {
    Serial.println("set <setting> <value>; `get` lists them");
    return;
  }
  const int i = findField(key);
  if (i < 0) {
    Serial.printf("%s: %s\n", key, i == -2 ? "fits more than one setting" : "no setting of that name");
    return;
  }
  const Field &f = FIELDS[i];
  Settings s = settings();

  switch (f.kind) {
    case Kind::Percent:
    case Kind::Number: {
      float v;
      if (!parseNumber(arg, v)) {
        Serial.printf("%s: %s is not a number\n", f.key, arg);
        return;
      }
      if (f.kind == Kind::Percent) *fieldAt(s, f) = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
      else setNum(s, f, v);
      break;
    }
    case Kind::Flag: {
      bool b;
      if (!parseFlag(arg, b)) {
        Serial.printf("%s: on or off, not %s\n", f.key, arg);
        return;
      }
      *fieldAt(s, f) = b ? 1 : 0;
      break;
    }
    case Kind::Theme: {
      char n[12];
      normalize(arg, n, sizeof n);
      bool b;
      if (!strcmp(n, "light")) b = true;
      else if (!strcmp(n, "dark")) b = false;
      else if (!parseFlag(arg, b)) {
        Serial.println("theme: light or dark");
        return;
      }
      *fieldAt(s, f) = b ? 1 : 0;
      break;
    }
    case Kind::Mask: {
      uint16_t m;
      if (!parseMask(arg, getMask(s, f), m)) {
        Serial.printf("%s: all, none, a list of gauges, or +gauge / -gauge to change one\n", f.key);
        return;
      }
      if (f.off == AT(alertMask)) m |= NO_WARNING;   // the two that never warn keep their bits
      setMask(s, f, m);
      break;
    }
    case Kind::Start: {
      char n[12];
      normalize(arg, n, sizeof n);
      if (!strcmp(n, "last")) {
        *fieldAt(s, f) = START_LAST;
        break;
      }
      const int g = findGauge(arg);
      if (g < 0) {
        Serial.printf("start: a gauge or `last`, not %s\n", arg);
        return;
      }
      *fieldAt(s, f) = (uint8_t)g;
      break;
    }
    case Kind::Order: {
      // Checked here rather than left to sanitize(), which answers anything
      // that isn't a permutation by quietly putting the default order back.
      uint8_t ord[GAUGE_PAGES];
      bool seen[GAUGE_PAGES] = {};
      int n = 0;
      while (*arg && n < GAUGE_PAGES) {
        char *one = item(arg);
        if (!*one) continue;
        const int g = findGauge(one);
        if (g < 0) {
          Serial.printf("%s: %s\n", one, g == -2 ? "fits more than one gauge" : "no gauge of that name");
          return;
        }
        if (seen[g]) {
          Serial.printf("order: %s is in the list twice\n", PAGE_NAMES[g]);
          return;
        }
        seen[g] = true;
        ord[n++] = (uint8_t)g;
      }
      if (n != GAUGE_PAGES || *arg) {
        Serial.printf("order: all %d gauges, once each, commas between them\n", GAUGE_PAGES);
        return;
      }
      memcpy(fieldAt(s, f), ord, sizeof ord);
      break;
    }
  }

  // What was asked for against what survives the clamp, so a silent correction
  // is reported rather than left to be discovered on the screen.
  const Settings cleaned = settings_clean(s);
  char want[VALUE_MAX], got[VALUE_MAX];
  formatValue(s, f, want, sizeof want);
  formatValue(cleaned, f, got, sizeof got);
  settings_stage(cleaned);
  if (strcmp(want, got) && f.lo != f.hi)
    Serial.printf("%s = %s   (%s is outside %g to %g)\n", f.key, got, want, f.lo, f.hi);
  else if (strcmp(want, got))
    Serial.printf("%s = %s   (%s needed a nudge: see `pages`)\n", f.key, got, want);
  else
    Serial.printf("%s = %s\n", f.key, got);
}

void cmdPages() {
  const Settings &s = settings();
  uint8_t place[GAUGE_PAGES];
  for (int i = 0; i < GAUGE_PAGES; i++) place[s.order[i] < GAUGE_PAGES ? s.order[i] : 0] = (uint8_t)i;
  Serial.println("   #  gauge              shown  alert  order");
  for (int i = 0; i < GAUGE_PAGES; i++) {
    const bool warns = !(NO_WARNING >> i & 1);
    Serial.printf("  %2d  %-18s %5s  %5s  %5d%s\n", i, PAGE_NAMES[i], s.pageMask >> i & 1 ? "yes" : "no",
                  !warns ? "-" : s.alertMask >> i & 1 ? "yes" : "no", place[i] + 1,
                  s.startPage == i ? "  <- start" : "");
  }
  if (s.startPage == START_LAST) Serial.println("  starts on the gauge it was last left on");
  Serial.println("  altitude and fuel economy have no warning, so they have no alert either");
}

void printReading(const char *name, float v, const char *unit, uint8_t dec, uint32_t at) {
  if (!at) {
    Serial.printf("  %-12s -\n", name);
    return;
  }
  char value[20];
  snprintf(value, sizeof value, "%.*f %s", dec, v, unit);
  Serial.printf("  %-12s %-10s %.1f s ago\n", name, value, (millis() - at) / 1000.0f);
}

// How much of the access point's window is left, rounded down: 9 min 12 s is
// nine minutes, not ten.
void windowLeft(char *out, size_t n) {
  const uint32_t secs = webconfig_secondsLeft();
  if (secs < 60) snprintf(out, n, "%lu s", (unsigned long)secs);
  else snprintf(out, n, "%lu min", (unsigned long)(secs / 60));
}

const char *linkText(ObdState st) {
  switch (st) {
    case ObdState::Scanning: return "looking for the adapter";
    case ObdState::Connecting: return "connecting";
    case ObdState::Initializing: return "setting the adapter up";
    case ObdState::NoEcu: return "adapter up, car not answering";
    case ObdState::Live: return "live";
    case ObdState::Simulated: return "simulated data";
    case ObdState::RadioOff: return "radio lent to the settings page";
  }
  return "?";
}

void cmdStatus() {
  const uint32_t up = millis() / 1000;
  Serial.printf("  firmware     %s\n", FW_VERSION);
  Serial.printf("  last restart %s\n", fw_lastRestart());
  Serial.printf("  uptime       %luh %02lum %02lus\n", (unsigned long)(up / 3600),
                (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
  Serial.printf("  memory       %u KB heap, %u KB PSRAM free\n", (unsigned)(ESP.getFreeHeap() / 1024),
                (unsigned)(ESP.getFreePsram() / 1024));
  Serial.printf("  charger      %.2f V   (the BAT pin: its float voltage unless a cell is fitted)\n",
                board_batteryVolts());

  const Telemetry t = obd_snapshot();
  Serial.printf("  link         %s%s%s\n", linkText(t.state), t.adapter[0] ? " via " : "", t.adapter);
  printReading("boost", t.boostPsi, "psi", 1, t.boostAt);
  printReading("coolant", t.coolantF, "F", 0, t.coolantAt);
  printReading("oil", t.oilF, "F", 0, t.oilAt);
  printReading("intake", t.intakeF, "F", 0, t.intakeAt);
  printReading("volts", t.volts, "V", 1, t.voltsAt);
  printReading("speed", t.speedMph, "mph", 0, t.speedAt);
  printReading("rpm", t.rpm, "", 0, t.rpmAt);
  printReading("fuel", t.fuelPct, "%", 0, t.fuelAt);
  printReading("altitude", t.altitudeFt, "ft", 0, t.altitudeAt);
  if (t.faultAt)
    Serial.printf("  faults       %s, %u stored%s%s%s%s\n", t.milOn ? "check engine lit" : "light off",
                  (unsigned)t.dtcCount, t.dtcCodes[0] ? ": " : "", t.dtcCodes,
                  t.pendingCodes[0] ? ", pending " : "", t.pendingCodes);

  const Tilt lean = imu_tilt();
  if (!lean.ok) Serial.println("  tilt         no IMU");
  else
    Serial.printf("  tilt         roll %+.1f, pitch %+.1f, turning %+.1f deg/s%s\n", lean.roll, lean.pitch,
                  lean.turnRate, lean.calibrated ? "" : "  (not levelled yet: run `level` parked on the flat)");

  if (webconfig_starting()) Serial.println("  wifi         starting (taking the radio off the adapter)");
  else if (webconfig_failed()) Serial.println("  wifi         the last attempt didn't come up");
  else if (!webconfig_active()) Serial.println("  wifi         off");
  else {
    char left[16];
    windowLeft(left, sizeof left);
    Serial.printf("  wifi         \"%s\" / %s on %s, %s left\n", webconfig_ssid(), webconfig_password(),
                  webconfig_url(), left);
  }
}

void cmdWifi(const char *arg) {
  char n[8];
  normalize(arg, n, sizeof n);
  if (!strcmp(n, "off")) {
    if (!webconfig_active()) {
      Serial.println("wifi is already off");
      return;
    }
    webconfig_stop();   // the server's own task notices within a few milliseconds
    Serial.println("wifi: stopping");
    return;
  }
  if (!strcmp(n, "on")) {
    webconfig_start();
    if (webconfig_starting()) {
      Serial.println("wifi: starting. BLE is torn down first to free the memory the access point needs,");
      Serial.println("     which takes a few seconds; run `wifi` again to see it. The OBD link is down");
      Serial.println("     until the window closes, and the gauge keeps showing its gauge.");
      return;
    }
    if (!webconfig_active()) {
      Serial.println("wifi: the access point didn't come up");
      return;
    }
    Serial.println("wifi: on. The OBD link is down while it is up, and the gauge keeps showing its gauge.");
  } else if (n[0]) {
    Serial.println("wifi [on|off]");
    return;
  }
  if (webconfig_starting()) {
    Serial.println("wifi: starting");
    return;
  }
  if (!webconfig_active()) {
    Serial.println(webconfig_failed() ? "wifi: off (the last attempt didn't come up)" : "wifi: off");
    return;
  }
  char left[16];
  windowLeft(left, sizeof left);
  Serial.printf("  \"%s\" / %s on %s, %s left\n", webconfig_ssid(), webconfig_password(), webconfig_url(), left);
}

void run(char *line) {
  char *cmd = word(line);
  if (!*cmd) return;
  if (!strcmp(cmd, "?")) {
    cmdHelp();
    return;
  }
  const char *names[COMMAND_COUNT];
  for (int i = 0; i < COMMAND_COUNT; i++) names[i] = COMMANDS[i].name;
  const int c = lookup(names, COMMAND_COUNT, cmd);
  if (c < 0) {
    Serial.printf("%s: %s. Type help.\n", cmd, c == -2 ? "fits more than one command" : "no such command");
    return;
  }
  switch (c) {
    case 0: cmdHelp(); break;
    case 1: cmdGet(line); break;
    case 2: cmdSet(line); break;
    case 3: cmdPages(); break;
    case 4: cmdStatus(); break;
    case 5: cmdWifi(line); break;
    case 6:
      imu_requestLevel();
      Serial.println("level: the attitude the gauge is in now counts as level");
      break;
    case 7:
      settings_stage(settings_defaults());
      Serial.println("every setting is back to the built-in defaults");
      break;
    case 8:
      Serial.println("rebooting");
      Serial.flush();
      delay(100);
      ESP.restart();
      break;
  }
}

// ---- the line itself -------------------------------------------------------

constexpr size_t LINE_CHARS = 160;
char line[LINE_CHARS];
size_t len = 0;
bool tooLong = false;

void prompt() { Serial.print("> "); }

}  // namespace

void console_begin() {
  Serial.println();
  Serial.println("[CON] serial console ready; type help");
  prompt();
}

void console_poll() {
  while (Serial.available()) {
    const int c = Serial.read();
    if (c < 0) return;
    if (c == '\r' || c == '\n') {
      Serial.println();
      line[len] = 0;
      const bool over = tooLong;
      const size_t had = len;
      len = 0;
      tooLong = false;
      if (over) Serial.println("that line is too long");
      else if (had) run(line);
      prompt();
      // One command a call. A `set` stages its change and loop() adopts it on
      // this same pass, so the next command always starts from live settings.
      return;
    }
    if (c == 0x7F || c == 0x08) {   // backspace
      if (len) {
        len--;
        Serial.print("\b \b");
      }
      continue;
    }
    if (c == 0x15 || c == 0x03) {   // ctrl-U, ctrl-C: drop the line
      while (len--) Serial.print("\b \b");
      len = 0;
      tooLong = false;
      continue;
    }
    if (c < 0x20 || c > 0x7E) continue;
    if (len + 1 >= LINE_CHARS) {
      tooLong = true;
      continue;
    }
    line[len++] = (char)c;
    Serial.write((char)c);   // the monitor doesn't echo, so the gauge does
  }
}

#else   // SERIAL_CONSOLE

void console_begin() {}
void console_poll() {}

#endif
