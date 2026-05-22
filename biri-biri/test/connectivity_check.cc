// connectivity_check.cc — Fast connectivity test (no PHY simulation)
// Replicates topology generation from routing_comparison.cc and checks
// if node 0 can reach node 49 via BFS on the constructed graph.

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

static constexpr uint32_t N_NODES = 50;
static constexpr double AREA = 100.0;
static constexpr double LINK_RANGE = 70.0;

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
    uint32_t maxPeers = 4;
    uint32_t seed = 1;

    CommandLine cmd(__FILE__);
    cmd.AddValue("maxPeers", "Max connections per node", maxPeers);
    cmd.AddValue("seed", "RNG run", seed);
    cmd.Parse(argc, argv);

    RngSeedManager::SetSeed(30624700);
    RngSeedManager::SetRun(seed);

    Ptr<UniformRandomVariable> rngX = CreateObject<UniformRandomVariable>();
    Ptr<UniformRandomVariable> rngY = CreateObject<UniformRandomVariable>();
    rngX->SetAttribute("Min", DoubleValue(5.0));
    rngX->SetAttribute("Max", DoubleValue(AREA - 5.0));
    rngY->SetAttribute("Min", DoubleValue(5.0));
    rngY->SetAttribute("Max", DoubleValue(AREA - 5.0));

    std::vector<NodePos> pos(N_NODES);
    for (uint32_t i = 0; i < N_NODES; ++i) {
        pos[i].x = rngX->GetValue();
        pos[i].y = rngY->GetValue();
    }

    // Replicate TryCreateDynamicLinks logic (iterative until stable)
    std::vector<std::set<uint32_t>> adj(N_NODES);
    std::vector<uint32_t> degree(N_NODES, 0);

    bool changed = true;
    while (changed) {
        changed = false;
        struct Candidate { uint32_t i, j; double dist; uint32_t degreeSum; };
        std::vector<Candidate> candidates;

        for (uint32_t i = 0; i < N_NODES; ++i) {
            for (uint32_t j = i + 1; j < N_NODES; ++j) {
                double dx = pos[i].x - pos[j].x;
                double dy = pos[i].y - pos[j].y;
                double dist = std::sqrt(dx*dx + dy*dy);
                if (dist > LINK_RANGE) continue;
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

    // Convert to adjacency list
    std::vector<std::vector<uint32_t>> adjList(N_NODES);
    for (uint32_t i = 0; i < N_NODES; ++i)
        adjList[i].assign(adj[i].begin(), adj[i].end());

    uint32_t totalLinks = 0;
    for (uint32_t i = 0; i < N_NODES; ++i) totalLinks += degree[i];
    totalLinks /= 2;

    bool connected = Reachable(adjList, 0, 49);
    std::cout << "CONN maxPeers=" << maxPeers << " seed=" << seed
              << " connected=" << (connected ? 1 : 0)
              << " links=" << totalLinks << "\n";
    return 0;
}
