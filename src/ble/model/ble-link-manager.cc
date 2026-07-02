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


#include "ble-link-manager.h"
#include "ns3/log.h"
#include <algorithm>
#include <ns3/ble-bb-manager.h>
#include <ns3/ble-net-device.h>
#include <ns3/ble-link-controller.h>
#include <ns3/ble-mac-header.h>
#include <ns3/ble-latency-tag.h>
#include <ns3/mac16-address.h>
#include <ns3/queue.h>
#include <ns3/drop-tail-queue.h>
#include <ns3/queue-item.h>
#include <ns3/multi-model-spectrum-channel.h>

namespace ns3 {

  NS_LOG_COMPONENT_DEFINE ("BleLinkManager");

  NS_OBJECT_ENSURE_REGISTERED (BleLinkManager);

  TypeId
    BleLinkManager::GetTypeId (void)
    {
      static TypeId tid = TypeId ("ns3::BleLinkManager")
        .SetParent<Object> ()
        .AddConstructor<BleLinkManager> ()
        // Add attributes and tracesources
        ;
      return tid;
    }

  void BleLinkManager::PrintCeDiag() {}

  BleLinkManager::BleLinkManager ()
  {
    NS_LOG_FUNCTION (this);
    currentState = STANDBY;
    expectedRole = STANDBY_ROLE;
    m_firstTransmitWindowDone = false;
    m_nextExpectedSequenceNumber = false;
    m_sequenceNumber = false;
    m_receivedPeerSN = false;
    m_receivedPeerNESN = false;
    m_peerHasMoreData = false;
    m_onePacketSend = false;
    m_lastUnmappedChannelIndex = 0;

    m_broadcastCollisionAvoidance = true;
    m_advSleepCounter = 0;
    m_advSleepMax = 10;
    m_missedWindowCount = 0;

    // BLE spec Vol 6, Part B §4.5.8: hop increment must be random in [5, 16].
    {
      Ptr<UniformRandomVariable> r = CreateObject<UniformRandomVariable> ();
      SetHopIncrement (static_cast<uint8_t> (r->GetInteger (5, 16)));
    }
    SetKeepAliveActive (true);
    // The numbers that will be defined now are just generic
    //  You can change these numbers.
    SetConnInterval (MicroSeconds(500000));
    // BLE spec: supervision timeout range 100ms–32s; 5s is a typical default.
    SetConnSupervisionTimeout (Seconds (5));
    SetConnSlaveLatency (0);
    SetConnEventCounter (0);
    SetTransmitWindowSize (MilliSeconds (5));
    SetTransmitWindowOffset (MicroSeconds (2500));

    Ptr<DropTailQueue<QueueItem>> buffer = CreateObject<DropTailQueue<QueueItem>> ();
    buffer->SetMaxSize ( QueueSize(QUEUE_SIZE_PACKETS));
    this->m_queue = buffer;
  }

  void
    BleLinkManager::DoDispose () {
      NS_LOG_FUNCTION (this);
      m_queue = nullptr;
    }

  BleLinkManager::~BleLinkManager ()
  {
    NS_LOG_FUNCTION (this);
  }

  void
    BleLinkManager::SetState(BleLinkManager::State state)
    {
      NS_LOG_FUNCTION (this);
      // Check if state is a valid state
      // Set state
      this->currentState = state;
    }

  BleLinkManager::State
    BleLinkManager::GetState()
    {
      NS_LOG_FUNCTION (this);
      return this->currentState;
    }

  bool
    BleLinkManager::IsConnected()
    {
      NS_LOG_FUNCTION (this);
     
      if (currentState == SLAVE || currentState == MASTER)
      {
        return true;
      }
      else
      {
        return false;
      }
    }

  void
    BleLinkManager::NextState()
    {
      NS_LOG_FUNCTION (this);
      BleLinkManager::State nextState = STANDBY;
      switch (currentState)
      {
        case STANDBY : // Next state can be STANDBY, ADVERTISER or SCANNER
                      switch (expectedRole)
                      {
                        case SLAVE_ROLE:
                          nextState = ADVERTISER;
                          break;
                        case MASTER_ROLE:
                          nextState = SCANNER;
                          break;
                        default:
                          nextState = STANDBY;
                          break;
                      }
                      break;
        case ADVERTISER : // Next state can be STANDBY, ADVERTISER or SLAVE
                      switch (expectedRole)
                      {
                        case SLAVE_ROLE:
                          nextState = SLAVE;
                          break;
                        case MASTER_ROLE:
                          nextState = STANDBY;
                          break;
                        default:
                          nextState = ADVERTISER;
                          break;
                      }
                      break;

        case SCANNER : // Next state can be STANDBY, INITIATOR or SCANNER
                      switch (expectedRole)
                      {
                        case SLAVE_ROLE:
                          nextState = STANDBY;
                          break;
                        case MASTER_ROLE:
                          nextState = INITIATOR;
                          break;
                        default:
                          nextState = SCANNER;
                          break;
                      }
                      break;

        case INITIATOR : // Next state can be STANDBY, INITIATOR or MASTER
                      switch (expectedRole)
                      {
                        case SLAVE_ROLE:
                          nextState = STANDBY;
                          break;
                        case MASTER_ROLE:
                          nextState = MASTER;
                          break;
                        default:
                          nextState = INITIATOR;
                          break;
                      }
                      break;

        case MASTER : // Next state can be STANDBY or MASTER 
                      switch (expectedRole)
                      {
                        case SLAVE_ROLE:
                          nextState = STANDBY;
                          break;
                        case MASTER_ROLE:
                          nextState = MASTER;
                          break;
                        default:
                          nextState = MASTER;
                          break;
                      }
                      break;
        default:
                      nextState = STANDBY;
                      break;
      }
      SetState(nextState);
    }

  // The BB Manager represents a device in a link
  void
    BleLinkManager::SetupLink(BleLinkManager::Role myRole, 
        Ptr<BleLinkManager> otherLinkManager, bool scheduled, 
        uint32_t nbTxWindowOffset, uint32_t nbConnectionInterval)
    {
      NS_LOG_FUNCTION (this << myRole);
      this->expectedRole = myRole;
     
      Ptr<BleLink> link = CreateObject<BleLink> ();
      this->SetAssociatedLink(link);
      otherLinkManager->SetAssociatedLink(link);
      this->m_nextExpectedSequenceNumber = false;
      this->m_sequenceNumber = false;
      otherLinkManager->m_nextExpectedSequenceNumber = false;
      otherLinkManager->m_sequenceNumber = false;
      this->m_lastUnmappedChannelIndex = 0;
      otherLinkManager->m_lastUnmappedChannelIndex = 0;
      // If SLAVE: start advertising in order to find master
      //
      // to start: assume that links are created instantly 
      // and receiver is found immediately.
      if (this->expectedRole == SLAVE_ROLE)
      {
        link->AddSlave(this->GetBBManager());
        link->SetMaster(otherLinkManager->GetBBManager());
        link->SetLinkType(BleLink::LinkType::POINT_TO_POINT);
        otherLinkManager->expectedRole = MASTER_ROLE;
      }
      else if (this->expectedRole == MASTER_ROLE)
      {
        link->AddSlave(otherLinkManager->GetBBManager());
        link->SetMaster(this->GetBBManager());
        link->SetLinkType(BleLink::LinkType::POINT_TO_POINT);
        otherLinkManager->expectedRole = SLAVE_ROLE;
      }
      else // STANDBY and CONNECTIONLESS can be different,
        // but lets start with connected links 
        // For CONNECTIONLESS: use other SetupLink function
      {
        link->SetMaster(this->GetBBManager());
        link->SetLinkType(BleLink::LinkType::UNCONNECTED);
      }
      link->SetChannel (
          this->GetBBManager()->GetLinkController()
          ->GetChannelBasedOnChannelIndex (0));

      int connInterval  = nbConnectionInterval;
      int txWindowSize  = 5000; // µs — default 5 ms TX window
      // BleScheduler will override offset and window after SetupLink returns.
      // Use the raw slot index directly (×1250 µs per slot unit).
      int txWindowOffset = nbTxWindowOffset;

      if (scheduled)
      {
        this->SetConnInterval (MicroSeconds(connInterval*1250));
        otherLinkManager->SetConnInterval (MicroSeconds(connInterval*1250));
        this->SetTransmitWindowOffset (MicroSeconds (txWindowOffset*1250));
        this->SetTransmitWindowSize (MicroSeconds (txWindowSize));
        otherLinkManager->SetTransmitWindowOffset (
            MicroSeconds (txWindowOffset*1250));
        otherLinkManager->SetTransmitWindowSize (MicroSeconds (txWindowSize));
      }
      else
      // Random connection parameters
      {
        Ptr<UniformRandomVariable> randT = CreateObject<UniformRandomVariable> ();
        randT->SetAttribute("Max", DoubleValue (3200));
        if (connInterval == 0)
          connInterval = randT->GetInteger(6, 3200);
        txWindowOffset = randT->GetInteger(0, connInterval);
        this->SetConnInterval (MicroSeconds(connInterval*1250));
        otherLinkManager->SetConnInterval (MicroSeconds(connInterval*1250));
        this->SetTransmitWindowOffset (MicroSeconds (txWindowOffset*1250));
        this->SetTransmitWindowSize (MilliSeconds (5));
        otherLinkManager->SetTransmitWindowOffset (
            MicroSeconds (txWindowOffset*1250));
        otherLinkManager->SetTransmitWindowSize (MilliSeconds (5));
      }

      NS_LOG_INFO ("For link " << link << " connInterval = " 
          << connInterval*1250 << "us, txWindowOffset = " 
          << txWindowOffset*1250 << "us, WindowSize = 5 ms ");


      Simulator::ScheduleNow(
          &BleLinkManager::PrepareNextTransmitWindow,
          this);
      Simulator::ScheduleNow(
          &BleLinkManager::PrepareNextTransmitWindow,
          otherLinkManager);
      
    }


  // Same as above, but now for multiple peers, I will be the slave
  //  keepAlive needs to be disabled on other peers 
  //  (this will function as advertisement.)
  void
    BleLinkManager::SetupLink(
        std::vector<Ptr<BleLinkManager>> otherLinkManagers, 
        bool scheduled, uint32_t nbTxWindowOffset, 
        uint32_t nbConnectionInterval, bool collAvoid)
    {
      NS_LOG_FUNCTION (this );
      this->expectedRole = BleLinkManager::Role::CONNECTIONLESS_ROLE;
      this->SetState(BleLinkManager::State::SCANNER);
      
      int connInterval = nbConnectionInterval; //3200
      int txWindowSize = 5000; // in Microseconds
      int txWindowOffset = nbTxWindowOffset*(txWindowSize/1250+1); 
     
      if (! scheduled)
      {
        Ptr<UniformRandomVariable> randT = 
          CreateObject<UniformRandomVariable> ();
        randT->SetAttribute("Max", DoubleValue (3200));
        if (connInterval == 0)
          connInterval = randT->GetInteger(6, 3200);
        txWindowOffset = randT->GetInteger(0, connInterval);
      }

      this->SetConnInterval (MicroSeconds(connInterval*1250));
      this->SetTransmitWindowOffset (MicroSeconds (txWindowOffset*1250));
      this->SetTransmitWindowSize (MicroSeconds (txWindowSize));
      this->SetKeepAliveActive (false);
  
      Ptr<BleLink> link = CreateObject<BleLink> ();
      link->SetMaster(this->GetBBManager());
      link->SetLinkType(BleLink::LinkType::BROADCAST);
      link->SetChannel (
          this->GetBBManager()->GetLinkController()
          ->GetChannelBasedOnChannelIndex (0));
      this->SetAssociatedLink(link);
      this->m_nextExpectedSequenceNumber = false;
      this->m_sequenceNumber = false;
      this->m_lastUnmappedChannelIndex = 0;
      uint16_t counter = 1;
      uint16_t max_counter = otherLinkManagers.size() + 1; 
 
      this->SetAdvSleepCounter (0);
      this->SetMaxAdvSleep (max_counter);
      this->SetAdvCollisionAvoidance (collAvoid);

      for (auto lm : otherLinkManagers)
      {
        lm->SetAssociatedLink (link);
        lm->m_nextExpectedSequenceNumber = false;
        lm->m_sequenceNumber = false;
        lm->m_lastUnmappedChannelIndex = 0;
        link->AddSlave(lm->GetBBManager());
        lm->expectedRole = BleLinkManager::Role::CONNECTIONLESS_ROLE;
        lm->SetState(BleLinkManager::State::SCANNER);

        lm->SetConnInterval (MicroSeconds(connInterval*1250));
        lm->SetTransmitWindowOffset (MicroSeconds (txWindowOffset*1250));
        lm->SetTransmitWindowSize (MicroSeconds (txWindowSize));
        lm->SetKeepAliveActive (false);

        lm->SetAdvSleepCounter (counter);
        lm->SetMaxAdvSleep (max_counter);
        lm->SetAdvCollisionAvoidance (collAvoid);
        counter++;

        Simulator::ScheduleNow(
          &BleLinkManager::PrepareNextTransmitWindow,
          lm);
      }
 
      NS_LOG_INFO ("For link " << link << " connInterval = " 
          << connInterval*1250 << "us, txWindowOffset = " 
          << txWindowOffset*1250 << "us, WindowSize = 5 ms ");

      Simulator::ScheduleNow(
          &BleLinkManager::PrepareNextTransmitWindow,
          this);
    }
    
  /*********************
   * GETTERS & SETTERS *
   *********************/

  void
    BleLinkManager::SetAdvCollisionAvoidance (bool collAvoid)
    {
      NS_LOG_FUNCTION (this);
      m_broadcastCollisionAvoidance = collAvoid;
    }

  void
    BleLinkManager::SetAdvSleepCounter (uint16_t cntr)
    {
      NS_LOG_FUNCTION (this);
      m_advSleepCounter = cntr;
    }

  void
    BleLinkManager::SetMaxAdvSleep (uint16_t max_counter)
    {
      NS_LOG_FUNCTION (this);
      m_advSleepMax = max_counter;
    }

  uint8_t 
    BleLinkManager::GetCurrentChannelIndex()
    {
      NS_LOG_FUNCTION (this);
      return m_dataChannelIndex;
    }

  Ptr<BleLink>
    BleLinkManager::GetAssociatedLink()
    {
      return m_associatedLink;
    }

  void
    BleLinkManager::SetAssociatedLink(Ptr<BleLink> link)
    {
      NS_LOG_FUNCTION (this);
      m_associatedLink = link;
    }

  void
    BleLinkManager::SetConnInterval (Time connInterval)
    {
      NS_LOG_FUNCTION (this);
      if (connInterval >= MicroSeconds (7500) 
          && connInterval <= Seconds (4))
         // && connInterval%MilliSeconds(1.25) < NanoSeconds(PRECISION))
      {
        m_connInterval = connInterval;
      }
      else
      {
        NS_LOG_WARN ("Connection interval will now be set to a value that"
            "is outside the range that the BLE standard accepts");
        m_connInterval = connInterval;
      }
    }


  void
    BleLinkManager::SetConnSlaveLatency (uint16_t connSlaveLatency)
    {
      NS_LOG_FUNCTION (this);
      if (! (connSlaveLatency <= 
            (GetConnSupervisionTimeout()/GetConnInterval() - 1) ||
            connSlaveLatency <= 500))
      {
        NS_LOG_WARN (" Connection Slave Latency will be set "
            "to an invalid value" );
      }
      m_connSlaveLatency = connSlaveLatency;
    }


  void
    BleLinkManager::SetConnSupervisionTimeout (Time connSupervisionTimeout)
    {
      NS_LOG_FUNCTION (this);
      if (! ((connSupervisionTimeout >= MilliSeconds (100)) 
            && (connSupervisionTimeout <= Seconds(32))
            //&& (connSupervisionTimeout%MilliSeconds(10) < NanoSeconds(PRECISION)) 
            ) )
      {
        NS_LOG_WARN (" Connection Supervision "
            "timout will be set to an invalid value" );
      }
      m_connSupervisionTimeout = connSupervisionTimeout;
    }


  void
    BleLinkManager::SetConnEventCounter (uint16_t connEventCounter)
    {
      NS_LOG_FUNCTION (this);
      m_connEventCounter = connEventCounter;
    }


  void
    BleLinkManager::SetTransmitWindowOffset (Time transmitWindowOffset)
    {
      NS_LOG_FUNCTION (this);
      if (! ((transmitWindowOffset <= this->GetConnInterval())
            //&& (transmitWindowOffset%MilliSeconds(1.25) < NanoSeconds(PRECISION)) 
            ) )
      {
        NS_LOG_WARN ("Transmit Window Offset will be set to an invalid value " );
      }
      m_transmitWindowOffset = transmitWindowOffset;
    }


  void
    BleLinkManager::SetTransmitWindowSize (Time transmitWindowSize)
    {
      NS_LOG_FUNCTION (this);
      if (! ((transmitWindowSize <= this->GetConnInterval() - MicroSeconds  (1250))
            && (transmitWindowSize <= MilliSeconds (10))
            //&& (transmitWindowSize%MilliSeconds(1.25) < NanoSeconds(PRECISION)) 
            ) )
      {
        NS_LOG_WARN ("Transmit Window Size will be set to an invalid value " );
      }
      m_transmitWindowSize = transmitWindowSize;
    }

  Time 
    BleLinkManager::GetConnInterval (void)
    {                
      return m_connInterval;
    }                
                     
                     
  uint16_t               
    BleLinkManager::GetConnSlaveLatency (void)
    {                
      return m_connSlaveLatency; 
    }                
                     
                     
  Time               
    BleLinkManager::GetConnSupervisionTimeout (void)
    {                
      return m_connSupervisionTimeout;
    }                
                     
                     
  uint16_t               
    BleLinkManager::GetConnEventCounter (void)
    {                
      return m_connEventCounter;
    }                
                     
                     
  Time               
    BleLinkManager::GetTransmitWindowOffset (void)
    {                
      return m_transmitWindowOffset;
    }                
                     
                     
  Time               
    BleLinkManager::GetTransmitWindowSize (void)
    {
      return m_transmitWindowSize;
    }

  Time
    BleLinkManager::GetLastTimeConnectionEstablished (void)
    {
      return m_lastTimeConnectionEstablished;
    }

  void
    BleLinkManager::SetLastTimeConnectionEstablished (Time lasttime)
    {
      NS_LOG_FUNCTION (this);
      m_lastTimeConnectionEstablished = lasttime;
      m_firstTransmitWindowDone = false;
    }

  Time
    BleLinkManager::GetLastTransmitWindowTime (void)
    {
      return m_lastTransmitWindowTime;
    }

  void
    BleLinkManager::SetLastTransmitWindowTime (Time lasttime)
    {
      NS_LOG_FUNCTION (this);
      m_lastTransmitWindowTime = lasttime;
      m_firstTransmitWindowDone = true;
    }

  void 
    BleLinkManager::SetPeerHasMoreData (bool md)
    {
      NS_LOG_FUNCTION (this << md);
      m_peerHasMoreData = md;
    }

  bool
    BleLinkManager::GetPeerHasMoreData (void)
    {
      return m_peerHasMoreData;
    }

  Ptr<DropTailQueue<QueueItem>>
    BleLinkManager::GetQueue (void)
    {
      NS_LOG_FUNCTION (this);
      NS_ASSERT(m_queue != nullptr);
      return m_queue;
    }

  bool
    BleLinkManager::HasPendingData () const
    {
      return (m_queue && !m_queue->IsEmpty()) || (m_currentPacket != nullptr);
    }

  Ptr<BleBBManager>
    BleLinkManager::GetBBManager (void)
    {
      return m_bbManager;
    }

  void
    BleLinkManager::SetBBManager (Ptr<BleBBManager> bbm)
    {
      NS_LOG_FUNCTION (this);
      m_bbManager = bbm;
    }

  Ptr<Packet>
    BleLinkManager::GetCurrentPacket (void)
    {
      return m_currentPacket;
    }

  void
    BleLinkManager::SetCurrentPacket (Ptr<Packet> packet)
    {
      NS_LOG_FUNCTION (this);
      m_currentPacket = packet;
    }

  void
    BleLinkManager::SetKeepAliveActive (bool keepAliveActive)
    {
      m_keepAliveActive = keepAliveActive;
    }

  bool
    BleLinkManager::NeedToSendAtLeastOne()
    {

      if (expectedRole == MASTER_ROLE)
      {
        return ! m_onePacketSend;
      }
      else if (expectedRole == SLAVE_ROLE)
      {
        return (! m_onePacketSend) && m_keepAliveActive;
      }
      else
      {
        return false;
      }
    }

  void
    BleLinkManager::SetNESN(bool nesn)
    {
      NS_LOG_FUNCTION (this);
      m_nextExpectedSequenceNumber = nesn;
    }

  void
    BleLinkManager::SetSN (bool sn)
    {
      m_sequenceNumber = sn;
    }

  // Fix E: single entry point for feeding received peer ARQ header fields.
  // Called by BleLinkController::CheckReceivedAckPacket instead of the
  // separate SetSN / SetNESN calls that used to clobber local state.
  void
    BleLinkManager::SetReceivedPeerFields (bool peerSN, bool peerNESN)
    {
      NS_LOG_FUNCTION (this << peerSN << peerNESN);
      m_receivedPeerSN   = peerSN;
      m_receivedPeerNESN = peerNESN;
    }

  void
    BleLinkManager::SetHopIncrement (uint8_t hopIncrement)
    {
      NS_LOG_FUNCTION (this);
      m_hopIncrement = hopIncrement;
    }



   Time
    BleLinkManager::GetNextTransmitWindowTime()
    {
      NS_LOG_FUNCTION (this);

      Time nextTXWindow = Seconds(0);
      if (! m_firstTransmitWindowDone) // first window
      {
        nextTXWindow = MicroSeconds (1250) + GetTransmitWindowOffset(); 
      }
      else
      {
        nextTXWindow = GetConnInterval ();
      }
      NS_LOG_INFO (" Next TX Window in " << nextTXWindow.GetSeconds() 
          << " my link = " << this->GetAssociatedLink());
      return nextTXWindow;
    }

   void
     BleLinkManager::SetMyLastMD (bool md)
     {
       m_lastMD = md;
     }

   bool
     BleLinkManager::GetMyLastMD ()
     {
       return m_lastMD;
     }

   bool
     BleLinkManager::IsInsideLastTransmitWindow (Time thisTime)
     {
       return (thisTime >= GetLastTransmitWindowTime() 
           && thisTime <= GetLastTransmitWindowTime () + GetTransmitWindowSize ());
     }

   // Prepares the simulator for the next transmitwindow
   // that is comming
   void
     BleLinkManager::PrepareNextTransmitWindow ()
     {
       NS_LOG_FUNCTION (this);
       // CIG-managed LMs are driven exclusively by BleBBManager::CigFire.
       if (m_cigManaged) return;
       // Superframe-managed LMs are driven by the superframe scheduler.
       if (m_superframeManaged) return;

       // Apply a pending CI + offset update when the Instant is reached.
       // Both master and slave reach the same connEventCounter at the same
       // simulation time, so they apply atomically — no cross-node rescheduling.
       if (m_pendingInstant != 0 &&
           static_cast<int32_t> (m_connEventCounter - m_pendingInstant) >= 0)
         {
           m_connInterval         = m_pendingConnInterval;
           m_transmitWindowOffset = m_pendingTxWindowOffset;
           m_pendingInstant       = 0;
           m_firstTransmitWindowDone = false; // use offset-based timing for next CE
         }

       m_nextWindow = Simulator::Schedule(
           GetNextTransmitWindowTime(),
           &BleLinkManager::StartTransmitWindow,
           this);
     }

   void
     BleLinkManager::TriggerWindowNow ()
     {
       NS_LOG_FUNCTION (this);
       // Cancel any pending CE timer so this immediate trigger takes precedence.
       m_nextWindow.Cancel ();
       StartTransmitWindow ();
     }

   void
     BleLinkManager::RequestPhyUpdate (BlePhy::PhyMode newMode)
     {
       NS_LOG_FUNCTION (this);
       Ptr<BlePhy> phy = this->GetBBManager ()->GetPhy ();
       phy->SetPhyMode (newMode);
       // Cancel the pending CE and reschedule so the new bitrate takes effect
       // from the next connection event (mirrors LL_PHY_UPDATE_IND behaviour).
       m_nextWindow.Cancel ();
       PrepareNextTransmitWindow ();
     }

   void
     BleLinkManager::UpdateConnInterval (Time newInterval)
     {
       NS_LOG_FUNCTION (this << newInterval);

       // Compute the staggered TX-window offset for this LM (slot 0 = offset 0).
       Time offset = MicroSeconds (0);
       if (m_bbManager != nullptr && expectedRole == MASTER_ROLE && !m_cigManaged && !m_superframeManaged)
         offset = m_bbManager->ComputeStaggerOffset (this, newInterval);

       // Store as a pending update at Instant = currentCounter + 2.
       // Both master and slave will apply at the same connEventCounter, mirroring
       // LL_CONNECTION_UPDATE_IND behaviour (Vol 6 Part B §5.1.7).
       uint16_t instant = static_cast<uint16_t> (m_connEventCounter + 2);
       SetPendingUpdate (instant, newInterval, offset);

       // Trigger the coordinator to set pending updates on all other master LMs
       // on this node with staggered offsets (slots 1, 2, …).
       if (m_bbManager != nullptr && expectedRole == MASTER_ROLE && !m_cigManaged && !m_superframeManaged)
         {
           Time step = std::max (GetTransmitWindowSize (), MicroSeconds (3000));
           m_bbManager->CoordinateConnIntervalUpdate (this, newInterval, step);
         }
     }

   void
     BleLinkManager::UpdateSingleConnInterval (Time newInterval)
     {
       NS_LOG_FUNCTION (this << newInterval);

       // Apply via pending update at instant = counter + 2 (BLE spec compliant).
       // The caller must also call this on the peer LM so both sides apply
       // at the same connEventCounter — mirroring LL_CONNECTION_UPDATE_IND.
       uint16_t instant = static_cast<uint16_t> (m_connEventCounter + 2);
       SetPendingUpdate (instant, newInterval, MicroSeconds (0));
     }

   void
     BleLinkManager::UpdateSingleConnIntervalWithOffset (Time newInterval, Time offset)
     {
       NS_LOG_FUNCTION (this << newInterval << offset);

       // Apply CI + offset change IMMEDIATELY (cancel pending window and
       // reschedule with new params).  Unlike UpdateSingleConnInterval which
       // uses counter-relative instants, this applies atomically on both sides
       // regardless of connEventCounter state — critical for dense meshes where
       // asymmetric skips can desynchronize counter-based instants.
       m_nextWindow.Cancel ();
       m_connInterval = newInterval;
       SetTransmitWindowOffset (offset);
       m_firstTransmitWindowDone = false;
       PrepareNextTransmitWindow ();
     }

   void
     BleLinkManager::SetPendingUpdate (uint16_t instant, Time ci, Time offset)
     {
       NS_LOG_FUNCTION (this << instant << ci << offset);
       m_pendingInstant        = instant;
       m_pendingConnInterval   = ci;
       m_pendingTxWindowOffset = offset;
     }

   void
     BleLinkManager::RescheduleAbsolute (Time absoluteTime)
     {
       NS_LOG_FUNCTION (this << absoluteTime);
       m_nextWindow.Cancel ();
       Time delay = absoluteTime - Simulator::Now ();
       if (delay <= Time (0)) delay = MicroSeconds (1);
       m_nextWindow = Simulator::Schedule (
           delay, &BleLinkManager::StartTransmitWindow, this);
     }

   void
     BleLinkManager::ResetWindowOffset (Time newOffset)
     {
       NS_LOG_FUNCTION (this << newOffset);
       // Cancel the pending window so we fully control the next fire time.
       m_nextWindow.Cancel ();
       // Store new offset and reset the first-window flag so GetNextTransmitWindowTime
       // returns  1250 us + newOffset  (offset-based) on the very next call.
       SetTransmitWindowOffset (newOffset);
       m_firstTransmitWindowDone = false;
       // Schedule next window with the offset-based delay.
       PrepareNextTransmitWindow ();
     }

  bool
     BleLinkManager::ManageSequenceNumberTX(void)
     {
       NS_LOG_FUNCTION (this << m_sequenceNumber << m_receivedPeerNESN);
       // m_receivedPeerNESN is the NESN the peer sent us in their last packet.
       // It represents which SN the peer expects from us next.
       // If peer's NESN differs from our current SN, the peer received our last
       // packet and wants a new one, so we advance our SN and send fresh data.
       // If they match, the peer did not ACK yet; retransmit.
       if (m_receivedPeerNESN != m_sequenceNumber)
       {
         NS_LOG_INFO ("previous ack (peerNESN changed), sending new data");
         m_sequenceNumber = ! m_sequenceNumber;
         return true;
       }
       else
       {
         NS_LOG_INFO ("previous nack (peerNESN==mySN), retransmit");
         return false;
       }
     }

	   bool
	     BleLinkManager::ManageSequenceNumberRX(void)
	     {
       NS_LOG_FUNCTION (this << m_receivedPeerSN << m_nextExpectedSequenceNumber);
       // m_nextExpectedSequenceNumber is the SN we expect the peer to send us.
       // If the received SN matches our expectation, this is new data; advance
       // the expectation and return true.  If it does not match, it is a
       // retransmit or duplicate; discard it.
       if (m_receivedPeerSN == m_nextExpectedSequenceNumber)
       {
         NS_LOG_INFO ("Receiving new data (SN matched expectation)");
         m_nextExpectedSequenceNumber = ! m_nextExpectedSequenceNumber;
         return true;
       }
       else
       {
         NS_LOG_INFO ("Received old/duplicate data, ignoring");
         return false;
	       }
		     }

	   void
	     BleLinkManager::NotifyTxCompleteIfAcked ()
	     {
	       if (!m_txCompletePending || this->GetCurrentPacket () == nullptr)
	         {
	           return;
	         }

	       BleMacHeader sentHdr;
	       this->GetCurrentPacket ()->PeekHeader (sentHdr);
	       if (sentHdr.GetLLID () != 0b10 || sentHdr.GetLength () == 0)
	         {
	           m_txCompletePending = false;
	           return;
	         }

	       // The peer's NESN says which SN it expects next.  If it differs from
	       // our current SN, the peer accepted the pending data PDU.
	       if (m_receivedPeerNESN != m_sequenceNumber)
	         {
	           m_txCompletePending = false;
	           if (!m_txCompleteCb.IsNull ())
	             {
	               m_txCompleteCb (Ptr<BleLinkManager> (this));
	             }
	         }
	     }

	   Time
	     BleLinkManager::GetRemainingWindowTime (Time guard) const
	     {
	       Time end = m_lastTransmitWindowTime + m_transmitWindowSize;
	       Time remaining = end - Simulator::Now () - guard;
	       return (remaining > Time (0)) ? remaining : MicroSeconds (0);
	     }

	   bool
	     BleLinkManager::CanFitAnotherDataExchange (uint32_t currentPacketBytes) const
	     {
	       if (m_queue == nullptr || m_queue->IsEmpty () || m_bbManager == nullptr)
	         {
	           return false;
	         }

	       Ptr<BlePhy> phy = m_bbManager->GetPhy ();
	       if (phy == nullptr)
	         {
	           return false;
	         }

	       Ptr<const QueueItem> nextItem = m_queue->Peek ();
	       uint32_t nextPacketBytes = nextItem ? nextItem->GetSize () : currentPacketBytes;
	       const Time txPrep = MicroSeconds (static_cast<uint64_t> (TX_PREP_TIME));
	       const Time tIfs = MicroSeconds (T_IFS);
	       const Time guard = MicroSeconds (80);
	       const Time emptyAck =
	           phy->GetTxDurationForBytes (BleMacHeader ().GetSerializedSize ());

	       Time needed =
	           txPrep + phy->GetTxDurationForBytes (currentPacketBytes) +
	           tIfs + txPrep + emptyAck +
	           tIfs + txPrep + phy->GetTxDurationForBytes (nextPacketBytes) +
	           tIfs + txPrep + emptyAck +
	           guard;

		       return GetRemainingWindowTime () >= needed;
		     }

	   bool
	     BleLinkManager::WaitForPeerResponseUntilWindowEnd ()
	     {
	       if (m_endOfCurrentWindow.IsPending ())
	         {
	           m_endOfCurrentWindow.Cancel ();
	         }

	       Time slotTime = GetRemainingWindowTime ();
	       if (slotTime <= MicroSeconds (0))
	         {
	           this->GetBBManager()->SetActiveLinkManager (0);
	           return false;
	         }

	       m_endOfCurrentWindow = Simulator::Schedule (
	           slotTime,
	           &BleLinkManager::EndTransmitWindow, this);
	       this->GetBBManager()->GetLinkController()->PrepareForReception (this);
	       return true;
	     }

	   void
	     BleLinkManager::SendNextPacket()
     {
       NS_LOG_FUNCTION (this);
       // A SendNextPacket event scheduled T_IFS before this link was torn down
       // (supervision timeout / DropLink) must not run on the dead link: its
       // associated link/peer LM has been removed and touching them is a
       // use-after-free. DropLink sets m_linkDropDone; bail out here.
       if (m_linkDropDone) return;
       NS_ASSERT (this->GetState() != SCANNER ); // A scanner cannot send data.

       bool readyForNewData;
       if (this->GetState() == ADVERTISER )
         readyForNewData = true; // Advertising will not get ack
       else
         readyForNewData = ManageSequenceNumberTX();

       // Zephyr model: no window timer check.  The CE is open as long as
       // activeLinkManager == this.  Just send.
       {
           if (this->GetCurrentPacket () != nullptr && (! readyForNewData)
               && (! (this->GetState() == ADVERTISER)))
           {
             // Transmission of a packet failed during the last
             // TX slot, resend this packet first.
             NS_LOG_INFO(" Retransmitting previous packet ");
           }
           else // No current packet (or ACK received — start fresh)
           {
             // Fix: when the previous packet was ACK'd (readyForNewData=true),
             // clear it so we don't accidentally retransmit the acknowledged
             // payload as a stale "current packet" on the same connection event.
             if (readyForNewData)
               this->SetCurrentPacket(nullptr);
             NS_ASSERT(m_queue != nullptr);
             if (! (m_queue->IsEmpty()))
             {
               BleMacHeader bmh1;
               Ptr<QueueItem> item = m_queue->Dequeue ();
               NS_ASSERT (item);
               NS_LOG_DEBUG ("New packet set as current packet. "
                   "This new packet is not a dummy / Keep Alive Packet. "
                   "Packets left in the queue: "
                   << m_queue->GetCurrentSize());
               Ptr<Packet> packet = item->GetPacket();
               packet->RemoveHeader(bmh1);
               {
                 BleLatencyTag latencyTag;
                 if (packet->PeekPacketTag (latencyTag))
                 {
                   uint32_t nodeId = 0;
                   if (GetBBManager () != nullptr &&
                       GetBBManager ()->GetNetDevice () != nullptr &&
                       GetBBManager ()->GetNetDevice ()->GetNode () != nullptr)
                     {
                       nodeId = GetBBManager ()->GetNetDevice ()->GetNode ()->GetId ();
                     }
                   latencyTag.StampLmDequeue (
                       static_cast<uint32_t> (m_lastTransmitWindowTime.GetMicroSeconds ()),
                       static_cast<uint32_t> (Simulator::Now ().GetMicroSeconds ()),
                       nodeId,
                       static_cast<uint32_t> (GetExpectedRole ()));
                   packet->ReplacePacketTag (latencyTag);
                 }
               }


               if (this->GetState() == ADVERTISER)
               {
                 // If advertising, dest address needs to be broadcast address
                 NS_ASSERT (bmh1.GetDestAddr() == Mac16Address("ff:ff"));
               }
               
	               bmh1.SetLLID(0b10);
	               bmh1.SetNESN(m_nextExpectedSequenceNumber);
	               bmh1.SetSN(m_sequenceNumber);
	               uint32_t currentPacketBytes =
	                 packet->GetSize () + bmh1.GetSerializedSize ();
	               bool moreDataFits = CanFitAnotherDataExchange (currentPacketBytes);
	               bmh1.SetMD(moreDataFits);
	               this->SetMyLastMD(moreDataFits);
	               //bmh1.SetLength(item->GetPacket ()->GetSize());
	               bmh1.SetLength(1);
	               packet->AddHeader(bmh1);
	               this->SetCurrentPacket (packet);
	               m_onePacketSend =true;
	               m_txCompletePending = true;
             }
             else
             {
               // Queue was empty, send dummy packet on broadcast
               if (( ! ( this->GetState() == ADVERTISER) ) || 
                   NeedToSendAtLeastOne() || 
                   GetPeerHasMoreData()) 
               // Peer has more data, 
               //   so I should answer to him as long as he has data
               // OR:
               // I need to send at least one packet in a TX window
               //  because:
               //   - I am a master
               //   - Keep alive is set to active
               //   - If I don't answer, connection can be considered lost
               //   - I need to ack received packet
               {
                 BleMacHeader bmh2;
                 Ptr<Packet> dummyPacket = Create<Packet> ();
                 bmh2.SetLength(0);
                 bmh2.SetLLID(0b01);
                 bmh2.SetMD(0);
                 this->SetMyLastMD(! m_queue->IsEmpty ());
                 bmh2.SetNESN(m_nextExpectedSequenceNumber);
                 bmh2.SetSN(m_sequenceNumber);
                 bmh2.SetSrcAddr(
                     this->GetBBManager()->GetNetDevice()->GetAddress16());
                 // GATT-style connection semantics: for an established LL
                 // connection (MASTER or SLAVE), address keepalives to the
                 // actual connected peer so that MAC-layer peer matching
                 // (srcMatchesActiveLink) works correctly at the receiver.
                 // Only advertising/connectionless LMs keep ff:ff.
                 Mac16Address keepAliveDest = Mac16Address("FF:FF");
                 if (expectedRole == MASTER_ROLE || expectedRole == SLAVE_ROLE)
                 {
                   Mac16Address myAddr =
                       this->GetBBManager()->GetNetDevice()->GetAddress16();
                   Ptr<BleLink> myLink = this->GetAssociatedLink();
                   if (myLink != nullptr)
                   {
                     for (auto peerBbm : myLink->GetLinkedDevices())
                     {
                       if (peerBbm && peerBbm->GetNetDevice()
                           && peerBbm->GetNetDevice()->GetAddress16() != myAddr)
                       {
                         keepAliveDest = peerBbm->GetNetDevice()->GetAddress16();
                         break;
                       }
                     }
                   }
                 }
                 bmh2.SetDestAddr(keepAliveDest);
                 dummyPacket->AddHeader(bmh2);
                 SetCurrentPacket (dummyPacket);
                 m_onePacketSend = true;
               }
               else
               {
               }
             }
           }

           if (this->GetCurrentPacket() != nullptr)
           {
             BleMacHeader bmh3;
             this->GetCurrentPacket()->PeekHeader(bmh3);
             NS_LOG_INFO ("Src Addr for current packet: " 
                 << bmh3.GetSrcAddr() << " Dest address for current packet: " 
                 << bmh3.GetDestAddr()); 
             Simulator::ScheduleNow(
                     &BleLinkController::StartPacketTransmission,
                     this->GetBBManager()->GetLinkController(),
                     Ptr<BleLinkManager>(this));
           }
           if (this->GetState() == ADVERTISER)
           {
             this->SetState(SCANNER);
           }
       }
     }

   void
	     BleLinkManager::HandleTXDone ()
	     {
	       NS_LOG_FUNCTION (this);
	       this->GetBBManager()->GetPhy()->ChangeState(BlePhy::State::IDLE);
		       bool masterMustAck = (expectedRole == MASTER_ROLE);

	       if (GetPeerHasMoreData() || masterMustAck)
	       {
	         Time slotTime;
	         if (m_superframeManaged || m_cigManaged || this->GetBBManager()->IsNonPreemptive())
	         {
	           // Wait for the peer response until the CE budget is exhausted.
           // A fixed 1.5 ms guard is too short for DLE-sized BLE PDUs on 1M
           // PHY (~2 ms on-air), causing the receiver to clear activeLM before
           // the PHY delivers a valid packet.  The txWindow cap still prevents
           // overflow into the adjacent non-preemptive timeslot.
	           WaitForPeerResponseUntilWindowEnd ();
	           return;
	         }
	         else
	         {
	           if (m_endOfCurrentWindow.IsPending())
	             m_endOfCurrentWindow.Cancel();
	           int numLinks = 0;
	           for (auto& lm2 : this->GetBBManager()->GetAllLinkManagers())
	             if (lm2->GetExpectedRole() == MASTER_ROLE || lm2->GetExpectedRole() == SLAVE_ROLE)
	               numLinks++;
           if (numLinks < 2) numLinks = 2;
           slotTime = GetConnInterval() / numLinks;
           if (this->GetBBManager()->HasCig())
             slotTime = std::min(slotTime, GetTransmitWindowSize());
         }
         m_endOfCurrentWindow = Simulator::Schedule(
             slotTime,
             &BleLinkManager::EndTransmitWindow, this);
         this->GetBBManager()->GetLinkController()->PrepareForReception(this);
       }
	       else if (m_cigManaged && GetMyLastMD())
	       {
	          // CIG slave sent with MD=1: wait for master's ACK to send next PDU
	          WaitForPeerResponseUntilWindowEnd ();
	       }
       else
       {
          this->GetBBManager()->SetActiveLinkManager(0);
       }
     }

   void
     BleLinkManager::StartTransmitWindow ()
     {
       // Schedule EndTransmitWindow
       // If Master:
       // Go in TX mode
       // Check if there is a packet in queue
       // If there is a packet:
       // transmit
       // else
       // send dummy packet, so Slave know he can send
       // If slave:
       // Go in RX mode
       // wait for packet from master to arrive

       NS_LOG_FUNCTION (this);
       // Safety guard: if activeLM is already pointing to THIS LM from a
       // previous window that EndTransmitWindow failed to clear (e.g. the
       // TX-busy edge case), reset it so this window can proceed normally.
       if (this->GetBBManager()->GetActiveLinkManager() == this)
       {
         NS_LOG_WARN (" StartTransmitWindow: activeLM == this from stale "
             "previous window — resetting");
         this->GetBBManager()->SetActiveLinkManager(0);
       }
       if ( this->GetBBManager()->GetActiveLinkManager() == nullptr)
       {
         this->GetBBManager()->SetActiveLinkManager(this);
         // Reset supervision-timeout counter: this window succeeded, so the
         // BLE spec requires the counter to restart from zero.
         m_missedWindowCount = 0;

         NS_LOG_INFO (this << " Start of a TransmitWindow, my Role = " 
             << expectedRole << " my state = " << GetState() 
             << " my link = " << this->GetAssociatedLink() << " this BBM = " 
             << this->GetBBManager());

         SetLastTransmitWindowTime(Simulator::Now());
         m_connEventCounter++;   // advance counter every CE, enabling Instant tracking
         // Slot timeout = CI / numLinks on this node (fair share).
         // For superframe-managed or CIG-managed LMs, use txWindow as the CE bound.
         Time slotTime;
         if (m_superframeManaged || m_cigManaged)
         {
           slotTime = GetTransmitWindowSize ();
         }
         else
         {
           // Count only links with CI <= this link's CI (peers that can
           // realistically fire in the same period).  Background links with
           // much larger CI fire rarely and should not shrink the CE budget
           // of fast path links.  (Nordic-realistic: path links get their
           // full txWindow; bg links share what remains.)
           Time myCI = GetConnInterval ();
           int numLinks = 0;
           for (auto& lm2 : this->GetBBManager()->GetAllLinkManagers())
             if ((lm2->GetExpectedRole() == MASTER_ROLE || lm2->GetExpectedRole() == SLAVE_ROLE)
                 && lm2->GetConnInterval() <= myCI)
               numLinks++;
           if (numLinks < 2) numLinks = 2;
           slotTime = GetConnInterval() / numLinks;
           // Cap CE duration to txWindow so background links don't block
           // fast path links.  Active in non-preemptive mode (Nordic model)
           // and when CIG is present.
           if (this->GetBBManager()->HasCig() || this->GetBBManager()->IsNonPreemptive())
             slotTime = std::min(slotTime, GetTransmitWindowSize());
         }
         m_endOfCurrentWindow = Simulator::Schedule (
             slotTime,
             &BleLinkManager::EndTransmitWindow,
             this);

         m_firstTransmitWindowDone = true;
         m_onePacketSend = false;
         SetMyLastMD(true);

         PrepareNextTransmitWindow ();
         ManageChannelSelection();
         if (expectedRole == MASTER_ROLE)
         {
           // Don't carry a stale keepalive dummy from the previous CE as if it
           // were an unACKed DATA frame.  Dummies carry no application data, so
           // "retransmitting" them only wastes connection events and permanently
           // blocks real DATA that is waiting in m_queue.  Only frames with
           // actual payload (LLID=0b10) should survive across window boundaries.
           if (this->GetCurrentPacket() != nullptr)
           {
             BleMacHeader bmhKA;
             this->GetCurrentPacket()->PeekHeader(bmhKA);
             if (bmhKA.GetLLID() == 0b01 && bmhKA.GetLength() == 0)
             {
               NS_LOG_INFO("StartTransmitWindow: clearing stale keepalive dummy "
                           "from previous CE — allowing queued DATA to dequeue");
               this->SetCurrentPacket(nullptr);
             }
           }
           SendNextPacket();
         }
         else if (expectedRole == SLAVE_ROLE)
         {
           Simulator::ScheduleNow(
               &BleLinkController::PrepareForReception,
               this->GetBBManager()->GetLinkController(),
               Ptr<BleLinkManager>(this));

         }
         else if (expectedRole == CONNECTIONLESS_ROLE )
         {
           
           if (this->GetState () == SCANNER)
           {
             if ((! m_queue->IsEmpty()) && ((m_advSleepCounter == 0) 
                   || (m_broadcastCollisionAvoidance == false)))
             {
               // Data in Queue to advertise 
               // ==> move to advertiser state, make sure to exit afterwards
               this->SetState (ADVERTISER);
               SendNextPacket ();
             }
             else 
             {
             Simulator::ScheduleNow(
               &BleLinkController::PrepareForReception,
               this->GetBBManager()->GetLinkController(),
               Ptr<BleLinkManager>(this));
             }
             if (m_advSleepCounter == m_advSleepMax)
             {
               m_advSleepCounter = 0;
             }
             else
             {
               m_advSleepCounter++;
             }
           }
           else
           {
             NS_LOG_ERROR ("The Link Manager is "
                 "in an impossible Connectionless State!");
             NS_ASSERT (false);
           }
         }
         else
         {
           NS_LOG_WARN ("The Link Manager is neither in Master or Slave role!");
         }
       }
       else
       {
         // Superframe (ACL-based) priority arbitration: a higher-priority link
         // whose CE anchor arrives while a lower-priority link holds the radio
         // claims the slot — but only if the active link has not yet committed
         // a real PDU to air this CE (m_onePacketSend). This mirrors how
         // MPSL/NimBLE/Zephyr grant the slot by priority and skip the loser,
         // with run-to-completion at the PDU level (never truncate an on-air
         // packet). Background links carry higher priority than path links, so
         // a colliding path CE yields; path CEs (tiny CI) fire far more often
         // so the occasional yield is harmless.
         Ptr<BleLinkManager> activeLm = this->GetBBManager()->GetActiveLinkManager();
         if (activeLm != nullptr && activeLm != this
             && m_cePriority > activeLm->GetCePriority()
             && !activeLm->GetOnePacketSend())
         {
           NS_LOG_INFO (this << " preempting lower-priority active LM " << activeLm
               << " (my prio=" << (int)m_cePriority
               << " > active prio=" << (int)activeLm->GetCePriority() << ")");
           activeLm->ForceEndTransmitWindow ();
           // Radio is now free; re-enter the grant path for this CE.
           StartTransmitWindow ();
           return;
         }

         NS_LOG_INFO (this << " The BB manager " << this->GetBBManager()
             << " is busy, this tx window will be skipped,  my link = "
             << this->GetAssociatedLink() << " Active LM = "
             << this->GetBBManager()->GetActiveLinkManager()
             << " current PHY state = " << this->GetBBManager()->GetPhyState());
         NS_ASSERT (this->GetBBManager()->GetActiveLinkManager() != this);
         NS_ASSERT (this->GetBBManager()->GetActiveLinkManager()->GetBBManager()
             == this->GetBBManager());

         // This can be false only if the active link manager 
         // is transmitting outside tx window
         NS_ASSERT (
             this->GetBBManager()->GetActiveLinkManager()
             ->IsInsideLastTransmitWindow(Simulator::Now()));

         this->GetBBManager()->GetNetDevice()->NotifyTXWindowSkipped();

         // Supervision-timeout enforcement: count consecutive skipped windows
         // for connected (non-advertising) links and drop the link once the
         // threshold is reached.  Only applies to MASTER/SLAVE roles;
         // CONNECTIONLESS (advertising) links are not connection-supervised.
         if (expectedRole == MASTER_ROLE || expectedRole == SLAVE_ROLE)
         {
           m_missedWindowCount++;
           uint32_t threshold = 1;
           Time ci = GetConnInterval();
           if (ci.GetMicroSeconds() > 0)
             threshold = (uint32_t)(GetConnSupervisionTimeout().GetMicroSeconds()
                                    / ci.GetMicroSeconds());
           if (threshold < 1) threshold = 1;
           if (m_missedWindowCount >= threshold)
           {
             NS_LOG_WARN ("Supervision timeout reached after " << m_missedWindowCount
                 << " missed windows — dropping link");
             // Schedule drop asynchronously so StartTransmitWindow fully unwinds first.
             // Pass Ptr<> so the scheduler holds a reference and the object
             // stays alive until DropLink fires (prevents use-after-free).
             Simulator::ScheduleNow (&BleLinkManager::DropLink,
                                     Ptr<BleLinkManager>(this));
             return; // do NOT reschedule; DropLink will cancel pending events
           }
         }

         SetLastTransmitWindowTime(Simulator::Now());
         PrepareNextTransmitWindow ();
         // The skipped link still consumes its next hop, but it must not
         // retune the node's shared PHY while another link owns the radio.
         ManageChannelSelection (false);
       }
     }

   void
     BleLinkManager::EndTransmitWindow ()
     {
       NS_LOG_FUNCTION (this);

       NS_LOG_INFO (this << " End of a TransmitWindow, my Role = "
           << expectedRole << " my link = " 
           << this->GetAssociatedLink() 
           << " this BBM = " << this->GetBBManager());
       
       NS_LOG_INFO ("End of a TransmitWindow");
       // set phy in standby mode after current TX / RX event is done,
       // deactive activeLinkManager in BBM
       // schedule next tx window
       if (this->GetBBManager()->GetActiveLinkManager() == nullptr)
       {
         this->GetBBManager()->GetPhy()->ChangeState(BlePhy::State::IDLE);
       }
       else if (this->expectedRole == CONNECTIONLESS_ROLE)
       {
         this->GetBBManager()->GetPhy()->ChangeState(BlePhy::State::IDLE);
         this->GetBBManager()->SetActiveLinkManager(0);
         this->SetState (SCANNER);
       }
       else if (this->GetBBManager()->GetActiveLinkManager() == this)
       {
         // Timeout fired — slave didn't respond within the slot.
         // Force-release (Zephyr CRC timeout / preemption).
         this->GetBBManager()->GetPhy()->ChangeState(BlePhy::State::IDLE);
         this->GetBBManager()->SetActiveLinkManager(0);
       }

     }

   void
     BleLinkManager::ForceEndTransmitWindow ()
     {
       if (m_endOfCurrentWindow.IsPending ())
         m_endOfCurrentWindow.Cancel ();
       if (this->GetBBManager()->GetPhy()->GetPendingEndTx().IsPending())
         this->GetBBManager()->GetPhy()->GetPendingEndTx().Cancel();
       this->GetBBManager()->GetPhy()->ChangeState(BlePhy::State::IDLE);
       this->GetBBManager()->SetActiveLinkManager(0);
     }

   bool
     BleLinkManager::IsUsedChannel (uint8_t channelIndex)
     {
       for (auto v : this->m_usedChannels) 
       {
         if (v == channelIndex)
           return true;
       }
       return false;
     }
 
   void
     BleLinkManager::SetUsedChannels (std::vector<uint8_t> usedChannels)
     {
       NS_LOG_FUNCTION (this);
       m_usedChannels = usedChannels;
     }


   void
    BleLinkManager::ManageChannelSelection (bool updatePhy)
     {
       NS_LOG_FUNCTION (this);
       m_unmappedChannelIndex = (m_lastUnmappedChannelIndex + m_hopIncrement) % 37;
       if (IsUsedChannel (m_unmappedChannelIndex)) 
         // Is unmappedChannelIndex = used channel
       {
         // Select channel index
         m_dataChannelIndex = m_unmappedChannelIndex;
       }
       else
       {
         NS_ASSERT (m_usedChannels.size() != 0);
         uint8_t remappingIndex = m_unmappedChannelIndex % m_usedChannels.size();
         // Find corresponding channelIndex (m_dataChannelIndex)
         m_dataChannelIndex = m_usedChannels.at(remappingIndex);
       }
       m_lastUnmappedChannelIndex = m_unmappedChannelIndex;
      
       if (updatePhy)
       {
         // Make sure PHY listens / sends on this channel
         this->GetBBManager()->GetPhy()->SetChannel(
             this->GetBBManager()->GetLinkController()->
             GetChannelBasedOnChannelIndex (m_dataChannelIndex));
         this->GetBBManager()->GetPhy()->SetChannelIndex(m_dataChannelIndex);
       }
       NS_LOG_INFO (this << " Current Channel Index is : " 
           << int(m_dataChannelIndex) );
     }

   void
     BleLinkManager::SetLinkDropCallback (Callback<void, Ptr<BleLinkManager>> cb)
     {
       m_linkDropCallback = cb;
     }

   void
     BleLinkManager::DropLink ()
     {
       NS_LOG_FUNCTION (this);
       // Guard: if another DropLink already cleaned up this LM (inline peer cleanup
       // from the link-partner's DropLink), bail out immediately to avoid UAF.
       if (m_linkDropDone) return;
       m_linkDropDone = true;
       // Cancel own scheduled events so no further TX windows fire.
       if (m_nextWindow.IsPending()) m_nextWindow.Cancel();
       if (m_endOfCurrentWindow.IsPending()) m_endOfCurrentWindow.Cancel();

       // Inline cleanup of the peer LM (avoids re-entrant DropLink calls).
       Ptr<BleLink> link = GetAssociatedLink();
       Ptr<BleBBManager> myBBM = GetBBManager();
       if (link != nullptr && myBBM != nullptr)
       {
         Mac16Address myAddr = myBBM->GetNetDevice()->GetAddress16();
         for (auto& peerBBM : link->GetLinkedDevices())
         {
           if (peerBBM == myBBM) continue;
           Ptr<BleLinkManager> peerLM = peerBBM->GetLinkManager(myAddr);
           if (peerLM != nullptr)
           {
             // Mark peer as done BEFORE cancelling events / removing, so
             // its stale ScheduleNow(DropLink) event (if any) returns early.
             peerLM->m_linkDropDone = true;
             if (peerLM->m_nextWindow.IsPending())
               peerLM->m_nextWindow.Cancel();
             if (peerLM->m_endOfCurrentWindow.IsPending())
               peerLM->m_endOfCurrentWindow.Cancel();
             peerBBM->RemoveLinkManager(peerLM);
             NS_LOG_WARN ("DropLink: removed peer LM from peer BBM");
           }
         }
       }

       // Fire the application-level callback ONCE for this LM.
       // The callback can identify both endpoints via GetAssociatedLink()->GetLinkedDevices().
       if (!m_linkDropCallback.IsNull())
         m_linkDropCallback (this);

       // Remove self last so the callback can still call GetBBManager().
       if (myBBM != nullptr)
         myBBM->RemoveLinkManager(this);
     }


}
