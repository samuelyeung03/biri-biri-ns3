import matplotlib.pyplot as plt
import numpy as np

configs = ['#1\nCI=30\ncr=6\n200B', '#2\nCI=30\ncr=3\n460B', '#3\nCI=15\ncr=3\n200B',
           '#4\nCI=7.5\ncr=1\n200B', '#5\nCI=7.5\ncr=2\n200B', '#6\nCI=7.5\ncr=1\n460B']
theoretical = [320.0, 368.0, 320.0, 213.3, 427.0, 491.0]
measured = [319.8, 367.5, 239.5, 213.2, 290.3, 490.7]

x = np.arange(len(configs))
w = 0.35

fig, ax = plt.subplots(figsize=(10, 5))
bars1 = ax.bar(x - w/2, theoretical, w, label='Theoretical', color='#4C72B0', edgecolor='black', linewidth=0.5)
bars2 = ax.bar(x + w/2, measured, w, label='Measured', color='#55A868', edgecolor='black', linewidth=0.5)

for i, (t, m) in enumerate(zip(theoretical, measured)):
    ratio = m / t * 100
    ax.text(x[i] + w/2, m + 8, f'{ratio:.0f}%', ha='center', va='bottom', fontsize=8)

ax.set_ylabel('Throughput (kbps)')
ax.set_title('BLE 3-Hop Relay Throughput: Measured vs Theoretical\n(2M PHY, noLoss, backpressure, maxPeers=2)')
ax.set_xticks(x)
ax.set_xticklabels(configs, fontsize=8)
ax.legend()
ax.set_ylim(0, 560)
ax.axhline(y=0, color='black', linewidth=0.5)
ax.grid(axis='y', alpha=0.3)

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/relay_throughput.png', dpi=150)
print('Plot saved.')
