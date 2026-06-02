#pragma once
// SuiteHelpers.h — shared helper functions for BLE suite test files.
// These wrap the lower-level globals defined in my-ble-test.cc (via ble-common.h).

#include "ns3/mobility-helper.h"

static void SuiteSetRouting(uint32_t mode)
{
    g_routingModeArg = mode;
    switch (mode) {
        case 0: g_routingMode = RoutingMode::FLOOD; break;
        case 1: g_routingMode = RoutingMode::AODV;  break;
        case 2: g_routingMode = RoutingMode::AOMDV; break;
        case 3: g_routingMode = RoutingMode::DSR;   break;
        default: g_routingMode = RoutingMode::FLOOD; break;
    }
}

static void SuiteAllocVectors()
{
    // Phase 6f: legacy AODV/AOMDV state-vector resizes (g_aodvTable,
    // g_aodvOwnSeq, g_aodvRreqId, g_aodvRreqSeen, g_aodvPending,
    // g_aodvRrepSeen, g_aodvSearching, g_aodvRreqRetries,
    // g_aodvFlushScheduled, g_aomdvTable, g_aomdvRrepSeen,
    // g_aomdvPrimaryNextHop) removed. After 6e flipped useLegacyDispatch=
    // false those vectors have no live readers — the legacy free
    // functions in my-ble-test.cc (HandleAodvRreq/Rrep/Rerr/Data/
    // CiReduce, AodvSendRreq, etc.) are unreached. Same for g_seenCache
    // (FloodHeader dedup), g_fragBuf (L2CAP frag), and g_nodeActiveFlows
    // (legacy CLM tracking) — all consumed only by unreached legacy
    // free functions.
    //
    // Vectors that remain: per-node counters / link-create / relay-drain
    // state — still written by my-ble-test.cc's file-private MAC trace
    // handlers / per-node accounting (reachable via SetupBleTraces in
    // standalone path; written through BleNode.h's BLE_LEGACY_MIRROR_
    // GLOBALS-gated mirrors in suite.cc TU). SuiteConclusion sums
    // g_nodeRecvCount[i] (broken post-flip — see FloodTest.h note).
    g_nodeLinkCreateCount.assign(g_nNodes, 0);
    g_nodeLastPeerCount.assign(g_nNodes, 0);
    g_nodeRecvCount.assign(g_nNodes, 0);
    g_nodeDupDropCount.assign(g_nNodes, 0);
    g_nodeTtlDropCount.assign(g_nNodes, 0);
    g_nodeFwdCount.assign(g_nNodes, 0);
    g_nodeSendFailCount.assign(g_nNodes, 0);
    g_sduSentCount = 0;
    g_relayBuffer.resize(g_nNodes);
    g_relayDrainPending.assign(g_nNodes, false);
    g_nodeRelayDrop.assign(g_nNodes, 0);
    g_nodeBleMacTx.assign(g_nNodes, 0);
    g_nodeBleMacTxDrop.assign(g_nNodes, 0);
    g_nodeBleMacRx.assign(g_nNodes, 0);
    g_nodeBleMacRxErr.assign(g_nNodes, 0);
    g_nodeTxWinSkip.assign(g_nNodes, 0);
    g_nodeUsedSlots.assign(g_nNodes, std::set<uint32_t>{});
}

static void SuiteSetPosition(uint32_t nodeId, double x, double y)
{
    Ptr<MobilityModel> mob = g_nodes.Get(nodeId)->GetObject<MobilityModel>();
    mob->SetPosition(Vector(x, y, 0.0));
}

static void SuiteInstallBle(bool enableErrorModel)
{
    Config::SetDefault("ns3::BlePhy::EnableErrorModel",
                       BooleanValue(enableErrorModel));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    g_bleDevices = bleHelper.Install(g_nodes);
    for (uint32_t i = 0; i < g_nNodes; ++i) {
        Ptr<BleNetDevice> dev =
            DynamicCast<BleNetDevice>(g_bleDevices.Get(i));
        dev->SetMtu(600);
    }
    PacketSocketHelper packetSocket;
    packetSocket.Install(g_nodes);
    g_rxSockets.resize(g_nNodes);
    for (uint32_t i = 0; i < g_nNodes; ++i) {
        Ptr<Socket> sock = Socket::CreateSocket(
            g_nodes.Get(i), PacketSocketFactory::GetTypeId());
        PacketSocketAddress local;
        local.SetSingleDevice(g_bleDevices.Get(i)->GetIfIndex());
        local.SetPhysicalAddress(g_bleDevices.Get(i)->GetAddress());
        local.SetProtocol(g_port);
        sock->Bind(local);
        sock->SetRecvCallback(MakeCallback(&HandleReceive));
        g_rxSockets[i] = sock;
    }
    SetupBleTraces();
}

static void SuiteScheduleSimulation()
{
    Simulator::Schedule(Seconds(g_dataStartTime), &SourceTick);
}

static void SuiteRun()
{
    Simulator::Stop(Seconds(g_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();
}

static void SuiteConclusion(const std::string& label)
{
    uint32_t sent = g_sduSentCount > 0 ? g_sduSentCount : g_sourceSeq;
    uint32_t delivered = 0;
    for (uint32_t i = 0; i < g_nNodes; ++i)
        delivered += g_nodeRecvCount[i];
    double pdr = (sent > 0) ? (100.0 * delivered / sent) : 0.0;
    std::cout << "RESULT label=" << label
              << " sent=" << sent
              << " delivered=" << delivered
              << " PDR=" << pdr << "%\n";
}
