# coding_plan-ARID.md — H-2026-06-04-ARID Audio Relay Intra-CE Drain

## Current state

- **Phase**: 2 (implementation) — COMPLETE on this turn. All 7 hunks landed across 5 commits (H1+H1b combined into commit 1; H2+H3 combined into commit 2 because the .h declarations and .cc bodies must land together to compile). Tree clean. Awaiting code-reviewer + spec-methodology-reviewer Pass A in parallel.
- **Worktree**: `/home/samuelyeung03/ns3/biri-biri-ns3-arid`, branch `H-2026-06-04-ARID`. New HEAD `e36d98cef` (5 phase-2 commits on top of setup `85ec5211c`).
- **Build**: clean (clang-18 optimized; pre-existing `-Wunused-function` warnings unrelated to ARID).
- **Default-off byte-identity (4 arms, single-seed)**: all reproduce AAS-baseline figures:
  - TC10 default + explicit-off: video_p99=22.0 / audio_p99=12.0 / arid_tagged=0
  - TC26 default + explicit-off: video_p99=69.5 / audio_p99=60.8 / arid_tagged=0
- **ARID-on smoke (single-seed)**: mechanism fires (arid_tagged=g_audioSeq), non-zero rx, output diverges from off-arm at TC26.
  - TC10 on: video_p99=23.0 / audio_p99=8.3 / arid_tagged=1351 (video rx 270/270, audio rx 1350/1351)
  - TC26 on: video_p99=75.5 / audio_p99=60.8 / arid_tagged=1601 (video rx 320/320, audio rx 1571/1601)
- **No multi-seed runs / no statistical analysis** — tester owns paired n=20 sweep + analyst owns MATCH/MISMATCH adjudication.

## Mechanism summary (architect N restated)

At each relay LM TX queue along the AOMDV forward path, replace the single FIFO `m_queue` with a two-class structure (audio/control vs video/bulk). On every CE wake, drain the priority class first — capped at 1 PDU/CE (the structural cap implied by 50 pps audio rate + ≥ 67 CE/s service rate at CI=15 ms) — then drain bulk under MD until the per-CE budget is hit. Class is set by a `BleTxClassTag` PacketTag stamped at the audio source (the AudioTick site already used by AAS for traces) and preserved across L2CAP fragmentation by re-stamping in `BleBBManager::HandlePacket`'s frag loop. MD is redefined as the union over both queues so the BLE LL "more data" semantics remain correct.

ARID is a *regime extension* of AFCD with a *single-knob refinement* (cap defaults to 1, not 2). The mechanism shape is byte-for-byte AFCD; the deployment regime is TC26 H=5 chain CI=15 ms (queue-shallow), not TC11 (queue-deep / displacement-into-next-CE binds).

## Composability with AAS

- **AAS** (validated, default-on at TC26 via `--audioAlign=firstHop`) — aligns audio source emission to the local source-LM next CE anchor, attacking the W_1_audio source-phase term (`owd-analysis.md:75-86`).
- **ARID** — at relay LMs (hops 1..H-1) along the AOMDV forward path, drains audio class ahead of video inside the same CE, attacking the audio-HOL-at-relay term in the chain audio_p99 OWD decomposition.
- **Interaction**: AAS attacks the source-side W_1 term; ARID attacks the H-1 relay-side HOL terms. Different OWD sub-terms. Orthogonal. Both default-off + ARID-only-on must reproduce baseline; AAS-on + ARID-off is the validated baseline; AAS-on + ARID-on stacks. **No source-LM-only specialisation**: ARID's priority drain runs on every LM (source AND relays) — at the source LM, the structural cap-1 is identical to whatever AAS-paced audio would emit anyway (≤1 audio per CE because audio inter-arrival 20 ms > CI 15 ms with high probability), so ARID at source is a no-op given AAS pacing. The mechanism still installs the queue split there for uniformity.

## CLI knob design

`--relayAudioPriority={off,on}` on `ble-suite-rtc.cc`. Default `off` (legacy single-FIFO). Carried via `BleConfig::relayAudioPriority` (new field, default `false`). Plumbed to `BleLinkManager` via a static-class default + ctor read pattern (verbatim from AFCD iter-2/3 — `BleLinkManager::SetDefaultRelayAudioPriorityEnabled(...)` called once before `Simulator::Run()` so dynamically-spawned LMs inherit). Per-CE cap is hardwired to `RELAY_AUDIO_CAP_PER_CE = 1` constant in `ble-link-manager.cc` (architect N specifies cap=1 default; no need for a second knob — sweepable later if a follow-up round wants it).

**Boundary call**: this is **coder territory**, not debugger. Mechanism is new on this worktree (the AAS branch has no priority-queue infrastructure); ARID introduces new mechanism semantics (intra-CE class ordering + per-CE counter); default-off is byte-identical but the on-arm changes dispatch behaviour. Not a tunable-exposure refactor.

## Implementation surface — hunks (Phase 2 sequence)

Numbered for per-step commits. Each hunk must build clean before commit.

1. **H1** — `src/ble/model/ble-tx-class-tag.{h,cc}` (NEW, ~55 lines). New ns-3 PacketTag class `BleTxClassTag` with enum `Class { BULK=0, PRIORITY=1 }`, default BULK. Standard ns-3 Tag boilerplate (Serialize/Deserialize/Print/GetSerializedSize). Host-side metadata only — zero on-air bytes.
2. **H1b** — `src/ble/CMakeLists.txt` — register `ble-tx-class-tag.cc` in the source list.
3. **H2** — `src/ble/model/ble-link-manager.h` (~12 lines added). Declare:
   - `Ptr<DropTailQueue<QueueItem>> m_priorityQueue;` member.
   - `uint32_t m_cePriorityCount = 0;` per-CE counter.
   - `Ptr<DropTailQueue<QueueItem>> GetPriorityQueue();` accessor (BBM dispatch needs it).
   - `static void SetDefaultRelayAudioPriorityEnabled(bool);` and `static bool GetDefaultRelayAudioPriorityEnabled();`.
   - `bool m_relayAudioPriorityEnabled;` member.
4. **H3** — `src/ble/model/ble-link-manager.cc` (~50 lines net):
   - File-static `s_defaultRelayAudioPriorityEnabled = false`.
   - Ctor: allocate `m_priorityQueue` (same DropTailQueue, same `QUEUE_SIZE_PACKETS`); seed `m_relayAudioPriorityEnabled = s_defaultRelayAudioPriorityEnabled`.
   - DoDispose: null `m_priorityQueue`.
   - `GetPriorityQueue()` body.
   - `BleLinkManager::SendNextPacket` (around line 947-987): replace the single `m_queue->Dequeue()` with priority-first logic gated by `m_relayAudioPriorityEnabled`:
     - If `m_relayAudioPriorityEnabled` AND `!m_priorityQueue->IsEmpty()` AND `m_cePriorityCount < RELAY_AUDIO_CAP_PER_CE` (=1): dequeue priority head, increment counter.
     - Else: dequeue from `m_queue` (existing path).
     - MD bit: redefine `bmh1.SetMD(!m_queue->IsEmpty() || (m_relayAudioPriorityEnabled && !m_priorityQueue->IsEmpty()))`. Same union shape applied to the keepalive `bmh2.SetMD(...)` line and `SetMyLastMD(...)` lines around 978-979 / 1009.
   - `BleLinkManager::StartTransmitWindow` (around line 1185): reset `m_cePriorityCount = 0`.
   - `HasPendingTx()` (line 624): include `m_priorityQueue->IsEmpty()` check.
5. **H4** — `src/ble/model/ble-bb-manager.cc` (~25 lines net): in `HandlePacket` (line ~792-905), peek `BleTxClassTag` on the dequeued `item`. If `priority`, route to `activeLinkManager->GetPriorityQueue()->Enqueue(item)` instead of `GetQueue()->Enqueue(item)`. Frag loop (line 852-877): re-stamp `BleTxClassTag(PRIORITY)` on each `fragPkt` if the parent SDU was tagged priority — this preserves class across L2CAP fragmentation (audio at 80 B is ≤1 PDU so fragmentation is rare for audio, but the re-stamp is defensive in case SDU > 244 B).
6. **H5** — `biri-biri/src/model/BleConfig.h` (~3 lines): add `bool relayAudioPriority = false;` field with comment.
7. **H6** — `biri-biri/test/ble-suite-rtc.cc` (~25 lines):
   - `cmd.AddValue("relayAudioPriority", "ARID two-class drain at relay LMs (off|on)", relayAudioPriorityArg)` (string-typed for symmetry with `--audioAlign`; reject unknown strings).
   - Banner + RTC_RESULT extension with `relayAudioPriority=on/off` field.
   - Post-`cmd.Parse` apply: `s_ble.relayAudioPriority = (relayAudioPriorityArg == "on");` then `BleLinkManager::SetDefaultRelayAudioPriorityEnabled(s_ble.relayAudioPriority);` BEFORE `Simulator::Run()`.
   - In `AudioTick` (around line 199-263): after creating the audio packet, attach `BleTxClassTag(BleTxClassTag::PRIORITY)` ONLY IF `s_ble.relayAudioPriority` is true. The tag rides through the routing engine and lands on every relay LM dequeue along the path. (Stamping unconditionally would work too because tag is read only when LM `m_relayAudioPriorityEnabled` is true, but conditional stamping makes diff smaller and intent clearer.)

**Total**: 7 hunks, 6 files (ble-tx-class-tag is one logical hunk over .h+.cc), ~165 net lines. Architect N MED-band estimate; matches AFCD's 191-line shape at byte level.

## Default-off byte-identity strategy

With `--relayAudioPriority=off` (default) at TC10/TC26:
- AudioTick does not attach `BleTxClassTag` → BBM's frag loop never sees a priority tag → all items route to `m_queue` (legacy path) → `m_priorityQueue` stays empty for the whole run.
- Even if BBM did stamp PRIORITY (defensive scenario), `m_relayAudioPriorityEnabled = false` means SendNextPacket skips the priority branch → behaviour equals legacy single-FIFO.
- New constants/static defaults / new BleConfig field have legacy values that don't fire any new branch.

**Smoke verification per hunk** (Phase 2):
- After H1+H1b+H2+H3+H4 (LM + BBM scaffolding only, no suite plumbing yet): single-seed TC10 + TC26 with NO new flag → must reproduce AAS-baseline numbers from `.research-state.md`:
  - TC10 `--tc=10 --hops=3 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop`: video_p99 ~22 ms / audio_p99 ~12 ms.
  - TC26 `--tc=26 --hops=5 --routing=2 --phy=2 --ci=12 --audioAlign=firstHop`: video_p99 ~82 ms (single-seed — paired n=20 expected).
- After H5+H6 (CLI knob + AudioTick stamping): `--relayAudioPriority=off` arm reproduces baseline byte-identical; `--relayAudioPriority=on` arm runs cleanly without crash and produces non-zero rx counts.
- Smoke is single-seed only; tester owns the n=30 paired sweep + analyst owns MATCH/MISMATCH.

## Harness-state-baseline diff (NEW gate per CUAP postmortem)

This is the load-bearing section. ARID must demonstrate that its installed state DIFFERS from baseline harness state at the TARGET regime.

**Baseline harness state at relay LM TX queue**:
- File: `src/ble/model/ble-link-manager.cc` line 958, function `BleLinkManager::SendNextPacket`.
- Code: `Ptr<QueueItem> item = m_queue->Dequeue();` — single FIFO Dequeue from one `m_queue` (`DropTailQueue<QueueItem>`, allocated at line 89-91 in the ctor).
- BBM enqueue at `ble-bb-manager.cc:885` writes EVERY received packet to `activeLinkManager->GetQueue()->Enqueue(item)` regardless of class.
- **Verdict**: relay LM has NO class awareness. Drain order = arrival order = whichever `BleBBManager::HandlePacket` saw first from the device queue.
- `SetupLinearChain(maxSlots=2)` produces bipartite anchor stagger (the CUAP trap), but does NOTHING about intra-CE PDU ordering. Audio and video PDUs landing in the same CE drain in arrival order.

**ARID-installed state**:
- Audio PDUs (tagged `BleTxClassTag::PRIORITY`) land in `m_priorityQueue`; video/chat/control land in `m_queue`.
- `SendNextPacket` drains 1 audio PDU (cap=1) ahead of any video PDUs in the same CE, then drains video as before.
- MD bit becomes union of both queues.

**Why the two states DIFFER at TARGET regime (TC26 H=5 / CI=15 ms)**:

Joint H.264 (460 B / 30 fps → 2 LL PDUs/frame at 2M PHY DLE) + Opus (80 B / 50 pps → 1 LL PDU). At each relay's CE start, the queue can contain: 0+ video PDUs (from prior frames not yet drained or fresh frame just arrived) + 0-1 audio PDUs.

Ratio analysis at TC26 chain N=2 / CI=15 ms / slotStep=7500 µs:
- Audio inter-arrival: 20 ms → 0.75 audio PDU per relay-CE on average (since CE period 7.5 ms or 15 ms depending on bipartite phase).
- Video frame inter-arrival: 33.3 ms → 0.45 frames-per-relay-CE → ≈ 0.9 video PDUs/relay-CE on average (2 PDUs/frame).
- P(audio AND video both queued at a relay CE) is non-trivial — the architect estimates "non-trivial fraction" (memory_facts:189-194).

Under baseline harness (single FIFO), drain order at a binding CE is whichever PDU `BBM::HandlePacket` enqueued first: **roughly 50% of binding CEs the video pair is in front of audio** (audio arrives upstream after the previous CE's video burst started forwarding, so when both reach the next relay's queue, the video burst typically lands first in BBM frag-loop order). That is, baseline drain order coincides with audio-first by chance ~25-50% of the time at most binding CEs. Under ARID, the audio-first order is **deterministic for 100% of binding CEs**.

The state diff is therefore: **ARID forces audio ahead in 50-75% of binding CEs that baseline harness drained video-first**. This is a large structural difference at TC26's binding regime — NOT a CUAP-style modular no-op.

**Why this is not an LM-source issue (the "AAS-already-deterministic" worry)**:
AAS aligns audio source TIMING (when AudioTick fires) but does NOT change relay-LM intra-CE drain ORDER. AAS-paced audio still goes through `BBM::HandlePacket` → `m_queue->Enqueue` like every other PDU; whether it lands at queue head or tail at relay i depends on what video PDUs arrived at relay i in the same window. AAS's effect saturates at H=1 (the source LM). Relay 1..H-1 see audio with whatever ordering their own `m_queue` fills up.

## Predicate-binding-frequency at TARGET regime (per AGV § 5)

Predicate: "audio PDU pending at relay LM at CE start".

Quantitative derivation at TC26 H=5 / CI=15 ms / 50 audio pps:
- Audio source rate: 1 packet per 20 ms.
- Per-relay CE rate: at chain N=2 with maxSlots=2, each forward LM gets a CE every 15 ms (the slot picker at `i % 2 = 0/1` alternates, but each LM still wakes once per CI).
- Audio packets per relay-CE: 15 / 20 = 0.75.
- P(at least one audio PDU at a relay's CE) ≈ 1 − e^{-0.75} ≈ 0.53 by Poisson approximation, conservatively ≥ 0.5 by simple ratio bookkeeping.

Predicate binds on roughly **half the relay CEs**. Per relay, per second: ≈ 33 binding CEs out of 67. Across H-1 = 4 relays: ≈ 132 binding events/second.

Δ_given_binding: when bound, audio PDU previously waited behind a 2-PDU video burst (RT_video × 2 = 2784 µs). Audio-first drain saves up to 1 × video_RT (1392 µs) per binding event, OR the entire CI of additional audio-HOL latency if that audio would have been displaced into the next CE by the cap. The HOL term itself is the architect-named ~14 ms gap; ARID is designed to recover most of it.

**Score**: Δ_given_binding × P(binding) is non-zero and structural at TARGET regime.

**Predicate is NOT silently absorbed by `SetupLinearChain` (CUAP trap)**: `SetupLinearChain(maxSlots=2)` operates on **anchor offsets**, not on **intra-CE PDU ordering**. The slot picker picks WHEN each LM's CE wakes (mod CI); ARID picks WHICH PDU drains first INSIDE each CE. Two orthogonal axes. The harness explicitly does not touch intra-CE drain order — it would have to change `m_queue->Dequeue` for the trap to apply.

**Predicate is NOT a TC11 displacement-regression carrier (AFCD trap)**: TC11 is queue-deep (CI=7.5 ms / slotStep=3750 µs) where 1 audio in front displaces 1 video into next CE. TC26 is queue-shallow (slotStep=7500 µs) where 1 audio + 2 video PDUs + IFS = 740 + 2×1392 + 2×150 = 3824 µs ≪ 7500 µs. Audio-first reorder shifts video PDU 1 within the SAME CE; no cross-CE displacement.

## Spec-compliance argument per touched invariant

Citing `biri-biri/docs/ble-spec-constraints.md`:

1. **T_IFS = 150 µs** (line 134): UNCHANGED. ARID does not modify the IFS gap or the LL state machine that emits it. Both queues feed the same `m_currentPacket` slot via the same `SetCurrentPacket` path.
2. **Per-CE budget** (lines 72-92, slotStep formula at line 83 `slotStep = CI / N` for chain): UNCHANGED. ARID does not extend `m_endOfCurrentWindow`. Drain ordering is a within-budget reordering only. Per-CE PDU count is bounded by the same `slotTime / RT_per_PDU` cap.
3. **MD bit (More Data)** (BLE Core Spec Vol 6 Pt B §2.4.2.2, established fact: MD = "more data queued"): EXTENDED to union over `m_priorityQueue ∪ m_queue`. This is the spec-correct generalisation when the controller has multiple internal queues — MD must be true iff *any* queue is non-empty. Same shape as AFCD validated finding.
4. **Anchor independence** (`m_nextWindow` / `PrepareNextTransmitWindow`): UNCHANGED. ARID touches `SendNextPacket` and `StartTransmitWindow` for queue dispatch + counter reset; no changes to anchor scheduling.
5. **CI floor 7.5 ms** (line 68): UNCHANGED. No CI manipulation.
6. **Connection event PDU ordering** (Vol 6 Pt B §4.5.6 — NOT specified by spec; "implementation-defined"): per `architect/memory_facts.md` "Established facts": "the spec fixes T_IFS, MD semantics, ACK timing, CE termination, but not which PDU goes first when the LM has a mixed-type queue". ARID exploits this implementation-defined freedom by installing a deterministic two-class drain.
7. **L2CAP CID semantics**: UNCHANGED. Simulator does not model L2CAP CIDs at PDU level; fragmentation is keyed by `(src_addr, fragId)`. Audio (80 B = single PDU = single fragId) and video (multi-PDU = own fragId) interleave at full-PDU granularity without corrupting reassembly. Same observation as AFCD validated finding.
8. **PHY rate / TX time** (lines 28-62): UNCHANGED. No PDU size or modulation change.
9. **On-air bit format**: UNCHANGED. `BleTxClassTag` is an ns-3 PacketTag (host-side metadata), zero serialised wire bytes.

## Telemetry definition

The existing `RtcDeliveryHook` already produces `g_audioOwdSamples` and `g_videoOwdSamples` raw vectors (AAS-imported, percentile helper at `PercentileMs`). ARID adds NO new telemetry — it relies on the existing per-flow OWD percentile output. Tester sweeps n=30 paired arms; analyst computes paired Δaudio_p99 / Δvideo_p99 from the existing RTC_RESULT lines.

New flag `relayAudioPriority=on/off` is added to the RTC_RESULT line for arm identification (analyst keys MATCH/MISMATCH on it).

NOT included in this report: predicted Δ values. Analyst owns the prediction.

## Risks & open questions for spec-reviewer Pass 0

1. **AAS-on default + ARID predicate-binding overlap**. AAS's source-side audio alignment at the source LM means audio reaches relay 1 with reduced phase noise. Whether AAS pre-pacing partially absorbs ARID's HOL-recovery (analogous to how `SetupLinearChain` absorbed CUAP) needs Pass-0 adjudication. **My read**: AAS reduces W_1 (audio source-to-relay-1 wait), not the audio-HOL-at-relay-i term — the two terms are additive in the chain decomposition. AAS-aligned audio still queues behind video-burst at relay 1's `m_queue` if video arrived first at relay 1. ARID's effect at relays 1..H-1 is preserved.

2. **MD-bit union semantic re-stamp at the AFCD-style line set**. There are 3-4 sites in `SendNextPacket` / `SetMyLastMD` / keepalive paths that compute "queue empty?". All must use the union form. AFCD validated this shape; I'll mirror its exact line set during H3.

3. **BBM frag-loop tag re-stamp**. `Packet::CreateFragment()` does NOT preserve PacketTags by default (AFCD memory.md confirmed via the explicit re-stamp in BBM). H4 must add `fragPkt->AddPacketTag(BleTxClassTag(PRIORITY))` inside the frag loop when the parent SDU was priority. Audio at 80 B never fragments (single PDU), but H264 video at 460 B does fragment to 2 PDUs — and since video is BULK, no re-stamp is needed for video. The re-stamp only matters if a PRIORITY-tagged SDU exceeds 244 B; defensive against future audio-codec bumps.

4. **Single-knob refinement vs cap-as-CLI**. Architect N specifies cap=1 default; I'm hardwiring the constant. If the analyst later wants a cap-sweep (1 vs 2), it'd be a Phase 2 follow-up adding `--relayAudioCap=N`. Out of scope this round.

5. **Boundary call: source LM no-op**. ARID's priority drain runs at every LM (source + relays). At the source LM under AAS pacing, audio inter-arrival 20 ms > CI 15 ms means most CEs see ≤1 audio PDU; cap=1 is a no-op there. Reviewer should confirm "no-op at source LM under AAS" is acceptable architecturally vs adding a per-LM `is_relay` predicate. **My read**: deploying uniformly is simpler, spec-clean (source and relays use identical LL behaviour), and matches AFCD's validated shape.

## Master scenario coverage

- **TC26 H=5 chain CI=15 ms biribiri=off AOMDV 2M PHY joint H.264+Opus AAS firstHop on** — primary. Paired arms `--relayAudioPriority={off,on}`, n=30. Metric of interest: Δaudio_p99 (architect: "drop toward W_i floor"); guard: Δvideo_p99 within ±1σ_paired of zero.
- **TC10 H=3 sanity**: must not regress audio mean vs AAS-baseline. ARID at cap=1 should be at-or-better than AFCD-cap=2.
- **TC11 OUT OF SCOPE** (queue-deep displacement regime; ARID does not enable here; this is deployment scope, not mechanism).

## Sequence of changes (Phase 2 tick boxes)

- [x] Phase 1 — design plan (this doc) — PASS-0 PASSed (`spec-methodology-reviewer/reports/20260604T041955Z-ARID-pass0.md`)
- [x] H1+H1b — `ble-tx-class-tag.{h,cc}` + CMakeLists registration — commit `ad94de152`
- [x] H2 — `ble-link-manager.h` declarations — commit `2d7f74ce0` (combined with H3)
- [x] H3 — `ble-link-manager.cc` body (priority drain + counter reset + MD union + ctor + static default) — commit `2d7f74ce0`
- [x] H4 — `ble-bb-manager.cc` BBM tag-aware enqueue + frag-loop re-stamp — commit `aad17ec97`
- [x] H5 — `BleConfig.h` field — commit `5ff1c9c84`
- [x] H6 — `ble-suite-rtc.cc` CLI flag + AudioTick stamp + RTC_RESULT — commit `e36d98cef`
- [x] Smoke verification per hunk (TC10 + TC26 single-seed; default-off byte-identity)
- [x] Build clean (`./ns3 build` with clang-18)
- [x] Final commit `git status` clean (only untracked `.research-state.md` — debugger-owned, not coder-modifiable)

## Open questions for master / Pass 0

- (none blocking; Pass 0 PASSed; awaiting Pass A)
