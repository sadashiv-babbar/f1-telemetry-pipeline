// f1tel: replay Formula 1-style telemetry as CAN frames, decode and analyse it in real
// time, and serve a live pit-wall dashboard.

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "f1tel/csv_source.hpp"
#include "f1tel/http_server.hpp"
#include "f1tel/pipeline.hpp"
#include "f1tel/synthetic.hpp"

#ifndef F1TEL_VERSION
#define F1TEL_VERSION "dev"
#endif
#ifndef F1TEL_DEFAULT_DBC
#define F1TEL_DEFAULT_DBC "dbc/f1_car.dbc"
#endif

using namespace f1tel;

namespace {

std::atomic<bool> g_interrupted{false};
void on_signal(int) { g_interrupted.store(true); }

void usage(const char* argv0) {
  std::printf(
      "f1tel %s - real-time telemetry pipeline\n\n"
      "Usage: %s [options]\n\n"
      "  --source synthetic|FILE.csv   data to replay (default: synthetic)\n"
      "  --laps N                      synthetic laps, 0 = endless (default: 12)\n"
      "  --seed N                      synthetic random seed (default: 1)\n"
      "  --speed X                     replay speed multiplier, 0 = unpaced (default: 1)\n"
      "  --dbc FILE                    signal database (default: %s)\n"
      "  --port N                      dashboard port, 0 = no dashboard (default: 8080)\n"
      "  --bind ADDR                   dashboard bind address (default: 127.0.0.1)\n"
      "  --wait spin|yield|sleep       consumer idle strategy (default: yield)\n"
      "  --inject KIND@START+DUR       inject a fault; repeatable. Kinds: dropout stuck spike overheat loss\n"
      "  --fuel-effect-ms X            fuel-burn correction for the pace trend, ms per lap (default: 0)\n"
      "  --tui                         print a live status line\n"
      "  --exit-when-done              quit when the replay ends instead of serving until Ctrl-C\n"
      "  --version, --help\n",
      F1TEL_VERSION, argv0, F1TEL_DEFAULT_DBC);
}

bool need_value(int i, int argc, const char* flag) {
  if (i + 1 < argc) return true;
  std::fprintf(stderr, "error: %s needs a value\n", flag);
  return false;
}

void print_summary(const Pipeline& p) {
  const Processor& pr = p.processor();
  std::printf("\n--- session summary ---\n");
  std::printf("%-5s %-10s %-8s %-8s %-8s %-7s %s\n", "lap", "time", "S1", "S2", "S3", "top", "note");
  for (const auto& l : pr.laps()) {
    std::printf("%-5d %-10s %-8.3f %-8.3f %-8.3f %-7.0f %s\n", l.lap, format_lap_time(l.time_ms).c_str(),
                l.sector_ms[0] / 1000.0, l.sector_ms[1] / 1000.0, l.sector_ms[2] / 1000.0, l.top_speed_kph,
                l.valid ? (l.time_ms == pr.best_lap_ms() ? "best" : "") : "not counted");
  }
  double trend = 0;
  if (pr.pace_trend_ms_per_lap(trend)) std::printf("pace trend: %+.0f ms per lap\n", trend);

  const auto& d = p.decode_latency();
  const auto& q = p.process_latency();
  const auto& st = p.decoder_stats();
  std::printf("\nframes decoded: %llu   lost on bus: %llu   dropped by queue: %llu\n",
              static_cast<unsigned long long>(st.frames), static_cast<unsigned long long>(st.lost_frames),
              static_cast<unsigned long long>(p.dropped_frames()));
  std::printf("source->decoded   p50 %.1f us  p99 %.1f us  p99.9 %.1f us  max %.1f us\n", d.percentile(50) / 1e3,
              d.percentile(99) / 1e3, d.percentile(99.9) / 1e3, d.max() / 1e3);
  std::printf("source->processed p50 %.1f us  p99 %.1f us  p99.9 %.1f us  max %.1f us\n", q.percentile(50) / 1e3,
              q.percentile(99) / 1e3, q.percentile(99.9) / 1e3, q.max() / 1e3);
  if (!pr.events().empty()) {
    std::printf("\nevents:\n");
    for (const auto& e : pr.events())
      if (e.type != EventType::LapCompleted)
        std::printf("  t=%7.2fs  [%s] %s\n", e.sim_ms / 1000.0, to_string(e.type), e.text.c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::string source = "synthetic", dbc_path = F1TEL_DEFAULT_DBC, bind_addr = "127.0.0.1";
  int laps = 12, port = 8080;
  uint64_t seed = 1;
  double speed = 1.0, fuel_ms = 0.0;
  bool tui = false, exit_when_done = false;
  WaitStrategy wait = WaitStrategy::Yield;
  std::vector<Fault> faults;

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--help" || a == "-h") { usage(argv[0]); return 0; }
    if (a == "--version") { std::printf("f1tel %s\n", F1TEL_VERSION); return 0; }
    if (a == "--tui") { tui = true; continue; }
    if (a == "--exit-when-done") { exit_when_done = true; continue; }
    if (!need_value(i, argc, a.c_str())) return 2;
    const std::string v = argv[++i];
    char* end = nullptr;
    if (a == "--source") source = v;
    else if (a == "--dbc") dbc_path = v;
    else if (a == "--bind") bind_addr = v;
    else if (a == "--laps") laps = static_cast<int>(std::strtol(v.c_str(), &end, 10));
    else if (a == "--seed") seed = std::strtoull(v.c_str(), &end, 10);
    else if (a == "--speed") speed = std::strtod(v.c_str(), &end);
    else if (a == "--port") port = static_cast<int>(std::strtol(v.c_str(), &end, 10));
    else if (a == "--fuel-effect-ms") fuel_ms = std::strtod(v.c_str(), &end);
    else if (a == "--wait") {
      if (!parse_wait_strategy(v, wait)) { std::fprintf(stderr, "error: --wait must be spin, yield or sleep\n"); return 2; }
    } else if (a == "--inject") {
      Fault f;
      std::string err;
      if (!parse_fault(v, f, err)) { std::fprintf(stderr, "error: --inject %s: %s\n", v.c_str(), err.c_str()); return 2; }
      faults.push_back(f);
    } else {
      std::fprintf(stderr, "error: unknown option %s (try --help)\n", a.c_str());
      return 2;
    }
    if (end && *end != '\0') { std::fprintf(stderr, "error: bad value '%s' for %s\n", v.c_str(), a.c_str()); return 2; }
  }
  if (port < 0 || port > 65535 || speed < 0 || laps < 0) { std::fprintf(stderr, "error: value out of range\n"); return 2; }

  try {
    const Database db = Database::load(dbc_path);

    std::unique_ptr<SampleSource> src;
    if (source == "synthetic") {
      SyntheticConfig cfg;
      cfg.seed = seed;
      cfg.laps = laps;
      src = make_synthetic_source(cfg);
    } else {
      src = make_csv_source_from_file(source);
    }

    PipelineOptions opts;
    opts.wait = wait;
    opts.replay_speed = speed;
    opts.processor.fuel_ms_per_lap = fuel_ms;

    SnapshotStore store;
    Pipeline pipeline(db, std::move(src), faults, opts, store);

    std::unique_ptr<HttpServer> server;
    if (port > 0) {
      server = std::make_unique<HttpServer>(store, bind_addr, static_cast<uint16_t>(port));
      std::string err;
      if (!server->start(err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
      std::printf("dashboard: http://%s:%u/\n", bind_addr.c_str(), server->port());
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif

    pipeline.start();
    while (!g_interrupted.load()) {
      if (pipeline.finished() && (exit_when_done || port == 0)) break;
      if (tui) {
        const auto v = pipeline.live();
        std::printf("\r t=%7.1fs lap %-3d %5.0f km/h  gear %d  thr %3.0f%%  brk %3.0f%%  %s   ", v.t_s, v.lap,
                    v.speed_kph, v.gear, v.throttle, v.brake, pipeline.finished() ? "(done)" : "");
        std::fflush(stdout);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(tui ? 100 : 50));
    }
    pipeline.request_stop();
    pipeline.join();
    store.close();
    if (server) server->stop();
    if (tui) std::printf("\n");
    print_summary(pipeline);
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
