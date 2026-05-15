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


#include "ble-bb-manager.h"
#include "ble-scheduler.h"
#include <ns3/ble-net-device.h>
#include <ns3/ble-phy.h>
#include <ns3/ble-link-controller.h>
#include <ns3/ble-link.h>
#include <ns3/ble-mac-header.h>
#include <ns3/simulator.h>
#include <ns3/drop-tail-queue.h>
#include <ns3/queue-item.h>
#include "ns3/log.h"
#include <cstdlib>

#include <ns3/multi-model-spectrum-channel.h>

namespace ns3 {

namespace {
bool
BleDiagEnabled ()
{
  static const bool enabled = (std::getenv ("BLE_DIAG") != nullptr);
  return enabled;
}
}

  NS_LOG_COMPONENT_DEFINE ("BleBBManager");
  
  NS_OBJECT_ENSURE_REGISTERED (BleBBManager);

  TypeId
    BleBBManager::GetTypeId (void)
    {
      static TypeId tid = TypeId ("ns3::BleBBManager")
        .SetParent<Object> ()
        .AddConstructor<BleBBManager> ()
        .AddAttribute ("BleNetDevice",
            "The Net Device of this device.",
            PointerValue (),
            MakePointerAccessor (&BleBBManager::m_netDevice),
            MakePointerChecker<Object> ())
        // Add attributes and tracesources
        ;
      return tid;
    }

  BleBBManager::BleBBManager ()
  {
    NS_LOG_FUNCTION (this);
    m_scheduler = CreateObject<BleScheduler> ();
  }

  BleBBManager::~BleBBManager ()
  {
    NS_LOG_FUNCTION (this);
  }

  void
    BleBBManager::DoDispose ()
    {
      NS_LOG_FUNCTION (this);
    }

  BleBBManager::BleBBManager (Ptr<BleNetDevice> bleNetDevice)
  {
    NS_LOG_FUNCTION (this);

    m_netDevice = bleNetDevice;
  }

/**********************
 * GETTERS AND SETTER *
 **********************/

  BlePhy::State
    BleBBManager::GetPhyState()
    {
      NS_LOG_FUNCTION (this);
      return this->GetPhy()->GetState();
    }

  Ptr<BlePhy>
    BleBBManager::GetPhy () 
    {
      NS_LOG_FUNCTION (this);
      return this->GetNetDevice()->GetPhy();
    }

  Ptr<DropTailQueue<QueueItem>>
    BleBBManager::GetQueue (void)
    {
      NS_LOG_FUNCTION (this);
      return this->GetNetDevice()->GetQueue();
    }

  Ptr<BleLinkController>
    BleBBManager::GetLinkController()
    {
      NS_LOG_FUNCTION (this);
      return this->GetNetDevice()->GetLinkController();
    }

  Ptr<Packet>
    BleBBManager::GetCurrentPacket()
    {
      return this->GetLinkController()->GetCurrentPacket();
    }

  void
    BleBBManager::SetCurrentPacket(Ptr<Packet> packet)
    {
      NS_LOG_FUNCTION (this);
      this->GetLinkController()->SetCurrentPacket(packet);
    }

  void
    BleBBManager::SetActiveLinkManager (Ptr<BleLinkManager> lm)
    {
      if (lm == nullptr)
        NS_ASSERT (this->GetPhyState() == BlePhy::State::IDLE);
      else
        NS_ASSERT (this->m_activeLinkManager == nullptr);
      this->m_activeLinkManager = lm;
    }

  Ptr<BleLinkManager>
    BleBBManager::GetActiveLinkManager ()
    {
      return m_activeLinkManager;
    }

 /******************************
  * END OF GETTERS AND SETTERS *
  ******************************/

  void
    BleBBManager::RemoveLinkManager(Ptr<BleLinkManager> lm)
    {
      NS_LOG_FUNCTION (this);
      // If this LM is currently the active one, clear the active pointer first.
      if (GetActiveLinkManager() == lm)
        SetActiveLinkManager(0);
      m_linkManagers.remove(lm);
    }

    void
    BleBBManager::AddLinkManager(Ptr<BleLinkManager> linkManager)
    {
      NS_LOG_FUNCTION (this << linkManager);
      NS_ASSERT (linkManager->GetAssociatedLink() != nullptr);
      if (linkManager->GetAssociatedLink()->GetMaster() == nullptr) 
      {
        // Link has no master set, this BBManager becomes master
        linkManager->GetAssociatedLink()->
          SetMaster(Ptr<BleBBManager>(this));
      }

      if (! LinkManagerExists(linkManager))
      {
        m_linkManagers.push_back(linkManager);
      }
      else
      {
        NS_LOG_WARN ("LinkManager already exists in this baseband manager");
      }
    }
  
  Ptr<BleLink> 
    BleBBManager::CreateLinkScheduledMultipleNodes(
        std::list<Ptr<BleBBManager>> otherBBManagers, bool scheduled, 
        uint32_t nbTxWindowOffset, uint32_t nbConnectionInterval, 
        bool collAvoid)
    {
      NS_LOG_FUNCTION (this);
      // Channel map setup

      // Multiple nodes ==> advertising channels 37, 38, 39
      std::vector<uint8_t> chmap;
      for (int i=37; i< 40; i++)
      {
        chmap.push_back(i);
      }
      uint8_t hopIncr = 1;

      // Manage my LinkManager
      Ptr<BleLinkManager> myLinkManager = CreateObject<BleLinkManager> ();
      NS_ASSERT (myLinkManager->GetQueue() != nullptr);

      myLinkManager->SetBBManager(Ptr<BleBBManager> (this));
      myLinkManager->SetUsedChannels((chmap));
      myLinkManager->SetHopIncrement (hopIncr);

      
      std::vector<Ptr<BleLinkManager>> otherLinkManagers;
      // Manage the other LinkManagers
      for (auto bbm : otherBBManagers)
      {
        Ptr<BleLinkManager> otherLinkManager = CreateObject<BleLinkManager> ();
        otherLinkManager->SetBBManager(bbm);
        otherLinkManager->SetUsedChannels((chmap));
        otherLinkManager->SetHopIncrement (hopIncr);
        otherLinkManagers.push_back (otherLinkManager);
      }
      
      myLinkManager->SetupLink(otherLinkManagers, scheduled, nbTxWindowOffset, 
          nbConnectionInterval, collAvoid); 
      
      this->AddLinkManager(myLinkManager);
      uint32_t it = 0;
      for (auto bbm : otherBBManagers)
      {
        bbm->AddLinkManager(otherLinkManagers.at(it));
        it++;
      }
      return myLinkManager->GetAssociatedLink();
    }

  Ptr<BleLink> 
    BleBBManager::CreateLinkScheduled(Ptr<BleBBManager> otherBBManager,
        BleLinkManager::Role myRole, bool scheduled, uint32_t nbTxWindowOffset, 
        uint32_t nbConnectionInterval)
    {
      NS_LOG_FUNCTION (this);

      // Create a link manager and let the link manager
      // set up the link
      Ptr<BleLinkManager> myLinkManager = CreateObject<BleLinkManager> ();
      Ptr<BleLinkManager> otherLinkManager = CreateObject<BleLinkManager> ();

      NS_ASSERT (myLinkManager->GetQueue() != nullptr);

      myLinkManager->SetBBManager(Ptr<BleBBManager> (this));
      otherLinkManager->SetBBManager(otherBBManager);

      // BLE spec Vol 6 Part B §4.5.8: data channels are [0,36] (37 channels).
      // Use all 37 channels for maximum frequency diversity.
      Ptr<UniformRandomVariable> randT = CreateObject<UniformRandomVariable> ();
      int mapSize = 37;
      std::vector<uint8_t> chmap;
      for (int i = 0; i < mapSize; i++)
        chmap.push_back (static_cast<uint8_t> (i)); // all 37 data channels

      // Hop increment must be random in [5, 16] per spec §4.5.8.2.
      Ptr<UniformRandomVariable> hopRand = CreateObject<UniformRandomVariable> ();
      uint8_t hopIncr = static_cast<uint8_t> (hopRand->GetInteger (5, 16));

      myLinkManager->SetUsedChannels((chmap));
      otherLinkManager->SetUsedChannels((chmap));
      myLinkManager->SetHopIncrement (hopIncr);
      otherLinkManager->SetHopIncrement (hopIncr);

      myLinkManager->SetupLink(myRole, otherLinkManager, scheduled,
          nbTxWindowOffset, nbConnectionInterval);

      // ── Scheduler: assign a non-overlapping slot ──────────────────────
      // Override the approximate offset that SetupLink computed with the
      // correct slot-step value from the scheduler.
      if (nbConnectionInterval > 0 && m_scheduler)
        {
          SlotAssignment sa = m_scheduler->AssignSlot (nbConnectionInterval);
          Time offset = MicroSeconds (
              static_cast<uint64_t> (sa.slotOffset) * sa.txWindowUs);
          Time window = MicroSeconds (sa.txWindowUs);
          myLinkManager->SetTransmitWindowOffset (offset);
          myLinkManager->SetTransmitWindowSize   (window);
          otherLinkManager->SetTransmitWindowOffset (offset);
          otherLinkManager->SetTransmitWindowSize   (window);
          // Record so ForwardLinkDrop can release the slot.
          m_slotMap[PeekPointer (myLinkManager)] =
              {nbConnectionInterval, sa.slotOffset};
          NS_LOG_INFO ("BleScheduler assigned slot=" << sa.slotOffset
                       << " window=" << sa.txWindowUs << "us"
                       << " for CI=" << nbConnectionInterval);
        }

      this->AddLinkManager(myLinkManager);
      otherBBManager->AddLinkManager(otherLinkManager);

      // Fire HCI connection-established callbacks on both sides.
      if (!m_connectionEstablishedCb.IsNull ())
        {
          Mac16Address peerAddr =
              otherBBManager->GetNetDevice ()->GetAddress16 ();
          m_connectionEstablishedCb (myLinkManager, peerAddr);
        }
      if (!otherBBManager->m_connectionEstablishedCb.IsNull ())
        {
          Mac16Address myAddr = this->GetNetDevice ()->GetAddress16 ();
          otherBBManager->m_connectionEstablishedCb (otherLinkManager, myAddr);
        }
      // Register link-drop forwarders.
      myLinkManager->SetLinkDropCallback (
          MakeCallback (&BleBBManager::ForwardLinkDrop, this));
      otherLinkManager->SetLinkDropCallback (
          MakeCallback (&BleBBManager::ForwardLinkDrop, otherBBManager));

      return myLinkManager->GetAssociatedLink();
    }

 
  Ptr<BleLink> 
    BleBBManager::CreateLink(Ptr<BleBBManager> otherBBManager,
        BleLinkManager::Role myRole)
    {
      NS_LOG_FUNCTION (this);

      // Create a link manager and let the link manager
      // set up the link
      Ptr<BleLinkManager> myLinkManager = CreateObject<BleLinkManager> ();
      Ptr<BleLinkManager> otherLinkManager = CreateObject<BleLinkManager> ();

      NS_ASSERT (myLinkManager->GetQueue() != nullptr);

      myLinkManager->SetBBManager(Ptr<BleBBManager> (this));
      otherLinkManager->SetBBManager(otherBBManager);

      // All 37 data channels [0,36]; hop increment random [5,16] per spec.
      std::vector<uint8_t> chmap;
      for (int i = 0; i < 37; i++)
        chmap.push_back (static_cast<uint8_t> (i));
      Ptr<UniformRandomVariable> hopRand = CreateObject<UniformRandomVariable> ();
      uint8_t hopIncr = static_cast<uint8_t> (hopRand->GetInteger (5, 16));

      myLinkManager->SetUsedChannels((chmap));
      otherLinkManager->SetUsedChannels((chmap));
      myLinkManager->SetHopIncrement (hopIncr);
      otherLinkManager->SetHopIncrement (hopIncr);

      myLinkManager->SetupLink(myRole, otherLinkManager, false, 0, 0); 

      this->AddLinkManager(myLinkManager);
      otherBBManager->AddLinkManager(otherLinkManager);
      
      return myLinkManager->GetAssociatedLink();
    }

  bool
    BleBBManager::LinkManagerExists (Ptr<BleLinkManager> linkManager)
    {
      NS_LOG_FUNCTION (this);
      std::list<Ptr<BleLinkManager>>::iterator it;
      for (it = m_linkManagers.begin(); it != m_linkManagers.end(); ++it)
      {
        if (*it == linkManager) 
        {
          return true;
        }
      }
      return false;
    }

  Time
    BleBBManager::GetMinTimeUntilNextMasterCe (Ptr<BleLinkManager> exclude)
    {
      Time now = Simulator::Now ();
      Time minRemaining = Time::Max ();
      for (auto& lm : m_linkManagers)
      {
        if (lm == exclude) continue;
        if (lm->GetExpectedRole () != BleLinkManager::MASTER_ROLE) continue;
        // The next CE fires at lastWindowStart + connInterval.
        // GetLastTransmitWindowTime() returns Time::Min() if no CE has fired yet.
        Time lastWin = lm->GetLastTransmitWindowTime ();
        if (lastWin == Time::Min ()) continue;  // this LM hasn't started yet
        Time nextCe = lastWin + lm->GetConnInterval ();
        Time remaining = nextCe - now;
        if (remaining > Seconds (0) && remaining < minRemaining)
          minRemaining = remaining;
      }
      return minRemaining;
    }

  Time
    BleBBManager::ComputeStaggerOffset (Ptr<BleLinkManager> triggerLm,
                                        Time newCi)
    {
      NS_LOG_FUNCTION (this << triggerLm);
      // triggerLm always gets slot 0 (offset = 0).
      // The step is newCI / (numMasters + 1), mirroring the nRF SDC scheduler
      // which divides the CI period evenly among all connections.
      (void)newCi;
      return MicroSeconds (0);
    }

  void
    BleBBManager::CoordinateConnIntervalUpdate (Ptr<BleLinkManager> triggerLm,
                                                Time newCi,
                                                Time /* staggerStep */)
    {
      NS_LOG_FUNCTION (this << triggerLm << newCi);

      // Count non-CIG master LMs (including triggerLm) to compute slot step.
      // Real nRF SDC: step = newCI / (numConnections + 1).
      int numMasters = 0;
      for (auto& lm : m_linkManagers)
        {
          if (lm->IsCigManaged ())                                      continue;
          if (lm->GetExpectedRole () != BleLinkManager::MASTER_ROLE)    continue;
          ++numMasters;
        }

      if (numMasters <= 1) return;  // only triggerLm — nothing to stagger

      // step = newCI / (numMasters + 1), rounded down to 1250µs boundary.
      int64_t newCiUs  = newCi.GetMicroSeconds ();
      int64_t stepUs   = (newCiUs / (numMasters + 1) / 1250) * 1250;
      if (stepUs < 1250) stepUs = 1250;  // minimum 1 BLE slot

      int i = 1;
      for (auto& lm : m_linkManagers)
        {
          if (lm == triggerLm)                                          continue;
          if (lm->IsCigManaged ())                                      continue;
          if (lm->GetExpectedRole () != BleLinkManager::MASTER_ROLE)    continue;

          // Slot i: offset = i * step.  Apply at Instant = counter + 2.
          Time     offset  = MicroSeconds (i * stepUs);
          uint16_t instant = static_cast<uint16_t> (lm->GetConnEventCounter () + 2);
          lm->SetPendingUpdate (instant, newCi, offset);
          ++i;
        }
      // Slave LMs are NOT touched here — they receive their own UpdateConnInterval
      // via the HCI path (UpdatePeerLinkCI) with offset = 0 (slot 0 on slave node).
    }

  bool
    BleBBManager::LinkExists (Ptr<BleLink> link)
    {
      NS_LOG_FUNCTION (this);
      std::list<Ptr<BleLinkManager>>::iterator it;
      for (it = m_linkManagers.begin(); it != m_linkManagers.end(); ++it)
      {
        Ptr<BleLinkManager> lm = *it;
        NS_ASSERT(lm->GetAssociatedLink() != nullptr);
        NS_ASSERT(link != nullptr);
        if (lm->GetAssociatedLink() == link) 
        {
          return true;
        }
      }
      return false;
    }


  Ptr<BleNetDevice>
    BleBBManager::GetNetDevice()
    {
      return m_netDevice;
    }

  void
    BleBBManager::SetNetDevice(Ptr<BleNetDevice> netDevice)
    {
      NS_LOG_FUNCTION (this);
      m_netDevice = netDevice;
    }

  void
    BleBBManager::SetPhy (Ptr<BlePhy> phy)
    {
      NS_LOG_FUNCTION (this);
      this->GetNetDevice()->SetPhy(phy);
    }

  bool
    BleBBManager::LinkExists (Mac16Address address)
    {
      NS_LOG_FUNCTION (this);
      std::list<Ptr<BleLinkManager>>::iterator it;
      for (it = m_linkManagers.begin(); it != m_linkManagers.end(); ++it)
      {
        std::list<Ptr<BleBBManager>>::iterator it2;
        Ptr<BleLinkManager> lm = *it;
        Ptr<BleLink> temp = lm->GetAssociatedLink();
        if (temp->GetLinkType() == BleLink::LinkType::BROADCAST 
            && address == Mac16Address("FF:FF"))
          return true;
        std::list<Ptr<BleBBManager>> all_devices = temp->GetLinkedDevices();
        for (it2 = all_devices.begin(); it2 != all_devices.end(); ++it2)
        {
          Ptr<BleBBManager> bbm = *it2;
          NS_ASSERT(bbm != nullptr);
          Ptr<BleNetDevice> nd = bbm->GetNetDevice ();
          NS_ASSERT(nd != nullptr);
          if (nd->GetAddress16() == address 
              && temp->GetLinkType() != BleLink::LinkType::BROADCAST) 
          {
            return true;
          }
        }
      }
      return false;
    }
  
  
  Ptr<BleLinkManager>
    BleBBManager::GetLinkManager (Mac16Address address)
    {
      NS_LOG_FUNCTION (this);
      std::list<Ptr<BleLinkManager>>::iterator it;
      for (it = m_linkManagers.begin(); it != m_linkManagers.end(); ++it)
      {
        std::list<Ptr<BleBBManager>>::iterator it2;
        Ptr<BleLinkManager> lm = *it;
        Ptr<BleLink> temp = lm->GetAssociatedLink();
        if (temp->GetLinkType() == BleLink::LinkType::BROADCAST 
            && address == Mac16Address("FF:FF"))
          return lm;
        std::list<Ptr<BleBBManager>> all_devices = temp->GetLinkedDevices();
        for (it2 = all_devices.begin(); it2 != all_devices.end(); ++it2)
        {
          Ptr<BleBBManager> bbm = *it2;
          NS_ASSERT(bbm != nullptr);
          Ptr<BleNetDevice> nd = bbm->GetNetDevice ();
          NS_ASSERT(nd != nullptr);
          if (nd->GetAddress16() == address
              && temp->GetLinkType() != BleLink::LinkType::BROADCAST)
          {
            return lm;
          }
        }
      }
      NS_LOG_WARN ("There is no link to a device with address " << address);
      return nullptr;
    }
  

  Ptr<BleLink>
    BleBBManager::GetLink (Mac16Address address)
    {
      NS_LOG_FUNCTION (this);
      std::list<Ptr<BleLinkManager>>::iterator it;
      for (it = m_linkManagers.begin(); it != m_linkManagers.end(); ++it)
      {
        std::list<Ptr<BleBBManager>>::iterator it2;
        Ptr<BleLinkManager> lm = *it;
        Ptr<BleLink> temp = lm->GetAssociatedLink();
        if (temp->GetLinkType() == BleLink::LinkType::BROADCAST 
            && address == Mac16Address("FF:FF"))
          return temp;
        std::list<Ptr<BleBBManager>> all_devices = temp->GetLinkedDevices();
        for (it2 = all_devices.begin(); it2 != all_devices.end(); ++it2)
        {
          Ptr<BleBBManager> bbm = *it2;
          NS_ASSERT(bbm != nullptr);
          Ptr<BleNetDevice> nd = bbm->GetNetDevice ();
          NS_ASSERT(nd != nullptr);
          if (nd->GetAddress16() == address 
              && temp->GetLinkType() != BleLink::LinkType::BROADCAST) 
          {
            return temp;
          }
        }
      }
      NS_LOG_WARN ("There is no link to a device with address " << address);
      Ptr<BleLink> link = CreateObject<BleLink> ();
      return link;
    }
  
  
  uint32_t
    BleBBManager::CountLinks()
    {
      return m_linkManagers.size();
    }

  void
    BleBBManager::SetConnectionEstablishedCallback (
        Callback<void, Ptr<BleLinkManager>, Mac16Address> cb)
    {
      m_connectionEstablishedCb = cb;
    }

  void
    BleBBManager::SetLinkDroppedCallback (
        Callback<void, Ptr<BleLinkManager>> cb)
    {
      m_linkDroppedCb = cb;
    }

   void
    BleBBManager::TryAgain()
    {
      HandlePacket();
    }

  // ---------------------------------------------------------------
  // CIG scheduler implementation
  // ---------------------------------------------------------------

  void
    BleBBManager::StartCig (Ptr<BleLinkManager> masterLm,
                            Ptr<BleLinkManager> slaveLm,
                            Time anchorTime,
                            Time isoInterval)
    {
      NS_LOG_FUNCTION (this << anchorTime << isoInterval);
      StopCig ();
      m_cigBusyMissCount = 0;   // reset per-CIG diagnostic counter
      m_cigActive        = true;
      m_cigMasterLm    = masterLm;
      m_cigSlaveLm     = slaveLm;
      m_cigIsoInterval = isoInterval;

      // Suppress self-rescheduling on both LMs so only the CIG timer drives them.
      masterLm->SetCigManaged (true);
      slaveLm->SetCigManaged  (true);

      NS_LOG_DEBUG ("CIG_START t=" << Simulator::Now ().GetSeconds ()
          << "s  masterBBM=" << this
          << "  masterLM=" << masterLm
          << "  slaveLM="  << slaveLm
          << "  masterCigMgd=" << masterLm->IsCigManaged ()
          << "  slaveCigMgd="  << slaveLm->IsCigManaged ());

      Time delay = anchorTime - Simulator::Now ();
      if (delay < Time (0)) delay = Time (0);
      m_cigTimer = Simulator::Schedule (delay, &BleBBManager::CigFire, this);
    }

  void
    BleBBManager::StopCig ()
    {
      m_cigTimer.Cancel ();
      m_cigRetry.Cancel ();
      if (m_cigMasterLm) m_cigMasterLm->SetCigManaged (false);
      if (m_cigSlaveLm)  m_cigSlaveLm->SetCigManaged  (false);
      m_cigActive   = false;
      m_cigMasterLm = nullptr;
      m_cigSlaveLm  = nullptr;
    }

  // Called every ISO_Interval.  Attempt to fire the CIS sub-event now;
  // if the radio is busy, schedule a retry poll every 200 µs until it clears.
  void
    BleBBManager::CigFire ()
    {
      NS_LOG_FUNCTION (this);
      if (!m_cigActive) return;

      // Schedule the next periodic anchor point unconditionally — this is
      // the "always fires" guarantee, completely independent of GATT timers.
      m_cigTimer = Simulator::Schedule (m_cigIsoInterval,
                                        &BleBBManager::CigFire, this);

      // Both radios must be free before firing.  Checking only the master side
      // (this BBM) is insufficient: if the slave node is mid-GATT-CE when the
      // CIG fires, slaveLm->StartTransmitWindow skips (m_cigManaged no-op) but
      // masterLm fires and sends — with nobody listening on the other end.
      bool masterBusy = (GetActiveLinkManager () != nullptr);
      bool slaveBusy  = (m_cigSlaveLm->GetBBManager()->GetActiveLinkManager() != nullptr);

      if (!masterBusy && !slaveBusy) {
        // Both radios free — fire the CIS sub-event.  Slave prepares for
        // reception first (via ScheduleNow inside StartTransmitWindow),
        // then master sends.
        if (!m_cigMasterLm->GetQueue()->IsEmpty()
            || !m_cigSlaveLm->GetQueue()->IsEmpty())
        {
          NS_LOG_DEBUG ("CIG_FIRE t=" << Simulator::Now ().GetSeconds ()
              << "s  mN=" << m_cigMasterLm->GetBBManager()->GetNetDevice()->GetNode()->GetId()
              << "  sN=" << m_cigSlaveLm->GetBBManager()->GetNetDevice()->GetNode()->GetId()
              << "  mQ=" << (m_cigMasterLm->GetQueue()->IsEmpty() ? 0 : 1)
              << "  sQ=" << (m_cigSlaveLm->GetQueue()->IsEmpty() ? 0 : 1));
        }
        m_cigSlaveLm->StartTransmitWindow ();
        m_cigMasterLm->StartTransmitWindow ();
      } else {
        // One or both radios busy with a GATT CE.  Poll every 200 µs until
        // both are free.  We do NOT call StartTransmitWindow in the busy path.
        m_cigBusyMissCount++;  // diagnostic: count phase collisions
        m_cigRetry.Cancel ();
        m_cigRetry = Simulator::Schedule (MicroSeconds (200),
                                          &BleBBManager::CigRetry, this);
      }
    }

  void
    BleBBManager::CigRetry ()
    {
      NS_LOG_FUNCTION (this);
      if (!m_cigActive) return;

      bool masterBusy = (GetActiveLinkManager () != nullptr);
      bool slaveBusy  = (m_cigSlaveLm->GetBBManager()->GetActiveLinkManager() != nullptr);

      if (!masterBusy && !slaveBusy) {
        m_cigSlaveLm->StartTransmitWindow ();
        m_cigMasterLm->StartTransmitWindow ();
      } else {
        // Still busy — retry in another 200 µs.
        m_cigRetry = Simulator::Schedule (MicroSeconds (200),
                                          &BleBBManager::CigRetry, this);
      }
    }

   void
     BleBBManager::HandlePacket()
     {
       NS_LOG_FUNCTION (this);
       while (this->GetNetDevice()->GetQueue()->IsEmpty () == false)
       {
         NS_LOG_INFO ("Queue is not empty");
         Ptr<QueueItem> item = this->GetNetDevice()->GetQueue()->Dequeue ();
         NS_ASSERT (item);
         Ptr<Packet> packet = item->GetPacket ();
        
         // Check dest address in header and get a link to the address
         BleMacHeader macheader;
         packet->PeekHeader(macheader);
         Mac16Address destAddr = macheader.GetDestAddr();
         NS_LOG_DEBUG ("BB_PKT t=" << Simulator::Now ().GetSeconds ()
             << "s node=" << this->GetNetDevice()->GetNode()->GetId()
             << " dst=" << destAddr);
         if (BleDiagEnabled ())
         {
           NS_LOG_UNCOND ("BLE_DIAG BB_DEQUEUE t=" << Simulator::Now ().GetSeconds ()
             << " node=" << this->GetNetDevice ()->GetNode ()->GetId ()
             << " src=" << macheader.GetSrcAddr ()
             << " dst=" << destAddr
             << " size=" << packet->GetSize ());
         }
         NS_LOG_INFO ("Destination addr of current packet: " << destAddr); 
         bool linkExists = LinkExists (destAddr);
         if (!linkExists)
         {
           NS_LOG_ERROR (" No link exists to destination address " << destAddr);
           if (BleDiagEnabled ())
           {
             NS_LOG_UNCOND ("BLE_DIAG BB_DROP_NO_LINK t=" << Simulator::Now ().GetSeconds ()
               << " node=" << this->GetNetDevice ()->GetNode ()->GetId ()
               << " dst=" << destAddr);
           }
          // (if time allows: implement:) setup a link to the destination address
          NS_ASSERT(linkExists);
         }
         else
         {
           NS_LOG_INFO (" Link to destination of current packet exists ");
           Ptr<BleLinkManager> activeLinkManager = GetLinkManager (destAddr);
           if (activeLinkManager == nullptr)
             {
               NS_LOG_ERROR ("GetLinkManager returned nullptr for " << destAddr
                             << " — dropping packet");
               continue;
             }
           bool enqOk = activeLinkManager->GetQueue ()->Enqueue (item);
           NS_LOG_DEBUG ("BB_TO_LM t=" << Simulator::Now ().GetSeconds ()
               << "s node=" << this->GetNetDevice()->GetNode()->GetId()
               << " dst=" << destAddr
               << " cigManaged=" << activeLinkManager->IsCigManaged ()
               << " enqOk=" << enqOk);
           if (BleDiagEnabled ())
           {
             NS_LOG_UNCOND ("BLE_DIAG BB_TO_LM t=" << Simulator::Now ().GetSeconds ()
               << " node=" << this->GetNetDevice ()->GetNode ()->GetId ()
               << " dst=" << destAddr
               << " lmQueue=" << activeLinkManager->GetQueue ()->GetCurrentSize ());
           }
           
         }
       } // Queue was not empty
       NS_LOG_INFO( "Queue is empty");
     }

  void
    BleBBManager::ForwardLinkDrop (Ptr<BleLinkManager> lm)
    {
      // Release the scheduler slot for this link.
      if (m_scheduler)
        {
          auto it = m_slotMap.find (PeekPointer (lm));
          if (it != m_slotMap.end ())
            {
              m_scheduler->ReleaseSlot (it->second.ciUnits, it->second.slotOffset);
              m_slotMap.erase (it);
            }
        }
      if (!m_linkDroppedCb.IsNull ())
        m_linkDroppedCb (lm);
    }

  Ptr<BleScheduler>
    BleBBManager::GetScheduler () const
    {
      return m_scheduler;
    }

 }

