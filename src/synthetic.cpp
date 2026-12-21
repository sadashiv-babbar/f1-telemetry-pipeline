#include "f1tel/synthetic.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace f1tel {

uint64_t Rng::next_u64() noexcept {
  uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

double Rng::uniform() noexcept {
  return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
}

double Rng::normal() noexcept {
  double u1 = uniform();
  if (u1 < 1e-12) u1 = 1e-12;
  const double u2 = uniform();
  return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
}

void BrakeThermalModel::step(double brake_pct, double speed_ms, double dt_s) noexcept {
  static const double heat_share[4] = {1.00, 1.03, 0.52, 0.54};
  const double brake = brake_pct / 100.0;
  const double ambient = 35.0;
  for (int i = 0; i < 4; ++i) {
    const double heating = 13.0 * heat_share[i] * brake * speed_ms;
    const double cooling = 0.22 * (1.0 + speed_ms / 90.0) * (t_[i] - ambient);
    t_[i] += (heating - cooling) * dt_s;
    if (t_[i] < ambient) t_[i] = ambient;
  }
}

namespace {

struct Apex { double dist_m; double speed_kph; };

// Invented 5.2 km circuit: a long start straight, eleven corners, a long back straight.
const std::vector<Apex>& track() {
  static const std::vector<Apex> t = {
      {850, 75},  {1150, 140}, {1500, 95},  {1900, 270}, {2350, 110}, {2650, 200},
      {3000, 90}, {3400, 160}, {3900, 120}, {4350, 250}, {4800, 80}};
  return t;
}
constexpr double kLapLengthM = 5200.0;
constexpr double kTopSpeedMs = 340.0 / 3.6;
constexpr double kMaxDriveAccel = 11.0;   // m/s^2 at standstill
constexpr double kMaxBrakeDecel = 45.0;   // m/s^2
constexpr double kCoastDrag = 0.0004;     // decel = k * v^2 with the throttle closed
constexpr double kDt = kSampleStepMs / 1000.0;

int gear_for(double kph) {
  static const double up[7] = {65, 100, 135, 170, 205, 245, 290};
  int g = 1;
  while (g < 8 && kph >= up[g - 1]) ++g;
  return g;
}

double rpm_for(double kph, int gear) {
  static const double lo[8] = {0, 65, 100, 135, 170, 205, 245, 290};
  static const double hi[8] = {65, 100, 135, 170, 205, 245, 290, 345};
  if (kph < 1.0) return 4200.0;
  const double frac = std::min(1.0, std::max(0.0, (kph - lo[gear - 1]) / (hi[gear - 1] - lo[gear - 1])));
  return 8600.0 + 3600.0 * frac;
}

class SyntheticSession final : public SampleSource {
 public:
  explicit SyntheticSession(const SyntheticConfig& cfg) : cfg_(cfg), rng_(cfg.seed) { start_lap(); }

  bool next(Sample& out) override {
    if (finished_) return false;
    step();
    fill(out);
    if (cfg_.laps > 0 && lap_ > cfg_.laps) finished_ = true;  // emit the sample that closes the last lap
    return true;
  }

  std::string describe() const override {
    return "synthetic session (seed " + std::to_string(cfg_.seed) + ", " +
           (cfg_.laps > 0 ? std::to_string(cfg_.laps) + " laps" : std::string("endless")) + ")";
  }

 private:
  void start_lap() {
    const int n = lap_ - 1;
    grip_ = (1.0 - cfg_.tyre_wear_per_lap * n) * (1.0 + 0.0012 * rng_.normal());
    drive_ = 1.0 + cfg_.fuel_gain_per_lap * n;
  }

  void step() {
    t_ += kDt;
    // next apex ahead of the car (wrapping onto the next lap)
    double apex_d = 0, apex_v = 0;
    bool found = false;
    for (const auto& a : track()) {
      if (a.dist_m > d_ + 1.0) { apex_d = a.dist_m; apex_v = a.speed_kph; found = true; break; }
    }
    if (!found) { apex_d = track().front().dist_m + kLapLengthM; apex_v = track().front().speed_kph; }
    const double dist_to = std::max(1.0, apex_d - d_);
    const double v_ap = apex_v * grip_ / 3.6;
    const double v_limit = std::sqrt(v_ap * v_ap + 2.0 * kMaxBrakeDecel * 0.85 * dist_to);
    const double target = std::min(kTopSpeedMs, v_limit);

    double accel;
    if (v_ > target + 0.3) {
      brake_ = std::min(1.0, std::max(0.0, 0.35 + (v_ - target) * 0.25));
      throttle_ = 0.0;
      accel = -kMaxBrakeDecel * brake_ - kCoastDrag * v_ * v_;
    } else {
      brake_ = 0.0;
      throttle_ = std::min(1.0, std::max(0.0, (target - v_) * 0.6));
      const double drive = kMaxDriveAccel * drive_ * (1.0 - (v_ / kTopSpeedMs) * (v_ / kTopSpeedMs));
      accel = throttle_ * std::max(0.0, drive) - (1.0 - throttle_) * kCoastDrag * v_ * v_;
    }
    v_ = std::max(0.0, v_ + accel * kDt);
    const double d_before = d_;
    d_ += v_ * kDt;

    full_throttle_s_ = (throttle_ > 0.99) ? full_throttle_s_ + kDt : 0.0;
    thermal_.step(brake_ * 100.0, v_, kDt);

    if (d_ >= kLapLengthM) {
      const double excess = d_ - kLapLengthM;
      const double step_len = std::max(1e-9, d_ - d_before);
      const double crossing_t = t_ - kDt * (excess / step_len);
      last_lap_ms_ = static_cast<uint32_t>(std::llround((crossing_t - lap_start_t_) * 1000.0));
      lap_start_t_ = crossing_t;
      d_ = excess;
      ++lap_;
      if (cfg_.laps == 0 || lap_ <= cfg_.laps) start_lap();
    }
  }

  void fill(Sample& s) {
    s.t_ms = static_cast<uint32_t>(std::llround(t_ * 1000.0));
    const double kph = v_ * 3.6;
    s.speed_kph = std::max(0.0, kph + 0.12 * rng_.normal());   // sensor noise
    s.gear = gear_for(kph);
    s.rpm = std::max(0.0, rpm_for(kph, s.gear) + 7.0 * rng_.normal());
    s.throttle = throttle_ * 100.0;
    s.brake = brake_ * 100.0;
    s.drs = (full_throttle_s_ > 1.5 && kph > 250.0 && lap_ >= 2) ? 12 : 0;
    s.lap = lap_;
    s.last_lap_ms = last_lap_ms_;
    for (int i = 0; i < 4; ++i) s.brake_temp_c[i] = thermal_.temp_c(i);
  }

  SyntheticConfig cfg_;
  Rng rng_;
  BrakeThermalModel thermal_;
  double t_ = 0, d_ = 0, v_ = 0;
  double throttle_ = 0, brake_ = 0, full_throttle_s_ = 0;
  double grip_ = 1.0, drive_ = 1.0;
  double lap_start_t_ = 0;
  uint32_t last_lap_ms_ = 0;
  int lap_ = 1;
  bool finished_ = false;
};

}  // namespace

std::unique_ptr<SampleSource> make_synthetic_source(const SyntheticConfig& cfg) {
  return std::make_unique<SyntheticSession>(cfg);
}

}  // namespace f1tel
