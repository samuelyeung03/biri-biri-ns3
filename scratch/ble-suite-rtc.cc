// ble-suite-rtc.cc — Video RTC over BLE Mesh Test Suite
//
// 25 test cases across 8 groups modelling bit-chat video RTC parameters:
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
#include <cmath>
#include <numeric>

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

// ── Per-stream state ──────────────────────────────────────────────────────
static uint32_t g_videoSeq = 0, g_audioSeq = 0, g_chatSeq = 0, g_pingSeq = 0;
static uint64_t g_videoRx  = 0, g_audioRx  = 0, g_chatRx  = 0, g_pingRx  = 0;
static uint64_t g_videoOwdSumUs = 0, g_audioOwdSumUs = 0;
static uint64_t g_audioOwdSumSqUs = 0; // for jitter stddev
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
static bool     g_enableVideo = false;
static bool     g_enableAudio = false;
static bool     g_enableChat  = false;
static bool     g_enablePing  = false;
static bool     g_enableIdr   = false;
static bool     g_enableFlow2 = false;

// ── Reset per-stream counters between runs ────────────────────────────────
static void ResetRtcCounters()
{
    g_videoSeq = g_audioSeq = g_chatSeq = g_pingSeq = 0;
    g_videoRx  = g_audioRx  = g_chatRx  = g_pingRx  = 0;
    g_videoOwdSumUs = g_audioOwdSumUs = g_audioOwdSumSqUs = 0;
    g_pingOwdSumUs = 0;
    g_idrRx = 0; g_idrSent = 0;
    g_flow2Seq2 = g_flow2Rx2 = g_flow2OwdSumUs2 = 0;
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

static void RtcDeliveryHook(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs)
{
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

static void AudioTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(AUDIO_PKT_SZ + g_gattOverhead);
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
    AomdvSend(g_flow2Src2, g_flow2Dst2, VIDEO_SEQ_BASE + g_flow2Seq2++, pkt, nowUs);
    Simulator::Schedule(VIDEO_INTERVAL, &Flow2Tick2);
}

// ── Schedule traffic based on enabled streams ─────────────────────────────
static void ScheduleRtcTraffic()
{
    double t = g_dataStartTime;
    if (g_enableIdr) {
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
    g_biriBiri      = g_tcBiribiri;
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
    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // Register per-packet delivery hook
    g_perPktDeliveryHook = RtcDeliveryHook;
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

    if (g_enableVideo || g_enableIdr) {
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
        double audioBr = g_audioRx * AUDIO_PKT_SZ * 8.0 / 1000.0 / dataDurS;
        std::cout << "  AUDIO  tx=" << audioTx << " rx=" << g_audioRx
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
              << (g_idrSent > 0 ? 100.0*g_idrRx/g_idrSent : 0.0)
              << "\n";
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

    // Dynamic link creation (same as my-ble-test.cc standalone mode)
    Simulator::Schedule(MilliSeconds(200), []() {
        // Create links for all in-range pairs
        for (uint32_t i = 0; i < g_nNodes; ++i) {
            uint32_t peerCount = 0;
            for (uint32_t j = i + 1; j < g_nNodes && peerCount < g_maxPeers; ++j) {
                Ptr<MobilityModel> mi = g_nodes.Get(i)->GetObject<MobilityModel>();
                Ptr<MobilityModel> mj = g_nodes.Get(j)->GetObject<MobilityModel>();
                double dist = mi->GetDistanceFrom(mj);
                if (dist <= g_linkRange) {
                    uint32_t slot = static_cast<uint32_t>(g_nodeUsedSlots[i].size());
                    CreateBleLink(i, j, g_nbConnInterval, slot, g_maxPeers + 1);
                    peerCount++;
                }
            }
        }
    });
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
    g_tcBiribiri     = true;
    g_biriBiri       = true;
    g_tcCi           = 6;
    g_nbConnInterval = 6;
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
    g_tcBiribiri     = true;
    g_biriBiri       = true;
    g_tcCi           = 6;
    g_nbConnInterval = 6;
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
    uint32_t bgCi  = runB ? 160u : 6u; // Run B: 200 ms; Run A: 7.5 ms

    Simulator::Schedule(MilliSeconds(200), [rtcCi, bgCi]() {
        CreateBleLink(0, 1, rtcCi, 0, 6);
        CreateBleLink(1, 2, rtcCi, 1, 6);
        CreateBleLink(1, 3, bgCi,  2, 6);
        CreateBleLink(1, 4, bgCi,  3, 6);
        CreateBleLink(1, 5, bgCi,  4, 6);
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
    g_tcBiribiri     = true;
    g_biriBiri       = true;
    g_tcCi           = 6;
    g_nbConnInterval = 6;
    g_nodes.Create(6);
    SetupLinearChain(6, g_tcDistance, 6, 2);
    RtcScheduleSimulation();
    ScheduleRtcTraffic();
}

// TC25: 20-node random topology
static void SetupTC25()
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
    SuiteSetRouting(2); // AOMDV

    Simulator::Schedule(MilliSeconds(200), []() {
        for (uint32_t i = 0; i < g_nNodes; ++i) {
            uint32_t peerCount = 0;
            for (uint32_t j = i + 1; j < g_nNodes && peerCount < g_maxPeers; ++j) {
                Ptr<MobilityModel> mi = g_nodes.Get(i)->GetObject<MobilityModel>();
                Ptr<MobilityModel> mj = g_nodes.Get(j)->GetObject<MobilityModel>();
                if (mi->GetDistanceFrom(mj) <= g_linkRange) {
                    uint32_t slot = static_cast<uint32_t>(g_nodeUsedSlots[i].size());
                    CreateBleLink(i, j, g_nbConnInterval, slot, g_maxPeers + 1);
                    peerCount++;
                }
            }
        }
    });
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
    cmd.AddValue("tc",       "Test case number (1-25)",          g_tcNum);
    cmd.AddValue("phy",      "PHY mode (1=1M, 2=2M, 8=CodedS8)",g_phyMode);
    cmd.AddValue("ci",       "CI in 1.25ms units (default 6)",   g_tcCi);
    cmd.AddValue("noise",    "Enable PHY noise (default true)",   g_tcNoise);
    cmd.AddValue("biribiri", "Enable CIS path upgrade",           g_tcBiribiri);
    cmd.AddValue("clm",      "CLM max flows (0=off)",             g_tcClm);
    cmd.AddValue("run",      "Run variant A or B",                g_tcRun);
    cmd.AddValue("distance", "Node spacing in metres",            g_tcDistance);
    cmd.AddValue("routing",  "Routing (0=FLOOD,1=AODV,2=AOMDV,3=DSR)", routingArg);
    cmd.AddValue("hops",     "Hop count for TC2",                 g_tcHops);
    cmd.Parse(argc, argv);

    std::cout << "[ble-suite-rtc] TC=" << g_tcNum
              << " phy=" << g_phyMode
              << " ci=" << (g_tcCi * 1.25) << "ms"
              << " noise=" << g_tcNoise
              << " run=" << g_tcRun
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
        case 25: SetupTC25(); break;
        default:
            std::cerr << "Unknown TC " << g_tcNum << " (valid: 1-25)\n";
            return 1;
    }

    SuiteRun();

    std::string label = "TC" + std::to_string(g_tcNum) + "_Run" + g_tcRun;
    SuiteConclusion(label);
    PrintRtcResults(label);
    return 0;
}



