import matplotlib.pyplot as plt
import numpy as np

FIGSIZE = (8, 5)
DPI = 150
FONT_LABEL = 12
FONT_TITLE = 14
MARKER = 'o'
MARKER_SIZE = 8
COLOR = 'tab:blue'
TARGET_COLOR = 'red'
GRID_COLOR = '#d0d0d0'

def style_ax(ax, title, xlabel, ylabel):
    ax.set_title(title, fontsize=FONT_TITLE, pad=10)
    ax.set_xlabel(xlabel, fontsize=FONT_LABEL)
    ax.set_ylabel(ylabel, fontsize=FONT_LABEL)
    ax.grid(True, color=GRID_COLOR, linewidth=0.5)
    ax.set_axisbelow(True)

# --- Plot A: Connectivity vs maxPeers ---
fig, ax = plt.subplots(figsize=FIGSIZE)
mp_a = [2, 3, 4, 5, 6, 7, 8]
conn = [0, 90, 80, 90, 90, 90, 100]
ax.plot(mp_a, conn, color=COLOR, marker=MARKER, markersize=MARKER_SIZE, linewidth=2)
ax.axhline(100, color=TARGET_COLOR, linestyle='--', linewidth=1.5, label='100% target')
style_ax(ax, 'BLE Mesh Connectivity vs maxPeers (50 nodes, CI=30ms, AODV)',
         'maxPeers', 'Connectivity (%)')
ax.set_xticks(mp_a)
ax.set_ylim(-5, 110)
ax.legend(fontsize=FONT_LABEL)
fig.tight_layout()
fig.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_a_final.png', dpi=DPI)
plt.close()

# --- Plot B1: OWD at min feasible CI ---
fig, ax = plt.subplots(figsize=FIGSIZE)
mp_b1 = [3, 4, 5, 6, 7, 8]
ci_ms = [10.0, 12.5, 15.0, 17.5, 20.0, 22.5]
owd =   [1354.6, 69.1, 78.7, 194.4, 64.4, 64.9]
ax.plot(mp_b1, owd, color=COLOR, marker=MARKER, markersize=MARKER_SIZE, linewidth=2)
ax.axhline(100, color=TARGET_COLOR, linestyle='--', linewidth=1.5, label='100ms RTC target')
style_ax(ax, 'OWD at Minimum Feasible CI (50 nodes, AODV, 2M PHY)',
         'maxPeers', 'One-Way Delay (ms)')
ax.set_xticks(mp_b1)
xlabels = [f'{m}\n(CI={c}ms)' for m, c in zip(mp_b1, ci_ms)]
ax.set_xticklabels(xlabels)
ax.legend(fontsize=FONT_LABEL)
fig.tight_layout()
fig.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_final.png', dpi=DPI)
plt.close()

# --- Plot B2: Throughput vs maxPeers ---
fig, ax = plt.subplots(figsize=FIGSIZE)
mp_b2 = [2, 3, 4, 5, 6]
measured = [479.9, 319.8, 266.1, 159.7, 159.7]
theoretical = [586.7, 373.3, 266.7, 160.0, 160.0]
ax.plot(mp_b2, measured, color=COLOR, marker=MARKER, markersize=MARKER_SIZE, linewidth=2, label='Measured')
ax.plot(mp_b2, theoretical, color='tab:green', marker='s', markersize=7, linewidth=1.5, linestyle='--', label='Theoretical')
ax.axhline(300, color=TARGET_COLOR, linestyle='--', linewidth=1.5, label='300 kbps RTC target')
style_ax(ax, 'Per-Link Throughput vs maxPeers (CI=30ms, 200B, 2M PHY)',
         'maxPeers', 'Throughput (kbps)')
ax.set_xticks(mp_b2)
ax.legend(fontsize=FONT_LABEL)
fig.tight_layout()
fig.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b2_final.png', dpi=DPI)
plt.close()

# --- Plot C: Bar chart - Highway-only fails ---
fig, ax = plt.subplots(figsize=FIGSIZE)
configs = ['Baseline\n(CI=17.5ms)', 'Highway-only\n(CI=15ms)', 'Highway-only\n(CI=7.5ms)']
tput = [47.1, 3.2, 0.1]
pdr = [28.1, 3.0, 25.0]

x = np.arange(len(configs))
width = 0.35
bars1 = ax.bar(x - width/2, tput, width, color=COLOR, label='Throughput (kbps)')
bars2 = ax.bar(x + width/2, pdr, width, color='tab:orange', label='PDR (%)')

style_ax(ax, 'Naive CI Reduction Fails Without Priority Scheduling',
         '', 'Value')
ax.set_xticks(x)
ax.set_xticklabels(configs, fontsize=FONT_LABEL)
ax.legend(fontsize=FONT_LABEL)

for bar in bars1:
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 1,
            f'{bar.get_height():.1f}', ha='center', va='bottom', fontsize=10)
for bar in bars2:
    ax.text(bar.get_x() + bar.get_width()/2, bar.get_height() + 1,
            f'{bar.get_height():.1f}', ha='center', va='bottom', fontsize=10)

fig.tight_layout()
fig.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_c_final.png', dpi=DPI)
plt.close()

print("All 4 plots generated successfully.")
