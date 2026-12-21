#include "f1tel/histogram.hpp"

#include <cmath>

namespace f1tel {

unsigned LatencyHistogram::bucket_index(uint64_t v) noexcept {
  if (v < kSub) return static_cast<unsigned>(v);
  const unsigned msb = 63u - static_cast<unsigned>(__builtin_clzll(v));
  const unsigned shift = msb - kSubBits;
  return (shift + 1u) * kSub + static_cast<unsigned>((v >> shift) & (kSub - 1u));
}

uint64_t LatencyHistogram::bucket_upper(unsigned idx) noexcept {
  if (idx < kSub) return idx;
  const unsigned shift = idx / kSub - 1u;
  const uint64_t lower = static_cast<uint64_t>(kSub + idx % kSub) << shift;
  return lower + ((1ull << shift) - 1u);
}

void LatencyHistogram::record(uint64_t v) noexcept {
  ++counts_[bucket_index(v)];
  ++total_;
  sum_ += static_cast<double>(v);
  if (v < min_) min_ = v;
  if (v > max_) max_ = v;
}

void LatencyHistogram::reset() noexcept {
  counts_.fill(0);
  total_ = 0;
  min_ = ~0ull;
  max_ = 0;
  sum_ = 0.0;
}

uint64_t LatencyHistogram::percentile(double p) const noexcept {
  if (total_ == 0) return 0;
  if (p < 0) p = 0;
  if (p > 100) p = 100;
  uint64_t target = static_cast<uint64_t>(std::ceil(p / 100.0 * static_cast<double>(total_)));
  if (target < 1) target = 1;
  uint64_t seen = 0;
  for (unsigned i = 0; i < kBuckets; ++i) {
    seen += counts_[i];
    if (seen >= target) {
      const uint64_t up = bucket_upper(i);
      return up < max_ ? up : max_;
    }
  }
  return max_;
}

}  // namespace f1tel
