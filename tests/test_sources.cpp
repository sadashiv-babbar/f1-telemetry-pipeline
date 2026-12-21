#include <set>
#include <string>

#include "f1tel/csv_source.hpp"
#include "f1tel/emitter.hpp"
#include "f1tel/faults.hpp"
#include "f1tel/synthetic.hpp"
#include "test_framework.hpp"
#include "test_helpers.hpp"

using namespace f1tel;

namespace {
std::vector<Sample> drain(SampleSource& s, std::size_t max = 1000000) {
  std::vector<Sample> out;
  Sample x;
  while (out.size() < max && s.next(x)) out.push_back(x);
  return out;
}
}  // namespace

TEST(synthetic_is_deterministic_per_seed) {
  SyntheticConfig c;
  c.laps = 2;
  c.seed = 5;
  auto a = drain(*make_synthetic_source(c));
  auto b = drain(*make_synthetic_source(c));
  c.seed = 6;
  auto d = drain(*make_synthetic_source(c));
  CHECK_EQ(a.size(), b.size());
  bool same = true, differs = false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].speed_kph != b[i].speed_kph || a[i].rpm != b[i].rpm || a[i].t_ms != b[i].t_ms) same = false;
  }
  for (std::size_t i = 0; i < std::min(a.size(), d.size()); ++i)
    if (a[i].speed_kph != d[i].speed_kph) differs = true;
  CHECK(same);
  CHECK(differs);
}

TEST(synthetic_values_stay_physical) {
  SyntheticConfig c;
  c.laps = 3;
  const auto s = drain(*make_synthetic_source(c));
  CHECK(s.size() > 20000);
  for (std::size_t i = 0; i < s.size(); ++i) {
    const Sample& x = s[i];
    if (x.speed_kph < 0 || x.speed_kph > 345 || x.gear < 1 || x.gear > 8 || x.throttle < 0 || x.throttle > 100 ||
        x.brake < 0 || x.brake > 100 || x.rpm < 0 || x.rpm > 13500 || (x.brake > 0 && x.throttle > 0)) {
      CHECK(false);
      break;
    }
    if (i && x.t_ms != s[i - 1].t_ms + kSampleStepMs) { CHECK(false); break; }
  }
  CHECK_EQ(s.back().lap, 4);
}

TEST(synthetic_brake_temperatures_peak_below_limit_but_well_above_ambient) {
  SyntheticConfig c;
  c.laps = 4;
  double peak = 0;
  for (const auto& x : drain(*make_synthetic_source(c))) peak = std::max(peak, x.brake_temp_c[0]);
  CHECK(peak > 500.0);
  CHECK(peak < 950.0);
}

TEST(csv_resamples_to_100hz_and_holds_discrete_fields) {
  const std::string csv =
      "t_ms,speed,rpm,gear,throttle,brake,drs,lap\n"
      "1000,0,4000,1,0,0,0,1\n"
      "1100,100,8000,2,100,0,0,1\n"
      "1200,200,12000,3,50,100,0,2\n";
  auto src = make_csv_source_from_text(csv, "inline");
  const auto s = drain(*src);
  CHECK_EQ(s.size(), static_cast<std::size_t>(21));       // 0..200 ms inclusive, every 10 ms
  CHECK_EQ(s.front().t_ms, 0u);
  CHECK_EQ(s.back().t_ms, 200u);
  CHECK_NEAR(s[5].speed_kph, 50.0, 1e-9);                 // linear interpolation
  CHECK_NEAR(s[15].rpm, 10000.0, 1e-9);
  CHECK_EQ(s[5].gear, 1);                                 // held until the next row is reached
  CHECK_EQ(s[10].gear, 2);
  CHECK_EQ(s[9].lap, 1);
  CHECK_EQ(s[20].lap, 2);
  CHECK_EQ(s[20].last_lap_ms, 200u);                      // lap 1 lasted 200 ms of replay time
}

TEST(csv_accepts_any_column_order_and_optional_columns) {
  const std::string csv = "speed,t_ms\n10,0\n20,100\n";
  const auto s = drain(*make_csv_source_from_text(csv, "inline"));
  CHECK_EQ(s.size(), static_cast<std::size_t>(11));
  CHECK_NEAR(s[10].speed_kph, 20.0, 1e-9);
  CHECK_EQ(s[0].gear, 0);
  CHECK_EQ(s[0].lap, 1);
}

TEST(csv_rejects_bad_files_with_useful_messages) {
  CHECK_THROWS(make_csv_source_from_text("", "x.csv"), "empty");
  CHECK_THROWS(make_csv_source_from_text("a,b\n1,2\n3,4\n", "x.csv"), "t_ms and speed");
  CHECK_THROWS(make_csv_source_from_text("t_ms,speed\n0,1\n", "x.csv"), "two data rows");
  CHECK_THROWS(make_csv_source_from_text("t_ms,speed\n0,1\n10,abc\n", "x.csv"), "line 3");
  CHECK_THROWS(make_csv_source_from_file("/no/such/file.csv"), "cannot open");
}

TEST(csv_drops_duplicate_and_out_of_order_rows) {
  const std::string csv = "t_ms,speed\n0,10\n100,20\n100,99\n50,77\n200,30\n";
  const auto s = drain(*make_csv_source_from_text(csv, "x"));
  CHECK_EQ(s.size(), static_cast<std::size_t>(21));
  CHECK_NEAR(s[10].speed_kph, 20.0, 1e-9);                // the first row at t=100 won
}

TEST(fault_specs_parse_and_validate) {
  Fault f;
  std::string err;
  CHECK(parse_fault("dropout@40+3", f, err));
  CHECK(f.kind == FaultKind::Dropout);
  CHECK_NEAR(f.start_s, 40, 0);
  CHECK_NEAR(f.duration_s, 3, 0);
  CHECK(parse_fault("spike@12.5+0", f, err));
  CHECK(!parse_fault("bogus@1+1", f, err));
  CHECK(!parse_fault("dropout", f, err));
  CHECK(!parse_fault("dropout@x+1", f, err));
  CHECK(!parse_fault("dropout@-1+1", f, err));
}

TEST(emitter_produces_the_dbc_message_rates) {
  FrameEmitter em(th::db());
  Sample s;
  s.lap = 1;
  std::size_t counts[3] = {0, 0, 0};
  CanFrame out[3];
  for (int tick = 0; tick < 1000; ++tick) {
    s.t_ms = static_cast<uint32_t>(tick * 10);
    const std::size_t n = em.emit(s, out);
    for (std::size_t i = 0; i < n; ++i) {
      if (out[i].id == 256) ++counts[0];
      if (out[i].id == 512) ++counts[1];
      if (out[i].id == 768) ++counts[2];
    }
  }
  CHECK_EQ(counts[0], static_cast<std::size_t>(1000));    // 100 Hz
  CHECK_EQ(counts[1], static_cast<std::size_t>(500));     // 50 Hz
  CHECK_EQ(counts[2], static_cast<std::size_t>(100));     // 10 Hz
  // a lap change is announced immediately, not at the next 10 Hz slot
  s.t_ms = 10001;
  s.lap = 2;
  const std::size_t n = em.emit(s, out);
  bool lap_frame = false;
  for (std::size_t i = 0; i < n; ++i) lap_frame |= (out[i].id == 768);
  CHECK(lap_frame);
}
