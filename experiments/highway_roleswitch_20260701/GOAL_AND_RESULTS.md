# Highway Role-Switch Experiment

Date: 2026-07-01

## Goal

Evaluate whether BiriBiri can recover random-mesh highway performance by switching the selected path links into a forwarding-friendly BLE role flow while the highway is formed.  The experiment isolates the mechanism value of role-correct path formation: every selected hop should become upstream MASTER to downstream SLAVE before the CIG schedule starts.

This is an idealized simulator knob, not a claim that commodity BLE controllers can perform an in-place LL role switch on an existing connection.  It answers: if the controller or formation procedure could re-orient the highway links at admission time, would the long delay tail from backward-role hops disappear?

## Implementation

Added `--roleSwitchHighway=true`.

When `UpgradePathToCis()` forms a BiriBiri highway, each selected hop is checked.  If the route direction is currently SLAVE-to-MASTER, the simulator flips the two local `BleLinkManager` expected roles so the upstream endpoint becomes MASTER and the downstream endpoint becomes SLAVE, resets that hop's ARQ state, and then starts the CIG using the new roles.

The run logs each flip as `ROLE-SWITCH-HIGHWAY ...`, and `RTC_RESULT` now reports:

- `highway_role_switch_hops`
- `highway_role_switch_skips`

## Setup

Command template:

```bash
./build/scratch/ns3-dev-ble-suite-rtc-optimized \
  --tc=25 --routing=2 --noise=false --biribiri=true \
  --videoTrace=scratch/traces/rpi5_300k_ipratio08.trace \
  --sourceDrainShape=true --sourceDrainWatermark=10 \
  --RngSeed=1 --RngRun=<seed> [variant flags]
```

Seeds: `3, 4, 7, 9, 10`.

Variants:

- `baseline`: random TC25 mesh roles.
- `roleswitch`: baseline plus `--roleSwitchHighway=true`.
- `roleaware`: baseline plus existing `--roleAwareRouting=true`.
- `roleorient`: mesh links oriented by distance-to-source with `--roleOrientRandomLinks=true`.

Raw logs and parsed CSV are in this directory:

- `summary.csv`
- `baseline_seed*.log`
- `roleswitch_seed*.log`
- `roleaware_seed*.log`
- `roleorient_seed*.log`

## Aggregate Results

Mean over 5 seeds:

| Variant | Frame p50 ms | Frame p99 ms | Transport p99 ms | Frame delivery | Goodput kbps |
|---|---:|---:|---:|---:|---:|
| baseline | 4589.5 | 8975.5 | 8923.2 | 82.7% | 254.3 |
| roleswitch | 57.8 | 259.2 | 250.3 | 98.2% | 301.8 |
| roleaware | 4589.5 | 8975.5 | 8923.2 | 82.7% | 254.3 |
| roleorient | 1798.2 | 2531.6 | 2524.0 | 87.9% | 254.3 |

## Key Observations

Role switching at highway formation removes the pathological random-mesh tail in these seeds.  In seed 7, the baseline route `0 7 12 10 3 17 19` contains two backward hops.  Baseline frame p99 is `11030.250 ms`; switching those two hops lowers frame p99 to `273.754 ms` while preserving the same 6-hop path.

The switch is a no-op when the path is already role-correct.  Seed 3 uses path `0 2 19`, performs zero switches, and baseline and roleswitch results are identical.

The existing `roleAwareRouting` flag did not change these TC25 routes or results, so it is not a useful comparator for planned role flow in this setup.

The distance-to-source `roleOrientRandomLinks` proxy helps in some seeds but fails in non-monotonic paths.  Seeds 9 and 10 still have multi-second tails even though link orientation is source-biased, because source-distance orientation does not guarantee every selected AODV hop is MASTER-to-SLAVE in route order.

## Direct Highway Comparison

This table compares only the highway without role switching against the same highway with `--roleSwitchHighway=true`.

| Seed | Hops | Path | Switched hops | Highway frame p99 ms | Role-switch frame p99 ms | Delivery before -> after | Goodput before -> after |
|---:|---:|---|---:|---:|---:|---:|---:|
| 3 | 2 | `0 2 19` | 0 | 208.272 | 208.272 | 100.0% -> 100.0% | 306.1 -> 306.1 kbps |
| 4 | 5 | `0 4 9 16 13 19` | 1 | 11492.308 | 270.004 | 77.5% -> 97.9% | 237.7 -> 301.8 kbps |
| 7 | 6 | `0 7 12 10 3 17 19` | 2 | 11030.250 | 273.754 | 78.7% -> 97.9% | 242.6 -> 300.0 kbps |
| 9 | 5 | `0 2 12 10 1 19` | 2 | 11101.500 | 270.004 | 78.7% -> 97.5% | 242.6 -> 299.0 kbps |
| 10 | 6 | `0 9 18 6 3 15 19` | 2 | 11045.250 | 273.754 | 78.7% -> 97.9% | 242.6 -> 302.2 kbps |

For the four affected seeds (`4, 7, 9, 10`), role switching improves mean frame p99 from `11167.327 ms` to `271.879 ms`, transport p99 from `11102.454 ms` to `261.306 ms`, frame delivery from `78.4%` to `97.8%`, and goodput from `241.4 kbps` to `300.8 kbps`.

## Conclusion

Yes, the simulator can try role switching while the highway is forming, and the result is strong: the non-linear/multi-second latency tail is primarily caused by backward-role hops on the selected highway, not by hop count alone.  A role-correct highway keeps the p99 near a few hundred milliseconds for the 300 kbps trace even on 5-6 hop TC25 random routes.

For the paper/design, the honest framing is: BiriBiri needs role-correct highway admission.  This can be achieved by planning the route/link formation roles ahead of time, by reconnecting/reforming selected links, or by a controller with role-switch support.  The current `--roleSwitchHighway` result should be treated as an upper-bound/what-if experiment unless we implement a standards-realistic link reformation procedure.
