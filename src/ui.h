#pragma once

#include "obd.h"

void ui_init();
void ui_update(const Telemetry &t);
void ui_applySettings();  // thresholds changed: move the warning bands
void ui_nextPage();   // BOOT short press: the next gauge
void ui_tap();        // a tap on the screen: stops auto-rotate if it is running, otherwise the next gauge
void ui_doubleTap();  // undo the first tap's page change and flip auto-rotate
void ui_brightness(int dir);  // swipe up / down: next brighter / dimmer backlight step
void ui_hold();  // press and hold: resets the peak or low on gauges that track one
void ui_longPress();  // hold: open the Wi-Fi page and start it; hold there to stop and go back
