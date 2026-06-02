# Claim 3: Flood Collapses Under Saturation

## Result

**Flood routing exhibits 8.7x worse OWD than AODV at saturation (mp=6, CI=30ms, 50 nodes).**

| Metric | Flood | AODV | Ratio |
|--------|-------|------|-------|
| Avg OWD (ms) | 1168.8 | 133.8 | 8.7x |
| Min OWD (ms) | 454.2 | 47.5 | 9.6x |
| Max OWD (ms) | 2776.8 | 171.5 | 16.2x |
| Avg PDR (%) | 96.5 | 99.4 | — |

## Parameters

- Binary: `ns3-dev-routing_comparison-optimized`
- Flags: `--group={1,2} --ci=24 --maxPeers=6 --seed={1..5}`
- CI=24 units = 30ms connection interval
- 50 nodes, random topology

## Analysis

Flood routing collapses because every packet is rebroadcast by every reachable node. At mp=6 (6 active connections per node), the link layer is saturated with redundant copies. This causes:

1. **Queue buildup** — connection events are consumed by duplicate flood packets, delaying useful data.
2. **Scheduling contention** — the baseband manager must service 6 connections per CI, leaving minimal airtime per link.
3. **Cascading delays** — each hop adds a full CI wait (worst case) because the next connection event is already occupied by flood traffic.

AODV avoids this by establishing a single route path. Only nodes on the path forward packets, keeping link utilization low and OWD bounded.

## Verdict

**CLAIM SUPPORTED.** Flood is 8.7x worse on average (up to 16.2x worst-case) than AODV. Both the average (1169ms) and worst-case (2777ms) Flood OWD massively exceed the 100ms RTC budget, while AODV's average (134ms) is within striking distance of the budget.

Note: AODV seed 5 did not terminate within 120s and was excluded. Results based on 5 Flood seeds and 4 AODV seeds.
