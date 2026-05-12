/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-att-header.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleAttHeader");
NS_OBJECT_ENSURE_REGISTERED (BleAttHeader);

TypeId
BleAttHeader::GetTypeId ()
{
  static TypeId tid = TypeId ("ns3::BleAttHeader")
    .SetParent<Header> ()
    .AddConstructor<BleAttHeader> ();
  return tid;
}

BleAttHeader::BleAttHeader ()
  : m_opcode (static_cast<uint8_t> (AttOpcode::WRITE_CMD)),
    m_handle (0x0001)
{}

BleAttHeader::BleAttHeader (AttOpcode opcode, uint16_t handle)
  : m_opcode (static_cast<uint8_t> (opcode)),
    m_handle (handle)
{}

AttOpcode BleAttHeader::GetOpcode () const { return static_cast<AttOpcode> (m_opcode); }
uint16_t  BleAttHeader::GetHandle () const { return m_handle; }
void BleAttHeader::SetOpcode (AttOpcode op) { m_opcode = static_cast<uint8_t> (op); }
void BleAttHeader::SetHandle (uint16_t h)   { m_handle = h; }

TypeId BleAttHeader::GetInstanceTypeId () const { return GetTypeId (); }

void
BleAttHeader::Print (std::ostream& os) const
{
  os << "ATT opcode=0x" << std::hex << static_cast<int> (m_opcode)
     << " handle=0x" << m_handle << std::dec;
}

uint32_t
BleAttHeader::GetSerializedSize () const
{
  return 3; // opcode(1) + handle(2)
}

void
BleAttHeader::Serialize (Buffer::Iterator i) const
{
  i.WriteU8 (m_opcode);
  i.WriteHtolsbU16 (m_handle);  // ATT uses little-endian handles
}

uint32_t
BleAttHeader::Deserialize (Buffer::Iterator i)
{
  m_opcode = i.ReadU8 ();
  m_handle = i.ReadLsbtohU16 ();
  return 3;
}

} // namespace ns3
