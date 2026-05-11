/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleAdvertisingManager — module-level singleton that tracks advertising
 * devices and delivers LE_Advertising_Report events to active scanners.
 *
 * Simplified model: all advertising devices are considered "in range" of
 * all scanners (no propagation check at discovery time).  Propagation loss
 * only affects data PDUs through BlePhy.
 */
#ifndef BLE_ADVERTISING_MANAGER_H
#define BLE_ADVERTISING_MANAGER_H

#include <ns3/mac16-address.h>
#include <ns3/ptr.h>
#include "ble-hci-types.h"
#include <unordered_map>
#include <vector>
#include <string>

namespace ns3 {

class BleHciController;

class BleAdvertisingManager
{
public:
  // Singleton access — one instance per simulation run.
  static BleAdvertisingManager& GetInstance ();

  // Reset all state (call at Simulator::Destroy time or between runs).
  void Reset ();

  // Called by BleHciController when LE_Set_Advertising_Enable(true).
  void RegisterAdvertiser (Mac16Address addr,
                           BleHciController* ctrl,
                           const HciLeSetAdvParamsParams& params,
                           const HciLeSetAdvDataParams& data);

  // Called by BleHciController when LE_Set_Advertising_Enable(false).
  void UnregisterAdvertiser (Mac16Address addr);

  // Called by BleHciController when LE_Set_Scan_Enable(true).
  // Immediately delivers LE_Advertising_Report to the scanner for every
  // currently advertising device.
  void RegisterScanner (Mac16Address scannerAddr, BleHciController* ctrl);

  // Called by BleHciController when LE_Set_Scan_Enable(false).
  void UnregisterScanner (Mac16Address scannerAddr);

  // Called by BleHciController::HandleLeCreateConn to find the peer.
  // Returns nullptr if the address is not currently advertising.
  BleHciController* FindAdvertiser (Mac16Address peerAddr);

private:
  BleAdvertisingManager () = default;
  BleAdvertisingManager (const BleAdvertisingManager&) = delete;
  BleAdvertisingManager& operator= (const BleAdvertisingManager&) = delete;

  struct AdvertiserEntry {
    BleHciController*      ctrl;
    HciLeSetAdvParamsParams params;
    HciLeSetAdvDataParams   data;
  };

  // key: address string (Mac16Address has no hash, use GetPrintAddress)
  std::unordered_map<std::string, AdvertiserEntry> m_advertisers;
  std::unordered_map<std::string, BleHciController*> m_scanners;

  static std::string AddrKey (Mac16Address addr);
};

} // namespace ns3

#endif // BLE_ADVERTISING_MANAGER_H
