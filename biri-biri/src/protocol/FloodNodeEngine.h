#pragma once
#include <cstdint>
#include <unordered_set>
#include "RoutingEngine.h"
#include "FloodRouting.h"

// FloodNodeEngine — per-node flood routing engine.
//
// Lifts the FloodHeader receive/forward logic that historically lived in
// BleNode::HandleFloodReceive and BleNode::SourceTick. State (the seen
// cache) is local to this engine instance. Wire-level semantics match
// the legacy in-place flood code byte-for-byte.
//
// Per-hop and per-packet stats accumulation (SimContext writes) is owned
// by the wiring layer; this engine fires `onDelivery` at the destination
// only and exposes the FloodHeader fields to callers via the packet's
// header, which the wiring layer can peek before delegating.
class FloodNodeEngine : public RoutingEngine
{
public:
    struct Config
    {
        uint32_t ttl       = 8;
        bool     dstRelay  = false;  // when true, deliver and also re-flood
    };

    explicit FloodNodeEngine(Config cfg) : m_cfg(cfg) {}

    // ── RoutingEngine overrides ─────────────────────────────────────────
    void SetTransport(NodeTransport tx) override { m_tx = std::move(tx); }

    void StartDiscovery(uint32_t /*dst*/) override {}  // self-discovering

    void SendData(uint32_t dst, uint32_t seq,
                  ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs) override
    {
        // Mark our own (origin, seq) so we never accept the echo.
        uint64_t uid = (static_cast<uint64_t>(m_tx.selfNodeId) << 32) | seq;
        m_seen.insert(uid);

        FloodHeader hdr(m_tx.selfNodeId, seq,
                        static_cast<uint8_t>(m_cfg.ttl),
                        m_tx.selfNodeId, dst, 0, srcTxUs, srcTxUs);
        ForwardToPeers(UINT32_MAX, payload, hdr);
    }

    void HandlePacket(ns3::Ptr<ns3::Packet> pkt) override
    {
        FloodHeader hdr;
        if (pkt->GetSize() < hdr.GetSerializedSize()) return;
        pkt->RemoveHeader(hdr);

        // Dedup: (origin, seq) uniquely identifies the SDU.
        uint64_t uid = (static_cast<uint64_t>(hdr.GetOrigin()) << 32) | hdr.GetSeq();
        if (!m_seen.insert(uid).second) { m_dupDropCount++; return; }
        m_recvCount++;

        // Phase 6d: per-hop delay hook. Mirrors HandleFloodReceive's
        // `m_ctx->hopDelaySumUs/hopDelayCount/hopDelayMinUs/rxCount`
        // writes (BleNode.h:596-606). Engine fires onPerHop only for
        // non-origin nodes (the legacy check `if (nodeId != hdr.GetOrigin())
        // m_ctx->rxCount++` lives at BleNode.h:606; combined with the
        // hop-delay write it's effectively "non-origin receive"). The
        // wiring layer's hook lambda translates the (nodeId, hopUs,
        // hops) tuple back into the SimContext writes.
        if (m_tx.selfNodeId != hdr.GetOrigin() && onPerHop)
        {
            uint64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
            uint64_t hopUs = 0;
            if (hdr.GetLastTxUs() > 0 && nowUs >= hdr.GetLastTxUs())
                hopUs = nowUs - hdr.GetLastTxUs();
            onPerHop(m_tx.selfNodeId, hopUs, hdr.GetHops());
        }

        if (m_tx.selfNodeId == hdr.GetDst())
        {
            uint64_t nowUs   = ns3::Simulator::Now().GetMicroSeconds();
            uint64_t srcTxUs = hdr.GetSrcTxUs();
            if (srcTxUs > 0 && nowUs >= srcTxUs && onDelivery)
                onDelivery(pkt->GetSize(), hdr.GetSeq(), nowUs - srcTxUs, hdr.GetHops());
            if (!m_cfg.dstRelay) return;
        }

        if (hdr.GetTtl() == 0) { m_ttlDropCount++; return; }

        FloodHeader fwd(hdr.GetOrigin(), hdr.GetSeq(),
                        static_cast<uint8_t>(hdr.GetTtl() - 1),
                        m_tx.selfNodeId, hdr.GetDst(), hdr.GetHops(),
                        hdr.GetSrcTxUs(), hdr.GetLastTxUs());
        ForwardToPeers(hdr.GetPrevHop(), pkt, fwd);
    }

    uint32_t GetNextHop(uint32_t /*dst*/) const override { return UINT32_MAX; }
    bool     HasRoute  (uint32_t /*dst*/) const override { return true; }

    // Per-engine flood stats (mirrors PacketProcessor counters).
    uint64_t recvCount     = 0;
    uint64_t dupDropCount  = 0;
    uint64_t ttlDropCount  = 0;

private:
    void ForwardToPeers(uint32_t excludePeer,
                        ns3::Ptr<ns3::Packet> payload,
                        const FloodHeader& hdr)
    {
        // Mirror BleNode::SendToPeer: bump hops and stamp last-TX time on
        // the wire each time we egress.
        FloodHeader txHdr = hdr;
        txHdr.SetHops(static_cast<uint8_t>(hdr.GetHops() + 1));
        txHdr.SetLastTxUs(
            static_cast<uint32_t>(ns3::Simulator::Now().GetMicroSeconds()));

        auto out = payload->Copy();
        out->AddHeader(txHdr);

        // Direct-peer shortcut (mirrors BleNode::ForwardToPeers): if dst is
        // a connected peer, unicast and skip the broadcast.
        uint32_t dstNode = hdr.GetDst();
        if (dstNode != UINT32_MAX && dstNode != excludePeer
            && m_tx.isConnected && m_tx.isConnected(dstNode))
            m_tx.sendUnicast(dstNode, out);
        else
            m_tx.broadcastToPeers(excludePeer, out);
    }

    // ── State ──
    Config m_cfg;
    NodeTransport m_tx;
    std::unordered_set<uint64_t> m_seen;
    // Local stats counters intentionally separate from PacketProcessor
    // (which lives in the wiring layer). These two are private to the
    // engine; recvCount/dupDropCount/ttlDropCount are exposed publicly.
    uint64_t m_recvCount    = 0;
    uint64_t m_dupDropCount = 0;
    uint64_t m_ttlDropCount = 0;
};
