#!/usr/bin/env python3
"""Re-run Claim B1 with 20 seeds, capture OWD, PDR, hop count.

Topology: D1 (60 nodes, area=100m, linkRange=30m, AODV, 2M PHY).
Sweeps maxPeers in {2..8} at minimum feasible CI per mp.
ONE sim at a time (serial), as requested.
"""
import csv
import os
import re
import subprocess
import sys
import time
from pathlib import Path

BIN = "/home/samuelyeung03/ns3/biri-biri-ns3/build/scratch/biri-biri/test/ns3-dev-my_ble_test-optimized"
OUT_DIR = Path("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_data")
OUT_DIR.mkdir(parents=True, exist_ok=True)
CSV_PATH = OUT_DIR / "results.csv"

# mp -> min feasible CI in 1.25ms units (from task spec)
MIN_CI = {2: 6, 3: 8, 4: 10, 5: 12, 6: 14, 7: 16, 8: 18}

SEEDS = list(range(1, 21))   # 20 seeds
SIM_TIME = 15
TIMEOUT = 90  # wall seconds per run

RE_PDR  = re.compile(r"PDR\s*:\s*([\d.]+)%")
RE_OWD  = re.compile(r"Avg OWD\s*:\s*([\d.]+)\s*ms")
RE_HOPS = re.compile(r"Avg hops\s*:\s*([\d.]+)")
RE_SENT = re.compile(r"Pkts sent\s*:\s*(\d+)")
RE_DEL  = re.compile(r"Pkts delivered\s*:\s*(\d+)")


def run_one(mp, ci, seed):
    cmd = [
        BIN,
        f"--nNodes=60",
        f"--area=100",
        f"--linkRange=30",
        f"--maxPeers={mp}",
        f"--connInterval={ci}",
        f"--routing=1",
        f"--noLoss",
        f"--relayMove=false",
        f"--srcIntervalMs=1000",
        f"--simTime={SIM_TIME}",
        f"--RngRun={seed}",
        f"--RngSeed={seed}",
        f"--anim=false",
    ]
    t0 = time.time()
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=TIMEOUT)
        out = proc.stdout + proc.stderr
        rc = proc.returncode
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or "") + (e.stderr or "")
        rc = -1
    dt = time.time() - t0

    def grab(rx, txt, cast=float, default=None):
        m = rx.search(txt)
        return cast(m.group(1)) if m else default

    pdr  = grab(RE_PDR, out)
    owd  = grab(RE_OWD, out)
    hops = grab(RE_HOPS, out)
    sent = grab(RE_SENT, out, int)
    deld = grab(RE_DEL, out, int)
    return {
        "mp": mp, "ci_units": ci, "ci_ms": ci * 1.25, "seed": seed,
        "pdr": pdr, "owd_ms": owd, "hops": hops,
        "pkts_sent": sent, "pkts_delivered": deld,
        "wall_s": round(dt, 2), "rc": rc,
    }


def main():
    if not os.path.exists(BIN):
        print(f"ERROR: binary missing: {BIN}", file=sys.stderr)
        sys.exit(1)

    rows = []
    total = sum(len(SEEDS) for _ in MIN_CI)
    n = 0
    fieldnames = ["mp", "ci_units", "ci_ms", "seed", "pdr", "owd_ms", "hops",
                  "pkts_sent", "pkts_delivered", "wall_s", "rc"]
    with open(CSV_PATH, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fieldnames)
        w.writeheader()
        f.flush()
        for mp in sorted(MIN_CI.keys()):
            ci = MIN_CI[mp]
            for seed in SEEDS:
                n += 1
                row = run_one(mp, ci, seed)
                rows.append(row)
                w.writerow(row)
                f.flush()
                pdr  = f"{row['pdr']:.1f}%" if row['pdr'] is not None else "  N/A"
                owd  = f"{row['owd_ms']:.1f}ms" if row['owd_ms'] is not None else "  N/A"
                hops = f"{row['hops']:.1f}" if row['hops'] is not None else "N/A"
                print(f"[{n:3d}/{total}] mp={mp} ci={ci}({ci*1.25:.1f}ms) "
                      f"seed={seed:2d} -> PDR={pdr:>7s} OWD={owd:>9s} hops={hops:>5s} "
                      f"({row['wall_s']:.1f}s)",
                      flush=True)
    print(f"\nWrote {CSV_PATH}")


if __name__ == "__main__":
    main()
