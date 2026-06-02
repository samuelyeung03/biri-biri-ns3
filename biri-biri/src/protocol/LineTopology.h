#pragma once
#include <cstdint>
#include <functional>
#include <queue>
#include <unordered_set>
#include <vector>

// LineTopology — cycle avoidance for tree/line mesh formation.
// Before creating a BLE link between nodes i and j, BFS checks if they are
// already connected through existing links. If reachable, the link is skipped.
// Combined with maxPeers=2, this forces a spanning tree (line/chain) topology.

class LineTopology
{
public:
    using GetPeersFn = std::function<std::vector<uint32_t>(uint32_t)>;

    void SetGetPeers(GetPeersFn fn) { m_getPeers = std::move(fn); }

    // Returns true if creating link (i,j) would form a cycle.
    bool WouldFormCycle(uint32_t i, uint32_t j) const
    {
        if (!m_getPeers) return false;

        std::queue<uint32_t> q;
        std::unordered_set<uint32_t> visited;
        q.push(i);
        visited.insert(i);

        while (!q.empty()) {
            uint32_t cur = q.front();
            q.pop();
            for (uint32_t peer : m_getPeers(cur)) {
                if (peer == j) return true;
                if (!visited.count(peer)) {
                    visited.insert(peer);
                    q.push(peer);
                }
            }
        }
        return false;
    }

private:
    GetPeersFn m_getPeers;
};
