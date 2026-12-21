# f1tel: a real-time telemetry pipeline in C++

[![CI](https://github.com/sadashiv-babbar/f1-telemetry-pipeline/actions/workflows/ci.yml/badge.svg)](https://github.com/sadashiv-babbar/f1-telemetry-pipeline/actions)

![Pit-wall dashboard fed by the pipeline](docs/img/dashboard.png)

`f1tel` replays a Formula 1-style data stream as **CAN bus frames**, decodes it from a **DBC signal
database**, analyses it in real time, and serves a live pit-wall dashboard. It is written in C++17
with no third-party dependencies, and the code is organised the way embedded and motorsport data
systems are: a producer that stamps frames, a lock-free queue, a decoder with no heap allocation,
and an analytics stage that has to notice when sensors or the bus misbehave.

It runs out of the box on a built-in synthetic car, and can replay real driver data from the public
[OpenF1](https://openf1.org) API.

> Independent student project. It is not affiliated with, endorsed by or connected to Formula 1 or any
> team. It ships no race data, and the track in the synthetic generator is invented.

## What it does

- **Encodes and decodes real CAN frames.** Signals are defined in a DBC file (`dbc/f1_car.dbc`) and
  packed at the bit level: 12-bit unaligned fields, scale and offset, signed values, and an 8-bit
  rolling counter on every message so lost frames are detected.
- **Moves frames between threads without locks.** A single-producer single-consumer ring buffer with
  cache-line separation and acquire/release ordering sits between the replay thread and the
  processing thread.
- **Measures its own latency.** Every frame is stamped when it enters the queue. The consumer records
  how long it took to be decoded and fully processed in a log-linear histogram and shows p50, p99,
  p99.9 and max on the dashboard.
- **Analyses the car.** Lap and sector timing (derived from integrated speed), best-sector
  highlighting, and a pace trend: the slope of corrected lap time over the recent window.
- **Notices faults.** A silent message, a stuck RPM sensor, an implausible speed jump, brake discs
  over temperature, and frames lost on the bus are each detected, rate-limited and logged.
- **Lets you break it on purpose.** `--inject` adds sensor and bus faults so you can see the
  detection work.

## Quick start

Needs a C++17 compiler, CMake 3.16+, and Linux or macOS (developed with GCC 13 on Linux; the CI workflow also builds with Clang and on macOS).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

./build/f1tel                       # synthetic 12-lap session at real time, dashboard on :8080
./build/f1tel --speed 20            # 20x faster
./build/f1tel --speed 0 --exit-when-done --port 0   # as fast as possible, print a summary
```

Open <http://127.0.0.1:8080/>. The server binds to localhost by default and has no authentication.

Break things on purpose and watch the event log:

```sh
./build/f1tel --speed 20 --laps 0 \
  --inject loss@20+4        `# ~10% of driver frames dropped, found via the rolling counter` \
  --inject stuck@55+4       `# RPM freezes while speed changes` \
  --inject dropout@150+3    `# BrakeTemps goes silent, then recovers` \
  --inject overheat@300+4   `# front-left brake disc reads above 1000 C`
```

### Replaying real data

```sh
python3 tools/fetch_openf1.py --list --year 2024 --country Australia
python3 tools/fetch_openf1.py --session-key <key> --driver <car number> --laps 2-8 --out data/session.csv
./build/f1tel --source data/session.csv
```

The CSV format is `t_ms,speed,rpm,gear,throttle,brake,drs,lap` (see `include/f1tel/csv_source.hpp`),
so data from any other source works too. OpenF1 car data arrives at about 4 Hz and is interpolated to
100 Hz. It has no brake temperatures, so those are modelled from brake pressure and speed and are
labelled "modelled" in the UI.

![Dashboard replaying real OpenF1 data](docs/img/dashboard-openf1.png)

*Laps 2 to 7 of the 2024 Australian Grand Prix race for one driver, replayed at 10x from OpenF1 data. S1 to S3 are thirds of lap distance, not official timing sectors, and brake temperatures are modelled.*

The replayed lap times were checked against OpenF1's official lap durations for the same laps:

| Lap | Official | f1tel | Difference |
|---|---|---|---|
| 3 | 1:22.776 | 1:22.960 | +0.184 |
| 4 | 1:22.519 | 1:22.400 | -0.119 |
| 5 | 1:22.632 | 1:22.600 | -0.032 |
| 6 | 1:22.673 | 1:22.760 | +0.087 |
| 7 | 1:22.684 | 1:22.680 | -0.004 |

All five agree within 0.2 s. The remaining error is quantisation: OpenF1 car data arrives at about 4 Hz, so each lap boundary can only be placed to the nearest sample (about 0.27 s). The pace trend is not reliable over a window this short.

## How it fits together

```mermaid
flowchart LR
    subgraph Producer thread
      S[Sample source<br/>synthetic or CSV] --> F[Fault injector] --> E[Frame emitter<br/>DBC encode]
    end
    E -- "stamp ingest_ns" --> Q[(SPSC ring<br/>4096 frames)]
    subgraph Consumer thread
      Q --> D[Decoder<br/>DBC decode, counter check] --> P[Processor<br/>laps, sectors, pace, fault checks]
      P --> J[Snapshot JSON<br/>20 per second]
    end
    J --> H[HTTP server<br/>Server-Sent Events] --> B[Browser dashboard]
```

Details, memory-ordering reasoning and the failure model are in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

### The CAN messages

| ID | Message | Rate | Contents |
|---|---|---|---|
| 0x100 | `DriverInput` | 100 Hz | speed, rpm, gear, DRS, throttle, brake, counter |
| 0x200 | `BrakeTemps` | 50 Hz | four 12-bit disc temperatures, counter |
| 0x300 | `LapState` | 10 Hz and on every lap change | lap number, last lap time (ms), counter |

## Design decisions

- **Frames, not structs.** Going through real CAN framing and a DBC means the decoder is a drop-in for
  a hardware CAN receive path later. The same DBC works in tools like `cantools` and SavvyCAN.
- **Back-pressure is a mode, not an accident.** In paced replay a full queue drops the frame and counts
  it, because a real bus does not wait for a slow receiver. With `--speed 0` the producer blocks
  instead so batch analysis never loses data.
- **Three wait strategies.** `spin`, `yield` and `sleep` trade CPU use against latency; the benchmark
  compares them directly.
- **Analytics run on session time, not wall time.** Results are identical at 1x, 50x or unpaced, and a
  test proves the threaded run matches a single-threaded run lap for lap.
- **No heap allocation per frame.** `test_noalloc.cpp` replaces global `operator new` and asserts zero
  allocations across push, pop, decode, processing and histogram recording.
- **Pace trend, not "tyre degradation".** Lap time over a stint mixes tyre wear with fuel burn. The
  trend is reported as pace, and `--fuel-effect-ms` lets you apply a correction.

## Testing

39 tests run with `ctest`, with no test framework dependency:

- DBC parsing and rejection of malformed files, with line numbers in errors
- Bit layout checked against hand-computed bytes, plus signed, scaled, clamped and 12-bit unaligned signals
- Rolling-counter loss detection, including across the 8-bit wrap
- Ring buffer order and capacity, including a two-thread stress test
- Histogram accuracy against a 6.25% error bound
- Lap and sector timing, pace trend, and fuel correction against known inputs
- Every injected fault is detected, and a clean run raises no false alarms
- Snapshot JSON validated by a strict parser, including the empty state
- A threaded pipeline run, an early stop, and the HTTP server over real sockets

CI runs them on GCC and Clang (Linux) and Clang (macOS), and under AddressSanitizer + UBSan and
ThreadSanitizer.

```sh
cmake -S . -B build-tsan -DF1TEL_SANITIZE=thread -DF1TEL_BUILD_BENCH=OFF && cmake --build build-tsan -j
./build-tsan/f1tel_tests
```

## Benchmarks

```sh
scripts/run_bench.sh      # decode cost, queue throughput, latency per wait strategy, CDF plot
```

Latency depends heavily on core count and scheduler, so treat any one set of numbers as a property of one machine. On an Apple M1 MacBook the spin strategy measured a source-to-processed p99 of 3.5 µs at 1 kHz and 0.5 µs at 10 kHz, against a design target of 100 µs. Sleep met its 1 ms target and yield did not at 10 kHz (p99 3.9 ms). [docs/BENCHMARKS.md](docs/BENCHMARKS.md) has the full table, the method and the caveats.

## Limitations

- The synthetic circuit and car are simple models, not a real track or a lap-time simulator.
- Sector times come from integrated speed against the first full lap's length, not from timing loops.
- Brake temperatures are modelled, not measured.
- The HTTP server is minimal, unauthenticated and meant for localhost. POSIX only (WSL on Windows).
- Classic 11-bit CAN only: no CAN FD, extended IDs, multiplexed or big-endian DBC signals. Unsupported
  DBC features are rejected with an error instead of being decoded wrongly.

## Roadmap

1. **Virtual ECU firmware in C** that generates these same CAN frames over Linux `vcan` with a
   fixed-priority scheduler, a watchdog and fault injection.
2. **Port to real hardware** (STM32 plus a CAN transceiver), comparing simulated and measured jitter.

## Project layout

```
dbc/        signal database
include/    public headers (f1tel namespace)
src/        implementation, main, embedded dashboard page
tests/      unit and integration tests
bench/      benchmarks
tools/      OpenF1 download script, benchmark plotting
docs/       architecture notes, benchmark methodology
```

## Author

Sadashiv Babbar, computer science (embedded systems) at UNSW Sydney. MIT licensed, see `LICENSE`.
