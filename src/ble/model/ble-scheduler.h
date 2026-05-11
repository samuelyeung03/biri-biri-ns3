/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleScheduler — per-device slot scheduler for BLE connection events.
 *
 * Assigns non-overlapping TX window slots to links sharing the same
 * connection interval.  Priority is inferred from CI:
 *   CI ≤ 20 ms  (≤16 units)  → AUDIO      — tight slots
 *   CI 21–499 ms (17–399 u)  → HOT_STANDBY — 5 ms window
 *   CI ≥ 500 ms (≥400 units) → BACKGROUND  — 5 ms window
 */
#ifndef BLE_SCHEDULER_H
#define BLE_SCHEDULER_H

#include <ns3/object.h>
#include <cstdint>
#include <set>
#include <unordered_map>

namespace ns3 {

enum class LinkPriority { AUDIO, HOT_STANDBY, BACKGROUND };

struct SlotAssignment {
  uint32_t slotOffset; //!< 0-based slot index
  uint32_t txWindowUs; //!< TX window size in µs
  uint32_t maxSlots;   //!< total slots in this CI group
};

/**
 * \ingroup ble
 * \brief Per-device BLE connection-event slot scheduler.
 *
 * One instance lives inside each BleBBManager.  When a new link is
 * created, AssignSlot() finds the first unoccupied slot for the given
 * CI and returns the correct txWindowOffset and txWindowSize.  When a
 * link drops, ReleaseSlot() frees the slot for reuse.
 */
class BleScheduler : public Object
{
public:
  static TypeId GetTypeId ();

  BleScheduler ();
  ~BleScheduler () override;

  // Infer priority from CI in 1.25 ms units.
  static LinkPriority InferPriority (uint32_t ciUnits);

  // Number of non-overlapping slots for a given CI and priority.
  static uint32_t MaxSlots (uint32_t ciUnits, LinkPriority priority);

  // TX window size (µs) for a given CI and priority.
  static uint32_t TxWindowUs (uint32_t ciUnits, LinkPriority priority);

  // Find the first free slot, mark it occupied, and return the assignment.
  // If all slots are full, returns slot 0 with a warning.
  SlotAssignment AssignSlot (uint32_t ciUnits);

  // Release a previously assigned slot.
  void ReleaseSlot (uint32_t ciUnits, uint32_t slotOffset);

  // Clear all state (call between simulation runs).
  void Reset ();

private:
  // ciUnits → set of occupied slot indices
  std::unordered_map<uint32_t, std::set<uint32_t>> m_occupiedSlots;
  // Counter for generating unique slot-map keys for non-audio links.
  // Member (not static) so Reset() clears it between simulation runs.
  uint32_t m_bgCounter{0};
};

} // namespace ns3

#endif // BLE_SCHEDULER_H
