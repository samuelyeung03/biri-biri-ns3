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

using namespace ns3;

// ── Globals required by BleNode.h ────────────────────────────────────────
uint32_t g_srcNode       = 0;
uint32_t g_dstNode       = 1;
bool     g_dstRelay      = false;
uint16_t g_port          = 5000;
RoutingMode g_routingMode = RoutingMode::AOMDV;
Time     g_sourceInterval = Seconds(1e9);
uint32_t g_sourceSeq     = 0;
uint32_t g_sduSentCount  = 0;
uint32_t g_gattOverhead  = 7;
std::vector<Ptr<Socket>> g_rxSockets;
std::vector<uint32_t> g_nodeBleMacTx;
std::vector<uint32_t> g_nodeBleMacTxDrop;
std::vector<uint32_t> g_nodeBleMacRx;
std::vector<uint32_t> g_nodeBleMacRxErr;
std::vector<uint32_t> g_nodeTxWinSkip;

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
static AodvEngine          s_engine;
static double              s_simTime = 30.0;
static double              s_dataStartTime = 3.0;

// Forward declarations
static void HandleAodvRreq(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvRrep(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvRerr(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvData(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvCiReduce(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleDsrRreq(uint32_t, Ptr<Packet>) {}
static void HandleDsrRrep(uint32_t, Ptr<Packet>) {}
static void HandleDsrData(uint32_t, Ptr<Packet>) {}

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// ── AODV dispatch ────────────────────────────────────────────────────────
static void HandleAodvRreq(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleRreq(nodeId, pkt); }
static void HandleAodvRrep(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleRrep(nodeId, pkt); }
static void HandleAodvRerr(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleRerr(nodeId, pkt); }
static void HandleAodvData(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleData(nodeId, pkt); }
static void HandleAodvCiReduce(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleCiReduce(nodeId, pkt); }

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

static const uint32_t VIDEO_SEQ_BASE = 0x00000000u;
static const uint32_t AUDIO_SEQ_BASE = 0x10000000u;
static const uint32_t CHAT_SEQ_BASE  = 0x20000000u;
static const uint32_t PING_SEQ_BASE  = 0x30000000u;

static const uint32_t VIDEO_STRIPPED = VIDEO_PKT_SZ + 7;
static const uint32_t AUDIO_STRIPPED = AUDIO_PKT_SZ + 7;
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
}

static void RtcDeliveryHook(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs)
{
    if (pktSize == VIDEO_STRIPPED) { g_videoRx++; g_videoOwdSumUs += owdUs; }
    else if (pktSize == AUDIO_STRIPPED) {
        g_audioRx++; g_audioOwdSumUs += owdUs; g_audioOwdSumSqUs += owdUs * owdUs;
    }
    else if (pktSize == CHAT_STRIPPED && g_enableChat) { g_chatRx++; }
    else if (pktSize == PING_STRIPPED) { g_pingRx++; g_pingOwdSumUs += owdUs; }
    if (g_enableIdr && pktSize == VIDEO_STRIPPED && g_idrRx < IDR_FRAGMENTS) g_idrRx++;
}

// ── Engine setup ─────────────────────────────────────────────────────────
static RoutingCallbacks MakeEngineCallbacks()
{
    RoutingCallbacks cb;
    cb.sendRreq = [](uint32_t src, uint32_t dst) { s_engine.SendRreq(src, dst); };
    cb.sendData = [](uint32_t src, uint32_t dst, uint32_t seq,
                     Ptr<Packet> pkt, uint32_t srcTxUs) {
        s_engine.SendData(src, dst, seq, pkt, srcTxUs);
    };
    cb.getNextHop = [](uint32_t src, uint32_t dst) -> uint32_t {
        return s_engine.GetNextHop(src, dst);
    };
    cb.hasRoute = [](uint32_t src, uint32_t dst) -> bool {
        return s_engine.HasRoute(src, dst);
    };
    return cb;
}

static void InitEngine(uint32_t nNodes, uint32_t ci, uint32_t clmMax = 0)
{
    AodvEngine::Config cfg;
    cfg.nNodes            = nNodes;
    cfg.connIntervalUnits = ci;
    cfg.maxTtl            = 10;
    cfg.clmMax            = clmMax;
    cfg.mode              = g_routingMode;

    AodvTransport tx;
    tx.sendRoutedHop = [](uint32_t from, uint32_t to, Ptr<Packet> pkt) {
        if (to == UINT32_MAX || from >= g_rxSockets.size() || !g_rxSockets[from]) return;
        PacketSocketAddress dst;
        dst.SetSingleDevice(s_bleDevices.Get(from)->GetIfIndex());
        dst.SetPhysicalAddress(s_bleDevices.Get(to)->GetAddress());
        dst.SetProtocol(g_port);
        g_rxSockets[from]->SendTo(pkt->Copy(), 0, dst);
        s_ctx->txCount++;
    };
    tx.broadcastControl = [](uint32_t from, uint32_t exclude, Ptr<Packet> pkt) {
        auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(from))->GetBBManager();
        for (uint32_t j = 0; j < s_nodes.GetN(); ++j) {
            if (j == from || j == exclude) continue;
            Mac16Address addr = Mac16Address::ConvertFrom(s_bleDevices.Get(j)->GetAddress());
            if (!bbm->LinkExists(addr)) continue;
            PacketSocketAddress dst;
            dst.SetSingleDevice(s_bleDevices.Get(from)->GetIfIndex());
            dst.SetPhysicalAddress(s_bleDevices.Get(j)->GetAddress());
            dst.SetProtocol(g_port);
            g_rxSockets[from]->SendTo(pkt->Copy(), 0, dst);
        }
    };
    tx.isConnected = [](uint32_t nodeId, uint32_t peerId) -> bool {
        if (peerId >= s_nodes.GetN()) return false;
        auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(nodeId))->GetBBManager();
        Mac16Address addr = Mac16Address::ConvertFrom(s_bleDevices.Get(peerId)->GetAddress());
        return bbm->LinkExists(addr);
    };
    static std::vector<std::unordered_set<uint64_t>> seenCache;
    seenCache.assign(nNodes, {});
    tx.seenInsert = [](uint32_t nodeId, uint64_t uid) -> bool {
        if (nodeId >= seenCache.size()) return true;
        return seenCache[nodeId].insert(uid).second;
    };

    s_engine.Init(cfg, tx);
    s_engine.onDelivery = [](uint32_t nodeId, uint32_t pktSize, uint64_t owdUs) {
        if (s_ctx->perPktDeliveryHook)
            s_ctx->perPktDeliveryHook(nodeId, pktSize, owdUs);
    };
}

static void InstallBleNodes(uint32_t nNodes, const BleConfig& ble, const SimConfig& sim)
{
    for (uint32_t i = 0; i < nNodes; ++i) {
        auto app = CreateObject<BleNode>();
        app->Configure(ble, sim, s_ctx, s_bleDevices, s_nodes);
        app->SetRoutingCallbacks(MakeEngineCallbacks());
        s_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(sim.simTime + 0.5));
    }
    s_engine.onRouteFound = [](uint32_t src, uint32_t dst,
                               const std::vector<uint32_t>& path) {
        auto* node = BleNode::GetInstance(src);
        if (node) node->NotifyRouteFound(src, dst, path);
    };
}

// ── SendSdu replacement: send via AodvEngine ─────────────────────────────
static void SendSdu(uint32_t src, uint32_t dst, uint32_t seq,
                    Ptr<Packet> pkt, uint32_t srcTxUs)
{
    g_sduSentCount++;
    s_engine.SendData(src, dst, seq, pkt, srcTxUs);
}

// ── Traffic tick functions ────────────────────────────────────────────────
static void VideoTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, VIDEO_SEQ_BASE + g_videoSeq++, pkt, nowUs);
    Simulator::Schedule(VIDEO_INTERVAL, &VideoTick);
}

static void AudioTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(AUDIO_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, AUDIO_SEQ_BASE + g_audioSeq++, pkt, nowUs);
    Simulator::Schedule(AUDIO_INTERVAL, &AudioTick);
}

static void ChatTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(CHAT_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, CHAT_SEQ_BASE + g_chatSeq++, pkt, nowUs);
    Simulator::Schedule(CHAT_INTERVAL, &ChatTick);
}

static void PingTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(PING_PKT_SZ + g_gattOverhead);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SendSdu(g_srcNode, g_dstNode, PING_SEQ_BASE + g_pingSeq++, pkt, nowUs);
    Simulator::Schedule(PING_INTERVAL, &PingTick);
}

static void IdrBurst()
{
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    for (uint32_t i = 0; i < IDR_FRAGMENTS; ++i) {
        Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + g_gattOverhead);
        SendSdu(g_srcNode, g_dstNode, VIDEO_SEQ_BASE + g_videoSeq++, pkt, nowUs);
        g_idrSent++;
    }
    if (g_enableVideo) Simulator::Schedule(VIDEO_INTERVAL, &VideoTick);
}

static void Flow2Tick2()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;
    Ptr<Packet> pkt = Create<Packet>(VIDEO_PKT_SZ + g_gattOverhead);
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
static BleConfig s_ble;
static SimConfig s_sim;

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
    g_srcNode       = 0;
    g_dstNode       = nNodes - 1;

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

    g_nodeBleMacTx.assign(nNodes, 0);
    g_nodeBleMacTxDrop.assign(nNodes, 0);
    g_nodeBleMacRx.assign(nNodes, 0);
    g_nodeBleMacRxErr.assign(nNodes, 0);
    g_nodeTxWinSkip.assign(nNodes, 0);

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
    g_rxSockets.resize(nNodes);

    InitEngine(nNodes, g_tcCi, g_tcClm);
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
    g_srcNode = 0; g_dstNode = 8;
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
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(g_srcNode)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        g_srcNode, g_dstNode, {0.7, 1.5, 2.5});
}

// ── Results printer ───────────────────────────────────────────────────────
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
              << " idr_pdr=" << (g_idrSent > 0 ? 100.0*g_idrRx/g_idrSent : 0.0) << "\n";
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
    g_srcNode = 0; g_dstNode = 49; s_dataStartTime = 15.0;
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
                    uint32_t slot = s_ctx->nodeUsedSlots[i].size();
                    CreateLink(i, j, 40, s_bleDevices, s_ble, s_ctx, slot, maxPeers+1);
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
static void SetupTC10() { CommonSetup(3, 30); g_enableVideo = true;
    uint32_t ci = (g_tcRun == "B") ? 40u : 6u; g_tcCi = ci; s_ble.connIntervalUnits = ci;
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
    g_srcNode = 0; g_dstNode = 2; g_tcCi = 6; s_ble.connIntervalUnits = 6;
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
    g_srcNode = 0; g_dstNode = 2; g_tcCi = 6; s_ble.connIntervalUnits = 6;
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
    g_srcNode = 0; g_dstNode = 19; s_dataStartTime = 10.0;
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
                    uint32_t slot = s_ctx->nodeUsedSlots[i].size();
                    CreateLink(i, j, 40, s_bleDevices, s_ble, s_ctx, slot, maxPeers+1);
                    pc++;
                }
            }
        }
    });
    ScheduleRouteDiscovery(); ScheduleRtcTraffic();
}

// ── main ─────────────────────────────────────────────────────────────────
int main(int argc, char* argv[])
{
    uint32_t routingArg = 2;
    CommandLine cmd(__FILE__);
    cmd.AddValue("tc",       "Test case (1-25)",          g_tcNum);
    cmd.AddValue("phy",      "PHY mode (1/2/8)",          g_phyMode);
    cmd.AddValue("ci",       "CI in 1.25ms units",        g_tcCi);
    cmd.AddValue("noise",    "Enable PHY noise",          g_tcNoise);
    cmd.AddValue("biribiri", "Enable pipeline path upgrade", g_tcBiribiri);
    cmd.AddValue("clm",      "CLM max flows",             g_tcClm);
    cmd.AddValue("run",      "Run variant A or B",        g_tcRun);
    cmd.AddValue("distance", "Node spacing (m)",          g_tcDistance);
    cmd.AddValue("routing",  "Routing (0-3)",             routingArg);
    cmd.AddValue("hops",     "Hop count for TC2",         g_tcHops);
    cmd.Parse(argc, argv);

    switch (routingArg) {
        case 0: g_routingMode = RoutingMode::FLOOD; break;
        case 1: g_routingMode = RoutingMode::AODV;  break;
        case 3: g_routingMode = RoutingMode::DSR;   break;
        default: g_routingMode = RoutingMode::AOMDV; break;
    }

    std::cout << "[ble-suite-rtc] TC=" << g_tcNum << " phy=" << g_phyMode
              << " ci=" << (g_tcCi * 1.25) << "ms noise=" << g_tcNoise
              << " run=" << g_tcRun << " routing=" << routingArg << "\n";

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

    Simulator::Stop(Seconds(s_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    std::string label = "TC" + std::to_string(g_tcNum) + "_Run" + g_tcRun;
    PrintRtcResults(label);
    BleNode::ClearRegistry();
    return 0;
}
