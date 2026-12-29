#pragma once

// QMI8658 accelerometer and gyroscope. The pod sits on the dash turned toward
// the driver and tipped up, so "level" is learned once while the car is parked
// on flat ground, and everything below is measured along the car's own axes
// from there. One calibration serves all three: roll and pitch come from where
// gravity is, the turn rate from rotation about the same vertical.

struct Tilt {
  float roll = 0;   // degrees, positive = leaning right
  float pitch = 0;  // degrees, positive = nose up
  // Rotation about the car's vertical, degrees per second, positive turning
  // right. Zero on a straight road; a gentle highway curve is a few, a
  // roundabout tens. Valid under the same `calibrated` as roll and pitch.
  float turnRate = 0;
  // What the car is pulling, in g, with gravity taken out. Positive latG is a
  // right-hand corner, matching turnRate; positive accelG is pulling away and
  // negative is braking. A slope leaks into both -- see imu.cpp.
  float latG = 0, accelG = 0;
  bool ok = false;
  bool calibrated = false;
};

bool imu_init();
void imu_update();         // call at ~50 Hz
Tilt imu_tilt();
void imu_requestLevel();   // from any task: the next imu_update takes the current attitude as level and saves it
