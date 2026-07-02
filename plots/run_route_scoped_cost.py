#!/usr/bin/env python3
"""R4 route-scoped cost experiment.

This experiment asks whether Biri-Biri can give an active RTC route high-duty
service without converting the rest of the BLE mesh into high-duty service.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import csv
import math
import re
import statistics
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUT = ROOT / "plots" / "route_scoped_cost_r4_20260629"

DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
PAYLOAD_BYTES = 200
BACKGROUND_PAYLOAD_BYTES = 20
BACKGROUND_INTERVAL_MS = 1000
PATH_CI_UNITS = 20
PATH_CI_MS = PATH_CI_UNITS * 1.25
BACKGROUND_CI_UNITS = 200
TX_WINDOW_MS = 3.0
N_NODES = 50


CONFIGS = [
    {
        "slug": "no_retuning",
        "label": "No retuning",
        "policy": "All links stay at the 250 ms background CI.",
        "connInterval": BACKGROUND_CI_UNITS,
        "r4BgFlow": True,
        "flags": [
            "--biri-biri=false",
            "--postRouteCi=0",
            "--fastIso=false",
            "--saturate=true",
        ],
    },
    {
        "slug": "global_low_ci",
        "label": "Global low-CI",
        "policy": "All mesh links run at the 25 ms high-duty CI.",
        "connInterval": PATH_CI_UNITS,
        "r4BgFlow": True,
        "flags": [
            "--biri-biri=true",
            f"--postRouteCi={PATH_CI_UNITS}",
            "--fastIso=true",
            "--cis-bg-mult=0",
            "--saturate=true",
        ],
    },
    {
        "slug": "route_scoped",
        "label": "Biri-Biri route-scoped",
        "policy": "Only active-route links get the 25 ms path service.",
        "connInterval": BACKGROUND_CI_UNITS,
        "r4BgFlow": True,
        "flags": [
            "--biri-biri=true",
            f"--postRouteCi={PATH_CI_UNITS}",
            "--fastIso=true",
            "--saturate=true",
        ],
    },
    {
        "slug": "route_scoped_no_bg",
        "label": "Route-scoped, no background",
        "policy": "Route-scoped path service without the off-path background flow.",
        "connInterval": BACKGROUND_CI_UNITS,
        "r4BgFlow": False,
        "flags": [
            "--biri-biri=true",
            f"--postRouteCi={PATH_CI_UNITS}",
            "--fastIso=true",
            "--saturate=true",
        ],
    },
]


PATTERNS = {
    "route": re.compile(r"Route chain from src=.*"),
    "active": re.compile(
        r"R4 active-flow: sent=(\d+) delivered=(\d+) pdr=([0-9.]+)% "
        r"owdAvg=([0-9.]+)ms owdP99=([0-9.]+)ms "
        r"le150GenPct=([0-9.]+)% avgHops=([0-9.]+)"
    ),
    "background": re.compile(
        r"R4 background-flow: enabled=(\d+) selected=(\d+) src=(\d+) dst=(\d+) "
        r"sent=(\d+) delivered=(\d+) pdr=([0-9.]+)% "
        r"owdAvg=([0-9.]+)ms owdP99=([0-9.]+)ms "
        r"le150GenPct=([0-9.]+)% avgHops=([0-9.]+)"
    ),
    "background_select": re.compile(
        r"R4 background\s+: enabled=(\d+) selected=(\d+)"
        r"(?: src=(\d+) dst=(\d+) shortestHops=(\d+))?"
    ),
    "locality": re.compile(
        r"R4 locality\s+: thresholdCiUnits=(\d+) totalLinks=(\d+) "
        r"highDutyLinks=(\d+) activePathLinks=(\d+) highDutyPathLinks=(\d+) "
        r"highDutyNodes=(\d+) pathNodes=(\d+) offPathHighDutyNodes=(\d+) "
        r"retunedLinkFrac=([0-9.]+) highDutyNodeFrac=([0-9.]+) "
        r"pathMeanMacEvents=([0-9.]+) offPathMeanMacEvents=([0-9.]+) "
        r"pathMaxMacEvents=(\d+) offPathMaxMacEvents=(\d+)"
    ),
    "cis_hops": re.compile(r"CIS path hops\s+:\s+(\d+)"),
    "cis_bg": re.compile(r"CIS bg-slowed\s+:\s+(\d+) links\s+CI=(\d+)slots"),
}


DETAIL_KEYS = [
    "seed",
    "slug",
    "label",
    "policy",
    "connIntervalMs",
    "pathCiMs",
    "txWindowMs",
    "backgroundEnabled",
    "backgroundSelected",
    "backgroundSrc",
    "backgroundDst",
    "backgroundShortestHops",
    "routeHopCount",
    "activeSent",
    "activeDelivered",
    "activePdr",
    "activeGoodputKbps",
    "activeOwdAvgMs",
    "activeOwdP99Ms",
    "activeLe150Pct",
    "activeAvgHops",
    "backgroundSent",
    "backgroundDelivered",
    "backgroundPdr",
    "backgroundGoodputKbps",
    "backgroundOwdAvgMs",
    "backgroundOwdP99Ms",
    "backgroundLe150Pct",
    "backgroundAvgHops",
    "thresholdCiUnits",
    "totalLinks",
    "highDutyLinks",
    "activePathLinks",
    "highDutyPathLinks",
    "highDutyNodes",
    "pathNodes",
    "offPathHighDutyNodes",
    "retunedLinkFrac",
    "highDutyNodeFrac",
    "pathMeanMacEvents",
    "offPathMeanMacEvents",
    "pathMaxMacEvents",
    "offPathMaxMacEvents",
    "pathToOffPathMeanEventRatio",
    "cisPathHops",
    "cisBgSlowedLinks",
    "cisBgCiSlots",
    "route",
    "command",
]


AGG_KEYS = [
    "slug",
    "label",
    "policy",
    "n",
    "connIntervalMs",
    "pathCiMs",
    "txWindowMs",
    "backgroundEnabled",
    "activeGoodputMean",
    "activeGoodputStdev",
    "activePdrMean",
    "activePdrMin",
    "activeOwdP99Mean",
    "activeOwdP99Max",
    "activeLe150Mean",
    "backgroundPdrMean",
    "backgroundPdrMin",
    "backgroundOwdP99Mean",
    "retunedLinkFracMean",
    "retunedLinkFracMax",
    "highDutyNodeFracMean",
    "highDutyNodeFracMax",
    "highDutyLinksMean",
    "activePathLinksMean",
    "offPathHighDutyNodesMean",
    "pathMeanMacEventsMean",
    "offPathMeanMacEventsMean",
    "pathToOffPathMeanEventRatioMean",
    "routeHopMean",
    "routeHopMin",
    "routeHopMax",
]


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


def route_hops(route):
    if not route:
        return 0
    try:
        chain = route.split(":", 1)[1].split("[", 1)[0]
    except IndexError:
        return 0
    nodes = [node.strip() for node in chain.split("->") if node.strip()]
    return max(0, len(nodes) - 1)


def ns3_args(cfg, seed, sim_time):
    args = [
        "scratch/my-ble-test",
        "--routing=1",
        "--phyMode=2M",
        f"--nNodes={N_NODES}",
        "--noLoss=true",
        f"--connInterval={cfg['connInterval']}",
        "--maxPeers=6",
        f"--packetSize={PAYLOAD_BYTES}",
        f"--simTime={int(sim_time)}",
        f"--dataStartTime={DATA_START_S}",
        f"--sourceStopMargin={STOP_MARGIN_S}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--txWindowMs={TX_WINDOW_MS:g}",
        f"--RngRun={seed}",
        "--anim=false",
        f"--r4BgFlow={'true' if cfg['r4BgFlow'] else 'false'}",
        f"--r4BgIntervalMs={BACKGROUND_INTERVAL_MS}",
        f"--r4BgPacketSize={BACKGROUND_PAYLOAD_BYTES}",
        f"--r4HighDutyCi={PATH_CI_UNITS}",
    ]
    args.extend(cfg["flags"])
    return args


def parse_output(text, cfg, seed, sim_time, command):
    active_window_s = sim_time - DATA_START_S - STOP_MARGIN_S
    row = {
        "seed": seed,
        "slug": cfg["slug"],
        "label": cfg["label"],
        "policy": cfg["policy"],
        "connIntervalMs": cfg["connInterval"] * 1.25,
        "pathCiMs": PATH_CI_MS if f"--postRouteCi={PATH_CI_UNITS}" in cfg["flags"] else 0.0,
        "txWindowMs": TX_WINDOW_MS,
        "backgroundEnabled": 1 if cfg["r4BgFlow"] else 0,
        "backgroundSelected": 0,
        "backgroundSrc": 0,
        "backgroundDst": 0,
        "backgroundShortestHops": 0,
        "routeHopCount": 0,
        "cisPathHops": 0,
        "cisBgSlowedLinks": 0,
        "cisBgCiSlots": 0,
        "route": "",
        "command": command,
    }

    route_match = PATTERNS["route"].search(text)
    if route_match:
        row["route"] = route_match.group(0)
        row["routeHopCount"] = route_hops(row["route"])

    select_match = PATTERNS["background_select"].search(text)
    if select_match:
        row["backgroundSelected"] = int(select_match.group(2))
        if select_match.group(3) is not None:
            row["backgroundSrc"] = int(select_match.group(3))
            row["backgroundDst"] = int(select_match.group(4))
            row["backgroundShortestHops"] = int(select_match.group(5))

    active_match = PATTERNS["active"].search(text)
    if not active_match:
        raise RuntimeError("missing R4 active-flow summary")
    row.update(
        {
            "activeSent": int(active_match.group(1)),
            "activeDelivered": int(active_match.group(2)),
            "activePdr": float(active_match.group(3)),
            "activeOwdAvgMs": float(active_match.group(4)),
            "activeOwdP99Ms": float(active_match.group(5)),
            "activeLe150Pct": float(active_match.group(6)),
            "activeAvgHops": float(active_match.group(7)),
        }
    )
    row["activeGoodputKbps"] = (
        row["activeDelivered"] * PAYLOAD_BYTES * 8 / active_window_s / 1000
    )

    bg_match = PATTERNS["background"].search(text)
    if not bg_match:
        raise RuntimeError("missing R4 background-flow summary")
    row.update(
        {
            "backgroundEnabled": int(bg_match.group(1)),
            "backgroundSelected": int(bg_match.group(2)),
            "backgroundSrc": int(bg_match.group(3)),
            "backgroundDst": int(bg_match.group(4)),
            "backgroundSent": int(bg_match.group(5)),
            "backgroundDelivered": int(bg_match.group(6)),
            "backgroundPdr": float(bg_match.group(7)),
            "backgroundOwdAvgMs": float(bg_match.group(8)),
            "backgroundOwdP99Ms": float(bg_match.group(9)),
            "backgroundLe150Pct": float(bg_match.group(10)),
            "backgroundAvgHops": float(bg_match.group(11)),
        }
    )
    row["backgroundGoodputKbps"] = (
        row["backgroundDelivered"] * BACKGROUND_PAYLOAD_BYTES * 8 / active_window_s / 1000
    )

    locality_match = PATTERNS["locality"].search(text)
    if not locality_match:
        raise RuntimeError("missing R4 locality summary")
    locality_keys = [
        "thresholdCiUnits",
        "totalLinks",
        "highDutyLinks",
        "activePathLinks",
        "highDutyPathLinks",
        "highDutyNodes",
        "pathNodes",
        "offPathHighDutyNodes",
    ]
    for idx, key in enumerate(locality_keys, start=1):
        row[key] = int(locality_match.group(idx))
    row.update(
        {
            "retunedLinkFrac": float(locality_match.group(9)),
            "highDutyNodeFrac": float(locality_match.group(10)),
            "pathMeanMacEvents": float(locality_match.group(11)),
            "offPathMeanMacEvents": float(locality_match.group(12)),
            "pathMaxMacEvents": int(locality_match.group(13)),
            "offPathMaxMacEvents": int(locality_match.group(14)),
        }
    )
    row["pathToOffPathMeanEventRatio"] = (
        row["pathMeanMacEvents"] / row["offPathMeanMacEvents"]
        if row["offPathMeanMacEvents"] > 0
        else math.inf
    )

    cis_hops = PATTERNS["cis_hops"].search(text)
    if cis_hops:
        row["cisPathHops"] = int(cis_hops.group(1))

    cis_bg = PATTERNS["cis_bg"].search(text)
    if cis_bg:
        row["cisBgSlowedLinks"] = int(cis_bg.group(1))
        row["cisBgCiSlots"] = int(cis_bg.group(2))

    return row


def run_one(cfg, seed, sim_time, out_dir, timeout):
    args = ns3_args(cfg, seed, sim_time)
    command = "./ns3 run " + repr(" ".join(args))
    print(f"running seed {seed} {cfg['label']}", flush=True)
    proc = subprocess.run(
        ["./ns3", "run", " ".join(args)],
        cwd=ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=timeout,
        check=False,
    )
    log_path = out_dir / f"seed_{seed:02d}_{cfg['slug']}.log"
    log_path.write_text(proc.stdout)
    if proc.returncode != 0:
        raise RuntimeError(f"{cfg['slug']} seed {seed} failed; see {log_path}")
    return parse_output(proc.stdout, cfg, seed, sim_time, command)


def write_detail_csv(rows, out_dir):
    with (out_dir / "route_scoped_cost.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=DETAIL_KEYS)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def stdev_or_zero(values):
    return statistics.stdev(values) if len(values) > 1 else 0.0


def mean(values):
    return statistics.mean(values) if values else math.nan


def group_rows(rows):
    groups = {}
    order = {cfg["slug"]: idx for idx, cfg in enumerate(CONFIGS)}
    for row in rows:
        groups.setdefault(row["slug"], []).append(row)
    return [groups[slug] for slug in sorted(groups, key=order.get)]


def aggregate_rows(rows):
    agg = []
    for group in group_rows(rows):
        def vals(key):
            return [row[key] for row in group]

        bg_p99_values = [
            row["backgroundOwdP99Ms"] for row in group if row["backgroundEnabled"]
        ]
        agg.append(
            {
                "slug": group[0]["slug"],
                "label": group[0]["label"],
                "policy": group[0]["policy"],
                "n": len(group),
                "connIntervalMs": group[0]["connIntervalMs"],
                "pathCiMs": group[0]["pathCiMs"],
                "txWindowMs": group[0]["txWindowMs"],
                "backgroundEnabled": group[0]["backgroundEnabled"],
                "activeGoodputMean": mean(vals("activeGoodputKbps")),
                "activeGoodputStdev": stdev_or_zero(vals("activeGoodputKbps")),
                "activePdrMean": mean(vals("activePdr")),
                "activePdrMin": min(vals("activePdr")),
                "activeOwdP99Mean": mean(vals("activeOwdP99Ms")),
                "activeOwdP99Max": max(vals("activeOwdP99Ms")),
                "activeLe150Mean": mean(vals("activeLe150Pct")),
                "backgroundPdrMean": mean(vals("backgroundPdr")),
                "backgroundPdrMin": min(vals("backgroundPdr")),
                "backgroundOwdP99Mean": mean(bg_p99_values) if bg_p99_values else math.nan,
                "retunedLinkFracMean": mean(vals("retunedLinkFrac")),
                "retunedLinkFracMax": max(vals("retunedLinkFrac")),
                "highDutyNodeFracMean": mean(vals("highDutyNodeFrac")),
                "highDutyNodeFracMax": max(vals("highDutyNodeFrac")),
                "highDutyLinksMean": mean(vals("highDutyLinks")),
                "activePathLinksMean": mean(vals("activePathLinks")),
                "offPathHighDutyNodesMean": mean(vals("offPathHighDutyNodes")),
                "pathMeanMacEventsMean": mean(vals("pathMeanMacEvents")),
                "offPathMeanMacEventsMean": mean(vals("offPathMeanMacEvents")),
                "pathToOffPathMeanEventRatioMean": mean(
                    vals("pathToOffPathMeanEventRatio")
                ),
                "routeHopMean": mean(vals("routeHopCount")),
                "routeHopMin": min(vals("routeHopCount")),
                "routeHopMax": max(vals("routeHopCount")),
            }
        )
    return agg


def write_aggregate_csv(rows, out_dir):
    with (out_dir / "route_scoped_cost_summary.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=AGG_KEYS)
        writer.writeheader()
        for row in aggregate_rows(rows):
            writer.writerow(row)


def fmt_float(value, digits=1, suffix=""):
    if value is None or math.isnan(float(value)):
        return "n/a"
    return f"{value:.{digits}f}{suffix}"


def write_readme(rows, seeds, sim_time, out_dir):
    agg = aggregate_rows(rows)
    seed_text = ",".join(str(seed) for seed in seeds)
    lines = [
        "# R4 Route-Scoped Cost Experiment",
        "",
        "Goal: test whether Biri-Biri localizes the high-duty cost of an active "
        "RTC route. The experiment should support R4 only if route-scoped mode "
        "keeps high-duty links and nodes close to the active route while still "
        "delivering the active flow and not dropping sparse off-path background "
        "traffic.",
        "",
        "Design: 50-node random BLE mesh, AODV, 2M PHY, no PHY loss, 200 B "
        f"active payload, {BACKGROUND_PAYLOAD_BYTES} B background payload every "
        f"{BACKGROUND_INTERVAL_MS} ms, background CI={BACKGROUND_CI_UNITS * 1.25:.1f} ms, "
        f"path/global high-duty CI={PATH_CI_MS:.1f} ms, txWindow={TX_WINDOW_MS:.1f} ms, "
        f"simTime={int(sim_time)} s, active window={sim_time - DATA_START_S - STOP_MARGIN_S:.0f} s, "
        f"RngRun={seed_text}.",
        "",
        "The background pair is selected after the active route forms by finding "
        "a farthest connected pair in the off-active-path subgraph. Route-scoped "
        "highway setup is restricted to the active media flow; the background "
        "flow does not trigger a Biri-Biri upgrade.",
        "",
        "| Policy | Active kbps | Active PDR min | Active p99 OWD | Bg PDR min | Bg p99 OWD | Retuned links | High-duty nodes | Off-path high-duty nodes | Path/off-path event ratio | Route hops |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in agg:
        bg_pdr = "n/a" if not row["backgroundEnabled"] else fmt_float(row["backgroundPdrMin"], 1, "%")
        bg_p99 = (
            "n/a"
            if not row["backgroundEnabled"]
            else fmt_float(row["backgroundOwdP99Mean"], 1, " ms")
        )
        lines.append(
            f"| {row['label']} | "
            f"{row['activeGoodputMean']:.1f} +/- {row['activeGoodputStdev']:.1f} | "
            f"{row['activePdrMin']:.1f}% | "
            f"{row['activeOwdP99Mean']:.1f} ms | "
            f"{bg_pdr} | "
            f"{bg_p99} | "
            f"{row['retunedLinkFracMean']:.3f} | "
            f"{row['highDutyNodeFracMean']:.3f} | "
            f"{row['offPathHighDutyNodesMean']:.1f} | "
            f"{row['pathToOffPathMeanEventRatioMean']:.1f}x | "
            f"{row['routeHopMean']:.1f} ({row['routeHopMin']}..{row['routeHopMax']}) |"
        )

    route_scoped = next((row for row in agg if row["slug"] == "route_scoped"), None)
    global_low = next((row for row in agg if row["slug"] == "global_low_ci"), None)
    no_retune = next((row for row in agg if row["slug"] == "no_retuning"), None)
    lines.extend(
        [
            "",
            "Interpretation:",
        ]
    )
    if route_scoped and global_low:
        link_reduction = (
            global_low["retunedLinkFracMean"] / route_scoped["retunedLinkFracMean"]
            if route_scoped["retunedLinkFracMean"] > 0
            else math.inf
        )
        node_reduction = (
            global_low["highDutyNodeFracMean"] / route_scoped["highDutyNodeFracMean"]
            if route_scoped["highDutyNodeFracMean"] > 0
            else math.inf
        )
        lines.append(
            f"- Route-scoped mode uses {route_scoped['retunedLinkFracMean']:.3f} "
            f"of links and {route_scoped['highDutyNodeFracMean']:.3f} of nodes as "
            f"high duty, versus {global_low['retunedLinkFracMean']:.3f} and "
            f"{global_low['highDutyNodeFracMean']:.3f} for global low-CI "
            f"({link_reduction:.1f}x fewer high-duty links, {node_reduction:.1f}x "
            "fewer high-duty nodes)."
        )
        lines.append(
            f"- Route-scoped mode leaves {route_scoped['offPathHighDutyNodesMean']:.1f} "
            "off-path high-duty nodes on average; global low-CI makes every "
            f"off-path node high duty ({global_low['offPathHighDutyNodesMean']:.1f})."
        )
    if route_scoped and no_retune:
        lines.append(
            f"- The no-retuning baseline keeps cost near zero but only reaches "
            f"{no_retune['activePdrMean']:.1f}% active PDR and "
            f"{no_retune['activeGoodputMean']:.1f} kbps, so it does not satisfy "
            "the active RTC service requirement."
        )
    if route_scoped:
        lines.append(
            f"- Route-scoped mode delivers {route_scoped['activeGoodputMean']:.1f} kbps "
            f"with {route_scoped['activePdrMin']:.1f}% minimum active PDR while "
            f"background PDR remains {route_scoped['backgroundPdrMin']:.1f}%."
        )
    lines.extend(
        [
            "",
            "Files:",
            "- `route_scoped_cost.csv`: per-seed parsed results.",
            "- `route_scoped_cost_summary.csv`: aggregate results.",
            "- `seed_*_*.log`: raw simulator logs for audit.",
        ]
    )
    (out_dir / "README.md").write_text("\n".join(lines) + "\n")


def maybe_write_plot(rows, out_dir):
    try:
        import matplotlib

        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except Exception as exc:
        (out_dir / "plot_skipped.txt").write_text(f"matplotlib unavailable: {exc}\n")
        return

    agg = aggregate_rows(rows)
    labels = [row["label"] for row in agg]
    x = list(range(len(agg)))

    fig, axes = plt.subplots(1, 3, figsize=(13.5, 3.8))
    axes[0].bar(x, [row["retunedLinkFracMean"] for row in agg], label="links")
    axes[0].bar(
        x,
        [row["highDutyNodeFracMean"] for row in agg],
        alpha=0.65,
        label="nodes",
    )
    axes[0].set_ylabel("High-duty fraction")
    axes[0].set_ylim(0, 1.05)
    axes[0].legend(frameon=False)

    axes[1].bar(x, [row["activeGoodputMean"] for row in agg])
    axes[1].set_ylabel("Active goodput (kbps)")

    axes[2].bar(x, [row["pathToOffPathMeanEventRatioMean"] for row in agg])
    axes[2].set_ylabel("Path/off-path event ratio")

    for ax in axes:
        ax.set_xticks(x)
        ax.set_xticklabels(labels, rotation=25, ha="right")
        ax.grid(axis="y", alpha=0.25)

    fig.tight_layout()
    fig.savefig(out_dir / "route_scoped_cost.png", dpi=220)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seeds", default="1-5", help="seed list/range, e.g. 1-5")
    parser.add_argument("--jobs", type=int, default=2, help="parallel ns-3 runs")
    parser.add_argument("--sim-time", type=float, default=60.0, help="seconds")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT, help="output directory")
    parser.add_argument("--timeout", type=int, default=240, help="per-run timeout seconds")
    args = parser.parse_args()

    seeds = parse_seeds(args.seeds)
    out_dir = args.out
    out_dir.mkdir(parents=True, exist_ok=True)

    rows = []
    failures = []
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = []
        for cfg in CONFIGS:
            for seed in seeds:
                futures.append(
                    pool.submit(run_one, cfg, seed, args.sim_time, out_dir, args.timeout)
                )
        for future in as_completed(futures):
            try:
                rows.append(future.result())
            except Exception as exc:
                failures.append(str(exc))
                print(f"ERROR: {exc}", flush=True)

    rows.sort(key=lambda row: (({c["slug"]: i for i, c in enumerate(CONFIGS)})[row["slug"]], row["seed"]))
    if failures:
        (out_dir / "failures.txt").write_text("\n".join(failures) + "\n")
        raise SystemExit(1)

    write_detail_csv(rows, out_dir)
    write_aggregate_csv(rows, out_dir)
    write_readme(rows, seeds, args.sim_time, out_dir)
    maybe_write_plot(rows, out_dir)
    print(f"wrote {out_dir}")


if __name__ == "__main__":
    main()
