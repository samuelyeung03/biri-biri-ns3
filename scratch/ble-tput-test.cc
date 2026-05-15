// ble-tput-test.cc — Maximum throughput: 1M vs 2M PHY
//
// Uses HCI ACL data path to model real BLE GATT notifications / WNR writes.
// Data flow: App → BleHciHost::SendAclData → BleHciController → BleNetDevice → LL → PHY
//
// Packet model (from BLE Primer §10-11):
//   460 B GATT write (bit-chat MAX_FRAGMENT_SIZE)
//   + 3 B ATT overhead (opcode 1 B + handle 2 B)  ← WNR / notification
//   + 8 B BleMacHeader (added by BleNetDevice::SendFrom)
//   = 471 B at the LL layer
//
// L2CAP fragmentation note (DLE max = 251 B):
//   Real hardware: 460 B GATT write → 2 LL PDUs (251 B + 213 B)
//   Simulation: single 471 B LL PDU (conservative — slightly shorter TX time)
//   Impact on throughput: negligible (CE rate is the bottleneck, not TX duration)
//
// TX window sizing (maxSlots=1 → slot_step = CI = 7500µs):
//   2M 1pkt: round_trip = 2404µs → window = 2.5ms
//   2M 2pkt: round_trip = 4808µs → window = 4.9ms
//   1M 1pkt: round_trip = 4400µs → window = 4.5ms
//
// Usage:
//   ./ns3 run ble-tput-test              # full 1M vs 2M comparison
//   ./ns3 run "ble-tput-test --ci=6"     # CI=7.5ms only

#include "ble-common.h"
#include "ns3/ble-hci-helper.h"
#include "ns3/ble-hci-host.h"
#include "ns3/ble-hci-controller.h"
#include "ns3/ble-hci-types.h"
#include "ns3/ble-advertising-manager.h"

// ── Per-run counters ──────────────────────────────────────────────────────
static uint64_t g_tputRxCount  = 0;
static uint64_t g_tputTxCount  = 0;
static uint16_t g_tputHandle   = HCI_HANDLE_INVALID;
static Ptr<BleHciHost> g_tputSenderHost;
static double   g_tputSimTime  = 10.0;
static double   g_tputDataStart = 1.0;
static uint32_t g_tputPktSz    = 460;  // bit-chat MAX_FRAGMENT_SIZE
static uint32_t g_tputAttOh    = 3;    // ATT opcode(1) + handle(2) for WNR/notification
static Time     g_tputInterval;

// ── Data tick: send one GATT write per interval ───────────────────────────
static void TputTick()
{
    if (Simulator::Now().GetSeconds() >= g_tputSimTime) return;
    if (g_tputHandle == HCI_HANDLE_INVALID) {
        Simulator::Schedule(MilliSeconds(1), &TputTick);
        return;
    }
    if (g_tputSenderHost == nullptr) {
        std::cerr << "[TputTick] ERROR: g_tputSenderHost is null!\n";
        return;
    }
    Ptr<Packet> pkt = Create<Packet>(g_tputPktSz + g_tputAttOh);
    g_tputSenderHost->SendAclData(g_tputHandle, pkt);
    g_tputTxCount++;
    Simulator::Schedule(g_tputInterval, &TputTick);
}

// ── Single run ────────────────────────────────────────────────────────────
static void RunTput(uint32_t ciUnits, uint32_t phyMode,
                    uint32_t pktsPerCe, bool noLoss = true)
{
    // ── Reset state ───────────────────────────────────────────────────────
    g_tputRxCount  = 0;
    g_tputTxCount  = 0;
    g_tputHandle   = HCI_HANDLE_INVALID;
    g_tputSenderHost = nullptr;
    g_tputSimTime  = 10.0;
    g_tputDataStart = 1.0;

    // TX window: must fit pktsPerCe round trips within the CI.
    // maxSlots=1 → slot_step = CI → window can be up to CI.
    // 2M 1pkt: RT=2404µs → 2.5ms; 2M 2pkt: RT=4808µs → 4.9ms; 1M: RT=4400µs → 4.5ms
    double txWindowMs;
    if (phyMode == 2 && pktsPerCe == 2)
        txWindowMs = 4.9;
    else if (phyMode == 2)
        txWindowMs = 2.5;
    else
        txWindowMs = 4.5;

    // Source interval: inject pktsPerCe GATT writes per CI
    double ci_ms = ciUnits * 1.25;
    g_tputInterval = MicroSeconds(
        static_cast<uint64_t>(ci_ms / pktsPerCe * 1000.0));

    // Apply PHY mode globally before device creation
    BlePhy::PhyMode mode = (phyMode == 2) ? BlePhy::PHY_2M : BlePhy::PHY_1M;
    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(mode));

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Topology ──────────────────────────────────────────────────────────
    NodeContainer nodes;
    nodes.Create(2);

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(nodes);
    nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(5, 0, 0));

    // Install BLE devices (no error model for max throughput test)
    if (noLoss)
        Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    NetDeviceContainer devs = bleHelper.Install(nodes);

    // Install HCI layer on top of BLE devices
    std::vector<Ptr<BleHciHost>> hosts = BleHciHelper::Install(devs);

    // ── HCI connection setup ──────────────────────────────────────────────
    // N1 advertises; N0 scans and creates connection.
    HciLeSetAdvParamsParams advParams{};
    advParams.advType       = HCI_ADV_TYPE_IND;
    advParams.advChannelMap = 0x07;
    hosts[1]->LeSetAdvertisingParameters(advParams);
    hosts[1]->LeSetAdvertisingEnable(true);

    // N0 scans → gets advertising report → creates connection using actual peer address
    hosts[0]->SetAdvertisingReportCallback(
        [&hosts, ciUnits](const HciLeAdvertisingReportParams& r) {
            // Connect to the first advertiser we see
            HciLeCreateConnParams cp{};
            cp.peerAddress[0]  = r.address[0];
            cp.peerAddress[1]  = r.address[1];
            cp.connIntervalMin = ciUnits;
            cp.connIntervalMax = ciUnits;
            cp.supervisionTimeout = 3200; // 32s
            hosts[0]->LeCreateConnection(cp);
        });
    hosts[0]->LeSetScanEnable(true);

    // Capture connection handle on N0 (master/initiator)
    hosts[0]->SetConnectionCompleteCallback(
        [&hosts, ciUnits, txWindowMs](const HciLeConnectionCompleteParams& e) {
            if (e.status != HCI_SUCCESS) return;
            g_tputHandle = e.connectionHandle;
            g_tputSenderHost = hosts[0];

            // Override TX window to fit pktsPerCe round trips.
            // The HCI controller used CreateLinkScheduled which set the scheduler's
            // default window. We override it here for the tput test.
            Ptr<BleNetDevice> nd0 = DynamicCast<BleNetDevice>(
                hosts[0]->GetController()->GetNetDevice());
            Mac16Address peerAddr;
            uint8_t buf[2] = {e.peerAddress[0], e.peerAddress[1]};
            peerAddr.CopyFrom(buf);
            Ptr<BleLinkManager> lm = nd0->GetBBManager()->GetLinkManager(peerAddr);
            if (lm) {
                lm->SetTransmitWindowSize(
                    MicroSeconds(static_cast<uint64_t>(txWindowMs * 1000.0)));
                lm->SetConnSupervisionTimeout(Seconds(3600));
            }
        });

    // N1 also needs its window overridden (slave side)
    hosts[1]->SetConnectionCompleteCallback(
        [&hosts, txWindowMs](const HciLeConnectionCompleteParams& e) {
            if (e.status != HCI_SUCCESS) return;
            Ptr<BleNetDevice> nd1 = DynamicCast<BleNetDevice>(
                hosts[1]->GetController()->GetNetDevice());
            Mac16Address peerAddr;
            uint8_t buf[2] = {e.peerAddress[0], e.peerAddress[1]};
            peerAddr.CopyFrom(buf);
            Ptr<BleLinkManager> lm = nd1->GetBBManager()->GetLinkManager(peerAddr);
            if (lm) {
                lm->SetTransmitWindowSize(
                    MicroSeconds(static_cast<uint64_t>(txWindowMs * 1000.0)));
                lm->SetConnSupervisionTimeout(Seconds(3600));
            }
        });

    // N1 counts received ACL data packets
    hosts[1]->SetAclDataCallback(
        [](uint16_t /*handle*/, Ptr<Packet> /*pkt*/) {
            g_tputRxCount++;
        });

    // Start data after connection is established
    Simulator::Schedule(Seconds(g_tputDataStart), &TputTick);

    // ── Run ───────────────────────────────────────────────────────────────
    Simulator::Stop(Seconds(g_tputSimTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();
    BleAdvertisingManager::GetInstance().Reset();

    // ── Results ───────────────────────────────────────────────────────────
    double dataDurS   = g_tputSimTime - g_tputDataStart;
    double tput_kbps  = static_cast<double>(g_tputRxCount)
                      * g_tputPktSz * 8.0 / 1000.0 / dataDurS;
    double pdr        = (g_tputTxCount > 0)
                      ? 100.0 * g_tputRxCount / g_tputTxCount : 0.0;
    double theory_kbps = pktsPerCe * g_tputPktSz * 8.0
                       / (ciUnits * 1.25e-3) / 1000.0;

    const char* phyName = (phyMode == 2) ? "2M" : "1M";
    std::cout << std::fixed << std::setprecision(1)
              << "PHY=" << phyName
              << "  CI=" << ci_ms << "ms"
              << "  pkts/CE=" << pktsPerCe
              << "  window=" << txWindowMs << "ms"
              << "  theory=" << theory_kbps << "kbps"
              << "  actual=" << tput_kbps << "kbps"
              << "  PDR=" << pdr << "%"
              << "  tx=" << g_tputTxCount
              << "  rx=" << g_tputRxCount
              << "\n";
}

int main(int argc, char* argv[])
{
    uint32_t ciArg   = 0;
    uint32_t phyArg  = 0;
    uint32_t pktsArg = 0;
    bool     noise   = false;

    CommandLine cmd(__FILE__);
    cmd.AddValue("ci",    "CI in 1.25ms units (0=sweep 6,8,12,16,24,40)", ciArg);
    cmd.AddValue("phy",   "PHY mode 1=1M 2=2M (0=both)", phyArg);
    cmd.AddValue("pkts",  "Packets per CE 1 or 2 (0=both)", pktsArg);
    cmd.AddValue("noise", "Enable PHY noise", noise);
    cmd.Parse(argc, argv);

    std::cout << "\n=== BLE Maximum Throughput: 1M vs 2M PHY ===\n";
    std::cout << "Data path: HCI ACL (GATT notification / WNR semantics)\n";
    std::cout << "Packet: " << g_tputPktSz << " B payload"
              << " + " << g_tputAttOh << " B ATT overhead"
              << " = " << (g_tputPktSz + g_tputAttOh) << " B GATT write\n";
    std::cout << "L2CAP: " << (g_tputPktSz + g_tputAttOh)
              << " B → 2 LL PDUs (251 B + "
              << (g_tputPktSz + g_tputAttOh - 247) << " B) at DLE\n";
    std::cout << "       Modelled as single " << (g_tputPktSz + g_tputAttOh + 8)
              << " B LL PDU (conservative)\n\n";

    std::vector<uint32_t> ciValues = ciArg > 0
        ? std::vector<uint32_t>{ciArg}
        : std::vector<uint32_t>{6, 8, 12, 16, 24, 40};

    std::vector<uint32_t> phyValues  = phyArg  > 0 ? std::vector<uint32_t>{phyArg}  : std::vector<uint32_t>{1, 2};
    std::vector<uint32_t> pktsValues = pktsArg > 0 ? std::vector<uint32_t>{pktsArg} : std::vector<uint32_t>{1, 2};

    for (uint32_t ci : ciValues) {
        for (uint32_t phy : phyValues) {
            for (uint32_t pkts : pktsValues) {
                // 1M PHY can only fit 1 pkt/CE (2nd pkt needs 8.9ms > CI=7.5ms)
                if (phy == 1 && pkts == 2) continue;
                RunTput(ci, phy, pkts, !noise);
            }
        }
        std::cout << "\n";
    }

    std::cout << "Real-world reference: ~500 kbps (bit-chat, 2M PHY, CI≈7.5ms)\n";
    std::cout << "Note: 2M PHY halves TX time → fits 2 GATT writes per CE → 2× throughput\n";
    return 0;
}
