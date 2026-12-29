#pragma once

#include <stdint.h>

enum class ObdState : uint8_t {
  Scanning,      // looking for the adapter over BLE
  Connecting,
  Initializing,  // sending AT setup commands
  NoEcu,         // adapter is up but the car isn't answering (ignition off)
  Live,
  Simulated,
  RadioOff,      // handed the radio to the config page; BLE is torn down meanwhile
};

// Which reading to poll as fast as possible; the rest are polled in rotation.
enum class Focus : uint8_t { Boost, Coolant, Oil, Intake, Volts, Speed, Rpm, Fuel, Economy, None };

// Timestamps are millis() of the last good reading, 0 if never read.
struct Telemetry {
  ObdState state = ObdState::Scanning;
  char adapter[24] = "";
  float boostPsi = 0;  // manifold pressure minus barometric; negative = vacuum
  float coolantF = 0;
  float oilF = 0;
  float intakeF = 0;
  float volts = 0;     // measured by the adapter at the OBD port
  float rpm = 0;
  float speedMph = 0;
  float fuelPct = 0;   // tank level, smoothed
  float fuelLph = 0;      // fuel burned, litres per hour (from the fuel rate, or worked out from air flow)
  bool economyOk = true;  // false once the car turns out to report neither
  float altitudeFt = 0;   // worked out from the barometric pressure, which the car updates slowly
  bool milOn = false;     // the check-engine light is lit
  uint8_t dtcCount = 0;   // stored fault codes
  char dtcCodes[40] = "";  // stored codes from the engine and transmission, like "P0301 P0420"
  char pendingCodes[40] = "";  // seen but not yet lighting the check-engine light
  uint32_t faultAt = 0;   // when the fault status was last read
  uint32_t boostAt = 0, coolantAt = 0, oilAt = 0, intakeAt = 0, voltsAt = 0, rpmAt = 0, speedAt = 0, fuelAt = 0, altitudeAt = 0, fuelRateAt = 0;
};

void obd_start();  // runs the BLE/ELM327 client on its own task (core 0)
Telemetry obd_snapshot();
void obd_setFocus(Focus f);

// Bringing the Wi-Fi access point up needs about 47 KB of internal DRAM, and
// Bluedroid holds roughly 70 KB of it. With both up, wifi_softap_start aborts
// the chip from inside Wi-Fi's own task, where nothing here can catch it. The
// gauge cannot read the car over a radio that is serving a web page anyway, so
// the config page borrows it: obd_radioOff() parks the BLE task outside every
// BLE call and tears the stack down, obd_radioOn() lets it build it again.
bool obd_radioOff(uint32_t timeoutMs);  // false if the task would not park in time; nothing was torn down
void obd_radioOn();
