import matplotlib.pyplot as plt
import numpy as np

configs = ['Baseline\n(CI=250ms)', 'Highway\nOnly', 'CIS\nOnly', 'CIS +\nHighway']

baseline = [
    (96.3, 927.3), (100, 607.3), (100, 462.3), (100, 822.3), (100, 1427.3),
    (100, 502.3), (100, 857.3), (100, 857.3), (81.5, 3161.4), (100, 502.3)
]
highway = [
    (3.7, 927.3), (3.7, 107.3), (0, None), (0, None), (3.7, 1177.3),
    (0, None), (3.7, 607.3), (100, 940.6), (85.2, 4056.7), (3.7, 26.1)
]
cis_only = [
    (100, 290.3), (100, 276.0), (100, 263.5), (100, 284.4), (100, 329.8),
    (100, 193.5), (100, 249.4), (100, 381.0), (77.8, 2918.3), (100, 241.0)
]
cis_hw = [
    (100, 25.5), (100, 19.0), (100, 15.8), (100, 22.3), (100, 28.8),
    (100, 15.8), (100, 22.3), (100, 19.0), (85.2, 3361.5), (100, 19.0)
]

def stats(data):
    pdrs = [d[0] for d in data]
    owds = [d[1] for d in data if d[1] is not None]
    return np.mean(pdrs), np.std(pdrs), np.mean(owds) if owds else 0, np.std(owds) if owds else 0

all_data = [baseline, highway, cis_only, cis_hw]
mean_pdrs = [stats(d)[0] for d in all_data]
std_pdrs = [stats(d)[1] for d in all_data]
mean_owds = [stats(d)[2] for d in all_data]
std_owds = [stats(d)[3] for d in all_data]

fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10, 5))
x = np.arange(len(configs))
colors = ['#4472C4', '#ED7D31', '#70AD47', '#5B9BD5']

bars1 = ax1.bar(x, mean_pdrs, yerr=std_pdrs, capsize=5, color=colors, edgecolor='black', linewidth=0.5)
ax1.set_ylabel('PDR (%)', fontsize=12)
ax1.set_title('Packet Delivery Ratio', fontsize=12)
ax1.set_xticks(x)
ax1.set_xticklabels(configs, fontsize=9)
ax1.set_ylim(0, 110)
ax1.axhline(y=95, color='red', linestyle='--', alpha=0.5, label='95% threshold')
ax1.legend(fontsize=9)
for i, v in enumerate(mean_pdrs):
    ax1.text(i, v + std_pdrs[i] + 2, f'{v:.1f}%', ha='center', fontsize=9, fontweight='bold')

bars2 = ax2.bar(x, mean_owds, yerr=std_owds, capsize=5, color=colors, edgecolor='black', linewidth=0.5)
ax2.set_ylabel('OWD (ms)', fontsize=12)
ax2.set_title('One-Way Delay', fontsize=12)
ax2.set_xticks(x)
ax2.set_xticklabels(configs, fontsize=9)
for i, v in enumerate(mean_owds):
    ax2.text(i, v + std_owds[i] + 20, f'{v:.0f}', ha='center', fontsize=9, fontweight='bold')

fig.suptitle('CIS Fixes Highway Reliability (50 nodes, mp=6, 2M PHY)', fontsize=13, fontweight='bold')
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_reliability.png', dpi=150, bbox_inches='tight')
print("Plot saved.")
