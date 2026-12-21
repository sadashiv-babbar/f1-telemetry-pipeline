#include "f1tel/codec.hpp"
#include "f1tel/dbc.hpp"
#include "test_framework.hpp"
#include "test_helpers.hpp"

using namespace f1tel;

TEST(dbc_parses_shipped_file) {
  const Database& d = th::db();
  CHECK_EQ(d.messages().size(), static_cast<std::size_t>(3));
  const MessageDef* drv = d.find(256);
  CHECK(drv != nullptr);
  if (!drv) return;
  CHECK_EQ(drv->name, std::string("DriverInput"));
  CHECK_EQ(drv->signals.size(), static_cast<std::size_t>(7));
  CHECK_EQ(drv->cycle_ms, 10u);
  CHECK_EQ(drv->counter_signal, 6);
  CHECK_EQ(d.find(512)->cycle_ms, 20u);
  CHECK_EQ(d.find(768)->cycle_ms, 100u);
  CHECK(d.find(999) == nullptr);
  CHECK_EQ(d.message_index(std::string("BrakeTemps")), 1);
  CHECK_EQ(d.message_index(5000u), -1);
}

TEST(dbc_rejects_bad_input) {
  const std::string head = "BO_ 100 M: 8 N\n";
  CHECK_THROWS(Database::parse_string(head + " SG_ A : 0|8@0+ (1,0) [0|0] \"\" X\n"), "big-endian");
  CHECK_THROWS(Database::parse_string(head + " SG_ A : 0|8@1+ (1,0) [0|0] \"\" X\n SG_ B : 4|8@1+ (1,0) [0|0] \"\" X\n"), "overlaps");
  CHECK_THROWS(Database::parse_string("BO_ 100 M: 2 N\n SG_ A : 8|16@1+ (1,0) [0|0] \"\" X\n"), "does not fit");
  CHECK_THROWS(Database::parse_string(head + " SG_ A : 0|8@1+ (0,0) [0|0] \"\" X\n"), "factor 0");
  CHECK_THROWS(Database::parse_string(head + " SG_ A m0 : 0|8@1+ (1,0) [0|0] \"\" X\n"), "multiplexed");
  CHECK_THROWS(Database::parse_string(head + "BO_ 100 N: 8 N\n"), "duplicate message id");
  CHECK_THROWS(Database::parse_string("BO_ 5000 M: 8 N\n"), "11-bit");
  CHECK_THROWS(Database::parse_string(" SG_ A : 0|8@1+ (1,0) [0|0] \"\" X\n"), "before any BO_");
  CHECK_THROWS(Database::parse_string(head + "BA_ \"GenMsgCycleTime\" BO_ 7 10;\n"), "unknown message id");
  CHECK_THROWS(Database::parse_string(head + " SG_ A : 0|40@1+ (1,0) [0|0] \"\" X\n"), "1..32");
  CHECK_THROWS(Database::load("/definitely/not/here.dbc"), "cannot open");
  // error messages carry the line number
  CHECK_THROWS(Database::parse_string("\n\n" + head + " SG_ A : 0|8@0+ (1,0) [0|0] \"\" X\n"), "line 4");
}

TEST(codec_known_bit_layout) {
  // Hand-computed bytes for one DriverInput frame, so the layout can never drift silently.
  Encoder enc(th::db());
  double v[kMaxSignals] = {300.0, 12000, 7, 12, 100, 50, 0};
  const CanFrame f = enc.encode(0, v, 1234);
  CHECK_EQ(f.id, 256u);
  CHECK_EQ(f.dlc, static_cast<uint8_t>(8));
  const uint8_t expect[8] = {0x30, 0x75, 0xE0, 0x2E, 0xC7, 0x64, 0x32, 0x00};
  for (int i = 0; i < 8; ++i) CHECK_EQ(f.data[static_cast<std::size_t>(i)], expect[i]);
  CHECK_EQ(f.sim_time_ms, static_cast<uint64_t>(1234));
}

TEST(codec_roundtrip_scaled_values) {
  Encoder enc(th::db());
  Decoder dec(th::db());
  double v[kMaxSignals] = {287.43, 11873, 6, 0, 83, 17, 0};
  DecodedMessage dm;
  CHECK(dec.decode(enc.encode(0, v, 0), dm) == DecodeStatus::Ok);
  CHECK_NEAR(dm.values[0], 287.43, 0.005);
  CHECK_NEAR(dm.values[1], 11873, 0.5);
  CHECK_NEAR(dm.values[2], 6, 0);
  CHECK_NEAR(dm.values[4], 83, 0);
  CHECK_NEAR(dm.values[5], 17, 0);
}

TEST(codec_twelve_bit_unaligned_fields) {
  Encoder enc(th::db());
  Decoder dec(th::db());
  double t[kMaxSignals] = {812.5, 33.0, 1499.5, 0.0, 0};
  DecodedMessage dm;
  CHECK(dec.decode(enc.encode(1, t, 0), dm) == DecodeStatus::Ok);
  CHECK_NEAR(dm.values[0], 812.5, 0);
  CHECK_NEAR(dm.values[1], 33.0, 0);
  CHECK_NEAR(dm.values[2], 1499.5, 0);
  CHECK_NEAR(dm.values[3], 0.0, 0);
}

TEST(codec_clamps_out_of_range_values) {
  Encoder enc(th::db());
  Decoder dec(th::db());
  double v[kMaxSignals] = {999.0, -50, 99, 99, 250, -5, 0};
  DecodedMessage dm;
  CHECK(dec.decode(enc.encode(0, v, 0), dm) == DecodeStatus::Ok);
  CHECK_NEAR(dm.values[0], 400.0, 0.005);  // clamped to the declared max
  CHECK_NEAR(dm.values[1], 0.0, 0);        // clamped to min
  CHECK_NEAR(dm.values[2], 8.0, 0);        // 4-bit field, declared max 8
  CHECK_NEAR(dm.values[4], 100.0, 0);
  CHECK_NEAR(dm.values[5], 0.0, 0);
}

TEST(codec_signed_signals_with_offset) {
  const Database db = Database::parse_string(
      "BO_ 10 T: 8 N\n"
      " SG_ Temp : 3|12@1- (0.1,5) [-100|100] \"C\" X\n"
      " SG_ Raw : 20|8@1- (1,0) [-128|127] \"\" X\n"
      " SG_ Wide : 32|32@1- (1,0) [-2000000000|2000000000] \"\" X\n");
  Encoder enc(db);
  Decoder dec(db);
  const double cases[][3] = {{-100, -128, -1999999999.0}, {-12.3, -1, 0}, {0, 127, 2000000000.0}, {99.9, 5, -7}};
  for (const auto& c : cases) {
    double v[kMaxSignals] = {c[0], c[1], c[2]};
    DecodedMessage dm;
    CHECK(dec.decode(enc.encode(0, v, 0), dm) == DecodeStatus::Ok);
    CHECK_NEAR(dm.values[0], c[0], 0.051);
    CHECK_NEAR(dm.values[1], c[1], 0);
    CHECK_NEAR(dm.values[2], c[2], 0);
  }
}

TEST(decoder_rejects_unknown_id_and_short_frames) {
  Decoder dec(th::db());
  DecodedMessage dm;
  CanFrame f;
  f.id = 0x7FF; f.dlc = 8;
  CHECK(dec.decode(f, dm) == DecodeStatus::UnknownId);
  f.id = 5000;
  CHECK(dec.decode(f, dm) == DecodeStatus::UnknownId);
  f.id = 256; f.dlc = 4;
  CHECK(dec.decode(f, dm) == DecodeStatus::BadDlc);
  CHECK_EQ(dec.stats().unknown_id, static_cast<uint64_t>(2));
  CHECK_EQ(dec.stats().bad_dlc, static_cast<uint64_t>(1));
}

TEST(decoder_counts_lost_frames_from_rolling_counter) {
  Encoder enc(th::db());
  Decoder dec(th::db());
  double v[kMaxSignals] = {100, 9000, 3, 0, 50, 0, 0};
  DecodedMessage dm;
  // 300 consecutive frames cross the 8-bit counter wrap without any false loss report
  for (int i = 0; i < 300; ++i) CHECK(dec.decode(enc.encode(0, v, 0), dm) == DecodeStatus::Ok);
  CHECK_EQ(dec.stats().lost_frames, static_cast<uint64_t>(0));
  // now drop three frames in a row
  enc.encode(0, v, 0); enc.encode(0, v, 0); enc.encode(0, v, 0);
  CHECK(dec.decode(enc.encode(0, v, 0), dm) == DecodeStatus::Ok);
  CHECK_EQ(dm.lost_before, 3u);
  CHECK_EQ(dec.stats().lost_frames, static_cast<uint64_t>(3));
  CHECK_EQ(dec.stats().counter_gaps, static_cast<uint64_t>(1));
  // and a gap that spans the wrap-around
  for (int i = 0; i < 254; ++i) enc.encode(0, v, 0);
  CHECK(dec.decode(enc.encode(0, v, 0), dm) == DecodeStatus::Ok);
  CHECK_EQ(dm.lost_before, 254u);
}

TEST(counters_are_tracked_per_message) {
  Encoder enc(th::db());
  Decoder dec(th::db());
  double d[kMaxSignals] = {1, 1, 1, 0, 1, 0, 0};
  double b[kMaxSignals] = {1, 1, 1, 1, 0};
  DecodedMessage dm;
  for (int i = 0; i < 50; ++i) {
    CHECK(dec.decode(enc.encode(0, d, 0), dm) == DecodeStatus::Ok);
    if (i % 5 == 0) CHECK(dec.decode(enc.encode(1, b, 0), dm) == DecodeStatus::Ok);
  }
  CHECK_EQ(dec.stats().lost_frames, static_cast<uint64_t>(0));
}
