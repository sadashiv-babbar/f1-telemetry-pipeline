#pragma once
// A very small test harness so the project builds with no third-party dependencies.

#include <cmath>
#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

namespace tf {

struct Case { const char* name; void (*fn)(); };
inline std::vector<Case>& registry() { static std::vector<Case> r; return r; }
inline int& failures() { static int n = 0; return n; }
struct Registrar { Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); } };

inline void fail(const char* file, int line, const std::string& msg) {
  std::printf("    FAIL %s:%d  %s\n", file, line, msg.c_str());
  ++failures();
}

inline std::string to_s(const std::string& v) { return "\"" + v + "\""; }
inline std::string to_s(const char* v) { return std::string("\"") + v + "\""; }
template <typename T>
typename std::enable_if<std::is_arithmetic<T>::value, std::string>::type to_s(const T& v) { return std::to_string(v); }

template <typename A, typename B>
std::string describe(const char* sa, const char* sb, const A& a, const B& b) {
  return std::string(sa) + " == " + sb + "  (" + to_s(a) + " vs " + to_s(b) + ")";
}

}  // namespace tf

#define TEST(name)                                          \
  static void name();                                       \
  static tf::Registrar tf_reg_##name(#name, name);          \
  static void name()

#define CHECK(cond) do { if (!(cond)) tf::fail(__FILE__, __LINE__, #cond); } while (0)
#define CHECK_EQ(a, b) do { auto va_ = (a); auto vb_ = (b); if (!(va_ == vb_)) tf::fail(__FILE__, __LINE__, tf::describe(#a, #b, va_, vb_)); } while (0)
#define CHECK_NEAR(a, b, eps) do { double va_ = (a), vb_ = (b); if (!(std::fabs(va_ - vb_) <= (eps))) tf::fail(__FILE__, __LINE__, tf::describe(#a, #b, va_, vb_) + " eps " + std::to_string(eps)); } while (0)
#define CHECK_THROWS(expr, text)                                                          \
  do {                                                                                    \
    bool ok_ = false;                                                                     \
    try { (void)(expr); }                                                                 \
    catch (const std::exception& e_) {                                                    \
      ok_ = std::string(e_.what()).find(text) != std::string::npos;                       \
      if (!ok_) tf::fail(__FILE__, __LINE__, std::string("wrong error message: ") + e_.what()); \
      else continue;                                                                      \
    }                                                                                     \
    if (!ok_) tf::fail(__FILE__, __LINE__, std::string("expected exception containing '") + text + "'"); \
  } while (0)
