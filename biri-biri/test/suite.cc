// Entry point for the biri-biri mesh test suite.
//
// Test groups:
//   1. Proof tests     — 1-hop and 2-hop BLE delivery validation
//   2. Flood sweep     — PDR vs node count (connectivity threshold)
//   3. Protocol comparison — flood vs AODV at same topology (paired RNG runs)
//   4. Mobility        — flood vs AODV under node movement
//   5. Stress tests    — high density, high mobility, sparse topology
//   6. Max throughput  — flood vs AODV vs AODV+postci (60s window)
//
// Build:   ./ns3 build biri-biri/test/suite
// Run all: ./ns3 run biri-biri/test/suite 2>&1 | tee results.txt
// Parallel (uses all cores):
//   EXE=./build/scratch/biri-biri/test/ns3-dev-test_suite-default
//   for g in 1 2 3 4 5 6; do $EXE --group=$g >results_g$g.txt 2>&1 & done; wait
//   grep '^RESULT' results_g*.txt | sort -t= -k2,2

#define BLE_SUITE_SKIP_MAIN
// Phase 6g: BLE_LEGACY_MIRROR_GLOBALS macro deleted along with BleNode.h's
// gated mirror writes. Per-node engine dispatch is now universal.
#include "ble-common.h"
#include "../src/protocol/PacketTypes.h"
#include "../src/mesh/MessageHandler.h"
#include "../src/mesh/BleNode.h"
#include "FloodTest.h"
#include "RunResult.h"

static BleConfig DefaultBle() { return BleConfig{}; }

static SimConfig BaseConfig(uint32_t n, double simTime, uint32_t rngRun,
                             bool mobile = false)
{
    SimConfig c;
    c.nNodes    = n;
    c.simTime   = simTime;
    c.areaSize  = 300.0;
    c.linkRange = 80.0;
    c.ttl       = 20;
    c.relayMove = mobile;
    c.speedMin  = 1.0;
    c.speedMax  = 3.0;
    c.rngRun    = rngRun;
    return c;
}

// ── Group runners ─────────────────────────────────────────────────────────────

static void RunGroup1()
{
    BleConfig ble = DefaultBle();
    SimConfig c;

    c.nNodes=2; c.simTime=15.0; c.ttl=2; c.areaSize=50.0; c.linkRange=60.0;
    FloodTest::Run(ble, c, "1hop_proof", LinkTopology::LINEAR);

    c.nNodes=3; c.simTime=15.0; c.ttl=3; c.areaSize=100.0; c.linkRange=60.0;
    FloodTest::Run(ble, c, "2hop_proof", LinkTopology::LINEAR);
}

static void RunGroup2()
{
    BleConfig ble = DefaultBle();
    for (uint32_t n : {5u, 30u, 50u, 100u})
    {
        auto c = BaseConfig(n, 20.0, 10 + n);
        c.routingMode = 0;
        FloodTest::Run(ble, c, "flood_n" + std::to_string(n));
    }
}

static void RunGroup3()
{
    BleConfig ble = DefaultBle();
    struct Pair { uint32_t n; uint32_t run; };
    for (auto p : std::vector<Pair>{{30u,1u},{50u,2u}})
        for (uint32_t mode : {0u, 1u})
        {
            auto c = BaseConfig(p.n, 30.0, p.run);
            c.routingMode   = mode;
            c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
            std::string label = std::string(mode == 0 ? "flood" : "aodv")
                                + "_static_n" + std::to_string(p.n);
            FloodTest::Run(ble, c, label);
        }
}

static void RunGroup4()
{
    BleConfig ble = DefaultBle();
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(50, 30.0, 300, /*mobile=*/true);
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        FloodTest::Run(ble, c,
            std::string(mode == 0 ? "flood" : "aodv") + "_mobile_n50");
    }
}

static void RunGroup5()
{
    BleConfig ble = DefaultBle();

    // 5a. High density
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(100, 20.0, 400);
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        FloodTest::Run(ble, c,
            std::string(mode == 0 ? "flood" : "aodv") + "_dense_n100");
    }
    // 5b. Fast mobility
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(50, 30.0, 500, /*mobile=*/true);
        c.speedMin = 3.0; c.speedMax = 8.0;
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        FloodTest::Run(ble, c,
            std::string(mode == 0 ? "flood" : "aodv") + "_fast_n50");
    }
    // 5c. Sparse
    for (uint32_t mode : {0u, 1u})
    {
        auto c = BaseConfig(30, 20.0, 600);
        c.routingMode   = mode;
        c.dataStartTime = (mode == 1) ? 5.0 : 3.0;
        FloodTest::Run(ble, c,
            std::string(mode == 0 ? "flood" : "aodv") + "_sparse_n30");
    }
}

// Group 7: peer-count vs P(dst unreachable) sweep.
// 50 nodes, 250m x 250m, flood mode, maxConn 2..10, 100 RNG seeds each.
static void RunGroup7()
{
    struct SweepRow { int maxConn; int unreachable; };
    std::vector<SweepRow> table;

    for (int maxConn = 2; maxConn <= 10; ++maxConn)
    {
        int unreachable = 0;
        for (int seed = 1; seed <= 100; ++seed)
        {
            BleConfig ble;
            ble.maxConn = static_cast<uint32_t>(maxConn);

            SimConfig c;
            c.nNodes        = 50;
            c.areaSize      = 250.0;
            c.linkRange     = 80.0;
            c.simTime       = 30.0;
            c.dataStartTime = 3.0;
            c.ttl           = 20;
            c.routingMode   = 0;
            c.rngRun        = static_cast<uint32_t>(seed);

            FloodTest::Run(ble, c,
                "peer" + std::to_string(maxConn) + "_s" + std::to_string(seed));

            if (FloodStats::GetLastResult().pktsRx == 0)
                ++unreachable;
            FloodStats::Clear();
        }
        table.push_back({maxConn, unreachable});
    }

    std::printf("\n=== Peer Sweep: P(dst unreachable) vs maxConn ===\n");
    std::printf("%-10s %12s %15s\n", "maxConn", "Unreachable", "P(unreachable)");
    std::printf("%-10s %12s %15s\n", "----------", "------------", "---------------");
    for (const auto& row : table)
        std::printf("%-10d %12d %15.3f\n",
                    row.maxConn, row.unreachable, row.unreachable / 100.0);
}

// Group 6: max throughput & latency benchmark.
// Four modes on identical topologies (same rngRun), 60s window.
//   flood       — baseline flood
//   aodv        — AODV, no CI change
//   aodv_ci8    — AODV, path CI → 10ms after route found
//   aodv_ci6    — AODV, path CI → 7.5ms after route found
static void RunGroup6()
{
    for (uint32_t n : {30u, 50u})
    {
        const uint32_t rng = 1;
        const double   T   = 60.0;

        { BleConfig b = DefaultBle();
          auto c = BaseConfig(n, T, rng); c.routingMode=0; c.dataStartTime=3.0;
          FloodTest::Run(b, c, "tput_flood_n" + std::to_string(n)); }

        { BleConfig b = DefaultBle();
          auto c = BaseConfig(n, T, rng); c.routingMode=1; c.dataStartTime=5.0;
          FloodTest::Run(b, c, "tput_aodv_n" + std::to_string(n)); }

        { BleConfig b = DefaultBle(); b.postRouteCiUnits = 12;
          auto c = BaseConfig(n, T, rng); c.routingMode=1; c.dataStartTime=5.0;
          FloodTest::Run(b, c, "tput_aodv_ci12_n" + std::to_string(n)); }

        // Sanity check: baseline after ci12.
        { BleConfig b = DefaultBle();
          auto c = BaseConfig(n, T, rng); c.routingMode=1; c.dataStartTime=5.0;
          FloodTest::Run(b, c, "tput_aodv_post_ci12_n" + std::to_string(n)); }

        { BleConfig b = DefaultBle(); b.postRouteCiUnits = 8;
          b.bgCiUnits = 24; // no background CI change — isolates path-only effect
          auto c = BaseConfig(n, T, rng); c.routingMode=1; c.dataStartTime=5.0;
          FloodTest::Run(b, c, "tput_aodv_ci8_nobg_n" + std::to_string(n)); }

        { BleConfig b = DefaultBle(); b.postRouteCiUnits = 8;
          // bgCiUnits=0 → auto: NearestCoprimePrime(48, 8) = 47 units ≈ 59ms
          auto c = BaseConfig(n, T, rng); c.routingMode=1; c.dataStartTime=5.0;
          FloodTest::Run(b, c, "tput_aodv_ci8_n" + std::to_string(n)); }

        { BleConfig b = DefaultBle(); b.postRouteCiUnits = 6;
          auto c = BaseConfig(n, T, rng); c.routingMode=1; c.dataStartTime=5.0;
          FloodTest::Run(b, c, "tput_aodv_ci6_n" + std::to_string(n)); }
    }
}

// ── main ──────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[])
{
    // Parse optional --group=N (1-6).  0 or absent = run all groups sequentially.
    int group = 0;
    for (int i = 1; i < argc; ++i)
    {
        std::string arg(argv[i]);
        if (arg.rfind("--group=", 0) == 0)
            group = std::stoi(arg.substr(8));
        else if (arg == "--group" && i + 1 < argc)
            group = std::stoi(argv[++i]);
    }

    auto run = [&](int g, auto fn) {
        if (group == 0 || group == g) fn();
    };

    run(1, RunGroup1);
    run(2, RunGroup2);
    run(3, RunGroup3);
    run(4, RunGroup4);
    run(5, RunGroup5);
    run(6, RunGroup6);
    run(7, RunGroup7);

    FloodStats::PrintTable();
    return 0;
}
