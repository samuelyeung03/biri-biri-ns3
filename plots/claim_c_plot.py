import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

seeds = list(range(1, 11))

# Baseline PDR (all 100%)
baseline_pdr = [100.0] * 10

# Highway-only PDR (from simulation results)
highway_pdr = [100.0, 100.0, 100.0, 100.0, 0.0, 0.0, 100.0, 100.0, 100.0, 100.0]

# Baseline OWD
baseline_owd = [103.7, 73.7, 72.3, 100.9, 125.9, 108.7, 118.7, 168.7, 60.9, 138.7]

# Highway OWD (0 for failed seeds)
highway_owd = [53.6, 73.7, 39.3, 92.3, 0.0, 0.0, 79.3, 88.6, 52.3, 117.3]

failed_seeds = sum(1 for p in highway_pdr if p == 0.0)

fig, ax = plt.subplots(figsize=(10, 5))
x = np.arange(len(seeds))
width = 0.35

bars1 = ax.bar(x - width/2, baseline_pdr, width, label='Baseline (CI=30ms)', color='steelblue')
bars2 = ax.bar(x + width/2, highway_pdr, width, label='Highway only (CI→15ms, no CIS)', color='indianred')

ax.set_xlabel('Seed')
ax.set_ylabel('PDR (%)')
ax.set_title('Highway Without CIS: Delivery Failure (50 nodes, CI=30ms→15ms, 2M PHY)')
ax.set_xticks(x)
ax.set_xticklabels(seeds)
ax.set_ylim(0, 110)
ax.legend(loc='upper right')
ax.axhline(y=100, color='gray', linestyle='--', alpha=0.3)

ax.annotate(f'{failed_seeds}/10 seeds fail with highway',
            xy=(0.5, 0.5), xycoords='axes fraction',
            fontsize=12, ha='center', color='red', fontweight='bold',
            bbox=dict(boxstyle='round,pad=0.3', facecolor='lightyellow', edgecolor='red'))

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_c_highway.png', dpi=150)
print("Plot saved.")
