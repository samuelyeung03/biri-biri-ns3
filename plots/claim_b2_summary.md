# Claim B2: Per-Link Throughput vs maxPeers

## Claim
"High maxPeers reduces per-link throughput because slot shrinks."

## Setup
- Binary: `ble_3hop_test` (3-hop linear chain, N0→N1→N2→N3)
- CI = 30 ms (24 units), 2M PHY, 200B payload, noLoss
- Credit-based backpressure (`--saturate=true`)
- Slot formula: `slotStep = (CI_us / maxPeers / 1250) * 1250` (bipartite chain)
- Credits tuned to maximum stable value per config (100% PDR)

## Results

| maxPeers | slotStep (us) | txWindow (ms) | Credits | Measured (kbps) | Theoretical (kbps) |
|----------|---------------|---------------|---------|-----------------|-------------------|
| 2 | 15000 | 14.75 | 9 | 479.9 | 586.7 |
| 3 | 10000 | 9.75 | 6 | 319.8 | 373.3 |
| 4 | 5000 | 4.75 | 5 | 266.1 | 266.7 |
| 5 | 5000 | 4.75 | 3 | 159.7 | 160.0 |
| 6 | 5000 | 4.75 | 3 | 159.7 | 160.0 |

## Analysis

**Claim CONFIRMED.** Throughput drops from 480 kbps (mp=2) to 160 kbps (mp=5/6) — a 3x reduction.

Key observations:
1. **Slot shrinkage is the mechanism**: As maxPeers increases, each connection gets a smaller time slot. Fewer PDUs fit per connection event, directly reducing throughput.
2. **1250us rounding creates plateaus**: mp=5 and mp=6 both round to slotStep=5000us, giving identical throughput. The discrete nature of BLE timing creates step-function behavior.
3. **Relay bottleneck**: Measured throughput is below theoretical for mp=2,3 because relay nodes share slot time between receiving and forwarding. At mp=4+, the credit limit matches PDUs/CE exactly.
4. **Video RTC threshold**: Only mp≤3 meets the 300 kbps target. At mp=4, throughput (266 kbps) falls below the video RTC requirement.

## Implication for Biribiri
Networks requiring video RTC must limit maxPeers to 3 (at CI=30ms) or reduce CI to compensate. The CIS pipeline ensures throughput is independent of hop count, but per-link capacity is bounded by slot width.

## Plot
![Throughput vs maxPeers](claim_b2_throughput_vs_mp.png)
