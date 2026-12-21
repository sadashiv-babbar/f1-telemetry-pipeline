#pragma once
// A deliberately tiny HTTP/1.1 server (POSIX sockets, one thread per client) that serves
// the dashboard page and streams snapshots as Server-Sent Events. It is not on the
// telemetry hot path: it only copies the latest snapshot string.
//
//   GET /          dashboard page
//   GET /events    text/event-stream, one JSON snapshot per event
//   GET /snapshot  the latest snapshot as plain JSON
//   GET /healthz   "ok"
//
// Binds to 127.0.0.1 by default. There is no authentication, so only bind to another
// address on a network you trust.

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "f1tel/snapshot.hpp"

namespace f1tel {

class HttpServer {
 public:
  HttpServer(SnapshotStore& store, std::string bind_addr, uint16_t port);
  ~HttpServer();
  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  bool start(std::string& error);
  void stop();
  uint16_t port() const { return port_; }   // actual port, useful when 0 was requested

 private:
  void accept_loop();
  void serve_client(int fd);

  SnapshotStore& store_;
  std::string bind_addr_;
  uint16_t port_;
  int listen_fd_ = -1;
  std::atomic<bool> stop_{false};
  std::atomic<int> active_{0};
  std::thread accept_thread_;
  std::mutex fd_mutex_;
  std::set<int> client_fds_;
};

}  // namespace f1tel
