# coder coding_plan — HWY-MODPORT (round 5)

> **Per-hypothesis variant.** Reset to skeleton on archive.
>
> Living plan for the HWY-MODPORT hypothesis. Master reads this any time
> to see where the coder is. Updated every turn.

## Hypothesis identity

- ID: `HWY-MODPORT`
- Phase: **2 — implementation complete; awaits Pass A**
- Worktree: `/home/samuelyeung03/ns3/biri-biri-ns3-hwy`
- Branch: `H-2026-06-05-HWY` off `research-baseline` (b521db0c2)
- Architect brief: `/home/samuelyeung03/ns3/.claude/research/architect/reports/20260605T143747Z-HWY-MODPORT-round5.md`
- Pass 0 review: `/home/samuelyeung03/ns3/.claude/research/spec-methodology-reviewer/reports/20260605T151318Z-HWY-MODPORT-pass0.md` (PASS)

## Current state

- Phase 1 design plan PASSed Pass 0.
- Phase 2 implementation: 4 commits on top of the AVS setup-import commit. All 3 gaps + inverse RERR hook landed; all builds clean.
- Byte-identity at `--biribiri=false` on TC10 / TC26 / TC11 single-seed verified empty-diff after each gap commit and again at end.
- `--biribiri=true --postRouteCi=6` smoke run on TC10/TC26 returns parseable `RTC_RESULT` lines (audio/video p50/p95/p99 finite).
- Awaits Pass A (code-reviewer + spec-methodology-reviewer in parallel).

## Sequence of changes

- [x] Phase 1 — worktree setup + baseline build
- [x] Phase 1 — API readiness audit (`StartCig`, `BleConfig`, `AodvNodeEngine`, AOMDV path)
- [x] Phase 1 — design plan written
- [x] Phase 1 — spec-methodology-reviewer Pass 0 (PASS)
- [x] Phase 2 step 0 — setup commit cherry-picked from AVS `81ebd582c` → `3739118c0`
- [x] Phase 2 step 1/4 — Gap 1: `BleConfig::postRouteCiUnits → AodvNodeEngine::Config::postRouteCiUnits` at `BleNode::CreateRoutingEngine` (commit `279462eae`)
- [x] Phase 2 step 2/4 — Gap 2: `SendCiReduce` + `HandleRrep` highway hook (delayed-flush replaces immediate flush) + `HandleRerr` teardown firing (commit `3870c5a0f`)
- [x] Phase 2 step 3/4 — Gap 3: `BleNode::UpgradePathToCis(path)` + `DowngradePathFromCis(dst)` + callback wiring; idempotency via `m_cisHopKeys` + cached `m_highwayPath` (commit `80de84540`)
- [x] Phase 2 step 4/4 — harness: `--postRouteCi=N` CLI knob, default 0 (commit `3719e345d`)
- [x] Inverse RERR hook — folded into Gap 2 (engine fires `onPathTeardown(dst)`) + Gap 3 (BleNode walks cached path → `StopCig` + restore TX-window)
- [x] Build verified: `CXX=clang++-18 CC=clang-18 ./ns3 build` clean
- [x] Byte-identity smoke (`--biribiri=false`): TC10/TC26/TC11 single-seed, diff empty
- [x] `--biribiri=true --postRouteCi=6` smoke: TC10 + TC26 RTC_RESULT lines parse cleanly

## Open questions

(none — Pass-0 cleared all)


## Worktree setup result

- Worktree created via `git -C biri-biri-ns3 worktree add ../biri-biri-ns3-hwy -b H-2026-06-05-HWY research-baseline`. PASS.
- Clean baseline build (`CXX=clang++-18 CC=clang-18 ./ns3 configure --enable-examples` then `./ns3 build`): PASS, 1600 targets, no errors.
- **AAS-harness import: BLOCKED on cherry-pick**. The AAS branch `H-2026-06-03-AAS` has
  ZERO commits past `research-baseline` — the entire AAS state lives as uncommitted
  local edits in the AAS worktree (`git status` on AAS worktree shows 4 modified files,
  no commits). The architect's "cherry-pick the harness commits from `biri-biri-ns3-aas`"
  cannot be executed as written. The AVS worktree (commit `81ebd582c`) handled the
  same problem by importing the FULL AAS state in ONE setup commit, with the AAS audio
  pacer gated OFF by default (`g_audioAlign = "off"`) so byte-identity holds. **Plan**:
  Phase 2 step 0/M will be a setup commit `HWY setup: import AAS impl + harness patches`
  with the same shape as `81ebd582c` (4 files: `BleNode.h`, `ble-suite-rtc.cc`,
  `ble-link-manager.cc`, `ble-link-manager.h`). This is a hypothesis-vs-harness
  judgement call: the AAS pacer code is included as-is BUT with default `--audioAlign=off`,
  so on the byte-identity smoke arm it does nothing. This matches the AVS precedent and
  the master's own `round_state.md` guidance ("Round-5 winner gets a fresh worktree off
  `research-baseline` + AAS impl import"). If reviewer Pass 0 rules this is
  hypothesis-not-harness and must go through debugger first, coder will issue
  DESIGN-PLAN-REVISED.

## API readiness audit

### Q1 — does `BleConnectionClient` (modular) expose a CIS sub-event-install primitive at an arbitrary sub-offset within a CE?

**Verdict: PRESENT — at the `BleBBManager` layer, not at the modular client layer, but accessible via the same accessor path the existing modular code already uses.**

Evidence:
- `src/ble/model/ble-bb-manager.h:178` declares `void StartCig(Ptr<BleLinkManager> masterLm, Ptr<BleLinkManager> slaveLm, Time anchorTime, Time isoInterval)`.
- `src/ble/model/ble-bb-manager.cc:666–693` implements it — schedules a sub-event timer at `anchorTime - Now()` and recurs every `isoInterval`. This is the EXACT primitive legacy `UpgradePathToCis` calls at `my-ble-test.cc:1813`.
- `BleLinkManager::SetTransmitWindowSize(MicroSeconds(...))` is the matching window-size knob (legacy uses it at `my-ble-test.cc:1816–1817`).
- The modular `BleNode` already pierces through to BBM/LM directly: `BleNode::UpdateSlaveNonPathLinks` (`BleNode.h:204`) does `DynamicCast<BleNetDevice>(m_bleDevices->Get(nodeId))->GetBBManager()` and walks its LMs, calling `lm->SetConnInterval(...)` and `lm->RescheduleAbsolute(...)`. So accessing `bbm->StartCig(...)` from a new `BleNode::UpgradePathToCis(path)` method is consistent with established modular conventions; **no new method on `GattClientManager` and no new scheduler primitive are required**.
- The architect-named class `BleConnectionClient` does not exist on `research-baseline` — the modular naming is `ConnectionManager` + sub-managers `GattClientManager`/`GattServerManager`. The brief's API name is a stand-in; the modular orchestrator that performs the equivalent role is `BleNode` itself for path-level operations (matching `BleNode::UpdatePathCI` at `BleNode.h:150`).

**Implication for cost**: med (architect's lower bound holds). No new scheduler primitive, no new debugger task pre-queued. The 50–100 LOC architect estimate for "InstallCisSubevent" body collapses to ~30–50 LOC of `BleNode::UpgradePathToCis(path)` mirroring legacy 1748–1820 + a small idempotency map.

### Q2 — does AOMDV's alternate-path commit flow through the same `HandleRrep` discoveryCompleted branch as AODV?

**Verdict: YES — single hook covers both modes.**

Evidence:
- `biri-biri/src/protocol/AodvNodeEngine.cc:407–449`: the `if (m_tx.selfNodeId == hdr.GetSrc())` block handles BOTH modes. Lines 410–439 do AOMDV-specific multipath bookkeeping (set primary next hop, sync `m_aodvTable` from best AOMDV route). Lines 440–449 are mode-agnostic: `if (discoveryCompleted) { ... if (onRouteFound) onRouteFound(dst, BuildPath(dst)); }`.
- `BuildPath` (`AodvNodeEngine.cc:265–298`) walks `m_aodvTable` only — but on AOMDV that table was just synced from the best AOMDV route at lines 426–438, so `BuildPath` returns the AOMDV-primary path. This is the same consolidation legacy `my-ble-test.cc:3806` performs (`g_engines[i]->onRouteFound = ... UpgradePathToCis(i, dst)`).
- AOMDV alternate-path commits in legacy at `my-ble-test.cc:3743, 3806` flow through the SAME `g_engines[i]->onRouteFound` lambda — there is NO separate AOMDV-only commit hook in legacy that the modular path is missing. Architect Risks #2 is resolved.

**Implication**: one hook covers AODV + AOMDV. AOMDV will install the highway on the AOMDV-primary path only (the alternate path does NOT get a separate CIS upgrade). This matches legacy semantics.

### Q3 — does `BleConfig::postRouteCiUnits` flow into `acfg.postRouteCiUnits`?

**Verdict: GAP CONFIRMED.**

Evidence:
- `BleConfig.h:35` defines `uint32_t postRouteCiUnits = 0`.
- `AodvNodeEngine.h:26` defines `Config::postRouteCiUnits = 0`.
- `BleNode.h:359–366` (AODV/AOMDV branch) and `:374–384` (CLUSTER branch) build `acfg`/`cfg` but copy ONLY `connIntervalUnits`, `maxTtl`, `biriBiri`, `clmMax`, `mode` — NOT `postRouteCiUnits`. So the engine always sees `postRouteCiUnits = 0` and `HandleCiReduce` (`AodvNodeEngine.cc:573–595`) never fires its `onCiReduce` because the guard at line 580 evaluates false.

**Implication**: 1-line plumbing fix in two places.

### Q4 — `--biribiri=true` is currently a silent no-op on the modular path?

**Verdict: CONFIRMED.**

Evidence:
- `cfg.biriBiri = m_ble.biriBiri` is plumbed at `BleNode.h:362, 378`.
- `grep biriBiri biri-biri/src/protocol/AodvNodeEngine.cc` returns NOTHING. The engine never reads `m_cfg.biriBiri`. Architect's "silent no-op" claim verified.
- The flag `g_tcBiribiri` is a CLI-bound static in `ble-suite-rtc.cc:605` that propagates to `s_ble.biriBiri` at `:249`, but no downstream consumer fires on it.

**Note on naming**: the architect's brief uses `m_cfg.cis` and `BleConfig::cis` in places — the actual modular field is `biriBiri`. Coder will use the actual name throughout.

### Q5 — `NearestCoprimePrime` background-CI auto-derive — does it fire on the modular path?

**Verdict: NO — out of scope for HWY-MODPORT (legacy-only feature).**

Evidence:
- `BleConfig.h:38–39` documents the `NearestCoprimePrime(80, postRouteCiUnits)` auto-derive comment.
- `grep -rn NearestCoprimePrime biri-biri/src` returns nothing — the auto-derive lives only in `my-ble-test.cc`. The modular `BleNode::UpdatePathCI` accepts `bgCiUnits` directly and does not call it.
- HWY-MODPORT does NOT need to port the bg-CI logic. The brief says preserve legacy semantics for the highway only; the legacy `g_cisBgCiMult > 0` guard at `my-ble-test.cc:1830` is bg-side only and does not affect the path-CIS install. Architect Risks #4 is resolved by exclusion: bg-side coprime CI is a Round-5+ separate hypothesis if needed, not part of this port.

**Implication**: HWY-MODPORT installs only the *path-side* CIS upgrade and the CI-reduce TLV. Bg-side coprime CI logic is deliberately excluded; this matches the architect's "highway path links" framing in the brief.

### Q6 — TLV opcode collision

**Verdict: NO COLLISION.** `PKT_AODV_CI_REDUCE` is already an opcode (`AodvRouting.h` / `PacketTypes.h`); `AodvCiReduceHeader` is already serialised identically to legacy. The forwarder side `HandleCiReduce` at `AodvNodeEngine.cc:573–595` already exists. Confirmed in `grep`.

## Mechanism walk-through (load-bearing)

The legacy "highway" sequence at the source on route-discovery completion is:

1. **Optional** `SendAodvCiReduce(src, dst)` (`my-ble-test.cc:1453–1465`) — emit a CI-reduce TLV unicast along the new route. Each forwarder shrinks its incoming-link CI to `g_postRouteCiUnits` and forwards. Idempotent (set-not-add).
2. `UpgradePathToCis(src, dst)` (`my-ble-test.cc:1735–1820`) — install hop-staggered CIS sub-events along the path.
   - Compute `ciUnits = postRouteCiUnits ?: connIntervalUnits`, `cisWindowUs = ciUs/2 - 250`, `subOffsetUs = max(txWindowMs*1000+250, 250)` clamped by `ciUs/2`.
   - `hopSpacingUs = ciUs / numHops` (clamped to `cisWindowUs + 250`).
   - For each directed hop `(from, to)` along path, identify master/slave LMs, compute `anchorTime = Now() + subOffset + k*hopSpacing`, call `masterBbm->StartCig(masterLm, slaveLm, anchorTime, isoInterval)` and set both LMs' window size to `cisWindowUs`. Idempotent via `g_cisPath` map keyed by directed hop.
3. **Pending data flush is delayed** by `(hops+1) × CI` at `my-ble-test.cc:2110–2113` so the TLV reaches every relay before data flows.

The modular `HandleRrep` `discoveryCompleted` branch at `AodvNodeEngine.cc:440–449` already calls `onRouteFound(dst, path)` and immediately also calls `FlushPending`/`AomdvFlushPending` at lines 442–443. **The pending-flush delay** must be honored: after PASS-0, the coder will inject the highway emission BEFORE the flush, and the flush-with-delay (matching legacy) is the trickier half — see "Risks" below.

## Surface inventory

| File | Description (one-line) |
|---|---|
| `biri-biri/src/model/BleConfig.h` | No edit — `postRouteCiUnits` already exists at line 35. |
| `biri-biri/src/protocol/AodvNodeEngine.h` | Add `void SendCiReduce(uint32_t dst);` private method declaration. Add `std::function<void(uint32_t,const std::vector<uint32_t>&)> onPathInstall, onPathTeardown;` public callbacks. (Or extend the existing `RoutingEngine::onRouteFound` contract — coder will pick whichever survives Pass 0; favour onPathInstall as a separate callback so byte-identity at `--biribiri=false` is unambiguous.) |
| `biri-biri/src/protocol/AodvNodeEngine.cc` | Add `SendCiReduce` body (mirrors legacy 1453–1465). Hook into `HandleRrep` `discoveryCompleted` branch at line 440–449: when `m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0`, call `SendCiReduce(hdr.GetDst())` and `if (onPathInstall) onPathInstall(hdr.GetDst(), BuildPath(hdr.GetDst()))`. Hook into `HandleRerr` at `:467–485`: when route is invalidated, fire `if (onPathTeardown) onPathTeardown(hdr.GetUnreachDst(), <last known path>)`. |
| `biri-biri/src/mesh/BleNode.h` | (a) Plumb `acfg.postRouteCiUnits = m_ble.postRouteCiUnits` and `cfg.postRouteCiUnits = m_ble.postRouteCiUnits` at lines 359–366 (AODV/AOMDV) and 374–384 (CLUSTER). (b) Wire `m_routingEngine->onPathInstall = [this](dst, path){ UpgradePathToCis(path); }` and `onPathTeardown = [this](dst, path){ DowngradePathFromCis(path); }` next to the existing `onRouteFound`/`onCiReduce` wiring at `:393–405`. (c) Add `void UpgradePathToCis(const std::vector<uint32_t>& path)` and `void DowngradePathFromCis(const std::vector<uint32_t>& path)` methods (modelled on existing `UpdatePathCI`). (d) Add `std::set<uint64_t> m_cisPathHops` member to track installed directed-hop keys for idempotency + teardown. Method bodies cover (a) ciUnits/cisWindowUs/subOffsetUs/hopSpacingUs derivation copied from legacy 1748–1764, (b) per-hop identification of master/slave via `bbm->GetLinkManager(...)` and `lm->GetExpectedRole()`, (c) `masterBbm->StartCig(masterLm, slaveLm, anchorTime, isoInterval)`, (d) `lm->SetTransmitWindowSize(MicroSeconds(cisWindowUs))` on both ends, (e) idempotency via `m_cisPathHops`. Inverse method calls `masterBbm->StopCig()` per directed hop and restores window size to `m_ble.txWindowMs * 1000`. |
| `biri-biri/test/ble-suite-rtc.cc` | No structural change beyond AAS-harness import. The CLI already plumbs `--biribiri` to `s_ble.biriBiri` at `:605, 249` and accepts `--ci`; coder may need to add `--postRouteCi` CLI value to `s_ble.postRouteCiUnits` if the architect's intended default is non-zero (TBD: legacy test suites pass `--postRouteCi=6`; modular currently has no such CLI). Plan to add: `cmd.AddValue("postRouteCi", ..., g_tcPostRouteCi); s_ble.postRouteCiUnits = g_tcPostRouteCi;`. Default `g_tcPostRouteCi = 0` for byte-identity. |

**Total: 4 files modified + 1 setup commit. ~120–180 LOC net.**

## Knob plumbing

| Knob | Default | Carrier struct | Test-harness flag |
|---|---|---|---|
| Highway master enable | `false` | `BleConfig::biriBiri` (already exists; already plumbed `BleConfig → AodvNodeEngine::Config`) | `--biribiri=true` (already wired in `ble-suite-rtc.cc:605`) |
| Per-link post-route CI in 1.25 ms units | `0` (disabled) | `BleConfig::postRouteCiUnits` (already exists) | New CLI: `--postRouteCi=N` (to be added in Phase 2; default 0 preserves byte-identity) |

No new struct fields. No new globals. No new ns-3 attributes. Two `acfg`/`cfg` propagation lines in `BleNode::CreateRoutingEngine` are the entire config-plumbing delta.

## Spec-compliance argument per touched invariant

- **CI floor (CI ≥ 7.5 ms ⇔ `connIntervalUnits ≥ 6`)**: legacy `UpgradePathToCis` at `my-ble-test.cc:1748` picks `ciUnits = postRouteCiUnits ?: g_nbConnInterval`. The same expression in the modular port reads `postRouteCiUnits` from `BleConfig`. Coder will add an `NS_ASSERT_MSG(ciUnits >= 6, ...)` clamp/assert at the top of `BleNode::UpgradePathToCis`. CI floor is preserved iff the harness sets `postRouteCiUnits ≥ 6`. The default is 0 (no CIS install), which is trivially compliant.
- **T_IFS = 150 µs**: `cisWindowUs = ciUs/2 - 250` (line 1753) leaves a 250 µs guard before the next sub-event, which is greater than T_IFS. `subOffsetUs ≥ 250 µs` (line 1754–1755 clamp) preserves IFS at the start. The modular port reproduces both expressions verbatim. Reviewer should verify the modular `MicroSeconds(cisWindowUs)` argument matches legacy.
- **Per-anchor independence (Vol 6 Pt B §4.5)**: each hop's CIS sub-event runs on a separate LM pair (`lmFrom`, `lmTo`). `StartCig` invokes `BleBBManager::CigFireEntry(idx)` per entry, which fires the LM's `StartTransmitWindow` directly — no global lock. Anchor independence is exactly what makes the staggered install legal.
- **MD bit / connection-event semantics**: NOT TOUCHED. The modular port adds CIS sub-events but does not modify the existing CE PDU dispatch logic. ACL CEs continue to run at the original anchors until `StopCig` is called.
- **L2CAP CID semantics**: NOT TOUCHED. The CI-reduce TLV uses an existing application-level header (`AodvCiReduceHeader`) carried in the AODV control plane; it does not touch L2CAP framing.
- **Anchor independence after a route flap (RERR)**: `DowngradePathFromCis` calls `masterBbm->StopCig()` which clears all entries and unsets `m_cigManaged` on both LMs (`ble-bb-manager.cc:696–709`). After teardown the LMs revert to their existing ACL anchors — no stale CIS state can leak into a re-installed reverse path.

## Default-off byte-identity claim

With `--biribiri=false` (which sets `s_ble.biriBiri = false`), every new code path is gated by `m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0`:

- `AodvNodeEngine::HandleRrep` `discoveryCompleted` branch: existing `onRouteFound(dst, path)` and `FlushPending` calls are unchanged. The new `if (m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0) { SendCiReduce(dst); if (onPathInstall) onPathInstall(dst, BuildPath(dst)); }` block is the only addition. With `biriBiri=false`, this block is skipped.
- `AodvNodeEngine::HandleRerr`: existing logic unchanged. The new `if (m_cfg.biriBiri && onPathTeardown) onPathTeardown(...)` block evaluates false at `biriBiri=false`.
- `BleNode::CreateRoutingEngine`: the only added lines are `acfg.postRouteCiUnits = m_ble.postRouteCiUnits`. With default `postRouteCiUnits=0`, `acfg.postRouteCiUnits=0`. The engine guard at `HandleCiReduce:580` already checks `m_cfg.postRouteCiUnits > 0` so it is a no-op pre-port too.
- `BleNode::UpgradePathToCis` / `DowngradePathFromCis`: never called when `onPathInstall`/`onPathTeardown` are not fired (i.e., when `biriBiri=false`).

**Coder verification (Phase 2 step 8/9)**: capture the full `RTC_RESULT` line + per-stream OWD/PDR/p99 from a single seed at TC10 H=3 with `--biribiri=false` pre-port (i.e., on the post-AAS-import setup-commit) and post-port. Diff the two stdout snapshots with `diff` — must be empty. If non-empty, BLOCK and investigate.

## Telemetry

The `RTC_RESULT` line and per-stream `VIDEO p50=… p95=… p99=…` / `AUDIO p50=… p95=… p99=…` lines (already present post-AAS-import) are the metric output. HWY-MODPORT does NOT add new telemetry beyond what the architect's brief says: when `--biribiri=true && --postRouteCi>0`, the existing `--biribiri` summary block (legacy `my-ble-test.cc:4133–4150` "CIS path hops / CIG active / CIG busy-miss") may be ported as a print-only diagnostic, but coder will not add new aggregate CSV fields. Defer per-diagnostic decisions to Phase 2; default behavior is "highway either fires or it doesn't" — the existing OWD telemetry is sufficient for analyst to compute Δ.

The metric definitions are already established (sorted-on-the-fly p50/p95/p99 in `PercentileMs`, AAS-imported). HWY-MODPORT does not change these definitions.

## Spec-compliance check at design level

- `subOffsetUs ≥ 250 µs`: reproduced in modular `UpgradePathToCis`. `MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000) + 250)` initially; clamped to `≥ 250` if `subOffsetUs > ciUs/2` triggers fallback. Verbatim from legacy 1754–1755.
- `cisWindowUs ≤ ciUs/2 - 250 µs`: reproduced as `ciUs/2 - 250`. Verbatim from legacy 1753.
- `ciUnits ≥ 6` (CI ≥ 7.5 ms): asserted at top of `UpgradePathToCis`.
- `numHops ≥ 1` and `path.size() >= 2`: asserted; early-return branches mirror legacy 1741–1746.

## Estimated cost

- **Confirmed: med (~120–180 LOC)**, 4 files modified + 1 setup-import commit.
- API readiness audit DOES NOT raise the cost — `StartCig` exists at `BleBBManager`, no new scheduler primitive needed, no debugger task to pre-queue.
- The setup-commit (AAS-harness import) is structurally identical to AVS commit `81ebd582c` — ~330 LOC import (4 files). Not new code; it's a structural copy that gates the AAS pacer OFF by default.

## Risks for reviewer to look at hardest

1. **Pending-data flush delay**: legacy at `my-ble-test.cc:2110–2113` delays the data flush by `(hops+1) × CI` after sending the CI-reduce TLV, so the TLV reaches every relay before data flows. The modular `HandleRrep` `discoveryCompleted` branch at `:440–449` ALREADY calls `FlushPending`/`AomdvFlushPending` IMMEDIATELY. If we leave this immediate flush in place, the first few data packets will race the CI-reduce TLV down the chain and arrive at relays whose CI has not yet shrunk. Plan: insert a delay-flush mechanism — cache the flush as a `Simulator::Schedule(MilliSeconds((path.size()) * m_cfg.connIntervalUnits * 1.25), ...)` when `m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0`. Reviewer should verify this delay is correct and idempotent on AOMDV multipath. **This is the highest-risk integration point** — getting it wrong means the highway "fires" but data still rides slow ACL anchors for the first few CIs.
2. **AOMDV alternate-path NOT upgraded**: legacy semantics install the highway only on the AOMDV-primary path (the path the data takes). Coder will preserve this; reviewer should verify `BuildPath` returns the primary path under AOMDV (it does — `BuildPath` walks `m_aodvTable` which is synced to the best AOMDV route at lines 426–438).
3. **Route flap mid-scenario** (legacy `:4133` and architect Risks #3): without the inverse `DowngradePathFromCis`, a flapped route re-installed in reverse direction starts with stale per-hop CIS state. Coder will implement the inverse hook on RERR (architect's mandatory addition; see step 7/9 above). Reviewer should verify `DowngradePathFromCis` is fired BEFORE any new path is installed in the reverse direction. TC10 H=3 is unlikely to exercise this; TC26 H=5 with mobility could.
4. **HandleRerr's "last known path" reconstruction**: when RERR fires, the modular `HandleRerr` invalidates the route but `BuildPath` after invalidation returns empty (the route is no longer valid). Coder will cache the previously installed path (the same `m_cisPathHops` set serves dual-purpose: idempotency + teardown directory). On RERR, iterate `m_cisPathHops` and stop CIGs for hops whose `(from,to)` involve the unreachable destination's path. Reviewer should sanity-check this reconstruction; legacy uses the path from `g_cisPath` at teardown (`my-ble-test.cc:1846–1847`).
5. **Static `g_tcBiribiri = true` overrides in TC9/TC11/TC12 setups** (`ble-suite-rtc.cc:463, 510, 566`): these set `s_ble.biriBiri = true` AND `s_ble.connIntervalUnits = 6` (forced CI=7.5 ms). Post-port, these TCs will FIRE the highway. If the harness import preserves these overrides verbatim (it does, per AVS pattern), then those TCs will produce non-byte-identical output post-port — but the byte-identity claim is per-TC TC10 H=3 with `--biribiri=false`, so this is fine. Reviewer should verify the byte-identity arm is run with `--biribiri=false` explicitly.
6. **Setup commit treats AAS pacer as "harness"**: this is a judgement call. The AAS pacer at default `--audioAlign=off` is byte-identical to research-baseline (the AAS finding documents this). Reviewer should rule on whether importing AAS as a setup commit is acceptable hypothesis-vs-harness boundary. AVS already has precedent.

## Open questions

- **Is the AAS-state-as-setup-commit pattern acceptable for HWY?** If reviewer Pass 0 rules NO, coder will issue DESIGN-PLAN-REVISED requesting a debugger task to first land AAS as a clean commit on `research-baseline`, then HWY branches off it. If YES, the setup-commit is Phase 2 step 0.
- **Should `BleConfig::postRouteCiUnits` default change from 0?** No — keeping default 0 preserves byte-identity and matches legacy `g_postRouteCiUnits = 0` initial. The CLI knob `--postRouteCi=N` will be used by the harness when running the "highway-on" arm.
- **Should the pending-flush delay be configurable?** No — the legacy formula `(hops+1) × CI` is the architect's intent. Hardcoded.
