# Coding plan — H-2026-06-06-DEFER (DEFER-RELAY) — Phase 1 design plan

This file is the master's window into what the coder is doing right now.

---

## Current task

DEFER-RELAY: at each relay, when forwarding a packet to the downstream peer,
defer `m_tx.sendUnicast(nextHop, pkt)` until ≈ `(GetNextOutboundCeAnchor(nextHop) − defer_pad)`
so the PDU lands near the next downstream CE-anchor instead of mid-CI. Collapse
per-leg wait from uniform[S, CI] to ≈ slotStep deterministic across H−1 downstream
hops at TC26 H=5 / CI=15 / 2M PHY / AAS+AVS-on baseline.

## Phase status

- [x] **Phase 0** — worktree setup. `biri-biri-ns3-defer` created off `research-baseline`, AAS+AVS imported via setup commit `2ffc2abb7`, baseline build PASS (1600/1600 targets, clang-18, optimized).
- [x] **Phase 1** — design plan (this file + reports/<UTC>-DEFER-RELAY-phase1.md).
- [x] **Phase 2** — implementation. Commits `c5c826f86` … `b153edab5` (6 commits on top of `653fb6fef`). Build clean (clang-18, optimized). Byte-identity at `--deferRelay=off` verified empty for TC10/TC26/TC11 single-seed against pre-Phase-2 baseline. Smoke at `--deferRelay=on` confirms mechanism fires (TC10 1622/1622 deferred; TC26 7688/7688 deferred; no fallthroughs). Ready for code-reviewer + spec-methodology-reviewer Pass A.

## Worktree setup result

```
parent commit: b521db0c2 (research-baseline)
setup commit:  2ffc2abb7 "DEFER setup: import validated AAS+AVS implementation + harness patches"
   biri-biri/src/mesh/BleNode.h      |  22 +++
   biri-biri/test/ble-suite-rtc.cc   | 378 ++++++++++++++++++++++++++++++++++++--
   src/ble/model/ble-link-manager.cc |  22 ++-
   src/ble/model/ble-link-manager.h  |   8 +
build: CXX=clang++-18 ./ns3 build → 1600/1600 PASS, no warnings of note.
.research-state.md authored with applied-patches + valid baselines + off-limits.
```

Source pacing flags inherited: `--audioAlign={off,firstHop}` (default off), `--videoAlign={off,firstHop}` (default off). DEFER-RELAY composes by running with both at `firstHop` plus `--deferRelay=on`.

## Load-bearing API audit (CRITICAL)

**Verdict: PRESENT.** The accessor chain is fully reusable from any node toward any peer (relay or otherwise).

Evidence:

1. `src/ble/model/ble-link-manager.cc:730-740` — `BleLinkManager::GetNextCeAnchor()` reads the LM's own `m_nextWindow` EventId via `Simulator::GetDelayLeft`. It is `const`, has no side effects, and returns `Simulator::Now() + delayLeft` for any pending CE. Returns `Time(0)` when no CE pending.
2. `biri-biri/src/mesh/BleNode.h:747-761` — `BleNode::GetNextOutboundCeAnchor(uint32_t toPeerNodeId) const` does the per-peer LM lookup: it looks up `bbm = DynamicCast<BleNetDevice>(m_bleDevices->Get(selfId))->GetBBManager()`, resolves `peerAddr = Mac16Address::ConvertFrom(m_bleDevices->Get(toPeerNodeId)->GetAddress())`, calls `bbm->GetLinkManager(peerAddr)`, and delegates to that LM's `GetNextCeAnchor()`. The accessor is **per-LM scoped on the caller's side** — i.e. the caller node sees the next CE on its own LM toward the named peer.

Why this is sufficient for DEFER-RELAY: a master-role relay's outbound LM toward a downstream peer drives the CE-anchor lattice for that connection (the master initiates each CE; the slave wakes to the master's anchor). So `relay->GetNextOutboundCeAnchor(downstreamPeer)` returns the next time the relay will start a CE on the relay→downstream connection, which is exactly the "next downstream CE-anchor" the architect brief asked for. AAS already proved this works for the source's outbound (source→relay-1) leg in TC10/TC11/TC26; relay reads on relay→downstream connection are the same primitive applied at a different node.

Edge case: when the relay is the slave on a master-driven CE (i.e., the relay was the connection target rather than the initiator), `m_nextWindow` is still scheduled by `PrepareNextTransmitWindow` on both ends because both sides reach the same `connEventCounter` at the same simulation time (`ble-link-manager.cc:775-787`). So the accessor returns a valid future anchor regardless of role. Round-7 chain TC26 wires master-to-master per-CE so the master-outbound case dominates; the slave-side fallback is correct by construction.

Conclusion: **no accessor extension needed**. DEFER-RELAY is a pure-app-layer change calling existing public read-only API. The architect-brief load-bearing risk #1 ("whether `GetNextCeAnchor()` is per-connection-scoped or only source-emission-scoped") is **answered: per-connection-scoped, callable from any node toward any peer**.

Cost impact: we save the ~50-150 LOC accessor-extension contingency from the theoretician's cost band. New estimated cost is the lower end of the architect's "low-med ~100-200 LOC" band — see § Estimated cost below.

## Implementation plan

### Hook point

The natural hook is the per-engine forward path. `AodvNodeEngine::HandleData` (`biri-biri/src/protocol/AodvNodeEngine.cc:488-570`) at line 569 calls `m_tx.sendUnicast(nextHop, pkt)` after resolving the next hop and stamping the header. Same call site at `:594` (HandleCiReduce), `:637`, `:682` (RREP forwarding paths). The data-plane forward hook is `:569`. RREP/RERR control-plane forwards are not in scope (control packets aren't measured in the joint-flow OWD; do NOT defer them).

We add a single helper in `AodvNodeEngine` — `MaybeDeferUnicast(nextHop, pkt)` — that:

1. If `m_cfg.deferRelay == false` (default off), calls `m_tx.sendUnicast(nextHop, pkt)` directly, byte-identical to today.
2. Else: ask `BleNode::GetInstance(m_tx.selfNodeId)->GetNextOutboundCeAnchor(nextHop)` for `t_next`.
3. Compute `defer_delay = t_next − defer_pad − Simulator::Now()`.
4. **Fail-safe gates** (forward immediately if any fire):
   - `t_next == Time(0)` (no CE pending — link not yet formed or torn down)
   - `defer_delay <= MicroSeconds(0)` (already past or at the target — ride next CE without waiting)
   - `defer_delay > MicroSeconds(0.9 × CI_us)` (would overshoot to anchor+1 — ride the current next CE without deferring; bounded worst case = baseline uniform[S, CI])
5. Else: `Simulator::Schedule(defer_delay, [tx, nextHop, pkt]() { tx.sendUnicast(nextHop, pkt); });` — the closure captures `m_tx` by value (`NodeTransport` is a thin POD-of-functors).

The hook is **only** at the data-forward call site (`:569`). All other callers in the same file (`:121`, `:154`, `:461` — RREP/RERR control-plane) keep direct `sendUnicast`.

### Local-observation only

The relay reads `GetNextOutboundCeAnchor(nextHop)` on its own outbound LM. This is local observation of the relay's view of the next CE on the downstream connection. The architect brief's "local-observation-only" requirement is satisfied: no cross-node read, no probe, no message exchange.

### Why the mechanism works at the relay

When the BBManager dequeues from the per-node TX queue and calls `activeLinkManager->GetQueue()->Enqueue(item)` (`ble-bb-manager.cc:885`), the LM's TX queue holds the PDU until the next `StartTransmitWindow` fires. By deferring the `sendUnicast` (which is what triggers the BBManager → LM enqueue chain via PacketSocket → `BleNetDevice::Send` → `BleBBManager::HandlePacket`), we shift the moment the PDU lands in the LM queue from "asynchronous to next CE" to "just before the next CE."

Worth being precise: today's path is `sendUnicast → BleNet device socket → BBM HandlePacket → LM Enqueue` then later `LM StartTransmitWindow` fires and dequeues. The wait-time we are collapsing is the "LM Enqueue to LM StartTransmitWindow" interval, which is uniform[S, CI] when arrival is asynchronous. By calling `sendUnicast` at `t_next − defer_pad`, the PDU enters the LM queue ~`defer_pad` µs before the LM fires `StartTransmitWindow`, so the per-leg wait collapses to ≈ `defer_pad` deterministic.

### CLI knob

- `--deferRelay={off,on}` (default `off`). When off, the new code path is dead — `MaybeDeferUnicast` returns immediately to the legacy `m_tx.sendUnicast(nextHop, pkt)`.
- `--deferPadUs=<int>` (default `200` µs, matching `AUDIO_ALIGN_SAFE` / `VIDEO_ALIGN_SAFE` precedent). Optional secondary knob; not strictly required for first measurement but cheap to add and preserves orthogonality with AAS/AVS.

### Knob plumbing

The DEFER knobs go through existing config structs, not new globals:

- `BleConfig` (`biri-biri/src/model/BleConfig.h`): add `bool deferRelay = false;` and `uint32_t deferPadUs = 200;`. These are per-node-config knobs (matches `biriBiri`, `clmMax` precedents).
- `AodvNodeEngine::Config` (`biri-biri/src/protocol/AodvNodeEngine.h`): add `bool deferRelay = false; uint32_t deferPadUs = 200; uint32_t connIntervalUnits_for_deferCap = 12;` (the cap depends on CI; we read it from BleConfig at engine construction).
- `BleNode::CreateRoutingEngine` (`biri-biri/src/mesh/BleNode.h`): thread `m_ble.deferRelay`, `m_ble.deferPadUs`, and `m_ble.connIntervalUnits` into `cfg.deferRelay`, `cfg.deferPadUs`, `cfg.connIntervalUnits_for_deferCap`. CFG is already AODV-only; FLOOD/DSR/ZRP/CLUSTER engines do NOT receive the flag (chain regimes use AODV/AOMDV; FLOOD path is broadcast-driven and out-of-scope per architect brief).
- `ble-suite-rtc.cc`: parse `--deferRelay={off,on}` and `--deferPadUs=<int>`, push into the `BleConfig` struct passed to `node->Configure()`. Banner + `RTC_RESULT` line carry the flag for tester traceability.

### Surface inventory

| File | Description (one line) |
|---|---|
| `biri-biri/src/model/BleConfig.h` | Add `deferRelay` (bool, default false) and `deferPadUs` (uint32_t, default 200). |
| `biri-biri/src/protocol/AodvNodeEngine.h` | Add Config fields `deferRelay`, `deferPadUs`, `connIntervalUnits_for_deferCap`; declare `MaybeDeferUnicast(uint32_t nextHop, ns3::Ptr<ns3::Packet> pkt)`. |
| `biri-biri/src/protocol/AodvNodeEngine.cc` | Implement `MaybeDeferUnicast`; call site swap at the single data-forward path (line 569 today: `m_tx.sendUnicast(nextHop, pkt)` → `MaybeDeferUnicast(nextHop, pkt)`). |
| `biri-biri/src/mesh/BleNode.h` | Thread `deferRelay`/`deferPadUs`/`connIntervalUnits` from `m_ble` into the AODV/AOMDV engine `Config` in `CreateRoutingEngine`. |
| `biri-biri/test/ble-suite-rtc.cc` | Add `--deferRelay` / `--deferPadUs` CLI flags; assign into `s_ble.deferRelay`/`s_ble.deferPadUs`; banner + `RTC_RESULT` carry the flag; optional `DEFER_TRACE` per-defer stdout line for instrumentation (gated on flag, mirrors `AAS_TRACE` / `AVS_TRACE` pattern at `ble-suite-rtc.cc:258-264`). |

5 files. Total ≈ 80-130 LOC (well under the architect's 100-200 estimate, due to no accessor extension). No `src/ble/model/` edits.

### Accessor reuse vs extension

**Reuse-only.** DEFER-RELAY calls existing accessors:
- `BleNode::GetNextOutboundCeAnchor(toPeerNodeId)` (added by AAS, public, const, no side effects).
- `BleNode::GetInstance(nodeId)` (existing static registry).
- `Simulator::Schedule` (stock ns-3 API).

No accessor extension. No new public API. No `src/ble/model/` source-file changes.

### Spec compliance per touched invariant

The change touches the relay's TX-queue arrival timing only. We claim each invariant is preserved:

| Invariant | How DEFER-RELAY preserves it |
|---|---|
| **CI floor (≥ 7.5 ms)** [`ble-spec-constraints.md:67-70`] | Not touched. CI is read-only here; defer is a sub-CI scheduling decision strictly within the existing CI lattice. |
| **T_IFS (150 µs)** [`ble-spec-constraints.md:50-53`] | Not touched. Defer schedules **before** the LM enters the CE; once the CE fires, all PDU↔ACK timing is unchanged. |
| **MD bit semantics** | `MaybeDeferUnicast` runs strictly upstream of `LM Enqueue`; the LM's MD-bit logic at `ble-link-manager.cc:978-979` reads `! m_queue->IsEmpty()` exactly as today. We do NOT mutate queue state nor MD computation. |
| **CE budget per LM (slotStep × 1 PDU minimum, RT_per_PDU floor)** [`ble-spec-constraints.md:120-129`] | Not touched. Defer happens before LM Enqueue; CE budget arithmetic (drain logic at `ble-link-manager.cc:954-985`) runs unchanged once the CE fires. |
| **Per-connection anchor independence (Vol 6 Pt B §4.5)** | Not touched. Defer does NOT shift any anchor; `m_nextWindow` is read-only for our purposes. The per-LM anchor lattice is independent of any other LM's lattice both before and after defer. The defer does NOT trigger a connection-update PDU, does NOT call `RescheduleAbsolute`, does NOT call `TriggerWindowNow`, does NOT call `ResetWindowOffset`. The only API touched is the read-only `GetNextCeAnchor`. |
| **L2CAP CID semantics** | Not touched. Defer is upstream of L2CAP fragmentation (`ble-bb-manager.cc:843-877` runs unchanged when the deferred `sendUnicast` finally fires). |

The wait the relay does between `sendUnicast` arrival and LM Enqueue is application-layer / host-stack-internal scheduling — BLE Core Spec Vol 6 Pt B §4.5 constrains LL anchor placement (when CEs fire), not host-side TX-queue arrival timing. A real Zephyr/Nordic stack maps this to a host-side or HCI-host TX gate. The architect brief's spec-compliance section makes this argument and we adopt it verbatim.

The fail-safe `defer_delay > 0.9 × CI` cap prevents the rare overshoot case where the estimated next-anchor gets crossed by a later PDU arrival, which would otherwise push the deferred PDU to anchor+1 (a baseline regression to 2× CI per leg). The cap bounds worst case at the baseline uniform[S, CI].

### Default-off byte-identity claim

When `--deferRelay=off` (default), `MaybeDeferUnicast` returns at the first conditional and calls `m_tx.sendUnicast(nextHop, pkt)` synchronously — identical control flow and timing to today's `m_tx.sendUnicast(nextHop, pkt)` at the original line 569. The CLI knob is the gate; no flag in source-of-truth source files except in the `MaybeDeferUnicast` body.

Verification: snapshot diff `ble-suite-rtc --tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --videoAlign=firstHop --deferRelay=off --seed=1` against the AAS+AVS-on TC10 baseline (`audio_p99 ≈ 12.0`, `video_p99 ≈ 22.0` per the AVS-shipping finding). Expected: byte-identical RTC_RESULT line.

### Telemetry

**Only metric definitions; no expected numbers.** (Coder does not own predicted-Δ.)

The reused `ble-suite-rtc.cc` already prints raw audio and video OWD samples and per-flow p50/p95/p99 (added in AAS finding). DEFER does not add a new latency metric — we reuse those.

New instrumentation gated on `--deferRelay=on`:
- `DEFER_TRACE seq=<seq> nextHop=<id> now_us=<t> anchor_us=<t_next> defer_us=<delay> path=<deferred|fallthrough> reason=<no_pending|past|cap|ok>`
   Per-relay-forward stdout line. `path=fallthrough` and `reason=*` capture which fail-safe gate fired; `path=deferred` and `reason=ok` capture a successful defer.

Telemetry rationale: the trace lets the analyst sanity-check that `path=deferred` fires for ≥80% of relay forwards at AAS+AVS-on / TC26 H=5 / CI=15 (anchor cadence is regular post-AAS+AVS). An anomalously high fallthrough rate would be a smoking gun for a misconception in the design.

The metric the analyst cares about (per the architect brief and master round driver) is paired Δ on `video_p99_ms`, `audio_p99_ms`, `video_p50_ms`, `audio_p50_ms`, `video_pdr`, `audio_pdr`. Tester pipeline computes these from the raw-sample outputs that AAS+AVS already emit. DEFER reuses this without modification.

## Predicate-binding ≠ Δ check (CRAR symbolic-metric-diff)

Per the architect brief's CRAR symbolic-state-diff:

- **Baseline per-leg wait at relay i**: `wait_i ~ Uniform[S, CI]` per BLE Core Spec Vol 6 Pt B §4.5 (asynchronous PDU arrival at relay-i, uniform on the inter-CE interval).
   Mean: `(S + CI) / 2 = (slotStep + CI) / 2`. With CI=15 ms and `slotStep ≈ 7.5 ms` (chain at maxPeers=1 effectively), mean ≈ 11.25 ms.
   Tail (p99): heavy at CI = 15 ms.
- **DEFER-RELAY per-leg wait at relay i**: `wait_i = defer_pad ≈ 200 µs` deterministic when the defer fires; equal to baseline uniform[S, CI] when fail-safe gates fall through.
   Mean: ≈ `defer_pad + (fail-safe-fallthrough-rate × baseline-mean)`.
   Tail: collapses toward `defer_pad` since the upper Uniform tail is removed by the explicit defer.

Per-leg Δ (mean): `defer_pad − (S + CI) / 2 ≈ 0.2 − 11.25 ≈ −11.05` ms.
Per-leg Δ (tail): `defer_pad − CI ≈ 0.2 − 15 ≈ −14.8` ms.
Compounded across H−1 = 4 downstream relays at TC26 H=5: 4× the per-leg deltas.

**Critically: this is NOT a mod-CI identity.** The Class-1 mod-CI back-solve identity (`target_offset ≡ next_anchor − current_anchor (mod CI)`) collapses any anchor-shift to a metric-equivalent identity transform. DEFER-RELAY does NOT shift any anchor — we leave `m_nextWindow` untouched, `RescheduleAbsolute` is unused. The state being changed is `t_dequeue` (the LM-Enqueue moment, which is real-time, NOT taken mod-CI). The transformation `t_dequeue = max(now + ε, t_next_anchor − defer_pad)` is not invariant under mod-CI folding. Per the CRAR symbolic-state-diff criterion, this is a real, non-identity transformation.

`metric(installed) − metric(baseline) ≠ 0` symbolically: per-leg p99 wait reduces from CI to defer_pad (when defer fires), compounded across 4 downstream hops; OWD = Σ per-leg waits + air-time + AOMDV jitter, so the wait reduction projects directly to OWD reduction at the metric grain. Real, non-zero, non-identity Δ.

## TC10 no-regression plan

TC10 H=3, CI=15, deterministic regime, n_effective=1 per the AAS finding. With AAS+AVS-on, TC10 baseline is `audio_p99 ≈ 12.0`, `video_p99 ≈ 22.0`, `audio_pdr=100%`, `video_pdr=100%`.

Plan:
- `--tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --videoAlign=firstHop --deferRelay=off --seed=1` → must match AAS+AVS-on TC10 baseline byte-identically (gating invariant).
- `--tc=10 ... --deferRelay=on --seed=1` → expected direction: improvement on audio_p99 / video_p99 from the 2 downstream-relay hops (H=3 → H−1=2 downstream hops). PDR must stay 100% (defer is bounded; no overshoot).
- TC10 deterministic regime means defer either matches or improves; can't worsen because the fail-safe cap forces fallthrough on overshoot. No PDR risk.

## TC26 master primary plan

`--tc=26 --hops=5 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --videoAlign=firstHop --deferRelay={off,on}` paired n=20 seeds. Tester pipeline computes paired Δ on video_p99 / audio_p99 / video_p50 / audio_p50 / video_pdr / audio_pdr. Coder hands this to tester; tester reports raw numbers; analyst verdicts MATCH/MISMATCH/NOISE against the redacted theoretician's prediction (which the coder doesn't see).

## Composes with AAS + AVS

- AAS attacks W_1_audio (source audio emission anchored to source-LM CE).
- AVS attacks W_1_video (source video emission anchored to source-LM CE).
- DEFER-RELAY attacks W_2..W_H (relay-side per-leg wait at each downstream connection).

All three operate at distinct stages: AAS/AVS at the source application timer; DEFER at the relay engine forward path. Shared state: only `BleNode::GetNextOutboundCeAnchor` (read-only). No mutual mutation of LM state. Composes additively at master primary baseline = AAS+AVS-on.

## HWY interaction (out of scope)

DEFER-RELAY assumes the AAS+AVS-on chain regime with baseline CI=15 ms and AOMDV. HWY-MODPORT compresses CI and adds CIS cascade; chain regimes regress with HWY (per the round-6 HWY postmortem chain bound). DEFER-RELAY does NOT combine with HWY; the master primary regime explicitly forbids HWY at chain. Tertiary random-topo regime check is non-regression only and out-of-scope for this Phase-2 measurement (per architect brief § "Random-topo regime out-of-scope" + § "Test scenario").

## Audio-PDR coupling check (HWY postmortem r=0.93 invariant)

DEFER does NOT compress path CI; CI=15 stays unchanged. The `path_CI ≥ 2 × max(audio_period, video_period)` invariant (HWY-postmortem) is preserved by construction. Audio PDR safety is not threatened.

## Audio-video queue-coupling check (FEC postmortem r=0.93)

DEFER does NOT inflate PDU rate. We reschedule the same PDUs in time, not generate more. The FEC-postmortem r=0.93 audio-video queue-coupling regime (which fires on video-PDU-rate inflation) does not activate. Per the architect brief explicit clearance.

## Path-independence requirement (FEC postmortem)

DEFER is per-leg autonomous at each relay on the single chain path. No path-diversity assumption (FEC-class). Architect-flagged calibration delta accepted.

## Risks the reviewer should look at hardest

1. **Default-off byte-identity.** The single critical gating invariant. The `MaybeDeferUnicast` function MUST early-return to legacy `m_tx.sendUnicast` when `deferRelay==false`. Reviewer should verify there is no observable side-effect path in the off branch (e.g., no logging, no cache state mutation). Phase 2 implementation will encode this as: the off branch is `m_tx.sendUnicast(nextHop, pkt); return;` as the FIRST statement.
2. **Fail-safe gate correctness.** The 0.9×CI cap is a hard bound; reviewer should verify `defer_delay > 0.9 × CI_us` triggers fallthrough even when `defer_delay < 0` (negative arithmetic on the unsigned cap could mis-fire). Phase 2 implementation will compare on a signed `int64_t` to avoid this class of bug.
3. **Cross-LM read scope.** Architect brief listed this as load-bearing risk #1. We have already verified the accessor is per-peer LM scoped (PRESENT verdict above). Reviewer cross-check: read `BleNode.h:747-761` and `ble-link-manager.cc:730-740` and confirm.
4. **Hook-point breadth.** Only `:569` (data forward) is hooked. Reviewer should verify `:121` (RREQ flood), `:154` (RREP forward), `:461` (RREP back-route), `:594` (CI-reduce forward), `:637`/`:682` (other RREP paths) are NOT hooked. Control-plane defer would inject discovery-time latency that distorts the data-plane measurement.
5. **Unit conversion.** `defer_pad` is in microseconds; `CI` is in `connIntervalUnits` (1.25 ms units). The cap conversion is `0.9 × connIntervalUnits × 1250 µs`. Off-by-thousand bug class.
6. **AOMDV path-flap interaction.** AOMDV may switch primary next-hop mid-stream. When it switches, the `nextHop` in the `MaybeDeferUnicast` closure is the OLD primary; if AOMDV invalidates the route in the meantime, `sendUnicast` can fail. This is also baseline behavior (today's RREQ-following code does the same), so no regression — but reviewer should confirm the closure's `nextHop` capture is by-value and the closure is robust to mid-defer route invalidation. Phase 2 implementation will capture by value.

## Estimated cost

Refined from architect's "low-med ~100-200 LOC, 2-3 files" — accessor scope verified PRESENT means we save the contingency:
- 5 files touched (BleConfig.h, AodvNodeEngine.{h,cc}, BleNode.h, ble-suite-rtc.cc).
- ≈ 80-130 LOC total.
- No new tests required; `ble-suite-rtc` TC10 + TC26 cover the regime; tester reuses existing paired-seeds pipeline.

## Open questions for master

None. The architect brief and theoretician redacted prediction together specify the design; the accessor scope is verified PRESENT; spec-compliance argument is composed. Ready for spec-methodology-reviewer Pass 0.

## Sequence of changes (Phase 2, gated by Pass 0 PASS)

- [x] **Step 1/5**: Add `deferRelay` and `deferPadUs` fields to `BleConfig.h`. Build clean. Commit `c5c826f86`. Byte-identity at `--deferRelay=off` for TC10/TC26/TC11 verified.
- [x] **Step 2/5**: Extend `AodvNodeEngine::Config` with `deferRelay`, `deferPadUs`. Declare `MaybeDeferUnicast`. Build clean. Commit `3d496220f`.
- [x] **Step 3/5**: Implement `MaybeDeferUnicast` with FIRST-statement default-off early return; full defer logic + three fail-safe gates (no-LM / past-target / 0.9×CI cap). Helper uncalled at this commit. Build clean. Commit `eeaa18685`. **DEVIATION FROM PHASE 1 PLAN**: instead of calling `BleNode::GetInstance(self)->GetNextOutboundCeAnchor(nextHop)` directly inside the engine (Phase 1 plan §"Hook point" line 62), the call routes through a new `NodeTransport::getNextOutboundCeAnchor` callback that the wiring layer (`BleNode::BuildEngineTransport`) populates with a closure delegating to `BleNode::GetNextOutboundCeAnchor`. Reason: including `BleNode.h` from `AodvNodeEngine.cc` pulls in `ns3::NetDeviceContainer` / `ns3::NodeContainer` types that the protocol TU does not currently see, breaking the build. Mechanism preserved verbatim (read-only delegation to the architect-named accessor); architectural boundary preserved (NodeTransport seam is the existing pattern, matching `peerNextHop`).
- [x] **Step 4/5**: Hook `MaybeDeferUnicast` at the single data-forward call site in `AodvNodeEngine::HandleData` (replaced `m_tx.sendUnicast(nextHop, pkt)` with `MaybeDeferUnicast(nextHop, pkt)`). Build clean. Commit `06ab09649`. Byte-identity verified (default-off shorts to verbatim `sendUnicast`).
- [x] **Step 5/5**: Add `--deferRelay={off,on}` / `--deferPadUs=<int>` CLI flags to `ble-suite-rtc.cc`. Validate values. Assign into `s_ble.deferRelay`/`s_ble.deferPadUs` in `CommonSetup`. Plumb `m_ble.{deferRelay,deferPadUs}` into `AodvNodeEngine::Config` in `BleNode::CreateRoutingEngine` (both AODV/AOMDV and CLUSTER substrate paths). Build clean. Commit `39a51c7be`. Byte-identity verified.
- [x] **Step 6 (smoke counters)**: Add `AodvNodeEngine::DeferCounters` (total/deferred/fallthroughNoLm/fallthroughPast/fallthroughCap). Process-wide static. Counter writes STRICTLY inside the `deferRelay==true` branch so off-path remains side-effect-free (Pass-0 invariant preserved). `ble-suite-rtc.cc` resets counters per run and emits `DEFER_COUNT` line after RTC_RESULT when `--deferRelay=on`. Build clean. Commit `b153edab5`. Byte-identity verified.
- [x] **Smoke at `--deferRelay=on`**:
  - TC10 H=3 single-seed: build PASS; `RTC_RESULT` parses; `DEFER_COUNT total=1622 deferred=1622 fallthroughNoLm=0 fallthroughPast=0 fallthroughCap=0 deferPadUs=200`. 100% defer rate.
  - TC26 H=5 single-seed: build PASS; `RTC_RESULT` parses; `DEFER_COUNT total=7688 deferred=7688 fallthroughNoLm=0 fallthroughPast=0 fallthroughCap=0 deferPadUs=200`. 100% defer rate.
  - Raw p99 numbers reported in Phase 2 report; coder does NOT compare to baseline (data-analyst territory).
- [x] **PASS turn** → `git status --porcelain` clean → PASS verdict to master.

## Harness fix discovered during Phase 2

The DEFER worktree was created via `git worktree add` from a bare clone; the `scratch/biri-biri` symlink that wires the biri-biri test targets into ns-3's CMake build is gitignored (per `scratch/.gitignore`) and so was not copied at worktree creation. Without it, `./ns3 build` produces zero biri-biri executables (no link errors — just silently skipped targets). Fix at the start of Phase 2: `cd scratch && ln -s ../biri-biri biri-biri && ../ns3 configure`. Documented in the Phase 2 report for the next worktree set-up procedure.
