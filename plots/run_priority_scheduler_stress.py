#!/usr/bin/env python3
"""Priority-only route scheduler stress check.

This is a bounded audit experiment, not a product/prior-work baseline.  It
asks whether the dormant --superframe path in scratch/my-ble-test.cc can stand
in for an external neighboring scheduler without misrepresentation.
"""

import argparse
import csv
import math
import re
import statistics
from pathlib import Path

import run_fair_baselines as fair


ROOT = fair.ROOT
OUT = ROOT / "plots" / "priority_scheduler_stress_20260626"

SF_PATTERNS = {
    "sfPathCe": re.compile(r"SF path-CEs\s+:\s+(\d+)"),
    "sfPathSkips": re.compile(r"SF path-skips\s+:\s+(\d+)"),
    "sfMaintCe": re.compile(r"SF maint-CEs\s+:\s+(\d+)"),
    "activation": re.compile(r"SUPERFRAME-ACTIVATE\(ACL\+bgPrio\).*"),
}

CONFIG = {
    "slug": "priority_superframe_pathci25_drain",
    "label": "Priority-only route scheduler, pathCI=25ms, drain source",
    "family": "priority-superframe",
    "routing": 1,
    "connInterval": 200,
    "postRouteCi": 20,
    "txWindowMs": 5.0,
    "saturate": True,
    "fastIso": False,
    "ciPolicy": "static",
}


DETAIL_KEYS = fair.DETAIL_KEYS + [
    "superframe",
    "sfActivation",
    "sfPathCe",
    "sfPathSkips",
    "sfMaintCe",
]

SUMMARY_KEYS = [
    "slug",
    "label",
    "n",
    "deliverySeeds",
    "activationSeeds",
    "sfCounterNonzeroSeeds",
    "pdrMean",
    "pdrMin",
    "appThroughputMean",
    "appThroughputStdev",
    "owdP99Mean",
    "owdLe150GenPctMean",
    "owdLe150GenPctMin",
    "owdLe300GenPctMean",
    "skipsMean",
    "sfPathCeMean",
    "sfPathSkipsMean",
    "sfMaintCeMean",
]


def ns3_args(seed):
    args = fair.ns3_args(CONFIG, seed)
    args.extend(["--superframe=true"])
    return args


def parse_superframe_fields(text):
    row = {}
    for key, pattern in SF_PATTERNS.items():
        match = pattern.search(text)
        if not match:
            continue
        if key == "activation":
            row["sfActivation"] = match.group(0)
        else:
            row[key] = int(match.group(1))
    row.setdefault("sfActivation", "")
    row.setdefault("sfPathCe", 0)
    row.setdefault("sfPathSkips", 0)
    row.setdefault("sfMaintCe", 0)
    return row


def run_one(seed):
    cmd = ["./ns3", "run", " ".join(ns3_args(seed))]
    print(f"running seed {seed} {CONFIG['label']}", flush=True)
    proc = fair.subprocess.run(
        cmd,
        cwd=ROOT,
        text=True,
        stdout=fair.subprocess.PIPE,
        stderr=fair.subprocess.STDOUT,
        check=True,
    )
    log_path = OUT / f"seed_{seed:02d}_{CONFIG['slug']}.log"
    log_path.write_text(proc.stdout)

    row = fair.parse_output(proc.stdout)
    if row.get("delivered", 0) == 0:
        for key in ("owd", "owdMedianPkt", "owdP95", "owdP99", "owdMax"):
            row[key] = math.nan
        for key in ("owdLe100", "owdLe150", "owdLe300"):
            row[key] = 0

    row["links"] = row.get("links", 0)
    row["skips"] = row.get("skips", 0)
    row["txDrop"] = row.get("txDrop", 0)
    row["rxErr"] = row.get("rxErr", 0)
    row["busy"] = row.get("busy", 0)
    row["expired"] = row.get("expired", 0)
    row["relayDrops"] = row.get("relayDrops", 0)
    row["route"] = row.get("route", "")
    row["hopCount"] = row.get("hopCount", 0)
    for key in (
        "slug",
        "label",
        "family",
        "routing",
        "connInterval",
        "postRouteCi",
        "txWindowMs",
        "saturate",
        "fastIso",
        "ciPolicy",
    ):
        row[key] = CONFIG[key]
    row["ciMin"] = CONFIG.get("ciMin", "")
    row["ciMax"] = CONFIG.get("ciMax", "")
    row["srcIntervalMs"] = CONFIG.get("srcIntervalMs", "")
    row["seed"] = seed
    row["superframe"] = True
    row.update(parse_superframe_fields(proc.stdout))

    sent = row["sent"]
    delivered = row["delivered"]
    row["appThroughputKbps"] = delivered * fair.PAYLOAD_BYTES * 8 / fair.ACTIVE_S / 1000
    row["controllerThroughputKbps"] = delivered * fair.CONTROLLER_PDU_BYTES * 8 / fair.ACTIVE_S / 1000
    for deadline in (100, 150, 300):
        count = row[f"owdLe{deadline}"]
        row[f"owdLe{deadline}GenPct"] = (100.0 * count / sent) if sent else 0.0
        row[f"owdLe{deadline}DelivPct"] = (100.0 * count / delivered) if delivered else 0.0
    return row


def finite(rows, key):
    values = []
    for row in rows:
        value = float(row[key])
        if not math.isnan(value):
            values.append(value)
    return values


def mean(values):
    return statistics.mean(values) if values else math.nan


def stdev(values):
    return statistics.stdev(values) if len(values) > 1 else 0.0


def summarize(rows):
    p99 = finite(rows, "owdP99")
    throughputs = [row["appThroughputKbps"] for row in rows]
    return {
        "slug": CONFIG["slug"],
        "label": CONFIG["label"],
        "n": len(rows),
        "deliverySeeds": sum(1 for row in rows if row["delivered"] > 0),
        "activationSeeds": sum(1 for row in rows if row["sfActivation"]),
        "sfCounterNonzeroSeeds": sum(
            1
            for row in rows
            if row["sfPathCe"] or row["sfPathSkips"] or row["sfMaintCe"]
        ),
        "pdrMean": mean([row["pdr"] for row in rows]),
        "pdrMin": min(row["pdr"] for row in rows),
        "appThroughputMean": mean(throughputs),
        "appThroughputStdev": stdev(throughputs),
        "owdP99Mean": mean(p99),
        "owdLe150GenPctMean": mean([row["owdLe150GenPct"] for row in rows]),
        "owdLe150GenPctMin": min(row["owdLe150GenPct"] for row in rows),
        "owdLe300GenPctMean": mean([row["owdLe300GenPct"] for row in rows]),
        "skipsMean": mean([row["skips"] for row in rows]),
        "sfPathCeMean": mean([row["sfPathCe"] for row in rows]),
        "sfPathSkipsMean": mean([row["sfPathSkips"] for row in rows]),
        "sfMaintCeMean": mean([row["sfMaintCe"] for row in rows]),
    }


def write_csv(path, rows, keys):
    with path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        writer.writerows(rows)


def write_readme(summary, seeds):
    p99 = "nan" if math.isnan(summary["owdP99Mean"]) else f"{summary['owdP99Mean']:.1f} ms"
    lines = [
        "# Priority Scheduler Stress Check",
        "",
        "Purpose: bounded Stage 4.6 audit of the dormant `--superframe`/priority-only route scheduler path in `scratch/my-ble-test.cc`.",
        "",
        "This is not a Bluetooth Mesh, Mind-the-Gap, MRT-BLE, BLEX, RT-BLE, CABLE, or TSCH Meets BLE implementation. It is a current-code negative/control check for whether the built-in priority-only local scheduler can be used as a defensible neighboring scheduler baseline.",
        "",
        "Configuration: 50 nodes, AODV, 2M PHY, 200 B payload, ideal RF, global background CI=250 ms, pathCI=25 ms via `postRouteCi=20`, drain-matched source, `--superframe=true`, `--biri-biri=false`, `--fastIso=false`.",
        "",
        f"Seeds: {','.join(str(seed) for seed in seeds)}",
        "",
        "| Config | Seeds | Activation seeds | Nonzero SF-counter seeds | PDR mean/min | <=150 ms generated mean/min | <=300 ms generated mean | App kbps mean+/-sd | p99 OWD mean | txWinSkip mean | SF path-CE mean |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
        (
            f"| {summary['label']} | {summary['n']} | {summary['activationSeeds']} | "
            f"{summary['sfCounterNonzeroSeeds']} | {summary['pdrMean']:.1f}/{summary['pdrMin']:.1f}% | "
            f"{summary['owdLe150GenPctMean']:.3f}/{summary['owdLe150GenPctMin']:.3f}% | "
            f"{summary['owdLe300GenPctMean']:.3f}% | "
            f"{summary['appThroughputMean']:.1f}+/-{summary['appThroughputStdev']:.1f} | "
            f"{p99} | {summary['skipsMean']:.0f} | {summary['sfPathCeMean']:.1f} |"
        ),
        "",
        "Interpretation boundary: every seed printed `SUPERFRAME-ACTIVATE`, but the final `SF path-CE`, `SF path-skips`, and `SF maint-CE` counters stayed zero in this current implementation. Treat this as evidence that the current code path is priority/ACL retiming stress, not a validated time-partitioned superframe baseline.",
        "",
        "Detailed per-seed rows are in `priority_scheduler_stress.csv`; aggregate metrics are in `priority_scheduler_stress_summary.csv`; logs are stored as `seed_XX_priority_superframe_pathci25_drain.log`.",
    ]
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def main():
    global OUT
    parser = argparse.ArgumentParser()
    parser.add_argument("--seeds", default="1-5", help="RngRun seeds, e.g. 1-5 or 1,3,5")
    parser.add_argument(
        "--out-dir",
        default=str(OUT.relative_to(ROOT)),
        help="output directory, relative to the ns-3 root unless absolute",
    )
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir
    OUT.mkdir(parents=True, exist_ok=True)

    seeds = fair.parse_seeds(args.seeds)
    rows = [run_one(seed) for seed in seeds]
    summary = summarize(rows)

    write_csv(OUT / "priority_scheduler_stress.csv", rows, DETAIL_KEYS)
    write_csv(OUT / "priority_scheduler_stress_summary.csv", [summary], SUMMARY_KEYS)
    write_readme(summary, seeds)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
