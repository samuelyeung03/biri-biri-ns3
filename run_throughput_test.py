#!/usr/bin/env python3
"""Throughput characterization for BLE mesh with 2M PHY + DLE.

Tests 1-hop and 4-hop topologies at various source rates,
measuring PDR, OWD, and throughput.
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

NS3_DIR = Path("/home/samuelyeung03/ns3/biri-biri-ns3")
RNG_SEED = 30624700

@dataclass
class Result:
    hops: int
    phy: str
    packet_size: int
    src_interval_ms: float
    pkts_sent: int
    pkts_delivered: int
    pdr_pct: float
    avg_owd_ms: float
    throughput_kbps: float
    route: str

def parse(output: str) -> dict:
    def find_int(pattern):
        m = re.search(pattern, output)
        return int(m.group(1)) if m else 0
    def find_float(pattern):
        m = re.search(pattern, output)
        return float(m.group(1)) if m else 0.0
    return {
        "pkts_sent": find_int(r"Pkts sent\s*:\s*(\d+)"),
        "pkts_delivered": find_int(r"Pkts delivered\s*:\s*(\d+)"),
        "pdr": find_float(r"PDR\s*:\s*([0-9.]+)%"),
        "owd": find_float(r"Avg OWD\s*:\s*([0-9.]+)\s*ms"),
        "first_us": find_int(r"First delivery\s*:\s*(\d+)\s*us"),
        "last_us": find_int(r"Last delivery\s*:\s*(\d+)\s*us"),
    }

def run_test(nNodes, area, linkRange, packetSize, connInterval, maxPeers,
             txWindowMs, phy2m, rngRun, dataStartTime, srcIntervalMs,
             simTime, routing=1) -> str:
    binary = NS3_DIR / "build" / "scratch" / "ns3-dev-my-ble-test-optimized"
    env = os.environ.copy()
    env["LD_LIBRARY_PATH"] = str(NS3_DIR / "build" / "lib") + ":" + env.get("LD_LIBRARY_PATH", "")
    cmd = [
        str(binary),
        f"--routing={routing}",
        f"--simTime={simTime}",
        f"--nNodes={nNodes}",
        f"--area={area}",
        f"--linkRange={linkRange}",
        f"--noLoss=1",
        f"--relayMove=0",
        f"--packetSize={packetSize}",
        f"--connInterval={connInterval}",
        f"--maxPeers={maxPeers}",
        f"--txWindowMs={txWindowMs}",
        f"--phy2m={1 if phy2m else 0}",
        f"--RngSeed={RNG_SEED}",
        f"--RngRun={rngRun}",
        f"--dataStartTime={dataStartTime}",
        f"--srcIntervalMs={srcIntervalMs}",
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, env=env)
    return proc.stdout + proc.stderr

def main():
    print("hops,phy,packetSize,srcIntervalMs,pktsSent,pktsDelivered,pdrPct,avgOwdMs,throughputKbps")

    tests = [
        # 1-hop tests
        {"label": "1-hop", "nNodes": 3, "area": 30, "linkRange": 40, "rngRun": 1,
         "dataStartTime": 3.0, "simTime": 15, "hops": 1,
         "intervals": [0, 5, 7.5, 10, 15, 30]},
        # 4-hop tests
        {"label": "4-hop", "nNodes": 5, "area": 50, "linkRange": 30, "rngRun": 8,
         "dataStartTime": 5.0, "simTime": 15, "hops": 4,
         "intervals": [0, 10, 15, 30, 60]},
    ]

    for t in tests:
        for interval in t["intervals"]:
            out = run_test(
                nNodes=t["nNodes"], area=t["area"], linkRange=t["linkRange"],
                packetSize=517, connInterval=6, maxPeers=2, txWindowMs=3.0,
                phy2m=True, rngRun=t["rngRun"],
                dataStartTime=t["dataStartTime"], srcIntervalMs=interval,
                simTime=t["simTime"],
            )
            r = parse(out)
            # Calculate throughput
            if r["pkts_delivered"] > 1 and r["last_us"] > r["first_us"]:
                duration_s = (r["last_us"] - r["first_us"]) / 1e6
                tput = r["pkts_delivered"] * 517 * 8 / duration_s / 1000
            elif r["pkts_delivered"] > 0 and interval > 0:
                tput = r["pkts_delivered"] * 517 * 8 / (t["simTime"] - t["dataStartTime"]) / 1000
            else:
                tput = 0.0
            print(f"{t['hops']},2M,517,{interval},{r['pkts_sent']},{r['pkts_delivered']},"
                  f"{r['pdr']:.1f},{r['owd']:.1f},{tput:.1f}")

if __name__ == "__main__":
    main()
