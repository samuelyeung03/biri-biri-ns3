# Claim D: CIS Pipeline Reduces Per-Hop Latency and Maintains Throughput

## Setup
- Binary: `ns3-dev-my_ble_test-optimized`
- Common: `--routing=1 --nNodes=50 --maxPeers=4 --area=100 --linkRange=50 --noLoss=true --relayMove=false`
- Seeds: 1-5 per config
- Two measurement modes: ping (1 pkt/s, `--srcIntervalMs=1000`) and saturating (100 pkt/s, `--srcIntervalMs=10`)

## Results: Ping Mode (1 pkt/s — pure scheduling delay, no queuing)

| Config | Per-Hop Delay | End-to-End OWD | Hops | PDR |
|--------|--------------|----------------|------|-----|
| Baseline CI=30ms | 17.9 ms | 102.3 ms | 4.2 | 100% |
| **CIS CI=30ms** | **10.2 ms** | **87.0 ms** | 4.2 | 100% |
| Baseline CI=250ms | 149.9 ms | 1494.7 ms | 5.0 | 96% |
| **CIS CI=250ms** | **24.9 ms** | **1182.7 ms** | 5.0 | 95% |

### Analysis
- **CI=30ms**: CIS reduces per-hop delay from 17.9ms to 10.2ms (**43% reduction**). End-to-end OWD drops from 102ms to 87ms — below the 100ms real-time target.
- **CI=250ms**: CIS reduces per-hop delay from 149.9ms to 24.9ms (**83% reduction**). The pipeline step (~4.25ms = txWindow + 1.25ms) dominates instead of CI/2 (~125ms).
- PDR remains near-perfect in both cases — CIS does not degrade reliability.

## Results: Saturating Mode (100 pkt/s — throughput under load)

| Config | Throughput (kbps) | PDR | OWD | Avg Hops |
|--------|------------------|-----|-----|----------|
| Baseline CI=30ms | 15.8 | 14.1% | 1003 ms | 1.6 |
| **CIS CI=30ms** | **43.7** | **39.0%** | 2108 ms | 4.2 |
| Baseline CI=250ms | 0.3 | 1.1% | 4076 ms | 2.6 |
| **CIS CI=250ms** | **1.1** | **3.9%** | 11557 ms | 5.0 |

### Analysis
- **CIS delivers 2.8x more throughput** at CI=30ms (43.7 vs 15.8 kbps).
- Baseline's lower OWD under saturation is misleading: it drops packets at early hops (avg 1.6 hops delivered vs 4.2 for CIS), so only short-path packets arrive, biasing OWD down.
- CIS maintains the full multi-hop route under load, delivering packets across all 4+ hops.
- Under saturation, both configs exceed 100ms OWD due to queuing — expected at 100 pkt/s on a 5-hop BLE mesh.

## Claim Assessment: SUPPORTED

1. **CIS per-hop delay reduction: CONFIRMED** — 43% at CI=30ms, 83% at CI=250ms (ping mode isolates pure scheduling).
2. **CIS maintains throughput: CONFIRMED** — 2.8x higher throughput under saturation at CI=30ms.
3. **CI=30ms + CIS meets RTC target: CONFIRMED** — 87ms mean OWD at 1 pkt/s, below 100ms.
4. **CI=250ms is CI-bounded: CONFIRMED** — Even with CIS, OWD is ~1183ms (5 hops × ~237ms effective per-hop including initial wait), confirming the CI floor.
