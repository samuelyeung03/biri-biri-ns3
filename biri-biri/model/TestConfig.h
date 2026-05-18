#pragma once
#include <cstdint>

// Mirrors bitchat AppConstants.kt — all tunable parameters for one test run.
struct TestConfig
{
    uint32_t nNodes            = 50;
    double   simTime           = 60.0;
    uint32_t packetSize        = 200;
    double   areaSize          = 300.0;
    double   linkRange         = 80.0;
    uint32_t ttl               = 8;
    uint32_t maxPeers          = 5;
    bool     relayMove         = false;
    double   speedMin          = 1.0;
    double   speedMax          = 3.0;
    double   keepaliveInterval = 5.0;
    bool     noLoss            = true;  // disable PHY error model for clean stats
    double   dataStartTime     = 3.0;   // warm-up window before data injection
    uint32_t routingMode       = 0;     // 0=FLOOD, 1=AODV
    uint32_t rngRun            = 0;     // 0=auto-increment, >0=fixed run ID
};
