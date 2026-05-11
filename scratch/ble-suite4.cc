// ble-suite4.cc ─ Suite 4: Single-Flow Maximum Throughput Ceiling
//
// Goal: Show that as background peer count grows, Standard Mesh throughput
// drops linearly while Biribiri keeps it flat near the physical ceiling.
//
// Topology ─ Saturated Relay (3 + numBgPeers nodes):
//
//   N0(0,0) ── N1(10,0) ── N2(20,0)   [data flow]
//                │ │ │
//          N3...N_{2+k}              [background peers, star, radius 8 m]
//
// Data flow: N0 → N2 (2-hop, via N1)
// Background peers: connected to N1 with ACL only; receive NO data payload.
//
// Run A (--biribiri=0):  N0-N1, N1-N2 at CI=50ms; BG peers at CI=50ms
// Run B (--biribiri=1):  N0-N1, N1-N2 at CI=7.5ms; BG peers at CI=1000ms
//
// Usage (sweep numBgPeers 1..6):
//   ./ns3 run ble-suite4 -- --numBgPeers=2 --biribiri=0
//   ./ns3 run ble-suite4 -- --numBgPeers=2 --biribiri=1
//
// The run-suites.sh script iterates numBgPeers from 1 to 6 automatically.

#include "ble-common.h"

int
main(int argc, char* argv[])
{
    // ── Suite defaults ────────────────────────────────────────────────────
    uint32_t numBgPeers  = 2;    // background peers on N1 (1..6)
    bool     biriBiri    = false; // false=RunA standard, true=RunB Biribiri
    uint32_t simTimeSec  = 20;
    uint32_t pktSz       = 200;  // bytes per packet

    CommandLine cmd(__FILE__);
    cmd.AddValue("numBgPeers", "Number of background peers connected to relay N1 (1-6)",
                 numBgPeers);
    cmd.AddValue("biribiri",   "0=Standard Mesh, 1=Biribiri (short data CI + deep-sleep BG)",
                 biriBiri);
    cmd.AddValue("simTime",    "Simulation time in seconds",  simTimeSec);
    cmd.AddValue("packetSize", "Data payload (bytes)",        pktSz);
    cmd.Parse(argc, argv);

    if (numBgPeers < 1) numBgPeers = 1;
    if (numBgPeers > 6) numBgPeers = 6;

    // ── Global configuration ──────────────────────────────────────────────
    g_nNodes        = 3 + numBgPeers;
    g_srcNode       = 0;
    g_dstNode       = 2;
    g_simTime       = static_cast<double>(simTimeSec);
    g_packetSize    = pktSz;
    // 200B payload + 7B GATT + 26B AOMDV + 8B BleMac = 241B.
    // At 1M PHY: (241+10)*8/1e6 = 2008 µs → use 2.5 ms window.
    g_txWindowMs    = 2.5;
    g_noLoss        = true;
    g_relayMove     = false;
    g_ttl           = 4;
    g_dataStartTime = 2.0;
    g_biriBiri      = biriBiri;
    g_cisBgCiMult   = 0.0;    // CIs set manually

    // CI definitions:
    //   Standard Mesh: all links at CI=40 (50 ms)
    //   Biribiri:      audio path at CI=6 (7.5 ms), background at CI=800 (1000 ms)
    const uint32_t CI_STANDARD = 40;   // 50 ms
    const uint32_t CI_AUDIO    =  6;   //  7.5 ms
    const uint32_t CI_DEEP_SLP = 800;  // 1000 ms

    uint32_t dataCi = biriBiri ? CI_AUDIO    : CI_STANDARD;
    uint32_t bgCi   = biriBiri ? CI_DEEP_SLP : CI_STANDARD;

    // Source interval: saturate the link — send much faster than CI so the
    // radio is the bottleneck, not the application source rate.
    // 5 ms interval ≈ 320 kbps offered; ceiling is ~100-800 kbps depending on CI.
    g_sourceInterval  = MilliSeconds(5.0);
    g_nbConnInterval  = dataCi; // CIS ISO_Interval = dataCi for biri-biri

    SuiteSetRouting(2); // AOMDV

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Create nodes & positions ──────────────────────────────────────────
    g_nodes.Create(g_nNodes);
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);

    SuiteSetPosition(0,  0.0, 0.0);  // Source
    SuiteSetPosition(1, 10.0, 0.0);  // Relay N1
    SuiteSetPosition(2, 20.0, 0.0);  // Destination

    // Background peers evenly distributed on a circle of radius 8 m around N1
    const double bgRadius = 8.0;
    for (uint32_t k = 0; k < numBgPeers; ++k) {
        double angle = 2.0 * M_PI * k / numBgPeers;
        SuiteSetPosition(3 + k,
                         10.0 + bgRadius * std::cos(angle),
                              0.0 + bgRadius * std::sin(angle));
    }

    // ── Install BLE ───────────────────────────────────────────────────────
    SuiteInstallBle(false);

    // ── Create links ──────────────────────────────────────────────────────
    // N1 has 2 audio-path links + numBgPeers background links.
    // Total connections on N1 = numBgPeers + 2.
    // maxSlots = numBgPeers + 2 + 1 (Vizing's theorem guarantee, ≤8).
    const uint32_t maxConnsN1 = numBgPeers + 2;
    const uint32_t MS = maxConnsN1 + 1;

    // For the slotStep assertion to hold for the audio CI:
    //   slotStep = floor(dataCi_us / MS / 1250) * 1250
    //   With CI_AUDIO=6 (7500us), MS=9: slotStep = floor(7500/9/1250)*1250
    //                                            = floor(0.67)*1250 = 0 !
    // To avoid zero slotStep, cap MS at dataCi / (txWindowMs_us / 1250):
    //   max slots that fit = floor(dataCi_us / txWindowMs_us)
    //   With CI=6 (7500us), txWindow=1000us: max = 7 slots.
    // We therefore limit MS and use a minimum that keeps the assert passing.
    const uint32_t maxSlotsAudio = std::max(
        2u,
        std::min(MS,
                 static_cast<uint32_t>(dataCi * 1250u /
                                       static_cast<uint32_t>(g_txWindowMs * 1000.0 + 1))));

    std::cout << "[suite4] numBgPeers=" << numBgPeers
              << "  dataCi=" << (dataCi * 1.25) << "ms"
              << "  bgCi="   << (bgCi   * 1.25) << "ms"
              << "  biriBiri=" << biriBiri
              << "  maxSlotsAudio=" << maxSlotsAudio
              << "  MS=" << MS << "\n";

    Simulator::Schedule(MilliSeconds(200), [maxSlotsAudio, MS, dataCi, bgCi, numBgPeers]() {
        // Audio-path links (N0-N1 and N1-N2)
        CreateBleLink(0, 1, dataCi, 0, maxSlotsAudio);
        CreateBleLink(1, 2, dataCi, 1, maxSlotsAudio);

        // Background-peer links (N1 ─ N3, N4, ..., N_{2+numBgPeers})
        for (uint32_t k = 0; k < numBgPeers; ++k) {
            uint32_t peer = 3 + k;
            uint32_t slot = 2 + k; // slots 2..2+numBgPeers-1 on N1
            CreateBleLink(1, peer, bgCi, slot, MS);
        }
    });

    // ── Schedule simulation events ────────────────────────────────────────
    SuiteScheduleSimulation();

    // ── Run ───────────────────────────────────────────────────────────────
    SuiteRun();

    // ── Results ───────────────────────────────────────────────────────────
    double dataDurS  = std::max(0.01, g_simTime - g_dataStartTime);
    double bitrateKbps = static_cast<double>(g_dstDeliveredCount)
                       * g_packetSize * 8.0 / 1000.0 / dataDurS;

    // Count skipped TX windows on N1 (relay) — key indicator of contention
    uint64_t n1Skip  = g_nodeTxWinSkip[1];
    uint64_t n1Drop  = g_nodeBleMacTxDrop[1];

    std::cout << "\n[suite4] Throughput Ceiling Results:\n";
    std::cout << "  numBgPeers    : " << numBgPeers << "\n";
    std::cout << "  RunType       : " << (biriBiri ? "Biribiri" : "Standard") << "\n";
    std::cout << "  data_CI       : " << (dataCi * 1.25) << " ms\n";
    std::cout << "  bg_CI         : " << (bgCi   * 1.25) << " ms\n";
    std::cout << "  pkts_tx       : " << g_sourceSeq << "\n";
    std::cout << "  pkts_rx       : " << g_dstDeliveredCount << "\n";
    std::cout << "  bitrate       : " << std::fixed << std::setprecision(1)
              << bitrateKbps << " kbps\n";
    std::cout << "  N1 txWinSkip  : " << n1Skip << "\n";
    std::cout << "  N1 txDrop     : " << n1Drop << "\n";

    // Machine-parseable line for the sweep graph
    std::string label = std::string("Suite4_") + (biriBiri ? "Biribiri" : "Standard")
                      + "_bgPeers" + std::to_string(numBgPeers);
    std::cout << "RESULT_S4"
              << " label="       << label
              << " run="         << (biriBiri ? "Biribiri" : "Standard")
              << " numBgPeers="  << numBgPeers
              << " bitrate_kbps=" << std::fixed << std::setprecision(1) << bitrateKbps
              << " pkts_tx="     << g_sourceSeq
              << " pkts_rx="     << g_dstDeliveredCount
              << " n1_skip="     << n1Skip
              << " n1_drop="     << n1Drop
              << "\n";

    SuiteConclusion(label);
    return 0;
}
