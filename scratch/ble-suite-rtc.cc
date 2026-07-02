// ble-suite-rtc.cc — Video RTC over BLE Mesh Test Suite
//
// 26 test cases across 8 groups modelling bit-chat video RTC parameters:
//   Video : H.264 fragments, 460 B @ 100 ms (10 fps, ~37 kbps)
//   Audio : Opus frames,      90 B @  20 ms (50 fps, ~36 kbps)
//   Chat  : text messages,   200 B @ 500 ms (~3 kbps)
//   Ping  : RTT probes,        8 B @   1 s  (~0.1 kbps)
//   IDR   : first-frame burst, 48 × 460 B at t=dataStart
//
// Usage:
//   ./ns3 run "ble-suite-rtc --tc=1"
//   ./ns3 run "ble-suite-rtc --tc=4 --routing=0"   # FLOOD
//   ./ns3 run "ble-suite-rtc --tc=4 --routing=2"   # AOMDV
//   ./ns3 run "ble-suite-rtc --tc=12"              # IDR spike
//   ./ns3 run "ble-suite-rtc --tc=17 --run=B"      # CI relaxation
//   ./ns3 run "ble-suite-rtc --tc=19 --phy=1"      # 1M PHY
//   ./ns3 run "ble-suite-rtc --tc=19 --phy=2"      # 2M PHY
//   ./ns3 run "ble-suite-rtc --tc=20 --distance=15"# range test

#include "ble-common.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

// ── Stream constants (from bit-chat AppConstants) ─────────────────────────
static const uint32_t VIDEO_PKT_SZ  = 460;  // MAX_FRAGMENT_SIZE
static const uint32_t AUDIO_PKT_SZ  = 90;   // Opus 36 kbps, 20 ms frame
static const uint32_t CHAT_PKT_SZ   = 200;  // text message
static const uint32_t PING_PKT_SZ   = 8;    // seq(4) + timestamp(4)
static const uint32_t IDR_FRAGMENTS = 48;   // ~22 KB IDR / 460 B = 48 frags

static const Time VIDEO_INTERVAL = MilliSeconds(100);  // 10 fps
static const Time AUDIO_INTERVAL = MilliSeconds(20);   // 50 fps
static const Time CHAT_INTERVAL  = MilliSeconds(500);  // 2 msg/s
static const Time PING_INTERVAL  = MilliSeconds(1000); // 1 ping/s

// ── GOP video frame model (opt-in via --frames; default OFF) ─────────────────
static uint32_t g_frameBitrateKbps = 450;   // target video bitrate (kbps)
static uint32_t g_gopLen           = 30;    // frames per GOP (1 IDR/sec @ 30 fps)
static double   g_ipRatio          = 8.0;   // I:P mean size ratio (H.264-typical 6-10x)
static double   g_pFrameCoV        = 0.30;  // P-frame size coefficient of variation
static uint32_t g_frameFragPayload = 211;   // app bytes/LL PDU (211+6 FragHdr+26 AODV+8 MAC = 251 = MAX_PDU_PAYLOAD)
static uint32_t g_frameDeadlineMs  = 100;   // per-frame playout deadline (ms)
// Derived in CommonSetup() (defaults match 450 kbps / k=8 / CoV=0.30):
static double   g_pFrameMeanB = 1520.0, g_pFrameStdB = 456.0;
static double   g_pFrameMinB  = 200.0,  g_pFrameMaxB = 6080.0;
static uint32_t g_iFrameB     = 12162;
static Time     g_frameInterval = NanoSeconds(33333333); // 30 fps (avoids ms-rounding drift)
static Ptr<NormalRandomVariable> g_pFrameRng;            // reproducible P-frame size sampler

// ── Trace-driven mode (opt-in via --videoTrace <file>; replays real codec frames) ─
// CSV: "frame_idx,type,size_bytes" with type in {I,P,B}; '#'/header lines skipped.
// Sizes are replayed at NATIVE bytes (not rescaled); frames are emitted in file
// order at g_frameInterval and the trace LOOPS when exhausted. Generated offline
// from H.264 (e.g. ffprobe -show_entries frame=pkt_size,pict_type). See scratch/traces/.
struct TraceFrame { uint32_t sizeBytes; char type; };  // type: 'I','P','B'
static std::vector<TraceFrame> g_videoTrace;            // loaded once; empty => synthetic
static size_t   g_videoTraceCursor = 0;                 // next frame to emit (wraps)
static std::string g_videoTraceFile;                    // --videoTrace path ("" => synthetic)
static std::string g_transportTraceCsvFile;             // --transportTraceCsv path
static std::unique_ptr<std::ofstream> g_transportTraceCsv;
static uint64_t g_transportTraceRows = 0;

// Audio trace (opt-in via --audioTrace <file>; replays real Opus frame sizes).
// CSV: "frame_idx,size_bytes" (audio has no I/P/B). Native sizes, emitted at
// AUDIO_INTERVAL (20 ms), looping. Empty => fixed AUDIO_PKT_SZ (legacy behaviour).
static std::vector<uint32_t> g_audioTrace;              // per-frame byte sizes
static size_t   g_audioTraceCursor = 0;
static std::string g_audioTraceFile;

// Per-frame registry (keyed by frame origSeq) + frame-level counters.
// type: 'I'/'P'/'B' (synthetic mode uses 'I'/'P' only). isIdr kept for back-compat.
struct FrameInfo { uint32_t sizeBytes; bool isIdr; bool delivered; char type; };
static std::map<uint32_t, FrameInfo> g_videoFrameReg;
struct VideoFrameLatencyInfo {
    uint64_t fragAgeSumUs{0};
    uint32_t fragRx{0};
};
static std::map<uint32_t, VideoFrameLatencyInfo> g_videoFrameLatencyReg;
static uint64_t g_videoFramesTx = 0, g_videoFramesRx = 0;
static uint64_t g_videoIFramesTx = 0, g_videoIFramesRx = 0;
static uint64_t g_videoPFramesTx = 0, g_videoPFramesRx = 0;
static uint64_t g_videoBFramesTx = 0, g_videoBFramesRx = 0;
static uint64_t g_videoFrameOwdSumUs = 0, g_videoFrameOwdSumSqUs = 0;
static uint64_t g_videoFrameBytesRx = 0, g_videoFramesOnTime = 0;
static uint64_t g_videoFrameFirstRxUs = 0, g_videoFrameLastRxUs = 0;
static std::vector<uint64_t> g_videoFrameOwdSamplesUs;
static uint64_t g_videoTransportFragsTx = 0, g_videoTransportFragsRx = 0;
static uint64_t g_videoTransportOwdSumUs = 0, g_videoTransportOwdSumSqUs = 0;
static uint64_t g_videoTransportFirstTxOwdSumUs = 0;
static uint64_t g_videoTransportLastHopOwdSumUs = 0;
static uint64_t g_videoTransportSourceQueueSumUs = 0;
static uint64_t g_videoTransportFirstRelayAgeSumUs = 0;
static uint64_t g_videoTransportFirstHopOwdSumUs = 0;
static uint64_t g_videoTransportRelayPathWaitSumUs = 0;
static uint64_t g_videoTransportFirstTxOwdSamples = 0;
static uint64_t g_videoTransportLastHopOwdSamples = 0;
static uint64_t g_videoTransportSourceQueueSamples = 0;
static uint64_t g_videoTransportFirstRelayAgeSamples = 0;
static uint64_t g_videoTransportFirstHopOwdSamples = 0;
static uint64_t g_videoTransportRelayPathWaitSamples = 0;
static uint64_t g_videoFrameReassemblyWaitSumUs = 0;
static uint64_t g_videoFrameReassemblyWaitSamples = 0;
static std::vector<uint64_t> g_videoTransportOwdSamplesUs;
static std::vector<uint64_t> g_videoTransportFirstTxOwdSamplesUs;
static std::vector<uint64_t> g_videoTransportLastHopOwdSamplesUs;
static std::vector<uint64_t> g_videoTransportSourceQueueSamplesUs;
static std::vector<uint64_t> g_videoTransportFirstRelayAgeSamplesUs;
static std::vector<uint64_t> g_videoTransportFirstHopOwdSamplesUs;
static std::vector<uint64_t> g_videoTransportRelayPathWaitSamplesUs;
static std::vector<uint64_t> g_videoFrameReassemblyWaitSamplesUs;
static uint64_t g_videoBleRouteToNetDeviceSumUs = 0;
static uint64_t g_videoBleNetDeviceQueueSumUs = 0;
static uint64_t g_videoBleBbToLmSumUs = 0;
static uint64_t g_videoBleLmQueueSumUs = 0;
static uint64_t g_videoBleLmEventWaitSumUs = 0;
static uint64_t g_videoBleLmInEventWaitSumUs = 0;
static uint64_t g_videoBleTxPrepSumUs = 0;
static uint64_t g_videoBleTxAirSumUs = 0;
static uint64_t g_videoBleTxToRxStartSumUs = 0;
static uint64_t g_videoBleRxAirSumUs = 0;
static uint64_t g_videoBleRxEndToMacSumUs = 0;
static uint64_t g_videoBleMacToRouteSumUs = 0;
static uint64_t g_videoBleHopCountSum = 0;
static uint64_t g_videoBlePduAttemptSum = 0;
static uint64_t g_videoBleLatencySamples = 0;
static std::vector<uint64_t> g_videoBleRouteToNetDeviceSamplesUs;
static std::vector<uint64_t> g_videoBleNetDeviceQueueSamplesUs;
static std::vector<uint64_t> g_videoBleBbToLmSamplesUs;
static std::vector<uint64_t> g_videoBleLmQueueSamplesUs;
static std::vector<uint64_t> g_videoBleLmEventWaitSamplesUs;
static std::vector<uint64_t> g_videoBleLmInEventWaitSamplesUs;
static std::vector<uint64_t> g_videoBleTxPrepSamplesUs;
static std::vector<uint64_t> g_videoBleTxAirSamplesUs;
static std::vector<uint64_t> g_videoBleTxToRxStartSamplesUs;
static std::vector<uint64_t> g_videoBleRxAirSamplesUs;
static std::vector<uint64_t> g_videoBleRxEndToMacSamplesUs;
static std::vector<uint64_t> g_videoBleMacToRouteSamplesUs;

static double
UsToMs(uint64_t us)
{
    return static_cast<double>(us) / 1000.0;
}

static double
RtcPercentileMs(std::vector<uint64_t> samples, double q)
{
    if (samples.empty())
        return 0.0;
    std::sort(samples.begin(), samples.end());
    double pos = std::ceil(q * static_cast<double>(samples.size())) - 1.0;
    if (pos < 0.0)
        pos = 0.0;
    size_t idx = static_cast<size_t>(pos);
    if (idx >= samples.size())
        idx = samples.size() - 1;
    return static_cast<double>(samples[idx]) / 1000.0;
}

static const char*
RoleName(uint32_t role)
{
    switch (role)
    {
    case BleLinkManager::SLAVE_ROLE:
        return "slave";
    case BleLinkManager::MASTER_ROLE:
        return "master";
    case BleLinkManager::STANDBY_ROLE:
        return "standby";
    case BleLinkManager::CONNECTIONLESS_ROLE:
        return "connectionless";
    default:
        return "unknown";
    }
}

static std::string
FormatHopTimeline(const BleLatencyTag& tag)
{
    std::ostringstream os;
    uint32_t n = std::min(tag.GetRecordedHopCount(), BleLatencyTag::MAX_HOP_RECORDS);
    for (uint32_t i = 0; i < n; ++i)
    {
        const auto& hop = tag.GetHopRecord(i);
        if (i > 0)
            os << "|";
        os << i
           << ":" << hop.txNode << ">" << hop.rxNode
           << ":" << RoleName(hop.role)
           << ":lm_event=" << UsToMs(hop.lmEventWaitUs)
           << ":lm_in_event=" << UsToMs(hop.lmInEventWaitUs)
           << ":tx_air=" << UsToMs(hop.txAirUs)
           << ":mac_route=" << UsToMs(hop.macToRouteUs);
    }
    return os.str();
}

// ── Per-stream state ──────────────────────────────────────────────────────
static uint32_t g_videoSeq = 0, g_audioSeq = 0, g_chatSeq = 0, g_pingSeq = 0;
static uint64_t g_videoRx  = 0, g_audioRx  = 0, g_chatRx  = 0, g_pingRx  = 0;
static uint64_t g_videoOwdSumUs = 0, g_audioOwdSumUs = 0;
static uint64_t g_audioOwdSumSqUs = 0; // for jitter stddev
static uint64_t g_audioBytesRx = 0;    // real reassembled audio bytes (trace mode goodput)
static uint64_t g_pingOwdSumUs = 0;
static uint64_t g_idrRx = 0;           // IDR burst delivery count
static uint32_t g_idrSent = 0;         // IDR burst sent count

// Flow-2 state (for multi-call tests)
static uint32_t g_flow2Src2 = 0, g_flow2Dst2 = 0;
static uint32_t g_flow2Seq2 = 0;
static uint64_t g_flow2Rx2  = 0, g_flow2OwdSumUs2 = 0;

// ── TC-level parameters (set by each SetupTCN function) ───────────────────
static uint32_t g_tcNum      = 1;
static uint32_t g_phyMode    = 2;    // 1=1M, 2=2M, 8=CodedS8
static uint32_t g_tcCi       = 6;    // CI in 1.25ms units
static bool     g_tcNoise    = true; // enable PHY noise
static bool     g_tcBiribiri = false;
static uint32_t g_tcClm      = 0;
static std::string g_tcRun   = "A";  // "A" or "B" for dual-run TCs
static double   g_tcDistance = 10.0; // node spacing (m)
static uint32_t g_tcMaintenanceLinks = UINT32_MAX; // TC17 override; default keeps legacy 3
static uint32_t g_tcMaintenanceCi = 0;             // TC17 override; 0 uses Run A/B policy
static bool     g_enableVideo = false;
static bool     g_enableAudio = false;
static bool     g_enableChat  = false;
static bool     g_enablePing  = false;
static bool     g_enableIdr   = false;
static bool     g_enableFlow2 = false;
static bool     g_enableFrames = false; // master switch for GOP video frame model

// ── Reset per-stream counters between runs ────────────────────────────────
static void ResetRtcCounters()
{
    g_videoSeq = g_audioSeq = g_chatSeq = g_pingSeq = 0;
    g_videoRx  = g_audioRx  = g_chatRx  = g_pingRx  = 0;
    g_videoOwdSumUs = g_audioOwdSumUs = g_audioOwdSumSqUs = 0;
    g_audioBytesRx = 0;
    g_pingOwdSumUs = 0;
    g_idrRx = 0; g_idrSent = 0;
    g_flow2Seq2 = g_flow2Rx2 = g_flow2OwdSumUs2 = 0;
    // Frame-model counters
    g_videoFramesTx = g_videoFramesRx = 0;
    g_videoIFramesTx = g_videoIFramesRx = 0;
    g_videoPFramesTx = g_videoPFramesRx = 0;
    g_videoBFramesTx = g_videoBFramesRx = 0;
    g_videoFrameOwdSumUs = g_videoFrameOwdSumSqUs = 0;
    g_videoFrameBytesRx = g_videoFramesOnTime = 0;
    g_videoFrameFirstRxUs = g_videoFrameLastRxUs = 0;
    g_videoFrameOwdSamplesUs.clear();
    g_videoTransportFragsTx = g_videoTransportFragsRx = 0;
    g_videoTransportOwdSumUs = g_videoTransportOwdSumSqUs = 0;
    g_videoTransportFirstTxOwdSumUs = 0;
    g_videoTransportLastHopOwdSumUs = 0;
    g_videoTransportSourceQueueSumUs = 0;
    g_videoTransportFirstRelayAgeSumUs = 0;
    g_videoTransportFirstHopOwdSumUs = 0;
    g_videoTransportRelayPathWaitSumUs = 0;
    g_videoTransportFirstTxOwdSamples = 0;
    g_videoTransportLastHopOwdSamples = 0;
    g_videoTransportSourceQueueSamples = 0;
    g_videoTransportFirstRelayAgeSamples = 0;
    g_videoTransportFirstHopOwdSamples = 0;
    g_videoTransportRelayPathWaitSamples = 0;
    g_videoFrameReassemblyWaitSumUs = 0;
    g_videoFrameReassemblyWaitSamples = 0;
    g_videoTransportOwdSamplesUs.clear();
    g_videoTransportFirstTxOwdSamplesUs.clear();
    g_videoTransportLastHopOwdSamplesUs.clear();
    g_videoTransportSourceQueueSamplesUs.clear();
    g_videoTransportFirstRelayAgeSamplesUs.clear();
    g_videoTransportFirstHopOwdSamplesUs.clear();
    g_videoTransportRelayPathWaitSamplesUs.clear();
    g_videoFrameReassemblyWaitSamplesUs.clear();
    g_videoBleRouteToNetDeviceSumUs = 0;
    g_videoBleNetDeviceQueueSumUs = 0;
    g_videoBleBbToLmSumUs = 0;
    g_videoBleLmQueueSumUs = 0;
    g_videoBleLmEventWaitSumUs = 0;
    g_videoBleLmInEventWaitSumUs = 0;
    g_videoBleTxPrepSumUs = 0;
    g_videoBleTxAirSumUs = 0;
    g_videoBleTxToRxStartSumUs = 0;
    g_videoBleRxAirSumUs = 0;
    g_videoBleRxEndToMacSumUs = 0;
    g_videoBleMacToRouteSumUs = 0;
    g_videoBleHopCountSum = 0;
    g_videoBlePduAttemptSum = 0;
    g_videoBleLatencySamples = 0;
    g_videoBleRouteToNetDeviceSamplesUs.clear();
    g_videoBleNetDeviceQueueSamplesUs.clear();
    g_videoBleBbToLmSamplesUs.clear();
    g_videoBleLmQueueSamplesUs.clear();
    g_videoBleLmEventWaitSamplesUs.clear();
    g_videoBleLmInEventWaitSamplesUs.clear();
    g_videoBleTxPrepSamplesUs.clear();
    g_videoBleTxAirSamplesUs.clear();
    g_videoBleTxToRxStartSamplesUs.clear();
    g_videoBleRxAirSamplesUs.clear();
    g_videoBleRxEndToMacSamplesUs.clear();
    g_videoBleMacToRouteSamplesUs.clear();
    g_lastCigHops = 0;
    g_lastCigIsoUs = 0;
    g_lastCigSubOffsetUs = 0;
    g_lastCigHopSpacingUs = 0;
    g_lastCigWindowUs = 0;
    g_lastCigPathSpanUs = 0;
    g_lastCigScheduleEndUs = 0;
    g_lastCigPipelineFitsIso = true;
    g_lastCigAdjacentPairSpanUs = 0;
    g_lastCigAdjacentPairGuardUs = 0;
    g_lastCigAdjacentPairFitsIso = true;
    g_lastRoleSwitchHighwayHops = 0;
    g_lastRoleSwitchHighwaySkips = 0;
    g_videoFrameReg.clear();
    g_videoFrameLatencyReg.clear();
    g_videoTraceCursor = 0;   // restart trace replay each run (keep loaded g_videoTrace)
    g_audioTraceCursor = 0;   // restart audio trace replay each run
    g_transportTraceRows = 0;
}

// ── Per-packet delivery hook (registered with my-ble-test.cc) ────────────
// Identifies stream by payload size and updates per-stream counters.
// pktSize is the packet size AFTER the routing header (26 bytes for AOMDV)
// has been stripped. The payload includes g_gattOverhead (7 bytes).
// So: pktSize = original_payload + g_gattOverhead = stream_size + 7
// Effective sizes after routing header strip:
//   Video: 460 + 7 = 467 bytes
//   Audio:  90 + 7 =  97 bytes
//   Chat:  200 + 7 = 207 bytes  (same as SourceTick default!)
//   Ping:    8 + 7 =  15 bytes
// Note: Chat and SourceTick (200B) have the same stripped size.
// We distinguish them by context (g_enableChat flag).
static const uint32_t VIDEO_STRIPPED = VIDEO_PKT_SZ + 7; // 467
static const uint32_t AUDIO_STRIPPED = AUDIO_PKT_SZ + 7; //  97
static const uint32_t CHAT_STRIPPED  = CHAT_PKT_SZ  + 7; // 207
static const uint32_t PING_STRIPPED  = PING_PKT_SZ  + 7; //  15

// Forward decl: defined after the seq-base constants + frame globals below.
static void RtcFrameClassify(uint32_t origSeq, uint32_t pktSize, uint64_t owdUs);

static void RtcDeliveryHook(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs, uint32_t origSeq)
{
    if (g_enableFrames) {
        // Frame mode: classify by seq-namespace (top nibble); delegate to a
        // helper defined where VIDEO_SEQ_BASE etc. are in scope.
        RtcFrameClassify(origSeq, pktSize, owdUs);
        return;
    }
    // ── Legacy size-based classification (UNCHANGED; preserves all TC numbers) ──
    (void)origSeq;
    if (pktSize == VIDEO_STRIPPED) {
        g_videoRx++;
        g_videoOwdSumUs += owdUs;
    } else if (pktSize == AUDIO_STRIPPED) {
        g_audioRx++;
        g_audioOwdSumUs += owdUs;
        g_audioOwdSumSqUs += owdUs * owdUs;
    } else if (pktSize == CHAT_STRIPPED && g_enableChat) {
        // Only count as chat if chat is enabled (otherwise it's SourceTick)
        g_chatRx++;
    } else if (pktSize == PING_STRIPPED) {
        g_pingRx++;
        g_pingOwdSumUs += owdUs;
    }
    // IDR fragments have same size as video
    if (g_enableIdr && pktSize == VIDEO_STRIPPED && g_idrRx < IDR_FRAGMENTS)
        g_idrRx++;
}

// Flow-2 hook (for multi-call tests where flow2 goes to a different dst)
[[maybe_unused]] static void Flow2DeliveryHook(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs)
{
    if (nodeId == g_flow2Dst2) {
        g_flow2Rx2++;
        g_flow2OwdSumUs2 += owdUs;
    }
}

// ── Stream sequence number bases (to avoid dedup collisions) ─────────────
// The AOMDV dedup key is (src << 32) | seq. All streams from the same
// source share the same src, so we must use disjoint seq ranges.
static const uint32_t VIDEO_SEQ_BASE = 0x00000000u;
static const uint32_t AUDIO_SEQ_BASE = 0x10000000u;
static const uint32_t CHAT_SEQ_BASE  = 0x20000000u;
static const uint32_t PING_SEQ_BASE  = 0x30000000u;

// ── Traffic tick functions ────────────────────────────────────────────────

static void VideoTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, VIDEO_SEQ_BASE + g_videoSeq++, pkt, nowUs);
    Simulator::Schedule(VIDEO_INTERVAL, &VideoTick);
}

// ── Frame-mode stream classification (called by RtcDeliveryHook) ────────────
static void VideoFrameDelivered(uint32_t origSeq, uint32_t pktSize, uint64_t owdUs);
static void RtcFrameClassify(uint32_t origSeq, uint32_t pktSize, uint64_t owdUs)
{
    switch (origSeq & 0xF0000000u) {
        case VIDEO_SEQ_BASE: VideoFrameDelivered(origSeq, pktSize, owdUs); break;
        case AUDIO_SEQ_BASE: g_audioRx++; g_audioOwdSumUs += owdUs;
                             g_audioOwdSumSqUs += owdUs * owdUs;
                             g_audioBytesRx += pktSize; break;
        case CHAT_SEQ_BASE:  if (g_enableChat) g_chatRx++; break;
        case PING_SEQ_BASE:  g_pingRx++; g_pingOwdSumUs += owdUs; break;
    }
}

// ── Trace loader: parse "frame_idx,type,size_bytes" CSV into g_videoTrace ─────
// Tolerant: skips blank lines, '#' comments, and a "frame_idx,..." header row.
// Accepts either column order I/P/B-then-size or size-then-type per row by
// detecting which token is the {I,P,B} type. Returns frame count (0 => failure).
static size_t LoadVideoTrace(const std::string& path)
{
    g_videoTrace.clear();
    std::ifstream f(path);
    NS_ABORT_MSG_IF(!f.is_open(), "--videoTrace: cannot open trace file: " + path);
    auto trimToken = [](std::string t) {
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
        return t;
    };
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        // split on commas (and tolerate whitespace/tabs)
        std::vector<std::string> tok;
        std::string cur;
        for (char c : line) {
            if (c == ',' || c == '\t' || c == ' ') {
                if (!cur.empty()) { tok.push_back(cur); cur.clear(); }
            } else { cur.push_back(c); }
        }
        if (!cur.empty()) tok.push_back(cur);
        if (tok.size() < 2) continue;
        // find the frame-type token ('I'/'P'/'B', case-insensitive) and a size token
        char type = 0; long sz = -1;
        for (auto t : tok) {
            t = trimToken(t);
            if (t.empty()) continue;
            char c0 = static_cast<char>(std::toupper(t[0]));
            if (t.size() == 1 && (c0 == 'I' || c0 == 'P' || c0 == 'B')) {
                type = c0;
            } else {
                char* end = nullptr;
                long v = std::strtol(t.c_str(), &end, 10);
                if (end != t.c_str() && *end == '\0' && v > 0) sz = v; // largest valid int = size
            }
        }
        if (type == 0 || sz <= 0) continue;  // skip header ("frame_idx,type,size_bytes") & junk
        g_videoTrace.push_back(TraceFrame{ static_cast<uint32_t>(sz), type });
    }
    return g_videoTrace.size();
}

// ── Audio trace loader: parse "frame_idx,size_bytes" CSV into g_audioTrace ─────
// Tolerant: skips blank/#-comment/header lines; takes the largest positive integer
// token on each row as the frame size (audio frames carry no I/P/B type).
static size_t LoadAudioTrace(const std::string& path)
{
    g_audioTrace.clear();
    std::ifstream f(path);
    NS_ABORT_MSG_IF(!f.is_open(), "--audioTrace: cannot open trace file: " + path);
    auto trimToken = [](std::string t) {
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
        return t;
    };
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> tok; std::string cur;
        for (char c : line) {
            if (c == ',' || c == '\t' || c == ' ') {
                if (!cur.empty()) { tok.push_back(cur); cur.clear(); }
            } else cur.push_back(c);
        }
        if (!cur.empty()) tok.push_back(cur);
        long sz = -1;
        for (auto t : tok) {
            t = trimToken(t);
            if (t.empty()) continue;
            char* end = nullptr;
            long v = std::strtol(t.c_str(), &end, 10);
            if (end != t.c_str() && *end == '\0' && v > 0) sz = v; // last/largest valid int = size
        }
        if (sz > 0) g_audioTrace.push_back(static_cast<uint32_t>(sz));
    }
    return g_audioTrace.size();
}

// ── GOP frame generator (frames mode): one SDU per frame, fragmented by SendSdu ──
// Two size sources:
//   • trace mode (g_videoTrace non-empty): replay native {type,size} in file order, looping.
//   • synthetic mode: IDR (I) when idx % g_gopLen == 0 (fixed size), else Gaussian P-frame.
// All fragments of a frame share one origSeq and one srcTxUs (encode time).
static void VideoFrameTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    uint32_t idx = g_videoSeq;
    uint32_t sz;
    char     type;
    if (!g_videoTrace.empty()) {
        const TraceFrame& tf = g_videoTrace[g_videoTraceCursor];
        g_videoTraceCursor = (g_videoTraceCursor + 1) % g_videoTrace.size();
        sz   = tf.sizeBytes;
        type = tf.type;
    } else if (idx % g_gopLen == 0) {
        sz = g_iFrameB; type = 'I';
    } else {
        double s = g_pFrameRng->GetValue();
        sz = static_cast<uint32_t>(std::min(g_pFrameMaxB, std::max(g_pFrameMinB, s)));
        type = 'P';
    }
    bool isIdr = (type == 'I');
    uint32_t frameSeq = VIDEO_SEQ_BASE + g_videoSeq++;
    uint32_t sduBytes = sz + g_gattOverhead;
    uint32_t nFrags = (sduBytes + g_frameFragPayload - 1) / g_frameFragPayload;
    g_videoTransportFragsTx += std::max<uint32_t>(1, nFrags);
    g_videoFrameReg[frameSeq] = FrameInfo{ sduBytes, isIdr, false, type };
    g_videoFramesTx++;
    if (type == 'I') g_videoIFramesTx++;
    else if (type == 'B') g_videoBFramesTx++;
    else g_videoPFramesTx++;
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    Ptr<Packet> pkt = Create<Packet>(sduBytes);
    SendSdu(g_srcNode, g_dstNode, frameSeq, pkt, nowUs);
    Simulator::Schedule(g_frameInterval, &VideoFrameTick);
}

// Fired once per fully-reassembled video frame (from RtcFrameClassify).
static void VideoFrameDelivered(uint32_t origSeq, uint32_t pktSize, uint64_t owdUs)
{
    auto it = g_videoFrameReg.find(origSeq);
    char type;
    if (it != g_videoFrameReg.end()) {
        if (it->second.delivered) return;   // guard against any double-fire
        it->second.delivered = true;
        type = it->second.type;
    } else {
        // Fallback (should not happen): infer I/P from synthetic GOP cadence.
        type = (((origSeq - VIDEO_SEQ_BASE) % g_gopLen) == 0) ? 'I' : 'P';
    }
    g_videoFramesRx++;
    g_videoRx++;                            // keep legacy aggregate live
    if (type == 'I') g_videoIFramesRx++;
    else if (type == 'B') g_videoBFramesRx++;
    else g_videoPFramesRx++;
    g_videoFrameBytesRx    += pktSize;      // true SDU bytes (incl gattOverhead)
    g_videoFrameOwdSumUs   += owdUs;
    g_videoFrameOwdSumSqUs += owdUs * owdUs;
    g_videoFrameOwdSamplesUs.push_back(owdUs);
    g_videoOwdSumUs        += owdUs;
    auto latIt = g_videoFrameLatencyReg.find(origSeq);
    if (latIt != g_videoFrameLatencyReg.end() && latIt->second.fragRx > 0) {
        uint64_t meanFragAgeUs = latIt->second.fragAgeSumUs / latIt->second.fragRx;
        if (owdUs >= meanFragAgeUs) {
            uint64_t reassemblyWaitUs = owdUs - meanFragAgeUs;
            g_videoFrameReassemblyWaitSumUs += reassemblyWaitUs;
            g_videoFrameReassemblyWaitSamples++;
            g_videoFrameReassemblyWaitSamplesUs.push_back(reassemblyWaitUs);
        }
        g_videoFrameLatencyReg.erase(latIt);
    }
    uint64_t rxUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
    if (g_videoFrameFirstRxUs == 0) g_videoFrameFirstRxUs = rxUs;
    g_videoFrameLastRxUs = rxUs;
    if (owdUs <= static_cast<uint64_t>(g_frameDeadlineMs) * 1000ULL)
        g_videoFramesOnTime++;
}

static void VideoTransportFragmentDelivered(uint32_t /*origSeq*/, uint64_t owdUs)
{
    g_videoTransportFragsRx++;
    g_videoTransportOwdSumUs += owdUs;
    g_videoTransportOwdSumSqUs += owdUs * owdUs;
    g_videoTransportOwdSamplesUs.push_back(owdUs);
}

static void VideoTransportFragmentLatency(uint32_t origSeq,
                                          uint64_t genToRxUs,
                                          uint64_t firstTxToRxUs,
                                          uint64_t lastHopToRxUs,
                                          uint64_t genToFirstTxUs,
                                          uint64_t genToFirstRelayRxUs,
                                          uint64_t routeToNetDeviceUs,
                                          uint64_t netDeviceQueueUs,
                                          uint64_t bbToLmUs,
                                          uint64_t lmQueueUs,
                                          uint64_t lmEventWaitUs,
                                          uint64_t lmInEventWaitUs,
                                          uint64_t txPrepUs,
                                          uint64_t txAirUs,
                                          uint64_t txToRxStartUs,
                                          uint64_t rxAirUs,
                                          uint64_t rxEndToMacUs,
                                          uint64_t macToRouteUs,
                                          uint32_t bleHopCount,
                                          uint32_t pduAttempts,
	                                          uint32_t fragSeq,
	                                          uint8_t fragIdx,
	                                          uint8_t fragTotal,
                                              uint32_t sourceDrainWaitUs,
                                              uint32_t sourceDrainQueuedUs,
                                              uint32_t sourceDrainEmitUs,
	                                          const BleLatencyTag& latencyTag)
{
    auto& info = g_videoFrameLatencyReg[origSeq];
    info.fragAgeSumUs += genToRxUs;
    info.fragRx++;

    if (firstTxToRxUs > 0)
    {
        g_videoTransportFirstTxOwdSumUs += firstTxToRxUs;
        g_videoTransportFirstTxOwdSamples++;
        g_videoTransportFirstTxOwdSamplesUs.push_back(firstTxToRxUs);
    }
    if (lastHopToRxUs > 0)
    {
        g_videoTransportLastHopOwdSumUs += lastHopToRxUs;
        g_videoTransportLastHopOwdSamples++;
        g_videoTransportLastHopOwdSamplesUs.push_back(lastHopToRxUs);
    }
    g_videoTransportSourceQueueSumUs += genToFirstTxUs;
    g_videoTransportSourceQueueSamples++;
    g_videoTransportSourceQueueSamplesUs.push_back(genToFirstTxUs);
    if (genToFirstRelayRxUs > 0)
    {
        g_videoTransportFirstRelayAgeSumUs += genToFirstRelayRxUs;
        g_videoTransportFirstRelayAgeSamples++;
        g_videoTransportFirstRelayAgeSamplesUs.push_back(genToFirstRelayRxUs);
        if (genToFirstRelayRxUs >= genToFirstTxUs)
        {
            uint64_t firstHopOwdUs = genToFirstRelayRxUs - genToFirstTxUs;
            g_videoTransportFirstHopOwdSumUs += firstHopOwdUs;
            g_videoTransportFirstHopOwdSamples++;
            g_videoTransportFirstHopOwdSamplesUs.push_back(firstHopOwdUs);
        }
        if (genToRxUs >= genToFirstRelayRxUs + lastHopToRxUs)
        {
            uint64_t relayPathWaitUs =
                genToRxUs - genToFirstRelayRxUs - lastHopToRxUs;
            g_videoTransportRelayPathWaitSumUs += relayPathWaitUs;
            g_videoTransportRelayPathWaitSamples++;
            g_videoTransportRelayPathWaitSamplesUs.push_back(relayPathWaitUs);
        }
    }
    g_videoBleRouteToNetDeviceSumUs += routeToNetDeviceUs;
    g_videoBleNetDeviceQueueSumUs += netDeviceQueueUs;
    g_videoBleBbToLmSumUs += bbToLmUs;
    g_videoBleLmQueueSumUs += lmQueueUs;
    g_videoBleLmEventWaitSumUs += lmEventWaitUs;
    g_videoBleLmInEventWaitSumUs += lmInEventWaitUs;
    g_videoBleTxPrepSumUs += txPrepUs;
    g_videoBleTxAirSumUs += txAirUs;
    g_videoBleTxToRxStartSumUs += txToRxStartUs;
    g_videoBleRxAirSumUs += rxAirUs;
    g_videoBleRxEndToMacSumUs += rxEndToMacUs;
    g_videoBleMacToRouteSumUs += macToRouteUs;
    g_videoBleHopCountSum += bleHopCount;
    g_videoBlePduAttemptSum += pduAttempts;
    g_videoBleLatencySamples++;
    g_videoBleRouteToNetDeviceSamplesUs.push_back(routeToNetDeviceUs);
    g_videoBleNetDeviceQueueSamplesUs.push_back(netDeviceQueueUs);
    g_videoBleBbToLmSamplesUs.push_back(bbToLmUs);
    g_videoBleLmQueueSamplesUs.push_back(lmQueueUs);
    g_videoBleLmEventWaitSamplesUs.push_back(lmEventWaitUs);
    g_videoBleLmInEventWaitSamplesUs.push_back(lmInEventWaitUs);
    g_videoBleTxPrepSamplesUs.push_back(txPrepUs);
    g_videoBleTxAirSamplesUs.push_back(txAirUs);
    g_videoBleTxToRxStartSamplesUs.push_back(txToRxStartUs);
    g_videoBleRxAirSamplesUs.push_back(rxAirUs);
    g_videoBleRxEndToMacSamplesUs.push_back(rxEndToMacUs);
    g_videoBleMacToRouteSamplesUs.push_back(macToRouteUs);

    if (g_transportTraceCsv && g_transportTraceCsv->is_open())
    {
        auto frameIt = g_videoFrameReg.find(origSeq);
        char frameType = frameIt != g_videoFrameReg.end() ? frameIt->second.type : '?';
        uint32_t frameBytes = frameIt != g_videoFrameReg.end() ? frameIt->second.sizeBytes : 0;
        (*g_transportTraceCsv)
            << g_transportTraceRows++
            << "," << Simulator::Now().GetMicroSeconds()
            << "," << origSeq
            << "," << fragSeq
            << "," << static_cast<uint32_t>(fragIdx)
            << "," << static_cast<uint32_t>(fragTotal)
            << "," << frameType
            << "," << frameBytes
            << "," << UsToMs(genToRxUs)
            << "," << UsToMs(firstTxToRxUs)
            << "," << UsToMs(lastHopToRxUs)
            << "," << UsToMs(genToFirstTxUs)
            << "," << UsToMs(genToFirstRelayRxUs)
            << "," << UsToMs(routeToNetDeviceUs)
            << "," << UsToMs(netDeviceQueueUs)
            << "," << UsToMs(bbToLmUs)
            << "," << UsToMs(lmQueueUs)
            << "," << UsToMs(lmEventWaitUs)
            << "," << UsToMs(lmInEventWaitUs)
            << "," << UsToMs(txPrepUs)
            << "," << UsToMs(txAirUs)
            << "," << UsToMs(txToRxStartUs)
            << "," << UsToMs(rxAirUs)
            << "," << UsToMs(rxEndToMacUs)
            << "," << UsToMs(macToRouteUs)
	            << "," << bleHopCount
	            << "," << pduAttempts
                << "," << UsToMs(sourceDrainWaitUs)
                << "," << sourceDrainQueuedUs
                << "," << sourceDrainEmitUs
	            << "," << latencyTag.GetRecordedHopCount()
	            << "," << FormatHopTimeline(latencyTag);
        uint32_t recordedHops =
            std::min(latencyTag.GetRecordedHopCount(), BleLatencyTag::MAX_HOP_RECORDS);
        for (uint32_t i = 0; i < BleLatencyTag::MAX_HOP_RECORDS; ++i)
        {
            if (i >= recordedHops)
            {
                for (uint32_t j = 0; j < 27; ++j)
                {
                    (*g_transportTraceCsv) << ",";
                }
                continue;
            }
            const auto& hop = latencyTag.GetHopRecord(i);
            (*g_transportTraceCsv)
                << "," << hop.txNode
                << "," << hop.rxNode
                << "," << RoleName(hop.role)
                << "," << RoleName(hop.rxRole)
                << "," << hop.routeHandoffUs
                << "," << hop.netDeviceEnqueueUs
                << "," << hop.bbDequeueUs
                << "," << hop.lmEnqueueUs
                << "," << hop.ceStartUs
                << "," << hop.lmDequeueUs
                << "," << hop.lcTxRequestUs
                << "," << hop.phyTxStartUs
                << "," << hop.phyRxStartUs
                << "," << hop.phyRxEndUs
                << "," << hop.macRxUs
                << "," << UsToMs(hop.routeToNetDeviceUs)
                << "," << UsToMs(hop.netDeviceQueueUs)
                << "," << UsToMs(hop.bbToLmUs)
                << "," << UsToMs(hop.lmQueueUs)
                << "," << UsToMs(hop.lmEventWaitUs)
                << "," << UsToMs(hop.lmInEventWaitUs)
                << "," << UsToMs(hop.txPrepUs)
                << "," << UsToMs(hop.txAirUs)
                << "," << UsToMs(hop.txToRxStartUs)
                << "," << UsToMs(hop.rxAirUs)
                << "," << UsToMs(hop.rxEndToMacUs)
                << "," << UsToMs(hop.macToRouteUs);
        }
        (*g_transportTraceCsv) << "\n";
    }
}

static void AudioTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    uint32_t sz = AUDIO_PKT_SZ;
    if (!g_audioTrace.empty()) {
        sz = g_audioTrace[g_audioTraceCursor];
        g_audioTraceCursor = (g_audioTraceCursor + 1) % g_audioTrace.size();
    }
    Ptr<Packet> pkt = Create<Packet>(sz + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, AUDIO_SEQ_BASE + g_audioSeq++, pkt, nowUs);
    Simulator::Schedule(AUDIO_INTERVAL, &AudioTick);
}

static void ChatTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(CHAT_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, CHAT_SEQ_BASE + g_chatSeq++, pkt, nowUs);
    Simulator::Schedule(CHAT_INTERVAL, &ChatTick);
}

static void PingTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(PING_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, PING_SEQ_BASE + g_pingSeq++, pkt, nowUs);
    Simulator::Schedule(PING_INTERVAL, &PingTick);
}

// IDR burst: send IDR_FRAGMENTS video-sized packets in rapid succession
static void IdrBurst()
{
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    for (uint32_t i = 0; i < IDR_FRAGMENTS; ++i) {
        Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + g_gattOverhead);
        SendSdu(g_srcNode, g_dstNode, VIDEO_SEQ_BASE + g_videoSeq++, pkt, nowUs);
        g_idrSent++;
    }
    // After IDR, switch to steady-state video rate
    if (g_enableVideo)
        Simulator::Schedule(VIDEO_INTERVAL, &VideoTick);
}

// Flow-2 tick (for multi-call tests)
static void Flow2Tick2()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    // Route through SendSdu so flow-2 gets the same (symmetric) fragmentation
    // as flow-1 in frame mode; in legacy mode (g_llFragPayload==0, AOMDV) this
    // dispatches an identical AomdvSend(origSeq) — byte-for-byte unchanged.
    SendSdu(g_flow2Src2, g_flow2Dst2, VIDEO_SEQ_BASE + g_flow2Seq2++, pkt, nowUs);
    Simulator::Schedule(VIDEO_INTERVAL, &Flow2Tick2);
}

// ── Schedule traffic based on enabled streams ─────────────────────────────
static void ScheduleRtcTraffic()
{
    double t = g_dataStartTime;
    if (g_enableFrames && (g_enableVideo || g_enableIdr)) {
        // GOP frame model (first frame at t is an IDR/I-frame → folds in IdrBurst)
        Simulator::Schedule(Seconds(t), &VideoFrameTick);
    } else if (g_enableIdr) {
        // IDR burst first, then steady video
        Simulator::Schedule(Seconds(t), &IdrBurst);
    } else if (g_enableVideo) {
        Simulator::Schedule(Seconds(t), &VideoTick);
    }
    if (g_enableAudio)
        Simulator::Schedule(Seconds(t), &AudioTick);
    if (g_enableChat)
        Simulator::Schedule(Seconds(t), &ChatTick);
    if (g_enablePing)
        Simulator::Schedule(Seconds(t), &PingTick);
}

// ── Apply PHY mode globally ───────────────────────────────────────────────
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

// ── Linear chain topology helper ─────────────────────────────────────────
// Creates N nodes in a line with spacing dist_m, all at CI=ciUnits.
// maxSlots: number of non-overlapping slots. For audio CI (7.5ms) with
// 2M PHY and 2.5ms window, use maxSlots=2 (slot step=3.75ms > 2.5ms).
static void SetupLinearChain(uint32_t nNodes, double dist_m, uint32_t ciUnits,
                              uint32_t maxSlots = 2)
{
    g_nNodes = nNodes;
    g_srcNode = 0;
    g_dstNode = nNodes - 1;
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    for (uint32_t i = 0; i < nNodes; ++i)
        SuiteSetPosition(i, i * dist_m, 0.0);

    SuiteInstallBle(false);

    Simulator::Schedule(MilliSeconds(200), [nNodes, ciUnits, maxSlots]() {
        for (uint32_t i = 0; i + 1 < nNodes; ++i)
            CreateBleLink(i, i + 1, ciUnits, i % maxSlots, maxSlots);
    });
}

// ── 3×3 grid topology helper ──────────────────────────────────────────────
static void SetupGrid3x3(uint32_t ciUnits, uint32_t maxSlots = 4)
{
    g_nNodes = 9;
    g_srcNode = 0;
    g_dstNode = 8;
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t col = 0; col < 3; ++col)
            SuiteSetPosition(row * 3 + col, col * 10.0, row * 10.0);

    SuiteInstallBle(false);

    auto nextSlot = [](uint32_t node) -> uint32_t {
        return static_cast<uint32_t>(g_nodeUsedSlots[node].size());
    };
    Simulator::Schedule(MilliSeconds(200), [ciUnits, maxSlots, nextSlot]() mutable {
        // Horizontal
        CreateBleLink(0,1,ciUnits,nextSlot(0),maxSlots);
        CreateBleLink(1,2,ciUnits,nextSlot(1),maxSlots);
        CreateBleLink(3,4,ciUnits,nextSlot(3),maxSlots);
        CreateBleLink(4,5,ciUnits,nextSlot(4),maxSlots);
        CreateBleLink(6,7,ciUnits,nextSlot(6),maxSlots);
        CreateBleLink(7,8,ciUnits,nextSlot(7),maxSlots);
        // Vertical
        CreateBleLink(0,3,ciUnits,nextSlot(0),maxSlots);
        CreateBleLink(3,6,ciUnits,nextSlot(3),maxSlots);
        CreateBleLink(1,4,ciUnits,nextSlot(1),maxSlots);
        CreateBleLink(4,7,ciUnits,nextSlot(4),maxSlots);
        CreateBleLink(2,5,ciUnits,nextSlot(2),maxSlots);
        CreateBleLink(5,8,ciUnits,nextSlot(5),maxSlots);
    });
}

static void CreateBalancedRandomLinksForSuite()
{
    struct Candidate
    {
        uint32_t i;
        uint32_t j;
        uint32_t degreeSum;
        double dist;
    };

    auto distanceToSource = [](uint32_t node) -> double {
        Ptr<MobilityModel> mn = g_nodes.Get(node)->GetObject<MobilityModel>();
        Ptr<MobilityModel> ms = g_nodes.Get(g_srcNode)->GetObject<MobilityModel>();
        return mn->GetDistanceFrom(ms);
    };

    std::vector<Candidate> candidates;
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        Ptr<MobilityModel> mi = g_nodes.Get(i)->GetObject<MobilityModel>();
        for (uint32_t j = i + 1; j < g_nNodes; ++j)
        {
            Ptr<MobilityModel> mj = g_nodes.Get(j)->GetObject<MobilityModel>();
            double dist = mi->GetDistanceFrom(mj);
            if (dist > g_linkRange)
                continue;

            Ptr<BleBBManager> bbmI = GetBleDevice(i)->GetBBManager();
            Mac16Address addrJ =
                Mac16Address::ConvertFrom(g_bleDevices.Get(j)->GetAddress());
            if (bbmI->LinkExists(addrJ))
                continue;

            candidates.push_back({i, j, CountPeers(i) + CountPeers(j), dist});
        }
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) {
                  if (a.degreeSum != b.degreeSum)
                      return a.degreeSum < b.degreeSum;
                  return a.dist < b.dist;
              });

    const uint32_t maxOffsetSlots =
        (g_maxPeers > 0) ? static_cast<uint32_t>(g_maxPeers + 1) : 2u;

    for (const auto& cand : candidates)
    {
        if (CountPeers(cand.i) >= g_maxPeers || CountPeers(cand.j) >= g_maxPeers)
            continue;

        uint32_t slot = maxOffsetSlots;
        for (uint32_t s = 0; s < maxOffsetSlots; ++s)
        {
            if (g_nodeUsedSlots[cand.i].count(s) == 0 &&
                g_nodeUsedSlots[cand.j].count(s) == 0)
            {
                slot = s;
                break;
            }
        }
        if (slot == maxOffsetSlots)
            continue;

        uint32_t master = cand.i;
        uint32_t slave = cand.j;
        if (g_roleOrientRandomLinks && distanceToSource(cand.j) < distanceToSource(cand.i))
        {
            master = cand.j;
            slave = cand.i;
        }

        CreateBleLink(master, slave, g_nbConnInterval, slot, maxOffsetSlots);
    }
}

// ── RTC-specific simulation scheduler (replaces SuiteScheduleSimulation) ─
// Schedules route discovery and stats but NOT SourceTick.
static void RtcScheduleSimulation()
{
    // Proactive route discovery for AODV / AOMDV / DSR
    if (g_routingMode != RoutingMode::FLOOD) {
        Simulator::Schedule(Seconds(0.7), []() {
            if (g_routingMode == RoutingMode::DSR)
                DsrSendRreq(g_srcNode, g_dstNode);
            else
                AodvSendRreq(g_srcNode, g_dstNode);
        });
    }
    // Stats printers (no SourceTick — RTC suite uses its own tick functions)
    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
    Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
    Simulator::Schedule(Seconds(1.0), &PrintBleStats);
}

static void ConfigureRtcBiribiri(bool enabled, uint32_t ciUnits)
{
    g_tcBiribiri = enabled;
    g_biriBiri = enabled;
    g_fastIso = enabled;
    g_postRouteCiUnits = enabled ? ciUnits : 0;
}

static void CommonSetup(uint32_t simTimeSec = 30)
{
    g_simTime       = static_cast<double>(simTimeSec);
    // TX window must accommodate the largest packet in the stream.
    // For combined audio+video at 2M PHY, the worst case is:
    //   Audio round trip: ~1500 µs (including retransmit overhead)
    //   Video TX: 50+2048 = 2098 µs
    //   Total: ~3600 µs
    // With CI=7.5ms and 2 slots: slot step = 3750 µs.
    // Use 3.6 ms window to leave 150 µs guard gap (> 1 BLE time unit).
    // At 1M PHY: video takes 4088 µs → use 4.5 ms window.
    g_txWindowMs    = (g_phyMode == 2) ? 3.6 : 4.5;
    g_relayMove     = false;
    g_ttl           = 7;  // matches bit-chat MESSAGE_TTL_HOPS
    g_dataStartTime = 3.0;
    g_noLoss        = !g_tcNoise;
    ConfigureRtcBiribiri(g_tcBiribiri, g_tcCi);
    g_clmMax        = g_tcClm;
    g_nbConnInterval = g_tcCi;
    g_cisBgCiMult   = 0.0;
    g_gattOverhead  = 7;  // L2CAP(4) + ATT opcode(1) + ATT handle(2)
    g_linkTimeout   = Seconds(3600);
    // Disable SourceTick by setting g_packetSize=0 and g_sourceInterval very large.
    // The RTC suite uses its own VideoTick/AudioTick/etc. instead.
    g_packetSize    = 0;
    g_sourceInterval = Seconds(1e9); // effectively disabled

    ApplyPhyMode(g_phyMode);
    SuiteSetRouting(2); // AOMDV default; overridden per TC
    RngSeedManager::SetSeed(g_rngSeed);
    RngSeedManager::SetRun(g_rngRun);

    // Register per-packet delivery hook
    // ── GOP video frame model setup (opt-in; default OFF => byte-identical) ──
    if (g_enableFrames) {
        g_llFragPayload = g_frameFragPayload;            // one app frag == one DLE PDU
        g_frameInterval = NanoSeconds(33333333);         // 30 fps
        if (!g_videoTraceFile.empty()) {
            // Trace-driven: replay native frame sizes/types from the file (no synthetic RNG).
            size_t n = LoadVideoTrace(g_videoTraceFile);
            NS_ABORT_MSG_IF(n == 0, "--videoTrace: no valid frames parsed from " + g_videoTraceFile);
            uint64_t totB = 0, maxB = 0; uint32_t ni = 0, np = 0, nb = 0;
            for (const auto& tf : g_videoTrace) {
                totB += tf.sizeBytes; maxB = std::max<uint64_t>(maxB, tf.sizeBytes);
                if (tf.type == 'I') ni++; else if (tf.type == 'B') nb++; else np++;
            }
            double effKbps = totB * 8.0 / 1000.0 / (g_videoTrace.size() / 30.0);
            std::cout << "[ble-suite-rtc] videoTrace=" << g_videoTraceFile
                      << " frames=" << n << " I=" << ni << " P=" << np << " B=" << nb
                      << " maxFrame=" << maxB << "B"
                      << " effective_kbps=" << std::fixed << std::setprecision(1) << effKbps
                      << " (NATIVE sizes; --bitrate ignored)\n";
        } else {
            // Synthetic GOP: derive I/P sizes from --bitrate/--gop/--ipratio/--pcov.
            g_videoTrace.clear();
            double meanFrameB = (g_frameBitrateKbps * 1000.0 / 8.0) / 30.0; // bytes/frame @30fps
            double budgetGop  = meanFrameB * g_gopLen;
            g_pFrameMeanB = budgetGop / (g_ipRatio + g_gopLen - 1.0);
            g_iFrameB     = static_cast<uint32_t>(std::lround(g_ipRatio * g_pFrameMeanB));
            g_pFrameStdB  = g_pFrameCoV * g_pFrameMeanB;
            g_pFrameMinB  = 200.0;
            g_pFrameMaxB  = 4.0 * g_pFrameMeanB;             // bounds fragment count
            g_pFrameRng = CreateObject<NormalRandomVariable>();
            g_pFrameRng->SetAttribute("Mean",     DoubleValue(g_pFrameMeanB));
            g_pFrameRng->SetAttribute("Variance", DoubleValue(g_pFrameStdB * g_pFrameStdB));
            g_pFrameRng->SetStream(424242);                  // dedicated => reproducible, no stream shift
        }
        // Audio trace (independent of video source): replay real Opus frame sizes.
        if (!g_audioTraceFile.empty()) {
            size_t n = LoadAudioTrace(g_audioTraceFile);
            NS_ABORT_MSG_IF(n == 0, "--audioTrace: no valid frames parsed from " + g_audioTraceFile);
            uint64_t totB = 0, maxB = 0, minB = UINT64_MAX;
            for (uint32_t s : g_audioTrace) { totB += s; maxB = std::max<uint64_t>(maxB, s); minB = std::min<uint64_t>(minB, s); }
            double effKbps = totB * 8.0 / 1000.0 / (g_audioTrace.size() * 0.020); // 20 ms frames
            std::cout << "[ble-suite-rtc] audioTrace=" << g_audioTraceFile
                      << " frames=" << n << " size=" << minB << ".." << maxB << "B"
                      << " effective_kbps=" << std::fixed << std::setprecision(1) << effKbps
                      << " (NATIVE sizes)\n";
        } else {
            g_audioTrace.clear();
        }
    } else {
        g_llFragPayload = 0;                             // legacy: no fragmentation
    }

    if (!g_transportTraceCsvFile.empty()) {
        g_transportTraceCsv = std::make_unique<std::ofstream>(g_transportTraceCsvFile);
        NS_ABORT_MSG_IF(!g_transportTraceCsv->is_open(),
                        "--transportTraceCsv: cannot open output file: " +
                            g_transportTraceCsvFile);
        (*g_transportTraceCsv)
            << "row,rx_time_us,orig_seq,frag_seq,frag_idx,frag_total,frame_type,"
            << "frame_bytes,transport_owd_ms,first_tx_owd_ms,"
            << "last_hop_owd_ms,source_queue_wait_ms,first_relay_age_ms,"
            << "route_to_netdev_ms,netdev_queue_ms,bb_to_lm_ms,lm_queue_ms,"
            << "lm_event_wait_ms,lm_in_event_wait_ms,tx_prep_ms,tx_air_ms,"
            << "tx_to_rx_start_ms,rx_air_ms,rx_to_mac_ms,mac_to_route_ms,"
            << "ble_hops,pdu_attempts,source_drain_wait_ms,"
            << "source_drain_queued_us,source_drain_emit_us,"
            << "recorded_hops,hop_timeline";
        for (uint32_t i = 0; i < BleLatencyTag::MAX_HOP_RECORDS; ++i)
        {
            (*g_transportTraceCsv)
                << ",hop" << i << "_tx_node"
                << ",hop" << i << "_rx_node"
                << ",hop" << i << "_role"
                << ",hop" << i << "_rx_role"
                << ",hop" << i << "_route_handoff_us"
                << ",hop" << i << "_netdev_enqueue_us"
                << ",hop" << i << "_bb_dequeue_us"
                << ",hop" << i << "_lm_enqueue_us"
                << ",hop" << i << "_ce_start_us"
                << ",hop" << i << "_lm_dequeue_us"
                << ",hop" << i << "_lc_tx_request_us"
                << ",hop" << i << "_phy_tx_start_us"
                << ",hop" << i << "_phy_rx_start_us"
                << ",hop" << i << "_phy_rx_end_us"
                << ",hop" << i << "_mac_rx_us"
                << ",hop" << i << "_route_to_netdev_ms"
                << ",hop" << i << "_netdev_queue_ms"
                << ",hop" << i << "_bb_to_lm_ms"
                << ",hop" << i << "_lm_queue_ms"
                << ",hop" << i << "_lm_event_wait_ms"
                << ",hop" << i << "_lm_in_event_wait_ms"
                << ",hop" << i << "_tx_prep_ms"
                << ",hop" << i << "_tx_air_ms"
                << ",hop" << i << "_tx_to_rx_start_ms"
                << ",hop" << i << "_rx_air_ms"
                << ",hop" << i << "_rx_to_mac_ms"
                << ",hop" << i << "_mac_to_route_ms";
        }
        (*g_transportTraceCsv) << "\n";
    } else {
        g_transportTraceCsv.reset();
    }

    g_perPktDeliveryHook = RtcDeliveryHook;
	    g_perFragmentDeliveryHook = [](uint32_t, uint32_t, uint64_t owdUs, uint32_t origSeq) {
	        if ((origSeq & 0xF0000000u) == VIDEO_SEQ_BASE)
	            VideoTransportFragmentDelivered(origSeq, owdUs);
	    };
    g_perFragmentLatencyHook = [](uint32_t,
                                  uint32_t,
                                  uint64_t genToRxUs,
                                  uint64_t firstTxToRxUs,
                                  uint64_t lastHopToRxUs,
                                  uint64_t genToFirstTxUs,
                                  uint64_t genToFirstRelayRxUs,
                                  uint64_t routeToNetDeviceUs,
                                  uint64_t netDeviceQueueUs,
                                  uint64_t bbToLmUs,
                                  uint64_t lmQueueUs,
                                  uint64_t lmEventWaitUs,
                                  uint64_t lmInEventWaitUs,
                                  uint64_t txPrepUs,
                                  uint64_t txAirUs,
                                  uint64_t txToRxStartUs,
                                  uint64_t rxAirUs,
                                  uint64_t rxEndToMacUs,
	                                  uint64_t macToRouteUs,
	                                  uint32_t bleHopCount,
	                                  uint32_t pduAttempts,
	                                      uint32_t fragSeq,
	                                      uint8_t fragIdx,
	                                      uint8_t fragTotal,
		                                  uint32_t origSeq,
                                          uint32_t sourceDrainWaitUs,
                                          uint32_t sourceDrainQueuedUs,
                                          uint32_t sourceDrainEmitUs,
	                                      const BleLatencyTag& latencyTag) {
	        if ((origSeq & 0xF0000000u) == VIDEO_SEQ_BASE)
	            VideoTransportFragmentLatency(origSeq, genToRxUs, firstTxToRxUs,
	                                          lastHopToRxUs, genToFirstTxUs,
	                                          genToFirstRelayRxUs,
                                          routeToNetDeviceUs,
                                          netDeviceQueueUs,
                                          bbToLmUs,
                                          lmQueueUs,
                                          lmEventWaitUs,
                                          lmInEventWaitUs,
                                          txPrepUs,
                                          txAirUs,
                                          txToRxStartUs,
	                                          rxAirUs,
	                                          rxEndToMacUs,
	                                          macToRouteUs,
	                                          bleHopCount,
	                                              pduAttempts,
	                                              fragSeq,
	                                              fragIdx,
	                                              fragTotal,
                                                  sourceDrainWaitUs,
                                                  sourceDrainQueuedUs,
                                                  sourceDrainEmitUs,
	                                              latencyTag);
	    };
	    ResetRtcCounters();
	}

// ── Results printer ───────────────────────────────────────────────────────
static void PrintRtcResults(const std::string& label)
{
    double dataDurS = std::max(0.01, g_simTime - g_dataStartTime);
    const char* phyName = (g_phyMode == 2) ? "2M" :
                          (g_phyMode == 8) ? "CodedS8" : "1M";

    std::cout << "\n=== RTC RESULTS: " << label << " ===\n";
    std::cout << "  PHY=" << phyName
              << "  CI=" << (g_tcCi * 1.25) << "ms"
              << "  noise=" << g_tcNoise
              << "  biribiri=" << g_tcBiribiri
              << "  clm=" << g_tcClm << "\n";

    if (g_enableFrames && (g_enableVideo || g_enableIdr)) {
        double fPdr = g_videoFramesTx ? 100.0 * g_videoFramesRx / g_videoFramesTx : 0.0;
        double fOwd = g_videoFramesRx ? (double)g_videoFrameOwdSumUs / g_videoFramesRx / 1000.0 : 0.0;
        double fJit = 0.0;
        if (g_videoFramesRx > 1) {
            double mean = (double)g_videoFrameOwdSumUs / g_videoFramesRx;
            double var  = (double)g_videoFrameOwdSumSqUs / g_videoFramesRx - mean * mean;
            fJit = (var > 0) ? std::sqrt(var) / 1000.0 : 0.0;
        }
        double goodB = (double)g_videoFrameBytesRx - (double)g_videoFramesRx * g_gattOverhead;
        double fBr   = goodB * 8.0 / 1000.0 / dataDurS;
        double rxDurS = (g_videoFrameLastRxUs > g_videoFrameFirstRxUs)
                            ? (double)(g_videoFrameLastRxUs - g_videoFrameFirstRxUs) / 1e6
                            : 0.0;
        double fBrRxInterval = rxDurS > 0.0 ? goodB * 8.0 / 1000.0 / rxDurS : 0.0;
        double tPdr = g_videoTransportFragsTx
                          ? 100.0 * (double)g_videoTransportFragsRx / (double)g_videoTransportFragsTx
                          : 0.0;
	        double tOwd = g_videoTransportFragsRx
	                          ? (double)g_videoTransportOwdSumUs / g_videoTransportFragsRx / 1000.0
	                          : 0.0;
        double txOwd = g_videoTransportFirstTxOwdSamples
                           ? (double)g_videoTransportFirstTxOwdSumUs /
                                 g_videoTransportFirstTxOwdSamples / 1000.0
                           : 0.0;
        double lastHopOwd = g_videoTransportLastHopOwdSamples
                                ? (double)g_videoTransportLastHopOwdSumUs /
                                      g_videoTransportLastHopOwdSamples / 1000.0
                                : 0.0;
        double srcQueue = g_videoTransportSourceQueueSamples
                              ? (double)g_videoTransportSourceQueueSumUs /
                                    g_videoTransportSourceQueueSamples / 1000.0
                              : 0.0;
        double firstRelayAge = g_videoTransportFirstRelayAgeSamples
                                   ? (double)g_videoTransportFirstRelayAgeSumUs /
                                         g_videoTransportFirstRelayAgeSamples / 1000.0
                                   : 0.0;
        double firstHopOwd = g_videoTransportFirstHopOwdSamples
                                 ? (double)g_videoTransportFirstHopOwdSumUs /
                                       g_videoTransportFirstHopOwdSamples / 1000.0
                                 : 0.0;
        double relayPathWait = g_videoTransportRelayPathWaitSamples
                                   ? (double)g_videoTransportRelayPathWaitSumUs /
                                         g_videoTransportRelayPathWaitSamples / 1000.0
                                   : 0.0;
        double reassemblyWait = g_videoFrameReassemblyWaitSamples
                                    ? (double)g_videoFrameReassemblyWaitSumUs /
                                          g_videoFrameReassemblyWaitSamples / 1000.0
                                    : 0.0;
        auto bleAvgMs = [](uint64_t sumUs) {
            return g_videoBleLatencySamples
                       ? (double)sumUs / g_videoBleLatencySamples / 1000.0
                       : 0.0;
        };
        double bleRouteToNetdev = bleAvgMs(g_videoBleRouteToNetDeviceSumUs);
        double bleNetdevQueue = bleAvgMs(g_videoBleNetDeviceQueueSumUs);
        double bleBbToLm = bleAvgMs(g_videoBleBbToLmSumUs);
        double bleLmQueue = bleAvgMs(g_videoBleLmQueueSumUs);
        double bleLmEventWait = bleAvgMs(g_videoBleLmEventWaitSumUs);
        double bleLmInEventWait = bleAvgMs(g_videoBleLmInEventWaitSumUs);
        double bleTxPrep = bleAvgMs(g_videoBleTxPrepSumUs);
        double bleTxAir = bleAvgMs(g_videoBleTxAirSumUs);
        double bleTxToRxStart = bleAvgMs(g_videoBleTxToRxStartSumUs);
        double bleRxAir = bleAvgMs(g_videoBleRxAirSumUs);
        double bleRxEndToMac = bleAvgMs(g_videoBleRxEndToMacSumUs);
        double bleMacToRoute = bleAvgMs(g_videoBleMacToRouteSumUs);
        double bleHopsPerFrag = g_videoBleLatencySamples
                                    ? (double)g_videoBleHopCountSum / g_videoBleLatencySamples
                                    : 0.0;
        double blePduAttemptsPerFrag = g_videoBleLatencySamples
                                           ? (double)g_videoBlePduAttemptSum / g_videoBleLatencySamples
                                           : 0.0;
	        double tJit = 0.0;
        if (g_videoTransportFragsRx > 1) {
            double mean = (double)g_videoTransportOwdSumUs / g_videoTransportFragsRx;
            double var  = (double)g_videoTransportOwdSumSqUs / g_videoTransportFragsRx - mean * mean;
            tJit = (var > 0) ? std::sqrt(var) / 1000.0 : 0.0;
        }
        double miss  = g_videoFramesTx ? 100.0 * (g_videoFramesTx - g_videoFramesOnTime) / g_videoFramesTx : 0.0;
        double iPdr  = g_videoIFramesTx ? 100.0 * g_videoIFramesRx / g_videoIFramesTx : 0.0;
        double pPdr  = g_videoPFramesTx ? 100.0 * g_videoPFramesRx / g_videoPFramesTx : 0.0;
        double bPdr  = g_videoBFramesTx ? 100.0 * g_videoBFramesRx / g_videoBFramesTx : 0.0;
        const char* srcTag = g_videoTrace.empty() ? "synthetic" : "trace";
        std::cout << std::fixed << std::setprecision(1)
                  << "  VIDEO[" << srcTag << "]  frames_tx=" << g_videoFramesTx << " rx=" << g_videoFramesRx
	                  << " frame_delivery=" << fPdr << "%"
	                  << " frame_OWD=" << fOwd << "ms frame_jitter=" << fJit << "ms"
	                  << " transport_frags=" << g_videoTransportFragsRx << "/" << g_videoTransportFragsTx
		                  << " transport_PDR=" << tPdr << "%"
		                  << " transport_OWD=" << tOwd << "ms transport_jitter=" << tJit << "ms"
                          << " frag_firstTx_OWD=" << txOwd << "ms"
                          << " frag_lastHop_OWD=" << lastHopOwd << "ms"
                          << " src_queue=" << srcQueue << "ms"
                          << " firstRelay_age=" << firstRelayAge << "ms"
                          << " firstHop_OWD=" << firstHopOwd << "ms"
                          << " relay_path_wait=" << relayPathWait << "ms"
                          << " reassembly_wait=" << reassemblyWait << "ms"
                          << std::setprecision(3)
                          << " route_to_netdev=" << bleRouteToNetdev << "ms"
                          << " netdev_queue=" << bleNetdevQueue << "ms"
                          << " bb_to_lm=" << bleBbToLm << "ms"
                          << " lm_queue=" << bleLmQueue << "ms"
                          << " lm_event_wait=" << bleLmEventWait << "ms"
                          << " lm_in_event_wait=" << bleLmInEventWait << "ms"
                          << " tx_prep=" << bleTxPrep << "ms"
                          << " tx_air=" << bleTxAir << "ms"
                          << " tx_to_rx_start=" << bleTxToRxStart << "ms"
                          << " rx_air=" << bleRxAir << "ms"
                          << " rx_to_mac=" << bleRxEndToMac << "ms"
                          << " mac_to_route=" << bleMacToRoute << "ms"
                          << " ble_hops_per_frag=" << bleHopsPerFrag
                          << " pdu_attempts_per_frag=" << blePduAttemptsPerFrag
                          << std::setprecision(1)
		                  << " goodput=" << fBr << "kbps"
	                  << " rx_interval_bitrate=" << fBrRxInterval << "kbps"
	                  << " deadline_miss=" << miss << "% (deadline=" << g_frameDeadlineMs << "ms)\n"
                  << "         I: tx=" << g_videoIFramesTx << " rx=" << g_videoIFramesRx
                  << " PDR=" << iPdr << "%   P: tx=" << g_videoPFramesTx
                  << " rx=" << g_videoPFramesRx << " PDR=" << pPdr << "%"
                  << "   B: tx=" << g_videoBFramesTx << " rx=" << g_videoBFramesRx
                  << " PDR=" << bPdr << "%\n";
    } else if (g_enableVideo || g_enableIdr) {
        uint64_t videoTx = g_videoSeq;
        double videoPdr = videoTx > 0 ? 100.0 * g_videoRx / videoTx : 0.0;
        double videoOwd = g_videoRx > 0 ? g_videoOwdSumUs / g_videoRx / 1000.0 : 0.0;
        double videoBr  = g_videoRx * VIDEO_PKT_SZ * 8.0 / 1000.0 / dataDurS;
        std::cout << "  VIDEO  tx=" << videoTx << " rx=" << g_videoRx
                  << " PDR=" << std::fixed << std::setprecision(1) << videoPdr << "%"
                  << " OWD=" << videoOwd << "ms"
                  << " bitrate=" << videoBr << "kbps\n";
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
        // Goodput: trace mode uses real reassembled bytes (minus gatt overhead);
        // legacy/fixed mode uses the constant AUDIO_PKT_SZ.
        double audioBr;
        if (!g_audioTrace.empty())
            audioBr = ((double)g_audioBytesRx - (double)g_audioRx * g_gattOverhead) * 8.0 / 1000.0 / dataDurS;
        else
            audioBr = g_audioRx * AUDIO_PKT_SZ * 8.0 / 1000.0 / dataDurS;
        const char* aSrc = g_audioTrace.empty() ? "" : "[trace]";
        std::cout << "  AUDIO" << aSrc << "  tx=" << audioTx << " rx=" << g_audioRx
                  << " PDR=" << std::setprecision(1) << audioPdr << "%"
                  << " OWD=" << audioOwd << "ms"
                  << " jitter=" << audioJitter << "ms"
                  << " bitrate=" << audioBr << "kbps\n";
    }
    if (g_enableChat) {
        uint64_t chatTx = g_chatSeq;
        double chatPdr = chatTx > 0 ? 100.0 * g_chatRx / chatTx : 0.0;
        std::cout << "  CHAT   tx=" << chatTx << " rx=" << g_chatRx
                  << " PDR=" << std::setprecision(1) << chatPdr << "%\n";
    }
    if (g_enablePing) {
        uint64_t pingTx = g_pingSeq;
        double pingPdr = pingTx > 0 ? 100.0 * g_pingRx / pingTx : 0.0;
        // RTT ≈ 2 × OWD (symmetric path assumption)
        double pingRtt = g_pingRx > 0 ? 2.0 * g_pingOwdSumUs / g_pingRx / 1000.0 : 0.0;
        std::cout << "  PING   tx=" << pingTx << " rx=" << g_pingRx
                  << " PDR=" << std::setprecision(1) << pingPdr << "%"
                  << " RTT≈" << pingRtt << "ms\n";
    }
    if (g_enableFlow2) {
        uint64_t f2Tx = g_flow2Seq2;
        double f2Pdr = f2Tx > 0 ? 100.0 * g_flow2Rx2 / f2Tx : 0.0;
        double f2Owd = g_flow2Rx2 > 0 ? g_flow2OwdSumUs2 / g_flow2Rx2 / 1000.0 : 0.0;
        std::cout << "  FLOW2  tx=" << f2Tx << " rx=" << g_flow2Rx2
                  << " PDR=" << std::setprecision(1) << f2Pdr << "%"
                  << " OWD=" << f2Owd << "ms\n";
    }

    // Machine-parseable RESULT line
    std::cout << "RTC_RESULT"
              << " tc=" << g_tcNum
              << " run=" << g_tcRun
              << " label=" << label
              << " phy=" << phyName
              << " ci_ms=" << (g_tcCi * 1.25)
              << " video_pdr=" << std::setprecision(1)
              << (g_videoSeq > 0 ? 100.0*g_videoRx/g_videoSeq : 0.0)
              << " audio_pdr="
              << (g_audioSeq > 0 ? 100.0*g_audioRx/g_audioSeq : 0.0)
              << " audio_owd_ms="
              << (g_audioRx > 0 ? g_audioOwdSumUs/g_audioRx/1000.0 : 0.0)
              << " ping_rtt_ms="
              << (g_pingRx > 0 ? 2.0*g_pingOwdSumUs/g_pingRx/1000.0 : 0.0)
              << " idr_pdr="
              << (g_idrSent > 0 ? 100.0*g_idrRx/g_idrSent : 0.0);
	    if (g_enableFrames) {
	        double videoGoodB = (double)g_videoFrameBytesRx - (double)g_videoFramesRx*g_gattOverhead;
	        double videoRxDurS = (g_videoFrameLastRxUs > g_videoFrameFirstRxUs)
	                                 ? (double)(g_videoFrameLastRxUs - g_videoFrameFirstRxUs) / 1e6
	                                 : 0.0;
	            auto bleAvgMs = [](uint64_t sumUs) {
	                return g_videoBleLatencySamples
	                           ? (double)sumUs / g_videoBleLatencySamples / 1000.0
	                           : 0.0;
	            };
            auto emitPct = [](std::ostream& os,
                              const char* base,
                              const std::vector<uint64_t>& samples) {
                os << " " << base << "_p50_ms=" << RtcPercentileMs(samples, 0.50)
                   << " " << base << "_p99_ms=" << RtcPercentileMs(samples, 0.99);
            };
		        std::cout << " frames=1"
		                  << " video_trace=" << (g_videoTrace.empty() ? "synthetic" : "1")
		                  << " video_frame_delivery_pct=" << (g_videoFramesTx > 0 ? 100.0*g_videoFramesRx/g_videoFramesTx : 0.0)
		                  << " video_frame_pdr=" << (g_videoFramesTx > 0 ? 100.0*g_videoFramesRx/g_videoFramesTx : 0.0)
			                  << " video_frame_owd_ms=" << (g_videoFramesRx > 0 ? (double)g_videoFrameOwdSumUs/g_videoFramesRx/1000.0 : 0.0)
		                  << " video_transport_pdr=" << (g_videoTransportFragsTx > 0 ? 100.0*g_videoTransportFragsRx/g_videoTransportFragsTx : 0.0)
		                  << " video_transport_owd_ms=" << (g_videoTransportFragsRx > 0 ? (double)g_videoTransportOwdSumUs/g_videoTransportFragsRx/1000.0 : 0.0)
                          << " video_frag_first_tx_owd_ms=" << (g_videoTransportFirstTxOwdSamples > 0 ? (double)g_videoTransportFirstTxOwdSumUs/g_videoTransportFirstTxOwdSamples/1000.0 : 0.0)
                          << " video_frag_last_hop_owd_ms=" << (g_videoTransportLastHopOwdSamples > 0 ? (double)g_videoTransportLastHopOwdSumUs/g_videoTransportLastHopOwdSamples/1000.0 : 0.0)
                          << " video_source_queue_wait_ms=" << (g_videoTransportSourceQueueSamples > 0 ? (double)g_videoTransportSourceQueueSumUs/g_videoTransportSourceQueueSamples/1000.0 : 0.0)
                          << " video_first_relay_age_ms=" << (g_videoTransportFirstRelayAgeSamples > 0 ? (double)g_videoTransportFirstRelayAgeSumUs/g_videoTransportFirstRelayAgeSamples/1000.0 : 0.0)
                          << " video_first_hop_owd_ms=" << (g_videoTransportFirstHopOwdSamples > 0 ? (double)g_videoTransportFirstHopOwdSumUs/g_videoTransportFirstHopOwdSamples/1000.0 : 0.0)
                          << " video_relay_path_wait_ms=" << (g_videoTransportRelayPathWaitSamples > 0 ? (double)g_videoTransportRelayPathWaitSumUs/g_videoTransportRelayPathWaitSamples/1000.0 : 0.0)
                          << " video_frame_reassembly_wait_ms=" << (g_videoFrameReassemblyWaitSamples > 0 ? (double)g_videoFrameReassemblyWaitSumUs/g_videoFrameReassemblyWaitSamples/1000.0 : 0.0)
                          << std::setprecision(3)
                          << " video_route_to_netdev_ms=" << bleAvgMs(g_videoBleRouteToNetDeviceSumUs)
                          << " video_netdev_queue_ms=" << bleAvgMs(g_videoBleNetDeviceQueueSumUs)
                          << " video_bb_to_lm_ms=" << bleAvgMs(g_videoBleBbToLmSumUs)
                          << " video_lm_queue_ms=" << bleAvgMs(g_videoBleLmQueueSumUs)
                          << " video_lm_event_wait_ms=" << bleAvgMs(g_videoBleLmEventWaitSumUs)
                          << " video_lm_in_event_wait_ms=" << bleAvgMs(g_videoBleLmInEventWaitSumUs)
                          << " video_tx_prep_ms=" << bleAvgMs(g_videoBleTxPrepSumUs)
                          << " video_tx_air_ms=" << bleAvgMs(g_videoBleTxAirSumUs)
                          << " video_tx_to_rx_start_ms=" << bleAvgMs(g_videoBleTxToRxStartSumUs)
                          << " video_rx_air_ms=" << bleAvgMs(g_videoBleRxAirSumUs)
                          << " video_rx_to_mac_ms=" << bleAvgMs(g_videoBleRxEndToMacSumUs)
                          << " video_mac_to_route_ms=" << bleAvgMs(g_videoBleMacToRouteSumUs)
	                          << " video_ble_hops_per_frag=" << (g_videoBleLatencySamples > 0 ? (double)g_videoBleHopCountSum/g_videoBleLatencySamples : 0.0)
	                          << " video_pdu_attempts_per_frag=" << (g_videoBleLatencySamples > 0 ? (double)g_videoBlePduAttemptSum/g_videoBleLatencySamples : 0.0)
	                          << " cig_hops=" << g_lastCigHops
                          << " cig_iso_us=" << g_lastCigIsoUs
                          << " cig_sub_offset_us=" << g_lastCigSubOffsetUs
                          << " cig_hop_spacing_us=" << g_lastCigHopSpacingUs
                          << " cig_window_us=" << g_lastCigWindowUs
                          << " cig_path_span_us=" << g_lastCigPathSpanUs
                          << " cig_schedule_end_us=" << g_lastCigScheduleEndUs
                          << " cig_pipeline_fits_iso=" << (g_lastCigPipelineFitsIso ? 1 : 0)
                          << " cig_adjacent_pair_span_us=" << g_lastCigAdjacentPairSpanUs
                          << " cig_adjacent_pair_guard_us=" << g_lastCigAdjacentPairGuardUs
                          << " cig_adjacent_pair_fits_iso=" << (g_lastCigAdjacentPairFitsIso ? 1 : 0)
                          << " highway_role_switch_hops=" << g_lastRoleSwitchHighwayHops
                          << " highway_role_switch_skips=" << g_lastRoleSwitchHighwaySkips
                          << std::setprecision(1)
		                  << " video_transport_frags_tx=" << g_videoTransportFragsTx
	                  << " video_transport_frags_rx=" << g_videoTransportFragsRx
	                  << " video_deadline_miss_pct=" << (g_videoFramesTx > 0 ? 100.0*(g_videoFramesTx-g_videoFramesOnTime)/g_videoFramesTx : 0.0)
	                  << " video_goodput_kbps=" << (videoGoodB * 8.0 / 1000.0 / dataDurS)
	                  << " video_rx_interval_kbps=" << (videoRxDurS > 0.0 ? videoGoodB * 8.0 / 1000.0 / videoRxDurS : 0.0)
		                  << " video_iframe_pdr=" << (g_videoIFramesTx > 0 ? 100.0*g_videoIFramesRx/g_videoIFramesTx : 0.0)
		                  << " video_pframe_pdr=" << (g_videoPFramesTx > 0 ? 100.0*g_videoPFramesRx/g_videoPFramesTx : 0.0)
		                  << " video_bframe_pdr=" << (g_videoBFramesTx > 0 ? 100.0*g_videoBFramesRx/g_videoBFramesTx : 0.0);
            std::cout << std::setprecision(3);
            emitPct(std::cout, "video_frame_owd", g_videoFrameOwdSamplesUs);
            emitPct(std::cout, "video_transport_owd", g_videoTransportOwdSamplesUs);
            emitPct(std::cout, "video_frag_first_tx_owd", g_videoTransportFirstTxOwdSamplesUs);
            emitPct(std::cout, "video_frag_last_hop_owd", g_videoTransportLastHopOwdSamplesUs);
            emitPct(std::cout, "video_source_queue_wait", g_videoTransportSourceQueueSamplesUs);
            emitPct(std::cout, "video_first_relay_age", g_videoTransportFirstRelayAgeSamplesUs);
            emitPct(std::cout, "video_first_hop_owd", g_videoTransportFirstHopOwdSamplesUs);
            emitPct(std::cout, "video_relay_path_wait", g_videoTransportRelayPathWaitSamplesUs);
            emitPct(std::cout, "video_frame_reassembly_wait", g_videoFrameReassemblyWaitSamplesUs);
            emitPct(std::cout, "video_route_to_netdev", g_videoBleRouteToNetDeviceSamplesUs);
            emitPct(std::cout, "video_netdev_queue", g_videoBleNetDeviceQueueSamplesUs);
            emitPct(std::cout, "video_bb_to_lm", g_videoBleBbToLmSamplesUs);
            emitPct(std::cout, "video_lm_queue", g_videoBleLmQueueSamplesUs);
            emitPct(std::cout, "video_lm_event_wait", g_videoBleLmEventWaitSamplesUs);
            emitPct(std::cout, "video_lm_in_event_wait", g_videoBleLmInEventWaitSamplesUs);
            emitPct(std::cout, "video_tx_prep", g_videoBleTxPrepSamplesUs);
            emitPct(std::cout, "video_tx_air", g_videoBleTxAirSamplesUs);
            emitPct(std::cout, "video_tx_to_rx_start", g_videoBleTxToRxStartSamplesUs);
            emitPct(std::cout, "video_rx_air", g_videoBleRxAirSamplesUs);
            emitPct(std::cout, "video_rx_to_mac", g_videoBleRxEndToMacSamplesUs);
            emitPct(std::cout, "video_mac_to_route", g_videoBleMacToRouteSamplesUs);
		    }
    std::cout << "\n";
    std::cout << "===================\n";
}

// ============================================================
//  GROUP A — Ping / Latency Baseline
// ============================================================

// TC1: Single-hop ping RTT
static void SetupTC1()
{
    CommonSetup(20);
    g_enablePing = true;
    g_nodes.Create(2);
    SetupLinearChain(2, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC2: Multi-hop ping RTT sweep — run once per hop count via --hops=N
static uint32_t g_tcHops = 3;
static void SetupTC2()
{
    CommonSetup(20);
    g_enablePing = true;
    uint32_t nNodes = g_tcHops + 1;
    g_nodes.Create(nNodes);
    SetupLinearChain(nNodes, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC3: Ping under video load
static void SetupTC3()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enablePing  = true;
    g_nodes.Create(3);
    SetupLinearChain(3, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  GROUP B — Routing Protocol Comparison
// ============================================================

// TC4: Routing comparison, 3-hop chain, video only
static void SetupTC4(uint32_t routingMode)
{
    CommonSetup(30);
    g_enableVideo = true;
    g_tcCi = 40; // 50 ms standard mesh
    g_nbConnInterval = g_tcCi;
    g_nodes.Create(4);
    SetupLinearChain(4, g_tcDistance, g_tcCi, 2);
    SuiteSetRouting(routingMode);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC5: Routing comparison, 3×3 grid, video only
static void SetupTC5(uint32_t routingMode)
{
    CommonSetup(30);
    g_enableVideo = true;
    g_tcCi = 40;
    g_nbConnInterval = g_tcCi;
    g_nodes.Create(9);
    SetupGrid3x3(g_tcCi, 4);
    SuiteSetRouting(routingMode);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC6: Routing comparison, 3-hop chain, audio + video
static void SetupTC6(uint32_t routingMode)
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enableAudio = true;
    g_tcCi = 6; // 7.5 ms audio-class
    g_nbConnInterval = g_tcCi;
    g_nodes.Create(4);
    SetupLinearChain(4, g_tcDistance, g_tcCi, 2);
    SuiteSetRouting(routingMode);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC7: Routing comparison, 50-node random topology, video only
static void SetupTC7(uint32_t routingMode)
{
    CommonSetup(60);
    g_enableVideo    = true;
    g_tcCi           = 40;
    g_nbConnInterval = g_tcCi;
    g_nNodes         = 50;
    g_srcNode        = 0;
    g_dstNode        = 49;
    g_maxPeers       = 6;
    g_linkRange      = 25.0;
    g_dataStartTime  = 15.0;
    g_ttl            = 10;
    g_nodes.Create(g_nNodes);
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    Ptr<UniformRandomVariable> rng = CreateObject<UniformRandomVariable>();
    rng->SetAttribute("Min", DoubleValue(0.0));
    rng->SetAttribute("Max", DoubleValue(100.0));
    for (uint32_t i = 0; i < g_nNodes; ++i)
        SuiteSetPosition(i, rng->GetValue(), rng->GetValue());

    SuiteInstallBle(false);
    SuiteSetRouting(routingMode);

    Simulator::Schedule(MilliSeconds(200), &CreateBalancedRandomLinksForSuite);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  GROUP C — Video RTC Baseline
// ============================================================

// TC8: Single-hop video baseline
static void SetupTC8()
{
    CommonSetup(20);
    g_enableVideo = true;
    g_nodes.Create(2);
    SetupLinearChain(2, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC9: Single-hop audio + video
static void SetupTC9()
{
    CommonSetup(20);
    g_enableVideo = true;
    g_enableAudio = true;
    g_nodes.Create(2);
    SetupLinearChain(2, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC10: 2-hop video relay (Run A=7.5ms, Run B=50ms)
static void SetupTC10()
{
    CommonSetup(30);
    g_enableVideo = true;
    uint32_t ci = (g_tcRun == "B") ? 40u : 6u;
    g_tcCi = ci; g_nbConnInterval = ci;
    g_nodes.Create(3);
    SetupLinearChain(3, g_tcDistance, ci, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC11: 3-hop audio + video with Biribiri
static void SetupTC11()
{
    CommonSetup(30);
    g_enableVideo    = true;
    g_enableAudio    = true;
    g_tcCi           = 6;
    g_nbConnInterval = 6;
    ConfigureRtcBiribiri(true, g_tcCi);
    g_nodes.Create(4);
    SetupLinearChain(4, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC12: IDR spike handling
static void SetupTC12()
{
    CommonSetup(30);
    g_enableIdr  = true;  // IDR burst first, then steady video
    g_enableVideo = false; // VideoTick started by IdrBurst after burst
    g_tcCi = 6; g_nbConnInterval = 6;
    g_nodes.Create(3);
    SetupLinearChain(3, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  GROUP D — Multi-Call / Multi-Traffic
// ============================================================

// TC13: 2 simultaneous video calls (CLM routing)
static void SetupTC13()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enableFlow2 = true;
    g_tcCi = 40; g_nbConnInterval = 40;
    g_nodes.Create(9);
    SetupGrid3x3(g_tcCi, 4);
    SuiteSetRouting(2); // AOMDV

    g_flow2Src2 = 6; g_flow2Dst2 = 2;
    // Flow 2 starts 5 s after data start
    Simulator::Schedule(Seconds(g_dataStartTime + 5.0), &Flow2Tick2);
    // Route discovery for both flows
    Simulator::Schedule(Seconds(0.7), []() {
        AodvSendRreq(g_srcNode, g_dstNode);
        AodvSendRreq(g_flow2Src2, g_flow2Dst2);
    });
    Simulator::Schedule(Seconds(g_dataStartTime), &VideoTick);
    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
    Simulator::Schedule(Seconds(1.0), &PrintBleStats);
}

// TC14: Audio + video call with background chat traffic
static void SetupTC14()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enableAudio = true;
    g_enableChat  = true;
    g_tcCi = 6; g_nbConnInterval = 6;
    // 5-node topology: N0→N1→N2 (RTC) + N3, N4 as chat peers of N1
    g_nNodes = 5; g_srcNode = 0; g_dstNode = 2;
    SuiteAllocVectors();
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    SuiteSetPosition(0,  0.0, 0.0);
    SuiteSetPosition(1, 10.0, 0.0);
    SuiteSetPosition(2, 20.0, 0.0);
    SuiteSetPosition(3, 10.0, 8.0);  // chat peer
    SuiteSetPosition(4, 10.0,-8.0);  // chat peer
    SuiteInstallBle(false);
    Simulator::Schedule(MilliSeconds(200), []() {
        CreateBleLink(0, 1, 6,  0, 4); // RTC path
        CreateBleLink(1, 2, 6,  1, 4);
        CreateBleLink(1, 3, 40, 2, 4); // chat link (50 ms CI)
        CreateBleLink(1, 4, 40, 3, 4);
    });
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
    // Chat traffic from N3 and N4 to N0 (background)
    Simulator::Schedule(Seconds(g_dataStartTime), []() {
        Ptr<Packet> p = Create<Packet>(CHAT_PKT_SZ + g_gattOverhead);
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
        AomdvSend(3, 0, g_chatSeq++, p, nowUs);
    });
}

// TC15: 3 simultaneous flows: video + audio + chat
static void SetupTC15()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enableAudio = true;
    g_enableChat  = true;
    g_enableFlow2 = true;
    g_tcCi = 40; g_nbConnInterval = 40;
    g_nodes.Create(9);
    SetupGrid3x3(g_tcCi, 4);
    SuiteSetRouting(2);
    g_flow2Src2 = 6; g_flow2Dst2 = 2;
    Simulator::Schedule(Seconds(0.7), []() {
        AodvSendRreq(g_srcNode, g_dstNode);
        AodvSendRreq(g_flow2Src2, g_flow2Dst2);
    });
    Simulator::Schedule(Seconds(g_dataStartTime), &VideoTick);
    Simulator::Schedule(Seconds(g_dataStartTime), &AudioTick);
    Simulator::Schedule(Seconds(g_dataStartTime), &ChatTick);
    Simulator::Schedule(Seconds(g_dataStartTime + 5.0), &Flow2Tick2);
    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
    Simulator::Schedule(Seconds(1.0), &PrintBleStats);
}

// TC16: Full RTC stack: ping + video + audio
static void SetupTC16()
{
    CommonSetup(30);
    g_enableVideo    = true;
    g_enableAudio    = true;
    g_enablePing     = true;
    g_tcCi           = 6;
    g_nbConnInterval = 6;
    ConfigureRtcBiribiri(true, g_tcCi);
    g_nodes.Create(4);
    SetupLinearChain(4, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  GROUP E — Optimisation Validation
// ============================================================

// TC17: CI relaxation for non-relay nodes
// Run A: all links 7.5 ms (saturated); Run B: non-relay links 200 ms
static void SetupTC17()
{
    CommonSetup(20);
    g_enableVideo = true;
    // 6-node topology: N0→N1→N2 (RTC) + N3,N4,N5 as non-relay peers of N1
    g_nNodes = 6; g_srcNode = 0; g_dstNode = 2;
    g_nodes.Create(g_nNodes);
    SuiteAllocVectors();
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    SuiteSetPosition(0,  0.0, 0.0);
    SuiteSetPosition(1, 10.0, 0.0);
    SuiteSetPosition(2, 20.0, 0.0);
    SuiteSetPosition(3, 10.0,  8.0);
    SuiteSetPosition(4, 10.0, -8.0);
    SuiteSetPosition(5, 18.0,  6.0);
    SuiteInstallBle(false);

    bool runB = (g_tcRun == "B");
    uint32_t rtcCi = 6;   // 7.5 ms
    uint32_t bgCi  = (g_tcMaintenanceCi > 0) ? g_tcMaintenanceCi
                                             : (runB ? 160u : 6u); // Run B: 200 ms; Run A: 7.5 ms
    uint32_t maintenanceLinks =
        (g_tcMaintenanceLinks == UINT32_MAX) ? 3u : std::min(g_tcMaintenanceLinks, 3u);

    std::cout << "[tc17] maintenanceLinks=" << maintenanceLinks
              << " maintenanceCi=" << (bgCi * 1.25) << "ms"
              << " rtcCi=" << (rtcCi * 1.25) << "ms" << std::endl;

    Simulator::Schedule(MilliSeconds(200), [rtcCi, bgCi, maintenanceLinks]() {
        CreateBleLink(0, 1, rtcCi, 0, 2);
        CreateBleLink(1, 2, rtcCi, 1, 2);
        for (uint32_t k = 0; k < maintenanceLinks; ++k)
        {
            CreateBleLink(1, 3 + k, bgCi, 2 + k, 6);
        }
    });
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC18: Relay-disjoint path for 2nd call
static void SetupTC18()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enableFlow2 = true;
    g_tcCi = 40; g_nbConnInterval = 40;
    g_nodes.Create(9);
    SetupGrid3x3(g_tcCi, 4);
    SuiteSetRouting(2);
    g_flow2Src2 = 6; g_flow2Dst2 = 2;
    Simulator::Schedule(Seconds(0.7), []() {
        AodvSendRreq(g_srcNode, g_dstNode);
        AodvSendRreq(g_flow2Src2, g_flow2Dst2);
    });
    Simulator::Schedule(Seconds(g_dataStartTime), &VideoTick);
    Simulator::Schedule(Seconds(g_dataStartTime + 5.0), &Flow2Tick2);
    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
    Simulator::Schedule(Seconds(1.0), &PrintBleStats);
}

// ============================================================
//  GROUP F — PHY and Physical Layer
// ============================================================

// TC19: PHY mode comparison (1M vs 2M) — phy set via --phy
static void SetupTC19()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_enableAudio = true;
    g_tcCi = 6; g_nbConnInterval = 6;
    g_nodes.Create(3);
    SetupLinearChain(3, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC20: Distance sensitivity — distance set via --distance
static void SetupTC20()
{
    CommonSetup(20);
    g_enableVideo = true;
    g_tcCi = 6; g_nbConnInterval = 6;
    g_nodes.Create(2);
    SetupLinearChain(2, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC21: Coded PHY for long-range relay (25 m spacing)
static void SetupTC21()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_tcCi = 6; g_nbConnInterval = 6;
    g_nodes.Create(3);
    SetupLinearChain(3, 25.0, 6, 2); // 25 m spacing — beyond 2M range
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  GROUP G — Jitter and Audio Quality
// ============================================================

// TC22: Audio jitter characterisation — CI set via --ci
static void SetupTC22()
{
    CommonSetup(30);
    g_enableAudio = true;
    g_nbConnInterval = g_tcCi;
    g_nodes.Create(4);
    SetupLinearChain(4, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC23: Audio under packet loss — vary TX power via --txpower (not yet exposed)
// For now, vary distance to achieve different loss rates
static void SetupTC23()
{
    CommonSetup(30);
    g_enableAudio = true;
    g_tcCi = 6; g_nbConnInterval = 6;
    g_nodes.Create(3);
    SetupLinearChain(3, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  GROUP H — Scalability
// ============================================================

// TC24: 5-hop video call with Biribiri
static void SetupTC24()
{
    CommonSetup(30);
    g_enableVideo    = true;
    g_tcCi           = 6;
    g_nbConnInterval = 6;
    ConfigureRtcBiribiri(true, g_tcCi);
    g_nodes.Create(6);
    SetupLinearChain(6, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC25: 20-node random topology
static void SetupTC25(uint32_t routingMode)
{
    CommonSetup(60);
    g_enableVideo    = true;
    g_tcCi           = 40;
    g_nbConnInterval = 40;
    g_nNodes         = 20;
    g_srcNode        = 0;
    g_dstNode        = 19;
    g_maxPeers       = 5;
    g_linkRange      = 20.0;
    g_dataStartTime  = 10.0;
    g_ttl            = 8;
    g_nodes.Create(g_nNodes);
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    Ptr<UniformRandomVariable> rng = CreateObject<UniformRandomVariable>();
    rng->SetAttribute("Min", DoubleValue(0.0));
    rng->SetAttribute("Max", DoubleValue(60.0));
    for (uint32_t i = 0; i < g_nNodes; ++i)
        SuiteSetPosition(i, rng->GetValue(), rng->GetValue());

    SuiteInstallBle(false);
    SuiteSetRouting(routingMode);

    Simulator::Schedule(MilliSeconds(200), &CreateBalancedRandomLinksForSuite);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC26: Video-frame chain parameterised by --hops at a FIXED --ci (sweep target).
// Unlike TC3/4/8/24 (which hardcode hop count AND differ in CI), this builds an
// N-hop linear chain (nNodes = hops+1) at one CI, so a sweep can vary hops without
// confounding CI. Runs the full frame/trace video flow via ScheduleRtcTraffic, so
// --frames and --videoTrace both apply. Honors --biribiri for fast-path runs.
static void SetupTC26()
{
    CommonSetup(30);
    g_enableVideo = true;
    g_nbConnInterval = g_tcCi;            // match relay CI to link CI (as TC4/TC24 do)
    ConfigureRtcBiribiri(g_tcBiribiri, g_tcCi);
    uint32_t nNodes = g_tcHops + 1;
    g_nodes.Create(nNodes);
    SetupLinearChain(nNodes, g_tcDistance, g_tcCi, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// ============================================================
//  main()
// ============================================================
int main(int argc, char* argv[])
{
    uint32_t routingArg = 2; // AOMDV default

    CommandLine cmd(__FILE__);
    cmd.AddValue("tc",       "Test case number (1-26)",          g_tcNum);
    cmd.AddValue("phy",      "PHY mode (1=1M, 2=2M, 8=CodedS8)",g_phyMode);
    cmd.AddValue("ci",       "CI in 1.25ms units (default 6)",   g_tcCi);
    cmd.AddValue("noise",    "Enable PHY noise (default true)",   g_tcNoise);
    cmd.AddValue("biribiri", "Enable CIS path upgrade",           g_tcBiribiri);
    cmd.AddValue("clm",      "CLM max flows (0=off)",             g_tcClm);
    cmd.AddValue("run",      "Run variant A or B",                g_tcRun);
    cmd.AddValue("distance", "Node spacing in metres",            g_tcDistance);
    cmd.AddValue("maintenanceLinks",
                 "TC17 idle maintenance links attached to relay node 1; UINT32_MAX keeps legacy 3.",
                 g_tcMaintenanceLinks);
    cmd.AddValue("maintenanceCi",
                 "TC17 idle maintenance-link CI in 1.25ms units; 0 uses Run A/B policy.",
                 g_tcMaintenanceCi);
    cmd.AddValue("routing",  "Routing (0=FLOOD,1=AODV,2=AOMDV,3=DSR)", routingArg);
    cmd.AddValue("hops",     "Hop count for TC2/TC26",            g_tcHops);
    cmd.AddValue("RngRun",   "ns-3 RNG run number for random suite topologies", g_rngRun);
    cmd.AddValue("RngSeed",  "ns-3 RNG seed for random suite topologies",       g_rngSeed);
    cmd.AddValue("frames",     "Enable GOP video frame model (default off)",   g_enableFrames);
    cmd.AddValue("bitrate",    "Target video bitrate kbps (frames mode, 450)", g_frameBitrateKbps);
    cmd.AddValue("gop",        "GOP length / IDR period in frames (30)",        g_gopLen);
    cmd.AddValue("ipratio",    "I:P mean size ratio (frames mode, 8.0)",        g_ipRatio);
    cmd.AddValue("pcov",       "P-frame size coeff. of variation (0.30)",       g_pFrameCoV);
    cmd.AddValue("fragPayload","LL frag payload bytes (frames mode, 211)",      g_frameFragPayload);
    cmd.AddValue("deadlineMs", "Per-frame playout deadline ms (default 100)",   g_frameDeadlineMs);
    cmd.AddValue("videoTrace", "Replay H.264 frame trace CSV (idx,type,size); implies --frames, NATIVE sizes", g_videoTraceFile);
    cmd.AddValue("audioTrace", "Replay Opus audio trace CSV (idx,size); implies --frames, NATIVE sizes", g_audioTraceFile);
    cmd.AddValue("transportTraceCsv",
                 "Optional CSV path for one row per delivered video transport fragment",
                 g_transportTraceCsvFile);
    cmd.AddValue("sourceDrainShape",
                 "Enable source-side frame-fragment drain shaping.",
                 g_sourceDrainShape);
    cmd.AddValue("sourceDrainWatermark",
                 "Source drain shaper outstanding-fragment watermark; 0 estimates "
                 "one source connection event worth of fragments.",
                 g_sourceDrainShapeWatermark);
    cmd.AddValue("sourceDrainIntervalUs",
                 "Source drain shaper retry/release interval in microseconds; "
                 "0 uses the route CI.",
                 g_sourceDrainShapeIntervalUs);
    cmd.AddValue("roleAwareRouting",
                 "Prefer route next-hops where the forwarding node is BLE master.",
                 g_roleAwareRouting);
    cmd.AddValue("roleOrientRandomLinks",
                 "Orient random mesh BLE links so the endpoint closer to the source "
                 "is master; approximates opposite-role link availability for TC25.",
                 g_roleOrientRandomLinks);
    cmd.AddValue("roleSwitchHighway",
                 "Experiment-only: when the BiriBiri highway forms, flip each selected "
                 "path hop so the upstream endpoint is BLE master.",
                 g_roleSwitchHighway);
    cmd.Parse(argc, argv);

    // --videoTrace / --audioTrace imply --frames (needed for seq-namespace classification).
    if (!g_videoTraceFile.empty() || !g_audioTraceFile.empty()) g_enableFrames = true;
    // --audioTrace also implies the audio stream is active (TCs like TC26 enable only
    // video). Set before the dispatch switch so ScheduleRtcTraffic starts AudioTick;
    // SetupTCn only ever sets g_enableAudio=true, so this is never clobbered.
    if (!g_audioTraceFile.empty()) g_enableAudio = true;

    std::cout << "[ble-suite-rtc] TC=" << g_tcNum
              << " phy=" << g_phyMode
              << " ci=" << (g_tcCi * 1.25) << "ms"
              << " noise=" << g_tcNoise
              << " run=" << g_tcRun
              << " RngSeed=" << g_rngSeed
              << " RngRun=" << g_rngRun
              << " routing=" << routingArg << "\n";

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
        case 25: SetupTC25(routingArg); break;
        case 26: SetupTC26(); break;
        default:
            std::cerr << "Unknown TC " << g_tcNum << " (valid: 1-26)\n";
            return 1;
    }

    // Defect 3 guard: only HandleAodvData (AODV/AOMDV) reassembles fragments.
    // FLOOD/DSR deliver each fragment raw (no reassembly) => frame mode would
    // silently corrupt. Refuse here, AFTER the SetupTCn switch has finalised
    // g_routingMode (CommonSetup's SuiteSetRouting(2) is overridden per-TC).
    NS_ABORT_MSG_IF(g_enableFrames &&
                    (g_routingMode == RoutingMode::FLOOD || g_routingMode == RoutingMode::DSR),
                    "--frames requires AODV (--routing=1) or AOMDV (--routing=2); "
                    "FLOOD/DSR have no fragment reassembly path.");

    // Dual-flow contention TCs (TC13/15/18) schedule VideoTick/Flow2Tick2/AudioTick
    // DIRECTLY instead of via ScheduleRtcTraffic, so the GOP frame overlay never hooks
    // in: flow-1 would still emit legacy 460 B VideoTick packets (now fragmented and
    // misclassified into the frame counters), and flow-2's packets fragment into the
    // VIDEO_SEQ_BASE namespace with no Flow2 frame accounting. Refuse rather than
    // report garbage. Wiring frames into the contention path is a separate change.
    NS_ABORT_MSG_IF(g_enableFrames && g_enableFlow2,
                    "--frames is not supported on dual-flow contention TCs "
                    "(TC13/TC15/TC18): they bypass ScheduleRtcTraffic and have no "
                    "per-flow frame reassembly/accounting. Use a single-flow video TC "
                    "(e.g. --tc=3/8/12) or request frame support for the contention path.");

    SuiteRun();

    std::string label = "TC" + std::to_string(g_tcNum) + "_Run" + g_tcRun;
    SuiteConclusion(label);
    PrintRtcResults(label);
    return 0;
}
