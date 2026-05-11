/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleHciHelper — wires BleHciController + BleHciHost onto an existing
 * NetDeviceContainer produced by BleHelper::Install().
 */
#ifndef BLE_HCI_HELPER_H
#define BLE_HCI_HELPER_H

#include <ns3/net-device-container.h>
#include <ns3/ptr.h>
#include <vector>

namespace ns3 {

class BleHciHost;

class BleHciHelper
{
public:
  // Attach one BleHciController + BleHciHost to every BleNetDevice in the
  // container.  Returns one BleHciHost per device in the same order.
  static std::vector<Ptr<BleHciHost>> Install (NetDeviceContainer& devices);
};

} // namespace ns3

#endif // BLE_HCI_HELPER_H
