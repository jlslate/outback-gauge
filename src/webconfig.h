#pragma once

#include <stdint.h>

// On-demand Wi-Fi access point serving the settings form. Held off until asked
// for: Wi-Fi and BLE share one 2.4 GHz radio, so running the AP while driving
// would cost the OBD link latency for no benefit.

// Starting is asynchronous: the radio has to be taken off BLE first, which can
// take a few seconds, and the caller is usually the UI task. webconfig_start()
// only asks; watch webconfig_starting() / active() / failed() for the outcome.
void webconfig_start();
void webconfig_stop();
bool webconfig_active();    // up and serving
bool webconfig_starting();  // asked for, taking the radio over
bool webconfig_failed();    // the last attempt did not come up
bool webconfig_waitingForClient();  // the access point is up and nothing has joined yet (for at most a minute)
int webconfig_updatePercent();  // 0 to 100 while a firmware update is arriving over Wi-Fi, otherwise -1

uint32_t webconfig_secondsLeft();
const char *webconfig_ssid();
const char *webconfig_password();
const char *webconfig_url();
