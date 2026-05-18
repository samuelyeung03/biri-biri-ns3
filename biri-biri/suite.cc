// Entry point for the biri-biri mesh test suite.
//
// Test groups:
//   1. Proof tests     — 1-hop and 2-hop BLE delivery validation
//   2. Flood sweep     — PDR vs node count (connectivity threshold)
//   3. Protocol comparison — flood vs AODV at same topology (paired RNG runs)
//   4. Mobility        — flood vs AODV under node movement
//   5. Stress tests    — high density, high mobility, sparse topology
//
// Build:  ./ns3 build biri-biri/suite
// Run:    ./ns3 run biri-biri/suite 2>&1 | tee results.txt
// Parse:  grep '^RESULT' results.txt

#include "../ble-common.h"
#include "protocol/PacketTypes.h"
#include "model/TestConfig.h"
#include "model/RunResult.h"
#include "mesh/MessageHandler.h"
#include "mesh/ConnectionManager.h"
#include "mesh/BleFloodNode.h"
#include "mesh/RoutingManager.h"
#include "flood-test.h"

// Helper: build a base config shared by paired flood/AODV tests.
static TestConfig BaseConfig(uint32_t n, double simTime, uint32_t rngRun,
                             bool mobile = false)
{
    TestConfig c;
    c.nNodes    = n;
    c.simTime   = simTime;
    c.areaSize  = 300.0;
    c.linkRange = 80.0;
    c.maxPeers  = 5;
    c.ttl       = 20;
    c.relayMove = mobile;
    c.speedMin  = 1.0;
    c.speedMax  = 3.0;
    c.rngRun    = rngRun; // pin topology so flood/AODV are comparable
    return c;
}

int main(int argc, char* argv[])
{
    // ── 1. Proof tests ───────────────────────────────────────────────────
    {
        TestConfig c; c.nNodes=2; c.simTime=15.0; c.ttl=2;
        c.areaSize=50.0; c.linkRange=60.0; c.relayMove=false;
        FloodTest::Run(c, "1hop_proof", LinkTopology::LINEAR);
    }
    {
        TestConfig c; c.nNodes=3; c.simTime=15.0; c.ttl=3;
        c.areaSize=100.0; c.linkRange=60.0; c.relayMove=false;
        FloodTest::Run(c, "2hop_proof", LinkTopology::LINEAR);
    }

    // ── 2. Flood size sweep — connectivity threshold ─────────────────────
    // Shows where flooding breaks down (too sparse) and where it saturates
    // (too dense → ble_skip explodes).
    for (uint32_t n : {5u, 30u, 50u, 100u})
    {
        auto c = BaseConfig(n, 20.0, 10 + n); // rngRun=10+n for sweep
        c.routingMode = 0;
        FloodTest::Run(c, "flood_n" + std::to_string(n));
    }

    // ── 3. Protocol comparison: flood vs AODV (same topology) ────────────
    // rngRun=1 for n=30, rngRun=2 for n=50 — verified connected topologies.
    {
        struct Pair { uint32_t n; uint32_t run; };
        for (auto p : std::vector<Pair>{{30u,1u},{50u,2u}})
            for (uint32_t mode : {0u, 1u})
            {
                auto c = BaseConfig(p.n, 30.0, p.run);
                c.routingMode   = mode;
                c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
                std::string label = std::string(mode == 0 ? "flood" : "aodv")
                                    + "_static_n" + std::to_string(p.n);
                FloodTest::Run(c, label);
            }
    }

    // ── 4. Mobility: flood vs AODV at n=50 ──────────────────────────────
    // Slow mobility (1-3 m/s): links break occasionally.
    // Expected: AODV repairs routes via RERR+RREQ; flood re-floods naturally.
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(50, 30.0, 300, /*mobile=*/true);
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        std::string label = std::string(mode == 0 ? "flood" : "aodv") + "_mobile_n50";
        FloodTest::Run(c, label);
    }

    // ── 5. Stress tests ──────────────────────────────────────────────────
    // 5a. High density (n=100): ble_skip dominates — does AODV help?
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(100, 20.0, 400);
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        std::string label = std::string(mode == 0 ? "flood" : "aodv") + "_dense_n100";
        FloodTest::Run(c, label);
    }

    // 5b. Fast mobility (3-8 m/s): topology changes rapidly.
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(50, 30.0, 500, /*mobile=*/true);
        c.speedMin      = 3.0;
        c.speedMax      = 8.0;
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        std::string label = std::string(mode == 0 ? "flood" : "aodv") + "_fast_n50";
        FloodTest::Run(c, label);
    }

    // 5c. Sparse topology (n=30, near connectivity threshold).
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(30, 20.0, 600);
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        std::string label = std::string(mode == 0 ? "flood" : "aodv") + "_sparse_n30";
        FloodTest::Run(c, label);
    }

    FloodStats::PrintTable();
    return 0;
}
