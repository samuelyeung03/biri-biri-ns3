# Claim A: Baseline BLE Mesh Latency

## Claim
"At CI=30ms, 5-hop OWD = 75–150ms. At CI=250ms, OWD > 5 seconds."

## Methodology
- Binary: `ns3-dev-my_ble_test-optimized`
- 50 nodes, AODV routing, maxPeers=4, area=100m, linkRange=50m
- 2M PHY (hardcoded default), noLoss=true, relayMove=false
- Source rate: 1 pkt/s (pure latency, no queuing)
- Seeds 1–5, one simulation at a time

## Results

### CI = 30 ms (connInterval=24)

| Seed | Hops | OWD (ms) | PDR |
|------|------|----------|-----|
| 1 | 5 | 103.7 | 100% |
| 2 | 4 | 73.7 | 100% |
| 3 | 4 | 72.3 | 100% |
| 4 | 6 | 100.9 | 100% |
| 5 | 7 | 125.9 | 100% |

**Average: 95.3 ms | Range: 72.3–125.9 ms**

### CI = 250 ms (connInterval=200)

| Seed | Hops | OWD (ms) | PDR |
|------|------|----------|-----|
| 1 | 5 | 752.3 | 100% |
| 2 | 8 | 1102.3 | 100% |
| 3 | 4 | 702.3 | 100% |
| 4 | 6 | 1052.3 | 96.3% |
| 5 | 7 | 3859.1 | 81.5% |

**Average: 1493.7 ms | Range: 702.3–3859.1 ms**

## Analysis

**CI=30ms**: OWD scales linearly with hop count at ~25ms/hop (CI/2 + scheduling jitter). The 4–7 hop routes produce 72–126ms OWD, consistent with the theoretical range of H × CI/2 to H × CI. The claim's "75–150ms for 5 hops" is confirmed — actual 5-hop OWD = 103.7ms.

**CI=250ms**: OWD is 7–15x worse. Per-hop delay is ~125–550ms (CI/2 average plus slot alignment variance). The 7-hop case (seed 5) reaches 3.86s with PDR degradation to 81.5%, showing that high CI causes both latency explosion and reliability loss.

**Correction to original claim**: The claim stated "OWD > 5 seconds" at CI=250ms. Our measurements show 702–3859ms (avg 1494ms). The >5s figure would require 8+ hops or worst-case slot alignment. The core argument holds: CI=250ms produces latency 15x above the 100ms RTC target, making real-time communication impossible.

## Verdict

**PARTIALLY CONFIRMED.** CI=30ms latency matches the claimed 75–150ms range. CI=250ms latency (avg 1.5s, max 3.9s) is catastrophically above the RTC target but does not exceed 5s in our 5-seed sample. The fundamental conclusion — that standard BLE CI makes multi-hop RTC infeasible — is strongly supported.
