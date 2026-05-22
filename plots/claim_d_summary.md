# Claim D: CIS Pipeline — Reliable but CI-Bounded

## Claim
"CIS pipeline maintains ~100% PDR and reduces per-hop delay to 2×txWindow. At CI=30ms: OWD ≈ 30-45ms (meets RTC target). At CI=250ms: OWD ≈ 280ms (still CI-bounded, fails)."

## Results

| Config | Mean PDR | Mean OWD | Per-hop delay | Verdict |
|--------|----------|----------|---------------|---------|
| Baseline CI=30ms | 100.0% | 113.0 ms | ~25 ms | Exceeds 100ms target |
| CIS CI=30ms | 99.4% | 99.1 ms | ~6 ms | Borderline (per-hop reduced 4x) |
| Baseline CI=250ms | 7.9% | 5228 ms | N/A | Catastrophic failure |
| CIS CI=250ms | 39.2% | 8845 ms | 6 ms | Fails — queue-bounded |

Seeds: 1-10 for CI=30ms (excluding seed 6: no route), 1-5 for CI=250ms.
Binary: `ns3-dev-my_ble_test-optimized`
Base params: `--routing=1 --nNodes=50 --maxPeers=4 --area=100 --linkRange=50 --noLoss=true --relayMove=false`

## Analysis

### CI=30ms: CIS reduces per-hop delay but OWD is dominated by service time
- CIS successfully reduces per-hop relay delay from ~25ms (CI/2) to ~6ms (2×txWindow ≈ 2×3ms)
- However, total OWD (~99ms) is dominated by the 100ms source interval ("service time" in the OWD breakdown)
- The per-hop improvement is real: 4-5 hop routes see ~20ms less total relay delay with CIS
- PDR remains near-perfect (99.4% mean) — CIS does not degrade reliability

### CI=250ms: Fundamental capacity failure
- Source generates 10 pkt/s but CI=250ms can only drain ~4 pkt/s per connection event
- Queue grows unboundedly, causing multi-second OWD regardless of CIS
- CIS improves route establishment (40% PDR vs 8% baseline) but cannot fix the capacity mismatch
- This confirms CI=250ms is fundamentally incompatible with RTC traffic rates

## Claim Assessment: PARTIALLY SUPPORTED

The claim is **partially supported** with important nuances:

1. **CIS per-hop delay reduction: CONFIRMED** — Per-hop drops from ~25ms to ~6ms (matches "2×txWindow" prediction of 2×3=6ms)
2. **CIS maintains PDR: CONFIRMED** at CI=30ms (99.4%), but NOT at CI=250ms (39.2%) due to capacity limits
3. **CI=30ms meets RTC: BORDERLINE** — Mean OWD is 99ms, right at the 100ms target. The claim's "30-45ms" prediction is too optimistic because it doesn't account for the 100ms source service interval
4. **CI=250ms fails: CONFIRMED** — but the failure mode is queue overflow (OWD ~9s), not the predicted "~280ms CI-bounded" delay. The failure is worse than claimed.

## Key Insight
The original claim assumes single-packet latency. In practice, the source interval (100ms) dominates OWD at CI=30ms, and queue overflow dominates at CI=250ms. The CIS per-hop optimization is real but the end-to-end story is more complex than "OWD ≈ H × pipeline_step".
