/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2018 KULeuven 
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 * Author: Stijn Geysen <stijn.geysen@student.kuleuven.be>
 */


#ifndef BLE_BB_MANAGER_H
#define BLE_BB_MANAGER_H

// Includes
#include <ns3/callback.h>
#include <ns3/traced-callback.h>
#include <ns3/object.h>
#include <ns3/ble-phy.h>
#include <ns3/ble-link-manager.h>
#include <ns3/ble-scheduler.h>

#include <ns3/generic-phy.h>

#include <ns3/ptr.h>
#include <ns3/pointer.h>
#include <ns3/packet.h>
#include <ns3/simulator.h>
#include <unordered_map>
#include <vector>

#include <ns3/constants.h>

namespace ns3 {

  // Classes

  template <typename Item> class DropTailQueue;
  class QueueItem;
  class BleLinkController;
  class BleLink;
  class BleNetDevice;

/** 
 * \ingroup ble
 * \brief Implementation for the broadbandmanager of the BLE protocol
 * This implements the following features:
 *
 */
  class BleBBManager : public Object
  {
    public:

      BleBBManager ();
      BleBBManager (Ptr<BleNetDevice> bleNetDevice);
      ~BleBBManager ();
      void DoDispose (void);

      static TypeId GetTypeId (void);

      BlePhy::State GetPhyState ();

      Ptr<BlePhy> GetPhy ();
      Ptr<BleLinkController> GetLinkController ();
      Ptr<BleNetDevice> GetNetDevice ();
      void SetNetDevice (Ptr<BleNetDevice> netDevice);
      void SetPhy (Ptr<BlePhy> phy);
      Ptr<DropTailQueue<QueueItem>> GetQueue (void);

      Ptr<Packet> GetCurrentPacket();
      void SetCurrentPacket(Ptr<Packet> packet);

      // Add a link to the list of links that can be associated
      // to this device
      void AddLinkManager(Ptr<BleLinkManager> linkManager);
      void RemoveLinkManager(Ptr<BleLinkManager> linkManager);
      Ptr<BleLink> CreateLink(Ptr<BleBBManager> otherBBManager, 
          BleLinkManager::Role myRole);
      Ptr<BleLink> CreateLinkScheduled(Ptr<BleBBManager> otherBBManager, 
          BleLinkManager::Role myRole, bool scheduled, 
          uint32_t nbTxWindowOffset, uint32_t nbConnectionInterval);
      
      // Create a link with multiple nodes. this device will be the master
      Ptr<BleLink> CreateLinkScheduledMultipleNodes(
          std::list<Ptr<BleBBManager>> otherBBManagers, bool scheduled, 
          uint32_t nbTxWindowOffset, uint32_t nbConnectionInterval, 
          bool collAvoid);

      // Check if a specific link exists
      bool LinkExists (Ptr<BleLink> link);
      bool LinkManagerExists (Ptr<BleLinkManager> linkManager);

      // Check if a link to a device with a specific address exists
      bool LinkExists (Mac16Address address);
      // Get link to a specific address.
      Ptr<BleLink> GetLink (Mac16Address address);
      Ptr<BleLinkManager> GetLinkManager (Mac16Address address);

      uint32_t CountLinks ();

      // Iterate all link managers (both master and slave roles).
      const std::list<Ptr<BleLinkManager>>& GetAllLinkManagers () const
      { return m_linkManagers; }

      // Returns the minimum time remaining before any MASTER-role link manager
      // (other than `exclude`) fires its next connection event.  Returns
      // Time::Max() when there are no other master LMs, or when the next CE
      // already lies in the past (shouldn't normally happen).
      Time GetMinTimeUntilNextMasterCe (Ptr<BleLinkManager> exclude);

      // Returns the minimum time until any non-CIG MASTER-role link manager fires
      // its next CE.  Used by adaptive CIG windowing to decide narrow vs wide.
      Time GetMinTimeUntilNextNonCigCe ();

      // Returns the staggered TX-window offset for triggerLm (always 0 = slot 0).
      // Called from UpdateConnInterval before the pending update is stored.
      Time ComputeStaggerOffset (Ptr<BleLinkManager> triggerLm, Time newCi);

      // Sets pending CI updates on all other master LMs on this node with
      // staggered offsets (slots 1, 2, …).  CIG-managed and slave LMs skipped.
      // No slave LMs are rescheduled — synchronisation happens via the Instant.
      void CoordinateConnIntervalUpdate (Ptr<BleLinkManager> triggerLm,
                                         Time newCi,
                                         Time staggerStep);

      // Reduce CI on a SINGLE link without touching other links' CIs.
      // Finds a free TX-window offset within newCi that avoids overlap with
      // other links' CEs on this node.  Models real BLE controller behaviour
      // where each connection can have an independent CI.
      void UpdateSingleLinkCI (Ptr<BleLinkManager> targetLm, Time newCi);

      void TryAgain();

      // ── HCI upcall callbacks ──────────────────────────────────────────
      // Fired after CreateLinkScheduled completes (both LMs ready).
      void SetConnectionEstablishedCallback (
          Callback<void, Ptr<BleLinkManager>, Mac16Address> cb);
      // Fired when a link is dropped (supervision timeout or explicit disconnect).
      void SetLinkDroppedCallback (
          Callback<void, Ptr<BleLinkManager>> cb);

      // Access the slot scheduler (e.g. for tests or diagnostics).
      Ptr<BleScheduler> GetScheduler () const;

      /*
       * Checks if there is a new item in the netdevice queue qnd
       * forwards this item to the right LinkManager's queue.
       */
      void HandlePacket ();

      /*
       * The link manager that has control over the phy device at the moment
       * this is necessary so we could reply using the right parameters / 
       * window etc.
       */
      void SetActiveLinkManager(Ptr<BleLinkManager> lm);
      Ptr<BleLinkManager> GetActiveLinkManager();

      // ---------------------------------------------------------------
      // CIG scheduler — models BLE CIS by running a dedicated periodic
      // timer on ISO_Interval that is completely independent of all GATT
      // m_nextWindow timers.  The timer fires StartTransmitWindow on the
      // registered CIS LM; if the radio is busy it retries as soon as the
      // current CE ends (EndTransmitWindow clears m_activeLinkManager to
      // nullptr, which is the hook we poll).  GATT timers are never
      // touched.
      // ---------------------------------------------------------------

      // Register the LM pair for this hop and start the CIG on anchorTime.
      // anchorTime is the absolute time of the first sub-event; subsequent
      // fires occur every isoInterval.
      void StartCig (Ptr<BleLinkManager> masterLm,
                     Ptr<BleLinkManager> slaveLm,
                     Time anchorTime,
                     Time isoInterval);

      // Stop and discard the CIG for this node (called on path teardown).
      void StopCig ();

      bool HasCig () const { return m_cigActive; }

      // Number of times CigFire found the radio busy and had to defer.
      // Useful for diagnosing background-GATT phase collisions with CIS.
      uint32_t GetCigBusyMissCount () const { return m_cigBusyMissCount; }

      // Returns the absolute time of the next CIG fire for the given LM.
      // Used by GetNextCeAnchor() on CIG-managed LMs to surface anchor
      // timing that AVS/AAS source-pacing can synchronize to.
      // Returns Time(0) if the LM is not in any CIG entry.
      Time GetNextCigFireTime (const BleLinkManager* lm) const;

      // ---------------------------------------------------------------
      // Superframe scheduler — time-partitions the radio into a
      // maintenance window (non-path links, 1 CE each) followed by a
      // data window (path links at fast CI with pipeline stagger).
      // Mutually exclusive with CIG mode.
      // ---------------------------------------------------------------

      struct SfPathLink {
        Ptr<BleLinkManager> masterLm;
        Ptr<BleLinkManager> slaveLm;
      };

      void StartSuperframe (
          const std::vector<SfPathLink>& pathLinks,
          const std::vector<Ptr<BleLinkManager>>& maintLms,
          uint32_t hopIndex,
          Time sfPeriod,
          Time maintDuration,
          Time pathCi);

      void StopSuperframe ();

      bool HasSuperframe () const { return m_sfActive; }

      uint32_t GetSfPathCeCount  () const { return m_sfPathCeCount; }
      uint32_t GetSfPathSkipCount() const { return m_sfPathSkipCount; }
      uint32_t GetSfMaintCeCount () const { return m_sfMaintCeCount; }

      // ── BG-COALESCE ─────────────────────────────────────────────────────
      // Set by BleNode after UpgradePathToCis. 0 = disabled (legacy).
      void SetBgCoalesceM (uint32_t m) { m_bgCoalesceM = m; }
      void SetFrameAlignPdus (uint32_t p) { m_frameAlignPdus = p; }
      void SetQueueWiden (bool v) { m_queueWiden = v; }
      uint32_t GetBgMaintCount () const { return m_bgMaintCount; }

      // ── TRIGGER-FORWARD ────────────────────────────────────────────────
      // Enable event-driven relay forwarding. When a CIG-managed slave LM
      // on this BBM finishes its inbound CE, immediately trigger outbound
      // CIG entries that have pending data.
      void SetTriggerForward (bool v) { m_triggerForward = v; }

      // Called by BleLinkManager::EndTransmitWindow when a CIG-managed slave
      // finishes its CE. Flushes device queue and, if triggerForward is enabled,
      // triggers any outbound CIG entry with pending data.
      void NotifyCeComplete (Ptr<BleLinkManager> slaveLm);

      // Process-global aggregate counter (survives Simulator::Destroy).
      inline static uint32_t s_bgMaintTotal = 0;
      inline static uint32_t s_cigNarrowTotal = 0;  // adaptive CIG: fires that chose narrow window
      inline static uint32_t s_cigWideTotal   = 0;  // adaptive CIG: fires that chose wide window
      inline static uint32_t s_queueWidenTotal = 0; // QUEUE-WIDEN: fires that widened due to queue depth
      inline static uint32_t s_triggerForwardFires = 0; // TRIGGER-FORWARD: successful triggers
      inline static uint32_t s_triggerForwardBusy  = 0; // TRIGGER-FORWARD: skipped (radio busy)
      inline static uint32_t s_triggerForwardEmpty = 0; // TRIGGER-FORWARD: skipped (no pending data)

    private:
      // CIG state — supports multiple link pairs per BBM (relay nodes)
      struct CigEntry {
        Ptr<BleLinkManager> masterLm;
        Ptr<BleLinkManager> slaveLm;
        Time                isoInterval;
        EventId             timer;
        EventId             retry;
      };
      bool                    m_cigActive    = false;
      std::vector<CigEntry>   m_cigEntries;
      uint32_t                m_cigBusyMissCount = 0;

      // BG-COALESCE state
      uint32_t m_bgCoalesceM    = 0;   // 0=disabled; M>0 → every M-th fire is maintenance
      uint32_t m_frameAlignPdus = 1;   // PDUs/CE needed by source; widen only when > 1
      bool     m_queueWiden     = false; // QUEUE-WIDEN: also widen when LM queue depth >= 2
      uint32_t m_cigFireCount   = 0;   // global fire counter across all entries
      uint32_t m_bgMaintCount   = 0;   // telemetry: number of maintenance fires
      void BgMaintenanceFire ();

      // TRIGGER-FORWARD state
      bool     m_triggerForward = false;
      void TriggerForwardFire (size_t idx);

      // Legacy single-CIG members kept for API compat
      Ptr<BleLinkManager> m_cigMasterLm;
      Ptr<BleLinkManager> m_cigSlaveLm;
      Time                m_cigIsoInterval;
      EventId             m_cigTimer;
      EventId             m_cigRetry;

      void CigFire ();
      void CigRetry ();
      void CigFireEntry (size_t idx);
      void CigRetryEntry (size_t idx);

      // ── Superframe state ──────────────────────────────────────────────
      bool m_sfActive = false;
      Time m_sfPeriod;
      Time m_sfMaintDuration;
      Time m_sfPathCi;
      uint32_t m_sfHopIndex = 0;
      EventId m_sfTimer;        // fires every superframe period
      EventId m_sfDataTimer;    // fires at maint→data transition
      EventId m_sfPathTimer;    // fires every pathCi within data window
      uint32_t m_sfPathSubCount = 0;

      std::vector<SfPathLink> m_sfPathPairs;
      std::vector<Ptr<BleLinkManager>> m_sfMaintLms;

      uint32_t m_sfPathCeCount   = 0;
      uint32_t m_sfPathSkipCount = 0;
      uint32_t m_sfMaintCeCount  = 0;

      void SfStart ();
      void SfMaintSlotFire (uint32_t idx);
      void SfDataWindowStart ();
      void SfPathSubEvent ();
      void SfPathLmFire (uint32_t idx);
      Ptr<BleNetDevice> m_netDevice;
      std::list<Ptr<BleLinkManager>> m_linkManagers;

      // HCI upcall callbacks
      Callback<void, Ptr<BleLinkManager>, Mac16Address> m_connectionEstablishedCb;
      Callback<void, Ptr<BleLinkManager>>               m_linkDroppedCb;

      // Forwards BleLinkManager::DropLink callback to m_linkDroppedCb.
      void ForwardLinkDrop (Ptr<BleLinkManager> lm);

      // Slot scheduler — one per device, created in constructor.
      Ptr<BleScheduler> m_scheduler;

      uint8_t m_nextFragId = 0; // rolling fragment ID for L2CAP fragmentation

      // Tracks which slot was assigned to each LM so it can be released on drop.
      struct SlotRecord { uint32_t ciUnits; uint32_t slotOffset; };
      std::unordered_map<BleLinkManager*, SlotRecord> m_slotMap;

      // The LinkManager that has control over the device
      // at this moment
      Ptr<BleLinkManager> m_activeLinkManager;
 };

}

#endif /* BLE_BB_MANAGER_H */

