#pragma once
// Turns Samples into CAN frames using the DBC, at the message rates the DBC declares:
// DriverInput every tick (100 Hz), BrakeTemps every 2nd tick (50 Hz), LapState every
// 10th tick (10 Hz) and immediately whenever the lap counter changes.

#include "f1tel/codec.hpp"
#include "f1tel/sample.hpp"

namespace f1tel {

class FrameEmitter {
 public:
  explicit FrameEmitter(const Database& db);
  // Writes up to 3 frames into out and returns how many. ingest_ns is left at 0.
  std::size_t emit(const Sample& s, CanFrame out[3]);

 private:
  Encoder enc_;
  int driver_ = -1, brakes_ = -1, lapstate_ = -1;
  // signal indices resolved by name once, so the hot path does no string work
  int s_speed_, s_rpm_, s_gear_, s_drs_, s_throttle_, s_brake_;
  int s_temp_[4];
  int s_lap_, s_lastlap_;
  uint64_t tick_ = 0;
  int last_lap_sent_ = -1;
};

}  // namespace f1tel
