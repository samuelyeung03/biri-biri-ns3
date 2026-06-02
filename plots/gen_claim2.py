import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

ci_labels = ['7.5', '15', '30', '60']
ci_us = [7500, 15000, 30000, 60000]
maxpeers_list = [2, 4, 6, 8]
txWindow_us = 3000

# Results: (ci_idx, mp_idx) -> list of (pdr, reason)
# reason: None=ran normally, "infeasible"=SKIP
results = {
    (0,0): [(0.0,None),(0.0,None)],       # ci=7.5, mp=2: PDR=0 both seeds (connectivity)
    (0,1): [(0.0,'infeasible'),(0.0,'infeasible')],  # ci=7.5, mp=4: SKIP
    (0,2): [(0.0,'infeasible'),(0.0,'infeasible')],  # ci=7.5, mp=6: SKIP
    (0,3): [(0.0,'infeasible'),(0.0,'infeasible')],  # ci=7.5, mp=8: SKIP
    (1,0): [(0.0,None),(0.0,None)],       # ci=15, mp=2: PDR=0 (connectivity)
    (1,1): [(100.0,None),(0.0,None)],     # ci=15, mp=4: one seed 100% PDR
    (1,2): [(0.0,'infeasible'),(0.0,'infeasible')],  # ci=15, mp=6: SKIP
    (1,3): [(0.0,'infeasible'),(0.0,'infeasible')],  # ci=15, mp=8: SKIP
    (2,0): [(0.0,None),(0.0,None)],       # ci=30, mp=2: PDR=0 (connectivity)
    (2,1): [(10.4,None),(0.0,None)],      # ci=30, mp=4: one seed 10.4% PDR
    (2,2): [(100.0,None),(100.0,None)],   # ci=30, mp=6: both 100%
    (2,3): [(100.0,None),(0.0,None)],     # ci=30, mp=8: one seed 100%
    (3,0): [(0.0,None),(0.0,None)],       # ci=60, mp=2: PDR=0 (connectivity)
    (3,1): [(100.0,None),(0.0,None)],     # ci=60, mp=4: one seed 100%
    (3,2): [(100.0,None),(100.0,None)],   # ci=60, mp=6: both 100%
    (3,3): [(100.0,None),(96.4,None)],    # ci=60, mp=8: both >0
}

# Theoretical feasibility: slotStep = floor(CI_us / (maxPeers+1) / 1250) * 1250
# Infeasible if slotStep < txWindow (3000us)
def theoretical_feasible(ci_us_val, mp):
    slot_step = int(ci_us_val / (mp + 1) / 1250) * 1250
    return slot_step >= txWindow_us, slot_step

# Build heatmap data: 0=infeasible(slot), 1=infeasible(connectivity), 2=feasible
heatmap = np.zeros((4, 4))
annotations = [['' for _ in range(4)] for _ in range(4)]

for ci_idx in range(4):
    for mp_idx in range(4):
        pdrs = results[(ci_idx, mp_idx)]
        any_positive = any(p > 0 for p, _ in pdrs)
        all_skip = all(r == 'infeasible' for _, r in pdrs)
        theo_ok, slot_step = theoretical_feasible(ci_us[ci_idx], maxpeers_list[mp_idx])

        if all_skip:
            heatmap[ci_idx, mp_idx] = 0  # slot infeasible
            annotations[ci_idx][mp_idx] = f'INFEASIBLE\n(slot={slot_step}us)'
        elif any_positive:
            heatmap[ci_idx, mp_idx] = 2  # feasible
            max_pdr = max(p for p, _ in pdrs)
            annotations[ci_idx][mp_idx] = f'FEASIBLE\nPDR={max_pdr:.0f}%'
        else:
            heatmap[ci_idx, mp_idx] = 1  # PDR=0 but not slot-infeasible
            annotations[ci_idx][mp_idx] = f'NO ROUTE\n(mp too low)'

# Custom colormap: red=0, yellow=1, green=2
from matplotlib.colors import ListedColormap
cmap = ListedColormap(['#d32f2f', '#ffa000', '#388e3c'])

fig, ax = plt.subplots(figsize=(8, 6))
im = ax.imshow(heatmap, cmap=cmap, vmin=0, vmax=2, aspect='auto')

ax.set_xticks(range(4))
ax.set_xticklabels(maxpeers_list)
ax.set_yticks(range(4))
ax.set_yticklabels(ci_labels)
ax.set_xlabel('maxPeers')
ax.set_ylabel('CI (ms)')
ax.set_title('BLE Slot Feasibility: CI vs maxPeers (2M PHY, txWindow=3ms)')

for i in range(4):
    for j in range(4):
        ax.text(j, i, annotations[i][j], ha='center', va='center',
                fontsize=8, color='white', fontweight='bold')

# Legend
from matplotlib.patches import Patch
legend_elements = [
    Patch(facecolor='#388e3c', label='Feasible (PDR > 0)'),
    Patch(facecolor='#ffa000', label='No route (maxPeers too low)'),
    Patch(facecolor='#d32f2f', label='Infeasible (slot overlap)'),
]
ax.legend(handles=legend_elements, loc='upper left', bbox_to_anchor=(1.02, 1))

plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim2_feasibility.png', dpi=150, bbox_inches='tight')
print("Saved claim2_feasibility.png")

# Print theoretical table
print("\nTheoretical feasibility (slotStep >= 3000us):")
print(f"{'CI(ms)':<8} {'mp=2':<12} {'mp=4':<12} {'mp=6':<12} {'mp=8':<12}")
for ci_idx, ci in enumerate(ci_us):
    row = f"{ci_labels[ci_idx]:<8}"
    for mp in maxpeers_list:
        ok, ss = theoretical_feasible(ci, mp)
        row += f"{'OK' if ok else 'NO'}({ss}us)".ljust(12)
    print(row)
