#include "f1tel/dbc.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

namespace f1tel {

int MessageDef::signal_index(const std::string& signal_name) const {
  for (std::size_t i = 0; i < signals.size(); ++i)
    if (signals[i].name == signal_name) return static_cast<int>(i);
  return -1;
}

namespace {

[[noreturn]] void fail(int line_no, const std::string& what) {
  throw DbcError("DBC line " + std::to_string(line_no) + ": " + what);
}

std::string trim(const std::string& s) {
  const char* ws = " \t\r\n";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return "";
  const auto e = s.find_last_not_of(ws);
  return s.substr(b, e - b + 1);
}

bool starts_with(const std::string& s, const char* prefix) {
  return s.compare(0, std::strlen(prefix), prefix) == 0;
}

void parse_message_line(const std::string& line, int line_no, MessageDef& out) {
  std::istringstream ss(line);
  std::string kw, name;
  unsigned long id = 0;
  unsigned dlc = 0;
  ss >> kw >> id >> name >> dlc;
  if (ss.fail() || name.empty() || name.back() != ':') fail(line_no, "malformed BO_ line");
  name.pop_back();
  if (id >= 2048) fail(line_no, "only 11-bit identifiers are supported (id " + std::to_string(id) + ")");
  if (dlc < 1 || dlc > 8) fail(line_no, "DLC must be 1..8");
  out = MessageDef{};
  out.id = static_cast<uint32_t>(id);
  out.name = name;
  out.dlc = dlc;
}

void parse_signal_line(const std::string& line, int line_no, MessageDef& msg) {
  std::size_t p = 3;  // after "SG_"
  while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
  std::size_t name_begin = p;
  while (p < line.size() && line[p] != ' ' && line[p] != '\t' && line[p] != ':') ++p;
  SignalDef sig;
  sig.name = line.substr(name_begin, p - name_begin);
  while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
  if (sig.name.empty() || p >= line.size() || line[p] != ':')
    fail(line_no, "unsupported signal syntax (multiplexed signals are not supported)");
  ++p;

  unsigned start = 0, len = 0;
  char order = 0, sign = 0;
  double factor = 1, offset = 0, mn = 0, mx = 0;
  char unit[64] = {0};
  const int n = std::sscanf(line.c_str() + p, " %u|%u@%c%c (%lf,%lf) [%lf|%lf] \"%63[^\"]\"",
                            &start, &len, &order, &sign, &factor, &offset, &mn, &mx, unit);
  if (n < 8) fail(line_no, "malformed SG_ definition for '" + sig.name + "'");
  if (order != '1') fail(line_no, "signal '" + sig.name + "' is big-endian (@0); only @1 is supported");
  if (sign != '+' && sign != '-') fail(line_no, "signal '" + sig.name + "' has an invalid sign flag");
  if (len < 1 || len > 32) fail(line_no, "signal '" + sig.name + "' length must be 1..32 bits");
  if (start + len > msg.dlc * 8) fail(line_no, "signal '" + sig.name + "' does not fit in the frame");
  if (factor == 0.0) fail(line_no, "signal '" + sig.name + "' has factor 0");
  if (msg.signals.size() >= kMaxSignals) fail(line_no, "too many signals in message '" + msg.name + "'");
  for (const auto& other : msg.signals) {
    if (other.name == sig.name) fail(line_no, "duplicate signal name '" + sig.name + "'");
    const uint64_t a = ((len >= 64 ? ~0ull : ((1ull << len) - 1)) << start);
    const uint64_t b = ((other.length >= 64 ? ~0ull : ((1ull << other.length) - 1)) << other.start_bit);
    if (a & b) fail(line_no, "signal '" + sig.name + "' overlaps '" + other.name + "'");
  }
  sig.start_bit = start;
  sig.length = len;
  sig.is_signed = (sign == '-');
  sig.factor = factor;
  sig.offset = offset;
  sig.min = mn;
  sig.max = mx;
  sig.unit = (n >= 9) ? unit : "";
  msg.signals.push_back(std::move(sig));
}

}  // namespace

Database Database::parse(std::istream& in) {
  Database db;
  std::map<uint32_t, unsigned> cycle_times;
  std::map<uint32_t, int> cycle_lines;
  bool in_message = false;
  std::string raw;
  int line_no = 0;
  while (std::getline(in, raw)) {
    ++line_no;
    const std::string line = trim(raw);
    if (starts_with(line, "BO_ ")) {
      MessageDef m;
      parse_message_line(line, line_no, m);
      for (const auto& existing : db.msgs_) {
        if (existing.id == m.id) fail(line_no, "duplicate message id " + std::to_string(m.id));
        if (existing.name == m.name) fail(line_no, "duplicate message name '" + m.name + "'");
      }
      db.msgs_.push_back(std::move(m));
      in_message = true;
    } else if (starts_with(line, "SG_ ")) {
      if (!in_message) fail(line_no, "SG_ before any BO_");
      parse_signal_line(line, line_no, db.msgs_.back());
    } else if (starts_with(line, "BA_ \"GenMsgCycleTime\" BO_")) {
      unsigned id = 0, ms = 0;
      if (std::sscanf(line.c_str(), "BA_ \"GenMsgCycleTime\" BO_ %u %u", &id, &ms) != 2)
        fail(line_no, "malformed GenMsgCycleTime attribute");
      cycle_times[id] = ms;
      cycle_lines[id] = line_no;
    } else if (!line.empty() && !starts_with(line, "BO_")) {
      // VERSION, NS_, BS_, BU_, CM_, other BA_ ... are not needed here.
    }
  }
  for (const auto& [id, ms] : cycle_times) {
    bool found = false;
    for (auto& m : db.msgs_)
      if (m.id == id) { m.cycle_ms = ms; found = true; }
    if (!found) fail(cycle_lines[id], "GenMsgCycleTime refers to unknown message id " + std::to_string(id));
  }
  db.finalize();
  return db;
}

Database Database::parse_string(const std::string& text) {
  std::istringstream in(text);
  return parse(in);
}

Database Database::load(const std::string& path) {
  std::ifstream in(path);
  if (!in) throw DbcError("cannot open DBC file '" + path + "'");
  return parse(in);
}

void Database::finalize() {
  by_id_.fill(-1);
  for (std::size_t i = 0; i < msgs_.size(); ++i) {
    by_id_[msgs_[i].id] = static_cast<int16_t>(i);
    msgs_[i].counter_signal = msgs_[i].signal_index("Counter");
  }
}

int Database::message_index(const std::string& name) const {
  for (std::size_t i = 0; i < msgs_.size(); ++i)
    if (msgs_[i].name == name) return static_cast<int>(i);
  return -1;
}

const MessageDef* Database::find(uint32_t id) const {
  const int i = message_index(id);
  return i < 0 ? nullptr : &msgs_[static_cast<std::size_t>(i)];
}

}  // namespace f1tel
