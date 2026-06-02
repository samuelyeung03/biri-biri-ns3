#pragma once
#include <string>
#include <limits>
#include <vector>
#include <memory>
#include "ns3/mobility-helper.h"
#include "ns3/rng-seed-manager.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-hci-helper.h"
#include "ns3/ble-advertising-manager.h"
#include "ns3/packet-socket-helper.h"
#include "../src/model/BleConfig.h"
#include "../src/model/SimConfig.h"
#include "../src/model/SimContext.h"
#include "../src/mesh/BleNode.h"
#include "SuiteHelpers.h"
#include "RunResult.h"

// Topology selection.
enum class LinkTopology { DYNAMIC, LINEAR };

// ── Node placement helpers (moved from ConnectionManager) ─────────────────
// These are test infrastructure, not node behavior.

static void PlaceNodes(const SimConfig& sim, const ns3::NodeContainer& nodes)
{
    using namespace ns3;
    if (sim.nNodes > 2)
    {
        MobilityHelper mob;
        auto posAlloc = CreateObject<RandomRectanglePositionAllocator>();
        posAlloc->SetAttribute("X", StringValue(
            "ns3::UniformRandomVariable[Min=10|Max=" +
            std::to_string(sim.areaSize - 10) + "]"));
        posAlloc->SetAttribute("Y", StringValue(
            "ns3::UniformRandomVariable[Min=10|Max=" +
            std::to_string(sim.areaSize - 10) + "]"));
        posAlloc->AssignStreams(100 + RngSeedManager::GetRun());
        mob.SetPositionAllocator(posAlloc);
        mob.SetMobilityModel("ns3::ConstantPositionMobilityModel");
        NodeContainer relays;
        for (uint32_t i = 1; i < sim.nNodes - 1; ++i)
            relays.Add(nodes.Get(i));
        mob.Install(relays);
    }
    SuiteSetPosition(0,              0.0,              0.0);
    SuiteSetPosition(sim.nNodes - 1, sim.areaSize - 1, sim.areaSize - 1);
}

static void CreateLinearLinks(uint32_t nHops, uint32_t ciUnits = 24)
{
    ns3::Simulator::Schedule(ns3::MilliSeconds(200), [nHops, ciUnits]() {
        for (uint32_t i = 0; i < nHops; ++i)
            CreateBleLink(i, i + 1, ciUnits, i, 6);
    });
}

// ── ResetSimulation ───────────────────────────────────────────────────────

static void ResetSimulation(std::shared_ptr<SimContext> ctx)
{
    BleNode::ClearRegistry();
    ns3::BleAdvertisingManager::GetInstance().Reset();

    g_nodes      = ns3::NodeContainer();
    g_bleDevices = ns3::NetDeviceContainer();
    g_rxSockets.clear();

    // Phase 6f: legacy g_*-state vector clears (g_aodvTable, g_seenCache,
    // g_aodvOwnSeq, g_aodvRreqId, ...) removed. After 6e flipped
    // useLegacyDispatch=false the legacy free functions in my-ble-test.cc
    // (HandleAodv*, AodvSendRreq, etc.) became unreached; their state
    // vectors have no live readers in the suite.cc cluster. SimContext
    // (ctx) is the live source-of-truth for all per-run counters.
    //
    // g_sourceSeq / g_sduSentCount kept: BleNode.h's
    // BLE_LEGACY_MIRROR_GLOBALS-gated mirror writes still write them
    // (suite.cc TU defines that macro), and SuiteConclusion reads
    // g_sduSentCount.
    g_sourceSeq            = 0;
    g_sduSentCount         = 0;
    g_sourceInterval = ns3::MilliSeconds(100);
    g_anim = nullptr;

    // Reset SimContext.
    if (ctx) ctx->Reset();
}

// ── FloodTest ─────────────────────────────────────────────────────────────

class FloodTest
{
public:
    static void Run(const BleConfig& ble,
                    const SimConfig& sim,
                    const std::string& label,
                    LinkTopology topology = LinkTopology::DYNAMIC);
};

inline void FloodTest::Run(const BleConfig& ble,
                            const SimConfig& sim,
                            const std::string& label,
                            LinkTopology topology)
{
    using namespace ns3;

    // ── Legacy globals (still needed by AODV/DSR routing helpers) ────────
    g_nNodes        = sim.nNodes;
    g_srcNode       = 0;
    g_dstNode       = sim.nNodes - 1;
    g_simTime       = sim.simTime;
    g_packetSize    = sim.packetSize;
    g_ttl           = sim.ttl;
    g_linkRange     = sim.linkRange;
    g_maxPeers      = ble.maxConn;
    g_relayMove     = sim.relayMove;
    g_speedMin      = sim.speedMin;
    g_speedMax      = sim.speedMax;
    g_areaSize      = sim.areaSize;
    g_noLoss        = ble.noLoss;
    g_dataStartTime = sim.dataStartTime;
    g_nbConnInterval  = ble.connIntervalUnits;
    g_txWindowMs      = ble.txWindowMs;
    g_postRouteCiUnits = ble.postRouteCiUnits;  // highway packet CI (0 = disabled)

    static uint32_t s_runId = 0;
    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(sim.rngRun > 0 ? sim.rngRun : ++s_runId);

    // ── Shared SimContext ─────────────────────────────────────────────────
    auto ctx = std::make_shared<SimContext>();

    // ── Node creation ─────────────────────────────────────────────────────
    g_nodes.Create(sim.nNodes);
    SuiteAllocVectors();

    // ── Mobility ──────────────────────────────────────────────────────────
    if (topology == LinkTopology::LINEAR)
    {
        for (uint32_t i = 0; i < sim.nNodes; ++i)
            SuiteSetPosition(i, static_cast<double>(i) * 40.0, 0.0);
    }
    else
    {
        PlaceNodes(sim, g_nodes);
    }

    // ── Routing mode ──────────────────────────────────────────────────────
    SuiteSetRouting(sim.routingMode);

    // ── BLE devices ───────────────────────────────────────────────────────
    if (ble.noLoss)
        Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(ble.mtu));
    BleHelper bleHelper;
    g_bleDevices = bleHelper.Install(g_nodes);
    PacketSocketHelper psh;
    psh.Install(g_nodes);

    // ── HCI layer (DYNAMIC only) ──────────────────────────────────────────
    std::vector<Ptr<BleHciHost>> hciHosts;
    if (topology == LinkTopology::DYNAMIC)
        hciHosts = BleHciHelper::Install(g_bleDevices);

    // ── Install one BleNode per node ──────────────────────────────────────
    // Phase 6g: per-node engine dispatch is universal; useLegacyDispatch
    // flag deleted. BleNode::CreateRoutingEngine wires RoutingManager
    // callbacks from the per-node engine.
    for (uint32_t i = 0; i < sim.nNodes; ++i)
    {
        auto app = CreateObject<BleNode>();
        app->Configure(ble, sim, ctx, g_bleDevices, g_nodes);
        if (!hciHosts.empty())
            app->SetHciHost(hciHosts[i]);
        g_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(sim.simTime + 0.5));
    }

    // ── Link formation ────────────────────────────────────────────────────
    if (topology == LinkTopology::LINEAR)
        CreateLinearLinks(sim.nNodes - 1, ble.connIntervalUnits);

    // ── Mobility ──────────────────────────────────────────────────────────
    if (sim.relayMove)
        InitRelayWaypointMotion();

    // ── Scheduling ────────────────────────────────────────────────────────
    // Phase 6e: per-node dispatch for both FLOOD and AODV. The per-node
    // engine's source-side StartDiscovery / SendData replace the legacy
    // AodvSendRreq + SourceTick free functions.
    if (sim.routingMode == 0)
    {
        // FLOOD: BleNode's source-side ScheduleSourceWithRouteWait fires
        // SourceTick at dataStartTime (matches the legacy schedule).
        Simulator::Schedule(Seconds(sim.dataStartTime), [&]() {
            auto* srcApp = BleNode::GetInstance(g_srcNode);
            if (srcApp) srcApp->ScheduleSourceWithRouteWait(0.0);
        });
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    }
    else
    {
        // AODV: schedule per-node StartDiscovery at t=2s (HCI connection
        // storm at t=0 saturates the radio; mirrors the legacy delay).
        Simulator::Schedule(Seconds(2.0), [&]() {
            auto* srcApp = BleNode::GetInstance(g_srcNode);
            if (srcApp) srcApp->GetRoutingManager().StartDiscovery(g_srcNode, g_dstNode);
        });
        Simulator::Schedule(Seconds(sim.dataStartTime), [&]() {
            auto* srcApp = BleNode::GetInstance(g_srcNode);
            if (srcApp) srcApp->ScheduleSourceWithRouteWait(0.0);
        });
        g_sourceInterval = Seconds(ble.connIntervalUnits * 1.25e-3);
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    }

    // ── Run ───────────────────────────────────────────────────────────────
    SuiteRun();

    // Phase 6f: removed the FLOOD-only ctx → legacy-globals sync block
    // (was at this point pre-6f). With useLegacyDispatch=false the
    // legacy g_dst*/g_hop*/g_link* fields in my-ble-test.cc are dead
    // writes — nothing reads them. SuiteConclusion reads
    // g_sduSentCount/g_sourceSeq (kept; BleNode.h mirror still writes
    // them when BLE_LEGACY_MIRROR_GLOBALS is defined) and
    // g_nodeRecvCount[i] (legacy, only written by my-ble-test.cc's
    // file-private MAC handlers — NOT updated by per-node engine. The
    // suite.cc PDR formula `delivered = sum(g_nodeRecvCount[i])` is
    // therefore broken post-flip; out of scope for 6f because suite.cc
    // segfaults before reaching SuiteConclusion. Phase 7 cleanup migrates
    // SuiteConclusion to read SimContext directly.
    SuiteConclusion(label);
    FloodStats::Record(label, *ctx, sim.packetSize, sim.simTime, sim.dataStartTime);
    ResetSimulation(ctx);
}
