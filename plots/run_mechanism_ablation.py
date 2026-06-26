#!/usr/bin/env python3
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import csv
import math
import re
import statistics
import subprocess
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

plt.rcParams.update({
    "pdf.fonttype": 42,
    "ps.fonttype": 42,
})


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "plots" / "mechanism_ablation"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - STOP_MARGIN_S - DATA_START_S
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241
PATH_CI_UNITS = 20
PATH_CI_MS = PATH_CI_UNITS * 1.25
SRC_INTERVAL_MS = 3
TX_WINDOW_MS = 5.0

CONFIGS = [
    {
        "slug": "baseline",
        "label": "Background CI only",
        "mechanisms": "none",
        "flags": [
            "--biri-biri=false",
            "--postRouteCi=0",
            "--fastIso=false",
            "--saturate=false",
            f"--srcIntervalMs={SRC_INTERVAL_MS}",
        ],
    },
    {
        "slug": "highway_only",
        "label": "Highway only",
        "mechanisms": "route CI retune",
        "flags": [
            "--biri-biri=false",
            f"--postRouteCi={PATH_CI_UNITS}",
            "--fastIso=false",
            "--saturate=false",
            f"--srcIntervalMs={SRC_INTERVAL_MS}",
        ],
    },
    {
        "slug": "pipeline_only",
        "label": "Pipeline only",
        "mechanisms": "CIG relay pipeline",
        "flags": [
            "--biri-biri=true",
            "--postRouteCi=0",
            "--fastIso=false",
            "--saturate=false",
            "--cis-bg-mult=1",
            f"--srcIntervalMs={SRC_INTERVAL_MS}",
        ],
    },
    {
        "slug": "highway_pipeline_open_loop",
        "label": "Highway + pipeline",
        "mechanisms": "route CI retune + CIG relay pipeline",
        "flags": [
            "--biri-biri=true",
            f"--postRouteCi={PATH_CI_UNITS}",
            "--fastIso=true",
            "--saturate=false",
            f"--srcIntervalMs={SRC_INTERVAL_MS}",
        ],
    },
    {
        "slug": "full_biri_biri",
        "label": "Full Biri-Biri",
        "mechanisms": "route CI retune + CIG relay pipeline + drain matching",
        "flags": [
            "--biri-biri=true",
            f"--postRouteCi={PATH_CI_UNITS}",
            "--fastIso=true",
            "--saturate=true",
            f"--srcIntervalMs={SRC_INTERVAL_MS}",
        ],
    },
]

PATTERNS = {
    "bpWatermark": re.compile(r"\[config\] bpWatermark=(\d+) auto=(\d+) eventWindow_us=(\d+)"),
    "route": re.compile(r"Route chain from src=.*"),
    "sent": re.compile(r"Pkts sent\s+:\s+(\d+)"),
    "delivered": re.compile(r"Pkts delivered:\s+(\d+)"),
    "pdr": re.compile(r"PDR\s+:\s+([0-9.]+)%"),
    "owd": re.compile(r"Avg OWD\s+:\s+([0-9.]+) ms"),
    "owdTail": re.compile(
        r"OWD tail\s+:\s+median=([0-9.]+) ms p95=([0-9.]+) ms "
        r"p99=([0-9.]+) ms max=([0-9.]+) ms"
    ),
    "skips": re.compile(r"BLE txWinSkip\s+:\s+(\d+)"),
    "txDrop": re.compile(r"BLE txDrop\s+:\s+(\d+)"),
    "rxErr": re.compile(r"BLE rxErr\s+:\s+(\d+)"),
    "relayDrops": re.compile(r"App relay-drops:\s+(\d+)"),
    "busy": re.compile(r"CIG busy-miss\s+:\s+(\d+) events"),
    "expired": re.compile(r"CIG expired\s+:\s+(\d+) events"),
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
    args = [
        "scratch/my-ble-test",
        "--routing=1",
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
    ]
    args.extend(cfg["flags"])
    return args


def parse_hop_count(route):
    try:
        chain = route.split(":", 1)[1].split("[", 1)[0]
        nodes = [n.strip() for n in chain.split("->") if n.strip()]
        return max(0, len(nodes) - 1)
    except IndexError:
        return 0


def parse_output(text):
    row = {}
    for name, pattern in PATTERNS.items():
        m = pattern.search(text)
        if not m:
            continue
        if name == "bpWatermark":
            row["bpWatermark"] = int(m.group(1))
            row["autoWatermark"] = int(m.group(2))
            row["eventWindowUs"] = int(m.group(3))
        elif name == "route":
            row["route"] = m.group(0)
            row["hopCount"] = parse_hop_count(row["route"])
        elif name == "owdTail":
            row["owdMedianPkt"] = float(m.group(1))
            row["owdP95"] = float(m.group(2))
            row["owdP99"] = float(m.group(3))
            row["owdMax"] = float(m.group(4))
        elif name in {"sent", "delivered", "skips", "txDrop", "rxErr", "relayDrops", "busy", "expired"}:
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
        required.update({"owd", "owdMedianPkt", "owdP95", "owdP99", "owdMax"})
    missing = sorted(required - set(row))
    if missing:
        raise RuntimeError(f"failed to parse {log_path}: missing {', '.join(missing)}")
    if row.get("delivered", 0) == 0:
        row["owd"] = math.nan
        row["owdMedianPkt"] = math.nan
        row["owdP95"] = math.nan
        row["owdP99"] = math.nan
        row["owdMax"] = math.nan
    row["busy"] = row.get("busy", 0)
    row["expired"] = row.get("expired", 0)
    row["skips"] = row.get("skips", 0)
    row["txDrop"] = row.get("txDrop", 0)
    row["rxErr"] = row.get("rxErr", 0)
    row["bpWatermark"] = row.get("bpWatermark", 0)
    row["autoWatermark"] = row.get("autoWatermark", 0)
    row["eventWindowUs"] = row.get("eventWindowUs", 0)
    row.update({k: cfg[k] for k in ("slug", "label", "mechanisms")})
    row["seed"] = seed
    row["pathCiMs"] = PATH_CI_MS if "--postRouteCi=0" not in cfg["flags"] else 0.0
    row["sourceMode"] = "drain-matched" if "--saturate=true" in cfg["flags"] else "open-loop"
    row["srcIntervalMs"] = 0 if row["sourceMode"] == "drain-matched" else SRC_INTERVAL_MS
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
    return {
        "slug": rows[0]["slug"],
        "label": rows[0]["label"],
        "mechanisms": rows[0]["mechanisms"],
        "sourceMode": rows[0]["sourceMode"],
        "srcIntervalMs": rows[0]["srcIntervalMs"],
        "pathCiMs": rows[0]["pathCiMs"],
        "n": len(rows),
        "deliverySeeds": len(owd),
        "hopMean": statistics.mean(vals("hopCount")),
        "hopMin": min(vals("hopCount")),
        "hopMax": max(vals("hopCount")),
        "sentMean": statistics.mean(vals("sent")),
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
        "busyMean": statistics.mean(vals("busy")),
        "expiredMean": statistics.mean(vals("expired")),
        "txDropMean": statistics.mean(vals("txDrop")),
        "relayDropsMean": statistics.mean(vals("relayDrops")),
        "skipsMean": statistics.mean(vals("skips")),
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
    "mechanisms",
    "sourceMode",
    "srcIntervalMs",
    "pathCiMs",
    "sent",
    "delivered",
    "pdr",
    "appThroughputKbps",
    "controllerThroughputKbps",
    "owd",
    "owdMedianPkt",
    "owdP95",
    "owdP99",
    "owdMax",
    "skips",
    "txDrop",
    "rxErr",
    "relayDrops",
    "busy",
    "expired",
    "hopCount",
    "bpWatermark",
    "autoWatermark",
    "eventWindowUs",
    "route",
]

AGG_KEYS = [
    "slug",
    "label",
    "mechanisms",
    "sourceMode",
    "srcIntervalMs",
    "pathCiMs",
    "n",
    "deliverySeeds",
    "hopMean",
    "hopMin",
    "hopMax",
    "sentMean",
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
    "busyMean",
    "expiredMean",
    "txDropMean",
    "relayDropsMean",
    "skipsMean",
]


def write_detail_csv(rows):
    with (OUT / "mechanism_ablation.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=DETAIL_KEYS)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def write_aggregate_csv(rows):
    with (OUT / "mechanism_ablation_summary.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=AGG_KEYS)
        writer.writeheader()
        for row in aggregate_rows(rows):
            writer.writerow(row)


def write_summary(rows, seeds):
    agg = aggregate_rows(rows)
    def fmt_ms(value):
        return "n/a" if math.isnan(float(value)) else f"{value:.1f} ms"

    lines = [
        "# Mechanism Ablation",
        "",
        "Configuration: 50 nodes, AODV, 2M PHY, 200 B payload, noLoss, maxPeers=6, "
        f"global CI=250 ms, path CI={PATH_CI_MS:.1f} ms where enabled, "
        f"open-loop offered interval={SRC_INTERVAL_MS} ms, RngRun="
        f"{','.join(str(s) for s in seeds)}, simTime={int(SIM_TIME_S)} s, "
        f"active send window={ACTIVE_S:.0f} s.",
        "",
        "| Mechanism | Source | Delivery seeds | PDR mean/min | App kbps mean±sd | Mean OWD | p95 OWD | p99 OWD | Max OWD | Hops | CIG busy | TX drops | Relay drops |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in agg:
        source = row["sourceMode"]
        if row["srcIntervalMs"]:
            source += f" {row['srcIntervalMs']} ms"
        lines.append(
            f"| {row['label']} | {source} | "
            f"{row['deliverySeeds']}/{row['n']} | "
            f"{row['pdrMean']:.1f}% / {row['pdrMin']:.1f}% | "
            f"{row['appThroughputMean']:.1f}±{row['appThroughputStdev']:.1f} | "
            f"{fmt_ms(row['owdMean'])} | {fmt_ms(row['owdP95Mean'])} | "
            f"{fmt_ms(row['owdP99Mean'])} | {fmt_ms(row['owdMaxPktMax'])} | "
            f"{row['hopMean']:.1f} ({row['hopMin']}..{row['hopMax']}) | "
            f"{row['busyMean']:.0f} | {row['txDropMean']:.0f} | "
            f"{row['relayDropsMean']:.0f} |"
        )
    lines.extend(
        [
            "",
            "Detailed per-seed rows are in `mechanism_ablation.csv`; aggregates are in "
            "`mechanism_ablation_summary.csv`. `Highway + pipeline` uses the same "
            "path scheduling as full Biri-Biri but keeps an open-loop source to expose "
            "why drain matching is a separate mechanism.",
        ]
    )
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def plot(rows):
    agg = aggregate_rows(rows)
    x = range(len(agg))
    labels = [r["label"] for r in agg]
    tput = [r["appThroughputMean"] for r in agg]
    tput_err = [r["appThroughputStdev"] for r in agg]
    p99 = [r["owdP99Mean"] for r in agg]
    pdr_min = [r["pdrMin"] for r in agg]

    fig, (ax1, ax2) = plt.subplots(
        2,
        1,
        figsize=(7.2, 4.6),
        sharex=True,
        constrained_layout=True,
        gridspec_kw={"height_ratios": [1.1, 1.0]},
    )
    colors = ["#7f7f7f", "#4c78a8", "#59a14f", "#f28e2b", "#e15759"]
    ax1.bar(x, tput, yerr=tput_err, color=colors, edgecolor="black", linewidth=0.6, capsize=3)
    ax1.axhline(300, color="#55a868", linestyle="--", linewidth=1.0, label="video target")
    ax1.set_ylabel("App goodput (kbps)")
    ax1.grid(axis="y", alpha=0.25)
    ax1.legend(loc="upper left", fontsize=8, frameon=False)
    for idx, row in enumerate(agg):
        ax1.text(
            idx,
            row["appThroughputMean"] + max(tput) * 0.035,
            f"min PDR {pdr_min[idx]:.0f}%",
            ha="center",
            va="bottom",
            fontsize=7,
        )

    ax2.plot(x, p99, color="#d37295", marker="o", linewidth=1.8)
    ax2.axhline(150, color="#888888", linestyle=":", linewidth=1.0, label="150 ms")
    ax2.set_yscale("log")
    ax2.set_ylabel("p99 OWD (ms)")
    ax2.grid(axis="y", which="both", alpha=0.25)
    ax2.legend(loc="upper left", fontsize=8, frameon=False)
    ax2.set_xticks(list(x))
    ax2.set_xticklabels(labels, rotation=18, ha="right")

    fig.savefig(OUT / "mechanism_ablation.pdf")
    fig.savefig(OUT / "mechanism_ablation.png", dpi=180)


def read_detail_csv():
    rows = []
    with (OUT / "mechanism_ablation.csv").open(newline="") as f:
        for row in csv.DictReader(f):
            for key in [
                "seed",
                "srcIntervalMs",
                "sent",
                "delivered",
                "skips",
                "txDrop",
                "rxErr",
                "relayDrops",
                "busy",
                "expired",
                "hopCount",
                "bpWatermark",
                "autoWatermark",
                "eventWindowUs",
            ]:
                row[key] = int(row.get(key, 0) or 0)
            for key in [
                "pathCiMs",
                "pdr",
                "appThroughputKbps",
                "controllerThroughputKbps",
                "owd",
                "owdMedianPkt",
                "owdP95",
                "owdP99",
                "owdMax",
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
    global OUT
    parser = argparse.ArgumentParser()
    parser.add_argument("--seeds", default="1-5", help="RngRun seeds, e.g. '1-5' or '1,3,7'")
    parser.add_argument("--jobs", type=int, default=1, help="parallel simulation processes")
    parser.add_argument(
        "--out-dir",
        default=str(OUT.relative_to(ROOT)),
        help="output directory, relative to the ns-3 root unless absolute",
    )
    parser.add_argument("--plot-only", action="store_true", help="reuse existing mechanism_ablation.csv")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir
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
