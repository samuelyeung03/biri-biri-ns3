#pragma once
#include <vector>
#include <cstdint>
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"

// Mirrors bitchat BluetoothConnectionTracker — provides connected peer lookup.
// Queries BleBBManager directly since ns-3 BLE link state is authoritative.
// Each BleNode owns one instance; it has no global state.
class PeerManager
{
public:
    // Returns nodeIds of all nodes with an active BLE link to selfId.
    // Mirrors BluetoothConnectionTracker::connectedDevices iteration.
    std::vector<uint32_t> GetConnectedPeers(
        uint32_t selfId,
        const ns3::NetDeviceContainer& bleDevices,
        uint32_t nNodes) const
    {
        std::vector<uint32_t> peers;
        auto bbm = ns3::DynamicCast<ns3::BleNetDevice>(
                       bleDevices.Get(selfId))->GetBBManager();
        for (uint32_t other = 0; other < nNodes; ++other)
        {
            if (other == selfId) continue;
            auto addr = ns3::Mac16Address::ConvertFrom(
                            bleDevices.Get(other)->GetAddress());
            if (bbm->LinkExists(addr))
                peers.push_back(other);
        }
        return peers;
    }
};
