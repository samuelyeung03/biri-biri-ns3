#pragma once
#include <unordered_set>
#include <cstdint>

// Mirrors bitchat PacketProcessor.kt + SecurityManager.
// Deduplicates incoming packets and tracks per-node receive stats.
// In bitchat, PacketProcessor serializes per-peer processing via coroutine
// actors. In ns-3 the simulator is single-threaded so no locking is needed.
class PacketProcessor
{
public:
    // Returns true if uid is new (not yet seen). Inserts it into the cache.
    // Mirrors SecurityManager::isDuplicate (inverted).
    // The cache is permanent — never purged, matching bitchat SecurityManager.
    bool IsNew(uint64_t uid) { return m_seenCache.insert(uid).second; }

    void ClearCache() { m_seenCache.clear(); }

    // Per-node receive stats (mirrors NetworkMetricsManager counters).
    uint32_t recvCount    = 0;
    uint32_t dupDropCount = 0;
    uint32_t ttlDropCount = 0;

private:
    std::unordered_set<uint64_t> m_seenCache;
};
