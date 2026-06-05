// ble-topo-test.cc — BLE mesh topology comparison test
//
// Topologies:
//   chain   : Linear N-hop chain (N0 — N1 — ... — N_H)
//   star    : Center relay with N spokes (N1 → N0 → N2)
//   grid    : 3×3 grid with 2 diagonal flows (N0→N8, N6→N2)
//   diamond : 2 parallel 2-hop paths (N0 → N1/N2 → N3)
//
// Usage:
//   ./ns3 run "ble-topo-test --topo=chain --hops=3"
//   ./ns3 run "ble-topo-test --topo=star --spokes=3"
//   ./ns3 run "ble-topo-test --topo=grid"
//   ./ns3 run "ble-topo-test --topo=diamond"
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
// Phase 6f: AomdvAdapter.h include removed — declared the legacy
// AodvEngine adapter that pre-3c suites used to bridge
// SetRoutingCallbacks. Phase 3c migrated to per-node BleNode wiring;
// zero remaining users in this TU.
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

static uint32_t s_flow2Src = 0;
static uint32_t s_flow2Dst = 0;
static uint64_t s_flow1Delivered = 0;
static uint64_t s_flow1LatencyUs = 0;
static uint64_t s_flow2Delivered = 0;
static uint64_t s_flow2LatencyUs = 0;

// Phase 6g: legacy Handle* stubs deleted along with BleNode.h's legacy
// dispatch branch.

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// (s_engine, InitEngine, AomdvAdapter::MakeEngineCallbacks dispatch
// removed in Phase 3c.6 — replaced by the per-node engine owned by
// BleNode.)

static void DeliveryHook(uint32_t nodeId, uint32_t, uint32_t, uint64_t owdUs, uint8_t)
{
    if (nodeId == s_sim.dstNode) {
        s_flow1Delivered++;
        s_flow1LatencyUs += owdUs;
    } else if (s_flow2Dst > 0 && nodeId == s_flow2Dst) {
        s_flow2Delivered++;
        s_flow2LatencyUs += owdUs;
    }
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

// ── Setup helpers ────────────────────────────────────────────────────────

static void SetupBle(const BleConfig& ble, const SimConfig& sim)
{
    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < sim.nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);
}

static void SetupChain(uint32_t hops, uint32_t ciUnits,
                       const BleConfig& ble, const SimConfig& sim)
{
    s_nodes.Create(sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    for (uint32_t i = 0; i < sim.nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(i * 10.0, 0, 0));
    SetupBle(ble, sim);
    InstallBleNodes(ble, sim);
    const uint32_t MS = 3;
    Simulator::Schedule(MilliSeconds(200), [hops, ciUnits, MS, &ble]() {
        for (uint32_t i = 0; i < hops; ++i)
            CreateLink(i, i + 1, ciUnits, s_bleDevices, ble, s_ctx, i % 2, MS);
    });
}

static void SetupStar(uint32_t spokes, uint32_t& ciUnits,
                      const BleConfig& ble, const SimConfig& sim)
{
    if (spokes > 3 && ciUnits < 12) {
        std::cout << "[WARN] Star with " << spokes << " spokes requires CI>=15ms. "
                  << "Overriding to 15ms.\n";
        ciUnits = 12;
    }
    s_nodes.Create(sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    s_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    for (uint32_t k = 0; k < spokes; ++k) {
        double angle = 2.0 * M_PI * k / spokes;
        s_nodes.Get(1 + k)->GetObject<MobilityModel>()->SetPosition(
            Vector(10.0 * std::cos(angle), 10.0 * std::sin(angle), 0));
    }
    SetupBle(ble, sim);
    InstallBleNodes(ble, sim);
    const uint32_t MS = spokes + 1;
    Simulator::Schedule(MilliSeconds(200), [spokes, ciUnits, MS, &ble]() {
        for (uint32_t k = 0; k < spokes; ++k)
            CreateLink(0, 1 + k, ciUnits, s_bleDevices, ble, s_ctx, k, MS);
    });
}

static void SetupGrid(uint32_t& ciUnits,
                      const BleConfig& ble, const SimConfig& sim)
{
    if (ciUnits < 12) {
        std::cout << "[WARN] Grid interior nodes have 4 connections, requires CI>=15ms. "
                  << "Overriding to 15ms.\n";
        ciUnits = 12;
    }
    s_nodes.Create(sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t col = 0; col < 3; ++col)
            s_nodes.Get(row * 3 + col)->GetObject<MobilityModel>()->SetPosition(
                Vector(col * 10.0, row * 10.0, 0));
    SetupBle(ble, sim);
    InstallBleNodes(ble, sim);
    const uint32_t MS = 5;
    Simulator::Schedule(MilliSeconds(200), [ciUnits, MS, &ble]() {
        for (uint32_t row = 0; row < 3; ++row) {
            CreateLink(row*3+0, row*3+1, ciUnits, s_bleDevices, ble, s_ctx, 0, MS);
            CreateLink(row*3+1, row*3+2, ciUnits, s_bleDevices, ble, s_ctx, 1, MS);
        }
        for (uint32_t col = 0; col < 3; ++col) {
            CreateLink(0*3+col, 1*3+col, ciUnits, s_bleDevices, ble, s_ctx, 2, MS);
            CreateLink(1*3+col, 2*3+col, ciUnits, s_bleDevices, ble, s_ctx, 3, MS);
        }
    });
}

static void SetupDiamond(uint32_t ciUnits,
                         const BleConfig& ble, const SimConfig& sim)
{
    s_nodes.Create(sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    s_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector( 0,  5, 0));
    s_nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(10,  0, 0));
    s_nodes.Get(2)->GetObject<MobilityModel>()->SetPosition(Vector(10, 10, 0));
    s_nodes.Get(3)->GetObject<MobilityModel>()->SetPosition(Vector(20,  5, 0));
    SetupBle(ble, sim);
    InstallBleNodes(ble, sim);
    const uint32_t MS = 3;
    Simulator::Schedule(MilliSeconds(200), [ciUnits, MS, &ble]() {
        CreateLink(0, 1, ciUnits, s_bleDevices, ble, s_ctx, 0, MS);
        CreateLink(0, 2, ciUnits, s_bleDevices, ble, s_ctx, 1, MS);
        CreateLink(1, 3, ciUnits, s_bleDevices, ble, s_ctx, 1, MS);
        CreateLink(2, 3, ciUnits, s_bleDevices, ble, s_ctx, 0, MS);
    });
}

// ── main ─────────────────────────────────────────────────────────────────
int main(int argc, char* argv[])
{
    std::string topo   = "chain";
    uint32_t hops      = 3;
    uint32_t spokes    = 3;
    uint32_t ciUnits   = 6;
    uint32_t simTimeSec = 30;
    double   srcIntMs  = 7.5;
    uint32_t pktSz     = 200;
    uint32_t clmMax    = 0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("topo",     "Topology: chain, star, grid, diamond", topo);
    cmd.AddValue("hops",     "Hop count for chain topology (2-6)", hops);
    cmd.AddValue("spokes",   "Spoke count for star topology (2-6)", spokes);
    cmd.AddValue("ci",       "CI in 1.25ms units (6=7.5ms, 12=15ms)", ciUnits);
    cmd.AddValue("simTime",  "Simulation time (seconds)", simTimeSec);
    cmd.AddValue("srcIntMs", "Source interval ms", srcIntMs);
    cmd.AddValue("pktSize",  "Payload bytes", pktSz);
    cmd.AddValue("clmMax",   "CLM max flows per relay (0=disabled)", clmMax);
    cmd.Parse(argc, argv);

    uint32_t nNodes = 0;
    if (topo == "chain")        nNodes = hops + 1;
    else if (topo == "star")    nNodes = 1 + spokes;
    else if (topo == "grid")    nNodes = 9;
    else if (topo == "diamond") nNodes = 4;
    else { std::cerr << "Unknown topology: " << topo << "\n"; return 1; }

    s_ble.connIntervalUnits = ciUnits;
    s_ble.noLoss            = true;
    s_ble.txWindowMs        = 2.0;

    s_sim.nNodes        = nNodes;
    s_sim.simTime       = static_cast<double>(simTimeSec);
    s_sim.packetSize    = pktSz;
    s_sim.ttl           = 10;
    s_sim.routingMode   = static_cast<uint32_t>(RoutingMode::AOMDV);
    s_sim.dataStartTime = 4.0;
    s_sim.linkRange     = 12.0;

    // Topology-specific src/dst/maxPeers
    uint32_t maxPeers = 2;
    uint32_t srcNode = 0, dstNode = 0;
    if (topo == "chain") {
        srcNode = 0; dstNode = hops; maxPeers = 2;
    } else if (topo == "star") {
        srcNode = 1; dstNode = 2; maxPeers = spokes;
    } else if (topo == "grid") {
        srcNode = 0; dstNode = 8; maxPeers = 4;
        s_flow2Src = 6; s_flow2Dst = 2;
    } else if (topo == "diamond") {
        srcNode = 0; dstNode = 3; maxPeers = 2;
    }
    s_ble.maxConn = maxPeers;
    s_sim.srcNode = srcNode;
    s_sim.dstNode = dstNode;
    s_sim.sourceInterval = (srcIntMs > 0) ? MicroSeconds(static_cast<uint64_t>(srcIntMs * 1000.0))
                                          : MilliSeconds(0);

    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(nNodes);

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    if (topo == "chain")        SetupChain(hops, ciUnits, s_ble, s_sim);
    else if (topo == "star")    SetupStar(spokes, ciUnits, s_ble, s_sim);
    else if (topo == "grid")    SetupGrid(ciUnits, s_ble, s_sim);
    else if (topo == "diamond") SetupDiamond(ciUnits, s_ble, s_sim);

    double ciMs = ciUnits * 1.25;

    // Route discovery
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(srcNode)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
        srcNode, dstNode, {1.0, 1.5, 2.5});
    if (s_flow2Dst > 0 && s_flow2Dst != dstNode) {
        srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(
            s_flow2Src, s_flow2Dst, {1.0, 1.5, 2.5});
    }

    // Schedule data
    srcApp->ScheduleSourceWithRouteWait(s_sim.dataStartTime);
    if (topo == "grid") {
        srcApp->AddFlow(s_flow2Src, s_flow2Dst,
                        s_sim.sourceInterval, s_sim.dataStartTime + 0.5);
    }

    // Print config
    std::cout << "\n=== BLE Topology Test: " << topo << " ===\n";
    std::cout << "CI=" << ciMs << "ms | Nodes=" << nNodes
              << " | src=" << srcNode << " dst=" << dstNode << "\n";
    if (topo == "grid")
        std::cout << "Flow2: N" << s_flow2Src << " → N" << s_flow2Dst << "\n";
    std::cout << "Source interval: " << srcIntMs << " ms | Payload: "
              << pktSz << "B\n";
    std::cout << "TX window: " << s_ble.txWindowMs << "ms | CLM: "
              << (clmMax > 0 ? std::to_string(clmMax) : "off") << "\n\n";

    // Run
    Simulator::Stop(Seconds(s_sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // Results
    double dataDurS = std::max(0.01, s_sim.simTime - s_sim.dataStartTime - 2.0);
    uint32_t sent = (s_ctx->sduSentCount > 0)
                    ? s_ctx->sduSentCount : s_ctx->sourceSeq;
    double f1Tput = s_flow1Delivered * pktSz * 8.0 / 1000.0 / dataDurS;
    double f1Owd  = (s_flow1Delivered > 0)
                    ? s_flow1LatencyUs / s_flow1Delivered / 1000.0 : 0;
    double f1Pdr  = (sent > 0) ? 100.0 * s_flow1Delivered / sent : 0;

    std::cout << "\n=== RESULTS: " << topo << " ===\n";
    std::cout << "  Flow1 (N" << srcNode << "→N" << dstNode << "):\n";
    std::cout << "    Pkts sent     : " << sent << "\n";
    std::cout << "    Pkts delivered: " << s_flow1Delivered << "\n";
    std::cout << "    PDR           : " << std::fixed
              << std::setprecision(1) << f1Pdr << "%\n";
    std::cout << "    Throughput    : " << std::setprecision(1)
              << f1Tput << " kbps\n";
    std::cout << "    Avg OWD       : " << std::setprecision(2)
              << f1Owd << " ms\n";

    if (topo == "grid") {
        auto& flowStats = srcApp->GetFlowStats();
        uint32_t f2Seq = flowStats.empty() ? 0 : flowStats[0].seq;
        if (f2Seq > 0) {
            double f2Tput = s_flow2Delivered * pktSz * 8.0 / 1000.0 / dataDurS;
            double f2Owd  = (s_flow2Delivered > 0)
                            ? s_flow2LatencyUs / s_flow2Delivered / 1000.0 : 0;
            double f2Pdr  = 100.0 * s_flow2Delivered / f2Seq;
            std::cout << "  Flow2 (N" << s_flow2Src << "→N" << s_flow2Dst << "):\n";
            std::cout << "    Pkts sent     : " << f2Seq << "\n";
            std::cout << "    Pkts delivered: " << s_flow2Delivered << "\n";
            std::cout << "    PDR           : " << std::setprecision(1) << f2Pdr << "%\n";
            std::cout << "    Throughput    : " << std::setprecision(1) << f2Tput << " kbps\n";
            std::cout << "    Avg OWD       : " << std::setprecision(2) << f2Owd << " ms\n";
        }
    }

    std::cout << "  txWinSkip     :";
    for (uint32_t i = 0; i < nNodes; ++i)
        std::cout << " N" << i << "=" << s_ctx->nodeTxWinSkip[i];
    std::cout << "\n=================\n";

    BleNode::ClearRegistry();
    return 0;
}
