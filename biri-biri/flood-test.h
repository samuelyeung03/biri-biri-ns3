#pragma once
#include <string>
#include <limits>
#include <vector>
#include "ns3/mobility-helper.h"
#include "ns3/rng-seed-manager.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-hci-helper.h"
#include "ns3/ble-advertising-manager.h"
#include "ns3/packet-socket-helper.h"
#include "model/TestConfig.h"
#include "model/RunResult.h"
#include "mesh/ConnectionManager.h"
#include "mesh/MessageHandler.h"
#include "mesh/BleFloodNode.h"

// Topology selection — replaces the opaque bool parameter.
enum class LinkTopology { DYNAMIC, LINEAR };

// Resets simulation-wide state between runs.
static void ResetSimulation()
{
    BleFloodNode::ClearRegistry();

    // Reset BleAdvertisingManager singleton — it persists across Simulator::Destroy.
    ns3::BleAdvertisingManager::GetInstance().Reset();

    g_nodes      = ns3::NodeContainer();
    g_bleDevices = ns3::NetDeviceContainer();
    g_rxSockets.clear();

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

    // Clear AODV routing state — SuiteAllocVectors resizes but doesn't clear.
    // Stale routes from a previous run would cause AodvSend to use invalid paths.
    for (auto& m : g_aodvTable)       m.clear();
    for (auto& s : g_aodvRreqSeen)    s.clear();
    for (auto& s : g_aodvRrepSeen)    s.clear();
    for (auto& s : g_aodvSearching)   s.clear();
    for (auto& m : g_aodvRreqRetries) m.clear();
    for (auto& v : g_aodvPending)     v.clear();
    for (auto& s : g_aodvFlushScheduled) s.clear();
    for (auto& n : g_aodvOwnSeq)  n = 0;
    for (auto& n : g_aodvRreqId)  n = 0;

    // Reset source interval to default — AODV runs set it to CI rate.
    g_sourceInterval = ns3::MilliSeconds(100);

    g_anim = nullptr;
}

class FloodTest
{
public:
    static void Run(const TestConfig& cfg,
                    const std::string& label,
                    LinkTopology topology = LinkTopology::DYNAMIC);
};

inline void FloodTest::Run(const TestConfig& cfg,
                           const std::string& label,
                           LinkTopology topology)
{
    using namespace ns3;

    // ── Simulation-wide parameters ───────────────────────────────────────
    g_nNodes        = cfg.nNodes;
    g_srcNode       = 0;
    g_dstNode       = cfg.nNodes - 1;
    g_simTime       = cfg.simTime;
    g_packetSize    = cfg.packetSize;
    g_ttl           = cfg.ttl;
    g_linkRange     = cfg.linkRange;
    g_maxPeers      = cfg.maxPeers;
    g_relayMove     = cfg.relayMove;
    g_speedMin      = cfg.speedMin;
    g_speedMax      = cfg.speedMax;
    g_areaSize      = cfg.areaSize;
    g_noLoss        = cfg.noLoss;
    g_dataStartTime = cfg.dataStartTime;

    // Use a unique RNG run per test so node placement is deterministic
    // regardless of how many UniformRandomVariable objects were created
    // by previous tests (stream counter is not reset by SetSeed/SetRun).
    // cfg.rngRun > 0 pins the run ID (for paired flood/AODV comparisons).
    // Reset stream counter so position allocator always uses the same stream
    // regardless of how many UniformRandomVariable objects were created by
    // previous tests (each CreateLinkScheduled creates 2 RVs per link).
    // Use AssignStreams on the position allocator directly instead of resetting
    // the global counter (which would affect BLE channel/hop RVs too).
    // See ConnectionManager::PlaceNodes for the AssignStreams call.

    static uint32_t s_runId = 0;
    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(cfg.rngRun > 0 ? cfg.rngRun : ++s_runId);

    // ── Node creation ────────────────────────────────────────────────────
    g_nodes.Create(cfg.nNodes);
    SuiteAllocVectors();

    // ── Mobility ─────────────────────────────────────────────────────────
    if (topology == LinkTopology::LINEAR)
    {
        for (uint32_t i = 0; i < cfg.nNodes; ++i)
            SuiteSetPosition(i, static_cast<double>(i) * 40.0, 0.0);
    }
    else
    {
        ConnectionManager::PlaceNodes(cfg);
    }

    // ── Routing mode ─────────────────────────────────────────────────────
    SuiteSetRouting(cfg.routingMode);

    // ── BLE devices ──────────────────────────────────────────────────────
    if (g_noLoss)
        Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    g_bleDevices = bleHelper.Install(g_nodes);
    PacketSocketHelper psh;
    psh.Install(g_nodes);

    // ── HCI layer (DYNAMIC only) ─────────────────────────────────────────
    // Mirrors bitchat: each device runs both GATT server (advertiser) and
    // GATT client (scanner). The scanner that initiates becomes MASTER;
    // the advertiser becomes SLAVE — role is race-determined, not index-based.
    std::vector<Ptr<BleHciHost>> hciHosts;
    if (topology == LinkTopology::DYNAMIC)
        hciHosts = BleHciHelper::Install(g_bleDevices);

    // ── Install one BleFloodNode per node ────────────────────────────────
    for (uint32_t i = 0; i < cfg.nNodes; ++i)
    {
        auto app = CreateObject<BleFloodNode>();
        app->SetKeepaliveInterval(cfg.keepaliveInterval);
        if (!hciHosts.empty())
            app->SetHciHost(hciHosts[i]);
        g_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(cfg.simTime + 0.5));
    }

    // ── Link formation ───────────────────────────────────────────────────
    if (topology == LinkTopology::LINEAR)
        ConnectionManager::CreateLinearLinks(cfg.nNodes - 1);

    // ── Mobility ─────────────────────────────────────────────────────────
    // Must be called after nodes are positioned and BLE devices installed.
    if (cfg.relayMove)
        InitRelayWaypointMotion();

    // ── Scheduling ───────────────────────────────────────────────────────
    // FLOOD: BleFloodNode::StartApplication owns SourceTick — only schedule stats.
    // AODV:  Schedule RREQ after radio settles (t=2s), SourceTick at dataStartTime.
    if (cfg.routingMode == 0)
    {
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    }
    else
    {
        // Delay RREQ to t=2s — the HCI connection storm at t=0 saturates the
        // BLE radio; firing RREQ at t=0.7s causes all RREQ packets to be dropped.
        RoutingManager::ScheduleDiscovery(2.0, g_srcNode, g_dstNode);
        Simulator::Schedule(Seconds(g_dataStartTime), &SourceTick);
        // Use CI rate for AODV too so throughput comparison is fair.
        g_sourceInterval = ns3::Seconds(g_nbConnInterval * 1.25e-3);
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    }

    // ── Run ──────────────────────────────────────────────────────────────
    SuiteRun();
    SuiteConclusion(label);
    FloodStats::Record(label);
    ResetSimulation();
}
