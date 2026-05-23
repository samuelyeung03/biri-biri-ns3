/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-hci-controller.h"
#include "ble-hci-host.h"
#include "ble-advertising-manager.h"
#include "ble-net-device.h"
#include "ble-att-header.h"
#include "ble-l2cap-header.h"
#include "ble-bb-manager.h"
#include "ble-link-manager.h"
#include "ble-phy.h"
#include "ble-mac-header.h"
#include <ns3/log.h>
#include <ns3/simulator.h>
#include <ns3/mac16-address.h>
#include <cstring>
#include <sstream>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleHciController");
NS_OBJECT_ENSURE_REGISTERED (BleHciController);

TypeId
BleHciController::GetTypeId ()
{
  static TypeId tid = TypeId ("ns3::BleHciController")
    .SetParent<Object> ()
    .AddConstructor<BleHciController> ();
  return tid;
}

BleHciController::BleHciController ()
{
  std::memset (m_leEventMask, 0xFF, sizeof (m_leEventMask));
}

BleHciController::~BleHciController () = default;

void BleHciController::SetNetDevice (Ptr<BleNetDevice> nd) { m_netDevice = nd; }
Ptr<BleNetDevice> BleHciController::GetNetDevice () const  { return m_netDevice; }
void BleHciController::SetHost (Ptr<BleHciHost> host)      { m_host = host; }
Ptr<BleHciHost> BleHciController::GetHost () const         { return m_host; }

uint16_t
BleHciController::AllocHandle ()
{
  uint16_t h = m_nextHandle++;
  if (m_nextHandle > 0x0EFF) m_nextHandle = 0x0001; // wrap within valid range
  return h;
}

uint16_t
BleHciController::GetHandleForAddress (const Mac16Address& peer) const
{
  std::ostringstream ss; ss << peer;
  auto it = m_addrToHandle.find (ss.str ());
  return (it != m_addrToHandle.end ()) ? it->second : 0xFFFFu;
}

// ── Helpers ───────────────────────────────────────────────────────────────

static std::string AddrStr (Mac16Address a)
{
  std::ostringstream oss; oss << a; return oss.str ();
}

void
BleHciController::SendCommandComplete (uint16_t opcode, uint8_t status,
                                       const void* ret, size_t retLen)
{
  if (!m_host) return;
  // Pack: [numHciCmdPkts(1)] [opcode(2)] [status(1)] [ret...]
  std::vector<uint8_t> buf (4 + retLen);
  buf[0] = 1;                          // num HCI command packets
  buf[1] = static_cast<uint8_t> (opcode & 0xFF);
  buf[2] = static_cast<uint8_t> (opcode >> 8);
  buf[3] = status;
  if (ret && retLen)
    std::memcpy (buf.data () + 4, ret, retLen);
  m_host->DeliverEvent (HCI_EVT_COMMAND_COMPLETE, buf.data (), buf.size ());
}

void
BleHciController::SendCommandStatus (uint8_t status, uint16_t opcode)
{
  if (!m_host) return;
  uint8_t buf[4];
  buf[0] = status;
  buf[1] = 1; // num HCI command packets
  buf[2] = static_cast<uint8_t> (opcode & 0xFF);
  buf[3] = static_cast<uint8_t> (opcode >> 8);
  m_host->DeliverEvent (HCI_EVT_COMMAND_STATUS, buf, sizeof (buf));
}

void
BleHciController::SendLeMetaEvent (uint8_t subevent,
                                   const void* params, size_t len)
{
  if (!m_host) return;
  std::vector<uint8_t> buf (1 + len);
  buf[0] = subevent;
  if (params && len)
    std::memcpy (buf.data () + 1, params, len);
  m_host->DeliverEvent (HCI_EVT_LE_META, buf.data (), buf.size ());
}

void
BleHciController::SendDisconnectionComplete (uint16_t handle,
                                             uint8_t reason, uint8_t status)
{
  if (!m_host) return;
  HciDisconnectionCompleteParams p{};
  p.status           = status;
  p.connectionHandle = handle;
  p.reason           = reason;
  m_host->DeliverEvent (HCI_EVT_DISCONNECTION_COMPLETE, &p, sizeof (p));
}

// ── Main dispatch ─────────────────────────────────────────────────────────

void
BleHciController::SendCommand (uint16_t opcode, const void* params, size_t len)
{
  NS_LOG_FUNCTION (this << opcode);
  DispatchCommand (opcode, params, len);
}

void
BleHciController::HandleUnimplemented (uint16_t opcode)
{
  NS_LOG_WARN ("HCI opcode 0x" << std::hex << opcode
               << " not implemented — returning error");
  SendCommandComplete (opcode, HCI_ERROR_UNKNOWN_HCI_COMMAND);
}

void
BleHciController::DispatchCommand (uint16_t opcode,
                                   const void* p, size_t len)
{
#define CAST(T) (*reinterpret_cast<const T*>(p))
  switch (opcode)
    {
    // ── Non-LE ──────────────────────────────────────────────────────────
    case HCI_OP_RESET:
      HandleReset (); break;
    case HCI_OP_READ_BD_ADDR:
      HandleReadBdAddr (); break;
    case HCI_OP_READ_LOCAL_VERSION_INFO:
      HandleReadLocalVersionInfo (); break;
    case HCI_OP_READ_LOCAL_SUPPORTED_COMMANDS:
      HandleReadLocalSupportedCommands (); break;
    case HCI_OP_DISCONNECT:
      if (len >= sizeof (HciDisconnectParams))
        HandleDisconnect (CAST (HciDisconnectParams));
      else
        SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    // ── LE ───────────────────────────────────────────────────────────────
    case HCI_OP_LE_SET_EVENT_MASK:
      if (len >= sizeof (HciLeSetEventMaskParams))
        HandleLeSetEventMask (CAST (HciLeSetEventMaskParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_READ_BUFFER_SIZE_V1:
      HandleLeReadBufferSizeV1 (); break;
    case HCI_OP_LE_SET_RANDOM_ADDRESS:
      if (len >= sizeof (HciLeSetRandomAddressParams))
        HandleLeSetRandomAddress (CAST (HciLeSetRandomAddressParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_ADV_PARAMS:
      if (len >= sizeof (HciLeSetAdvParamsParams))
        HandleLeSetAdvParams (CAST (HciLeSetAdvParamsParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_ADV_DATA:
      if (len >= sizeof (HciLeSetAdvDataParams))
        HandleLeSetAdvData (CAST (HciLeSetAdvDataParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_SCAN_RESPONSE_DATA:
      if (len >= sizeof (HciLeSetScanResponseDataParams))
        HandleLeSetScanResponseData (CAST (HciLeSetScanResponseDataParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_ADV_ENABLE:
      if (len >= sizeof (HciLeSetAdvEnableParams))
        HandleLeSetAdvEnable (CAST (HciLeSetAdvEnableParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_SCAN_PARAMS:
      if (len >= sizeof (HciLeSetScanParamsParams))
        HandleLeSetScanParams (CAST (HciLeSetScanParamsParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_SCAN_ENABLE:
      if (len >= sizeof (HciLeSetScanEnableParams))
        HandleLeSetScanEnable (CAST (HciLeSetScanEnableParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_CREATE_CONN:
      if (len >= sizeof (HciLeCreateConnParams))
        HandleLeCreateConn (CAST (HciLeCreateConnParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_CREATE_CONN_CANCEL:
      HandleLeCreateConnCancel (); break;
    case HCI_OP_LE_CONN_UPDATE:
      if (len >= sizeof (HciLeConnUpdateParams))
        HandleLeConnUpdate (CAST (HciLeConnUpdateParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_READ_PHY:
      if (len >= sizeof (HciLeReadPhyParams))
        HandleLeReadPhy (CAST (HciLeReadPhyParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_DEFAULT_PHY:
      if (len >= sizeof (HciLeSetDefaultPhyParams))
        HandleLeSetDefaultPhy (CAST (HciLeSetDefaultPhyParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_PHY:
      if (len >= sizeof (HciLeSetPhyParams))
        HandleLeSetPhy (CAST (HciLeSetPhyParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SET_CIG_PARAMS:
      if (len >= sizeof (HciLeSetCigParamsParams))
        HandleLeSetCigParams (CAST (HciLeSetCigParamsParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_CREATE_CIS:
      if (len >= sizeof (HciLeCreateCisParams))
        HandleLeCreateCis (CAST (HciLeCreateCisParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_REMOVE_CIG:
      if (len >= sizeof (HciLeRemoveCigParams))
        HandleLeRemoveCig (CAST (HciLeRemoveCigParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_ACCEPT_CIS_REQUEST:
      if (len >= sizeof (HciLeAcceptCisRequestParams))
        HandleLeAcceptCisRequest (CAST (HciLeAcceptCisRequestParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_REJECT_CIS_REQUEST:
      if (len >= sizeof (HciLeRejectCisRequestParams))
        HandleLeRejectCisRequest (CAST (HciLeRejectCisRequestParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_SETUP_ISO_DATA_PATH:
      if (len >= sizeof (HciLeSetupIsoDataPathParams))
        HandleLeSetupIsoDataPath (CAST (HciLeSetupIsoDataPathParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    case HCI_OP_LE_REMOVE_ISO_DATA_PATH:
      if (len >= sizeof (HciLeRemoveIsoDataPathParams))
        HandleLeRemoveIsoDataPath (CAST (HciLeRemoveIsoDataPathParams));
      else SendCommandComplete (opcode, HCI_ERROR_INVALID_PARAMS);
      break;
    default:
      HandleUnimplemented (opcode);
      break;
    }
#undef CAST
}

// ── Implemented handlers ──────────────────────────────────────────────────

void BleHciController::HandleReset ()
{
  NS_LOG_FUNCTION (this);
  m_advertising    = false;
  m_scanning       = false;
  m_pendingConnect = false;
  m_handleToLm.clear ();
  m_addrToHandle.clear ();
  BleAdvertisingManager::GetInstance ().UnregisterScanner (
      m_netDevice->GetAddress16 ());
  BleAdvertisingManager::GetInstance ().UnregisterAdvertiser (
      m_netDevice->GetAddress16 ());
  SendCommandComplete (HCI_OP_RESET, HCI_SUCCESS);
}

void BleHciController::HandleReadBdAddr ()
{
  NS_LOG_FUNCTION (this);
  HciReadBdAddrReturnParams ret{};
  ret.status = HCI_SUCCESS;
  uint8_t buf[2];
  m_netDevice->GetAddress16 ().CopyTo (buf);
  ret.bdAddr[0] = buf[0];
  ret.bdAddr[1] = buf[1];
  SendCommandComplete (HCI_OP_READ_BD_ADDR, HCI_SUCCESS, &ret, sizeof (ret));
}

void BleHciController::HandleReadLocalVersionInfo ()
{
  NS_LOG_FUNCTION (this);
  HciReadLocalVersionInfoReturnParams ret{};
  ret.status           = HCI_SUCCESS;
  ret.hciVersion       = 0x0C; // BT Core 5.4
  ret.hciRevision      = 0x0000;
  ret.lmpPalVersion    = 0x0C;
  ret.manufacturerName = 0x0000;
  ret.lmpPalSubversion = 0x0000;
  SendCommandComplete (HCI_OP_READ_LOCAL_VERSION_INFO,
                       HCI_SUCCESS, &ret, sizeof (ret));
}

void BleHciController::HandleReadLocalSupportedCommands ()
{
  NS_LOG_FUNCTION (this);
  uint8_t mask[64]{};
  mask[0]  |= (1 << 5); // Disconnect
  mask[5]  |= (1 << 7); // Reset
  mask[14] |= (1 << 3); // Read_Local_Version_Information
  mask[14] |= (1 << 4); // Read_Local_Supported_Commands
  mask[15] |= (1 << 1); // Read_BD_ADDR
  mask[25] |= (1 << 0); // LE_Set_Event_Mask
  mask[25] |= (1 << 1); // LE_Read_Buffer_Size_v1
  mask[25] |= (1 << 4); // LE_Set_Random_Address
  mask[25] |= (1 << 5); // LE_Set_Advertising_Parameters
  mask[25] |= (1 << 7); // LE_Set_Advertising_Data
  mask[26] |= (1 << 0); // LE_Set_Scan_Response_Data
  mask[26] |= (1 << 1); // LE_Set_Advertising_Enable
  mask[26] |= (1 << 2); // LE_Set_Scan_Parameters
  mask[26] |= (1 << 3); // LE_Set_Scan_Enable
  mask[26] |= (1 << 4); // LE_Create_Connection
  mask[26] |= (1 << 5); // LE_Create_Connection_Cancel
  mask[27] |= (1 << 2); // LE_Connection_Update
  mask[35] |= (1 << 4); // LE_Read_PHY
  mask[35] |= (1 << 5); // LE_Set_Default_PHY
  mask[35] |= (1 << 6); // LE_Set_PHY
  mask[42] |= (1 << 1); // LE_Set_CIG_Parameters
  mask[42] |= (1 << 3); // LE_Create_CIS
  mask[42] |= (1 << 4); // LE_Remove_CIG
  mask[42] |= (1 << 5); // LE_Accept_CIS_Request
  mask[42] |= (1 << 6); // LE_Reject_CIS_Request
  mask[43] |= (1 << 5); // LE_Setup_ISO_Data_Path
  mask[43] |= (1 << 6); // LE_Remove_ISO_Data_Path
  uint8_t out[65];
  out[0] = HCI_SUCCESS;
  std::memcpy (out + 1, mask, 64);
  SendCommandComplete (HCI_OP_READ_LOCAL_SUPPORTED_COMMANDS,
                       HCI_SUCCESS, out, sizeof (out));
}

void BleHciController::HandleDisconnect (const HciDisconnectParams& p)
{
  NS_LOG_FUNCTION (this << p.connectionHandle);
  auto it = m_handleToLm.find (p.connectionHandle);
  if (it == m_handleToLm.end ())
    {
      SendCommandComplete (HCI_OP_DISCONNECT, HCI_ERROR_UNKNOWN_CONN_ID);
      return;
    }
  // Acknowledge immediately, then drop the link.
  SendCommandStatus (HCI_SUCCESS, HCI_OP_DISCONNECT);
  Ptr<BleLinkManager> lm = it->second;
  lm->DropLink ();
  // OnLinkDropped will fire the Disconnection_Complete event.
}

void BleHciController::HandleLeSetEventMask (const HciLeSetEventMaskParams& p)
{
  std::memcpy (m_leEventMask, p.leEventMask, 8);
  SendCommandComplete (HCI_OP_LE_SET_EVENT_MASK, HCI_SUCCESS);
}

void BleHciController::HandleLeReadBufferSizeV1 ()
{
  HciLeReadBufferSizeV1ReturnParams ret{};
  ret.status                    = HCI_SUCCESS;
  ret.leAclDataPacketLength     = 255;
  ret.totalNumLeAclDataPackets  = 10;
  SendCommandComplete (HCI_OP_LE_READ_BUFFER_SIZE_V1,
                       HCI_SUCCESS, &ret, sizeof (ret));
}

void BleHciController::HandleLeSetRandomAddress (const HciLeSetRandomAddressParams& p)
{
  // Simulation: ignore (we use the fixed Mac16Address from BleNetDevice).
  (void)p;
  SendCommandComplete (HCI_OP_LE_SET_RANDOM_ADDRESS, HCI_SUCCESS);
}

void BleHciController::HandleLeSetAdvParams (const HciLeSetAdvParamsParams& p)
{
  if (m_advertising)
    { SendCommandComplete (HCI_OP_LE_SET_ADV_PARAMS, HCI_ERROR_COMMAND_DISALLOWED); return; }
  m_advParams = p;
  SendCommandComplete (HCI_OP_LE_SET_ADV_PARAMS, HCI_SUCCESS);
}

void BleHciController::HandleLeSetAdvData (const HciLeSetAdvDataParams& p)
{
  m_advData = p;
  SendCommandComplete (HCI_OP_LE_SET_ADV_DATA, HCI_SUCCESS);
}

void BleHciController::HandleLeSetScanResponseData (const HciLeSetScanResponseDataParams& p)
{
  (void)p; // stored if needed; not used in simplified model
  SendCommandComplete (HCI_OP_LE_SET_SCAN_RESPONSE_DATA, HCI_SUCCESS);
}

void BleHciController::HandleLeSetAdvEnable (const HciLeSetAdvEnableParams& p)
{
  NS_LOG_FUNCTION (this << (int)p.enable);
  if (p.enable && !m_advertising)
    {
      m_advertising = true;
      BleAdvertisingManager::GetInstance ().RegisterAdvertiser (
          m_netDevice->GetAddress16 (), this, m_advParams, m_advData);
    }
  else if (!p.enable && m_advertising)
    {
      m_advertising = false;
      BleAdvertisingManager::GetInstance ().UnregisterAdvertiser (
          m_netDevice->GetAddress16 ());
    }
  SendCommandComplete (HCI_OP_LE_SET_ADV_ENABLE, HCI_SUCCESS);
}

void BleHciController::HandleLeSetScanParams (const HciLeSetScanParamsParams& p)
{
  if (m_scanning)
    { SendCommandComplete (HCI_OP_LE_SET_SCAN_PARAMS, HCI_ERROR_COMMAND_DISALLOWED); return; }
  m_scanParams = p;
  SendCommandComplete (HCI_OP_LE_SET_SCAN_PARAMS, HCI_SUCCESS);
}

void BleHciController::HandleLeSetScanEnable (const HciLeSetScanEnableParams& p)
{
  NS_LOG_FUNCTION (this << (int)p.enable);
  if (p.enable && !m_scanning)
    {
      m_scanning = true;
      BleAdvertisingManager::GetInstance ().RegisterScanner (
          m_netDevice->GetAddress16 (), this);
    }
  else if (!p.enable && m_scanning)
    {
      m_scanning = false;
      BleAdvertisingManager::GetInstance ().UnregisterScanner (
          m_netDevice->GetAddress16 ());
    }
  SendCommandComplete (HCI_OP_LE_SET_SCAN_ENABLE, HCI_SUCCESS);
}

void BleHciController::HandleLeCreateConn (const HciLeCreateConnParams& p)
{
  NS_LOG_FUNCTION (this);
  if (m_pendingConnect)
    { SendCommandStatus (HCI_ERROR_COMMAND_DISALLOWED, HCI_OP_LE_CREATE_CONN); return; }

  // Reconstruct peer Mac16Address from the 6-byte field (lower 2 bytes used).
  Mac16Address peerAddr;
  uint8_t buf[2] = {p.peerAddress[0], p.peerAddress[1]};
  peerAddr.CopyFrom (buf);

  BleHciController* peerCtrl =
      BleAdvertisingManager::GetInstance ().FindAdvertiser (peerAddr);
  if (!peerCtrl)
    {
      // Peer not advertising — return error via Connection_Complete.
      SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_CREATE_CONN);
      HciLeConnectionCompleteParams evt{};
      evt.status = HCI_ERROR_CONN_FAILED_TO_ESTABLISH;
      SendLeMetaEvent (HCI_LE_SUBEVENT_CONNECTION_COMPLETE, &evt, sizeof (evt));
      return;
    }

  m_pendingConnect = true;
  SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_CREATE_CONN);

  // Create the link via the existing internal API.
  // connIntervalMin is in 1.25 ms units; BleLinkManager uses 1.25 ms units too.
  uint32_t ci = p.connIntervalMin ? p.connIntervalMin : 6; // min 7.5 ms
  Ptr<BleBBManager> myBBM   = m_netDevice->GetBBManager ();
  Ptr<BleBBManager> peerBBM = peerCtrl->GetNetDevice ()->GetBBManager ();
  myBBM->CreateLinkScheduled (peerBBM,
                               BleLinkManager::Role::MASTER_ROLE,
                               true, 0, ci);
  // CreateLinkScheduled is synchronous in simulation — the connection is
  // established immediately and OnConnectionEstablished has already fired.
  // Clear m_pendingConnect so the central can initiate another connection.
  m_pendingConnect = false;
}

void BleHciController::HandleLeCreateConnCancel ()
{
  if (!m_pendingConnect)
    { SendCommandComplete (HCI_OP_LE_CREATE_CONN_CANCEL, HCI_ERROR_COMMAND_DISALLOWED); return; }
  m_pendingConnect = false;
  SendCommandComplete (HCI_OP_LE_CREATE_CONN_CANCEL, HCI_SUCCESS);
  // Fire Connection_Complete with error.
  HciLeConnectionCompleteParams evt{};
  evt.status = HCI_ERROR_OP_CANCELLED_BY_HOST;
  SendLeMetaEvent (HCI_LE_SUBEVENT_CONNECTION_COMPLETE, &evt, sizeof (evt));
}

void BleHciController::HandleLeConnUpdate (const HciLeConnUpdateParams& p)
{
  NS_LOG_FUNCTION (this << p.connectionHandle);
  auto it = m_handleToLm.find (p.connectionHandle);
  if (it == m_handleToLm.end ())
    { SendCommandStatus (HCI_ERROR_UNKNOWN_CONN_ID, HCI_OP_LE_CONN_UPDATE); return; }
  SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_CONN_UPDATE);
  Ptr<BleLinkManager> lm = it->second;
  // UpdateConnInterval cancels the pending CE and reschedules with the new
  // interval, mirroring LL_CONNECTION_UPDATE_IND (Vol 6 Part B §5.1.7).
  lm->UpdateConnInterval (MicroSeconds (p.connIntervalMin * 1250));
  if (p.supervisionTimeout > 0)
    lm->SetConnSupervisionTimeout (MicroSeconds (
        static_cast<uint64_t> (p.supervisionTimeout) * 10000u));
  HciLeConnectionUpdateCompleteParams evt{};
  evt.status             = HCI_SUCCESS;
  evt.connectionHandle   = p.connectionHandle;
  evt.connInterval       = p.connIntervalMin;
  evt.connLatency        = p.connLatency;
  evt.supervisionTimeout = p.supervisionTimeout;
  SendLeMetaEvent (HCI_LE_SUBEVENT_CONNECTION_UPDATE_COMPLETE, &evt, sizeof (evt));
}

void BleHciController::HandleLeReadPhy (const HciLeReadPhyParams& p)
{
  auto it = m_handleToLm.find (p.connectionHandle);
  if (it == m_handleToLm.end ())
    { SendCommandComplete (HCI_OP_LE_READ_PHY, HCI_ERROR_UNKNOWN_CONN_ID); return; }
  Ptr<BlePhy> phy = m_netDevice->GetPhy ();
  uint8_t phyVal = (phy->GetPhyMode () == BlePhy::PHY_2M) ? HCI_PHY_2M : HCI_PHY_1M;
  HciLeReadPhyReturnParams ret{};
  ret.status           = HCI_SUCCESS;
  ret.connectionHandle = p.connectionHandle;
  ret.txPhy            = phyVal;
  ret.rxPhy            = phyVal;
  SendCommandComplete (HCI_OP_LE_READ_PHY, HCI_SUCCESS, &ret, sizeof (ret));
}

void BleHciController::HandleLeSetDefaultPhy (const HciLeSetDefaultPhyParams& p)
{
  m_defaultTxPhys = p.txPhys;
  m_defaultRxPhys = p.rxPhys;
  SendCommandComplete (HCI_OP_LE_SET_DEFAULT_PHY, HCI_SUCCESS);
}

void BleHciController::HandleLeSetPhy (const HciLeSetPhyParams& p)
{
  NS_LOG_FUNCTION (this << p.connectionHandle);
  auto it = m_handleToLm.find (p.connectionHandle);
  if (it == m_handleToLm.end ())
    { SendCommandStatus (HCI_ERROR_UNKNOWN_CONN_ID, HCI_OP_LE_SET_PHY); return; }
  SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_SET_PHY);
  BlePhy::PhyMode mode = BlePhy::PHY_1M;
  if (p.txPhys & HCI_PHY_2M)      mode = BlePhy::PHY_2M;
  else if (p.txPhys & HCI_PHY_CODED)
    mode = (p.phyOptions == 2) ? BlePhy::PHY_CODED_S8 : BlePhy::PHY_CODED_S2;
  it->second->RequestPhyUpdate (mode);
  HciLePhyUpdateCompleteParams evt{};
  evt.status           = HCI_SUCCESS;
  evt.connectionHandle = p.connectionHandle;
  evt.txPhy            = (mode == BlePhy::PHY_2M) ? HCI_PHY_2M : HCI_PHY_1M;
  evt.rxPhy            = evt.txPhy;
  SendLeMetaEvent (HCI_LE_SUBEVENT_PHY_UPDATE_COMPLETE, &evt, sizeof (evt));
}

void BleHciController::HandleLeSetCigParams (const HciLeSetCigParamsParams& p)
{
  NS_LOG_FUNCTION (this << (int)p.cigId);
  HciLeSetCigParamsReturnParams ret{};
  ret.status   = HCI_SUCCESS;
  ret.cigId    = p.cigId;
  ret.cisCount = p.cisCount;
  // Allocate handles for each CIS.
  for (uint8_t i = 0; i < p.cisCount && i < 31; ++i)
    ret.cisHandles[i] = AllocHandle ();
  SendCommandComplete (HCI_OP_LE_SET_CIG_PARAMS, HCI_SUCCESS, &ret, sizeof (ret));
}

void BleHciController::HandleLeCreateCis (const HciLeCreateCisParams& p)
{
  NS_LOG_FUNCTION (this);
  SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_CREATE_CIS);
  // For each CIS entry, look up the ACL link and start the CIG scheduler.
  for (uint8_t i = 0; i < p.cisCount && i < 31; ++i)
    {
      auto aclIt = m_handleToLm.find (p.entries[i].aclHandle);
      if (aclIt == m_handleToLm.end ()) continue;
      Ptr<BleLinkManager> masterLm = aclIt->second;
      // Find the slave LM on the peer side.
      Ptr<BleLink> link = masterLm->GetAssociatedLink ();
      if (!link) continue;
      Ptr<BleBBManager> peerBBM = nullptr;
      Mac16Address myAddr = m_netDevice->GetAddress16 ();
      for (auto bbm : link->GetLinkedDevices ())
        {
          if (bbm && bbm->GetNetDevice () &&
              bbm->GetNetDevice ()->GetAddress16 () != myAddr)
            { peerBBM = bbm; break; }
        }
      if (!peerBBM) continue;
      Ptr<BleLinkManager> slaveLm = peerBBM->GetLinkManager (myAddr);
      // GetLinkManager returns nullptr when no link exists — guard before
      // passing to StartPathScheduler to prevent a crash on the first fire.
      if (slaveLm == nullptr)
        {
          NS_LOG_WARN ("HandleLeCreateCis: slave LM not found for CIS entry "
                       << (int)i << " — skipping");
          continue;
        }
      // Start path scheduler on master side; interval = connInterval.
      Time isoInterval = masterLm->GetConnInterval ();
      m_netDevice->GetBBManager ()->StartPathScheduler (
          masterLm, slaveLm, Simulator::Now (), isoInterval);
      // Fire CIS_Established on both sides.
      HciLeCisEstablishedParams evt{};
      evt.status           = HCI_SUCCESS;
      evt.connectionHandle = p.entries[i].cisHandle;
      evt.isoInterval      = static_cast<uint16_t> (
          isoInterval.GetMicroSeconds () / 1250);
      SendLeMetaEvent (HCI_LE_SUBEVENT_CIS_ESTABLISHED, &evt, sizeof (evt));
      // Notify peer controller if it has an HCI layer.
      Ptr<BleHciController> peerHciPtr =
          peerBBM->GetNetDevice ()->GetHciController ();
      BleHciController* peerHci = PeekPointer (peerHciPtr);
      if (peerHci)
        peerHci->SendLeMetaEvent (HCI_LE_SUBEVENT_CIS_ESTABLISHED,
                                  &evt, sizeof (evt));
    }
}

void BleHciController::HandleLeRemoveCig (const HciLeRemoveCigParams& p)
{
  (void)p;
  m_netDevice->GetBBManager ()->StopPathScheduler ();
  uint8_t ret[2] = {HCI_SUCCESS, p.cigId};
  SendCommandComplete (HCI_OP_LE_REMOVE_CIG, HCI_SUCCESS, ret, sizeof (ret));
}

void BleHciController::HandleLeAcceptCisRequest (const HciLeAcceptCisRequestParams& p)
{
  (void)p;
  // In the simplified model the CIS is already established by the initiator.
  SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_ACCEPT_CIS_REQUEST);
}

void BleHciController::HandleLeRejectCisRequest (const HciLeRejectCisRequestParams& p)
{
  SendCommandStatus (HCI_SUCCESS, HCI_OP_LE_REJECT_CIS_REQUEST);
  HciLeCisEstablishedParams evt{};
  evt.status           = p.reason;
  evt.connectionHandle = p.connectionHandle;
  SendLeMetaEvent (HCI_LE_SUBEVENT_CIS_ESTABLISHED, &evt, sizeof (evt));
}

void BleHciController::HandleLeSetupIsoDataPath (const HciLeSetupIsoDataPathParams& p)
{
  (void)p;
  SendCommandComplete (HCI_OP_LE_SETUP_ISO_DATA_PATH, HCI_SUCCESS);
}

void BleHciController::HandleLeRemoveIsoDataPath (const HciLeRemoveIsoDataPathParams& p)
{
  (void)p;
  SendCommandComplete (HCI_OP_LE_REMOVE_ISO_DATA_PATH, HCI_SUCCESS);
}

// ── Upcalls from BleNetDevice / BleBBManager ─────────────────────────────

void
BleHciController::OnConnectionEstablished (Ptr<BleLinkManager> lm,
                                           Mac16Address peer)
{
  NS_LOG_FUNCTION (this << peer);
  uint16_t handle = AllocHandle ();
  m_handleToLm[handle]          = lm;
  m_addrToHandle[AddrStr (peer)] = handle;
  m_pendingConnect               = false;

  HciLeConnectionCompleteParams evt{};
  evt.status           = HCI_SUCCESS;
  evt.connectionHandle = handle;
  evt.role             = (lm->GetExpectedRole () == BleLinkManager::MASTER_ROLE)
                         ? HCI_ROLE_MASTER : HCI_ROLE_SLAVE;
  evt.peerAddressType  = HCI_ADDR_TYPE_PUBLIC;
  uint8_t buf[2];
  peer.CopyTo (buf);
  evt.peerAddress[0]   = buf[0];
  evt.peerAddress[1]   = buf[1];
  evt.connInterval     = static_cast<uint16_t> (
      lm->GetConnInterval ().GetMicroSeconds () / 1250);
  evt.supervisionTimeout = static_cast<uint16_t> (
      lm->GetConnSupervisionTimeout ().GetMilliSeconds () / 10);
  SendLeMetaEvent (HCI_LE_SUBEVENT_CONNECTION_COMPLETE, &evt, sizeof (evt));
}

void
BleHciController::OnLinkDropped (Ptr<BleLinkManager> lm)
{
  NS_LOG_FUNCTION (this);
  for (auto it = m_handleToLm.begin (); it != m_handleToLm.end (); ++it)
    {
      if (it->second == lm)
        {
          uint16_t handle = it->first;
          m_handleToLm.erase (it);
          SendDisconnectionComplete (handle,
                                     HCI_ERROR_CONN_TERM_LOCAL_HOST);
          return;
        }
    }
}

void
BleHciController::OnAclReceived (Ptr<Packet> pkt, Mac16Address src)
{
  NS_LOG_FUNCTION (this << src);

  // ── Strip L2CAP header ────────────────────────────────────────────────
  // The L2CAP B-Frame header (4B) was added by the sender's SendAclData.
  // We remove it here to recover the ATT PDU.
  if (pkt->GetSize () >= 4)
    {
      BleL2capHeader l2capHdr;
      pkt->RemoveHeader (l2capHdr);
      NS_LOG_DEBUG ("L2CAP: len=" << l2capHdr.GetLength ()
                    << " cid=0x" << std::hex << l2capHdr.GetChannelId () << std::dec);
    }

  // ── Strip ATT header ──────────────────────────────────────────────────
  // The ATT header (3B: opcode + handle) was added by SendAclData.
  // We remove it to deliver the raw application payload to the host.
  if (pkt->GetSize () >= 3)
    {
      BleAttHeader attHdr;
      pkt->RemoveHeader (attHdr);
      NS_LOG_DEBUG ("ATT: opcode=0x" << std::hex
                    << static_cast<int> (static_cast<uint8_t> (attHdr.GetOpcode ()))
                    << " handle=0x" << attHdr.GetHandle () << std::dec);
    }

  auto it = m_addrToHandle.find (AddrStr (src));
  uint16_t handle = (it != m_addrToHandle.end ())
                    ? it->second : HCI_HANDLE_INVALID;
  if (m_host)
    m_host->DeliverAclData (handle, pkt);
}

void
BleHciController::SendAclData (uint16_t handle, Ptr<Packet> pkt)
{
  NS_LOG_FUNCTION (this << handle);
  auto it = m_handleToLm.find (handle);
  if (it == m_handleToLm.end ())
    { NS_LOG_WARN ("SendAclData: unknown handle " << handle); return; }
  // Find peer address from the link.
  Ptr<BleLink> link = it->second->GetAssociatedLink ();
  if (!link) return;
  Mac16Address myAddr = m_netDevice->GetAddress16 ();
  Mac16Address peerAddr;
  for (auto bbm : link->GetLinkedDevices ())
    {
      if (bbm && bbm->GetNetDevice () &&
          bbm->GetNetDevice ()->GetAddress16 () != myAddr)
        { peerAddr = bbm->GetNetDevice ()->GetAddress16 (); break; }
    }

  // ── ATT layer (BLE Core Spec Vol 3 Part F §3.4) ───────────────────────
  // Add ATT_WRITE_CMD header: opcode(1B=0x52) + handle(2B).
  // This models a GATT WNR write — no ATT-level response, LL ACK only.
  BleAttHeader attHdr (AttOpcode::WRITE_CMD, m_attHandle);
  pkt->AddHeader (attHdr);

  // ── L2CAP layer (BLE Core Spec Vol 3 Part A §3.1) ────────────────────
  // Add L2CAP B-Frame header: length(2B) + channelId(2B=0x0004 for ATT).
  // Length = size of the L2CAP payload (ATT PDU = ATT header + app payload).
  BleL2capHeader l2capHdr (static_cast<uint16_t> (pkt->GetSize ()), L2CAP_CID_ATT);
  pkt->AddHeader (l2capHdr);

  m_netDevice->SendFrom (pkt, myAddr, peerAddr, 0);
}

void
BleHciController::SetAttHandle (uint16_t handle) { m_attHandle = handle; }
uint16_t BleHciController::GetAttHandle () const  { return m_attHandle; }

void
BleHciController::DeliverLeAdvertisingReport (
    const HciLeAdvertisingReportParams& report)
{
  SendLeMetaEvent (HCI_LE_SUBEVENT_ADVERTISING_REPORT,
                   &report, sizeof (report));
}

} // namespace ns3
