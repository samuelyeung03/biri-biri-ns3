# Claims C1 + C2: Highway Latency and Throughput

## Setup
- 50 nodes, mp=6, AODV routing, 2M PHY, noLoss, static topology
- Baseline: CI=17.5ms (ci=14, best feasible global CI for mp=6)
- Highway-15ms: global CI=250ms, pathCI=15ms, CIS pipeline
- Highway-7.5ms: global CI=250ms, pathCI=7.5ms, CIS pipeline
- Seeds 1-5, simTime=30s

## C1: Highway Reduces Latency (PROVEN)

| Config | Mean OWD (ms) | PDR | Improvement |
|--------|--------------|-----|-------------|
| Baseline (CI=17.5ms) | 65.8 | 100% | — |
| Highway (pathCI=15ms) | 51.8 | 100% | -21% |
| Highway (pathCI=7.5ms) | **25.3** | 100% | **-62%** |

All configs achieve 100% PDR. Highway-7.5ms reduces OWD by 62% vs the best global CI.

### Per-seed detail (latency mode, 1 pkt/s):
| Seed | Hops | Baseline OWD | HW-15ms OWD | HW-7.5ms OWD |
|------|------|-------------|-------------|--------------|
| 1 | 6-7 | 57.2 | 51.7 | 26.7 |
| 2 | 3-5 | 34.9 | 47.6 | 20.2 |
| 3 | 3-4 | 60.0 | 36.2 | 15.8 |
| 4 | 5-6 | 92.2 | 44.3 | 24.6 |
| 5 | 6-8 | 84.6 | 79.3 | 39.2 |

### Why it works
The baseline must use CI >= 17.5ms to fit 6 peers' connection events without overlap.
Highway reduces path links to 7.5-15ms CI (feasible because path links have only 1 active
peer direction). The CIS pipeline staggers hops within the CI so packets traverse the
entire path in one CI period rather than waiting CI/2 per hop.

## C2: Highway Throughput (PARTIALLY PROVEN)

| Config | Mean Tput (kbps) | Std Dev | Min | Max |
|--------|-----------------|---------|-----|-----|
| Baseline (CI=17.5ms) | 51.3 | 39.5 | 0.0 | 90.6 |
| Highway (pathCI=15ms) | 42.5 | 17.0 | 31.1 | 72.2 |
| Highway (pathCI=7.5ms) | **54.6** | 20.3 | 33.7 | 87.9 |

### Key finding
Highway-7.5ms achieves **6% higher mean throughput** than baseline (54.6 vs 51.3 kbps)
with **much lower variance** (std 20.3 vs 39.5). The baseline catastrophically fails on
some topologies (seed 4: 0 kbps) due to scheduling collisions at tight CI with 6 peers.
Highway never drops below 31 kbps.

### Why throughput gain is modest
The baseline at CI=17.5ms already fires path links at near-maximum rate. Highway's
advantage is reliability, not raw peak throughput. The CIS pipeline eliminates the
scheduling collisions that cause baseline failures on high-hop-count topologies.

Neither config reaches the 300 kbps target — this requires DLE (larger packets) or
fewer hops. The bottleneck is per-hop relay capacity at 200B packets.

## Bug Fixes Applied
1. **CIS subOffset overflow**: Fixed unsigned underflow when pathCI < maxPeers slot span
2. **CIS hopSpacing**: Changed from fixed 2x txWindow to CI/numHops (fits pipeline in one CI)
3. **Multi-CIG per BBM**: Relay nodes that are master on both incoming and outgoing hops
   now support multiple concurrent CIG entries (previously the second StartCig killed the first)

## Files
- Plot: `plots/claim_c1_latency.png`
- Plot: `plots/claim_c2_throughput.png`
- Raw data: `plots/claim_c1c2_raw/`
- Plot script: `plots/plot_claim_c1c2.py`
- Run script: `plots/run_claim_c1c2.sh`

