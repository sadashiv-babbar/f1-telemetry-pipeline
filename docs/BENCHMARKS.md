# Benchmarks

Run `scripts/run_bench.sh` (or `./build/f1tel_bench`) on your own machine. It measures:

1. **Decode cost:** nanoseconds per frame through `Decoder::decode`, single thread.
2. **Ring throughput:** items per second through `SpscRing` with a producer and a consumer thread.
3. **Latency per wait strategy:** a producer emits real encoded frames at a fixed rate (1 kHz and 10 kHz, far above the car's nominal ~160 frames/s) using a busy-wait for precise pacing. It stamps each frame with `now_ns()` just before the push. The consumer records two latencies from that stamp:
   - **decoded:** after `Decoder::decode`
   - **processed:** after `Processor::on_message`

   Percentiles are exact (all samples are kept and sorted), not histogram estimates.

`--dump DIR` writes the raw latencies and `tools/plot_bench.py` turns them into a CDF plot. `--budget-p99-us N` makes the process exit non-zero if the spin strategy's processed p99 exceeds N microseconds.

## Design target

| Strategy | Source to processed, p99 |
|---|---|
| spin | under 100 us |
| yield, sleep | under 1 ms |

These are targets, not measurements. Record what your machine achieves below.

## Reading the results

- Latency is dominated by scheduling, not by code. The decode and processing work is tens of nanoseconds to a few microseconds; the rest is how quickly the consumer thread gets onto a core after the producer publishes.
- Run with at least two free cores. If the producer and consumer share a core, results measure the scheduler's time slice, not the pipeline.
- Close other applications, use the Release build, and note the CPU model and OS.
- Compare strategies on the same run, not across runs.

## Reference measurement

Single-thread decode cost, measured in a Linux container with a single virtual CPU (GCC 13, Release):

| Measurement | Result |
|---|---|
| `Decoder::decode`, 20M frames | about 27 ns per frame (about 36 M frames/s) |

The multi-thread latency table is intentionally not filled in from that environment. With one virtual CPU the producer and consumer time-share the core, and every spin and yield result comes out as a multi-millisecond scheduler artifact rather than a property of the code.

## Your results

Paste the output of `scripts/run_bench.sh` (also saved to `docs/BENCHMARKS.generated.md`) here, with the machine description:

| Machine | OS | Compiler | Cores |
|---|---|---|---|
| (fill in) | | | |

| Wait | Rate | Stage | p50 us | p99 us | p99.9 us | max us |
|---|---|---|---|---|---|---|
| (fill in) | | | | | | |

If you generate the CDF plot, add it as `docs/img/latency_cdf.png` and reference it here.
