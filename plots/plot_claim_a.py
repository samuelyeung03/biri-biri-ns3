import matplotlib.pyplot as plt
import numpy as np

# Connectivity check results (graph reachability: can node 0 reach node 49?)
# maxPeers -> list of connected (1) or not (0) for seeds 1-10
data = {
    2: [0,0,0,0,0,0,0,0,0,0],
    3: [1,1,0,1,1,1,1,1,1,1],
    4: [1,1,0,1,1,1,1,0,1,1],
    5: [1,1,0,1,1,1,1,1,1,1],
    6: [1,1,0,1,1,1,1,1,1,1],
    7: [1,1,0,1,1,1,1,1,1,1],
    8: [1,1,1,1,1,1,1,1,1,1],
}

max_peers = sorted(data.keys())
connectivity = [100.0 * sum(data[mp]) / len(data[mp]) for mp in max_peers]

fig, ax = plt.subplots(figsize=(8, 5))
ax.plot(max_peers, connectivity, 'b-o', linewidth=2, markersize=8, label='Connectivity %')
ax.axhline(y=100, color='r', linestyle='--', linewidth=1.5, label='100% target')
ax.set_xlabel('maxPeers', fontsize=12)
ax.set_ylabel('Connectivity %', fontsize=12)
ax.set_title('50-Node BLE Mesh Connectivity vs maxPeers (CI=30ms, AODV, 2M PHY)', fontsize=11)
ax.set_xlim(1.5, 8.5)
ax.set_ylim(-5, 110)
ax.set_xticks(max_peers)
ax.set_yticks([0, 20, 40, 60, 80, 100])
ax.grid(True, alpha=0.3)
ax.legend(loc='lower right', fontsize=11)

for mp, conn in zip(max_peers, connectivity):
    ax.annotate(f'{conn:.0f}%', (mp, conn), textcoords="offset points",
                xytext=(0, 12), ha='center', fontsize=9)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_a_connectivity.png', dpi=150)
print("Plot saved.")
