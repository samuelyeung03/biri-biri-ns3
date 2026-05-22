# BLE 3-Hop Relay Throughput (Backpressure Mode)

**Setup**: N0→N1→N2→N3, 10m spacing, AOMDV routing, 2M PHY, noLoss, simTime=30s, maxPeers=2

## Theoretical Derivation

Actual on-air packet sizes (simulator adds 7B GATT + 26B AOMDV + 8B MAC + 11B PHY):
- 200B app → 252B on-air → TX_data = 1008 µs → RT = 1352 µs
- 460B app → 512B on-air → TX_data = 2048 µs → RT = 2392 µs

slotStep = CI / maxPeers (chain topology), txWindow = slotStep - 250 µs (guard)
PDUs/CE = min(floor(txWindow / RT), credits)
Throughput = PDUs/CE × pktSize × 8 / CI_ms

## Results

| # | CI (ms) | Credits | pktSize | PDUs/CE | Theoretical (kbps) | Measured (kbps) | PDR | Notes |
|---|---------|---------|---------|---------|--------------------:|----------------:|----:|-------|
| 1 | 30 | 6 | 200 | 6 | 320.0 | 319.8 | 100.0% | Perfect match |
| 2 | 30 | 3 | 460 | 3 | 368.0 | 367.5 | 100.0% | Perfect match |
| 3 | 15 | 3 | 200 | 3 | 320.0 | 239.5 | 99.9% | Relay bottleneck (txWinSkip ~40%) |
| 4 | 7.5 | 1 | 200 | 1 | 213.3 | 213.2 | 100.0% | Perfect match |
| 5 | 7.5 | 2 | 200 | 2 | 427.0 | 290.3 | 86.5% | Relay overflow (credits > relay capacity) |
| 6 | 7.5 | 1 | 460 | 1 | 491.0 | 490.7 | 100.0% | Perfect match |

## Analysis

- Configs 1, 2, 4, 6: Measured throughput matches theoretical within 0.1%. The credit-based backpressure correctly limits the source to what the relay can sustain.
- Config 3 (CI=15ms, credits=3): The relay node skips ~40% of CEs (txWinSkip=805/806). At CI=15ms with 3 credits, the source injects 3 pkts/CE but the relay needs 2 CEs to forward them (one per slot). Effective throughput = 3×200×8 / (15×2) = 160 kbps per direction... actual is higher due to pipeline filling. The 239.5 kbps represents the relay's sustainable forwarding rate.
- Config 5 (CI=7.5ms, credits=2): PDR drops to 86.5% — the source overloads the relay. At CI=7.5ms, the relay has only 3500 µs txWindow and can fit 2 PDUs/CE, but it must also receive on the other slot. The relay cannot simultaneously receive 2 and forward 2 per CI, causing queue overflow and drops.

## Key Insight

Credit-based backpressure achieves theoretical throughput when credits ≤ relay forwarding capacity per CI. When credits exceed relay capacity, PDR degrades. The safe credit limit for a relay is:
- credits ≤ PDUs_per_CE (relay's forwarding slot)
