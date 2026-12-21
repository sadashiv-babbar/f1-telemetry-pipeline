// Benchmarks: decode cost, queue throughput, and end-to-end latency per wait strategy.
// Run on your own machine and put the numbers in docs/BENCHMARKS.md; latency results
// depend heavily on core count and scheduler.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "f1tel/analytics.hpp"
#include "f1tel/codec.hpp"
#include "f1tel/common.hpp"
#include "f1tel/emitter.hpp"
#include "f1tel/spsc_ring.hpp"
#include "f1tel/synthetic.hpp"

using namespace f1tel;

namespace {

std::vector<CanFrame> make_frames(const Database& db, std::size_t want) {
  FrameEmitter em(db);
  SyntheticConfig c;
  c.laps = 0;
  auto src = make_synthetic_source(c);
  std::vector<CanFrame> frames;
  frames.reserve(want + 3);
  Sample s;
  CanFrame out[3];
  while (frames.size() < want && src->next(s)) {
    const std::size_t n = em.emit(s, out);
    for (std::size_t i = 0; i < n; ++i) frames.push_back(out[i]);
  }
  return frames;
}

double pct(std::vector<uint64_t>& v, double p) {
  if (v.empty()) return 0;
  const std::size_t i = std::min(v.size() - 1, static_cast<std::size_t>(p / 100.0 * static_cast<double>(v.size())));
  return static_cast<double>(v[i]) / 1000.0;
}

struct LatencyResult {
  std::vector<uint64_t> decoded_ns, processed_ns;
  uint64_t dropped = 0;
};

LatencyResult run_latency(const Database& db, const std::vector<CanFrame>& src, WaitStrategy w, double rate_hz) {
  static SpscRing<CanFrame, 4096> ring;
  LatencyResult res;
  res.decoded_ns.reserve(src.size());
  res.processed_ns.reserve(src.size());
  std::atomic<bool> done{false};
  std::atomic<uint64_t> pushed{0};
  std::thread consumer([&] {
    Decoder dec(db);
    Processor proc(db);
    CanFrame f;
    DecodedMessage dm;
    uint64_t got = 0;
    for (;;) {
      if (ring.try_pop(f)) {
        if (dec.decode(f, dm) == DecodeStatus::Ok) {
          const uint64_t t1 = now_ns();
          proc.on_message(dm, f.sim_time_ms);
          const uint64_t t2 = now_ns();
          res.decoded_ns.push_back(t1 - f.ingest_ns);
          res.processed_ns.push_back(t2 - f.ingest_ns);
        }
        ++got;
      } else {
        if (done.load(std::memory_order_acquire) && got == pushed.load()) break;
        idle_wait(w);
      }
    }
  });
  const uint64_t period = static_cast<uint64_t>(1e9 / rate_hz);
  uint64_t next = now_ns();
  for (CanFrame f : src) {
    while (now_ns() < next) cpu_relax();
    f.ingest_ns = now_ns();
    if (ring.try_push(f)) pushed.fetch_add(1); else ++res.dropped;
    next += period;
  }
  done.store(true, std::memory_order_release);
  consumer.join();
  return res;
}

}  // namespace

int main(int argc, char** argv) {
  bool quick = false;
  double budget_us = 0;
  std::string dump_dir;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--quick")) quick = true;
    else if (!std::strcmp(argv[i], "--budget-p99-us") && i + 1 < argc) budget_us = std::atof(argv[++i]);
    else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) dump_dir = argv[++i];
    else { std::fprintf(stderr, "usage: %s [--quick] [--budget-p99-us N] [--dump DIR]\n", argv[0]); return 2; }
  }
  const Database db = Database::load(F1TEL_DEFAULT_DBC);
  const std::size_t n_latency = quick ? 20000 : 100000;
  const auto frames = make_frames(db, std::max<std::size_t>(n_latency, 2000000));

  std::printf("# f1tel benchmarks\n\nhardware threads: %u\n\n", std::thread::hardware_concurrency());

  { // decode micro-benchmark
    Decoder dec(db);
    DecodedMessage dm;
    volatile double sink = 0;
    const std::size_t total = quick ? 2000000 : 20000000;
    const uint64_t t0 = now_ns();
    for (std::size_t i = 0; i < total; ++i) {
      dec.decode(frames[i % frames.size()], dm);
      sink = sink + dm.values[0];
    }
    const double ns = static_cast<double>(now_ns() - t0) / static_cast<double>(total);
    std::printf("decode: %.1f ns/frame (%.1f M frames/s, single thread)\n\n", ns, 1e3 / ns);
  }

  { // ring throughput
    static SpscRing<uint64_t, 4096> r;
    const uint64_t total = quick ? 5000000 : 50000000;
    std::thread cons([&] { uint64_t v, n = 0; while (n < total) { if (r.try_pop(v)) ++n; else std::this_thread::yield(); } });
    const uint64_t t0 = now_ns();
    for (uint64_t i = 0; i < total; ++i) while (!r.try_push(i)) std::this_thread::yield();
    cons.join();
    const double s = static_cast<double>(now_ns() - t0) / 1e9;
    std::printf("ring throughput: %.1f M items/s (producer and consumer on separate threads)\n\n", static_cast<double>(total) / s / 1e6);
  }

  std::printf("| wait | rate | stage | p50 us | p99 us | p99.9 us | max us | dropped |\n|---|---|---|---|---|---|---|---|\n");
  bool over_budget = false;
  const double rates[] = {1000, 10000};
  for (WaitStrategy w : {WaitStrategy::Spin, WaitStrategy::Yield, WaitStrategy::Sleep}) {
    for (double rate : rates) {
      const std::size_t n = std::min<std::size_t>(frames.size(), static_cast<std::size_t>(rate * (quick ? 2 : 8)));
      std::vector<CanFrame> src(frames.begin(), frames.begin() + static_cast<std::ptrdiff_t>(std::min(n, n_latency)));
      LatencyResult r = run_latency(db, src, w, rate);
      if (!dump_dir.empty()) {
        std::ofstream o(dump_dir + "/" + to_string(w) + "_" + std::to_string(static_cast<int>(rate)) + ".csv");
        o << "decoded_ns,processed_ns\n";
        for (std::size_t i = 0; i < r.decoded_ns.size(); ++i) o << r.decoded_ns[i] << ',' << r.processed_ns[i] << '\n';
      }
      std::sort(r.decoded_ns.begin(), r.decoded_ns.end());
      std::sort(r.processed_ns.begin(), r.processed_ns.end());
      std::printf("| %s | %.0f Hz | decoded | %.1f | %.1f | %.1f | %.1f | %llu |\n", to_string(w), rate, pct(r.decoded_ns, 50),
                  pct(r.decoded_ns, 99), pct(r.decoded_ns, 99.9), pct(r.decoded_ns, 100), static_cast<unsigned long long>(r.dropped));
      std::printf("| %s | %.0f Hz | processed | %.1f | %.1f | %.1f | %.1f | |\n", to_string(w), rate, pct(r.processed_ns, 50),
                  pct(r.processed_ns, 99), pct(r.processed_ns, 99.9), pct(r.processed_ns, 100));
      if (budget_us > 0 && w == WaitStrategy::Spin && pct(r.processed_ns, 99) > budget_us) over_budget = true;
    }
  }
  if (budget_us > 0) {
    std::printf("\nbudget (spin, processed p99 <= %.0f us): %s\n", budget_us, over_budget ? "EXCEEDED" : "met");
    return over_budget ? 1 : 0;
  }
  return 0;
}
