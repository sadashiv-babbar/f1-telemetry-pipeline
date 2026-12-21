#include "f1tel/faults.hpp"

#include <cstdio>
#include <cstring>

namespace f1tel {

bool parse_fault(const std::string& spec, Fault& out, std::string& error) {
  const auto at = spec.find('@');
  const auto plus = spec.find('+');
  if (at == std::string::npos || plus == std::string::npos || plus < at) {
    error = "expected kind@start+duration, e.g. dropout@40+3";
    return false;
  }
  const std::string kind = spec.substr(0, at);
  if (kind == "dropout") out.kind = FaultKind::Dropout;
  else if (kind == "stuck") out.kind = FaultKind::Stuck;
  else if (kind == "spike") out.kind = FaultKind::Spike;
  else if (kind == "overheat") out.kind = FaultKind::Overheat;
  else if (kind == "loss") out.kind = FaultKind::Loss;
  else {
    error = "unknown fault kind '" + kind + "' (dropout, stuck, spike, overheat, loss)";
    return false;
  }
  double start = 0, dur = 0;
  if (std::sscanf(spec.c_str() + at + 1, "%lf+%lf", &start, &dur) != 2 || start < 0 || dur < 0) {
    error = "start and duration must be non-negative numbers of seconds";
    return false;
  }
  out.start_s = start;
  out.duration_s = dur;
  return true;
}

FaultInjector::FaultInjector(const Database& db, std::vector<Fault> faults, uint64_t seed)
    : faults_(std::move(faults)), rng_(seed) {
  if (const auto* m = db.find(256)) driver_id_ = m->id;
  if (const auto* m = db.find(512)) brake_id_ = m->id;
  if (faults_.size() > 16) faults_.resize(16);
}

bool FaultInjector::active(const Fault& f, uint32_t t_ms) const {
  const double t = t_ms / 1000.0;
  return t >= f.start_s && t < f.start_s + f.duration_s;
}

void FaultInjector::apply(Sample& s) {
  now_ms_ = s.t_ms;
  bool stuck_now = false;
  for (std::size_t i = 0; i < faults_.size(); ++i) {
    const Fault& f = faults_[i];
    switch (f.kind) {
      case FaultKind::Stuck:
        if (active(f, s.t_ms)) {
          if (frozen_rpm_ < 0) frozen_rpm_ = s.rpm;
          s.rpm = frozen_rpm_;
          stuck_now = true;
        }
        break;
      case FaultKind::Spike:
        if (!spiked_[i] && s.t_ms / 1000.0 >= f.start_s) {
          s.speed_kph += 120.0;
          spiked_[i] = true;
        }
        break;
      case FaultKind::Overheat:
        if (active(f, s.t_ms)) s.brake_temp_c[0] = 1100.0 + 0.1 * (s.t_ms % 100);
        break;
      default: break;
    }
  }
  if (!stuck_now) frozen_rpm_ = -1;
}

bool FaultInjector::should_drop(const CanFrame& fr) {
  for (const Fault& f : faults_) {
    if (!active(f, static_cast<uint32_t>(fr.sim_time_ms))) continue;
    if (f.kind == FaultKind::Dropout && fr.id == brake_id_) return true;
    if (f.kind == FaultKind::Loss && fr.id == driver_id_ && rng_.uniform() < 0.10) return true;
  }
  return false;
}

}  // namespace f1tel
