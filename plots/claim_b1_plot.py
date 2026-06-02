#!/usr/bin/env python3
import matplotlib.pyplot as plt
import numpy as np

# Results: seeds with PDR > 0, filtered to PDR in [50,105] for stable OWD
# mp=2: no connectivity (all seeds PDR=0)
# mp=3: seed1 PDR=5.3% (too low), seed3 PDR=47.9% OWD=1354.6ms
data = {
    3: [1354.6],
    4: [100.7, 41.5, 65.1],
    5: [101.3, 69.8, 64.9],
    6: [50.5, 476.8, 56.0],
    7: [81.7, 29.9, 81.6],
    8: [60.0, 82.6, 79.6, 37.3],
}

ci_map = {3: 10.0, 4: 12.5, 5: 15.0, 6: 17.5, 7: 20.0, 8: 22.5}

mps = sorted(data.keys())
avg_owds = [np.mean(data[mp]) for mp in mps]
ci_labels = [f"mp={mp}\nCI={ci_map[mp]}ms" for mp in mps]

fig, ax = plt.subplots(figsize=(9, 5))
ax.plot(mps, avg_owds, 'b-o', markersize=8, linewidth=2, label='Avg OWD (connected seeds)')
ax.axhline(y=100, color='red', linestyle='--', linewidth=1.5, label='RTC target (100ms)')

for mp, owd in zip(mps, avg_owds):
    ax.annotate(f'{owd:.0f}ms', (mp, owd), textcoords='offset points',
                xytext=(0, 10), ha='center', fontsize=8)

ax.set_xlabel('maxPeers (with minimum feasible CI)')
ax.set_ylabel('One-Way Delay (ms)')
ax.set_title('OWD at Minimum Feasible CI per maxPeers\n(50 nodes, AODV, 2M PHY)')
ax.set_xticks(mps)
ax.set_xticklabels(ci_labels)
ax.legend(loc='upper right')
ax.grid(True, alpha=0.3)
ax.set_ylim(bottom=0, top=max(avg_owds)*1.15)

ax.annotate('mp=2 (CI=7.5ms): No connectivity (partitioned)',
            xy=(3, max(avg_owds)*0.95), fontsize=9, color='gray',
            ha='left', style='italic')

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_owd_vs_mp.png', dpi=150)
print("Saved claim_b1_owd_vs_mp.png")
