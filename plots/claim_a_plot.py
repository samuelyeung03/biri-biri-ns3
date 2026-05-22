import matplotlib.pyplot as plt
import numpy as np

# CI=30ms results (seeds 1-5)
ci30_owd = [103.7, 73.7, 72.3, 100.9, 125.9]
ci30_hops = [5, 4, 4, 6, 7]

# CI=250ms results (seeds 1-5)
ci250_owd = [752.3, 1102.3, 702.3, 1052.3, 3859.1]
ci250_hops = [5, 8, 4, 6, 7]

ci30_avg = np.mean(ci30_owd)
ci250_avg = np.mean(ci250_owd)
ci30_min, ci30_max = min(ci30_owd), max(ci30_owd)
ci250_min, ci250_max = min(ci250_owd), max(ci250_owd)

fig, ax = plt.subplots(figsize=(8, 6))

bars = ax.bar(['CI = 30 ms', 'CI = 250 ms'], [ci30_avg, ci250_avg],
              color=['#4CAF50', '#F44336'], width=0.5, edgecolor='black', linewidth=0.8)

ax.errorbar(['CI = 30 ms', 'CI = 250 ms'], [ci30_avg, ci250_avg],
            yerr=[[ci30_avg - ci30_min, ci250_avg - ci250_min],
                  [ci30_max - ci30_avg, ci250_max - ci250_avg]],
            fmt='none', capsize=10, capthick=2, ecolor='black', linewidth=2)

ax.axhline(y=100, color='red', linestyle='--', linewidth=1.5, label='RTC target (100 ms)')

ax.set_ylabel('One-Way Delay (ms)', fontsize=12)
ax.set_title('Baseline BLE Mesh Latency\n(50 nodes, AODV, 1 pkt/s ping, 2M PHY)', fontsize=13)
ax.legend(fontsize=11)
ax.set_ylim(0, max(ci250_max * 1.15, 4500))

for bar, avg in zip(bars, [ci30_avg, ci250_avg]):
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 100,
            f'{avg:.0f} ms', ha='center', va='bottom', fontsize=12, fontweight='bold')

ax.grid(axis='y', alpha=0.3)
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_a_latency.png', dpi=150)
print("Plot saved.")
