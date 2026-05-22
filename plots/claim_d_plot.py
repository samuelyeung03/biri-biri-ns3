#!/usr/bin/env python3
"""Claim D: CIS pipeline is reliable but CI-bounded."""
import matplotlib.pyplot as plt
import numpy as np

# Results from simulations (excluding seed 6 which had no route in both configs)
# Config 1: Baseline CI=30ms, seeds 1-10 (excl seed 6)
baseline_30_owd = [103.5, 153.2, 148.5, 118.5, 103.5, 48.5, 123.2, 138.2, 78.2]
baseline_30_pdr = [100, 100, 100, 100, 100, 100, 100, 100, 100]

# Config 2: CIS CI=30ms, seeds 1-10 (excl seed 6)
cis_30_owd = [76.6, 160.6, 114.2, 115.2, 88.5, 47.2, 107.7, 124.3, 57.9]
cis_30_pdr = [100, 98.6, 100, 100, 100, 100, 95.7, 100, 100]

# Config 3: Baseline CI=250ms, seeds 1-5
baseline_250_owd = [np.nan, 9053.3, 1403.3, np.nan, np.nan]
baseline_250_pdr = [0, 38.9, 0.4, 0, 0]

# Config 4: CIS CI=250ms, seeds 1-5
cis_250_owd = [8598.2, 8999.9, 9320.1, 8422.1, 8886.6]
cis_250_pdr = [40.4, 38.9, 37.4, 40.4, 38.9]

fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10, 5))

# Left panel: OWD comparison
x = np.arange(2)
width = 0.35
mean_owd = [np.mean(baseline_30_owd), np.nanmean([o for o in baseline_250_owd if not np.isnan(o)])]
mean_owd_cis = [np.mean(cis_30_owd), np.mean(cis_250_owd)]
std_owd = [np.std(baseline_30_owd), np.nanstd([o for o in baseline_250_owd if not np.isnan(o)])]
std_owd_cis = [np.std(cis_30_owd), np.std(cis_250_owd)]

bars1 = ax1.bar(x - width/2, mean_owd, width, yerr=std_owd, label='Baseline', color='#d62728', capsize=4)
bars2 = ax1.bar(x + width/2, mean_owd_cis, width, yerr=std_owd_cis, label='CIS Pipeline', color='#1f77b4', capsize=4)
ax1.axhline(y=100, color='green', linestyle='--', linewidth=1.5, label='RTC target (100ms)')
ax1.set_xticks(x)
ax1.set_xticklabels(['CI = 30ms', 'CI = 250ms'])
ax1.set_ylabel('Mean OWD (ms)')
ax1.set_title('One-Way Delay')
ax1.legend(loc='upper left')
ax1.set_yscale('log')
ax1.set_ylim(10, 20000)

# Right panel: PDR comparison
mean_pdr = [np.mean(baseline_30_pdr), np.mean(baseline_250_pdr)]
mean_pdr_cis = [np.mean(cis_30_pdr), np.mean(cis_250_pdr)]
std_pdr = [np.std(baseline_30_pdr), np.std(baseline_250_pdr)]
std_pdr_cis = [np.std(cis_30_pdr), np.std(cis_250_pdr)]

bars3 = ax2.bar(x - width/2, mean_pdr, width, yerr=std_pdr, label='Baseline', color='#d62728', capsize=4)
bars4 = ax2.bar(x + width/2, mean_pdr_cis, width, yerr=std_pdr_cis, label='CIS Pipeline', color='#1f77b4', capsize=4)
ax2.axhline(y=100, color='gray', linestyle=':', linewidth=1)
ax2.set_xticks(x)
ax2.set_xticklabels(['CI = 30ms', 'CI = 250ms'])
ax2.set_ylabel('PDR (%)')
ax2.set_title('Packet Delivery Ratio')
ax2.set_ylim(0, 110)
ax2.legend(loc='lower left')

fig.suptitle('Claim D: CIS Pipeline — Reliable but CI-Bounded', fontsize=13, fontweight='bold')
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_cis_alone.png', dpi=150, bbox_inches='tight')
print("Plot saved.")
