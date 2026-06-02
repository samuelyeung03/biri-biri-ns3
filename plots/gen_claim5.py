import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

seeds = list(range(1, 11))

baseline_owd = [103.5, 153.2, 148.5, 118.5, 103.5, None, 48.5, 123.2, 138.2, 78.2]
baseline_pdr = [100, 100, 100, 100, 100, 0, 100, 100, 100, 100]

highway_owd = [54.6, None, 74.7, None, None, None, 29.6, None, 61.0, None]
highway_pdr = [100, 0, 100, 0, 0, 0, 100, 0, 100, 0]

fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(12, 8), sharex=True)

x = np.arange(len(seeds))
width = 0.35

# OWD plot
b_owd = [v if v is not None else 0 for v in baseline_owd]
h_owd = [v if v is not None else 0 for v in highway_owd]

b_colors = ['red' if baseline_pdr[i] == 0 else 'steelblue' for i in range(10)]
h_colors = ['red' if highway_pdr[i] == 0 else 'seagreen' for i in range(10)]

bars1 = ax1.bar(x - width/2, b_owd, width, color=b_colors, label='Baseline (CI=30ms)')
bars2 = ax1.bar(x + width/2, h_owd, width, color=h_colors, label='Highway (CI=15ms)')

ax1.axhline(y=100, color='red', linestyle='--', linewidth=1.5, label='RTC budget (100ms)')
ax1.set_ylabel('OWD (ms)')
ax1.set_title('CI Reduction Highway (50 nodes, mp=4, CI=30ms->15ms on path)')
ax1.legend()
ax1.set_ylim(0, 180)

for i in range(10):
    if baseline_pdr[i] == 0:
        ax1.text(x[i] - width/2, 5, 'FAIL', ha='center', va='bottom', fontsize=7, color='white', fontweight='bold')
    if highway_pdr[i] == 0:
        ax1.text(x[i] + width/2, 5, 'FAIL', ha='center', va='bottom', fontsize=7, color='white', fontweight='bold')

# PDR plot
bars3 = ax2.bar(x - width/2, baseline_pdr, width, color='steelblue', label='Baseline PDR')
bars4 = ax2.bar(x + width/2, highway_pdr, width, color='seagreen', label='Highway PDR')
ax2.set_ylabel('PDR (%)')
ax2.set_xlabel('Seed')
ax2.set_xticks(x)
ax2.set_xticklabels(seeds)
ax2.set_ylim(0, 110)
ax2.legend()

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim5_highway.png', dpi=150)
print("Chart saved.")
