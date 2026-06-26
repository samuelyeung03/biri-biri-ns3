#!/usr/bin/env python3
import argparse
import csv
import math
import re
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUT = ROOT / "plots" / "two_hop_hw_calibration_nsdi_20260623"

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - DATA_START_S - STOP_MARGIN_S

CONFIGS = [
    {"ci_units": 6, "ci_ms": 7.5, "tx_window_ms": 3.0},
    {"ci_units": 12, "ci_ms": 15.0, "tx_window_ms": 5.0},
    {"ci_units": 20, "ci_ms": 25.0, "tx_window_ms": 5.0},
    {"ci_units": 24, "ci_ms": 30.0, "tx_window_ms": 10.0},
]

PAYLOADS = [200, 244]

# Hardware means copied from biri-biri/experiments/plots_throughput/summary_table.txt.
HW_KBPS = {
    (6, 200): 426.2,
    (6, 244): 448.3,
    (12, 200): 476.3,
    (12, 244): 529.4,
    (20, 200): 426.7,
    (20, 244): 447.5,
    (24, 200): 476.1,
    (24, 244): 512.0,
}

PATTERNS = {
    "config": re.compile(r"totalPktSz=(\d+).*?BLE_MTU=(\d+)"),
    "bp": re.compile(r"\[config\] bpWatermark=(\d+) auto=(\d+) eventWindow_us=(\d+)"),
    "route": re.compile(r"Route chain from src=.*"),
    "sent": re.compile(r"Pkts sent\s+:\s+(\d+)"),
    "delivered": re.compile(r"Pkts delivered:\s+(\d+)"),
    "pdr": re.compile(r"PDR\s+:\s+([0-9.]+)%"),
    "owd": re.compile(r"Avg OWD\s+:\s+([0-9.]+) ms"),
    "owd_tail": re.compile(
        r"OWD tail\s+:\s+median=([0-9.]+) ms p95=([0-9.]+) ms "
        r"p99=([0-9.]+) ms max=([0-9.]+) ms"
    ),
    "deadlines": re.compile(r"OWD deadlines\s+:\s+le100=(\d+) le150=(\d+) le300=(\d+)"),
    "tx_drop": re.compile(r"BLE txDrop\s+:\s+(\d+)"),
    "rx_err": re.compile(r"BLE rxErr\s+:\s+(\d+)"),
    "relay_drops": re.compile(r"App relay-drops:\s+(\d+)"),
    "busy": re.compile(r"CIG busy-miss\s+:\s+(\d+) events"),
    "expired": re.compile(r"CIG expired\s+:\s+(\d+) events"),
    "cig_hops": re.compile(r"CIG active\s+:\s+(\d+) hops"),
}


def parse_output(text):
    row = {}
    for key, pattern in PATTERNS.items():
        match = pattern.search(text)
        if not match:
            continue
        if key == "config":
            row["total_controller_pdu_B"] = int(match.group(1))
            row["ble_mtu_B"] = int(match.group(2))
        elif key == "bp":
            row["bp_watermark"] = int(match.group(1))
            row["auto_watermark"] = int(match.group(2))
            row["event_window_us"] = int(match.group(3))
        elif key == "route":
            row["route"] = match.group(0)
        elif key == "owd_tail":
            row["owd_median_ms"] = float(match.group(1))
            row["owd_p95_ms"] = float(match.group(2))
            row["owd_p99_ms"] = float(match.group(3))
            row["owd_max_ms"] = float(match.group(4))
        elif key == "deadlines":
            row["owd_le100"] = int(match.group(1))
            row["owd_le150"] = int(match.group(2))
            row["owd_le300"] = int(match.group(3))
        elif key == "pdr":
            row["pdr_pct"] = float(match.group(1))
        elif key == "owd":
            row["avg_owd_ms"] = float(match.group(1))
        else:
            row[key] = int(match.group(1))
    return row


def ns3_args(cfg, payload):
    return [
        "scratch/my-ble-test",
        "--topology=chain2",
        "--nNodes=3",
        "--routing=1",
        "--phyMode=2M",
        "--noLoss=true",
        "--connInterval=200",
        f"--postRouteCi={cfg['ci_units']}",
        "--biri-biri=true",
        "--fastIso=true",
        "--saturate=true",
        f"--packetSize={payload}",
        f"--txWindowMs={cfg['tx_window_ms']}",
        f"--simTime={int(SIM_TIME_S)}",
        f"--dataStartTime={DATA_START_S}",
        f"--sourceStopMargin={STOP_MARGIN_S}",
        "--maxPeers=2",
        "--anim=false",
        "--relayMove=false",
    ]


def run_one(cfg, payload, out_dir, timeout_s):
    label = f"ci{cfg['ci_units']:02d}_payload{payload}"
    cmd = ["./ns3", "run", " ".join(ns3_args(cfg, payload))]
    print(f"running {label}", flush=True)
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

    log_path = out_dir / f"{label}.log"
    log_path.write_text(text)

    row = {
        "ci_units": cfg["ci_units"],
        "ci_ms": cfg["ci_ms"],
        "payload_B": payload,
        "tx_window_ms": cfg["tx_window_ms"],
        "status": status,
        "log": str(log_path.relative_to(ROOT)),
        "hardware_rx_kbps": HW_KBPS.get((cfg["ci_units"], payload), math.nan),
        "command": " ".join(cmd),
    }
    row.update(parse_output(text))
    row.setdefault("sent", 0)
    row.setdefault("delivered", 0)
    row.setdefault("pdr_pct", 0.0)
    row.setdefault("relay_drops", 0)
    row.setdefault("tx_drop", 0)
    row.setdefault("rx_err", 0)
    row.setdefault("busy", 0)
    row.setdefault("expired", 0)
    row.setdefault("cig_hops", 0)
    row.setdefault("total_controller_pdu_B", math.nan)
    row.setdefault("ble_mtu_B", math.nan)
    row.setdefault("avg_owd_ms", math.nan)
    row.setdefault("owd_p99_ms", math.nan)
    row.setdefault("owd_le100", 0)
    row.setdefault("owd_le150", 0)
    row.setdefault("owd_le300", 0)
    row["sim_kbps"] = row["delivered"] * payload * 8 / ACTIVE_S / 1000
    sent = row["sent"]
    for deadline_ms in (100, 150, 300):
        count = row[f"owd_le{deadline_ms}"]
        row[f"owd_le{deadline_ms}_sent_pct"] = math.nan if sent == 0 else count / sent * 100
    row["within_mtu"] = (
        False
        if math.isnan(row["total_controller_pdu_B"]) or math.isnan(row["ble_mtu_B"])
        else row["total_controller_pdu_B"] <= row["ble_mtu_B"]
    )
    hw = row["hardware_rx_kbps"]
    row["sim_minus_hw_pct"] = math.nan if math.isnan(hw) or hw == 0 else (row["sim_kbps"] - hw) / hw * 100
    row["calibration_status"] = "yes" if row["within_mtu"] and row["delivered"] > 0 else "no-model-limit"
    return row


def write_csv(rows, out_dir):
    keys = [
        "ci_units",
        "ci_ms",
        "payload_B",
        "tx_window_ms",
        "status",
        "sent",
        "delivered",
        "pdr_pct",
        "sim_kbps",
        "hardware_rx_kbps",
        "sim_minus_hw_pct",
        "avg_owd_ms",
        "owd_p99_ms",
        "owd_le100",
        "owd_le100_sent_pct",
        "owd_le150",
        "owd_le150_sent_pct",
        "owd_le300",
        "owd_le300_sent_pct",
        "relay_drops",
        "tx_drop",
        "rx_err",
        "busy",
        "expired",
        "cig_hops",
        "total_controller_pdu_B",
        "ble_mtu_B",
        "within_mtu",
        "calibration_status",
        "log",
        "route",
        "command",
    ]
    with (out_dir / "summary.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in rows:
            writer.writerow({key: row.get(key, "") for key in keys})


def fmt(value, suffix="", digits=1):
    if value is None or (isinstance(value, float) and math.isnan(value)):
        return "n/a"
    return f"{value:.{digits}f}{suffix}"


def write_readme(rows, out_dir):
    lines = [
        "# Two-Hop Hardware Calibration Sweep",
        "",
        "Generated by `plots/run_2hop_hw_calibration.py` from `scratch/my-ble-test`.",
        "Fixture: `topology=chain2`, 3 nodes, AODV, Biri-Biri path pipeline, 2M PHY, noLoss, global CI 250 ms, route-scoped `postRouteCi` matching the hardware CI, ACK/NESN-gated drain-matched source, simTime 60 s, dataStart 3 s, sourceStopMargin 2 s.",
        "",
        "Goodput uses delivered application payload bytes divided by the 55 s active send window, matching the paper's plot-script convention.",
        "",
        "| CI | Payload | Delivered/Sent | PDR | Sim kbps | HW kbps | Delta vs HW | OWD avg/p99 | <=150 ms / sent | <=300 ms / sent | PDU/MTU | Relay drops | Status |",
        "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for row in sorted(rows, key=lambda r: (r["ci_units"], r["payload_B"])):
        lines.append(
            "| "
            f"{row['ci_ms']:.1f} ms | {row['payload_B']} B | "
            f"{row['delivered']}/{row['sent']} | {row['pdr_pct']:.1f}% | "
            f"{row['sim_kbps']:.1f} | {row['hardware_rx_kbps']:.1f} | "
            f"{fmt(row['sim_minus_hw_pct'], '%', 1)} | "
            f"{fmt(row['avg_owd_ms'], ' ms', 1)}/{fmt(row['owd_p99_ms'], ' ms', 1)} | "
            f"{fmt(row['owd_le150_sent_pct'], '%', 1)} | "
            f"{fmt(row['owd_le300_sent_pct'], '%', 1)} | "
            f"{row['total_controller_pdu_B']}/{row['ble_mtu_B']} | "
            f"{row['relay_drops']} | {row['calibration_status']} |"
        )

    valid = [r for r in rows if r["calibration_status"] == "yes"]
    invalid = [r for r in rows if r["calibration_status"] != "yes"]
    max_abs_delta = max(abs(r["sim_minus_hw_pct"]) for r in valid) if valid else math.nan
    lines += [
        "",
        "## Interpretation",
        "",
        f"- The 200 B rows are the valid current calibration points; their maximum absolute simulator-vs-hardware difference is {fmt(max_abs_delta, '%', 1)} using the hardware mean as denominator.",
        "- The 244 B rows are not valid calibration points in the current scratch fixture because the printed controller PDU size is 285 B, above the printed 255 B BLE MTU. The simulator therefore drops at the app relay instead of exercising hardware-style fragmentation/reassembly.",
        "- Deadline percentages use simulator sent packets as the denominator, matching the generated-packet freshness accounting used in the dense-mesh admission and RF-stress audits.",
        "- This artifact supports using the simulator as a two-hop controller-drain anchor for 200 B packets, but it does not validate 244 B fragmentation or dense-mesh RF behavior.",
        "",
        "Detailed rows are in `summary.csv`; raw simulator logs are the `ci*_payload*.log` files.",
    ]
    (out_dir / "README.md").write_text("\n".join(lines) + "\n")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out-dir", default=str(DEFAULT_OUT.relative_to(ROOT)))
    parser.add_argument("--timeout-s", type=int, default=120)
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    out_dir = out_dir if out_dir.is_absolute() else ROOT / out_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    rows = []
    for cfg in CONFIGS:
        for payload in PAYLOADS:
            rows.append(run_one(cfg, payload, out_dir, args.timeout_s))
    write_csv(rows, out_dir)
    write_readme(rows, out_dir)
    print(f"wrote {out_dir.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
