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

    // Reset legacy globals used by AODV/DSR routing helpers.
    g_dstDeliveredCount    = 0;
    g_dstLatencySumUs      = 0;
    g_dstHopSum            = 0;
    g_hopDelayCount        = 0;
    g_hopDelaySumUs        = 0;
    g_hopDelayMinUs        = std::numeric_limits<uint64_t>::max();
    g_firstDeliveryTimeUs  = 0;
    g_lastLinkCreateTimeUs = 0;
    g_linkCreateCount      = 0;
    g_sduSentCount         = 0;
    g_sourceSeq            = 0;
    g_rxCount              = 0;
    g_txCount              = 0;
    g_linkSlotMap.clear();
    for (auto& cache : g_seenCache) cache.clear();
    for (auto& m : g_aodvTable)       m.clear();
    for (auto& s : g_aodvRreqSeen)    s.clear();
    for (auto& s : g_aodvRrepSeen)    s.clear();
    for (auto& s : g_aodvSearching)   s.clear();
    for (auto& m : g_aodvRreqRetries) m.clear();
    for (auto& v : g_aodvPending)     v.clear();
    for (auto& s : g_aodvFlushScheduled) s.clear();
    for (auto& n : g_aodvOwnSeq)  n = 0;
    for (auto& n : g_aodvRreqId)  n = 0;
    g_sourceInterval = ns3::MilliSeconds(100);
    g_anim = nullptr;
    g_onRouteFound = nullptr;
    g_onCiReduce   = nullptr;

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
    for (uint32_t i = 0; i < sim.nNodes; ++i)
    {
        auto app = CreateObject<BleNode>();
        app->Configure(ble, sim, ctx, g_bleDevices, g_nodes);
        if (!hciHosts.empty())
            app->SetHciHost(hciHosts[i]);
        // Wire AODV/DSR routing callbacks so BleNode never calls globals directly.
        if (sim.routingMode != 0)
        {
            RoutingCallbacks cb;
            cb.sendRreq = [](uint32_t src, uint32_t dst) {
                AodvSendRreq(src, dst);
            };
            cb.sendData = [](uint32_t src, uint32_t dst, uint32_t seq,
                             Ptr<Packet> pkt, uint32_t srcTxUs) {
                SendSdu(src, dst, seq, pkt, srcTxUs);
            };
            // The highway-setup packet (PKT_AODV_CI_REDUCE) now handles path CI
            // reduction in-band — no onRouteFound callback needed when it's active.
            if (ble.postRouteCiUnits == 0)
            {
                // Legacy out-of-band path (kept for reference; inactive when
                // postRouteCiUnits > 0 since the highway packet takes over).
            }
            app->SetRoutingCallbacks(std::move(cb));
        }
        // Wire the global hook so HandleAodvRrep (in my-ble-test.cc) can
        // dispatch into BleNode without a direct dependency on BleNode.h.
        g_onRouteFound = [](uint32_t src, uint32_t dst,
                            const std::vector<uint32_t>& path) {
            auto* node = BleNode::GetInstance(src);
            if (node) node->NotifyRouteFound(src, dst, path);
        };
        // Highway packet hook: relay calls ReduceIncomingLinkCI via BleNode.
        g_onCiReduce = [](uint32_t nodeId, uint32_t prevHop, uint32_t newCiUnits) {
            auto* node = BleNode::GetInstance(nodeId);
            if (node) node->ReduceIncomingLinkCI(prevHop, newCiUnits);
        };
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
    if (sim.routingMode == 0)
    {
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    }
    else
    {
        // Delay RREQ to t=2s — HCI connection storm at t=0 saturates the radio.
        Simulator::Schedule(Seconds(2.0), [&]() {
            AodvSendRreq(g_srcNode, g_dstNode);
        });
        Simulator::Schedule(Seconds(sim.dataStartTime), &SourceTick);
        g_sourceInterval = Seconds(ble.connIntervalUnits * 1.25e-3);
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    }

    // ── Run ───────────────────────────────────────────────────────────────
    SuiteRun();

    // ── Sync SimContext → legacy globals for SuiteConclusion ─────────────
    // For FLOOD mode, BleNode updates SimContext; sync to g_* for SuiteConclusion.
    // For AODV mode, the global SourceTick and HandleAodvData update g_* directly;
    // no sync needed (and syncing would overwrite correct values with zeros).
    if (sim.routingMode == 0)
    {
        g_sourceSeq            = ctx->sourceSeq;
        g_sduSentCount         = ctx->sduSentCount;
        g_dstDeliveredCount    = ctx->dstDeliveredCount;
        g_dstLatencySumUs      = ctx->dstLatencySumUs;
        g_dstHopSum            = ctx->dstHopSum;
        g_hopDelaySumUs        = ctx->hopDelaySumUs;
        g_hopDelayCount        = ctx->hopDelayCount;
        g_hopDelayMinUs        = ctx->hopDelayMinUs;
        g_firstDeliveryTimeUs  = ctx->firstDeliveryTimeUs;
        g_txCount              = ctx->txCount;
        g_rxCount              = ctx->rxCount;
        g_linkCreateCount      = ctx->linkCreateCount;
        g_lastLinkCreateTimeUs = ctx->lastLinkCreateTimeUs;
    }

    SuiteConclusion(label);
    FloodStats::Record(label, *ctx, sim.packetSize, sim.simTime, sim.dataStartTime);
    ResetSimulation(ctx);
}
