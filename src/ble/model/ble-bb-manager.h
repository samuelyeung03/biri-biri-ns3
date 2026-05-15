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

      // Returns the staggered TX-window offset for triggerLm (always 0 = slot 0).
      // Called from UpdateConnInterval before the pending update is stored.
      Time ComputeStaggerOffset (Ptr<BleLinkManager> triggerLm, Time newCi);

      // Sets pending CI updates on all other master LMs on this node with
      // staggered offsets (slots 1, 2, …).  CIG-managed and slave LMs skipped.
      // No slave LMs are rescheduled — synchronisation happens via the Instant.
      void CoordinateConnIntervalUpdate (Ptr<BleLinkManager> triggerLm,
                                         Time newCi,
                                         Time staggerStep);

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

    private:
      // CIG state
      bool                m_cigActive    = false;
      Ptr<BleLinkManager> m_cigMasterLm;
      Ptr<BleLinkManager> m_cigSlaveLm;
      Time                m_cigIsoInterval;
      EventId             m_cigTimer;
      EventId             m_cigRetry;
      uint32_t            m_cigBusyMissCount = 0;

      void CigFire ();
      void CigRetry ();
      Ptr<BleNetDevice> m_netDevice;
      std::list<Ptr<BleLinkManager>> m_linkManagers;

      // HCI upcall callbacks
      Callback<void, Ptr<BleLinkManager>, Mac16Address> m_connectionEstablishedCb;
      Callback<void, Ptr<BleLinkManager>>               m_linkDroppedCb;

      // Forwards BleLinkManager::DropLink callback to m_linkDroppedCb.
      void ForwardLinkDrop (Ptr<BleLinkManager> lm);

      // Slot scheduler — one per device, created in constructor.
      Ptr<BleScheduler> m_scheduler;

      // Tracks which slot was assigned to each LM so it can be released on drop.
      struct SlotRecord { uint32_t ciUnits; uint32_t slotOffset; };
      std::unordered_map<BleLinkManager*, SlotRecord> m_slotMap;

      // The LinkManager that has control over the device
      // at this moment
      Ptr<BleLinkManager> m_activeLinkManager;
 };

}

#endif /* BLE_BB_MANAGER_H */

