// ble-tput-test.cc — Maximum throughput: 1M vs 2M PHY
//
// Uses HCI ACL data path to model real BLE GATT notifications / WNR writes.
// Data flow: App -> BleHciHost::SendAclData -> BleHciController -> BleNetDevice -> LL -> PHY
//
// Packet model (from BLE Primer S10-11):
//   460 B GATT write (bit-chat MAX_FRAGMENT_SIZE)
//   + 3 B ATT overhead (opcode 1 B + handle 2 B)  <- WNR / notification
//   + 8 B BleMacHeader (added by BleNetDevice::SendFrom)
//   = 471 B at the LL layer
//
// L2CAP fragmentation note (DLE max = 251 B):
//   Real hardware: 460 B GATT write -> 2 LL PDUs (251 B + 213 B)
//   Simulation: single 471 B LL PDU (conservative -- slightly shorter TX time)
//   Impact on throughput: negligible (CE rate is the bottleneck, not TX duration)
//
// TX window sizing (maxSlots=1 -> slot_step = CI = 7500us):
//   2M 1pkt: round_trip = 2404us -> window = 2.5ms
//   2M 2pkt: round_trip = 4808us -> window = 4.9ms
//   1M 1pkt: round_trip = 4400us -> window = 4.5ms
//
// Usage:
//   ./ns3 run ble-tput-test              # full 1M vs 2M comparison
//   ./ns3 run "ble-tput-test --ci=6"     # CI=7.5ms only
//
// All routing/mesh logic lives in biri-biri/src/. This file only contains:
//   - BLE settings and parameters
//   - ns-3 simulation setup (node placement, HCI connection, scheduling)
//   - Test harness (collecting results, printing output)

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/mobility-module.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"
#include "ns3/ble-hci-helper.h"
#include "ns3/ble-hci-host.h"
#include "ns3/ble-hci-controller.h"
#include "ns3/ble-hci-types.h"
#include "ns3/ble-advertising-manager.h"

#include "../src/model/BleConfig.h"

#include <iomanip>
#include <iostream>
#include <vector>

using namespace ns3;

// ── Per-run state ────────────────────────────────────────────────────────
struct TputRunState
{
    uint64_t rxCount     = 0;
    uint64_t txCount     = 0;
    uint16_t handle      = HCI_HANDLE_INVALID;
    Ptr<BleHciHost> senderHost;
    double   simTime     = 10.0;
    double   dataStart   = 1.0;
    uint32_t pktSize     = 460;
    uint32_t attOverhead = 3;
    Time     interval;
};

static TputRunState g_run;

static void TputTick()
{
    if (Simulator::Now().GetSeconds() >= g_run.simTime) return;
    if (g_run.handle == HCI_HANDLE_INVALID) {
        Simulator::Schedule(MilliSeconds(1), &TputTick);
        return;
    }
    if (!g_run.senderHost) {
        std::cerr << "[TputTick] ERROR: senderHost is null!\n";
        return;
    }
    Ptr<Packet> pkt = Create<Packet>(g_run.pktSize + g_run.attOverhead);
    g_run.senderHost->SendAclData(g_run.handle, pkt);
    g_run.txCount++;
    Simulator::Schedule(g_run.interval, &TputTick);
}

// ── Single run ────────────────────────────────────────────────────────────
static void RunTput(uint32_t ciUnits, uint32_t phyMode,
                    uint32_t pktsPerCe, bool noLoss)
{
    g_run = TputRunState{};

    double txWindowMs;
    if (phyMode == 2 && pktsPerCe == 2)
        txWindowMs = 4.9;
    else if (phyMode == 2)
        txWindowMs = 2.5;
    else
        txWindowMs = 4.5;

    double ci_ms = ciUnits * 1.25;
    g_run.interval = MicroSeconds(
        static_cast<uint64_t>(ci_ms / pktsPerCe * 1000.0));

    BlePhy::PhyMode mode = (phyMode == 2) ? BlePhy::PHY_2M : BlePhy::PHY_1M;
    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(mode));

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    // ── Topology: 2 nodes, single hop ────────────────────────────────────
    NodeContainer nodes;
    nodes.Create(2);

    MobilityHelper mh;
    mh.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mh.Install(nodes);
    nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(0, 0, 0));
    nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(5, 0, 0));

    if (noLoss)
        Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    NetDeviceContainer devs = bleHelper.Install(nodes);

    std::vector<Ptr<BleHciHost>> hosts = BleHciHelper::Install(devs);

    // ── HCI connection: N1 advertises, N0 scans and connects ─────────────
    HciLeSetAdvParamsParams advParams{};
    advParams.advType       = HCI_ADV_TYPE_IND;
    advParams.advChannelMap = 0x07;
    hosts[1]->LeSetAdvertisingParameters(advParams);
    hosts[1]->LeSetAdvertisingEnable(true);

    // Connection complete callbacks must be registered BEFORE scan enable,
    // because the connection is established synchronously during scan.
    hosts[0]->SetConnectionCompleteCallback(
        [&hosts, txWindowMs](const HciLeConnectionCompleteParams& e) {
            if (e.status != HCI_SUCCESS) return;
            g_run.handle = e.connectionHandle;
            g_run.senderHost = hosts[0];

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

    hosts[0]->SetAdvertisingReportCallback(
        [&hosts, ciUnits](const HciLeAdvertisingReportParams& r) {
            HciLeCreateConnParams cp{};
            cp.peerAddress[0]  = r.address[0];
            cp.peerAddress[1]  = r.address[1];
            cp.connIntervalMin = ciUnits;
            cp.connIntervalMax = ciUnits;
            cp.supervisionTimeout = 3200;
            hosts[0]->LeCreateConnection(cp);
        });
    hosts[0]->LeSetScanEnable(true);

    // N1 counts received ACL data packets
    hosts[1]->SetAclDataCallback(
        [](uint16_t, Ptr<Packet>) { g_run.rxCount++; });

    Simulator::Schedule(Seconds(g_run.dataStart), &TputTick);

    // ── Run ───────────────────────────────────────────────────────────────
    Simulator::Stop(Seconds(g_run.simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();
    BleAdvertisingManager::GetInstance().Reset();

    // ── Results ───────────────────────────────────────────────────────────
    double dataDurS    = g_run.simTime - g_run.dataStart;
    double tput_kbps   = static_cast<double>(g_run.rxCount)
                       * g_run.pktSize * 8.0 / 1000.0 / dataDurS;
    double pdr         = (g_run.txCount > 0)
                       ? 100.0 * g_run.rxCount / g_run.txCount : 0.0;
    double theory_kbps = pktsPerCe * g_run.pktSize * 8.0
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
              << "  tx=" << g_run.txCount
              << "  rx=" << g_run.rxCount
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
    std::cout << "Packet: " << g_run.pktSize << " B payload"
              << " + " << g_run.attOverhead << " B ATT overhead"
              << " = " << (g_run.pktSize + g_run.attOverhead) << " B GATT write\n";
    std::cout << "L2CAP: " << (g_run.pktSize + g_run.attOverhead)
              << " B -> 2 LL PDUs (251 B + "
              << (g_run.pktSize + g_run.attOverhead - 247) << " B) at DLE\n";
    std::cout << "       Modelled as single "
              << (g_run.pktSize + g_run.attOverhead + 8)
              << " B LL PDU (conservative)\n\n";

    std::vector<uint32_t> ciValues = ciArg > 0
        ? std::vector<uint32_t>{ciArg}
        : std::vector<uint32_t>{6, 8, 12, 16, 24, 40};

    std::vector<uint32_t> phyValues  = phyArg  > 0
        ? std::vector<uint32_t>{phyArg}  : std::vector<uint32_t>{1, 2};
    std::vector<uint32_t> pktsValues = pktsArg > 0
        ? std::vector<uint32_t>{pktsArg} : std::vector<uint32_t>{1, 2};

    for (uint32_t ci : ciValues) {
        for (uint32_t phy : phyValues) {
            for (uint32_t pkts : pktsValues) {
                if (phy == 1 && pkts == 2) continue;
                RunTput(ci, phy, pkts, !noise);
            }
        }
        std::cout << "\n";
    }

    std::cout << "Real-world reference: ~500 kbps (bit-chat, 2M PHY, CI~7.5ms)\n";
    std::cout << "Note: 2M PHY halves TX time -> fits 2 GATT writes"
              << " per CE -> 2x throughput\n";
    return 0;
}
