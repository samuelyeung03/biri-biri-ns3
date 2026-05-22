// routing_comparison.cc — 50-node random topology routing comparison
//
// Compares: Flood, AODV, ZRP, Clustering
// Each config runs with a single RNG seed (parallelized externally).
//
// Build:  ./ns3 build biri-biri/test/routing_comparison
// Run:    ./build/scratch/biri-biri/test/ns3-dev-routing_comparison-optimized --group=1 --seed=1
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
#include "../src/protocol/AomdvAdapter.h"
#include "../src/protocol/ZrpRouting.h"
#include "../src/protocol/ClusterRouting.h"
#include "../src/model/BleConfig.h"
#include "../src/model/SimConfig.h"
#include "../src/model/SimContext.h"

#include <iomanip>
#include <iostream>
#include <algorithm>

using namespace ns3;

// ── Globals required by BleNode.h ────────────────────────────────────────
uint32_t g_srcNode       = 0;
uint32_t g_dstNode       = 49;
bool     g_dstRelay      = false;
uint16_t g_port          = 5000;
RoutingMode g_routingMode = RoutingMode::AOMDV;
Time     g_sourceInterval = MicroSeconds(100);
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
static ZrpEngine           s_zrp;
static ClusterEngine       s_cluster;

static uint32_t s_nNodes     = 50;
static double   s_simTime    = 30.0;
static uint32_t s_maxPeers   = 4;
static uint32_t s_ciUnits    = 24;
static uint32_t s_packetSize = 200;
static double   s_txWindowMs = 2.0;
static double   s_linkRange  = 70.0;
static double   s_areaSize   = 100.0;
static double   s_dataStartTime = 5.0;

// Forward declarations for HandleAodv* (called by BleNode::OnReceive)
static void HandleAodvRreq(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvRrep(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvRerr(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvData(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleAodvCiReduce(uint32_t nodeId, Ptr<Packet> pkt);
static void HandleDsrRreq(uint32_t, Ptr<Packet>) {}
static void HandleDsrRrep(uint32_t, Ptr<Packet>) {}
static void HandleDsrData(uint32_t, Ptr<Packet>) {}

#include "../src/mesh/BleNode.h"
#include "../src/mesh/ConnectionManager.h"

// ── AODV dispatch → AodvEngine ───────────────────────────────────────────
static void HandleAodvRreq(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleRreq(nodeId, pkt); }
static void HandleAodvRrep(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleRrep(nodeId, pkt); }
static void HandleAodvRerr(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleRerr(nodeId, pkt); }
static void HandleAodvData(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleData(nodeId, pkt); }
static void HandleAodvCiReduce(uint32_t nodeId, Ptr<Packet> pkt) { s_engine.HandleCiReduce(nodeId, pkt); }

// ── Helpers ──────────────────────────────────────────────────────────────

static uint32_t CountPeers(uint32_t nodeId)
{
    auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(nodeId))->GetBBManager();
    return bbm->GetAllLinkManagers().size();
}

static std::vector<uint32_t> GetConnectedPeers(uint32_t nodeId)
{
    std::vector<uint32_t> peers;
    auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(nodeId))->GetBBManager();
    for (uint32_t j = 0; j < s_nNodes; ++j) {
        if (j == nodeId) continue;
        Mac16Address addr = Mac16Address::ConvertFrom(s_bleDevices.Get(j)->GetAddress());
        if (bbm->LinkExists(addr)) peers.push_back(j);
    }
    return peers;
}

static void SendUnicastLocal(uint32_t from, uint32_t to, Ptr<Packet> pkt)
{
    if (from >= g_rxSockets.size() || !g_rxSockets[from]) return;
    PacketSocketAddress dst;
    dst.SetSingleDevice(s_bleDevices.Get(from)->GetIfIndex());
    dst.SetPhysicalAddress(s_bleDevices.Get(to)->GetAddress());
    dst.SetProtocol(g_port);
    g_rxSockets[from]->SendTo(pkt->Copy(), 0, dst);
    s_ctx->txCount++;
}

static void BroadcastLocal(uint32_t from, uint32_t exclude, Ptr<Packet> pkt)
{
    auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(from))->GetBBManager();
    for (uint32_t j = 0; j < s_nNodes; ++j) {
        if (j == from || j == exclude) continue;
        Mac16Address addr = Mac16Address::ConvertFrom(s_bleDevices.Get(j)->GetAddress());
        if (!bbm->LinkExists(addr)) continue;
        PacketSocketAddress dst;
        dst.SetSingleDevice(s_bleDevices.Get(from)->GetIfIndex());
        dst.SetPhysicalAddress(s_bleDevices.Get(j)->GetAddress());
        dst.SetProtocol(g_port);
        g_rxSockets[from]->SendTo(pkt->Copy(), 0, dst);
    }
}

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

    if (!s_engine.HasRoute(g_srcNode, g_dstNode)) {
        Simulator::Schedule(MilliSeconds(100), &CreditSourceTickRC);
        return;
    }
    uint32_t nextHop = s_engine.GetNextHop(g_srcNode, g_dstNode);
    if (nextHop == UINT32_MAX) {
        Simulator::Schedule(MilliSeconds(10), &CreditSourceTickRC);
        return;
    }
    Ptr<BleNetDevice> dev = DynamicCast<BleNetDevice>(s_bleDevices.Get(g_srcNode));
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

    Ptr<Packet> payload = Create<Packet>(s_packetSize + g_gattOverhead);
    uint32_t seq = g_sourceSeq++;
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    g_sduSentCount++;
    s_engine.SendData(g_srcNode, g_dstNode, seq, payload, nowUs);
    Simulator::ScheduleNow(&CreditSourceTickRC);
}

// ── InitEngine ───────────────────────────────────────────────────────────

static void InitEngine(uint32_t routingMode)
{
    AodvEngine::Config cfg;
    cfg.nNodes             = s_nNodes;
    cfg.connIntervalUnits  = s_ciUnits;
    cfg.maxTtl             = 50;
    cfg.mode               = RoutingMode::AOMDV;

    AodvTransport tx;
    tx.sendRoutedHop = [](uint32_t from, uint32_t to, Ptr<Packet> pkt) {
        SendUnicastLocal(from, to, pkt);
    };
    tx.broadcastControl = [](uint32_t from, uint32_t exclude, Ptr<Packet> pkt) {
        BroadcastLocal(from, exclude, pkt);
    };
    tx.isConnected = [](uint32_t nodeId, uint32_t peerId) -> bool {
        if (peerId >= s_nNodes) return false;
        auto bbm = DynamicCast<BleNetDevice>(s_bleDevices.Get(nodeId))->GetBBManager();
        Mac16Address addr = Mac16Address::ConvertFrom(s_bleDevices.Get(peerId)->GetAddress());
        return bbm->LinkExists(addr);
    };
    tx.seenInsert = [](uint32_t, uint64_t) -> bool { return true; };

    s_engine.Init(cfg, tx);
    s_engine.onDelivery = [](uint32_t nodeId, uint32_t pktSize, uint64_t owdUs) {
        if (s_ctx->perPktDeliveryHook)
            s_ctx->perPktDeliveryHook(nodeId, pktSize, owdUs);
        if (s_ctx->earlyStop) Simulator::Stop(MilliSeconds(1));
    };
}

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
    g_rxSockets.clear();
    g_sourceSeq = 0;
    g_sduSentCount = 0;
    s_engine = AodvEngine();
    s_zrp = ZrpEngine();
    s_cluster = ClusterEngine();

    s_nNodes = 50;
    s_maxPeers = rc.maxPeers;
    g_srcNode = 0;
    g_dstNode = 49;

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

    // Set routing mode for BleNode
    if (rc.routingMode == 0)
        g_routingMode = RoutingMode::FLOOD;
    else
        g_routingMode = RoutingMode::AOMDV;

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
    g_rxSockets.resize(s_nNodes);

    // SimContext
    s_ctx = std::make_shared<SimContext>();
    s_ctx->AllocNodeVectors(s_nNodes);
    s_ctx->earlyStop = (s_simTime <= 15.0);
    g_nodeBleMacTx.assign(s_nNodes, 0);
    g_nodeBleMacTxDrop.assign(s_nNodes, 0);
    g_nodeBleMacRx.assign(s_nNodes, 0);
    g_nodeBleMacRxErr.assign(s_nNodes, 0);
    g_nodeTxWinSkip.assign(s_nNodes, 0);

    // Init routing engine (for AODV/ZRP/Cluster)
    if (rc.routingMode != 0)
        InitEngine(rc.routingMode);

    // BleConfig/SimConfig
    BleConfig ble;
    ble.connIntervalUnits = s_ciUnits;
    ble.maxConn = s_maxPeers;
    ble.noLoss = true;
    ble.txWindowMs = s_txWindowMs;

    SimConfig sim;
    sim.nNodes = s_nNodes;
    sim.simTime = s_simTime;
    sim.packetSize = s_packetSize;
    sim.ttl = 50;
    sim.routingMode = (rc.routingMode <= 3) ? rc.routingMode : 2;
    sim.dataStartTime = s_dataStartTime;
    sim.linkRange = s_linkRange;

    g_sourceInterval = MicroSeconds(static_cast<uint64_t>(s_ciUnits * 1250));

    // Install BleNode on each node
    for (uint32_t i = 0; i < s_nNodes; ++i) {
        auto app = CreateObject<BleNode>();
        app->Configure(ble, sim, s_ctx, s_bleDevices, s_nodes);
        if (rc.routingMode != 0)
            app->SetRoutingCallbacks(AomdvAdapter::MakeEngineCallbacks(s_engine));
        s_nodes.Get(i)->AddApplication(app);
        app->SetStartTime(Seconds(0.0));
        app->SetStopTime(Seconds(s_simTime + 0.5));
    }
    if (rc.routingMode != 0) {
        s_engine.onRouteFound = [](uint32_t src, uint32_t dst,
                                   const std::vector<uint32_t>& path) {
            auto* node = BleNode::GetInstance(src);
            if (node) node->NotifyRouteFound(src, dst, path);
        };
    }

    // ZRP init
    if (rc.routingMode == 4) {
        ZrpCallbacks zcb;
        zcb.sendUnicast = [](uint32_t from, uint32_t to, Ptr<Packet> p) { SendUnicastLocal(from, to, p); };
        zcb.broadcast = [](uint32_t from, uint32_t excl, Ptr<Packet> p) { BroadcastLocal(from, excl, p); };
        zcb.getPeers = [](uint32_t nodeId) { return GetConnectedPeers(nodeId); };
        zcb.sendDataHop = [](uint32_t from, uint32_t nh, Ptr<Packet> p) { SendUnicastLocal(from, nh, p); };
        s_zrp.Init(s_nNodes, ZrpConfig{}, zcb);
    }

    // Cluster init
    if (rc.routingMode == 5) {
        ClusterCallbacks ccb;
        ccb.sendUnicast = [](uint32_t from, uint32_t to, Ptr<Packet> p) { SendUnicastLocal(from, to, p); };
        ccb.broadcast = [](uint32_t from, uint32_t excl, Ptr<Packet> p) { BroadcastLocal(from, excl, p); };
        ccb.getPeers = [](uint32_t nodeId) { return GetConnectedPeers(nodeId); };
        ccb.sendDataHop = [](uint32_t from, uint32_t nh, Ptr<Packet> p) { SendUnicastLocal(from, nh, p); };
        ccb.sendRreq = [](uint32_t src, uint32_t dst) { s_engine.SendRreq(src, dst); };
        ccb.sendData = [](uint32_t src, uint32_t dst, uint32_t seq,
                          Ptr<Packet> p, uint32_t txUs) {
            s_engine.SendData(src, dst, seq, p, txUs);
        };
        s_cluster.Init(s_nNodes, ClusterConfig{}, ccb);
    }

    // Dynamic link creation
    Simulator::Schedule(Seconds(0.5), &TryCreateDynamicLinks);

    // Route discovery
    if (rc.routingMode == 0) {
        // Flood: no discovery needed
    } else if (rc.routingMode == 4) {
        Simulator::Schedule(Seconds(0.7), []() { s_zrp.StartBeacons(s_nNodes, s_simTime); });
        Simulator::Schedule(Seconds(2.0), []() { s_zrp.SendIerp(g_srcNode, g_dstNode); });
    } else if (rc.routingMode == 5) {
        Simulator::Schedule(Seconds(0.7), []() { s_cluster.StartElection(s_nNodes, s_simTime); });
        Simulator::Schedule(Seconds(2.0), []() { s_engine.SendRreq(g_srcNode, g_dstNode); });
    } else {
        Simulator::Schedule(Seconds(0.7), []() { s_engine.SendRreq(g_srcNode, g_dstNode); });
    }

    // Data source
    if (rc.routingMode == 0) {
        auto srcApp = DynamicCast<BleNode>(s_nodes.Get(g_srcNode)->GetApplication(0));
        srcApp->ScheduleSourceWithRouteWait(s_dataStartTime);
    } else {
        Simulator::Schedule(Seconds(s_dataStartTime), &CreditSourceTickRC);
    }

    // Run
    Simulator::Stop(Seconds(s_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // Results
    double dataDurS = std::max(0.01, s_simTime - s_dataStartTime - 2.0);
    uint32_t delivered = s_engine.deliveredCount;
    if (rc.routingMode == 0) delivered = s_ctx->dstDeliveredCount;
    uint32_t sent = g_sduSentCount > 0 ? g_sduSentCount : g_sourceSeq;
    double pdr = (sent > 0) ? 100.0 * delivered / sent : 0.0;
    double avgOwdMs = 0.0;
    if (rc.routingMode == 0 && s_ctx->dstDeliveredCount > 0)
        avgOwdMs = static_cast<double>(s_ctx->dstLatencySumUs) / s_ctx->dstDeliveredCount / 1000.0;
    else if (s_engine.deliveredCount > 0)
        avgOwdMs = static_cast<double>(s_engine.latencySumUs) / s_engine.deliveredCount / 1000.0;
    double tputKbps = static_cast<double>(delivered) * s_packetSize * 8.0 / 1000.0 / dataDurS;

    uint64_t totalSkip = 0;
    for (uint32_t i = 0; i < s_nNodes; ++i) totalSkip += g_nodeTxWinSkip[i];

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
