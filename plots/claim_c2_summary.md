# Claim C2: Highway Increases Path Throughput (No CIS)

## Setup
- 50 nodes, mp=6, AODV, 2M PHY, 200B packets, noLoss, area=100m, linkRange=50m
- Credit-based backpressure (saturate, credits=2)
- Seeds 1-5 (seed 4 excluded: no route found in all configs)
- Data window: 27s (simTime=30s, dataStartTime=3s)
- NO --biri-biri (CIS pipeline disabled) — isolating highway CI reduction alone

## Configs
| Config | Global CI | Path CI | CIS Pipeline |
|--------|-----------|---------|--------------|
| Baseline | 17.5ms (ci=14) | same | No |
| Highway 15ms | 250ms (ci=200) | 15ms (postRouteCi=12) | No |
| Highway 7.5ms | 250ms (ci=200) | 7.5ms (postRouteCi=6) | No |

## Results (mean over 4 seeds, excluding seed 4 no-route)

| Config | Throughput (kbps) | PDR | OWD (ms) |
|--------|-------------------|-----|----------|
| Baseline (CI=17.5ms) | 47.1 +/- 43.4 | 28.1% | 1854 |
| Highway only (15ms) | 3.2 +/- 3.2 | 3.0% | 1461 |
| Highway only (7.5ms) | 0.1 +/- 0.0 | 25.0% | 684 |

## Per-Seed Detail

### Config 1 (Baseline)
| Seed | Delivered | PDR | OWD (ms) |
|------|-----------|-----|----------|
| 1 | 41 | 2.4% | 2956 |
| 2 | 83 | 2.9% | 2651 |
| 3 | 1528 | 53.5% | 893 |
| 5 | 1528 | 53.5% | 916 |

### Config 2 (Highway 15ms)
| Seed | Delivered | PDR | OWD (ms) |
|------|-----------|-----|----------|
| 1 | 108 | 3.6% | 1819 |
| 2 | 0 | 0.0% | - |
| 3 | 1 | 0.0% | 704 |
| 5 | 110 | 8.4% | 1861 |

### Config 3 (Highway 7.5ms)
| Seed | Delivered | PDR | OWD (ms) |
|------|-----------|-----|----------|
| 1 | 1 | 33.3% | 642 |
| 2 | 1 | 33.3% | 642 |
| 3 | 1 | 0.0% | 892 |
| 5 | 1 | 33.3% | 557 |

## Analysis

**CLAIM NOT SUPPORTED.** Highway CI reduction alone (without CIS pipeline) performs WORSE than baseline.

**Why highway-only fails:**
1. Background CI is relaxed to 250ms, which means AODV route maintenance packets (keepalives, RREP) are also delayed on non-path links, causing route instability.
2. Without CIS pipeline scheduling, path links at fast CI fire at random offsets. A packet arriving at hop N must wait up to CI/2 for the next CE to hop N+1. With 4-5 hops, this accumulates to hundreds of ms per packet.
3. The backpressure source (credits=2) stalls because the pipeline never fills — each hop independently waits for its CE, so end-to-end throughput collapses.
4. Config 3 (7.5ms) is even worse: the source only manages to send 3 packets total because the credit system never gets ACKs back fast enough to release more credits.

**Key insight:** Highway CI reduction is necessary but NOT sufficient for throughput improvement. CIS pipeline scheduling (--biri-biri) is what makes highway work — it coordinates hop timing so packets flow through the pipeline without per-hop CE wait. Without CIS, fast path CI just wastes radio time on empty connection events.

## Verdict
CLAIM NOT SUPPORTED in isolation. Highway alone does not increase throughput. The throughput benefit requires CIS pipeline scheduling (--biri-biri shows 3.3-5.7x improvement). Highway is an enabler for CIS, not a standalone optimization.

## Plot
![C2 Throughput](claim_c2_throughput.png)
