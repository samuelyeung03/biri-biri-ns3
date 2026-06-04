/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
//
// BleTxClassTag — packet-attached transmit-class hint for the per-link
// LM queue. Used by the ARID (Audio Relay Intra-CE Drain) hypothesis
// (H-2026-06-04-ARID, round-4 Class 3 audio-only) to mark audio/control
// PDUs as latency-critical so that BleLinkManager drains them ahead of
// bulk PDUs at every relay LM along the AOMDV forward path inside a
// single connection event.
//
// Same shape as the AFCD-validated tag: rides ON the packet (not in the
// bit-on-air encoding) so the LL-level wire format is unchanged. When
// `BleConfig::relayAudioPriority` is false (default) the upstream test
// harness never attaches the tag and the LM behaves exactly like the
// legacy single-FIFO path (the priority queue stays empty for the entire
// run).

#ifndef BLE_TX_CLASS_TAG_H
#define BLE_TX_CLASS_TAG_H

#include <ns3/tag.h>
#include <ns3/tag-buffer.h>
#include <ns3/type-id.h>
#include <cstdint>
#include <ostream>

namespace ns3 {

class BleTxClassTag : public Tag
{
public:
  enum Class : uint8_t
  {
    BULK     = 0,  // default — video / chat / control (FIFO)
    PRIORITY = 1,  // latency-critical — audio / ping
  };

  BleTxClassTag () : m_class (BULK) {}
  explicit BleTxClassTag (Class c) : m_class (c) {}

  static TypeId GetTypeId (void);
  TypeId GetInstanceTypeId (void) const override;

  uint32_t GetSerializedSize (void) const override;
  void Serialize (TagBuffer i) const override;
  void Deserialize (TagBuffer i) override;
  void Print (std::ostream& os) const override;

  Class GetClass () const { return m_class; }
  void  SetClass (Class c) { m_class = c; }

private:
  Class m_class;
};

} // namespace ns3

#endif /* BLE_TX_CLASS_TAG_H */
