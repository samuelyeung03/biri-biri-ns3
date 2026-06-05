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

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// (s_engine, InitEngine, MakeEngineCallbacks dispatch removed in
// Phase 3c.4 — replaced by the per-node engine owned by BleNode.)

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

    s_sim.sourceInterval = MilliSeconds(5.0);

    s_ble.connIntervalUnits = dataCi;
    s_ble.noLoss            = true;
    s_ble.txWindowMs        = 2.5;
    s_ble.maxConn           = numBgPeers + 2;
    s_ble.biriBiri          = biriBiri;
    s_ble.bgCiMult          = 0.0;

    s_sim.nNodes        = nNodes;
    s_sim.simTime       = static_cast<double>(simTimeSec);
    s_sim.packetSize    = pktSz;
    s_sim.ttl           = 4;
    s_sim.routingMode   = static_cast<uint32_t>(RoutingMode::AOMDV);
    s_sim.dataStartTime = dataStartTime;
    s_sim.srcNode       = 0;
    s_sim.dstNode       = 2;

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(nNodes);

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

    InstallBleNodes(s_ble, s_sim);

    const uint32_t maxConnsN1 = numBgPeers + 2;
    const uint32_t MS = maxConnsN1 + 1;
    const uint32_t maxSlotsAudio = std::max(
        2u, std::min(MS,
             static_cast<uint32_t>(dataCi * 1250u /
                 (static_cast<uint32_t>(s_ble.txWindowMs * 1000.0) + 1))));

    std::cout << "[suite4] numBgPeers=" << numBgPeers
              << "  dataCi=" << (dataCi * 1.25) << "ms"
              << "  bgCi=" << (bgCi * 1.25) << "ms"
              << "  biriBiri=" << biriBiri
              << "  maxSlotsAudio=" << maxSlotsAudio
              << "  MS=" << MS << "\n";

    Simulator::Schedule(MilliSeconds(200), [maxSlotsAudio, MS, dataCi, bgCi, numBgPeers]() {
        CreateLink(0, 1, dataCi, s_bleDevices, s_ble, s_ctx, 0, maxSlotsAudio);
        CreateLink(1, 2, dataCi, s_bleDevices, s_ble, s_ctx, 1, maxSlotsAudio);
        for (uint32_t k = 0; k < numBgPeers; ++k)
            CreateLink(1, 3 + k, bgCi, s_bleDevices, s_ble, s_ctx, 2 + k, MS);
    });

    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(0)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(0, 2, {0.5, 1.0, 1.5});
    srcApp->ScheduleSourceWithRouteWait(dataStartTime);

    Simulator::Stop(Seconds(s_sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // ── Results ──────────────────────────────────────────────────────────
    double dataDurS = std::max(0.01, s_sim.simTime - dataStartTime);
    double bitrateKbps = static_cast<double>(s_delivered) * pktSz * 8.0 / 1000.0 / dataDurS;
    uint64_t n1Skip = s_ctx->nodeTxWinSkip[1];
    uint64_t n1Drop = s_ctx->nodeBleMacTxDrop[1];

    std::cout << "\n[suite4] Throughput Ceiling Results:\n";
    std::cout << "  numBgPeers    : " << numBgPeers << "\n";
    std::cout << "  RunType       : " << (biriBiri ? "Biribiri" : "Standard") << "\n";
    std::cout << "  data_CI       : " << (dataCi * 1.25) << " ms\n";
    std::cout << "  bg_CI         : " << (bgCi * 1.25) << " ms\n";
    std::cout << "  pkts_tx       : " << s_ctx->sourceSeq << "\n";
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
              << " pkts_tx=" << s_ctx->sourceSeq
              << " pkts_rx=" << s_delivered
              << " n1_skip=" << n1Skip
              << " n1_drop=" << n1Drop << "\n";

    std::cout << "RESULT label=" << label
              << " sent=" << s_ctx->sourceSeq
              << " delivered=" << s_delivered
              << " PDR=" << std::setprecision(1)
              << (s_ctx->sourceSeq > 0 ? 100.0 * s_delivered / s_ctx->sourceSeq : 0.0) << "%\n";

    BleNode::ClearRegistry();
    return 0;
}
