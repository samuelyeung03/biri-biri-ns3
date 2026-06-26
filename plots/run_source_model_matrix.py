#!/usr/bin/env python3
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import csv
import math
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

import run_fair_baselines as base


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "plots" / "source_model_matrix_nsdi_20260623"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
SOURCE_STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - DATA_START_S - SOURCE_STOP_MARGIN_S
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241


FAMILIES = [
    {
        "family": "biri-biri",
        "familyLabel": "Biri-Biri 25ms highway",
        "routing": 1,
        "connInterval": 200,
        "postRouteCi": 20,
        "txWindowMs": 5.0,
        "fastIso": True,
        "ciPolicy": "static",
        "biri": True,
    },
    {
        "family": "static-aodv",
        "familyLabel": "Static AODV 30ms",
        "routing": 1,
        "connInterval": 24,
        "postRouteCi": 0,
        "txWindowMs": 3.0,
        "fastIso": False,
        "ciPolicy": "static",
        "biri": False,
    },
    {
        "family": "random-ci",
        "familyLabel": "MTG-style random CI 30-200ms",
        "routing": 1,
        "connInterval": 80,
        "postRouteCi": 0,
        "txWindowMs": 3.0,
        "fastIso": False,
        "ciPolicy": "random",
        "ciMin": 24,
        "ciMax": 160,
        "biri": False,
    },
]


SOURCE_MODELS = [
    {
        "sourceMode": "drain",
        "sourceLabel": "drain-matched",
        "saturate": True,
        "srcIntervalMs": "",
        "offeredKbps": math.nan,
    },
    {
        "sourceMode": "fixed3ms",
        "sourceLabel": "open-loop 3ms",
        "saturate": False,
        "srcIntervalMs": 3,
        "offeredKbps": PAYLOAD_BYTES * 8.0 / 3.0,
    },
    {
        "sourceMode": "fixed4ms",
        "sourceLabel": "open-loop 4ms",
        "saturate": False,
        "srcIntervalMs": 4,
        "offeredKbps": PAYLOAD_BYTES * 8.0 / 4.0,
    },
    {
        "sourceMode": "fixed5ms",
        "sourceLabel": "open-loop 5ms",
        "saturate": False,
        "srcIntervalMs": 5,
        "offeredKbps": PAYLOAD_BYTES * 8.0 / 5.0,
    },
]


def build_configs():
    configs = []
    for family in FAMILIES:
        for source in SOURCE_MODELS:
            cfg = {**family, **source}
            cfg["slug"] = f"{family['family'].replace('-', '_')}_{source['sourceMode']}"
            cfg["label"] = f"{family['familyLabel']}, {source['sourceLabel']}"
            configs.append(cfg)
    return configs


CONFIGS = build_configs()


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
        f"--sourceStopMargin={SOURCE_STOP_MARGIN_S}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--txWindowMs={cfg['txWindowMs']}",
        f"--RngRun={seed}",
        "--anim=false",
        f"--saturate={base.bool_arg(cfg['saturate'])}",
        f"--biri-biri={base.bool_arg(cfg['biri'])}",
        f"--postRouteCi={cfg['postRouteCi']}",
        f"--fastIso={base.bool_arg(cfg['fastIso'])}",
        f"--ciPolicy={cfg['ciPolicy']}",
    ]
    if cfg.get("ciMin") is not None:
        args.append(f"--ciMin={cfg['ciMin']}")
    if cfg.get("ciMax") is not None:
        args.append(f"--ciMax={cfg['ciMax']}")
    if not cfg["saturate"]:
        args.append(f"--srcIntervalMs={cfg['srcIntervalMs']}")
    return args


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
    row = base.parse_output(proc.stdout)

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
        "familyLabel",
        "sourceMode",
        "sourceLabel",
        "routing",
        "connInterval",
        "postRouteCi",
        "txWindowMs",
        "saturate",
        "fastIso",
        "ciPolicy",
        "srcIntervalMs",
        "offeredKbps",
    ):
        row[key] = cfg[key]
    row["ciMin"] = cfg.get("ciMin", "")
    row["ciMax"] = cfg.get("ciMax", "")
    row["sourceStopMargin"] = SOURCE_STOP_MARGIN_S
    row["seed"] = seed
    row["generatedKbps"] = row["sent"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["appThroughputKbps"] = row["delivered"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["controllerThroughputKbps"] = row["delivered"] * CONTROLLER_PDU_BYTES * 8 / ACTIVE_S / 1000
    sent = row["sent"]
    delivered = row["delivered"]
    for deadline in (100, 150, 300):
        count = row[f"owdLe{deadline}"]
        row[f"owdLe{deadline}GenPct"] = (100.0 * count / sent) if sent else 0.0
        row[f"owdLe{deadline}DelivPct"] = (100.0 * count / delivered) if delivered else 0.0
    return row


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


def stdev_or_zero(values):
    return statistics.stdev(values) if len(values) > 1 else 0.0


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
        "familyLabel": rows[0]["familyLabel"],
        "sourceMode": rows[0]["sourceMode"],
        "sourceLabel": rows[0]["sourceLabel"],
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
        "sourceStopMargin": rows[0]["sourceStopMargin"],
        "offeredKbps": rows[0]["offeredKbps"],
        "generatedKbpsMean": statistics.mean(vals("generatedKbps")),
        "generatedKbpsStdev": stdev_or_zero(vals("generatedKbps")),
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
        "owdLe300GenPctMin": min(vals("owdLe300GenPct")),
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
    "familyLabel",
    "sourceMode",
    "sourceLabel",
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
    "sourceStopMargin",
    "offeredKbps",
    "links",
    "hopCount",
    "sent",
    "delivered",
    "pdr",
    "generatedKbps",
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
    "familyLabel",
    "sourceMode",
    "sourceLabel",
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
    "sourceStopMargin",
    "offeredKbps",
    "generatedKbpsMean",
    "generatedKbpsStdev",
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
    "owdLe300GenPctMin",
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
    by_key = {(r["family"], r["sourceMode"]): r for r in agg}
    families = [
        f["family"] for f in FAMILIES
        if any(key[0] == f["family"] for key in by_key)
    ]
    source_modes = [
        s["sourceMode"] for s in SOURCE_MODELS
        if any(key[1] == s["sourceMode"] for key in by_key)
    ]
    source_labels = {
        s["sourceMode"]: s["sourceLabel"]
        for s in SOURCE_MODELS
    }
    x = list(range(len(source_modes)))
    width = 0.24

    fig, axes = plt.subplots(3, 1, figsize=(8.8, 8.2), sharex=True)
    colors = {
        "biri-biri": "#4c78a8",
        "static-aodv": "#59a14f",
        "random-ci": "#f28e2b",
    }
    offsets = {
        "biri-biri": -width,
        "static-aodv": 0.0,
        "random-ci": width,
    }

    for family in families:
        rows = [by_key.get((family, mode)) for mode in source_modes]
        positions = [i + offsets[family] for i in x]
        axes[0].bar(positions, [0.0 if r is None else r["appThroughputMean"] for r in rows],
                    width=width,
                    color=colors[family], label=family)
        axes[1].bar(positions, [0.0 if r is None else r["owdLe150GenPctMean"] for r in rows],
                    width=width,
                    color=colors[family])
        axes[2].bar(
            positions,
            [0.0 if r is None or math.isnan(r["owdP99Mean"]) else r["owdP99Mean"] for r in rows],
            width=width,
            color=colors[family],
        )

    axes[0].set_ylabel("Goodput (kbps)")
    axes[0].axhline(300, color="#d62728", linestyle="--", linewidth=1, label="300 kbps")
    axes[0].legend(loc="upper left", ncol=2, frameon=False, fontsize=8)
    axes[1].set_ylabel("Generated <=150ms (%)")
    axes[1].set_ylim(0, 105)
    axes[2].set_ylabel("p99 OWD (ms)")
    axes[2].axhline(150, color="#d62728", linestyle="--", linewidth=1)
    axes[2].set_xticks(x)
    axes[2].set_xticklabels([source_labels[mode] for mode in source_modes], rotation=15, ha="right")

    fig.tight_layout()
    fig.savefig(OUT / "source_model_summary.pdf")
    fig.savefig(OUT / "source_model_summary.png", dpi=200)


def write_readme(agg, seeds):
    lines = [
        "# Source-Model Fairness Matrix",
        "",
        "Purpose: test whether the Biri-Biri advantage comes only from the ACK/NESN-gated drain-matched source model. The matrix crosses three scheduler families with the same source models: drain-matched, open-loop 3 ms, open-loop 4 ms, and open-loop 5 ms.",
        "",
        "Configuration: 50 stationary nodes, AODV application routing, 2M PHY, 200 B payload, noLoss, maxPeers=6, area=100 m, linkRange=50 m, simTime=60 s, dataStart=3 s, sourceStopMargin=2 s. The active injection window is therefore 55 s for both drain-matched and fixed open-loop source models.",
        "",
        "Flood is intentionally excluded. In the simulator, drain-matched `--saturate=true` is implemented for routed AODV/AOMDV traffic, not connected-ACL flooding; crossing flood with source model would require a behavior change rather than an audit.",
        "",
        "The MTG-style randomized-CI family is a proxy that randomizes initial BLE connection intervals over 30-200 ms. It is not a full Mind-the-Gap reimplementation.",
        "",
        f"Seeds: {','.join(str(s) for s in seeds)}",
        "",
        "| Family | Source | Seeds | Delivery seeds | Generated kbps | PDR mean/min | <=150 ms generated mean/min | <=300 ms generated mean/min | App kbps mean+/-sd | p99 OWD mean | max OWD mean/max | CIG expired |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for r in agg:
        p99 = "nan" if math.isnan(r["owdP99Mean"]) else f"{r['owdP99Mean']:.1f}"
        max_mean = "nan" if math.isnan(r["owdMaxMean"]) else f"{r['owdMaxMean']:.1f}"
        max_max = "nan" if math.isnan(r["owdMaxMax"]) else f"{r['owdMaxMax']:.1f}"
        lines.append(
            f"| {r['familyLabel']} | {r['sourceLabel']} | {r['n']} | {r['deliverySeeds']} | "
            f"{r['generatedKbpsMean']:.1f} | "
            f"{r['pdrMean']:.1f}/{r['pdrMin']:.1f}% | "
            f"{r['owdLe150GenPctMean']:.1f}/{r['owdLe150GenPctMin']:.1f}% | "
            f"{r['owdLe300GenPctMean']:.1f}/{r['owdLe300GenPctMin']:.1f}% | "
            f"{r['appThroughputMean']:.1f}+/-{r['appThroughputStdev']:.1f} | "
            f"{p99} | {max_mean}/{max_max} | {r['expiredMean']:.1f} |"
        )
    lines.extend([
        "",
        "Detailed per-seed rows are in `source_model_matrix.csv`; aggregates are in `source_model_summary.csv`; logs are stored as `seed_XX_<config>.log`.",
    ])
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def read_detail_csv():
    rows = []
    text_fields = {
        "slug", "label", "family", "familyLabel", "sourceMode", "sourceLabel",
        "ciPolicy", "route", "ciMin", "ciMax", "srcIntervalMs",
    }
    int_fields = {
        "seed", "routing", "connInterval", "postRouteCi", "links", "hopCount",
        "sent", "delivered", "owdLe100", "owdLe150", "owdLe300", "skips",
        "txDrop", "rxErr", "relayDrops", "busy", "expired",
    }
    bool_fields = {"saturate", "fastIso"}
    with (OUT / "source_model_matrix.csv").open(newline="") as f:
        for row in csv.DictReader(f):
            converted = {}
            for k, v in row.items():
                if k in text_fields:
                    converted[k] = v
                elif k in bool_fields:
                    converted[k] = v == "True"
                elif v == "":
                    converted[k] = ""
                elif v == "nan":
                    converted[k] = math.nan
                elif k in int_fields:
                    converted[k] = int(float(v))
                else:
                    converted[k] = float(v)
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
    order = {cfg["slug"]: idx for idx, cfg in enumerate(CONFIGS)}
    rows.sort(key=lambda r: (order[r["slug"]], r["seed"]))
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
    parser.add_argument("--plot-only", action="store_true", help="reuse existing source_model_matrix.csv")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir
    seeds = base.parse_seeds(args.seeds)
    config_slugs = {s.strip() for s in args.configs.split(",") if s.strip()}
    unknown = config_slugs - {cfg["slug"] for cfg in CONFIGS}
    if unknown:
        raise SystemExit(f"unknown config slug(s): {', '.join(sorted(unknown))}")

    if args.plot_only:
        rows = read_detail_csv()
    else:
        rows = run_many(seeds, args.jobs, config_slugs)
        write_csv(OUT / "source_model_matrix.csv", rows, DETAIL_KEYS)

    agg = aggregate_rows(rows)
    write_csv(OUT / "source_model_summary.csv", agg, AGG_KEYS)
    plot_summary(agg)
    write_readme(agg, sorted({r["seed"] for r in rows}))
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
