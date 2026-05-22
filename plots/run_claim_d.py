#!/usr/bin/env python3
"""Claim D: CIS pipeline reduces per-hop latency and maintains throughput."""
import subprocess, re, sys, json
import numpy as np

BIN = "/home/samuelyeung03/ns3/biri-biri-ns3/build/scratch/biri-biri/test/ns3-dev-my_ble_test-optimized"
COMMON = ["--routing=1", "--nNodes=50", "--maxPeers=4", "--area=100",
           "--linkRange=50", "--noLoss=true", "--relayMove=false", "--anim=false"]
SEEDS = range(1, 6)

CONFIGS = [
    {"name": "Baseline CI=30ms",  "ci": 24,  "cis": False, "simTime": 10},
    {"name": "CIS CI=30ms",       "ci": 24,  "cis": True,  "simTime": 10},
    {"name": "Baseline CI=250ms", "ci": 200, "cis": False, "simTime": 30},
    {"name": "CIS CI=250ms",      "ci": 200, "cis": True,  "simTime": 30},
]

MODES = [
    {"name": "ping",       "srcIntervalMs": 1000},
    {"name": "saturating", "srcIntervalMs": 10},
]

def parse_output(text):
    r = {}
    m = re.search(r"Pkts sent\s*:\s*(\d+)", text)
    r["sent"] = int(m.group(1)) if m else 0
    m = re.search(r"Pkts delivered:\s*(\d+)", text)
    r["delivered"] = int(m.group(1)) if m else 0
    m = re.search(r"Avg OWD\s*:\s*([\d.]+)", text)
    r["owd_ms"] = float(m.group(1)) if m else 0.0
    m = re.search(r"Per-hop delay\s*:\s*avg=([\d.]+)", text)
    r["hop_delay_ms"] = float(m.group(1)) if m else 0.0
    m = re.search(r"Avg hops\s*:\s*([\d.]+)", text)
    r["hops"] = float(m.group(1)) if m else 0.0
    return r

results = {}
total = len(CONFIGS) * len(MODES) * len(SEEDS)
done = 0

for cfg in CONFIGS:
    for mode in MODES:
        key = f"{cfg['name']}|{mode['name']}"
        results[key] = []
        for seed in SEEDS:
            args = [BIN] + COMMON + [
                f"--connInterval={cfg['ci']}",
                f"--simTime={cfg['simTime']}",
                f"--srcIntervalMs={mode['srcIntervalMs']}",
                f"--RngRun={seed}",
            ]
            if cfg["cis"]:
                args.append("--biri-biri=true")
            done += 1
            print(f"[{done}/{total}] {key} seed={seed}", flush=True)
            proc = subprocess.run(args, capture_output=True, text=True, timeout=180)
            out = proc.stdout + proc.stderr
            r = parse_output(out)
            r["simTime"] = cfg["simTime"]
            r["packetSize"] = 200
            results[key].append(r)

with open("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_raw.json", "w") as f:
    json.dump(results, f, indent=2)

print("\nAll simulations complete. Generating plots...")
