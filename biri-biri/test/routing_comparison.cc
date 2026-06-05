// routing_comparison.cc — 50-node random topology routing comparison
//
// Compares: Flood, AODV, ZRP, Clustering
// Each config runs with a single RNG seed (parallelized externally).
//
// Build:  ./ns3 build biri-biri/test/routing_comparison
// Run:    ./build/scratch/biri-biri/test/ns3-dev-routing_comparison-optimized --group=1 --seed=1
//
// NO dependency on ble-common.h — uses per-node engines directly.
//
// Phase 6f: BLE_LEGACY_MIRROR_GLOBALS no longer defined. Pre-6c the
// sendRoutedHop pattern read g_rxSockets[from]; 6c migrated to
// per-node BleNode + RoutingManager and dropped sendRoutedHop. The
// BleNode.h mirror writes are now gated out for this TU.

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
// Phase 6f: AomdvAdapter.h / ZrpRouting.h / ClusterRouting.h includes
// removed — they declared the legacy AodvEngine adapter +
// ZrpEngine / ClusterEngine that the 6c migration replaced with per-node
// AodvNodeEngine + ZrpNodeEngine + ClusterNodeEngine inside BleNode::
// CreateRoutingEngine. Zero remaining references in this TU.
#include "../src/model/BleConfig.h"
#include "../src/model/SimConfig.h"
#include "../src/model/SimContext.h"

#include <iomanip>
#include <iostream>
#include <algorithm>

using namespace ns3;

// Phase 6f: legacy mirror globals (g_sourceSeq, g_sduSentCount,
// g_rxSockets, g_nodeBleMac*, g_nodeTxWinSkip) deleted. With
// BLE_LEGACY_MIRROR_GLOBALS no longer defined, BleNode.h's mirror
// writes are gated out. SimContext (s_ctx) is the live source-of-truth
// for sourceSeq, sduSentCount, nodeTxWinSkip, etc.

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
// Phase 6c: legacy s_engine / s_zrp / s_cluster removed. Per-node engines
// (AodvNodeEngine / ZrpNodeEngine / ClusterNodeEngine) are owned by each
// BleNode and dispatch via BleNode::OnReceive → m_routingEngine->HandlePacket.
// Per-flow result accumulators replace the old s_engine.deliveredCount
// path — populated by the RunSingle's perPktDeliveryHook.
static uint64_t s_rcDeliveredCount = 0;
static uint64_t s_rcLatencySumUs   = 0;
static BleConfig           s_ble;
static SimConfig           s_sim;

static uint32_t s_nNodes     = 50;
static double   s_simTime    = 30.0;
static uint32_t s_maxPeers   = 4;
static uint32_t s_ciUnits    = 24;
static uint32_t s_packetSize = 200;
static double   s_txWindowMs = 2.0;
static double   s_linkRange  = 70.0;
static double   s_areaSize   = 100.0;
static double   s_dataStartTime = 5.0;

// Phase 6g: legacy Handle* forward decls + empty bodies deleted along
// with BleNode.h's legacy dispatch branch.

// Phase 6c per-flow delivery accumulator. Replaces the legacy
// s_engine.deliveredCount / s_engine.latencySumUs reads in the result-print.
// Wired into SimContext::perPktDeliveryHook in RunSingle. All routing modes
// fire it via the per-node engine's onDelivery → BleNode → SimContext hook
// chain. Filter on nodeId==s_sim.dstNode mirrors the legacy
// AodvEngine.onDelivery's selfNodeId==dst guard.
static void RoutingComparisonDeliveryHook(uint32_t nodeId, uint32_t /*pktSize*/,
                                          uint32_t /*seq*/, uint64_t owdUs,
                                          uint8_t /*hops*/)
{
    if (nodeId == s_sim.dstNode) {
        s_rcDeliveredCount++;
        s_rcLatencySumUs += owdUs;
    }
}

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// ── Helpers ──────────────────────────────────────────────────────────────

static uint32_t CountPeers(uint32_t nodeId)
{
    auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(nodeId))->GetBBManager();
    return bbm->GetAllLinkManagers().size();
}

// Phase 6f: deleted GetConnectedPeers / SendUnicastLocal / BroadcastLocal —
// previously read g_rxSockets / s_bleDevices to dispatch ZRP/Cluster control
// packets. The 6c per-node engine migration replaced those call sites with
// BleNode::GetInstance(...)->GetRoutingManager() + per-node engine
// HandlePacket; the helpers had zero callers post-6c.

// ── Dynamic link creation (range-based, slot-aware) ──────────────────────

static void TryCreateDynamicLinks()
{
    if (Simulator::Now().GetSeconds() >= s_simTime) return;

    const uint32_t maxOffsetSlots = s_maxPeers + 1;

    struct Candidate { uint32_t i, j; double dist; uint32_t degreeSum; };
    std::vector<Candidate> candidates;

    for (uint32_t i = 0; i < s_nNodes; ++i) {
        Ptr<MobilityModel> mi = s_nodes.Get(i)->GetObject<MobilityModel>();
        for (uint32_t j = i + 1; j < s_nNodes; ++j) {
            Ptr<MobilityModel> mj = s_nodes.Get(j)->GetObject<MobilityModel>();
            double dist = mi->GetDistanceFrom(mj);
            if (dist > s_linkRange) continue;
            auto bbmI = DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->GetBBManager();
            Mac16Address addrJ = Mac16Address::ConvertFrom(s_bleDevices.Get(j)->GetAddress());
            if (bbmI->LinkExists(addrJ)) continue;
            candidates.push_back({i, j, dist, CountPeers(i) + CountPeers(j)});
        }
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) {
                  return a.degreeSum < b.degreeSum;
              });

    for (auto& cand : candidates) {
        uint32_t i = cand.i, j = cand.j;
        auto bbmI = DynamicCast<BleNetDevice>(s_bleDevices.Get(i))->GetBBManager();
        Mac16Address addrJ = Mac16Address::ConvertFrom(s_bleDevices.Get(j)->GetAddress());
        if (bbmI->LinkExists(addrJ)) continue;
        if (CountPeers(i) >= s_maxPeers || CountPeers(j) >= s_maxPeers) continue;

        auto bbmJ = DynamicCast<BleNetDevice>(s_bleDevices.Get(j))->GetBBManager();

        uint32_t slottedOffset = maxOffsetSlots;
        for (uint32_t k = 0; k < maxOffsetSlots; ++k) {
            if (!s_ctx->nodeUsedSlots[i].count(k) && !s_ctx->nodeUsedSlots[j].count(k)) {
                slottedOffset = k;
                break;
            }
        }
        if (slottedOffset == maxOffsetSlots) {
            uint32_t bestConflicts = 3;
            slottedOffset = 0;
            for (uint32_t s = 0; s < maxOffsetSlots; ++s) {
                uint32_t c = (s_ctx->nodeUsedSlots[i].count(s) ? 1u : 0u)
                           + (s_ctx->nodeUsedSlots[j].count(s) ? 1u : 0u);
                if (c < bestConflicts) { bestConflicts = c; slottedOffset = s; }
            }
        }
        s_ctx->nodeUsedSlots[i].insert(slottedOffset);
        s_ctx->nodeUsedSlots[j].insert(slottedOffset);
        s_ctx->linkSlotMap[{std::min(i, j), std::max(i, j)}] = slottedOffset;

        bbmI->CreateLinkScheduled(bbmJ, BleLinkManager::Role::MASTER_ROLE,
                                   true, slottedOffset, s_ciUnits);

        Mac16Address addrI = Mac16Address::ConvertFrom(s_bleDevices.Get(i)->GetAddress());
        Ptr<BleLinkManager> lmI = bbmI->GetLinkManager(addrJ);
        Ptr<BleLinkManager> lmJ = bbmJ->GetLinkManager(addrI);

        const uint32_t ci_us = s_ciUnits * 1250u;
        const uint32_t slotStep_us = (ci_us / maxOffsetSlots / 1250u) * 1250u;
        const uint32_t offset_us = slottedOffset * slotStep_us;
        Time txWin = MicroSeconds(static_cast<uint64_t>(s_txWindowMs * 1000.0));

        if (lmI) { lmI->SetTransmitWindowSize(txWin); lmI->SetTransmitWindowOffset(MicroSeconds(offset_us)); }
        if (lmJ) { lmJ->SetTransmitWindowSize(txWin); lmJ->SetTransmitWindowOffset(MicroSeconds(offset_us)); }

        s_ctx->linkCreateCount++;
        s_ctx->nodeLinkCreateCount[i]++;
        s_ctx->nodeLinkCreateCount[j]++;
    }

    Simulator::Schedule(MilliSeconds(500), &TryCreateDynamicLinks);
}

// ── Credit-based saturating source ───────────────────────────────────────

static void CreditSourceTickRC()
{
    if (Simulator::Now().GetSeconds() >= s_simTime - 2.0) return;

    auto* srcApp = BleNode::GetInstance(s_sim.srcNode);
    if (!srcApp) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTickRC);
        return;
    }
    auto& rm = srcApp->GetRoutingManager();
    if (!rm.GetCallbacks().hasRoute ||
        !rm.GetCallbacks().hasRoute(s_sim.srcNode, s_sim.dstNode)) {
        Simulator::Schedule(MilliSeconds(100), &CreditSourceTickRC);
        return;
    }
    uint32_t nextHop = rm.GetCallbacks().getNextHop
                         ? rm.GetCallbacks().getNextHop(s_sim.srcNode, s_sim.dstNode)
                         : UINT32_MAX;
    if (nextHop == UINT32_MAX) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTickRC);
        return;
    }
    Ptr<BleNetDevice> dev = DynamicCast<BleNetDevice>(s_bleDevices.Get(s_sim.srcNode));
    Mac16Address nhAddr = Mac16Address::ConvertFrom(s_bleDevices.Get(nextHop)->GetAddress());
    Ptr<BleLinkManager> lm = dev->GetBBManager()->GetLinkManager(nhAddr);
    if (!lm) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTickRC);
        return;
    }

    uint32_t qDepth = lm->GetQueue()->GetCurrentSize().GetValue();
    if (qDepth >= 1) {
        Simulator::Schedule(MicroSeconds(s_ciUnits * 1250), &CreditSourceTickRC);
        return;
    }

    Ptr<Packet> payload = Create<Packet>(s_packetSize + s_sim.gattOverhead);
    uint32_t seq = s_ctx->sourceSeq++;
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    s_ctx->sduSentCount++;
    rm.SendData(s_sim.srcNode, s_sim.dstNode, seq, payload, nowUs);
    Simulator::ScheduleNow(&CreditSourceTickRC);
}

// (InitEngine + s_engine/s_zrp/s_cluster setup removed in Phase 6c —
// per-node engines owned by BleNode handle everything now. ZRP's IARP
// beacons and Cluster's head-advert ticks auto-start in
// BleNode::CreateRoutingEngine via dynamic_cast on the engine type.)

// ── RunConfig ────────────────────────────────────────────────────────────

struct RunConfig
{
    std::string name;
    uint32_t routingMode;  // 0=Flood, 1=AODV, 4=ZRP, 5=Cluster
    bool lineTopo;
    uint32_t maxPeers;
};

static void RunSingle(const RunConfig& rc, uint32_t rngRun)
{
    // Reset
    s_nodes = NodeContainer();
    s_bleDevices = NetDeviceContainer();
    s_rcDeliveredCount = 0;
    s_rcLatencySumUs   = 0;

    s_nNodes = 50;
    s_maxPeers = rc.maxPeers;
    s_sim.srcNode = 0;
    s_sim.dstNode = 49;

    // Compute txWindowMs from slot step
    uint32_t ciUs = s_ciUnits * 1250;
    uint32_t dynSlotStep = (ciUs / (rc.maxPeers + 1) / 1250) * 1250;
    if (dynSlotStep < 1500) {
        std::cout << "SKIP routing=" << rc.name
                  << " maxPeers=" << rc.maxPeers << " ci=" << s_ciUnits
                  << " seed=" << rngRun
                  << " reason=infeasible(slotStep=" << dynSlotStep << "us)\n";
        return;
    }
    s_txWindowMs = (dynSlotStep - 250) / 1000.0;

    // Phase 6c: route the BleNode factory to the correct per-node engine.
    // 0=Flood / 1=AODV / 4=ZRP / 5=Cluster map directly to RoutingMode.
    // Cluster's data substrate (an internal AodvNodeEngine in AOMDV mode)
    // is created automatically by the factory.
    if (rc.routingMode == 0)
        s_sim.routingMode = static_cast<uint32_t>(RoutingMode::FLOOD);
    else if (rc.routingMode == 1)
        s_sim.routingMode = static_cast<uint32_t>(RoutingMode::AOMDV);
    else if (rc.routingMode == 4)
        s_sim.routingMode = static_cast<uint32_t>(RoutingMode::ZRP);
    else if (rc.routingMode == 5)
        s_sim.routingMode = static_cast<uint32_t>(RoutingMode::CLUSTER);
    else
        s_sim.routingMode = static_cast<uint32_t>(RoutingMode::AOMDV);

    RngSeedManager::SetSeed(30624700);
    RngSeedManager::SetRun(rngRun);

    // Create nodes with random placement
    s_nodes.Create(s_nNodes);

    MobilityHelper fixedMob;
    fixedMob.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    fixedMob.Install(s_nodes);

    Ptr<UniformRandomVariable> rngX = CreateObject<UniformRandomVariable>();
    Ptr<UniformRandomVariable> rngY = CreateObject<UniformRandomVariable>();
    rngX->SetAttribute("Min", DoubleValue(5.0));
    rngX->SetAttribute("Max", DoubleValue(s_areaSize - 5.0));
    rngY->SetAttribute("Min", DoubleValue(5.0));
    rngY->SetAttribute("Max", DoubleValue(s_areaSize - 5.0));
    for (uint32_t i = 0; i < s_nNodes; ++i)
        s_nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(
            Vector(rngX->GetValue(), rngY->GetValue(), 0.0));

    // Install BLE (2M PHY)
    Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    s_bleDevices = bleHelper.Install(s_nodes);
    for (uint32_t i = 0; i < s_nNodes; ++i) {
        auto dev = DynamicCast<BleNetDevice>(s_bleDevices.Get(i));
        dev->SetMtu(600);
        dev->GetBBManager()->GetPhy()->SetPhyMode(BlePhy::PHY_2M);
    }

    PacketSocketHelper psh;
    psh.Install(s_nodes);

    // SimContext
    s_ctx = std::make_shared<SimContext>();
    s_ctx->AllocNodeVectors(s_nNodes);
    s_ctx->earlyStop = (s_simTime <= 15.0);
    // Phase 6c: per-flow delivery accumulator hook. Per-node engines fire
    // onDelivery → BleNode forwards into SimContext::perPktDeliveryHook
    // for every routing mode (FLOOD via FloodNodeEngine; AODV via
    // AodvNodeEngine; ZRP/Cluster via their per-node engines).
    s_ctx->perPktDeliveryHook = &RoutingComparisonDeliveryHook;

    // Phase 6c: legacy InitEngine() removed. Per-node engines self-instantiate
    // in BleNode::CreateRoutingEngine() at StartApplication time. ZRP IARP
    // beacons + Cluster head-advert ticks auto-start there via dynamic_cast.

    // BleConfig/SimConfig
    s_ble.connIntervalUnits = s_ciUnits;
    s_ble.maxConn = s_maxPeers;
    s_ble.noLoss = true;
    s_ble.txWindowMs = s_txWindowMs;

    s_sim.nNodes = s_nNodes;
    s_sim.simTime = s_simTime;
    s_sim.packetSize = s_packetSize;
    s_sim.ttl = 50;
    // Note: routingMode already set above; FLOOD/AOMDV cast preserved.
    s_sim.dataStartTime = s_dataStartTime;
    s_sim.linkRange = s_linkRange;

    s_sim.sourceInterval = MicroSeconds(static_cast<uint64_t>(s_ciUnits * 1250));

    // Install BleNode on each node. Per-node engines wire their own
    // RoutingManager callbacks via BleNode::CreateRoutingEngine.
    for (uint32_t i = 0; i < s_nNodes; ++i) {
        auto app = CreateObject<BleNode>();
        app->Configure(s_ble, s_sim, s_ctx, s_bleDevices, s_nodes);
        s_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(s_simTime + 0.5));
    }

    // Phase 6c: ZRP IARP beacons + Cluster head-advert ticks auto-start in
    // BleNode::CreateRoutingEngine via dynamic_cast post-SetTransport. The
    // legacy s_zrp.StartBeacons / s_cluster.StartElection one-shot calls
    // were N-indexed and ran from the suite scope; per-node ticks live with
    // the engine instance.

    // Dynamic link creation
    Simulator::Schedule(Seconds(0.5), &TryCreateDynamicLinks);

    // Route discovery. Phase 6c: per-node engine on the source initiates
    // discovery via RoutingManager.StartDiscovery → engine.StartDiscovery.
    // - AODV: StartDiscovery → SendRreq
    // - ZRP:  StartDiscovery → SendIerp (IARP beacons already running per
    //         CreateRoutingEngine's dynamic_cast hook)
    // - Cluster: StartDiscovery → AODV substrate's SendRreq (head-advert
    //            election already running per CreateRoutingEngine)
    if (rc.routingMode != 0) {
        Simulator::Schedule(Seconds(2.0), []() {
            auto* src = BleNode::GetInstance(s_sim.srcNode);
            if (src) src->GetRoutingManager().StartDiscovery(s_sim.srcNode, s_sim.dstNode);
        });
    }

    // Data source
    if (rc.routingMode == 0) {
        // Phase 6f-finalized: FLOOD relies on BleNode's auto-scheduled
        // SourceTick (BleNode.h:531-534), which fires at dataStartTime
        // for any BleNode where `nodeId == srcNode && routingMode == FLOOD`.
        // The pre-6f-continue manual `srcApp->ScheduleSourceWithRouteWait`
        // double-scheduled the source — both auto-SourceTick and manual
        // SourceTickWithRouteWait fired in parallel, both incrementing
        // m_ctx->sourceSeq++. Pre-6c this was masked because m_cb.sendData
        // was unset (useLegacyDispatch=true), so the manual chain was a
        // silent no-op. 6f-continue's useLegacyDispatch=false flip unmasked
        // the bug. Removing the manual schedule leaves auto-SourceTick as
        // the sole source path for FLOOD.
    } else {
        Simulator::Schedule(Seconds(s_dataStartTime), &CreditSourceTickRC);
    }

    // Run
    Simulator::Stop(Seconds(s_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // Results. Per-flow delivery counts come from the accumulator
    // (s_rcDeliveredCount / s_rcLatencySumUs) populated by
    // RoutingComparisonDeliveryHook via SimContext::perPktDeliveryHook —
    // every routing mode goes through the per-node engine's onDelivery
    // hook (FloodNodeEngine for FLOOD, AodvNodeEngine for AODV, etc.).
    double dataDurS = std::max(0.01, s_simTime - s_dataStartTime - 2.0);
    uint32_t delivered = static_cast<uint32_t>(s_rcDeliveredCount);
    uint32_t sent = (s_ctx->sduSentCount > 0)
                    ? s_ctx->sduSentCount : s_ctx->sourceSeq;
    double pdr = (sent > 0) ? 100.0 * delivered / sent : 0.0;
    double avgOwdMs = (delivered > 0)
                      ? static_cast<double>(s_rcLatencySumUs) / delivered / 1000.0
                      : 0.0;
    double tputKbps = static_cast<double>(delivered) * s_packetSize * 8.0 / 1000.0 / dataDurS;

    uint64_t totalSkip = 0;
    for (uint32_t i = 0; i < s_nNodes; ++i) totalSkip += s_ctx->nodeTxWinSkip[i];

    std::cout << "RESULT"
              << " routing=" << rc.name
              << " maxPeers=" << rc.maxPeers
              << " ci=" << s_ciUnits
              << " seed=" << rngRun
              << " pdr=" << std::fixed << std::setprecision(1) << pdr
              << " owd_ms=" << std::setprecision(1) << avgOwdMs
              << " tput_kbps=" << std::setprecision(1) << tputKbps
              << " tx=" << sent
              << " rx=" << delivered
              << " links=" << s_ctx->linkCreateCount
              << " skip=" << totalSkip
              << "\n";

    BleNode::ClearRegistry();
}

// ── Main ─────────────────────────────────────────────────────────────────

int main(int argc, char* argv[])
{
    uint32_t group    = 0;
    uint32_t seed     = 1;
    uint32_t maxPeers = 4;
    uint32_t ci       = 24;
    double   simTime  = 30.0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("group",    "Run group (1=Flood, 2=AODV, 3=ZRP, 4=Cluster)", group);
    cmd.AddValue("seed",     "RNG seed", seed);
    cmd.AddValue("maxPeers", "Max BLE connections per node", maxPeers);
    cmd.AddValue("ci",       "Connection interval in 1.25ms units (6=7.5ms, 12=15ms, 24=30ms, 48=60ms)", ci);
    cmd.AddValue("simTime",  "Simulation time in seconds", simTime);
    cmd.Parse(argc, argv);

    std::vector<RunConfig> configs = {
        {"Flood",   0, false, maxPeers},
        {"AODV",    1, false, maxPeers},
        {"ZRP",     4, false, maxPeers},
        {"Cluster", 5, false, maxPeers},
    };

    if (group == 0 || group > configs.size()) {
        std::cerr << "Usage: --group=1..4 --seed=N --maxPeers=N --ci=N\n";
        return 1;
    }

    uint32_t ciUs = ci * 1250;
    uint32_t slots = maxPeers + 1;
    uint32_t slotStep = (ciUs / slots / 1250) * 1250;
    if (slotStep < 1500) {
        std::cout << "SKIP routing=" << configs[group-1].name
                  << " maxPeers=" << maxPeers << " ci=" << ci
                  << " seed=" << seed
                  << " reason=infeasible(slotStep=" << slotStep << "us<1500us)\n";
        return 0;
    }

    s_ciUnits = ci;
    s_simTime = simTime;
    RunSingle(configs[group - 1], seed);
    return 0;
}
