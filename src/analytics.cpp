#include "f1tel/analytics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

#include "f1tel/common.hpp"

namespace f1tel {

const char* to_string(EventType t) {
  switch (t) {
    case EventType::LapCompleted: return "lap";
    case EventType::SignalTimeout: return "timeout";
    case EventType::SignalRecovered: return "recovered";
    case EventType::StuckSensor: return "stuck";
    case EventType::OverTemp: return "overtemp";
    case EventType::ImplausibleJump: return "jump";
    case EventType::FrameLoss: return "loss";
  }
  return "?";
}

Processor::Ref Processor::bind(const Database& db, const char* msg, const char* sig) {
  Ref r;
  r.msg = db.message_index(std::string(msg));
  if (r.msg < 0) throw std::runtime_error(std::string("DBC is missing message ") + msg);
  r.sig = db.messages()[static_cast<std::size_t>(r.msg)].signal_index(sig);
  if (r.sig < 0) throw std::runtime_error(std::string("DBC message ") + msg + " is missing signal " + sig);
  return r;
}

Processor::Processor(const Database& db, ProcessorConfig cfg) : db_(db), cfg_(cfg) {
  speed_ = bind(db, "DriverInput", "Speed");
  rpm_ = bind(db, "DriverInput", "RPM");
  gear_ = bind(db, "DriverInput", "Gear");
  drs_ = bind(db, "DriverInput", "DRS");
  throttle_ = bind(db, "DriverInput", "Throttle");
  brake_ = bind(db, "DriverInput", "Brake");
  static const char* const names[4] = {"BrakeTempFL", "BrakeTempFR", "BrakeTempRL", "BrakeTempRR"};
  for (int i = 0; i < 4; ++i) temp_[i] = bind(db, "BrakeTemps", names[i]);
  lapnum_ = bind(db, "LapState", "LapNumber");
  lastlap_ = bind(db, "LapState", "LastLapTimeMs");
  driver_msg_ = speed_.msg;
  brakes_msg_ = temp_[0].msg;
  lap_msg_ = lapnum_.msg;

  const std::size_t n = db.messages().size();
  last_seen_ms_.assign(n, 0);
  seen_.assign(n, false);
  timed_out_.assign(n, false);
  pending_.reserve(cfg_.max_pending_samples);
  trace_.reserve(32768);
}

void Processor::push_event(EventType type, uint64_t sim_ms, std::string text) {
  Event e;
  e.seq = ++event_seq_;
  e.sim_ms = sim_ms;
  e.type = type;
  e.text = std::move(text);
  events_.push_back(std::move(e));
  while (events_.size() > cfg_.max_events) events_.pop_front();
}

void Processor::check_timeouts(uint64_t sim_ms) {
  const auto& msgs = db_.messages();
  for (std::size_t i = 0; i < msgs.size(); ++i) {
    if (msgs[i].cycle_ms == 0 || !seen_[i] || timed_out_[i]) continue;
    const double limit = cfg_.timeout_factor * msgs[i].cycle_ms;
    if (static_cast<double>(sim_ms - last_seen_ms_[i]) > limit) {
      timed_out_[i] = true;
      char buf[128];
      std::snprintf(buf, sizeof buf, "%s silent for %.0f ms", msgs[i].name.c_str(),
                    static_cast<double>(sim_ms - last_seen_ms_[i]));
      push_event(EventType::SignalTimeout, sim_ms, buf);
    }
  }
}

void Processor::on_message(const DecodedMessage& m, uint64_t sim_ms) {
  const std::size_t idx = static_cast<std::size_t>(m.msg_index);
  state_.sim_ms = sim_ms;
  check_timeouts(sim_ms);

  if (timed_out_[idx]) {
    timed_out_[idx] = false;
    push_event(EventType::SignalRecovered, sim_ms, m.def->name + " is back");
  }
  seen_[idx] = true;
  last_seen_ms_[idx] = sim_ms;

  if (m.lost_before > 0) {
    // One event per second at most, otherwise a noisy bus drowns the log.
    if (!loss_event_seen_ || sim_ms - last_loss_event_ms_ >= 1000) {
      char buf[128];
      std::snprintf(buf, sizeof buf, "%u frame(s) of %s missing", m.lost_before, m.def->name.c_str());
      push_event(EventType::FrameLoss, sim_ms, buf);
      last_loss_event_ms_ = sim_ms;
      loss_event_seen_ = true;
    }
  }

  if (m.msg_index == driver_msg_) on_driver(m, sim_ms);
  else if (m.msg_index == brakes_msg_) on_brakes(m, sim_ms);
  else if (m.msg_index == lap_msg_) on_lap(m, sim_ms);
}

void Processor::on_driver(const DecodedMessage& m, uint64_t sim_ms) {
  const double speed = m.values[speed_.sig];
  const double rpm = m.values[rpm_.sig];
  const double throttle = m.values[throttle_.sig];

  if (have_driver_) {
    const uint64_t dt = sim_ms - last_driver_ms_;
    dist_m_ += speed / 3.6 * static_cast<double>(dt) / 1000.0;
    if (have_lap_) {
      lap_driver_ms_ += dt;
      if (throttle >= 99.5) full_throttle_ms_ += dt;
    }
    if (std::fabs(speed - state_.speed_kph) > cfg_.jump_kph &&
        (!jump_event_seen_ || sim_ms - last_jump_event_ms_ >= 1000)) {
      char buf[128];
      std::snprintf(buf, sizeof buf, "Speed jumped %.0f -> %.0f km/h in one sample", state_.speed_kph, speed);
      push_event(EventType::ImplausibleJump, sim_ms, buf);
      last_jump_event_ms_ = sim_ms;
      jump_event_seen_ = true;
    }
  }
  have_driver_ = true;
  last_driver_ms_ = sim_ms;

  // Stuck RPM: identical readings while the car clearly changes speed.
  if (rpm == last_rpm_) {
    ++same_rpm_;
    if (same_rpm_ >= cfg_.stuck_samples && !stuck_flag_ &&
        std::fabs(speed - rpm_ref_speed_) >= cfg_.stuck_speed_delta_kph) {
      char buf[128];
      std::snprintf(buf, sizeof buf, "RPM stuck at %.0f for %u samples while speed changed", rpm, same_rpm_);
      push_event(EventType::StuckSensor, sim_ms, buf);
      stuck_flag_ = true;
    }
  } else {
    same_rpm_ = 0;
    rpm_ref_speed_ = speed;
    stuck_flag_ = false;
  }
  last_rpm_ = rpm;

  state_.speed_kph = speed;
  state_.rpm = rpm;
  state_.gear = static_cast<int>(m.values[gear_.sig]);
  state_.drs = static_cast<int>(m.values[drs_.sig]);
  state_.throttle = throttle;
  state_.brake = m.values[brake_.sig];
  if (speed > top_speed_) top_speed_ = speed;

  if (have_lap_) {
    trace_.emplace_back(static_cast<float>(dist_m_), static_cast<uint32_t>(sim_ms - lap_start_ms_));
  }
  if (pending_.size() < cfg_.max_pending_samples) {
    pending_.push_back(TraceSample{static_cast<uint32_t>(sim_ms), static_cast<float>(speed),
                                   static_cast<float>(throttle), static_cast<float>(state_.brake),
                                   static_cast<float>(rpm), static_cast<int8_t>(state_.gear)});
  }
}

void Processor::on_brakes(const DecodedMessage& m, uint64_t sim_ms) {
  static const char* const wheel[4] = {"FL", "FR", "RL", "RR"};
  for (int i = 0; i < 4; ++i) {
    const double t = m.values[temp_[i].sig];
    state_.brake_temp_c[i] = t;
    if (t > cfg_.over_temp_c && !over_temp_flag_[i]) {
      over_temp_flag_[i] = true;
      char buf[96];
      std::snprintf(buf, sizeof buf, "Brake temperature %s at %.0f \xC2\xB0""C", wheel[i], t);
      push_event(EventType::OverTemp, sim_ms, buf);
    } else if (t < cfg_.over_temp_clear_c) {
      over_temp_flag_[i] = false;
    }
  }
}

void Processor::on_lap(const DecodedMessage& m, uint64_t sim_ms) {
  const int lap = static_cast<int>(m.values[lapnum_.sig]);
  const uint32_t reported = static_cast<uint32_t>(m.values[lastlap_.sig]);
  state_.lap = lap;
  if (!have_lap_) {
    have_lap_ = true;
    current_lap_ = lap;
    lap_start_ms_ = sim_ms;
    lap_is_full_ = (lap == 1);   // a stream that starts mid-lap gives a partial first lap
    dist_m_ = 0;
    trace_.clear();
    return;
  }
  if (lap != current_lap_) complete_lap(lap, reported, sim_ms);
}

void Processor::complete_lap(int new_lap, uint32_t reported_ms, uint64_t sim_ms) {
  LapRecord rec;
  rec.lap = current_lap_;
  rec.time_ms = reported_ms ? reported_ms : static_cast<uint32_t>(sim_ms - lap_start_ms_);
  rec.top_speed_kph = top_speed_;
  rec.full_throttle_pct = lap_driver_ms_ ? 100.0 * static_cast<double>(full_throttle_ms_) / static_cast<double>(lap_driver_ms_) : 0.0;

  if (lap_is_full_ && ref_len_m_ <= 0.0) ref_len_m_ = dist_m_;

  bool sectors_ok = false;
  if (lap_is_full_ && ref_len_m_ > 0.0 &&
      std::fabs(dist_m_ - ref_len_m_) <= cfg_.distance_tolerance * ref_len_m_) {
    // Find the time at which the car passed 1/3 and 2/3 of the reference lap length.
    double at[2] = {0, 0};
    bool got[2] = {false, false};
    for (std::size_t i = 0; i < trace_.size() && !(got[0] && got[1]); ++i) {
      for (int s = 0; s < 2; ++s) {
        const double mark = ref_len_m_ * (s + 1) / 3.0;
        if (got[s] || trace_[i].first < mark) continue;
        double t = trace_[i].second;
        if (i > 0 && trace_[i].first > trace_[i - 1].first) {
          const double f = (mark - trace_[i - 1].first) / (trace_[i].first - trace_[i - 1].first);
          t = trace_[i - 1].second + f * (static_cast<double>(trace_[i].second) - trace_[i - 1].second);
        }
        at[s] = t;
        got[s] = true;
      }
    }
    if (got[0] && got[1] && at[1] > at[0] && at[1] < rec.time_ms) {
      rec.sector_ms[0] = static_cast<uint32_t>(std::llround(at[0]));
      rec.sector_ms[1] = static_cast<uint32_t>(std::llround(at[1] - at[0]));
      rec.sector_ms[2] = rec.time_ms - rec.sector_ms[0] - rec.sector_ms[1];
      sectors_ok = true;
    }
  }
  rec.valid = sectors_ok;
  const uint32_t previous_best = best_lap_ms_;
  if (rec.valid) {
    if (best_lap_ms_ == 0 || rec.time_ms < best_lap_ms_) best_lap_ms_ = rec.time_ms;
    for (int s = 0; s < 3; ++s)
      if (best_sector_ms_[s] == 0 || rec.sector_ms[s] < best_sector_ms_[s]) best_sector_ms_[s] = rec.sector_ms[s];
    // Lap 1 (standing start, full tanks, traffic) never counts towards pace.
    rec.pace_ok = rec.lap > 1 && rec.time_ms <= cfg_.valid_lap_ratio * best_lap_ms_;
  }

  char buf[128];
  const std::string lap_text = format_lap_time(rec.time_ms);
  if (!rec.valid) {
    std::snprintf(buf, sizeof buf, "Lap %d: %s (not counted)", rec.lap, lap_text.c_str());
  } else if (previous_best == 0) {
    std::snprintf(buf, sizeof buf, "Lap %d: %s (first timed lap)", rec.lap, lap_text.c_str());
  } else if (rec.time_ms < previous_best) {
    std::snprintf(buf, sizeof buf, "Lap %d: %s (new best, -%.3f)", rec.lap, lap_text.c_str(),
                  (previous_best - rec.time_ms) / 1000.0);
  } else {
    std::snprintf(buf, sizeof buf, "Lap %d: %s (+%.3f)", rec.lap, lap_text.c_str(),
                  (rec.time_ms - previous_best) / 1000.0);
  }
  push_event(EventType::LapCompleted, sim_ms, buf);
  laps_.push_back(rec);

  // The new lap starts here; any lap after the first is by definition a full lap.
  current_lap_ = new_lap;
  lap_start_ms_ = sim_ms;
  lap_is_full_ = true;
  dist_m_ = 0;
  top_speed_ = 0;
  lap_driver_ms_ = 0;
  full_throttle_ms_ = 0;
  trace_.clear();
}

uint32_t Processor::current_lap_time_ms() const {
  return have_lap_ ? static_cast<uint32_t>(state_.sim_ms - lap_start_ms_) : 0;
}

bool Processor::pace_trend_ms_per_lap(double& out) const {
  std::vector<std::pair<double, double>> pts;
  for (auto it = laps_.rbegin(); it != laps_.rend() && pts.size() < cfg_.pace_window; ++it) {
    if (!it->pace_ok) continue;
    pts.emplace_back(it->lap, it->time_ms + cfg_.fuel_ms_per_lap * (it->lap - 1));
  }
  if (pts.size() < 3) return false;
  double mx = 0, my = 0;
  for (auto& p : pts) { mx += p.first; my += p.second; }
  mx /= static_cast<double>(pts.size());
  my /= static_cast<double>(pts.size());
  double sxy = 0, sxx = 0;
  for (auto& p : pts) { sxy += (p.first - mx) * (p.second - my); sxx += (p.first - mx) * (p.first - mx); }
  if (sxx <= 0) return false;
  out = sxy / sxx;
  return true;
}

void Processor::take_samples(std::vector<TraceSample>& out) {
  out.swap(pending_);
  pending_.clear();
  if (pending_.capacity() < cfg_.max_pending_samples) pending_.reserve(cfg_.max_pending_samples);
}

}  // namespace f1tel
