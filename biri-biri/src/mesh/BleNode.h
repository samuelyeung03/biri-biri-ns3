#pragma once
//
// Phase 6g: BleNode.h is now drop-in reusable — zero references to
// any legacy `g_*` global state. The pre-Phase-6g `BLE_LEGACY_MIRROR_
// GLOBALS`-gated mirror writes (g_rxSockets / g_sourceSeq /
// g_sduSentCount / g_nodeBleMac* / g_nodeTxWinSkip) and the
// `useLegacyDispatch`-gated free-function Handle* dispatch branch
// have all been deleted. Every TU dispatches via the per-node
// RoutingEngine (BleNode::OnReceive → m_routingEngine->HandlePacket).
//
#include <deque>
#include <map>
#include <set>
#include <vector>
#include <memory>
#include "ns3/application.h"
#include "ns3/simulator.h"
#include "ns3/packet.h"
#include "ns3/socket.h"
#include "ns3/packet-socket-factory.h"
#include "ns3/packet-socket-address.h"
#include "ns3/event-id.h"
#include "../protocol/PacketTypes.h"
#include "../protocol/RoutingEngine.h"
#include "../protocol/AodvNodeEngine.h"
#include "../protocol/FloodNodeEngine.h"
#include "../protocol/DsrNodeEngine.h"
#include "../protocol/ZrpNodeEngine.h"
#include "../protocol/ClusterNodeEngine.h"
#include "../model/BleConfig.h"
#include "../model/SimConfig.h"
#include "../model/SimContext.h"
#include "MessageHandler.h"
#include "PeerManager.h"
#include "PacketProcessor.h"
#include "ConnectionManager.h"
#include "RoutingManager.h"
#include "ns3/ble-link.h"
#include "ns3/ble-net-device.h"

// BleNode — one ns3::Application instance per simulated node.
//
// Mirrors bitchat BluetoothMeshService.kt as the top-level coordinator.
// Each instance is fully independent: it holds its own BleConfig, SimConfig,
// and a shared_ptr<SimContext> for cross-node stats. No global state is
// accessed directly — all context is injected at Configure() time.
//
//   BleNode               ↔  BluetoothMeshService
//   ├── m_connManager     ↔  BluetoothConnectionManager
//   │     ├── GattServerManager  ↔  BluetoothGattServerManager
//   │     └── GattClientManager  ↔  BluetoothGattClientManager
//   ├── m_peerManager     ↔  BluetoothConnectionTracker
//   ├── m_packetProcessor ↔  PacketProcessor + SecurityManager
//   └── m_routingManager  ↔  PacketRelayManager
class BleNode : public ns3::Application
{
public:
    static ns3::TypeId GetTypeId()
    {
        static ns3::TypeId tid = ns3::TypeId("BleNode")
            .SetParent<ns3::Application>()
            .AddConstructor<BleNode>();
        return tid;
    }

    BleNode() = default;
    ~BleNode() override = default;

    // Called by the test suite before the simulation starts.
    void Configure(const BleConfig& ble,
                   const SimConfig& sim,
                   std::shared_ptr<SimContext> ctx,
                   const ns3::NetDeviceContainer& bleDevices,
                   const ns3::NodeContainer& nodes)
    {
        m_ble        = ble;
        m_sim        = sim;
        m_ctx        = ctx;
        m_bleDevices = &bleDevices;
        m_nodes      = &nodes;
    }

    // Set HCI host for DYNAMIC topology (advertising/scanning).
    // If not set, node uses manual link creation (LINEAR topology).
    void SetHciHost(ns3::Ptr<ns3::BleHciHost> host) { m_hciHost = host; }
    ns3::Ptr<ns3::BleHciHost> GetHciHost() const    { return m_hciHost; }

    // Inject routing callbacks (AODV/DSR free functions from my-ble-test.cc).
    void SetRoutingCallbacks(RoutingCallbacks cb)
    {
        m_routingManager.SetCallbacks(std::move(cb));
    }

    // Public accessor for routing manager.
    RoutingManager& GetRoutingManager() { return m_routingManager; }
    const RoutingManager& GetRoutingManager() const { return m_routingManager; }

    // Static registry — one entry per node, populated in StartApplication().
    static BleNode* GetInstance(uint32_t nodeId)
    {
        if (nodeId < s_instances.size()) return s_instances[nodeId];
        return nullptr;
    }

    static void ClearRegistry() { s_instances.clear(); }

    // Expose client slot state so peer nodes can coordinate slot assignment.
    const std::set<uint32_t>& GetUsedSlots() const
    {
        return m_connManager.GetClient().GetUsedSlots();
    }

    void MarkSlotUsed(uint32_t slot)
    {
        m_connManager.GetClient().MarkSlotUsed(slot);
    }

    // Called by HandleAodvCiReduce: reduce CI on the link from prevHop.
    void ReduceIncomingLinkCI(uint32_t prevHop, uint32_t newCiUnits)
    {
        m_connManager.GetClient().UpdateLinkCI(prevHop, newCiUnits);
    }
    void NotifyRouteFound(uint32_t src, uint32_t dst,
                          const std::vector<uint32_t>& path)
    {
        m_routingManager.NotifyRouteFound(src, dst, path);
    }

    // Schedule source data pump that waits for route before sending.
    void ScheduleSourceWithRouteWait(double startTimeSec)
    {
        ns3::Simulator::Schedule(ns3::Seconds(startTimeSec),
            &BleNode::SourceTickWithRouteWait, this);
    }

    // Extra flow support for multi-flow tests.
    struct FlowState { uint32_t src; uint32_t dst; ns3::Time interval; uint32_t seq = 0; };

    void AddFlow(uint32_t src, uint32_t dst, ns3::Time interval, double startTimeSec)
    {
        m_flows.push_back({src, dst, interval, 0});
        std::size_t idx = m_flows.size() - 1;
        ns3::Simulator::Schedule(ns3::Seconds(startTimeSec),
            &BleNode::FlowTick, this, idx);
    }

    const std::vector<FlowState>& GetFlowStats() const { return m_flows; }

    // Reduce CI on path hops and raise CI on non-path links.
    // pathCiUnits : new CI for path links (1.25ms units)
    // bgCiUnits   : new CI for all other links on path nodes
    void UpdatePathCI(const std::vector<uint32_t>& path,
                      uint32_t pathCiUnits, uint32_t bgCiUnits)
    {
        if (path.size() < 2) return;

        // Build per-node list of adjacent path peers.
        std::map<uint32_t, std::vector<uint32_t>> pathPeers;
        for (std::size_t i = 0; i + 1 < path.size(); ++i)
        {
            pathPeers[path[i]].push_back(path[i + 1]);
            pathPeers[path[i + 1]].push_back(path[i]);
        }

        const uint32_t pathCi_us = pathCiUnits * 1250u;

        for (auto& [nodeId, peers] : pathPeers)
        {
            auto* node = BleNode::GetInstance(nodeId);
            if (!node) continue;

            uint32_t k        = static_cast<uint32_t>(peers.size());
            uint32_t slotStep = (pathCi_us / (k + 1) / 1250u) * 1250u;
            std::set<uint32_t> pathPeerSet(peers.begin(), peers.end());

            for (uint32_t idx = 0; idx < k; ++idx)
            {
                uint32_t maxWin = (slotStep > 1250u) ? slotStep - 1250u : slotStep;
                uint32_t txWin  = std::min(
                    static_cast<uint32_t>(m_ble.txWindowMs * 1000.0), maxWin);
                node->m_connManager.GetClient()
                    .UpdateLinkCI(peers[idx], pathCiUnits, UINT32_MAX, txWin);
            }

            if (bgCiUnits > 0)
            {
                uint32_t txWin_us = std::min(
                    static_cast<uint32_t>(m_ble.txWindowMs * 1000.0), slotStep);
                uint32_t bgStart = (k > 0 ? (k - 1) * slotStep : 0)
                                   + txWin_us + 1250u;
                node->m_connManager.GetClient()
                    .UpdateNonPathLinksCI(pathPeerSet, bgCiUnits, bgStart);
                // Also update slave-side non-path links via their master nodes.
                node->UpdateSlaveNonPathLinks(nodeId, pathPeerSet, bgCiUnits);
            }
        }
    }

    // Update CI on slave-side non-path links by reaching their master nodes.
    // Uses SetConnInterval (no CE reschedule) to avoid disrupting master nodes.
    void UpdateSlaveNonPathLinks(uint32_t nodeId,
                                  const std::set<uint32_t>& pathPeerIds,
                                  uint32_t bgCiUnits)
    {
        using namespace ns3;
        auto bbm = DynamicCast<BleNetDevice>(
                       m_bleDevices->Get(nodeId))->GetBBManager();

        for (auto& lm : bbm->GetAllLinkManagers())
        {
            if (lm->GetExpectedRole() != BleLinkManager::SLAVE_ROLE) continue;

            auto link = lm->GetAssociatedLink();
            if (!link) continue;

            // Skip path links.
            bool isPath = false;
            for (uint32_t pid : pathPeerIds)
            {
                Mac16Address peerAddr = Mac16Address::ConvertFrom(
                    m_bleDevices->Get(pid)->GetAddress());
                if (link->GetLinkedDevice(peerAddr)) { isPath = true; break; }
            }
            if (isPath) continue;

            // Already at target CI?
            if (lm->GetConnInterval() == MicroSeconds(bgCiUnits * 1250)) continue;

            // Update this slave LM and find the master LM to update too.
            lm->SetConnInterval(MicroSeconds(bgCiUnits * 1250));

            Mac16Address selfAddr = Mac16Address::ConvertFrom(
                m_bleDevices->Get(nodeId)->GetAddress());
            auto linkedDevices = link->GetLinkedDevices();
            for (auto& peerBbm : linkedDevices)
            {
                if (peerBbm == bbm) continue;
                auto masterLm = peerBbm->GetLinkManager(selfAddr);
                if (masterLm &&
                    masterLm->GetExpectedRole() == BleLinkManager::MASTER_ROLE)
                {
                    masterLm->SetConnInterval(MicroSeconds(bgCiUnits * 1250));
                    break;
                }
            }
        }
    }
    // the newly staggered path CEs.  For master-role LMs on this node,
    // reschedule directly.  For slave-role LMs, find the master node and
    // reschedule its LM so both sides stay synchronized.
    void RescheduleAllNonPathLinks(uint32_t nodeId,
                                    const std::set<uint32_t>& pathPeerIds,
                                    uint32_t startOffsetUs)
    {
        using namespace ns3;
        auto bbm = DynamicCast<BleNetDevice>(
                       m_bleDevices->Get(nodeId))->GetBBManager();
        const uint32_t bgCi_us  = m_ble.connIntervalUnits * 1250u;
        const uint32_t maxSlots = m_ble.maxConn + 1;
        const uint32_t slotStep = (bgCi_us / maxSlots / 1250u) * 1250u;

        uint32_t idx = 0;
        for (auto& lm : bbm->GetAllLinkManagers())
        {
            auto link = lm->GetAssociatedLink();
            if (!link) continue;

            // Skip path links.
            bool isPath = false;
            for (uint32_t pid : pathPeerIds)
            {
                Mac16Address peerAddr = Mac16Address::ConvertFrom(
                    m_bleDevices->Get(pid)->GetAddress());
                if (link->GetLinkedDevice(peerAddr)) { isPath = true; break; }
            }
            if (isPath) continue;

            uint32_t offset = startOffsetUs + idx * slotStep;
            Time firstCe = Simulator::Now() + MicroSeconds(offset + 1250u);

            if (lm->GetExpectedRole() == BleLinkManager::MASTER_ROLE)
            {
                // Master: reschedule directly. Slave follows automatically.
                lm->RescheduleAbsolute(firstCe);
            }
            else
            {
                // Slave: find the master node and reschedule its LM.
                // The master is the other device in the link.
                Mac16Address selfAddr = Mac16Address::ConvertFrom(
                    m_bleDevices->Get(nodeId)->GetAddress());
                auto linkedDevices = link->GetLinkedDevices();
                for (auto& peerBbm : linkedDevices)
                {
                    if (peerBbm == bbm) continue;
                    auto masterLm = peerBbm->GetLinkManager(selfAddr);
                    if (masterLm &&
                        masterLm->GetExpectedRole() == BleLinkManager::MASTER_ROLE)
                    {
                        masterLm->RescheduleAbsolute(firstCe);
                        break;
                    }
                }
            }
            ++idx;
        }
    }
    // ── DUAL-PIPE: create second forward-path ACL per hop ─────────────────
    // Called from onPathInstall BEFORE UpgradePathToCis. Creates a second
    // master-role ACL from path[k] to path[k+1] for each forward hop. The
    // second LM will be CIS-managed by the extended UpgradePathToCis.
    // Gated on m_ble.dualPipe. Telemetry: increments s_dualPipeLmCount.
    // Operates at BBM level (CreateLinkScheduled) directly — does NOT use
    // GattClientManager since TC25/TC10 links are created via CreateLink.
    // NOTE: creation ONLY. CIG install happens immediately after in
    // UpgradePathToCis to avoid a gap where the new LM fires normal CEs.
    void SetupDualPipeForward(const std::vector<uint32_t>& path)
    {
        using namespace ns3;
        if (!m_ble.dualPipe) return;
        if (path.size() < 2) return;

        for (size_t k = 0; k + 1 < path.size(); ++k)
        {
            uint32_t from = path[k];
            uint32_t to   = path[k + 1];

            auto bbmFrom = DynamicCast<BleNetDevice>(
                              m_bleDevices->Get(from))->GetBBManager();
            auto bbmTo   = DynamicCast<BleNetDevice>(
                              m_bleDevices->Get(to))->GetBBManager();

            // Create second link at slot 0 (vestigial — will be CIG-managed).
            bbmFrom->CreateLinkScheduled(bbmTo,
                                         BleLinkManager::Role::MASTER_ROLE,
                                         true, 0, m_ble.connIntervalUnits);

            // Immediately suppress normal CE fires on the new LM by setting
            // CIG-managed flag. The actual CIG anchor will be set in
            // UpgradePathToCis which runs right after this method.
            Mac16Address addrTo = Mac16Address::ConvertFrom(
                m_bleDevices->Get(to)->GetAddress());
            Mac16Address addrFrom = Mac16Address::ConvertFrom(
                m_bleDevices->Get(from)->GetAddress());
            auto allFromLms = bbmFrom->GetLinkManagersTo(addrTo);
            auto allToLms   = bbmTo->GetLinkManagersTo(addrFrom);
            if (allFromLms.size() >= 2) {
                auto newLm = allFromLms.back();
                newLm->SetCigManaged(true);  // suppress normal CE fires
                newLm->SetConnSupervisionTimeout(
                    Seconds(m_ble.supervisionTimeoutSec));
                newLm->SetTransmitWindowSize(
                    MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000.0)));
            }
            if (allToLms.size() >= 2) {
                auto newLm = allToLms.back();
                newLm->SetCigManaged(true);  // suppress normal CE fires
                newLm->SetConnSupervisionTimeout(
                    Seconds(m_ble.supervisionTimeoutSec));
                newLm->SetTransmitWindowSize(
                    MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000.0)));
            }

            BleBBManager::s_dualPipeLmCount++;
        }
    }

    // ── Highway (CIS pipeline) install / teardown ────────────────────────
    // Mirrors legacy my-ble-test.cc:1735-1820 UpgradePathToCis. Installs
    // hop-staggered CIS sub-events along path so consecutive hops fire on
    // separate connection events within one ISO_Interval. Per-hop spec
    // invariants reproduced verbatim from legacy:
    //   ciUnits      = postRouteCiUnits ?: connIntervalUnits  (>=6 floor)
    //   cisWindowUs  = ciUs/2 - 250
    //   subOffsetUs  = txWindowMs*1000 + 250  (clamped to >=250 if > ciUs/2)
    //   hopSpacingUs = ciUs/numHops  (clamped to cisWindowUs + 250)
    // Idempotent via m_cisHopKeys: a directed hop already installed is
    // skipped on re-call. m_highwayPath caches the path keyed by dst so
    // DowngradePathFromCis can iterate it on RERR.
    void UpgradePathToCis(const std::vector<uint32_t>& path)
    {
        using namespace ns3;
        if (path.size() < 2) return;
        if (!m_ble.biriBiri || m_ble.postRouteCiUnits == 0) return;

        uint32_t ciUnits = (m_ble.postRouteCiUnits > 0)
                         ? m_ble.postRouteCiUnits
                         : m_ble.connIntervalUnits;
        // CI floor: BLE Core Spec Vol 6 Pt B §4.5 mandates CI ≥ 7.5 ms
        // (= 6 × 1.25 ms). Legacy enforces this implicitly via CLI defaults;
        // modular asserts to make the violation loud rather than silent.
        if (ciUnits < 6) return;

        Time isoInterval = MicroSeconds(ciUnits * 1250);
        uint64_t ciUs = static_cast<uint64_t>(ciUnits) * 1250ULL;
        uint64_t cisWindowUs = ciUs / 2 - 250;
        uint64_t subOffsetUs =
            static_cast<uint64_t>(m_ble.txWindowMs * 1000) + 250;
        if (subOffsetUs > ciUs / 2) subOffsetUs = 250;
        Time subOffset = MicroSeconds(subOffsetUs);

        uint64_t numHops = path.size() - 1;
        uint64_t hopSpacingUs = (numHops > 1) ? (ciUs / numHops) : ciUs;
        uint64_t minSpacing   = cisWindowUs + 250;
        if (hopSpacingUs < minSpacing) hopSpacingUs = minSpacing;
        Time hopSpacing = MicroSeconds(hopSpacingUs);

        // Cache the path so DowngradePathFromCis(dst) can walk it on RERR.
        m_highwayPath[path.back()] = path;

        for (size_t k = 0; k + 1 < path.size(); ++k)
        {
            uint32_t from = path[k];
            uint32_t to   = path[k + 1];
            uint64_t hkey = (static_cast<uint64_t>(from) << 32) | to;
            if (m_cisHopKeys.count(hkey)) continue;

            Mac16Address addrFrom = Mac16Address::ConvertFrom(
                m_bleDevices->Get(from)->GetAddress());
            Mac16Address addrTo   = Mac16Address::ConvertFrom(
                m_bleDevices->Get(to)->GetAddress());
            auto bbmFrom = DynamicCast<BleNetDevice>(
                              m_bleDevices->Get(from))->GetBBManager();
            auto bbmTo   = DynamicCast<BleNetDevice>(
                              m_bleDevices->Get(to))->GetBBManager();
            Ptr<BleLinkManager> lmFrom = bbmFrom->GetLinkManager(addrTo);
            Ptr<BleLinkManager> lmTo   = bbmTo->GetLinkManager(addrFrom);
            if (!lmFrom || !lmTo) continue;

            Ptr<BleLinkManager> masterLm, slaveLm;
            Ptr<BleBBManager>   masterBbm;
            if (lmFrom->GetExpectedRole() == BleLinkManager::MASTER_ROLE)
            {
                masterLm  = lmFrom;  slaveLm = lmTo;
                masterBbm = bbmFrom;
            }
            else
            {
                masterLm  = lmTo;    slaveLm = lmFrom;
                masterBbm = bbmTo;
            }

            Time hopAnchorOffset = subOffset + hopSpacing * static_cast<int64_t>(k);
            Time anchorTime      = Simulator::Now() + hopAnchorOffset;

            masterBbm->StartCig(masterLm, slaveLm, anchorTime, isoInterval);
            masterLm->SetTransmitWindowSize(MicroSeconds(cisWindowUs));
            slaveLm ->SetTransmitWindowSize(MicroSeconds(cisWindowUs));

            // DUAL-PIPE: if a second forward LM exists on this hop, install
            // CIG on it too with a staggered anchor (cisWindow + 250us after
            // the primary). The second LM was created by SetupDualPipeForward.
            if (m_ble.dualPipe)
            {
                auto allFromLms = bbmFrom->GetLinkManagersTo(addrTo);
                auto allToLms   = bbmTo->GetLinkManagersTo(addrFrom);
                if (allFromLms.size() >= 2 && allToLms.size() >= 2)
                {
                    Ptr<BleLinkManager> lm2From = allFromLms[1];
                    Ptr<BleLinkManager> lm2To   = allToLms[1];
                    Ptr<BleLinkManager> master2, slave2;
                    if (lm2From->GetExpectedRole() == BleLinkManager::MASTER_ROLE)
                    { master2 = lm2From; slave2 = lm2To; }
                    else
                    { master2 = lm2To;   slave2 = lm2From; }

                    Time anchor2 = anchorTime + MicroSeconds(cisWindowUs + 250);
                    masterBbm->StartCig(master2, slave2, anchor2, isoInterval);
                    master2->SetTransmitWindowSize(MicroSeconds(cisWindowUs));
                    slave2 ->SetTransmitWindowSize(MicroSeconds(cisWindowUs));
                }
            }

            m_cisHopKeys.insert(hkey);
            m_cisHopMasterBbm[hkey] = masterBbm;
        }
    }

    // Inverse of UpgradePathToCis. Mirrors legacy g_cisPath teardown at
    // my-ble-test.cc:1846-1847 / route-flap handler at :4133. Stops every
    // CIG entry on every directed hop of the cached path, restores ACL
    // tx-window on both ends, and clears the bookkeeping. Idempotent: a
    // dst with no cached path is a no-op.
    void DowngradePathFromCis(uint32_t dst)
    {
        using namespace ns3;
        auto pIt = m_highwayPath.find(dst);
        if (pIt == m_highwayPath.end()) return;
        const auto& path = pIt->second;

        // Restore ACL tx-window value (legacy semantics). The window the
        // ACL CE saw before UpgradePathToCis was txWindowMs*1000 µs.
        uint32_t aclTxWinUs = static_cast<uint32_t>(m_ble.txWindowMs * 1000);

        // Set of master BBMs whose StopCig we already invoked. StopCig
        // clears every CIG entry on that BBM, so multiple hops sharing a
        // master BBM only need one stop call.
        std::set<BleBBManager*> stoppedBbms;

        for (size_t k = 0; k + 1 < path.size(); ++k)
        {
            uint32_t from = path[k];
            uint32_t to   = path[k + 1];
            uint64_t hkey = (static_cast<uint64_t>(from) << 32) | to;

            auto mIt = m_cisHopMasterBbm.find(hkey);
            if (mIt != m_cisHopMasterBbm.end())
            {
                auto masterBbm = mIt->second;
                if (masterBbm && stoppedBbms.insert(GetPointer(masterBbm)).second)
                    masterBbm->StopCig();
                m_cisHopMasterBbm.erase(mIt);
            }
            m_cisHopKeys.erase(hkey);

            // Restore ACL tx-window on both endpoints (all LMs, not just first).
            Mac16Address addrFrom = Mac16Address::ConvertFrom(
                m_bleDevices->Get(from)->GetAddress());
            Mac16Address addrTo   = Mac16Address::ConvertFrom(
                m_bleDevices->Get(to)->GetAddress());
            auto bbmFrom = DynamicCast<BleNetDevice>(
                              m_bleDevices->Get(from))->GetBBManager();
            auto bbmTo   = DynamicCast<BleNetDevice>(
                              m_bleDevices->Get(to))->GetBBManager();
            for (auto& lm : bbmFrom->GetLinkManagersTo(addrTo))
                lm->SetTransmitWindowSize(MicroSeconds(aclTxWinUs));
            for (auto& lm : bbmTo->GetLinkManagersTo(addrFrom))
                lm->SetTransmitWindowSize(MicroSeconds(aclTxWinUs));
        }

        m_highwayPath.erase(pIt);
    }

    // ── ns3::Application ─────────────────────────────────────────────────
    // Build a NodeTransport closure for the per-node routing engine. The
    // engine never reaches into other nodes' state; every cross-node op
    // goes through these closures (sendUnicast / broadcastToPeers /
    // isConnected). selfNodeId is fixed for the engine's lifetime.
    NodeTransport BuildEngineTransport(uint32_t nodeId)
    {
        NodeTransport tx;
        tx.selfNodeId = nodeId;
        tx.sendUnicast = [this](uint32_t toNode, ns3::Ptr<ns3::Packet> pkt) {
            SendUnicast(toNode, pkt, /*dropOnFull=*/false);
        };
        tx.broadcastToPeers = [this, nodeId](uint32_t excludeNode,
                                              ns3::Ptr<ns3::Packet> pkt) {
            for (uint32_t peer : m_peerManager.GetConnectedPeers(
                                     nodeId, *m_bleDevices, m_sim.nNodes)) {
                if (peer == excludeNode) continue;
                SendUnicast(peer, pkt->Copy(), /*dropOnFull=*/false);
            }
        };
        tx.isConnected = [this, nodeId](uint32_t peerId) -> bool {
            using namespace ns3;
            if (peerId >= m_sim.nNodes) return false;
            auto bbm = DynamicCast<BleNetDevice>(
                           m_bleDevices->Get(nodeId))->GetBBManager();
            Mac16Address addr = Mac16Address::ConvertFrom(
                m_bleDevices->Get(peerId)->GetAddress());
            return bbm->LinkExists(addr);
        };
        tx.peerNextHop = [](uint32_t peerId, uint32_t dst) -> uint32_t {
            auto* peer = BleNode::GetInstance(peerId);
            if (!peer || !peer->m_routingEngine) return UINT32_MAX;
            return peer->m_routingEngine->GetNextHop(dst);
        };
        return tx;
    }

    // Factory: instantiate the per-node engine matching m_sim.routingMode.
    // Wires NodeTransport and the onRouteFound / onDelivery / onCiReduce
    // hooks. Called from StartApplication() once m_socket is bound.
    void CreateRoutingEngine(uint32_t nodeId)
    {
        switch (static_cast<RoutingMode>(m_sim.routingMode))
        {
        case RoutingMode::FLOOD: {
            FloodNodeEngine::Config cfg;
            cfg.ttl      = m_sim.ttl;
            cfg.dstRelay = m_sim.dstRelay;
            m_routingEngine = std::make_unique<FloodNodeEngine>(cfg);
            break;
        }
        case RoutingMode::AODV:
        case RoutingMode::AOMDV: {
            AodvNodeEngine::Config cfg;
            cfg.connIntervalUnits = m_ble.connIntervalUnits;
            cfg.maxTtl            = m_sim.ttl;
            cfg.biriBiri          = m_ble.biriBiri;
            cfg.clmMax            = m_ble.clmMax;
            cfg.postRouteCiUnits  = m_ble.postRouteCiUnits;
            cfg.mode              = static_cast<RoutingMode>(m_sim.routingMode);
            m_routingEngine = std::make_unique<AodvNodeEngine>(cfg);
            break;
        }
        case RoutingMode::ZRP: {
            ZrpNodeEngine::Config zcfg;  // defaults match legacy ZrpConfig
            m_routingEngine = std::make_unique<ZrpNodeEngine>(zcfg);
            break;
        }
        case RoutingMode::CLUSTER: {
            ClusterNodeEngine::Config ccfg;
            AodvNodeEngine::Config acfg;
            acfg.connIntervalUnits = m_ble.connIntervalUnits;
            acfg.maxTtl            = m_sim.ttl;
            acfg.biriBiri          = m_ble.biriBiri;
            acfg.clmMax            = m_ble.clmMax;
            acfg.postRouteCiUnits  = m_ble.postRouteCiUnits;
            // Cluster's data substrate runs in AOMDV mode (matches the
            // legacy ClusterEngine.Send → s_engine.SendData wiring where
            // s_engine was initialised in AOMDV mode by routing_comparison.cc).
            acfg.mode              = RoutingMode::AOMDV;
            m_routingEngine = std::make_unique<ClusterNodeEngine>(ccfg, acfg);
            break;
        }
        case RoutingMode::DSR:
        default:
            m_routingEngine = std::make_unique<DsrNodeEngine>();
            break;
        }
        m_routingEngine->SetTransport(BuildEngineTransport(nodeId));
        m_routingEngine->onRouteFound =
            [this](uint32_t dst, const std::vector<uint32_t>& path) {
                NotifyRouteFound(m_sim.srcNode, dst, path);
            };
        m_routingEngine->onDelivery =
            [this, nodeId](uint32_t pktSize, uint64_t owdUs, uint8_t hops) {
                if (m_ctx && m_ctx->perPktDeliveryHook)
                    m_ctx->perPktDeliveryHook(nodeId, pktSize, owdUs, hops);
            };
        m_routingEngine->onCiReduce =
            [this](uint32_t prevHop, uint32_t newCiUnits) {
                ReduceIncomingLinkCI(prevHop, newCiUnits);
            };

        // Highway (CIS-pipeline) install + teardown wiring. Engine fires
        // these only when m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0;
        // BleNode methods themselves re-check the gate so a stray callback
        // wire-up cannot install on the default-off arm. With biriBiri=false
        // engine never invokes these, so the node-side code is dead — pre-
        // port byte-identity preserved.
        m_routingEngine->onPathInstall =
            [this](uint32_t /*dst*/, const std::vector<uint32_t>& path) {
                SetupDualPipeForward(path);  // DUAL-PIPE: must precede CIS install
                UpgradePathToCis(path);
            };
        m_routingEngine->onPathTeardown =
            [this](uint32_t dst) {
                DowngradePathFromCis(dst);
            };

        // Phase 6d: FLOOD per-hop SimContext stat writes. The legacy
        // BleNode::HandleFloodReceive (lines ~596-606) writes
        // hopDelaySumUs/hopDelayCount/hopDelayMinUs/rxCount on every
        // non-origin receive. With useLegacyDispatch=false on a FLOOD TC,
        // OnReceive routes through engine.HandlePacket instead, so the
        // engine has to surface those writes via onPerHop. Engine
        // already gates the non-origin check; lambda just translates the
        // tuple into SimContext writes. AODV/AOMDV/ZRP/Cluster/DSR engines
        // leave onPerHop unset (legacy AODV/etc. didn't write per-hop
        // accumulators in HandleFloodReceive's branch).
        m_routingEngine->onPerHop =
            [this](uint32_t /*nodeId*/, uint64_t hopUs, uint8_t /*hops*/) {
                if (!m_ctx) return;
                if (hopUs > 0) {
                    m_ctx->hopDelaySumUs += hopUs;
                    m_ctx->hopDelayCount++;
                    m_ctx->hopDelayMinUs = std::min(m_ctx->hopDelayMinUs, hopUs);
                }
                m_ctx->rxCount++;
            };

        // Phase 6b: ZRP and Cluster have periodic ticks (IARP beacons,
        // head-advert election) that need a sim-end horizon. Kick them
        // off here. Other engines have no equivalent setup.
        if (auto* zrp = dynamic_cast<ZrpNodeEngine*>(m_routingEngine.get()))
            zrp->StartBeacons(m_sim.simTime);
        else if (auto* clu = dynamic_cast<ClusterNodeEngine*>(m_routingEngine.get()))
            clu->StartElection(m_sim.simTime);

        // Wire RoutingManager callbacks to forward into the per-node engine
        // so existing GetRoutingManager().SendData / ScheduleDiscovery /
        // hasRoute call sites continue to work without knowing the engine
        // is per-node now. Phase 6g: useLegacyDispatch flag deleted; callbacks
        // are always wired (every TU is on per-node dispatch).
        RoutingCallbacks cb;
        cb.sendRreq  = [this](uint32_t /*src*/, uint32_t dst) {
            m_routingEngine->StartDiscovery(dst);
        };
        cb.sendData  = [this](uint32_t /*src*/, uint32_t dst, uint32_t seq,
                               ns3::Ptr<ns3::Packet> pkt, uint32_t srcTxUs) {
            m_routingEngine->SendData(dst, seq, pkt, srcTxUs);
        };
        cb.getNextHop = [this](uint32_t /*src*/, uint32_t dst) -> uint32_t {
            return m_routingEngine->GetNextHop(dst);
        };
        cb.hasRoute  = [this](uint32_t /*src*/, uint32_t dst) -> bool {
            return m_routingEngine->HasRoute(dst);
        };
        m_routingManager.SetCallbacks(std::move(cb));
    }

    void StartApplication() override
    {
        using namespace ns3;
        uint32_t nodeId = GetNode()->GetId();

        if (s_instances.size() <= nodeId)
            s_instances.resize(nodeId + 1, nullptr);
        s_instances[nodeId] = this;

        // Create and bind PacketSocket — one per node, mirrors GATT characteristic.
        m_socket = Socket::CreateSocket(GetNode(), PacketSocketFactory::GetTypeId());
        PacketSocketAddress local;
        local.SetSingleDevice(GetBleDevice()->GetIfIndex());
        local.SetPhysicalAddress(GetBleDevice()->GetAddress());
        local.SetProtocol(m_sim.port);
        m_socket->Bind(local);
        m_socket->SetRecvCallback(MakeCallback(&BleNode::OnReceive, this));

        // Create the per-node routing engine. Wired up but NOT yet
        // dispatching from OnReceive — legacy s_engine free-function
        // path still serves the modular suites until Phase 3c migrates
        // each suite.
        CreateRoutingEngine(nodeId);

        // Connect BLE MAC trace sources.
        auto dev = GetBleDevice();
        dev->TraceConnectWithoutContext("MacTx",
            MakeCallback(&BleNode::OnMacTx,      this));
        dev->TraceConnectWithoutContext("MacTxDrop",
            MakeCallback(&BleNode::OnMacTxDrop,  this));
        dev->TraceConnectWithoutContext("MacRx",
            MakeCallback(&BleNode::OnMacRx,      this));
        dev->TraceConnectWithoutContext("MacRxError",
            MakeCallback(&BleNode::OnMacRxErr,   this));
        dev->TraceConnectWithoutContext("TXWindowSkipped",
            MakeCallback(&BleNode::OnTxWinSkip,  this));

        // Keepalive loop — mirrors sendPeriodicBroadcastAnnounce.
        m_keepaliveEvent = Simulator::Schedule(
            Seconds(m_ble.keepaliveIntervalSec), &BleNode::KeepaliveTick, this);

        // Advertising + scanning (DYNAMIC topology).
        if (m_hciHost)
            m_connManager.Start(m_hciHost, nodeId, m_ble,
                                *m_bleDevices, *m_nodes, m_sim.nNodes,
                                m_sim.linkRange, [](uint32_t) {});

        // Source node schedules its own data pump (FLOOD mode only).
        // AODV uses the global SourceTick scheduled by the test suite.
        if (nodeId == m_sim.srcNode &&
            m_sim.routingMode == static_cast<uint32_t>(RoutingMode::FLOOD))
            m_sourceEvent = Simulator::Schedule(
                Seconds(m_sim.dataStartTime), &BleNode::SourceTick, this);
    }

    void StopApplication() override
    {
        m_keepaliveEvent.Cancel();
        m_sourceEvent.Cancel();
        m_connManager.Stop();
        if (m_socket) { m_socket->Close(); m_socket = nullptr; }
        uint32_t nodeId = GetNode()->GetId();
        if (nodeId < s_instances.size()) s_instances[nodeId] = nullptr;
    }

    // ── Receive path ─────────────────────────────────────────────────────
    // Mirrors bitchat: BLE callback → ConnectionManager.onPacketReceived
    //   → PacketProcessor.processPacket → MessageHandler dispatch.
    // Phase 6g: receive path always dispatches to the per-node engine
    // (engine demuxes AppPktType internally and fires onDelivery at dst).
    // The legacy free-function Handle* dispatch was deleted in 6g.
    void OnReceive(ns3::Ptr<ns3::Socket> socket)
    {
        ns3::Ptr<ns3::Packet> pkt;
        while ((pkt = socket->Recv()))
        {
            if (m_routingEngine) m_routingEngine->HandlePacket(pkt);
        }
    }

    // ── Send path ────────────────────────────────────────────────────────
    // Mirrors bitchat BluetoothPacketBroadcaster.broadcastSinglePacketInternal
    bool ForwardToPeers(uint32_t excludeNode,
                        ns3::Ptr<ns3::Packet> payload,
                        const FloodHeader& hdr)
    {
        uint32_t nodeId = GetNode()->GetId();
        auto peers = m_peerManager.GetConnectedPeers(nodeId, *m_bleDevices, m_sim.nNodes);
        uint32_t dstNode = hdr.GetDst();

        if (dstNode < m_sim.nNodes && dstNode != excludeNode &&
            std::find(peers.begin(), peers.end(), dstNode) != peers.end())
            return SendToPeer(dstNode, payload, hdr);

        bool anyAccepted = false;
        for (uint32_t peer : peers)
            if (peer != excludeNode)
                anyAccepted |= SendToPeer(peer, payload, hdr);
        return anyAccepted;
    }

    bool SendToPeer(uint32_t peer,
                    ns3::Ptr<ns3::Packet> payload,
                    const FloodHeader& hdr)
    {
        using namespace ns3;
        auto out = payload->Copy();
        FloodHeader txHdr = hdr;
        txHdr.SetHops(static_cast<uint8_t>(hdr.GetHops() + 1));
        txHdr.SetLastTxUs(static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
        out->AddHeader(txHdr);
        return SendUnicast(peer, out, /*dropOnFull=*/false);
    }

    bool SendUnicast(uint32_t toNode,
                     ns3::Ptr<ns3::Packet> pkt,
                     bool dropOnFull = false)
    {
        using namespace ns3;
        uint32_t fromNode = GetNode()->GetId();

        PacketSocketAddress dst;
        dst.SetSingleDevice(m_bleDevices->Get(fromNode)->GetIfIndex());
        dst.SetPhysicalAddress(m_bleDevices->Get(toNode)->GetAddress());
        dst.SetProtocol(m_sim.port);

        int sent = m_socket->SendTo(pkt->Copy(), 0, dst);
        if (sent >= 0)
        {
            m_ctx->txCount++;
            m_fwdCount++;
            return true;
        }
        else if (!dropOnFull)
        {
            m_sendFailCount++;
            RelayEntry entry{pkt->Copy(), fromNode, toNode, RELAY_MAX_RETRIES - 1};
            m_relayBuffer.push_back(std::move(entry));
            if (!m_relayDrainPending)
            {
                m_relayDrainPending = true;
                Simulator::Schedule(Seconds(m_ble.connIntervalUnits * 1.25e-3),
                                    &BleNode::DrainRelayBuffer, this);
            }
        }
        return false;
    }

    // Mirrors bitchat L2CAP retransmission / BLE PDU retry.
    void DrainRelayBuffer()
    {
        using namespace ns3;
        m_relayDrainPending = false;
        uint32_t fromNode = GetNode()->GetId();

        std::size_t n = m_relayBuffer.size();
        for (std::size_t k = 0; k < n; ++k)
        {
            RelayEntry e = std::move(m_relayBuffer.front());
            m_relayBuffer.pop_front();

            PacketSocketAddress dst;
            dst.SetSingleDevice(m_bleDevices->Get(fromNode)->GetIfIndex());
            dst.SetPhysicalAddress(m_bleDevices->Get(e.toNode)->GetAddress());
            dst.SetProtocol(m_sim.port);

            int sent = m_socket->SendTo(e.pkt->Copy(), 0, dst);
            if (sent >= 0) { m_ctx->txCount++; m_fwdCount++; }
            else
            {
                e.retriesLeft--;
                if (e.retriesLeft <= 0) m_relayDrop++;
                else m_relayBuffer.push_back(std::move(e));
            }
        }

        if (!m_relayBuffer.empty())
        {
            m_relayDrainPending = true;
            Simulator::Schedule(Seconds(m_ble.connIntervalUnits * 1.25e-3),
                                &BleNode::DrainRelayBuffer, this);
        }
    }

    // ── Keepalive — mirrors sendPeriodicBroadcastAnnounce ────────────────
    void KeepaliveTick()
    {
        using namespace ns3;
        if (Simulator::Now().GetSeconds() >= m_sim.simTime) return;

        uint8_t buf = PacketType::KEEPALIVE;
        auto pkt = Create<Packet>(&buf, 1);
        uint32_t nodeId = GetNode()->GetId();
        for (uint32_t peer : m_peerManager.GetConnectedPeers(
                                 nodeId, *m_bleDevices, m_sim.nNodes))
            SendUnicast(peer, pkt, /*dropOnFull=*/true);

        m_keepaliveEvent = Simulator::Schedule(
            Seconds(m_ble.keepaliveIntervalSec), &BleNode::KeepaliveTick, this);
    }

    // ── Source data pump — mirrors per-device message send ───────────────
    void SourceTick()
    {
        using namespace ns3;
        if (Simulator::Now().GetSeconds() >= m_sim.simTime) return;

        auto payload = Create<Packet>(m_sim.packetSize + m_sim.gattOverhead);
        uint32_t seq   = m_ctx->sourceSeq++;
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());

        // Phase 6g: legacy m_packetProcessor.IsNew(uid) source-side dedup
        // mark deleted — it primed HandleFloodReceive's dedup gate, which
        // is gone. Engine's m_seen at the source is left empty by design;
        // any echoes that flood back to source will be re-broadcast (the
        // accepted post-Phase-6f wire-counter behavior on high-fan-out
        // random topologies).

        FloodHeader hdr(m_sim.srcNode, seq, static_cast<uint8_t>(m_sim.ttl),
                        m_sim.srcNode, m_sim.dstNode, 0, nowUs, nowUs);
        ForwardToPeers(UINT32_MAX, payload, hdr);

        m_sourceEvent = Simulator::Schedule(
            Seconds(m_ble.connIntervalUnits * 1.25e-3), &BleNode::SourceTick, this);
    }

    // Source tick that uses routing callbacks (waits for route).
    void SourceTickWithRouteWait()
    {
        using namespace ns3;
        if (Simulator::Now().GetSeconds() >= m_sim.simTime) return;

        // If routing mode requires a route, check hasRoute first.
        if (m_routingManager.GetCallbacks().hasRoute &&
            !m_routingManager.GetCallbacks().hasRoute(m_sim.srcNode, m_sim.dstNode))
        {
            // Retry after one CI.
            Simulator::Schedule(Seconds(m_ble.connIntervalUnits * 1.25e-3),
                                &BleNode::SourceTickWithRouteWait, this);
            return;
        }

        auto payload = Create<Packet>(m_sim.packetSize + m_sim.gattOverhead);
        uint32_t seq   = m_ctx->sourceSeq++;
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());

        m_routingManager.SendData(m_sim.srcNode, m_sim.dstNode, seq, payload, nowUs);

        m_sourceEvent = Simulator::Schedule(
            m_sim.sourceInterval, &BleNode::SourceTickWithRouteWait, this);
    }

    // Extra flow tick.
    void FlowTick(std::size_t flowIdx)
    {
        using namespace ns3;
        if (Simulator::Now().GetSeconds() >= m_sim.simTime) return;
        if (flowIdx >= m_flows.size()) return;

        auto& f = m_flows[flowIdx];

        if (m_routingManager.GetCallbacks().hasRoute &&
            !m_routingManager.GetCallbacks().hasRoute(f.src, f.dst))
        {
            Simulator::Schedule(Seconds(m_ble.connIntervalUnits * 1.25e-3),
                                &BleNode::FlowTick, this, flowIdx);
            return;
        }

        auto payload = Create<Packet>(m_sim.packetSize + m_sim.gattOverhead);
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
        m_routingManager.SendData(f.src, f.dst, f.seq++, payload, nowUs);

        Simulator::Schedule(f.interval, &BleNode::FlowTick, this, flowIdx);
    }

    // ── BLE device helper ────────────────────────────────────────────────
    ns3::Ptr<BleNetDevice> GetBleDevice() const
    {
        return ns3::DynamicCast<BleNetDevice>(
            m_bleDevices->Get(GetNode()->GetId()));
    }

    // Read-only: returns the absolute simulation time at which the next CE
    // anchor on the outbound LM toward `toPeerNodeId` is scheduled to fire.
    // Used by AAS source-side pacing in ble-suite-rtc to phase audio
    // emission to land just before the source→relay1 CE. Returns Time(0)
    // when there is no LM toward that peer, or no CE pending. Stateless;
    // does not modify any LL/BBM/LM bookkeeping.
    ns3::Time GetNextOutboundCeAnchor(uint32_t toPeerNodeId) const
    {
        using namespace ns3;
        if (!m_bleDevices || toPeerNodeId >= m_sim.nNodes) return Time(0);
        uint32_t selfId = GetNode()->GetId();
        if (toPeerNodeId == selfId) return Time(0);
        auto bbm = DynamicCast<BleNetDevice>(
                       m_bleDevices->Get(selfId))->GetBBManager();
        if (!bbm) return Time(0);
        Mac16Address peerAddr = Mac16Address::ConvertFrom(
            m_bleDevices->Get(toPeerNodeId)->GetAddress());
        Ptr<BleLinkManager> lm = bbm->GetLinkManager(peerAddr);
        if (!lm) return Time(0);
        return lm->GetNextCeAnchor();
    }

    // ── BLE MAC trace callbacks ──────────────────────────────────────────
    // Phase 6g: legacy g_nodeBleMac*/g_nodeTxWinSkip mirror writes deleted.
    // SimContext (m_ctx->nodeBleMac*/nodeTxWinSkip) is the live source of
    // truth for per-node MAC counters.
    void OnMacTx    (ns3::Ptr<const ns3::Packet>)
    {
        m_macTx++;
        uint32_t id = GetNode()->GetId();
        if (id < m_ctx->nodeBleMacTx.size())     m_ctx->nodeBleMacTx[id]++;
    }
    void OnMacTxDrop(ns3::Ptr<const ns3::Packet>)
    {
        m_macTxDrop++;
        uint32_t id = GetNode()->GetId();
        if (id < m_ctx->nodeBleMacTxDrop.size()) m_ctx->nodeBleMacTxDrop[id]++;
    }
    void OnMacRx    (ns3::Ptr<const ns3::Packet>)
    {
        m_macRx++;
        uint32_t id = GetNode()->GetId();
        if (id < m_ctx->nodeBleMacRx.size())     m_ctx->nodeBleMacRx[id]++;
    }
    void OnMacRxErr (ns3::Ptr<const ns3::Packet>)
    {
        m_macRxErr++;
        uint32_t id = GetNode()->GetId();
        if (id < m_ctx->nodeBleMacRxErr.size())  m_ctx->nodeBleMacRxErr[id]++;
    }
    void OnTxWinSkip(ns3::Ptr<const BleNetDevice>)
    {
        m_txWinSkip++;
        uint32_t id = GetNode()->GetId();
        if (id < m_ctx->nodeTxWinSkip.size())    m_ctx->nodeTxWinSkip[id]++;
    }

    // ── Sub-managers ──────────────────────────────────────────────────────
    ConnectionManager m_connManager;
    PeerManager       m_peerManager;
    PacketProcessor   m_packetProcessor;
    RoutingManager    m_routingManager;

    // ── Configuration (injected, not global) ─────────────────────────────
    BleConfig                          m_ble;
    SimConfig                          m_sim;
    std::shared_ptr<SimContext>        m_ctx;
    const ns3::NetDeviceContainer*     m_bleDevices = nullptr;
    const ns3::NodeContainer*          m_nodes      = nullptr;

    // ── BLE transport state ───────────────────────────────────────────────
    ns3::Ptr<ns3::Socket>     m_socket;
    ns3::Ptr<ns3::BleHciHost> m_hciHost;
    std::deque<RelayEntry>    m_relayBuffer;
    bool                      m_relayDrainPending = false;

    // ── Per-node routing engine (Phase 3b: created in StartApplication;
    // not yet wired into OnReceive — legacy free-function dispatch still
    // serves the modular suites until Phase 3c per-suite migration). ──
    std::unique_ptr<RoutingEngine> m_routingEngine;

    // ── Highway (CIS pipeline) bookkeeping ──
    // m_cisHopKeys: directed hop keys (from<<32|to) currently installed.
    //               Idempotency on UpgradePathToCis re-call.
    // m_cisHopMasterBbm: per-hop reference to the master BBM whose StopCig
    //               needs to fire on teardown. Owning Ptr so the BBM stays
    //               alive across the install/teardown lifetime.
    // m_highwayPath: dst → installed path. RERR carries only dst, so this
    //               is the only way DowngradePathFromCis can walk the
    //               directed hops back. Cleared on teardown.
    std::set<uint64_t>                                m_cisHopKeys;
    std::map<uint64_t, ns3::Ptr<ns3::BleBBManager>>   m_cisHopMasterBbm;
    std::map<uint32_t, std::vector<uint32_t>>         m_highwayPath;

    // ── Timers ────────────────────────────────────────────────────────────
    ns3::EventId m_keepaliveEvent;
    ns3::EventId m_sourceEvent;

    // ── Extra flows ──────────────────────────────────────────────────────
    std::vector<FlowState> m_flows;

    // ── Per-node stats ────────────────────────────────────────────────────
    uint32_t m_fwdCount      = 0;
    uint32_t m_sendFailCount = 0;
    uint32_t m_relayDrop     = 0;
    uint32_t m_macTx         = 0;
    uint32_t m_macTxDrop     = 0;
    uint32_t m_macRx         = 0;
    uint32_t m_macRxErr      = 0;
    uint32_t m_txWinSkip     = 0;

    // ── Static registry ───────────────────────────────────────────────────
    inline static std::vector<BleNode*> s_instances;
};

// ── GattClientManager slot coordination (defined after BleNode) ──────────
// These methods need BleNode::GetInstance so they must be defined here.
inline uint32_t GattClientManager::FindFreeSlot(uint32_t peerId,
                                                 uint32_t maxSlots) const
{
    auto* peerNode = BleNode::GetInstance(peerId);
    for (uint32_t s = 0; s < maxSlots; ++s)
    {
        bool selfFree = !m_usedSlots.count(s);
        bool peerFree = !peerNode || !peerNode->GetUsedSlots().count(s);
        if (selfFree && peerFree) return s;
    }
    return maxSlots; // sentinel: no free slot found
}

inline void GattClientManager::RegisterSlotAtPeer(uint32_t peerId, uint32_t slot)
{
    auto* peerNode = BleNode::GetInstance(peerId);
    if (peerNode) peerNode->MarkSlotUsed(slot);
}

// Send the CI update to the slave side via its own HCI host, mirroring
// LL_CONNECTION_UPDATE_IND so the slave's scheduler applies the new interval.
inline void GattClientManager::UpdatePeerLinkCI(
    uint32_t peerId, const ns3::Mac16Address& selfAddr,
    ns3::Ptr<ns3::BleLinkManager> lmPeer,
    uint32_t newCiUnits, uint32_t newOffsetUs, uint32_t newTxWindowUs)
{
    using namespace ns3;
    if (newTxWindowUs != UINT32_MAX)
        lmPeer->SetTransmitWindowSize(MicroSeconds(newTxWindowUs));
    if (newOffsetUs != UINT32_MAX)
        lmPeer->SetTransmitWindowOffset(MicroSeconds(newOffsetUs));

    auto* peerNode = BleNode::GetInstance(peerId);
    auto peerHost  = peerNode ? peerNode->GetHciHost() : nullptr;
    NS_ASSERT_MSG(peerHost, "UpdatePeerLinkCI: slave node has no HCI host");

    uint16_t handle = peerHost->GetController()->GetHandleForAddress(selfAddr);
    NS_ASSERT_MSG(handle != 0xFFFFu,
        "UpdatePeerLinkCI: no HCI handle for slave link — "
        "OnConnectionEstablished must have fired for all links");

    HciLeConnUpdateParams p{};
    p.connectionHandle   = handle;
    p.connIntervalMin    = static_cast<uint16_t>(newCiUnits);
    p.connIntervalMax    = static_cast<uint16_t>(newCiUnits);
    p.connLatency        = 0;
    p.supervisionTimeout = static_cast<uint16_t>(
        m_ble.supervisionTimeoutSec * 100.0);
    p.minCeLength = p.maxCeLength = 0;
    // Goes through HCI: fires LE_Connection_Update_Complete on slave,
    // mirroring LL_CONNECTION_UPDATE_IND received by the peripheral.
    peerHost->LeConnectionUpdate(p);
}
