#!/usr/bin/env python3
"""Run non-Biribiri maxPeers latency tests for my-ble-test.

Edit the CONFIG section at the top:
- Change global test parameters once.
- Append/remove entries in MAX_PEERS_CASES easily.

By default, CI is auto-computed from event spacing constraints:
  CI_min_units = ceil((maxPeers + 1) * effectiveSpacingUs / 1250)
where effectiveSpacingUs is rounded up to a 1250us multiple.
"""

from __future__ import annotations

import math
import re
import shlex
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import List, Optional, Sequence, Tuple


# ===========================
# CONFIG: edit these values
# ===========================
NS3_DIR = Path("/home/samuelyeung03/ns3/ns-3-dev")
TARGET = "my-ble-test"

# Base scenario (non-Biribiri)
SIM_TIME_S = 5
N_NODES = 50
AREA_M = 100
LINK_RANGE_M = 50
ROUTING = 1  # 0=Flood, 1=AODV, 2=AOMDV
NO_LOSS = 1
RELAY_MOVE = 0
RNG_SEED = 30624700
RNG_RUNS: List[int] = [62,431,4342,51,67]

# BLE controller-like constraints requested
MAX_CONN_EVENT_LEN_US = 1500   # CONFIG_BT_CTLR_SDC_MAX_CONN_EVENT_LEN_DEFAULT
EVENT_SPACING_US = 2000        # CONFIG_BT_CTLR_SDC_CENTRAL_ACL_EVENT_SPACING_DEFAULT

# Traffic
PACKET_SIZE = 200

# Easy-to-edit case list. Append/remove freely.
# Each item can be:
#   - int (maxPeers): CI will be auto-derived from spacing constraints
#   - dict: {"maxPeers": X, "connInterval": Y(optional), "label": "..."(optional),
#            "rngRun": Z(optional), "rngRuns": [..](optional)}
MAX_PEERS_CASES: List[object] = [
    32,
    16,
    8,
    4,
    2,
    1,
    # {"maxPeers": 3, "connInterval": 8, "label": "custom-ci"},
]

# Optional output file (None disables file write)
OUTPUT_CSV: Optional[Path] = Path("results_maxpeers.csv")


@dataclass
class Case:
    max_peers: int
    conn_interval_units: int
    label: str
    rng_runs: List[int]


@dataclass
class Result:
    label: str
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
    ble_tx_win_skip: Optional[int]
    route_chain: str
    raw_cmd: str


def is_no_route_result(r: Result) -> bool:
    # Primary signal from route dump; fallback to zero delivery.
    if "[no-route]" in r.route_chain:
        return True
    if r.pkts_tx is not None and r.pkts_rx is not None:
        return r.pkts_tx > 0 and r.pkts_rx == 0
    return False


def quantize_spacing_us(spacing_us: int) -> int:
    """Model uses 1250us granularity; round up to satisfy >= requested spacing."""
    return int(math.ceil(spacing_us / 1250.0) * 1250)


def min_conn_interval_units(max_peers: int, spacing_us: int) -> int:
    """Compute minimum CI units so slotStep >= spacing_us.

    slotStep ~= floor((CI_units*1250)/(maxPeers+1)/1250)*1250.
    Conservative bound: CI_units >= ceil((maxPeers+1)*spacing_us/1250).
    """
    return int(math.ceil((max_peers + 1) * spacing_us / 1250.0))


def build_cases() -> List[Case]:
    eff_spacing = quantize_spacing_us(EVENT_SPACING_US)
    out: List[Case] = []
    for item in MAX_PEERS_CASES:
        if isinstance(item, int):
            mp = item
            ci = min_conn_interval_units(mp, eff_spacing)
            out.append(Case(mp, ci, f"maxPeers={mp}", list(RNG_RUNS)))
            continue

        if not isinstance(item, dict) or "maxPeers" not in item:
            raise ValueError(f"Invalid case entry: {item!r}")

        mp = int(item["maxPeers"])
        ci = int(item.get("connInterval", min_conn_interval_units(mp, eff_spacing)))
        label = str(item.get("label", f"maxPeers={mp}"))
        if "rngRuns" in item:
            runs = [int(x) for x in item["rngRuns"]]
        elif "rngRun" in item:
            runs = [int(item["rngRun"])]
        else:
            runs = list(RNG_RUNS)
        out.append(Case(mp, ci, label, runs))

    return out


def run_cmd(args: Sequence[str], cwd: Path) -> Tuple[int, str]:
    proc = subprocess.run(args, cwd=str(cwd), check=False, text=True, capture_output=True)
    return proc.returncode, (proc.stdout + proc.stderr)


def parse_float(pattern: str, text: str) -> Optional[float]:
    m = re.search(pattern, text, re.MULTILINE)
    return float(m.group(1)) if m else None


def parse_int(pattern: str, text: str) -> Optional[int]:
    m = re.search(pattern, text, re.MULTILINE)
    return int(m.group(1)) if m else None


def parse_route_chain(text: str) -> str:
    m = re.search(r"Route chain from src=.*?:\s*(.+)$", text, re.MULTILINE)
    return m.group(1).strip() if m else "[missing]"


def parse_result(case: Case, rng_run: int, raw: str, raw_cmd: str) -> Result:
    return Result(
        label=case.label,
        rng_run=rng_run,
        max_peers=case.max_peers,
        conn_interval_units=case.conn_interval_units,
        conn_interval_ms=parse_float(r"connInterval_ms=([0-9.]+)", raw),
        tx_window_ms=parse_float(r"txWindow_ms=([0-9.]+)", raw),
        pdr_pct=parse_float(r"PDR\s*:\s*([0-9.]+)%", raw),
        avg_owd_ms=parse_float(r"Avg OWD\s*:\s*([0-9.]+)\s*ms", raw),
        avg_hops=parse_float(r"Avg hops\s*:\s*([0-9.]+)", raw),
        pkts_tx=parse_int(r"Pkts sent\s*:\s*([0-9]+)", raw),
        pkts_rx=parse_int(r"Pkts delivered\s*:\s*([0-9]+)", raw),
        ble_tx_win_skip=parse_int(r"BLE txWinSkip\s*:\s*([0-9]+)", raw),
        route_chain=parse_route_chain(raw),
        raw_cmd=raw_cmd,
    )


def fmt(v: object) -> str:
    if v is None:
        return "NA"
    if isinstance(v, float):
        return f"{v:.1f}"
    return str(v)


def print_summary(results: List[Result]) -> None:
    headers = [
        "label",
        "rngRun",
        "maxPeers",
        "CI_units",
        "CI_ms",
        "txWin_ms",
        "PDR_%",
        "OWD_ms",
        "hops",
        "txWinSkip",
        "noRoute",
        "route",
    ]
    rows = [
        [
            r.label,
            fmt(r.rng_run),
            fmt(r.max_peers),
            fmt(r.conn_interval_units),
            fmt(r.conn_interval_ms),
            fmt(r.tx_window_ms),
            fmt(r.pdr_pct),
            fmt(r.avg_owd_ms),
            fmt(r.avg_hops),
            fmt(r.ble_tx_win_skip),
            "1" if is_no_route_result(r) else "0",
            r.route_chain,
        ]
        for r in results
    ]

    col_w = [len(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            col_w[i] = max(col_w[i], len(cell))

    def line(cells: Sequence[str]) -> str:
        return " | ".join(cell.ljust(col_w[i]) for i, cell in enumerate(cells))

    print("\nTest Summary")
    print(line(headers))
    print("-+-".join("-" * w for w in col_w))
    for row in rows:
        print(line(row))


def print_no_route_probability(results: List[Result]) -> None:
    # Aggregate by (label, maxPeers, CI) across multiple rng runs.
    groups = {}
    for r in results:
        key = (r.label, r.max_peers, r.conn_interval_units)
        if key not in groups:
            groups[key] = {"total": 0, "no_route": 0}
        groups[key]["total"] += 1
        if is_no_route_result(r):
            groups[key]["no_route"] += 1

    headers = ["label", "maxPeers", "CI_units", "runs", "noRouteRuns", "noRouteProb_%"]
    rows = []
    for (label, max_peers, ci_units), stat in sorted(groups.items(), key=lambda x: x[0][1], reverse=True):
        total = stat["total"]
        no_route = stat["no_route"]
        prob = 100.0 * no_route / total if total > 0 else 0.0
        rows.append([
            label,
            str(max_peers),
            str(ci_units),
            str(total),
            str(no_route),
            f"{prob:.1f}",
        ])

    col_w = [len(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            col_w[i] = max(col_w[i], len(cell))

    def line(cells: Sequence[str]) -> str:
        return " | ".join(cell.ljust(col_w[i]) for i, cell in enumerate(cells))

    print("\nNo-Route Probability By Case")
    print(line(headers))
    print("-+-".join("-" * w for w in col_w))
    for row in rows:
        print(line(row))


def write_csv(results: List[Result], out_path: Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("w", encoding="utf-8") as f:
        f.write(
            "label,rngRun,maxPeers,connIntervalUnits,connIntervalMs,txWindowMs,pdrPct,avgOwdMs,avgHops,pktsTx,pktsRx,bleTxWinSkip,noRoute,routeChain,command\n"
        )
        for r in results:
            vals = [
                r.label,
                str(r.rng_run),
                str(r.max_peers),
                str(r.conn_interval_units),
                "" if r.conn_interval_ms is None else f"{r.conn_interval_ms:.3f}",
                "" if r.tx_window_ms is None else f"{r.tx_window_ms:.3f}",
                "" if r.pdr_pct is None else f"{r.pdr_pct:.3f}",
                "" if r.avg_owd_ms is None else f"{r.avg_owd_ms:.3f}",
                "" if r.avg_hops is None else f"{r.avg_hops:.3f}",
                "" if r.pkts_tx is None else str(r.pkts_tx),
                "" if r.pkts_rx is None else str(r.pkts_rx),
                "" if r.ble_tx_win_skip is None else str(r.ble_tx_win_skip),
                "1" if is_no_route_result(r) else "0",
                r.route_chain.replace(",", ";"),
                r.raw_cmd.replace(",", " "),
            ]
            f.write(",".join(vals) + "\n")


def main() -> None:
    cases = build_cases()
    eff_spacing = quantize_spacing_us(EVENT_SPACING_US)

    print("Running non-Biribiri maxPeers tests")
    print(f"NS3_DIR={NS3_DIR}")
    print(f"event_len_us={MAX_CONN_EVENT_LEN_US}, requested_spacing_us={EVENT_SPACING_US}, effective_spacing_us={eff_spacing}")
    print(f"cases={len(cases)}\n")

    results: List[Result] = []

    for c in cases:
        print(f"[case] {c.label}: maxPeers={c.max_peers}, CI_units={c.conn_interval_units}, rngRuns={c.rng_runs}")
        for rr in c.rng_runs:
            sim_args = [
                f"--routing={ROUTING}",
                "--biri-biri=0",
                f"--simTime={SIM_TIME_S}",
                f"--nNodes={N_NODES}",
                f"--area={AREA_M}",
                f"--linkRange={LINK_RANGE_M}",
                f"--noLoss={NO_LOSS}",
                f"--relayMove={RELAY_MOVE}",
                f"--packetSize={PACKET_SIZE}",
                f"--connInterval={c.conn_interval_units}",
                f"--maxPeers={c.max_peers}",
                f"--txWindowMs={MAX_CONN_EVENT_LEN_US / 1000.0}",
                f"--RngSeed={RNG_SEED}",
                f"--RngRun={rr}",
            ]

            scenario = f"{TARGET} " + " ".join(shlex.quote(a) for a in sim_args)
            cmd = ["./ns3", "run", scenario]
            pretty_cmd = " ".join(shlex.quote(x) for x in cmd)

            print(f"  [run] rngRun={rr}")
            rc, raw = run_cmd(cmd, NS3_DIR)

            res = parse_result(c, rr, raw, pretty_cmd)
            results.append(res)

            if rc != 0:
                # Show short actionable context instead of silent NAs.
                first_lines = "\n".join(raw.splitlines()[:6])
                print(f"      command failed (exit={rc})")
                if first_lines:
                    print("      " + first_lines.replace("\n", "\n      "))

            status = "ok" if (res.pdr_pct or 0.0) > 0 else "no-route-or-drop"
            print(
                f"      PDR={fmt(res.pdr_pct)}% OWD={fmt(res.avg_owd_ms)}ms hops={fmt(res.avg_hops)} "
                f"skip={fmt(res.ble_tx_win_skip)} status={status}"
            )

    print_summary(results)
    print_no_route_probability(results)

    if OUTPUT_CSV is not None:
        out_path = OUTPUT_CSV if OUTPUT_CSV.is_absolute() else (NS3_DIR / OUTPUT_CSV)
        write_csv(results, out_path)
        print(f"\nSaved CSV: {out_path}")


if __name__ == "__main__":
    main()
