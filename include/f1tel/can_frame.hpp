#pragma once
// A classic CAN 2.0A data frame (11-bit identifier, up to 8 data bytes) plus the
// two timestamps the pipeline needs.

#include <array>
#include <cstdint>

namespace f1tel {

struct CanFrame {
  uint32_t id = 0;                 // 11-bit standard identifier
  uint8_t dlc = 0;                 // data length code, 0..8
  std::array<uint8_t, 8> data{};   // payload bytes, byte 0 first
  uint64_t sim_time_ms = 0;        // position on the replay timeline (session time)
  uint64_t ingest_ns = 0;          // steady-clock stamp taken just before the frame enters the queue
};

}  // namespace f1tel
