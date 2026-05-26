// connectivity_check.cc — Fast BFS connectivity test (no PHY simulation)
// Replicates topology generation from biri-biri/test/my-ble-test.cc and checks
// whether node 0 can reach node N-1 via BFS on the constructed link graph.
//
// Matches my-ble-test.cc defaults exactly:
//   - rngSeed=1, rngRun varied per seed
//   - areaSize=100m, linkRange=50m, nNodes=50
//   - srcNode (node 0) fixed at (1.0, areaSize-1)
//   - dstNode (node N-1) fixed at (areaSize-1, 1.0)
//   - relay nodes (1..N-2) placed via UniformRandomVariable[Min=0|Max=areaSize]
//   - TryCreateDynamicLinks: sort candidate pairs in range by ascending
//     combined degree, then greedily add until both endpoints hit maxPeers.
//     Iterate until no new link is added (TryCreateDynamicLinks is called
//     periodically in the real simulation; we run to fixed point here).

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/mobility-module.h"

#include <iostream>
#include <vector>
#include <queue>
#include <set>
#include <algorithm>
#include <cmath>
#include <iomanip>

using namespace ns3;

struct NodePos { double x, y; };

static bool Reachable(const std::vector<std::vector<uint32_t>>& adj, uint32_t src, uint32_t dst)
{
    std::vector<bool> visited(adj.size(), false);
    std::queue<uint32_t> q;
    q.push(src);
    visited[src] = true;
    while (!q.empty()) {
        uint32_t cur = q.front(); q.pop();
        if (cur == dst) return true;
        for (uint32_t nb : adj[cur]) {
            if (!visited[nb]) { visited[nb] = true; q.push(nb); }
        }
    }
    return false;
}

int main(int argc, char* argv[])
{
    uint32_t maxPeers   = 4;
    uint32_t seed       = 1;       // rngRun (matches my-ble-test --rngRun)
    uint32_t rngSeed    = 1;       // RngSeedManager seed (matches my-ble-test default)
    uint32_t nNodes     = 50;
    double   areaSize   = 100.0;
    double   linkRange  = 50.0;
    uint32_t srcNode    = 0;
    uint32_t dstNode    = UINT32_MAX;

    CommandLine cmd(__FILE__);
    cmd.AddValue("maxPeers",  "Max connections per node", maxPeers);
    cmd.AddValue("seed",      "RngRun (varies topology)", seed);
    cmd.AddValue("rngSeed",   "RngSeedManager seed",      rngSeed);
    cmd.AddValue("nNodes",    "Number of nodes",          nNodes);
    cmd.AddValue("area",      "Area side length (m)",     areaSize);
    cmd.AddValue("linkRange", "Link range (m)",           linkRange);
    cmd.AddValue("srcNode",   "Source node id",           srcNode);
    cmd.AddValue("dstNode",   "Destination node id",      dstNode);
    cmd.Parse(argc, argv);

    if (dstNode == UINT32_MAX) dstNode = nNodes - 1;

    RngSeedManager::SetSeed(rngSeed);
    RngSeedManager::SetRun(seed);

    // Replicate the position-allocator behaviour of my-ble-test.cc:
    //   - src/dst are FIXED at corners, no RNG draws.
    //   - relay nodes use RandomRectanglePositionAllocator with X,Y in
    //     UniformRandomVariable[Min=0|Max=areaSize].  The allocator draws
    //     X then Y for each successive GetNext() call.
    std::vector<NodePos> pos(nNodes);

    pos[srcNode].x = 1.0;
    pos[srcNode].y = areaSize - 1.0;
    pos[dstNode].x = areaSize - 1.0;
    pos[dstNode].y = 1.0;

    Ptr<UniformRandomVariable> rngX = CreateObject<UniformRandomVariable>();
    Ptr<UniformRandomVariable> rngY = CreateObject<UniformRandomVariable>();
    rngX->SetAttribute("Min", DoubleValue(0.0));
    rngX->SetAttribute("Max", DoubleValue(areaSize));
    rngY->SetAttribute("Min", DoubleValue(0.0));
    rngY->SetAttribute("Max", DoubleValue(areaSize));

    // mobileNodes are iterated in id order, skipping src and dst (see
    // my-ble-test.cc:3722-3753).  Each gets pos->GetNext() which draws X
    // then Y from the underlying RVs.
    for (uint32_t i = 0; i < nNodes; ++i) {
        if (i == srcNode || i == dstNode) continue;
        pos[i].x = rngX->GetValue();
        pos[i].y = rngY->GetValue();
    }

    // Replicate TryCreateDynamicLinks (my-ble-test.cc:1056-1244):
    //   1. Collect all unconnected pairs (i,j) with i<j and dist<=linkRange.
    //   2. Sort by ascending (deg[i]+deg[j]).
    //   3. Greedily add each link if neither endpoint is saturated.
    //   4. Iterate until no link is added (this loop is scheduled periodically
    //      in the real sim; running to fixed point here gives the steady state).
    std::vector<std::set<uint32_t>> adj(nNodes);
    std::vector<uint32_t> degree(nNodes, 0);

    bool changed = true;
    while (changed) {
        changed = false;
        struct Candidate { uint32_t i, j; double dist; uint32_t degreeSum; };
        std::vector<Candidate> candidates;

        for (uint32_t i = 0; i < nNodes; ++i) {
            for (uint32_t j = i + 1; j < nNodes; ++j) {
                double dx = pos[i].x - pos[j].x;
                double dy = pos[i].y - pos[j].y;
                double dist = std::sqrt(dx*dx + dy*dy);
                if (dist > linkRange) continue;
                if (adj[i].count(j)) continue;
                candidates.push_back({i, j, dist, degree[i] + degree[j]});
            }
        }

        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& a, const Candidate& b) {
                      return a.degreeSum < b.degreeSum;
                  });

        for (auto& c : candidates) {
            if (adj[c.i].count(c.j)) continue;
            if (degree[c.i] >= maxPeers || degree[c.j] >= maxPeers) continue;
            adj[c.i].insert(c.j);
            adj[c.j].insert(c.i);
            degree[c.i]++;
            degree[c.j]++;
            changed = true;
        }
    }

    std::vector<std::vector<uint32_t>> adjList(nNodes);
    for (uint32_t i = 0; i < nNodes; ++i)
        adjList[i].assign(adj[i].begin(), adj[i].end());

    uint32_t totalLinks = 0;
    for (uint32_t i = 0; i < nNodes; ++i) totalLinks += degree[i];
    totalLinks /= 2;

    bool connected = Reachable(adjList, srcNode, dstNode);
    std::cout << "CONN maxPeers=" << maxPeers
              << " seed=" << seed
              << " connected=" << (connected ? 1 : 0)
              << " links=" << totalLinks
              << " area=" << areaSize
              << " linkRange=" << linkRange
              << "\n";
    return 0;
}
