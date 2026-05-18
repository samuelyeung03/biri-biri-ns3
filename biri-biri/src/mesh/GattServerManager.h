#pragma once
#include "ns3/ble-hci-host.h"
#include "ns3/ble-hci-types.h"

// Mirrors bitchat BluetoothGattServerManager.kt — peripheral role.
// Starts BLE advertising so other nodes can discover and connect to us.
// The scanner that initiates the connection becomes MASTER; we become SLAVE.
// Owns no global state — all parameters passed at construction.
class GattServerManager
{
public:
    void Start(ns3::Ptr<ns3::BleHciHost> host)
    {
        m_host   = host;
        m_active = true;

        // Connectable undirected advertising at 100ms interval on all channels.
        // Mirrors CONFIG_BT_PERIPHERAL_PREF_MIN/MAX_INT = 6 (7.5ms) in prj.conf,
        // but we use 100ms for discovery to reduce radio contention.
        ns3::HciLeSetAdvParamsParams p{};
        p.advIntervalMin = 160; // 160 × 0.625ms = 100ms
        p.advIntervalMax = 160;
        p.advType        = ns3::HCI_ADV_TYPE_IND; // connectable undirected
        p.advChannelMap  = 0x07;                  // ch37 + ch38 + ch39
        host->LeSetAdvertisingParameters(p);
        host->LeSetAdvertisingEnable(true);
    }

    void Stop()
    {
        if (m_active && m_host)
            m_host->LeSetAdvertisingEnable(false);
        m_active = false;
    }

private:
    ns3::Ptr<ns3::BleHciHost> m_host;
    bool                      m_active = false;
};
