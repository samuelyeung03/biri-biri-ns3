import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.patches import Patch

seeds = list(range(1, 11))

# Baseline: CI=48 (60ms global), postRouteCi=0, 20 nodes, maxPeers=4, 1M PHY, noLoss
baseline_owd = [5896.7, None, 3719.9, 7732.4, 8214.0, None, None, 1694.8, 3757.8, None]
baseline_pdr = [0.8, 0.0, 1.7, 0.8, 0.8, 0.0, 0.0, 4.9, 1.7, 0.0]

# Highway: CI=48 (60ms global), postRouteCi=12 (15ms on path), same config
highway_owd = [2798.3, 3388.2, None, None, None, None, None, 172.0, 2198.5, None]
highway_pdr = [3.0, 1.7, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 4.2, 0.0]

fig, ax = plt.subplots(figsize=(12, 6))
x = np.arange(len(seeds))
width = 0.35

for i in range(len(seeds)):
    b_val = baseline_owd[i] if baseline_owd[i] is not None else 0
    h_val = highway_owd[i] if highway_owd[i] is not None else 0
    b_color = 'red' if baseline_owd[i] is None else 'steelblue'
    h_color = 'darkred' if highway_owd[i] is None else 'seagreen'
    b_alpha = 0.3 if baseline_owd[i] is None else 1.0
    h_alpha = 0.3 if highway_owd[i] is None else 1.0
    ax.bar(x[i] - width/2, max(b_val, 150), width, color=b_color, alpha=b_alpha, edgecolor='black', linewidth=0.5)
    ax.bar(x[i] + width/2, max(h_val, 150), width, color=h_color, alpha=h_alpha, edgecolor='black', linewidth=0.5)

ax.axhline(y=100, color='red', linestyle='--', linewidth=1.5)

# Annotate reductions for paired seeds
for i in range(len(seeds)):
    if baseline_owd[i] is not None and highway_owd[i] is not None:
        red = (baseline_owd[i] - highway_owd[i]) / baseline_owd[i] * 100
        y_pos = max(baseline_owd[i], highway_owd[i]) + 300
        ax.annotate(f'-{red:.0f}%', xy=(x[i], y_pos), ha='center', fontsize=9, fontweight='bold', color='darkgreen')

ax.set_xlabel('Seed')
ax.set_ylabel('Average OWD (ms)')
ax.set_title('CI Reduction Highway: Before vs After\n(20 nodes, mp=4, 1M PHY, CI=60ms global, 15ms on path, noLoss, static)')
ax.set_xticks(x)
ax.set_xticklabels(seeds)

legend_elements = [Patch(facecolor='steelblue', edgecolor='black', label='Baseline (CI=60ms)'),
                   Patch(facecolor='seagreen', edgecolor='black', label='Highway (pathCI=15ms)'),
                   Patch(facecolor='red', alpha=0.3, edgecolor='black', label='Failed (PDR=0)'),
                   plt.Line2D([0], [0], color='red', linestyle='--', label='RTC budget (100ms)')]
ax.legend(handles=legend_elements, loc='upper right')
ax.set_ylim(0, 10000)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim5_highway.png', dpi=150)
print("Chart saved.")

reductions = []
for i in range(len(seeds)):
    if baseline_owd[i] is not None and highway_owd[i] is not None:
        red = (baseline_owd[i] - highway_owd[i]) / baseline_owd[i] * 100
        reductions.append((seeds[i], baseline_owd[i], highway_owd[i], red))
        print(f"  Seed {seeds[i]}: {baseline_owd[i]:.1f} -> {highway_owd[i]:.1f} ms ({red:.1f}% reduction)")

if reductions:
    avg_red = np.mean([r[3] for r in reductions])
    min_red = min(r[3] for r in reductions)
    max_red = max(r[3] for r in reductions)
    print(f"\n  Average reduction: {avg_red:.1f}%  Range: [{min_red:.1f}%, {max_red:.1f}%]")
