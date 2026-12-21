#pragma once
// The processing stage: consumes decoded messages and maintains car state, lap and
// sector timing, a pace trend, and a set of sensor/bus health checks.
//
// Everything is driven by session time carried in the frames (sim_time_ms), so the
// results are identical whether the replay runs at 1x, 50x or unpaced.

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "f1tel/codec.hpp"

namespace f1tel {

enum class EventType {
  LapCompleted, SignalTimeout, SignalRecovered, StuckSensor, OverTemp, ImplausibleJump, FrameLoss
};
const char* to_string(EventType t);

struct Event {
  uint64_t seq = 0;
  uint64_t sim_ms = 0;
  EventType type = EventType::LapCompleted;
  std::string text;
};

struct CarState {
  double speed_kph = 0, rpm = 0, throttle = 0, brake = 0;
  int gear = 0, drs = 0;
  double brake_temp_c[4] = {0, 0, 0, 0};
  int lap = 0;
  uint64_t sim_ms = 0;
};

struct LapRecord {
  int lap = 0;
  uint32_t time_ms = 0;
  uint32_t sector_ms[3] = {0, 0, 0};
  double top_speed_kph = 0;
  double full_throttle_pct = 0;
  bool valid = false;     // complete lap with a plausible distance
  bool pace_ok = false;   // valid and within the pace threshold of the best lap
};

struct TraceSample {
  uint32_t t_ms;
  float speed, throttle, brake, rpm;
  int8_t gear;
};

struct ProcessorConfig {
  double over_temp_c = 1000.0;
  double over_temp_clear_c = 900.0;
  double jump_kph = 25.0;            // implausible speed change between two 10 ms samples
  unsigned stuck_samples = 50;       // identical RPM readings in a row ...
  double stuck_speed_delta_kph = 20; // ... while speed moves by at least this much
  double timeout_factor = 5.0;       // message is "silent" after this many nominal periods
  double valid_lap_ratio = 1.07;     // laps slower than 107% of best are not used for pace
  double distance_tolerance = 0.10;  // lap distance must be within 10% of the reference lap
  double fuel_ms_per_lap = 0.0;      // optional fuel-burn correction applied before the pace fit
  std::size_t pace_window = 8;       // laps used for the pace trend
  std::size_t max_events = 64;
  std::size_t max_pending_samples = 512;
};

class Processor {
 public:
  explicit Processor(const Database& db, ProcessorConfig cfg = {});

  void on_message(const DecodedMessage& m, uint64_t sim_ms);

  const CarState& state() const { return state_; }
  const std::vector<LapRecord>& laps() const { return laps_; }
  const std::deque<Event>& events() const { return events_; }
  uint64_t event_count() const { return event_seq_; }

  uint32_t current_lap_time_ms() const;
  uint32_t best_lap_ms() const { return best_lap_ms_; }
  const uint32_t* best_sector_ms() const { return best_sector_ms_; }
  // Slope of corrected lap time against lap number over the recent window, in ms per lap.
  // Positive = getting slower. Returns false if fewer than three usable laps exist.
  bool pace_trend_ms_per_lap(double& out) const;

  // Hands over (and clears) the 100 Hz samples collected since the last call.
  void take_samples(std::vector<TraceSample>& out);

 private:
  struct Ref { int msg = -1; int sig = -1; };
  static Ref bind(const Database& db, const char* msg, const char* sig);

  void on_driver(const DecodedMessage& m, uint64_t sim_ms);
  void on_brakes(const DecodedMessage& m, uint64_t sim_ms);
  void on_lap(const DecodedMessage& m, uint64_t sim_ms);
  void complete_lap(int new_lap, uint32_t reported_ms, uint64_t sim_ms);
  void check_timeouts(uint64_t sim_ms);
  void push_event(EventType type, uint64_t sim_ms, std::string text);

  const Database& db_;
  ProcessorConfig cfg_;
  Ref speed_, rpm_, gear_, drs_, throttle_, brake_, temp_[4], lapnum_, lastlap_;
  int driver_msg_, brakes_msg_, lap_msg_;

  CarState state_;
  std::vector<LapRecord> laps_;
  std::deque<Event> events_;
  uint64_t event_seq_ = 0;
  std::vector<TraceSample> pending_;

  // per-message liveness
  std::vector<uint64_t> last_seen_ms_;
  std::vector<bool> seen_, timed_out_;

  // current lap
  bool have_lap_ = false, lap_is_full_ = false;
  int current_lap_ = 0;
  uint64_t lap_start_ms_ = 0;
  double dist_m_ = 0, ref_len_m_ = 0, top_speed_ = 0;
  uint64_t lap_driver_ms_ = 0, full_throttle_ms_ = 0;
  std::vector<std::pair<float, uint32_t>> trace_;   // (distance in lap, ms since lap start)

  uint32_t best_lap_ms_ = 0;
  uint32_t best_sector_ms_[3] = {0, 0, 0};

  // driver-input checks
  bool have_driver_ = false;
  uint64_t last_driver_ms_ = 0, last_jump_event_ms_ = 0;
  bool jump_event_seen_ = false;
  double last_rpm_ = -1, rpm_ref_speed_ = 0;
  unsigned same_rpm_ = 0;
  bool stuck_flag_ = false;
  bool over_temp_flag_[4] = {false, false, false, false};
  uint64_t last_loss_event_ms_ = 0;
  bool loss_event_seen_ = false;
};

}  // namespace f1tel
