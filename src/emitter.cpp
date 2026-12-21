#include "f1tel/emitter.hpp"

#include <stdexcept>
#include <string>

namespace f1tel {
namespace {
int need_msg(const Database& db, const char* name) {
  const int i = db.message_index(std::string(name));
  if (i < 0) throw std::runtime_error(std::string("DBC is missing message ") + name);
  return i;
}
int need_sig(const MessageDef& m, const char* name) {
  const int i = m.signal_index(name);
  if (i < 0) throw std::runtime_error("DBC message " + m.name + " is missing signal " + name);
  return i;
}
}  // namespace

FrameEmitter::FrameEmitter(const Database& db) : enc_(db) {
  driver_ = need_msg(db, "DriverInput");
  brakes_ = need_msg(db, "BrakeTemps");
  lapstate_ = need_msg(db, "LapState");
  const auto& d = db.messages()[static_cast<std::size_t>(driver_)];
  const auto& b = db.messages()[static_cast<std::size_t>(brakes_)];
  const auto& l = db.messages()[static_cast<std::size_t>(lapstate_)];
  s_speed_ = need_sig(d, "Speed");
  s_rpm_ = need_sig(d, "RPM");
  s_gear_ = need_sig(d, "Gear");
  s_drs_ = need_sig(d, "DRS");
  s_throttle_ = need_sig(d, "Throttle");
  s_brake_ = need_sig(d, "Brake");
  s_temp_[0] = need_sig(b, "BrakeTempFL");
  s_temp_[1] = need_sig(b, "BrakeTempFR");
  s_temp_[2] = need_sig(b, "BrakeTempRL");
  s_temp_[3] = need_sig(b, "BrakeTempRR");
  s_lap_ = need_sig(l, "LapNumber");
  s_lastlap_ = need_sig(l, "LastLapTimeMs");
}

std::size_t FrameEmitter::emit(const Sample& s, CanFrame out[3]) {
  std::size_t n = 0;
  double v[kMaxSignals] = {};

  v[s_speed_] = s.speed_kph;
  v[s_rpm_] = s.rpm;
  v[s_gear_] = s.gear;
  v[s_drs_] = s.drs;
  v[s_throttle_] = s.throttle;
  v[s_brake_] = s.brake;
  out[n++] = enc_.encode(driver_, v, s.t_ms);

  if (tick_ % 2 == 0) {
    double t[kMaxSignals] = {};
    for (int i = 0; i < 4; ++i) t[s_temp_[i]] = s.brake_temp_c[i];
    out[n++] = enc_.encode(brakes_, t, s.t_ms);
  }
  if (tick_ % 10 == 0 || s.lap != last_lap_sent_) {
    double l[kMaxSignals] = {};
    l[s_lap_] = s.lap;
    l[s_lastlap_] = s.last_lap_ms;
    out[n++] = enc_.encode(lapstate_, l, s.t_ms);
    last_lap_sent_ = s.lap;
  }
  ++tick_;
  return n;
}

}  // namespace f1tel
