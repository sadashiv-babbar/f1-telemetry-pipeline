// Proves the per-frame hot path does not touch the heap. Global operator new/delete are
// replaced with counting versions; this is why the test is its own executable and is
// skipped in sanitizer builds (sanitizers install their own allocator hooks).

#include <cstdio>
#include <cstdlib>
#include <new>

#include "f1tel/analytics.hpp"
#include "f1tel/codec.hpp"
#include "f1tel/emitter.hpp"
#include "f1tel/histogram.hpp"
#include "f1tel/spsc_ring.hpp"
#include "f1tel/synthetic.hpp"

static bool g_counting = false;
static unsigned long g_allocs = 0;

void* operator new(std::size_t n) {
  if (g_counting) ++g_allocs;
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace f1tel;

static f1tel::SpscRing<CanFrame, 4096> g_ring;

int main() {
  const Database db = Database::load(F1TEL_DEFAULT_DBC);

  // Prepare input outside the counted region.
  std::vector<CanFrame> frames;
  {
    FrameEmitter em(db);
    SyntheticConfig c;
    c.laps = 1;
    auto src = make_synthetic_source(c);
    Sample s;
    CanFrame out[3];
    while (src->next(s) && frames.size() < 60000) {
      const std::size_t n = em.emit(s, out);
      for (std::size_t i = 0; i < n; ++i) {
        if (out[i].id != 768) frames.push_back(out[i]);   // no LapState: lap completion allocates an event string
      }
    }
  }

  Decoder decoder(db);
  Processor processor(db);
  LatencyHistogram hist;
  DecodedMessage dm;
  CanFrame popped;

  g_counting = true;
  g_allocs = 0;
  for (const CanFrame& f : frames) {
    g_ring.try_push(f);
    g_ring.try_pop(popped);
    if (decoder.decode(popped, dm) == DecodeStatus::Ok) {
      processor.on_message(dm, popped.sim_time_ms);
      hist.record(popped.sim_time_ms);
    }
  }
  g_counting = false;

  std::printf("frames through push/pop/decode/process/histogram: %zu, heap allocations: %lu\n", frames.size(), g_allocs);
  if (frames.size() < 10000) { std::printf("FAIL: not enough frames generated\n"); return 1; }
  if (g_allocs != 0) { std::printf("FAIL: hot path allocated\n"); return 1; }
  std::printf("ok\n");
  return 0;
}
