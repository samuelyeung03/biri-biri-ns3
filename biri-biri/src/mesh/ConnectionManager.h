#pragma once
#include <functional>
#include "ns3/ble-hci-host.h"
#include "GattServerManager.h"
#include "GattClientManager.h"
#include "../model/BleConfig.h"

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
