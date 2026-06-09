/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-tx-class-tag.h"

namespace ns3 {

TypeId
BleTxClassTag::GetTypeId (void)
{
  static TypeId tid = TypeId ("ns3::BleTxClassTag")
    .SetParent<Tag> ()
    .SetGroupName ("Ble")
    .AddConstructor<BleTxClassTag> ();
  return tid;
}

TypeId
BleTxClassTag::GetInstanceTypeId (void) const
{
  return GetTypeId ();
}

uint32_t
BleTxClassTag::GetSerializedSize (void) const
{
  return 1;
}

void
BleTxClassTag::Serialize (TagBuffer i) const
{
  i.WriteU8 (static_cast<uint8_t> (m_class));
}

void
BleTxClassTag::Deserialize (TagBuffer i)
{
  m_class = static_cast<Class> (i.ReadU8 ());
}

void
BleTxClassTag::Print (std::ostream& os) const
{
  const char* name = "?";
  switch (m_class) {
    case PRIORITY: name = "PRIORITY"; break;
    case VIDEO:    name = "VIDEO";    break;
    case BULK:     name = "BULK";     break;
  }
  os << "BleTxClass=" << name;
}

} // namespace ns3
