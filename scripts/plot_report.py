"""Plot equity and drawdown curves from sim Reporter's equity.csv."""

import csv
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: python scripts/plot_report.py <path/to/equity.csv> [out.png]")
        return 1

    csv_path = Path(sys.argv[1])
    out_path = Path(sys.argv[2]) if len(sys.argv) >= 3 else csv_path.with_suffix(".png")

    ts_sec, equity, drawdown = [], [], []
    peak = None
    t0 = None
    with csv_path.open("r", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        for row in reader:
            t = int(row["ts"])
            if t0 is None:
                t0 = t
            eq = float(row["equity"])
            peak = eq if peak is None else max(peak, eq)
            ts_sec.append((t - t0) * 1e-9)
            equity.append(eq)
            drawdown.append(eq - peak)

    import matplotlib.pyplot as plt

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(10, 6), sharex=True)
    ax1.plot(ts_sec, equity, linewidth=1.2)
    ax1.set_ylabel("Equity (ticks)")
    ax1.set_title(f"Simulation Equity & Drawdown ({csv_path.parent.name})")
    ax1.grid(True, alpha=0.3)

    ax2.fill_between(ts_sec, drawdown, 0.0, color="crimson", alpha=0.35)
    ax2.set_ylabel("Drawdown (ticks)")
    ax2.set_xlabel("Simulated Time (s)")
    ax2.grid(True, alpha=0.3)

    fig.tight_layout()
    fig.savefig(out_path, dpi=150)
    print(f"Saved plot -> {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
