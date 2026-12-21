#include "f1tel/codec.hpp"

namespace f1tel {

Decoder::Decoder(const Database& db) : db_(db), last_counter_(db.messages().size(), -1) {}

DecodeStatus Decoder::decode(const CanFrame& f, DecodedMessage& out) noexcept {
  ++stats_.frames;
  const int idx = db_.message_index(f.id);
  if (idx < 0) {
    ++stats_.unknown_id;
    return DecodeStatus::UnknownId;
  }
  const MessageDef& m = db_.messages()[static_cast<std::size_t>(idx)];
  if (f.dlc < m.dlc) {
    ++stats_.bad_dlc;
    return DecodeStatus::BadDlc;
  }
  const uint64_t payload = load_le64(f.data.data(), m.dlc);
  out.def = &m;
  out.msg_index = idx;
  out.n = m.signals.size();
  out.lost_before = 0;
  for (std::size_t i = 0; i < m.signals.size(); ++i) {
    const SignalDef& s = m.signals[i];
    out.values[i] = raw_to_physical(s, extract_raw(payload, s.start_bit, s.length));
  }
  if (m.counter_signal >= 0) {
    const SignalDef& cs = m.signals[static_cast<std::size_t>(m.counter_signal)];
    const uint32_t mod = 1u << cs.length;
    const uint32_t cur = extract_raw(payload, cs.start_bit, cs.length);
    int& last = last_counter_[static_cast<std::size_t>(idx)];
    if (last >= 0) {
      const uint32_t expected = (static_cast<uint32_t>(last) + 1u) % mod;
      if (cur != expected) {
        const uint32_t lost = (cur + mod - expected) % mod;
        ++stats_.counter_gaps;
        stats_.lost_frames += lost;
        out.lost_before = lost;
      }
    }
    last = static_cast<int>(cur);
  }
  return DecodeStatus::Ok;
}

Encoder::Encoder(const Database& db) : db_(db), counters_(db.messages().size(), 0) {}

CanFrame Encoder::encode(int msg_index, const double* values, uint64_t sim_time_ms) {
  const MessageDef& m = db_.messages()[static_cast<std::size_t>(msg_index)];
  uint64_t payload = 0;
  for (std::size_t i = 0; i < m.signals.size(); ++i) {
    const SignalDef& s = m.signals[i];
    uint32_t raw;
    if (static_cast<int>(i) == m.counter_signal) {
      const uint32_t mod = 1u << s.length;
      raw = counters_[static_cast<std::size_t>(msg_index)]++ % mod;
    } else {
      raw = physical_to_raw(s, values[i]);
    }
    payload |= static_cast<uint64_t>(raw) << s.start_bit;
  }
  CanFrame f;
  f.id = m.id;
  f.dlc = static_cast<uint8_t>(m.dlc);
  store_le64(f.data.data(), m.dlc, payload);
  f.sim_time_ms = sim_time_ms;
  return f;
}

}  // namespace f1tel
