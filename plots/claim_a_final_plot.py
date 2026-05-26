#!/usr/bin/env python3
"""Plot Claim A: BFS connectivity vs maxPeers (consistent methodology).

Data source: claim_a_bfs_raw.txt
Tool:        ns3-dev-connectivity_check-optimized
Method:      BFS reachability on the link graph (no routing protocol).
Topology:    50 nodes, 100x100m, linkRange=50m, my-ble-test.cc placement.
Seeds:       1-10 per maxPeers (rngSeed=1, rngRun=1..10).
"""
import os
import re

import matplotlib.pyplot as plt
import numpy as np

RAW = "/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_a_bfs_raw.txt"
OUT = "/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_a_final.png"

pattern = re.compile(
    r"CONN maxPeers=(\d+) seed=(\d+) connected=(\d+) links=(\d+)"
)

records = []
with open(RAW) as f:
    for line in f:
        m = pattern.search(line)
        if not m:
            continue
        records.append({
            "mp":   int(m.group(1)),
            "seed": int(m.group(2)),
            "conn": int(m.group(3)),
            "links": int(m.group(4)),
        })

mps = sorted({r["mp"] for r in records})
pct = []
avg_links = []
n_seeds = []
for mp in mps:
    rows = [r for r in records if r["mp"] == mp]
    pct.append(100.0 * sum(r["conn"] for r in rows) / len(rows))
    avg_links.append(np.mean([r["links"] for r in rows]))
    n_seeds.append(len(rows))

fig, ax = plt.subplots(figsize=(9, 5.5))
ax.plot(mps, pct, "b-o", markersize=9, linewidth=2,
        label="BFS connectivity (10 seeds)")
ax.axhline(y=100, color="red", linestyle="--", linewidth=1.5,
           label="100% target")

for mp, p, lk in zip(mps, pct, avg_links):
    ax.annotate(f"{p:.0f}%\n({lk:.0f} links)", (mp, p),
                textcoords="offset points", xytext=(0, 10),
                ha="center", fontsize=9)

ax.set_xlabel("maxPeers (max BLE connections per node)")
ax.set_ylabel("BFS connectivity (% of 10 seeds with node 0 -> node 49 path)")
ax.set_title("BLE Mesh BFS Connectivity vs maxPeers "
             "(50 nodes, area=100m, linkRange=50m)")
ax.set_xticks(mps)
ax.set_ylim(-5, 115)
ax.grid(True, alpha=0.3)
ax.legend(loc="lower right")

# Subtitle / note
fig.text(0.5, 0.92,
         "Topology reachability -- independent of routing protocol",
         ha="center", fontsize=10, style="italic", color="dimgray")

plt.tight_layout(rect=[0, 0, 1, 0.93])
plt.savefig(OUT, dpi=150)
print(f"Saved {OUT}")

# Also print the aggregate table for inclusion in the markdown summary.
print()
print(f"{'mp':>3} {'connected/total':>15} {'%':>6} {'avg_links':>10}")
for mp, p, lk, n in zip(mps, pct, avg_links, n_seeds):
    nconn = int(round(p * n / 100))
    print(f"{mp:>3} {f'{nconn}/{n}':>15} {p:>5.0f}% {lk:>10.1f}")
