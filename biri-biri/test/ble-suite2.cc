// ble-suite2.cc — Suite 2: Latency vs. CI Relaxation Trade-off (standalone)
//
// Topology: 4-node linear chain (3 hops)
//   N0(0,0) -- N1(10,0) -- N2(20,0) -- N3(30,0)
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
uint32_t g_dstNode       = 3;
bool     g_dstRelay      = false;
uint16_t g_port          = 5000;
RoutingMode g_routingMode = RoutingMode::AOMDV;
Time     g_sourceInterval = MilliSeconds(100);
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

// Forward declarations for HandleAodv* (called by BleNode::OnReceive)
static void HandleAodvRreq(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvRrep(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvRerr(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvData(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvCiReduce(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleDsrRreq(uint32_t, Ptr<Packet>) {}
static void HandleDsrRrep(uint32_t, Ptr<Packet>) {}
static void HandleDsrData(uint32_t, Ptr<Packet>) {}

// Now include BleNode.h (references the above symbols)
#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// ── AODV dispatch → AodvEngine ───────────────────────────────────────────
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
    uint32_t globalCi   = 40;
    bool     biriBiri   = false;
    uint32_t simTimeSec = 30;
    uint32_t pktSz      = 200;

    CommandLine cmd(__FILE__);
    cmd.AddValue("globalCi",   "CI in 1.25ms units", globalCi);
    cmd.AddValue("biriBiri",   "Enable pipeline path upgrade", biriBiri);
    cmd.AddValue("simTime",    "Simulation time (s)", simTimeSec);
    cmd.AddValue("packetSize", "Payload bytes", pktSz);
    cmd.Parse(argc, argv);

    double ciMs = globalCi * 1.25;
    double dataStartTime = std::max(3.0, globalCi * 1.25e-3 * 25.0);
    g_sourceInterval = MilliSeconds(std::max(50.0, globalCi * 1.25 * 2.5));

    BleConfig ble;
    ble.connIntervalUnits = globalCi;
    ble.noLoss            = true;
    ble.txWindowMs        = 2.5;
    ble.maxConn           = 2;
    ble.biriBiri          = biriBiri;
    ble.bgCiMult          = 0.0;

    SimConfig sim;
    sim.nNodes        = 4;
    sim.simTime       = static_cast<double>(simTimeSec);
    sim.packetSize    = pktSz;
    sim.ttl           = 5;
    sim.routingMode   = 2;
    sim.dataStartTime = dataStartTime;

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(sim.nNodes);

    g_nodeBleMacTx.assign(sim.nNodes, 0);
    g_nodeBleMacTxDrop.assign(sim.nNodes, 0);
    g_nodeBleMacRx.assign(sim.nNodes, 0);
    g_nodeBleMacRxErr.assign(sim.nNodes, 0);
    g_nodeTxWinSkip.assign(sim.nNodes, 0);

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    s_nodes.Create(sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    for (uint32_t i = 0; i < sim.nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(i * 10.0, 0, 0));

    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < sim.nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);

    g_rxSockets.resize(sim.nNodes);

    InitEngine(sim.nNodes, globalCi);
    InstallBleNodes(ble, sim);

    std::cout << "[suite2] globalCi=" << ciMs << "ms"
              << "  biriBiri=" << biriBiri
              << "  dataStartTime=" << dataStartTime << "s\n";

    Simulator::Schedule(MilliSeconds(200), [&ble]() {
        CreateLink(0, 1, ble.connIntervalUnits, s_bleDevices, ble, s_ctx, 0, 2);
        CreateLink(1, 2, ble.connIntervalUnits, s_bleDevices, ble, s_ctx, 1, 2);
        CreateLink(2, 3, ble.connIntervalUnits, s_bleDevices, ble, s_ctx, 0, 2);
    });

    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(0)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        0, 3, {1.0, 1.5, 2.5});
    srcApp->ScheduleSourceWithRouteWait(dataStartTime);

    double expectedOwd = ciMs * 1.3;
    std::cout << "[suite2] Formula: CI=" << ciMs << "ms"
              << "  hops=3  expected_OWD~" << expectedOwd << "ms (CI*1.3)\n";

    Simulator::Stop(Seconds(sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    uint32_t sent = g_sduSentCount > 0 ? g_sduSentCount : g_sourceSeq;
    double pdr = (sent > 0) ? (100.0 * s_delivered / sent) : 0.0;
    double avgOwdMs = (s_delivered > 0)
                    ? s_latencySumUs / s_delivered / 1000.0 : 0.0;

    std::string label = "Suite2_CI_" + std::to_string((int)(ciMs * 10) / 10)
                      + "ms" + (biriBiri ? "_Biribiri" : "");

    std::cout << "\n[suite2] Per-hop relay stats:\n";
    for (uint32_t i = 0; i < sim.nNodes; ++i)
        std::cout << "  N" << i << " skip=" << g_nodeTxWinSkip[i] << "\n";

    std::cout << "\n=== RESULTS: Suite2 ===\n"
              << "  CI            : " << ciMs << " ms\n"
              << "  Biribiri      : " << (biriBiri ? "yes" : "no") << "\n"
              << "  Pkts sent     : " << sent << "\n"
              << "  Pkts delivered: " << s_delivered << "\n"
              << "  PDR           : " << std::fixed << std::setprecision(1)
              << pdr << "%\n"
              << "  Avg OWD       : " << std::setprecision(2)
              << avgOwdMs << " ms\n"
              << "  Expected OWD  : " << expectedOwd << " ms (CI*1.3)\n"
              << "=================\n";

    std::cout << "RESULT label=" << label
              << " sent=" << sent
              << " delivered=" << s_delivered
              << " PDR=" << pdr << "%\n";

    BleNode::ClearRegistry();
    return 0;
}
