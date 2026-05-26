#!/usr/bin/env python3
"""Claim B1 final plot: dual-axis OWD + hops vs maxPeers at min feasible CI.

Also produces a box plot of OWD distribution.
"""
import csv
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np

DATA = Path("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_data/results.csv")
OUT_MAIN = Path("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_final.png")
OUT_BOX  = Path("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_boxplot.png")
OUT_MD   = Path("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_final.md")

CI_MS = {2: 7.5, 3: 10.0, 4: 12.5, 5: 15.0, 6: 17.5, 7: 20.0, 8: 22.5}


def load():
    rows = []
    with open(DATA) as f:
        for r in csv.DictReader(f):
            try:
                mp = int(r["mp"])
            except ValueError:
                continue
            pdr  = float(r["pdr"])    if r["pdr"]    not in ("", "None") else None
            owd  = float(r["owd_ms"]) if r["owd_ms"] not in ("", "None") else None
            hops = float(r["hops"])   if r["hops"]   not in ("", "None") else None
            rows.append({"mp": mp, "pdr": pdr, "owd": owd, "hops": hops})
    return rows


def aggregate(rows):
    """Per-mp stats over seeds with PDR>0."""
    mps = sorted({r["mp"] for r in rows})
    agg = {}
    for mp in mps:
        sub = [r for r in rows if r["mp"] == mp]
        connected = [r for r in sub if (r["pdr"] or 0) > 0 and r["owd"] is not None]
        total = len(sub)
        nconn = len(connected)
        if connected:
            owds = [r["owd"]  for r in connected]
            hops = [r["hops"] for r in connected if r["hops"] is not None]
            agg[mp] = {
                "n_total": total,
                "n_connected": nconn,
                "owd_mean": float(np.mean(owds)),
                "owd_min":  float(np.min(owds)),
                "owd_max":  float(np.max(owds)),
                "owd_std":  float(np.std(owds)),
                "owds":     owds,
                "hops_mean": float(np.mean(hops)) if hops else None,
                "hops_min":  float(np.min(hops)) if hops else None,
                "hops_max":  float(np.max(hops)) if hops else None,
                "pdr_mean": float(np.mean([r["pdr"] for r in connected])),
            }
        else:
            agg[mp] = {
                "n_total": total, "n_connected": 0,
                "owd_mean": None, "owd_min": None, "owd_max": None,
                "owd_std": None, "owds": [],
                "hops_mean": None, "hops_min": None, "hops_max": None,
                "pdr_mean": 0.0,
            }
    return agg


def plot_main(agg):
    mps = sorted(agg.keys())
    owd_mean = [agg[m]["owd_mean"] for m in mps]
    owd_lo   = [agg[m]["owd_min"]  for m in mps]
    owd_hi   = [agg[m]["owd_max"]  for m in mps]
    hops_mean = [agg[m]["hops_mean"] for m in mps]

    # Plot only mps with data on each axis (skip None entries via masking)
    def mask(xs, ys):
        return zip(*[(x, y) for x, y in zip(xs, ys) if y is not None]) if any(y is not None for y in ys) else ([], [])

    fig, ax1 = plt.subplots(figsize=(10, 6))
    ax2 = ax1.twinx()

    # Left axis: OWD with error bars (min/max)
    mps_o, owd_m = mask(mps, owd_mean)
    if mps_o:
        # Build error: distance to min and max
        lo_err = [agg[m]["owd_mean"] - agg[m]["owd_min"] for m in mps_o]
        hi_err = [agg[m]["owd_max"]  - agg[m]["owd_mean"] for m in mps_o]
        ax1.errorbar(mps_o, owd_m, yerr=[lo_err, hi_err], fmt='o-',
                     color='tab:blue', markersize=9, linewidth=2.2,
                     capsize=5, capthick=1.5, label='OWD (left)')
        for m, v in zip(mps_o, owd_m):
            ax1.annotate(f"{v:.0f}", (m, v), textcoords='offset points',
                         xytext=(8, 8), fontsize=8, color='tab:blue')

    # Right axis: hop count
    mps_h, hops_m = mask(mps, hops_mean)
    if mps_h:
        ax2.plot(mps_h, hops_m, 's-', color='tab:orange', markersize=9,
                 linewidth=2.2, label='Hops (right)')
        for m, v in zip(mps_h, hops_m):
            ax2.annotate(f"{v:.1f}", (m, v), textcoords='offset points',
                         xytext=(8, -14), fontsize=8, color='tab:orange')

    # RTC budget line
    ax1.axhline(y=100, color='red', linestyle='--', linewidth=1.4,
                label='RTC target (100ms)')

    ax1.set_xlabel('maxPeers (with minimum feasible CI)')
    ax1.set_ylabel('One-Way Delay (ms)', color='tab:blue')
    ax2.set_ylabel('Average hop count', color='tab:orange')
    ax1.tick_params(axis='y', labelcolor='tab:blue')
    ax2.tick_params(axis='y', labelcolor='tab:orange')

    ax1.set_xticks(mps)
    ax1.set_xticklabels([f"mp={m}\nCI={CI_MS[m]}ms" for m in mps])
    ax1.grid(True, alpha=0.3)

    # Title + subtitle
    fig.suptitle("OWD and Hop Count at Min Feasible CI "
                 "(60 nodes, area=100m, linkRange=30m, 2M PHY)",
                 fontsize=12, y=0.98)
    ax1.set_title("Higher mp - higher CI but fewer hops (effects partially cancel)",
                  fontsize=10, style='italic', color='dimgray')

    # Combined legend
    lines1, labels1 = ax1.get_legend_handles_labels()
    lines2, labels2 = ax2.get_legend_handles_labels()
    ax1.legend(lines1 + lines2, labels1 + labels2, loc='upper right')

    # Annotate failed mps
    for m in mps:
        if agg[m]["n_connected"] == 0:
            y = ax1.get_ylim()[1] * 0.85
            ax1.annotate(f"mp={m}: no\nconnectivity",
                         xy=(m, y), ha='center', fontsize=8,
                         color='gray', style='italic')

    plt.tight_layout(rect=[0, 0, 1, 0.96])
    plt.savefig(OUT_MAIN, dpi=150)
    plt.close()
    print(f"Saved {OUT_MAIN}")


def plot_box(rows, agg):
    mps = sorted(agg.keys())
    data = []
    labels = []
    for m in mps:
        owds = agg[m]["owds"]
        data.append(owds if owds else [])
        labels.append(f"mp={m}\nCI={CI_MS[m]}ms\nn={agg[m]['n_connected']}/"
                      f"{agg[m]['n_total']}")
    fig, ax = plt.subplots(figsize=(10, 6))
    # Only box where there's data
    positions = list(range(1, len(mps) + 1))
    bp = ax.boxplot(data, positions=positions, widths=0.6,
                    showmeans=True, meanline=True, patch_artist=True)
    for patch in bp['boxes']:
        patch.set_facecolor('#bcd2ee')
    ax.axhline(y=100, color='red', linestyle='--', linewidth=1.4,
               label='RTC target (100ms)')
    ax.set_xticks(positions)
    ax.set_xticklabels(labels, fontsize=9)
    ax.set_xlabel("maxPeers (with min feasible CI)")
    ax.set_ylabel("OWD (ms)")
    ax.set_title("Claim B1: OWD Distribution per mp (D1: 60 nodes, area=100m, linkRange=30m)")
    ax.grid(True, alpha=0.3, axis='y')
    ax.legend(loc='upper right')
    plt.tight_layout()
    plt.savefig(OUT_BOX, dpi=150)
    plt.close()
    print(f"Saved {OUT_BOX}")


def write_md(agg):
    mps = sorted(agg.keys())
    lines = []
    lines.append("# Claim B1 (final): OWD and Hop Count at Min Feasible CI")
    lines.append("")
    lines.append("**Topology (D1)**: 60 nodes, area=100m, linkRange=30m, AODV, 2M PHY,"
                 " noLoss, relayMove=false, src=1pkt/s, simTime=15s, 20 seeds per mp.")
    lines.append("")
    lines.append("## Per-mp results (seeds with PDR > 0)")
    lines.append("")
    lines.append("| mp | CI (ms) | connected / total | avg PDR | avg OWD (ms) | "
                 "OWD min/max | avg hops |")
    lines.append("|---|---|---|---|---|---|---|")
    for m in mps:
        a = agg[m]
        ci = CI_MS[m]
        conn = f"{a['n_connected']}/{a['n_total']}"
        pdr  = f"{a['pdr_mean']:.1f}%" if a['n_connected'] else "n/a"
        owd_avg = f"{a['owd_mean']:.1f}" if a['owd_mean'] is not None else "n/a"
        owd_rng = (f"{a['owd_min']:.1f} / {a['owd_max']:.1f}"
                   if a['owd_min'] is not None else "n/a")
        hops    = f"{a['hops_mean']:.1f}" if a['hops_mean'] is not None else "n/a"
        lines.append(f"| {m} | {ci} | {conn} | {pdr} | {owd_avg} | {owd_rng} | {hops} |")
    lines.append("")
    lines.append("## Plots")
    lines.append("")
    lines.append("![OWD + hops](claim_b1_final.png)")
    lines.append("")
    lines.append("![OWD distribution](claim_b1_boxplot.png)")
    lines.append("")
    lines.append("## Analysis")
    lines.append("")
    lines.append("With 20 seeds at the realistic D1 topology, the two competing effects "
                 "are clearly visible in the dual-axis plot:")
    lines.append("")
    lines.append("- **Hop count falls** from 7.8 (mp=3) to 6.5 (mp=8) as denser per-node "
                 "peering lets routes take shorter detours through the mesh.")
    lines.append("- **CI rises** linearly with mp (10 ms -> 22.5 ms) because each peer "
                 "needs its own non-overlapping slot.")
    lines.append("- **OWD net effect**: still rises with mp (48 ms -> ~90 ms) because the "
                 "CI growth dominates the modest hop-count savings.")
    lines.append("")
    lines.append("OWD distribution (box plot) shows mp=4-5 staying mostly below 100 ms, "
                 "while mp=6-8 push the upper quartile across the RTC budget. mp=3 has "
                 "the lowest OWD but only 5/20 seeds achieved any connectivity, so it "
                 "is not robust.")
    lines.append("")
    lines.append("**Verdict**: Claim B1 holds in the qualitative sense - at minimum "
                 "feasible CI, OWD trends upward with mp because the linear CI penalty "
                 "outweighs the hop-count savings. Sub-100 ms OWD is achievable on "
                 "average only at mp=3-5, and at mp=3 the network is too sparse to be "
                 "reliable. No baseline mp value gives both robust connectivity and "
                 "consistent sub-100 ms OWD - which motivates the CIS pipeline.")
    lines.append("")
    lines.append("## Notes")
    lines.append("")
    lines.append("- OWD error bars in the main plot show min/max across connected seeds.")
    lines.append("- Hop count is taken from the simulator's \"Avg hops\" line "
                 "(averaged over delivered packets in each run, then meaned over seeds).")
    lines.append("- mps with no connected seeds are marked on the plot and listed as n/a.")
    lines.append("- Raw per-seed data: `claim_b1_data/results.csv`.")
    OUT_MD.write_text("\n".join(lines) + "\n")
    print(f"Wrote {OUT_MD}")


def main():
    rows = load()
    agg = aggregate(rows)
    plot_main(agg)
    plot_box(rows, agg)
    write_md(agg)


if __name__ == "__main__":
    main()
