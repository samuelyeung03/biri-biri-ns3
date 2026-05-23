import matplotlib.pyplot as plt
import numpy as np

# dataStartTime = 3s, simTime = 30s, data window = 27s
DATA_WINDOW = 27.0
PKT_SIZE = 200  # bytes

# Config 1: Baseline CI=14 (17.5ms), no highway
# Seeds: 1(41 pkts, 2.4% PDR), 2(83, 2.9%), 3(1528, 53.5%), 4(0, no route), 5(1528, 53.5%)
c1_delivered = [41, 83, 1528, 1528]  # exclude seed 4
c1_pdr = [2.4, 2.9, 53.5, 53.5]
c1_owd = [2955.8, 2650.9, 893.4, 915.9]

# Config 2: CIS+Highway CI=12 (15ms)
# Seeds: 1(3252, 100%), 2(2452, 99.4%), 3(3325, 100%), 4(0, no route), 5(1454, 99.9%)
c2_delivered = [3252, 2452, 3325, 1454]
c2_pdr = [100.0, 99.4, 100.0, 99.9]
c2_owd = [38.6, 35.8, 49.6, 35.3]

# Config 3: CIS+Highway CI=6 (7.5ms)
# Seeds: 1(5564, 86.7%), 2(4928, 99.7%), 3(5159, 78.5%), 4(0, no route), 5(2404, 87.9%)
c3_delivered = [5564, 4928, 5159, 2404]
c3_pdr = [86.7, 99.7, 78.5, 87.9]
c3_owd = [390.3, 25.4, 450.4, 377.2]

def calc_throughput(delivered_list):
    tputs = [d * PKT_SIZE * 8 / (DATA_WINDOW * 1000) for d in delivered_list]
    return np.mean(tputs), np.std(tputs)

c1_mean, c1_std = calc_throughput(c1_delivered)
c2_mean, c2_std = calc_throughput(c2_delivered)
c3_mean, c3_std = calc_throughput(c3_delivered)

c1_pdr_mean = np.mean(c1_pdr)
c2_pdr_mean = np.mean(c2_pdr)
c3_pdr_mean = np.mean(c3_pdr)

c1_owd_mean = np.mean(c1_owd)
c2_owd_mean = np.mean(c2_owd)
c3_owd_mean = np.mean(c3_owd)

labels = ['Baseline\n(CI=17.5ms, no CIS)', 'CIS+Highway\n(path CI=15ms)', 'CIS+Highway\n(path CI=7.5ms)']
means = [c1_mean, c2_mean, c3_mean]
stds = [c1_std, c2_std, c3_std]
pdrs = [c1_pdr_mean, c2_pdr_mean, c3_pdr_mean]
owds = [c1_owd_mean, c2_owd_mean, c3_owd_mean]

fig, ax = plt.subplots(figsize=(10, 6))
x = np.arange(len(labels))
bars = ax.bar(x, means, yerr=stds, width=0.5, capsize=8,
              color=['#4472C4', '#70AD47', '#ED7D31'], edgecolor='black', linewidth=0.8)

ax.axhline(y=300, color='red', linestyle='--', linewidth=1.5, label='300 kbps target')

for i, (bar, pdr, owd) in enumerate(zip(bars, pdrs, owds)):
    height = bar.get_height()
    ax.text(bar.get_x() + bar.get_width()/2., height + stds[i] + 5,
            f'{height:.0f} kbps\nPDR={pdr:.1f}%\nOWD={owd:.0f}ms',
            ha='center', va='bottom', fontsize=9, fontweight='bold')

ax.set_ylabel('Throughput (kbps)', fontsize=12)
ax.set_xticks(x)
ax.set_xticklabels(labels, fontsize=10)
ax.set_title('Highway Throughput: CIG Preemption (50 nodes, mp=6, 200B, 2M PHY)', fontsize=12, fontweight='bold')
ax.legend(fontsize=10)
ax.set_ylim(0, max(means) * 1.4)
ax.grid(axis='y', alpha=0.3)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_c2_throughput.png', dpi=150)
print(f"Config 1 (Baseline): {c1_mean:.1f} +/- {c1_std:.1f} kbps, PDR={c1_pdr_mean:.1f}%, OWD={c1_owd_mean:.0f}ms")
print(f"Config 2 (CIS 15ms): {c2_mean:.1f} +/- {c2_std:.1f} kbps, PDR={c2_pdr_mean:.1f}%, OWD={c2_owd_mean:.0f}ms")
print(f"Config 3 (CIS 7.5ms): {c3_mean:.1f} +/- {c3_std:.1f} kbps, PDR={c3_pdr_mean:.1f}%, OWD={c3_owd_mean:.0f}ms")
print(f"\nSpeedup C2 vs C1: {c2_mean/c1_mean:.1f}x")
print(f"Speedup C3 vs C1: {c3_mean/c1_mean:.1f}x")
