import matplotlib.pyplot as plt
import numpy as np

plt.rcParams.update({'font.size': 12, 'figure.figsize': (8, 5)})

# === CLAIM D LATENCY DATA (CI=30ms, srcIntervalMs=1000) ===
# Baseline: seeds 1-5 Avg OWD (total)
d_baseline_owd = [102.3, 72.3, 72.3, 102.3, 127.3]
# CIS: seeds 1-5 Avg OWD (total)
d_cis_owd = [75.6, 42.6, 76.0, 118.3, 113.8]
# Service time (multi-hop transit, excludes initial alignment wait)
d_baseline_service = [100.0, 59.2, 15.0, 98.6, 120.0]
d_cis_service = [24.0, 26.8, 6.0, 89.7, 14.4]
# Per-hop delay
d_baseline_perhop = [25.0, 19.7, 5.0, 19.7, 20.0]
d_cis_perhop = [6.0, 8.9, 10.2, 17.9, 5.8]

# === CLAIM D THROUGHPUT DATA (CI=30ms, srcIntervalMs=10, dataStartTime=5) ===
# Baseline: delivered pkts (seeds 1-5)
d_baseline_pkts = [0, 848, 0, 847, 846]
# CIS: delivered pkts (seeds 1-5)
d_cis_pkts = [794, 758, 758, 702, 793]

# Throughput in kbps: pkts * 200 bytes * 8 bits / 25s / 1000
d_baseline_tput = [p * 200 * 8 / 25 / 1000 for p in d_baseline_pkts]
d_cis_tput = [p * 200 * 8 / 25 / 1000 for p in d_cis_pkts]

# === CLAIM E LATENCY DATA (CI=250ms, srcIntervalMs=1000) ===
e_baseline_owd = [752.3, 1102.3, 702.3, 1052.3, 3859.1]
e_hwy15_owd = [np.nan, np.nan, 452.3, 913.5, 802.3]  # seeds 1,2 had 0% PDR
e_hwy30_owd = [np.nan, np.nan, 202.3, 913.5, 802.3]  # seeds 1,2 had 0% PDR
e_cis_owd = [497.0, 615.0, 450.3, 603.0, 3742.4]
e_cis_hwy30_owd = [74.5, 133.6, 41.9, 399.9, 3772.0]

# PDR for Claim E latency
e_baseline_pdr = [100, 100, 100, 96.3, 81.5]
e_hwy15_pdr = [0, 0, 3.7, 100, 3.7]
e_hwy30_pdr = [0, 0, 3.7, 100, 3.7]
e_cis_pdr = [100, 100, 100, 96.3, 77.8]
e_cis_hwy30_pdr = [100, 100, 100, 100, 81.5]

# === CLAIM E THROUGHPUT DATA (CI=250ms, srcIntervalMs=10) ===
e_baseline_tput_pkts = [0, 98, 0, 0, 49]
e_hwy15_tput_pkts = [0, 0, 0, 0, 4]
e_hwy30_tput_pkts = [0, 0, 0, 0, 2]
e_cis_tput_pkts = [100, 93, 101, 98, 49]
e_cis_hwy30_tput_pkts = [778, 823, 932, 101, 407]

e_baseline_tput = [p * 200 * 8 / 25 / 1000 for p in e_baseline_tput_pkts]
e_hwy15_tput = [p * 200 * 8 / 25 / 1000 for p in e_hwy15_tput_pkts]
e_hwy30_tput = [p * 200 * 8 / 25 / 1000 for p in e_hwy30_tput_pkts]
e_cis_tput = [p * 200 * 8 / 25 / 1000 for p in e_cis_tput_pkts]
e_cis_hwy30_tput = [p * 200 * 8 / 25 / 1000 for p in e_cis_hwy30_tput_pkts]

# --- PLOT 1: Claim D Latency ---
fig, ax = plt.subplots()
configs = ['Baseline\n(CI=30ms)', 'CIS Pipeline\n(CI=30ms)']
# Use total OWD for the bar chart (what the user experiences)
means = [np.mean(d_baseline_owd), np.mean(d_cis_owd)]
stds = [np.std(d_baseline_owd), np.std(d_cis_owd)]
bars = ax.bar(configs, means, yerr=stds, capsize=8, color=['#4472C4', '#ED7D31'], width=0.5)
ax.axhline(y=50, color='red', linestyle='--', alpha=0.7, label='50ms target')
ax.set_ylabel('One-Way Delay (ms)')
ax.set_title('Claim D: CIS Pipeline Latency Reduction (CI=30ms, 2M PHY)')
ax.legend()
for bar, m in zip(bars, means):
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 5, f'{m:.1f}ms', ha='center', va='bottom', fontweight='bold')
# Add per-hop annotation
ax.text(0.5, 0.85, f'Per-hop: {np.mean(d_baseline_perhop):.1f}ms -> {np.mean(d_cis_perhop):.1f}ms ({(1-np.mean(d_cis_perhop)/np.mean(d_baseline_perhop))*100:.0f}% reduction)',
        transform=ax.transAxes, ha='center', fontsize=10, style='italic')
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_latency.png', dpi=150)
plt.close()

# --- PLOT 2: Claim E Latency ---
fig, ax = plt.subplots(figsize=(10, 5))
configs_e = ['Baseline\n(CI=250ms)', 'Highway\n15ms', 'Highway\n30ms', 'CIS only', 'CIS+Highway\n30ms']

# Use median to reduce outlier impact (seed 5 is problematic)
def robust_mean(vals):
    valid = [v for v in vals if not np.isnan(v)]
    if not valid:
        return 0
    return np.median(valid)

def robust_std(vals):
    valid = [v for v in vals if not np.isnan(v)]
    if len(valid) < 2:
        return 0
    return np.std(valid)

# For configs with 0% PDR seeds, only average over seeds that delivered
e_means = [robust_mean(e_baseline_owd), robust_mean(e_hwy15_owd), robust_mean(e_hwy30_owd),
           robust_mean(e_cis_owd), robust_mean(e_cis_hwy30_owd)]
e_stds = [robust_std(e_baseline_owd), robust_std(e_hwy15_owd), robust_std(e_hwy30_owd),
          robust_std(e_cis_owd), robust_std(e_cis_hwy30_owd)]

colors = ['#4472C4', '#A5A5A5', '#A5A5A5', '#ED7D31', '#70AD47']
bars = ax.bar(configs_e, e_means, yerr=e_stds, capsize=6, color=colors, width=0.6)
ax.axhline(y=100, color='red', linestyle='--', linewidth=2, label='100ms RTC target')
ax.set_ylabel('One-Way Delay (ms)')
ax.set_title('Claim E: Latency at CI=250ms with Various Optimizations (2M PHY)')
ax.legend(fontsize=11)

for bar, m in zip(bars, e_means):
    if m > 0:
        ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 20, f'{m:.0f}ms', ha='center', va='bottom', fontweight='bold', fontsize=10)

# Add PDR annotations
avg_pdrs = [np.mean(e_baseline_pdr), np.mean(e_hwy15_pdr), np.mean(e_hwy30_pdr),
            np.mean(e_cis_pdr), np.mean(e_cis_hwy30_pdr)]
for i, (bar, pdr) in enumerate(zip(bars, avg_pdrs)):
    ax.text(bar.get_x() + bar.get_width()/2, 5, f'PDR:{pdr:.0f}%', ha='center', va='bottom', fontsize=9, color='white', fontweight='bold')

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_latency.png', dpi=150)
plt.close()

# --- PLOT 3: Claim E Throughput ---
fig, ax = plt.subplots(figsize=(10, 5))
e_tput_means = [np.mean(e_baseline_tput), np.mean(e_hwy15_tput), np.mean(e_hwy30_tput),
                np.mean(e_cis_tput), np.mean(e_cis_hwy30_tput)]
e_tput_stds = [np.std(e_baseline_tput), np.std(e_hwy15_tput), np.std(e_hwy30_tput),
               np.std(e_cis_tput), np.std(e_cis_hwy30_tput)]

bars = ax.bar(configs_e, e_tput_means, yerr=e_tput_stds, capsize=6, color=colors, width=0.6)
ax.set_ylabel('Goodput (kbps)')
ax.set_title('Claim E: Throughput at CI=250ms Under Saturation (2M PHY)')

for bar, m in zip(bars, e_tput_means):
    if m > 0.1:
        ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 1, f'{m:.1f}', ha='center', va='bottom', fontweight='bold', fontsize=10)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_throughput.png', dpi=150)
plt.close()

print("All plots saved.")
print(f"\nClaim D OWD: Baseline={np.mean(d_baseline_owd):.1f}ms, CIS={np.mean(d_cis_owd):.1f}ms (reduction: {(1-np.mean(d_cis_owd)/np.mean(d_baseline_owd))*100:.1f}%)")
print(f"Claim D Per-hop: Baseline={np.mean(d_baseline_perhop):.1f}ms, CIS={np.mean(d_cis_perhop):.1f}ms (reduction: {(1-np.mean(d_cis_perhop)/np.mean(d_baseline_perhop))*100:.1f}%)")
print(f"Claim D Service: Baseline={np.mean(d_baseline_service):.1f}ms, CIS={np.mean(d_cis_service):.1f}ms (reduction: {(1-np.mean(d_cis_service)/np.mean(d_baseline_service))*100:.1f}%)")
print(f"Claim D Throughput: Baseline={np.mean(d_baseline_tput):.1f}kbps, CIS={np.mean(d_cis_tput):.1f}kbps")
print(f"\nClaim E Latency (median): Baseline={robust_mean(e_baseline_owd):.1f}ms, CIS+Hwy30={robust_mean(e_cis_hwy30_owd):.1f}ms")
print(f"Claim E Throughput: Baseline={np.mean(e_baseline_tput):.1f}kbps, CIS+Hwy30={np.mean(e_cis_hwy30_tput):.1f}kbps")
