# R4 Route-Scoped Cost Experiment

Goal: test whether Biri-Biri localizes the high-duty cost of an active RTC route. The experiment should support R4 only if route-scoped mode keeps high-duty links and nodes close to the active route while still delivering the active flow and not dropping sparse off-path background traffic.

Design: 50-node random BLE mesh, AODV, 2M PHY, no PHY loss, 200 B active payload, 20 B background payload every 1000 ms, background CI=250.0 ms, path/global high-duty CI=25.0 ms, txWindow=3.0 ms, simTime=20 s, active window=15 s, RngRun=1.

The background pair is selected after the active route forms by finding a farthest connected pair in the off-active-path subgraph. Route-scoped highway setup is restricted to the active media flow; the background flow does not trigger a Biri-Biri upgrade.

| Policy | Active kbps | Active PDR min | Active p99 OWD | Bg PDR min | Bg p99 OWD | Retuned links | High-duty nodes | Off-path high-duty nodes | Path/off-path event ratio | Route hops |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| No retuning | 6.6 +/- 0.0 | 56.4% | 8428.2 ms | 100.0% | 1926.6 ms | 0.000 | 0.000 | 0.0 | 2.6x | 6.0 (6..6) |
| Global low-CI | 401.8 +/- 0.0 | 100.0% | 278.4 ms | 100.0% | 614.1 ms | 1.000 | 1.000 | 43.0 | 16.8x | 6.0 (6..6) |
| Biri-Biri route-scoped | 464.5 +/- 0.0 | 100.0% | 178.3 ms | 100.0% | 3356.6 ms | 0.042 | 0.140 | 0.0 | 82.5x | 6.0 (6..6) |
| Route-scoped, no background | 467.5 +/- 0.0 | 100.0% | 132.8 ms | n/a | n/a | 0.042 | 0.140 | 0.0 | 106.8x | 6.0 (6..6) |

Interpretation:
- Route-scoped mode uses 0.042 of links and 0.140 of nodes as high duty, versus 1.000 and 1.000 for global low-CI (23.8x fewer high-duty links, 7.1x fewer high-duty nodes).
- Route-scoped mode leaves 0.0 off-path high-duty nodes on average; global low-CI makes every off-path node high duty (43.0).
- The no-retuning baseline keeps cost near zero but only reaches 56.4% active PDR and 6.6 kbps, so it does not satisfy the active RTC service requirement.
- Route-scoped mode delivers 464.5 kbps with 100.0% minimum active PDR while background PDR remains 100.0%.

Files:
- `route_scoped_cost.csv`: per-seed parsed results.
- `route_scoped_cost_summary.csv`: aggregate results.
- `seed_*_*.log`: raw simulator logs for audit.
