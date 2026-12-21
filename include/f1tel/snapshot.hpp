#pragma once
// Snapshot = one JSON document describing the whole dashboard state. The consumer
// thread builds it ~20 times a second; the HTTP server only ever copies a string.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "f1tel/analytics.hpp"

namespace f1tel {

struct Health {
  uint64_t seq = 0;
  double sim_time_s = 0;
  uint64_t frames_total = 0;
  double frames_per_s = 0;
  // source -> decoded, and source -> processed, in microseconds
  double decode_p50_us = 0, decode_p99_us = 0, decode_p999_us = 0, decode_max_us = 0;
  double proc_p50_us = 0, proc_p99_us = 0, proc_p999_us = 0, proc_max_us = 0;
  double ring_peak_pct = 0;
  uint64_t dropped = 0, lost_frames = 0, unknown_id = 0, bad_dlc = 0;
  bool done = false;
  std::string source;
  std::string wait;
  double replay_speed = 1.0;
};

std::string json_escape(const std::string& s);
std::string build_snapshot_json(const Processor& p, const Health& h, const std::vector<TraceSample>& samples);

// Latest-value store with blocking wait, shared between the pipeline and HTTP threads.
class SnapshotStore {
 public:
  void publish(std::string json);
  uint64_t latest(std::string& out) const;  // returns the sequence number (0 = nothing yet)
  // Waits until a snapshot newer than `seq` exists. Returns false on timeout or close.
  bool wait_newer(uint64_t& seq, std::string& out, std::chrono::milliseconds timeout);
  void close();
  bool closed() const;

 private:
  mutable std::mutex m_;
  std::condition_variable cv_;
  std::string json_;
  uint64_t seq_ = 0;
  bool closed_ = false;
};

}  // namespace f1tel
