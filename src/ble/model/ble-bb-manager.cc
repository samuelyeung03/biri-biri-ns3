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
#include "ble-tx-class-tag.h"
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
      {
        if (this->GetPhyState() != BlePhy::State::IDLE)
          this->GetPhy()->ChangeState(BlePhy::State::IDLE);
      }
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
    BleBBManager::GetMinTimeUntilNextNonCigCe ()
    {
      Time now = Simulator::Now ();
      Time minRemaining = Time::Max ();
      for (auto& lm : m_linkManagers)
      {
        if (lm->IsCigManaged ()) continue;
        if (lm->GetExpectedRole () != BleLinkManager::MASTER_ROLE) continue;
        Time lastWin = lm->GetLastTransmitWindowTime ();
        if (lastWin == Time::Min ()) continue;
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

      // Count non-CIG master LMs at the SAME CI to compute slot step.
      // PATH-BUDGET-ISOLATE: bg masters at a different CI (e.g. 150ms) must
      // not dilute the budget of path masters at 7.5ms.
      int numMasters = 0;
      for (auto& lm : m_linkManagers)
        {
          if (lm->IsCigManaged ())                                      continue;
          if (lm->GetExpectedRole () != BleLinkManager::MASTER_ROLE)    continue;
          if (lm != triggerLm && lm->GetConnInterval () != newCi)       continue;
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
          if (lm->GetConnInterval () != newCi)                          continue;

          // Slot i: offset = i * step.  Apply at Instant = counter + 2.
          Time     offset  = MicroSeconds (i * stepUs);
          uint16_t instant = static_cast<uint16_t> (lm->GetConnEventCounter () + 2);
          lm->SetPendingUpdate (instant, newCi, offset);
          ++i;
        }
      // Slave LMs are NOT touched here — they receive their own UpdateConnInterval
      // via the HCI path (UpdatePeerLinkCI) with offset = 0 (slot 0 on slave node).
    }

  void
    BleBBManager::UpdateSingleLinkCI (Ptr<BleLinkManager> targetLm, Time newCi)
    {
      NS_LOG_FUNCTION (this << targetLm << newCi);

      Time txWin = targetLm->GetTransmitWindowSize ();
      Time guard = MicroSeconds (1250);
      Time needed = txWin + guard;
      int64_t newCiUs = newCi.GetMicroSeconds ();

      // Collect busy intervals within one period of newCi.
      // Each other master LM occupies [offset, offset + txWin] modulo newCi.
      struct Busy { int64_t startUs; int64_t endUs; };
      std::vector<Busy> busy;

      for (auto& lm : m_linkManagers)
        {
          if (lm == targetLm) continue;
          if (lm->IsCigManaged ()) continue;

          int64_t otherOffUs = lm->GetTransmitWindowOffset ().GetMicroSeconds ();
          int64_t otherCiUs  = lm->GetConnInterval ().GetMicroSeconds ();
          int64_t otherWinUs = lm->GetTransmitWindowSize ().GetMicroSeconds ();

          if (otherCiUs <= 0) otherCiUs = newCiUs;
          for (int64_t t = otherOffUs % newCiUs; t < newCiUs; t += otherCiUs)
            {
              busy.push_back ({t, t + otherWinUs + 1250});
            }
        }

      // Sort busy intervals and find the first gap >= needed.
      std::sort (busy.begin (), busy.end (),
                 [](const Busy& a, const Busy& b) { return a.startUs < b.startUs; });

      int64_t candidateUs = 0;
      for (const auto& b : busy)
        {
          if (b.startUs - candidateUs >= needed.GetMicroSeconds ())
            break;  // found a gap
          if (b.endUs > candidateUs)
            candidateUs = b.endUs;
        }
      // Check trailing gap
      if (newCiUs - candidateUs < needed.GetMicroSeconds ())
        candidateUs = 0;  // fallback: use offset 0 (accept possible overlap)

      Time offset = MicroSeconds (candidateUs);
      uint16_t instant = static_cast<uint16_t> (targetLm->GetConnEventCounter () + 2);
      targetLm->SetPendingUpdate (instant, newCi, offset);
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
      m_cigActive = true;

      masterLm->SetCigManaged (true);
      slaveLm->SetCigManaged  (true);

      size_t idx = m_cigEntries.size ();
      CigEntry entry;
      entry.masterLm    = masterLm;
      entry.slaveLm     = slaveLm;
      entry.isoInterval = isoInterval;

      Time delay = anchorTime - Simulator::Now ();
      if (delay < Time (0)) delay = Time (0);
      entry.timer = Simulator::Schedule (delay, &BleBBManager::CigFireEntry, this, idx);

      m_cigEntries.push_back (entry);

      // Keep legacy members pointing to last entry for HasCig/GetCigBusyMissCount
      m_cigMasterLm    = masterLm;
      m_cigSlaveLm     = slaveLm;
      m_cigIsoInterval = isoInterval;
    }

  void
    BleBBManager::StopCig ()
    {
      for (auto& e : m_cigEntries) {
        e.timer.Cancel ();
        e.retry.Cancel ();
        if (e.masterLm) e.masterLm->SetCigManaged (false);
        if (e.slaveLm)  e.slaveLm->SetCigManaged  (false);
      }
      m_cigEntries.clear ();
      m_cigActive   = false;
      m_cigMasterLm = nullptr;
      m_cigSlaveLm  = nullptr;
      m_cigBusyMissCount = 0;
      m_cigFireCount     = 0;
      m_bgMaintCount     = 0;
    }

  void
    BleBBManager::CigFireEntry (size_t idx)
    {
      NS_LOG_FUNCTION (this << idx);
      if (!m_cigActive || idx >= m_cigEntries.size ()) return;

      auto& e = m_cigEntries[idx];

      // Schedule next fire unconditionally (CIG stays active even on maintenance)
      e.timer = Simulator::Schedule (e.isoInterval, &BleBBManager::CigFireEntry, this, idx);

      // Adaptive CIG windowing: when bgCoalesceM > 0, choose narrow or wide
      // cisWindow based on proximity of the next non-CIG master CE.
      // Narrow (ciUs/2 - 250) leaves room for bg; wide (ciUs - 250) maximizes PDU drain.
      // Only widen when multi-PDU/CE is needed (frameAlignPdus > 1); at single-PDU
      // rates (e.g., V175) narrow is sufficient and avoids wasting airtime.
      // QUEUE-WIDEN: also widen when relay queue depth >= 2 (post-flush).
      m_cigFireCount++;
      if (m_bgCoalesceM > 0 && (m_frameAlignPdus > 1 || m_queueWiden)) {
        uint64_t ciUs = static_cast<uint64_t>(e.isoInterval.GetMicroSeconds ());
        Time wideWindow  = MicroSeconds (ciUs - 250);
        Time narrowWindow = MicroSeconds (ciUs / 2 - 250);
        // Default to narrow; will upgrade after flush if queue depth warrants it.
        e.masterLm->SetTransmitWindowSize (narrowWindow);
        e.slaveLm->SetTransmitWindowSize (narrowWindow);
        s_cigNarrowTotal++;
      }

      // Flush pending relay packets so they're in LM queues before CE fires
      HandlePacket();
      if (e.slaveLm)
        e.slaveLm->GetBBManager()->HandlePacket();

      // QUEUE-WIDEN + ADAPTIVE-CIG-WINDOW: post-flush window decision.
      // Upgrade to wide if (a) multi-PDU source OR queue depth >= 2, AND
      // (b) no background CE is imminent within wide window duration.
      if (m_bgCoalesceM > 0 && (m_frameAlignPdus > 1 || m_queueWiden)) {
        uint64_t ciUs = static_cast<uint64_t>(e.isoInterval.GetMicroSeconds ());
        Time wideWindow  = MicroSeconds (ciUs - 250);
        Time narrowWindow = MicroSeconds (ciUs / 2 - 250);
        bool needWide = (m_frameAlignPdus > 1);
        if (!needWide && m_queueWiden) {
          uint32_t qDepth = e.masterLm->HasPendingData()
            ? (e.masterLm->GetQueue()->GetNPackets()
               + (e.masterLm->AnyQueueNonEmpty() ? 1 : 0))
            : 0;
          needWide = (qDepth >= 2);
        }
        if (needWide) {
          Time nextBg = GetMinTimeUntilNextNonCigCe ();
          if (nextBg > wideWindow) {
            e.masterLm->SetTransmitWindowSize (wideWindow);
            e.slaveLm->SetTransmitWindowSize (wideWindow);
            s_cigNarrowTotal--;
            s_cigWideTotal++;
            s_queueWidenTotal++;
          }
        }
      }

      // PKT_TRACE: log queue depth at CIG fire (after flush)
      if (BleLinkManager::s_pktTrace) {
        uint32_t masterNode = this->GetNetDevice()->GetNode()->GetId();
        uint32_t masterQ = e.masterLm->GetQueue()->GetNPackets();
        uint32_t slaveQ  = e.slaveLm->GetQueue()->GetNPackets();
        uint32_t devQ    = this->GetNetDevice()->GetQueue()->GetNPackets();
        uint32_t slaveDevQ = e.slaveLm->GetBBManager()->GetNetDevice()->GetQueue()->GetNPackets();
        std::cout << "[CIG_FIRE] t=" << Simulator::Now().GetMicroSeconds()
                  << " node=" << masterNode
                  << " master_lm_q=" << masterQ
                  << " slave_lm_q=" << slaveQ
                  << " dev_q=" << devQ
                  << " slave_dev_q=" << slaveDevQ
                  << "\n";
      }

      // Preempt any active CE on master side so this CIG fire can proceed.
      Ptr<BleLinkManager> masterActive = GetActiveLinkManager ();
      if (masterActive != nullptr) {
        masterActive->ForceEndTransmitWindow ();
      }
      // Preempt any active CE on slave side.
      Ptr<BleLinkManager> slaveActive = e.slaveLm->GetBBManager()->GetActiveLinkManager ();
      if (slaveActive != nullptr) {
        slaveActive->ForceEndTransmitWindow ();
      }

      bool masterBusy = (GetActiveLinkManager () != nullptr);
      bool slaveBusy  = (e.slaveLm->GetBBManager()->GetActiveLinkManager() != nullptr);

      if (!masterBusy && !slaveBusy) {
        if (BleLinkManager::s_pktTrace) {
          std::cout << "[CIG_STW] t=" << Simulator::Now().GetMicroSeconds()
                    << " node=" << this->GetNetDevice()->GetNode()->GetId()
                    << " OK\n";
        }
        e.slaveLm->StartTransmitWindow ();
        e.masterLm->StartTransmitWindow ();
      } else {
        m_cigBusyMissCount++;
        if (BleLinkManager::s_pktTrace) {
          std::cout << "[CIG_MISS] t=" << Simulator::Now().GetMicroSeconds()
                    << " node=" << this->GetNetDevice()->GetNode()->GetId()
                    << " masterBusy=" << masterBusy << " slaveBusy=" << slaveBusy
                    << "\n";
        }
        e.retry.Cancel ();
        e.retry = Simulator::Schedule (MicroSeconds (200), &BleBBManager::CigRetryEntry, this, idx);
      }
    }

  void
    BleBBManager::CigRetryEntry (size_t idx)
    {
      NS_LOG_FUNCTION (this << idx);
      if (!m_cigActive || idx >= m_cigEntries.size ()) return;

      auto& e = m_cigEntries[idx];

      Ptr<BleLinkManager> masterActive = GetActiveLinkManager ();
      if (masterActive != nullptr && !masterActive->IsCigManaged ()) {
        masterActive->ForceEndTransmitWindow ();
      }
      Ptr<BleLinkManager> slaveActive = e.slaveLm->GetBBManager()->GetActiveLinkManager ();
      if (slaveActive != nullptr && !slaveActive->IsCigManaged ()) {
        slaveActive->ForceEndTransmitWindow ();
      }

      bool masterBusy = (GetActiveLinkManager () != nullptr);
      bool slaveBusy  = (e.slaveLm->GetBBManager()->GetActiveLinkManager() != nullptr);

      if (!masterBusy && !slaveBusy) {
        if (BleLinkManager::s_pktTrace) {
          std::cout << "[CIG_RETRY_OK] t=" << Simulator::Now().GetMicroSeconds()
                    << " node=" << this->GetNetDevice()->GetNode()->GetId()
                    << "\n";
        }
        e.slaveLm->StartTransmitWindow ();
        e.masterLm->StartTransmitWindow ();
      } else {
        if (BleLinkManager::s_pktTrace) {
          std::cout << "[CIG_RETRY_MISS] t=" << Simulator::Now().GetMicroSeconds()
                    << " node=" << this->GetNetDevice()->GetNode()->GetId()
                    << " masterBusy=" << masterBusy << " slaveBusy=" << slaveBusy
                    << "\n";
        }
        e.retry = Simulator::Schedule (MicroSeconds (200), &BleBBManager::CigRetryEntry, this, idx);
      }
    }

  // BG-COALESCE: skip CIG data event to create a preemption-free window.
  // By returning from CigFireEntry without firing the CIG sub-event, the
  // radio stays idle for one path-CI period. Bg LMs' own timers will fire
  // their natural CE without CIG preemption during this window.
  void
    BleBBManager::BgMaintenanceFire ()
    {
      m_bgMaintCount++;
      s_bgMaintTotal++;
    }

  // TRIGGER-FORWARD: called by EndTransmitWindow when a CIG-managed slave LM
  // finishes its inbound CE on this BBM. Flushes device queue to LM queues,
  // then checks all local CIG entries for outbound data and triggers them.
  void
    BleBBManager::NotifyCeComplete (Ptr<BleLinkManager> slaveLm)
    {
      if (!m_triggerForward) return;
      if (!m_cigActive || m_cigEntries.empty ()) return;

      // Flush device queue → outbound LM queues (same pattern as CigFireEntry:765)
      HandlePacket ();

      // Check each CIG entry on this BBM. If the masterLm has pending data
      // and the radio is free on both sides, trigger the outbound CE.
      for (size_t idx = 0; idx < m_cigEntries.size (); ++idx)
      {
        auto& e = m_cigEntries[idx];
        if (!e.masterLm || !e.slaveLm) continue;

        // Skip if slaveLm == the one that just completed (self-trigger loop)
        if (e.slaveLm == slaveLm) continue;

        // Flush slave side too (same as CigFireEntry:767)
        e.slaveLm->GetBBManager ()->HandlePacket ();

        // Check pending data on master
        if (!e.masterLm->HasPendingData ()) {
          s_triggerForwardEmpty++;
          continue;
        }

        // Check radio free on both sides
        bool masterBusy = (GetActiveLinkManager () != nullptr);
        bool slaveBusy  = (e.slaveLm->GetBBManager ()->GetActiveLinkManager () != nullptr);
        if (masterBusy || slaveBusy) {
          s_triggerForwardBusy++;
          continue;
        }

        // Busy-rate suppression guard: if the target entry's regular CIG timer
        // fires within 1500us (one PDU round-trip + margin), the triggered CE
        // would be preempted before delivering any data. Give up — no retry,
        // no reschedule. The normal CIG anchor tick provides the fallback.
        if (e.timer.IsPending ()) {
          Time untilFire = Simulator::GetDelayLeft (e.timer);
          if (untilFire <= MicroSeconds (1500)) {
            s_triggerForwardBusy++;
            continue;
          }
        }

        // Trigger: fire the outbound CE after a 200us guard for stack unwind.
        // If radio is busy at fire time, TriggerForwardFire gives up
        // (no retry, no reschedule).
        s_triggerForwardFires++;
        Simulator::Schedule (MicroSeconds (200),
                             &BleBBManager::TriggerForwardFire, this, idx);
      }
    }

  void
    BleBBManager::TriggerForwardFire (size_t idx)
    {
      if (!m_cigActive || idx >= m_cigEntries.size ()) return;
      auto& e = m_cigEntries[idx];
      if (!e.masterLm || !e.slaveLm) return;

      // Re-check radio free (event ordering at same sim-time may intervene)
      bool masterBusy = (GetActiveLinkManager () != nullptr);
      bool slaveBusy  = (e.slaveLm->GetBBManager ()->GetActiveLinkManager () != nullptr);
      if (masterBusy || slaveBusy) {
        // Busy at fire time — give up, let normal CIG tick handle it.
        // No retry, no reschedule.
        s_triggerForwardBusy++;
        return;
      }

      // Flush again in case new data arrived since NotifyCeComplete check
      HandlePacket ();
      e.slaveLm->GetBBManager ()->HandlePacket ();

      if (!e.masterLm->HasPendingData ()) return;

      // Fire the CE pair (same as CigFireEntry:832-833)
      e.slaveLm->StartTransmitWindow ();
      e.masterLm->StartTransmitWindow ();
    }

  // Legacy wrappers — kept for backward compat with code that uses single-CIG API
  void
    BleBBManager::CigFire ()
    {
      if (!m_cigEntries.empty ()) CigFireEntry (0);
    }

  void
    BleBBManager::CigRetry ()
    {
      if (!m_cigEntries.empty ()) CigRetryEntry (0);
    }

  Time
    BleBBManager::GetNextCigFireTime (const BleLinkManager* lm) const
    {
      for (const auto& e : m_cigEntries)
        {
          if (PeekPointer (e.masterLm) == lm || PeekPointer (e.slaveLm) == lm)
            {
              if (e.timer.IsPending ())
                return Simulator::Now () + Simulator::GetDelayLeft (e.timer);
              // Timer not pending (shouldn't happen in steady state) — fall back
              return Time (0);
            }
        }
      return Time (0);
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

           uint32_t pduPayload = packet->GetSize ();
           if (pduPayload > MAX_PDU_PAYLOAD)
             {
               // L2CAP fragmentation: split into spec-compliant PDUs
               BleMacHeader macHdr;
               packet->RemoveHeader (macHdr);

               // RACAD-AUDIO: read class tag from the SDU before fragmenting.
               // Re-stamp on each fragment so DequeueNextForTx routes correctly.
               BleTxClassTag classTag;
               bool hasClassTag = packet->PeekPacketTag(classTag);

               uint32_t dataSize = packet->GetSize ();
               uint8_t nFrags = static_cast<uint8_t> ((dataSize + MAX_FRAG_DATA - 1) / MAX_FRAG_DATA);
               uint8_t fragId = m_nextFragId++;

               for (uint8_t i = 0; i < nFrags; ++i)
                 {
                   uint32_t offset = i * MAX_FRAG_DATA;
                   uint32_t chunkLen = std::min ((uint32_t)MAX_FRAG_DATA, dataSize - offset);
                   Ptr<Packet> frag = packet->CreateFragment (offset, chunkLen);

                   // Prepend 3-byte fragment header
                   uint8_t fragHdr[BLE_FRAG_HDR_SIZE] = {fragId, i, nFrags};
                   Ptr<Packet> fragPkt = Create<Packet> (fragHdr, BLE_FRAG_HDR_SIZE);
                   fragPkt->AddAtEnd (frag);

                   // Re-stamp BleTxClassTag on every fragment PDU.
                   if (hasClassTag)
                     fragPkt->AddPacketTag(classTag);

                   // Re-add MAC header with fragment bit set in protocol
                   BleMacHeader fmh;
                   fmh.SetSrcAddr (macHdr.GetSrcAddr ());
                   fmh.SetDestAddr (macHdr.GetDestAddr ());
                   fmh.SetProtocol (macHdr.GetProtocol () | BLE_FRAG_PROTO_BIT);
                   fragPkt->AddHeader (fmh);

                   Ptr<QueueItem> fragItem = Create<QueueItem> (fragPkt);
                   activeLinkManager->EnqueueClassed (fragItem);
                 }
               NS_LOG_DEBUG ("BB_FRAG t=" << Simulator::Now ().GetSeconds ()
                   << "s node=" << this->GetNetDevice()->GetNode()->GetId()
                   << " dst=" << destAddr
                   << " frags=" << (int)nFrags);
             }
           else
             {
               activeLinkManager->EnqueueClassed (item);
             }
           NS_LOG_DEBUG ("BB_TO_LM t=" << Simulator::Now ().GetSeconds ()
               << "s node=" << this->GetNetDevice()->GetNode()->GetId()
               << " dst=" << destAddr
               << " cigManaged=" << activeLinkManager->IsCigManaged ()
               << " lmQueue=" << activeLinkManager->GetQueue ()->GetCurrentSize ());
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

  // ═══════════════════════════════════════════════════════════════════
  // Superframe scheduler implementation
  // ═══════════════════════════════════════════════════════════════════

  void
    BleBBManager::StartSuperframe (
        const std::vector<SfPathLink>& pathLinks,
        const std::vector<Ptr<BleLinkManager>>& maintLms,
        uint32_t hopIndex,
        Time sfPeriod,
        Time maintDuration,
        Time pathCi)
    {
      NS_LOG_FUNCTION (this << hopIndex << sfPeriod << maintDuration << pathCi);
      StopSuperframe ();

      m_sfActive        = true;
      m_sfPeriod        = sfPeriod;
      m_sfMaintDuration = maintDuration;
      m_sfPathCi        = pathCi;
      m_sfHopIndex      = hopIndex;
      m_sfPathPairs     = pathLinks;
      m_sfMaintLms      = maintLms;
      m_sfPathCeCount   = 0;
      m_sfPathSkipCount = 0;
      m_sfMaintCeCount  = 0;

      for (auto& p : m_sfPathPairs)
        {
          p.masterLm->SetSuperframeManaged (true);
          p.slaveLm->SetSuperframeManaged (true);
        }
      for (auto& lm : m_sfMaintLms)
        lm->SetSuperframeManaged (true);

      m_sfTimer = Simulator::Schedule (MicroSeconds (1250),
                                       &BleBBManager::SfStart, this);
    }

  void
    BleBBManager::StopSuperframe ()
    {
      m_sfTimer.Cancel ();
      m_sfDataTimer.Cancel ();
      m_sfPathTimer.Cancel ();

      for (auto& p : m_sfPathPairs)
        {
          p.masterLm->SetSuperframeManaged (false);
          p.slaveLm->SetSuperframeManaged (false);
        }
      for (auto& lm : m_sfMaintLms)
        lm->SetSuperframeManaged (false);

      m_sfActive = false;
      m_sfPathPairs.clear ();
      m_sfMaintLms.clear ();
    }

  void
    BleBBManager::SfStart ()
    {
      NS_LOG_FUNCTION (this);
      if (!m_sfActive) return;

      m_sfTimer = Simulator::Schedule (m_sfPeriod, &BleBBManager::SfStart, this);

      if (!m_sfMaintLms.empty ())
        {
          Simulator::ScheduleNow (&BleBBManager::SfMaintSlotFire, this, 0u);
        }

      m_sfDataTimer = Simulator::Schedule (m_sfMaintDuration,
                                           &BleBBManager::SfDataWindowStart, this);
    }

  void
    BleBBManager::SfMaintSlotFire (uint32_t idx)
    {
      NS_LOG_FUNCTION (this << idx);
      if (!m_sfActive) return;
      if (idx >= m_sfMaintLms.size ()) return;

      auto lm = m_sfMaintLms[idx];
      if (GetActiveLinkManager () == nullptr)
        {
          lm->StartTransmitWindow ();
          m_sfMaintCeCount++;
        }

      uint32_t next = idx + 1;
      if (next < m_sfMaintLms.size ())
        {
          Time slotStep = MicroSeconds (
              (m_sfMaintDuration.GetMicroSeconds () / m_sfMaintLms.size () / 1250) * 1250);
          if (slotStep < MicroSeconds (1250)) slotStep = MicroSeconds (1250);
          Simulator::Schedule (slotStep, &BleBBManager::SfMaintSlotFire, this, next);
        }
    }

  void
    BleBBManager::SfDataWindowStart ()
    {
      NS_LOG_FUNCTION (this);
      if (!m_sfActive) return;

      Time dataWindowDuration = m_sfPeriod - m_sfMaintDuration;
      m_sfPathSubCount = static_cast<uint32_t> (
          dataWindowDuration.GetMicroSeconds () / m_sfPathCi.GetMicroSeconds ());

      if (m_sfPathSubCount > 0)
        {
          // Offset each hop by (txWindow + IFS) so that when hop k fires,
          // hop k-1's CE has already completed and the shared slave radio
          // is free. The offset must be < pathCi to avoid overlap with the
          // next sub-event cycle.
          Time hopOffset = MicroSeconds (
              static_cast<uint64_t> (m_sfHopIndex) * 3500);
          Simulator::Schedule (hopOffset, &BleBBManager::SfPathSubEvent, this);
        }
    }

  void
    BleBBManager::SfPathSubEvent ()
    {
      NS_LOG_FUNCTION (this);
      if (!m_sfActive) return;
      if (m_sfPathSubCount == 0) return;

      if (!m_sfPathPairs.empty ())
        SfPathLmFire (0);

      m_sfPathSubCount--;
      if (m_sfPathSubCount > 0)
        {
          m_sfPathTimer = Simulator::Schedule (m_sfPathCi,
                                              &BleBBManager::SfPathSubEvent, this);
        }
    }

  void
    BleBBManager::SfPathLmFire (uint32_t idx)
    {
      if (!m_sfActive) return;
      if (idx >= m_sfPathPairs.size ()) return;

      auto& pair = m_sfPathPairs[idx];
      auto masterLm = pair.masterLm;
      auto slaveLm  = pair.slaveLm;

      bool masterBusy = (GetActiveLinkManager () != nullptr);

      if (!masterBusy)
        {
          slaveLm->StartTransmitWindow ();
          masterLm->StartTransmitWindow ();
          m_sfPathCeCount++;
        }
      else
        {
          m_sfPathSkipCount++;
        }

      uint32_t next = idx + 1;
      if (next < m_sfPathPairs.size ())
        {
          Time txWin = masterLm->GetTransmitWindowSize ();
          Time stagger = txWin + MicroSeconds (250);
          Simulator::Schedule (stagger,
                               &BleBBManager::SfPathLmFire, this, next);
        }
    }

 }

