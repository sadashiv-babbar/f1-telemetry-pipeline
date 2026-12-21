#pragma once
// A small DBC parser. DBC is the file format automotive tools use to describe which
// signals live in which CAN frame. This parser supports the subset the project needs:
//
//   BO_ <id> <Name>: <dlc> <node>
//    SG_ <Name> : <start>|<len>@1<+|-> (<factor>,<offset>) [<min>|<max>] "<unit>" <nodes>
//   BA_ "GenMsgCycleTime" BO_ <id> <ms>;
//
// Only little-endian (Intel, "@1") signals are accepted, 11-bit identifiers only, and
// multiplexed signals are rejected with a clear error instead of being decoded wrongly.

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <vector>

namespace f1tel {

constexpr std::size_t kMaxSignals = 16;

struct DbcError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct SignalDef {
  std::string name;
  unsigned start_bit = 0;
  unsigned length = 0;
  bool is_signed = false;
  double factor = 1.0;
  double offset = 0.0;
  double min = 0.0;  // min == max means "no range given"
  double max = 0.0;
  std::string unit;
};

struct MessageDef {
  uint32_t id = 0;
  std::string name;
  unsigned dlc = 8;
  unsigned cycle_ms = 0;       // 0 = not periodic / unknown
  std::vector<SignalDef> signals;
  int counter_signal = -1;     // index of the signal named "Counter", or -1

  int signal_index(const std::string& signal_name) const;
};

class Database {
 public:
  static Database parse(std::istream& in);
  static Database parse_string(const std::string& text);
  static Database load(const std::string& path);

  const std::vector<MessageDef>& messages() const { return msgs_; }

  // O(1) lookup used on the hot path. Returns -1 for unknown identifiers.
  int message_index(uint32_t id) const { return id < kIdSpace ? by_id_[id] : -1; }
  int message_index(const std::string& name) const;
  const MessageDef* find(uint32_t id) const;

 private:
  static constexpr uint32_t kIdSpace = 2048;
  std::vector<MessageDef> msgs_;
  std::array<int16_t, kIdSpace> by_id_{};
  void finalize();
};

}  // namespace f1tel
