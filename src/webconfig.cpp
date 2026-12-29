#include "webconfig.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>

#include "config.h"
#include "imu.h"
#include "obd.h"
#include "settings.h"
#include "ui.h"
#include "webpage.h"

namespace {

const IPAddress AP_IP(192, 168, 4, 1);
constexpr uint32_t WINDOW_MS = WEBCONFIG_MINUTES * 60UL * 1000UL;

WebServer server(80);
DNSServer dns;
TaskHandle_t taskHandle = nullptr;

// The server's stack is reserved here instead of being carved off the heap when
// the access point comes up. Creating the task at each start used to fail
// outright: with BLE up and the Wi-Fi stack just initialised there is no
// contiguous 12 KB of internal DRAM left, xTaskCreatePinnedToCore returned
// pdFAIL, and the page never appeared -- the gauge gave no sign of it either.
// Static memory costs the 12 KB the whole time the gauge is on and always works.
constexpr uint32_t STACK_WORDS = 12288 / sizeof(StackType_t);
StackType_t taskStack[STACK_WORDS];
StaticTask_t taskTcb;

// Off -> Starting (taking the radio off BLE) -> Up, or Failed. Starting is a
// state of its own because the handover takes seconds and the caller is usually
// the UI task, which must not block.
enum class Phase : uint8_t { Off, Starting, Up, Failed };
volatile Phase phase = Phase::Off;

// How long to wait for the BLE task to park. It looks between scans and on
// every pass of a live session, but a connection attempt already under way can
// hold it for several seconds.
constexpr uint32_t RADIO_WAIT_MS = 15000;
volatile bool stopRequested = false;
volatile uint32_t stopAt = 0;
volatile bool clientSeen = false;   // someone has joined the access point since it came up
volatile uint32_t startedAt = 0;
constexpr uint32_t JOIN_WAIT_MS = 60000;   // the adapter stays quiet this long, at most, for a phone to join

char ssid[32] = WEBCONFIG_SSID;
char password[16] = "";
char url[24] = "";

void keepAlive() { stopAt = millis() + WINDOW_MS; }

// ---- handlers --------------------------------------------------------------

float argFloat(const char *name, float fallback) {
  return server.hasArg(name) ? server.arg(name).toFloat() : fallback;
}

void handleRoot() {
  keepAlive();
  server.send(200, "text/html", webpage_render(settings(), nullptr));
}

void handleSave() {
  keepAlive();
  Settings s = settings();
  s.boostWarnPsi = argFloat("boost", s.boostWarnPsi);
  s.coolantWarnF = argFloat("cool", s.coolantWarnF);
  s.oilWarnF = argFloat("oil", s.oilWarnF);
  s.intakeWarnF = argFloat("intake", s.intakeWarnF);
  s.voltsLowWarn = argFloat("vlo", s.voltsLowWarn);
  s.voltsHighWarn = argFloat("vhi", s.voltsHighWarn);
  s.speedWarnMph = argFloat("speed", s.speedWarnMph);
  s.rpmWarn = argFloat("rpm", s.rpmWarn);
  s.fuelWarnPct = argFloat("fuel", s.fuelWarnPct);
  s.rollWarnDeg = argFloat("roll", s.rollWarnDeg);
  s.pitchWarnDeg = argFloat("pitch", s.pitchWarnDeg);
  s.backlight = (uint8_t)argFloat("bl", s.backlight);
  // Unchecked boxes aren't posted at all, so presence is the value.
  s.autoRotate = server.hasArg("auto");
  s.warnHidden = server.hasArg("warnhidden");
  s.stayOnWarning = server.hasArg("stay");
  s.lightTheme = server.hasArg("light");
  s.alertMask = NO_WARNING_PAGES;   // the gauges with no warning have no checkbox either; their bits stay set
  for (int i = 0; i < GAUGE_PAGES; i++) {
    char name[8];
    snprintf(name, sizeof name, "al%d", i);
    if (server.hasArg(name)) s.alertMask |= 1u << i;
  }
  s.autoRotateSecs = argFloat("secs", s.autoRotateSecs);
  s.startPage = (uint8_t)argFloat("start", s.startPage);
  // The rows come back in the order they were left in, each carrying its gauge number.
  uint8_t order[GAUGE_PAGES];
  int placed = 0;
  for (int i = 0; i < server.args() && placed < GAUGE_PAGES; i++)
    if (server.argName(i) == "o") order[placed++] = (uint8_t)server.arg(i).toInt();
  if (placed == GAUGE_PAGES) memcpy(s.order, order, sizeof order);   // anything else is rejected by settings_clean
  s.pageMask = 0;
  for (int i = 0; i < GAUGE_PAGES; i++) {
    char name[8];
    snprintf(name, sizeof name, "pg%d", i);
    if (server.hasArg(name)) s.pageMask |= 1u << i;
  }

  s = settings_clean(s);
  settings_stage(s);
  // Rendered from what was just staged, not from settings(): the UI task adopts
  // it a frame or two from now, and re-reading here would show the old values.
  server.send(200, "text/html", webpage_render(s, "Saved."));
}

void handleDefaults() {
  keepAlive();
  const Settings s = settings_defaults();
  settings_stage(s);
  server.send(200, "text/html", webpage_render(s, "Restored the built-in defaults."));
}

// Takes the attitude the car is in right now as level.
void handleLevel() {
  keepAlive();
  imu_requestLevel();
  server.send(200, "text/html", webpage_render(settings(), nullptr));
}

// Firmware upload: the image streams straight into the next app slot, and the
// gauge restarts onto it only once the whole file has been written and checked.
// A file that isn't a firmware image for this chip is refused before anything
// switches over, so the running firmware stays in place.
String otaError;
uint32_t otaBytes = 0;
volatile int otaPercent = -1;   // -1 when no update is under way; the gauge shows it on screen

void handleUpdateChunk() {
  HTTPUpload &up = server.upload();
  keepAlive();
  switch (up.status) {
    case UPLOAD_FILE_START:
      otaError = "";
      otaBytes = 0;
      otaPercent = 0;
      if (!Update.begin(UPDATE_SIZE_UNKNOWN)) otaError = Update.errorString();
      Serial.printf("[OTA] receiving %s\n", up.filename.c_str());
      break;
    case UPLOAD_FILE_WRITE:
      if (otaError.isEmpty() && Update.write(up.buf, up.currentSize) != up.currentSize) otaError = Update.errorString();
      otaBytes += up.currentSize;
      if (server.clientContentLength() > 0) otaPercent = min(99, (int)(100ULL * up.totalSize / server.clientContentLength()));
      break;
    case UPLOAD_FILE_END:
      if (otaError.isEmpty() && !Update.end(true)) otaError = Update.errorString();
      otaPercent = otaError.isEmpty() ? 100 : -1;
      break;
    case UPLOAD_FILE_ABORTED:
      Update.abort();
      otaPercent = -1;
      otaError = "The upload was interrupted";
      break;
  }
}

void handleUpdate() {
  static const char head[] = "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
                             "<body style='background:#111;color:#eee;font:16px system-ui;padding:2rem'>";
  if (otaBytes == 0 && otaError.isEmpty()) otaError = "No file was received";
  if (!otaError.isEmpty()) {
    otaPercent = -1;
    Serial.printf("[OTA] failed: %s\n", otaError.c_str());
    server.send(500, "text/html", String(head) + "Update failed: " + otaError + ". The gauge is still running the old firmware.</body>");
    return;
  }
  Serial.printf("[OTA] installed %u bytes, restarting\n", (unsigned)otaBytes);
  server.send(200, "text/html", String(head) + "Update installed. The gauge is restarting and the Wi-Fi network will disappear; "
                                               "start it again from the gauge to check the version.</body>");
  delay(500);
  ESP.restart();
}

void handleReboot() {
  server.send(200, "text/html",
              F("<!doctype html><meta charset=utf-8><body style='background:#111;color:#eee;"
                "font:16px system-ui;padding:2rem'>Rebooting. The Wi-Fi network will disappear; "
                "start it again from the gauge's settings page if you need it.</body>"));
  delay(200);
  ESP.restart();
}

void handleStop() {
  server.send(200, "text/html",
              F("<!doctype html><meta charset=utf-8><body style='background:#111;color:#eee;"
                "font:16px system-ui;padding:2rem'>Wi-Fi off. Press and hold for 2 seconds on the gauge's "
                "settings page to bring it back.</body>"));
  delay(200);
  stopRequested = true;
}

// Phones probe a known URL to decide whether they're behind a captive portal;
// sending them to the form makes the settings page pop up on connect.
void handleNotFound() {
  server.sendHeader("Location", String("http://") + AP_IP.toString() + "/");
  server.send(302, "text/plain", "");
}

void task(void *) {
  // Routes live on the server object, which outlives every start/stop cycle, so
  // they are registered once here and never again.
  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/defaults", HTTP_POST, handleDefaults);
  server.on("/level", HTTP_POST, handleLevel);
  server.on("/update", HTTP_POST, handleUpdate, handleUpdateChunk);
  server.on("/reboot", HTTP_POST, handleReboot);
  server.on("/stop", HTTP_POST, handleStop);
  server.onNotFound(handleNotFound);

  // One task for the life of the gauge: it sleeps here between sessions rather
  // than deleting itself and being created again, which with a static stack
  // would mean handing the same buffers to a new task while the idle task was
  // still unpicking the old one.
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

    // The radio first. Bringing the access point up needs about 47 KB of
    // internal DRAM and Bluedroid is sitting on some 70 KB of it; with both up,
    // wifi_softap_start aborts the chip from inside Wi-Fi's own task, where no
    // error of ours can catch it.
    if (!obd_radioOff(RADIO_WAIT_MS)) {
      Serial.println("[WEB] the OBD task would not give the radio up; not starting");
      phase = Phase::Failed;
      continue;
    }

    WiFi.mode(WIFI_AP);
    // Per-device but stable, so it can be printed on the gauge and not change.
    // Straight from efuse: WiFi.softAPmacAddress() has no interface to read yet
    // this early and hands back all zeros.
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(password, sizeof password, "gauge%02X%02X", mac[4], mac[5]);

    WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
    if (!WiFi.softAP(ssid, password)) {
      Serial.printf("[WEB] access point failed to start (%u KB internal free, largest block %u KB)\n",
                    (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                    (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
      WiFi.mode(WIFI_OFF);
      phase = Phase::Failed;
      obd_radioOn();
      continue;
    }
    snprintf(url, sizeof url, "http://%s", AP_IP.toString().c_str());

    stopRequested = false;
    clientSeen = false;
    startedAt = millis();
    keepAlive();
    phase = Phase::Up;
    Serial.printf("[WEB] \"%s\" / %s on %s for %d min\n", ssid, password, url, WEBCONFIG_MINUTES);

    server.begin();
    dns.setErrorReplyCode(DNSReplyCode::NoError);
    dns.start(53, "*", AP_IP);

    while (!stopRequested && (int32_t)(stopAt - millis()) > 0) {
      if (!clientSeen && WiFi.softAPgetStationNum() > 0) clientSeen = true;
      dns.processNextRequest();
      server.handleClient();
      delay(2);
    }

    dns.stop();
    server.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);  // hands the Wi-Fi stack's RAM back to BLE and LVGL
    Serial.println("[WEB] access point stopped");

    phase = Phase::Off;

    // Let Wi-Fi finish going away before BLE starts coming back. Both dispatch
    // their core-pinned init and deinit through the ipc task, whose stack is
    // about a kilobyte; with the two overlapping it overflows and the chip
    // panics on a stack canary. WiFi.mode(WIFI_OFF) returns before the driver
    // has finished unwinding, so wait here, on this task, where nothing else
    // is held up by it.
    delay(1500);
    obd_radioOn();   // the car comes back
  }
}

}  // namespace

void webconfig_start() {
  if (phase == Phase::Up) {
    keepAlive();
    return;
  }
  if (phase == Phase::Starting) return;   // already on its way

  // Its own task, not loop(): request handling is a much deeper call path than
  // anything else here, and sharing the loop stack with it is what corrupted
  // the display in sensecap-camera-viewer. It also keeps the UI at 50 Hz while
  // a page loads, and lets the radio handover take its time off the UI task.
  if (!taskHandle) {
    taskHandle = xTaskCreateStaticPinnedToCore(task, "webcfg", STACK_WORDS, nullptr, 1, taskStack, &taskTcb, 1);
    if (!taskHandle) {   // with static buffers, only if they were null
      Serial.println("[WEB] could not start the server task");
      phase = Phase::Failed;
      return;
    }
  }

  phase = Phase::Starting;
  Serial.println("[WEB] starting: taking the radio off the adapter");
  xTaskNotifyGive(taskHandle);
}

void webconfig_stop() {
  stopRequested = true;
}

bool webconfig_waitingForClient() {
  return phase == Phase::Up && !clientSeen && millis() - startedAt < JOIN_WAIT_MS;
}

bool webconfig_starting() { return phase == Phase::Starting; }
bool webconfig_failed() { return phase == Phase::Failed; }

int webconfig_updatePercent() {
  return otaPercent;
}

bool webconfig_active() {
  return phase == Phase::Up;
}

uint32_t webconfig_secondsLeft() {
  if (phase != Phase::Up) return 0;
  const int32_t left = (int32_t)(stopAt - millis());
  return left > 0 ? (uint32_t)left / 1000 : 0;
}

const char *webconfig_ssid() { return ssid; }
const char *webconfig_password() { return password; }
const char *webconfig_url() { return url; }
