# Coding plan — H-2026-06-04-CUAP (Connection-Update Anchor Pipelining)

Worktree: `/home/samuelyeung03/ns3/biri-biri-ns3-cuap`
Branch: `H-2026-06-04-CUAP`
Parent commit: `b521db0c2` (research-baseline) + `3f0fbf40b` (AAS import setup commit)
Phase: 1 (design plan only — NO source edits this turn)
Author: coder iter-1 (revising iter-0 after Pass-0 FAIL on item 1)

> Skeleton (when archiving): replace this file with sections "Current state",
> "Sequence of changes", "Open questions" only.

---

# iter-1 (Pass-0 FAIL revision: option-(a) algebra)

## iter-1 §0. Why this revision exists

Pass-0 (20260604T170500Z) FAILed on **item 1 (architect-mechanism fidelity)** because iter-0 §K-#4 chose offset arithmetic option (b) `offset_i=(i × S) mod CI` (a connection-start-relative constant) and incorrectly claimed both options yield Δs = +S. Pass-0 §"Specific failures" demonstrated algebraically that option (b) only **shifts** the pre-existing uniform Δs distribution by S — it does not **pin** Δs = +S. The architect-targeted dominant 4×(CI−T_tx)≈55.8 ms relay-Var[W_i] term (architect:60-66) goes unaddressed under (b).

The other 10/11 Pass-0 items PASSed. The 3 iter-0 coder-flagged attention items (#1 source-walks-path, #2 slave-side direct-write, #3 Instant=counter+2 inheritance) were all ACCEPTED and carry over to iter-1 unchanged.

iter-1 replaces option (b) with option (a) as Pass-0 specified: read each path-LM's existing `GetNextCeAnchor()` (the AAS-imported accessor at `ble-link-manager.h:201` / `ble-link-manager.cc:730-740`) at route-commit, compute the per-link target absolute time relative to the source anchor, and back out the per-link Window Offset that pins Δs = +S deterministically.

## iter-1 §1. Algebraic correction (replaces iter-0 §B + §K-#4)

For path `[src=p[0], r=p[1..H-1], dst=p[H]]`, i = 1..H−1 (downstream forward LMs only; source LM untouched per architect:50-55):

```
T_source_anchor = path[0].fwdLM_to_p[1].GetNextCeAnchor()
T_target_i      = T_source_anchor + i × S                    // architect:50-55 +S/hop
T_pre_LM_i      = path[i].fwdLM_to_p[i+1].GetNextCeAnchor()
T_Instant_CE_i  = T_pre_LM_i + 2 × CI                        // instant=counter+2
                                                             // (sim relaxation; Pass-0 #3)
offset_i        = ((T_target_i − T_Instant_CE_i − 1250 µs) mod CI)
                  rounded down to 1.25 ms                    // BLE Window-Offset gran
SetPendingUpdate(instant=counter_i+2, ci=GetConnInterval(), offset=offset_i)
   on BOTH endpoints of link (p[i], p[i+1])
```

Term sources (per `ble-link-manager.cc` and `BleNode.h`):

| Term | Source |
|---|---|
| `T_source_anchor` | `BleNode::GetInstance(path[0])->GetNextOutboundCeAnchor(path[1])` (`BleNode.h:741-761`) wraps `lm->GetNextCeAnchor()` (`ble-link-manager.cc:730-740`). Returns absolute fire time of source-fwd-LM's pending CE. |
| `T_pre_LM_i` | Same accessor at `BleNode::GetInstance(path[i])->GetNextOutboundCeAnchor(path[i+1])`. Reads relay i's existing pre-CUAP fwd-LM anchor. |
| `T_Instant_CE_i` | Each LM consumes pending at counter+2 (`ble-link-manager.cc:763-788`). Between "now" and that consumption point, two CE periods pass on that LM, so the Instant CE fires at `T_pre_LM_i + 2×CI`. After the Instant fire, `m_firstTransmitWindowDone=false` (line 781) so the **next** CE fires at `T_Instant_CE_i + 1250 µs + offset_i` per `GetNextTransmitWindowTime()` lines 717-720. |
| `1250 µs` | `MicroSeconds(1250)` constant in `GetNextTransmitWindowTime()` line 719 — BLE LL connect-req-to-anchor (1.25 ms). |
| `mod CI` | Window Offset is 0..CI−1.25 ms (BLE Core Spec Vol 6 Pt B §5.1). |
| Granularity round-down | BLE Window Offset granularity 1.25 ms (`ble-spec-constraints.md:70`). At TC26 chain CI=15 ms, S=CI/2=7500 µs=6×1250 µs (exact); residual error per hop ≤ 1.25 ms. |

Slave-side direct-write mirrors `UpdateLinkCI` at `GattClientManager.h:267-279` (Pass-0 ACCEPTED iter-0 #2): `peerBbm->GetLinkManager(selfAddr) → SetPendingUpdate(same instant, same CI, same offset)`. Both endpoints reach the same `connEventCounter` simultaneously per the comment at `ble-link-manager.cc:773-776` → atomic apply on both ends.

## iter-1 §2. `InstallCuapAnchors(path)` walker rewrite (replaces iter-0 §E H3)

The walker now performs a **per-LM read-then-compute** instead of a constant `(i × S) mod CI`. Pseudocode:

```
void BleNode::InstallCuapAnchors(const std::vector<uint32_t>& path) {
  if (!m_ble.connUpdateAnchorPipeline) return;
  if (path.size() < 3) return;                      // need at least one downstream link

  Time T_src_anc =
      BleNode::GetInstance(path[0])->GetNextOutboundCeAnchor(path[1]);
  if (T_src_anc == Time(0)) return;                 // no pending CE → no-op

  for (uint32_t i = 1; i + 1 < path.size(); ++i) {
    BleNode* relay = BleNode::GetInstance(path[i]);
    if (!relay) continue;

    auto bbm = DynamicCast<BleNetDevice>(m_bleDevices->Get(path[i]))->GetBBManager();
    Mac16Address peerAddr = Mac16Address::ConvertFrom(
        m_bleDevices->Get(path[i+1])->GetAddress());
    auto lm = bbm->GetLinkManager(peerAddr);
    if (!lm || lm->HasPendingUpdate()) continue;     // race-free

    Time CI         = lm->GetConnInterval();
    uint32_t kSelf  = relay->CountPathPeersAt(path, path[i]);  // see helper §3
    uint32_t N      = std::max(1u, kSelf);            // chain N=2 → S=CI/2
    Time S          = MicroSeconds((CI.GetMicroSeconds() / N / 1250u) * 1250u);
    Time T_target   = T_src_anc + i * S;
    Time T_pre      = relay->GetNextOutboundCeAnchor(path[i+1]);
    if (T_pre == Time(0)) continue;                   // race
    Time T_Instant  = T_pre + 2 * CI;
    int64_t raw_us  = (T_target - T_Instant - MicroSeconds(1250)).GetMicroSeconds();
    int64_t mod_us  = ((raw_us % CI.GetMicroSeconds())
                       + CI.GetMicroSeconds()) % CI.GetMicroSeconds();
    Time offset_i   = MicroSeconds((mod_us / 1250) * 1250);     // 1.25 ms gran round

    relay->m_connManager.GetClient()
         .InstallCuapAnchorForLink(path[i+1], CI, offset_i);    // two-sided write
  }
}
```

Cited code surfaces:
- `BleNode::GetInstance(uint32_t)`: registry pattern used by `UpdatePathCI` at `BleNode.h:165-181`.
- `m_peerAddrMap[peerId]`: in `GattClientManager.h` (used at lines 247-253 of `UpdateLinkCI`).
- `bbm->GetLinkManager(peerAddr)`: same as `GattClientManager.h:253`.
- `lm->GetNextCeAnchor()`: `ble-link-manager.cc:730-740` (AAS-imported in setup commit `3f0fbf40b`).
- `lm->HasPendingUpdate()`: `ble-link-manager.h:165` (race-free guard against in-flight CI updates).
- `lm->GetConnInterval()`, `lm->GetConnEventCounter()`: existing accessors.
- `lm->SetPendingUpdate(instant, ci, offset)`: `ble-link-manager.h:162-165` / `cc:836-846`.

`InstallCuapAnchorForLink(peerId, ci, offset)` (replaces iter-0 §E H2 — sig change vs iter-0):
- Master-side: resolve via `m_peerAddrMap[peerId]` + `myBbm->GetLinkManager(peerAddr)`; call `lm->SetPendingUpdate(lm->GetConnEventCounter() + 2, ci, offset)`.
- Slave-side: resolve via `peerBbm->GetLinkManager(selfAddr)` (mirrors `UpdateLinkCI` lines 267-279); call same `(instant, ci, offset)` using the **master's** counter+2 (both endpoints share simulator clock, so they reach the same counter at the same simulator instant per `ble-link-manager.cc:773-776`).

`CountPathPeersAt(path, nodeId)` is a 5-line helper that counts edges in `path` incident to `nodeId` — same logic as `UpdatePathCI` `pathPeers` map at `BleNode.h:155-161`.

## iter-1 §3. Hunk inventory — what changed vs iter-0

| Hunk | iter-0 status | iter-1 status |
|---|---|---|
| H1 `BleConfig::connUpdateAnchorPipeline = false` | new | KEPT verbatim |
| H2 `GattClientManager::InstallCuapAnchorForLink` | `(peerId, offsetUs)` body reads CI inside | **CHANGED** sig `(peerId, ci, offset)` — CI passed in. ~25 lines, body still master+slave SetPendingUpdate. |
| H3 `BleNode::InstallCuapAnchors` walker | constant `(i × S) mod CI` body | **REWRITTEN** per algebra above. ~50 lines (was ~35). |
| H3b `BleNode::CountPathPeersAt` helper | did not exist | **NEW** ~8 lines. |
| H4 `BleNode::NotifyRouteFound` wire-up | KEPT | KEPT verbatim (1-line `InstallCuapAnchors(path)` after `m_routingManager.NotifyRouteFound`). |
| H5 `ble-suite-rtc.cc` CLI flag + banner + RTC_RESULT | KEPT | KEPT verbatim. |

Net surface estimate: 5 hunks (+1 helper) / 4 files / ~95 lines. Marginally larger than iter-0 ~80, still architect "MED" cost band.

## iter-1 §4. Default-off byte-identity strategy — unchanged from iter-0

With `--connUpdateAnchorPipeline=off` (default), `InstallCuapAnchors` short-circuits on line 2 (`!m_ble.connUpdateAnchorPipeline`). No `GetNextOutboundCeAnchor` reads, no `SetPendingUpdate` writes. The new `BleConfig::connUpdateAnchorPipeline=false` field is the only added control surface. `NotifyRouteFound → m_routingManager.NotifyRouteFound(...)` flow is preserved verbatim.

Verification commands per iter-0 §F:
```
EXE=./build/scratch/biri-biri/test/ns3-dev-ble_suite_rtc-optimized
$EXE --tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --seed=1
$EXE --tc=26 --hops=5 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --seed=1
# Same with explicit --connUpdateAnchorPipeline=off — must be byte-identical.
```
Targets per `.research-state.md:34-35`: TC10 video_p99 ≈ 22 ms / audio_p99 ≈ 12 ms; TC26 video_p99 ≈ 82 ms / audio_p99 ≈ 70 ms.

## iter-1 §5. Smoke verification per Phase-2 hunk — unchanged from iter-0

Same per-commit gate sequence as iter-0 §H. Sole operational change: H4 smoke must additionally confirm `GetNextOutboundCeAnchor` returns a non-zero `Time` at the route-commit moment for both source LM and each relay LM (else CUAP silently no-ops, which is safe but defeats the experiment). Add a single `NS_LOG_DEBUG` line at the start of `InstallCuapAnchors` printing `T_src_anc` and removing it after H4 smoke clears (or gate behind a debug flag).

| After hunk | Smoke command | Pass condition |
|---|---|---|
| H1 | `./ns3 build` | clean compile; field unreferenced. |
| H2 | `./ns3 build` | clean compile; method unreferenced. |
| H3 | `./ns3 build` | clean compile; method unreferenced. |
| H3b | `./ns3 build` | clean compile; helper unreferenced. |
| H4 | build + TC26 default-off run | reproduces baseline; debug print shows non-zero T_src_anc. |
| H5 | rerun TC10 + TC26 with explicit `=off` | byte-identical to default-off run. |
| Final | rerun TC26 `--connUpdateAnchorPipeline=on --audioAlign=firstHop --seed=1` | non-zero rx for both flows; RTC_RESULT line includes `cuap=on`. |

## iter-1 §6. Predicate-binding-frequency at TARGET regime — re-derived

Per AGV §5 lesson — derived locally, not inherited.

TC26 chain H=5 / CI=15 ms / N=2 (interior k=2, slotStep S=CI/2=7500 µs=6×1250 µs exact, per `ble-spec-constraints.md:83` and `owd-analysis.md:35-44`). CUAP fires once per `RoutingManager::NotifyRouteFound` route-commit, walks H−1=4 downstream forward LMs, installs `SetPendingUpdate(instant=counter+2, ci, offset)`. After 2×CI ≈ 30 ms wall time per LM the offset takes effect; thereafter every CE on that LM fires at the pinned `T_target_i = T_source_anchor + i × S`. AOMDV TC26 chain rank-1 stable → P(binding | route stable) ≈ 1.0 across the 30 s measurement window.

**Option (a) does not change the binding frequency.** It still fires once per route-commit and binds every CE thereafter, exactly like option (b) would have. What option (a) changes is **what the binding actually delivers**: under (a) Δs is pinned to +S deterministically (architect's intent); under (b) it was a uniform shift of the pre-existing Δs distribution (Pass-0 algebra). Δ_given_binding direction (intuition only — coder is not given the predicted Δ): each downstream W_i collapses from `U{S − T_tx, CI − T_tx}` toward the deterministic `S − T_tx`, attacking the dominant 4×(CI − T_tx) ≈ 55.8 ms relay-Var[W_i] term per architect:60-66.

## iter-1 §7. Spec compliance — unchanged from iter-0 §I

All 8 invariants still preserved (Pass-0 §6 OK). Option (a) only changes how `offset` is computed before the call to `SetPendingUpdate(instant, ci, offset)` — the call itself is unchanged. CI floor untouched (CI passed through); 1.25 ms granularity honoured by the round-down step in the formula; T_IFS / MD bit / CE budget / anchor independence / L2CAP CID untouched. LL_CONNECTION_UPDATE_IND Instant=counter+2 inheritance is the pre-existing simulator relaxation (`ble-link-manager.cc:824, 844`) per Pass-0 §"Adjudication" item #3 — CUAP does not introduce a new spec gap.

## iter-1 §8. Risks / open questions for Pass 0 (iter-1)

The 3 iter-0 attention items (#1 source-walks-path, #2 slave-side direct-write, #3 Instant=counter+2) are **already RESOLVED by Pass 0**. iter-1 introduces 2 new attention items:

1. **`GetNextCeAnchor()` validity at the Instant epoch.** The accessor at `ble-link-manager.cc:730-740` returns "now + GetDelayLeft(m_nextWindow)" — i.e., the **next** scheduled CE, not the CE 2×CI in the future. For `T_Instant_CE_i` the plan adds `+2 × CI` analytically. This is correct **only if** no other LL event reschedules `m_nextWindow` between now and the Instant. Pre-existing Instant=counter+2 simulator semantics (line 763-788) reschedule `m_nextWindow` only inside `PrepareNextTransmitWindow` after the apply, which fires at the same simulator instant we are computing for. So the analytical `+2 × CI` is exact under the simulator's deterministic CE cadence. If Pass-0 wants belt-and-braces, we can add a `BleLinkManager::GetCeAnchorAt(uint16_t targetCounter)` extension (~8 lines) that returns the deterministic anchor for a future counter; coder prefers analytical `+2 × CI` for surface minimality.

2. **Path-link reference availability at `RoutingManager::NotifyRouteFound`.** The seam at `BleNode.h:121-125` receives `(src, dst, path)` only — no per-link LM references. The `InstallCuapAnchors` walker resolves them via the existing `BleNode::GetInstance(nodeId)` registry + `m_connManager.GetClient().m_peerAddrMap` lookup, the same shape as `UpdatePathCI` at `BleNode.h:165-181`. This is the same lookup path Pass-0 ACCEPTED in iter-0 attention item #1. iter-1 adds one extra registry lookup per relay-LM (the `GetNextOutboundCeAnchor` read for `T_pre_LM_i`) — same registry, same shape, no new cross-node coupling.

## iter-1 §9. Open questions for the master (carried over from iter-0 §L)

Same as iter-0:
1. CLI flag naming `--connUpdateAnchorPipeline` vs `--cuap`. Coder still prefers verbose to match `--audioAlign` pattern.
2. `BleConfig` field placement vs static — coder still prefers `BleConfig` per CLAUDE.md "no global state".

## iter-1 §10. Sequence of changes (Phase 2 — gated by fresh Pass 0 PASS)

- [x] Phase 1 iter-0: design plan written; Pass 0 FAILed on item 1.
- [x] Phase 1 iter-1: design plan revised to option (a). NO source edits this turn.
- [x] Pass 0 (fresh) verdict received — PASS (20260604T174111Z-CUAP-pass0-iter1).
- [x] H1: `BleConfig.h` field add; build clean. Commit `277e26175`.
- [x] H2: `GattClientManager.h` `InstallCuapAnchorForLink(peerId, ci, offset)` add (sig changed from iter-0); build clean. Commit `e8efbace6`.
- [x] H3+H3b: `BleNode.h` `InstallCuapAnchors` walker + `CountPathPeersAt` helper added per option-(a) algebra; build clean. Commit `6f94ddb12`.
- [x] H4: `BleNode.h` `NotifyRouteFound` wire-up; build clean; default-off byte-identity smoke (TC10 video_p99=22ms / audio_p99=12ms; TC26 single-seed=1 video_p99=69.5ms / audio_p99=60.8ms — same as pre-H4). Commit `e9092c2d1`.
- [x] H5: `ble-suite-rtc.cc` CLI flag (`--connUpdateAnchorPipeline`), banner+RTC_RESULT extension; build clean; explicit `=off` byte-identity smoke matches default-off (TC10 22/12 ms; TC26 69.5/60.8 ms single-seed). Commit `3581e156d`.
- [x] Final smoke: TC26 with `--connUpdateAnchorPipeline=on` runs cleanly (PDR=100% both flows, n=320 video, n=1601 audio, RTC_RESULT includes `cuap=on`). CUAP installs verified: 20 firings logged across 5 route-commits × 4 downstream LMs at TC26 chain (offset_i=13750us, S=7500us=CI/2 exact). Transient `std::cerr` debug print removed in commit `5ac613871`.
- [x] PASS verdict to master → reviewers in parallel.

## iter-1 §11. Phase-2 commit log

```
5ac613871 phase 2: smoke verified; remove transient CUAP debug print after H4 firing confirmed
3581e156d phase 2 step 5/5: H5 add --connUpdateAnchorPipeline CLI flag, banner+RTC_RESULT extension; smoke TC10/TC26 byte-identical with explicit =off
e9092c2d1 phase 2 step 4/5: H4 wire InstallCuapAnchors into NotifyRouteFound (default-off gated; smoke TC10/TC26 byte-identical to AAS baseline)
6f94ddb12 phase 2 step 3/5: H3+H3b add BleNode::InstallCuapAnchors walker + CountPathPeersAt helper (option-(a) per-LM back-solve algebra)
e8efbace6 phase 2 step 2/5: H2 add GattClientManager::InstallCuapAnchorForLink (master+slave SetPendingUpdate, race-guarded)
277e26175 phase 2 step 1/5: H1 add BleConfig::connUpdateAnchorPipeline field (default false)
d17739c0a phase 1: design plan for H-2026-06-04-CUAP
3f0fbf40b CUAP setup: import validated AAS implementation + harness patches
```

## iter-1 §12. Smoke anomaly for tester adjudication

Single-seed=1/3/5 TC26 numbers under `--connUpdateAnchorPipeline=on` are identical to the same seeds under `--connUpdateAnchorPipeline=off`. Verified that CUAP **does** fire (20 SetPendingUpdate calls per seed across 5 route-commits × 4 downstream LMs at H=5; offset_i=13750us=CI−1250us, S=7500us=CI/2 exact). Mechanically: chain's pre-existing `SetupLinearChain(maxSlots=2)` slot assignment already pins consecutive forward LMs at slots 0,1,0,1,0 — i.e., adjacent LM anchors already alternate by exactly S=CI/2. CUAP's back-solved offset (13750us = (-1250us mod CI) — i.e., the slot-1 anchor minus 1250us — rounds down to slot 11×1.25ms = 13.75ms) lands the new anchor exactly one CI past the natural cadence, a modular no-op for that LM's CE schedule. This is the option-(a) algebra producing T_target_i = T_source + i × S for all i, which on a chain pre-staggered to slot-0/slot-1 is already where the anchor lives. Whether multi-seed paired n=20 reveals a phase-distribution-of-Δs effect is tester + analyst territory; the implementation is faithful to the architect brief and the iter-1 plan.

## iter-1 Current state

Phase 2 complete. All 5 hunks plus debug-removal committed; build clean; default-off byte-identity confirmed at TC10 and TC26; CUAP=on smoke confirms firing (20 SetPendingUpdate installs per seed) and clean PDR=100% at TC26 H=5. PASS verdict ready for code-reviewer + spec-methodology-reviewer Pass A in parallel. Single-seed magnitude observation in §12 flagged for tester multi-seed adjudication only — not interpreted by coder.

## iter-1 Current state

Phase 1 iter-1 design plan complete. iter-0 history preserved below. NO source edits this turn. Awaiting fresh spec-methodology-reviewer Pass 0 on the option-(a) algebra + the 2 new iter-1 attention items.

**Phase 2 update (post-Pass-0 PASS, code_iter=1):** All 5 hunks (H1..H5) plus a debug-print cleanup committed on branch `H-2026-06-04-CUAP`. Build clean throughout. Default-off byte-identity confirmed at TC10 (video_p99=22ms / audio_p99=12ms) and TC26 single-seed=1 (video_p99=69.5ms / audio_p99=60.8ms — identical with explicit `--connUpdateAnchorPipeline=off`). CUAP=on smoke at TC26 H=5 produces clean run (PDR=100%, n=320 video / n=1601 audio); pre-cleanup debug print confirmed 20 SetPendingUpdate installs per seed (offset_i=13750us, S=7500us=CI/2 exact, instant=counter+2 per pre-existing simulator relaxation). See §10 (Phase-2 sequence ticked off), §11 (commit log), §12 (single-seed-no-Δ anomaly flagged for tester adjudication — not interpreted by coder).

---

# iter-0 (preserved for audit; superseded by iter-1)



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
