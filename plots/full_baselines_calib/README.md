# Full fair-baseline head-to-head

biri-biri vs faithful **Bluetooth Mesh** (managed flooding + Lower-Transport SAR), **Mind-the-Gap** (randomized CI over a static shortest-path tree) and **IPv6-over-BLE** (static CI over a static tree), in one shared ns-3 driver.


Seeds: [1] | Channels: ['ideal'] | simTime: 40.0s | 50 nodes, 100x100 m, linkRange 50 m, 200 B media (39 B calibration).


## Fairness controls
- **Symmetric channel**: all systems transmit through the same PHY + shared `CoChanRejection` capture model; channel realism (ideal vs. error model) is the `channel` column. Mesh collisions are modelled by the real PHY, not a bespoke rule.
- **Symmetric supervision timeout**: `--linkTimeout` applies to every system; `linkDrops` is reported per system (mesh has no ACL links -> 0).
- **Faithful baselines**: MtG/IPv6 use `RoutingMode::STATIC` (precomputed shortest path, no RREQ) matching MtG's static connection tree; Mesh floods on the advertising bearer with SAR (200 B -> 17x12 B segments) and a SIG-realistic 5% relay fraction (all-relay reported as a labelled stress point).


## Head-to-head under media load (200 B)

| Channel | System | Throughput (kbps) | PDR % (min) | p99 OWD (ms) | %<=150ms | RTC-ok seeds | Link-drops | Hops |
|---|---|---|---|---|---|---|---|---|

## Native operating-point calibration (39 B, ~1 pkt/s)

| Channel | System | Throughput (kbps) | PDR % | p99 OWD (ms) | Hops |
|---|---|---|---|---|---|
| ideal | Calib: IPv6-over-BLE 75 ms, 39 B, 1 pkt/s | 0.31 | 100.0 | 201.7 | 3.0 |
| ideal | Calib: Mesh flood 5% relays, 39 B, 1 pkt/s, SAR | 0.00 | 0.0 | nan | nan |
| ideal | Calib: MtG 65-85 ms, 39 B, 1 pkt/s | 0.31 | 100.0 | 584.2 | 3.0 |

## Caveats
- The PHY error model is uncalibrated; the `lossy` channel is a sensitivity axis, not a calibrated RF result. Treat ideal-channel numbers as scheduler/queueing upper bounds.
- Mesh security (NetKey/AppKey), friendship/LPN and GATT-proxy bearer are out of scope; this is a managed-flooding performance model.
- MtG/IPv6 use AODV-family STATIC routing over the shared random topology, not RPL over their line/tree testbed; the calibration rows probe the native low-rate regime for a trend comparison.
- Validation defaults are small; rerun with `--seeds 1-10 --channels ideal,lossy --sim-time 60` for the submission artifact.

