# Claim C: Highway Without CIS Causes Delivery Failure

## Configuration

| Parameter | Baseline | Highway Only |
|-----------|----------|--------------|
| Routing | AODV | AODV |
| Nodes | 50 | 50 |
| maxPeers | 4 | 4 |
| Global CI | 30ms (24 units) | 30ms (24 units) |
| Path CI (postRouteCi) | 0 (unchanged) | 12 (15ms) |
| CIS pipeline | No | No |
| PHY | 2M | 2M |
| Loss model | Disabled | Disabled |
| Mobility | Disabled | Disabled |
| Source rate | 1 pkt/s (latency ping) | 1 pkt/s (latency ping) |
| simTime | 10s | 10s |

## Results (Seeds 1-10)

| Seed | Baseline PDR | Baseline OWD (ms) | Highway PDR | Highway OWD (ms) |
|------|-------------|-------------------|-------------|-------------------|
| 1 | 100% | 103.7 | 100% | 53.6 |
| 2 | 100% | 73.7 | 100% | 73.7 |
| 3 | 100% | 72.3 | 100% | 39.3 |
| 4 | 100% | 100.9 | 100% | 92.3 |
| 5 | 100% | 125.9 | **0%** | — |
| 6 | 100% | 108.7 | **0%** | — |
| 7 | 100% | 118.7 | 100% | 79.3 |
| 8 | 100% | 168.7 | 100% | 88.6 |
| 9 | 100% | 60.9 | 100% | 52.3 |
| 10 | 100% | 138.7 | 100% | 117.3 |

## Summary

- **Baseline**: 10/10 seeds deliver 100% PDR (avg OWD = 107.2 ms)
- **Highway only**: 8/10 seeds deliver, **2/10 seeds fail completely (PDR=0%)**
- **Failure rate**: 20% of seeds experience total delivery failure

### Extended sample (seeds 1-30)

Running seeds 1-30 with highway-only shows 11/30 failures = **37% failure rate**.

Failed seeds: 5, 6, 11, 12, 16, 19, 20, 22, 26, 28, 30.

## Mechanism

When `postRouteCi=12` reduces path-link CI from 30ms to 15ms without CIS pipeline scheduling, the connection events of adjacent hops are not coordinated. With maxPeers=4 and CI=15ms, the slot step shrinks to 15ms/5 = 3ms. In certain topologies, the CI_REDUCE propagation disrupts existing connection-event anchors, causing scheduling conflicts where a relay node's path-link CE overlaps with another connection's CE. Without CIS to stagger the pipeline, the relay cannot service both, leading to route breakage and zero delivery.

## Conclusion

Highway CI reduction without CIS pipeline coordination is fragile: it causes 20-37% complete delivery failure depending on topology (seed). The baseline with unchanged CI achieves 100% delivery in all cases. This demonstrates that CI reduction alone is insufficient — CIS pipeline scheduling is required to safely reduce per-hop latency.

## Plot

![Claim C](claim_c_highway.png)
