#pragma once
// Wires the stages together on two threads:
//
//   producer thread                       consumer thread
//   sample source -> faults -> emitter -> [SPSC ring] -> decoder -> processor -> snapshot
//
// The producer paces frames against the wall clock (replay speed multiplier) and stamps
// each frame with a steady-clock time just before pushing it. The consumer measures how
// long after that stamp the frame was decoded and fully processed.

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "f1tel/analytics.hpp"
#include "f1tel/can_frame.hpp"
#include "f1tel/codec.hpp"
#include "f1tel/common.hpp"
#include "f1tel/emitter.hpp"
#include "f1tel/faults.hpp"
#include "f1tel/histogram.hpp"
#include "f1tel/sample.hpp"
#include "f1tel/snapshot.hpp"
#include "f1tel/spsc_ring.hpp"

namespace f1tel {

struct PipelineOptions {
  WaitStrategy wait = WaitStrategy::Yield;
  double replay_speed = 1.0;        // 1 = real time, 10 = ten times faster, 0 = as fast as possible
  unsigned snapshot_interval_ms = 50;
  ProcessorConfig processor;
};

class Pipeline {
 public:
  static constexpr std::size_t kRingCapacity = 4096;

  Pipeline(const Database& db, std::unique_ptr<SampleSource> source, std::vector<Fault> faults,
           PipelineOptions opts, SnapshotStore& store);
  ~Pipeline();
  Pipeline(const Pipeline&) = delete;
  Pipeline& operator=(const Pipeline&) = delete;

  void start();
  void request_stop();
  void join();
  bool finished() const { return finished_.load(std::memory_order_acquire); }

  // Thread-safe view of the car, refreshed with every snapshot (for status lines).
  struct LiveView { double t_s; int lap; double speed_kph; int gear; double throttle, brake; };
  LiveView live() const;

  // Valid to read after join().
  const Processor& processor() const { return processor_; }
  const LatencyHistogram& decode_latency() const { return decode_hist_; }
  const LatencyHistogram& process_latency() const { return proc_hist_; }
  const DecoderStats& decoder_stats() const { return decoder_.stats(); }
  uint64_t dropped_frames() const { return dropped_.load(std::memory_order_relaxed); }
  uint64_t frames_pushed() const { return pushed_.load(std::memory_order_relaxed); }

 private:
  void run_producer();
  void run_consumer();
  void publish(bool done);

  std::unique_ptr<SampleSource> source_;
  PipelineOptions opts_;
  SnapshotStore& store_;
  FrameEmitter emitter_;
  FaultInjector injector_;

  SpscRing<CanFrame, kRingCapacity> ring_;
  Decoder decoder_;
  Processor processor_;
  LatencyHistogram decode_hist_, proc_hist_;

  std::atomic<bool> stop_{false};
  std::atomic<bool> producer_done_{false};
  std::atomic<bool> finished_{false};
  std::atomic<uint64_t> dropped_{0};
  std::atomic<uint64_t> pushed_{0};
  std::atomic<uint64_t> live_ms_{0};
  std::atomic<int> live_lap_{0}, live_gear_{0}, live_speed_x10_{0}, live_throttle_{0}, live_brake_{0};
  std::thread producer_, consumer_;

  // consumer-thread-only bookkeeping for the snapshot
  uint64_t seq_ = 0;
  uint64_t frames_total_ = 0;
  std::size_t ring_peak_ = 0;
  uint64_t rate_ref_ns_ = 0, rate_ref_frames_ = 0;
  double fps_ = 0;
  std::vector<TraceSample> samples_;
};

}  // namespace f1tel
