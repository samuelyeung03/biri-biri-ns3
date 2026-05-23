#pragma once
#include <functional>
#include "ns3/ble-hci-host.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"
#include "GattServerManager.h"
#include "GattClientManager.h"
#include "../model/BleConfig.h"
#include "../model/SimContext.h"

// Mirrors bitchat BluetoothConnectionManager.kt — orchestrates the peripheral
// (GattServerManager) and central (GattClientManager) roles.
// Owns no global state; all context passed at Start().
class ConnectionManager
{
public:
    void Start(ns3::Ptr<ns3::BleHciHost> host,
               uint32_t selfId,
               const BleConfig& ble,
               const ns3::NetDeviceContainer& bleDevices,
               const ns3::NodeContainer& nodes,
               uint32_t nNodes,
               double linkRange,
               std::function<void(uint32_t peerId)> onPeerConnected)
    {
        m_server.Start(host);
        m_client.SetLinkRange(linkRange);
        m_client.Start(host, selfId, ble, bleDevices, nodes, nNodes,
            [cb = std::move(onPeerConnected)](uint32_t peerId, bool /*isMaster*/) {
                if (cb) cb(peerId);
            });
    }

    void Stop()
    {
        m_server.Stop();
        m_client.Stop();
    }

    // Expose client's slot state so BleNode can query it.
    GattClientManager& GetClient() { return m_client; }
    const GattClientManager& GetClient() const { return m_client; }

private:
    GattServerManager m_server;
    GattClientManager m_client;
};

// Free function: create a deterministic BLE link between nodes i and j.
// Used by standalone test suites (ble-suite2, ble-suite4, ble-suite-rtc, etc.)
inline void CreateLink(uint32_t i, uint32_t j, uint32_t ciUnits,
                       const ns3::NetDeviceContainer& bleDevices,
                       const BleConfig& ble,
                       std::shared_ptr<SimContext> ctx,
                       uint32_t slot, uint32_t maxSlots)
{
    using namespace ns3;
    auto bbmI = DynamicCast<BleNetDevice>(bleDevices.Get(i))->GetBBManager();
    auto bbmJ = DynamicCast<BleNetDevice>(bleDevices.Get(j))->GetBBManager();

    bbmI->CreateLinkScheduled(bbmJ, BleLinkManager::Role::MASTER_ROLE,
                              true, slot, ciUnits);

    Mac16Address addrI = Mac16Address::ConvertFrom(bleDevices.Get(i)->GetAddress());
    Mac16Address addrJ = Mac16Address::ConvertFrom(bleDevices.Get(j)->GetAddress());
    Ptr<BleLinkManager> lmI = bbmI->GetLinkManager(addrJ);
    Ptr<BleLinkManager> lmJ = bbmJ->GetLinkManager(addrI);

    const uint32_t ci_us = ciUnits * 1250u;
    const uint32_t slotStep_us = (ci_us / maxSlots / 1250u) * 1250u;
    const uint32_t offset_us = slot * slotStep_us;
    Time txWin = MicroSeconds(static_cast<uint64_t>(ble.txWindowMs * 1000.0));

    if (lmI) { lmI->SetTransmitWindowSize(txWin); lmI->SetTransmitWindowOffset(MicroSeconds(offset_us)); }
    if (lmJ) { lmJ->SetTransmitWindowSize(txWin); lmJ->SetTransmitWindowOffset(MicroSeconds(offset_us)); }

    if (ctx) {
        ctx->nodeUsedSlots[i].insert(slot);
        ctx->nodeUsedSlots[j].insert(slot);
        ctx->linkSlotMap[{std::min(i, j), std::max(i, j)}] = slot;
        ctx->linkCreateCount++;
    }
}
