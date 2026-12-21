#pragma once
// Small shared helpers: monotonic clock, CPU relax hint, idle wait strategies.

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace f1tel {

// Monotonic nanoseconds. Used for latency measurement only, never for wall-clock time.
inline uint64_t now_ns() noexcept {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
  __asm__ __volatile__("yield" ::: "memory");
#else
  std::this_thread::yield();
#endif
}

// How a consumer waits when its queue is empty.
//   Spin  : lowest latency, burns a full core.
//   Yield : gives the core back to the scheduler on every empty poll.
//   Sleep : sleeps 100 us per empty poll; lowest CPU use, highest latency.
enum class WaitStrategy { Spin, Yield, Sleep };

inline void idle_wait(WaitStrategy w) noexcept {
  switch (w) {
    case WaitStrategy::Spin: cpu_relax(); break;
    case WaitStrategy::Yield: std::this_thread::yield(); break;
    case WaitStrategy::Sleep: std::this_thread::sleep_for(std::chrono::microseconds(100)); break;
  }
}

bool parse_wait_strategy(const std::string& text, WaitStrategy& out);
const char* to_string(WaitStrategy w);

// 88412 -> "1:28.412"
std::string format_lap_time(uint32_t ms);

}  // namespace f1tel
