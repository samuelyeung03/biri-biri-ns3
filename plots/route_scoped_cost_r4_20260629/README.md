# R4 Route-Scoped Cost Experiment

Goal: test whether Biri-Biri localizes the high-duty cost of an active RTC route. The experiment should support R4 only if route-scoped mode keeps high-duty links and nodes close to the active route while still delivering the active flow and not dropping sparse off-path background traffic.

Design: 50-node random BLE mesh, AODV, 2M PHY, no PHY loss, 200 B active payload, 20 B background payload every 1000 ms, background CI=250.0 ms, path/global high-duty CI=25.0 ms, txWindow=3.0 ms, simTime=60 s, active window=55 s, RngRun=1,2,3,4,5.

The background pair is selected after the active route forms by finding a farthest connected pair in the off-active-path subgraph. Route-scoped highway setup is restricted to the active media flow; the background flow does not trigger a Biri-Biri upgrade.

| Policy | Active kbps | Active PDR min | Active p99 OWD | Bg PDR min | Bg p99 OWD | Retuned links | High-duty nodes | Off-path high-duty nodes | Path/off-path event ratio | Route hops |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| No retuning | 5.2 +/- 2.9 | 0.0% | 23133.9 ms | 88.9% | 3062.7 ms | 0.000 | 0.000 | 0.0 | 4.8x | 5.4 (4..7) |
| Global low-CI | 392.5 +/- 187.5 | 13.1% | 1805.2 ms | 0.0% | 11013.5 ms | 1.000 | 0.996 | 43.6 | 21.5x | 5.2 (4..6) |
| Biri-Biri route-scoped | 497.8 +/- 15.3 | 100.0% | 164.4 ms | 98.1% | 4456.7 ms | 0.038 | 0.128 | 0.0 | 141.3x | 5.4 (4..7) |
| Route-scoped, no background | 499.5 +/- 15.7 | 100.0% | 136.4 ms | n/a | n/a | 0.038 | 0.128 | 0.0 | 180.8x | 5.4 (4..7) |

Interpretation:
- Route-scoped mode uses 0.038 of links and 0.128 of nodes as high duty, versus 1.000 and 0.996 for global low-CI (26.5x fewer high-duty links, 7.8x fewer high-duty nodes).
- Route-scoped mode leaves 0.0 off-path high-duty nodes on average; global low-CI makes every off-path node high duty (43.6).
- The no-retuning baseline keeps cost near zero but only reaches 41.0% active PDR and 5.2 kbps, so it does not satisfy the active RTC service requirement.
- Route-scoped mode delivers 497.8 kbps with 100.0% minimum active PDR while background PDR remains 98.1%.

Files:
- `route_scoped_cost.csv`: per-seed parsed results.
- `route_scoped_cost_summary.csv`: aggregate results.
- `seed_*_*.log`: raw simulator logs for audit.
