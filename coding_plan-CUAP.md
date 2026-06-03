# Coding plan — H-2026-06-04-CUAP (Connection-Update Anchor Pipelining)

Worktree: `/home/samuelyeung03/ns3/biri-biri-ns3-cuap`
Branch: `H-2026-06-04-CUAP`
Parent commit: `b521db0c2` (research-baseline) + `3f0fbf40b` (AAS import setup commit)
Phase: 1 (design plan only — NO source edits this turn)
Author: coder iter-0

> Skeleton (when archiving): replace this file with sections "Current state",
> "Sequence of changes", "Open questions" only.

---

## A. LL-coverage spike — verdict: GREEN

The simulator already implements the LL_CONNECTION_UPDATE_IND primitive that
architect O's brief depends on. The spike consisted of reading the BLE module
+ biri-biri mesh layer; no source edits were made.

### Concrete file:line citations

| Concern | File:line | Status |
|---|---|---|
| LL primitive declaration | `src/ble/model/ble-link-manager.h:162-165` | EXISTS — `SetPendingUpdate(uint16_t instant, Time ci, Time offset)` documented as "applied atomically when m_connEventCounter reaches m_pendingInstant, mirroring the BLE LL_CONNECTION_UPDATE_IND Instant field". |
| LL primitive body | `src/ble/model/ble-link-manager.cc:849-855` | EXISTS — stores `m_pendingInstant / m_pendingConnInterval / m_pendingTxWindowOffset`. |
| Atomic-apply on instant | `src/ble/model/ble-link-manager.cc:775-782` | EXISTS — `PrepareNextTransmitWindow` checks counter ≥ instant, then writes `m_connInterval`, `m_transmitWindowOffset`, clears instant, sets `m_firstTransmitWindowDone = false` so next CE uses offset-based timing. |
| connEventCounter tick | `src/ble/model/ble-link-manager.cc:1160` | EXISTS — incremented every CE in `StartTransmitWindow`. |
| Window-Offset wiring | `src/ble/model/ble-link-manager.cc:712-728` | EXISTS — `GetNextTransmitWindowTime` returns `1250 µs + offset` on first window after a reset. |
| Multi-LM staggered SetPendingUpdate | `src/ble/model/ble-bb-manager.cc:425-446` (`CoordinateConnIntervalUpdate`) | EXISTS — used by `UpdateConnInterval` to stagger non-trigger master LMs at `i * stepUs`. Direct precedent for CUAP's offset stride. |
| Single-link slot-search variant | `src/ble/model/ble-bb-manager.cc:449-498` (`UpdateSingleLinkCI`) | EXISTS — finds first free gap and calls `targetLm->SetPendingUpdate(instant, newCi, offset)`. |
| Path-traversal precedent at biri-biri layer | `biri-biri/src/mesh/BleNode.h:150-195` (`UpdatePathCI`) | EXISTS — iterates `path`, looks up each on-path node via `BleNode::GetInstance(nodeId)`, calls `node->m_connManager.GetClient().UpdateLinkCI(peer, ci, offset, txWin)` on each. CUAP needs the same iteration shape but only sets Window Offset (CI unchanged). |
| route-found seam at source | `biri-biri/src/protocol/AodvNodeEngine.cc:440-449` | EXISTS — when discovery completes at the source, fires `onRouteFound(dst, BuildPath(dst))`. The biri-biri callback at `BleNode.h:393-396` forwards via `RoutingManager::NotifyRouteFound`. |
| Source CUAP entry-point | `RoutingCallbacks::onRouteFound` at `biri-biri/src/mesh/RoutingManager.h:22-23` | EXISTS — already lambda-injected in CreateRoutingEngine. We add a CUAP-specific listener layer above the existing `NotifyRouteFound` flow. |

### Sim vs. spec gap (pre-existing, not introduced by CUAP)

The BLE Core Spec mandates `Instant ≥ counter + 6` (§5.1.1). The simulator
uses `counter + 2` (`ble-link-manager.cc:824, 844`). Comment at line 822
explicitly notes "both master and slave will apply at the same connEventCounter,
mirroring LL_CONNECTION_UPDATE_IND behaviour" — i.e., the simulator drops the
6-CE buffer because it has no air-loss between the indicator transmission and
the instant. CUAP inherits this pre-existing relaxation; it does NOT introduce
a new spec gap. Pass 0 may want to flag-but-accept this on the same grounds
that all other call sites already use it.

### Granularity check

BLE Window Offset granularity is 1.25 ms (`ble-spec-constraints.md:70`). At
TC26 chain N=2 / CI=15 ms, S = CI/N = 7500 µs = 6 × 1250 µs — exact alignment,
no rounding error. The simulator stores offsets as `Time` in microseconds
without enforcing 1.25 ms quantisation, but our chosen S is already 1.25-ms-
aligned, so this is a non-issue for CUAP at master primary.

### Verdict

GREEN — proceed with CUAP design. No simulator surgery; no new LL primitive
needed. The implementation surface lives entirely at the biri-biri mesh layer
(`BleNode.h` + `GattClientManager.h`) plus a CLI knob in `ble-suite-rtc.cc`.

---

## B. Mechanism summary (in coder's words)

After AODV/AOMDV route discovery commits a forward path src=p[0], r=p[1..H-1],
dst=p[H], CUAP arranges every interior forward-LM anchor so that the path is
deterministically pipelined at +S per hop relative to the source's source-LM
anchor:

```
target_anchor(i) = T0 + i × S    (mod CI),   for i = 1..H-1
```

where T0 is the source LM's next-CE absolute time at the route-commit moment,
and S = CI / N (chain bipartite slotStep, N = max_LMs_per_node = 2 at TC26
chain). The source LM (i = 0) is unchanged; W_1 is untouched (architect O
brief lines 53-55).

The mechanism fires once per route-commit at the source node, walking the
path and invoking SetPendingUpdate on both ends of each path link
(`p[i] ↔ p[i+1]` for i = 1..H-1). Both master-role and slave-role LMs receive
the same `(instant=counter+2, ci=existing, offset=desired)` so they apply
atomically at the same simulator time. Re-fires only on route flap.

---

## C. Composability with AAS

AAS (validated, default-on at TC26) shifts the **source-side audio emission
time** to land just before the source's LM-toward-relay-1 next CE. CUAP shifts
**relay forward-LM anchor positions** for hops 1..H-1. They are orthogonal:

- AAS reads `BleNode::GetNextOutboundCeAnchor(firstHop)`, which calls
  `BleLinkManager::GetNextCeAnchor()`. This accessor reads
  `m_nextWindow.IsPending() + GetDelayLeft(m_nextWindow)` — the post-update
  scheduled fire time, so AAS at run-time naturally observes the CUAP-pinned
  source-LM anchor (which is unchanged in CUAP) and the unmoved firstHop CE.
  AAS continues to align audio emission to the source-LM anchor as before.

- CUAP does not touch the source LM (i = 0), so AAS's W_1-collapse semantics
  are preserved byte-for-byte with `--connUpdateAnchorPipeline=on`.

- CUAP attacks W_2..W_H (downstream relay-LM phase variance); AAS attacks the
  source-emission phase. They compose orthogonally — predicted joint effect
  is additive on the dominant 4×(CI−T_tx) term + the W_1 source-emission term
  AAS already collapses.

The composability gate (TC26 with both flags on) reproduces this orthogonality.

---

## D. CLI knob design

Add `--connUpdateAnchorPipeline={off,on}` (with shorter alias `--cuap` if a
shorter flag is preferred — TBD by Pass-0). Default: `off`.

- `off` (default) → no SetPendingUpdate calls fired from the route-commit
  hook. Tree behaves byte-identically to AAS-baseline when run with
  `--audioAlign={off,firstHop}`. Default-off byte-identity gate.
- `on` → on every `RoutingManager::NotifyRouteFound`, walk the path and
  install the pipelined anchors via the new `InstallCuapAnchors(path)`
  helper (described below).

Plumbed via `BleConfig` (existing struct, see CLAUDE.md §"No global state"):
add `bool connUpdateAnchorPipeline = false;` field next to existing knobs
(`priorityAudio`, `audioAlign` style — note that `g_audioAlign` lives on the
test side as a static; `priorityAudio` lives in `BleConfig`. CUAP follows the
`BleConfig` pattern for consistency with the AFCD precedent.)

`ble-suite-rtc.cc` exposes the CLI flag via `cmd.AddValue(...)` after the
existing `--audioAlign` line, and writes it into `s_ble.connUpdateAnchorPipeline`
post-`cmd.Parse`.

---

## E. Implementation surface — anticipated hunks

This is the Phase-2 plan only. NO edits this turn. Hunks are numbered for
per-commit Phase-2 commits (one commit per hunk per the coder.md rule).

### H1 — `biri-biri/src/model/BleConfig.h` (~3 lines)
Add `bool connUpdateAnchorPipeline = false;` field.

### H2 — `biri-biri/src/mesh/GattClientManager.h` (~25 lines)
Add new method `void InstallCuapAnchorForLink(uint32_t peerId, uint32_t offsetUs)`
that:
1. Resolves self-side master LM via the existing `m_peerAddrMap` + BBM lookup.
2. Calls `lm->SetPendingUpdate(counter+2, lm->GetConnInterval(), MicroSeconds(offsetUs))`
   — keeps CI unchanged, only moves anchor.
3. Resolves peer-side slave LM via the same Mac16Address resolve pattern
   (mirrors `UpdateLinkCI`'s slave-side block at lines 268-279).
4. Calls SetPendingUpdate with the same `(instant, ci, offset)` on the slave
   LM so both apply atomically.

### H3 — `biri-biri/src/mesh/BleNode.h` (~35 lines)
Add new method `void InstallCuapAnchors(const std::vector<uint32_t>& path)`:
1. If `!m_ble.connUpdateAnchorPipeline` → return.
2. If `path.size() < 3` → return (no interior relay).
3. Compute `S` from the path's per-link CI: `S_us = (CI_us / N) rounded to
   1.25 ms`, where `N = clamp(maxConn, 2)` (matches `StartTransmitWindow`'s
   slotStep computation at `ble-link-manager.cc:1160-1180`).
4. For each path link `(p[i], p[i+1])` with `i = 1..H-1`, compute
   `offset_us = ((i × S_us) mod CI_us)` and invoke
   `BleNode::GetInstance(p[i])->m_connManager.GetClient()
     .InstallCuapAnchorForLink(p[i+1], offset_us)`.
5. Source link (i = 0) is intentionally skipped (architect O brief).

### H4 — `biri-biri/src/mesh/BleNode.h` (~5 lines)
In `NotifyRouteFound` (currently at lines 121-125), after the existing
`m_routingManager.NotifyRouteFound(...)` call, add
`InstallCuapAnchors(path)`. Gated by the `connUpdateAnchorPipeline` flag
(checked inside `InstallCuapAnchors` so the hook is no-op when off).

### H5 — `biri-biri/test/ble-suite-rtc.cc` (~10 lines)
- Add `cmd.AddValue("connUpdateAnchorPipeline", "...", g_cuap);` after
  the existing `--audioAlign` line at lines 872-873.
- Add `static std::string g_cuap = "off";` static near `g_audioAlign`.
- Post-`cmd.Parse` validation (reject unknown strings, like
  `--audioAlign` does), then write `s_ble.connUpdateAnchorPipeline =
  (g_cuap == "on")`.
- Extend the banner print at line 494 to log `cuap=<state>`.
- Extend `RTC_RESULT` machine-readable line with `cuap=<state>` for the
  data analyst.

**Total estimated surface**: ~80 lines across 4 files. Well within architect's
"MED" cost band.

---

## F. Default-off byte-identity claim

With `--connUpdateAnchorPipeline=off` (default), `InstallCuapAnchors` short-
circuits at step (1) and never calls `InstallCuapAnchorForLink`. No
SetPendingUpdate calls are issued from the CUAP path. The new `BleConfig`
field is the only state added, and reading it flips a single bool branch. The
existing `NotifyRouteFound → m_routingManager.NotifyRouteFound(...)` flow is
preserved verbatim.

**Verification commands** (to run in Phase 2 smoke):
```bash
EXE=./build/scratch/biri-biri/test/ns3-dev-ble_suite_rtc-optimized
# TC10 baseline (AAS firstHop, CUAP off=default)
$EXE --tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --seed=1
# TC26 baseline (AAS firstHop, CUAP off=default)
$EXE --tc=26 --hops=5 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --seed=1
# Same with --connUpdateAnchorPipeline=off explicit — must be byte-identical.
```

Numerical targets per `.research-state.md:34-35`:
- TC10: video_p99 ≈ 22 ms, audio_p99 ≈ 12 ms.
- TC26 (single-seed): video_p99 ≈ 82 ms, audio_p99 ≈ 70 ms.

---

## G. Predicate-binding-frequency at TARGET regime

Per AGV §5 lesson — derive locally, do not inherit.

### TARGET regime
TC26 chain H=5, CI=15 ms = 12 × 1.25 ms units, biribiri=off, AOMDV. Interior
relays each have N=2 LMs (one upstream, one downstream). Chain bipartite
slotStep S = CI/N = 7500 µs (6 × 1.25 ms = exact granularity). Citation:
`ble-spec-constraints.md:83` ("bipartite/chain topology") and
`owd-analysis.md:35-44` (best-case Δs = +S every hop).

### Binding event for CUAP

CUAP fires once per route-commit (`onRouteFound` callback) and binds every
forward-LM CE thereafter on the path. Specifically, after the pending update
applies (counter+2 ≈ 30 ms of wall time at CI=15 ms), every subsequent CE on
that LM fires at the new pipelined anchor. This continues until route flap
(re-discovery), at which point CUAP re-fires and re-anchors.

P(binding) decomposition:
- P(route stable for measurement window): TC26 chain has rank-1 path; AOMDV
  flap rate empirically near-zero over 30 s. ≈ 1.0.
- P(every video frame post-commit is on a CUAP-anchored hop | route stable):
  ≈ 1.0 (no AODV-table eviction during stable measurement window).
- Joint P(binding | TC26 chain master primary) ≈ 1.0.

Δ_given_binding direction (intuition only, no number — coder is not given the
predicted Δ): each downstream W_i is collapsed from
W_i ∈ {S − T_tx, CI − T_tx} ~ U{6.45, 13.95} ms (per
`theoretician 20260603T115615Z-tc26-chain-baseline-rederive.md:38-45`)
toward the deterministic best case S − T_tx ≈ 6.45 ms across all H − 1 = 4
downstream hops. Architect O brief says this attacks the
4×(CI − T_tx) ≈ 55.8 ms dominant relay-Var[W_i] term.

Per AGV §5 lesson — this analysis is grounded in the TC26-chain-N=2 slotStep
S = 7500 µs (derived locally above), not imported from a different topology
class.

---

## H. Smoke verification per Phase-2 hunk

Each Phase-2 commit ends with the following smoke gate before the next hunk
starts:

| After hunk | Smoke command | Pass condition |
|---|---|---|
| H1 (BleConfig field) | `./ns3 build` | clean compile; field unreferenced. |
| H2 (GattClientManager method) | `./ns3 build` | clean compile; method unreferenced. |
| H3 (BleNode helper) | `./ns3 build` | clean compile; method unreferenced. |
| H4 (NotifyRouteFound wiring) | `./ns3 build` + `EXE --tc=26 --routing=2 --phy=2 --ci=12 --hops=5 --audioAlign=firstHop --seed=1` | reproduce baseline (CUAP off via default). |
| H5 (CLI flag + banner) | rerun TC10 + TC26 with explicit `--connUpdateAnchorPipeline=off` | byte-identical to default-off run. |
| Final | rerun TC26 with `--connUpdateAnchorPipeline=on --audioAlign=firstHop --seed=1` | runs without error, non-zero rx for both flows, RTC_RESULT line includes `cuap=on`. |

The data-analyst (not the coder) adjudicates whether the CUAP-on numbers
match the theoretician's predicted Δ.

---

## I. Spec compliance argument per touched invariant

| Invariant | How CUAP preserves it |
|---|---|
| CI floor 7.5 ms (`ble-spec-constraints.md:68`) | CUAP keeps CI unchanged on every path link; `SetPendingUpdate(instant, ci=GetConnInterval(), offset)` passes through the existing CI value. |
| CI granularity 1.25 ms (`:70`) | CUAP doesn't touch CI. Window Offset granularity (1.25 ms) honoured because S = 7500 µs = 6 × 1250 µs. |
| T_IFS 150 µs (`:134`) | Untouched — anchor placement does not affect intra-CE timing. |
| MD bit semantics | Untouched. |
| Per-CE budget (`:74-92`) | slotStep at chain N=2 stays 7500 µs. CE budget unchanged. CUAP only re-aligns when each LM's CE happens, not how big it is. |
| Anchor independence | Each LM still has its own anchor; CUAP merely chooses the offset relative to the connection start. Spec allows arbitrary independent anchors. |
| L2CAP CID semantics | Untouched. |
| LL_CONNECTION_UPDATE_IND Instant ≥ 6 CE | Sim uses +2 — pre-existing relaxation in `UpdateConnInterval` and `UpdateSingleConnInterval`. CUAP inherits the existing convention. |

---

## J. Master scenario coverage

| Arm | Command | Purpose |
|---|---|---|
| A: legacy | `--tc=26 --routing=2 --phy=2 --ci=12 --hops=5 --audioAlign=firstHop --connUpdateAnchorPipeline=off` | AAS-baseline; default-off byte-identity gate. |
| B: CUAP-only | `--tc=26 --routing=2 --phy=2 --ci=12 --hops=5 --audioAlign=off --connUpdateAnchorPipeline=on` | Mechanism in isolation. |
| C: CUAP + AAS (master primary) | `--tc=26 --routing=2 --phy=2 --ci=12 --hops=5 --audioAlign=firstHop --connUpdateAnchorPipeline=on` | Composability gate. |
| D: TC11 sanity | `--tc=11 --routing=2 --phy=2 --biribiri=true --connUpdateAnchorPipeline=on` | Near-no-op sanity (CIS pipeline already aligns); regression catches plumbing bugs. |
| E: TC10 sanity | `--tc=10 --routing=2 --phy=2 --ci=12 --hops=3 --audioAlign=firstHop --connUpdateAnchorPipeline=on` | Smaller H verification. |

The tester (not the coder) runs the n=20 paired sweep across these arms.

---

## K. Risks for spec-reviewer Pass 0 to weigh in on

1. **Source-side wiring vs. per-relay LL_CONNECTION_UPDATE_IND.** Architect O
   brief frames CUAP as "each on-path relay issues a standard
   LL_CONNECTION_UPDATE_IND on its forward LM". The simulator-natural shape
   is for the source-node code to walk the path and call SetPendingUpdate on
   each path-link's two LMs (master + slave) via the
   `BleNode::GetInstance(nodeId)` registry. This is the same pattern the
   existing `UpdatePathCI` uses (see `BleNode.h:165-194`). Wire-level outcome
   is identical — both sides of each link get the same `(instant, ci, offset)`
   atomically. This is a simulator simplification, not a spec drift, but
   Pass-0 should adjudicate.
2. **Instant = counter + 2 vs. spec ≥ 6.** Pre-existing relaxation; not
   introduced by CUAP. Pass-0 should confirm we don't need to bump it for
   CUAP specifically.
3. **Path knowledge timing.** `onRouteFound` fires at the source node when
   AOMDV's `BuildPath(dst)` returns a path. AOMDV's BuildPath walks
   `m_aodvTable[cur]` only at the source — the source has full path info at
   route-commit time. This is the correct seam.
4. **Reference time T0 selection.** Architect O says "anchor at hop_index × S
   relative to the source anchor". The simulator's `m_transmitWindowOffset`
   is offset from the connection start (or from the post-instant reset).
   Implementation needs to choose: (a) absolute pipeline reference T0 = next
   source-LM CE anchor, then offset_i for relay i = (T_consume_i to T_target_i
   delta), or (b) modular `(i × S) mod CI` as a connection-start-relative
   offset, accepting that absolute T0 isn't pinned but the per-link relative
   stride is. Both yield the architect's Δs = +S downstream. Phase 2
   implementation prefers (b) for simplicity (no cross-node clock arithmetic);
   if Pass-0 wants (a) we'll switch.
5. **Slave-side SetPendingUpdate.** The simulator's
   `BleBBManager::CoordinateConnIntervalUpdate` comment at line 444-445 says
   "Slave LMs are NOT touched here — they receive their own UpdateConnInterval
   via the HCI path". Our CUAP plan touches both master and slave directly
   (mirroring `GattClientManager::UpdateLinkCI`'s explicit two-sided write at
   lines 246-279). This is the existing precedent for biri-biri-layer link
   updates and matches LL_CONNECTION_UPDATE_IND semantics (both sides apply
   at the same instant). Confirming this is correct is a Pass-0 question.

---

## L. Open questions for the master

1. CLI flag naming: `--connUpdateAnchorPipeline={off,on}` (verbose, descriptive)
   vs. `--cuap={off,on}` (short, matches hypothesis ID). Coder prefers verbose
   to match the existing `--audioAlign` pattern; Pass-0 may have a preference.
2. `BleConfig` field placement: alongside `priorityAudio` (AFCD precedent)
   vs. as a sim/test-only static (AAS precedent — `g_audioAlign` is a
   ble-suite-rtc.cc static). Coder prefers `BleConfig` field for clean
   plumbing; this matches CLAUDE.md "no global state" guidance.

---

## Sequence of changes (Phase 2 — gated by Pass 0 PASS)

- [ ] Phase 1: design plan written (this file + Phase-1 report). NO source
      edits this turn.
- [ ] Pass 0 verdict received.
- [ ] H1: `BleConfig.h` field add; build clean.
- [ ] H2: `GattClientManager.h` `InstallCuapAnchorForLink` add; build clean.
- [ ] H3: `BleNode.h` `InstallCuapAnchors` add; build clean.
- [ ] H4: `BleNode.h` `NotifyRouteFound` wire-up; build clean; default-off
      byte-identity smoke (TC10 + TC26).
- [ ] H5: `ble-suite-rtc.cc` CLI flag, banner, RTC_RESULT extension; build
      clean; explicit `=off` byte-identity smoke.
- [ ] Final smoke: TC26 with CUAP=on completes cleanly, non-zero rx, RTC_RESULT
      includes the new field.
- [ ] PASS verdict to master → reviewers in parallel (Pass A code +
      Pass A spec).

## Open questions

(See section L above. Otherwise empty until Pass 0 returns.)

## Current state

Phase 1 design plan complete. LL-coverage spike GREEN. No source edits.
Awaiting spec-methodology-reviewer Pass 0.
