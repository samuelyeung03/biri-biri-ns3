#!/usr/bin/env python3
"""Global-low-CI connected flood stress sweep.

This script reuses the fair-baseline parser so deadline denominators, zero
delivery handling, and per-seed fields match the published baseline matrix.
"""

import argparse
import csv
import math
from pathlib import Path

import run_fair_baselines as fair


ROOT = fair.ROOT
OUT = ROOT / "plots" / "aggressive_flood_baseline_nsdi_20260626"

CI_CONFIGS = [
    (24, "30ms", 3.0),
    (40, "50ms", 5.0),
    (80, "100ms", 10.0),
    (160, "200ms", 20.0),
]
SRC_INTERVALS_MS = [3, 5, 10]


def make_configs():
    configs = []
    for conn_interval, ci_label, tx_window_ms in CI_CONFIGS:
        for src_ms in SRC_INTERVALS_MS:
            configs.append(
                {
                    "slug": f"flood_ci{ci_label}_src{src_ms}ms",
                    "label": f"Connected-ACL flood, CI={ci_label}, src={src_ms}ms",
                    "family": "flood",
                    "routing": 0,
                    "connInterval": conn_interval,
                    "postRouteCi": 0,
                    "txWindowMs": tx_window_ms,
                    "saturate": False,
                    "fastIso": False,
                    "ciPolicy": "static",
                    "srcIntervalMs": src_ms,
                }
            )
    return configs


CONFIGS = make_configs()


def parse_seeds(spec):
    return fair.parse_seeds(spec)


def write_csv(path, rows, keys):
    fair.write_csv(path, rows, keys)


def read_detail_csv():
    rows = []
    with (OUT / "aggressive_flood_baseline.csv").open(newline="") as f:
        for row in csv.DictReader(f):
            converted = {}
            for key, value in row.items():
                if key in {"slug", "label", "family", "ciPolicy", "route", "ciMin", "ciMax", "srcIntervalMs"}:
                    converted[key] = value
                elif key in {"saturate", "fastIso"}:
                    converted[key] = value == "True"
                elif value == "":
                    converted[key] = ""
                elif value == "nan":
                    converted[key] = math.nan
                elif key in {
                    "seed",
                    "routing",
                    "connInterval",
                    "postRouteCi",
                    "links",
                    "hopCount",
                    "sent",
                    "delivered",
                    "owdLe100",
                    "owdLe150",
                    "owdLe300",
                    "skips",
                    "txDrop",
                    "rxErr",
                    "relayDrops",
                    "busy",
                    "expired",
                }:
                    converted[key] = int(float(value))
                else:
                    converted[key] = float(value)
            rows.append(converted)
    return rows


def write_readme(agg, seeds):
    lines = [
        "# Aggressive Connected-ACL Flood Baseline",
        "",
        "Configuration: 50 nodes, FLOOD routing, 2M PHY, 200 B payload, noLoss, maxPeers=6, same topology and active send window as the fair-baseline matrix.",
        "",
        "Purpose: this is a stress check for a skeptical-baseline question. The original fair-baseline flood rows used global CI=250 ms. This sweep asks whether globally aggressive low-CI connected flood closes the scheduler/queueing gap without route-scoped service, relay ordering, or drain matching.",
        "",
        "Boundary: this is still a connected-ACL scheduler control inside the Biri-Biri simulator, not a Bluetooth Mesh Profile, directed-forwarding, or Mind-the-Gap implementation.",
        "",
        f"Seeds: {','.join(str(seed) for seed in seeds)}",
        "",
        "| Config | Seeds | Delivery seeds | PDR mean/min | <=150 ms generated mean/min | App kbps mean+/-sd | p99 OWD mean | txWinSkip mean | Notes |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for row in agg:
        p99 = "nan" if math.isnan(row["owdP99Mean"]) else f"{row['owdP99Mean']:.1f} ms"
        notes = (
            f"CI={row['connInterval'] * 1.25:.1f}ms; "
            f"txWin={row['txWindowMs']}ms; src={row['srcIntervalMs']}ms; "
            "ttl=10; dstRelay=false"
        )
        lines.append(
            f"| {row['label']} | {row['n']} | {row['deliverySeeds']} | "
            f"{row['pdrMean']:.1f}/{row['pdrMin']:.1f}% | "
            f"{row['owdLe150GenPctMean']:.1f}/{row['owdLe150GenPctMin']:.1f}% | "
            f"{row['appThroughputMean']:.1f}+/-{row['appThroughputStdev']:.1f} | "
            f"{p99} | {row['skipsMean']:.0f} | {notes} |"
        )
    lines.extend(
        [
            "",
            "Detailed per-seed rows are in `aggressive_flood_baseline.csv`; aggregates are in `aggressive_flood_baseline_summary.csv`; logs are stored as `seed_XX_<config>.log`.",
        ]
    )
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def main():
    global OUT
    parser = argparse.ArgumentParser()
    parser.add_argument("--seeds", default="1-10", help="RngRun seeds, e.g. '1-10' or '1,3,7'")
    parser.add_argument("--jobs", type=int, default=1, help="parallel simulation processes")
    parser.add_argument(
        "--out-dir",
        default=str(OUT.relative_to(ROOT)),
        help="output directory, relative to the ns-3 root unless absolute",
    )
    parser.add_argument(
        "--configs",
        default="",
        help="comma-separated config slugs to run; empty runs the full matrix",
    )
    parser.add_argument("--plot-only", action="store_true", help="reuse existing aggressive_flood_baseline.csv")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir

    fair.OUT = OUT
    fair.CONFIGS = CONFIGS

    seeds = parse_seeds(args.seeds)
    config_slugs = {slug.strip() for slug in args.configs.split(",") if slug.strip()}
    unknown = config_slugs - {cfg["slug"] for cfg in CONFIGS}
    if unknown:
        raise SystemExit(f"unknown config slug(s): {', '.join(sorted(unknown))}")

    if args.plot_only:
        rows = read_detail_csv()
    else:
        rows = fair.run_many(seeds, args.jobs, config_slugs)
        write_csv(OUT / "aggressive_flood_baseline.csv", rows, fair.DETAIL_KEYS)

    agg = fair.aggregate_rows(rows)
    write_csv(OUT / "aggressive_flood_baseline_summary.csv", agg, fair.AGG_KEYS)
    fair.plot_summary(agg)
    write_readme(agg, sorted({row["seed"] for row in rows}))
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
