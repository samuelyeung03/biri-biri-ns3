#pragma once
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "RoutingEngine.h"
#include "AodvRouting.h"

// AodvNodeEngine — per-node AODV / AOMDV routing engine.
//
// One instance per simulated node. All routing tables (routes, RREQ-seen
// caches, pending-packet queues, AOMDV multipath state, CLM active-flow set,
// data dedup cache) live as instance members. Cross-node operations go
// through the NodeTransport seam.
//
// Wire-level behaviour, packet formats, timer constants, and tie-breaking
// rules match the legacy N-node AodvEngine in AodvRouting.h byte-for-byte.
class AodvNodeEngine : public RoutingEngine
{
public:
    struct Config
    {
        uint32_t connIntervalUnits = 80;
        uint32_t maxTtl            = 10;
        uint32_t clmMax            = 0;
        uint32_t postRouteCiUnits  = 0;
        bool     biriBiri          = false;
        bool     superframe        = false;
        bool     debugVerbose      = false;
        RoutingMode mode           = RoutingMode::AODV;
    };

    explicit AodvNodeEngine(Config cfg) : m_cfg(cfg) {}

    // ── RoutingEngine overrides ─────────────────────────────────────────
    void SetTransport(NodeTransport tx) override { m_tx = std::move(tx); }
    void StartDiscovery(uint32_t dst) override   { SendRreq(dst); }

    void SendData(uint32_t dst, uint32_t seq,
                  ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs) override;

    void HandlePacket(ns3::Ptr<ns3::Packet> pkt) override;

    uint32_t GetNextHop(uint32_t dst) const override;
    bool     HasRoute  (uint32_t dst) const override;

    // Per-engine delivery counters (matches the legacy AodvEngine surface).
    uint64_t deliveredCount = 0;
    uint64_t latencySumUs   = 0;
    uint64_t hopSum         = 0;

private:
    // Header dispatch.
    void HandleRreq(ns3::Ptr<ns3::Packet> pkt);
    void HandleRrep(ns3::Ptr<ns3::Packet> pkt);
    void HandleRerr(ns3::Ptr<ns3::Packet> pkt);
    void HandleData(ns3::Ptr<ns3::Packet> pkt);
    void HandleCiReduce(ns3::Ptr<ns3::Packet> pkt);

    // Routing primitives.
    void SendRreq(uint32_t dst);
    void RreqRetry(uint32_t dst);

    // Source-side CI-reduce TLV emitter. Mirrors legacy
    // my-ble-test.cc:1453-1465 SendAodvCiReduce. Fires once per route-commit
    // when m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0 && self == src.
    // Idempotent at the receiver side (UpdateLinkCI is set-not-add).
    void SendCiReduce(uint32_t dst);

    void AodvSend (uint32_t dst, uint32_t seq,
                   ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs);
    void AomdvSend(uint32_t dst, uint32_t seq,
                   ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs);

    void FlushPending(uint32_t dst);
    void AomdvFlushPending(uint32_t dst);
    void ScheduledFlushNext(uint32_t dst);
    void AomdvScheduledFlushNext(uint32_t dst);

    bool AomdvSelectNextHop(uint32_t dst, uint32_t& nextHop);
    void AomdvAddRoute(uint32_t dst, uint32_t nextHop,
                       uint32_t hopCount, uint32_t dstSeq);
    static uint64_t AomdvRrepKey(const AodvRrepHeader& hdr);

    std::vector<uint32_t> BuildPath(uint32_t dst);

    // Returns true if uid was newly inserted (not a duplicate).
    bool DataSeen(uint64_t uid) { return m_dataSeen.insert(uid).second; }

    // ── State ──
    Config m_cfg;
    NodeTransport m_tx;

    // AODV per-(local) state.
    std::unordered_map<uint32_t, AodvRoute> m_aodvTable;
    uint32_t m_ownSeq  = 0;
    uint32_t m_rreqId  = 0;
    std::unordered_set<uint64_t> m_rreqSeen;
    std::vector<PendingPkt> m_pending;
    std::unordered_set<uint64_t> m_rrepSeen;
    std::unordered_set<uint32_t> m_searching;
    std::unordered_map<uint32_t, uint32_t> m_rreqRetries;
    std::unordered_set<uint32_t> m_flushScheduled;

    // AOMDV per-(local) state.
    std::unordered_map<uint32_t, std::vector<AomdvRoute>> m_aomdvTable;
    std::unordered_set<uint64_t> m_aomdvRrepSeen;
    std::unordered_map<uint32_t, uint32_t> m_aomdvPrimaryNextHop;

    // CLM active-flow set (owned by relay nodes).
    std::set<uint64_t> m_activeFlows;

    // Data-packet dedup cache (engine-local; replaces the per-node
    // seenInsert callback the legacy engine used).
    std::unordered_set<uint64_t> m_dataSeen;

    // Highway: destinations for which we (as source) have fired
    // onPathInstall and not yet fired onPathTeardown. Used by HandleRerr
    // to know which destinations need a teardown on route invalidation,
    // and by HandleRrep to suppress duplicate installs on a re-discovery.
    // Default-empty when m_cfg.biriBiri is false (insertion is gated).
    std::unordered_set<uint32_t> m_highwayInstalled;
};
