/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-tx-class-tag.h"
#include <ns3/type-id.h>

namespace ns3 {

TypeId
BleTxClassTag::GetTypeId ()
{
  static TypeId tid = TypeId("ns3::BleTxClassTag")
    .SetParent<Tag>()
    .AddConstructor<BleTxClassTag>();
  return tid;
}

TypeId
BleTxClassTag::GetInstanceTypeId () const
{
  return GetTypeId();
}

} // namespace ns3
