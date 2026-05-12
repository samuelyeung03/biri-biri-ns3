/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-l2cap-header.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleL2capHeader");
NS_OBJECT_ENSURE_REGISTERED (BleL2capHeader);

TypeId
BleL2capHeader::GetTypeId ()
{
  static TypeId tid = TypeId ("ns3::BleL2capHeader")
    .SetParent<Header> ()
    .AddConstructor<BleL2capHeader> ();
  return tid;
}

BleL2capHeader::BleL2capHeader ()
  : m_length (0), m_channelId (L2CAP_CID_ATT)
{}

BleL2capHeader::BleL2capHeader (uint16_t length, uint16_t channelId)
  : m_length (length), m_channelId (channelId)
{}

uint16_t BleL2capHeader::GetLength ()    const { return m_length; }
uint16_t BleL2capHeader::GetChannelId () const { return m_channelId; }
void BleL2capHeader::SetLength    (uint16_t l) { m_length    = l; }
void BleL2capHeader::SetChannelId (uint16_t c) { m_channelId = c; }

TypeId BleL2capHeader::GetInstanceTypeId () const { return GetTypeId (); }

void
BleL2capHeader::Print (std::ostream& os) const
{
  os << "L2CAP len=" << m_length
     << " cid=0x" << std::hex << m_channelId << std::dec;
}

uint32_t
BleL2capHeader::GetSerializedSize () const
{
  return 4; // length(2) + channelId(2)
}

void
BleL2capHeader::Serialize (Buffer::Iterator i) const
{
  i.WriteHtolsbU16 (m_length);     // little-endian per L2CAP spec
  i.WriteHtolsbU16 (m_channelId);
}

uint32_t
BleL2capHeader::Deserialize (Buffer::Iterator i)
{
  m_length    = i.ReadLsbtohU16 ();
  m_channelId = i.ReadLsbtohU16 ();
  return 4;
}

} // namespace ns3
