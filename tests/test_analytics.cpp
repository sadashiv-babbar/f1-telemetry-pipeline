#include <algorithm>
#include <cmath>
#include <string>

#include "f1tel/analytics.hpp"
#include "f1tel/snapshot.hpp"
#include "test_framework.hpp"
#include "test_helpers.hpp"

using namespace f1tel;

namespace {
SyntheticConfig cfg(int laps, uint64_t seed = 1) {
  SyntheticConfig c;
  c.laps = laps;
  c.seed = seed;
  return c;
}
std::size_t count_events(const Processor& p, EventType t) {
  std::size_t n = 0;
  for (const auto& e : p.events()) if (e.type == t) ++n;
  return n;
}
}  // namespace

TEST(analytics_times_laps_and_sectors) {
  Processor p(th::db());
  th::run_sync(p, cfg(6));
  CHECK_EQ(p.laps().size(), static_cast<std::size_t>(6));
  uint32_t best = ~0u;
  for (const auto& l : p.laps()) {
    CHECK(l.valid);
    CHECK(l.time_ms > 70000 && l.time_ms < 100000);
    CHECK_EQ(l.sector_ms[0] + l.sector_ms[1] + l.sector_ms[2], l.time_ms);
    CHECK(l.sector_ms[0] > 15000 && l.sector_ms[1] > 15000 && l.sector_ms[2] > 15000);
    CHECK(l.top_speed_kph > 300 && l.top_speed_kph < 345);
    best = std::min(best, l.time_ms);
  }
  CHECK_EQ(p.best_lap_ms(), best);
  CHECK(p.laps()[0].time_ms > p.laps()[1].time_ms + 2000);    // standing start is clearly slower
  CHECK(!p.laps()[0].pace_ok);                                // and never counts for pace
  CHECK_EQ(p.state().lap, 7);
}

TEST(analytics_clean_run_raises_no_false_alarms) {
  Processor p(th::db());
  const DecoderStats st = th::run_sync(p, cfg(10, 42));
  CHECK_EQ(st.lost_frames, static_cast<uint64_t>(0));
  CHECK_EQ(count_events(p, EventType::SignalTimeout), static_cast<std::size_t>(0));
  CHECK_EQ(count_events(p, EventType::StuckSensor), static_cast<std::size_t>(0));
  CHECK_EQ(count_events(p, EventType::OverTemp), static_cast<std::size_t>(0));
  CHECK_EQ(count_events(p, EventType::ImplausibleJump), static_cast<std::size_t>(0));
  CHECK_EQ(count_events(p, EventType::FrameLoss), static_cast<std::size_t>(0));
}

TEST(analytics_pace_trend_follows_tyre_wear) {
  SyntheticConfig worn = cfg(8);
  worn.tyre_wear_per_lap = 0.010;
  worn.fuel_gain_per_lap = 0.0;
  Processor a(th::db());
  th::run_sync(a, worn);
  double slope = 0;
  CHECK(a.pace_trend_ms_per_lap(slope));
  CHECK(slope > 200.0);

  SyntheticConfig lightening = cfg(8);
  lightening.tyre_wear_per_lap = 0.0;
  lightening.fuel_gain_per_lap = 0.004;
  Processor b(th::db());
  th::run_sync(b, lightening);
  CHECK(b.pace_trend_ms_per_lap(slope));
  CHECK(slope < -50.0);
}

TEST(analytics_fuel_correction_shifts_trend_by_the_given_amount) {
  Processor plain(th::db());
  th::run_sync(plain, cfg(8));
  ProcessorConfig pc;
  pc.fuel_ms_per_lap = 100.0;
  Processor corrected(th::db(), pc);
  th::run_sync(corrected, cfg(8));
  double a = 0, b = 0;
  CHECK(plain.pace_trend_ms_per_lap(a));
  CHECK(corrected.pace_trend_ms_per_lap(b));
  CHECK_NEAR(b - a, 100.0, 0.001);
}

TEST(analytics_pace_trend_needs_three_laps) {
  Processor p(th::db());
  th::run_sync(p, cfg(3));    // laps 2 and 3 count, lap 1 does not
  double slope = 0;
  CHECK(!p.pace_trend_ms_per_lap(slope));
}

TEST(analytics_detects_each_injected_fault) {
  std::vector<Fault> faults;
  std::string err;
  Fault f;
  for (const char* spec : {"loss@5+3", "stuck@13+5", "spike@25+0", "dropout@40+3", "overheat@50+4"}) {
    CHECK(parse_fault(spec, f, err));
    faults.push_back(f);
  }
  Processor p(th::db());
  const DecoderStats st = th::run_sync(p, cfg(2), faults);
  CHECK(st.lost_frames > 0);
  CHECK(count_events(p, EventType::FrameLoss) >= 1);
  CHECK_EQ(count_events(p, EventType::StuckSensor), static_cast<std::size_t>(1));
  CHECK_EQ(count_events(p, EventType::ImplausibleJump), static_cast<std::size_t>(1));
  CHECK_EQ(count_events(p, EventType::SignalTimeout), static_cast<std::size_t>(1));
  CHECK_EQ(count_events(p, EventType::SignalRecovered), static_cast<std::size_t>(1));
  CHECK_EQ(count_events(p, EventType::OverTemp), static_cast<std::size_t>(1));
  // the timeout must name the silent message
  bool named = false;
  for (const auto& e : p.events())
    if (e.type == EventType::SignalTimeout && e.text.find("BrakeTemps") != std::string::npos) named = true;
  CHECK(named);
  // lap timing is unaffected by sensor faults
  CHECK_EQ(p.laps().size(), static_cast<std::size_t>(2));
}

TEST(analytics_partial_first_lap_is_not_counted) {
  // A stream that begins mid-session (lap counter already at 4) must not record lap 4 as complete.
  Encoder enc(th::db());
  Decoder dec(th::db());
  Processor p(th::db());
  auto feed = [&](int msg, double* v, uint64_t t) {
    DecodedMessage dm;
    CHECK(dec.decode(enc.encode(msg, v, t), dm) == DecodeStatus::Ok);
    p.on_message(dm, t);
  };
  for (uint64_t t = 0; t <= 20000; t += 10) {
    double drv[kMaxSignals] = {150, 9000, 4, 0, 80, 0, 0};
    feed(0, drv, t);
    double lap[kMaxSignals] = {4, 0, 0};
    if (t % 100 == 0) feed(2, lap, t);
  }
  double lap5[kMaxSignals] = {5, 20000, 0};
  feed(2, lap5, 20010);
  CHECK_EQ(p.laps().size(), static_cast<std::size_t>(1));
  CHECK(!p.laps()[0].valid);                  // recorded, but flagged as not counted
  CHECK_EQ(p.best_lap_ms(), 0u);
}

TEST(snapshot_json_is_valid_and_escapes_text) {
  CHECK_EQ(json_escape("a\"b\\c\n\t"), std::string("a\\\"b\\\\c\\n\\t"));
  CHECK_EQ(json_escape(std::string("x\x01y")), std::string("x\\u0001y"));
  CHECK_EQ(json_escape("52 \xC2\xB0""C"), std::string("52 \xC2\xB0""C"));   // UTF-8 untouched

  Processor p(th::db());
  std::vector<Fault> faults;
  std::string err;
  Fault f;
  CHECK(parse_fault("overheat@50+4", f, err));
  faults.push_back(f);
  th::run_sync(p, cfg(3), faults);
  Health h;
  h.source = "synthetic \"quoted\" source";
  h.wait = "yield";
  h.replay_speed = 1.0;
  std::vector<TraceSample> samples = {{10, 120.5f, 100.f, 0.f, 11000.f, 6}, {20, 121.0f, 100.f, 0.f, 11010.f, 6}};
  const std::string json = build_snapshot_json(p, h, samples);
  CHECK(th::JsonCheck::valid(json));
  CHECK(json.find("nan") == std::string::npos);
  CHECK(json.find("inf") == std::string::npos);
  CHECK(json.find("\"laps\":[") != std::string::npos);

  // before anything has happened it must still be valid (nulls instead of NaN)
  Processor empty(th::db());
  CHECK(th::JsonCheck::valid(build_snapshot_json(empty, Health{}, {})));
}

TEST(json_validator_itself_rejects_garbage) {
  CHECK(th::JsonCheck::valid("{\"a\":[1,2.5,-3e2,true,null,\"x\\n\"]}"));
  CHECK(!th::JsonCheck::valid("{\"a\":nan}"));
  CHECK(!th::JsonCheck::valid("{\"a\":1,}"));
  CHECK(!th::JsonCheck::valid("{\"a\":\"unterminated}"));
  CHECK(!th::JsonCheck::valid("[1,2"));
}
