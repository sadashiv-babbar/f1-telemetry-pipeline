# Architecture

## Data flow

```
 Producer thread                                 Consumer thread
 ┌────────┐  ┌────────┐  ┌─────────┐  stamp    ┌───────────┐  ┌─────────┐  ┌───────────┐
 │ Sample │→ │ Fault  │→ │ Frame   │→ ingest →→│ SPSC ring │→ │ Decoder │→ │ Processor │→ snapshot JSON
 │ source │  │ inject │  │ emitter │  _ns      │ (4096)    │  │ (DBC)   │  │ analytics │      │
 └────────┘  └────────┘  └─────────┘           └───────────┘  └─────────┘  └───────────┘      ▼
                                                                                      SnapshotStore
                                                                                            │
                                                                       HTTP threads (SSE) ←─┘ → browser
```

- **Sample source** (`synthetic.cpp`, `csv_source.cpp`) produces one `Sample` every 10 ms of session time.
- **Frame emitter** packs samples into CAN frames at the rates in the DBC (100 / 50 / 10 Hz).
- **Fault injector** perturbs sensors (stuck, spike, overheat) or removes frames (dropout, loss) to exercise detection.
- **Ring buffer** carries 32-byte `CanFrame`s from the producer to the consumer.
- **Decoder** (`codec.cpp`) converts a frame to physical values and checks the rolling counter.
- **Processor** (`analytics.cpp`) maintains state, lap and sector timing and runs the fault checks.
- **Snapshot** (`snapshot.cpp`) serialises everything the dashboard shows into one JSON document, about 20 times a second.
- **HTTP server** (`http_server.cpp`) copies the latest snapshot string to browsers over Server-Sent Events.

Only the producer and consumer threads touch frames. The HTTP threads touch nothing but a mutex-protected string.

## Two clocks

| Clock | Source | Used for |
|---|---|---|
| Session time | `sim_time_ms` carried in every frame | All analytics: lap times, timeouts, rate limiting |
| Steady clock | `now_ns()` (monotonic) | Latency measurement and replay pacing only |

Keeping them apart means a replay at 50x, or unpaced, produces exactly the same laps and events as real time. Only the latency figures change.

## The ring buffer

`SpscRing` (`include/f1tel/spsc_ring.hpp`) is a bounded single-producer single-consumer queue.

- Capacity is a power of two, so wrap-around is a mask.
- `head_` and `tail_` are free-running 64-bit counters. Full is `head - tail == N`, empty is `head == tail`; no slot is wasted and there is no wrap ambiguity.
- Each index lives on its own cache line. Each side keeps a cached copy of the other's index and reloads the shared atomic only when the cached value says the queue looks full or empty, so in the common case a push or pop touches no cache line the other thread is writing.
- **Ordering:** the producer writes the slot, then publishes it with a `release` store on `head_`. The consumer reads `head_` with `acquire`, so the slot contents are visible before the index is. `tail_` mirrors this in the other direction, which is what prevents the producer overwriting a slot the consumer is still reading. Nothing stronger than acquire/release is needed, and ThreadSanitizer is clean in CI.

## Waiting

When the queue is empty the consumer calls `idle_wait(strategy)`:

| Strategy | Behaviour | Trade-off |
|---|---|---|
| `spin` | CPU pause hint in a tight loop | lowest latency, one core at 100% |
| `yield` | `std::this_thread::yield()` | middle ground, default |
| `sleep` | 100 us sleep | almost no CPU, latency floor of roughly the sleep time plus scheduler wake-up |

## Hot path allocation

Per frame, the pipeline does no heap allocation: the decoder writes into a caller-owned `DecodedMessage`, signal lookup is an array index, the histogram is a fixed array, and the processor's lap trace and sample buffer are reserved up front. Allocation happens only when something *happens*: an event string is built when a lap completes or a fault is detected. `tests/test_noalloc.cpp` enforces this by counting calls to `operator new`.

## Failure model

| Condition | How it is detected | Event |
|---|---|---|
| Frames lost on the bus | 8-bit rolling counter jumps | `loss`: "N frame(s) of X missing" (at most once a second) |
| A message goes silent | No frame for 5x its DBC cycle time, checked against session time | `timeout`, then `recovered` when it returns |
| Stuck sensor | RPM identical for 50 samples while speed moved 20 km/h or more | `stuck` |
| Implausible reading | Speed changes by more than 25 km/h between 10 ms samples | `jump` |
| Brake disc too hot | Above 1000 C, cleared below 900 C (hysteresis) | `overtemp` |
| Unknown identifier / short frame | Counted by the decoder, shown on the dashboard | (counter) |
| Queue overflow (paced replay) | `try_push` fails | counted as "dropped by the queue" |

The thresholds live in `ProcessorConfig`.

## Lap and sector timing

The lap counter and the authoritative last-lap time come from `LapState`, the way a timing loop would report them. Sector times are derived: the processor integrates speed to distance within each lap, takes the first full lap's length as the reference, and finds when the car crossed one third and two thirds of it by interpolating the stored (distance, time) trace. Sector 3 is the lap time minus the first two, so the three always sum to the lap time. A lap is marked valid only if its distance is within 10% of the reference. A stream that starts mid-lap records its first partial lap as "not counted". Lap 1 is never used for the pace trend.

## Pace trend

A least-squares line through corrected lap time against lap number over the last eight eligible laps, reported in ms per lap (positive means slower). Eligible means valid, not lap 1, and within 107% of the best lap. The correction `time + fuel_ms_per_lap * (lap - 1)` is off by default.

## Dashboard transport

`GET /events` is a Server-Sent Events stream: one `data:` line per snapshot, a keep-alive comment every second of silence. SSE needs no handshake or framing code, the browser reconnects by itself, and everything on the wire is readable with `curl -N`. Each snapshot carries the 100 Hz samples collected since the previous one, so the browser draws the full-resolution trace even though snapshots arrive at 20 Hz.

## From here to hardware

Everything above the ring buffer is independent of where frames come from. On a microcontroller the emitter becomes the CAN peripheral's receive interrupt, the ring buffer carries frames from the ISR to a processing task, and the decoder and processor run unchanged apart from the container types. That is the plan for the follow-on projects.
