import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

# Baseline (postRouteCi=0): seed -> avg OWD (ms)
baseline_data = {
    2: 9053.3, 3: 1403.3, 7: 8703.3, 12: 8853.3, 13: 8878.3,
    15: 8878.3, 16: 8703.3, 18: 8678.3, 21: 1903.3, 22: 8753.3,
    23: 9178.3, 24: 8703.3, 25: 8678.3, 27: 8678.3, 28: 8703.3,
    30: 8903.3,
}

# Highway (postRouteCi=12, pathCI=15ms): seed -> avg OWD (ms)
highway_data = {
    2: 1303.3, 3: 1253.3, 7: 8528.3, 12: 8853.3, 13: 928.3,
    15: 9502.3, 16: 753.3, 18: 67.6, 21: 774.9, 22: 1053.3,
    23: 9278.3, 24: 8628.3, 25: 903.3, 27: 153.3, 28: 903.3,
    30: 1203.3,
}

common = sorted(set(baseline_data.keys()) & set(highway_data.keys()))
bl_vals = [baseline_data[s] for s in common]
hw_vals = [highway_data[s] for s in common]

bl_avg = np.mean(bl_vals)
bl_min = np.min(bl_vals)
bl_max = np.max(bl_vals)
hw_avg = np.mean(hw_vals)
hw_min = np.min(hw_vals)
hw_max = np.max(hw_vals)

improvement = (bl_avg - hw_avg) / bl_avg * 100

fig, ax = plt.subplots(figsize=(8, 6))

x = [0, 1]
avgs = [bl_avg, hw_avg]
yerr_low = [bl_avg - bl_min, hw_avg - hw_min]
yerr_high = [bl_max - bl_avg, hw_max - hw_avg]
colors = ['#d62728', '#2ca02c']
labels = ['Baseline\n(CI=250ms)', 'Highway\n(pathCI=15ms)']

bars = ax.bar(x, avgs, width=0.5, color=colors, edgecolor='black',
              yerr=[yerr_low, yerr_high], capsize=10, error_kw={'linewidth': 1.5})

ax.set_yscale('log')
ax.set_ylabel('Average One-Way Delay (ms)', fontsize=12)
ax.set_xticks(x)
ax.set_xticklabels(labels, fontsize=11)
ax.set_title('Highway at Battery-Saving CI (250ms global → 15ms on path)', fontsize=13)

ax.axhline(y=100, color='red', linestyle='--', linewidth=2, label='RTC budget (100ms)')
ax.legend(loc='upper right', fontsize=10)

ax.annotate(f'{improvement:.0f}% reduction\n(mean)',
            xy=(0.5, hw_avg), xytext=(0.5, (bl_avg * hw_avg)**0.5),
            fontsize=13, fontweight='bold', ha='center', color='#1a1a1a',
            arrowprops=dict(arrowstyle='->', color='#1a1a1a', lw=1.5))

ax.annotate(f'{bl_avg:.0f} ms', xy=(0, bl_avg), xytext=(0, bl_avg * 1.5),
            ha='center', fontsize=10, color='#d62728')
ax.annotate(f'{hw_avg:.0f} ms', xy=(1, hw_avg), xytext=(1, hw_avg * 0.4),
            ha='center', fontsize=10, color='#2ca02c')

ax.set_ylim(10, 50000)
ax.grid(axis='y', alpha=0.3, which='both')

n_seeds = len(common)
ax.text(0.02, 0.02, f'n={n_seeds} seeds (static topology, both deliver)\n'
        f'Config: 50 nodes, mp=4, CI=200 (250ms), area=100, linkRange=50, simTime=30',
        transform=ax.transAxes, fontsize=8.5, color='gray', va='bottom')

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim6_highci.png', dpi=150)
print(f"Baseline: mean={bl_avg:.1f}ms, min={bl_min:.1f}ms, max={bl_max:.1f}ms")
print(f"Highway:  mean={hw_avg:.1f}ms, min={hw_min:.1f}ms, max={hw_max:.1f}ms")
print(f"Mean improvement: {improvement:.1f}%")
print(f"Seeds used: {n_seeds} (common seeds: {common})")
