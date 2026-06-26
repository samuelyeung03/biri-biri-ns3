#!/usr/bin/env python3
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import csv
import math
import re
import statistics
import subprocess
from pathlib import Path

import matplotlib.pyplot as plt


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "plots" / "flood_baseline"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - STOP_MARGIN_S - DATA_START_S
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241
TX_WINDOW_MS = 5.0
TTL = 10

CONFIGS = [
    {
        "slug": "flood_3ms",
        "label": "Flood, same offered load",
        "srcIntervalMs": 3,
    },
    {
        "slug": "flood_5ms",
        "label": "Flood, video-rate offered load",
        "srcIntervalMs": 5,
    },
    {
        "slug": "flood_10ms",
        "label": "Flood, lower offered load",
        "srcIntervalMs": 10,
    },
]

PATTERNS = {
    "links": re.compile(r"BLE links created total=(\d+)"),
    "sent": re.compile(r"Pkts sent\s+:\s+(\d+)"),
    "delivered": re.compile(r"Pkts delivered:\s+(\d+)"),
    "pdr": re.compile(r"PDR\s+:\s+([0-9.]+)%"),
    "owd": re.compile(r"Avg OWD\s+:\s+([0-9.]+) ms"),
    "owdTail": re.compile(
        r"OWD tail\s+:\s+median=([0-9.]+) ms p95=([0-9.]+) ms "
        r"p99=([0-9.]+) ms max=([0-9.]+) ms"
    ),
    "avgHops": re.compile(r"Avg hops\s+:\s+([0-9.]+)"),
    "skips": re.compile(r"BLE txWinSkip\s+:\s+(\d+)"),
    "txDrop": re.compile(r"BLE txDrop\s+:\s+(\d+)"),
    "rxErr": re.compile(r"BLE rxErr\s+:\s+(\d+)"),
    "relayDrops": re.compile(r"App relay-drops:\s+(\d+)"),
}


def parse_seeds(spec):
    seeds = []
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            start, end = part.split("-", 1)
            seeds.extend(range(int(start), int(end) + 1))
        else:
            seeds.append(int(part))
    return sorted(dict.fromkeys(seeds))


def ns3_args(cfg, seed):
    return [
        "scratch/my-ble-test",
        "--routing=0",
        "--phyMode=2M",
        "--nNodes=50",
        "--noLoss=true",
        "--connInterval=200",
        "--maxPeers=6",
        f"--packetSize={PAYLOAD_BYTES}",
        f"--simTime={int(SIM_TIME_S)}",
        f"--dataStartTime={DATA_START_S}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--txWindowMs={TX_WINDOW_MS}",
        f"--RngRun={seed}",
        "--anim=false",
        "--saturate=false",
        f"--srcIntervalMs={cfg['srcIntervalMs']}",
        f"--ttl={TTL}",
        "--dstRelay=false",
        "--biri-biri=false",
        "--postRouteCi=0",
        "--fastIso=false",
    ]


def parse_output(text):
    row = {}
    for name, pattern in PATTERNS.items():
        m = pattern.search(text)
        if not m:
            continue
        if name == "owdTail":
            row["owdMedianPkt"] = float(m.group(1))
            row["owdP95"] = float(m.group(2))
            row["owdP99"] = float(m.group(3))
            row["owdMax"] = float(m.group(4))
        elif name in {"links", "sent", "delivered", "skips", "txDrop", "rxErr", "relayDrops"}:
            row[name] = int(m.group(1))
        else:
            row[name] = float(m.group(1))
    return row


def run_one(cfg, seed):
    cmd = ["./ns3", "run", " ".join(ns3_args(cfg, seed))]
    print(f"running seed {seed} {cfg['label']}", flush=True)
    proc = subprocess.run(
        cmd,
        cwd=ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=True,
    )
    log_path = OUT / f"seed_{seed:02d}_{cfg['slug']}.log"
    log_path.write_text(proc.stdout)
    row = parse_output(proc.stdout)

    required = {"sent", "delivered", "pdr", "relayDrops"}
    if row.get("delivered", 0) > 0:
        required.update({"owd", "owdMedianPkt", "owdP95", "owdP99", "owdMax", "avgHops"})
    missing = sorted(required - set(row))
    if missing:
        raise RuntimeError(f"failed to parse {log_path}: missing {', '.join(missing)}")

    if row.get("delivered", 0) == 0:
        row["owd"] = math.nan
        row["owdMedianPkt"] = math.nan
        row["owdP95"] = math.nan
        row["owdP99"] = math.nan
        row["owdMax"] = math.nan
        row["avgHops"] = math.nan

    row["links"] = row.get("links", 0)
    row["skips"] = row.get("skips", 0)
    row["txDrop"] = row.get("txDrop", 0)
    row["rxErr"] = row.get("rxErr", 0)
    row.update({k: cfg[k] for k in ("slug", "label", "srcIntervalMs")})
    row["seed"] = seed
    row["ttl"] = TTL
    row["sourceMode"] = "open-loop"
    row["offeredKbps"] = PAYLOAD_BYTES * 8 / cfg["srcIntervalMs"]
    row["sourceKbps"] = row["sent"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["appThroughputKbps"] = row["delivered"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["controllerThroughputKbps"] = row["delivered"] * CONTROLLER_PDU_BYTES * 8 / ACTIVE_S / 1000
    return row


def stdev_or_zero(values):
    return statistics.stdev(values) if len(values) > 1 else 0.0


def valid_values(rows, key):
    return [r[key] for r in rows if not math.isnan(float(r[key]))]


def mean_or_nan(values):
    return statistics.mean(values) if values else math.nan


def max_or_nan(values):
    return max(values) if values else math.nan


def summarize_group(rows):
    def vals(key):
        return [r[key] for r in rows]

    owd = valid_values(rows, "owd")
    owd_median = valid_values(rows, "owdMedianPkt")
    owd_p95 = valid_values(rows, "owdP95")
    owd_p99 = valid_values(rows, "owdP99")
    owd_max = valid_values(rows, "owdMax")
    avg_hops = valid_values(rows, "avgHops")

    return {
        "slug": rows[0]["slug"],
        "label": rows[0]["label"],
        "sourceMode": rows[0]["sourceMode"],
        "srcIntervalMs": rows[0]["srcIntervalMs"],
        "ttl": rows[0]["ttl"],
        "n": len(rows),
        "deliverySeeds": len(owd),
        "linksMean": statistics.mean(vals("links")),
        "sentMean": statistics.mean(vals("sent")),
        "sourceKbpsMean": statistics.mean(vals("sourceKbps")),
        "offeredKbps": rows[0]["offeredKbps"],
        "deliveredMean": statistics.mean(vals("delivered")),
        "pdrMean": statistics.mean(vals("pdr")),
        "pdrMin": min(vals("pdr")),
        "appThroughputMean": statistics.mean(vals("appThroughputKbps")),
        "appThroughputStdev": stdev_or_zero(vals("appThroughputKbps")),
        "owdMean": mean_or_nan(owd),
        "owdMedianPktMean": mean_or_nan(owd_median),
        "owdP95Mean": mean_or_nan(owd_p95),
        "owdP99Mean": mean_or_nan(owd_p99),
        "owdMaxPktMean": mean_or_nan(owd_max),
        "owdMaxPktMax": max_or_nan(owd_max),
        "avgHopsMean": mean_or_nan(avg_hops),
        "skipsMean": statistics.mean(vals("skips")),
        "txDropMean": statistics.mean(vals("txDrop")),
        "rxErrMean": statistics.mean(vals("rxErr")),
        "relayDropsMean": statistics.mean(vals("relayDrops")),
    }


def aggregate_rows(rows):
    groups = {}
    order = {cfg["slug"]: idx for idx, cfg in enumerate(CONFIGS)}
    for row in rows:
        groups.setdefault(row["slug"], []).append(row)
    return [summarize_group(groups[k]) for k in sorted(groups, key=order.get)]


DETAIL_KEYS = [
    "seed",
    "slug",
    "label",
    "sourceMode",
    "srcIntervalMs",
    "ttl",
    "links",
    "sent",
    "sourceKbps",
    "offeredKbps",
    "delivered",
    "pdr",
    "appThroughputKbps",
    "controllerThroughputKbps",
    "owd",
    "owdMedianPkt",
    "owdP95",
    "owdP99",
    "owdMax",
    "avgHops",
    "skips",
    "txDrop",
    "rxErr",
    "relayDrops",
]

AGG_KEYS = [
    "slug",
    "label",
    "sourceMode",
    "srcIntervalMs",
    "ttl",
    "n",
    "deliverySeeds",
    "linksMean",
    "sentMean",
    "sourceKbpsMean",
    "offeredKbps",
    "deliveredMean",
    "pdrMean",
    "pdrMin",
    "appThroughputMean",
    "appThroughputStdev",
    "owdMean",
    "owdMedianPktMean",
    "owdP95Mean",
    "owdP99Mean",
    "owdMaxPktMean",
    "owdMaxPktMax",
    "avgHopsMean",
    "skipsMean",
    "txDropMean",
    "rxErrMean",
    "relayDropsMean",
]


def write_detail_csv(rows):
    with (OUT / "flood_baseline.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=DETAIL_KEYS)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def write_aggregate_csv(rows):
    with (OUT / "flood_baseline_summary.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=AGG_KEYS)
        writer.writeheader()
        for row in aggregate_rows(rows):
            writer.writerow(row)


def fmt_ms(value):
    return "n/a" if math.isnan(float(value)) else f"{value:.1f} ms"


def write_summary(rows, seeds):
    agg = aggregate_rows(rows)
    lines = [
        "# Flooding-Style Baseline",
        "",
        "Configuration: 50 nodes, FLOOD routing, 2M PHY, 200 B payload, noLoss, "
        "maxPeers=6, global CI=250 ms, destination does not relay after first "
        f"delivery, TTL={TTL}, RngRun={','.join(str(s) for s in seeds)}, "
        f"simTime={int(SIM_TIME_S)} s, active send window={ACTIVE_S:.0f} s.",
        "",
        "This is a flooding-style conventional BLE mesh forwarding baseline in the "
        "same simulator, not a full Bluetooth SIG Mesh or Mind-the-Gap "
        "reimplementation. It uses the same connection-mode BLE link-layer timing "
        "and HCI rate limiting as the AODV/Biri-Biri runs, but does not receive "
        "route-scoped CI retuning, anchor ordering, or drain-matched source control.",
        "",
        "| Baseline | Source | Delivery seeds | PDR mean/min | Delivered kbps mean±sd | Mean OWD | p95 OWD | p99 OWD | Max OWD | Avg hops | txWinSkip |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in agg:
        source = f"open-loop {row['srcIntervalMs']} ms ({row['offeredKbps']:.0f} kbps offered)"
        lines.append(
            f"| {row['label']} | {source} | "
            f"{row['deliverySeeds']}/{row['n']} | "
            f"{row['pdrMean']:.1f}% / {row['pdrMin']:.1f}% | "
            f"{row['appThroughputMean']:.1f}±{row['appThroughputStdev']:.1f} | "
            f"{fmt_ms(row['owdMean'])} | {fmt_ms(row['owdP95Mean'])} | "
            f"{fmt_ms(row['owdP99Mean'])} | {fmt_ms(row['owdMaxPktMax'])} | "
            f"{row['avgHopsMean']:.1f} | {row['skipsMean']:.0f} |"
        )
    lines.extend(
        [
            "",
            "Detailed per-seed rows are in `flood_baseline.csv`; aggregates are in "
            "`flood_baseline_summary.csv`.",
        ]
    )
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def plot(rows):
    agg = aggregate_rows(rows)
    x = range(len(agg))
    labels = [f"{r['srcIntervalMs']} ms\n({r['offeredKbps']:.0f} kbps)" for r in agg]
    tput = [r["appThroughputMean"] for r in agg]
    tput_err = [r["appThroughputStdev"] for r in agg]
    p99 = [r["owdP99Mean"] for r in agg]
    pdr_min = [r["pdrMin"] for r in agg]

    fig, (ax1, ax2) = plt.subplots(
        2,
        1,
        figsize=(5.8, 4.2),
        sharex=True,
        constrained_layout=True,
        gridspec_kw={"height_ratios": [1.1, 1.0]},
    )
    colors = ["#7f7f7f", "#4c78a8", "#59a14f"]
    ax1.bar(x, tput, yerr=tput_err, color=colors, edgecolor="black", linewidth=0.6, capsize=3)
    ax1.axhline(300, color="#55a868", linestyle="--", linewidth=1.0, label="300 kbps")
    ax1.set_ylabel("Delivered goodput (kbps)")
    ax1.grid(axis="y", alpha=0.25)
    ax1.legend(loc="upper right", fontsize=8, frameon=False)
    for idx, row in enumerate(agg):
        ax1.text(
            idx,
            row["appThroughputMean"] + max(tput + [1.0]) * 0.08,
            f"min PDR {pdr_min[idx]:.1f}%",
            ha="center",
            va="bottom",
            fontsize=7,
        )

    ax2.plot(x, p99, color="#d37295", marker="o", linewidth=1.8)
    ax2.axhline(150, color="#888888", linestyle=":", linewidth=1.0, label="150 ms")
    ax2.set_yscale("log")
    ax2.set_ylabel("p99 OWD (ms)")
    ax2.grid(axis="y", which="both", alpha=0.25)
    ax2.legend(loc="upper right", fontsize=8, frameon=False)
    ax2.set_xticks(list(x))
    ax2.set_xticklabels(labels)

    fig.savefig(OUT / "flood_baseline.pdf")
    fig.savefig(OUT / "flood_baseline.png", dpi=180)


def read_detail_csv():
    rows = []
    with (OUT / "flood_baseline.csv").open(newline="") as f:
        for row in csv.DictReader(f):
            for key in [
                "seed",
                "srcIntervalMs",
                "ttl",
                "links",
                "sent",
                "delivered",
                "skips",
                "txDrop",
                "rxErr",
                "relayDrops",
            ]:
                row[key] = int(row.get(key, 0) or 0)
            for key in [
                "sourceKbps",
                "offeredKbps",
                "pdr",
                "appThroughputKbps",
                "controllerThroughputKbps",
                "owd",
                "owdMedianPkt",
                "owdP95",
                "owdP99",
                "owdMax",
                "avgHops",
            ]:
                row[key] = float(row.get(key, 0.0) or 0.0)
            rows.append(row)
    return rows


def run_many(seeds, jobs):
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run(["./ns3", "build", "scratch/my-ble-test"], cwd=ROOT, check=True)
    tasks = [(cfg, seed) for seed in seeds for cfg in CONFIGS]
    rows = []
    if jobs <= 1:
        for i, (cfg, seed) in enumerate(tasks, 1):
            rows.append(run_one(cfg, seed))
            print(f"completed {i}/{len(tasks)}", flush=True)
    else:
        with ThreadPoolExecutor(max_workers=jobs) as executor:
            future_to_task = {executor.submit(run_one, cfg, seed): (cfg, seed) for cfg, seed in tasks}
            for i, future in enumerate(as_completed(future_to_task), 1):
                cfg, seed = future_to_task[future]
                rows.append(future.result())
                print(f"completed {i}/{len(tasks)}: seed {seed} {cfg['label']}", flush=True)
    order = {cfg["slug"]: idx for idx, cfg in enumerate(CONFIGS)}
    rows.sort(key=lambda r: (r["seed"], order[r["slug"]]))
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--seeds", default="1-5", help="RngRun seeds, e.g. '1-5' or '1,3,7'")
    parser.add_argument("--jobs", type=int, default=1, help="parallel simulation processes")
    parser.add_argument("--plot-only", action="store_true", help="reuse existing flood_baseline.csv")
    args = parser.parse_args()

    seeds = parse_seeds(args.seeds)
    if args.plot_only:
        rows = read_detail_csv()
    else:
        rows = run_many(seeds, args.jobs)
        write_detail_csv(rows)
    write_aggregate_csv(rows)
    write_summary(rows, seeds)
    plot(rows)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
