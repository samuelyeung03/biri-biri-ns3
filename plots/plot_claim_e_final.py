#!/usr/bin/env python3
import matplotlib.pyplot as plt
import numpy as np

# Seeds used: 1, 3, 5, 7, 8 (all have valid routes in all configs)
# Data window: 27s (simTime=30, dataStartTime=3)
# Throughput = delivered * 460 * 8 / 27000 kbps

# Config 1: Baseline (CI=250ms, no CIS, no highway, credits=1)
# seed1: 18 del, 5672.3ms OWD, 18% PDR
# seed3: 18 del, 5922.3ms OWD, 18% PDR
# seed5: 43 del, 559.5ms OWD, 97.7% PDR
# seed7: 17 del, 6269.2ms OWD, 17% PDR
# seed8: 18 del, 5457.3ms OWD, 18% PDR
baseline_del = [18, 18, 43, 17, 18]
baseline_owd = [5672.3, 5922.3, 559.5, 6269.2, 5457.3]
baseline_pdr = [18.0, 18.0, 97.7, 17.0, 18.0]

# Config 2: CIS only (CI=250ms, --biri-biri, credits=1)
# seed1: 50 del, 1965.2ms OWD, 100% PDR
# seed3: 50 del, 2220.3ms OWD, 100% PDR
# seed5: 23 del, 1652.9ms OWD, 100% PDR
# seed7: 50 del, 2550.2ms OWD, 100% PDR
# seed8: 50 del, 2175.2ms OWD, 100% PDR
cis_del = [50, 50, 23, 50, 50]
cis_owd = [1965.2, 2220.3, 1652.9, 2550.2, 2175.2]
cis_pdr = [100.0, 100.0, 100.0, 100.0, 100.0]

# Config 3: CIS+Highway 30ms (postRouteCi=24, credits=2)
# seed1: 553 del, 241.5ms OWD, 100% PDR
# seed3: 550 del, 306.9ms OWD, 100% PDR
# seed5: 245 del, 208.6ms OWD, 99.6% PDR
# seed7: 554 del, 377.0ms OWD, 100% PDR
# seed8: 555 del, 314.5ms OWD, 100% PDR
hwy30_del = [553, 550, 245, 554, 555]
hwy30_owd = [241.5, 306.9, 208.6, 377.0, 314.5]
hwy30_pdr = [100.0, 100.0, 99.6, 100.0, 100.0]

# Config 4: CIS+Highway 7.5ms (postRouteCi=6, credits=2)
# seed1: 2204 del, 64.9ms OWD, 100% PDR
# seed3: 2208 del, 79.9ms OWD, 100% PDR
# seed5: 974 del, 49.1ms OWD, 99.9% PDR
# seed7: 2209 del, 101.1ms OWD, 100% PDR
# seed8: 2211 del, 82.1ms OWD, 100% PDR
hwy75_del = [2204, 2208, 974, 2209, 2211]
hwy75_owd = [64.9, 79.9, 49.1, 101.1, 82.1]
hwy75_pdr = [100.0, 100.0, 99.9, 100.0, 100.0]

def avg(lst): return sum(lst) / len(lst)
def tput(delivered_list):
    return [d * 460 * 8 / 27000 for d in delivered_list]

configs = ['Baseline\n(CI=250ms)', 'CIS only\n(CI=250ms)', 'CIS+Hwy\n(CI→30ms)', 'CIS+Hwy\n(CI→7.5ms)']
tputs = [avg(tput(baseline_del)), avg(tput(cis_del)), avg(tput(hwy30_del)), avg(tput(hwy75_del))]
owds = [avg(baseline_owd), avg(cis_owd), avg(hwy30_owd), avg(hwy75_owd)]
pdrs = [avg(baseline_pdr), avg(cis_pdr), avg(hwy30_pdr), avg(hwy75_pdr)]

fig, ax = plt.subplots(figsize=(10, 6))
x = np.arange(len(configs))
colors = ['#d62728', '#ff7f0e', '#2ca02c', '#1f77b4']
bars = ax.bar(x, tputs, 0.6, color=colors, edgecolor='black', linewidth=0.8)

ax.axhline(y=300, color='red', linestyle='--', linewidth=1.5, label='300 kbps target')
ax.axhline(y=100, color='gray', linestyle=':', linewidth=1, alpha=0.5)

for i, (bar, pdr, owd, tp) in enumerate(zip(bars, pdrs, owds, tputs)):
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 15,
            f'{tp:.0f} kbps\nPDR={pdr:.1f}%\nOWD={owd:.0f}ms',
            ha='center', va='bottom', fontsize=9, fontweight='bold')

ax.set_xlabel('Configuration', fontsize=11)
ax.set_ylabel('Throughput (kbps)', fontsize=11)
ax.set_title('CIS+Highway End-to-End (50 nodes, 460B, L2CAP frag, 2M PHY)', fontsize=12, fontweight='bold')
ax.set_xticks(x)
ax.set_xticklabels(configs, fontsize=10)
ax.set_ylim(0, max(tputs) * 1.35)
ax.legend(loc='upper left', fontsize=10)
ax.grid(axis='y', alpha=0.3)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_final.png', dpi=150)
print("Plot saved.")
print(f"\nResults summary:")
for i, c in enumerate(configs):
    print(f"  {c.replace(chr(10),' ')}: {tputs[i]:.1f} kbps, OWD={owds[i]:.1f}ms, PDR={pdrs[i]:.1f}%")
