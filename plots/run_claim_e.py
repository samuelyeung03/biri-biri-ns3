#!/usr/bin/env python3
import subprocess, re, json, os

BIN = "/home/samuelyeung03/ns3/biri-biri-ns3/build/scratch/biri-biri/test/ns3-dev-my_ble_test-optimized"
COMMON = "--routing=1 --nNodes=50 --maxPeers=4 --area=100 --linkRange=50 --noLoss=true --relayMove=false --connInterval=200 --simTime=30 --dataStartTime=20 --anim=false"

CONFIGS = [
    ("Baseline",              "--postRouteCi=0  --biri-biri=false"),
    ("Highway 15ms",          "--postRouteCi=12 --biri-biri=false"),
    ("Highway 30ms",          "--postRouteCi=24 --biri-biri=false"),
    ("CIS only",              "--postRouteCi=0  --biri-biri=true"),
    ("CIS+Highway 30ms",      "--postRouteCi=24 --biri-biri=true"),
]

SEEDS = range(1, 11)
MODES = [("latency", 1000), ("throughput", 10)]

results = {}

for mode_name, interval in MODES:
    results[mode_name] = {}
    for cfg_name, cfg_flags in CONFIGS:
        owd_list, pdr_list, sent_list, delivered_list = [], [], [], []
        for seed in SEEDS:
            cmd = f"{BIN} {COMMON} --srcIntervalMs={interval} {cfg_flags} --RngRun={seed}"
            proc = subprocess.run(cmd.split(), capture_output=True, text=True, timeout=180)
            out = proc.stdout + proc.stderr

            pdr_m = re.search(r'PDR\s*:\s*([\d.]+)%', out)
            owd_m = re.search(r'Avg OWD\s*:\s*([\d.]+)\s*ms', out)
            sent_m = re.search(r'Pkts sent\s*:\s*(\d+)', out)
            del_m = re.search(r'Pkts delivered\s*:\s*(\d+)', out)

            pdr = float(pdr_m.group(1)) if pdr_m else 0.0
            owd = float(owd_m.group(1)) if owd_m else 0.0
            sent = int(sent_m.group(1)) if sent_m else 0
            delivered = int(del_m.group(1)) if del_m else 0

            pdr_list.append(pdr)
            owd_list.append(owd)
            sent_list.append(sent)
            delivered_list.append(delivered)

            print(f"  [{mode_name}] {cfg_name} seed={seed}: OWD={owd:.1f}ms PDR={pdr:.1f}% sent={sent} del={delivered}", flush=True)

        results[mode_name][cfg_name] = {
            'owd': owd_list, 'pdr': pdr_list,
            'sent': sent_list, 'delivered': delivered_list
        }

with open("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_raw.json", "w") as f:
    json.dump(results, f, indent=2)

print("\nAll runs complete. Results saved.")
