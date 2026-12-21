#pragma once
// One 10 ms tick of car state, before it is packed into CAN frames.

#include <cstdint>
#include <string>

namespace f1tel {

constexpr uint32_t kSampleStepMs = 10;  // 100 Hz

struct Sample {
  uint32_t t_ms = 0;
  double speed_kph = 0;
  double rpm = 0;
  int gear = 0;
  double throttle = 0;   // 0..100 %
  double brake = 0;      // 0..100 %
  int drs = 0;
  int lap = 1;
  uint32_t last_lap_ms = 0;       // time of the most recently completed lap, 0 if none yet
  double brake_temp_c[4] = {0, 0, 0, 0};  // FL FR RL RR
};

// Anything that can produce a 100 Hz stream of samples.
class SampleSource {
 public:
  virtual ~SampleSource() = default;
  virtual bool next(Sample& out) = 0;     // false when the session is over
  virtual std::string describe() const = 0;
};

// Simple first-order brake disc thermal model. The public OpenF1 data has no brake
// temperatures, so for CSV replay (and for the synthetic car) they are modelled from
// pedal and speed. They are NOT measurements and are labelled as modelled in the docs.
class BrakeThermalModel {
 public:
  void step(double brake_pct, double speed_ms, double dt_s) noexcept;
  double temp_c(int wheel) const noexcept { return t_[wheel]; }
 private:
  double t_[4] = {250, 250, 220, 220};
};

}  // namespace f1tel
