# Benchmarks

Run `scripts/run_bench.sh` (or `./build/f1tel_bench`) on your own machine. It measures:

1. **Decode cost:** nanoseconds per frame through `Decoder::decode`, single thread.
2. **Ring throughput:** items per second through `SpscRing` with a producer and a consumer thread.
3. **Latency per wait strategy:** a producer emits real encoded frames at a fixed rate (1 kHz and 10 kHz, far above the car's nominal ~160 frames/s) using a busy-wait for precise pacing. It stamps each frame with `now_ns()` just before the push. The consumer records two latencies from that stamp:
   - **decoded:** after `Decoder::decode`
   - **processed:** after `Processor::on_message`

   Percentiles are exact (all samples are kept and sorted), not histogram estimates.

`--dump DIR` writes the raw latencies and `tools/plot_bench.py` turns them into a CDF plot. `--budget-p99-us N` makes the process exit non-zero if the spin strategy's processed p99 exceeds N microseconds.

## Design targets and outcome

| Strategy | Target, source to processed p99 | Measured on Apple M1 |
|---|---|---|
| spin | under 100 us | met: 3.5 us at 1 kHz, 0.5 us at 10 kHz |
| sleep | under 1 ms | met: 131 us at 1 kHz, 181 us at 10 kHz |
| yield | under 1 ms | borderline at 1 kHz (689 us), missed at 10 kHz (3.9 ms) |

## Results

Machine: Apple M1 MacBook Pro, 8 hardware threads, macOS. Apple clang 21, Release build. Run on 2026-12-21. Threads are not pinned, and other applications were open.

| Measurement | Result |
|---|---|
| `Decoder::decode` | 10.9 ns per frame (91.5 M frames/s, single thread) |
| `SpscRing` throughput | 100.8 M items/s with producer and consumer on separate threads |

| Wait | Rate | Stage | p50 us | p99 us | p99.9 us | max us | Dropped |
|---|---|---|---|---|---|---|---|
| spin | 1000 Hz | decoded | 0.1 | 3.2 | 313.0 | 1731.1 | 0 |
| spin | 1000 Hz | processed | 0.2 | 3.5 | 336.0 | 2376.9 | |
| spin | 10000 Hz | decoded | 0.1 | 0.4 | 26.9 | 1617.1 | 0 |
| spin | 10000 Hz | processed | 0.2 | 0.5 | 29.1 | 1617.5 | |
| yield | 1000 Hz | decoded | 0.2 | 688.1 | 8862.0 | 11068.4 | 0 |
| yield | 1000 Hz | processed | 0.2 | 688.7 | 8862.1 | 11069.0 | |
| yield | 10000 Hz | decoded | 0.2 | 3881.1 | 20201.2 | 104151.0 | 0 |
| yield | 10000 Hz | processed | 0.2 | 3881.2 | 20201.3 | 104151.5 | |
| sleep | 1000 Hz | decoded | 65.2 | 130.1 | 153.0 | 398.7 | 0 |
| sleep | 1000 Hz | processed | 65.2 | 130.1 | 153.1 | 399.5 | |
| sleep | 10000 Hz | decoded | 66.6 | 180.3 | 1333.2 | 11549.8 | 0 |
| sleep | 10000 Hz | processed | 66.6 | 180.8 | 1334.6 | 11550.8 | |

![Latency CDFs per wait strategy](img/latency_cdf.png)

## Reading the results

- **Spin** has a median of 0.1 to 0.2 us and a p99 of a few microseconds. The millisecond-scale maximums are the operating system pre-empting a thread, not the pipeline. macOS offers no real-time guarantee for ordinary threads; closing that gap is one reason to move to an RTOS on real hardware. The p99 at 1 kHz is higher than at 10 kHz, probably because the consumer's core idles longer between frames at the lower rate (cache and clock-frequency effects). That was not investigated.
- **Sleep** costs a median of about 65 us, which is roughly the sleep interval plus wake-up time, but its tail is tight at 1 kHz and it uses almost no CPU. For a dashboard fed at ~160 frames/s this is a reasonable trade.
- **Yield** has the same median as spin but a long tail. On macOS, `sched_yield` against a thread that is spinning flat out can leave the yielding thread off a core for milliseconds at a time. The benchmark's producer busy-waits to pace frames precisely, which the real application's producer does not (it sleeps between ticks), so these tails are probably worse than the application would see. This has not been verified. The cleanest check is to run the application at 1x with each `--wait` setting and read the "Pipeline health" panel.
- Both test rates are well above the car's nominal ~160 frames/s, so they stress the handoff harder than real use does.
- No frames were dropped in any configuration.

## Method caveats

- One run per configuration, with unpinned threads on a laptop. Treat the tail percentiles (p99.9 and max) as indicative, not exact.
- Latency here is measured from just before the push to just after decode or processing, on one machine's monotonic clock. It does not include the HTTP server or the browser.
- Compare strategies within the same run, not across runs or machines.
- With only one available core the producer and consumer time-share it, and results measure the scheduler's time slice rather than the pipeline. Use a machine with at least two free cores.

To reproduce: `scripts/run_bench.sh`, then `python3 tools/plot_bench.py bench_out docs/img/latency_cdf.png`.
