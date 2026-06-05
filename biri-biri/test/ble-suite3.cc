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
// (Phase 3 Pass A fix #1: dropped — this suite is fully migrated to the
// per-node engine + s_ctx counters. BLE_LEGACY_GLOBALS is NOT defined,
// so BleNode.h's mirror writes are excluded from this TU.)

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
static BleConfig           s_ble;
static SimConfig           s_sim;

static uint64_t s_flow1Delivered    = 0;
static uint64_t s_flow1LatencyUs    = 0;
static uint64_t s_flow2Delivered    = 0;
static uint64_t s_flow2LatencyUs    = 0;

static uint32_t s_flow2Src = 6;
static uint32_t s_flow2Dst = 2;

// Phase 6g: legacy Handle* stubs deleted along with BleNode.h's legacy
// dispatch branch.

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// (s_engine, InitEngine, MakeEngineCallbacks dispatch removed in
// Phase 3c.3 — replaced by the per-node engine owned by BleNode.
// CLM max-flows knob lifts from the legacy InitEngine cfg.clmMax to
// BleConfig::clmMax — set in main() before InstallBleNodes.)

static void DeliveryHook(uint32_t nodeId, uint32_t, uint32_t, uint64_t owdUs, uint8_t)
{
    if (nodeId == s_sim.dstNode) { s_flow1Delivered++; s_flow1LatencyUs += owdUs; }
    if (nodeId == s_flow2Dst) { s_flow2Delivered++; s_flow2LatencyUs += owdUs; }
}

static void InstallBleNodes(const BleConfig& ble, const SimConfig& sim)
{
    for (uint32_t i = 0; i < sim.nNodes; ++i) {
        auto app = CreateObject<BleNode>();
        app->Configure(ble, sim, s_ctx, s_bleDevices, s_nodes);
        s_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(sim.simTime + 0.5));
    }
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
    s_sim.sourceInterval = MilliSeconds(intervalMs);

    s_ble.connIntervalUnits = ci;
    s_ble.noLoss            = true;
    s_ble.txWindowMs        = 2.5;
    s_ble.maxConn           = 4;
    s_ble.biriBiri          = (clmMaxArg > 0);
    s_ble.bgCiMult          = 0.0;
    s_ble.clmMax            = clmMaxArg;

    s_sim.nNodes        = nNodes;
    s_sim.simTime       = static_cast<double>(simTimeSec);
    s_sim.packetSize    = pktSz;
    s_sim.ttl           = 8;
    s_sim.routingMode   = static_cast<uint32_t>(RoutingMode::AOMDV);
    s_sim.dataStartTime = dataStartTime;
    s_sim.srcNode       = 0;
    s_sim.dstNode       = 8;

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(nNodes);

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

    InstallBleNodes(s_ble, s_sim);

    Simulator::Schedule(MilliSeconds(200), []() {
        const uint32_t ci = 40;
        const uint32_t MS = 4;
        // Edge-colored slot assignment (no node reuses a slot)
        CreateLink(0, 1, ci, s_bleDevices, s_ble, s_ctx, 0, MS);
        CreateLink(1, 2, ci, s_bleDevices, s_ble, s_ctx, 1, MS);
        CreateLink(0, 3, ci, s_bleDevices, s_ble, s_ctx, 1, MS);
        CreateLink(3, 4, ci, s_bleDevices, s_ble, s_ctx, 0, MS);
        CreateLink(4, 5, ci, s_bleDevices, s_ble, s_ctx, 1, MS);
        CreateLink(1, 4, ci, s_bleDevices, s_ble, s_ctx, 2, MS);
        CreateLink(3, 6, ci, s_bleDevices, s_ble, s_ctx, 2, MS);
        CreateLink(6, 7, ci, s_bleDevices, s_ble, s_ctx, 0, MS);
        CreateLink(7, 8, ci, s_bleDevices, s_ble, s_ctx, 1, MS);
        CreateLink(4, 7, ci, s_bleDevices, s_ble, s_ctx, 3, MS);
        CreateLink(2, 5, ci, s_bleDevices, s_ble, s_ctx, 0, MS);
        CreateLink(5, 8, ci, s_bleDevices, s_ble, s_ctx, 2, MS);
    });

    // Route discovery for both flows
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(s_sim.srcNode)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        s_sim.srcNode, s_sim.dstNode, {1.0, 1.5, 2.5});
    auto flow2App = DynamicCast<BleNode>(s_nodes.Get(s_flow2Src)->GetApplication(0));
    flow2App->GetRoutingManager().ScheduleDiscoveryWithRetries(
        s_flow2Src, s_flow2Dst, {1.0, 1.5, 2.5});

    // Flow 1: source on N0
    srcApp->ScheduleSourceWithRouteWait(dataStartTime);

    // Flow 2: extra flow on N6
    flow2App->AddFlow(s_flow2Src, s_flow2Dst, s_sim.sourceInterval,
                      dataStartTime + flow2StartDelay);

    std::cout << "[suite3] clmMax=" << clmMaxArg
              << "  biriBiri=" << s_ble.biriBiri
              << "  CI=" << (ci * 1.25) << "ms\n";
    std::cout << "[suite3] Flow2 starts at t=" << (dataStartTime + flow2StartDelay) << "s\n";

    Simulator::Stop(Seconds(s_sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // ── Results ──────────────────────────────────────────────────────────
    double dataDurS = std::max(0.01, s_sim.simTime - dataStartTime);
    uint32_t tx1 = (s_ctx->sduSentCount > 0)
                   ? s_ctx->sduSentCount : s_ctx->sourceSeq;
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
    std::cout << "  Flow1 (N" << s_sim.srcNode << "->N" << s_sim.dstNode << ")"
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
              << " src=" << s_sim.srcNode << " dst=" << s_sim.dstNode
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
