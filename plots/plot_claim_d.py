#!/usr/bin/env python3
"""Generate Claim D plots from raw simulation data."""
import json
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

with open("/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_raw.json") as f:
    data = json.load(f)

def stats(key):
    runs = data[key]
    owds = [r['owd_ms'] for r in runs]
    hop_delays = [r['hop_delay_ms'] for r in runs]
    delivered = [r['delivered'] for r in runs]
    sent = [r['sent'] for r in runs]
    hops = [r['hops'] for r in runs]
    sim_time = runs[0]['simTime']
    pkt_size = runs[0]['packetSize']
    tput_kbps = [d * pkt_size * 8 / sim_time / 1000 for d in delivered]
    return {
        'owd': np.mean(owds), 'owd_std': np.std(owds),
        'hop_delay': np.mean(hop_delays), 'hop_std': np.std(hop_delays),
        'tput': np.mean(tput_kbps), 'tput_std': np.std(tput_kbps),
        'pdr': np.mean(delivered) / np.mean(sent) * 100 if np.mean(sent) > 0 else 0,
        'hops': np.mean(hops),
    }

# Plot 1: Latency (ping mode)
fig, ax = plt.subplots(figsize=(8, 5))
labels = ['Baseline\nCI=30ms', 'CIS\nCI=30ms', 'Baseline\nCI=250ms', 'CIS\nCI=250ms']
ping_keys = ['Baseline CI=30ms|ping', 'CIS CI=30ms|ping', 'Baseline CI=250ms|ping', 'CIS CI=250ms|ping']
s = [stats(k) for k in ping_keys]
owds = [x['owd'] for x in s]
owd_errs = [x['owd_std'] for x in s]
colors = ['#d62728', '#2ca02c', '#d62728', '#2ca02c']

bars = ax.bar(labels, owds, yerr=owd_errs, color=colors, alpha=0.8, capsize=5, edgecolor='black', linewidth=0.5)
ax.axhline(100, color='red', linestyle='--', linewidth=1.5, label='100ms target')
ax.set_ylabel('Mean One-Way Delay (ms)')
ax.set_title('CIS Per-Hop Latency Improvement (1 pkt/s ping)')
ax.legend()

for i, (bar, st) in enumerate(zip(bars, s)):
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + owd_errs[i] + 5,
            f'{owds[i]:.0f}ms\n({st["hop_delay"]:.0f}ms/hop)\n{st["hops"]:.1f} hops',
            ha='center', va='bottom', fontsize=8)

ax.set_ylim(0, max(owds) * 1.3)
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_latency.png', dpi=150)
print("Saved claim_d_latency.png")

# Plot 2: Throughput under load
fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12, 5))
sat_keys = ['Baseline CI=30ms|saturating', 'CIS CI=30ms|saturating', 'Baseline CI=250ms|saturating', 'CIS CI=250ms|saturating']
s2 = [stats(k) for k in sat_keys]

# Throughput bars
tputs = [x['tput'] for x in s2]
tput_errs = [x['tput_std'] for x in s2]
bars1 = ax1.bar(labels, tputs, yerr=tput_errs, color=colors, alpha=0.8, capsize=5, edgecolor='black', linewidth=0.5)
ax1.set_ylabel('Throughput (kbps)')
ax1.set_title('Throughput Under Saturation (100 pkt/s)')
for i, bar in enumerate(bars1):
    ax1.text(bar.get_x() + bar.get_width()/2, bar.get_height() + tput_errs[i] + 0.2,
             f'{tputs[i]:.1f}\nPDR={s2[i]["pdr"]:.0f}%', ha='center', va='bottom', fontsize=8)
ax1.set_ylim(0, max(tputs) * 1.4)

# OWD under load
owds2 = [x['owd'] for x in s2]
owd_errs2 = [x['owd_std'] for x in s2]
bars2 = ax2.bar(labels, owds2, yerr=owd_errs2, color=colors, alpha=0.8, capsize=5, edgecolor='black', linewidth=0.5)
ax2.axhline(100, color='red', linestyle='--', linewidth=1.5, label='100ms target')
ax2.set_ylabel('Mean OWD (ms)')
ax2.set_title('Latency Under Saturation (100 pkt/s)')
ax2.legend()
for i, bar in enumerate(bars2):
    ax2.text(bar.get_x() + bar.get_width()/2, bar.get_height() + owd_errs2[i] + 20,
             f'{owds2[i]:.0f}ms\n{s2[i]["hops"]:.1f} hops', ha='center', va='bottom', fontsize=8)
ax2.set_ylim(0, max(owds2) * 1.3)

fig.suptitle('CIS Throughput and Latency Under Load (saturating source)', fontsize=13, y=1.02)
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_d_throughput.png', dpi=150, bbox_inches='tight')
print("Saved claim_d_throughput.png")
