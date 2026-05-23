import matplotlib.pyplot as plt
import numpy as np

DATA_WINDOW = 27.0
PKT_SIZE = 200

# Config 1: Baseline CI=14 (17.5ms), no highway, no CIS
# Seeds: 1(41, 2.4%), 2(83, 2.9%), 3(1528, 53.5%), 4(0 no-route), 5(1528, 53.5%)
# Exclude seed 4 (no route). Count seeds with PDR>0 for throughput.
c1_delivered = [41, 83, 1528, 1528]
c1_pdr = [2.4, 2.9, 53.5, 53.5]
c1_owd = [2955.8, 2650.9, 893.4, 915.9]

# Config 2: Highway postRouteCi=12 (15ms), NO CIS
# Seeds: 1(108, 3.6%), 2(0, 0%), 3(1, 0%), 4(0 no-route), 5(110, 8.4%)
# Exclude seed 4 (no route). Seeds with delivered>0: 1,3,5
c2_delivered = [108, 0, 1, 110]  # seeds 1,2,3,5
c2_pdr = [3.6, 0.0, 0.0, 8.4]
c2_owd = [1818.8, None, 703.6, 1860.7]

# Config 3: Highway postRouteCi=6 (7.5ms), NO CIS
# Seeds: 1(1, 33.3%), 2(1, 33.3%), 3(1, 0%), 4(0 no-route), 5(1, 33.3%)
# Exclude seed 4. Essentially all failed (1 pkt each).
c3_delivered = [1, 1, 1, 1]
c3_pdr = [33.3, 33.3, 0.0, 33.3]
c3_owd = [642.3, 642.3, 892.3, 557.3]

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
c2_owd_vals = [v for v in c2_owd if v is not None]
c2_owd_mean = np.mean(c2_owd_vals) if c2_owd_vals else 0
c3_owd_mean = np.mean(c3_owd)

labels = ['Baseline\n(CI=17.5ms)', 'Highway only\n(path CI=15ms)', 'Highway only\n(path CI=7.5ms)']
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
    ax.text(bar.get_x() + bar.get_width()/2., height + stds[i] + 2,
            f'{height:.1f} kbps\nPDR={pdr:.1f}%\nOWD={owd:.0f}ms',
            ha='center', va='bottom', fontsize=9, fontweight='bold')

ax.set_ylabel('Throughput (kbps)', fontsize=12)
ax.set_xticks(x)
ax.set_xticklabels(labels, fontsize=10)
ax.set_title('Highway Throughput (no CIS): 50 nodes, mp=6, 200B, 2M PHY', fontsize=12, fontweight='bold')
ax.legend(fontsize=10)
ax.set_ylim(0, max(means) * 2.5 if max(means) > 0 else 350)
ax.grid(axis='y', alpha=0.3)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_c2_throughput.png', dpi=150)
print(f"Config 1 (Baseline): {c1_mean:.1f} +/- {c1_std:.1f} kbps, PDR={c1_pdr_mean:.1f}%, OWD={c1_owd_mean:.0f}ms")
print(f"Config 2 (Hwy 15ms): {c2_mean:.1f} +/- {c2_std:.1f} kbps, PDR={c2_pdr_mean:.1f}%, OWD={c2_owd_mean:.0f}ms")
print(f"Config 3 (Hwy 7.5ms): {c3_mean:.1f} +/- {c3_std:.1f} kbps, PDR={c3_pdr_mean:.1f}%, OWD={c3_owd_mean:.0f}ms")
