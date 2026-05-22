#!/usr/bin/env python3
import json
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

with open("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_raw.json") as f:
    results = json.load(f)

CONFIGS = ["Baseline", "Highway 15ms", "Highway 30ms", "CIS only", "CIS+Highway 30ms"]
COLORS = ['#888888', '#ff7f0e', '#2ca02c', '#1f77b4', '#d62728']

# --- Plot 1: Latency (1 pkt/s ping) ---
fig, ax = plt.subplots(figsize=(10, 6))

means, stds, pdrs, labels = [], [], [], []
for cfg in CONFIGS:
    d = results["latency"][cfg]
    owd_vals = [o for o, p in zip(d['owd'], d['pdr']) if p > 0]
    pdr_mean = np.mean(d['pdr'])
    if len(owd_vals) > 0:
        means.append(np.mean(owd_vals))
        stds.append(np.std(owd_vals))
    else:
        means.append(0)
        stds.append(0)
    pdrs.append(pdr_mean)
    labels.append(cfg)

x = np.arange(len(CONFIGS))
bars = ax.bar(x, means, yerr=stds, color=COLORS, capsize=5, edgecolor='black', linewidth=0.5)

# Mark failed configs
for i, (m, p) in enumerate(zip(means, pdrs)):
    if p < 50:
        ax.text(i, 50, "FAILED\n(PDR<50%)", ha='center', va='bottom', fontsize=10, color='red', fontweight='bold')
    else:
        ax.text(i, m + stds[i] + 20, f"PDR={p:.0f}%", ha='center', va='bottom', fontsize=9)

ax.axhline(y=100, color='red', linestyle='--', linewidth=1.5, label='100ms target')
ax.axhline(y=50, color='orange', linestyle='--', linewidth=1.0, label='50ms target')
ax.set_xticks(x)
ax.set_xticklabels(labels, rotation=15, ha='right')
ax.set_ylabel('Mean OWD (ms)')
ax.set_title('CIS+Highway Latency (1 pkt/s ping, CI=250ms global)')
ax.legend()
ax.set_ylim(0, max(means) * 1.3 if max(means) > 0 else 1000)
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_latency.png', dpi=150)
plt.close()

# --- Plot 2: Throughput under load ---
fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(14, 6))

# Throughput (pkts delivered in 10s window)
tput_means, tput_stds = [], []
owd_means2, owd_stds2 = [], []
for cfg in CONFIGS:
    d = results["throughput"][cfg]
    tput_means.append(np.mean(d['delivered']))
    tput_stds.append(np.std(d['delivered']))
    owd_vals = [o for o, p in zip(d['owd'], d['pdr']) if p > 0]
    if owd_vals:
        owd_means2.append(np.mean(owd_vals))
        owd_stds2.append(np.std(owd_vals))
    else:
        owd_means2.append(0)
        owd_stds2.append(0)

bars1 = ax1.bar(x, tput_means, yerr=tput_stds, color=COLORS, capsize=5, edgecolor='black', linewidth=0.5)
ax1.set_xticks(x)
ax1.set_xticklabels(labels, rotation=15, ha='right')
ax1.set_ylabel('Packets Delivered (of 1000 sent)')
ax1.set_title('Throughput (100 pkt/s, 10s window)')
for i, (m, s) in enumerate(zip(tput_means, tput_stds)):
    pdr = m / 10.0  # 1000 sent, show as %
    ax1.text(i, m + s + 10, f"{pdr:.1f}%", ha='center', va='bottom', fontsize=9)

bars2 = ax2.bar(x, owd_means2, yerr=owd_stds2, color=COLORS, capsize=5, edgecolor='black', linewidth=0.5)
ax2.set_xticks(x)
ax2.set_xticklabels(labels, rotation=15, ha='right')
ax2.set_ylabel('Mean OWD (ms)')
ax2.set_title('OWD Under Load (100 pkt/s)')
ax2.axhline(y=100, color='red', linestyle='--', linewidth=1.5, label='100ms target')
ax2.legend()

plt.suptitle('CIS+Highway Throughput Under Load (CI=250ms global)', fontsize=13, y=1.02)
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_e_throughput.png', dpi=150)
plt.close()

print("Plots saved.")
