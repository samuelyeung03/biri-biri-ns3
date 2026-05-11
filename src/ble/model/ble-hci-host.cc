/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-hci-host.h"
#include "ble-hci-controller.h"
#include <ns3/log.h>
#include <cstring>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleHciHost");
NS_OBJECT_ENSURE_REGISTERED (BleHciHost);

TypeId
BleHciHost::GetTypeId ()
{
  static TypeId tid = TypeId ("ns3::BleHciHost")
    .SetParent<Object> ()
    .AddConstructor<BleHciHost> ();
  return tid;
}

BleHciHost::BleHciHost ()  = default;
BleHciHost::~BleHciHost () = default;

void BleHciHost::SetController (Ptr<BleHciController> ctrl) { m_controller = ctrl; }
Ptr<BleHciController> BleHciHost::GetController () const    { return m_controller; }

// ── Typed command methods ─────────────────────────────────────────────────

void BleHciHost::Reset ()
{ m_controller->SendCommand (HCI_OP_RESET, nullptr, 0); }

void BleHciHost::ReadBdAddr ()
{ m_controller->SendCommand (HCI_OP_READ_BD_ADDR, nullptr, 0); }

void BleHciHost::ReadLocalVersionInfo ()
{ m_controller->SendCommand (HCI_OP_READ_LOCAL_VERSION_INFO, nullptr, 0); }

void BleHciHost::ReadLocalSupportedCommands ()
{ m_controller->SendCommand (HCI_OP_READ_LOCAL_SUPPORTED_COMMANDS, nullptr, 0); }

void BleHciHost::Disconnect (uint16_t handle, uint8_t reason)
{
  HciDisconnectParams p{handle, reason};
  m_controller->SendCommand (HCI_OP_DISCONNECT, &p, sizeof (p));
}

void BleHciHost::LeSetEventMask (const uint8_t mask[8])
{
  HciLeSetEventMaskParams p{};
  std::memcpy (p.leEventMask, mask, 8);
  m_controller->SendCommand (HCI_OP_LE_SET_EVENT_MASK, &p, sizeof (p));
}

void BleHciHost::LeReadBufferSizeV1 ()
{ m_controller->SendCommand (HCI_OP_LE_READ_BUFFER_SIZE_V1, nullptr, 0); }

void BleHciHost::LeSetRandomAddress (const uint8_t addr[6])
{
  HciLeSetRandomAddressParams p{};
  std::memcpy (p.randomAddress, addr, 6);
  m_controller->SendCommand (HCI_OP_LE_SET_RANDOM_ADDRESS, &p, sizeof (p));
}

void BleHciHost::LeSetAdvertisingParameters (const HciLeSetAdvParamsParams& p)
{ m_controller->SendCommand (HCI_OP_LE_SET_ADV_PARAMS, &p, sizeof (p)); }

void BleHciHost::LeSetAdvertisingData (uint8_t len, const uint8_t* data)
{
  HciLeSetAdvDataParams p{};
  p.advDataLength = len;
  if (data) std::memcpy (p.advData, data, len < 31 ? len : 31);
  m_controller->SendCommand (HCI_OP_LE_SET_ADV_DATA, &p, sizeof (p));
}

void BleHciHost::LeSetScanResponseData (uint8_t len, const uint8_t* data)
{
  HciLeSetScanResponseDataParams p{};
  p.scanResponseDataLength = len;
  if (data) std::memcpy (p.scanResponseData, data, len < 31 ? len : 31);
  m_controller->SendCommand (HCI_OP_LE_SET_SCAN_RESPONSE_DATA, &p, sizeof (p));
}

void BleHciHost::LeSetAdvertisingEnable (bool enable)
{
  HciLeSetAdvEnableParams p{static_cast<uint8_t> (enable ? 1 : 0)};
  m_controller->SendCommand (HCI_OP_LE_SET_ADV_ENABLE, &p, sizeof (p));
}

void BleHciHost::LeSetScanParameters (const HciLeSetScanParamsParams& p)
{ m_controller->SendCommand (HCI_OP_LE_SET_SCAN_PARAMS, &p, sizeof (p)); }

void BleHciHost::LeSetScanEnable (bool enable, bool filterDuplicates)
{
  HciLeSetScanEnableParams p{static_cast<uint8_t> (enable ? 1 : 0),
                              static_cast<uint8_t> (filterDuplicates ? 1 : 0)};
  m_controller->SendCommand (HCI_OP_LE_SET_SCAN_ENABLE, &p, sizeof (p));
}

void BleHciHost::LeCreateConnection (const HciLeCreateConnParams& p)
{ m_controller->SendCommand (HCI_OP_LE_CREATE_CONN, &p, sizeof (p)); }

void BleHciHost::LeCreateConnectionCancel ()
{ m_controller->SendCommand (HCI_OP_LE_CREATE_CONN_CANCEL, nullptr, 0); }

void BleHciHost::LeConnectionUpdate (const HciLeConnUpdateParams& p)
{ m_controller->SendCommand (HCI_OP_LE_CONN_UPDATE, &p, sizeof (p)); }

void BleHciHost::LeReadPhy (uint16_t handle)
{
  HciLeReadPhyParams p{handle};
  m_controller->SendCommand (HCI_OP_LE_READ_PHY, &p, sizeof (p));
}

void BleHciHost::LeSetDefaultPhy (uint8_t allPhys, uint8_t txPhys, uint8_t rxPhys)
{
  HciLeSetDefaultPhyParams p{allPhys, txPhys, rxPhys};
  m_controller->SendCommand (HCI_OP_LE_SET_DEFAULT_PHY, &p, sizeof (p));
}

void BleHciHost::LeSetPhy (uint16_t handle, uint8_t allPhys,
                            uint8_t txPhys, uint8_t rxPhys, uint16_t phyOptions)
{
  HciLeSetPhyParams p{handle, allPhys, txPhys, rxPhys, phyOptions};
  m_controller->SendCommand (HCI_OP_LE_SET_PHY, &p, sizeof (p));
}

void BleHciHost::LeSetCigParameters (const HciLeSetCigParamsParams& p)
{ m_controller->SendCommand (HCI_OP_LE_SET_CIG_PARAMS, &p, sizeof (p)); }

void BleHciHost::LeCreateCis (uint8_t cisCount, const HciLeCisEntry* entries)
{
  HciLeCreateCisParams p{};
  p.cisCount = cisCount;
  for (uint8_t i = 0; i < cisCount && i < 31; ++i)
    p.entries[i] = entries[i];
  m_controller->SendCommand (HCI_OP_LE_CREATE_CIS, &p, sizeof (p));
}

void BleHciHost::LeRemoveCig (uint8_t cigId)
{
  HciLeRemoveCigParams p{cigId};
  m_controller->SendCommand (HCI_OP_LE_REMOVE_CIG, &p, sizeof (p));
}

void BleHciHost::LeAcceptCisRequest (uint16_t cisHandle)
{
  HciLeAcceptCisRequestParams p{cisHandle};
  m_controller->SendCommand (HCI_OP_LE_ACCEPT_CIS_REQUEST, &p, sizeof (p));
}

void BleHciHost::LeRejectCisRequest (uint16_t cisHandle, uint8_t reason)
{
  HciLeRejectCisRequestParams p{cisHandle, reason};
  m_controller->SendCommand (HCI_OP_LE_REJECT_CIS_REQUEST, &p, sizeof (p));
}

void BleHciHost::LeSetupIsoDataPath (const HciLeSetupIsoDataPathParams& p)
{ m_controller->SendCommand (HCI_OP_LE_SETUP_ISO_DATA_PATH, &p, sizeof (p)); }

void BleHciHost::LeRemoveIsoDataPath (uint16_t handle, uint8_t dir)
{
  HciLeRemoveIsoDataPathParams p{handle, dir};
  m_controller->SendCommand (HCI_OP_LE_REMOVE_ISO_DATA_PATH, &p, sizeof (p));
}

void BleHciHost::SendAclData (uint16_t handle, Ptr<Packet> pkt)
{ m_controller->SendAclData (handle, pkt); }

// ── Event delivery ────────────────────────────────────────────────────────

void
BleHciHost::DeliverEvent (uint8_t eventCode, const void* params, size_t len)
{
  NS_LOG_FUNCTION (this << (int)eventCode);
  switch (eventCode)
    {
    case HCI_EVT_DISCONNECTION_COMPLETE:
      if (m_onDisconnComplete && len >= sizeof (HciDisconnectionCompleteParams))
        m_onDisconnComplete (*reinterpret_cast<const HciDisconnectionCompleteParams*> (params));
      break;
    case HCI_EVT_COMMAND_COMPLETE:
      if (m_onCmdComplete && len >= 4)
        {
          const uint8_t* b = reinterpret_cast<const uint8_t*> (params);
          uint16_t op = static_cast<uint16_t> (b[1] | (b[2] << 8));
          m_onCmdComplete (op, b[3]);
        }
      break;
    case HCI_EVT_LE_META:
      if (len < 1) break;
      {
        uint8_t sub = reinterpret_cast<const uint8_t*> (params)[0];
        const void* body = reinterpret_cast<const uint8_t*> (params) + 1;
        size_t bodyLen   = len - 1;
        switch (sub)
          {
          case HCI_LE_SUBEVENT_CONNECTION_COMPLETE:
            if (m_onConnComplete && bodyLen >= sizeof (HciLeConnectionCompleteParams))
              m_onConnComplete (*reinterpret_cast<const HciLeConnectionCompleteParams*> (body));
            break;
          case HCI_LE_SUBEVENT_ADVERTISING_REPORT:
            if (m_onAdvReport && bodyLen >= sizeof (HciLeAdvertisingReportParams))
              m_onAdvReport (*reinterpret_cast<const HciLeAdvertisingReportParams*> (body));
            break;
          case HCI_LE_SUBEVENT_CONNECTION_UPDATE_COMPLETE:
            if (m_onConnUpdate && bodyLen >= sizeof (HciLeConnectionUpdateCompleteParams))
              m_onConnUpdate (*reinterpret_cast<const HciLeConnectionUpdateCompleteParams*> (body));
            break;
          case HCI_LE_SUBEVENT_PHY_UPDATE_COMPLETE:
            if (m_onPhyUpdate && bodyLen >= sizeof (HciLePhyUpdateCompleteParams))
              m_onPhyUpdate (*reinterpret_cast<const HciLePhyUpdateCompleteParams*> (body));
            break;
          case HCI_LE_SUBEVENT_CIS_ESTABLISHED:
            if (m_onCisEstablished && bodyLen >= sizeof (HciLeCisEstablishedParams))
              m_onCisEstablished (*reinterpret_cast<const HciLeCisEstablishedParams*> (body));
            break;
          case HCI_LE_SUBEVENT_CIS_REQUEST:
            if (m_onCisRequest && bodyLen >= sizeof (HciLeCisRequestParams))
              m_onCisRequest (*reinterpret_cast<const HciLeCisRequestParams*> (body));
            break;
          default:
            NS_LOG_INFO ("BleHciHost: unhandled LE meta subevent 0x"
                         << std::hex << (int)sub);
            break;
          }
      }
      break;
    default:
      NS_LOG_INFO ("BleHciHost: unhandled event 0x" << std::hex << (int)eventCode);
      break;
    }
}

void
BleHciHost::DeliverAclData (uint16_t handle, Ptr<Packet> pkt)
{
  if (m_onAclData)
    m_onAclData (handle, pkt);
}

} // namespace ns3
