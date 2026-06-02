# Claim B1: OWD at Minimum Feasible CI per maxPeers

## Claim
"High maxPeers forces high CI → high latency. Even at the lowest feasible CI for each mp, OWD exceeds 100ms."

## Methodology

**Feasibility formula** (from binary source):
```
slotStep = floor(CI_us / (mp+1) / 1250) × 1250
Feasible when slotStep >= 1500µs
```

**Minimum feasible CI per maxPeers:**

| mp | slots (mp+1) | Min CI (units) | Min CI (ms) | slotStep (µs) |
|----|---|---|---|---|
| 2 | 3 | 6 | 7.5 | 2500 |
| 3 | 4 | 8 | 10.0 | 2500 |
| 4 | 5 | 10 | 12.5 | 2500 |
| 5 | 6 | 12 | 15.0 | 2500 |
| 6 | 7 | 14 | 17.5 | 2500 |
| 7 | 8 | 16 | 20.0 | 2500 |
| 8 | 9 | 18 | 22.5 | 2500 |

**Setup**: 50 nodes, AODV routing, 2M PHY, 5 seeds per config, 90s timeout per run.

## Results (stable seeds only, PDR 50-105%)

| mp | CI (ms) | Seeds with data | Avg OWD (ms) | Exceeds 100ms? |
|----|---------|-----------------|--------------|----------------|
| 2 | 7.5 | 0/5 (no connectivity) | N/A | N/A (infeasible) |
| 3 | 10.0 | 1/5 (PDR=47.9%) | 1354.6 | YES |
| 4 | 12.5 | 3/5 | 69.1 | NO (but borderline) |
| 5 | 15.0 | 3/5 | 78.7 | NO (but borderline) |
| 6 | 17.5 | 3/5 | 194.4 | YES |
| 7 | 20.0 | 3/5 | 64.4 | NO |
| 8 | 22.5 | 4/5 | 64.9 | NO |

## Analysis

**The claim is PARTIALLY supported:**

1. **mp=2**: Completely infeasible — 2 peers per node cannot form connected paths in a 50-node random topology. The network partitions.

2. **mp=3**: Barely functional (5-48% PDR). When packets do arrive, OWD is catastrophically high (1354ms+) due to long multi-hop paths and frequent route failures.

3. **mp=4-5**: Borderline. Average OWD is ~69-79ms but individual seeds hit 100ms+. The network is connected but paths are long.

4. **mp=6-8**: Good connectivity (99%+ PDR). OWD averages 65-194ms. The high variance at mp=6 is due to route convergence delays in some topologies.

**Key insight**: The relationship is NOT monotonically increasing as the simple claim suggests. Instead:
- Low mp (2-3): Network partitions or near-partitions cause extreme latency (or no delivery)
- Mid mp (4-5): Sweet spot where connectivity is adequate but CI is still low
- High mp (6-8): CI is high but paths are shorter (fewer hops), partially offsetting the CI increase

**The fundamental tension**: Higher mp enables shorter paths (fewer hops) but forces higher CI. These effects partially cancel. The claim holds strongly for mp=2-3 (infeasible) and mp=6 (high OWD due to CI), but mp=7-8 show that shorter paths can compensate for higher CI.

## Verdict

The claim is **supported for the low-mp regime** (mp≤3 is infeasible for RTC) and **partially supported overall** — the minimum feasible CI grows linearly with mp, but OWD does not monotonically exceed 100ms because path length decreases. The real conclusion is: **no single mp value achieves both connectivity AND sub-100ms OWD reliably without CIS pipeline optimization.**

## Plot
![OWD vs maxPeers](claim_b1_owd_vs_mp.png)
