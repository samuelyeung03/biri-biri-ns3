#!/usr/bin/env python3
import matplotlib.pyplot as plt
import numpy as np

mp = [2, 3, 4, 5, 6]
measured = [479.9, 319.8, 266.1, 159.7, 159.7]

# Theoretical: slotStep = (30000/mp // 1250)*1250, txWin = slotStep-250, PDUs = txWin//1248
ci_us = 30000
rt = 1248
theoretical = []
for m in mp:
    slot = (ci_us // m // 1250) * 1250
    txw = slot - 250
    pdus = txw // rt
    tput = pdus * 200 * 8 / 30.0
    theoretical.append(tput)

fig, ax = plt.subplots(figsize=(8, 5))
ax.plot(mp, measured, 'bo-', linewidth=2, markersize=8, label='Measured (backpressure)')
ax.plot(mp, theoretical, 'g^--', linewidth=1.5, markersize=7, label='Theoretical max')
ax.axhline(300, color='red', linestyle='--', linewidth=1.5, label='Video RTC target (300 kbps)')

ax.set_xlabel('maxPeers', fontsize=12)
ax.set_ylabel('Throughput (kbps)', fontsize=12)
ax.set_title('Per-Link Throughput vs maxPeers (CI=30ms, 200B, 2M PHY, backpressure)', fontsize=11)
ax.set_xticks(mp)
ax.set_ylim(0, 650)
ax.legend(fontsize=10)
ax.grid(True, alpha=0.3)

for i, (x, y) in enumerate(zip(mp, measured)):
    ax.annotate(f'{y:.0f}', (x, y), textcoords="offset points", xytext=(0, 10), ha='center', fontsize=9)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b2_throughput_vs_mp.png', dpi=150)
print("Saved plot.")
