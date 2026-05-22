# Claim E: Backpressure Throughput Results

## Configuration

| Parameter | Value |
|-----------|-------|
| Nodes | 50 |
| Routing | AODV |
| Max peers | 4 |
| Area | 100m x 100m |
| Link range | 50m |
| Packet size | 460 B |
| Global CI | 200 units (250 ms) |
| PHY | 2M |
| Loss model | Disabled |
| Mobility | Disabled |
| SimTime | 30s (data window: 27s) |
| Seeds | 1-5 |

## Configs

| # | Name | Key flags | Credits |
|---|------|-----------|---------|
| 1 | CIS+Highway→30ms | `--biri-biri --postRouteCi=24` | 3 |
| 2 | CIS+Highway→15ms | `--biri-biri --postRouteCi=12` | 2 |
| 3 | CIS only | `--biri-biri --postRouteCi=0` | 1 |
| 4 | Baseline | no --biri-biri, --postRouteCi=0 | 1 |

## Results (mean over 5 seeds)

| Config | Throughput (kbps) | PDR (%) | Avg Hops |
|--------|------------------:|--------:|---------:|
| CIS+Highway→30ms (cr=3) | 90.4 | 45.5 | 5.0 |
| CIS+Highway→15ms (cr=2) | 117.6 | 43.5 | 5.0 |
| CIS only (cr=1) | 11.9 | 98.4 | 5.0 |
| Baseline (cr=1) | 9.3 | 79.5 | 5.0 |

Video RTC target: 300 kbps.

## Analysis

- **Highway configs (1 & 2)** achieve 10-13x higher throughput than baseline by reducing path CI from 250ms to 30ms/15ms and allowing multiple credits in-flight. Aggressive pipelining causes relay congestion (PDR ~44%).
- **CIS-only and Baseline** with credits=1 are throughput-limited by the high global CI (250ms): max theoretical = 460*8/250 = 14.7 kbps. Near-perfect PDR but cannot sustain video-rate traffic.
- **Config 2 (15ms highway)** achieves highest raw throughput (117.6 kbps) with high variance — short-path seeds reach ~200+ kbps, long-path seeds collapse.
- None reach the 300 kbps target on a 50-node random mesh with 5-hop average paths. Bottleneck is relay contention: each relay shares 4 connection slots among path and non-path neighbors.

## Plot

![Throughput bar chart](claim_e_throughput_bp.png)
