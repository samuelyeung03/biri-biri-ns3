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

static uint64_t s_delivered    = 0;
static uint64_t s_latencySumUs = 0;

// Phase 6g: legacy Handle* stubs deleted along with BleNode.h's legacy
// dispatch branch.

// Now include BleNode.h
#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// (s_engine, InitEngine, MakeEngineCallbacks dispatch removed in
// Phase 3c.2 — replaced by the per-node engine owned by BleNode.)

static void DeliveryHook(uint32_t nodeId, uint32_t, uint32_t, uint64_t owdUs, uint8_t)
{
    if (nodeId == s_sim.dstNode) { s_delivered++; s_latencySumUs += owdUs; }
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
    s_sim.sourceInterval = MilliSeconds(std::max(50.0, globalCi * 1.25 * 2.5));

    s_ble.connIntervalUnits = globalCi;
    s_ble.noLoss            = true;
    s_ble.txWindowMs        = 2.5;
    s_ble.maxConn           = 2;
    s_ble.biriBiri          = biriBiri;
    s_ble.bgCiMult          = 0.0;

    s_sim.nNodes        = 4;
    s_sim.simTime       = static_cast<double>(simTimeSec);
    s_sim.packetSize    = pktSz;
    s_sim.ttl           = 5;
    s_sim.routingMode   = static_cast<uint32_t>(RoutingMode::AOMDV);
    s_sim.dataStartTime = dataStartTime;
    s_sim.srcNode       = 0;
    s_sim.dstNode       = 3;

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(s_sim.nNodes);

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    s_nodes.Create(s_sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    for (uint32_t i = 0; i < s_sim.nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(i * 10.0, 0, 0));

    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < s_sim.nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);

    InstallBleNodes(s_ble, s_sim);

    std::cout << "[suite2] globalCi=" << ciMs << "ms"
              << "  biriBiri=" << biriBiri
              << "  dataStartTime=" << dataStartTime << "s\n";

    Simulator::Schedule(MilliSeconds(200), []() {
        CreateLink(0, 1, s_ble.connIntervalUnits, s_bleDevices, s_ble, s_ctx, 0, 2);
        CreateLink(1, 2, s_ble.connIntervalUnits, s_bleDevices, s_ble, s_ctx, 1, 2);
        CreateLink(2, 3, s_ble.connIntervalUnits, s_bleDevices, s_ble, s_ctx, 0, 2);
    });

    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(0)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        0, 3, {1.0, 1.5, 2.5});
    srcApp->ScheduleSourceWithRouteWait(dataStartTime);

    double expectedOwd = ciMs * 1.3;
    std::cout << "[suite2] Formula: CI=" << ciMs << "ms"
              << "  hops=3  expected_OWD~" << expectedOwd << "ms (CI*1.3)\n";

    Simulator::Stop(Seconds(s_sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    uint32_t sent = (s_ctx->sduSentCount > 0)
                    ? s_ctx->sduSentCount : s_ctx->sourceSeq;
    double pdr = (sent > 0) ? (100.0 * s_delivered / sent) : 0.0;
    double avgOwdMs = (s_delivered > 0)
                    ? s_latencySumUs / s_delivered / 1000.0 : 0.0;

    std::string label = "Suite2_CI_" + std::to_string((int)(ciMs * 10) / 10)
                      + "ms" + (biriBiri ? "_Biribiri" : "");

    std::cout << "\n[suite2] Per-hop relay stats:\n";
    for (uint32_t i = 0; i < s_sim.nNodes; ++i)
        std::cout << "  N" << i << " skip=" << s_ctx->nodeTxWinSkip[i] << "\n";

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
