#include "f1tel/pipeline.hpp"

#include <algorithm>

namespace f1tel {

Pipeline::Pipeline(const Database& db, std::unique_ptr<SampleSource> source, std::vector<Fault> faults,
                   PipelineOptions opts, SnapshotStore& store)
    : source_(std::move(source)),
      opts_(opts),
      store_(store),
      emitter_(db),
      injector_(db, std::move(faults)),
      decoder_(db),
      processor_(db, opts.processor) {
  samples_.reserve(opts.processor.max_pending_samples);
}

Pipeline::~Pipeline() {
  request_stop();
  join();
}

void Pipeline::start() {
  consumer_ = std::thread([this] { run_consumer(); });
  producer_ = std::thread([this] { run_producer(); });
}

void Pipeline::request_stop() { stop_.store(true, std::memory_order_relaxed); }

void Pipeline::join() {
  if (producer_.joinable()) producer_.join();
  if (consumer_.joinable()) consumer_.join();
}

void Pipeline::run_producer() {
  Sample s;
  CanFrame frames[3];
  const bool paced = opts_.replay_speed > 0.0;
  const uint64_t start = now_ns();

  while (!stop_.load(std::memory_order_relaxed) && source_->next(s)) {
    if (paced) {
      const uint64_t due = start + static_cast<uint64_t>(static_cast<double>(s.t_ms) * 1e6 / opts_.replay_speed);
      for (;;) {
        const uint64_t now = now_ns();
        if (now >= due || stop_.load(std::memory_order_relaxed)) break;
        const uint64_t remaining = due - now;
        std::this_thread::sleep_for(std::chrono::nanoseconds(std::min<uint64_t>(remaining, 2000000)));
      }
    }
    injector_.apply(s);
    const std::size_t n = emitter_.emit(s, frames);
    for (std::size_t i = 0; i < n; ++i) {
      if (injector_.should_drop(frames[i])) continue;
      if (paced) {
        // A real bus does not wait for a slow receiver: if the queue is full the frame is lost.
        frames[i].ingest_ns = now_ns();
        if (ring_.try_push(frames[i])) pushed_.fetch_add(1, std::memory_order_relaxed);
        else dropped_.fetch_add(1, std::memory_order_relaxed);
      } else {
        // Unpaced replay applies back-pressure instead, so every frame is processed.
        for (;;) {
          frames[i].ingest_ns = now_ns();
          if (ring_.try_push(frames[i])) { pushed_.fetch_add(1, std::memory_order_relaxed); break; }
          if (stop_.load(std::memory_order_relaxed)) break;
          std::this_thread::yield();
        }
      }
    }
  }
  producer_done_.store(true, std::memory_order_release);
}

void Pipeline::run_consumer() {
  CanFrame f;
  DecodedMessage dm;
  const uint64_t interval_ns = static_cast<uint64_t>(opts_.snapshot_interval_ms) * 1000000ull;
  uint64_t last_pub = now_ns();
  rate_ref_ns_ = last_pub;

  for (;;) {
    ring_peak_ = std::max(ring_peak_, ring_.size_approx());
    bool got = false;
    unsigned burst = 0;
    while (ring_.try_pop(f)) {
      got = true;
      ++frames_total_;
      if (decoder_.decode(f, dm) == DecodeStatus::Ok) {
        const uint64_t t1 = now_ns();
        decode_hist_.record(t1 > f.ingest_ns ? t1 - f.ingest_ns : 0);
        processor_.on_message(dm, f.sim_time_ms);
        const uint64_t t2 = now_ns();
        proc_hist_.record(t2 > f.ingest_ns ? t2 - f.ingest_ns : 0);
      }
      if (++burst >= 256) break;   // keep snapshots flowing even if the queue never drains
    }
    const uint64_t now = now_ns();
    if (now - last_pub >= interval_ns) {
      publish(false);
      last_pub = now;
    }
    if (!got) {
      if (producer_done_.load(std::memory_order_acquire) && ring_.size_approx() == 0) break;
      idle_wait(opts_.wait);
    }
  }
  publish(true);
  finished_.store(true, std::memory_order_release);
}

Pipeline::LiveView Pipeline::live() const {
  LiveView v;
  v.t_s = static_cast<double>(live_ms_.load(std::memory_order_relaxed)) / 1000.0;
  v.lap = live_lap_.load(std::memory_order_relaxed);
  v.gear = live_gear_.load(std::memory_order_relaxed);
  v.speed_kph = live_speed_x10_.load(std::memory_order_relaxed) / 10.0;
  v.throttle = live_throttle_.load(std::memory_order_relaxed);
  v.brake = live_brake_.load(std::memory_order_relaxed);
  return v;
}

void Pipeline::publish(bool done) {
  const uint64_t now = now_ns();
  {
    const CarState& c = processor_.state();
    live_ms_.store(c.sim_ms, std::memory_order_relaxed);
    live_lap_.store(c.lap, std::memory_order_relaxed);
    live_gear_.store(c.gear, std::memory_order_relaxed);
    live_speed_x10_.store(static_cast<int>(c.speed_kph * 10.0), std::memory_order_relaxed);
    live_throttle_.store(static_cast<int>(c.throttle), std::memory_order_relaxed);
    live_brake_.store(static_cast<int>(c.brake), std::memory_order_relaxed);
  }
  if (now - rate_ref_ns_ >= 1000000000ull) {
    fps_ = static_cast<double>(frames_total_ - rate_ref_frames_) * 1e9 / static_cast<double>(now - rate_ref_ns_);
    rate_ref_ns_ = now;
    rate_ref_frames_ = frames_total_;
  }
  Health h;
  h.seq = ++seq_;
  h.sim_time_s = static_cast<double>(processor_.state().sim_ms) / 1000.0;
  h.frames_total = frames_total_;
  h.frames_per_s = fps_;
  h.decode_p50_us = decode_hist_.percentile(50) / 1000.0;
  h.decode_p99_us = decode_hist_.percentile(99) / 1000.0;
  h.decode_p999_us = decode_hist_.percentile(99.9) / 1000.0;
  h.decode_max_us = decode_hist_.max() / 1000.0;
  h.proc_p50_us = proc_hist_.percentile(50) / 1000.0;
  h.proc_p99_us = proc_hist_.percentile(99) / 1000.0;
  h.proc_p999_us = proc_hist_.percentile(99.9) / 1000.0;
  h.proc_max_us = proc_hist_.max() / 1000.0;
  h.ring_peak_pct = 100.0 * static_cast<double>(ring_peak_) / static_cast<double>(kRingCapacity);
  ring_peak_ = 0;
  h.dropped = dropped_.load(std::memory_order_relaxed);
  h.lost_frames = decoder_.stats().lost_frames;
  h.unknown_id = decoder_.stats().unknown_id;
  h.bad_dlc = decoder_.stats().bad_dlc;
  h.done = done;
  h.source = source_->describe();
  h.wait = to_string(opts_.wait);
  h.replay_speed = opts_.replay_speed;
  processor_.take_samples(samples_);
  store_.publish(build_snapshot_json(processor_, h, samples_));
}

}  // namespace f1tel
