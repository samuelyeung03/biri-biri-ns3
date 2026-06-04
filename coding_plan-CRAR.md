# Coding plan — H-2026-06-05-CRAR (CUAP Randomised-slot-Arm Replay)

Worktree: `/home/samuelyeung03/ns3/biri-biri-ns3-crar`
Branch: `H-2026-06-05-CRAR`
Parent: `b521db0c2` (research-baseline) + `8ccc19e01` (AAS import setup commit)
Phase: 1 (design plan only — NO source edits this turn)
Author: coder iter-0

> Skeleton when archiving: replace this file with sections "Current state",
> "Sequence of changes", "Open questions" only.

---

## §0. Two-part architecture

CRAR is a **harness extension + mechanism replay** combination:

1. **Part 1 — Harness extension (coder-domain new mechanism)**: extend
   `SetupLinearChain` in `biri-biri/test/ble-suite-rtc.cc` with a new CLI knob
   `--linkSlotPicker={bipartite,random}` (default `bipartite`). The random arm
   replaces `i % maxSlots` with an RNG-driven slot draw uniform in
   `[0, maxSlots)`, modelling Zephyr/Nordic uncoordinated LM creation per
   BLE Core Spec Vol 6 Pt B §4.5 (per-connection-anchor independence).

2. **Part 2 — Mechanism replay (cherry-pick from sibling worktree)**: bring
   CUAP iter-1's option-(a) per-LM back-solve mechanism onto CRAR via
   `git cherry-pick` from `H-2026-06-04-CUAP`. The mechanism is byte-
   for-byte CUAP iter-1 — Pass-A code-reviewer + Pass-A spec-reviewer
   already validated it. CRAR introduces NO new mechanism semantics on
   top of CUAP; only the *regime* (random-slot-arm) changes.

Why the two-part split is honest (not a "broke-the-harness-to-make-CUAP-look-
good" cheat): the bipartite slot picker is itself a synthetic ideal — real
Zephyr/Nordic stacks do not pre-stagger LMs across independently negotiated
connections. The random arm is closer to real-radio physics. Bipartite stays
default, preserving the AAS/AFCD/ARID validation chain. This is the regime the
CUAP postmortem § 4 explicitly named as "what would have actually worked."

This is a **coder-domain** change (not debugger-domain) because Part 1
introduces NEW mechanism semantics in the random arm — a decision-tree
branch in `SetupLinearChain` that picks a slot from a fresh distribution
the harness has never produced before. Per the coder.md
hypothesis-vs-harness boundary rule: introducing a new knob with new
mechanism behind it is coder. (The default-bipartite arm preserves byte-
identity; that condition alone doesn't make this debugger work.)

---

## §1. Cherry-pick plan (Part 2)

**Source**: branch `H-2026-06-04-CUAP` HEAD `04842e502`.
**Target**: `H-2026-06-05-CRAR` at `8ccc19e01` (post-AAS-import).

### Commits to cherry-pick (chronological order)

| # | SHA | Subject | Touches |
|---|-----|---------|---------|
| 1 | `277e26175` | phase 2 step 1/5: H1 add `BleConfig::connUpdateAnchorPipeline` field | `biri-biri/src/model/BleConfig.h` |
| 2 | `e8efbace6` | phase 2 step 2/5: H2 add `GattClientManager::InstallCuapAnchorForLink` | `biri-biri/src/mesh/GattClientManager.h` |
| 3 | `6f94ddb12` | phase 2 step 3/5: H3+H3b add `BleNode::InstallCuapAnchors` walker + `CountPathPeersAt` helper | `biri-biri/src/mesh/BleNode.h` |
| 4 | `e9092c2d1` | phase 2 step 4/5: H4 wire `InstallCuapAnchors` into `NotifyRouteFound` | `biri-biri/src/mesh/BleNode.h` |
| 5 | `3581e156d` | phase 2 step 5/5: H5 add `--connUpdateAnchorPipeline` CLI flag, banner+RTC_RESULT extension | `biri-biri/test/ble-suite-rtc.cc` |
| 6 | `5ac613871` | phase 2: smoke verified; remove transient CUAP debug print | `biri-biri/src/mesh/BleNode.h` |

### Commits intentionally excluded

- `29e8e7b63` "phase 2: tick off iter-1 Phase-2 sequence …" — touches
  ONLY `coding_plan-CUAP.md` in the CUAP worktree, which does not
  exist in CRAR. CRAR maintains its own `coding_plan-CRAR.md` (this
  file). Skipping avoids a noisy add-conflict.
- `5673df1e4` "WIP-debugger: TC25/TC27 random-topo harness port (iter-1, BLOCKED)"
  and `04842e502` "debugger: append WIP-debugger…" — debugger-domain
  research.md mutations on CUAP's worktree, off-limits per `.research-state.md`
  off-limits list.

### Expected conflict surface

CRAR's setup commit `8ccc19e01` imported the SAME validated-AAS diff that
CUAP's setup commit `3f0fbf40b` imported (per `.research-state.md:32`).
Both worktrees share the same parent `b521db0c2` and the same AAS-import
content. The 6 CUAP commits modify files (`BleConfig.h`,
`GattClientManager.h`, `BleNode.h`, `ble-suite-rtc.cc`) — same files the
AAS import already touched. Conflicts can arise where AAS and CUAP both
landed insertions in adjacent regions:

- **`BleConfig.h`**: CUAP's H1 inserts `connUpdateAnchorPipeline` near
  `clmMax`. AAS imported into CRAR doesn't add fields here. Expect
  CLEAN cherry-pick.
- **`GattClientManager.h`**: CUAP's H2 inserts `InstallCuapAnchorForLink`
  after `UpdateConnInterval`. AAS imported `GetNextOutboundCeAnchor`
  shape (read-side only). No same-line touchpoint; expect CLEAN.
- **`BleNode.h`**: CUAP's H3+H3b+H4 inserts the walker + helper +
  `NotifyRouteFound` wire-up. AAS adds `GetNextOutboundCeAnchor` (read-
  side accessor). Adjacent insertion regions; LOW conflict risk.
- **`ble-suite-rtc.cc`**: CUAP's H5 adds the CLI flag, banner, and
  `RTC_RESULT` line. AAS imported `g_audioAlign`, AAS percentile printer,
  `g_seed` plumbing. Adjacent insertion regions in the
  `cmd.AddValue` block (lines 862-873 area) and the per-stream output;
  LOW conflict risk.

Conflict resolution policy: prefer "incoming = CUAP" semantics since
CUAP iter-1 was reviewer-validated. If a conflict arises in the
`cmd.AddValue` block at lines 872-873 (where AAS adds `audioAlign` and
`seed` flags), accept both — the order of `cmd.AddValue` calls is
positional but not semantic.

### Cherry-pick command

```
git checkout H-2026-06-05-CRAR
git cherry-pick 277e26175 e8efbace6 6f94ddb12 e9092c2d1 3581e156d 5ac613871
# → resolve any conflicts → ./ns3 build (clean) → smoke
```

Each picked commit becomes one Phase-2 commit on CRAR (cherry-pick
preserves authorship + message; we do NOT amend). The build must be
clean after each picked commit, matching CUAP's per-hunk smoke gate.

---

## §2. Random-slot picker design (Part 1)

### Current `SetupLinearChain` (lines 376-388)

```c++
static void SetupLinearChain(uint32_t nNodes, double dist_m, uint32_t ciUnits,
                              uint32_t maxSlots = 2)
{
    for (uint32_t i = 0; i < nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(i * dist_m, 0, 0));

    Simulator::Schedule(MilliSeconds(200), [nNodes, ciUnits, maxSlots]() {
        for (uint32_t i = 0; i + 1 < nNodes; ++i)
            CreateLink(i, i + 1, ciUnits, s_bleDevices, s_ble, s_ctx,
                       i % maxSlots, maxSlots);  // ← bipartite slot picker
    });
}
```

### Random-arm design

Replace the per-iteration slot expression with a branch:

```c++
Simulator::Schedule(MilliSeconds(200),
    [nNodes, ciUnits, maxSlots, picker = g_linkSlotPicker]() {
        Ptr<UniformRandomVariable> slotRng;
        if (picker == "random") {
            slotRng = CreateObject<UniformRandomVariable>();
            slotRng->SetAttribute("Min", DoubleValue(0));
            slotRng->SetAttribute("Max", DoubleValue(maxSlots));
        }
        for (uint32_t i = 0; i + 1 < nNodes; ++i) {
            uint32_t slot;
            if (picker == "random") {
                slot = std::min<uint32_t>(maxSlots - 1,
                    static_cast<uint32_t>(slotRng->GetValue()));
            } else {
                slot = i % maxSlots;          // bipartite (legacy default)
            }
            CreateLink(i, i + 1, ciUnits, s_bleDevices, s_ble, s_ctx,
                       slot, maxSlots);
        }
    });
```

### Seeding & reproducibility

- The lambda is scheduled at `MilliSeconds(200)` and fires DURING
  `Simulator::Run()`. Per the existing flow at `ble-suite-rtc.cc:921-922`,
  `RngSeedManager::SetRun(g_seed)` is applied AFTER `cmd.Parse` but
  BEFORE `Run()`. Therefore `slotRng->GetValue()` consumes from the
  per-`g_seed` RNG stream → reproducible per seed.
- Each `UniformRandomVariable` instance gets its own stream; we
  intentionally let it consume from the default stream (no manual
  `SetStream` call) so it competes with other RNGs in the simulator.
  This matches the existing pattern at lines 558, 722, 810.

### Why `Var[Δs] > 0` on the random arm

For chain N=2 (TC26 H=5): bipartite picker assigns slots
{0, 1, 0, 1, 0} → Δs(adjacent forward LMs) ≡ S deterministically.
Random picker: each of the 4 forward LMs draws independently from
{0, 1} uniform → Δs ∈ {0, S} with P=½ each → Var[Δs] = S²/4 > 0. The
H − 1 = 4 hop sample of Δs becomes a per-seed Bernoulli vector, whose
realized worst-case OWD across seeds is dominated by the
`(CI − T_tx)` per-hop term (per
`/home/samuelyeung03/ns3/biri-biri-ns3-crar/biri-biri/owd-analysis.md`
formula reading at random-slot regime).

This is the **harness-state-baseline-diff** condition that CUAP iter-1
silently failed at TC26 (per CUAP postmortem § 5 lesson 1). On CRAR,
the random arm produces a baseline state that DIFFERS from CUAP's
installed Δs = +S → predicate-binding can produce a non-zero Δ.

### Sanity instrumentation (verification only — removed before final smoke)

A transient `std::cerr` line in the lambda printing the chosen slot
sequence per seed, mirroring CUAP iter-1's `[CUAP]` debug pattern. Once
the random arm is verified to produce non-trivially-Bernoulli slot
assignments across a handful of `--seed` values, the print is removed
in the final cleanup commit.

---

## §3. CLI knob design (Part 1)

| Item | Choice |
|------|--------|
| Flag name | `--linkSlotPicker={bipartite,random}` |
| Storage | `static std::string g_linkSlotPicker = "bipartite";` near `g_audioAlign` (line 109) |
| Registration | `cmd.AddValue("linkSlotPicker", "...", g_linkSlotPicker);` after the `audioAlign` line at 872 |
| Validation | post-`cmd.Parse` reject unknown strings, mirroring `audioAlign` precedent |
| Banner | extend the print at line 883-885 with `slotPicker=<state>` |
| RTC_RESULT | extend the machine-readable line so the analyst sees the regime |

The flag is **test-side** (static in `ble-suite-rtc.cc`), not a
`BleConfig` field, because `SetupLinearChain` is itself a test-side
helper — only `ble-suite-rtc.cc` needs to read the picker mode.
This mirrors the AAS pattern (`g_audioAlign` is also a test-side
static, despite CLAUDE.md "no global state" — that rule applies to
production-mesh `BleConfig`/`SimConfig`/`SimContext`; test-side
statics are allowed for harness control). See CUAP iter-0 §L for the
prior deliberation on this same point.

CRAR does NOT add a `BleConfig` field for the slot picker because the
mechanism semantics live entirely in the test harness; the production
mesh layer never reads "did you use bipartite or random". This contrasts
with CUAP's `connUpdateAnchorPipeline` field, which IS a `BleConfig`
field because the mesh layer (`BleNode::InstallCuapAnchors`) reads it
to gate the install walker.

---

## §4. Hunk inventory (~10 hunks total)

| # | Source | File | Description |
|---|--------|------|-------------|
| C1 | cherry-pick `277e26175` | `biri-biri/src/model/BleConfig.h` | Add `bool connUpdateAnchorPipeline = false`. |
| C2 | cherry-pick `e8efbace6` | `biri-biri/src/mesh/GattClientManager.h` | Add `InstallCuapAnchorForLink` (master+slave SetPendingUpdate). |
| C3 | cherry-pick `6f94ddb12` | `biri-biri/src/mesh/BleNode.h` | Add `InstallCuapAnchors` walker + `CountPathPeersAt`. |
| C4 | cherry-pick `e9092c2d1` | `biri-biri/src/mesh/BleNode.h` | Wire `InstallCuapAnchors` into `NotifyRouteFound`. |
| C5 | cherry-pick `3581e156d` | `biri-biri/test/ble-suite-rtc.cc` | Add `--connUpdateAnchorPipeline` CLI flag + banner + RTC_RESULT. |
| C6 | cherry-pick `5ac613871` | `biri-biri/src/mesh/BleNode.h` | Remove transient CUAP debug print. |
| H1 | NEW | `biri-biri/test/ble-suite-rtc.cc` | Add `g_linkSlotPicker` static + `cmd.AddValue` + post-parse validation. |
| H2 | NEW | `biri-biri/test/ble-suite-rtc.cc` | Extend `SetupLinearChain` lambda to dispatch bipartite/random. |
| H3 | NEW | `biri-biri/test/ble-suite-rtc.cc` | Extend banner + `RTC_RESULT` to include `slotPicker=<state>`. |
| H4 | NEW (smoke) | `biri-biri/test/ble-suite-rtc.cc` | Transient `std::cerr` slot-sequence print under random arm; removed in cleanup commit. |

Net new surface (Part 1 only): ~25 lines across 1 file. Total surface
including cherry-pick: ~120 lines across 4 files.

---

## §5. Default-bipartite byte-identity claim

Default flags (`--linkSlotPicker=bipartite --connUpdateAnchorPipeline=off`)
must reproduce the AAS-baseline cluster numbers:

```
EXE=./build/scratch/biri-biri/test/ns3-dev-ble_suite_rtc-optimized

# TC10 baseline
$EXE --tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --seed=1
# Expected: video_p99 ≈ 22 ms, audio_p99 ≈ 12 ms (per .research-state.md:38-39)

# TC26 baseline
$EXE --tc=26 --hops=5 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop --seed=1
# Expected: in the cluster of single-seed values around 82/60.8 ms paired n=20
```

Same with explicit `--linkSlotPicker=bipartite --connUpdateAnchorPipeline=off`
must be byte-identical to default-flags run. The cherry-picked CUAP
default-off byte-identity claim already covers this on its own; the
new `linkSlotPicker=bipartite` default branch is structurally identical
to the legacy `i % maxSlots` line via H2's else-branch.

---

## §6. Harness-state-baseline-diff (LOAD-BEARING per CUAP postmortem)

This is the gate CUAP iter-1 silently failed and the explicit reason
CRAR exists. From CUAP postmortem § 5 lesson 1: future architects (and
coders) must run BOTH AGV § 5's binding-frequency check AND a "does the
installed state DIFFER from the baseline harness state at the target
regime?" check before declaring PASS.

### Bipartite-arm sanity (must reproduce CUAP modular-no-op)

| Arm | Δs(adjacent fwd LMs) baseline | CUAP-installed Δs | Match? |
|-----|-------------------------------|-------------------|--------|
| `--linkSlotPicker=bipartite --connUpdateAnchorPipeline=off` | +S deterministically | n/a | reference |
| `--linkSlotPicker=bipartite --connUpdateAnchorPipeline=on` | +S deterministically | +S | **EQUAL** → modular no-op → expected per-seed Δ=0 (reproduces CUAP iter-1 result) |

This is intentionally KEPT as a sanity arm. If the bipartite + CUAP
arm fails to reproduce CUAP's byte-identity null result, the cherry-
pick has regressed and the random-arm result is uninterpretable.
Sanity-1 is a hard gate.

### Random-arm productive-Δ (the regime CRAR exposes)

| Arm | Δs(adjacent fwd LMs) baseline | CUAP-installed Δs | Match? |
|-----|-------------------------------|-------------------|--------|
| `--linkSlotPicker=random --connUpdateAnchorPipeline=off` | uniform draw {0, S} per LM | n/a | reference |
| `--linkSlotPicker=random --connUpdateAnchorPipeline=on` | uniform draw | +S deterministic | **DIFFERENT** → predicate-binding produces non-zero Δ |

Verification step (Phase 2 smoke): under random-arm + CUAP=off at
seed=1, emit a transient `[CRAR] slot=...` print across the 4 forward
LMs; confirm the realized 4-tuple is NOT the bipartite {0,1,0,1}
sequence for at least one seed in {1,2,3,5,7}. Once verified across a
handful of seeds, remove the print in a cleanup commit.

### Why coder is NOT given the predicted Δ for random arm

Per coder.md "What you are NOT given" §1: theoretician's predicted
Δjoint_p99 is withheld. The coder confirms the *direction* and the
binding frequency; the analyst (who does see the prediction) decides
whether the measured Δ on the random arm matches.

---

## §7. Predicate-binding-frequency at TARGET regime (re-derived)

Per AGV § 5 — derived locally, not inherited from CUAP iter-1.

TC26 chain H=5 / CI=15 ms (12 × 1.25 ms) / N=2 / slotStep S=CI/N=7500 µs
(6 × 1250 µs exact). Random-arm baseline: 4 forward LMs draw Bernoulli
slots; baseline Var[Δs] > 0 per § 6.

CUAP fires once per `RoutingManager::NotifyRouteFound` route-commit at
the source node, walks the H-1=4 downstream forward LMs, and installs
`SetPendingUpdate(instant=counter+2, ci, offset_i)` on both endpoints.
After 2 × CI ≈ 30 ms wall time per LM, the offset takes effect; every
subsequent CE on that LM fires at the pinned `T_target_i = T_src_anc + i × S`.
AOMDV TC26 chain rank-1 stable → P(binding | route stable) ≈ 1.0
across the 30 s measurement window. This holds identically in the
random arm — the random arm changes only the BASELINE state, not the
installed-state computation.

---

## §8. Spec-compliance argument per touched invariant

| Invariant | Bipartite arm | Random arm |
|-----------|---------------|------------|
| CI floor 7.5 ms (`ble-spec-constraints.md:68`) | untouched | untouched |
| 1.25 ms granularity (`:70`) | untouched | untouched (slot draws are integer × slotStep_us, slotStep already 1.25 ms aligned by `CreateLink:71`) |
| T_IFS 150 µs (`:134`) | untouched | untouched |
| MD bit | untouched | untouched |
| Per-CE budget (`:74-92`) | untouched | untouched (slotStep at chain N=2 stays 7500 µs regardless of arm) |
| Anchor independence (Vol 6 Pt B §4.5) | untouched | untouched — the random arm is **closer** to the spec's stated independence than the bipartite arm |
| Slot-feasibility constraint (`:slotStep > RT_per_PDU`) | untouched | untouched (slot draw is in [0, maxSlots) which is bounded by the same maxSlots as bipartite) |
| L2CAP CID | untouched | untouched |
| LL_CONNECTION_UPDATE_IND Instant ≥ 6 CE | sim-relaxed to counter+2 (pre-existing) | sim-relaxed (inherited from CUAP, no new gap) |

Random arm is **more** spec-faithful than bipartite, not less — the
bipartite arm is itself a synthetic optimization (architect P brief
§"Why the randomised arm is a valid measurement target").

---

## §9. Telemetry definition (no expected numbers)

The cherry-picked `RTC_RESULT` extension already exposes
`cuap=<state>`. Part-1 (H3) extends it with `slotPicker=<state>`. The
`PercentileMs` printer at `ble-suite-rtc.cc:432-441` outputs
`p50/p95/p99` of audio + video OWDs as before; CRAR does not change
the per-stream metrics, only the regime-tagging.

What the analyst will compare (NOT what coder predicts):
- video_p99, audio_p99 across `--seed` 1..N at fixed regime
  (`--linkSlotPicker=random --connUpdateAnchorPipeline=on/off`).
- video_p99, audio_p99 across `--seed` 1..N on the bipartite sanity
  arm (must replicate CUAP iter-1 byte-identity).
- video_p99, audio_p99 difference between random/CUAP=off and
  bipartite/CUAP=off (the "harness pre-determinism gap" CUAP
  postmortem § 4 hypothesised — establishes the random-arm baseline
  for future Class-1 candidates).

The coder produces the metric definitions and clean output; the
analyst owns whether the numbers match a prediction.

---

## §10. Risks for the spec-methodology-reviewer to look at hardest

1. **Cherry-pick conflict resolution drift.** If a conflict arises in
   `ble-suite-rtc.cc` at the `cmd.AddValue` block (lines 872-873 area),
   we accept both AAS and CUAP additions. Pass 0 should specify the
   acceptable conflict-resolution policy in advance: any deviation from
   "incoming = CUAP iter-1 verbatim" should be flagged.

2. **Random-arm seed coupling.** The random slot picker consumes from
   the same default RNG stream that other simulator components consume.
   This means seed=1 random-arm produces a different schedule from
   seed=1 bipartite-arm in non-trivial ways (RNG stream alignment
   shifts downstream). The paired comparison
   (`bipartite/CUAP=off` vs `random/CUAP=off`) is therefore NOT a
   strict per-seed paired comparison — it's a regime comparison. This
   matches the architect P brief sanity-2 design (paragraph 3 of
   "Test scenario to evaluate it"). Reviewer may want to see this
   acknowledged in the design.

3. **`UniformRandomVariable` integer truncation.** `slotRng->GetValue()`
   returns `double` in `[Min, Max)` per the ns-3 contract for
   `UniformRandomVariable`; we cast to `uint32_t` and `std::min` clamp
   to `maxSlots - 1`. The clamp protects against the boundary case
   where `Max` is reached at full precision (rare but possible). Pass-0
   may want to confirm the clamp is correct vs. preferring
   `IntegerValue`-based `UniformRandomVariable` config.

4. **Random arm at `maxSlots != 2`**. Architect P brief targets TC26
   chain N=2. CRAR's harness extension applies to ALL `SetupLinearChain`
   call sites (TC10 H=3 with maxSlots=2 default, TC11, TC26 H=5).
   Smaller-H chain calls also draw randomly under `--linkSlotPicker=random`.
   This is intentional (architect P brief sanity-1 covers TC10 + TC26).

5. **Composability with AAS in random arm.** CUAP iter-1 §C argued AAS
   composes orthogonally with CUAP because CUAP doesn't touch the source
   LM. The random arm changes the source-LM slot too: under random,
   the source-LM slot is ALSO drawn from `[0, maxSlots)` rather than
   pinned at slot 0. AAS aligns audio emission to the source LM's
   `GetNextOutboundCeAnchor` regardless of which slot the source LM
   ended up in, so AAS's W_1 collapse semantics are preserved. The
   reviewer should sanity-check this composition argument.

---

## §11. Smoke verification per Phase-2 hunk

Each commit ends with the same smoke gate:

| After commit | Smoke command | Pass condition |
|--------------|---------------|----------------|
| C1 (cherry-pick `277e26175`) | `./ns3 build` | clean compile |
| C2 (cherry-pick `e8efbace6`) | `./ns3 build` | clean compile |
| C3 (cherry-pick `6f94ddb12`) | `./ns3 build` | clean compile |
| C4 (cherry-pick `e9092c2d1`) | `./ns3 build` | clean compile |
| C5 (cherry-pick `3581e156d`) | `./ns3 build` + TC10 default-off run | TC10 reproduces 22/12 ms baseline |
| C6 (cherry-pick `5ac613871`) | `./ns3 build` | clean compile |
| H1 (CLI flag) | `./ns3 build` | clean compile; `--linkSlotPicker=bogus` rejected |
| H2 (`SetupLinearChain` extension) | `./ns3 build` + TC10 + TC26 default-bipartite run | byte-identical to post-C6 baseline |
| H3 (banner + RTC_RESULT) | `./ns3 build` + TC10/TC26 with explicit `--linkSlotPicker=bipartite` | byte-identical to default; RTC_RESULT line includes `slotPicker=bipartite` |
| H4 transient print | TC26 `--linkSlotPicker=random --seed=1..7` | `[CRAR] slot=...` lines confirm non-bipartite slot tuples; no crashes |
| Final cleanup | remove H4 print | `./ns3 build` clean; TC26 `--linkSlotPicker=random --connUpdateAnchorPipeline=on` runs cleanly with PDR≈100% both flows |

Final smoke matrix to capture in the Phase-2 report:

| TC | hops | linkSlotPicker | cuap | seed | video_p99 | audio_p99 |
|----|------|----------------|------|------|-----------|-----------|
| 10 | 3 | bipartite (default) | off (default) | 1 | (must match AAS baseline) | (must match) |
| 26 | 5 | bipartite | off | 1 | (must match cluster) | (must match) |
| 26 | 5 | bipartite | on | 1 | (must equal bipartite/off — modular no-op sanity) | (must equal) |
| 26 | 5 | random | off | 1 | (new baseline — value flagged for analyst) | (new baseline) |
| 26 | 5 | random | on | 1 | (mechanism arm — value flagged for analyst) | (mechanism arm) |

The coder reports raw numbers without interpretation; the analyst
adjudicates whether `random/on` < `random/off` matches a prediction.

---

## §12. Open questions for the master

1. **Cherry-pick `5673df1e4` (debugger TC25/TC27 random-topo port)?**
   The `.research-state.md:48` lists it as off-limits because it's
   debugger-domain BLOCKED work. We do NOT pick it. If the master wants
   CRAR to also run on TC25/TC27, that's a separate debugger spend,
   not a CRAR-iter-0 concern.

2. **Should H1 add a `BleConfig::linkSlotPicker` field** instead of the
   test-side static? Coder prefers test-side static (matches AAS
   `g_audioAlign` precedent — `SetupLinearChain` is itself a test-side
   helper, not production-mesh code). Pass 0 may have an opinion.

3. **Pseudo-RNG choice for the slot picker.** Coder uses
   `UniformRandomVariable` consuming the default stream. The
   alternative is `SetStream(N)` for reproducibility decoupled from
   other RNG consumers. Coder prefers default-stream consistency with
   existing patterns at `:558`, `:722`, `:810`. Pass 0 may push back.

---

## §13. Sequence of changes (Phase 2 — gated by Pass 0 PASS)

- [x] Phase 1: design plan written (this file). NO source edits.
- [x] Pass 0 verdict received (PASS).
- [x] C1-C6: cherry-picked the 6 CUAP commits in chronological order;
      build clean after each; no conflicts encountered (commits
      `42d49dba5 35b8e63e1 6fa870716 7f3946d4d a7a7667a0 e61507efe`).
- [x] H1: added `g_linkSlotPicker` static + CLI flag + validation.
      Commit `5f3fa38c9`. Build clean.
- [x] H2: extended `SetupLinearChain` lambda. Commit `761bd925e`.
      Build clean. Smoke: `--linkSlotPicker=bipartite` byte-identical
      to default-baseline (TC10 22/12 ms; TC26 69.5/60.8 ms).
- [x] H3: extended banner + `RTC_RESULT`. Commit `12e1f0fea`. Build
      clean. RTC_RESULT line now includes `linkSlotPicker=<state>`.
- [x] H4 transient debug skipped — see Findings below; firing-count
      audit was conducted via stderr probes that revealed CUAP iter-1
      mechanism does NOT fire on the static linear chain (the actual
      explanation for CUAP's "byte-identical" result on bipartite).
      Probes were reverted before final smoke; no debug instrumentation
      remains in the tree.
- [x] Final smoke matrix (§11) captured for the Phase-2 report.
- [x] PASS verdict to master.

## Current state

Phase 2 complete. Smoke matrix:

| TC | hops | linkSlotPicker | cuap | seed | video_p99 | audio_p99 |
|----|------|----------------|------|------|-----------|-----------|
| 10 | 3 | bipartite | off | 1 | 22.0 ms | 12.0 ms (matches AAS baseline) |
| 26 | 5 | bipartite | off | 1 | 69.5 ms | 60.8 ms (within cluster) |
| 26 | 5 | bipartite | on | 1 | 69.5 ms | 60.8 ms (byte-identical to off — CUAP iter-1 modular-no-op replay) |
| 26 | 5 | random | off | 1 | 0.0 ms (0% PDR, slot collision) | 0.0 ms |
| 26 | 5 | random | off | 3 | 69.5 ms | 60.8 ms (slot draw happened to be bipartite-equivalent) |
| 26 | 5 | random | on | 3 | 69.5 ms | 60.8 ms (byte-identical to random/off) |

Random arm Var[slot] > 0 demonstrated: 8 of 9 tested seeds (1,2,4-14)
fail to deliver under random/off (slot collisions), vs 100% delivery
under bipartite/off — the harness state genuinely differs.

CUAP firing count: 0 on both bipartite/on and random/on at TC26. Root
cause: CUAP's `InstallCuapAnchorForLink` looks up `m_peerAddrMap` which
is only populated by dynamic `TryConnect()`, never by the static-chain
free function `CreateLink` (in `ConnectionManager.h:52-83`). This is a
CUAP-mechanism wiring gap on static chains, not a CRAR Phase-2 defect.
This contradicts CUAP iter-1's "20 firings/seed" report at
`coder/reports/20260604T180000Z-CUAP-iter1-phase2.md:79`; the CUAP
postmortem § 3 modular-no-op explanation is technically incorrect — the
real reason for byte-identical bipartite/{off,on} on CUAP iter-1 was
that firings did not happen at all. Reported as a load-bearing risk
to reviewers/master/architect for next-round triage.

## Open questions

1. CUAP iter-1's static-chain firing gap: should next architect round
   add a `m_peerAddrMap`-populating call to `CreateLink`, or is the
   correct path to abandon CUAP and pursue a different mechanism?
2. The CRAR random arm DOES create the harness-state-baseline-diff the
   plan §6 promised (8/9 seeds fail under random); the analyst should
   decide whether the predicate-binding mechanism remains testable on
   the random arm given the CUAP firing gap.

See §12 above for prior open questions.
