#pragma once
#include <deque>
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
    // ── ns3::Application ─────────────────────────────────────────────────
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
        local.SetProtocol(g_port);  // g_port stays global (shared constant)
        m_socket->Bind(local);
        m_socket->SetRecvCallback(MakeCallback(&BleNode::OnReceive, this));

        // Keep g_rxSockets in sync for legacy routing helpers (AODV/DSR).
        if (g_rxSockets.size() <= nodeId) g_rxSockets.resize(nodeId + 1);
        g_rxSockets[nodeId] = m_socket;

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
        if (nodeId == g_srcNode && g_routingMode == RoutingMode::FLOOD)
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
    //   → PacketProcessor.processPacket → MessageHandler dispatch
    void OnReceive(ns3::Ptr<ns3::Socket> socket)
    {
        uint32_t nodeId = GetNode()->GetId();
        ns3::Ptr<ns3::Packet> pkt;
        while ((pkt = socket->Recv()))
        {
            if (g_routingMode == RoutingMode::FLOOD)
            {
                // ConnectionManager.onPacketReceived → PacketProcessor.processPacket
                // → MessageHandler.handleFloodData
                HandleFloodReceive(pkt);
            }
            else
            {
                // Dispatch AODV/DSR packets by first-byte type discriminator.
                if (pkt->GetSize() < 1) continue;
                uint8_t typeByte = 0;
                pkt->CopyData(&typeByte, 1);
                switch (static_cast<AppPktType>(typeByte))
                {
                    case PKT_AODV_RREQ: HandleAodvRreq(nodeId, pkt); break;
                    case PKT_AODV_RREP: HandleAodvRrep(nodeId, pkt); break;
                    case PKT_AODV_RERR: HandleAodvRerr(nodeId, pkt); break;
                    case PKT_AODV_DATA: HandleAodvData(nodeId, pkt); break;
                    case PKT_AODV_CI_REDUCE: HandleAodvCiReduce(nodeId, pkt); break;
                    case PKT_DSR_RREQ:  HandleDsrRreq(nodeId, pkt);  break;
                    case PKT_DSR_RREP:  HandleDsrRrep(nodeId, pkt);  break;
                    case PKT_DSR_DATA:  HandleDsrData(nodeId, pkt);  break;
                    default: break;
                }
            }
        }
    }

    // Mirrors bitchat PacketProcessor.handleReceivedPacket for FLOOD type.
    void HandleFloodReceive(ns3::Ptr<ns3::Packet> packet)
    {
        using namespace ns3;
        uint32_t nodeId = GetNode()->GetId();

        FloodHeader hdr;
        if (packet->GetSize() < hdr.GetSerializedSize()) return;
        packet->RemoveHeader(hdr);

        // PacketProcessor dedup (mirrors SecurityManager::isDuplicate).
        uint64_t uid = (static_cast<uint64_t>(hdr.GetOrigin()) << 32) | hdr.GetSeq();
        if (!m_packetProcessor.IsNew(uid))
        {
            m_packetProcessor.dupDropCount++;
            return;
        }
        m_packetProcessor.recvCount++;

        // Per-hop delay — updates SimContext accumulators.
        uint64_t nowUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
        if (hdr.GetLastTxUs() > 0 && nowUs >= hdr.GetLastTxUs())
        {
            uint64_t hopUs = nowUs - hdr.GetLastTxUs();
            m_ctx->hopDelaySumUs += hopUs;
            m_ctx->hopDelayCount++;
            m_ctx->hopDelayMinUs = std::min(m_ctx->hopDelayMinUs, hopUs);
        }

        if (nodeId != hdr.GetOrigin()) m_ctx->rxCount++;

        if (hdr.GetTtl() == 0) { m_packetProcessor.ttlDropCount++; return; }

        if (nodeId == g_dstNode)
        {
            uint64_t srcTxUs = hdr.GetSrcTxUs();
            if (srcTxUs > 0 && nowUs >= srcTxUs)
            {
                uint64_t owdUs = nowUs - srcTxUs;
                m_ctx->dstLatencySumUs   += owdUs;
                m_ctx->dstHopSum         += hdr.GetHops();
                m_ctx->dstDeliveredCount++;
                if (m_ctx->firstDeliveryTimeUs == 0)
                    m_ctx->firstDeliveryTimeUs = nowUs;
                if (m_ctx->perPktDeliveryHook)
                    m_ctx->perPktDeliveryHook(nodeId, packet->GetSize(), owdUs);
            }
            if (!g_dstRelay) return;
        }

        FloodHeader fwd(hdr.GetOrigin(), hdr.GetSeq(),
                        static_cast<uint8_t>(hdr.GetTtl() - 1),
                        nodeId, hdr.GetDst(), hdr.GetHops(),
                        hdr.GetSrcTxUs(), hdr.GetLastTxUs());
        ForwardToPeers(hdr.GetPrevHop(), packet, fwd);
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
        dst.SetProtocol(g_port);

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
            dst.SetProtocol(g_port);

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

        auto payload = Create<Packet>(m_sim.packetSize + g_gattOverhead);
        uint32_t seq   = m_ctx->sourceSeq++;
        g_sourceSeq    = m_ctx->sourceSeq; // keep legacy global in sync for SuiteConclusion
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());

        uint64_t uid = (static_cast<uint64_t>(g_srcNode) << 32) | seq;
        m_packetProcessor.IsNew(uid);

        FloodHeader hdr(g_srcNode, seq, static_cast<uint8_t>(m_sim.ttl),
                        g_srcNode, g_dstNode, 0, nowUs, nowUs);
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
            !m_routingManager.GetCallbacks().hasRoute(g_srcNode, g_dstNode))
        {
            // Retry after one CI.
            Simulator::Schedule(Seconds(m_ble.connIntervalUnits * 1.25e-3),
                                &BleNode::SourceTickWithRouteWait, this);
            return;
        }

        auto payload = Create<Packet>(m_sim.packetSize + g_gattOverhead);
        uint32_t seq   = m_ctx->sourceSeq++;
        g_sourceSeq    = m_ctx->sourceSeq;
        g_sduSentCount = m_ctx->sourceSeq;
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());

        m_routingManager.SendData(g_srcNode, g_dstNode, seq, payload, nowUs);

        m_sourceEvent = Simulator::Schedule(
            g_sourceInterval, &BleNode::SourceTickWithRouteWait, this);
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

        auto payload = Create<Packet>(m_sim.packetSize + g_gattOverhead);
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

    // ── BLE MAC trace callbacks ──────────────────────────────────────────
    void OnMacTx    (ns3::Ptr<const ns3::Packet>) { m_macTx++;     g_nodeBleMacTx    [GetNode()->GetId()]++; }
    void OnMacTxDrop(ns3::Ptr<const ns3::Packet>) { m_macTxDrop++; g_nodeBleMacTxDrop[GetNode()->GetId()]++; }
    void OnMacRx    (ns3::Ptr<const ns3::Packet>) { m_macRx++;     g_nodeBleMacRx    [GetNode()->GetId()]++; }
    void OnMacRxErr (ns3::Ptr<const ns3::Packet>) { m_macRxErr++;  g_nodeBleMacRxErr [GetNode()->GetId()]++; }
    void OnTxWinSkip(ns3::Ptr<const BleNetDevice>){ m_txWinSkip++; g_nodeTxWinSkip   [GetNode()->GetId()]++; }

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
