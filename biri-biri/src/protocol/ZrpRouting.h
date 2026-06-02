#pragma once
#include <cstdint>

// ZRP — Zone Routing Protocol shared types.
//
// Phase 5: legacy `ZrpCallbacks` struct + `ZrpEngine` class deleted.
// All ZRP routing now flows through the per-node `ZrpNodeEngine`
// (one instance per BleNode, owns its own zone/inter tables and
// IARP/IERP seq state). ZrpNodeEngine reuses `ZrpConfig` and
// `ZrpRouteEntry` from this header; the legacy class had no
// remaining callers tree-wide post-Phase 6g.

struct ZrpConfig
{
    uint32_t zoneRadius      = 2;      // hops
    uint32_t iarpIntervalMs  = 5000;   // beacon period
    uint32_t routeTimeoutMs  = 30000;
    uint32_t ierpRetries     = 3;
    uint32_t maxPending      = 10;
};

struct ZrpRouteEntry
{
    uint32_t nextHop  = UINT32_MAX;
    uint32_t hops     = UINT32_MAX;
    int64_t  expiryUs = 0;
    bool valid(int64_t nowUs) const { return hops < UINT32_MAX && expiryUs > nowUs; }
};
