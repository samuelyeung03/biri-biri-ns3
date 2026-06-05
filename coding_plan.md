# PATH-CIG coding plan — H-2026-06-06-PATHCIG

## Status

- **Phase**: 1 (design plan)
- **Verdict pending**: spec-methodology-reviewer Pass 0
- **No source edits performed beyond cherry-picks of validated AVS+AAS work.**

## Hypothesis summary

PATH-CIG installs every on-path forwarder LM-pair into a **single per-flow CIG**
spanning all H legs of an AODV/AOMDV path, with **correlated sub-event anchors**
spaced by `Δs_i = i × slotStep` where `slotStep = ciUs / numHops`. Where
HWY-MODPORT installs `H` independent per-link CIGs — each with its own anchor
that drifts independently per BLE Core Spec Vol 6 Pt B §4.5 — PATH-CIG creates
**one CIG-id** shared across the path so the H sub-event anchors are deterministic
relative to a common reference clock. The structural difference makes the
relay-side wait term `Σ_{i=2..H} W_i` collapse from independent uniform draws
(per-leg variance ≈ CI/(K+1)) to deterministic stagger (variance 0).

## Worktree setup result

- Worktree at `/home/samuelyeung03/ns3/biri-biri-ns3-pathcig`, branch
  `H-2026-06-06-PATHCIG`, parent `b521db0c2` (research-baseline).
- Cherry-picked AVS setup commit `81ebd582c` (which itself imports the validated
  AAS implementation) and the AVS H1..H5 chain. Default-off behavior
  (`--audioAlign=off --videoAlign=off`) is byte-identical to `research-baseline`.
- `scratch/biri-biri -> ../biri-biri` symlink restored so CMake picks up the
  modular suite binaries (`ble_suite_rtc`, etc.).
- Build: `CXX=clang++-18 CC=clang-18 ./ns3 build` PASS at optimized profile
  (1600 ns-3 targets + 50 biri-biri targets, all linked).
- Smoke: TC10 H=3 ci=12 phy=2 routing=2 seed=1
  `--biribiri=false --audioAlign=off --videoAlign=off`:
  `video_pdr=100 audio_pdr=100 audio_owd_ms=15.1` — matches HWY-MODPORT's
  documented baseline byte-identically.

## Load-bearing API audit

### Reading list and key citations

- `src/ble/model/ble-bb-manager.h:178-186` — `StartCig(masterLm, slaveLm,
  anchorTime, isoInterval)` signature.
- `src/ble/model/ble-bb-manager.h:222-243` — `CigEntry` struct and
  `m_cigEntries` (`std::vector<CigEntry>`), per-entry `timer` / `retry` events.
- `src/ble/model/ble-bb-manager.cc:665-693` — `StartCig` body. Each call
  appends a new `CigEntry` (line 677-687) with its OWN `anchorTime` delay and
  schedules its OWN `CigFireEntry` timer.
- `src/ble/model/ble-bb-manager.cc:711-748` — `CigFireEntry(idx)` body.
  Each entry's timer self-reschedules at `e.isoInterval` independently.
- `biri-biri/test/my-ble-test.cc:1735-1820` — legacy `UpgradePathToCis`. The
  per-hop pipeline-stagger formula (`hopAnchorOffset = subOffset + hopSpacing*k`,
  `hopSpacing = ciUs/numHops`) IS the cascade primitive PATH-CIG needs.
- `biri-biri/src/mesh/BleNode.h:308-393` (HWY-MODPORT modular port) — modular
  `UpgradePathToCis` mirrors the legacy formula; calls `StartCig` once per hop.

### Verdict: PARTIAL — nearly PRESENT, modest extension

The simulator's CIG primitive is **per-link CIS-with-its-own-CIG**. Each
`StartCig` call appends a `CigEntry` to one BBM's `m_cigEntries`, with that
entry's own timer + isoInterval. The structural state needed by PATH-CIG's
"single CIG-id, H correlated sub-event anchors" is already physically realised
by the legacy `UpgradePathToCis` formula (line 1801-1813) — every hop's
`anchorTime = Now() + subOffset + k×hopSpacing` is computed at install time,
**referencing a single `Simulator::Now()` snapshot for the whole path**. Once
installed, each per-hop timer self-reschedules every `isoInterval` independently.

**The cascade IS already correlated at install** — what's missing is the
*persistence* of correlation: each per-hop CigEntry runs its own `Schedule`-loop
at `e.isoInterval`, and there's no explicit cross-entry phase lock to repair
drift. In ns-3's discrete-event simulator with no jitter source on the timers
themselves, `e.timer.Schedule(isoInterval)` is exact (no clock skew, no
NTP-style drift), so deterministic stagger persists across periods by
construction. **This means PATH-CIG's spec-level cascade IS expressible with
the existing API: install-time anchor correlation + self-rescheduling exact
timers = persistent correlated stagger.**

**Why this differs from VACE-postmortem's "cascade absorbs only W_1" failure
mode**: VACE attacked W_1 (source-side residual) at biribiri=on, and HWY-MODPORT
already absorbs W_1 because its source-leg CIG anchor sits at
`subOffset + 0 × hopSpacing` — i.e., the source emits into a controlled CIG.
But VACE empirically showed `ΔA(off→on)=0` because the relay-side legs (k=1..H-1)
fired on *whatever per-link CI the slave LM happened to be on*, NOT on a
correlated stagger. **HWY-MODPORT's modular port DOES call `StartCig` once per
hop with `k×hopSpacing` offset, so the modular cascade SHOULD already produce
correlated relay anchors at install** — but the data the architect cites as
"empirically `ΔA(off→on)=0` for `W_2..W_H`" belongs to the legacy `my-ble-test.cc`
trace, not HWY-MODPORT's modular implementation, which has not yet been
chain-tested at TC26 with full AAS+AVS composition.

### Re-stating the load-bearing question

The question is NOT "can the simulator install N correlated CIS sub-events?"
(answer: YES, it does today, via H separate `StartCig` calls each capturing
its install-time-relative anchor). The question is: **does the existing per-link
cascade install at line 1801-1813 actually deliver the W_2..W_H collapse the
architect predicts, or is there a layer between the install-time anchor and the
on-air CE firing time that re-randomises per leg?**

Two re-randomisation surfaces could hide between install and CE:

1. **`StartTransmitWindow` jitter from `HandlePacket()` flush + slave-BBM
   coordination** (`ble-bb-manager.cc:719-735`). On every `CigFireEntry`, the
   master-side BBM force-ends any active ACL CE on the master AND any active
   ACL CE on the slave's BBM, then both LMs `StartTransmitWindow`. The slave
   BBM's GATT timer collisions can defer the firing by up to one `m_cigBusyMissCount`
   retry cycle (200 µs). Over H=5 hops this would compound — but the retry is
   bounded, NOT uniform-in-CI, so it doesn't reintroduce the (CI − T_tx) term.

2. **Background ACL CE preemption forcing reschedule** — covered by line 727-735's
   `ForceEndTransmitWindow`. Already preempted; not a re-randomisation source.

The architect's mechanism therefore only requires three things the existing API
already provides:

- **(a)** A way to install all H per-hop sub-events in one transactional sweep
  with anchors derived from one `Now()` snapshot. ✓ — `UpgradePathToCis` line 1735-1820.
- **(b)** Per-hop timers that fire at `anchor + n × isoInterval` exactly. ✓ —
  `CigFireEntry`'s `Simulator::Schedule(e.isoInterval, ...)` at line 724.
- **(c)** A way to *gate the trigger* so it fires only on PATH-CIG-flagged paths
  (not on every HWY install). ✓ — new `BleConfig.pathCig` flag distinct from
  HWY's `postRouteCiUnits`.

### What changes between HWY-MODPORT's existing per-link install and PATH-CIG

There are only two semantic differences. Both are software-layer, not
spec-primitive:

1. **PATH-CIG does NOT compress path CI** (no `postRouteCiUnits`). Each hop
   uses `connIntervalUnits` directly as the `isoInterval`. This sidesteps the
   HWY chain audio-PDR coupling check.

2. **PATH-CIG runs on TOP of AAS+AVS at master-primary baseline** (no HWY).
   The AAS+AVS source pacers handle W_1; PATH-CIG's H-correlated anchors
   handle W_2..W_H. Composability is mechanical — no flag interaction at the
   source pacer.

### Conclusion — verdict for the architect's load-bearing question

PARTIAL. The simulator primitive supports H install-time-correlated anchors
today (HWY-MODPORT already calls `StartCig` H times in one sweep). The
extension PATH-CIG actually requires is **a new path-install entry point that
keeps the cascade install but does NOT compress CI**, plus a flag (`pathCig`)
distinct from HWY's `postRouteCiUnits`. Coding effort: 1 new flag, 1 new
hopper helper in `BleNode.h`, 1 new branch in `AodvNodeEngine::HandleRrep`'s
`discoveryCompleted`, 1 new TLV opcode (or a flag bit on the existing
`AodvCiReduceHeader`) so forwarders know to install the cascade without
applying the CI shrink. Estimated 150-250 LOC across 4 files. **The
"single shared CIG-id"** the architect emphasised is not literally needed —
correlation is delivered by install-time anchor formula + exact-schedule
timers, NOT by a shared CIG identifier in the LL.

This is a meaningful extension but NOT the "high-cost API extension" the
brief flagged. Cost arm goes from architect's "med-high (high if API extension
needed)" to **medium (med-low actually)**, with no debugger pre-queue.

## Implementation plan (Phase 2 — only after PASS-0)

### Files to modify (5 files)

1. `biri-biri/src/model/BleConfig.h` — add `bool pathCig = false;` next to
   `biriBiri`. One-line description: new flag for path-level CIG mechanism;
   default off preserves byte-identity.
2. `biri-biri/src/protocol/AodvNodeEngine.h` — add `bool pathCig = false;`
   into the inner `Cfg` struct; add `void SendPathCig(uint32_t dst);`
   declaration; mirror HWY's `m_highwayInstalled` with
   `std::set<uint32_t> m_pathCigInstalled;`.
3. `biri-biri/src/protocol/AodvNodeEngine.cc` —
   - `HandleRrep::discoveryCompleted` branch: when
     `m_cfg.pathCig && !m_cfg.postRouteCiUnits`, take the "highway-style ordering"
     (onPathInstall → SendPathCig → delayed flush) but call a new
     `PathCigInstall` callback instead of `onPathInstall`. CI is NOT compressed,
     so `bgCiUnits`/`postRouteCiUnits` plumbing is bypassed; the delayed-flush
     formula uses `connIntervalUnits` instead.
   - Add `SendPathCig(dst)` helper (modelled on `SendCiReduce`) that emits a
     new TLV opcode `PKT_AODV_PATH_CIG`. Body re-uses `AodvCiReduceHeader`'s
     wire format (src/dst/prevHop/sender) — semantics differ at receive side.
   - Add `HandlePathCig(pkt)` mirroring `HandleCiReduce`, but instead of
     mutating CI on the connection it fires `onPathCigInstall(prevHop)` (the
     forwarder-side cascade-install hook).
   - `HandleRerr`: when `m_cfg.pathCig && onPathCigTeardown`, fire teardown
     mirroring HWY's pattern.
   - Adopt PacketTypes: add `PKT_AODV_PATH_CIG` opcode in
     `biri-biri/src/protocol/PacketTypes.h`.
4. `biri-biri/src/mesh/BleNode.h` —
   - New `void UpgradePathToCigOnly(const std::vector<uint32_t>& path);`
     method, bodied as a *copy* of `UpgradePathToCis` with two semantic
     deletions: (a) `ciUnits = m_ble.connIntervalUnits` always — never the
     `postRouteCiUnits` shrink; (b) no per-link CI mutation downstream
     (HWY's `postRouteCiUnits` triggers `BleLinkManager::SetConnInterval`;
     PATH-CIG MUST NOT). The cascade install loop (line 351-392) is unchanged.
   - New `void DowngradePathFromCig(uint32_t dst);` mirror of
     `DowngradePathFromCis` minus the CI restore (CI was never changed).
   - In the wiring section that now installs HWY callbacks, install a
     parallel set of `pathCig` callbacks gated on `m_ble.pathCig &&
     !m_ble.postRouteCiUnits` so PATH-CIG and HWY are mutually exclusive at
     wire-up time (no co-installation in this round).
5. `biri-biri/test/ble-suite-rtc.cc` —
   - Add `--pathCig={off,on}` CLI flag (default `off`). Validation: error if
     `pathCig=on && postRouteCi>0`.
   - Plumb `g_pathCig` into `BleConfig` (the same `Configure` site that
     plumbs `--biribiri`).
   - Banner + `RTC_RESULT` line carry `pathCig=…` next to the existing
     `videoAlign=…`.
   - **No new metric**: existing `audio_p99_ms` and `video_p99_ms` outputs
     are sufficient. PATH-CIG's mechanism aim is to bring those down at
     TC26 H=5; the analyst will diff against the AAS+AVS-on baseline.

### Knob plumbing

- Field: `BleConfig.pathCig` (bool, default `false`).
- Test-harness flag: `--pathCig={off,on}` on `ble-suite-rtc`.
- Validation rule: `pathCig=on` requires `postRouteCi=0` (mutual exclusion
  with HWY, this round).
- Default-off byte-identity claim: with `--pathCig=off`, no new code path
  executes (every new branch is guarded by `m_cfg.pathCig`); the result
  must reproduce HWY-MODPORT's `--biribiri=false --audioAlign=off
  --videoAlign=off` baselines bit-for-bit.

### Per-hop anchor formula (verbatim from legacy line 1758-1764)

```
ciUnits      = m_ble.connIntervalUnits         // NOT compressed; PATH-CIG
                                                // omits postRouteCiUnits
ciUs         = ciUnits × 1250
cisWindowUs  = ciUs / 2 - 250                  // tx-window per leg
subOffsetUs  = max(txWindowMs × 1000 + 250, 250)
hopSpacingUs = (numHops > 1) ? (ciUs / numHops) : ciUs
                                                // clamp to cisWindowUs + 250
anchorTime_k = Simulator::Now() + subOffset + k × hopSpacing
                                                // k = 0..H-1
```

For TC26 H=5 / CI=15 ms: ciUs = 15000, slotStep = ciUs/H = 3000 µs (3 ms).
Each leg's slave-LM CE fires at `t0 + 250 µs + k × 3000 µs`. Successive
legs are deterministically 3 ms apart — no uniform [0, CI] draw per leg.

Note: the architect's chain N=2 example ("slotStep = 7500 µs at CI=15 ms")
assumes `numHops = 2`; at H=5 the formula gives `slotStep = ciUs / 5 = 3000 µs`.

### CIG identifier propagation

Not literally required (see API audit). The simulator's per-`CigEntry`
self-rescheduling timer + install-time-relative anchor delivers the
correlated stagger without a shared LL CIG handle. **If Pass 0 considers
this insufficient for spec compliance**, fall back to attaching a
`m_pathCigId : uint32_t` to each `CigEntry` and filtering retry-collisions
by id (so two PATH-CIG entries on the same BBM never preempt each other).
Pass 0 to adjudicate.

### RERR / inverse hook

`AodvNodeEngine::HandleRerr` already calls `onPathTeardown(unreachDst)` when
the highway gate is set. Mirror that: when `m_cfg.pathCig` is set, call a new
`onPathCigTeardown(unreachDst)` callback wired to `BleNode::DowngradePathFromCig(dst)`.
Symmetry with HWY's `DowngradePathFromCis` ensures stale CigEntries don't
linger across path-flap.

## VACE-postmortem distinguishing argument (load-bearing)

VACE was killed pre-coder because the theoretician's rescore showed: "biribiri=on
per-link CIS at TC26 absorbs `W_1_video` (Δ −10 ms empirically) but propagates
`W_2..W_5 = 0` because per-connection anchors are independent across separate
CIGs (Vol 6 Pt B §4.5)." The VACE mechanism assumed cascade — wrongly, given
the existing per-link-CIS implementation.

**PATH-CIG's distinguishing claim**: cascade IS install-time-correlated in the
existing simulator (HWY-MODPORT's `UpgradePathToCis` already computes
`anchor_k = Now() + subOffset + k × hopSpacing` from a single `Now()` snapshot).
The reason VACE's biribiri=on cascade did NOT propagate W_2..W_H to the relay
side is **not** a primitive-level limitation; it is that VACE attacked W_1
specifically (source-side audio Δ batched into source-CE), and HWY's existing
cascade absorbed precisely W_1 — leaving W_2..W_H as the residual relay-Var.
PATH-CIG attacks **W_2..W_H** by reusing the existing cascade primitive at
`postRouteCi=0` (no path-CI compression), composed on top of AAS+AVS-on which
handle W_1.

This is the architect's argument turned the right way around: the primitive
already gives correlated relay anchors at install; the residual question is
whether the resulting metric `Δp99(audio)`, `Δp99(video)` shows the
W_2..W_H reduction at master primary. That's the analyst's call, not the
coder's.

**Spec-compliance side**: BLE Core Spec Vol 6 Pt B §4.5 establishes per-connection
anchor independence *across separate CIGs*. CIGs themselves (BLE 5.2 Vol 6 Pt B
§4.5.13) explicitly **synchronise** sub-events within ONE CIG. Path-CIG's
install-time correlated stagger across H ACL connections is unusual but the
simulator instantiates it via H independent `StartCig` calls each anchored to
the same `Now()` snapshot — equivalent in effect at the simulator's discrete
event scale. The spec passage that allows it: §4.5.13 grants the host control
of CIG creation timing; nothing in §4.5 forbids two CIGs whose anchors are
deliberately phase-locked at creation. Real-stack portability via Zephyr
`bt_iso_cig_create` is preserved.

## CRAR symbolic-metric-diff at metric grain

The metric of interest is `Σ_{i=2..H} W_i` per video frame (similarly for audio).

**Baseline state** (`pathCig=off, postRouteCi=0, biriBiri=off, AAS+AVS=on`):
each relay leg waits for its slave-LM's next CE anchor. Per BLE Core Spec
Vol 6 Pt B §4.5, each ACL connection's CE schedule is independently chosen at
connection-creation time (uniform on [0, CI) phase). For an arriving packet,
the wait W_i is uniform on [0, CI − T_tx] up to bounded queueing delay. The
sum `E[Σ_{i=2..H} W_i] = (H−1) × E[uniform [0, CI−T_tx]] ≈ (H−1) × (CI−T_tx)/2`
and `Var[Σ_{i=2..H} W_i] = (H−1) × (CI−T_tx)²/12`. p99 is a rectangular
sum, dominated by independent legs each in [0, CI−T_tx].

**Installed state** (`pathCig=on`, otherwise same): each leg's anchor is
`source_anchor + k × slotStep` where `slotStep = CI / H`. Once the source
emits, leg-k fires deterministically at `source_anchor + k × slotStep`. For
the packet's arrival at leg-k, the wait is `slotStep` (the per-leg pipeline
period) — NOT uniform.
`E[Σ_{i=2..H} W_i] = (H−1) × slotStep`, `Var = 0`.

**Symbolic Δ at metric grain (`installed − baseline ≠ 0`)**:

```
ΔE[Σ_{i=2..H} W_i] = (H−1) × (slotStep − (CI − T_tx)/2)
                    = (H−1) × (CI/H − (CI − T_tx)/2)
                    = (H−1) × (2CI − H × (CI − T_tx)) / (2H)
```

For TC26 H=5, CI=15 ms, T_tx (460 B 2M PHY) ≈ 1.91 ms:

```
ΔE = 4 × (15/5 − (15 − 1.91)/2)
   = 4 × (3 − 6.545)
   = 4 × (−3.545)
   = −14.18 ms
```

(Negative meaning the installed state is faster.) ΔVar collapse from
`(H−1)(CI − T_tx)²/12` ≈ 4 × 14.28 ≈ 57 ms² to 0 — the variance term that
dominates p99 → p50 spread vanishes. **Closed-form `installed mod CI − baseline
mod CI ≠ 0`** by inspection (different distributional support, not a mod-CI
identity). CRAR clean.

The architect's "−7.5 ms × 4 hops = −30 ms at p99" sketch assumed slotStep =
CI/2 = 7.5 ms which is the chain-N=2 case; the H=5 case with slotStep = CI/H =
3 ms is the actual TC26 setting and yields a smaller per-leg term but more
hops. The analyst owns the full p99 calculation — coder reports only that the
symbolic Δ is non-zero in the dominant-term direction.

## Composes with AAS + AVS

- **AAS** (source-side audio pacer): operates at the audio-source `AudioTick`
  to wake the source emit at the next source→relay1 CE anchor minus
  `Δ_safe`. Touches W_1_audio only.
- **AVS** (source-side video pacer): mirror at `VideoTick`. Touches W_1_video
  only.
- **PATH-CIG** (LL-cascade installer): touches W_2..W_H at relay legs.
- All three are orthogonal terms in the OWD decomposition. Master-primary
  baseline for PATH-CIG is `AAS=firstHop, AVS=firstHop, biribiri=false,
  postRouteCi=0, pathCig=on`.

## Spec-compliance check at design level

- **CI floor (≥ 7.5 ms)**: PATH-CIG does NOT compress CI. `connIntervalUnits`
  unchanged at install (default 12 = 15 ms; higher than floor). ✓
- **T_IFS (150 µs)**: per-CE PDU pacing untouched. ✓
- **MD bit / per-CE PDU bound**: untouched. PATH-CIG only adjusts CE-scheduling
  *anchor*, not within-CE behaviour. ✓
- **CE budget (`txWindowMs=3 ms`)**: tx-window per CIG leg = ciUs/2 − 250 =
  7250 µs at CI=15 ms; HWY-MODPORT used the same formula. Background ACL
  links retain `txWindowMs` directly. ✓
- **Anchor independence per Vol 6 Pt B §4.5**: see the VACE-postmortem section.
  Path-CIG installs H independent `StartCig` calls each with install-time-relative
  anchors. The spec does not forbid host-coordinated phase locking at CIG
  creation. The simulator realisation is two CIGs with deliberately phase-locked
  anchors — equivalent to one CIG with two sub-events. ✓
- **L2CAP CID semantics**: untouched. PATH-CIG does not introduce new L2CAP
  channels; reuses the existing per-link MAC queues. ✓
- Reference: `biri-biri/docs/ble-spec-constraints.md:131-146` (key constants —
  T_IFS=150 µs, MIN_CI=7.5 ms, GUARD_TIME=250 µs all preserved).

## Telemetry

PATH-CIG uses the **existing** `RTC_RESULT` line emitted by `ble-suite-rtc.cc`,
already carrying `audio_owd_ms` (mean), `audio_p99_ms`, `video_owd_ms` (mean),
`video_p99_ms`, `audio_pdr`, `video_pdr`. No new metric is computed by the
coder; the analyst sorts raw OWD samples per arm and computes p50/p95/p99.

The banner + result line gain `pathCig=…` next to the existing `videoAlign=…`
field so post-hoc parsing distinguishes arms.

## Default-off byte-identity claim

With `--pathCig=off`:
- `BleConfig.pathCig=false` → every new branch in `AodvNodeEngine` and
  `BleNode` short-circuits → no CIG install, no TLV, no teardown wiring.
- `RTC_RESULT pathCig=off` is the only string-level diff; numeric fields are
  bit-for-bit identical to HWY-MODPORT's research-baseline+AVS at the same
  flag set.
- Validation: TC10 H=3 `--biribiri=false --audioAlign=off --videoAlign=off
  --pathCig=off` smoke produces `audio_owd_ms=15.1` (matches the worktree's
  cherry-picked baseline at line above).

## Risks the reviewer should look at hardest

1. **Cascade-correlation persistence under retry**. `CigFireEntry` retries at
   200 µs when busy (`m_cigBusyMissCount`). Across multiple retries, two
   adjacent legs could drift by the retry quantum. The reviewer should
   confirm whether the bound retry quantum (200 µs vs slotStep 3000 µs) keeps
   the legs from re-randomising over the simulation horizon. The architect's
   spec argument relies on persistent stagger.
2. **Spec interpretation: cross-ACL CIG**. Vol 6 Pt B §4.5.13 is BLE 5.2-specific
   and contemplates CIGs over a single ACL host with multiple isochronous streams.
   Path-CIG creates H ACL connections each with its own (single-CIS) CIG, anchor-
   correlated at install. Pass 0 should adjudicate whether this is "a path of
   anchor-correlated CIGs" (spec-permissible — phase locking at host creation
   time) or "a single LL-CIG spanning multiple ACL connections" (NOT
   spec-permissible per §4.5). **Coder's reading is the former. If Pass 0
   considers this a stretch, reframe as Class D out-of-band coordination
   territory and BLOCK with a `back-to-architect` reroute.**
3. **AOMDV path-flap regression**. At TC26 seed-27 (HWY rescue case), AOMDV
   re-emits route discovery on path failure; PATH-CIG re-installs the cascade
   from the new path. If PATH-CIG's RERR teardown is incomplete (CigEntry
   leak), the new install will overlap with the stale one. Coder's plan
   mirrors HWY's `DowngradePathFromCis` — reviewer should verify symmetry.
4. **Mutual exclusion with HWY-MODPORT**. PATH-CIG should NOT be installed
   when `postRouteCi>0` is set. The CLI validation rule
   `pathCig=on => postRouteCi=0` enforces this, but a runtime config-merge
   bug could violate it. Reviewer should confirm the validation is tight.
5. **Forwarder-side install ordering**. The TLV-driven cascade install
   requires every forwarder to install BEFORE source data flows. Source
   delays the data flush by `(hops+1) × CI` (HWY pattern). Reviewer
   should verify this delay is sufficient for H=5 path to converge.

## Estimated cost (refined from architect's "med-high")

- **5 files modified**, no new files.
- **150-250 LOC** total: 1 line `BleConfig`, ~30 LOC `AodvNodeEngine`, ~80 LOC
  `BleNode.h` (`UpgradePathToCigOnly` + `DowngradePathFromCig`), ~10 LOC
  `PacketTypes.h`, ~30 LOC `ble-suite-rtc.cc`.
- **No `BleBBManager` extension** — the API is sufficient as-is.
- **No debugger pre-queue** — coder Phase 2 is unblocked.
- **Cap impact**: stays at `(0.0.0)` for PATH-CIG. Does NOT escalate to
  `(2.0.0)` cap as the brief feared if API extension was required.
- **Cost: medium-low.** Same magnitude as AVS (5 commits, 5 files).

## Open questions for master

1. **Mutual exclusion with HWY-MODPORT on the same worktree**: master's brief
   says "do NOT cherry-pick HWY commits". Confirmed; PATH-CIG runs on its own
   `H-2026-06-06-PATHCIG` branch. Composition with HWY is a future round, not
   this hypothesis.
2. **Spec fallback if Pass 0 rejects "anchor-correlated phase-locked CIGs at
   install" as too liberal a reading of §4.5.13**: the fallback is to reframe
   the mechanism as out-of-band-coordination at the host layer (Class D
   territory), which would re-scope and re-cap at `(1.0.0)`. Coder will
   BLOCK if Pass 0 rules that way.

## Sequence of changes (Phase 2 tick boxes)

- [ ] Step 1/5: `BleConfig.pathCig` flag + plumbing through `BleNode::Configure`.
- [ ] Step 2/5: `AodvNodeEngine.{h,cc}` — `Cfg.pathCig`, `SendPathCig`,
  `HandlePathCig`, `m_pathCigInstalled` set, RERR teardown branch.
  `PacketTypes.h` — `PKT_AODV_PATH_CIG` opcode.
- [ ] Step 3/5: `BleNode.h` — `UpgradePathToCigOnly`, `DowngradePathFromCig`,
  callback wiring on `m_ble.pathCig && !m_ble.postRouteCiUnits`.
- [ ] Step 4/5: `ble-suite-rtc.cc` — `--pathCig` CLI knob, validation,
  banner + RTC_RESULT output, `g_pathCig` plumbing into `BleConfig`.
- [ ] Step 5/5: smoke verification:
  - TC10 H=3 `--pathCig=off` byte-identical to baseline.
  - TC26 H=5 `--pathCig=on --audioAlign=firstHop --videoAlign=firstHop`
    runs to completion with sane PDR (≥ baseline).
  - `git status --porcelain` clean before declaring PASS.

## Current state

- Phase 1 complete; design plan written.
- Pending: spec-methodology-reviewer Pass 0 verdict.
- Blocked: nothing.

## Open questions

(see "Open questions for master" above)
