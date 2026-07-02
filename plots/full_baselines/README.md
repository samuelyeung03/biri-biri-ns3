# Full fair-baseline head-to-head

biri-biri vs faithful **Bluetooth Mesh** (managed flooding + Lower-Transport SAR), **Mind-the-Gap** (randomized CI over a static shortest-path tree) and **IPv6-over-BLE** (static CI over a static tree), in one shared ns-3 driver.


Seeds: [1, 2] | Channels: ['ideal'] | simTime: 30.0s | 50 nodes, 100x100 m, linkRange 50 m, 200 B media (39 B calibration).


## Fairness controls
- **Symmetric channel**: all systems transmit through the same PHY + shared `CoChanRejection` capture model; channel realism (ideal vs. error model) is the `channel` column. Mesh collisions are modelled by the real PHY, not a bespoke rule.
- **Symmetric supervision timeout**: `--linkTimeout` applies to every system; `linkDrops` is reported per system (mesh has no ACL links -> 0).
- **Faithful baselines**: MtG/IPv6 use `RoutingMode::STATIC` (precomputed shortest path, no RREQ) matching MtG's static connection tree; Mesh floods on the advertising bearer with SAR (200 B -> 17x12 B segments) and a SIG-realistic 5% relay fraction (all-relay reported as a labelled stress point).


## Head-to-head under media load (200 B)

| Channel | System | Throughput (kbps) | PDR % (min) | p99 OWD (ms) | %<=150ms | RTC-ok seeds | Link-drops | Hops |
|---|---|---|---|---|---|---|---|---|
| ideal | Biri-Biri scheduled highway (25 ms path CI) | 491.0 +/- 0.1 | 95.9 (95.8) | 3467.2 +/- 79.7 | 1.6 | 0/2 | 82.0 | 4.5 |
| ideal | IPv6-over-BLE static CI 100 ms (static tree) | 8.7 +/- 17.1 | 9.1 (0.0) | 18593.8 +/- 0.0 | 0.0 | 0/2 | 20.5 | 3.0 |
| ideal | IPv6-over-BLE static CI 50 ms (static tree) | 17.5 +/- 34.4 | 18.2 (0.0) | 18196.8 +/- 0.0 | 0.0 | 0/2 | 357.5 | 3.0 |
| ideal | IPv6-over-BLE static CI 75 ms (static tree) | 43.7 +/- 40.0 | 68.2 (36.4) | 9218.2 +/- 17649.8 | 16.6 | 0/2 | 16.5 | 3.0 |
| ideal | Bluetooth Mesh flood, all-relay (stress), SAR | 0.4 +/- 0.2 | 2.2 (1.6) | 359.1 +/- 4.1 | 0.0 | 0/2 | 0.0 | 5.0 |
| ideal | Bluetooth Mesh flood, 5% relays, SAR | 0.0 +/- 0.0 | 0.0 (0.0) | nan +/- nan | 0.0 | 0/2 | 0.0 | nan |
| ideal | Mind-the-Gap randomized CI 50-100 ms (static tree) | 21.4 +/- 18.2 | 36.2 (23.8) | 18293.9 +/- 6150.3 | 0.0 | 0/2 | 0.5 | 3.0 |
| ideal | Mind-the-Gap randomized CI 65-85 ms (static tree) | 0.1 +/- 0.0 | 100.0 (100.0) | 418.8 +/- 215.6 | 0.0 | 0/2 | 0.5 | 3.0 |

## Caveats
- The PHY error model is uncalibrated; the `lossy` channel is a sensitivity axis, not a calibrated RF result. Treat ideal-channel numbers as scheduler/queueing upper bounds.
- Mesh security (NetKey/AppKey), friendship/LPN and GATT-proxy bearer are out of scope; this is a managed-flooding performance model.
- MtG/IPv6 use AODV-family STATIC routing over the shared random topology, not RPL over their line/tree testbed; the calibration rows probe the native low-rate regime for a trend comparison.
- Validation defaults are small; rerun with `--seeds 1-10 --channels ideal,lossy --sim-time 60` for the submission artifact.

