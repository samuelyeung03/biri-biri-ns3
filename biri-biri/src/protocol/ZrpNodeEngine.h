#pragma once
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "RoutingEngine.h"
#include "ZrpRouting.h"

// ZrpNodeEngine — per-node Zone Routing Protocol engine.
//
// One instance per simulated node. State (zone table, inter-zone table,
// IARP/IERP seen caches, pending packets) is per-instance. Wire format
// matches the legacy N-indexed `ZrpEngine` in ZrpRouting.h byte-for-byte
// (14-byte IARP type 0x09, 18-byte IERP REQ 0x0A / REP 0x0B).
//
// IARP beacons start when SetTransport() is called with a non-null
// `selfNodeId` and a non-zero `simTime` set via the engine's `Init()` /
// schedule helper. Phase 6's wiring layer fires the first ScheduleIarp
// from BleNode::CreateRoutingEngine after the engine's NodeTransport is
// installed.
class ZrpNodeEngine : public RoutingEngine
{
public:
    using Config = ZrpConfig;

    explicit ZrpNodeEngine(Config cfg) : m_cfg(cfg) {}

    // ── RoutingEngine overrides ─────────────────────────────────────────
    void SetTransport(NodeTransport tx) override { m_tx = std::move(tx); }

    // ZRP discovery is reactive. StartDiscovery enters IERP for `dst`.
    void StartDiscovery(uint32_t dst) override { SendIerp(dst); }

    void SendData(uint32_t dst, uint32_t seq,
                  ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs) override;

    void HandlePacket(ns3::Ptr<ns3::Packet> pkt) override;

    uint32_t GetNextHop(uint32_t dst) const override;
    bool     HasRoute  (uint32_t dst) const override;

    // Begin periodic IARP beacons. Called by the wiring layer once the
    // simulation start time + simTime are known. simTime is the absolute
    // sim end-time; ticks self-cancel after that.
    void StartBeacons(double simTime);

private:
    void ScheduleIarp();
    void IarpTick();
    void HandleIarp(const uint8_t* buf);
    void HandleIerpReq(const uint8_t* buf);
    void HandleIerpRep(const uint8_t* buf);
    void SendIerp(uint32_t dst);

    Config        m_cfg;
    NodeTransport m_tx;
    double        m_simTime = 60.0;
    uint32_t      m_iarpSeq   = 0;
    uint32_t      m_ierpReqId = 0;

    std::unordered_map<uint32_t, ZrpRouteEntry> m_zoneTable;
    std::unordered_map<uint32_t, ZrpRouteEntry> m_interTable;
    std::unordered_set<uint64_t> m_iarpSeen;
    std::unordered_set<uint64_t> m_ierpSeen;

    struct PendingPkt { ns3::Ptr<ns3::Packet> payload; uint32_t dst, seq, srcTxUs; };
    std::vector<PendingPkt> m_pending;
};
