#!/usr/bin/env python3
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import csv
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
OUT = ROOT / "plots" / "path_ci_tradeoff_multiseed_10seed"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - STOP_MARGIN_S - DATA_START_S
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241

CONFIGS = [
    {"label": "7.5 ms", "postRouteCi": 6, "txWindowMs": 3.0},
    {"label": "15 ms", "postRouteCi": 12, "txWindowMs": 5.0},
    {"label": "22.5 ms", "postRouteCi": 18, "txWindowMs": 7.5},
    {"label": "25 ms", "postRouteCi": 20, "txWindowMs": 5.0},
    {"label": "27.5 ms", "postRouteCi": 22, "txWindowMs": 5.0},
    {"label": "30 ms", "postRouteCi": 24, "txWindowMs": 10.0},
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
    return [
        "scratch/my-ble-test",
        "--routing=1",
        "--biri-biri=true",
        f"--postRouteCi={cfg['postRouteCi']}",
        "--fastIso=true",
        "--saturate=true",
        f"--txWindowMs={cfg['txWindowMs']}",
        "--nNodes=50",
        "--noLoss=true",
        "--connInterval=200",
        "--maxPeers=6",
        f"--packetSize={PAYLOAD_BYTES}",
        f"--simTime={int(SIM_TIME_S)}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--RngRun={seed}",
        "--anim=false",
    ]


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
    log_path = OUT / f"seed_{seed:02d}_ci_{cfg['postRouteCi']:02d}.log"
    log_path.write_text(proc.stdout)
    row = parse_output(proc.stdout)
    required = {"sent", "delivered", "pdr", "owd", "bpWatermark", "eventWindowUs", "busy"}
    required.update({"owdMedianPkt", "owdP95", "owdP99", "owdMax", "relayDrops"})
    missing = sorted(required - set(row))
    if missing:
        raise RuntimeError(f"failed to parse {log_path}: missing {', '.join(missing)}")
    row.update(cfg)
    row["seed"] = seed
    row["pathCiMs"] = cfg["postRouteCi"] * 1.25
    row["appThroughputKbps"] = row["delivered"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["controllerThroughputKbps"] = row["delivered"] * CONTROLLER_PDU_BYTES * 8 / ACTIVE_S / 1000
    return row


def write_detail_csv(rows):
    keys = [
        "seed",
        "label",
        "postRouteCi",
        "pathCiMs",
        "txWindowMs",
        "eventWindowUs",
        "bpWatermark",
        "autoWatermark",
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
        "route",
    ]
    with (OUT / "path_ci_tradeoff.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def stdev_or_zero(values):
    return statistics.stdev(values) if len(values) > 1 else 0.0


def summarize_group(rows):
    tput = [r["appThroughputKbps"] for r in rows]
    owd = [r["owd"] for r in rows]
    owd_median = [r["owdMedianPkt"] for r in rows]
    owd_p95 = [r["owdP95"] for r in rows]
    owd_p99 = [r["owdP99"] for r in rows]
    owd_max = [r["owdMax"] for r in rows]
    pdr = [r["pdr"] for r in rows]
    delivered = [r["delivered"] for r in rows]
    busy = [r["busy"] for r in rows]
    expired = [r.get("expired", 0) for r in rows]
    tx_drop = [r.get("txDrop", 0) for r in rows]
    relay_drops = [r.get("relayDrops", 0) for r in rows]
    hops = [r.get("hopCount", 0) for r in rows]
    return {
        "label": rows[0]["label"],
        "postRouteCi": rows[0]["postRouteCi"],
        "pathCiMs": rows[0]["pathCiMs"],
        "txWindowMs": rows[0]["txWindowMs"],
        "eventWindowUs": rows[0]["eventWindowUs"],
        "bpWatermark": rows[0]["bpWatermark"],
        "n": len(rows),
        "hopMean": statistics.mean(hops),
        "hopMin": min(hops),
        "hopMax": max(hops),
        "deliveredMean": statistics.mean(delivered),
        "pdrMean": statistics.mean(pdr),
        "pdrMin": min(pdr),
        "appThroughputMean": statistics.mean(tput),
        "appThroughputStdev": stdev_or_zero(tput),
        "owdMean": statistics.mean(owd),
        "owdMedian": statistics.median(owd),
        "owdStdev": stdev_or_zero(owd),
        "owdMin": min(owd),
        "owdMax": max(owd),
        "owdMedianPktMean": statistics.mean(owd_median),
        "owdP95Mean": statistics.mean(owd_p95),
        "owdP99Mean": statistics.mean(owd_p99),
        "owdMaxPktMean": statistics.mean(owd_max),
        "owdMaxPktMax": max(owd_max),
        "txDropMean": statistics.mean(tx_drop),
        "relayDropsMean": statistics.mean(relay_drops),
        "busyMean": statistics.mean(busy),
        "expiredMean": statistics.mean(expired),
    }


def aggregate_rows(rows):
    groups = {}
    for row in rows:
        groups.setdefault(row["postRouteCi"], []).append(row)
    return [summarize_group(groups[k]) for k in sorted(groups)]


def write_aggregate_csv(rows):
    keys = [
        "label",
        "postRouteCi",
        "pathCiMs",
        "txWindowMs",
        "eventWindowUs",
        "bpWatermark",
        "n",
        "hopMean",
        "hopMin",
        "hopMax",
        "deliveredMean",
        "pdrMean",
        "pdrMin",
        "appThroughputMean",
        "appThroughputStdev",
        "owdMean",
        "owdMedian",
        "owdStdev",
        "owdMin",
        "owdMax",
        "owdMedianPktMean",
        "owdP95Mean",
        "owdP99Mean",
        "owdMaxPktMean",
        "owdMaxPktMax",
        "txDropMean",
        "relayDropsMean",
        "busyMean",
        "expiredMean",
    ]
    with (OUT / "path_ci_tradeoff_aggregate.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in aggregate_rows(rows):
            writer.writerow(row)


def write_delay_tail_csv(rows):
    keys = [
        "label",
        "pathCiMs",
        "n",
        "pdrMin",
        "owdMean",
        "owdMedianPktMean",
        "owdP95Mean",
        "owdP99Mean",
        "owdMaxPktMean",
        "owdMaxPktMax",
    ]
    with (OUT / "path_ci_delay_tail.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in aggregate_rows(rows):
            writer.writerow({key: row[key] for key in keys})


def write_summary(rows, seeds):
    agg = aggregate_rows(rows)
    stable = [r for r in agg if r["pdrMin"] >= 99.9]
    best_stable = max(stable, key=lambda r: r["appThroughputMean"]) if stable else None

    lines = [
        "# Joint Path-CI Operating-Point Sweep, Multi-Seed",
        "",
        "Configuration: 50 nodes, AODV, Biri-Biri scheduled-ACL pipeline, 2M PHY, "
        "200 B payload, noLoss, maxPeers=6, global CI=250 ms, "
        f"RngRun={','.join(str(s) for s in seeds)}, "
        f"simTime={int(SIM_TIME_S)} s, active send window={ACTIVE_S:.0f} s. "
        "This is a joint operating-point sweep: txWindowMs and the "
        "drain watermark are recorded for each path CI.",
        "",
        "| Path CI | Seeds | Hops | txWindowMs | Watermark | PDR mean/min | App kbps mean±sd | OWD mean±sd | Per-seed mean OWD min..max | CIG busy | CIG expired |",
        "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in agg:
        lines.append(
            f"| {row['pathCiMs']:.1f} ms | {row['n']} | "
            f"{row['hopMean']:.1f} ({row['hopMin']}..{row['hopMax']}) | "
            f"{row['txWindowMs']:.1f} | {row['bpWatermark']} | "
            f"{row['pdrMean']:.1f}% / {row['pdrMin']:.1f}% | "
            f"{row['appThroughputMean']:.1f}±{row['appThroughputStdev']:.1f} | "
            f"{row['owdMean']:.1f}±{row['owdStdev']:.1f} ms | "
            f"{row['owdMin']:.1f}..{row['owdMax']:.1f} ms | "
            f"{row['busyMean']:.0f} | {row['expiredMean']:.1f} |"
        )
    lines.extend(
        [
            "",
            "## Delay Tail",
            "",
            "| Path CI | PDR min | Mean OWD | Median OWD | p95 OWD | p99 OWD | Max OWD |",
            "|---:|---:|---:|---:|---:|---:|---:|",
        ]
    )
    for row in agg:
        lines.append(
            f"| {row['pathCiMs']:.1f} ms | {row['pdrMin']:.1f}% | "
            f"{row['owdMean']:.1f} ms | {row['owdMedianPktMean']:.1f} ms | "
            f"{row['owdP95Mean']:.1f} ms | {row['owdP99Mean']:.1f} ms | "
            f"{row['owdMaxPktMax']:.1f} ms |"
        )
    if best_stable:
        lines.extend(
            [
                "",
                "Best stable operating point by mean throughput: "
                f"path CI {best_stable['pathCiMs']:.1f} ms, "
                f"{best_stable['appThroughputMean']:.1f}±{best_stable['appThroughputStdev']:.1f} kbps, "
                f"{best_stable['owdMean']:.1f}±{best_stable['owdStdev']:.1f} ms OWD, "
                f"p99 {best_stable['owdP99Mean']:.1f} ms, "
                f"minimum PDR {best_stable['pdrMin']:.1f}%.",
            ]
        )
    lines.extend(
        [
            "",
            "Detailed per-seed rows are in `path_ci_tradeoff.csv`; aggregates are in "
            "`path_ci_tradeoff_aggregate.csv`; delay-tail aggregates are in "
            "`path_ci_delay_tail.csv`.",
        ]
    )
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def plot(rows):
    agg = aggregate_rows(rows)
    x = [r["pathCiMs"] for r in agg]
    tput = [r["appThroughputMean"] for r in agg]
    tput_err = [r["appThroughputStdev"] for r in agg]
    owd = [r["owdMean"] for r in agg]
    owd_err = [r["owdStdev"] for r in agg]
    pdr_min = [r["pdrMin"] for r in agg]

    fig, (ax1, ax2) = plt.subplots(
        2,
        1,
        figsize=(6.8, 4.1),
        sharex=True,
        constrained_layout=True,
        gridspec_kw={"height_ratios": [1.1, 1.0], "hspace": 0.08},
    )
    stable_color = "#1f77b4"
    overload_color = "#c44e52"
    colors = [stable_color if v >= 99.9 else overload_color for v in pdr_min]

    ax1.errorbar(x, tput, yerr=tput_err, color=stable_color, linewidth=1.8, capsize=3, zorder=2)
    ax1.scatter(x, tput, c=colors, s=45, edgecolor="black", linewidth=0.5, zorder=3)
    ax1.axhline(300, color="#55a868", linestyle="--", linewidth=1.0, label="video target")
    ax1.set_ylabel("App goodput (kbps)")
    ax1.set_ylim(0, max(tput) * 1.2)
    ax1.grid(axis="y", alpha=0.25)

    ax2.errorbar(x, owd, yerr=owd_err, color="#ff7f0e", marker="s", markersize=4, linewidth=1.5, capsize=3, label="OWD")
    ax2.axhline(150, color="#888888", linestyle=":", linewidth=1.0, label="150 ms")
    ax2.set_yscale("log")
    ax2.set_xlabel("Path connection interval (ms)")
    ax2.set_ylabel("Avg one-way delay (ms)")
    ax2.set_ylim(40, max(owd) * 1.35)
    ax2.grid(axis="y", which="both", alpha=0.25)

    for row in agg:
        if row["pdrMin"] < 99.9:
            xytext = (-18, 10)
            if row["pathCiMs"] >= 30.0:
                xytext = (-60, -16)
            ax1.annotate(
                f"min {row['pdrMin']:.0f}% PDR",
                (row["pathCiMs"], row["appThroughputMean"]),
                textcoords="offset points",
                xytext=xytext,
                fontsize=8,
                color=overload_color,
            )

    for ax in (ax1, ax2):
        ax.legend(loc="upper left", fontsize=8, frameon=False)
    fig.savefig(OUT / "path_ci_tradeoff_multiseed.pdf")
    fig.savefig(OUT / "path_ci_tradeoff_multiseed.png", dpi=180)


def read_detail_csv():
    rows = []
    path = OUT / "path_ci_tradeoff.csv"
    with path.open(newline="") as f:
        for row in csv.DictReader(f):
            for key in [
                "seed",
                "postRouteCi",
                "eventWindowUs",
                "bpWatermark",
                "autoWatermark",
                "sent",
                "delivered",
                "skips",
                "txDrop",
                "rxErr",
                "relayDrops",
                "busy",
                "expired",
                "hopCount",
            ]:
                row[key] = int(row.get(key, 0) or 0)
            for key in [
                "pathCiMs",
                "txWindowMs",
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


def seeds_from_rows(rows):
    seeds = sorted({int(row["seed"]) for row in rows if "seed" in row})
    return seeds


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
    rows.sort(key=lambda r: (r["seed"], r["postRouteCi"]))
    return rows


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
    parser.add_argument("--plot-only", action="store_true", help="reuse existing path_ci_tradeoff.csv")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir
    seeds = parse_seeds(args.seeds)
    if args.plot_only:
        rows = read_detail_csv()
        seeds = seeds_from_rows(rows) or seeds
    else:
        rows = run_many(seeds, args.jobs)
        write_detail_csv(rows)
    write_aggregate_csv(rows)
    write_delay_tail_csv(rows)
    write_summary(rows, seeds)
    plot(rows)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
