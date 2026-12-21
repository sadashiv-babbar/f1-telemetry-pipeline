#pragma once
// Bit-level signal packing plus the Decoder (frame -> physical values) and the
// Encoder (physical values -> frame) built on top of a DBC Database.

#include <cmath>
#include <cstdint>
#include <vector>

#include "f1tel/can_frame.hpp"
#include "f1tel/dbc.hpp"

namespace f1tel {

// ---- bit helpers (little-endian / Intel byte order) -----------------------------------

inline uint64_t load_le64(const uint8_t* d, unsigned dlc) noexcept {
  uint64_t v = 0;
  for (unsigned i = 0; i < dlc && i < 8; ++i) v |= static_cast<uint64_t>(d[i]) << (8 * i);
  return v;
}

inline void store_le64(uint8_t* d, unsigned dlc, uint64_t v) noexcept {
  for (unsigned i = 0; i < dlc && i < 8; ++i) d[i] = static_cast<uint8_t>(v >> (8 * i));
}

inline uint32_t extract_raw(uint64_t payload, unsigned start, unsigned len) noexcept {
  const uint64_t mask = (len >= 64) ? ~0ull : ((1ull << len) - 1);
  return static_cast<uint32_t>((payload >> start) & mask);
}

inline double raw_to_physical(const SignalDef& s, uint32_t raw) noexcept {
  if (s.is_signed) {
    int64_t v = raw;
    if (s.length < 32 && ((raw >> (s.length - 1)) & 1u)) v -= (1ll << s.length);
    else if (s.length == 32) v = static_cast<int32_t>(raw);
    return static_cast<double>(v) * s.factor + s.offset;
  }
  return static_cast<double>(raw) * s.factor + s.offset;
}

// Converts a physical value to the raw bit pattern, clamping to the signal's declared
// range and to what its bit width can represent.
inline uint32_t physical_to_raw(const SignalDef& s, double phys) noexcept {
  if (s.max > s.min) {
    if (phys < s.min) phys = s.min;
    if (phys > s.max) phys = s.max;
  }
  double r = std::nearbyint((phys - s.offset) / s.factor);
  const uint64_t mask = (s.length >= 32) ? 0xFFFFFFFFull : ((1ull << s.length) - 1);
  if (s.is_signed) {
    const double lo = -static_cast<double>(1ull << (s.length - 1));
    const double hi = static_cast<double>((1ull << (s.length - 1)) - 1);
    if (r < lo) r = lo;
    if (r > hi) r = hi;
    return static_cast<uint32_t>(static_cast<uint64_t>(static_cast<int64_t>(r)) & mask);
  }
  if (r < 0) r = 0;
  if (r > static_cast<double>(mask)) r = static_cast<double>(mask);
  return static_cast<uint32_t>(static_cast<uint64_t>(r) & mask);
}

// ---- Decoder --------------------------------------------------------------------------

struct DecodedMessage {
  const MessageDef* def = nullptr;
  int msg_index = -1;
  double values[kMaxSignals] = {};  // physical values, same order as def->signals
  std::size_t n = 0;
  uint32_t lost_before = 0;         // frames missed since the previous frame of this message
};

enum class DecodeStatus { Ok, UnknownId, BadDlc };

struct DecoderStats {
  uint64_t frames = 0;
  uint64_t unknown_id = 0;
  uint64_t bad_dlc = 0;
  uint64_t counter_gaps = 0;   // number of times a rolling-counter jump was seen
  uint64_t lost_frames = 0;    // total frames inferred missing from those jumps
};

// Not thread-safe: one Decoder per consumer thread. decode() never allocates.
class Decoder {
 public:
  explicit Decoder(const Database& db);
  DecodeStatus decode(const CanFrame& frame, DecodedMessage& out) noexcept;
  const DecoderStats& stats() const { return stats_; }

 private:
  const Database& db_;
  std::vector<int> last_counter_;  // per message, -1 = none seen yet
  DecoderStats stats_;
};

// ---- Encoder --------------------------------------------------------------------------

class Encoder {
 public:
  explicit Encoder(const Database& db);
  // values[i] is the physical value for signal i of the message; the Counter signal is
  // filled in automatically (it increments by one per encoded frame, modulo its width).
  CanFrame encode(int msg_index, const double* values, uint64_t sim_time_ms);

 private:
  const Database& db_;
  std::vector<uint32_t> counters_;
};

}  // namespace f1tel
