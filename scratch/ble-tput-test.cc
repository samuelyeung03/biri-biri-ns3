// ble-tput-test.cc — Maximum throughput: 1M vs 2M PHY
//
// Tests single-hop throughput with 517-byte packets (full BLE ATT MTU).
// The BLE LL ARQ (SN/NESN) models WNR/notification semantics:
// master waits only for the LL ACK, not an ATT-level response.
//
// Key insight — 2M PHY halves airtime, enabling 2 packets per CE:
//   1M PHY: TX=4544µs → round trip=5096µs → 1 pkt/CE → 551 kbps
//   2M PHY: TX=2276µs → round trip=2752µs → 2 pkts/CE → 1103 kbps
//
// Usage:
//   ./ns3 run ble-tput-test              # full comparison
//   ./ns3 run "ble-tput-test --ci=6"     # CI=7.5ms only

#include "ble-common.h"

static void RunTput(uint32_t ciUnits, uint32_t phyMode,
                    uint32_t pktsPerCe, bool noLoss = true)
{
    // ── Reset all globals ─────────────────────────────────────────────────
    g_nNodes         = 2;
    g_srcNode        = 0;
    g_dstNode        = 1;
    g_simTime        = 10.0;
    g_packetSize     = 517;   // full BLE ATT MTU
    g_gattOverhead   = 0;     // MTU already includes all upper-layer overhead
    g_nbConnInterval = ciUnits;
    g_noLoss         = noLoss;
    g_relayMove      = false;
    g_ttl            = 2;
    g_dataStartTime  = 1.0;
    g_linkTimeout    = Seconds(3600);
    g_biriBiri       = false;
    g_clmMax         = 0;
    g_llFragPayload  = 0;
    g_sourceSeq      = 0;
    g_dstDeliveredCount = 0;
    g_dstLatencySumUs   = 0;
    g_dstHopSum         = 0;
    g_firstDeliveryTimeUs = 0;
    g_sduSentCount      = 0;
    g_linkCreateCount   = 0;
    g_lastLinkCreateTimeUs = 0;
    g_firstDeliveryTimeUs  = 0;
    g_txCount = 0;
    for (auto& s : g_seenCache) s.clear();
    g_linkSlotMap.clear();
    

    // TX window sizing (maxSlots=1 → slot_step = CI):
    //   2M 1pkt: round_trip=2752µs → window=2.8ms
    //   2M 2pkt: round_trip=5504µs → window=5.6ms
    //   1M 1pkt: round_trip=5096µs → window=5.2ms
    if (phyMode == 2 && pktsPerCe == 2)
        g_txWindowMs = 5.6;
    else if (phyMode == 2)
        g_txWindowMs = 2.8;
    else
        g_txWindowMs = 5.2;

    // Source interval: inject pktsPerCe packets per CI
    double ci_ms = ciUnits * 1.25;
    g_sourceInterval = MicroSeconds(
        static_cast<uint64_t>(ci_ms / pktsPerCe * 1000.0));

    // Apply PHY mode
    BlePhy::PhyMode mode = (phyMode == 2) ? BlePhy::PHY_2M : BlePhy::PHY_1M;
    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(mode));

    SuiteSetRouting(2);
    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Topology ──────────────────────────────────────────────────────────
    g_nodes = NodeContainer();
    g_bleDevices = NetDeviceContainer();
    g_rxSockets.clear();
    g_nodes.Create(2);
    SuiteAllocVectors();

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(g_nodes);
    g_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    g_nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(5, 0, 0));

    SuiteInstallBle(false);

    // maxSlots=1: full CI is available as TX window
    Simulator::Schedule(MilliSeconds(200), [ciUnits]() {
        CreateBleLink(0, 1, ciUnits, 0, 1);
    });

    Simulator::Schedule(Seconds(0.5), []() { AodvSendRreq(0, 1); });
    Simulator::Schedule(Seconds(g_dataStartTime), &SourceTick);

    Simulator::Stop(Seconds(g_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    // ── Results ───────────────────────────────────────────────────────────
    double dataDurS = g_simTime - g_dataStartTime;
    double tput_kbps = static_cast<double>(g_dstDeliveredCount)
                     * g_packetSize * 8.0 / 1000.0 / dataDurS;
    double owd_ms = (g_dstDeliveredCount > 0)
                  ? static_cast<double>(g_dstLatencySumUs)
                    / g_dstDeliveredCount / 1000.0
                  : 0.0;
    double pdr = (g_sourceSeq > 0)
               ? 100.0 * g_dstDeliveredCount / g_sourceSeq
               : 0.0;
    double theory_kbps = pktsPerCe * g_packetSize * 8.0
                       / (ciUnits * 1.25e-3) / 1000.0;

    const char* phyName = (phyMode == 2) ? "2M" : "1M";
    std::cout << std::fixed << std::setprecision(1)
              << "PHY=" << phyName
              << "  CI=" << (ciUnits * 1.25) << "ms"
              << "  pkts/CE=" << pktsPerCe
              << "  window=" << g_txWindowMs << "ms"
              << "  theory=" << theory_kbps << "kbps"
              << "  actual=" << tput_kbps << "kbps"
              << "  PDR=" << pdr << "%"
              << "  OWD=" << owd_ms << "ms"
              << "\n";
}

int main(int argc, char* argv[])
{
    uint32_t ciArg  = 0;
    uint32_t phyArg = 0;
    uint32_t pktsArg = 0;
    bool     noLoss = true;

    CommandLine cmd(__FILE__);
    cmd.AddValue("ci",    "CI in 1.25ms units (0=sweep)", ciArg);
    cmd.AddValue("phy",   "PHY mode 1=1M 2=2M (0=both)", phyArg);
    cmd.AddValue("pkts",  "Packets per CE (0=both)", pktsArg);
    cmd.AddValue("noise", "Enable PHY noise", noLoss);
    cmd.Parse(argc, argv);
    noLoss = !noLoss;

    std::cout << "\n=== BLE Maximum Throughput: 1M vs 2M PHY ===\n";
    std::cout << "Packet: 517 B (full BLE ATT MTU)\n";
    std::cout << "Model: LL ARQ = WNR/notification (no ATT-level ACK)\n\n";

    std::vector<uint32_t> ciValues = ciArg > 0
        ? std::vector<uint32_t>{ciArg}
        : std::vector<uint32_t>{6, 8, 12, 16, 24, 40};

    for (uint32_t ci : ciValues) {
        RunTput(ci, 1, 1, !noLoss);   // 1M, 1 pkt/CE
        RunTput(ci, 2, 1, !noLoss);   // 2M, 1 pkt/CE
        RunTput(ci, 2, 2, !noLoss);   // 2M, 2 pkts/CE
        std::cout << "\n";
    }

    std::cout << "Real-world reference: 500 kbps (bit-chat, 2M PHY, CI≈7.5ms)\n";
    return 0;
}
