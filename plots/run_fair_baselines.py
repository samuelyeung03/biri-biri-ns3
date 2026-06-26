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
OUT = ROOT / "plots" / "fair_baselines_nsdi_20260623"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - STOP_MARGIN_S - DATA_START_S
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241


CONFIGS = [
    {
        "slug": "biri_biri_25ms",
        "label": "Biri-Biri scheduled highway",
        "family": "biri-biri",
        "routing": 1,
        "connInterval": 200,
        "postRouteCi": 20,
        "txWindowMs": 5.0,
        "saturate": True,
        "fastIso": True,
        "ciPolicy": "static",
    },
    {
        "slug": "static_aodv_30ms",
        "label": "Tuned static AODV, CI=30ms",
        "family": "static-aodv",
        "routing": 1,
        "connInterval": 24,
        "postRouteCi": 0,
        "txWindowMs": 3.0,
        "saturate": True,
        "fastIso": False,
        "ciPolicy": "static",
    },
    {
        "slug": "static_aodv_50ms",
        "label": "Tuned static AODV, CI=50ms",
        "family": "static-aodv",
        "routing": 1,
        "connInterval": 40,
        "postRouteCi": 0,
        "txWindowMs": 5.0,
        "saturate": True,
        "fastIso": False,
        "ciPolicy": "static",
    },
    {
        "slug": "static_aodv_100ms",
        "label": "Tuned static AODV, CI=100ms",
        "family": "static-aodv",
        "routing": 1,
        "connInterval": 80,
        "postRouteCi": 0,
        "txWindowMs": 10.0,
        "saturate": True,
        "fastIso": False,
        "ciPolicy": "static",
    },
    {
        "slug": "static_aodv_200ms",
        "label": "Tuned static AODV, CI=200ms",
        "family": "static-aodv",
        "routing": 1,
        "connInterval": 160,
        "postRouteCi": 0,
        "txWindowMs": 20.0,
        "saturate": True,
        "fastIso": False,
        "ciPolicy": "static",
    },
    {
        "slug": "mtg_style_30_200ms",
        "label": "MTG-style randomized CI, 30-200ms",
        "family": "random-ci",
        "routing": 1,
        "connInterval": 80,
        "postRouteCi": 0,
        "txWindowMs": 3.0,
        "saturate": True,
        "fastIso": False,
        "ciPolicy": "random",
        "ciMin": 24,
        "ciMax": 160,
    },
    {
        "slug": "mtg_style_50_200ms",
        "label": "MTG-style randomized CI, 50-200ms",
        "family": "random-ci",
        "routing": 1,
        "connInterval": 80,
        "postRouteCi": 0,
        "txWindowMs": 5.0,
        "saturate": True,
        "fastIso": False,
        "ciPolicy": "random",
        "ciMin": 40,
        "ciMax": 160,
    },
    {
        "slug": "flood_3ms",
        "label": "Connected-ACL flood, 3ms source",
        "family": "flood",
        "routing": 0,
        "connInterval": 200,
        "postRouteCi": 0,
        "txWindowMs": 5.0,
        "saturate": False,
        "fastIso": False,
        "ciPolicy": "static",
        "srcIntervalMs": 3,
    },
    {
        "slug": "flood_5ms",
        "label": "Connected-ACL flood, 5ms source",
        "family": "flood",
        "routing": 0,
        "connInterval": 200,
        "postRouteCi": 0,
        "txWindowMs": 5.0,
        "saturate": False,
        "fastIso": False,
        "ciPolicy": "static",
        "srcIntervalMs": 5,
    },
    {
        "slug": "flood_10ms",
        "label": "Connected-ACL flood, 10ms source",
        "family": "flood",
        "routing": 0,
        "connInterval": 200,
        "postRouteCi": 0,
        "txWindowMs": 5.0,
        "saturate": False,
        "fastIso": False,
        "ciPolicy": "static",
        "srcIntervalMs": 10,
    },
]


PATTERNS = {
    "links": re.compile(r"BLE links created total=(\d+)"),
    "route": re.compile(r"Route chain from src=.*"),
    "sent": re.compile(r"Pkts sent\s+:\s+(\d+)"),
    "delivered": re.compile(r"Pkts delivered:\s+(\d+)"),
    "pdr": re.compile(r"PDR\s+:\s+([0-9.]+)%"),
    "owd": re.compile(r"Avg OWD\s+:\s+([0-9.]+) ms"),
    "owdTail": re.compile(
        r"OWD tail\s+:\s+median=([0-9.]+) ms p95=([0-9.]+) ms "
        r"p99=([0-9.]+) ms max=([0-9.]+) ms"
    ),
    "owdDeadlines": re.compile(
        r"OWD deadlines\s+:\s+le100=(\d+) le150=(\d+) le300=(\d+)"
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


def bool_arg(value):
    return "true" if value else "false"


def ns3_args(cfg, seed):
    args = [
        "scratch/my-ble-test",
        f"--routing={cfg['routing']}",
        "--phyMode=2M",
        "--nNodes=50",
        "--noLoss=true",
        f"--connInterval={cfg['connInterval']}",
        "--maxPeers=6",
        f"--packetSize={PAYLOAD_BYTES}",
        f"--simTime={int(SIM_TIME_S)}",
        f"--dataStartTime={DATA_START_S}",
        f"--sourceStopMargin={STOP_MARGIN_S}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--txWindowMs={cfg['txWindowMs']}",
        f"--RngRun={seed}",
        "--anim=false",
        f"--saturate={bool_arg(cfg['saturate'])}",
        f"--biri-biri={bool_arg(cfg['family'] == 'biri-biri')}",
        f"--postRouteCi={cfg['postRouteCi']}",
        f"--fastIso={bool_arg(cfg['fastIso'])}",
        f"--ciPolicy={cfg['ciPolicy']}",
    ]
    if cfg["family"] == "flood":
        args.extend(["--ttl=10", "--dstRelay=false"])
    if cfg.get("ciMin") is not None:
        args.append(f"--ciMin={cfg['ciMin']}")
    if cfg.get("ciMax") is not None:
        args.append(f"--ciMax={cfg['ciMax']}")
    if not cfg["saturate"]:
        args.append(f"--srcIntervalMs={cfg['srcIntervalMs']}")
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
        if name == "route":
            row["route"] = m.group(0)
            row["hopCount"] = parse_hop_count(row["route"])
        elif name == "owdTail":
            row["owdMedianPkt"] = float(m.group(1))
            row["owdP95"] = float(m.group(2))
            row["owdP99"] = float(m.group(3))
            row["owdMax"] = float(m.group(4))
        elif name == "owdDeadlines":
            row["owdLe100"] = int(m.group(1))
            row["owdLe150"] = int(m.group(2))
            row["owdLe300"] = int(m.group(3))
        elif name in {"links", "sent", "delivered", "skips", "txDrop", "rxErr", "relayDrops", "busy", "expired"}:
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
        required.update({
            "owd", "owdMedianPkt", "owdP95", "owdP99", "owdMax",
            "owdLe100", "owdLe150", "owdLe300",
        })
    missing = sorted(required - set(row))
    if missing:
        raise RuntimeError(f"failed to parse {log_path}: missing {', '.join(missing)}")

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
        row[key] = cfg[key]
    row["ciMin"] = cfg.get("ciMin", "")
    row["ciMax"] = cfg.get("ciMax", "")
    row["srcIntervalMs"] = cfg.get("srcIntervalMs", "")
    row["seed"] = seed
    row["appThroughputKbps"] = row["delivered"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["controllerThroughputKbps"] = row["delivered"] * CONTROLLER_PDU_BYTES * 8 / ACTIVE_S / 1000
    sent = row["sent"]
    delivered = row["delivered"]
    for deadline in (100, 150, 300):
        count = row[f"owdLe{deadline}"]
        row[f"owdLe{deadline}GenPct"] = (100.0 * count / sent) if sent else 0.0
        row[f"owdLe{deadline}DelivPct"] = (100.0 * count / delivered) if delivered else 0.0
    return row


def stdev_or_zero(values):
    return statistics.stdev(values) if len(values) > 1 else 0.0


def finite(rows, key):
    vals = []
    for row in rows:
        value = row[key]
        if not math.isnan(float(value)):
            vals.append(value)
    return vals


def mean_or_nan(values):
    return statistics.mean(values) if values else math.nan


def max_or_nan(values):
    return max(values) if values else math.nan


def summarize_group(rows):
    def vals(key):
        return [r[key] for r in rows]

    owd = finite(rows, "owd")
    owd_p99 = finite(rows, "owdP99")
    owd_max = finite(rows, "owdMax")
    hops = [r["hopCount"] for r in rows if r.get("hopCount", 0) > 0]
    return {
        "slug": rows[0]["slug"],
        "label": rows[0]["label"],
        "family": rows[0]["family"],
        "n": len(rows),
        "deliverySeeds": len(owd),
        "routing": rows[0]["routing"],
        "connInterval": rows[0]["connInterval"],
        "postRouteCi": rows[0]["postRouteCi"],
        "txWindowMs": rows[0]["txWindowMs"],
        "saturate": rows[0]["saturate"],
        "fastIso": rows[0]["fastIso"],
        "ciPolicy": rows[0]["ciPolicy"],
        "ciMin": rows[0]["ciMin"],
        "ciMax": rows[0]["ciMax"],
        "srcIntervalMs": rows[0]["srcIntervalMs"],
        "linksMean": statistics.mean(vals("links")),
        "hopMean": mean_or_nan(hops),
        "hopMin": min(hops) if hops else math.nan,
        "hopMax": max(hops) if hops else math.nan,
        "pdrMean": statistics.mean(vals("pdr")),
        "pdrMin": min(vals("pdr")),
        "appThroughputMean": statistics.mean(vals("appThroughputKbps")),
        "appThroughputStdev": stdev_or_zero(vals("appThroughputKbps")),
        "owdMean": mean_or_nan(owd),
        "owdP99Mean": mean_or_nan(owd_p99),
        "owdMaxMean": mean_or_nan(owd_max),
        "owdMaxMax": max_or_nan(owd_max),
        "owdLe100GenPctMean": statistics.mean(vals("owdLe100GenPct")),
        "owdLe150GenPctMean": statistics.mean(vals("owdLe150GenPct")),
        "owdLe150GenPctMin": min(vals("owdLe150GenPct")),
        "owdLe300GenPctMean": statistics.mean(vals("owdLe300GenPct")),
        "owdLe150DelivPctMean": statistics.mean(vals("owdLe150DelivPct")),
        "skipsMean": statistics.mean(vals("skips")),
        "txDropMean": statistics.mean(vals("txDrop")),
        "rxErrMean": statistics.mean(vals("rxErr")),
        "relayDropsMean": statistics.mean(vals("relayDrops")),
        "busyMean": statistics.mean(vals("busy")),
        "expiredMean": statistics.mean(vals("expired")),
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
    "family",
    "routing",
    "connInterval",
    "postRouteCi",
    "txWindowMs",
    "saturate",
    "fastIso",
    "ciPolicy",
    "ciMin",
    "ciMax",
    "srcIntervalMs",
    "links",
    "hopCount",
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
    "owdLe100",
    "owdLe150",
    "owdLe300",
    "owdLe100GenPct",
    "owdLe150GenPct",
    "owdLe300GenPct",
    "owdLe100DelivPct",
    "owdLe150DelivPct",
    "owdLe300DelivPct",
    "skips",
    "txDrop",
    "rxErr",
    "relayDrops",
    "busy",
    "expired",
    "route",
]

AGG_KEYS = [
    "slug",
    "label",
    "family",
    "n",
    "deliverySeeds",
    "routing",
    "connInterval",
    "postRouteCi",
    "txWindowMs",
    "saturate",
    "fastIso",
    "ciPolicy",
    "ciMin",
    "ciMax",
    "srcIntervalMs",
    "linksMean",
    "hopMean",
    "hopMin",
    "hopMax",
    "pdrMean",
    "pdrMin",
    "appThroughputMean",
    "appThroughputStdev",
    "owdMean",
    "owdP99Mean",
    "owdMaxMean",
    "owdMaxMax",
    "owdLe100GenPctMean",
    "owdLe150GenPctMean",
    "owdLe150GenPctMin",
    "owdLe300GenPctMean",
    "owdLe150DelivPctMean",
    "skipsMean",
    "txDropMean",
    "rxErrMean",
    "relayDropsMean",
    "busyMean",
    "expiredMean",
]


def write_csv(path, rows, keys):
    with path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def plot_summary(agg):
    labels = [r["slug"].replace("_", "\n") for r in agg]
    x = list(range(len(agg)))

    fig, axes = plt.subplots(3, 1, figsize=(9.5, 8), sharex=True)
    axes[0].bar(x, [r["appThroughputMean"] for r in agg], color="#4c78a8")
    axes[0].set_ylabel("Goodput (kbps)")
    axes[0].axhline(300, color="#d62728", linestyle="--", linewidth=1, label="300 kbps")
    axes[0].legend(loc="upper right", frameon=False)

    axes[1].bar(x, [r["pdrMean"] for r in agg], color="#59a14f")
    axes[1].set_ylabel("PDR (%)")
    axes[1].set_ylim(0, 105)

    axes[2].bar(x, [0 if math.isnan(r["owdP99Mean"]) else r["owdP99Mean"] for r in agg],
                color="#f28e2b")
    axes[2].set_ylabel("p99 OWD (ms)")
    axes[2].axhline(150, color="#d62728", linestyle="--", linewidth=1, label="150 ms")
    axes[2].legend(loc="upper right", frameon=False)
    axes[2].set_xticks(x)
    axes[2].set_xticklabels(labels, rotation=35, ha="right", fontsize=8)

    fig.tight_layout()
    fig.savefig(OUT / "fair_baselines_summary.pdf")
    fig.savefig(OUT / "fair_baselines_summary.png", dpi=200)


def write_readme(agg, seeds):
    lines = [
        "# Fair Baseline Matrix",
        "",
        "Configuration: 50 nodes, AODV or connected-ACL flood, 2M PHY, 200 B payload, noLoss, maxPeers=6, global CI/background policies as listed, simTime=60 s, active send window=55 s.",
        "",
        "This is a controlled scheduler/queueing comparison inside the same simulator, not a full Bluetooth Mesh Profile or full Mind-the-Gap reimplementation. OWD aggregates exclude zero-delivery seeds, so PDR mean/min and delivery-seed counts should be read alongside delay.",
        "",
        "The randomized-CI rows are MTG-style per-link randomized connection-interval baselines. They are not a full Mind-the-Gap reimplementation; they test whether randomized background link intervals alone close the scheduler/queueing gap without route-scoped retuning or relay ordering.",
        "",
        f"Seeds: {','.join(str(s) for s in seeds)}",
        "",
        "| Config | Family | Seeds | Delivery seeds | PDR mean/min | <=150 ms generated mean/min | App kbps mean+/-sd | p99 OWD mean | CIG expired | Notes |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for r in agg:
        p99 = "nan" if math.isnan(r["owdP99Mean"]) else f"{r['owdP99Mean']:.1f} ms"
        note_parts = [f"CI={r['connInterval'] * 1.25:.1f}ms", f"txWin={r['txWindowMs']}ms"]
        if r["postRouteCi"]:
            note_parts.append(f"pathCI={r['postRouteCi'] * 1.25:.1f}ms")
        if r["saturate"]:
            note_parts.append("drainSrc=on")
        if r.get("fastIso"):
            note_parts.append("fastIso=on")
            note_parts.append("bpWatermark=auto(8)")
            note_parts.append("path-bg slowdown=coprime")
        if r["ciPolicy"] == "random":
            note_parts.append(f"randomCI={float(r['ciMin']) * 1.25:.1f}-{float(r['ciMax']) * 1.25:.1f}ms")
        if r["srcIntervalMs"] != "":
            note_parts.append(f"src={r['srcIntervalMs']}ms")
        lines.append(
            f"| {r['label']} | {r['family']} | {r['n']} | {r['deliverySeeds']} | "
            f"{r['pdrMean']:.1f}/{r['pdrMin']:.1f}% | "
            f"{r['owdLe150GenPctMean']:.1f}/{r['owdLe150GenPctMin']:.1f}% | "
            f"{r['appThroughputMean']:.1f}+/-{r['appThroughputStdev']:.1f} | "
            f"{p99} | {r['expiredMean']:.1f} | {'; '.join(note_parts)} |"
        )
    lines.extend([
        "",
        "Detailed per-seed rows are in `fair_baselines.csv`; aggregates are in `fair_baselines_summary.csv`; logs are stored as `seed_XX_<config>.log`.",
    ])
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def read_detail_csv():
    rows = []
    with (OUT / "fair_baselines.csv").open(newline="") as f:
        for row in csv.DictReader(f):
            converted = {}
            for k, v in row.items():
                if k in {"slug", "label", "family", "ciPolicy", "route", "ciMin", "ciMax", "srcIntervalMs"}:
                    converted[k] = v
                elif k in {"saturate", "fastIso"}:
                    converted[k] = v == "True"
                elif v == "":
                    converted[k] = ""
                elif v == "nan":
                    converted[k] = math.nan
                elif k in {"seed", "routing", "connInterval", "postRouteCi", "links", "hopCount", "sent", "delivered", "owdLe100", "owdLe150", "owdLe300", "skips", "txDrop", "rxErr", "relayDrops", "busy", "expired"}:
                    converted[k] = int(float(v))
                else:
                    converted[k] = float(v)
            for deadline in (100, 150, 300):
                converted.setdefault(f"owdLe{deadline}", 0)
                converted.setdefault(f"owdLe{deadline}GenPct", 0.0)
                converted.setdefault(f"owdLe{deadline}DelivPct", 0.0)
            rows.append(converted)
    return rows


def run_many(seeds, jobs, config_slugs):
    cfgs = [cfg for cfg in CONFIGS if not config_slugs or cfg["slug"] in config_slugs]
    tasks = [(cfg, seed) for cfg in cfgs for seed in seeds]
    OUT.mkdir(parents=True, exist_ok=True)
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
                print(f"completed {i}/{len(tasks)}: seed {seed} {cfg['slug']}", flush=True)
    rows.sort(key=lambda r: (r["slug"], r["seed"]))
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
    parser.add_argument(
        "--configs",
        default="",
        help="comma-separated config slugs to run; empty runs the full matrix",
    )
    parser.add_argument("--plot-only", action="store_true", help="reuse existing fair_baselines.csv")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir
    seeds = parse_seeds(args.seeds)
    config_slugs = {s.strip() for s in args.configs.split(",") if s.strip()}
    unknown = config_slugs - {cfg["slug"] for cfg in CONFIGS}
    if unknown:
        raise SystemExit(f"unknown config slug(s): {', '.join(sorted(unknown))}")

    if args.plot_only:
        rows = read_detail_csv()
    else:
        rows = run_many(seeds, args.jobs, config_slugs)
        write_csv(OUT / "fair_baselines.csv", rows, DETAIL_KEYS)

    agg = aggregate_rows(rows)
    write_csv(OUT / "fair_baselines_summary.csv", agg, AGG_KEYS)
    plot_summary(agg)
    write_readme(agg, sorted({r["seed"] for r in rows}))
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
