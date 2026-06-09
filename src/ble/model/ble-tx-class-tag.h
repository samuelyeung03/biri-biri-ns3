/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
//
// BleTxClassTag — packet-attached transmit-class hint for the per-link
// LM queue. Used by the RACAD (H-2026-06-09) hypothesis (Relay Adaptive
// Class-Aware Drop) to mark audio PDUs as priority-class so the relay
// LM drains them ahead of video / bulk PDUs at every connection event,
// and to mark video PDUs so they enter the dedicated video virtual
// queue subject to head-eviction at depth >= videoRelayCap.
//
// Same shape as the AFCD/ARID-validated tag (single-byte class field):
// rides ON the packet (not in the bit-on-air encoding) so the LL-level
// wire format is unchanged. When `BleConfig::relayClassQueue` is false
// (default) the upstream test harness never attaches the tag and the LM
// behaves exactly like the legacy single-FIFO path.
//
// Pass-0 adjudication: this tag is a SIBLING of (a hypothetical) ARID
// `BleTxClassTag` rather than an extension of it, to preserve the
// ARID-validated byte-stable single-byte serialization for any future
// composability work. RACAD adds a separate `BleTxFrameTag` (frame_id)
// in the same hunk; both tags ride together so eviction can locate all
// PDUs belonging to the oldest queued frame_id.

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
    BULK     = 0,  // default — chat / control / ping (legacy FIFO)
    PRIORITY = 1,  // audio — drains first when relayClassQueue=on
    VIDEO    = 2,  // video — eligible for head-eviction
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
