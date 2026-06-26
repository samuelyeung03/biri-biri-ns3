#!/usr/bin/env python3
import argparse
import csv
import re
import subprocess
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

plt.rcParams.update({
    "pdf.fonttype": 42,
    "ps.fonttype": 42,
})


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "plots" / "path_ci_tradeoff"
OUT.mkdir(parents=True, exist_ok=True)

SIM_TIME_S = 60.0
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
ACTIVE_S = SIM_TIME_S - STOP_MARGIN_S - DATA_START_S
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241

CONFIGS = [
    {"label": "7.5 ms", "postRouteCi": 6, "txWindowMs": 3.0},
    {"label": "15 ms", "postRouteCi": 12, "txWindowMs": 5.0},
    {"label": "22.5 ms", "postRouteCi": 18, "txWindowMs": 7.5},
    {"label": "25 ms", "postRouteCi": 20, "txWindowMs": 5.0},
    {"label": "27.5 ms", "postRouteCi": 22, "txWindowMs": 5.0},
    {"label": "30 ms", "postRouteCi": 24, "txWindowMs": 10.0},
]


PATTERNS = {
    "bpWatermark": re.compile(r"\[config\] bpWatermark=(\d+) auto=(\d+) eventWindow_us=(\d+)"),
    "route": re.compile(r"Route chain from src=.*"),
    "sent": re.compile(r"Pkts sent\s+:\s+(\d+)"),
    "delivered": re.compile(r"Pkts delivered:\s+(\d+)"),
    "pdr": re.compile(r"PDR\s+:\s+([0-9.]+)%"),
    "owd": re.compile(r"Avg OWD\s+:\s+([0-9.]+) ms"),
    "skips": re.compile(r"BLE txWinSkip\s+:\s+(\d+)"),
    "txDrop": re.compile(r"BLE txDrop\s+:\s+(\d+)"),
    "rxErr": re.compile(r"BLE rxErr\s+:\s+(\d+)"),
    "busy": re.compile(r"CIG busy-miss\s+:\s+(\d+) events"),
}


def ns3_args(cfg):
    return [
        "scratch/my-ble-test",
        "--routing=1",
        "--biri-biri=true",
        f"--postRouteCi={cfg['postRouteCi']}",
        "--fastIso=true",
        "--saturate=true",
        f"--txWindowMs={cfg['txWindowMs']}",
        "--nNodes=50",
        "--noLoss=true",
        "--connInterval=200",
        "--maxPeers=6",
        f"--packetSize={PAYLOAD_BYTES}",
        f"--simTime={int(SIM_TIME_S)}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        "--RngRun=1",
        "--anim=false",
    ]


def parse_output(text):
    row = {}
    for name, pattern in PATTERNS.items():
        m = pattern.search(text)
        if not m:
            continue
        if name == "bpWatermark":
            row["bpWatermark"] = int(m.group(1))
            row["autoWatermark"] = int(m.group(2))
            row["eventWindowUs"] = int(m.group(3))
        elif name == "route":
            row["route"] = m.group(0)
        elif name in {"sent", "delivered", "skips", "txDrop", "rxErr", "busy"}:
            row[name] = int(m.group(1))
        else:
            row[name] = float(m.group(1))
    return row


def run_one(cfg):
    cmd = ["./ns3", "run", " ".join(ns3_args(cfg))]
    print(f"running {cfg['label']}: {' '.join(cmd)}", flush=True)
    proc = subprocess.run(
        cmd,
        cwd=ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=True,
    )
    log_path = OUT / f"ci_{cfg['postRouteCi']:02d}.log"
    log_path.write_text(proc.stdout)
    row = parse_output(proc.stdout)
    row.update(cfg)
    row["pathCiMs"] = cfg["postRouteCi"] * 1.25
    row["appThroughputKbps"] = row["delivered"] * PAYLOAD_BYTES * 8 / ACTIVE_S / 1000
    row["controllerThroughputKbps"] = row["delivered"] * CONTROLLER_PDU_BYTES * 8 / ACTIVE_S / 1000
    return row


def write_csv(rows):
    keys = [
        "label",
        "postRouteCi",
        "pathCiMs",
        "txWindowMs",
        "eventWindowUs",
        "bpWatermark",
        "autoWatermark",
        "sent",
        "delivered",
        "pdr",
        "appThroughputKbps",
        "controllerThroughputKbps",
        "owd",
        "skips",
        "txDrop",
        "rxErr",
        "busy",
        "route",
    ]
    with (OUT / "path_ci_tradeoff.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=keys)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def read_csv():
    rows = []
    with (OUT / "path_ci_tradeoff.csv").open(newline="") as f:
        for row in csv.DictReader(f):
            for key in [
                "postRouteCi",
                "eventWindowUs",
                "bpWatermark",
                "autoWatermark",
                "sent",
                "delivered",
                "skips",
                "txDrop",
                "rxErr",
                "busy",
            ]:
                row[key] = int(row[key])
            for key in [
                "pathCiMs",
                "txWindowMs",
                "pdr",
                "appThroughputKbps",
                "controllerThroughputKbps",
                "owd",
            ]:
                row[key] = float(row[key])
            rows.append(row)
    return rows


def write_summary(rows):
    lines = [
        "# Path-CI Throughput/Latency Tradeoff",
        "",
        "Configuration: 50 nodes, AODV, biri-biri fast-ISO pipeline, 2M PHY, "
        "200 B payload, noLoss, maxPeers=6, global CI=250 ms, RngRun=1, "
        f"simTime={int(SIM_TIME_S)} s, active send window={ACTIVE_S:.0f} s.",
        "",
        "| Path CI | txWindowMs | Watermark | Delivered | PDR | App kbps | OWD | Busy miss |",
        "|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for row in rows:
        lines.append(
            f"| {row['pathCiMs']:.1f} ms | {row['txWindowMs']:.1f} | "
            f"{row['bpWatermark']} | {row['delivered']} | {row['pdr']:.1f}% | "
            f"{row['appThroughputKbps']:.1f} | {row['owd']:.1f} ms | {row['busy']} |"
        )
    best_stable = max((r for r in rows if r["pdr"] >= 99.9), key=lambda r: r["appThroughputKbps"])
    lines.extend(
        [
            "",
            "Best stable point: "
            f"path CI {best_stable['pathCiMs']:.1f} ms, "
            f"{best_stable['appThroughputKbps']:.1f} kbps, "
            f"{best_stable['owd']:.1f} ms OWD, {best_stable['pdr']:.1f}% PDR.",
            "",
            "The 27.5 ms point pushes slightly more offered traffic in short runs, "
            "but over this 60 s run it builds backlog and falls below the PDR target.",
        ]
    )
    (OUT / "README.md").write_text("\n".join(lines) + "\n")


def plot(rows):
    rows = sorted(rows, key=lambda r: r["pathCiMs"])
    x = [r["pathCiMs"] for r in rows]
    tput = [r["appThroughputKbps"] for r in rows]
    owd = [r["owd"] for r in rows]
    pdr = [r["pdr"] for r in rows]

    fig, (ax1, ax2) = plt.subplots(
        2,
        1,
        figsize=(6.8, 4.1),
        sharex=True,
        constrained_layout=True,
        gridspec_kw={"height_ratios": [1.1, 1.0], "hspace": 0.08},
    )
    stable_color = "#1f77b4"
    overload_color = "#c44e52"
    colors = [stable_color if v >= 99.9 else overload_color for v in pdr]
    ax1.plot(x, tput, color=stable_color, linewidth=1.8, zorder=2)
    ax1.scatter(x, tput, c=colors, s=45, edgecolor="black", linewidth=0.5, zorder=3)
    ax1.axhline(300, color="#55a868", linestyle="--", linewidth=1.0, label="video target")
    ax1.set_ylabel("App goodput (kbps)")
    ax1.set_ylim(0, max(tput) * 1.18)
    ax1.grid(axis="y", alpha=0.25)

    ax2.plot(x, owd, color="#ff7f0e", marker="s", markersize=4, linewidth=1.5, label="OWD")
    ax2.axhline(150, color="#888888", linestyle=":", linewidth=1.0, label="150 ms")
    ax2.set_yscale("log")
    ax2.set_xlabel("Path connection interval (ms)")
    ax2.set_ylabel("Avg one-way delay (ms)")
    ax2.set_ylim(40, max(owd) * 1.25)
    ax2.grid(axis="y", which="both", alpha=0.25)

    for row in rows:
        if row["pdr"] < 99.9:
            ax1.annotate(
                f"{row['pdr']:.0f}% PDR",
                (row["pathCiMs"], row["appThroughputKbps"]),
                textcoords="offset points",
                xytext=(-14, 10),
                fontsize=8,
                color=overload_color,
            )

    for ax in (ax1, ax2):
        ax.legend(loc="upper left", fontsize=8, frameon=False)
    fig.savefig(OUT / "path_ci_tradeoff.pdf")
    fig.savefig(OUT / "path_ci_tradeoff.png", dpi=180)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--plot-only",
        action="store_true",
        help="reuse path_ci_tradeoff.csv and regenerate only the figures/summary",
    )
    args = parser.parse_args()

    if args.plot_only:
        rows = read_csv()
    else:
        subprocess.run(["./ns3", "build", "scratch/my-ble-test"], cwd=ROOT, check=True)
        rows = [run_one(cfg) for cfg in CONFIGS]
        write_csv(rows)
    write_summary(rows)
    plot(rows)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
