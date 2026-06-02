#pragma once
#include <cstdint>
#include "ns3/nstime.h"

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

    // Routing strategy. Stays uint32_t in Phase 2a; the type flip to the
    // typed `RoutingMode` enum (in AodvRouting.h) happens in substep 2c
    // when we touch every consumer at once.
    // 0=FLOOD, 1=AODV, 2=AOMDV, 3=DSR.
    uint32_t routingMode    = 0;

    // ── Source / destination flow ─────────────────────────────────────────
    uint32_t  srcNode        = 0;
    uint32_t  dstNode        = UINT32_MAX;
    bool      dstRelay       = false;          // dst keeps re-flooding
    ns3::Time sourceInterval = ns3::MilliSeconds(100);

    // GATT/L2CAP/ATT overhead added on top of the application payload size
    // when the source builds a Packet. Stays here (not in BleConfig) because
    // it shapes the test traffic, not the radio.
    uint32_t gattOverhead   = 7;

    // PacketSocket protocol number used by the simulated GATT characteristic.
    // Constant across the simulation; lifted from the legacy `g_port` global.
    uint16_t port           = 5000;

    // ── RNG ───────────────────────────────────────────────────────────────
    uint32_t rngRun        = 0;      // 0=auto-increment, >0=fixed run ID

    // Phase 6g: useLegacyDispatch flag deleted. The per-node RoutingEngine
    // is now the universal receive-path dispatch; the legacy free-function
    // HandleAodv*/HandleFloodReceive branch in BleNode::OnReceive was
    // removed alongside.
};
