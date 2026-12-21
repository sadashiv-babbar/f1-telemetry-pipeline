#include <chrono>
#include <cstdio>
#include <cstring>

#include "test_framework.hpp"

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int ran = 0, failed_cases = 0;
  for (const auto& c : tf::registry()) {
    if (filter && !std::strstr(c.name, filter)) continue;
    const int before = tf::failures();
    const auto t0 = std::chrono::steady_clock::now();
    c.fn();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const bool ok = tf::failures() == before;
    std::printf("[%s] %-48s %7.1f ms\n", ok ? " ok " : "FAIL", c.name, ms);
    ++ran;
    if (!ok) ++failed_cases;
  }
  std::printf("\n%d test(s) run, %d failed\n", ran, failed_cases);
  return failed_cases == 0 ? 0 : 1;
}
