#pragma once
// Fault injection for demos and tests. Real telemetry misbehaves: sensors stick,
// frames get lost, readings spike. This lets you prove the analytics notice.
//
// Command-line syntax: --inject kind@start_s+duration_s, for example
//   dropout@40+3   brake-temperature frames vanish for 3 s starting at session time 40 s
//   stuck@60+5     the RPM signal freezes
//   spike@75+0     one absurd speed reading
//   overheat@90+4  front-left brake temperature jumps above the limit
//   loss@30+10     about 10% of driver-input frames are dropped

#include <string>
#include <vector>

#include "f1tel/can_frame.hpp"
#include "f1tel/dbc.hpp"
#include "f1tel/sample.hpp"
#include "f1tel/synthetic.hpp"

namespace f1tel {

enum class FaultKind { Dropout, Stuck, Spike, Overheat, Loss };

struct Fault {
  FaultKind kind = FaultKind::Dropout;
  double start_s = 0;
  double duration_s = 0;
};

bool parse_fault(const std::string& spec, Fault& out, std::string& error);

class FaultInjector {
 public:
  FaultInjector(const Database& db, std::vector<Fault> faults, uint64_t seed = 7);
  void apply(Sample& s);                  // modifies sensor values (stuck, spike, overheat)
  bool should_drop(const CanFrame& f);    // true if the bus "loses" this frame
  bool empty() const { return faults_.empty(); }

 private:
  bool active(const Fault& f, uint32_t t_ms) const;
  std::vector<Fault> faults_;
  uint32_t driver_id_ = 0, brake_id_ = 0;
  Rng rng_;
  double frozen_rpm_ = -1;
  bool spiked_[16] = {};
  uint32_t now_ms_ = 0;
};

}  // namespace f1tel
