#include <atomic>
#include <thread>

#include "f1tel/histogram.hpp"
#include "f1tel/spsc_ring.hpp"
#include "test_framework.hpp"

using namespace f1tel;

TEST(ring_is_fifo_and_bounded) {
  SpscRing<int, 8> r;
  int v = 0;
  CHECK(!r.try_pop(v));
  for (int i = 0; i < 8; ++i) CHECK(r.try_push(i));
  CHECK(!r.try_push(99));                   // full
  CHECK_EQ(r.size_approx(), static_cast<std::size_t>(8));
  for (int i = 0; i < 8; ++i) { CHECK(r.try_pop(v)); CHECK_EQ(v, i); }
  CHECK(!r.try_pop(v));
  // wrap the indices many times
  for (int round = 0; round < 1000; ++round) {
    for (int i = 0; i < 5; ++i) CHECK(r.try_push(round * 10 + i));
    for (int i = 0; i < 5; ++i) { CHECK(r.try_pop(v)); CHECK_EQ(v, round * 10 + i); }
  }
}

TEST(ring_two_threads_preserve_order_without_loss) {
  static SpscRing<uint64_t, 1024> r;
  constexpr uint64_t kCount = 300000;
  std::atomic<bool> ok{true};
  std::thread consumer([&] {
    uint64_t expect = 0, v = 0;
    while (expect < kCount) {
      if (r.try_pop(v)) {
        if (v != expect) { ok.store(false); return; }
        ++expect;
      } else {
        std::this_thread::yield();
      }
    }
  });
  for (uint64_t i = 0; i < kCount; ++i)
    while (!r.try_push(i)) std::this_thread::yield();
  consumer.join();
  CHECK(ok.load());
  uint64_t v;
  CHECK(!r.try_pop(v));
}

TEST(histogram_percentiles_are_within_bucket_error) {
  LatencyHistogram h;
  CHECK_EQ(h.percentile(50), static_cast<uint64_t>(0));   // empty
  for (uint64_t v = 1; v <= 100000; ++v) h.record(v);
  CHECK_EQ(h.count(), static_cast<uint64_t>(100000));
  CHECK_EQ(h.min(), static_cast<uint64_t>(1));
  CHECK_EQ(h.max(), static_cast<uint64_t>(100000));
  CHECK_EQ(h.percentile(100), static_cast<uint64_t>(100000));
  CHECK_NEAR(static_cast<double>(h.percentile(50)), 50000.0, 50000.0 * 0.0625);
  CHECK_NEAR(static_cast<double>(h.percentile(99)), 99000.0, 99000.0 * 0.0625);
  CHECK_NEAR(static_cast<double>(h.percentile(99.9)), 99900.0, 99900.0 * 0.0625);
  CHECK_NEAR(h.mean(), 50000.5, 1.0);
  h.reset();
  CHECK_EQ(h.count(), static_cast<uint64_t>(0));
  CHECK_EQ(h.max(), static_cast<uint64_t>(0));
}

TEST(histogram_small_values_are_exact_and_huge_values_are_safe) {
  LatencyHistogram h;
  for (uint64_t v = 0; v < 16; ++v) { LatencyHistogram one; one.record(v); CHECK_EQ(one.percentile(50), v); }
  h.record(1ull << 63);
  h.record(~0ull);
  CHECK_EQ(h.count(), static_cast<uint64_t>(2));
  CHECK_EQ(h.max(), ~0ull);
  CHECK(h.percentile(99) >= (1ull << 63));
}

TEST(histogram_single_value_reports_that_value) {
  const uint64_t samples[] = {17, 255, 1000, 123456, 987654321ull};
  for (uint64_t v : samples) {
    LatencyHistogram h;
    h.record(v);
    CHECK_EQ(h.percentile(50), v);   // upper bucket edge is clamped to the observed max
  }
}
