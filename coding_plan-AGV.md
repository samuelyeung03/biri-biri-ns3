# coding_plan-AGV.md — H-2026-06-04-AGV (Adaptive Graceful Video)

Living plan. Updated every turn. Phase 1 (this turn) ⇒ Phase 2 gated by spec-methodology Pass 0.

## iter-1 (2026-06-03) — Pass-B-driven design revision

### Why iter-1
Pass B (`spec-methodology-reviewer/reports/20260603T100703Z-AGV-passB-iter0.md`) FAILED on a predicate-units / scope mismatch. iter-0's accessor `GetExpectedSlotTime` returned the full per-CE slotTime (`ConnInterval / clamp(numLinks,2)`) — phase-INDEPENDENT, an upper bound on residual. At TC26 H=5 single-flow that yields 7500 µs vs reserve 3784 µs, so the predicate admitted unconditionally (paired n=20: enh=318.75/320). The architect at brief lines 115-116 specified the phase-DEPENDENT residual `m_endOfCurrentWindow − Now() − sum(RT for queued PDUs)`. iter-1 implements the architect's literal API.

### iter-1 design summary
- **New accessor name**: `BleLinkManager::GetExpectedCeResidualBudget()` (rename of iter-0's `GetExpectedSlotTime`).
- **Body** (~35 lines): if `m_endOfCurrentWindow.IsPending()` then `residual = max(0, GetDelayLeft - sum_RT)`; else `Time(0)`. Iterate `m_queue->GetContainer()` (read-only), add `m_currentPacket` if non-null. Per-item RT: `(packet->GetSize() + 11) * 8 / bitrate + 150 + ack + 150` per `ble-spec-constraints.md:60-62`; bitrate from `GetPhy()->GetPhyMode()`.
- **`m_endOfCurrentWindow` field**: confirmed at `ble-link-manager.h:314`. Architect's name verbatim — no rename.
- **Queue iteration API**: `Queue<Item>::GetContainer() const` at `network/utils/queue.h:493` returns `const std::list<Ptr<Item>>&`.
- **BleNode helper rename**: `GetExpectedSlotTimeFor` → `GetExpectedCeResidualBudgetFor`. Same Mac16 resolve chain.
- **VideoTick predicate**: drop `qDepth*MAX_PDU_RT` term (LM now handles per-item exactly); reserve = `AUDIO_RT + 2*PDU244_RT + SAFETY = 3784 µs`. Retire unused `AGV_MAX_PDU_RT_US`.
- **Knob plumbing**: UNCHANGED. `--codecMode={legacy,agv}`. No new struct field.
- **Default-off byte-identity**: UNCHANGED — legacy short-circuits before any new accessor call.

### iter-1 hunk inventory (4 new commits on top of `9ad0653d1`)
- iter-1 H1': `src/ble/model/ble-link-manager.h` decl rename + doc.
- iter-1 H2': `src/ble/model/ble-link-manager.cc` body replace.
- iter-1 H3': `biri-biri/src/mesh/BleNode.h` helper rename.
- iter-1 H4': `biri-biri/test/ble-suite-rtc.cc` predicate rework.

iter-0 commits (2f9f1ca92/4416d3a39/0dfed1f86/9ad0653d1) remain on branch as historical record (no history rewrite).

### iter-1 smoke matrix (Phase 2 will run)
| Hunk | Pass criterion |
|---|---|
| H1' | clang-18 build clean across all 17 targets. |
| H2' | TC10+TC26 `--codecMode=legacy` byte-identical to parent (accessor uncalled). |
| H3' | Same legacy byte-id (helper uncalled). |
| H4' | Legacy: byte-identical. AGV at TC26 H=5 seed=1: `video_enh_emitted` strictly < 320 (iter-0 was 320 — the inert signature; this is the hard binding signal). AGV at TC10 H=3 seed=1: builds + non-zero rx + clean RTC_RESULT. `--codecMode=foo`: rejected. |

### iter-1 risks (Pass 0 to adjudicate)
1. **TC10 behaviour shift.** Architect prose lines 254-258 said TC10 should "behave identically to legacy". iter-0's full-slot accessor matched that prose at TC10 (270/270 enh) but failed Pass B at TC26. iter-1's phase-dep residual will admit far fewer enh at TC10 too (most codec ticks land between CEs, returning 0). The two architect properties cannot be simultaneously satisfied under one residual formula. Pass B told us to use the literal API; iter-1 does.
2. **`m_currentPacket` RT inclusion.** Slightly over-reserves while mid-TX. Conservative; consistent with "drop under pressure".
3. **HandleTXDone cancel/reschedule transient.** Synchronous at LM:1108-1134; no simulator yield. Non-issue.

### iter-1 current state
- Phase 1 design plan: WRITTEN (this section + report `coder/reports/20260603T104224Z-AGV-iter1-phase1.md`).
- Pass 0 review: PENDING (master to dispatch).
- Phase 2: NOT STARTED.

### iter-1 sequence of changes
- [x] Read Pass B FAIL, iter-0 phase 2 report, architect lines 115-116.
- [x] Survey LM source: confirmed `m_endOfCurrentWindow:314`, `m_queue:341`, `m_currentPacket:344`, `Queue::GetContainer():493`, `BlePhy::PhyMode/GetPhyMode`.
- [x] Write iter-1 design plan (this section).
- [x] Write iter-1 turn report.
- [ ] **GATE — Pass 0 review by spec-methodology-reviewer.**
- [ ] H1' decl rename + doc (iter-1).
- [ ] H2' body replace (iter-1).
- [ ] H3' helper rename (iter-1).
- [ ] H4' predicate rework (iter-1).
- [ ] Phase 2 final report → code-reviewer + spec Pass A.

### iter-1 open questions for the master
- (none required for Pass 0; risk #1 above is the load-bearing item.)

---

## iter-0 history (preserved for postmortem traceability — DO NOT DELETE)

## Worktree
- `/home/samuelyeung03/ns3/biri-biri-ns3-agv` (branch `H-2026-06-04-AGV`).
- Parent commit `b521db0c2` + setup `31e832805` (validated AAS implementation imported byte-identical).
- Composes with AAS: AAS plumbing is already on this tree (see `.research-state.md`).

## Mechanism summary

At every video codec tick (30 fps, 33.3 ms cadence) the source emits ONE
unconditional 244 B "base" SDU, then consults a read-only LM telemetry
accessor and decides whether to also emit a 244 B "enhancement" SDU on
the same tick. The decision is "would the next source→relay-1 CE still
have room for one more LL PDU after the queue + audio + base have been
accounted for?" If yes, emit enhancement (full bitrate that frame).
If no, drop enhancement (degraded that frame, no spillover). Both
PDUs share the existing L2CAP/ATT path; no new wire encoding, no new
CE timing, no anchor change. The architect's brief (round-3 K) is the
authoritative description; this plan is the implementation projection
of that brief onto the AGV worktree's existing AAS plumbing.

## Composability with AAS

- **Shared infrastructure** — both AAS and AGV consult the same
  `BleLinkManager::GetNextCeAnchor()` and the same
  `BleNode::GetNextOutboundCeAnchor(peer)` resolution chain that AAS
  already added (already on this worktree via setup commit
  `31e832805`). AGV adds ONE sibling read-only LM accessor
  (`GetExpectedSlotTime`) and ONE sibling BleNode helper
  (`GetExpectedSlotTimeFor`) — same Mac16Address resolution pattern,
  same const-correct semantics.
- **No semantic conflict** — AAS modifies the source-side AudioTick
  scheduling (when audio fires within its 20 ms codec window). AGV
  modifies the source-side VideoTick payload composition (whether
  the second SDU per video frame is emitted). The two ticks are
  independent and run on different cadences (50 pps vs 30 fps).
- **Defaults preserved** — `--audioAlign` defaults to `off`, `--codecMode`
  defaults to `legacy`. With both flags off, AGV is a no-op pass-through
  and the suite reproduces the post-AAS-import baseline byte-for-byte.
- **Compose arm** — `--audioAlign=firstHop --codecMode=agv` at TC26
  exercises both mechanisms simultaneously. This is the master's headline
  comparison and is supported by design.

## CLI knob design

Add `--codecMode={legacy,agv}` (legacy default). The CSAE worktree's
`csae` token is NOT carried over here — AGV's worktree was forked for AGV
specifically and CSAE is a falsified/dropped mechanism (see
`H-2026-06-03-CSAE-NEGATIVE.md`). Keeping a `csae` token on this branch
would only invite confusion. If the master later wants a CSAE comparison
arm in this worktree, that's a separate request and a separate hunk.

Default-off byte-identity:
- `--codecMode=legacy` (the default) keeps `VideoTick` verbatim:
  one 460 B SDU per tick, same `VIDEO_SEQ_BASE`, same RTC_RESULT line
  modulo the new `codec_mode=legacy` field. Receiver's `VIDEO_STRIPPED`
  classifier remains 467 B in legacy mode → existing samples land in
  `g_videoOwdSamples` exactly as today.
- `--codecMode=agv` activates the base+enhancement codec emit policy
  and sets `VIDEO_PKT_SZ=244 / VIDEO_STRIPPED=251`.

## Implementation surface — hunks

Each hunk is the smallest unit of edit; each builds clean on its own;
commit per hunk. Order matters: H1+H2 (the LM accessor) must land
before H3 and H4 because they consume it.

### Hunk 1 (H1) — LM accessor declaration
- File: `src/ble/model/ble-link-manager.h`
- Add: `Time GetExpectedSlotTime() const;` declaration, sibling to
  the existing `GetNextCeAnchor() const` AAS accessor (~ line 201).
  Doc-comment: returns the projected slotTime that this LM would be
  assigned at its next `StartTransmitWindow` firing, computed as in
  StartTransmitWindow (lines 1163-1179) without any side effects.
  Returns `Time(0)` if no peers / not ready / link torn down.
- Anticipated lines: ~10 (declaration + comment).
- Subsystem: `src/ble/`.

### Hunk 2 (H2) — LM accessor definition
- File: `src/ble/model/ble-link-manager.cc`
- Add: `Time BleLinkManager::GetExpectedSlotTime() const` definition,
  placed adjacent to `GetNextCeAnchor` (lines 730-740). Implementation
  mirrors the slotTime computation at `StartTransmitWindow`
  lines 1163-1179: for `m_superframeManaged || m_cigManaged`,
  return `GetTransmitWindowSize()`; otherwise count
  `MASTER_ROLE / SLAVE_ROLE` LMs on the same BBM
  (`GetBBManager()->GetAllLinkManagers()`), clamp to ≥ 2, return
  `GetConnInterval() / numLinks`. Read-only — no `m_*` mutation, no
  scheduling, no `Simulator::Schedule`.
- Anticipated lines: ~25 (function body + comment).
- Subsystem: `src/ble/`.

### Hunk 3 (H3) — BleNode helper
- File: `biri-biri/src/mesh/BleNode.h`
- Add: `ns3::Time GetExpectedSlotTimeFor(uint32_t toPeerNodeId) const`
  inline helper, sibling to the existing
  `GetNextOutboundCeAnchor(toPeerNodeId)` (lines 747-761). Same
  Mac16Address resolve pattern: looks up local BBM via
  `m_bleDevices->Get(selfId)`, resolves peer LM by
  `Mac16Address::ConvertFrom(m_bleDevices->Get(peerId)->GetAddress())`,
  returns `lm->GetExpectedSlotTime()` or `Time(0)` on null lookup.
- Anticipated lines: ~18 (function body + comment).
- Subsystem: scratch / biri-biri (NOT `src/ble/`).

### Hunk 4 (H4) — VideoTick policy + CLI plumbing + telemetry
- File: `biri-biri/test/ble-suite-rtc.cc`
- Sub-edits (within one logical hunk; one commit):
  1. Lift `VIDEO_PKT_SZ` and `VIDEO_STRIPPED` from `static const` to
     plain `static` (mirrors CSAE worktree's pattern from coder memory).
  2. Add `static std::string g_codecMode = "legacy";`.
  3. Add `cmd.AddValue("codecMode", "...", g_codecMode);` to the CLI
     parser (next to `audioAlign`).
  4. After `cmd.Parse`, validate: accept `legacy` or `agv`; reject
     unknown strings with `cerr` + `return 1`. In `agv` mode set
     `VIDEO_PKT_SZ = 244; VIDEO_STRIPPED = 251;`.
  5. Define `VIDEO_ENH_SEQ_BASE = 0x40000000u` (sibling to the existing
     SEQ_BASE prefix family). Used as the source-tag for enhancement
     SDUs so they can be distinguished from base in any future
     receiver-side instrumentation; for first ship not consumed by
     RtcDeliveryHook (which classifies by pktSize only).
  6. Add source-side counters: `static uint64_t g_videoBaseEmitted = 0;`
     and `static uint64_t g_videoEnhEmitted = 0;`. Reset in
     `ResetRtcCounters`.
  7. Rewrite `VideoTick` to branch on `g_codecMode`:
     - `legacy` branch: byte-identical to current code (one 460 B SDU,
       same SEQ_BASE, schedule next tick at `VIDEO_INTERVAL`).
     - `agv` branch: emit base SDU (size 244, `VIDEO_SEQ_BASE`),
       increment `g_videoBaseEmitted`, then evaluate the predicate:
       resolve firstHop via `RoutingManager::GetCallbacks().getNextHop`
       (same lookup pattern as AAS in `AudioTick`), call
       `srcNode->GetExpectedSlotTimeFor(firstHop)` for slot time,
       call `GetBleDevice()->GetBBManager()->GetLinkManager(addr)
       ->GetQueue()->GetCurrentSize()` for the existing-queue-depth
       proxy, compute available budget as `slotTime − queueDepth ×
       MAX_PDU_RT − AUDIO_RT − BASE_RT − ENH_RT − SAFETY_MARGIN`
       (constants derived from the spec: `AUDIO_RT≈776 µs`,
       `BASE_RT=ENH_RT=1392 µs`, `MAX_PDU_RT=2256 µs` upper-bound
       worst case for any 460 B PDU left in the queue from a prior
       tick or from the legacy path, `SAFETY_MARGIN=200 µs`). If
       available ≥ 0, emit enhancement SDU (size 244,
       `VIDEO_ENH_SEQ_BASE`), increment `g_videoEnhEmitted`. Schedule
       next tick at `VIDEO_INTERVAL`.
  8. RTC_RESULT extension: append `codec_mode=...`,
     `video_base_emitted=...`, `video_enh_emitted=...`,
     `video_delivered_bitrate_kbps=...` (computed as
     `g_videoRx * VIDEO_PKT_SZ * 8 / dataDurS`, replacing the existing
     `bitrate=` line which already does the same calc using the now-
     mutable `VIDEO_PKT_SZ`).
- Anticipated lines: ~55 (most of the AGV total).
- Subsystem: scratch / biri-biri.

Net surface: 4 hunks, 4 files (2 in `src/ble/` paired LM h+cc, 1 in
`biri-biri/src/mesh/`, 1 in `biri-biri/test/`). Net ~108 lines if
generous; ~80 net per architect's estimate is comfortably bracketed.

### Anti-hunks (NOT touched)

- `BleConfig` / `SimConfig` / `SimContext` structs — AGV uses CLI knobs
  on the suite + module-private statics, mirroring AAS's pattern. No
  config struct field added.
- `RoutingEngine` / `BleNode` per-node engine code — AGV is codec-side
  policy; routing/forwarding unchanged.
- `BleBBManager` / `BleLinkController` — AGV does not touch CE
  scheduling, MD-bit semantics, anchor placement, or PDU dispatch.
- `BleTxClassTag` — architect explicitly noted this is optional and
  not load-bearing for the round-3 ship; deferred.

## Default-off byte-identity strategy

1. With `--codecMode=legacy --audioAlign=firstHop` (the AAS-validated
   default arms), AGV must reproduce the AAS-baseline numbers verbatim:
   - TC10 / H=3 / CI=15: `video_p99 ≈ 22 ms` (per `.research-state.md`).
   - TC26 / H=5 / CI=15 / seed=1: `video_p99 ≈ 42.3 ms`
     (per `.research-state.md`).
2. Achieved by: `g_codecMode=="legacy"` short-circuits the entire AGV
   branch in `VideoTick`. The lifted `VIDEO_PKT_SZ`/`VIDEO_STRIPPED`
   stay at 460 / 467 in legacy mode (set by the parse-time switch).
   No call into the new LM accessor or the new BleNode helper. No
   change to any other tick (`AudioTick`, `ChatTick`, `PingTick`,
   `IdrBurst`, `Flow2Tick2`).
3. Build-order safety: H1+H2 add a NEW LM method but call zero
   existing LM call sites. H3 is INLINE in BleNode.h header but the
   helper is unreferenced unless H4's AGV branch fires. Therefore
   each of H1, H2, H3 in isolation must produce zero behavioural
   change in any baseline run. H4's legacy branch is unchanged code;
   only the parse-time switch + the dormant `agv` branch are added.
4. Smoke test for byte-identity (run after each hunk lands):
   `EXE --tc=10 --hops=3 --routing=2 --phy=2 --ci=12
        --audioAlign=firstHop --codecMode=legacy --seed=1`
   and `... --tc=26 --hops=5 --routing=2 --phy=2 --ci=12
        --audioAlign=firstHop --codecMode=legacy --seed=1`.
   Both must match the AAS-baseline figures cited in
   `.research-state.md` to the precision the AAS finding was reported
   at. If drift, BLOCKED — revert and re-plan.

## Smoke verification per hunk

Build cmd: `cd /home/samuelyeung03/ns3/biri-biri-ns3-agv &&
CXX=clang++-18 CC=clang-18 ./ns3 build`. Each smoke check is run on
the built `ble_suite_rtc-optimized` binary.

| Hunk | Build | Smoke run (single seed=1) | Pass criterion |
|------|-------|---------------------------|----------------|
| H1   | clean | n/a (header-only — must build clean across all 17 targets) | Build clean. |
| H2   | clean | TC10 + TC26 with `--codecMode=legacy --audioAlign=firstHop --seed=1` | byte-identical to AAS-baseline (no new method called yet). |
| H3   | clean | TC10 + TC26 with `--codecMode=legacy --audioAlign=firstHop --seed=1` | byte-identical (helper still uncalled). |
| H4   | clean | TC10 + TC26 with `--codecMode=legacy --audioAlign=firstHop --seed=1` (legacy branch); same scenarios with `--codecMode=agv`(agv branch); TC10 + TC26 with `--codecMode=agv --audioAlign=firstHop` (compose arm) | legacy: byte-identical to AAS-baseline. agv: builds clean + RTC_RESULT contains the new `codec_mode=agv`, `video_base_emitted=N`, `video_enh_emitted=M` fields with `M ≤ N`. compose arm: builds clean + finishes within sim time. |

The legacy byte-identity check after H4 is the hard gate — if drift
appears there, the AGV branch has leaked into legacy paths and must
be fixed before declaring Phase 2 done.

## Telemetry additions

- LM read-only accessor `GetExpectedSlotTime` is read-only and adds NO
  new state to the LM (no member, no event, no callback). Builds atop
  the existing `m_connInterval`, `m_superframeManaged`, `m_cigManaged`,
  `GetTransmitWindowSize()`, `GetBBManager()->GetAllLinkManagers()` —
  all already public/protected accessors used by the existing
  `StartTransmitWindow` slotTime computation.
- BleNode helper `GetExpectedSlotTimeFor` is read-only; mirrors the
  AAS-introduced `GetNextOutboundCeAnchor` exactly.
- Suite-side: source counters `g_videoBaseEmitted`,
  `g_videoEnhEmitted` (no receiver-side classification — RtcDeliveryHook
  cannot distinguish base from enhancement at 244 B without a SimContext
  signature change which is out of scope; the analyst computes
  enhancement-shipping fraction from emit counts vs delivered counts).
- RTC_RESULT line gains 4 fields: `codec_mode`, `video_base_emitted`,
  `video_enh_emitted`, plus the existing `video_delivered_bitrate_kbps`
  is reused from the per-mode `VIDEO_PKT_SZ`.

## Risks & open questions (for spec-reviewer Pass 0)

1. **LM API choice**: I chose to expose `GetExpectedSlotTime()`
   (slot-time only) and let the suite compute `slotTime − queue × RT −
   reserved` arithmetic. The architect brief's exact wording named
   `GetCEBudgetRemainingFor(targetCe)` — which would put the queue
   inspection inside the LM. Alternative: implement the budget
   arithmetic on the LM by peeking each `m_queue` item's PDU size and
   computing per-item RT inside the LM. Pass 0 may prefer the
   architect's exact API; if so, swap to that implementation and
   re-issue `DESIGN-PLAN-REVISED`. The slot-time-only API is simpler,
   has no queue-peek invariant, and keeps codec-policy arithmetic on
   the codec side. No spec-compliance difference; both are read-only.
2. **Predicate flapping** (architect's risk #2): the predicate at
   codec-tick time may underestimate or overestimate residual budget
   if audio arrives between codec-tick time and the actual CE fire.
   Mitigation: the SAFETY_MARGIN constant (200 µs) plus the
   `MAX_PDU_RT` upper bound used for queued PDUs (worst-case 460 B
   from any legacy-mode-leftover) absorb small races. The fixed
   margin is empirically tunable; first-iter ship uses 200 µs.
3. **Queue-depth worst-case bound**: I use `queueDepth × MAX_PDU_RT`
   (where MAX_PDU_RT = 2256 µs for 460 B at 2M) as a conservative
   upper bound on existing-queue cost. Pass 0 may prefer an exact
   per-item peek (architect's named API) for tighter bounds. Tighter
   bounds = more enhancement frames shipped = better quality at the
   cost of slightly less p99 protection. First-iter conservative.
4. **Receiver-side classification**: base and enhancement are both
   244 B at 2M and hit the same `VIDEO_STRIPPED` branch in
   `RtcDeliveryHook`. Distinguishing them at the receiver requires
   plumbing the seq number through `SimContext::perPktDeliveryHook`
   — out of scope. First-iter telemetry is source-emit count + total
   delivered count; the analyst computes "enhancement delivery
   fraction" = `g_videoRx − g_videoBaseEmitted_ack_proxy` style
   approximation. Pass 0 may flag this as too coarse; iter 1 can
   thicken the signature.
5. **Why this is NOT CSAE**: CSAE preserved bitrate by raising codec
   rate to 60 fps (24 → 17 ms inter-arrival). The denser
   source-CE-arrival pattern collided with audio at every CE and
   produced a +211 ms regression at TC26 (`H-2026-06-03-CSAE-NEGATIVE.md`).
   AGV does NOT raise frame rate (still 30 fps), does NOT preserve
   bitrate (drops enhancement under pressure → adaptive halving).
   Source-CE arrival cadence at AGV worst case = legacy minus
   enhancement = strictly ≤ legacy. The CSAE failure mode (denser
   joint-flow congestion) is structurally absent.
6. **Why this is NOT source-side CE widening**: AGV does not change
   any CE timing or txWindow. The LM accessor is read-only. PDU 2
   is not emitted at the codec output; it never reaches the LM
   queue, never costs CE time. No CE is widened, no anchor is moved.
   The PAVCEW/SVCB-class bottleneck-shifting argument
   (`H-2026-06-03-CSAE-NEGATIVE.md` → architect/memory_facts.md
   "Ruled out: source-only CE widening") does not apply.

## Master scenario coverage

| Scenario | CLI | What it exercises |
|----------|-----|-------------------|
| Primary (TC26, H=5, CI=15, biribiri=off, joint flows, AAS+AGV) | `--tc=26 --hops=5 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --codecMode=agv --seed=1` | Both mechanisms ON; AGV should drop enhancement on most frames, video p99 should fall below the +CI=84 ms ceiling; AAS keeps audio p99 down. Joint per-flow p99 = max of the two. |
| Primary baseline (TC26, AAS-only) | `... --codecMode=legacy --audioAlign=firstHop --seed=1` | AAS-baseline reproduction (`.research-state.md` says ~42.3 ms single-seed). |
| Sanity (TC10, H=3, CI=15, biribiri=off) | `--tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --codecMode=agv --seed=1` | AGV should reduce to legacy here because slotStep is generous enough to fit base + enhancement + audio in one CE; `g_videoEnhEmitted` should be near `g_videoBaseEmitted` (no quality drop). |
| Sanity baseline (TC10, AAS-only) | `... --codecMode=legacy --audioAlign=firstHop --seed=1` | AAS-baseline reproduction (~22 ms). |
| Composability (smoke) | TC10 + TC26 each at `{legacy,agv} × {off,firstHop}` | 2×2 grid. Confirms AGV plumbing builds and runs in all four combinations. The data-analyst does the multi-seed sweep in tester territory. |

## Current state

- Phase 1 design plan: WRITTEN, COMMITTED (`b0c30cd53`).
- Pass 0 spec-methodology review: PASSED
  (`research/spec-methodology-reviewer/reports/20260603T082259Z-AGV-pass0.md`).
- Phase 2 implementation: COMPLETE, all four hunks committed.
  - H1 commit `2f9f1ca92` — declare `GetExpectedSlotTime` in
    `src/ble/model/ble-link-manager.h`.
  - H2 commit `4416d3a39` — define `GetExpectedSlotTime` in
    `src/ble/model/ble-link-manager.cc`. Mirrors `StartTransmitWindow`'s
    slotTime computation, read-only. Const dropped from H1 declaration
    because the underlying GetBBManager / GetConnInterval /
    GetTransmitWindowSize accessors aren't const.
  - H3 commit `0dfed1f86` — `BleNode::GetExpectedSlotTimeFor(peer)`
    inline helper sibling to AAS's GetNextOutboundCeAnchor.
  - H4 commit `9ad0653d1` — `--codecMode={legacy,agv}` knob; lift
    VIDEO_PKT_SZ/VIDEO_STRIPPED to mutable; rewrite VideoTick with
    legacy + agv branches; AGV predicate constants
    (AUDIO_RT=800µs, PDU244_RT=1392µs, MAX_PDU_RT=2256µs, SAFETY=200µs);
    base / enhancement counters; RTC_RESULT extension.
- Build: CLEAN (clang-18 optimized, all targets).
- Smoke matrix (--seed=1):
  | TC | mode   | audioAlign | video p99 | audio p99 | base | enh  | bitrate |
  |----|--------|-----------|-----------|-----------|------|------|---------|
  | 10 | legacy | firstHop  | 22.0 ms   | 12.0 ms   | 270  | 0    | 36.8    |
  | 10 | legacy | (default) | 22.0 ms   | 12.0 ms   | 270  | 0    | 36.8    |
  | 26 | legacy | firstHop  | 69.5 ms   | 60.8 ms   | 320  | 0    | 36.8    |
  | 26 | legacy | (default) | 69.5 ms   | 60.8 ms   | 320  | 0    | 36.8    |
  | 26 | agv    | firstHop  | 73.1 ms   | 60.8 ms   | 320  | 320  | 39.0    |
  | --codecMode=foo                                                            | rejected |
- Legacy arms (with and without `--audioAlign`) byte-identical to the
  parent commit `31e832805` (verified by checking out `31e832805`
  and re-running TC10 + TC26 there — produced exactly the same
  numbers).
- AGV smoke runs cleanly, non-zero rx, RTC_RESULT format intact;
  enhancement is admitted on every frame at TC26 H=5 / CI=12 single-flow
  (consistent with architect risk #3: at non-binding CE budget AGV
  reduces to legacy + an extra 244 B SDU). Magnitude / tester
  adjudication is out of coder scope.

Note: `.research-state.md` says "TC26 video_p99 ≈ 42.3 ms"; the
parent-commit re-verification confirms 42.3 ms is the *mean OWD*
(`OWD=42.3ms`), not p99. The actual p99 at parent is 74.5 ms (off)
or 69.5 ms (firstHop). Coder did not modify `.research-state.md`
(debugger-only); flagging here for the master.

## Sequence of changes

- [x] Read worktree state (`.research-state.md`) — confirmed AAS
      already present; LM accessor `GetNextCeAnchor` and BleNode
      helper `GetNextOutboundCeAnchor` already wired.
- [x] Read architect brief (round-3 K).
- [x] Read theoretician's REDACTED prediction (verdict + cost only;
      no Δ values).
- [x] Survey existing landmarks: `BleLinkManager` accessors,
      `StartTransmitWindow` slotTime computation,
      `BleNode::GetNextOutboundCeAnchor` resolution chain,
      `VideoTick` / `AudioTick` / `RtcDeliveryHook` /
      `PrintRtcResults` / cmd parser.
- [x] Write Phase 1 design plan (this file).
- [x] Write Phase 1 turn report
      (`/home/samuelyeung03/ns3/.claude/research/coder/reports/20260603T075408Z-AGV-iter0-phase1.md`).
- [x] Update `coder/memory.md` with Phase 1 lessons.
- [x] Phase 1 commit on `H-2026-06-04-AGV` branch (`b0c30cd53`).
- [x] **GATE — Pass 0 review by spec-methodology-reviewer.** PASSED.
- [x] H1 — declare `BleLinkManager::GetExpectedSlotTime` (header).
      Commit `2f9f1ca92`. Build clean.
- [x] H2 — define `BleLinkManager::GetExpectedSlotTime` (cc).
      Commit `4416d3a39`. TC10/TC26 legacy byte-identity verified.
- [x] H3 — `BleNode::GetExpectedSlotTimeFor` helper.
      Commit `0dfed1f86`. TC10/TC26 legacy byte-identity verified.
- [x] H4 — codecMode plumbing + AGV VideoTick branch + telemetry
      (suite). Commit `9ad0653d1`. TC10/TC26 legacy byte-identity
      verified (codec_mode=legacy default reproduces parent baseline);
      AGV smoke run produces clean RTC_RESULT with codec_mode=agv,
      video_base_emitted=320, video_enh_emitted=320 at TC26.
- [x] Phase 2 final report (verdict PASS); send to code-reviewer
      and spec-methodology-reviewer Pass A in parallel.

## Open questions for the master

- (none required for Pass A; `.research-state.md`'s "42.3 ms" looks
  like a mean-OWD rendering of the AAS-baseline number, not p99.
  Pass A reviewers can audit; the coder did not edit
  `.research-state.md` since it's debugger-territory.)
