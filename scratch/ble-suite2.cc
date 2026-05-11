// ble-suite2.cc ─ Suite 2: Latency vs. CI Relaxation Trade-off
//
// Goal: Prove that end-to-end latency scales linearly with the connection
// interval (CI) regardless of hop count.  Because the relay forwarding path
// uses bypassHci=true (immediate, no per-hop CE wait), each packet incurs
// only ONE CE wait at the first hop, giving:
//
//     Latency  ≈  CI × 1.3   (1.0 CI store-and-forward + ~0.3 CI overhead)
//
// Demonstrate that globally relaxing CI destroys real-time audio latency,
// and that Biribiri's dual-plane (short CIS audio + relaxed routing CI)
// decouples link-layer throughput from per-packet audio latency.
//
// Topology – 4-node linear chain (3 hops):
//
//   N0(0,0) ── N1(10,0) ── N2(20,0) ── N3(30,0)
//   Source       Relay        Relay     Destination
//
// Runs (controlled by --globalCi, --biriBiri):
//   Run 1 (globalCi=6  )  : all links 7.5 ms  — high collision, low bitrate
//   Run 2 (globalCi=40 )  : all links  50 ms  — ~200 ms E2E latency
//   Run 3 (globalCi=160)  : all links 200 ms  — ~800 ms E2E latency
//   Run 4 (globalCi=6,
//          biriBiri=1 )   : Biribiri 7.5 ms CIS + relaxed background CI
//                           → low latency AND zero packet loss
//
// Usage:
//   ./ns3 run ble-suite2 -- --globalCi=6
//   ./ns3 run ble-suite2 -- --globalCi=40
//   ./ns3 run ble-suite2 -- --globalCi=160
//   ./ns3 run ble-suite2 -- --globalCi=6  --biriBiri=1

#include "ble-common.h"

int
main(int argc, char* argv[])
{
    // ── Suite defaults ────────────────────────────────────────────────────
    uint32_t globalCi    = 40;   // CI in 1.25 ms units (6=7.5ms, 40=50ms, 160=200ms)
    bool     biriBiri    = false;
    uint32_t simTimeSec  = 30;
    uint32_t pktSz       = 200;  // data payload bytes

    CommandLine cmd(__FILE__);
    cmd.AddValue("globalCi",  "Connection interval for ALL links, in 1.25 ms units "
                               "(6=7.5ms, 40=50ms, 160=200ms)", globalCi);
    cmd.AddValue("biriBiri",  "Enable CIS biri-biri path upgrade (use with globalCi=6)",
                               biriBiri);
    cmd.AddValue("simTime",   "Simulation time in seconds",  simTimeSec);
    cmd.AddValue("packetSize","Data payload size (bytes)",   pktSz);
    cmd.Parse(argc, argv);

    // ── Global configuration ──────────────────────────────────────────────
    g_nNodes          = 4;
    g_srcNode         = 0;
    g_dstNode         = 3;
    g_simTime         = static_cast<double>(simTimeSec);
    g_packetSize      = pktSz;
    g_nbConnInterval  = globalCi;
    // TX window must accommodate the full packet on-air time.
    // 200B payload + 7B GATT + 26B AOMDV + 8B BleMac = 241B.
    // At 1M PHY: (241+10)*8/1e6 = 2008 µs → use 2.5 ms window.
    // Slot step for CI=7.5ms, maxSlots=2: 7500/2=3750µs > 2500µs ✓
    g_txWindowMs      = 2.5;
    g_noLoss          = true;    // isolate CI scheduling physics; no PHY noise
    g_relayMove       = false;
    g_ttl             = 5;
    g_biriBiri        = biriBiri;
    g_cisBgCiMult     = 0.0;     // CIs are set manually below
    // ── g_maxPeers = 2: each relay in the 4-node chain has exactly 2 links.
    // With maxSlots = maxPeers+1 = 3, slotStep for CI=6 (7.5ms):
    //   slotStep = floor(7500/3/1250)*1250 = 2×1250 = 2500 µs > 1000 µs  ✓
    // CIS sub-event offset:
    //   lastGattEnd = (2-1)*2500 + 1000 = 3500 µs
    //   subOffset   = 3500 + (7500-3500)/2 = 5500 µs
    //   hop0 anchor = now + 5500 µs
    //   hop1 anchor = now + 5500 + 2×1000 = 7500 µs  (exactly 1 ISO_Interval)
    //   hop2 anchor = now + 9500 µs (2nd ISO_Interval + 2000 µs) → pipelined
    // This keeps all hop anchors within or just after one ISO_Interval.
    g_maxPeers        = 2;
    // Data start: allow route discovery to complete at the tested CI.
    // RREQ jitter up to 240ms per hop, 3 hops × 2 (round trip) × CI + jitter.
    // Formula: max(3s, CI_ms × 25) keeps margins safe for all values tested.
    //   CI=7.5ms  → 3.0s
    //   CI=50ms   → 3.0s (1.25s < 3s floor)
    //   CI=200ms  → 5.0s  (200ms × 25 = 5000ms)
    g_dataStartTime   = std::max(3.0, globalCi * 1.25e-3 * 25.0);
    // Source rate: NEVER exceed the single-hop BLE link capacity.
    // Each link carries 1 pkt per CE = 1 pkt per CI.  We inject at ≤40%
    // of capacity so there is zero BLE LM queue buildup even at the slowest
    // tested CI.  Formula: source interval = max(50 ms, CI_ms × 2.5)
    //   CI=7.5ms  → 50ms  (20 pkt/s << 133 pkt/s capacity)
    //   CI=50ms   → 125ms ( 8 pkt/s <<  20 pkt/s capacity)
    //   CI=200ms  → 500ms ( 2 pkt/s <<   5 pkt/s capacity)
    // This lets us measure pure CI-scheduling latency, not BLE queue delay.
    g_sourceInterval  = MilliSeconds(std::max(50.0, globalCi * 1.25 * 2.5));

    SuiteSetRouting(2); // AOMDV

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Create nodes & positions ──────────────────────────────────────────
    g_nodes.Create(g_nNodes);
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);

    SuiteSetPosition(0,  0.0, 0.0);
    SuiteSetPosition(1, 10.0, 0.0);
    SuiteSetPosition(2, 20.0, 0.0);
    SuiteSetPosition(3, 30.0, 0.0);

    // ── Install BLE ───────────────────────────────────────────────────────
    SuiteInstallBle(false);

    // ── Create links (all at the same globalCi) ───────────────────────────
    // Each interior node has exactly 2 connections → maxSlots = 2.
    // slotStep = floor(CI_us / 2 / 1250) * 1250
    //   CI=6:   slotStep = floor(7500/2/1250)*1250 = 3*1250 = 3750 us > 2500 us ✓
    //   CI=40:  slotStep = floor(50000/2/1250)*1250 = 20*1250 = 25000 us ✓
    //   CI=160: slotStep = floor(200000/2/1250)*1250 = 80*1250 = 100000 us ✓
    const uint32_t MS = 2; // 2 slots: slot step > 2.5 ms TX window for all CIs

    double ciMs = globalCi * 1.25;
    std::cout << "[suite2] globalCi=" << ciMs << "ms"
              << "  biriBiri=" << biriBiri
              << "  dataStartTime=" << g_dataStartTime << "s\n";

    Simulator::Schedule(MilliSeconds(200), [MS]() {
        CreateBleLink(0, 1, g_nbConnInterval, 0, MS);
        CreateBleLink(1, 2, g_nbConnInterval, 1, MS);
        CreateBleLink(2, 3, g_nbConnInterval, 0, MS);
    });

    // ── Schedule simulation events ────────────────────────────────────────
    SuiteScheduleSimulation();

    // ── Expected latency: Latency ≈ CI × 1.3 (one CE wait + overhead) ──────
    uint32_t hops = g_nNodes - 1;
    double expectedOwd = ciMs * 1.3;
    std::cout << "[suite2] Formula: CI=" << ciMs << "ms"
              << "  hops=" << hops
              << "  expected_OWD≈" << expectedOwd << "ms (CI×1.3)\n";

    // ── Run ───────────────────────────────────────────────────────────────
    SuiteRun();

    // ── Results ───────────────────────────────────────────────────────────
    std::string label = "Suite2_CI_" + std::to_string((int)(ciMs * 10) / 10)
                      + "ms" + (biriBiri ? "_Biribiri" : "");

    // Print per-node stats for the relay chain
    std::cout << "\n[suite2] Per-hop relay stats:\n";
    for (uint32_t i = 0; i < g_nNodes; ++i) {
        std::cout << "  N" << i
                  << " rx="   << g_nodeRecvCount[i]
                  << " fwd="  << g_nodeFwdCount[i]
                  << " skip=" << g_nodeTxWinSkip[i]
                  << "\n";
    }

    SuiteConclusion(label);
    return 0;
}
