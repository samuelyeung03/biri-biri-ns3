/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-scheduler.h"
#include <ns3/log.h>
#include <algorithm>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("BleScheduler");
NS_OBJECT_ENSURE_REGISTERED (BleScheduler);

TypeId
BleScheduler::GetTypeId ()
{
  static TypeId tid = TypeId ("ns3::BleScheduler")
    .SetParent<Object> ()
    .AddConstructor<BleScheduler> ();
  return tid;
}

BleScheduler::BleScheduler ()  = default;
BleScheduler::~BleScheduler () = default;

LinkPriority
BleScheduler::InferPriority (uint32_t ciUnits)
{
  if (ciUnits <= 16)  return LinkPriority::AUDIO;
  if (ciUnits <= 399) return LinkPriority::HOT_STANDBY;
  return LinkPriority::BACKGROUND;
}

uint32_t
BleScheduler::MaxSlots (uint32_t ciUnits, LinkPriority priority)
{
  if (priority == LinkPriority::AUDIO)
    {
      // Each slot is at least 1.25 ms (one BLE time unit).
      // Maximum slots = CI / 1.25ms, clamped to [1, 8].
      return std::max (1u, std::min (ciUnits, 8u));
    }
  // HOT_STANDBY and BACKGROUND: each link gets its own CI group key
  // (we append a unique counter to ciUnits in AssignSlot so they never
  // share a slot map entry).  maxSlots = 1 means slot 0 is always free.
  return 1u;
}

uint32_t
BleScheduler::TxWindowUs (uint32_t ciUnits, LinkPriority priority)
{
  if (priority == LinkPriority::AUDIO)
    {
      uint32_t ci_us   = ciUnits * 1250u;
      uint32_t slots   = MaxSlots (ciUnits, priority);
      // Round down to nearest 1.25 ms boundary.
      uint32_t raw     = ci_us / slots;
      return (raw / 1250u) * 1250u;
    }
  return 5000u; // 5 ms default for non-audio links
}

SlotAssignment
BleScheduler::AssignSlot (uint32_t ciUnits)
{
  LinkPriority priority = InferPriority (ciUnits);
  uint32_t     maxS     = MaxSlots  (ciUnits, priority);
  uint32_t     winUs    = TxWindowUs (ciUnits, priority);

  // For non-audio links, use a unique key so each link gets its own
  // slot-0 entry and never conflicts with other non-audio links.
  uint32_t mapKey = ciUnits;
  if (priority != LinkPriority::AUDIO)
    {
      // Append a per-instance counter to make the key unique per link.
      // Using a member variable (not static) so Reset() clears it.
      mapKey = (ciUnits << 16) | (++m_bgCounter & 0xFFFFu);
    }

  auto& occupied = m_occupiedSlots[mapKey];
  for (uint32_t slot = 0; slot < maxS; ++slot)
    {
      if (occupied.find (slot) == occupied.end ())
        {
          occupied.insert (slot);
          NS_LOG_INFO ("BleScheduler: CI=" << ciUnits
                       << " priority=" << static_cast<int> (priority)
                       << " assigned slot=" << slot
                       << " window=" << winUs << "us"
                       << " maxSlots=" << maxS);
          return {slot, winUs, maxS};
        }
    }

  // All slots full — warn and return slot 0 (links will overlap).
  NS_LOG_WARN ("BleScheduler: CI=" << ciUnits
               << " all " << maxS << " slots occupied — assigning slot 0 (overlap)");
  occupied.insert (0);
  return {0, winUs, maxS};
}

void
BleScheduler::ReleaseSlot (uint32_t ciUnits, uint32_t slotOffset)
{
  // Try exact key first (audio), then scan for matching CI prefix (non-audio).
  auto it = m_occupiedSlots.find (ciUnits);
  if (it != m_occupiedSlots.end ())
    {
      it->second.erase (slotOffset);
      if (it->second.empty ())
        m_occupiedSlots.erase (it);
      return;
    }
  // Non-audio: scan for any key whose upper 16 bits match ciUnits.
  for (auto jt = m_occupiedSlots.begin (); jt != m_occupiedSlots.end (); )
    {
      if ((jt->first >> 16) == ciUnits)
        {
          jt->second.erase (slotOffset);
          if (jt->second.empty ())
            jt = m_occupiedSlots.erase (jt);
          else
            ++jt;
          return;
        }
      else ++jt;
    }
}

void
BleScheduler::Reset ()
{
  m_occupiedSlots.clear ();
  m_bgCounter = 0;
}

} // namespace ns3
