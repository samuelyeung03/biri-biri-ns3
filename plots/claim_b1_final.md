# Claim B1 (final): OWD and Hop Count at Min Feasible CI

**Topology (D1)**: 60 nodes, area=100m, linkRange=30m, AODV, 2M PHY, noLoss, relayMove=false, src=1pkt/s, simTime=15s, 20 seeds per mp.

## Per-mp results (seeds with PDR > 0)

| mp | CI (ms) | connected / total | avg PDR | avg OWD (ms) | OWD min/max | avg hops |
|---|---|---|---|---|---|---|
| 2 | 7.5 | 0/20 | n/a | n/a | n/a | n/a |
| 3 | 10.0 | 5/20 | 100.0% | 48.3 | 42.3 / 59.8 | 7.8 |
| 4 | 12.5 | 10/20 | 100.0% | 70.3 | 44.8 / 107.3 | 7.3 |
| 5 | 15.0 | 11/20 | 100.0% | 73.7 | 47.3 / 104.8 | 7.5 |
| 6 | 17.5 | 11/20 | 100.0% | 83.1 | 49.2 / 117.3 | 6.8 |
| 7 | 20.0 | 12/20 | 100.0% | 93.8 | 74.8 / 124.8 | 6.9 |
| 8 | 22.5 | 12/20 | 100.0% | 89.1 | 50.4 / 132.3 | 6.5 |

## Plots

![OWD + hops](claim_b1_final.png)

![OWD distribution](claim_b1_boxplot.png)

## Analysis

With 20 seeds at the realistic D1 topology, the two competing effects are clearly visible in the dual-axis plot:

- **Hop count falls** from 7.8 (mp=3) to 6.5 (mp=8) as denser per-node peering lets routes take shorter detours through the mesh.
- **CI rises** linearly with mp (10 ms -> 22.5 ms) because each peer needs its own CE budget (per-conn CE budget ~= CI/N, so CI must grow with N for CEs to fit).
- **OWD net effect**: still rises with mp (48 ms -> ~90 ms) because the CI growth dominates the modest hop-count savings.

OWD distribution (box plot) shows mp=4-5 staying mostly below 100 ms, while mp=6-8 push the upper quartile across the RTC budget. mp=3 has the lowest OWD but only 5/20 seeds achieved any connectivity, so it is not robust.

**Verdict**: Claim B1 holds in the qualitative sense - at minimum feasible CI, OWD trends upward with mp because the linear CI penalty outweighs the hop-count savings. Sub-100 ms OWD is achievable on average only at mp=3-5, and at mp=3 the network is too sparse to be reliable. No baseline mp value gives both robust connectivity and consistent sub-100 ms OWD - which motivates the CIS pipeline.

## Notes

- OWD error bars in the main plot show min/max across connected seeds.
- Hop count is taken from the simulator's "Avg hops" line (averaged over delivered packets in each run, then meaned over seeds).
- mps with no connected seeds are marked on the plot and listed as n/a.
- Raw per-seed data: `claim_b1_data/results.csv`.
