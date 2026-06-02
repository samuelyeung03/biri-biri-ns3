#!/usr/bin/env python3
"""Flooding vs AODV comparison: sweep maxPeers with parallel execution.

Measures latency (OWD), throughput, and disconnection probability
as a function of maxPeers for both Flood and AODV routing.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import math
import os
import re
import shlex
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

NS3_DIR = Path("/home/samuelyeung03/ns3/biri-biri-ns3")
TARGET = "my-ble-test"

ROUTING_MODES: Dict[int, str] = {0: "Flood", 1: "AODV"}
MAX_PEERS_VALUES = [2, 4, 6, 8, 10]

RNG_SEED = 30624700
SIM_TIME_S = 10
N_NODES = 50
AREA_M = 100
LINK_RANGE_M = 50
NO_LOSS = 1
RELAY_MOVE = 0
PACKET_SIZE = 200
BIRI_BIRI = 0

MAX_CONN_EVENT_LEN_US = 3000
EVENT_SPACING_US = 4000


def quantize_spacing_us(spacing_us: int) -> int:
    return int(math.ceil(spacing_us / 1250.0) * 1250)


def min_conn_interval_units(max_peers: int, spacing_us: int) -> int:
    ci = int(math.ceil((max_peers + 1) * spacing_us / 1250.0))
    return max(ci, 24)


@dataclass
class Result:
    routing: int
    routing_name: str
    rng_run: int
    max_peers: int
    conn_interval_units: int
    conn_interval_ms: Optional[float]
    tx_window_ms: Optional[float]
    pdr_pct: Optional[float]
    avg_owd_ms: Optional[float]
    avg_hops: Optional[float]
    pkts_tx: Optional[int]
    pkts_rx: Optional[int]
    first_delivery_us: Optional[int]
    last_delivery_us: Optional[int]
    throughput_bps: Optional[float]
    ble_tx_win_skip: Optional[int]
    no_route: bool
    route_chain: str
    raw_cmd: str


def parse_float(pattern: str, text: str) -> Optional[float]:
    m = re.search(pattern, text, re.MULTILINE)
    return float(m.group(1)) if m else None


def parse_int(pattern: str, text: str) -> Optional[int]:
    m = re.search(pattern, text, re.MULTILINE)
    return int(m.group(1)) if m else None


def parse_route_chain(text: str) -> str:
    m = re.search(r"Route chain from src=.*?:\s*(.+)$", text, re.MULTILINE)
    return m.group(1).strip() if m else "[missing]"


def is_no_route(pkts_tx: Optional[int], pkts_rx: Optional[int], route_chain: str) -> bool:
    if "[no-route]" in route_chain:
        return True
    if pkts_tx is not None and pkts_rx is not None:
        return pkts_tx > 0 and pkts_rx == 0
    return False


def compute_throughput(pkts_rx: Optional[int], first_us: Optional[int],
                       last_us: Optional[int]) -> Optional[float]:
    if pkts_rx is None or pkts_rx < 2:
        return None
    if first_us is None or last_us is None or last_us <= first_us:
        return None
    duration_s = (last_us - first_us) / 1_000_000.0
    return (pkts_rx * PACKET_SIZE * 8) / duration_s


def _get_env() -> Dict[str, str]:
    env = os.environ.copy()
    env["PATH"] = str(Path.home() / ".local" / "bin") + ":" + env.get("PATH", "")
    lib_path = str(NS3_DIR / "build" / "lib")
    env["LD_LIBRARY_PATH"] = lib_path + ":" + env.get("LD_LIBRARY_PATH", "")
    return env


def _find_binary() -> Path:
    build_dir = NS3_DIR / "build" / "scratch"
    for name in ["ns3-dev-my-ble-test-optimized", "ns3-dev-my-ble-test"]:
        p = build_dir / name
        if p.exists():
            return p
    candidates = list(build_dir.glob("ns3-dev-my-ble-test*"))
    if not candidates:
        print(f"ERROR: No binary found in {build_dir}. Run build first.")
        sys.exit(1)
    return candidates[0]


def run_single_sim(params: Tuple[int, int, int, int]) -> Result:
    routing, max_peers, conn_interval, rng_run = params
    routing_name = ROUTING_MODES[routing]

    sim_args = [
        f"--routing={routing}",
        f"--biri-biri={BIRI_BIRI}",
        f"--simTime={SIM_TIME_S}",
        f"--nNodes={N_NODES}",
        f"--area={AREA_M}",
        f"--linkRange={LINK_RANGE_M}",
        f"--noLoss={NO_LOSS}",
        f"--relayMove={RELAY_MOVE}",
        f"--packetSize={PACKET_SIZE}",
        f"--connInterval={conn_interval}",
        f"--maxPeers={max_peers}",
        f"--txWindowMs={MAX_CONN_EVENT_LEN_US / 1000.0}",
        f"--RngSeed={RNG_SEED}",
        f"--RngRun={rng_run}",
        f"--dataStartTime={SIM_TIME_S / 2.0}",
    ]

    binary = _find_binary()
    cmd = [str(binary)] + sim_args
    raw_cmd = " ".join(shlex.quote(x) for x in cmd)

    proc = subprocess.run(cmd, cwd=str(NS3_DIR), capture_output=True, text=True,
                          env=_get_env())
    raw = proc.stdout + proc.stderr

    pdr_pct = parse_float(r"PDR\s*:\s*([0-9.]+)%", raw)
    avg_owd_ms = parse_float(r"Avg OWD\s*:\s*([0-9.]+)\s*ms", raw)
    avg_hops = parse_float(r"Avg hops\s*:\s*([0-9.]+)", raw)
    pkts_tx = parse_int(r"Pkts sent\s*:\s*([0-9]+)", raw)
    pkts_rx = parse_int(r"Pkts delivered\s*:\s*([0-9]+)", raw)
    first_delivery_us = parse_int(r"First delivery\s*:\s*([0-9]+)\s*us", raw)
    last_delivery_us = parse_int(r"Last delivery\s*:\s*([0-9]+)\s*us", raw)
    ble_tx_win_skip = parse_int(r"BLE txWinSkip\s*:\s*([0-9]+)", raw)
    ci_ms = parse_float(r"connInterval_ms=([0-9.]+)", raw)
    tx_win_ms = parse_float(r"txWindow_ms=([0-9.]+)", raw)
    route_chain = parse_route_chain(raw)

    no_route = is_no_route(pkts_tx, pkts_rx, route_chain)
    throughput = compute_throughput(pkts_rx, first_delivery_us, last_delivery_us)

    return Result(
        routing=routing,
        routing_name=routing_name,
        rng_run=rng_run,
        max_peers=max_peers,
        conn_interval_units=conn_interval,
        conn_interval_ms=ci_ms,
        tx_window_ms=tx_win_ms,
        pdr_pct=pdr_pct,
        avg_owd_ms=avg_owd_ms,
        avg_hops=avg_hops,
        pkts_tx=pkts_tx,
        pkts_rx=pkts_rx,
        first_delivery_us=first_delivery_us,
        last_delivery_us=last_delivery_us,
        throughput_bps=throughput,
        ble_tx_win_skip=ble_tx_win_skip,
        no_route=no_route,
        route_chain=route_chain,
        raw_cmd=raw_cmd,
    )


def print_summary(results: List[Result]) -> None:
    groups: Dict[Tuple[str, int], List[Result]] = {}
    for r in results:
        key = (r.routing_name, r.max_peers)
        groups.setdefault(key, []).append(r)

    headers = ["routing", "maxPeers", "CI_ms", "PDR_%", "OWD_ms", "tput_kbps",
               "hops", "disconn_%", "runs"]
    rows = []
    for (rname, mp) in sorted(groups.keys(), key=lambda x: (x[0], x[1])):
        grp = groups[(rname, mp)]
        total = len(grp)
        no_route_count = sum(1 for r in grp if r.no_route)
        disconn_pct = 100.0 * no_route_count / total

        connected = [r for r in grp if not r.no_route]
        avg_pdr = sum(r.pdr_pct for r in connected if r.pdr_pct) / len(connected) if connected else 0.0
        owd_vals = [r.avg_owd_ms for r in connected if r.avg_owd_ms is not None]
        avg_owd = sum(owd_vals) / len(owd_vals) if owd_vals else 0.0
        tput_vals = [r.throughput_bps for r in connected if r.throughput_bps is not None]
        avg_tput_kbps = (sum(tput_vals) / len(tput_vals) / 1000.0) if tput_vals else 0.0
        hop_vals = [r.avg_hops for r in connected if r.avg_hops is not None]
        avg_hops = sum(hop_vals) / len(hop_vals) if hop_vals else 0.0

        ci_ms = grp[0].conn_interval_ms or (grp[0].conn_interval_units * 1.25)
        rows.append([
            rname, str(mp), f"{ci_ms:.1f}", f"{avg_pdr:.1f}", f"{avg_owd:.1f}",
            f"{avg_tput_kbps:.1f}", f"{avg_hops:.1f}", f"{disconn_pct:.1f}", str(total),
        ])

    col_w = [len(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            col_w[i] = max(col_w[i], len(cell))

    def line(cells: Sequence[str]) -> str:
        return " | ".join(cell.ljust(col_w[i]) for i, cell in enumerate(cells))

    print("\n=== Summary (averages over connected runs) ===")
    print(line(headers))
    print("-+-".join("-" * w for w in col_w))
    for row in rows:
        print(line(row))


def write_csv(results: List[Result], out_path: Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("w", encoding="utf-8") as f:
        f.write("routing,routingName,rngRun,maxPeers,connIntervalUnits,connIntervalMs,"
                "txWindowMs,pdrPct,avgOwdMs,avgHops,pktsTx,pktsRx,"
                "firstDeliveryUs,lastDeliveryUs,throughputBps,"
                "bleTxWinSkip,noRoute,routeChain,command\n")
        for r in results:
            def fv(v, prec=3):
                return "" if v is None else f"{v:.{prec}f}"
            def iv(v):
                return "" if v is None else str(v)
            vals = [
                str(r.routing),
                r.routing_name,
                str(r.rng_run),
                str(r.max_peers),
                str(r.conn_interval_units),
                fv(r.conn_interval_ms),
                fv(r.tx_window_ms),
                fv(r.pdr_pct),
                fv(r.avg_owd_ms),
                fv(r.avg_hops),
                iv(r.pkts_tx),
                iv(r.pkts_rx),
                iv(r.first_delivery_us),
                iv(r.last_delivery_us),
                fv(r.throughput_bps, 1),
                iv(r.ble_tx_win_skip),
                "1" if r.no_route else "0",
                r.route_chain.replace(",", ";"),
                r.raw_cmd.replace(",", " "),
            ]
            f.write(",".join(vals) + "\n")


def build_ns3() -> None:
    env = _get_env()

    # Prefer clang over GCC 15 (BLE module has issues with GCC 15)
    clang_cxx = None
    clang_cc = None
    for ver in ["18", "17", "16", "15"]:
        if Path(f"/usr/bin/clang++-{ver}").exists():
            clang_cxx = f"/usr/bin/clang++-{ver}"
            clang_cc = f"/usr/bin/clang-{ver}"
            break

    configure_cmd = ["./ns3", "configure", "--enable-examples"]
    if clang_cxx:
        print(f"Using {clang_cxx} (GCC 15 has BLE module issues)")
        env["CXX"] = clang_cxx
        env["CC"] = clang_cc

    print("Configuring ns-3...")
    proc = subprocess.run(
        configure_cmd,
        cwd=str(NS3_DIR), capture_output=True, text=True, env=env,
    )
    if proc.returncode != 0:
        print(f"Configure failed:\n{proc.stdout}\n{proc.stderr}")
        sys.exit(1)

    print("Building ns-3 (this may take several minutes)...")
    proc = subprocess.run(
        ["./ns3", "build"],
        cwd=str(NS3_DIR), text=True, env=env,
    )
    if proc.returncode != 0:
        print("Build failed.")
        sys.exit(1)
    print("Build successful.\n")


def main() -> None:
    parser = argparse.ArgumentParser(description="Flood vs AODV comparison sweep")
    parser.add_argument("--no-build", action="store_true", help="Skip build step")
    parser.add_argument("--workers", type=int, default=os.cpu_count(),
                        help=f"Parallel workers (default: {os.cpu_count()})")
    parser.add_argument("--seeds", type=int, default=50, help="Number of RNG runs (default: 50)")
    parser.add_argument("--output", type=str, default="results_flood_vs_aodv.csv",
                        help="Output CSV path")
    args = parser.parse_args()

    if not args.no_build:
        build_ns3()

    eff_spacing = quantize_spacing_us(EVENT_SPACING_US)
    rng_runs = list(range(1, args.seeds + 1))

    tasks: List[Tuple[int, int, int, int]] = []
    for routing in ROUTING_MODES:
        for mp in MAX_PEERS_VALUES:
            ci = min_conn_interval_units(mp, eff_spacing)
            for rng_run in rng_runs:
                tasks.append((routing, mp, ci, rng_run))

    print(f"Flood vs AODV comparison")
    print(f"  maxPeers: {MAX_PEERS_VALUES}")
    print(f"  RNG seeds: {args.seeds} (runs 1..{args.seeds})")
    print(f"  Total simulations: {len(tasks)}")
    print(f"  Workers: {args.workers}")
    print()

    t0 = time.time()
    results: List[Result] = []
    completed = 0

    with concurrent.futures.ProcessPoolExecutor(max_workers=args.workers) as executor:
        future_to_params = {executor.submit(run_single_sim, t): t for t in tasks}
        for future in concurrent.futures.as_completed(future_to_params):
            result = future.result()
            results.append(result)
            completed += 1
            if completed % args.workers == 0 or completed == len(tasks):
                elapsed = time.time() - t0
                print(f"  Progress: {completed}/{len(tasks)} ({elapsed:.0f}s elapsed)")

    elapsed = time.time() - t0
    print(f"\nAll {len(tasks)} simulations completed in {elapsed:.1f}s")

    results.sort(key=lambda r: (r.routing, r.max_peers, r.rng_run))
    print_summary(results)

    out_path = Path(args.output)
    if not out_path.is_absolute():
        out_path = NS3_DIR / out_path
    write_csv(results, out_path)
    print(f"\nCSV saved: {out_path}")


if __name__ == "__main__":
    main()
