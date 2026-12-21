#include "f1tel/common.hpp"

#include <cstdio>

namespace f1tel {

bool parse_wait_strategy(const std::string& text, WaitStrategy& out) {
  if (text == "spin") out = WaitStrategy::Spin;
  else if (text == "yield") out = WaitStrategy::Yield;
  else if (text == "sleep") out = WaitStrategy::Sleep;
  else return false;
  return true;
}

const char* to_string(WaitStrategy w) {
  switch (w) {
    case WaitStrategy::Spin: return "spin";
    case WaitStrategy::Yield: return "yield";
    case WaitStrategy::Sleep: return "sleep";
  }
  return "?";
}

std::string format_lap_time(uint32_t ms) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%u:%02u.%03u", ms / 60000u, (ms % 60000u) / 1000u, ms % 1000u);
  return buf;
}

}  // namespace f1tel
