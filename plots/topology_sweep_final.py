#!/usr/bin/env python3
"""Final 100-seed confirmation on D1 and the comparison configs from the original C1-C5."""
import csv, os, re, subprocess, sys
from concurrent.futures import ProcessPoolExecutor, as_completed

BIN = "/home/samuelyeung03/ns3/biri-biri-ns3/build/scratch/biri-biri/test/ns3-dev-connectivity_check-optimized"
OUT_DIR = "/home/samuelyeung03/ns3/biri-biri-ns3/plots"
RAW = os.path.join(OUT_DIR, "topology_sweep_final_raw.csv")

# Top candidate D1 + neighbors and original C1-C5 baselines for the final figure
CONFIGS = [
    ("C1", 100, 200, 30, "Large office (100 nodes, 200m, 30m range)"),
    ("C2",  75, 150, 30, "Medium office (75 nodes, 150m, 30m range)"),
    ("C3", 100, 150, 30, "Dense office (100 nodes, 150m, 30m range)"),
    ("C4",  50, 100, 30, "Original area (50 nodes, 100m, 30m range)"),
    ("C5", 100, 200, 40, "Large office, generous range (100, 200m, 40m)"),
    ("D1",  60, 100, 30, "Dense small office (60 nodes, 100m, 30m range)"),
]
MAXPEERS_LIST = [2,3,4,5,6,7,8,10]
SEEDS = list(range(1, 101))   # 100 seeds

PATTERN = re.compile(r"CONN maxPeers=(\d+) seed=(\d+) connected=(\d+) links=(\d+)")

def run_one(args):
    label, n, a, lr, mp, s = args
    try:
        out = subprocess.check_output(
            [BIN, f"--nNodes={n}", f"--area={a}", f"--linkRange={lr}",
             f"--maxPeers={mp}", f"--seed={s}"],
            stderr=subprocess.STDOUT, timeout=120).decode()
    except subprocess.CalledProcessError:
        return (label, n, a, lr, mp, s, None, None)
    m = PATTERN.search(out)
    if not m:
        return (label, n, a, lr, mp, s, None, None)
    return (label, n, a, lr, mp, s, int(m.group(3)), int(m.group(4)))

def main():
    tasks = [(lab,n,a,lr,mp,s) for (lab,n,a,lr,_) in CONFIGS
             for mp in MAXPEERS_LIST for s in SEEDS]
    print(f"Running {len(tasks)} sims...", file=sys.stderr)
    results = []
    with ProcessPoolExecutor(max_workers=min(16, os.cpu_count() or 4)) as ex:
        futs = [ex.submit(run_one, t) for t in tasks]
        done = 0
        for f in as_completed(futs):
            results.append(f.result())
            done += 1
            if done % 400 == 0 or done == len(tasks):
                print(f"  {done}/{len(tasks)}", file=sys.stderr)
    with open(RAW, "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["config","nNodes","area","linkRange","maxPeers","seed","connected","links"])
        for r in sorted(results, key=lambda x: (x[0], x[4], x[5])):
            w.writerow(r)
    print(f"wrote {RAW}", file=sys.stderr)

if __name__ == "__main__":
    main()
