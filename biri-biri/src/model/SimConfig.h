#pragma once
#include <cstdint>

// Simulation/topology parameters — controls the ns-3 scenario, not the BLE radio.
struct SimConfig
{
    // ── Topology ──────────────────────────────────────────────────────────
    uint32_t nNodes        = 50;
    double   areaSize      = 300.0;  // metres (square deployment area)
    double   linkRange     = 80.0;   // metres (BLE radio range)
    bool     relayMove     = false;  // enable random-waypoint mobility
    double   speedMin      = 1.0;    // m/s
    double   speedMax      = 3.0;    // m/s

    // ── Timing ────────────────────────────────────────────────────────────
    double   simTime       = 60.0;   // seconds
    double   dataStartTime = 3.0;    // warm-up window before data injection

    // ── Application ───────────────────────────────────────────────────────
    uint32_t packetSize    = 200;    // bytes (app payload)
    uint32_t ttl           = 8;      // flood TTL (hops)
    uint32_t routingMode   = 0;      // 0=FLOOD, 1=AODV

    // ── RNG ───────────────────────────────────────────────────────────────
    uint32_t rngRun        = 0;      // 0=auto-increment, >0=fixed run ID
};
