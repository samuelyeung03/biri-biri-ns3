// ble-suite-rtc.cc — Video RTC over BLE Mesh Test Suite
//
// 25 test cases across 8 groups modelling bit-chat video RTC parameters.
// NO dependency on ble-common.h — uses AodvEngine directly.

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/mobility-module.h"
#include "ns3/packet-socket-helper.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"
#include "ns3/ble-tx-class-tag.h"
#include "ns3/ble-phy.h"

#include "../src/protocol/AodvRouting.h"
#include "../src/protocol/AodvNodeEngine.h"
#include "../src/protocol/FloodRouting.h"
#include "../src/model/BleConfig.h"
#include "../src/model/SimConfig.h"
#include "../src/model/SimContext.h"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <algorithm>

using namespace ns3;

// Phase 6f: legacy `g_*` mirror globals deleted. They were never written
// in this TU (BLE_LEGACY_MIRROR_GLOBALS not defined), and nothing in this
// TU read them — pure dead symbol definitions left over from pre-Phase-3.

static constexpr int RELAY_MAX_RETRIES = 7;
struct RelayEntry {
    Ptr<Packet> pkt;
    uint32_t fromNode;
    uint32_t toNode;
    int retriesLeft;
};

// ── Local state ──────────────────────────────────────────────────────────
static NodeContainer       s_nodes;
static NetDeviceContainer  s_bleDevices;
static std::shared_ptr<SimContext> s_ctx;
static double              s_simTime = 30.0;
static double              s_dataStartTime = 3.0;
static BleConfig           s_ble;
static SimConfig           s_sim;

// Phase 6g: legacy Handle* stubs deleted along with BleNode.h's legacy
// dispatch branch.

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// (s_engine, InitEngine, MakeEngineCallbacks dispatch removed in
// Phase 3c — replaced by the per-node engine owned by BleNode.)

// ── Stream constants ─────────────────────────────────────────────────────
// Round-9 regime-setup (2026-06-07): VIDEO_PKT_SZ / AUDIO_PKT_SZ /
// VIDEO_INTERVAL / AUDIO_INTERVAL dropped `const` so the post-CLI-parse
// block in main() can override them when --videoKbps / --audioKbps > 0.
// Legacy defaults (videoKbps=0, audioKbps=0) leave them at the byte-identical
// values 460 B / 100 ms (video) and 90 B / 20 ms (audio).
static uint32_t VIDEO_PKT_SZ  = 460;
static uint32_t AUDIO_PKT_SZ  = 90;
static const uint32_t CHAT_PKT_SZ   = 200;
static const uint32_t PING_PKT_SZ   = 8;
static const uint32_t IDR_FRAGMENTS = 48;

static Time VIDEO_INTERVAL = MilliSeconds(100);
static Time AUDIO_INTERVAL = MilliSeconds(20);
static const Time CHAT_INTERVAL  = MilliSeconds(500);
static const Time PING_INTERVAL  = MilliSeconds(1000);

// ── Per-stream state ─────────────────────────────────────────────────────
static uint32_t g_videoSeq = 0, g_audioSeq = 0, g_chatSeq = 0, g_pingSeq = 0;
static uint64_t g_videoRx  = 0, g_audioRx  = 0, g_chatRx  = 0, g_pingRx  = 0;
static uint64_t g_videoOwdSumUs = 0, g_audioOwdSumUs = 0;
static uint64_t g_audioOwdSumSqUs = 0;
static uint64_t g_pingOwdSumUs = 0;
static uint64_t g_idrRx = 0;
static uint32_t g_idrSent = 0;

// AAS (H-2026-06-03) telemetry: raw OWD samples for percentile reporting.
static std::vector<uint64_t> g_audioOwdSamples;
static std::vector<uint64_t> g_videoOwdSamples;

static uint32_t g_flow2Src2 = 0, g_flow2Dst2 = 0;
static uint32_t g_flow2Seq2 = 0;
static uint64_t g_flow2Rx2  = 0, g_flow2OwdSumUs2 = 0;

// ── TC-level parameters ───────────────────────────────────────────────────
static uint32_t g_tcNum      = 1;
static uint32_t g_phyMode    = 2;
static uint32_t g_tcCi       = 6;
static bool     g_tcNoise    = true;
static bool     g_tcCis = false;
static bool     g_tcNoCig    = false;  // PATH-BUDGET-ISOLATE: skip StartCig in
                                       // UpgradePathToCis. Path uses regular
                                       // scheduler at reduced CI with budget-
                                       // isolated slots.
static uint32_t g_tcPostRouteCi = 0;  // HWY-MODPORT: per-link post-route CI in
                                       // 1.25 ms units. 0 = disabled (default,
                                       // preserves byte-identity). When >0 AND
                                       // g_tcCis=true, the highway gate
                                       // (CI-reduce TLV + CIS pipeline install)
                                       // fires on the engine-side discovery
                                       // commit.
static uint32_t g_tcClm      = 0;
static uint32_t g_bgCoalesceM = 0;  // BG-COALESCE: 0=off; N>0 → every N-th CIG fire is bg maintenance
static std::string g_queueWiden = "off"; // QUEUE-WIDEN: widen cisWindow when relay queue >= 2 PDUs
static std::string g_tcRun   = "A";
static double   g_tcDistance = 10.0;
static bool     g_enableVideo = false;
static bool     g_enableAudio = false;
static bool     g_enableChat  = false;
static bool     g_enablePing  = false;
static bool     g_enableIdr   = false;
static bool     g_enableFlow2 = false;
static uint32_t g_tcHops     = 3;

// AAS (H-2026-06-03) flag: source-side audio pacing policy.
//   off       — preserve baseline 20ms-fixed inter-arrival cadence.
//   firstHop  — schedule next AudioTick at (next source→relay1 CE anchor − Δ_safe).
static std::string g_audioAlign = "off";

// AVS (H-2026-06-05) flag: source-side video pacing policy.
//   off       — preserve baseline VIDEO_INTERVAL-fixed cadence.
//   firstHop  — schedule next VideoTick at (next source→relay1 CE anchor − Δ_safe).
static std::string g_videoAlign = "off";

// Tester seed plumbing (per master directive, option (b)): CommonSetup calls
// RngSeedManager::SetRun(1) unconditionally so --RngRun is overwritten. We
// expose --seed=N here and re-apply RngSeedManager::SetRun(g_seed) after the
// per-TC setup has run, before Simulator::Run().
static uint32_t g_seed = 1;

// Round-9 regime-setup (2026-06-07): user-tunable codec rates and peer cap
// for TC25/TC27. Defaults (=0) preserve byte-identical legacy behavior:
//   --videoKbps=0  → keep VIDEO_PKT_SZ=460 / VIDEO_INTERVAL=100ms (= 36.8 kbps).
//   --audioKbps=0  → keep AUDIO_PKT_SZ=90 / AUDIO_INTERVAL=20ms (= 36.0 kbps).
//   --maxPeers=0   → keep each TC's hardcoded peer cap
//                    (TC25=5, TC27=4; chain TCs unaffected).
// When --videoKbps>0, main() overrides VIDEO_PKT_SZ to ceil(videoKbps×125÷fps)
// at fps=30 (frame interval = 33.333ms) so 300 kbps → 1250 B/frame.
// When --audioKbps>0, main() overrides AUDIO_PKT_SZ at the legacy 50 fps
// (interval=20ms) so 80 kbps → 200 B/frame.
// When --maxPeers>0, TC25/TC27 use that value instead of their hardcoded cap.
static uint32_t g_videoKbps = 0;
static uint32_t g_audioKbps = 0;
static uint32_t g_maxPeers  = 0;

// RACAD-AUDIO (round 12): per-LM audio drain-first.
//   off  — legacy single-FIFO (byte-identical).
//   on   — per-LM TX FIFO split; audio drains first uncapped.
static std::string g_racadAudio = "off";

// TRIGGER-FORWARD: event-driven relay forwarding. After inbound CIG-managed
// slave CE completes on a relay node, immediately trigger outbound CIG entry.
//   off  — legacy behavior (wait for next fixed CIG tick, byte-identical).
//   on   — trigger outbound after 200us guard post-inbound CE.
static std::string g_triggerForward = "off";

// FRAME-ALIGN (H-2026-06-09): align video emit interval to path-CE period
// so each CE carries exactly 1 video PDU (no burst accumulation).
//   off  — legacy behavior (VIDEO_INTERVAL / VIDEO_PKT_SZ from --videoKbps).
//   on   — VIDEO_INTERVAL = postRouteCi × 1.25ms; VIDEO_PKT_SZ sized to
//           maintain videoKbps at that emit rate.
static std::string g_frameAlign = "off";
static uint64_t g_frameAlignEmitCount = 0;
// STRICT CE WINDOW (H-2026-06-09): when "on", BleLinkManager terminates the
// CE if remaining time < 1200us (one full PDU RT at 244B/2M). Prevents
// window overshoot. Default "off" preserves legacy 3-PDU/CE at 200B.
static std::string g_strictCeWindow = "off";
// ZEPHYR-CE-TERM: when "on", CIG-managed CEs skip time-based termination
// and run until MD=0 or CIG ticker preemption. Default "off" preserves legacy.
static std::string g_zephyrCe = "off";
// PKT_TRACE: when "on", emit per-PDU trace lines to stdout showing the
// full journey of each video/audio PDU through the CIG pipeline.
// Default "off" preserves byte-identical output (no trace lines).
static std::string g_pktTrace = "off";
// FRAME-ALIGN multi-PDU: how many PDUs to emit per VideoTick. Computed at
// setup based on CE window size, payload, and strictCeWindow setting.
static uint32_t g_frameAlignPdusPerCe = 1;
static uint32_t g_frameAlignPdusOverride = 0; // 0=auto-compute; N>0=force N PDUs/emit
static const ns3::Time AUDIO_ALIGN_SAFE = ns3::MicroSeconds(200);
static const ns3::Time VIDEO_ALIGN_SAFE = ns3::MicroSeconds(200);

// AAS: nominal grid time for the *next* audio emission. Advances by exactly
// AUDIO_INTERVAL each tick so the average emission rate stays 50 pps even
// when individual frames are shifted within their 20ms window to align
// with the next CE anchor. When g_audioAlign == "off" the actual fire time
// equals the nominal grid time (byte-identical to baseline).
static ns3::Time g_audioNextNominal = ns3::Seconds(0);

// AVS (H-2026-06-05): nominal grid time for the *next* video emission.
// Mirrors g_audioNextNominal: advances by VIDEO_INTERVAL each tick so the
// average emission rate is preserved (1/VIDEO_INTERVAL) even when individual
// frames are shifted within their codec window to align with the next
// source-LM CE anchor. When g_videoAlign == "off" the actual fire time
// equals the nominal grid time (byte-identical to baseline).
static ns3::Time g_videoNextNominal = ns3::Seconds(0);

static const uint32_t VIDEO_SEQ_BASE = 0x00000000u;
static const uint32_t AUDIO_SEQ_BASE = 0x10000000u;
static const uint32_t CHAT_SEQ_BASE  = 0x20000000u;
static const uint32_t PING_SEQ_BASE  = 0x30000000u;

// Round-9 regime-setup (2026-06-07): VIDEO_STRIPPED / AUDIO_STRIPPED dropped
// `const` so they can be recomputed in main() after --videoKbps / --audioKbps
// override VIDEO_PKT_SZ / AUDIO_PKT_SZ. Legacy defaults preserve 467 / 97.
static uint32_t VIDEO_STRIPPED = VIDEO_PKT_SZ + 7;
static uint32_t AUDIO_STRIPPED = AUDIO_PKT_SZ + 7;
static const uint32_t CHAT_STRIPPED  = CHAT_PKT_SZ  + 7;
static const uint32_t PING_STRIPPED  = PING_PKT_SZ  + 7;

static void ResetRtcCounters()
{
    g_videoSeq = g_audioSeq = g_chatSeq = g_pingSeq = 0;
    g_videoRx  = g_audioRx  = g_chatRx  = g_pingRx  = 0;
    g_videoOwdSumUs = g_audioOwdSumUs = g_audioOwdSumSqUs = 0;
    g_pingOwdSumUs = 0;
    g_idrRx = 0; g_idrSent = 0;
    g_flow2Seq2 = g_flow2Rx2 = g_flow2OwdSumUs2 = 0;
    g_audioOwdSamples.clear();
    g_videoOwdSamples.clear();
    g_audioNextNominal = ns3::Time(0);
    g_videoNextNominal = ns3::Time(0);
    // Round-10 RERR-frequency probe: zero process-global RERR counters
    // so RTC_RESULT exposes per-seed counts. Pure telemetry; no semantic
    // change to AODV/AOMDV behavior.
    AodvNodeEngine::s_rerrEmittedTotal  = 0;
    AodvNodeEngine::s_rerrReceivedTotal = 0;
    // Round-15 radio airtime utilization probe: zero PHY-level counters.
    BlePhy::s_totalTxNs = 0;
    BlePhy::s_totalRxNs = 0;
    BlePhy::s_txCount   = 0;
    BlePhy::s_rxCount   = 0;
    // FRAME-ALIGN telemetry.
    g_frameAlignEmitCount = 0;
    // BG-COALESCE / adaptive CIG telemetry.
    BleBBManager::s_bgMaintTotal = 0;
    BleBBManager::s_cigNarrowTotal = 0;
    BleBBManager::s_cigWideTotal   = 0;
    BleBBManager::s_queueWidenTotal = 0;
    // Round-18 CE duration telemetry: zero all counters.
    BleLinkManager::s_ceCigCount = 0;
    BleLinkManager::s_ceBgCount = 0;
    BleLinkManager::s_ceCigDurSumUs = 0;
    BleLinkManager::s_ceBgDurSumUs = 0;
    BleLinkManager::s_ceCigMaxDurUs = 0;
    BleLinkManager::s_ceBgMaxDurUs = 0;
    BleLinkManager::s_ceCigPduSum = 0;
    BleLinkManager::s_ceBgPduSum = 0;
    BleLinkManager::s_ceCigPreemptCount = 0;
    BleLinkManager::s_ceCigSkipCount = 0;
    // RACAD-AUDIO counter reset.
    BleLinkManager::s_racadAudioDrains = 0;
    // TRIGGER-FORWARD counter reset.
    BleBBManager::s_triggerForwardFires = 0;
    BleBBManager::s_triggerForwardBusy  = 0;
    BleBBManager::s_triggerForwardEmpty = 0;
}

static void RtcDeliveryHook(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs,
                            uint8_t /*hops*/)
{
    // PKT_TRACE: log delivery at sink
    if (g_pktTrace == "on" && (pktSize == VIDEO_STRIPPED || pktSize == AUDIO_STRIPPED)) {
        std::cout << "[DELIVER] t=" << Simulator::Now().GetMicroSeconds()
                  << " node=" << nodeId
                  << " type=" << (pktSize == VIDEO_STRIPPED ? "V" : "A")
                  << " owd_us=" << owdUs
                  << "\n";
    }
    if (pktSize == VIDEO_STRIPPED) {
        g_videoRx++; g_videoOwdSumUs += owdUs;
        g_videoOwdSamples.push_back(owdUs);
    }
    else if (pktSize == AUDIO_STRIPPED) {
        g_audioRx++; g_audioOwdSumUs += owdUs; g_audioOwdSumSqUs += owdUs * owdUs;
        g_audioOwdSamples.push_back(owdUs);
    }
    else if (pktSize == CHAT_STRIPPED && g_enableChat) { g_chatRx++; }
    else if (pktSize == PING_STRIPPED) { g_pingRx++; g_pingOwdSumUs += owdUs; }
    if (g_enableIdr && pktSize == VIDEO_STRIPPED && g_idrRx < IDR_FRAGMENTS) g_idrRx++;
}

// ── Engine setup ─────────────────────────────────────────────────────────
// (RoutingCallbacks/MakeEngineCallbacks/InitEngine deleted in Phase 3c —
// per-node engine is owned and configured by BleNode::CreateRoutingEngine,
// invoked from StartApplication. The SimContext perPktDeliveryHook still
// drives RtcDeliveryHook below; the engine fires it via onDelivery.)

static void InstallBleNodes(uint32_t nNodes, const BleConfig& ble, const SimConfig& sim)
{
    for (uint32_t i = 0; i < nNodes; ++i) {
        auto app = CreateObject<BleNode>();
        app->Configure(ble, sim, s_ctx, s_bleDevices, s_nodes);
        s_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(sim.simTime + 0.5));
    }
}

// ── SendSdu replacement: hand to the per-node engine via RoutingManager ──
static void SendSdu(uint32_t src, uint32_t dst, uint32_t seq,
                    Ptr<Packet> pkt, uint32_t srcTxUs)
{
    auto* node = BleNode::GetInstance(src);
    if (node) node->GetRoutingManager().SendData(src, dst, seq, pkt, srcTxUs);
}

// ── Traffic tick functions ────────────────────────────────────────────────
static void VideoTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    // AVS (H-2026-06-05): mirror AAS for the video stream. Lazy-init the
    // nominal grid on the first call. Subsequent ticks always advance by
    // exactly VIDEO_INTERVAL so the average rate is preserved regardless of
    // how individual fire times are shifted within their codec window.
    if (g_videoNextNominal == Time(0)) g_videoNextNominal = Simulator::Now();

    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    // FRAME-ALIGN multi-PDU: emit g_frameAlignPdusPerCe packets per tick.
    // Each PDU is VIDEO_PKT_SZ bytes. When frameAlign=off, pdusPerCe=1
    // so this loop runs once (byte-identical to legacy single-emit).
    uint32_t numPdus = (g_frameAlign == "on") ? g_frameAlignPdusPerCe : 1u;
    for (uint32_t i = 0; i < numPdus; i++) {
        Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + s_sim.gattOverhead);
        // RACAD-AUDIO: tag video PDUs so relay-side EnqueueClassed can route
        // them to m_videoQueue. Only when flag is on (no tag at default-off).
        if (g_racadAudio == "on") {
            BleTxClassTag tag(BleTxClassTag::VIDEO);
            pkt->AddPacketTag(tag);
        }
        uint32_t seq = VIDEO_SEQ_BASE + g_videoSeq++;
        // PKT_TRACE: log video PDU emission
        if (g_pktTrace == "on") {
            std::cout << "[EMIT_VIDEO] t=" << nowUs
                      << " seq=" << seq << " pdu_i=" << i
                      << " sz=" << VIDEO_PKT_SZ
                      << "\n";
        }
        SendSdu(s_sim.srcNode, s_sim.dstNode, seq, pkt, nowUs);
    }
    if (g_frameAlign == "on") g_frameAlignEmitCount += numPdus;

    g_videoNextNominal += VIDEO_INTERVAL;
    Time nextFire = g_videoNextNominal;

    if (g_videoAlign == "firstHop") {
        // Per-packet anchor-alignment trace (instrumentation only — does not
        // alter AVS behavior). Captures the raw GetNextCeAnchor() value and
        // whether this tick shifted to anchor-derived fire vs. nominal grid.
        Time anchorRaw = Time(0);
        bool tookAnchorPath = false;
        auto* srcNode = BleNode::GetInstance(s_sim.srcNode);
        if (srcNode) {
            const auto& cb = srcNode->GetRoutingManager().GetCallbacks();
            uint32_t firstHop = UINT32_MAX;
            if (cb.getNextHop) firstHop = cb.getNextHop(s_sim.srcNode, s_sim.dstNode);
            if (firstHop != UINT32_MAX && firstHop != s_sim.srcNode) {
                Time anchor = srcNode->GetNextOutboundCeAnchor(firstHop);
                anchorRaw = anchor;
                // Walk forward by CI to find the latest anchor in (Now, nominal].
                // Land Δ_safe before that anchor. If no anchor falls in the
                // codec window, fall back to the nominal grid (no shift).
                if (anchor > Simulator::Now()) {
                    // Use path-CI stride when CIG-managed (postRouteCi),
                    // otherwise fall back to bg-CI. Fixes anchor-walk stepping
                    // at 150ms instead of 7.5ms on CIG paths.
                    uint32_t ciUnits = (g_tcCis && g_tcPostRouteCi > 0)
                                       ? g_tcPostRouteCi
                                       : s_ble.connIntervalUnits;
                    Time ci   = MicroSeconds(ciUnits * 1250u);
                    Time best = Time(0);
                    Time a    = anchor;
                    int guard = 0;
                    while (a <= g_videoNextNominal && guard++ < 64) {
                        best = a;
                        if (ci <= MicroSeconds(0)) break;
                        a = a + ci;
                    }
                    if (best > Simulator::Now()) {
                        Time target = best - VIDEO_ALIGN_SAFE;
                        if (target > Simulator::Now() && target <= g_videoNextNominal) {
                            nextFire = target;
                            tookAnchorPath = true;
                        }
                    }
                }
            }
        }
        std::cout << "AVS_TRACE seq=" << (g_videoSeq - 1)
                  << " now_us=" << Simulator::Now().GetMicroSeconds()
                  << " anchor_us=" << anchorRaw.GetMicroSeconds()
                  << " path=" << (tookAnchorPath ? "anchor" : "fallback")
                  << " nominal_us=" << g_videoNextNominal.GetMicroSeconds()
                  << " chosen_us=" << nextFire.GetMicroSeconds()
                  << "\n";
    }

    Time delay = nextFire - Simulator::Now();
    if (delay <= MicroSeconds(0)) delay = VIDEO_INTERVAL;  // safety
    Simulator::Schedule(delay, &VideoTick);
}

static void AudioTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    // AAS: lazy-init the nominal grid on the first call. Subsequent ticks
    // always advance by exactly AUDIO_INTERVAL so the average rate is 50 pps
    // regardless of how individual fire times are shifted.
    if (g_audioNextNominal == Time(0)) g_audioNextNominal = Simulator::Now();

    Ptr<Packet> pkt = Create<Packet>(AUDIO_PKT_SZ + s_sim.gattOverhead);
    // RACAD-AUDIO: tag audio PDUs as PRIORITY so relay-side EnqueueClassed
    // routes them to m_audioQueue for drain-first. Only when flag is on.
    if (g_racadAudio == "on") {
        BleTxClassTag tag(BleTxClassTag::PRIORITY);
        pkt->AddPacketTag(tag);
    }
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(s_sim.srcNode, s_sim.dstNode, AUDIO_SEQ_BASE + g_audioSeq++, pkt, nowUs);

    g_audioNextNominal += AUDIO_INTERVAL;
    Time nextFire = g_audioNextNominal;

    if (g_audioAlign == "firstHop") {
        // Per-packet anchor-alignment trace (instrumentation only — does not
        // alter AAS behavior). Captures the raw GetNextCeAnchor() value and
        // whether this tick shifted to anchor-derived fire vs. nominal grid.
        Time anchorRaw = Time(0);
        bool tookAnchorPath = false;
        auto* srcNode = BleNode::GetInstance(s_sim.srcNode);
        if (srcNode) {
            const auto& cb = srcNode->GetRoutingManager().GetCallbacks();
            uint32_t firstHop = UINT32_MAX;
            if (cb.getNextHop) firstHop = cb.getNextHop(s_sim.srcNode, s_sim.dstNode);
            if (firstHop != UINT32_MAX && firstHop != s_sim.srcNode) {
                Time anchor = srcNode->GetNextOutboundCeAnchor(firstHop);
                anchorRaw = anchor;
                // Walk forward by CI to find the latest anchor in (Now, nominal].
                // Land Δ_safe before that anchor. If no anchor falls in the
                // codec window, fall back to the nominal grid (no shift).
                if (anchor > Simulator::Now()) {
                    // Use path-CI stride when CIG-managed (postRouteCi),
                    // otherwise fall back to bg-CI. Fixes anchor-walk stepping
                    // at 150ms instead of 7.5ms on CIG paths.
                    uint32_t ciUnits = (g_tcCis && g_tcPostRouteCi > 0)
                                       ? g_tcPostRouteCi
                                       : s_ble.connIntervalUnits;
                    Time ci   = MicroSeconds(ciUnits * 1250u);
                    Time best = Time(0);
                    Time a    = anchor;
                    int guard = 0;
                    while (a <= g_audioNextNominal && guard++ < 64) {
                        best = a;
                        if (ci <= MicroSeconds(0)) break;
                        a = a + ci;
                    }
                    if (best > Simulator::Now()) {
                        Time target = best - AUDIO_ALIGN_SAFE;
                        if (target > Simulator::Now() && target <= g_audioNextNominal) {
                            nextFire = target;
                            tookAnchorPath = true;
                        }
                    }
                }
            }
        }
        std::cout << "AAS_TRACE seq=" << (g_audioSeq - 1)
                  << " now_us=" << Simulator::Now().GetMicroSeconds()
                  << " anchor_us=" << anchorRaw.GetMicroSeconds()
                  << " path=" << (tookAnchorPath ? "anchor" : "fallback")
                  << " nominal_us=" << g_audioNextNominal.GetMicroSeconds()
                  << " chosen_us=" << nextFire.GetMicroSeconds()
                  << "\n";
    }

    Time delay = nextFire - Simulator::Now();
    if (delay <= MicroSeconds(0)) delay = AUDIO_INTERVAL;  // safety
    Simulator::Schedule(delay, &AudioTick);
}

static void ChatTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(CHAT_PKT_SZ + s_sim.gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(s_sim.srcNode, s_sim.dstNode, CHAT_SEQ_BASE + g_chatSeq++, pkt, nowUs);
    Simulator::Schedule(CHAT_INTERVAL, &ChatTick);
}

static void PingTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(PING_PKT_SZ + s_sim.gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(s_sim.srcNode, s_sim.dstNode, PING_SEQ_BASE + g_pingSeq++, pkt, nowUs);
    Simulator::Schedule(PING_INTERVAL, &PingTick);
}

static void IdrBurst()
{
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    for (uint32_t i = 0; i < IDR_FRAGMENTS; ++i) {
        Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + s_sim.gattOverhead);
        SendSdu(s_sim.srcNode, s_sim.dstNode, VIDEO_SEQ_BASE + g_videoSeq++, pkt, nowUs);
        g_idrSent++;
    }
    if (g_enableVideo) Simulator::Schedule(VIDEO_INTERVAL, &VideoTick);
}

static void Flow2Tick2()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + s_sim.gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_flow2Src2, g_flow2Dst2, VIDEO_SEQ_BASE + g_flow2Seq2++, pkt, nowUs);
    Simulator::Schedule(VIDEO_INTERVAL, &Flow2Tick2);
}

static void ScheduleRtcTraffic()
{
    double t = s_dataStartTime;
    if (g_enableIdr) Simulator::Schedule(Seconds(t), &IdrBurst);
    else if (g_enableVideo) Simulator::Schedule(Seconds(t), &VideoTick);
    if (g_enableAudio) Simulator::Schedule(Seconds(t), &AudioTick);
    if (g_enableChat)  Simulator::Schedule(Seconds(t), &ChatTick);
    if (g_enablePing)  Simulator::Schedule(Seconds(t), &PingTick);
}

// ── BLE config for current TC ─────────────────────────────────────────────
static void ApplyPhyMode(uint32_t phy)
{
    BlePhy::PhyMode mode;
    switch (phy) {
        case 2:  mode = BlePhy::PHY_2M;       break;
        case 8:  mode = BlePhy::PHY_CODED_S8; break;
        case 9:  mode = BlePhy::PHY_CODED_S2; break;
        default: mode = BlePhy::PHY_1M;       break;
    }
    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(mode));
}

static void CommonSetup(uint32_t nNodes, uint32_t simTimeSec = 30)
{
    s_simTime       = static_cast<double>(simTimeSec);
    s_dataStartTime = 3.0;
    s_sim.srcNode       = 0;
    s_sim.dstNode       = nNodes - 1;

    s_ble.connIntervalUnits = g_tcCi;
    s_ble.noLoss            = !g_tcNoise;
    s_ble.txWindowMs        = (g_phyMode == 2) ? 3.6 : 4.5;
    // Round-9 regime-setup (2026-06-07): maxConn tracks --maxPeers when set.
    // Default 0 leaves the legacy hardcoded 4. m_ble.maxConn is read by
    // GattClientManager.TryConnect's peer-cap check and by
    // RescheduleAllNonPathLinks' slot-step calc, so it must match the
    // per-TC link-creation loop's local maxPeers (TC25/TC27) for the
    // non-path scheduler to land slots at the same step.
    s_ble.maxConn           = (g_maxPeers > 0) ? g_maxPeers : 4u;
    s_ble.cis          = g_tcCis;
    s_ble.noCig             = g_tcNoCig;
    s_ble.postRouteCiUnits  = g_tcPostRouteCi;
    s_ble.bgCoalesceM       = g_bgCoalesceM;
    s_ble.queueWiden        = (g_queueWiden == "on");
    s_ble.frameAlignPdus    = g_frameAlignPdusPerCe;
    s_ble.bgCiMult          = 0.0;

    s_sim.nNodes        = nNodes;
    s_sim.simTime       = s_simTime;
    s_sim.packetSize    = 0;
    // TTL=50 matches routing_comparison.cc:354. The legacy value here was 7,
    // which truncated AODV/AOMDV RREQ propagation in 50-node random
    // topologies (TC25/TC27) and produced 0% PDR even when a path existed.
    // For chain TCs (TC10/TC11/TC26 etc., H<=5) the RREQ hopCount never
    // reaches 7 either, so this is byte-identical to the legacy behavior
    // there. Verified: TC10 / TC26 single-seed RTC_RESULT lines match the
    // pre-bump baseline byte-for-byte (debugger smoke-run pre/post diff).
    s_sim.ttl           = 50;
    s_sim.routingMode   = 2;
    s_sim.dataStartTime = s_dataStartTime;

    ApplyPhyMode(g_phyMode);
    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);
    ResetRtcCounters();

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = RtcDeliveryHook;
    s_ctx->AllocNodeVectors(nNodes);

    // Phase 6f: legacy g_node*-vector resets removed (defs deleted above).

    s_nodes = NodeContainer();
    s_nodes.Create(nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);

    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(g_tcNoise));
    // Round-9 regime-setup (2026-06-07): MTU sized for the largest stream
    // payload + AODV header overhead + safety. Legacy default (=600) is
    // preserved unless --videoKbps overrides VIDEO_PKT_SZ above the legacy
    // 460 B. PacketSocket::SendTo rejects packets above device MTU
    // (packet-socket.cc:322); the BB manager will then fragment per-PDU.
    //   appNeed = max(VIDEO_PKT_SZ + gattOverhead, AUDIO_PKT_SZ + gattOverhead,
    //                 CHAT_PKT_SZ + gattOverhead) + AODV-data-hdr-slack(64)
    uint32_t mtu = 600u;
    uint32_t need = std::max({VIDEO_PKT_SZ, AUDIO_PKT_SZ, CHAT_PKT_SZ})
                  + s_sim.gattOverhead + 64u;
    if (need > mtu) mtu = need;
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(mtu);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);

    InstallBleNodes(nNodes, s_ble, s_sim);
}

static void SetupLinearChain(uint32_t nNodes, double dist_m, uint32_t ciUnits,
                              uint32_t maxSlots = 2)
{
    for (uint32_t i = 0; i < nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(i * dist_m, 0, 0));

    Simulator::Schedule(MilliSeconds(200), [nNodes, ciUnits, maxSlots]() {
        for (uint32_t i = 0; i + 1 < nNodes; ++i)
            CreateLink(i, i + 1, ciUnits, s_bleDevices, s_ble, s_ctx,
                       i % maxSlots, maxSlots);
    });
}

static void SetupGrid3x3(uint32_t ciUnits, uint32_t maxSlots = 4)
{
    s_sim.srcNode = 0; s_sim.dstNode = 8;
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t col = 0; col < 3; ++col)
            s_nodes.Get(row * 3 + col)->GetObject<MobilityModel>()->SetPosition(
                Vector(col * 10.0, row * 10.0, 0));

    Simulator::Schedule(MilliSeconds(200), [ciUnits, maxSlots]() {
        CreateLink(0, 1, ciUnits, s_bleDevices, s_ble, s_ctx, 0, maxSlots);
        CreateLink(1, 2, ciUnits, s_bleDevices, s_ble, s_ctx, 1, maxSlots);
        CreateLink(0, 3, ciUnits, s_bleDevices, s_ble, s_ctx, 1, maxSlots);
        CreateLink(3, 4, ciUnits, s_bleDevices, s_ble, s_ctx, 0, maxSlots);
        CreateLink(4, 5, ciUnits, s_bleDevices, s_ble, s_ctx, 1, maxSlots);
        CreateLink(1, 4, ciUnits, s_bleDevices, s_ble, s_ctx, 2, maxSlots);
        CreateLink(3, 6, ciUnits, s_bleDevices, s_ble, s_ctx, 2, maxSlots);
        CreateLink(6, 7, ciUnits, s_bleDevices, s_ble, s_ctx, 0, maxSlots);
        CreateLink(7, 8, ciUnits, s_bleDevices, s_ble, s_ctx, 1, maxSlots);
        CreateLink(4, 7, ciUnits, s_bleDevices, s_ble, s_ctx, 3, maxSlots);
        CreateLink(2, 5, ciUnits, s_bleDevices, s_ble, s_ctx, 0, maxSlots);
        CreateLink(5, 8, ciUnits, s_bleDevices, s_ble, s_ctx, 2, maxSlots);
    });
}

static void ScheduleRouteDiscovery()
{
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(s_sim.srcNode)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        s_sim.srcNode, s_sim.dstNode, {0.7, 1.5, 2.5});
}

static void ScheduleRouteDiscoveryLong()
{
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(s_sim.srcNode)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        s_sim.srcNode, s_sim.dstNode, {0.7, 1.5, 2.5, 4.0, 6.0});
}

// ── Results printer ───────────────────────────────────────────────────────
// AAS (H-2026-06-03): compute p50/p95/p99 of a sorted-on-the-fly samples
// vector. Caller passes a non-const ref because we sort it in place.
// Returns 0.0 ms when the vector is empty.
static double PercentileMs(std::vector<uint64_t>& samples, double q)
{
    if (samples.empty()) return 0.0;
    std::sort(samples.begin(), samples.end());
    // Nearest-rank: idx = ceil(q * n) - 1, clamped to [0, n-1].
    std::size_t n = samples.size();
    std::size_t idx = static_cast<std::size_t>(std::ceil(q * n));
    if (idx == 0) idx = 1;
    if (idx > n)  idx = n;
    return samples[idx - 1] / 1000.0;
}

static void PrintRtcResults(const std::string& label)
{
    double dataDurS = std::max(0.01, s_simTime - s_dataStartTime);
    const char* phyName = (g_phyMode == 2) ? "2M" :
                          (g_phyMode == 8) ? "CodedS8" : "1M";

    std::cout << "\n=== RTC RESULTS: " << label << " ===\n";
    std::cout << "  PHY=" << phyName << "  CI=" << (g_tcCi * 1.25) << "ms"
              << "  noise=" << g_tcNoise << "  cis=" << g_tcCis
              << "  noCig=" << g_tcNoCig
              << "  clm=" << g_tcClm << "\n";

    if (g_enableVideo || g_enableIdr) {
        uint64_t videoTx = g_videoSeq;
        double videoPdr = videoTx > 0 ? 100.0 * g_videoRx / videoTx : 0.0;
        double videoOwd = g_videoRx > 0 ? g_videoOwdSumUs / g_videoRx / 1000.0 : 0.0;
        double videoBr  = g_videoRx * VIDEO_PKT_SZ * 8.0 / 1000.0 / dataDurS;
        std::cout << "  VIDEO  tx=" << videoTx << " rx=" << g_videoRx
                  << " PDR=" << std::fixed << std::setprecision(1) << videoPdr << "%"
                  << " OWD=" << videoOwd << "ms bitrate=" << videoBr << "kbps\n";
        // AAS: video p50/p95/p99 (samples sorted in place).
        double vp50 = PercentileMs(g_videoOwdSamples, 0.50);
        double vp95 = PercentileMs(g_videoOwdSamples, 0.95);
        double vp99 = PercentileMs(g_videoOwdSamples, 0.99);
        std::cout << "  VIDEO  p50=" << vp50 << "ms p95=" << vp95
                  << "ms p99=" << vp99 << "ms n=" << g_videoOwdSamples.size()
                  << " align=" << g_videoAlign << "\n";
        if (g_enableIdr)
            std::cout << "  IDR    sent=" << g_idrSent << " rx=" << g_idrRx
                      << " PDR=" << (g_idrSent > 0 ? 100.0*g_idrRx/g_idrSent : 0.0) << "%\n";
    }
    if (g_enableAudio) {
        uint64_t audioTx = g_audioSeq;
        double audioPdr = audioTx > 0 ? 100.0 * g_audioRx / audioTx : 0.0;
        double audioOwd = g_audioRx > 0 ? g_audioOwdSumUs / g_audioRx / 1000.0 : 0.0;
        double audioJitter = 0.0;
        if (g_audioRx > 1) {
            double mean = static_cast<double>(g_audioOwdSumUs) / g_audioRx;
            double var  = static_cast<double>(g_audioOwdSumSqUs) / g_audioRx - mean * mean;
            audioJitter = (var > 0) ? std::sqrt(var) / 1000.0 : 0.0;
        }
        double audioBr = g_audioRx * AUDIO_PKT_SZ * 8.0 / 1000.0 / dataDurS;
        std::cout << "  AUDIO  tx=" << audioTx << " rx=" << g_audioRx
                  << " PDR=" << std::setprecision(1) << audioPdr << "%"
                  << " OWD=" << audioOwd << "ms jitter=" << audioJitter << "ms"
                  << " bitrate=" << audioBr << "kbps\n";
        // AAS: audio p50/p95/p99 (samples sorted in place).
        double ap50 = PercentileMs(g_audioOwdSamples, 0.50);
        double ap95 = PercentileMs(g_audioOwdSamples, 0.95);
        double ap99 = PercentileMs(g_audioOwdSamples, 0.99);
        std::cout << "  AUDIO  p50=" << ap50 << "ms p95=" << ap95
                  << "ms p99=" << ap99 << "ms n=" << g_audioOwdSamples.size()
                  << " align=" << g_audioAlign << "\n";
    }
    if (g_enableChat) {
        uint64_t chatTx = g_chatSeq;
        std::cout << "  CHAT   tx=" << chatTx << " rx=" << g_chatRx
                  << " PDR=" << std::setprecision(1)
                  << (chatTx > 0 ? 100.0*g_chatRx/chatTx : 0.0) << "%\n";
    }
    if (g_enablePing) {
        uint64_t pingTx = g_pingSeq;
        double pingRtt = g_pingRx > 0 ? 2.0 * g_pingOwdSumUs / g_pingRx / 1000.0 : 0.0;
        std::cout << "  PING   tx=" << pingTx << " rx=" << g_pingRx
                  << " PDR=" << std::setprecision(1)
                  << (pingTx > 0 ? 100.0*g_pingRx/pingTx : 0.0) << "%"
                  << " RTT~" << pingRtt << "ms\n";
    }
    if (g_enableFlow2) {
        uint64_t f2Tx = g_flow2Seq2;
        double f2Owd = g_flow2Rx2 > 0 ? g_flow2OwdSumUs2 / g_flow2Rx2 / 1000.0 : 0.0;
        std::cout << "  FLOW2  tx=" << f2Tx << " rx=" << g_flow2Rx2
                  << " PDR=" << std::setprecision(1)
                  << (f2Tx > 0 ? 100.0*g_flow2Rx2/f2Tx : 0.0) << "%"
                  << " OWD=" << f2Owd << "ms\n";
    }

    std::cout << "RTC_RESULT tc=" << g_tcNum << " run=" << g_tcRun
              << " label=" << label << " phy=" << phyName
              << " ci_ms=" << (g_tcCi * 1.25)
              << " video_pdr=" << std::setprecision(1)
              << (g_videoSeq > 0 ? 100.0*g_videoRx/g_videoSeq : 0.0)
              << " audio_pdr=" << (g_audioSeq > 0 ? 100.0*g_audioRx/g_audioSeq : 0.0)
              << " audio_owd_ms=" << (g_audioRx > 0 ? g_audioOwdSumUs/g_audioRx/1000.0 : 0.0)
              << " ping_rtt_ms=" << (g_pingRx > 0 ? 2.0*g_pingOwdSumUs/g_pingRx/1000.0 : 0.0)
              << " idr_pdr=" << (g_idrSent > 0 ? 100.0*g_idrRx/g_idrSent : 0.0)
              << " videoAlign=" << g_videoAlign
              << " racadAudio=" << g_racadAudio
              << " racad_audio_drains=" << BleLinkManager::s_racadAudioDrains
              << " rerr_emit=" << AodvNodeEngine::s_rerrEmittedTotal
              << " rerr_recv=" << AodvNodeEngine::s_rerrReceivedTotal;
    // Round-15 radio airtime utilization probe: append aggregate TX/RX ns
    // and compute utilization percentage. Denominator = nNodes * simTime.
    {
        double totalRadioNs = static_cast<double>(s_sim.nNodes) * s_simTime * 1e9;
        double txPct = (totalRadioNs > 0) ? 100.0 * BlePhy::s_totalTxNs / totalRadioNs : 0.0;
        double rxPct = (totalRadioNs > 0) ? 100.0 * BlePhy::s_totalRxNs / totalRadioNs : 0.0;
        double utilPct = txPct + rxPct;
        std::cout << " radio_tx_ns=" << BlePhy::s_totalTxNs
                  << " radio_rx_ns=" << BlePhy::s_totalRxNs
                  << " radio_tx_pct=" << std::setprecision(4) << txPct
                  << " radio_rx_pct=" << std::setprecision(4) << rxPct
                  << " radio_util_pct=" << std::setprecision(4) << utilPct
                  << " radio_tx_count=" << BlePhy::s_txCount
                  << " radio_rx_count=" << BlePhy::s_rxCount;
    }
    // FRAME-ALIGN telemetry.
    if (g_frameAlign == "on") {
        std::cout << " frameAlign=on frame_align_emits=" << g_frameAlignEmitCount
                  << " video_interval_us=" << VIDEO_INTERVAL.GetMicroSeconds()
                  << " video_pkt_sz=" << VIDEO_PKT_SZ;
    }
    // BG-COALESCE / adaptive CIG telemetry.
    if (g_bgCoalesceM > 0) {
        std::cout << " bgCoalesce=" << g_bgCoalesceM
                  << " queueWiden=" << g_queueWiden
                  << " bg_maint_fires=" << BleBBManager::s_bgMaintTotal
                  << " cig_narrow=" << BleBBManager::s_cigNarrowTotal
                  << " cig_wide=" << BleBBManager::s_cigWideTotal
                  << " queue_widen_fires=" << BleBBManager::s_queueWidenTotal;
    }
    // Round-18 CE duration telemetry.
    {
        double cigMean = (BleLinkManager::s_ceCigCount > 0)
            ? static_cast<double>(BleLinkManager::s_ceCigDurSumUs) / BleLinkManager::s_ceCigCount : 0.0;
        double bgMean = (BleLinkManager::s_ceBgCount > 0)
            ? static_cast<double>(BleLinkManager::s_ceBgDurSumUs) / BleLinkManager::s_ceBgCount : 0.0;
        double cigPduMean = (BleLinkManager::s_ceCigCount > 0)
            ? static_cast<double>(BleLinkManager::s_ceCigPduSum) / BleLinkManager::s_ceCigCount : 0.0;
        double bgPduMean = (BleLinkManager::s_ceBgCount > 0)
            ? static_cast<double>(BleLinkManager::s_ceBgPduSum) / BleLinkManager::s_ceBgCount : 0.0;
        std::cout << " ce_cig_count=" << BleLinkManager::s_ceCigCount
                  << " ce_cig_mean_us=" << std::setprecision(1) << cigMean
                  << " ce_cig_max_us=" << BleLinkManager::s_ceCigMaxDurUs
                  << " ce_cig_pdu_mean=" << std::setprecision(2) << cigPduMean
                  << " ce_bg_count=" << BleLinkManager::s_ceBgCount
                  << " ce_bg_mean_us=" << std::setprecision(1) << bgMean
                  << " ce_bg_max_us=" << BleLinkManager::s_ceBgMaxDurUs
                  << " ce_bg_pdu_mean=" << std::setprecision(2) << bgPduMean
                  << " ce_cig_preempt=" << BleLinkManager::s_ceCigPreemptCount
                  << " ce_bg_skip=" << BleLinkManager::s_ceCigSkipCount;
    }
    // TRIGGER-FORWARD telemetry.
    std::cout << " triggerForward=" << g_triggerForward
              << " trig_fires=" << BleBBManager::s_triggerForwardFires
              << " trig_busy=" << BleBBManager::s_triggerForwardBusy
              << " trig_empty=" << BleBBManager::s_triggerForwardEmpty;
    std::cout << "\n";
    std::cout << "===================\n";
}

// ── GROUP A: Ping / Latency Baseline ─────────────────────────────────────
static void SetupTC1() { CommonSetup(2, 20);
    // Round-9 throughput-latency campaign: TC1 is the P2P active-stream
    // baseline (1 hop). Enable audio + video alongside the legacy ping so
    // RTC_RESULT exposes audio_p99 / video_p99 / audio_pdr / video_pdr at
    // H=1. Source/dest = (0,1) inherited from CommonSetup (s_sim.srcNode/
    // dstNode = 0/nNodes-1). AudioTick/VideoTick fire from those statics
    // independent of TC, so no further plumbing required.
    g_enableVideo = g_enableAudio = g_enablePing = true;
    SetupLinearChain(2, g_tcDistance, g_tcCi, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC2() { uint32_t n = g_tcHops + 1; CommonSetup(n, 20); g_enablePing = true;
    SetupLinearChain(n, g_tcDistance, g_tcCi, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC3() { CommonSetup(3, 30); g_enableVideo = g_enablePing = true;
    SetupLinearChain(3, g_tcDistance, g_tcCi, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }

// ── GROUP B: Routing Protocol Comparison ─────────────────────────────────
static void SetupTC4(uint32_t rm) { CommonSetup(4, 30); g_enableVideo = true;
    g_tcCi = 40; s_ble.connIntervalUnits = 40;
    SetupLinearChain(4, g_tcDistance, 40, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC5(uint32_t rm) { CommonSetup(9, 30); g_enableVideo = true;
    g_tcCi = 40; s_ble.connIntervalUnits = 40;
    SetupGrid3x3(40, 4); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC6(uint32_t rm) { CommonSetup(4, 30); g_enableVideo = g_enableAudio = true;
    g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(4, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC7(uint32_t rm) {
    uint32_t nNodes = 50; CommonSetup(nNodes, 60);
    g_enableVideo = true; g_tcCi = 40; s_ble.connIntervalUnits = 40;
    s_sim.srcNode = 0; s_sim.dstNode = 49; s_dataStartTime = 15.0;
    // Tester seed override: CommonSetup hardcodes SetRun(1); for random-topology
    // TCs we must re-seed BEFORE generating positions so different seeds give
    // different topologies. (Chain TCs don't need this since their topology
    // is deterministic.)
    RngSeedManager::SetRun(g_seed);
    Ptr<UniformRandomVariable> rng = CreateObject<UniformRandomVariable>();
    rng->SetAttribute("Min", DoubleValue(0.0));
    rng->SetAttribute("Max", DoubleValue(100.0));
    for (uint32_t i = 0; i < nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(rng->GetValue(), rng->GetValue(), 0));
    const uint32_t maxPeers = 6;
    Simulator::Schedule(MilliSeconds(200), [nNodes, maxPeers]() {
        const uint32_t maxOffsetSlots = maxPeers + 1;

        // Distance-filtered, degree-balanced candidate list ported from
        // routing_comparison.cc:121-184. The legacy ascending-id pair-walk
        // produced near-line graphs that the routing layer could not handle
        // on 50-node random topologies.
        struct Candidate { uint32_t i, j; double dist; };
        std::vector<Candidate> candidates;
        candidates.reserve(nNodes * maxPeers);

        for (uint32_t i = 0; i < nNodes; ++i) {
            Ptr<MobilityModel> mi = s_nodes.Get(i)->GetObject<MobilityModel>();
            for (uint32_t j = i + 1; j < nNodes; ++j) {
                Ptr<MobilityModel> mj = s_nodes.Get(j)->GetObject<MobilityModel>();
                double d = mi->GetDistanceFrom(mj);
                if (d > 25.0) continue;
                candidates.push_back({i, j, d});
            }
        }

        std::vector<uint32_t> degree(nNodes, 0);

        std::sort(candidates.begin(), candidates.end(),
                  [&degree](const Candidate& a, const Candidate& b) {
                      uint32_t da = degree[a.i] + degree[a.j];
                      uint32_t db = degree[b.i] + degree[b.j];
                      if (da != db) return da < db;
                      return a.dist < b.dist;
                  });

        for (auto& cand : candidates) {
            uint32_t i = cand.i, j = cand.j;
            if (degree[i] >= maxPeers || degree[j] >= maxPeers) continue;

            uint32_t slot = maxOffsetSlots;
            for (uint32_t k = 0; k < maxOffsetSlots; ++k) {
                if (!s_ctx->nodeUsedSlots[i].count(k) &&
                    !s_ctx->nodeUsedSlots[j].count(k)) {
                    slot = k;
                    break;
                }
            }
            if (slot == maxOffsetSlots) {
                uint32_t bestConflicts = 3;
                slot = 0;
                for (uint32_t s = 0; s < maxOffsetSlots; ++s) {
                    uint32_t c = (s_ctx->nodeUsedSlots[i].count(s) ? 1u : 0u)
                               + (s_ctx->nodeUsedSlots[j].count(s) ? 1u : 0u);
                    if (c < bestConflicts) { bestConflicts = c; slot = s; }
                }
            }
            CreateLink(i, j, 40, s_bleDevices, s_ble, s_ctx, slot, maxOffsetSlots);
            degree[i]++;
            degree[j]++;
        }
    });
    ScheduleRouteDiscovery(); ScheduleRtcTraffic();
}

// ── GROUP C: Video RTC Baseline ──────────────────────────────────────────
static void SetupTC8() { CommonSetup(2, 20); g_enableVideo = true;
    SetupLinearChain(2, g_tcDistance, g_tcCi, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC9() { CommonSetup(2, 20); g_enableVideo = g_enableAudio = true;
    SetupLinearChain(2, g_tcDistance, g_tcCi, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC10() { CommonSetup(3, 30); g_enableVideo = g_enableAudio = true;
    uint32_t ci = (g_tcRun == "B") ? 40u : g_tcCi; g_tcCi = ci; s_ble.connIntervalUnits = ci;
    SetupLinearChain(3, g_tcDistance, ci, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC11() { CommonSetup(4, 30); g_enableVideo = g_enableAudio = true;
    g_tcCis = true; s_ble.cis = true; g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(4, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC12() { CommonSetup(3, 30); g_enableIdr = true; g_enableVideo = false;
    g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(3, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }

// ── GROUP D: Multi-Call / Multi-Traffic ───────────────────────────────────
static void SetupTC13() { CommonSetup(9, 30); g_enableVideo = g_enableFlow2 = true;
    g_tcCi = 40; s_ble.connIntervalUnits = 40;
    SetupGrid3x3(40, 4);
    g_flow2Src2 = 6; g_flow2Dst2 = 2;
    ScheduleRouteDiscovery();
    auto f2App = DynamicCast<BleNode>(s_nodes.Get(g_flow2Src2)->GetApplication(0));
    f2App->GetRoutingManager().ScheduleDiscoveryWithRetries(g_flow2Src2, g_flow2Dst2, {0.7, 1.5, 2.5});
    Simulator::Schedule(Seconds(s_dataStartTime), &VideoTick);
    Simulator::Schedule(Seconds(s_dataStartTime + 5.0), &Flow2Tick2);
}
static void SetupTC14() { CommonSetup(5, 30); g_enableVideo = g_enableAudio = g_enableChat = true;
    s_sim.srcNode = 0; s_sim.dstNode = 2; g_tcCi = 6; s_ble.connIntervalUnits = 6;
    s_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    s_nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(10, 0, 0));
    s_nodes.Get(2)->GetObject<MobilityModel>()->SetPosition(Vector(20, 0, 0));
    s_nodes.Get(3)->GetObject<MobilityModel>()->SetPosition(Vector(10, 8, 0));
    s_nodes.Get(4)->GetObject<MobilityModel>()->SetPosition(Vector(10, -8, 0));
    Simulator::Schedule(MilliSeconds(200), []() {
        CreateLink(0, 1, 6, s_bleDevices, s_ble, s_ctx, 0, 2);
        CreateLink(1, 2, 6, s_bleDevices, s_ble, s_ctx, 1, 2);
        CreateLink(1, 3, 40, s_bleDevices, s_ble, s_ctx, 0, 3);
        CreateLink(1, 4, 40, s_bleDevices, s_ble, s_ctx, 1, 3);
    });
    ScheduleRouteDiscovery(); ScheduleRtcTraffic();
}
static void SetupTC15() { CommonSetup(9, 30);
    g_enableVideo = g_enableAudio = g_enableChat = g_enableFlow2 = true;
    g_tcCi = 40; s_ble.connIntervalUnits = 40;
    SetupGrid3x3(40, 4);
    g_flow2Src2 = 6; g_flow2Dst2 = 2;
    ScheduleRouteDiscovery();
    auto f2App = DynamicCast<BleNode>(s_nodes.Get(g_flow2Src2)->GetApplication(0));
    f2App->GetRoutingManager().ScheduleDiscoveryWithRetries(g_flow2Src2, g_flow2Dst2, {0.7, 1.5, 2.5});
    Simulator::Schedule(Seconds(s_dataStartTime), &VideoTick);
    Simulator::Schedule(Seconds(s_dataStartTime), &AudioTick);
    Simulator::Schedule(Seconds(s_dataStartTime), &ChatTick);
    Simulator::Schedule(Seconds(s_dataStartTime + 5.0), &Flow2Tick2);
}
static void SetupTC16() { CommonSetup(4, 30);
    g_enableVideo = g_enableAudio = g_enablePing = true;
    g_tcCis = true; s_ble.cis = true; g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(4, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic();
}

// ── GROUP E: Optimisation Validation ─────────────────────────────────────
static void SetupTC17() { CommonSetup(6, 20); g_enableVideo = true;
    s_sim.srcNode = 0; s_sim.dstNode = 2; g_tcCi = 6; s_ble.connIntervalUnits = 6;
    s_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    s_nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(10, 0, 0));
    s_nodes.Get(2)->GetObject<MobilityModel>()->SetPosition(Vector(20, 0, 0));
    s_nodes.Get(3)->GetObject<MobilityModel>()->SetPosition(Vector(10, 8, 0));
    s_nodes.Get(4)->GetObject<MobilityModel>()->SetPosition(Vector(10, -8, 0));
    s_nodes.Get(5)->GetObject<MobilityModel>()->SetPosition(Vector(18, 6, 0));
    bool runB = (g_tcRun == "B");
    uint32_t rtcCi = 6, bgCi = runB ? 160u : 6u;
    Simulator::Schedule(MilliSeconds(200), [rtcCi, bgCi]() {
        CreateLink(0, 1, rtcCi, s_bleDevices, s_ble, s_ctx, 0, 2);
        CreateLink(1, 2, rtcCi, s_bleDevices, s_ble, s_ctx, 1, 2);
        CreateLink(1, 3, bgCi, s_bleDevices, s_ble, s_ctx, 0, 4);
        CreateLink(1, 4, bgCi, s_bleDevices, s_ble, s_ctx, 1, 4);
        CreateLink(1, 5, bgCi, s_bleDevices, s_ble, s_ctx, 2, 4);
    });
    ScheduleRouteDiscovery(); ScheduleRtcTraffic();
}
static void SetupTC18() { CommonSetup(9, 30); g_enableVideo = g_enableFlow2 = true;
    g_tcCi = 40; s_ble.connIntervalUnits = 40;
    SetupGrid3x3(40, 4);
    g_flow2Src2 = 6; g_flow2Dst2 = 2;
    ScheduleRouteDiscovery();
    auto f2App = DynamicCast<BleNode>(s_nodes.Get(g_flow2Src2)->GetApplication(0));
    f2App->GetRoutingManager().ScheduleDiscoveryWithRetries(g_flow2Src2, g_flow2Dst2, {0.7, 1.5, 2.5});
    Simulator::Schedule(Seconds(s_dataStartTime), &VideoTick);
    Simulator::Schedule(Seconds(s_dataStartTime + 5.0), &Flow2Tick2);
}

// ── GROUP F: PHY and Physical Layer ──────────────────────────────────────
static void SetupTC19() { CommonSetup(3, 30); g_enableVideo = g_enableAudio = true;
    g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(3, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC20() { CommonSetup(2, 20); g_enableVideo = true;
    g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(2, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC21() { CommonSetup(3, 30); g_enableVideo = true;
    g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(3, 25.0, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }

// ── GROUP G: Jitter and Audio Quality ────────────────────────────────────
static void SetupTC22() { CommonSetup(4, 30); g_enableAudio = true;
    s_ble.connIntervalUnits = g_tcCi;
    SetupLinearChain(4, g_tcDistance, g_tcCi, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC23() { CommonSetup(3, 30); g_enableAudio = true;
    g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(3, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }

// ── GROUP H: Scalability ─────────────────────────────────────────────────
static void SetupTC24() { CommonSetup(6, 30); g_enableVideo = true;
    g_tcCis = true; s_ble.cis = true; g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(6, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC25() {
    uint32_t nNodes = 20; CommonSetup(nNodes, 60);
    // Round-9 throughput-latency campaign: TC25 mesh-small (20 nodes,
    // 60×60 m, AODV/AOMDV) was previously video-only. Enable audio so
    // RTC_RESULT exposes audio_p99 + audio_pdr alongside the existing
    // video metrics. Source/dest = (0, 19) set explicitly below;
    // AudioTick fires from s_sim.srcNode → s_sim.dstNode independent of
    // TC, so the same source/sink pair carries both flows.
    g_enableVideo = g_enableAudio = true; g_tcCi = 40; s_ble.connIntervalUnits = 40;
    s_sim.srcNode = 0; s_sim.dstNode = 19; s_dataStartTime = 10.0;
    // Tester seed override: CommonSetup hardcodes SetRun(1); for random-topology
    // TCs we must re-seed BEFORE generating positions so different seeds give
    // different topologies. (Chain TCs don't need this since their topology
    // is deterministic.)
    RngSeedManager::SetRun(g_seed);
    Ptr<UniformRandomVariable> rng = CreateObject<UniformRandomVariable>();
    rng->SetAttribute("Min", DoubleValue(0.0));
    rng->SetAttribute("Max", DoubleValue(60.0));
    for (uint32_t i = 0; i < nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(rng->GetValue(), rng->GetValue(), 0));
    const uint32_t maxPeers = (g_maxPeers > 0) ? g_maxPeers : 5;
    Simulator::Schedule(MilliSeconds(200), [nNodes, maxPeers]() {
        const uint32_t maxOffsetSlots = maxPeers + 1;
        constexpr double linkRange = 20.0;

        // Same distance-filtered, degree-balanced candidate list as TC27
        // (ported from routing_comparison.cc:121-184). The legacy
        // ascending-id pair-walk produced near-line graphs that the
        // routing layer could not handle on long random topologies.
        struct Candidate { uint32_t i, j; double dist; };
        std::vector<Candidate> candidates;
        candidates.reserve(nNodes * maxPeers);

        for (uint32_t i = 0; i < nNodes; ++i) {
            Ptr<MobilityModel> mi = s_nodes.Get(i)->GetObject<MobilityModel>();
            for (uint32_t j = i + 1; j < nNodes; ++j) {
                Ptr<MobilityModel> mj = s_nodes.Get(j)->GetObject<MobilityModel>();
                double d = mi->GetDistanceFrom(mj);
                if (d > linkRange) continue;
                candidates.push_back({i, j, d});
            }
        }

        std::vector<uint32_t> degree(nNodes, 0);

        std::sort(candidates.begin(), candidates.end(),
                  [&degree](const Candidate& a, const Candidate& b) {
                      uint32_t da = degree[a.i] + degree[a.j];
                      uint32_t db = degree[b.i] + degree[b.j];
                      if (da != db) return da < db;
                      return a.dist < b.dist;
                  });

        for (auto& cand : candidates) {
            uint32_t i = cand.i, j = cand.j;
            if (degree[i] >= maxPeers || degree[j] >= maxPeers) continue;

            uint32_t slot = maxOffsetSlots;
            for (uint32_t k = 0; k < maxOffsetSlots; ++k) {
                if (!s_ctx->nodeUsedSlots[i].count(k) &&
                    !s_ctx->nodeUsedSlots[j].count(k)) {
                    slot = k;
                    break;
                }
            }
            if (slot == maxOffsetSlots) {
                uint32_t bestConflicts = 3;
                slot = 0;
                for (uint32_t s = 0; s < maxOffsetSlots; ++s) {
                    uint32_t c = (s_ctx->nodeUsedSlots[i].count(s) ? 1u : 0u)
                               + (s_ctx->nodeUsedSlots[j].count(s) ? 1u : 0u);
                    if (c < bestConflicts) { bestConflicts = c; slot = s; }
                }
            }
            CreateLink(i, j, 40, s_bleDevices, s_ble, s_ctx, slot, maxOffsetSlots);
            degree[i]++;
            degree[j]++;
        }
    });
    ScheduleRouteDiscovery(); ScheduleRtcTraffic();
}

static void SetupTC26() {
    // Joint video+audio over a parameterised linear chain.
    // Used by the master to scale a winning hypothesis (e.g., AAS) from
    // H=3 (TC10/TC11) to H=5 / H=10 / etc.
    //   --hops=N      → N-hop chain (N+1 nodes); default 5
    //   --ci=12       → CI=15 ms baseline
    //   --phy=2       → 2M PHY
    //   --simTime=…   → CommonSetup picks 30 s by default
    //   --routing=2   → AOMDV (the round-1 default)
    //   cis=off  (this is the analogue of TC10, not TC11)
    if (g_tcHops < 1) g_tcHops = 5;          // sensible default for the master plan
    uint32_t n = g_tcHops + 1;
    CommonSetup(n, 40);
    // Harden warm-up for longer chains (H=5+): push data start to 8s and
    // use the extended retry list so AOMDV route discovery has enough time
    // to converge on the linear chain before traffic begins.
    s_dataStartTime = 8.0;
    s_sim.dataStartTime = s_dataStartTime;
    g_enableVideo = g_enableAudio = true;
    SetupLinearChain(n, g_tcDistance, g_tcCi, 2);
    ScheduleRouteDiscoveryLong();
    ScheduleRtcTraffic();
}

static void SetupTC27() {
    // 50-node random mesh, 100m × 100m, link range 70m, maxPeers=6.
    // Master plan: scale a winning hypothesis (e.g., AAS) from H=5 chain
    // (TC26) to a realistic 50-node random topology.
    //   --ci=12             → CI=15 ms baseline
    //   --ci=6 --cis=true → CI=7.5 ms cis=on (secondary regime)
    //   --phy=2             → 2M PHY (default for the master plan)
    //   --routing=2         → AOMDV
    //   --simTime=…         → CommonSetup picks 60 s by default for this TC
    constexpr uint32_t nNodes = 50;
    CommonSetup(nNodes, 60);
    g_enableVideo = g_enableAudio = true;
    s_sim.srcNode = 0; s_sim.dstNode = nNodes - 1;
    s_dataStartTime = 15.0;
    s_sim.dataStartTime = s_dataStartTime;

    // Tester seed override: CommonSetup hardcodes SetRun(1); for random-topology
    // TCs we must re-seed BEFORE generating positions so different seeds give
    // different topologies. (Chain TCs don't need this since their topology
    // is deterministic.)
    RngSeedManager::SetRun(g_seed);

    // Random placement in 100m × 100m square. Inset 5m from edges to match
    // routing_comparison.cc:309-312 — places nodes in [5, 95] rather than
    // [0, 100]. Edge nodes with few neighbors are a known pathology that
    // increases the spread of (Δreachability per seed); the inset also
    // matches the reference's published-baseline configuration.
    Ptr<UniformRandomVariable> rng = CreateObject<UniformRandomVariable>();
    rng->SetAttribute("Min", DoubleValue(5.0));
    rng->SetAttribute("Max", DoubleValue(95.0));
    for (uint32_t i = 0; i < nNodes; ++i) {
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(rng->GetValue(), rng->GetValue(), 0));
    }

    // Link establishment: range 70m, maxPeers=4.
    //
    // Ported from routing_comparison.cc:121-184 — distance-filtered candidate
    // list sorted by ascending degreeSum (degree balancing). The ascending-id
    // pair-walk it replaces produced near-line graphs that exceeded AODV TTL
    // at H >= 8 and gave 0% PDR on every seed (debugger report
    // 20260603T000000Z-AAS-iter3-randomtopo-fix.md, diagnosis section).
    //
    // maxPeers=4 (lowered from 6) to match routing_comparison's working
    // configuration. With maxPeers=6 + ci=12 the slot step
    //   (ciUs / (maxPeers+1) / 1250) * 1250 = (15000/7/1250)*1250 = 1250us
    // falls below the 1500us BLE feasibility floor. routing_comparison emits
    // SKIP on that combo (routing_comparison.cc:273-279). The legacy harness
    // was silently creating an over-subscribed link map → AODV RREQ couldn't
    // reach dst on most seeds (multi-seed pathology). With maxPeers=4 the
    // step becomes 2500us which is comfortably above the floor.
    //
    // Round-9 regime-setup (2026-06-07): default still 4 (legacy-preserved);
    // --maxPeers=N overrides. At round-9 regime --ci=120 the slot step is
    // (150000/(N+1)/1250)*1250, which is well above 1500us for any N<=99,
    // so --maxPeers=6 is feasible. Caller must still respect the floor when
    // --ci is small (e.g. --ci=12 + --maxPeers=6 violates the 1500us floor).
    const uint32_t maxPeers = (g_maxPeers > 0) ? g_maxPeers : 4u;
    constexpr double   linkRange = 70.0;
    Simulator::Schedule(MilliSeconds(200), [nNodes, maxPeers, linkRange]() {
        const uint32_t maxOffsetSlots = maxPeers + 1;

        struct Candidate { uint32_t i, j; double dist; };
        std::vector<Candidate> candidates;
        candidates.reserve(nNodes * maxPeers);

        for (uint32_t i = 0; i < nNodes; ++i) {
            Ptr<MobilityModel> mi = s_nodes.Get(i)->GetObject<MobilityModel>();
            for (uint32_t j = i + 1; j < nNodes; ++j) {
                Ptr<MobilityModel> mj = s_nodes.Get(j)->GetObject<MobilityModel>();
                double d = mi->GetDistanceFrom(mj);
                if (d > linkRange) continue;
                candidates.push_back({i, j, d});
            }
        }

        // Track per-node degree as we admit links so the ordering is
        // re-evaluated on the fly. We sort once by initial degreeSum (all
        // zero ties) but the per-candidate degree gate below stops a hot
        // hub from monopolising the slot map.
        std::vector<uint32_t> degree(nNodes, 0);

        std::sort(candidates.begin(), candidates.end(),
                  [&degree](const Candidate& a, const Candidate& b) {
                      uint32_t da = degree[a.i] + degree[a.j];
                      uint32_t db = degree[b.i] + degree[b.j];
                      if (da != db) return da < db;
                      return a.dist < b.dist;
                  });

        for (auto& cand : candidates) {
            uint32_t i = cand.i, j = cand.j;
            if (degree[i] >= maxPeers || degree[j] >= maxPeers) continue;

            uint32_t slot = maxOffsetSlots;
            for (uint32_t k = 0; k < maxOffsetSlots; ++k) {
                if (!s_ctx->nodeUsedSlots[i].count(k) &&
                    !s_ctx->nodeUsedSlots[j].count(k)) {
                    slot = k;
                    break;
                }
            }
            if (slot == maxOffsetSlots) {
                uint32_t bestConflicts = 3;
                slot = 0;
                for (uint32_t s = 0; s < maxOffsetSlots; ++s) {
                    uint32_t c = (s_ctx->nodeUsedSlots[i].count(s) ? 1u : 0u)
                               + (s_ctx->nodeUsedSlots[j].count(s) ? 1u : 0u);
                    if (c < bestConflicts) { bestConflicts = c; slot = s; }
                }
            }
            CreateLink(i, j, g_tcCi, s_bleDevices, s_ble, s_ctx, slot, maxOffsetSlots);
            degree[i]++;
            degree[j]++;
        }
    });

    // Use the long route-discovery retries (already present from TC26 turn)
    ScheduleRouteDiscoveryLong();
    ScheduleRtcTraffic();
}

// ── main ─────────────────────────────────────────────────────────────────
int main(int argc, char* argv[])
{
    uint32_t routingArg = 2;
    CommandLine cmd(__FILE__);
    cmd.AddValue("tc",       "Test case (1-27)",          g_tcNum);
    cmd.AddValue("phy",      "PHY mode (1/2/8)",          g_phyMode);
    cmd.AddValue("ci",       "CI in 1.25ms units",        g_tcCi);
    cmd.AddValue("noise",    "Enable PHY noise",          g_tcNoise);
    cmd.AddValue("cis", "Enable pipeline path upgrade", g_tcCis);
    cmd.AddValue("noCig",   "Skip CIG in UpgradePathToCis (path uses regular scheduler)", g_tcNoCig);
    cmd.AddValue("postRouteCi", "HWY-MODPORT: per-link post-route CI in 1.25ms units (0=disabled). Highway fires only when cis=true AND postRouteCi>0.", g_tcPostRouteCi);
    cmd.AddValue("clm",      "CLM max flows",             g_tcClm);
    cmd.AddValue("run",      "Run variant A or B",        g_tcRun);
    cmd.AddValue("distance", "Node spacing (m)",          g_tcDistance);
    cmd.AddValue("routing",  "Routing (0-3)",             routingArg);
    cmd.AddValue("hops",     "Hop count for TC2",         g_tcHops);
    cmd.AddValue("audioAlign","AAS audio source pacing: off | firstHop", g_audioAlign);
    cmd.AddValue("videoAlign","AVS video source pacing: off | firstHop", g_videoAlign);
    cmd.AddValue("seed",     "Tester seed plumbing: applied via RngSeedManager::SetRun after per-TC CommonSetup.", g_seed);
    cmd.AddValue("maxPeers", "Round-9: per-node BLE peer cap on TC25/TC27 (0=legacy: TC25=5, TC27=4).", g_maxPeers);
    cmd.AddValue("videoKbps","Round-9: video stream offered rate in kbps (0=legacy: 460B/100ms = 36.8 kbps).", g_videoKbps);
    cmd.AddValue("audioKbps","Round-9: audio stream offered rate in kbps (0=legacy: 90B/20ms = 36.0 kbps).", g_audioKbps);
    cmd.AddValue("frameAlign","FRAME-ALIGN: off | on. When on, VIDEO_INTERVAL = postRouteCi period, 1 PDU per CE.", g_frameAlign);
    cmd.AddValue("frameAlignPdus","FRAME-ALIGN PDU override: 0=auto-compute from videoKbps; N>0=force N PDUs per emit.", g_frameAlignPdusOverride);
    cmd.AddValue("strictCeWindow","Strict CE window: off | on. When on, terminate CE if <1392us remains (max PDU RT at DLE 251B 2M PHY).", g_strictCeWindow);
    cmd.AddValue("zephyrCe","ZEPHYR-CE-TERM: off | on. When on, CIG-managed CEs run until MD=0 or CIG ticker preempt (no hard time cap).", g_zephyrCe);
    cmd.AddValue("pktTrace","PKT-TRACE: off | on. When on, emit per-PDU trace lines for pipeline timing analysis.", g_pktTrace);
    cmd.AddValue("bgCoalesce","BG-COALESCE: 0=off; N>0 → every N-th CIG fire is a bg-maintenance window (CIS-WIDE enabled). Typical: 20.", g_bgCoalesceM);
    cmd.AddValue("queueWiden","QUEUE-WIDEN: off | on. When on, also widen cisWindow when relay queue depth >= 2.", g_queueWiden);
    cmd.AddValue("racadAudio","RACAD-AUDIO: per-LM audio drain-first: off | on", g_racadAudio);
    cmd.AddValue("triggerForward","TRIGGER-FORWARD: event-driven relay forwarding: off | on", g_triggerForward);
    cmd.Parse(argc, argv);

    // Round-9 regime-setup (2026-06-07): codec rate overrides. Defaults (=0)
    // preserve the legacy VIDEO_PKT_SZ=460/VIDEO_INTERVAL=100ms and
    // AUDIO_PKT_SZ=90/AUDIO_INTERVAL=20ms, so old commands give byte-identical
    // results.
    //   --videoKbps=N (N>0):   keep VIDEO_INTERVAL=100ms (10 fps codec window),
    //                          set VIDEO_PKT_SZ = ceil(N × 1000 ÷ 8 ÷ 10) =
    //                          N × 12.5 B/frame. So 300 kbps → 3750 B/frame.
    //                          But the BB manager fragments any packet
    //                          exceeding MAX_PDU_PAYLOAD (251B) into multi-PDU
    //                          chains, so 300 kbps at 10 fps would be ~16 PDUs
    //                          per frame — too high vs the audited
    //                          3-PDUs-per-CE budget. Round-9 instead picks
    //                          30 fps (interval=33.333ms) at 1250 B/frame =
    //                          5 LL PDUs per frame.
    //   --audioKbps=N (N>0):   keep AUDIO_INTERVAL=20ms (50 fps), set
    //                          AUDIO_PKT_SZ = ceil(N × 1000 ÷ 8 ÷ 50) =
    //                          N × 2.5 B/frame. So 80 kbps → 200 B/frame.
    if (g_videoKbps > 0) {
        VIDEO_INTERVAL = MicroSeconds(33333);             // 30 fps
        VIDEO_PKT_SZ   = (g_videoKbps * 1000u / 8u) / 30u; // bytes/frame at 30 fps
        VIDEO_STRIPPED = VIDEO_PKT_SZ + 7;
    }
    if (g_audioKbps > 0) {
        AUDIO_INTERVAL = MilliSeconds(20);                // 50 fps (legacy)
        AUDIO_PKT_SZ   = (g_audioKbps * 1000u / 8u) / 50u; // bytes/frame at 50 fps
        AUDIO_STRIPPED = AUDIO_PKT_SZ + 7;
    }

    // FRAME-ALIGN (H-2026-06-09): when on AND postRouteCi>0 AND videoKbps>0,
    // override VIDEO_INTERVAL to match the path-CE period so that each CE
    // carries exactly N video PDUs (N depends on CE window and strictCeWindow).
    // VIDEO_PKT_SZ = per-PDU payload = totalBytesPerEmit / pdusPerCe.
    //
    // Key constraint: each PDU must NOT trigger L2CAP fragmentation.
    // On-wire: VIDEO_PKT_SZ + gattOverhead(7) + AODV(26) + type(1) + MAC(8)
    //        = VIDEO_PKT_SZ + 42 <= MAX_PDU_PAYLOAD (251)
    // => max VIDEO_PKT_SZ = 209B (unfragmented)
    //
    // PDU round-trip (2M PHY): TX + T_IFS + ACK + T_IFS
    //   TX = (onWire + phyOverhead) * 8 / 2e6 where onWire = VIDEO_PKT_SZ+42,
    //        phyOverhead = 11B (preamble+AA+LL_hdr+CRC for 2M)
    //   ACK = (8 + 11) * 8 / 2e6 = 76us (empty PDU with MAC header)
    //   T_IFS = 150us
    //   => RT_us = (VIDEO_PKT_SZ + 42 + 11) * 4 + 150 + 76 + 150
    //            = (VIDEO_PKT_SZ + 53) * 4 + 376
    if (g_frameAlign == "on") {
        if (g_tcPostRouteCi == 0 || g_videoKbps == 0) {
            std::cerr << "--frameAlign=on requires --postRouteCi>0 AND --videoKbps>0\n";
            return 1;
        }
        uint32_t pathCiUs = g_tcPostRouteCi * 1250u; // path CI in microseconds
        VIDEO_INTERVAL = MicroSeconds(pathCiUs);
        uint32_t emitsPerSec = 1000000u / pathCiUs;  // e.g. 7500us -> 133 emits/s
        uint32_t totalBytesPerEmit = (g_videoKbps * 1000u / 8u + emitsPerSec - 1u) / emitsPerSec;

        // Note: s_ble.txWindowMs is set in CommonSetup() which runs AFTER this
        // block, so derive ceWindowUs from g_phyMode directly.
        uint32_t ceWindowUs = (g_phyMode == 2) ? 3600u : 4500u;
        constexpr uint32_t ROUTING_OVERHEAD = 42u; // gatt(7)+AODV(26)+type(1)+MAC(8)
        constexpr uint32_t MAX_UNFRAG_VIDEO = 251u - ROUTING_OVERHEAD; // 209B
        uint32_t threshold = (g_strictCeWindow == "on") ? 1392u : 0u;

        // Determine pdusPerCe: start from what the target rate demands, verify fit.
        uint32_t needPdus = (totalBytesPerEmit + MAX_UNFRAG_VIDEO - 1u) / MAX_UNFRAG_VIDEO;
        if (needPdus < 1) needPdus = 1;
        if (g_frameAlignPdusOverride > 0) needPdus = g_frameAlignPdusOverride;
        // Size each PDU
        uint32_t perPduPayload = (totalBytesPerEmit + needPdus - 1u) / needPdus;
        if (perPduPayload > MAX_UNFRAG_VIDEO) perPduPayload = MAX_UNFRAG_VIDEO;
        // Compute per-PDU RT
        uint32_t pduRtUs = (perPduPayload + 53u) * 4u + 376u;
        // Verify these PDUs fit in CE window
        uint32_t usedUs = 0;
        uint32_t fitPdus = 0;
        for (uint32_t i = 0; i < needPdus; i++) {
            if (usedUs + pduRtUs > ceWindowUs) break; // doesn't fit
            usedUs += pduRtUs;
            fitPdus++;
            if (ceWindowUs - usedUs < threshold) break; // strict: can't start next
        }
        if (fitPdus == 0) fitPdus = 1;
        g_frameAlignPdusPerCe = fitPdus;
        VIDEO_PKT_SZ = perPduPayload;
        VIDEO_STRIPPED = VIDEO_PKT_SZ + 7;
        uint32_t effectiveKbps = fitPdus * perPduPayload * 8u * emitsPerSec / 1000u;
        std::cout << "[FRAME-ALIGN] pdusPerCe=" << g_frameAlignPdusPerCe
                  << " VIDEO_PKT_SZ=" << VIDEO_PKT_SZ
                  << " totalBytesPerEmit=" << totalBytesPerEmit
                  << " needPdus=" << needPdus
                  << " pduRtUs=" << pduRtUs
                  << " ceWindowUs=" << ceWindowUs
                  << " effectiveKbps=" << effectiveKbps
                  << " strictCeWindow=" << g_strictCeWindow << "\n";
        if (fitPdus < needPdus) {
            std::cerr << "[FRAME-ALIGN] WARNING: only " << fitPdus << "/" << needPdus
                      << " PDUs fit in CE window. Effective rate " << effectiveKbps
                      << " kbps < target " << g_videoKbps << " kbps\n";
        }
    }

    if (g_videoAlign != "off" && g_videoAlign != "firstHop") {
        std::cerr << "Invalid --videoAlign='" << g_videoAlign
                  << "' (valid: off | firstHop)\n";
        return 1;
    }
    if (g_racadAudio != "off" && g_racadAudio != "on") {
        std::cerr << "Invalid --racadAudio='" << g_racadAudio
                  << "' (valid: off | on)\n";
        return 1;
    }
    // RACAD-AUDIO: propagate to BleConfig + BleLinkManager static BEFORE
    // InstallBleNodes so each LM constructor can latch the flag.
    if (g_racadAudio == "on") {
        s_ble.racadAudio = true;
        BleLinkManager::SetRacadAudioEnabled(true);
    }
    if (g_triggerForward != "off" && g_triggerForward != "on") {
        std::cerr << "Invalid --triggerForward='" << g_triggerForward
                  << "' (valid: off | on)\n";
        return 1;
    }
    if (g_triggerForward == "on") {
        s_ble.triggerForward = true;
    }
    if (g_frameAlign != "off" && g_frameAlign != "on") {
        std::cerr << "Invalid --frameAlign='" << g_frameAlign
                  << "' (valid: off | on)\n";
        return 1;
    }
    if (g_strictCeWindow != "off" && g_strictCeWindow != "on") {
        std::cerr << "Invalid --strictCeWindow='" << g_strictCeWindow
                  << "' (valid: off | on)\n";
        return 1;
    }
    // Wire strictCeWindow flag to the BLE link-layer static.
    BleLinkManager::s_strictCeWindow = (g_strictCeWindow == "on");
    if (g_zephyrCe != "off" && g_zephyrCe != "on") {
        std::cerr << "Invalid --zephyrCe='" << g_zephyrCe
                  << "' (valid: off | on)\n";
        return 1;
    }
    // Wire zephyrCe flag to the BLE link-layer static.
    BleLinkManager::s_zephyrCeTerm = (g_zephyrCe == "on");
    // Wire pktTrace flag to both BLE and AODV statics.
    if (g_pktTrace != "off" && g_pktTrace != "on") {
        std::cerr << "Invalid --pktTrace='" << g_pktTrace
                  << "' (valid: off | on)\n";
        return 1;
    }
    BleLinkManager::s_pktTrace = (g_pktTrace == "on");
    AodvNodeEngine::s_pktTrace = (g_pktTrace == "on");

    switch (routingArg) {
        case 0: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::FLOOD); break;
        case 1: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::AODV);  break;
        case 3: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::DSR);   break;
        default: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::AOMDV); break;
    }

    std::cout << "[ble-suite-rtc] TC=" << g_tcNum << " phy=" << g_phyMode
              << " ci=" << (g_tcCi * 1.25) << "ms noise=" << g_tcNoise
              << " run=" << g_tcRun << " routing=" << routingArg
              << " videoAlign=" << g_videoAlign
              << " racadAudio=" << g_racadAudio
              << " frameAlign=" << g_frameAlign
              << " strictCeWindow=" << g_strictCeWindow
              << " zephyrCe=" << g_zephyrCe
              << " bgCoalesce=" << g_bgCoalesceM
              << " triggerForward=" << g_triggerForward << "\n";

    switch (g_tcNum) {
        case 1:  SetupTC1();  break;
        case 2:  SetupTC2();  break;
        case 3:  SetupTC3();  break;
        case 4:  SetupTC4(routingArg); break;
        case 5:  SetupTC5(routingArg); break;
        case 6:  SetupTC6(routingArg); break;
        case 7:  SetupTC7(routingArg); break;
        case 8:  SetupTC8();  break;
        case 9:  SetupTC9();  break;
        case 10: SetupTC10(); break;
        case 11: SetupTC11(); break;
        case 12: SetupTC12(); break;
        case 13: SetupTC13(); break;
        case 14: SetupTC14(); break;
        case 15: SetupTC15(); break;
        case 16: SetupTC16(); break;
        case 17: SetupTC17(); break;
        case 18: SetupTC18(); break;
        case 19: SetupTC19(); break;
        case 20: SetupTC20(); break;
        case 21: SetupTC21(); break;
        case 22: SetupTC22(); break;
        case 23: SetupTC23(); break;
        case 24: SetupTC24(); break;
        case 25: SetupTC25(); break;
        case 26: SetupTC26(); break;
        case 27: SetupTC27(); break;
        default:
            std::cerr << "Unknown TC " << g_tcNum << " (valid: 1-27)\n";
            return 1;
    }

    // Tester seed plumbing: per-TC SetupTC*() calls CommonSetup which forces
    // RngSeedManager::SetRun(1). Override here, after that, before Run().
    RngSeedManager::SetRun(g_seed);

    Simulator::Stop(Seconds(s_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    std::string label = "TC" + std::to_string(g_tcNum) + "_Run" + g_tcRun;
    PrintRtcResults(label);
    BleNode::ClearRegistry();
    return 0;
}
