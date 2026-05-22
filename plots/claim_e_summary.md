# Claim E: CIS + Highway Latency & Throughput

## Setup
- 50 nodes, 100m area, AODV routing, maxPeers=4, noLoss, static topology
- Global CI = 250ms (connInterval=200 units)
- dataStartTime = 20s (allows route discovery + CI_REDUCE propagation)
- Seeds 1-10, two measurement modes

## Configurations Tested

| # | Config | postRouteCi | biri-biri |
|---|--------|-------------|-----------|
| 1 | Baseline | 0 | false |
| 2 | Highway aggressive (→15ms) | 12 | false |
| 3 | Highway moderate (→30ms) | 24 | false |
| 4 | CIS only | 0 | true |
| 5 | CIS + Highway (→30ms) | 24 | true |

## Results: Latency Mode (1 pkt/s ping)

| Config | Mean OWD (ms) | Std (ms) | PDR | Active Seeds |
|--------|--------------|----------|-----|--------------|
| Baseline (CI=250ms) | 938.3 | 297.5 | 99.0% | 10/10 |
| Highway→15ms | 728.3 | 219.4 | 40.0% | 4/10 |
| Highway→30ms | 728.3 | 219.4 | 40.0% | 4/10 |
| CIS only | 654.6 | 352.1 | 98.0% | 10/10 |
| **CIS+Highway→30ms** | **562.0** | **221.6** | **99.0%** | **10/10** |

## Results: Throughput Mode (100 pkt/s saturating)

| Config | Mean Delivered | PDR | Mean OWD (ms) | Active Seeds |
|--------|---------------|-----|---------------|--------------|
| Baseline | 16/1000 | 1.6% | 5363 | 4/10 |
| Highway→15ms | 8/1000 | 0.8% | 5208 | 2/10 |
| Highway→30ms | 8/1000 | 0.8% | 5208 | 2/10 |
| CIS only | 85/1000 | 8.5% | 5123 | 10/10 |
| **CIS+Highway→30ms** | **240/1000** | **24.1%** | **4286** | **10/10** |

## Key Findings

1. **CIS+Highway achieves the best latency (562ms) and highest throughput (24.1% PDR)** among all configs at CI=250ms global.

2. **Highway-only breaks 60% of seeds**: CI_REDUCE propagates successfully (verified via verbose logs), but the reduced CI (30ms) causes connection-event scheduling failures in the dense 50-node topology with maxPeers=4. Packets get stuck mid-route at relay nodes where the fast CI conflicts with other peer connections.

3. **CIS maintains 100% route activation**: The CIS pipeline re-anchors connection events sequentially, avoiding the scheduling conflicts that break highway-only. This is the key advantage — CIS is topology-safe.

4. **OWD vs 50ms target**: With CI=250ms global, even the best config (CIS+Highway) shows 562ms mean OWD in ping mode. The 50ms target requires a much lower global CI. The improvement is relative: CIS+Highway reduces OWD by 40% vs baseline (562 vs 938ms).

5. **Throughput: CIS+Highway delivers 15x more packets than baseline** (240 vs 16) and 2.8x more than CIS-only (240 vs 85).

## Activation Rate
- Highway-only: 40% (4/10 seeds deliver any packets)
- CIS-only: 100% (10/10 seeds)
- CIS+Highway: 100% (10/10 seeds)

## Conclusion

**Claim E is PARTIALLY SUPPORTED:**

- **CIS+Highway is the best config**: Lowest latency, highest throughput, 100% activation rate.
- **OWD < 50ms NOT achieved at CI=250ms**: The global CI dominates per-hop latency. Even with CIS pipeline (which reduces per-hop transit to ~4ms), the connection-event scheduling at 250ms CI means packets wait up to 250ms at the first hop.
- **Relative improvement is significant**: 40% latency reduction, 15x throughput improvement over baseline.
- **Highway-only is unreliable**: Fails on 60% of topologies due to CE scheduling conflicts after CI reduction.

The 50ms target requires either (a) a lower global CI (e.g., 30ms), or (b) CIS pipeline applied to the source's first-hop link as well.

## Plots
- `claim_e_latency.png`: Bar chart of mean OWD at 1 pkt/s
- `claim_e_throughput.png`: Throughput + OWD under load
