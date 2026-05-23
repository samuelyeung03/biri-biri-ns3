// ble-suite3.cc — Suite 3: Multi-Flow Bitrate Maintenance (CLM + Spatial Mux)
//
// Topology — 3x3 Grid (9 nodes, 10 m spacing):
//   N0(0,0) - N1(10,0) - N2(20,0)
//    |           |           |
//   N3(0,10)- N4(10,10)- N5(20,10)   <- N4 = center, CLM bottleneck
//    |           |           |
//   N6(0,20)- N7(10,20)- N8(20,20)
//
// Flow 1: N0 -> N8   (top-left -> bottom-right)
// Flow 2: N6 -> N2   (bottom-left -> top-right)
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

#include <iomanip>
#include <iostream>

using namespace ns3;

// ── Globals required by BleNode.h ────────────────────────────────────────
uint32_t g_srcNode       = 0;
uint32_t g_dstNode       = 8;
bool     g_dstRelay      = false;
uint16_t g_port          = 5000;
RoutingMode g_routingMode = RoutingMode::AOMDV;
Time     g_sourceInterval = MilliSeconds(50);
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

static uint64_t s_flow1Delivered    = 0;
static uint64_t s_flow1LatencyUs    = 0;
static uint64_t s_flow2Delivered    = 0;
static uint64_t s_flow2LatencyUs    = 0;

static uint32_t s_flow2Src = 6;
static uint32_t s_flow2Dst = 2;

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
    if (nodeId == g_dstNode) { s_flow1Delivered++; s_flow1LatencyUs += owdUs; }
    if (nodeId == s_flow2Dst) { s_flow2Delivered++; s_flow2LatencyUs += owdUs; }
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

static void InitEngine(uint32_t nNodes, uint32_t ci, uint32_t clmMax)
{
    AodvEngine::Config cfg;
    cfg.nNodes             = nNodes;
    cfg.connIntervalUnits  = ci;
    cfg.maxTtl             = 10;
    cfg.clmMax             = clmMax;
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
    uint32_t clmMaxArg   = 0;
    uint32_t simTimeSec  = 30;
    uint32_t pktSz       = 200;
    double   intervalMs  = 50.0;
    double   flow2StartDelay = 5.0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("clmMax",     "CLM max active relay flows (0=disabled, 1=Biribiri)", clmMaxArg);
    cmd.AddValue("simTime",    "Simulation time in seconds",  simTimeSec);
    cmd.AddValue("packetSize", "Data payload (bytes)",        pktSz);
    cmd.AddValue("intervalMs", "Source packet interval (ms)", intervalMs);
    cmd.AddValue("flow2Delay", "Seconds after dataStartTime to launch Flow 2", flow2StartDelay);
    cmd.Parse(argc, argv);

    const uint32_t nNodes = 9;
    const uint32_t ci     = 40;
    double dataStartTime  = 3.0;
    g_sourceInterval = MilliSeconds(intervalMs);

    BleConfig ble;
    ble.connIntervalUnits = ci;
    ble.noLoss            = true;
    ble.txWindowMs        = 2.5;
    ble.maxConn           = 4;
    ble.biriBiri          = (clmMaxArg > 0);
    ble.bgCiMult          = 0.0;

    SimConfig sim;
    sim.nNodes        = nNodes;
    sim.simTime       = static_cast<double>(simTimeSec);
    sim.packetSize    = pktSz;
    sim.ttl           = 8;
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
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t col = 0; col < 3; ++col)
            s_nodes.Get(row * 3 + col)->GetObject<MobilityModel>()->SetPosition(
                Vector(col * 10.0, row * 10.0, 0));

    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);
    g_rxSockets.resize(nNodes);

    InitEngine(nNodes, ci, clmMaxArg);
    InstallBleNodes(ble, sim);

    Simulator::Schedule(MilliSeconds(200), [&ble]() {
        const uint32_t ci = 40;
        const uint32_t MS = 4;
        // Edge-colored slot assignment (no node reuses a slot)
        CreateLink(0, 1, ci, s_bleDevices, ble, s_ctx, 0, MS);
        CreateLink(1, 2, ci, s_bleDevices, ble, s_ctx, 1, MS);
        CreateLink(0, 3, ci, s_bleDevices, ble, s_ctx, 1, MS);
        CreateLink(3, 4, ci, s_bleDevices, ble, s_ctx, 0, MS);
        CreateLink(4, 5, ci, s_bleDevices, ble, s_ctx, 1, MS);
        CreateLink(1, 4, ci, s_bleDevices, ble, s_ctx, 2, MS);
        CreateLink(3, 6, ci, s_bleDevices, ble, s_ctx, 2, MS);
        CreateLink(6, 7, ci, s_bleDevices, ble, s_ctx, 0, MS);
        CreateLink(7, 8, ci, s_bleDevices, ble, s_ctx, 1, MS);
        CreateLink(4, 7, ci, s_bleDevices, ble, s_ctx, 3, MS);
        CreateLink(2, 5, ci, s_bleDevices, ble, s_ctx, 0, MS);
        CreateLink(5, 8, ci, s_bleDevices, ble, s_ctx, 2, MS);
    });

    // Route discovery for both flows
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(g_srcNode)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        g_srcNode, g_dstNode, {1.0, 1.5, 2.5});
    auto flow2App = DynamicCast<BleNode>(s_nodes.Get(s_flow2Src)->GetApplication(0));
    flow2App->GetRoutingManager().ScheduleDiscoveryWithRetries(
        s_flow2Src, s_flow2Dst, {1.0, 1.5, 2.5});

    // Flow 1: source on N0
    srcApp->ScheduleSourceWithRouteWait(dataStartTime);

    // Flow 2: extra flow on N6
    flow2App->AddFlow(s_flow2Src, s_flow2Dst, g_sourceInterval,
                      dataStartTime + flow2StartDelay);

    std::cout << "[suite3] clmMax=" << clmMaxArg
              << "  biriBiri=" << ble.biriBiri
              << "  CI=" << (ci * 1.25) << "ms\n";
    std::cout << "[suite3] Flow2 starts at t=" << (dataStartTime + flow2StartDelay) << "s\n";

    Simulator::Stop(Seconds(sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // ── Results ──────────────────────────────────────────────────────────
    double dataDurS = std::max(0.01, sim.simTime - dataStartTime);
    uint32_t tx1 = g_sduSentCount > 0 ? g_sduSentCount : g_sourceSeq;
    uint32_t rx1 = static_cast<uint32_t>(s_flow1Delivered);

    // Flow 2 stats from BleNode extra flow
    uint32_t tx2 = 0, rx2 = 0;
    auto* f2node = BleNode::GetInstance(s_flow2Src);
    if (f2node && !f2node->GetFlowStats().empty())
        tx2 = f2node->GetFlowStats()[0].seq;
    rx2 = static_cast<uint32_t>(s_flow2Delivered);

    double br1 = rx1 * pktSz * 8.0 / 1000.0 / dataDurS;
    double br2 = rx2 * pktSz * 8.0 / 1000.0 / dataDurS;

    std::cout << "\n[suite3] Per-Flow Summary:\n";
    std::cout << "  Flow1 (N" << g_srcNode << "->N" << g_dstNode << ")"
              << "  tx=" << tx1 << "  rx=" << rx1
              << "  plr=" << std::fixed << std::setprecision(1)
              << (tx1 > 0 ? 100.0 * (tx1 - rx1) / tx1 : 0.0) << "%"
              << "  bitrate=" << std::setprecision(1) << br1 << " kbps\n";
    std::cout << "  Flow2 (N" << s_flow2Src << "->N" << s_flow2Dst << ")"
              << "  tx=" << tx2 << "  rx=" << rx2
              << "  plr=" << std::setprecision(1)
              << (tx2 > 0 ? 100.0 * (tx2 - rx2) / tx2 : 0.0) << "%"
              << "  bitrate=" << std::setprecision(1) << br2 << " kbps\n";

    std::string runLabel = (clmMaxArg > 0) ? "Suite3_RunB_CLM" : "Suite3_RunA_Standard";
    std::cout << "RESULT_FLOW1"
              << " label=" << runLabel
              << " src=" << g_srcNode << " dst=" << g_dstNode
              << " tx=" << tx1 << " rx=" << rx1
              << " bitrate_kbps=" << std::setprecision(1) << br1 << "\n";
    std::cout << "RESULT_FLOW2"
              << " label=" << runLabel
              << " src=" << s_flow2Src << " dst=" << s_flow2Dst
              << " tx=" << tx2 << " rx=" << rx2
              << " bitrate_kbps=" << std::setprecision(1) << br2 << "\n";

    std::cout << "RESULT label=" << runLabel
              << " sent=" << (tx1 + tx2)
              << " delivered=" << (rx1 + rx2)
              << " PDR=" << std::setprecision(1)
              << ((tx1 + tx2) > 0 ? 100.0 * (rx1 + rx2) / (tx1 + tx2) : 0.0) << "%\n";

    BleNode::ClearRegistry();
    return 0;
}
