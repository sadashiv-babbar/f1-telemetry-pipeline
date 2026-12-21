#!/usr/bin/env python3
"""Plot latency CDFs from the CSV files written by `f1tel_bench --dump DIR`.

    mkdir -p bench_out && ./build/f1tel_bench --dump bench_out
    python3 tools/plot_bench.py bench_out docs/img/latency_cdf.png

Requires matplotlib (pip install matplotlib).
"""
import csv
import glob
import os
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    folder, out = sys.argv[1], sys.argv[2]
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    files = sorted(glob.glob(os.path.join(folder, "*.csv")))
    if not files:
        sys.exit(f"no CSV files in {folder}")
    rates = sorted({os.path.basename(f)[:-4].split("_")[1] for f in files}, key=int)
    fig, axes = plt.subplots(1, len(rates), figsize=(6.2 * len(rates), 4.2), squeeze=False)
    colours = {"spin": "#1F4FA3", "yield": "#2E8B57", "sleep": "#C23B2E"}
    for ax, rate in zip(axes[0], rates):
        for f in files:
            strat, r = os.path.basename(f)[:-4].split("_")
            if r != rate:
                continue
            with open(f) as fh:
                vals = sorted(int(row["processed_ns"]) / 1000.0 for row in csv.DictReader(fh))
            n = len(vals)
            ax.plot(vals, [(i + 1) / n * 100 for i in range(n)], label=strat, color=colours.get(strat))
        ax.set_xscale("log")
        ax.set_xlabel("source to processed latency (microseconds, log scale)")
        ax.set_ylabel("percent of frames at or below")
        ax.set_title(f"{rate} frames/s")
        ax.grid(True, which="both", alpha=0.3)
        ax.axhline(99, color="grey", lw=0.8, ls=":")
        ax.legend(title="consumer wait")
    fig.tight_layout()
    fig.savefig(out, dpi=140)
    print("wrote", out)


if __name__ == "__main__":
    main()
