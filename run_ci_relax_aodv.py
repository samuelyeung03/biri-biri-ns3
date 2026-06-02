#!/usr/bin/env python3
"""AODV CI sweep: compare latency & throughput across different connection intervals.

Sweeps connInterval values with different maxPeers, 50 nodes, 10 RNG seeds.
Tests how reducing the global CI affects AODV path latency and throughput.

In real BLE, reducing CI on path nodes requires all links on those nodes to
use the shorter CI (half-duplex radio can't mix CIs without CE collisions).
This test uses a lower global CI from the start, which is equivalent to
what a real BLE controller would achieve after a connection parameter update.

Measures: OWD (latency), throughput, PDR, hop count, disconnection rate.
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

MAX_PEERS_VALUES = [4, 6, 8, 10]
N_NODES = 50
RNG_SEED = 30624700
NUM_SEEDS = 10
SIM_TIME_S = 10
AREA_M = 100
LINK_RANGE_M = 50
NO_LOSS = 1
RELAY_MOVE = 0
PACKET_SIZE = 200
ROUTING = 1  # AODV
TX_WINDOW_MS = 3.0

# postRouteCi values to test (in 1.25ms units).
# 0 = baseline (no path CI reduction)
# Others reduce path link CI after AODV route discovery.
POST_ROUTE_CI_VALUES = [0, 12, 16, 20]


def min_ci_for_peers(max_peers: int, tx_win_ms: float = TX_WINDOW_MS) -> int:
    """Minimum CI (1.25ms units) that fits maxPeers+1 slots without overlap.

    Each slot needs tx_win + 1.25ms guard. CI must hold all slots.
    """
    slot_ms = tx_win_ms + 1.25
    min_ci_ms = (max_peers + 1) * slot_ms
    return int(math.ceil(min_ci_ms / 1.25))


def ci_values_for_peers(max_peers: int) -> List[int]:
    """Generate CI values to test for a given maxPeers.

    Returns: [min_safe_ci, default_ci (4000us spacing), 2x_default]
    """
    min_ci = min_ci_for_peers(max_peers)
    default_ci = max(int(math.ceil((max_peers + 1) * 5000 / 1250.0)), 24)
    large_ci = default_ci * 2
    values = sorted(set([min_ci, default_ci, large_ci]))
    return values


@dataclass
class Result:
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
    max_peers, conn_interval, post_route_ci, rng_run = params

    sim_args = [
        f"--routing={ROUTING}",
        "--biri-biri=0",
        f"--postRouteCi={post_route_ci}",
        f"--simTime={SIM_TIME_S}",
        f"--nNodes={N_NODES}",
        f"--area={AREA_M}",
        f"--linkRange={LINK_RANGE_M}",
        f"--noLoss={NO_LOSS}",
        f"--relayMove={RELAY_MOVE}",
        f"--packetSize={PACKET_SIZE}",
        f"--connInterval={conn_interval}",
        f"--maxPeers={max_peers}",
        f"--txWindowMs={TX_WINDOW_MS}",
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
    groups: Dict[Tuple[int, int], List[Result]] = {}
    for r in results:
        key = (r.max_peers, r.conn_interval_units)
        groups.setdefault(key, []).append(r)

    headers = ["maxPeers", "CI_units", "CI_ms", "PDR_%", "OWD_ms",
               "tput_kbps", "hops", "disconn_%", "skips", "runs"]
    rows = []
    for (mp, ci) in sorted(groups.keys()):
        grp = groups[(mp, ci)]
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
        skip_vals = [r.ble_tx_win_skip for r in connected if r.ble_tx_win_skip is not None]
        avg_skips = sum(skip_vals) / len(skip_vals) if skip_vals else 0

        ci_ms = grp[0].conn_interval_ms or (ci * 1.25)
        rows.append([
            str(mp), str(ci), f"{ci_ms:.1f}", f"{avg_pdr:.1f}", f"{avg_owd:.1f}",
            f"{avg_tput_kbps:.1f}", f"{avg_hops:.1f}", f"{disconn_pct:.1f}",
            f"{avg_skips:.0f}", str(total),
        ])

    col_w = [len(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            col_w[i] = max(col_w[i], len(cell))

    def line(cells: Sequence[str]) -> str:
        return " | ".join(cell.ljust(col_w[i]) for i, cell in enumerate(cells))

    print("\n=== AODV CI Sweep: latency & throughput vs connection interval ===")
    print(line(headers))
    print("-+-".join("-" * w for w in col_w))
    for row in rows:
        print(line(row))


def write_csv(results: List[Result], out_path: Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("w", encoding="utf-8") as f:
        f.write("rngRun,maxPeers,connIntervalUnits,connIntervalMs,"
                "txWindowMs,pdrPct,avgOwdMs,avgHops,pktsTx,pktsRx,"
                "firstDeliveryUs,lastDeliveryUs,throughputBps,"
                "bleTxWinSkip,noRoute,routeChain,command\n")
        for r in results:
            def fv(v, prec=3):
                return "" if v is None else f"{v:.{prec}f}"
            def iv(v):
                return "" if v is None else str(v)
            vals = [
                str(r.rng_run), str(r.max_peers), str(r.conn_interval_units),
                fv(r.conn_interval_ms), fv(r.tx_window_ms),
                fv(r.pdr_pct), fv(r.avg_owd_ms), fv(r.avg_hops),
                iv(r.pkts_tx), iv(r.pkts_rx),
                iv(r.first_delivery_us), iv(r.last_delivery_us),
                fv(r.throughput_bps, 1), iv(r.ble_tx_win_skip),
                "1" if r.no_route else "0",
                r.route_chain.replace(",", ";"),
                r.raw_cmd.replace(",", " "),
            ]
            f.write(",".join(vals) + "\n")


# PLACEHOLDER_MAIN


def build_ns3() -> None:
    env = _get_env()
    clang_cxx = None
    clang_cc = None
    for ver in ["18", "17", "16", "15"]:
        if Path(f"/usr/bin/clang++-{ver}").exists():
            clang_cxx = f"/usr/bin/clang++-{ver}"
            clang_cc = f"/usr/bin/clang-{ver}"
            break
    configure_cmd = ["./ns3", "configure", "--enable-examples"]
    if clang_cxx:
        print(f"Using {clang_cxx}")
        env["CXX"] = clang_cxx
        env["CC"] = clang_cc
    print("Configuring ns-3...")
    proc = subprocess.run(configure_cmd, cwd=str(NS3_DIR), capture_output=True, text=True, env=env)
    if proc.returncode != 0:
        print(f"Configure failed:\n{proc.stdout}\n{proc.stderr}")
        sys.exit(1)
    print("Building ns-3...")
    proc = subprocess.run(["./ns3", "build"], cwd=str(NS3_DIR), text=True, env=env)
    if proc.returncode != 0:
        print("Build failed.")
        sys.exit(1)
    print("Build successful.\n")


def main() -> None:
    parser = argparse.ArgumentParser(
        description="AODV reduced CI on path: sweep postRouteCi x maxPeers")
    parser.add_argument("--no-build", action="store_true", help="Skip build step")
    parser.add_argument("--workers", type=int, default=min(8, os.cpu_count()),
                        help=f"Parallel workers (default: {min(8, os.cpu_count())})")
    parser.add_argument("--seeds", type=int, default=NUM_SEEDS,
                        help=f"Number of RNG runs (default: {NUM_SEEDS})")
    parser.add_argument("--output", type=str, default="results_ci_relax_aodv.csv",
                        help="Output CSV path")
    args = parser.parse_args()

    if not args.no_build:
        build_ns3()

    rng_runs = list(range(1, args.seeds + 1))
    eff_spacing = 5000  # 4000us rounded up to 1250 boundary

    # For each maxPeers, use the default CI and sweep postRouteCi values
    tasks: List[Tuple[int, int, int, int]] = []
    ci_per_mp: Dict[int, int] = {}
    for mp in MAX_PEERS_VALUES:
        ci = max(int(math.ceil((mp + 1) * eff_spacing / 1250.0)), 24)
        ci_per_mp[mp] = ci
        for pci in POST_ROUTE_CI_VALUES:
            for rng_run in rng_runs:
                tasks.append((mp, ci, pci, rng_run))

    print(f"AODV Reduced CI on Path Test")
    print(f"  Nodes: {N_NODES}")
    print(f"  maxPeers: {MAX_PEERS_VALUES}")
    print(f"  postRouteCi values: {POST_ROUTE_CI_VALUES}")
    print(f"    (0=baseline, 12=15ms, 16=20ms, 20=25ms)")
    print(f"  Global CI per maxPeers:")
    for mp in MAX_PEERS_VALUES:
        print(f"    maxPeers={mp}: CI={ci_per_mp[mp]} ({ci_per_mp[mp]*1.25:.1f}ms)")
    print(f"  RNG seeds: {args.seeds}")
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

    results.sort(key=lambda r: (r.max_peers, r.conn_interval_units, r.rng_run))
    print_summary(results)

    out_path = Path(args.output)
    if not out_path.is_absolute():
        out_path = NS3_DIR / out_path
    write_csv(results, out_path)
    print(f"\nCSV saved: {out_path}")


if __name__ == "__main__":
    main()