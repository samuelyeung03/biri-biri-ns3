#pragma once
#include <cstdint>
#include <limits>
#include <functional>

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

    // ── Per-packet delivery hook (set by test suite) ──────────────────────
    // Mirrors bitchat NetworkMetricsManager per-packet callbacks.
    std::function<void(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs)>
        perPktDeliveryHook;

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
    }
};
