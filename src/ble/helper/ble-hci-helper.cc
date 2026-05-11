/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-hci-helper.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-hci-controller.h"
#include "ns3/ble-hci-host.h"
#include "ns3/ble-advertising-manager.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleHciHelper");

std::vector<Ptr<BleHciHost>>
BleHciHelper::Install (NetDeviceContainer& devices)
{
  std::vector<Ptr<BleHciHost>> hosts;
  hosts.reserve (devices.GetN ());

  for (uint32_t i = 0; i < devices.GetN (); ++i)
    {
      Ptr<BleNetDevice> nd =
          DynamicCast<BleNetDevice> (devices.Get (i));
      NS_ASSERT_MSG (nd, "BleHciHelper::Install: device is not a BleNetDevice");

      Ptr<BleHciController> ctrl = CreateObject<BleHciController> ();
      Ptr<BleHciHost>       host = CreateObject<BleHciHost> ();

      ctrl->SetNetDevice (nd);
      ctrl->SetHost (host);
      host->SetController (ctrl);

      nd->SetHciController (ctrl);

      // Wire ACL upcall: received packets → HCI controller → host.
      nd->SetHciAclReceivedCallback (
          MakeCallback (&BleHciController::OnAclReceived, ctrl));

      // Wire connection-established upcall on BBManager.
      nd->GetBBManager ()->SetConnectionEstablishedCallback (
          MakeCallback (&BleHciController::OnConnectionEstablished, ctrl));

      // Wire link-dropped upcall on BBManager.
      nd->GetBBManager ()->SetLinkDroppedCallback (
          MakeCallback (&BleHciController::OnLinkDropped, ctrl));

      hosts.push_back (host);
      NS_LOG_INFO ("BleHciHelper: installed HCI on node "
                   << nd->GetNode ()->GetId ());
    }

  return hosts;
}

} // namespace ns3
