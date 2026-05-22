#!/usr/bin/env python3
import matplotlib.pyplot as plt
import numpy as np

pkt_size = 460
duration_s = 25.0  # simTime(30) - dataStartTime(3) - stopMargin(2)

# Raw data: delivered packets per seed [seed1..seed5]
data = {
    "Baseline\n(CI=250ms)": [0, 105, 0, 0, 0],
    "CIS\n(CI=250ms)": [109, 104, 100, 105, 106],
    "CIS+Hwy\n(CI→30ms)": [908, 863, 842, 879, 2],
    "CIS+Hwy\n(CI→15ms)": [1856, 849, 0, 1689, 1542],
}

# Sent packets per seed for PDR calculation
sent = {
    "Baseline\n(CI=250ms)": [400, 394, 394, 398, 398],
    "CIS\n(CI=250ms)": [400, 383, 388, 400, 400],
    "CIS+Hwy\n(CI→30ms)": [1948, 2139, 3225, 2369, 3302],
    "CIS+Hwy\n(CI→15ms)": [4584, 4012, 3266, 3695, 4704],
}

configs = list(data.keys())
tput_means = []
tput_stds = []
pdr_means = []

for cfg in configs:
    delivered = np.array(data[cfg])
    s = np.array(sent[cfg])
    tput = delivered * pkt_size * 8 / (duration_s * 1000)  # kbps
    pdr = delivered / s * 100
    tput_means.append(np.mean(tput))
    tput_stds.append(np.std(tput))
    pdr_means.append(np.mean(pdr))

fig, ax = plt.subplots(figsize=(8, 5))
x = np.arange(len(configs))
bars = ax.bar(x, tput_means, yerr=tput_stds, capsize=5, color=["#d9534f", "#5bc0de", "#5cb85c", "#428bca"], edgecolor="black", linewidth=0.5)

ax.axhline(300, color="red", linestyle="--", linewidth=1.5, label="Video RTC target (300 kbps)")

for i, (bar, pdr) in enumerate(zip(bars, pdr_means)):
    ax.annotate(f"PDR={pdr:.1f}%", xy=(bar.get_x() + bar.get_width()/2, bar.get_height()),
                xytext=(0, 8), textcoords="offset points", ha="center", fontsize=9, fontweight="bold")

ax.set_xticks(x)
ax.set_xticklabels(configs, fontsize=9)
ax.set_ylabel("Throughput (kbps)")
ax.set_title("Claim E: Backpressure Throughput (50 nodes, 5 hops, 2M PHY)")
ax.legend(loc="upper left")
ax.set_ylim(0, max(tput_means) * 1.4)
ax.grid(axis="y", alpha=0.3)
plt.tight_layout()
plt.savefig("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_throughput_bp.png", dpi=150)
print("Plot saved.")
for cfg, tm, pm in zip(configs, tput_means, pdr_means):
    print(f"  {cfg.replace(chr(10),' ')}: {tm:.1f} kbps, PDR={pm:.1f}%")
