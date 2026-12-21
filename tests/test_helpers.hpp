#pragma once
#include <string>
#include <vector>

#include "f1tel/analytics.hpp"
#include "f1tel/codec.hpp"
#include "f1tel/emitter.hpp"
#include "f1tel/faults.hpp"
#include "f1tel/synthetic.hpp"

namespace th {

inline const f1tel::Database& db() {
  static const f1tel::Database d = f1tel::Database::load(F1TEL_DEFAULT_DBC);
  return d;
}

// Runs a whole synthetic session through emitter -> (faults) -> decoder -> processor
// on the calling thread. Returns decoder statistics.
inline f1tel::DecoderStats run_sync(f1tel::Processor& proc, const f1tel::SyntheticConfig& cfg,
                                    std::vector<f1tel::Fault> faults = {}) {
  f1tel::FrameEmitter emitter(db());
  f1tel::Decoder decoder(db());
  f1tel::FaultInjector injector(db(), std::move(faults));
  auto src = f1tel::make_synthetic_source(cfg);
  f1tel::Sample s;
  f1tel::CanFrame frames[3];
  f1tel::DecodedMessage dm;
  while (src->next(s)) {
    injector.apply(s);
    const std::size_t n = emitter.emit(s, frames);
    for (std::size_t i = 0; i < n; ++i) {
      if (injector.should_drop(frames[i])) continue;
      if (decoder.decode(frames[i], dm) == f1tel::DecodeStatus::Ok) proc.on_message(dm, frames[i].sim_time_ms);
    }
  }
  return decoder.stats();
}

// Minimal strict JSON validator: enough to prove the snapshot is parseable.
class JsonCheck {
 public:
  static bool valid(const std::string& s) {
    JsonCheck j(s);
    j.ws();
    if (!j.value()) return false;
    j.ws();
    return j.i_ == s.size();
  }
 private:
  explicit JsonCheck(const std::string& s) : s_(s) {}
  const std::string& s_;
  std::size_t i_ = 0;
  void ws() { while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\t' || s_[i_] == '\r')) ++i_; }
  bool lit(const char* t) { std::size_t n = std::string(t).size(); if (s_.compare(i_, n, t) == 0) { i_ += n; return true; } return false; }
  bool value() {
    if (i_ >= s_.size()) return false;
    const char c = s_[i_];
    if (c == '{') return object();
    if (c == '[') return array();
    if (c == '"') return string();
    if (c == 't') return lit("true");
    if (c == 'f') return lit("false");
    if (c == 'n') return lit("null");
    return number();
  }
  bool object() {
    ++i_; ws();
    if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
    for (;;) {
      ws(); if (!string()) return false; ws();
      if (i_ >= s_.size() || s_[i_] != ':') return false;
      ++i_; ws(); if (!value()) return false; ws();
      if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
      if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
      return false;
    }
  }
  bool array() {
    ++i_; ws();
    if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
    for (;;) {
      ws(); if (!value()) return false; ws();
      if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
      if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
      return false;
    }
  }
  bool string() {
    if (i_ >= s_.size() || s_[i_] != '"') return false;
    ++i_;
    while (i_ < s_.size()) {
      const unsigned char c = static_cast<unsigned char>(s_[i_]);
      if (c == '"') { ++i_; return true; }
      if (c < 0x20) return false;
      if (c == '\\') {
        ++i_;
        if (i_ >= s_.size()) return false;
        const char e = s_[i_];
        if (e == 'u') { if (i_ + 4 >= s_.size()) return false; i_ += 4; }
        else if (std::string("\"\\/bfnrt").find(e) == std::string::npos) return false;
      }
      ++i_;
    }
    return false;
  }
  bool number() {
    const std::size_t start = i_;
    if (i_ < s_.size() && s_[i_] == '-') ++i_;
    bool digits = false;
    while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') { ++i_; digits = true; }
    if (i_ < s_.size() && s_[i_] == '.') { ++i_; while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_; }
    if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
      ++i_; if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
      while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
    }
    return digits && i_ > start;
  }
};

}  // namespace th
