#!/usr/bin/env python3
import argparse
import csv
from concurrent.futures import ThreadPoolExecutor, as_completed
import math
import re
import statistics
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "plots" / "phy_loss_sensitivity"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - STOP_MARGIN_S - DATA_START_S
PAYLOAD_BYTES = 200

BASE_ARGS = [
    "scratch/my-ble-test",
    "--routing=1",
    "--biri-biri=true",
    "--postRouteCi=20",
    "--fastIso=true",
    "--saturate=true",
    "--txWindowMs=5.0",
    "--nNodes=50",
    "--connInterval=200",
    "--maxPeers=6",
    f"--packetSize={PAYLOAD_BYTES}",
    f"--simTime={int(SIM_TIME_S)}",
    f"--dataStartTime={DATA_START_S}",
    f"--sourceStopMargin={STOP_MARGIN_S}",
    "--area=100",
    "--linkRange=50",
    "--relayMove=false",
    "--anim=false",
    "--phyMode=2M",
]

MODES = {
    "ideal": ["--noLoss=true"],
    "ideal_no_bg_retime": ["--noLoss=true", "--cis-bg-mult=0"],
    "phy_error": [],
    "phy_error_no_bg_retime": ["--cis-bg-mult=0"],
}

MODE_DESCRIPTIONS = {
    "ideal": "uses `--noLoss=true` to disable the BLE PHY error model.",
    "ideal_no_bg_retime": "uses `--noLoss=true --cis-bg-mult=0` to disable PHY errors and skip background-link retiming.",
    "phy_error": "leaves the BLE PHY error model enabled.",
    "phy_error_no_bg_retime": "uses `--cis-bg-mult=0` to leave PHY errors enabled while skipping background-link retiming.",
}

PATTERNS = {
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
    "txWinSkip": re.compile(r"BLE txWinSkip\s+:\s+(\d+)"),
    "txDrop": re.compile(r"BLE txDrop\s+:\s+(\d+)"),
    "rxErr": re.compile(r"BLE rxErr\s+:\s+(\d+)"),
    "relayDrops": re.compile(r"App relay-drops:\s+(\d+)"),
    "busy": re.compile(r"CIG busy-miss\s+:\s+(\d+) events"),
    "expired": re.compile(r"CIG expired\s+:\s+(\d+) events"),
    "cigHops": re.compile(r"CIG active\s+:\s+(\d+) hops"),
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


def parse_hop_count(route):
    if not route or "[no-route]" in route:
        return 0
    try:
        chain = route.split(":", 1)[1].split("[", 1)[0]
        nodes = [n.strip() for n in chain.split("->") if n.strip()]
        return max(0, len(nodes) - 1)
    except IndexError:
        return 0


def parse_output(text):
    row = {}
    for name, pattern in PATTERNS.items():
        match = pattern.search(text)
        if not match:
            continue
        if name == "route":
            row["route"] = match.group(0)
            row["hopCount"] = parse_hop_count(row["route"])
        elif name == "owdTail":
            row["owdMedianPkt"] = float(match.group(1))
            row["owdP95"] = float(match.group(2))
            row["owdP99"] = float(match.group(3))
            row["owdMax"] = float(match.group(4))
        elif name == "owdDeadlines":
            row["owdLe100"] = int(match.group(1))
            row["owdLe150"] = int(match.group(2))
            row["owdLe300"] = int(match.group(3))
        elif name == "pdr":
            row[name] = float(match.group(1))
        else:
            row[name] = int(match.group(1)) if name != "owd" else float(match.group(1))
    return row


def run_one(mode, seed, timeout_s):
    args = BASE_ARGS + MODES[mode] + [f"--RngRun={seed}"]
    cmd = ["./ns3", "run", " ".join(args)]
    print(f"running mode={mode} seed={seed}", flush=True)
    try:
        proc = subprocess.run(
            cmd,
            cwd=ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout_s,
            check=False,
        )
        text = proc.stdout
        status = "ok" if proc.returncode == 0 else f"exit_{proc.returncode}"
    except subprocess.TimeoutExpired as exc:
        text = exc.stdout or ""
        status = "timeout"

    log_path = OUT / f"{mode}_seed_{seed:02d}.log"
    log_path.write_text(text)

    row = {
        "mode": mode,
        "seed": seed,
        "status": status,
        "log": str(log_path.relative_to(ROOT)),
    }
    row.update(parse_output(text))
    row.setdefault("sent", 0)
    row.setdefault("delivered", 0)
    row.setdefault("pdr", 0.0)
    row.setdefault("rxErr", 0)
    row.setdefault("txDrop", 0)
    row.setdefault("relayDrops", 0)
    row.setdefault("busy", 0)
    row.setdefault("expired", 0)
    row.setdefault("txWinSkip", 0)
    row.setdefault("cigHops", 0)
    row.setdefault("hopCount", 0)
    for key in ("owdLe100", "owdLe150", "owdLe300"):
        row.setdefault(key, 0)
    row["routeOk"] = 1 if row.get("hopCount", 0) > 0 else 0
    row["generatedKbps"] = row["sent"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["appThroughputKbps"] = row["delivered"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    sent = row["sent"]
    delivered = row["delivered"]
    for deadline in (100, 150, 300):
        count = row[f"owdLe{deadline}"]
        row[f"owdLe{deadline}GenPct"] = (100.0 * count / sent) if sent else 0.0
        row[f"owdLe{deadline}DelivPct"] = (100.0 * count / delivered) if delivered else 0.0
    for key in ("owd", "owdMedianPkt", "owdP95", "owdP99", "owdMax"):
        row.setdefault(key, math.nan)
    return row


def mean(values):
    values = [v for v in values if not math.isnan(v)]
    return statistics.mean(values) if values else math.nan


def stdev(values):
    values = [v for v in values if not math.isnan(v)]
    return statistics.stdev(values) if len(values) > 1 else 0.0


def write_detail(rows):
    keys = [
        "mode",
        "seed",
        "status",
        "routeOk",
        "hopCount",
        "sent",
        "delivered",
        "pdr",
        "generatedKbps",
        "appThroughputKbps",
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
        "rxErr",
        "txDrop",
        "relayDrops",
        "txWinSkip",
        "busy",
        "expired",
        "cigHops",
        "log",
        "route",
    ]
    with (OUT / "phy_loss_sensitivity.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in rows:
            writer.writerow({k: row.get(k, "") for k in keys})


def write_summary(rows):
    modes = sorted({r["mode"] for r in rows})
    summary_rows = []
    for mode in modes:
        group = [r for r in rows if r["mode"] == mode]
        delivered_group = [r for r in group if r["delivered"] > 0]
        summary_rows.append({
            "mode": mode,
            "n": len(group),
            "okRuns": sum(1 for r in group if r["status"] == "ok"),
            "routeOk": sum(r["routeOk"] for r in group),
            "deliveryOk": len(delivered_group),
            "pdrMean": mean([r["pdr"] for r in group]),
            "pdrMin": min(r["pdr"] for r in group),
            "generatedKbpsMean": mean([r["generatedKbps"] for r in group]),
            "appKbpsMean": mean([r["appThroughputKbps"] for r in group]),
            "appKbpsStdev": stdev([r["appThroughputKbps"] for r in group]),
            "owdMean": mean([r["owd"] for r in delivered_group]),
            "owdP99Mean": mean([r["owdP99"] for r in delivered_group]),
            "owdMaxObserved": max([r["owdMax"] for r in delivered_group], default=math.nan),
            "owdLe150GenPctMean": mean([r["owdLe150GenPct"] for r in group]),
            "owdLe150GenPctMin": min(r["owdLe150GenPct"] for r in group),
            "owdLe300GenPctMean": mean([r["owdLe300GenPct"] for r in group]),
            "owdLe300GenPctMin": min(r["owdLe300GenPct"] for r in group),
            "owdLe150DelivPctMean": mean([r["owdLe150DelivPct"] for r in delivered_group]),
            "rxErrMean": mean([r["rxErr"] for r in group]),
            "rxErrMax": max(r["rxErr"] for r in group),
        })

    keys = [
        "mode",
        "n",
        "okRuns",
        "routeOk",
        "deliveryOk",
        "pdrMean",
        "pdrMin",
        "generatedKbpsMean",
        "appKbpsMean",
        "appKbpsStdev",
        "owdMean",
        "owdP99Mean",
        "owdMaxObserved",
        "owdLe150GenPctMean",
        "owdLe150GenPctMin",
        "owdLe300GenPctMean",
        "owdLe300GenPctMin",
        "owdLe150DelivPctMean",
        "rxErrMean",
        "rxErrMax",
    ]
    with (OUT / "phy_loss_sensitivity_summary.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in summary_rows:
            writer.writerow(row)

    lines = [
        "# PHY Error Model Sensitivity",
        "",
        "Configuration: 50 nodes, AODV, 2M PHY, 200 B payload, maxPeers=6, global CI=250 ms, path CI=25 ms, fast ISO, ACK/NESN-gated drain-matched source.",
        "Modes: " + "; ".join(
            f"`{mode}` {MODE_DESCRIPTIONS.get(mode, '')}".strip()
            for mode in modes
        ),
        "",
        "| Mode | Runs | Route OK | Delivery OK | PDR mean/min | <=150 ms generated mean/min | <=300 ms generated mean/min | App kbps mean±sd | Mean p99 OWD | rxErr mean/max |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in summary_rows:
        lines.append(
            f"| {row['mode']} | {row['n']} | {row['routeOk']} | {row['deliveryOk']} | "
            f"{row['pdrMean']:.1f}/{row['pdrMin']:.1f}% | "
            f"{row['owdLe150GenPctMean']:.1f}/{row['owdLe150GenPctMin']:.1f}% | "
            f"{row['owdLe300GenPctMean']:.1f}/{row['owdLe300GenPctMin']:.1f}% | "
            f"{row['appKbpsMean']:.1f}±{row['appKbpsStdev']:.1f} | "
            f"{row['owdP99Mean']:.1f} | {row['rxErrMean']:.1f}/{row['rxErrMax']} |"
        )
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def run_many(modes, seeds, jobs, timeout_s):
    tasks = [(mode, seed) for mode in modes for seed in seeds]
    rows = []
    if jobs <= 1:
        for i, (mode, seed) in enumerate(tasks, 1):
            rows.append(run_one(mode, seed, timeout_s))
            print(f"completed {i}/{len(tasks)}", flush=True)
    else:
        with ThreadPoolExecutor(max_workers=jobs) as executor:
            future_to_task = {
                executor.submit(run_one, mode, seed, timeout_s): (mode, seed)
                for mode, seed in tasks
            }
            for i, future in enumerate(as_completed(future_to_task), 1):
                mode, seed = future_to_task[future]
                rows.append(future.result())
                print(f"completed {i}/{len(tasks)}: mode={mode} seed={seed}", flush=True)
    return rows


def main():
    global OUT
    parser = argparse.ArgumentParser()
    parser.add_argument("--seeds", default="1-5", help="RngRun seeds, e.g. 1-5 or 1,3,5")
    parser.add_argument("--modes", default="ideal,phy_error", help="Comma-separated modes: ideal,phy_error")
    parser.add_argument("--out-dir", default=str(OUT.relative_to(ROOT)), help="Output directory, relative to the ns-3 root unless absolute")
    parser.add_argument("--timeout", type=int, default=180, help="Timeout per run in seconds")
    parser.add_argument("--jobs", type=int, default=1, help="parallel simulation processes")
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    OUT = out_dir if out_dir.is_absolute() else ROOT / out_dir

    OUT.mkdir(parents=True, exist_ok=True)
    seeds = parse_seeds(args.seeds)
    modes = [m.strip() for m in args.modes.split(",") if m.strip()]
    for mode in modes:
        if mode not in MODES:
            raise SystemExit(f"unknown mode {mode}; valid modes: {', '.join(MODES)}")

    rows = run_many(modes, seeds, args.jobs, args.timeout)
    rows.sort(key=lambda r: (r["mode"], r["seed"]))
    write_detail(rows)
    write_summary(rows)
    print(f"wrote {OUT / 'phy_loss_sensitivity.csv'}")
    print(f"wrote {OUT / 'phy_loss_sensitivity_summary.csv'}")
    print(f"wrote {OUT / 'README.md'}")


if __name__ == "__main__":
    main()
