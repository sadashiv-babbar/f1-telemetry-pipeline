#pragma once
// A deterministic, physically plausible one-car session generator. It exists so the
// pipeline runs out of the box with no network and no downloaded data, and so tests
// have a reproducible source. The track is invented; it is not a real circuit.

#include <cstdint>
#include <memory>

#include "f1tel/sample.hpp"

namespace f1tel {

struct SyntheticConfig {
  uint64_t seed = 1;
  int laps = 12;                 // 0 = run until stopped
  double tyre_wear_per_lap = 0.0016;   // fraction of cornering speed lost per lap
  double fuel_gain_per_lap = 0.0007;   // fraction of drive force gained per lap as fuel burns
};

// Small deterministic RNG (splitmix64). Not <random>, because distributions there are
// allowed to differ between standard libraries and the replay should not.
class Rng {
 public:
  explicit Rng(uint64_t seed) : s_(seed) {}
  uint64_t next_u64() noexcept;
  double uniform() noexcept;   // [0, 1)
  double normal() noexcept;    // standard normal (Box-Muller)
 private:
  uint64_t s_;
};

std::unique_ptr<SampleSource> make_synthetic_source(const SyntheticConfig& cfg);

}  // namespace f1tel
