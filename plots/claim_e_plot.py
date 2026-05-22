#!/usr/bin/env python3
import matplotlib.pyplot as plt
import numpy as np

configs = [
    "Baseline\n(CI=250ms)",
    "Highway→15ms\n(no CIS)",
    "Highway→30ms\n(no CIS)",
    "CIS only\n(CI=250ms)",
    "CIS+Highway→30ms\n(KEY)",
]

# Raw data: (PDR%, Avg OWD ms, service ms) per seed. None = no delivery.
baseline = [
    None, (38.7, 5378.3, 350.0), None, None, (32.7, 5403.3, 900.0),
    (40.0, 4978.3, 200.0), None, None, (34.0, 5203.3, 449.0), None,
]
hwy_agg = [
    None, None, None, None, (3.3, 1056.4, 900.0),
    (40.0, 4978.3, 200.0), None, None, (34.0, 5303.3, 449.0), None,
]
hwy_mod = [
    None, None, None, None, (1.3, 1128.3, 900.0),
    (40.0, 4978.3, 200.0), None, None, (34.0, 5303.3, 449.0), None,
]
cis_only = [
    (40.7, 4998.2, 24.0), (39.3, 5106.3, 42.0), (39.3, 5003.1, 18.0),
    (38.0, 5269.2, 502.9), (32.7, 5140.9, 36.0), (40.0, 4865.2, 24.0),
    (38.0, 5247.1, 639.5), (35.3, 6045.2, 221.3), (34.7, 5117.2, 715.8),
    (39.3, 5037.4, 324.9),
]
cis_hwy = [
    (40.7, 4918.2, 20.0), (95.3, 918.0, 42.0), (99.3, 582.9, 18.0),
    (38.0, 5269.2, 502.9), (87.3, 1218.2, 36.0), (40.0, 4865.2, 24.0),
    (39.3, 5197.9, 74.9), (90.0, 1534.0, 280.8), (34.7, 5217.2, 715.8),
    (39.3, 5037.4, 324.9),
]

all_data = [baseline, hwy_agg, hwy_mod, cis_only, cis_hwy]

def stats(data, idx):
    vals = [d[idx] for d in data if d is not None]
    if not vals:
        return 0, 0
    return np.mean(vals), np.std(vals)

mean_pdr = [stats(d, 0)[0] for d in all_data]
std_pdr = [stats(d, 0)[1] for d in all_data]
mean_owd = [stats(d, 1)[0] for d in all_data]
std_owd = [stats(d, 1)[1] for d in all_data]
mean_svc = [stats(d, 2)[0] for d in all_data]
std_svc = [stats(d, 2)[1] for d in all_data]

# Count seeds with delivery
seeds_delivering = [sum(1 for d in data if d is not None) for data in all_data]

colors = ['#888888', '#6699cc', '#4477aa', '#cc7733', '#22aa44']

fig, axes = plt.subplots(3, 1, figsize=(10, 10), constrained_layout=True)

# Panel 1: PDR
x = np.arange(len(configs))
bars = axes[0].bar(x, mean_pdr, yerr=std_pdr, color=colors, edgecolor='black',
                   linewidth=0.5, capsize=4)
axes[0].axhline(90, color='red', linestyle='--', linewidth=1.5, label='90% target')
axes[0].set_ylabel('PDR (%)')
axes[0].set_title('Claim E: CIS + Highway (from battery-saving CI=250ms)')
axes[0].set_xticks(x)
axes[0].set_xticklabels(configs, fontsize=8)
axes[0].set_ylim(0, 110)
axes[0].legend(loc='upper left')
for i, (m, n) in enumerate(zip(mean_pdr, seeds_delivering)):
    axes[0].text(i, m + 3, f'{m:.1f}%\n({n}/10 seeds)', ha='center', fontsize=7)

# Panel 2: Full Avg OWD
bars = axes[1].bar(x, mean_owd, yerr=std_owd, color=colors, edgecolor='black',
                   linewidth=0.5, capsize=4)
axes[1].axhline(100, color='red', linestyle='--', linewidth=1.5, label='100ms RTC target')
axes[1].set_ylabel('Avg OWD (ms)')
axes[1].set_title('End-to-End OWD (includes queuing from slow global CI)')
axes[1].set_xticks(x)
axes[1].set_xticklabels(configs, fontsize=8)
axes[1].legend(loc='upper right')
for i, m in enumerate(mean_owd):
    if m > 0:
        axes[1].text(i, m + 100, f'{m:.0f}ms', ha='center', fontsize=7)

# Panel 3: Service time (actual transit)
bars = axes[2].bar(x, mean_svc, yerr=std_svc, color=colors, edgecolor='black',
                   linewidth=0.5, capsize=4)
axes[2].axhline(100, color='red', linestyle='--', linewidth=1.5, label='100ms RTC target')
axes[2].axhline(50, color='orange', linestyle='--', linewidth=1.5, label='50ms target')
axes[2].set_ylabel('Service Time (ms)')
axes[2].set_title('Multi-hop Transit Time (OWD minus queuing delay)')
axes[2].set_xticks(x)
axes[2].set_xticklabels(configs, fontsize=8)
axes[2].legend(loc='upper left')
for i, m in enumerate(mean_svc):
    if m > 0:
        axes[2].text(i, m + 20, f'{m:.1f}ms', ha='center', fontsize=7)

plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_cis_highway.png', dpi=150)
print("Plot saved.")
