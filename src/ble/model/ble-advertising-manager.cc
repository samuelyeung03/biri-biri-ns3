/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-advertising-manager.h"
#include "ble-hci-controller.h"
#include <ns3/log.h>
#include <sstream>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleAdvertisingManager");

BleAdvertisingManager&
BleAdvertisingManager::GetInstance ()
{
  static BleAdvertisingManager instance;
  return instance;
}

void
BleAdvertisingManager::Reset ()
{
  m_advertisers.clear ();
  m_scanners.clear ();
}

std::string
BleAdvertisingManager::AddrKey (Mac16Address addr)
{
  std::ostringstream oss;
  oss << addr;
  return oss.str ();
}

void
BleAdvertisingManager::RegisterAdvertiser (Mac16Address addr,
                                           BleHciController* ctrl,
                                           const HciLeSetAdvParamsParams& params,
                                           const HciLeSetAdvDataParams& data)
{
  NS_LOG_FUNCTION (addr);
  std::string key = AddrKey (addr);
  m_advertisers[key] = {ctrl, params, data};

  // Notify all active scanners about this new advertiser immediately.
  HciLeAdvertisingReportParams report{};
  report.eventType  = params.advType;
  report.addressType = params.ownAddressType;
  // Encode the 16-bit address into the 6-byte field (little-endian, upper 4 bytes zero).
  uint8_t buf[2];
  addr.CopyTo (buf);
  report.address[0] = buf[0];
  report.address[1] = buf[1];
  report.dataLength = data.advDataLength;
  for (uint8_t i = 0; i < data.advDataLength && i < 31; ++i)
    report.data[i] = data.advData[i];
  report.rssi = -60; // simulated RSSI

  for (auto& [scanKey, scanCtrl] : m_scanners)
    {
      if (scanCtrl)
        scanCtrl->DeliverLeAdvertisingReport (report);
    }
}

void
BleAdvertisingManager::UnregisterAdvertiser (Mac16Address addr)
{
  NS_LOG_FUNCTION (addr);
  m_advertisers.erase (AddrKey (addr));
}

void
BleAdvertisingManager::RegisterScanner (Mac16Address scannerAddr,
                                        BleHciController* ctrl)
{
  NS_LOG_FUNCTION (scannerAddr);
  std::string key = AddrKey (scannerAddr);
  m_scanners[key] = ctrl;

  // Deliver a report for every currently advertising device.
  for (auto& [advKey, entry] : m_advertisers)
    {
      HciLeAdvertisingReportParams report{};
      report.eventType   = entry.params.advType;
      report.addressType = entry.params.ownAddressType;
      // Reconstruct the advertiser's Mac16Address from the key string.
      Mac16Address advAddr (advKey.c_str ());
      uint8_t buf[2];
      advAddr.CopyTo (buf);
      report.address[0] = buf[0];
      report.address[1] = buf[1];
      report.dataLength = entry.data.advDataLength;
      for (uint8_t i = 0; i < entry.data.advDataLength && i < 31; ++i)
        report.data[i] = entry.data.advData[i];
      report.rssi = -60;
      if (ctrl)
        ctrl->DeliverLeAdvertisingReport (report);
    }
}

void
BleAdvertisingManager::UnregisterScanner (Mac16Address scannerAddr)
{
  NS_LOG_FUNCTION (scannerAddr);
  m_scanners.erase (AddrKey (scannerAddr));
}

BleHciController*
BleAdvertisingManager::FindAdvertiser (Mac16Address peerAddr)
{
  auto it = m_advertisers.find (AddrKey (peerAddr));
  if (it == m_advertisers.end ())
    return nullptr;
  return it->second.ctrl;
}

} // namespace ns3
