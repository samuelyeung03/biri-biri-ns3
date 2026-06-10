/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#ifndef BLE_TX_CLASS_TAG_H
#define BLE_TX_CLASS_TAG_H

#include <ns3/tag.h>

namespace ns3 {

class BleTxClassTag : public Tag
{
public:
  enum TxClass : uint8_t { BULK = 0, PRIORITY = 1, VIDEO = 2 };

  static TypeId GetTypeId ();
  TypeId GetInstanceTypeId () const override;

  BleTxClassTag () : m_cls(BULK) {}
  explicit BleTxClassTag (TxClass c) : m_cls(c) {}

  TxClass GetTxClass () const { return m_cls; }
  void    SetTxClass (TxClass c) { m_cls = c; }

  uint32_t GetSerializedSize () const override { return 1; }
  void     Serialize   (TagBuffer buf) const override { buf.WriteU8(static_cast<uint8_t>(m_cls)); }
  void     Deserialize (TagBuffer buf) override       { m_cls = static_cast<TxClass>(buf.ReadU8()); }
  void     Print (std::ostream& os) const override    { os << "BleTxClassTag=" << (int)m_cls; }

private:
  TxClass m_cls;
};

} // namespace ns3

#endif /* BLE_TX_CLASS_TAG_H */
