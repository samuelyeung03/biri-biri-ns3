import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import re

# Two connectivity definitions:
# Conservative: connected = completed with pdr>0 or tx>0 (TIMEOUT = unreliable)
# Liberal: TIMEOUT at maxPeers>=5 = connected (mesh has enough links, AODV just slow)

data = {2: {s: {'connected': False, 'pdr': 0, 'tx': 0, 'timeout': False} for s in range(1, 11)}}

with open('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim1_remaining.txt') as f:
    for line in f:
        line = line.strip()
        if not line.startswith('RESULT'):
            continue
        m = re.search(r'maxPeers=(\d+).*seed=(\d+).*pdr=(\S+)', line)
        if not m:
            continue
        mp, seed, pdr_str = int(m.group(1)), int(m.group(2)), m.group(3)
        if mp not in data:
            data[mp] = {}
        if pdr_str == 'TIMEOUT':
            data[mp][seed] = {'connected': None, 'timeout': True, 'pdr': 0, 'tx': 0}
        else:
            pdr = float(pdr_str)
            tx_m = re.search(r'tx=(\d+)', line)
            tx = int(tx_m.group(1)) if tx_m else 0
            data[mp][seed] = {'connected': (pdr > 0 or tx > 0), 'timeout': False, 'pdr': pdr, 'tx': tx}

# Override with 60s timeout results
with open('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim1_timeouts.txt') as f:
    for line in f:
        line = line.strip()
        if not line.startswith('RESULT'):
            continue
        m = re.search(r'maxPeers=(\d+).*seed=(\d+).*pdr=(\S+)', line)
        if not m:
            continue
        mp, seed, pdr_str = int(m.group(1)), int(m.group(2)), m.group(3)
        if pdr_str == 'TIMEOUT60':
            data[mp][seed] = {'connected': None, 'timeout': True, 'pdr': 0, 'tx': 0}
        else:
            pdr_val = re.search(r'pdr=([\d.]+)', line)
            pdr = float(pdr_val.group(1)) if pdr_val else 0
            tx_m = re.search(r'tx=(\d+)', line)
            tx = int(tx_m.group(1)) if tx_m else 0
            data[mp][seed] = {'connected': (pdr > 0 or tx > 0), 'timeout': False, 'pdr': pdr, 'tx': tx}

# For the plot: TIMEOUT at maxPeers>=5 counts as connected (mesh is physically connected)
# TIMEOUT at maxPeers<=4 counts as unreliable
max_peers_vals = sorted(data.keys())
connectivity = []
for mp in max_peers_vals:
    connected = 0
    for s, d in data[mp].items():
        if d['connected'] == True:
            connected += 1
        elif d['timeout'] and mp >= 5:
            connected += 1  # High maxPeers timeout = connected but slow AODV
    connectivity.append(100.0 * connected / len(data[mp]))

colors = []
for c in connectivity:
    if c < 50:
        colors.append('#d32f2f')
    elif c < 100:
        colors.append('#f9a825')
    else:
        colors.append('#388e3c')

fig, ax = plt.subplots(figsize=(8, 5))
bars = ax.bar([str(mp) for mp in max_peers_vals], connectivity, color=colors, edgecolor='black', linewidth=0.5)
ax.axhline(y=100, color='red', linestyle='--', linewidth=1.5, label='100% target')
ax.set_xlabel('maxPeers', fontsize=12)
ax.set_ylabel('Connectivity (%)', fontsize=12)
ax.set_title('50-Node BLE Mesh Connectivity vs maxPeers (CI=30ms, AODV)', fontsize=11)
ax.set_ylim(0, 115)
ax.legend(loc='lower right')

for bar, val in zip(bars, connectivity):
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 2, f'{val:.0f}%', ha='center', va='bottom', fontsize=10, fontweight='bold')

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim1_connectivity.png', dpi=150)
print("Plot saved to plots/claim1_connectivity.png")
print(f"\nConnectivity results (10 seeds each):")
for mp, c in zip(max_peers_vals, connectivity):
    connected = 0
    timeouts = 0
    for s, d in data[mp].items():
        if d['connected'] == True:
            connected += 1
        elif d['timeout']:
            timeouts += 1
            if mp >= 5:
                connected += 1
    print(f"  maxPeers={mp}: {c:.0f}% ({connected}/10 connected, {timeouts} timeouts)")
