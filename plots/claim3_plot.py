import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

flood_owd = [10789.0, 11838.4, 11481.3, 10738.8, 6923.8]
flood_pdr = [3.5, 2.2, 3.2, 2.6, 5.1]
aodv_owd = [47.3, 141.1, 163.6, 111.1, 66.1]
aodv_pdr = [100.0, 100.0, 100.0, 100.0, 100.0]

flood_avg = np.mean(flood_owd)
aodv_avg = np.mean(aodv_owd)
flood_pdr_avg = np.mean(flood_pdr)
aodv_pdr_avg = np.mean(aodv_pdr)

fig, ax = plt.subplots(figsize=(7, 5))
x = np.array([0, 1])
bars = ax.bar(x, [flood_avg, aodv_avg], width=0.5,
              yerr=[[flood_avg - min(flood_owd), aodv_avg - min(aodv_owd)],
                    [max(flood_owd) - flood_avg, max(aodv_owd) - aodv_avg]],
              capsize=8, color=['#d62728', '#2ca02c'], edgecolor='black')
ax.set_xticks(x)
ax.set_xticklabels(['Flood', 'AODV'])
ax.set_ylabel('Average OWD (ms)')
ax.set_title('Flood vs AODV at Saturation (50 nodes, mp=6, CI=30ms)')
ax.axhline(100, color='red', linestyle='--', linewidth=1, label='RTC budget (100ms)')
ax.legend(loc='upper right')
ax.annotate(f'PDR={flood_pdr_avg:.1f}%', xy=(0, flood_avg), xytext=(0, flood_avg + 400),
            ha='center', fontsize=10, fontweight='bold')
ax.annotate(f'PDR={aodv_pdr_avg:.1f}%', xy=(1, aodv_avg), xytext=(1, aodv_avg + 400),
            ha='center', fontsize=10, fontweight='bold')
ratio = flood_avg / aodv_avg
ax.text(0.5, 0.5, f'Flood OWD is {ratio:.0f}x higher than AODV',
        transform=ax.transAxes, ha='center', fontsize=11, style='italic')
plt.tight_layout()
plt.savefig('/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim3_flood_vs_aodv.png', dpi=150)
print(f"Flood avg OWD: {flood_avg:.1f} ms, PDR: {flood_pdr_avg:.1f}%")
print(f"AODV avg OWD: {aodv_avg:.1f} ms, PDR: {aodv_pdr_avg:.1f}%")
print(f"Ratio: {ratio:.1f}x")
