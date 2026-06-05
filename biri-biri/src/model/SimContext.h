#pragma once
#include <cstdint>
#include <limits>
#include <functional>
#include <vector>
#include <set>
#include <map>

// Shared mutable simulation state — written by any node, read by the test
// conclusion. Per-node slot tracking is private to each GattClientManager
// instance and is NOT stored here.
//
// ns-3 is single-threaded so no locking is needed; the struct is passed as
// a shared_ptr so all nodes reference the same instance.
struct SimContext
{
    // ── End-to-end delivery stats ─────────────────────────────────────────
    uint64_t dstDeliveredCount   = 0;
    uint64_t dstLatencySumUs     = 0;
    uint64_t dstHopSum           = 0;
    uint64_t hopDelaySumUs       = 0;
    uint64_t hopDelayCount       = 0;
    uint64_t hopDelayMinUs       = std::numeric_limits<uint64_t>::max();
    uint64_t firstDeliveryTimeUs = 0;

    // ── Network-wide counters ─────────────────────────────────────────────
    uint64_t txCount             = 0;
    uint64_t rxCount             = 0;
    uint64_t linkCreateCount     = 0;
    uint64_t lastLinkCreateTimeUs = 0;

    // ── Source sequencing ─────────────────────────────────────────────────
    uint32_t sourceSeq           = 0;
    uint32_t sduSentCount        = 0;  // AODV/DSR: logical SDUs sent

    // ── Per-node stats vectors ────────────────────────────────────────────
    std::vector<uint32_t> nodeRecvCount;
    std::vector<uint32_t> nodeFwdCount;
    std::vector<uint32_t> nodeTxWinSkip;
    std::vector<uint32_t> nodeBleMacTx;
    std::vector<uint32_t> nodeBleMacTxDrop;
    std::vector<uint32_t> nodeBleMacRx;
    std::vector<uint32_t> nodeBleMacRxErr;
    std::vector<uint32_t> nodeLinkCreateCount;
    std::vector<std::set<uint32_t>> nodeUsedSlots;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> linkSlotMap;

    // ── Per-packet delivery hook (set by test suite) ──────────────────────
    // Mirrors bitchat NetworkMetricsManager per-packet callbacks.
    // Phase 4: `hops` added (the routed-hops field from FloodHeader /
    // AodvDataHeader) so suites can accumulate per-pkt hop sums without
    // needing to peel headers again. Engine.onDelivery (which lacks
    // nodeId) wraps this with selfNodeId implicit; the wiring layer
    // re-injects nodeId here.
    // FEC (H-2026-06-06): `seq` added (the SDU sequence number stamped
    // by the source) so the test suite can demux per-stream / per-frame
    // arrivals (e.g., FEC pair-id = seq >> 1 for video parity-burst).
    // Existing callers ignore the new parameter; backward compatible.
    std::function<void(uint32_t nodeId, uint32_t pktSize, uint32_t seq,
                       uint64_t owdUs, uint8_t hops)>
        perPktDeliveryHook;

    bool earlyStop = false;

    void AllocNodeVectors(uint32_t nNodes)
    {
        nodeRecvCount.assign(nNodes, 0);
        nodeFwdCount.assign(nNodes, 0);
        nodeTxWinSkip.assign(nNodes, 0);
        nodeBleMacTx.assign(nNodes, 0);
        nodeBleMacTxDrop.assign(nNodes, 0);
        nodeBleMacRx.assign(nNodes, 0);
        nodeBleMacRxErr.assign(nNodes, 0);
        nodeLinkCreateCount.assign(nNodes, 0);
        nodeUsedSlots.assign(nNodes, std::set<uint32_t>{});
        linkSlotMap.clear();
    }

    void Reset()
    {
        dstDeliveredCount    = 0;
        dstLatencySumUs      = 0;
        dstHopSum            = 0;
        hopDelaySumUs        = 0;
        hopDelayCount        = 0;
        hopDelayMinUs        = std::numeric_limits<uint64_t>::max();
        firstDeliveryTimeUs  = 0;
        txCount              = 0;
        rxCount              = 0;
        linkCreateCount      = 0;
        lastLinkCreateTimeUs = 0;
        sourceSeq            = 0;
        sduSentCount         = 0;
        perPktDeliveryHook   = nullptr;
        earlyStop            = false;
        nodeRecvCount.clear();
        nodeFwdCount.clear();
        nodeTxWinSkip.clear();
        nodeBleMacTx.clear();
        nodeBleMacTxDrop.clear();
        nodeBleMacRx.clear();
        nodeBleMacRxErr.clear();
        nodeLinkCreateCount.clear();
        nodeUsedSlots.clear();
        linkSlotMap.clear();
    }
};
