#include "f1tel/http_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

#include "dashboard_html.hpp"

namespace f1tel {
namespace {

constexpr int kMaxClients = 32;

bool send_all(int fd, const char* data, std::size_t len) {
  int flags = 0;
#ifdef MSG_NOSIGNAL
  flags = MSG_NOSIGNAL;
#endif
  while (len > 0) {
    const ssize_t n = ::send(fd, data, len, flags);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    data += n;
    len -= static_cast<std::size_t>(n);
  }
  return true;
}

bool send_all(int fd, const std::string& s) { return send_all(fd, s.data(), s.size()); }

std::string simple_response(const char* status, const char* type, const std::string& body) {
  return std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type +
         "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Length: " +
         std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

}  // namespace

HttpServer::HttpServer(SnapshotStore& store, std::string bind_addr, uint16_t port)
    : store_(store), bind_addr_(std::move(bind_addr)), port_(port) {}

HttpServer::~HttpServer() { stop(); }

bool HttpServer::start(std::string& error) {
  listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listen_fd_ < 0) { error = std::string("socket: ") + std::strerror(errno); return false; }
  int one = 1;
  ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port_);
  if (::inet_pton(AF_INET, bind_addr_.c_str(), &addr.sin_addr) != 1) {
    error = "invalid bind address '" + bind_addr_ + "'";
    ::close(listen_fd_); listen_fd_ = -1;
    return false;
  }
  if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0 || ::listen(listen_fd_, 16) < 0) {
    error = std::string("cannot listen on ") + bind_addr_ + ":" + std::to_string(port_) + ": " + std::strerror(errno);
    ::close(listen_fd_); listen_fd_ = -1;
    return false;
  }
  socklen_t len = sizeof addr;
  if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) == 0) port_ = ntohs(addr.sin_port);

  stop_.store(false);
  accept_thread_ = std::thread([this] { accept_loop(); });
  return true;
}

void HttpServer::stop() {
  if (stop_.exchange(true)) {
    if (accept_thread_.joinable()) accept_thread_.join();
    return;
  }
  if (accept_thread_.joinable()) accept_thread_.join();
  {
    std::lock_guard<std::mutex> lock(fd_mutex_);
    for (int fd : client_fds_) ::shutdown(fd, SHUT_RDWR);
  }
  while (active_.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  if (listen_fd_ >= 0) { ::close(listen_fd_); listen_fd_ = -1; }
}

void HttpServer::accept_loop() {
  while (!stop_.load()) {
    pollfd p{listen_fd_, POLLIN, 0};
    const int r = ::poll(&p, 1, 200);
    if (r <= 0) continue;
    const int fd = ::accept(listen_fd_, nullptr, nullptr);
    if (fd < 0) continue;
    if (active_.load() >= kMaxClients) {
      send_all(fd, simple_response("503 Service Unavailable", "text/plain", "too many clients\n"));
      ::close(fd);
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(fd_mutex_);
      client_fds_.insert(fd);
    }
    active_.fetch_add(1);
    std::thread([this, fd] {
      serve_client(fd);
      {
        std::lock_guard<std::mutex> lock(fd_mutex_);
        client_fds_.erase(fd);
      }
      ::close(fd);
      active_.fetch_sub(1);
    }).detach();
  }
}

void HttpServer::serve_client(int fd) {
  timeval tv{2, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif

  std::string req;
  char buf[1024];
  while (req.size() < 8192 && req.find("\r\n\r\n") == std::string::npos) {
    const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
    if (n <= 0) return;
    req.append(buf, static_cast<std::size_t>(n));
  }
  const auto line_end = req.find("\r\n");
  const std::string line = req.substr(0, line_end);
  const auto sp1 = line.find(' ');
  const auto sp2 = line.find(' ', sp1 == std::string::npos ? 0 : sp1 + 1);
  if (sp1 == std::string::npos || sp2 == std::string::npos) {
    send_all(fd, simple_response("400 Bad Request", "text/plain", "bad request\n"));
    return;
  }
  const std::string method = line.substr(0, sp1);
  std::string path = line.substr(sp1 + 1, sp2 - sp1 - 1);
  const auto q = path.find('?');
  if (q != std::string::npos) path.resize(q);

  if (method != "GET") {
    send_all(fd, simple_response("405 Method Not Allowed", "text/plain", "GET only\n"));
    return;
  }
  if (path == "/") {
    send_all(fd, simple_response("200 OK", "text/html; charset=utf-8", dashboard_html()));
  } else if (path == "/healthz") {
    send_all(fd, simple_response("200 OK", "text/plain", "ok\n"));
  } else if (path == "/snapshot") {
    std::string json;
    store_.latest(json);
    if (json.empty()) json = "{}";
    send_all(fd, simple_response("200 OK", "application/json; charset=utf-8", json));
  } else if (path == "/events") {
    const std::string head =
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nCache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\nConnection: keep-alive\r\n\r\n";
    if (!send_all(fd, head)) return;
    uint64_t seq = 0;
    std::string json;
    if ((seq = store_.latest(json)) > 0 && !send_all(fd, "data: " + json + "\n\n")) return;
    while (!stop_.load()) {
      if (store_.wait_newer(seq, json, std::chrono::milliseconds(1000))) {
        if (!send_all(fd, "data: " + json + "\n\n")) return;
      } else if (store_.closed()) {
        return;
      } else if (!send_all(fd, ": keepalive\n\n")) {
        return;
      }
    }
  } else {
    send_all(fd, simple_response("404 Not Found", "text/plain", "not found\n"));
  }
}

}  // namespace f1tel
