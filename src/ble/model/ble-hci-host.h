/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleHciHost — host-side HCI endpoint.
 * One instance per BleNetDevice.  Provides typed command methods and
 * std::function event callbacks for tests and applications.
 */
#ifndef BLE_HCI_HOST_H
#define BLE_HCI_HOST_H

#include <ns3/object.h>
#include <ns3/ptr.h>
#include <ns3/packet.h>
#include "ble-hci-types.h"
#include <functional>
#include <cstdint>

namespace ns3 {

class BleHciController;

class BleHciHost : public Object
{
public:
  static TypeId GetTypeId ();

  BleHciHost ();
  ~BleHciHost () override;

  void SetController (Ptr<BleHciController> ctrl);
  Ptr<BleHciController> GetController () const;

  // ── Typed command methods ─────────────────────────────────────────────
  void Reset ();
  void ReadBdAddr ();
  void ReadLocalVersionInfo ();
  void ReadLocalSupportedCommands ();
  void Disconnect (uint16_t handle, uint8_t reason);
  void LeSetEventMask (const uint8_t mask[8]);
  void LeReadBufferSizeV1 ();
  void LeSetRandomAddress (const uint8_t addr[6]);
  void LeSetAdvertisingParameters (const HciLeSetAdvParamsParams& p);
  void LeSetAdvertisingData (uint8_t len, const uint8_t* data);
  void LeSetScanResponseData (uint8_t len, const uint8_t* data);
  void LeSetAdvertisingEnable (bool enable);
  void LeSetScanParameters (const HciLeSetScanParamsParams& p);
  void LeSetScanEnable (bool enable, bool filterDuplicates = false);
  void LeCreateConnection (const HciLeCreateConnParams& p);
  void LeCreateConnectionCancel ();
  void LeConnectionUpdate (const HciLeConnUpdateParams& p);
  void LeReadPhy (uint16_t handle);
  void LeSetDefaultPhy (uint8_t allPhys, uint8_t txPhys, uint8_t rxPhys);
  void LeSetPhy (uint16_t handle, uint8_t allPhys,
                 uint8_t txPhys, uint8_t rxPhys, uint16_t phyOptions = 0);
  void LeSetCigParameters (const HciLeSetCigParamsParams& p);
  void LeCreateCis (uint8_t cisCount, const HciLeCisEntry* entries);
  void LeRemoveCig (uint8_t cigId);
  void LeAcceptCisRequest (uint16_t cisHandle);
  void LeRejectCisRequest (uint16_t cisHandle, uint8_t reason);
  void LeSetupIsoDataPath (const HciLeSetupIsoDataPathParams& p);
  void LeRemoveIsoDataPath (uint16_t handle, uint8_t dataPathDir);

  // ACL data
  void SendAclData (uint16_t handle, Ptr<Packet> pkt);

  // ── Event callback setters ────────────────────────────────────────────
  using ConnCompleteCallback  = std::function<void(const HciLeConnectionCompleteParams&)>;
  using DisconnCompleteCallback = std::function<void(const HciDisconnectionCompleteParams&)>;
  using AdvReportCallback     = std::function<void(const HciLeAdvertisingReportParams&)>;
  using ConnUpdateCallback    = std::function<void(const HciLeConnectionUpdateCompleteParams&)>;
  using PhyUpdateCallback     = std::function<void(const HciLePhyUpdateCompleteParams&)>;
  using CisEstablishedCallback = std::function<void(const HciLeCisEstablishedParams&)>;
  using CisRequestCallback    = std::function<void(const HciLeCisRequestParams&)>;
  using AclDataCallback       = std::function<void(uint16_t, Ptr<Packet>)>;
  using CmdCompleteCallback   = std::function<void(uint16_t opcode, uint8_t status)>;

  void SetConnectionCompleteCallback    (ConnCompleteCallback cb)   { m_onConnComplete = cb; }
  void SetDisconnectionCompleteCallback (DisconnCompleteCallback cb){ m_onDisconnComplete = cb; }
  void SetAdvertisingReportCallback     (AdvReportCallback cb)      { m_onAdvReport = cb; }
  void SetConnectionUpdateCallback      (ConnUpdateCallback cb)     { m_onConnUpdate = cb; }
  void SetPhyUpdateCompleteCallback     (PhyUpdateCallback cb)      { m_onPhyUpdate = cb; }
  void SetCisEstablishedCallback        (CisEstablishedCallback cb) { m_onCisEstablished = cb; }
  void SetCisRequestCallback            (CisRequestCallback cb)     { m_onCisRequest = cb; }
  void SetAclDataCallback               (AclDataCallback cb)        { m_onAclData = cb; }
  void SetCommandCompleteCallback       (CmdCompleteCallback cb)    { m_onCmdComplete = cb; }

  // ── Called by BleHciController ────────────────────────────────────────
  void DeliverEvent   (uint8_t eventCode, const void* params, size_t len);
  void DeliverAclData (uint16_t handle, Ptr<Packet> pkt);

private:
  Ptr<BleHciController> m_controller;

  ConnCompleteCallback    m_onConnComplete;
  DisconnCompleteCallback m_onDisconnComplete;
  AdvReportCallback       m_onAdvReport;
  ConnUpdateCallback      m_onConnUpdate;
  PhyUpdateCallback       m_onPhyUpdate;
  CisEstablishedCallback  m_onCisEstablished;
  CisRequestCallback      m_onCisRequest;
  AclDataCallback         m_onAclData;
  CmdCompleteCallback     m_onCmdComplete;
};

} // namespace ns3

#endif // BLE_HCI_HOST_H
