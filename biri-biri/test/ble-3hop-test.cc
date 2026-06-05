// ble-3hop-test.cc — 3-hop linear chain: max throughput + OWD at CI=7.5ms
//
// Topology:  N0(0,0) -- N1(10,0) -- N2(20,0) -- N3(30,0)
//            Source      Relay        Relay       Destination
//
// Uses AOMDV routing with deterministic link creation (no dynamic discovery).
// Measures: throughput (kbps), OWD (ms), PDR (%).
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
// Phase 6f: AomdvAdapter.h include removed — Phase 3c migrated to
// per-node BleNode wiring; zero remaining users in this TU.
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
static double   s_simTime      = 30.0;
static uint32_t s_ciUnits      = 6;
static uint32_t s_packetSize   = 200;

// Phase 6g: legacy Handle* stubs deleted. Pre-6g, BleNode.h's legacy
// dispatch branch referenced HandleAodvRreq/Rrep/Rerr/Data/CiReduce +
// HandleDsrRreq/Rrep/Data; the branch (and its references) were deleted
// in Phase 6g, so the empty stubs are no longer needed.

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// (s_engine, InitEngine, AomdvAdapter::MakeEngineCallbacks dispatch
// removed in Phase 3c.5 — replaced by the per-node engine owned by
// BleNode. CreditSourceTick now talks to the engine via
// BleNode::GetInstance(src)->GetRoutingManager().)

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

// ── Credit-based saturating source ───────────────────────────────────────
static uint32_t s_creditLimit = 6;

static void CreditSourceTick()
{
    if (Simulator::Now().GetSeconds() >= s_simTime - 2.0) return;

    auto* srcNode = BleNode::GetInstance(s_sim.srcNode);
    if (!srcNode) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTick);
        return;
    }
    auto& rm = srcNode->GetRoutingManager();
    if (!rm.GetCallbacks().hasRoute ||
        !rm.GetCallbacks().hasRoute(s_sim.srcNode, s_sim.dstNode)) {
        Simulator::Schedule(MilliSeconds(100), &CreditSourceTick);
        return;
    }
    uint32_t nextHop = rm.GetCallbacks().getNextHop
                         ? rm.GetCallbacks().getNextHop(s_sim.srcNode, s_sim.dstNode)
                         : UINT32_MAX;
    if (nextHop == UINT32_MAX) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTick);
        return;
    }
    Ptr<BleNetDevice> dev = DynamicCast<BleNetDevice>(s_bleDevices.Get(s_sim.srcNode));
    Mac16Address nhAddr = Mac16Address::ConvertFrom(s_bleDevices.Get(nextHop)->GetAddress());
    Ptr<BleLinkManager> lm = dev->GetBBManager()->GetLinkManager(nhAddr);
    if (!lm) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTick);
        return;
    }

    uint32_t qDepth = lm->GetQueue()->GetCurrentSize().GetValue();
    if (qDepth >= s_creditLimit) {
        Simulator::Schedule(MicroSeconds(s_ciUnits * 1250), &CreditSourceTick);
        return;
    }

    Ptr<Packet> payload = Create<Packet>(s_packetSize + s_sim.gattOverhead);
    uint32_t seq = s_ctx->sourceSeq++;
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    s_ctx->sduSentCount++;
    rm.SendData(s_sim.srcNode, s_sim.dstNode, seq, payload, nowUs);
    Simulator::ScheduleNow(&CreditSourceTick);
}

int main(int argc, char* argv[])
{
    uint32_t ciUnits     = 6;
    uint32_t simTimeSec  = 30;
    uint32_t pktSz       = 200;
    double   srcIntMs    = 7.5;
    bool     saturate    = false;
    uint32_t queueCredits = 6;
    uint32_t maxPeers    = 2;

    CommandLine cmd(__FILE__);
    cmd.AddValue("ci",        "CI in 1.25ms units (default 6 = 7.5ms)", ciUnits);
    cmd.AddValue("simTime",   "Simulation time (seconds)", simTimeSec);
    cmd.AddValue("pktSize",   "Data payload bytes", pktSz);
    cmd.AddValue("srcIntMs",  "Source interval ms (0=credit-based saturating)", srcIntMs);
    cmd.AddValue("saturate",  "Credit-based saturating: fill queue up to queueCredits", saturate);
    cmd.AddValue("credits",   "Queue credit limit for saturating mode (default 6)", queueCredits);
    cmd.AddValue("maxPeers",  "Max connections per node (determines slot width)", maxPeers);
    cmd.Parse(argc, argv);

    if (saturate) srcIntMs = 0;
    s_creditLimit = queueCredits;

    // ── BleConfig ────────────────────────────────────────────────────────
    s_ble.connIntervalUnits = ciUnits;
    s_ble.maxConn           = maxPeers;
    s_ble.noLoss            = true;
    s_ble.phyMode           = 2;

    uint32_t ciUs = ciUnits * 1250;
    uint32_t slotStep = (ciUs / maxPeers / 1250) * 1250;
    if (slotStep < 1500) {
        std::cerr << "INFEASIBLE: slotStep=" << slotStep
                  << "us < 1500us (ci=" << ciUnits << " maxPeers=" << maxPeers << ")\n";
        return 1;
    }
    s_ble.txWindowMs = (slotStep - 250) / 1000.0;

    // ── SimConfig ────────────────────────────────────────────────────────
    s_sim.nNodes        = 4;
    s_sim.simTime       = static_cast<double>(simTimeSec);
    s_sim.packetSize    = pktSz;
    s_sim.ttl           = 5;
    s_sim.routingMode   = static_cast<uint32_t>(RoutingMode::AOMDV);
    s_sim.dataStartTime = 4.0;
    s_sim.linkRange     = 12.0;
    s_sim.srcNode       = 0;
    s_sim.dstNode       = 3;

    // ── SimContext ───────────────────────────────────────────────────────
    s_ctx = std::make_shared<SimContext>();
    s_ctx->perPktDeliveryHook = DeliveryHook;
    s_ctx->AllocNodeVectors(s_sim.nNodes);
    s_simTime    = s_sim.simTime;
    s_ciUnits    = ciUnits;
    s_packetSize = pktSz;

    if (srcIntMs > 0)
        s_sim.sourceInterval = MicroSeconds(static_cast<uint64_t>(srcIntMs * 1000.0));
    else
        s_sim.sourceInterval = MicroSeconds(100);

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Create nodes ─────────────────────────────────────────────────────
    s_nodes.Create(s_sim.nNodes);
    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(s_nodes);
    for (uint32_t i = 0; i < s_sim.nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(i * 10.0, 0, 0));

    // ── Install BLE (2M PHY) ─────────────────────────────────────────────
    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(BlePhy::PHY_2M));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < s_sim.nNodes; ++i)
        DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->SetMtu(600);
    PacketSocketHelper packetSocket;
    packetSocket.Install(s_nodes);

    InstallBleNodes(s_ble, s_sim);

    // ── Create links (deterministic linear chain) ─────────────────────────
    uint32_t ms = maxPeers;
    Simulator::Schedule(MilliSeconds(200), [ms]() {
        CreateLink(0, 1, s_ble.connIntervalUnits, s_bleDevices, s_ble, s_ctx, 0, ms);
        CreateLink(1, 2, s_ble.connIntervalUnits, s_bleDevices, s_ble, s_ctx, 1, ms);
        CreateLink(2, 3, s_ble.connIntervalUnits, s_bleDevices, s_ble, s_ctx, 0, ms);
    });

    // ── Route discovery ──────────────────────────────────────────────────
    auto srcApp = DynamicCast<BleNode>(s_nodes.Get(0)->GetApplication(0));
    srcApp->GetRoutingManager().ScheduleDiscoveryWithRetries(0, 3, {1.0, 1.5, 2.5});

    // ── Schedule data ────────────────────────────────────────────────────
    if (srcIntMs <= 0)
        Simulator::Schedule(Seconds(s_sim.dataStartTime), &CreditSourceTick);
    else
        srcApp->ScheduleSourceWithRouteWait(s_sim.dataStartTime);

    // ── Print config ─────────────────────────────────────────────────────
    double ciMs = ciUnits * 1.25;
    std::cout << "\n=== BLE 3-Hop Test: CI=" << ciMs << "ms ===\n";
    std::cout << "Topology: N0 -- N1 -- N2 -- N3 (10m spacing)\n";
    std::cout << "Routing: AOMDV | PHY: 2M | noLoss: true\n";
    std::cout << "Payload: " << pktSz << "B + 7B GATT + 26B AOMDV + 8B MAC = "
              << (pktSz + 41) << "B total\n";
    std::cout << "Source interval: " << srcIntMs << " ms ("
              << (srcIntMs > 0 ? 1000.0/srcIntMs : 0) << " pkt/s)\n";
    std::cout << "TX window: " << s_ble.txWindowMs << " ms | maxSlots: " << maxPeers << "\n";
    std::cout << "Expected capacity per hop: 1 pkt/CI = "
              << (1.0 / (ciMs/1000.0)) << " pkt/s = "
              << (pktSz * 8.0 / (ciMs/1000.0) / 1000.0) << " kbps\n\n";

    // ── Run ──────────────────────────────────────────────────────────────
    Simulator::Stop(Seconds(s_sim.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // ── Results ──────────────────────────────────────────────────────────
    double dataDurS = std::max(0.01, s_sim.simTime - s_sim.dataStartTime - 2.0);
    double bitrateKbps = static_cast<double>(s_delivered)
                       * pktSz * 8.0 / 1000.0 / dataDurS;
    uint32_t sent = (s_ctx->sduSentCount > 0)
                    ? s_ctx->sduSentCount : s_ctx->sourceSeq;
    double pdr = (sent > 0) ? 100.0 * s_delivered / sent : 0.0;
    double avgOwdMs = (s_delivered > 0)
                    ? s_latencySumUs / s_delivered / 1000.0 : 0.0;

    std::cout << "\n=== RESULTS ===\n";
    std::cout << "  CI            : " << ciMs << " ms\n";
    std::cout << "  Hops          : 3\n";
    std::cout << "  Pkts sent     : " << sent << "\n";
    std::cout << "  Pkts delivered: " << s_delivered << "\n";
    std::cout << "  PDR           : " << std::fixed << std::setprecision(1) << pdr << "%\n";
    std::cout << "  Throughput    : " << std::setprecision(1) << bitrateKbps << " kbps\n";
    std::cout << "  Avg OWD       : " << std::setprecision(2) << avgOwdMs << " ms\n";
    std::cout << "  BLE txWinSkip : " << s_ctx->nodeTxWinSkip[0] << " / "
              << s_ctx->nodeTxWinSkip[1] << " / " << s_ctx->nodeTxWinSkip[2] << " / "
              << s_ctx->nodeTxWinSkip[3] << "\n";
    BleLinkManager::PrintCeDiag();
    std::cout << "===============\n";

    BleNode::ClearRegistry();
    return 0;
}
