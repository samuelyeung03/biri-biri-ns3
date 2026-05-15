/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleHciController — controller-side HCI endpoint.
 * One instance per BleNetDevice.  Receives HCI commands from BleHciHost,
 * dispatches to the 27 implemented handlers, and fires HCI events back.
 * All unimplemented commands return HCI_ERROR_UNKNOWN_HCI_COMMAND.
 */
#ifndef BLE_HCI_CONTROLLER_H
#define BLE_HCI_CONTROLLER_H

#include <ns3/object.h>
#include <ns3/ptr.h>
#include <ns3/mac16-address.h>
#include <ns3/packet.h>
#include "ble-hci-types.h"
#include "ble-att-header.h"
#include "ble-l2cap-header.h"
#include <unordered_map>
#include <cstdint>

namespace ns3 {

class BleNetDevice;
class BleHciHost;
class BleLinkManager;

class BleHciController : public Object
{
public:
  static TypeId GetTypeId ();

  BleHciController ();
  ~BleHciController () override;

  void SetNetDevice (Ptr<BleNetDevice> nd);
  Ptr<BleNetDevice> GetNetDevice () const;

  void SetHost (Ptr<BleHciHost> host);
  Ptr<BleHciHost> GetHost () const;

  // ── Called by BleHciHost ─────────────────────────────────────────────
  // Generic entry point: opcode + raw parameter bytes.
  void SendCommand (uint16_t opcode, const void* params, size_t len);

  // ACL data from host → controller → air.
  // Adds L2CAP (4B) + ATT (3B) headers before passing to BleNetDevice.
  void SendAclData (uint16_t handle, Ptr<Packet> pkt);

  // ── Called by BleNetDevice / BleBBManager upcalls ────────────────────
  void OnConnectionEstablished (Ptr<BleLinkManager> lm, Mac16Address peer);
  void OnLinkDropped (Ptr<BleLinkManager> lm);
  // Strips L2CAP + ATT headers then delivers payload to BleHciHost.
  void OnAclReceived (Ptr<Packet> pkt, Mac16Address src);

  // ── Called by BleAdvertisingManager ──────────────────────────────────
  void DeliverLeAdvertisingReport (const HciLeAdvertisingReportParams& report);

  // ── Allocate a new connection handle ─────────────────────────────────
  uint16_t AllocHandle ();

  // Look up the HCI connection handle for a peer address.
  // Returns 0xFFFF if no connection exists for that address.
  uint16_t GetHandleForAddress (const Mac16Address& peer) const;

  // ── ATT characteristic handle used for ACL data writes ───────────────
  // Default 0x0001 (first characteristic). Set by the application if needed.
  void     SetAttHandle (uint16_t handle);
  uint16_t GetAttHandle () const;

private:
  // ── Internal dispatch ─────────────────────────────────────────────────
  void DispatchCommand (uint16_t opcode, const void* p, size_t len);
  void HandleUnimplemented (uint16_t opcode);

  // ── Event helpers ─────────────────────────────────────────────────────
  void SendCommandComplete (uint16_t opcode, uint8_t status,
                            const void* ret = nullptr, size_t retLen = 0);
  void SendCommandStatus   (uint8_t status, uint16_t opcode);
  void SendLeMetaEvent     (uint8_t subevent, const void* params, size_t len);
  void SendDisconnectionComplete (uint16_t handle, uint8_t reason,
                                  uint8_t status = HCI_SUCCESS);

  // ── Implemented command handlers ─────────────────────────────────────
  void HandleReset ();
  void HandleReadBdAddr ();
  void HandleReadLocalVersionInfo ();
  void HandleReadLocalSupportedCommands ();
  void HandleDisconnect                 (const HciDisconnectParams& p);
  void HandleLeSetEventMask             (const HciLeSetEventMaskParams& p);
  void HandleLeReadBufferSizeV1         ();
  void HandleLeSetRandomAddress         (const HciLeSetRandomAddressParams& p);
  void HandleLeSetAdvParams             (const HciLeSetAdvParamsParams& p);
  void HandleLeSetAdvData               (const HciLeSetAdvDataParams& p);
  void HandleLeSetScanResponseData      (const HciLeSetScanResponseDataParams& p);
  void HandleLeSetAdvEnable             (const HciLeSetAdvEnableParams& p);
  void HandleLeSetScanParams            (const HciLeSetScanParamsParams& p);
  void HandleLeSetScanEnable            (const HciLeSetScanEnableParams& p);
  void HandleLeCreateConn               (const HciLeCreateConnParams& p);
  void HandleLeCreateConnCancel         ();
  void HandleLeConnUpdate               (const HciLeConnUpdateParams& p);
  void HandleLeReadPhy                  (const HciLeReadPhyParams& p);
  void HandleLeSetDefaultPhy            (const HciLeSetDefaultPhyParams& p);
  void HandleLeSetPhy                   (const HciLeSetPhyParams& p);
  void HandleLeSetCigParams             (const HciLeSetCigParamsParams& p);
  void HandleLeCreateCis                (const HciLeCreateCisParams& p);
  void HandleLeRemoveCig                (const HciLeRemoveCigParams& p);
  void HandleLeAcceptCisRequest         (const HciLeAcceptCisRequestParams& p);
  void HandleLeRejectCisRequest         (const HciLeRejectCisRequestParams& p);
  void HandleLeSetupIsoDataPath         (const HciLeSetupIsoDataPathParams& p);
  void HandleLeRemoveIsoDataPath        (const HciLeRemoveIsoDataPathParams& p);

  // ── State ─────────────────────────────────────────────────────────────
  Ptr<BleNetDevice>  m_netDevice;
  Ptr<BleHciHost>    m_host;
  uint16_t           m_nextHandle{0x0001};
  bool               m_advertising{false};
  bool               m_scanning{false};
  bool               m_pendingConnect{false};
  HciLeSetAdvParamsParams  m_advParams{};
  HciLeSetAdvDataParams    m_advData{};
  HciLeSetScanParamsParams m_scanParams{};
  uint8_t            m_leEventMask[8]{0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
  uint8_t            m_defaultTxPhys{HCI_PHY_1M};
  uint8_t            m_defaultRxPhys{HCI_PHY_1M};
  // ATT characteristic handle used when adding ATT header to outgoing ACL data.
  // Default 0x0001 (first characteristic handle per GATT convention).
  uint16_t           m_attHandle{0x0001};

  // connection handle ↔ link manager
  std::unordered_map<uint16_t, Ptr<BleLinkManager>> m_handleToLm;
  // peer address → handle (for disconnect lookup)
  std::unordered_map<std::string, uint16_t> m_addrToHandle;
};

} // namespace ns3

#endif // BLE_HCI_CONTROLLER_H
