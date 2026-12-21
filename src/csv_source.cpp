#include "f1tel/csv_source.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

namespace f1tel {
namespace {

struct Row {
  double t_ms = 0, speed = 0, rpm = 0, throttle = 0, brake = 0;
  int gear = 0, drs = 0, lap = 1;
};

std::vector<std::string> split_csv(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : line) {
    if (c == ',') { out.push_back(cur); cur.clear(); }
    else if (c != '\r' && c != '\n') cur.push_back(c);
  }
  out.push_back(cur);
  for (auto& s : out) {
    const auto b = s.find_first_not_of(" \t");
    const auto e = s.find_last_not_of(" \t");
    s = (b == std::string::npos) ? "" : s.substr(b, e - b + 1);
  }
  return out;
}

bool parse_double(const std::string& s, double& v) {
  if (s.empty()) return false;
  char* end = nullptr;
  v = std::strtod(s.c_str(), &end);
  return end && *end == '\0' && std::isfinite(v);
}

class CsvSession final : public SampleSource {
 public:
  CsvSession(std::vector<Row> rows, std::string label, bool has_lap)
      : rows_(std::move(rows)), label_(std::move(label)), has_lap_(has_lap) {
    t_ = rows_.front().t_ms;
    lap_start_t_ = t_;
    current_lap_ = rows_.front().lap;
  }

  bool next(Sample& out) override {
    if (t_ > rows_.back().t_ms) return false;
    while (seg_ + 1 < rows_.size() - 1 && rows_[seg_ + 1].t_ms <= t_) ++seg_;
    const Row& a = rows_[seg_];
    const Row& b = rows_[std::min(seg_ + 1, rows_.size() - 1)];
    const double span = b.t_ms - a.t_ms;
    const double f = span > 0 ? std::min(1.0, std::max(0.0, (t_ - a.t_ms) / span)) : 0.0;
    const bool past_b = t_ >= b.t_ms;
    const Row& hold = past_b ? b : a;   // zero-order hold for discrete fields

    out.t_ms = static_cast<uint32_t>(std::llround(t_ - rows_.front().t_ms));
    out.speed_kph = a.speed + (b.speed - a.speed) * f;
    out.rpm = a.rpm + (b.rpm - a.rpm) * f;
    out.throttle = a.throttle + (b.throttle - a.throttle) * f;
    out.brake = a.brake + (b.brake - a.brake) * f;
    out.gear = hold.gear;
    out.drs = hold.drs;

    if (has_lap_ && hold.lap != current_lap_) {
      last_lap_ms_ = static_cast<uint32_t>(std::llround(t_ - lap_start_t_));
      lap_start_t_ = t_;
      current_lap_ = hold.lap;
    }
    out.lap = current_lap_;
    out.last_lap_ms = last_lap_ms_;

    thermal_.step(out.brake, out.speed_kph / 3.6, kSampleStepMs / 1000.0);
    for (int i = 0; i < 4; ++i) out.brake_temp_c[i] = thermal_.temp_c(i);

    t_ += kSampleStepMs;
    return true;
  }

  std::string describe() const override { return "CSV replay " + label_; }

 private:
  std::vector<Row> rows_;
  std::string label_;
  bool has_lap_;
  BrakeThermalModel thermal_;
  double t_ = 0, lap_start_t_ = 0;
  std::size_t seg_ = 0;
  int current_lap_ = 1;
  uint32_t last_lap_ms_ = 0;
};

}  // namespace

std::unique_ptr<SampleSource> make_csv_source_from_text(const std::string& text, const std::string& label) {
  std::istringstream in(text);
  std::string line;
  if (!std::getline(in, line)) throw CsvError(label + ": file is empty");
  const auto header = split_csv(line);
  auto col = [&](const char* name) {
    for (std::size_t i = 0; i < header.size(); ++i)
      if (header[i] == name) return static_cast<int>(i);
    return -1;
  };
  const int c_t = col("t_ms"), c_speed = col("speed"), c_rpm = col("rpm"), c_gear = col("gear"),
            c_thr = col("throttle"), c_brk = col("brake"), c_drs = col("drs"), c_lap = col("lap");
  if (c_t < 0 || c_speed < 0) throw CsvError(label + ": header must contain t_ms and speed columns");

  std::vector<Row> rows;
  int line_no = 1;
  while (std::getline(in, line)) {
    ++line_no;
    if (line.find_first_not_of(" \t\r\n") == std::string::npos) continue;
    const auto f = split_csv(line);
    auto get = [&](int c, double& v, bool required) {
      if (c < 0) return !required;
      if (static_cast<std::size_t>(c) >= f.size() || !parse_double(f[static_cast<std::size_t>(c)], v)) {
        if (required) throw CsvError(label + " line " + std::to_string(line_no) + ": bad or missing value");
        return false;
      }
      return true;
    };
    Row r;
    double v = 0;
    get(c_t, r.t_ms, true);
    get(c_speed, r.speed, true);
    if (c_rpm >= 0) get(c_rpm, r.rpm, false);
    if (c_thr >= 0) get(c_thr, r.throttle, false);
    if (c_brk >= 0) get(c_brk, r.brake, false);
    if (c_gear >= 0 && get(c_gear, v, false)) r.gear = static_cast<int>(v);
    if (c_drs >= 0 && get(c_drs, v, false)) r.drs = static_cast<int>(v);
    r.lap = 1;
    if (c_lap >= 0 && get(c_lap, v, false)) r.lap = std::max(1, static_cast<int>(v));
    if (!rows.empty() && r.t_ms <= rows.back().t_ms) continue;  // drop duplicates / out-of-order rows
    rows.push_back(r);
  }
  if (rows.size() < 2) throw CsvError(label + ": need at least two data rows");
  return std::make_unique<CsvSession>(std::move(rows), label, c_lap >= 0);
}

std::unique_ptr<SampleSource> make_csv_source_from_file(const std::string& path) {
  std::ifstream in(path);
  if (!in) throw CsvError("cannot open CSV file '" + path + "'");
  std::stringstream ss;
  ss << in.rdbuf();
  return make_csv_source_from_text(ss.str(), path);
}

}  // namespace f1tel
