#!/usr/bin/env python3
"""Fixed-control sensitivity around the reported 25 ms operating point.

The main path-CI artifact is intentionally a joint operating-point sweep: each
CI uses its selected transmit window and drain watermark. This companion run
keeps the 25 ms controls fixed for neighboring CIs to check whether the 25 ms
result is only an artifact of per-CI txWindow/watermark tuning.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import subprocess

import run_path_ci_multiseed as base


OUT = base.ROOT / "plots" / "path_ci_tradeoff_fixed_tx5_wm8"
TX_WINDOW_MS = 5.0
BP_WATERMARK = 8

CONFIGS = [
    {"label": "22.5 ms", "postRouteCi": 18, "txWindowMs": TX_WINDOW_MS, "bpWatermark": BP_WATERMARK},
    {"label": "25 ms", "postRouteCi": 20, "txWindowMs": TX_WINDOW_MS, "bpWatermark": BP_WATERMARK},
    {"label": "27.5 ms", "postRouteCi": 22, "txWindowMs": TX_WINDOW_MS, "bpWatermark": BP_WATERMARK},
    {"label": "30 ms", "postRouteCi": 24, "txWindowMs": TX_WINDOW_MS, "bpWatermark": BP_WATERMARK},
]


def ns3_args(cfg, seed):
    return [
        "scratch/my-ble-test",
        "--routing=1",
        "--biri-biri=true",
        f"--postRouteCi={cfg['postRouteCi']}",
        "--fastIso=true",
        "--saturate=true",
        f"--txWindowMs={cfg['txWindowMs']}",
        f"--bpWatermark={cfg['bpWatermark']}",
        "--nNodes=50",
        "--noLoss=true",
        "--connInterval=200",
        "--maxPeers=6",
        f"--packetSize={base.PAYLOAD_BYTES}",
        f"--simTime={int(base.SIM_TIME_S)}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--RngRun={seed}",
        "--anim=false",
    ]


def run_one(cfg, seed):
    cmd = ["./ns3", "run", " ".join(ns3_args(cfg, seed))]
    print(f"running seed {seed} {cfg['label']} fixed tx={TX_WINDOW_MS} wm={BP_WATERMARK}", flush=True)
    proc = subprocess.run(
        cmd,
        cwd=base.ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=True,
    )
    log_path = OUT / f"seed_{seed:02d}_ci_{cfg['postRouteCi']:02d}_tx5_wm8.log"
    log_path.write_text(proc.stdout)
    row = base.parse_output(proc.stdout)
    required = {"sent", "delivered", "pdr", "owd", "bpWatermark", "eventWindowUs", "busy"}
    required.update({"owdMedianPkt", "owdP95", "owdP99", "owdMax", "relayDrops"})
    missing = sorted(required - set(row))
    if missing:
        raise RuntimeError(f"failed to parse {log_path}: missing {', '.join(missing)}")
    row.update(cfg)
    row["seed"] = seed
    row["pathCiMs"] = cfg["postRouteCi"] * 1.25
    row["appThroughputKbps"] = row["delivered"] * base.PAYLOAD_BYTES * 8 / base.ACTIVE_S / 1000
    row["controllerThroughputKbps"] = row["delivered"] * base.CONTROLLER_PDU_BYTES * 8 / base.ACTIVE_S / 1000
    return row


def run_many(seeds, jobs):
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run(["./ns3", "build", "scratch/my-ble-test"], cwd=base.ROOT, check=True)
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


def write_summary(rows, seeds):
    agg = base.aggregate_rows(rows)
    stable = [r for r in agg if r["pdrMin"] >= 99.9]
    best_stable = max(stable, key=lambda r: r["appThroughputMean"]) if stable else None

    lines = [
        "# Fixed-Control Path-CI Sensitivity, Multi-Seed",
        "",
        "Configuration: 50 nodes, AODV, biri-biri fast-ISO pipeline, 2M PHY, "
        "200 B payload, noLoss, maxPeers=6, global CI=250 ms, "
        f"txWindowMs={TX_WINDOW_MS:.1f}, bpWatermark={BP_WATERMARK}, "
        f"RngRun={','.join(str(s) for s in seeds)}, "
        f"simTime={int(base.SIM_TIME_S)} s, active send window={base.ACTIVE_S:.0f} s.",
        "",
        "This is a local sensitivity around the reported 25 ms operating point. "
        "It fixes the 25 ms transmit-window and drain-watermark policy for "
        "neighboring CIs; it is not a full search over all watermarks/windows.",
        "",
        "| Path CI | Seeds | Hops | PDR mean/min | App kbps mean±sd | Mean OWD | Median OWD | p95 OWD | p99 OWD | Max OWD | CIG busy | CIG expired |",
        "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in agg:
        lines.append(
            f"| {row['pathCiMs']:.1f} ms | {row['n']} | "
            f"{row['hopMean']:.1f} ({row['hopMin']}..{row['hopMax']}) | "
            f"{row['pdrMean']:.1f}% / {row['pdrMin']:.1f}% | "
            f"{row['appThroughputMean']:.1f}±{row['appThroughputStdev']:.1f} | "
            f"{row['owdMean']:.1f} ms | {row['owdMedianPktMean']:.1f} ms | "
            f"{row['owdP95Mean']:.1f} ms | {row['owdP99Mean']:.1f} ms | "
            f"{row['owdMaxPktMax']:.1f} ms | {row['busyMean']:.0f} | "
            f"{row['expiredMean']:.1f} |"
        )
    if best_stable:
        lines.extend(
            [
                "",
                "Best stable fixed-control point by mean throughput: "
                f"path CI {best_stable['pathCiMs']:.1f} ms, "
                f"{best_stable['appThroughputMean']:.1f}±{best_stable['appThroughputStdev']:.1f} kbps, "
                f"{best_stable['owdMean']:.1f} ms mean OWD, "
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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--seeds", default="1-10", help="RngRun seeds, e.g. '1-10' or '1,3,7'")
    parser.add_argument("--jobs", type=int, default=1, help="parallel simulation processes")
    parser.add_argument("--plot-only", action="store_true", help="reuse existing path_ci_tradeoff.csv")
    args = parser.parse_args()

    base.OUT = OUT
    seeds = base.parse_seeds(args.seeds)
    if args.plot_only:
        rows = base.read_detail_csv()
        seeds = base.seeds_from_rows(rows) or seeds
    else:
        rows = run_many(seeds, args.jobs)
        base.write_detail_csv(rows)
    base.write_aggregate_csv(rows)
    base.write_delay_tail_csv(rows)
    write_summary(rows, seeds)
    base.plot(rows)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
