#pragma once
#include <memory>
#include <unordered_set>
#include <vector>
#include "RoutingEngine.h"
#include "ClusterRouting.h"
#include "AodvNodeEngine.h"

// ClusterNodeEngine — per-node hierarchical clustering routing.
//
// One instance per simulated node. Internally owns a per-node
// `AodvNodeEngine` (m_aodvSubstrate) used for data forwarding between
// cluster heads — same delegation pattern as the legacy ClusterEngine
// (ClusterRouting.h:67) which calls `m_cb.sendData` to delegate to AODV.
//
// Wire format matches the legacy N-indexed `ClusterEngine`: 10-byte
// head-advertisement (type 0x0D). HandlePacket demuxes:
//   - 0x0D → cluster head-advert handling (this engine)
//   - PKT_AODV_* (0x01-0x08) → forwarded to m_aodvSubstrate
class ClusterNodeEngine : public RoutingEngine
{
public:
    using Config = ClusterConfig;

    ClusterNodeEngine(Config ccfg, AodvNodeEngine::Config acfg)
        : m_cfg(ccfg)
        , m_aodvSubstrate(std::make_unique<AodvNodeEngine>(acfg))
    {
    }

    // ── RoutingEngine overrides ─────────────────────────────────────────
    // Cluster shares a single NodeTransport with the AODV substrate: the
    // wire ops (sendUnicast / broadcastToPeers / isConnected / peerNextHop)
    // are identical for both, and selfNodeId is the same.
    void SetTransport(NodeTransport tx) override
    {
        m_tx = tx;
        m_aodvSubstrate->SetTransport(tx);
    }

    void StartDiscovery(uint32_t dst) override
    {
        m_aodvSubstrate->StartDiscovery(dst);
    }

    void SendData(uint32_t dst, uint32_t seq,
                  ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs) override
    {
        m_aodvSubstrate->SendData(dst, seq, payload, srcTxUs);
    }

    void HandlePacket(ns3::Ptr<ns3::Packet> pkt) override;

    uint32_t GetNextHop(uint32_t dst) const override
    {
        return m_aodvSubstrate->GetNextHop(dst);
    }
    bool HasRoute(uint32_t dst) const override
    {
        return m_aodvSubstrate->HasRoute(dst);
    }

    // Begin periodic head-advertisement / election ticks.
    void StartElection(double simTime);

    bool     IsHead()  const { return m_info.isHead; }
    uint32_t GetHead() const { return m_info.headId; }

    // Forward engine hooks (onRouteFound / onCiReduce / onDelivery /
    // onPerHop) to the AODV substrate so the wiring layer's BleNode
    // can wire them once and have data-path events emerge naturally.
    AodvNodeEngine* GetAodvSubstrate() { return m_aodvSubstrate.get(); }

private:
    void ScheduleAdv();
    void AdvTick();
    void HandleHeadAdv(const uint8_t* buf);

    Config        m_cfg;
    NodeTransport m_tx;
    double        m_simTime = 60.0;
    uint32_t      m_advSeq  = 0;

    ClusterNodeInfo m_info;
    std::unordered_set<uint64_t> m_advSeen;

    std::unique_ptr<AodvNodeEngine> m_aodvSubstrate;
};
