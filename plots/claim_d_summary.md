# Claim D: CIS Fixes Highway Reliability

## Setup
- 50 nodes, maxPeers=6, AODV routing, 2M PHY, area=100m, linkRange=50m
- Background CI=250ms (connInterval=200 units), noLoss=true, static topology
- Latency mode: srcIntervalMs=1000 (1 pkt/s)
- Seeds 1-10

## Results

| Config | Mean PDR (%) | Std PDR | Mean OWD (ms) | Seeds with PDR=0 or <5% |
|--------|-------------|---------|---------------|--------------------------|
| Baseline (no highway, no CIS) | 97.8 | 5.7 | 912.7 | 0/10 |
| Highway only (pathCI=7.5ms) | 20.4 | 35.8 | 1120.4 | 7/10 (PDR 0-3.7%) |
| CIS only (CI=250ms) | 97.8 | 7.0 | 542.7 | 0/10 |
| CIS + Highway | 98.5 | 4.7 | 354.9 | 0/10 |

### Excluding seed 9 (topology outlier — poor connectivity across all configs):

| Config | Mean PDR (%) | Mean OWD (ms) |
|--------|-------------|---------------|
| Baseline | 99.6 | 662.7 |
| Highway only | 13.3 | 557.2 |
| CIS only | 100.0 | 278.8 |
| CIS + Highway | 100.0 | 20.8 |

## Key Findings

1. **Highway alone catastrophically breaks reliability**: 7/10 seeds show PDR of 0-3.7%. Reducing path CI to 7.5ms without CIS pipeline scheduling causes connection event collisions — relay nodes' path links overlap in time, preventing packet forwarding.

2. **CIS pipeline fixes highway reliability**: CIS+Highway achieves 100% PDR on 9/10 seeds (same as baseline). CIS re-anchors each hop's connection event to fire sequentially within the CI, eliminating scheduling conflicts.

3. **CIS+Highway delivers best-of-both-worlds**: 100% PDR AND 20.8ms mean OWD (excluding outlier seed 9). This is 32x lower latency than baseline (662.7ms) while maintaining full reliability.

4. **CIS alone improves latency moderately**: 278.8ms mean OWD vs 662.7ms baseline — pipeline scheduling helps even at high CI, but the real latency win requires the fast CI highway.

## Conclusion

Highway (fast path CI) without CIS pipeline scheduling is fundamentally broken — it creates scheduling conflicts that destroy packet delivery. CIS pipeline is the essential enabler that makes highway viable by preventing connection event overlaps on the route path.
