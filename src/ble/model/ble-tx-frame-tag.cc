/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-tx-frame-tag.h"

namespace ns3 {

TypeId
BleTxFrameTag::GetTypeId (void)
{
  static TypeId tid = TypeId ("ns3::BleTxFrameTag")
    .SetParent<Tag> ()
    .SetGroupName ("Ble")
    .AddConstructor<BleTxFrameTag> ();
  return tid;
}

TypeId
BleTxFrameTag::GetInstanceTypeId (void) const
{
  return GetTypeId ();
}

uint32_t
BleTxFrameTag::GetSerializedSize (void) const
{
  return 4;
}

void
BleTxFrameTag::Serialize (TagBuffer i) const
{
  i.WriteU32 (m_frameId);
}

void
BleTxFrameTag::Deserialize (TagBuffer i)
{
  m_frameId = i.ReadU32 ();
}

void
BleTxFrameTag::Print (std::ostream& os) const
{
  os << "BleTxFrame=" << m_frameId;
}

} // namespace ns3
