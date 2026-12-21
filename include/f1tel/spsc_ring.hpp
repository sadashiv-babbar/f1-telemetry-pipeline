#pragma once
// Bounded single-producer / single-consumer lock-free queue.
//
// Design notes
//  * Capacity is a power of two so wrap-around is a mask, not a division.
//  * head_ (written by the producer) and tail_ (written by the consumer) live on
//    separate cache lines to avoid false sharing.
//  * Each side keeps a cached copy of the other side's index and only reloads the
//    shared atomic when the cached value says the queue looks full/empty. In the common
//    case a push or pop touches no cache line owned by the other thread.
//  * Memory ordering: the producer publishes with a release store on head_, the consumer
//    observes it with an acquire load, so slot contents are visible before the index is.
//    The mirror image applies to tail_. Nothing stronger than that is needed.
//  * Indices are free-running 64-bit counters (never wrapped), so "full" is
//    head - tail == N and "empty" is head == tail with no ambiguity and no wasted slot.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace f1tel {

template <typename T, std::size_t N>
class SpscRing {
  static_assert(N >= 2 && (N & (N - 1)) == 0, "capacity must be a power of two");
  static_assert(std::is_trivially_copyable<T>::value, "slots are copied with plain assignment");

 public:
  static constexpr std::size_t capacity() { return N; }

  // Producer thread only.
  bool try_push(const T& item) noexcept {
    const uint64_t h = head_.load(std::memory_order_relaxed);
    if (h - tail_cache_ == N) {
      tail_cache_ = tail_.load(std::memory_order_acquire);
      if (h - tail_cache_ == N) return false;
    }
    buf_[h & (N - 1)] = item;
    head_.store(h + 1, std::memory_order_release);
    return true;
  }

  // Consumer thread only.
  bool try_pop(T& out) noexcept {
    const uint64_t t = tail_.load(std::memory_order_relaxed);
    if (t == head_cache_) {
      head_cache_ = head_.load(std::memory_order_acquire);
      if (t == head_cache_) return false;
    }
    out = buf_[t & (N - 1)];
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }

  // Safe from either thread; the value may be stale by the time you read it.
  std::size_t size_approx() const noexcept {
    const uint64_t t = tail_.load(std::memory_order_acquire);
    const uint64_t h = head_.load(std::memory_order_acquire);
    return static_cast<std::size_t>(h - t);
  }

 private:
  static constexpr std::size_t kLine = 64;
  alignas(kLine) std::atomic<uint64_t> head_{0};
  alignas(kLine) uint64_t tail_cache_ = 0;   // producer's cached view of tail_
  alignas(kLine) std::atomic<uint64_t> tail_{0};
  alignas(kLine) uint64_t head_cache_ = 0;   // consumer's cached view of head_
  alignas(kLine) T buf_[N]{};
};

}  // namespace f1tel
