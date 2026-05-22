#!/usr/bin/env python3
"""Generate C1 latency and C2 throughput bar charts for highway claims."""
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np
import re, os

RAW = '/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_c1c2_raw'
OUT = '/home/samuelyeung03/ns3/biri-biri-ns3/plots'

def parse_file(path):
    d = {}
    with open(path) as f:
        txt = f.read()
    m = re.search(r'Avg OWD\s*:\s*([\d.]+)', txt)
    if m: d['owd'] = float(m.group(1))
    m = re.search(r'PDR\s*:\s*([\d.]+)', txt)
    if m: d['pdr'] = float(m.group(1))
    m = re.search(r'Pkts delivered:\s*(\d+)', txt)
    if m: d['pkts'] = int(m.group(1))
    m = re.search(r'Avg hops\s*:\s*([\d.]+)', txt)
    if m: d['hops'] = float(m.group(1))
    return d

configs = ['baseline', 'hw15', 'hw75']
labels = ['Baseline\n(CI=17.5ms)', 'Highway\n(pathCI=15ms)', 'Highway\n(pathCI=7.5ms)']
seeds = [1, 2, 3, 4, 5]

# --- C1: Latency ---
lat_data = {c: [] for c in configs}
for c in configs:
    for s in seeds:
        f = os.path.join(RAW, f'lat_{c}_s{s}.txt')
        d = parse_file(f)
        lat_data[c].append(d.get('owd', 0))

lat_means = [np.mean(lat_data[c]) for c in configs]
lat_stds = [np.std(lat_data[c]) for c in configs]

fig, ax = plt.subplots(figsize=(8, 5))
x = np.arange(len(configs))
bars = ax.bar(x, lat_means, yerr=lat_stds, capsize=5,
              color=['#4472C4', '#ED7D31', '#70AD47'], edgecolor='black', linewidth=0.5)
ax.axhline(100, color='red', linestyle='--', linewidth=1.5, label='100ms target')
ax.set_xticks(x)
ax.set_xticklabels(labels)
ax.set_ylabel('One-Way Delay (ms)')
ax.set_title('Highway Latency: Best Global CI vs Highway+CIS (mp=6, 2M PHY)')
ax.legend()
for i, (m, s) in enumerate(zip(lat_means, lat_stds)):
    ax.text(i, m + s + 2, f'{m:.1f}ms', ha='center', fontsize=10, fontweight='bold')
ax.set_ylim(0, max(lat_means) * 1.4)
plt.tight_layout()
plt.savefig(os.path.join(OUT, 'claim_c1_latency.png'), dpi=150)
plt.close()

# --- C2: Throughput ---
tput_data = {c: [] for c in configs}
for c in configs:
    for s in seeds:
        f = os.path.join(RAW, f'tput_{c}_s{s}.txt')
        d = parse_file(f)
        pkts = d.get('pkts', 0)
        kbps = pkts * 200 * 8 / 27000.0
        tput_data[c].append(kbps)

tput_means = [np.mean(tput_data[c]) for c in configs]
tput_stds = [np.std(tput_data[c]) for c in configs]

fig, ax = plt.subplots(figsize=(8, 5))
bars = ax.bar(x, tput_means, yerr=tput_stds, capsize=5,
              color=['#4472C4', '#ED7D31', '#70AD47'], edgecolor='black', linewidth=0.5)
ax.axhline(300, color='red', linestyle='--', linewidth=1.5, label='300 kbps target')
ax.set_xticks(x)
ax.set_xticklabels(labels)
ax.set_ylabel('Throughput (kbps)')
ax.set_title('Highway Throughput: Radio Time Reallocation (mp=6, 2M PHY)')
ax.legend()
for i, (m, s) in enumerate(zip(tput_means, tput_stds)):
    ax.text(i, m + s + 2, f'{m:.1f}', ha='center', fontsize=10, fontweight='bold')
ax.set_ylim(0, max(max(tput_means) * 1.4, 350))
plt.tight_layout()
plt.savefig(os.path.join(OUT, 'claim_c2_throughput.png'), dpi=150)
plt.close()

print("Plots saved:")
print(f"  {OUT}/claim_c1_latency.png")
print(f"  {OUT}/claim_c2_throughput.png")
print(f"\nC1 Latency means: {dict(zip(labels, [f'{m:.1f}ms' for m in lat_means]))}")
print(f"C2 Throughput means: {dict(zip(labels, [f'{m:.1f} kbps' for m in tput_means]))}")
