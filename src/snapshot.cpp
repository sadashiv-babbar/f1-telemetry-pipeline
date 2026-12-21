#include "f1tel/snapshot.hpp"

#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace f1tel {
namespace {

void appendf(std::string& s, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void appendf(std::string& s, const char* fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n > 0) s.append(buf, static_cast<std::size_t>(n < static_cast<int>(sizeof buf) ? n : static_cast<int>(sizeof buf) - 1));
}

// JSON has no NaN/Infinity; emit null instead of producing an invalid document.
void num(std::string& s, double v, int prec = 3) {
  if (!std::isfinite(v)) { s += "null"; return; }
  appendf(s, "%.*f", prec, v);
}

}  // namespace

std::string json_escape(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 2);
  for (unsigned char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) appendf(out, "\\u%04x", c);
        else out.push_back(static_cast<char>(c));   // UTF-8 bytes pass through unchanged
    }
  }
  return out;
}

std::string build_snapshot_json(const Processor& p, const Health& h, const std::vector<TraceSample>& samples) {
  std::string s;
  s.reserve(4096);
  const CarState& c = p.state();

  appendf(s, "{\"seq\":%llu,\"done\":%s,\"source\":\"%s\",\"t\":", static_cast<unsigned long long>(h.seq),
          h.done ? "true" : "false", json_escape(h.source).c_str());
  num(s, static_cast<double>(c.sim_ms) / 1000.0, 2);

  appendf(s, ",\"car\":{\"speed\":");
  num(s, c.speed_kph, 1);
  appendf(s, ",\"rpm\":%.0f,\"gear\":%d,\"drs\":%d,\"throttle\":", c.rpm, c.gear, c.drs);
  num(s, c.throttle, 0);
  appendf(s, ",\"brake\":");
  num(s, c.brake, 0);
  appendf(s, ",\"temps\":[");
  for (int i = 0; i < 4; ++i) { if (i) s += ','; num(s, c.brake_temp_c[i], 0); }
  appendf(s, "]}");

  appendf(s, ",\"lap\":{\"number\":%d,\"time_ms\":%u,\"best_ms\":%u,\"best_sectors\":[%u,%u,%u],\"pace_trend_ms\":",
          c.lap, p.current_lap_time_ms(), p.best_lap_ms(), p.best_sector_ms()[0], p.best_sector_ms()[1],
          p.best_sector_ms()[2]);
  double trend = 0;
  if (p.pace_trend_ms_per_lap(trend)) num(s, trend, 1); else s += "null";
  s += '}';

  s += ",\"laps\":[";
  const auto& laps = p.laps();
  const std::size_t first = laps.size() > 8 ? laps.size() - 8 : 0;
  for (std::size_t i = first; i < laps.size(); ++i) {
    const LapRecord& l = laps[i];
    if (i > first) s += ',';
    appendf(s, "{\"lap\":%d,\"ms\":%u,\"s\":[%u,%u,%u],\"top\":", l.lap, l.time_ms, l.sector_ms[0],
            l.sector_ms[1], l.sector_ms[2]);
    num(s, l.top_speed_kph, 0);
    appendf(s, ",\"ft\":");
    num(s, l.full_throttle_pct, 0);
    appendf(s, ",\"valid\":%s,\"pace\":%s}", l.valid ? "true" : "false", l.pace_ok ? "true" : "false");
  }
  s += ']';

  s += ",\"events\":[";
  const auto& ev = p.events();
  std::size_t shown = 0;
  for (auto it = ev.rbegin(); it != ev.rend() && shown < 12; ++it, ++shown) {
    if (shown) s += ',';
    appendf(s, "{\"id\":%llu,\"t\":", static_cast<unsigned long long>(it->seq));
    num(s, static_cast<double>(it->sim_ms) / 1000.0, 2);
    appendf(s, ",\"type\":\"%s\",\"text\":\"%s\"}", to_string(it->type), json_escape(it->text).c_str());
  }
  s += ']';

  s += ",\"samples\":[";
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const TraceSample& t = samples[i];
    if (i) s += ',';
    appendf(s, "[%u,%.1f,%.0f,%.0f,%.0f,%d]", t.t_ms, static_cast<double>(t.speed),
            static_cast<double>(t.throttle), static_cast<double>(t.brake), static_cast<double>(t.rpm),
            static_cast<int>(t.gear));
  }
  s += ']';

  appendf(s, ",\"health\":{\"frames\":%llu,\"fps\":", static_cast<unsigned long long>(h.frames_total));
  num(s, h.frames_per_s, 0);
  appendf(s, ",\"decode_us\":[");
  num(s, h.decode_p50_us, 1); s += ','; num(s, h.decode_p99_us, 1); s += ',';
  num(s, h.decode_p999_us, 1); s += ','; num(s, h.decode_max_us, 1);
  appendf(s, "],\"proc_us\":[");
  num(s, h.proc_p50_us, 1); s += ','; num(s, h.proc_p99_us, 1); s += ',';
  num(s, h.proc_p999_us, 1); s += ','; num(s, h.proc_max_us, 1);
  appendf(s, "],\"ring_peak_pct\":");
  num(s, h.ring_peak_pct, 1);
  appendf(s, ",\"dropped\":%llu,\"lost\":%llu,\"unknown\":%llu,\"bad_dlc\":%llu,\"wait\":\"%s\",\"speed\":",
          static_cast<unsigned long long>(h.dropped), static_cast<unsigned long long>(h.lost_frames),
          static_cast<unsigned long long>(h.unknown_id), static_cast<unsigned long long>(h.bad_dlc),
          json_escape(h.wait).c_str());
  num(s, h.replay_speed, 2);
  s += "}}";
  return s;
}

void SnapshotStore::publish(std::string json) {
  {
    std::lock_guard<std::mutex> lock(m_);
    json_ = std::move(json);
    ++seq_;
  }
  cv_.notify_all();
}

uint64_t SnapshotStore::latest(std::string& out) const {
  std::lock_guard<std::mutex> lock(m_);
  out = json_;
  return seq_;
}

bool SnapshotStore::wait_newer(uint64_t& seq, std::string& out, std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(m_);
  cv_.wait_for(lock, timeout, [&] { return closed_ || seq_ > seq; });
  if (closed_ || seq_ <= seq) return false;
  out = json_;
  seq = seq_;
  return true;
}

void SnapshotStore::close() {
  {
    std::lock_guard<std::mutex> lock(m_);
    closed_ = true;
  }
  cv_.notify_all();
}

bool SnapshotStore::closed() const {
  std::lock_guard<std::mutex> lock(m_);
  return closed_;
}

}  // namespace f1tel
