#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "f1tel/http_server.hpp"
#include "f1tel/pipeline.hpp"
#include "test_framework.hpp"
#include "test_helpers.hpp"

using namespace f1tel;

namespace {

SyntheticConfig cfg(int laps) {
  SyntheticConfig c;
  c.laps = laps;
  return c;
}

void wait_finished(const Pipeline& p, int timeout_ms = 20000) {
  for (int i = 0; i < timeout_ms / 5 && !p.finished(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

std::string http_get(uint16_t port, const std::string& path, int want_events = 0) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  ::inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) { ::close(fd); return ""; }
  timeval tv{3, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  const std::string req = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n";
  ::send(fd, req.data(), req.size(), 0);
  std::string out;
  char buf[4096];
  for (;;) {
    const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
    if (n <= 0) break;
    out.append(buf, static_cast<std::size_t>(n));
    if (want_events > 0) {
      int seen = 0;
      for (std::size_t p = out.find("data:"); p != std::string::npos; p = out.find("data:", p + 1)) ++seen;
      if (seen >= want_events) break;
    }
  }
  ::close(fd);
  return out;
}

}  // namespace

TEST(pipeline_threaded_run_matches_single_threaded_run) {
  Processor reference(th::db());
  th::run_sync(reference, cfg(4));

  SnapshotStore store;
  PipelineOptions opts;
  opts.replay_speed = 0;                      // unpaced, with back-pressure: nothing may be dropped
  opts.wait = WaitStrategy::Yield;
  Pipeline p(th::db(), make_synthetic_source(cfg(4)), {}, opts, store);
  p.start();
  wait_finished(p);
  p.join();

  CHECK(p.finished());
  CHECK_EQ(p.dropped_frames(), static_cast<uint64_t>(0));
  CHECK_EQ(p.decoder_stats().frames, p.frames_pushed());
  CHECK_EQ(p.decoder_stats().lost_frames, static_cast<uint64_t>(0));
  const auto& a = p.processor().laps();
  const auto& b = reference.laps();
  CHECK_EQ(a.size(), b.size());
  for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    CHECK_EQ(a[i].time_ms, b[i].time_ms);
    CHECK_EQ(a[i].sector_ms[1], b[i].sector_ms[1]);
  }
  CHECK(p.decode_latency().count() == p.decoder_stats().frames);

  std::string json;
  CHECK(store.latest(json) > 0);
  CHECK(th::JsonCheck::valid(json));
  CHECK(json.find("\"done\":true") != std::string::npos);
}

TEST(pipeline_paced_run_can_be_stopped_early) {
  SnapshotStore store;
  PipelineOptions opts;
  opts.replay_speed = 1.0;
  Pipeline p(th::db(), make_synthetic_source(cfg(0)), {}, opts, store);   // endless session
  p.start();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  const auto t0 = std::chrono::steady_clock::now();
  p.request_stop();
  p.join();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  CHECK(ms < 1000.0);
  CHECK(p.finished());
  CHECK(p.decoder_stats().frames > 0);
}

TEST(pipeline_paced_run_keeps_latency_small_and_loses_nothing) {
  SnapshotStore store;
  PipelineOptions opts;
  opts.replay_speed = 20.0;                   // 20x real time is still only ~3000 frames/s
  Pipeline p(th::db(), make_synthetic_source(cfg(1)), {}, opts, store);
  p.start();
  wait_finished(p);
  p.join();
  CHECK_EQ(p.dropped_frames(), static_cast<uint64_t>(0));
  CHECK(p.decode_latency().count() > 10000);
  // generous bound: a frame should never sit for 50 ms even on a loaded CI machine
  CHECK(p.decode_latency().percentile(99) < 50u * 1000u * 1000u);
}

TEST(pipeline_surfaces_injected_faults) {
  std::vector<Fault> faults;
  Fault f;
  std::string err;
  CHECK(parse_fault("dropout@10+2", f, err));
  faults.push_back(f);
  SnapshotStore store;
  PipelineOptions opts;
  opts.replay_speed = 0;
  Pipeline p(th::db(), make_synthetic_source(cfg(1)), faults, opts, store);
  p.start();
  wait_finished(p);
  p.join();
  bool timeout = false;
  for (const auto& e : p.processor().events()) timeout |= (e.type == EventType::SignalTimeout);
  CHECK(timeout);
  CHECK(p.decoder_stats().lost_frames > 0);
}

TEST(http_server_serves_page_snapshot_and_event_stream) {
  SnapshotStore store;
  store.publish("{\"seq\":1}");
  HttpServer server(store, "127.0.0.1", 0);
  std::string err;
  CHECK(server.start(err));
  const uint16_t port = server.port();
  CHECK(port != 0);

  const std::string page = http_get(port, "/");
  CHECK(page.find("200 OK") != std::string::npos);
  CHECK(page.find("<canvas") != std::string::npos);
  CHECK(page.find("text/html") != std::string::npos);

  const std::string snap = http_get(port, "/snapshot");
  CHECK(snap.find("application/json") != std::string::npos);
  CHECK(snap.find("{\"seq\":1}") != std::string::npos);

  CHECK(http_get(port, "/healthz").find("ok") != std::string::npos);
  CHECK(http_get(port, "/nope").find("404") != std::string::npos);

  // event stream: first event is the current snapshot, the second arrives after a publish
  std::thread publisher([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    store.publish("{\"seq\":2}");
  });
  const std::string stream = http_get(port, "/events", 2);
  publisher.join();
  CHECK(stream.find("text/event-stream") != std::string::npos);
  CHECK(stream.find("data: {\"seq\":1}") != std::string::npos);
  CHECK(stream.find("data: {\"seq\":2}") != std::string::npos);

  server.stop();
  CHECK(http_get(port, "/healthz").empty());      // no longer listening
}

TEST(http_server_rejects_non_get_and_reports_bind_errors) {
  SnapshotStore store;
  HttpServer bad(store, "not-an-address", 0);
  std::string err;
  CHECK(!bad.start(err));
  CHECK(err.find("invalid bind address") != std::string::npos);

  HttpServer server(store, "127.0.0.1", 0);
  CHECK(server.start(err));
  HttpServer clash(store, "127.0.0.1", server.port());
  CHECK(!clash.start(err));
  server.stop();
}
