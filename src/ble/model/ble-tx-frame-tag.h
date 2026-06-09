/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
//
// BleTxFrameTag — packet-attached frame identifier for video SDUs under
// the RACAD (H-2026-06-09) Relay Adaptive Class-Aware Drop mechanism.
//
// Sibling of `BleTxClassTag`. Carries a 32-bit `frame_id` so that when
// a relay LM's video virtual queue reaches `videoRelayCap` PDUs and a
// new video PDU arrives, the LM can locate ALL queued PDUs belonging
// to the OLDEST queued frame_id and evict them as a group (frame-grain
// eviction; partial frames at the destination are un-decodable so
// dropping the whole frame at the first saturated relay is preferable
// to wasting downstream bandwidth on un-decodable fragments).
//
// At V200 (architect-brief regime; SDU ≈ 200 B + headers < MAX_FRAG_DATA
// = 240 B) the L2CAP frag path is not taken and frame-grain == PDU-grain.
// At V300+ the SDU exceeds MAX_FRAG_DATA and the BB manager fragments
// the SDU into multiple PDUs; the BleBBManager fragmentation loop
// re-stamps both `BleTxClassTag` and `BleTxFrameTag` onto every fragPkt
// so all fragments of one frame share the same frame_id. This is the
// frag-loop dual-tag re-stamp invariant called out in Pass-0 watch-item
// 4.
//
// Sibling rather than extension of `BleTxClassTag` to preserve the
// ARID-validated single-byte BleTxClassTag serialization (project-scoped
// invariant per `findings/H-2026-06-04-ARID.md`).

#ifndef BLE_TX_FRAME_TAG_H
#define BLE_TX_FRAME_TAG_H

#include <ns3/tag.h>
#include <ns3/tag-buffer.h>
#include <ns3/type-id.h>
#include <cstdint>
#include <ostream>

namespace ns3 {

class BleTxFrameTag : public Tag
{
public:
  BleTxFrameTag () : m_frameId (0) {}
  explicit BleTxFrameTag (uint32_t frameId) : m_frameId (frameId) {}

  static TypeId GetTypeId (void);
  TypeId GetInstanceTypeId (void) const override;

  uint32_t GetSerializedSize (void) const override;
  void Serialize (TagBuffer i) const override;
  void Deserialize (TagBuffer i) override;
  void Print (std::ostream& os) const override;

  uint32_t GetFrameId () const { return m_frameId; }
  void     SetFrameId (uint32_t f) { m_frameId = f; }

private:
  uint32_t m_frameId;
};

} // namespace ns3

#endif /* BLE_TX_FRAME_TAG_H */
