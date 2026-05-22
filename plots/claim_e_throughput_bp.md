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
| Credits | 4 |
| Global CI | 200 units (250 ms) |
| PHY | 2M |
| Loss model | Disabled |
| Mobility | Disabled |
| SimTime | 30s (data window: 25s) |
| Seeds | 1-5 |

## Results

| Config | Throughput (kbps) | PDR (%) |
|--------|------------------:|--------:|
| Baseline (CI=250ms, no CIS) | 3.1 | 5.3 |
| CIS only (CI=250ms) | 15.4 | 26.6 |
| CIS + Highway (CI→30ms) | 102.9 | 30.0 |
| CIS + Highway (CI→15ms) | 174.8 | 28.0 |

Video RTC target: 300 kbps.

## Analysis

- **Baseline** fails almost completely (0% PDR on 4/5 seeds) because the 5-hop path with CI=250ms cannot drain relay buffers before retries expire due to scheduler contention from background connections.
- **CIS pipeline** enables consistent delivery (~27% PDR) by eliminating CE scheduling conflicts on the route path, yielding 15.4 kbps.
- **Highway CI→30ms** increases throughput 6.7x over CIS-only (102.9 kbps) by draining the path 8.3x faster, allowing the backpressure source to inject more frequently.
- **Highway CI→15ms** reaches 174.8 kbps (11.3x over CIS-only) — the highest throughput but with high variance (one seed gets 0% PDR due to topology).
- None reach the 300 kbps Video RTC target with credits=4 over 5 hops. Higher credits or fewer hops would be needed.

## Plot

![Throughput bar chart](claim_e_throughput_bp.png)
