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
#include "ns3/ble-phy.h"

#include "../src/protocol/AodvRouting.h"
#include "../src/protocol/FloodRouting.h"
#include "../src/model/BleConfig.h"
#include "../src/model/SimConfig.h"
#include "../src/model/SimContext.h"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <algorithm>
#include <unordered_map>
#include <limits>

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
static const uint32_t VIDEO_PKT_SZ  = 460;
static const uint32_t AUDIO_PKT_SZ  = 90;
static const uint32_t CHAT_PKT_SZ   = 200;
static const uint32_t PING_PKT_SZ   = 8;
static const uint32_t IDR_FRAGMENTS = 48;

static const Time VIDEO_INTERVAL = MilliSeconds(100);
static const Time AUDIO_INTERVAL = MilliSeconds(20);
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

// FEC (H-2026-06-06) telemetry/state — see CLI doc above.
//   g_videoEffectiveOwdSamples : per-frame effective OWD (parallel-min) used
//                                by the percentile printout when FEC is on.
//                                With g_videoFec=="off" this stays empty and
//                                the existing g_videoOwdSamples path is used
//                                unchanged (byte-identical).
//   g_videoOrigArrivalUs       : per-frame native-arrival OWD (sparse map);
//                                indexed by SDU-seq mod a small wrap to
//                                match the source emit cadence. Empty when
//                                FEC is off.
//   g_fecBuffer                : per-pair recovery state.
//   g_fecVideoNativeRx /        : diagnostic counters printed when FEC is
//   g_fecVideoRecoveredRx /        on.
//   g_fecParityRx
//
// All FEC state stays empty / zero when g_videoFec=="off".
struct FecPairState {
    bool     f0Seen   = false;
    bool     f1Seen   = false;
    bool     parSeen  = false;
    uint64_t f0Owd    = 0;     // OWD of F_{2k} when seen
    uint64_t f1Owd    = 0;     // OWD of F_{2k+1} when seen
    uint64_t parOwd   = 0;     // OWD of P_k when seen
    bool     f0Done   = false; // delivered (effective OWD already pushed)
    bool     f1Done   = false;
};
static std::unordered_map<uint32_t, FecPairState> g_fecBuffer;
static std::vector<uint64_t> g_videoEffectiveOwdSamples;
static uint64_t g_fecVideoNativeRx     = 0;
static uint64_t g_fecVideoRecoveredRx  = 0;
static uint64_t g_fecParityRx          = 0;
static uint64_t g_fecParityTx          = 0;

// FEC parity SDU size. The "+1" payload byte distinguishes parity packets
// from regular video at the receiver via size demux (existing convention
// in this file: VIDEO_STRIPPED, AUDIO_STRIPPED, etc.).
static const uint32_t PARITY_PKT_SZ  = VIDEO_PKT_SZ + 1;

static uint32_t g_flow2Src2 = 0, g_flow2Dst2 = 0;
static uint32_t g_flow2Seq2 = 0;
static uint64_t g_flow2Rx2  = 0, g_flow2OwdSumUs2 = 0;

// ── TC-level parameters ───────────────────────────────────────────────────
static uint32_t g_tcNum      = 1;
static uint32_t g_phyMode    = 2;
static uint32_t g_tcCi       = 6;
static bool     g_tcNoise    = true;
static bool     g_tcBiribiri = false;
static uint32_t g_tcClm      = 0;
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

// FEC (H-2026-06-06) flag: codec-layer FEC for the video stream.
//   off          — baseline (byte-identical to AVS-only path; no parity).
//   parityBurst  — emit one parity packet per pair of consecutive video
//                  frames, scheduled +1 CI after the second frame to
//                  decouple hop-1 source CE from F_{2k+1}'s CE
//                  (mitigates AVS-collapse). Destination uses parallel-min
//                  recovery: F_i's effective OWD =
//                  min(t_orig, max(t_sibling, t_parity)) when sibling+parity
//                  arrive before F_i's native arrival, else t_orig.
static std::string g_videoFec = "off";

// Tester seed plumbing (per master directive, option (b)): CommonSetup calls
// RngSeedManager::SetRun(1) unconditionally so --RngRun is overwritten. We
// expose --seed=N here and re-apply RngSeedManager::SetRun(g_seed) after the
// per-TC setup has run, before Simulator::Run().
static uint32_t g_seed = 1;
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
// FEC: parity SDU seq carries pair-id k (with PARITY_SEQ_BASE prefix) so
// the receiver can recover pairK = (seq & 0x0FFFFFFFu) without ambiguity
// against the video stream's seq.
static const uint32_t PARITY_SEQ_BASE = 0x40000000u;

static const uint32_t VIDEO_STRIPPED = VIDEO_PKT_SZ + 7;
static const uint32_t AUDIO_STRIPPED = AUDIO_PKT_SZ + 7;
static const uint32_t CHAT_STRIPPED  = CHAT_PKT_SZ  + 7;
static const uint32_t PING_STRIPPED  = PING_PKT_SZ  + 7;
// FEC: parity SDU stripped size at the dst-node hook. Receiver demuxes on
// pktSize == PARITY_STRIPPED to classify a packet as parity vs source frame.
static const uint32_t PARITY_STRIPPED = PARITY_PKT_SZ + 7;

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
    // FEC: reset per-run state. Keeps the off-path byte-identical (these
    // structures stay empty when g_videoFec=="off").
    g_fecBuffer.clear();
    g_videoEffectiveOwdSamples.clear();
    g_fecVideoNativeRx    = 0;
    g_fecVideoRecoveredRx = 0;
    g_fecParityRx         = 0;
    g_fecParityTx         = 0;
}

static void RtcDeliveryHook(uint32_t nodeId, uint32_t pktSize,
                            uint32_t seq, uint64_t owdUs, uint8_t /*hops*/)
{
    if (pktSize == VIDEO_STRIPPED) {
        g_videoRx++; g_videoOwdSumUs += owdUs;
        g_videoOwdSamples.push_back(owdUs);
        // FEC: per-frame native-arrival bookkeeping (used at print-time to
        // compute parallel-min effective OWDs). Off-path leaves g_fecBuffer
        // empty.
        if (g_videoFec == "parityBurst") {
            uint32_t frameIdx = seq & 0x0FFFFFFFu;
            uint32_t pairK = frameIdx >> 1;
            uint32_t sub   = frameIdx & 1u;
            auto& st = g_fecBuffer[pairK];
            if (sub == 0) { st.f0Seen = true; st.f0Owd = owdUs; }
            else          { st.f1Seen = true; st.f1Owd = owdUs; }
            g_fecVideoNativeRx++;
        }
    }
    else if (pktSize == AUDIO_STRIPPED) {
        g_audioRx++; g_audioOwdSumUs += owdUs; g_audioOwdSumSqUs += owdUs * owdUs;
        g_audioOwdSamples.push_back(owdUs);
    }
    else if (pktSize == CHAT_STRIPPED && g_enableChat) { g_chatRx++; }
    else if (pktSize == PING_STRIPPED) { g_pingRx++; g_pingOwdSumUs += owdUs; }
    else if (pktSize == PARITY_STRIPPED) {
        // FEC parity arrival. seq carries pairK with PARITY_SEQ_BASE prefix.
        if (g_videoFec == "parityBurst") {
            uint32_t pairK = seq & 0x0FFFFFFFu;
            auto& st = g_fecBuffer[pairK];
            st.parSeen = true;
            st.parOwd  = owdUs;
            g_fecParityRx++;
        }
        // When FEC is off, parity packets cannot arrive (none are emitted),
        // so no else-branch needed; the size grain stays unique.
    }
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

// FEC: emit parity packet P_k = XOR(F_{2k}, F_{2k+1}) at the source. The
// simulator does not actually XOR bytes (payload contents are random — the
// arithmetic is at the metric/timing grain only), so the parity SDU is a
// regular Packet of size PARITY_PKT_SZ tagged via PARITY_SEQ_BASE+pairK.
// srcTxUs is set to NOW (the parity's emission time), not to either source
// frame's emission — receiver-side OWD for the parity is anchored to its
// own send time, matching the existing video metric pipeline.
static void EmitVideoParity(uint32_t pairK)
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(PARITY_PKT_SZ + s_sim.gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(s_sim.srcNode, s_sim.dstNode,
            PARITY_SEQ_BASE + pairK, pkt, nowUs);
    g_fecParityTx++;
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

    Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + s_sim.gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(s_sim.srcNode, s_sim.dstNode, VIDEO_SEQ_BASE + g_videoSeq++, pkt, nowUs);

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
                    Time ci   = MicroSeconds(s_ble.connIntervalUnits * 1250u);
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

    // FEC (H-2026-06-06): on emission of an odd-indexed source frame
    // F_{2k+1}, schedule the parity P_k for emission +1 CI later. The +1 CI
    // delay decouples P_k's hop-1 source CE from F_{2k+1}'s CE (mitigates
    // AVS-collapse): with AVS=on, the parity will be anchor-aligned to the
    // *next* source-LM CE on its own VideoTick-equivalent path, restoring
    // parallel-min independence at hop 1.
    if (g_videoFec == "parityBurst") {
        uint32_t justEmittedSeq = g_videoSeq - 1;
        // Pair every two consecutive source frames: emit P_k on emission of
        // F_{2k+1}. justEmittedSeq is odd at that moment.
        if ((justEmittedSeq & 1u) == 1u) {
            uint32_t pairK = justEmittedSeq >> 1;
            Time ci = MicroSeconds(s_ble.connIntervalUnits * 1250u);
            Simulator::Schedule(ci, &EmitVideoParity, pairK);
        }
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
                    Time ci   = MicroSeconds(s_ble.connIntervalUnits * 1250u);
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
    s_ble.maxConn           = 4;
    s_ble.biriBiri          = g_tcBiribiri;
    s_ble.bgCiMult          = 0.0;

    s_sim.nNodes        = nNodes;
    s_sim.simTime       = s_simTime;
    s_sim.packetSize    = 0;
    s_sim.ttl           = 7;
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
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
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

// FEC (H-2026-06-06): compute parallel-min effective OWD for each video
// frame using whatever native + parity arrivals are recorded in
// g_fecBuffer. Per pair k:
//   - For F_{2k}: candidate_native = f0Owd if f0Seen else +inf;
//                 candidate_recover = max(f1Owd, parOwd) if f1Seen && parSeen else +inf
//                 effective = min(candidate_native, candidate_recover)
//   - Symmetrically for F_{2k+1}.
// Push effective_us into g_videoEffectiveOwdSamples ONLY when at least one
// of the two candidates is finite (i.e., the frame was effectively delivered
// either natively or via recovery). If both candidates are +inf, the frame
// is lost — does not contribute a sample (matches video PDR semantics).
// Tracks g_fecVideoRecoveredRx (frames where recovery beat or replaced
// native).
//
// No-op when g_videoFec=="off" (g_fecBuffer is empty by design).
static void FinalizeFec()
{
    if (g_videoFec != "parityBurst") return;
    g_videoEffectiveOwdSamples.clear();
    constexpr uint64_t INF = std::numeric_limits<uint64_t>::max();
    for (auto& kv : g_fecBuffer) {
        FecPairState& st = kv.second;
        // F_{2k}
        uint64_t natF0 = st.f0Seen ? st.f0Owd : INF;
        uint64_t recF0 = (st.f1Seen && st.parSeen)
                         ? std::max(st.f1Owd, st.parOwd) : INF;
        if (natF0 != INF || recF0 != INF) {
            uint64_t eff = std::min(natF0, recF0);
            g_videoEffectiveOwdSamples.push_back(eff);
            if (recF0 < natF0) g_fecVideoRecoveredRx++;
        }
        // F_{2k+1}
        uint64_t natF1 = st.f1Seen ? st.f1Owd : INF;
        uint64_t recF1 = (st.f0Seen && st.parSeen)
                         ? std::max(st.f0Owd, st.parOwd) : INF;
        if (natF1 != INF || recF1 != INF) {
            uint64_t eff = std::min(natF1, recF1);
            g_videoEffectiveOwdSamples.push_back(eff);
            if (recF1 < natF1) g_fecVideoRecoveredRx++;
        }
    }
}

static void PrintRtcResults(const std::string& label)
{
    double dataDurS = std::max(0.01, s_simTime - s_dataStartTime);
    const char* phyName = (g_phyMode == 2) ? "2M" :
                          (g_phyMode == 8) ? "CodedS8" : "1M";

    std::cout << "\n=== RTC RESULTS: " << label << " ===\n";
    std::cout << "  PHY=" << phyName << "  CI=" << (g_tcCi * 1.25) << "ms"
              << "  noise=" << g_tcNoise << "  biribiri=" << g_tcBiribiri
              << "  clm=" << g_tcClm << "\n";

    if (g_enableVideo || g_enableIdr) {
        uint64_t videoTx = g_videoSeq;
        double videoPdr = videoTx > 0 ? 100.0 * g_videoRx / videoTx : 0.0;
        double videoOwd = g_videoRx > 0 ? g_videoOwdSumUs / g_videoRx / 1000.0 : 0.0;
        double videoBr  = g_videoRx * VIDEO_PKT_SZ * 8.0 / 1000.0 / dataDurS;
        std::cout << "  VIDEO  tx=" << videoTx << " rx=" << g_videoRx
                  << " PDR=" << std::fixed << std::setprecision(1) << videoPdr << "%"
                  << " OWD=" << videoOwd << "ms bitrate=" << videoBr << "kbps\n";
        // Default percentile path: native-arrival samples (byte-identical to
        // pre-FEC). When FEC is on, FinalizeFec() has populated
        // g_videoEffectiveOwdSamples with parallel-min per-frame effective
        // OWDs; the percentile printout uses that vector instead.
        std::vector<uint64_t>* videoP = &g_videoOwdSamples;
        if (g_videoFec == "parityBurst")
            videoP = &g_videoEffectiveOwdSamples;
        double vp50 = PercentileMs(*videoP, 0.50);
        double vp95 = PercentileMs(*videoP, 0.95);
        double vp99 = PercentileMs(*videoP, 0.99);
        std::cout << "  VIDEO  p50=" << vp50 << "ms p95=" << vp95
                  << "ms p99=" << vp99 << "ms n=" << videoP->size()
                  << " align=" << g_videoAlign << "\n";
        if (g_videoFec == "parityBurst") {
            std::cout << "  VIDEO  fec=parityBurst parityTx=" << g_fecParityTx
                      << " parityRx=" << g_fecParityRx
                      << " nativeRx=" << g_fecVideoNativeRx
                      << " recoveredRx=" << g_fecVideoRecoveredRx << "\n";
        }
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
              << " videoAlign=" << g_videoAlign << "\n";
    std::cout << "===================\n";
}

// ── GROUP A: Ping / Latency Baseline ─────────────────────────────────────
static void SetupTC1() { CommonSetup(2, 20); g_enablePing = true;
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
        for (uint32_t i = 0; i < nNodes; ++i) {
            uint32_t pc = 0;
            for (uint32_t j = i+1; j < nNodes && pc < maxPeers; ++j) {
                double d = s_nodes.Get(i)->GetObject<MobilityModel>()->GetDistanceFrom(
                    s_nodes.Get(j)->GetObject<MobilityModel>());
                if (d <= 25.0) {
                    const uint32_t maxOffsetSlots = maxPeers + 1;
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
                    pc++;
                }
            }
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
    g_tcBiribiri = true; s_ble.biriBiri = true; g_tcCi = 6; s_ble.connIntervalUnits = 6;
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
    g_tcBiribiri = true; s_ble.biriBiri = true; g_tcCi = 6; s_ble.connIntervalUnits = 6;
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
    g_tcBiribiri = true; s_ble.biriBiri = true; g_tcCi = 6; s_ble.connIntervalUnits = 6;
    SetupLinearChain(6, g_tcDistance, 6, 2); ScheduleRouteDiscovery(); ScheduleRtcTraffic(); }
static void SetupTC25() {
    uint32_t nNodes = 20; CommonSetup(nNodes, 60);
    g_enableVideo = true; g_tcCi = 40; s_ble.connIntervalUnits = 40;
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
    const uint32_t maxPeers = 5;
    Simulator::Schedule(MilliSeconds(200), [nNodes, maxPeers]() {
        for (uint32_t i = 0; i < nNodes; ++i) {
            uint32_t pc = 0;
            for (uint32_t j = i+1; j < nNodes && pc < maxPeers; ++j) {
                double d = s_nodes.Get(i)->GetObject<MobilityModel>()->GetDistanceFrom(
                    s_nodes.Get(j)->GetObject<MobilityModel>());
                if (d <= 20.0) {
                    const uint32_t maxOffsetSlots = maxPeers + 1;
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
                    pc++;
                }
            }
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
    //   biribiri=off  (this is the analogue of TC10, not TC11)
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
    //   --ci=6 --biribiri=true → CI=7.5 ms biribiri=on (secondary regime)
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

    // Random placement in 100m × 100m square
    Ptr<UniformRandomVariable> rng = CreateObject<UniformRandomVariable>();
    rng->SetAttribute("Min", DoubleValue(0.0));
    rng->SetAttribute("Max", DoubleValue(100.0));
    for (uint32_t i = 0; i < nNodes; ++i) {
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(rng->GetValue(), rng->GetValue(), 0));
    }

    // Link establishment: range 70m, maxPeers=6 (matches findings.md sweep)
    constexpr uint32_t maxPeers = 6;
    Simulator::Schedule(MilliSeconds(200), [nNodes, maxPeers]() {
        for (uint32_t i = 0; i < nNodes; ++i) {
            uint32_t pc = 0;
            for (uint32_t j = i + 1; j < nNodes && pc < maxPeers; ++j) {
                double d = s_nodes.Get(i)->GetObject<MobilityModel>()->GetDistanceFrom(
                    s_nodes.Get(j)->GetObject<MobilityModel>());
                if (d <= 70.0) {
                    const uint32_t maxOffsetSlots = maxPeers + 1;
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
                    pc++;
                }
            }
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
    cmd.AddValue("biribiri", "Enable pipeline path upgrade", g_tcBiribiri);
    cmd.AddValue("clm",      "CLM max flows",             g_tcClm);
    cmd.AddValue("run",      "Run variant A or B",        g_tcRun);
    cmd.AddValue("distance", "Node spacing (m)",          g_tcDistance);
    cmd.AddValue("routing",  "Routing (0-3)",             routingArg);
    cmd.AddValue("hops",     "Hop count for TC2",         g_tcHops);
    cmd.AddValue("audioAlign","AAS audio source pacing: off | firstHop", g_audioAlign);
    cmd.AddValue("videoAlign","AVS video source pacing: off | firstHop", g_videoAlign);
    cmd.AddValue("videoFec",  "FEC for video: off | parityBurst", g_videoFec);
    cmd.AddValue("seed",     "Tester seed plumbing: applied via RngSeedManager::SetRun after per-TC CommonSetup.", g_seed);
    cmd.Parse(argc, argv);

    if (g_videoAlign != "off" && g_videoAlign != "firstHop") {
        std::cerr << "Invalid --videoAlign='" << g_videoAlign
                  << "' (valid: off | firstHop)\n";
        return 1;
    }
    if (g_videoFec != "off" && g_videoFec != "parityBurst") {
        std::cerr << "Invalid --videoFec='" << g_videoFec
                  << "' (valid: off | parityBurst)\n";
        return 1;
    }

    switch (routingArg) {
        case 0: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::FLOOD); break;
        case 1: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::AODV);  break;
        case 3: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::DSR);   break;
        default: s_sim.routingMode = static_cast<uint32_t>(RoutingMode::AOMDV); break;
    }

    std::cout << "[ble-suite-rtc] TC=" << g_tcNum << " phy=" << g_phyMode
              << " ci=" << (g_tcCi * 1.25) << "ms noise=" << g_tcNoise
              << " run=" << g_tcRun << " routing=" << routingArg
              << " videoAlign=" << g_videoAlign << "\n";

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

    // FEC: compute parallel-min effective OWDs from g_fecBuffer before
    // printing percentiles. No-op when g_videoFec=="off".
    FinalizeFec();

    std::string label = "TC" + std::to_string(g_tcNum) + "_Run" + g_tcRun;
    PrintRtcResults(label);
    BleNode::ClearRegistry();
    return 0;
}
