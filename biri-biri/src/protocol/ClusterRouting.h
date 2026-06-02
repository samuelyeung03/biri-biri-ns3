#pragma once
#include <cstdint>

// Clustering Routing — shared types.
//
// Phase 5: legacy `ClusterCallbacks` struct + `ClusterEngine` class deleted.
// All cluster routing now flows through the per-node `ClusterNodeEngine`
// (one instance per BleNode, owns its own head-election state + an
// internal `AodvNodeEngine` data substrate). ClusterNodeEngine reuses
// `ClusterConfig` and `ClusterNodeInfo` from this header; the legacy
// class had no remaining callers tree-wide post-Phase 6g.

struct ClusterConfig
{
    uint32_t advIntervalMs   = 5000;
    uint32_t routeTimeoutMs  = 30000;
    uint32_t maxPending      = 10;
    uint8_t  maxAdvHops      = 3;
};

struct ClusterNodeInfo
{
    uint32_t headId    = UINT32_MAX;
    uint32_t hopToHead = UINT32_MAX;
    bool     isHead    = false;
};
