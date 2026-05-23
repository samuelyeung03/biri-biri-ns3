// ble-suite4.cc — Suite 4: Single-Flow Maximum Throughput Ceiling
//
// Topology — Saturated Relay (3 + numBgPeers nodes):
//   N0(0,0) -- N1(10,0) -- N2(20,0)   [data flow]
//               | | |
//         N3...N_{2+k}              [background peers, star, radius 8 m]
//
// NO dependency on ble-common.h — uses AodvEngine directly.

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/mobility-module.h"
#include "ns3/packet-socket-helper.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"

#include "../src/protocol/AodvRouting.h"
#include "../src/protocol/FloodRouting.h"
#include "../src/model/BleConfig.h"
#include "../src/model/SimConfig.h"
#include "../src/model/SimContext.h"

#include <cmath>
#include <iomanip>
#include <iostream>

using namespace ns3;

// ── Globals required by BleNode.h ────────────────────────────────────────
uint32_t g_srcNode       = 0;
uint32_t g_dstNode       = 2;
bool     g_dstRelay      = false;
uint16_t g_port          = 5000;
RoutingMode g_routingMode = RoutingMode::AOMDV;
Time     g_sourceInterval = MilliSeconds(5);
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

static uint64_t s_delivered    = 0;
static uint64_t s_latencySumUs = 0;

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

static void DeliveryHook(uint32_t nodeId, uint32_t, uint64_t owdUs)
{
    if (nodeId == g_dstNode) { s_delivered++; s_latencySumUs += owdUs; }
}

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

static void InitEngine(uint32_t nNodes, uint32_t ci)
{
    AodvEngine::Config cfg;
    cfg.nNodes             = nNodes;
    cfg.connIntervalUnits  = ci;
    cfg.maxTtl             = 10;
    cfg.mode               = RoutingMode::AOMDV;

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
    tx.seenInsert = [](uint32_t, uint64_t) -> bool { return true; };

    s_engine.Init(cfg, tx);
    s_engine.onDelivery = [](uint32_t nodeId, uint32_t pktSize, uint64_t owdUs) {
        if (s_ctx->perPktDeliveryHook)
            s_ctx->perPktDeliveryHook(nodeId, pktSize, owdUs);
    };
}

static void InstallBleNodes(const BleConfig& ble, const SimConfig& sim)
{
    for (uint32_t i = 0; i < sim.nNodes; ++i) {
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

int main(int argc, char* argv[])
{
    uint32_t numBgPeers  = 2;
    bool     biriBiri    = false;
    uint32_t simTimeSec  = 20;
    uint32_t pktSz       = 200;

    CommandLine cmd(__FILE__);
    cmd.AddValue("numBgPeers", "Background peers on relay N1 (1-6)", numBgPeers);
    cmd.AddValue("biribiri",   "0=Standard, 1=Biribiri", biriBiri);
    cmd.AddValue("simTime",    "Simulation time (s)", simTimeSec);
    cmd.AddValue("packetSize", "Payload bytes", pktSz);
    cmd.Parse(argc, argv);

    if (numBgPeers < 1) numBgPeers = 1;
    if (numBgPeers > 6) numBgPeers = 6;

    const uint32_t nNodes = 3 + numBgPeers;
    const uint32_t CI_STANDARD = 40;
    const uint32_t CI_AUDIO    = 6;
    const uint32_t CI_DEEP_SLP = 800;
    uint32_t dataCi = biriBiri ? CI_AUDIO    : CI_STANDARD;
    uint32_t bgCi   = biriBiri ? CI_DEEP_SLP : CI_STANDARD;
    double dataStartTime = 2.0;

    g_sourceInterval = MilliSeconds(5.0);

    BleConfig ble;
    ble.connIntervalUnits = dataCi;
    ble.noLoss            = true;
    ble.txWindowMs        = 2.5;
    ble.maxConn           = numBgPeers + 2;
    ble.biriBiri          = biriBiri;
    ble.bgCiMult          = 0.0;

    SimConfig sim;
    sim.nNodes        = nNodes;
    sim.simTime       = static_cast<double>(simTimeSec);
    sim.packetSize    = pktSz;
    sim.ttl           = 4;
    sim.routingMode   = 2;
    sim.dataStartTime = dataStartTime;

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(nNodes);

    g_nodeBleMacTx.assign(nNodes, 0);
    g_nodeBleMacTxDrop.assign(nNodes, 0);
    g_nodeBleMacRx.assign(nNodes, 0);
    g_nodeBleMacRxErr.assign(nNodes, 0);
    g_nodeTxWinSkip.assign(nNodes, 0);

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    s_nodes.Create(nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);

    s_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    s_nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(10, 0, 0));
    s_nodes.Get(2)->GetObject<MobilityModel>()->SetPosition(Vector(20, 0, 0));
    const double bgRadius = 8.0;
    for (uint32_t k = 0; k < numBgPeers; ++k) {
        double angle = 2.0 * M_PI * k / numBgPeers;
        s_nodes.Get(3 + k)->GetObject<MobilityModel>()->SetPosition(
            Vector(10.0 + bgRadius * std::cos(angle),
                   bgRadius * std::sin(angle), 0));
    }

    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);
    g_rxSockets.resize(nNodes);

    InitEngine(nNodes, dataCi);
    InstallBleNodes(ble, sim);

    const uint32_t maxConnsN1 = numBgPeers + 2;
    const uint32_t MS = maxConnsN1 + 1;
    const uint32_t maxSlotsAudio = std::max(
        2u, std::min(MS,
             static_cast<uint32_t>(dataCi * 1250u /
                 (static_cast<uint32_t>(ble.txWindowMs * 1000.0) + 1))));

    std::cout << "[suite4] numBgPeers=" << numBgPeers
              << "  dataCi=" << (dataCi * 1.25) << "ms"
              << "  bgCi=" << (bgCi * 1.25) << "ms"
              << "  biriBiri=" << biriBiri
              << "  maxSlotsAudio=" << maxSlotsAudio
              << "  MS=" << MS << "\n";

    Simulator::Schedule(MilliSeconds(200), [maxSlotsAudio, MS, dataCi, bgCi, numBgPeers, &ble]() {
        CreateLink(0, 1, dataCi, s_bleDevices, ble, s_ctx, 0, maxSlotsAudio);
        CreateLink(1, 2, dataCi, s_bleDevices, ble, s_ctx, 1, maxSlotsAudio);
        for (uint32_t k = 0; k < numBgPeers; ++k)
            CreateLink(1, 3 + k, bgCi, s_bleDevices, ble, s_ctx, 2 + k, MS);
    });

    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(0)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(0, 2, {0.5, 1.0, 1.5});
    srcApp->ScheduleSourceWithRouteWait(dataStartTime);

    Simulator::Stop(Seconds(sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // ── Results ──────────────────────────────────────────────────────────
    double dataDurS = std::max(0.01, sim.simTime - dataStartTime);
    double bitrateKbps = static_cast<double>(s_delivered) * pktSz * 8.0 / 1000.0 / dataDurS;
    uint64_t n1Skip = g_nodeTxWinSkip[1];
    uint64_t n1Drop = g_nodeBleMacTxDrop[1];

    std::cout << "\n[suite4] Throughput Ceiling Results:\n";
    std::cout << "  numBgPeers    : " << numBgPeers << "\n";
    std::cout << "  RunType       : " << (biriBiri ? "Biribiri" : "Standard") << "\n";
    std::cout << "  data_CI       : " << (dataCi * 1.25) << " ms\n";
    std::cout << "  bg_CI         : " << (bgCi * 1.25) << " ms\n";
    std::cout << "  pkts_tx       : " << g_sourceSeq << "\n";
    std::cout << "  pkts_rx       : " << s_delivered << "\n";
    std::cout << "  bitrate       : " << std::fixed << std::setprecision(1)
              << bitrateKbps << " kbps\n";
    std::cout << "  N1 txWinSkip  : " << n1Skip << "\n";
    std::cout << "  N1 txDrop     : " << n1Drop << "\n";

    std::string label = std::string("Suite4_") + (biriBiri ? "Biribiri" : "Standard")
                      + "_bgPeers" + std::to_string(numBgPeers);
    std::cout << "RESULT_S4"
              << " label=" << label
              << " run=" << (biriBiri ? "Biribiri" : "Standard")
              << " numBgPeers=" << numBgPeers
              << " bitrate_kbps=" << std::fixed << std::setprecision(1) << bitrateKbps
              << " pkts_tx=" << g_sourceSeq
              << " pkts_rx=" << s_delivered
              << " n1_skip=" << n1Skip
              << " n1_drop=" << n1Drop << "\n";

    std::cout << "RESULT label=" << label
              << " sent=" << g_sourceSeq
              << " delivered=" << s_delivered
              << " PDR=" << std::setprecision(1)
              << (g_sourceSeq > 0 ? 100.0 * s_delivered / g_sourceSeq : 0.0) << "%\n";

    BleNode::ClearRegistry();
    return 0;
}
