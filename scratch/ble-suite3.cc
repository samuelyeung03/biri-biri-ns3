// ble-suite3.cc ─ Suite 3: Multi-Flow Bitrate Maintenance (CLM + Spatial Mux)
//
// Goal: Prove that the Capacity-Aware AOMDV CLM prevents a single relay node
// from becoming a bottleneck, enabling two simultaneous flows to each hit
// their required 96+ kbps bitrate on disjoint paths.
//
// Topology ─ 3×3 Grid (9 nodes, 10 m spacing):
//
//   N0(0,0) ─ N1(10,0) ─ N2(20,0)
//    │           │           │
//   N3(0,10)─ N4(10,10)─ N5(20,10)   ← N4 = center, CLM bottleneck
//    │           │           │
//   N6(0,20)─ N7(10,20)─ N8(20,20)
//
//   12 horizontal + vertical links (10m each, linkRange = 11m).
//
//   Flow 1: N0 → N8   (top-left   → bottom-right, naturally routes via N4)
//   Flow 2: N6 → N2   (bottom-left→ top-right,    also naturally via N4)
//
// Run A (--biribiri=0, --clmMax=0):
//   Standard AOMDV — both flows compete at N4.
//   Expected: both drop to ~50% of target bitrate when Flow 2 starts.
//
// Run B (--biribiri=1, --clmMax=1):
//   CA-AOMDV — once N4 is relaying Flow 1, it drops RREQs for Flow 2.
//   Flow 2 routes around the perimeter.
//   Expected: both flows maintain independent ~100% bitrate.
//
// Usage:
//   ./ns3 run ble-suite3 -- --clmMax=0      (Run A: standard AOMDV)
//   ./ns3 run ble-suite3 -- --clmMax=1      (Run B: Biribiri CA-AOMDV)

#include "ble-common.h"

// ── Second flow ──────────────────────────────────────────────────────────────
// Flow 1 uses the global g_srcNode / g_dstNode / SourceTick() machinery.
// Flow 2 is driven by this separate tick function.
static uint32_t g_flow2Src = 6;
static uint32_t g_flow2Dst = 2;
static uint32_t g_flow2Seq = 0;

static void
Flow2Tick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime)
        return;

    Ptr<Packet> payload = Create<Packet>(g_packetSize);
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    AomdvSend(g_flow2Src, g_flow2Dst, g_flow2Seq++, payload, nowUs);

    Simulator::Schedule(g_sourceInterval, &Flow2Tick);
}

int
main(int argc, char* argv[])
{
    // ── Suite defaults ────────────────────────────────────────────────────
    uint32_t clmMaxArg   = 0;   // 0=disabled, 1=Biribiri CLM
    uint32_t simTimeSec  = 30;
    uint32_t pktSz       = 200;
    double   intervalMs  = 50.0; // 20 packets/s per flow

    // Flow 2 starts this many seconds after data start, giving Flow 1
    // time to establish a route and occupy N4's CLM slot.
    double flow2StartDelay = 5.0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("clmMax",       "CLM max active relay flows (0=disabled, 1=Biribiri)",
                 clmMaxArg);
    cmd.AddValue("simTime",      "Simulation time in seconds",  simTimeSec);
    cmd.AddValue("packetSize",   "Data payload (bytes)",        pktSz);
    cmd.AddValue("intervalMs",   "Source packet interval (ms)", intervalMs);
    cmd.AddValue("flow2Delay",   "Seconds after dataStartTime to launch Flow 2",
                 flow2StartDelay);
    cmd.Parse(argc, argv);

    // ── Global configuration ──────────────────────────────────────────────
    g_nNodes          = 9;
    g_srcNode         = 0;   // Flow 1 source
    g_dstNode         = 8;   // Flow 1 destination
    g_simTime         = static_cast<double>(simTimeSec);
    g_packetSize      = pktSz;
    g_sourceInterval  = MilliSeconds(intervalMs);
    g_nbConnInterval  = 40;   // 50 ms — Standard BLE mesh CI
    // 200B payload + 7B GATT + 26B AOMDV + 8B BleMac = 241B.
    // At 1M PHY: (241+10)*8/1e6 = 2008 µs → use 2.5 ms window.
    // With CI=50ms and maxSlots=4: slotStep=12500µs >> 2500µs ✓
    g_txWindowMs      = 2.5;
    g_noLoss          = true;
    g_relayMove       = false;
    g_ttl             = 8;
    g_dataStartTime   = 3.0;
    g_clmMax          = clmMaxArg;
    g_biriBiri        = (clmMaxArg > 0); // CIS path on Flow 1 when CLM active
    g_cisBgCiMult     = 0.0;

    SuiteSetRouting(2); // AOMDV required for CLM

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Create nodes & positions ──────────────────────────────────────────
    g_nodes.Create(g_nNodes);
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);

    // 3×3 grid, 10 m spacing
    //  N0  N1  N2           row 0 (y=0)
    //  N3  N4  N5           row 1 (y=10)
    //  N6  N7  N8           row 2 (y=20)
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t col = 0; col < 3; ++col)
            SuiteSetPosition(row * 3 + col,
                             static_cast<double>(col) * 10.0,
                             static_cast<double>(row) * 10.0);

    // ── Install BLE ───────────────────────────────────────────────────────
    SuiteInstallBle(false);

    // ── Create all 12 grid links (horizontal + vertical, 10 m each) ───────
    // With CI=40 (50ms) and maxSlots=4 (each interior node has at most 4 links):
    //   slotStep = floor(50000/4/1250)*1250 = 10*1250 = 12500 us >> 1000 us ✓
    const uint32_t MS = 4;

    // Helper lambda: returns slot offset unique per (i,j) pair
    // Interior nodes can have up to 4 links; assign slots 0-3.
    // We use a static counter per node, stored in g_nodeUsedSlots size.
    auto nextSlot = [](uint32_t node) -> uint32_t {
        return static_cast<uint32_t>(g_nodeUsedSlots[node].size());
    };

    Simulator::Schedule(MilliSeconds(200), [MS, nextSlot]() mutable {
        // Horizontal links
        CreateBleLink(0, 1, g_nbConnInterval, nextSlot(0), MS); // s0:0→slot for each
        CreateBleLink(1, 2, g_nbConnInterval, nextSlot(1), MS);
        CreateBleLink(3, 4, g_nbConnInterval, nextSlot(3), MS);
        CreateBleLink(4, 5, g_nbConnInterval, nextSlot(4), MS);
        CreateBleLink(6, 7, g_nbConnInterval, nextSlot(6), MS);
        CreateBleLink(7, 8, g_nbConnInterval, nextSlot(7), MS);
        // Vertical links
        CreateBleLink(0, 3, g_nbConnInterval, nextSlot(0), MS);
        CreateBleLink(3, 6, g_nbConnInterval, nextSlot(3), MS);
        CreateBleLink(1, 4, g_nbConnInterval, nextSlot(1), MS);
        CreateBleLink(4, 7, g_nbConnInterval, nextSlot(4), MS);
        CreateBleLink(2, 5, g_nbConnInterval, nextSlot(2), MS);
        CreateBleLink(5, 8, g_nbConnInterval, nextSlot(5), MS);
    });

    // ── Proactive route discovery for BOTH flows ──────────────────────────
    Simulator::Schedule(Seconds(0.7), []() {
        AodvSendRreq(g_srcNode,   g_dstNode);    // Flow 1: N0 → N8
        AodvSendRreq(g_flow2Src,  g_flow2Dst);   // Flow 2: N6 → N2
    });

    // Flow 1 starts at g_dataStartTime
    Simulator::Schedule(Seconds(g_dataStartTime), &SourceTick);

    // Flow 2 starts after flow2StartDelay so Flow 1 has time to populate N4's CLM
    double flow2Start = g_dataStartTime + flow2StartDelay;
    std::cout << "[suite3] Flow2 starts at t=" << flow2Start << "s\n";
    Simulator::Schedule(Seconds(flow2Start), &Flow2Tick);

    // Periodic stats
    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
    Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
    Simulator::Schedule(Seconds(1.0), &PrintBleStats);

    // ── Run ───────────────────────────────────────────────────────────────
    std::cout << "[suite3] clmMax=" << g_clmMax
              << "  biriBiri=" << g_biriBiri
              << "  CI=" << (g_nbConnInterval * 1.25) << "ms\n";

    SuiteRun();

    // ── Per-flow results ──────────────────────────────────────────────────
    // Flow 1 deliveries to N8: g_nodeRecvCount[8] (unique DATA packets received)
    // Flow 2 deliveries to N2: g_nodeRecvCount[2]
    // N4 forwarding load: g_nodeFwdCount[4]
    double dataDurS = std::max(0.01, g_simTime - g_dataStartTime);

    uint32_t rx1 = g_nodeRecvCount[g_dstNode];  // N8
    uint32_t rx2 = g_nodeRecvCount[g_flow2Dst]; // N2
    uint32_t tx1 = g_sourceSeq;
    uint32_t tx2 = g_flow2Seq;
    double   br1 = rx1 * g_packetSize * 8.0 / 1000.0 / dataDurS;
    double   br2 = rx2 * g_packetSize * 8.0 / 1000.0 / dataDurS;

    std::cout << "\n[suite3] Per-Flow Summary:\n";
    std::cout << "  Flow1 (N" << g_srcNode << "->N" << g_dstNode << ")"
              << "  tx=" << tx1 << "  rx=" << rx1
              << "  plr=" << std::fixed << std::setprecision(1)
              << (tx1 > 0 ? 100.0 * (tx1 - rx1) / tx1 : 0.0) << "%"
              << "  bitrate=" << std::setprecision(1) << br1 << " kbps\n";
    std::cout << "  Flow2 (N" << g_flow2Src << "->N" << g_flow2Dst << ")"
              << "  tx=" << tx2 << "  rx=" << rx2
              << "  plr=" << std::setprecision(1)
              << (tx2 > 0 ? 100.0 * (tx2 - rx2) / tx2 : 0.0) << "%"
              << "  bitrate=" << std::setprecision(1) << br2 << " kbps\n";
    std::cout << "  N4 (center) fwd=" << g_nodeFwdCount[4]
              << "  skip=" << g_nodeTxWinSkip[4] << "\n";
    std::cout << "  N4 activeFlows=" << g_nodeActiveFlows[4].size() << "\n";

    // Machine-parseable per-flow RESULT lines
    std::string runLabel = (g_clmMax > 0) ? "Suite3_RunB_CLM" : "Suite3_RunA_Standard";
    std::cout << "RESULT_FLOW1"
              << " label=" << runLabel
              << " src=" << g_srcNode  << " dst=" << g_dstNode
              << " tx=" << tx1 << " rx=" << rx1
              << " bitrate_kbps=" << std::setprecision(1) << br1 << "\n";
    std::cout << "RESULT_FLOW2"
              << " label=" << runLabel
              << " src=" << g_flow2Src << " dst=" << g_flow2Dst
              << " tx=" << tx2 << " rx=" << rx2
              << " bitrate_kbps=" << std::setprecision(1) << br2 << "\n";

    SuiteConclusion(runLabel);
    return 0;
}
