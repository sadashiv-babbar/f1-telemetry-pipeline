#pragma once
// Log-linear latency histogram (the same idea as HdrHistogram, much smaller).
// Values are bucketed by their top 5 significant bits, so any reported percentile is
// within 6.25% of the true value. Recording is O(1) and allocation-free.
// Not thread-safe: record and read from the same thread.

#include <array>
#include <cstdint>

namespace f1tel {

class LatencyHistogram {
 public:
  void record(uint64_t value_ns) noexcept;
  void reset() noexcept;

  uint64_t count() const noexcept { return total_; }
  uint64_t min() const noexcept { return total_ ? min_ : 0; }
  uint64_t max() const noexcept { return max_; }
  double mean() const noexcept { return total_ ? sum_ / static_cast<double>(total_) : 0.0; }
  // p in [0, 100]. Returns the upper edge of the bucket holding that percentile
  // (clamped to the observed maximum).
  uint64_t percentile(double p) const noexcept;

 private:
  static constexpr unsigned kSubBits = 4;
  static constexpr unsigned kSub = 1u << kSubBits;
  static constexpr unsigned kBuckets = (64 - kSubBits + 1) * kSub;
  static unsigned bucket_index(uint64_t v) noexcept;
  static uint64_t bucket_upper(unsigned idx) noexcept;

  std::array<uint64_t, kBuckets> counts_{};
  uint64_t total_ = 0;
  uint64_t min_ = ~0ull;
  uint64_t max_ = 0;
  double sum_ = 0.0;
};

}  // namespace f1tel
