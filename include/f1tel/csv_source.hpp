#pragma once
// Replays recorded telemetry from a CSV file, resampled to a fixed 100 Hz.
//
// Required columns: t_ms, speed. Optional: rpm, gear, throttle, brake, drs, lap.
// Column order does not matter; names are read from the header row.
// Real car data (e.g. from OpenF1) arrives at roughly 4 Hz, so values are linearly
// interpolated for speed/rpm/throttle/brake and held for gear/drs/lap.
// tools/fetch_openf1.py produces a file in this format.

#include <memory>
#include <stdexcept>
#include <string>

#include "f1tel/sample.hpp"

namespace f1tel {

struct CsvError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

std::unique_ptr<SampleSource> make_csv_source_from_file(const std::string& path);
std::unique_ptr<SampleSource> make_csv_source_from_text(const std::string& text, const std::string& label);

}  // namespace f1tel
