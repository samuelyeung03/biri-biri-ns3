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
#include <ns3/mac16-address.h>
#include <ns3/queue.h>
#include <ns3/drop-tail-queue.h>
#include <ns3/queue-item.h>
#include <ns3/multi-model-spectrum-channel.h>
#include "ble-tx-class-tag.h"
#include "ble-tx-frame-tag.h"

namespace ns3 {

  NS_LOG_COMPONENT_DEFINE ("BleLinkManager");

  NS_OBJECT_ENSURE_REGISTERED (BleLinkManager);

  // ── RACAD (H-2026-06-09): Relay Adaptive Class-Aware Drop ──────────────
  // Static-storage defaults read at LM construction time. Default values
  // preserve byte-identical legacy single-FIFO behavior; the harness sets
  // these from main() AFTER CLI parse and BEFORE InstallBleNodes per the
  // ARID-precedent ordering invariant. See coding_plan-RACAD.md.
  namespace {
    bool     s_defaultRelayClassQueueEnabled = false;
    uint32_t s_defaultVideoRelayCap          = 4;
    bool     s_defaultAudioPromoteEnabled    = true;
  } // namespace

  void
    BleLinkManager::SetDefaultRelayClassQueueEnabled (bool v)
    { s_defaultRelayClassQueueEnabled = v; }

  void
    BleLinkManager::SetDefaultVideoRelayCap (uint32_t cap)
    { s_defaultVideoRelayCap = cap; }

  void
    BleLinkManager::SetDefaultAudioPromoteEnabled (bool v)
    { s_defaultAudioPromoteEnabled = v; }

  bool
    BleLinkManager::GetDefaultRelayClassQueueEnabled ()
    { return s_defaultRelayClassQueueEnabled; }

  uint32_t
    BleLinkManager::GetDefaultVideoRelayCap ()
    { return s_defaultVideoRelayCap; }

  bool
    BleLinkManager::GetDefaultAudioPromoteEnabled ()
    { return s_defaultAudioPromoteEnabled; }

  // RACAD aggregate counters — pure telemetry, reset by harness.
  uint64_t BleLinkManager::s_racadVideoEvictions = 0;
  uint64_t BleLinkManager::s_racadAudioDrains    = 0;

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

    // ── RACAD (H-2026-06-09) per-LM state latch ─────────────────────────
    // Latch the class-static defaults at construction so per-LM behavior
    // is stable for the lifetime of the run, mirroring ARID precedent.
    // Default values (relayClassQueueEnabled=false) make the audio /
    // video virtual queues stay null -> AnyQueueNonEmpty / EnqueueClassed
    // / DequeueNextForTx collapse to the legacy m_queue path
    // byte-identically.
    m_relayClassQueueEnabled = s_defaultRelayClassQueueEnabled;
    m_videoRelayCap          = s_defaultVideoRelayCap;
    m_audioPromoteEnabled    = s_defaultAudioPromoteEnabled;
    if (m_relayClassQueueEnabled)
    {
      Ptr<DropTailQueue<QueueItem>> aBuf = CreateObject<DropTailQueue<QueueItem>> ();
      aBuf->SetMaxSize (QueueSize (QUEUE_SIZE_PACKETS));
      m_audioQueue = aBuf;
      Ptr<DropTailQueue<QueueItem>> vBuf = CreateObject<DropTailQueue<QueueItem>> ();
      vBuf->SetMaxSize (QueueSize (QUEUE_SIZE_PACKETS));
      m_videoQueue = vBuf;
    }
  }

  void
    BleLinkManager::DoDispose () {
      NS_LOG_FUNCTION (this);
      m_queue = nullptr;
      m_audioQueue = nullptr;
      m_videoQueue = nullptr;
      m_videoQueueShadow.clear ();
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
      // RACAD (H-2026-06-09): OR over all three virtual queues. At
      // default-off path, m_audioQueue and m_videoQueue stay null so
      // AnyQueueNonEmpty() collapses to !m_queue->IsEmpty(),
      // byte-identical with pre-RACAD behavior.
      return AnyQueueNonEmpty () || (m_currentPacket != nullptr);
    }

  // ── RACAD (H-2026-06-09) helpers ─────────────────────────────────────

  bool
    BleLinkManager::AnyQueueNonEmpty () const
    {
      // OR over all three virtual queues. Each null/IsEmpty check
      // short-circuits cleanly, so default-off (audio/video null) reads
      // exactly like the legacy single-FIFO check.
      if (m_queue && !m_queue->IsEmpty ()) return true;
      if (m_audioQueue && !m_audioQueue->IsEmpty ()) return true;
      if (m_videoQueue && !m_videoQueue->IsEmpty ()) return true;
      return false;
    }

  uint32_t
    BleLinkManager::GetVideoQueueDepth () const
    {
      if (!m_relayClassQueueEnabled || !m_videoQueue) return 0;
      return m_videoQueue->GetCurrentSize ().GetValue ();
    }

  bool
    BleLinkManager::EnqueueClassed (Ptr<QueueItem> item)
    {
      NS_ASSERT (item);
      // Default-off path: route every item to the legacy m_queue. This
      // is the byte-identity collapse — the audio/video queues are
      // never touched, so the LM behaves exactly like pre-RACAD.
      if (!m_relayClassQueueEnabled)
      {
        bool ok = m_queue->Enqueue (item);
        if (!ok)
        {
          m_queue->Dequeue ();
          ok = m_queue->Enqueue (item);
        }
        return ok;
      }

      // Mechanism-on path: classify by tag.
      Ptr<Packet> pkt = item->GetPacket ();
      BleTxClassTag classTag;
      bool hasTag = pkt && pkt->PeekPacketTag (classTag);
      BleTxClassTag::Class cls =
          hasTag ? classTag.GetClass () : BleTxClassTag::BULK;

      if (cls == BleTxClassTag::PRIORITY)
      {
        bool ok = m_audioQueue->Enqueue (item);
        if (!ok)
        {
          m_audioQueue->Dequeue ();
          ok = m_audioQueue->Enqueue (item);
        }
        return ok;
      }
      if (cls == BleTxClassTag::VIDEO)
      {
        // Eviction predicate (Pass-A watch-item 5): evict BEFORE the
        // new arrival is appended, so the new PDU is never the one
        // dropped. The cap is read from per-LM state so iter-1 sweeps
        // (architect-brief 2-8 range) can re-tune without re-building.
        if (m_videoQueue->GetCurrentSize ().GetValue () >= m_videoRelayCap)
        {
          EvictOldestVideoFrame ();
        }
        bool ok = m_videoQueue->Enqueue (item);
        if (!ok)
        {
          m_videoQueue->Dequeue ();
          if (!m_videoQueueShadow.empty ()) m_videoQueueShadow.pop_front ();
          ok = m_videoQueue->Enqueue (item);
        }
        if (ok)
        {
          // Shadow lockstep (Pass-A watch-item 3): every push to
          // m_videoQueue is mirrored in the shadow deque so the
          // eviction helper can iterate.
          m_videoQueueShadow.push_back (item);
        }
        return ok;
      }
      // BULK / no tag — legacy bulk path.
      bool ok = m_queue->Enqueue (item);
      if (!ok)
      {
        m_queue->Dequeue ();
        ok = m_queue->Enqueue (item);
      }
      return ok;
    }

  Ptr<QueueItem>
    BleLinkManager::DequeueNextForTx ()
    {
      // Default-off: legacy m_queue dequeue, byte-identical.
      if (!m_relayClassQueueEnabled)
      {
        if (m_queue && !m_queue->IsEmpty ()) return m_queue->Dequeue ();
        return nullptr;
      }

      // Audio drains first when audioPromote is on. Pass-A watch-item
      // 6: counter increments AFTER the dequeue actually succeeds.
      if (m_audioPromoteEnabled && m_audioQueue && !m_audioQueue->IsEmpty ())
      {
        Ptr<QueueItem> q = m_audioQueue->Dequeue ();
        if (q)
        {
          ++s_racadAudioDrains;
          return q;
        }
      }
      if (m_videoQueue && !m_videoQueue->IsEmpty ())
      {
        Ptr<QueueItem> q = m_videoQueue->Dequeue ();
        if (q)
        {
          // Shadow lockstep: pop the front of the shadow deque so it
          // tracks m_videoQueue's head. Note: in the rare case where
          // the head shadow item is a different Ptr (should never
          // happen given the single-helper discipline), we still
          // pop_front to keep the count aligned.
          if (!m_videoQueueShadow.empty ())
          {
            m_videoQueueShadow.pop_front ();
          }
          return q;
        }
      }
      // When audioPromote is off, audio falls through to here and
      // drains AFTER video in this branch. (Spec-conformant: drain
      // order is implementation-defined per memory_facts ARID ship.)
      if (!m_audioPromoteEnabled && m_audioQueue && !m_audioQueue->IsEmpty ())
      {
        Ptr<QueueItem> q = m_audioQueue->Dequeue ();
        if (q)
        {
          ++s_racadAudioDrains;
          return q;
        }
      }
      if (m_queue && !m_queue->IsEmpty ()) return m_queue->Dequeue ();
      return nullptr;
    }

  uint32_t
    BleLinkManager::EvictOldestVideoFrame ()
    {
      // Only meaningful when the mechanism is enabled and the video
      // queue has content. Default-off short-circuits to 0.
      if (!m_relayClassQueueEnabled || !m_videoQueue || m_videoQueueShadow.empty ())
      {
        return 0;
      }

      // Find the smallest queued frame_id by scanning the shadow.
      uint32_t oldestFrameId = UINT32_MAX;
      bool found = false;
      for (const auto& it : m_videoQueueShadow)
      {
        Ptr<Packet> p = it->GetPacket ();
        BleTxFrameTag ft;
        if (p && p->PeekPacketTag (ft))
        {
          if (!found || ft.GetFrameId () < oldestFrameId)
          {
            oldestFrameId = ft.GetFrameId ();
            found = true;
          }
        }
      }
      if (!found)
      {
        // No frame_id found (mis-tagged); fall back to head drop so we
        // still bound the queue.
        Ptr<QueueItem> head = m_videoQueue->Dequeue ();
        if (!head) return 0;
        m_videoQueueShadow.pop_front ();
        ++s_racadVideoEvictions;
        return 1;
      }

      // Filter the underlying queue + shadow in lockstep, dropping
      // every PDU whose frame_id matches oldestFrameId. We rebuild
      // both stores in order to preserve the surviving FIFO order.
      std::deque<Ptr<QueueItem>> survivors;
      uint32_t evicted = 0;
      // Drain m_videoQueue completely, comparing each dequeued item
      // against the shadow's head (they should be in lockstep).
      // Re-enqueue survivors.
      while (!m_videoQueue->IsEmpty ())
      {
        Ptr<QueueItem> it = m_videoQueue->Dequeue ();
        if (!it) break;
        Ptr<Packet> p = it->GetPacket ();
        BleTxFrameTag ft;
        bool tagged = p && p->PeekPacketTag (ft);
        if (tagged && ft.GetFrameId () == oldestFrameId)
        {
          ++evicted;
        }
        else
        {
          survivors.push_back (it);
        }
      }
      m_videoQueueShadow.clear ();
      for (const auto& s : survivors)
      {
        m_videoQueue->Enqueue (s);
        m_videoQueueShadow.push_back (s);
      }
      // Pass-A watch-item 6: counter bumps AFTER actual eviction.
      s_racadVideoEvictions += evicted;
      return evicted;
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

   Time
    BleLinkManager::GetNextCeAnchor (void) const
    {
      // Read-only accessor: surfaces the absolute fire time of the pending
      // CE event. Used by app-layer source-pacing policies (AAS) to align
      // emission to the upcoming source-to-relay1 CE anchor.
      // Returns Time(0) when no event is pending (Simulator::GetDelayLeft
      // returns zero for non-running events per simulator.h).
      if (!m_nextWindow.IsPending()) return Time (0);
      return Simulator::Now () + Simulator::GetDelayLeft (m_nextWindow);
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
     BleLinkManager::SendNextPacket()
     {
       NS_LOG_FUNCTION (this);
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
             // RACAD (H-2026-06-09): use the helper trio so the LM can
             // drain audio first / video / bulk per the class-aware
             // policy when relayClassQueue is enabled. At default-off,
             // DequeueNextForTx falls through to m_queue->Dequeue()
             // byte-identically, and AnyQueueNonEmpty collapses to
             // !m_queue->IsEmpty(). Pass-A watch-item 1 (MD-bit OR
             // helper consistency).
             if (AnyQueueNonEmpty ())
             {
               BleMacHeader bmh1;
               Ptr<QueueItem> item = DequeueNextForTx ();
               NS_ASSERT (item);
               NS_LOG_DEBUG ("New packet set as current packet. "
                   "This new packet is not a dummy / Keep Alive Packet. "
                   "Packets left in the queue: "
                   << m_queue->GetCurrentSize());
               Ptr<Packet> packet = item->GetPacket();
               packet->RemoveHeader(bmh1);


               if (this->GetState() == ADVERTISER)
               {
                 // If advertising, dest address needs to be broadcast address
                 NS_ASSERT (bmh1.GetDestAddr() == Mac16Address("ff:ff"));
               }

               bmh1.SetLLID(0b10);
               bmh1.SetNESN(m_nextExpectedSequenceNumber);
               bmh1.SetSN(m_sequenceNumber);
               // More data to send — OR over all virtual queues so the
               // MD bit reflects audio/video pendings too when RACAD
               // is on. At default-off, AnyQueueNonEmpty collapses
               // to the legacy single-queue check.
               bmh1.SetMD(AnyQueueNonEmpty ());
               this->SetMyLastMD(AnyQueueNonEmpty ());
               //bmh1.SetLength(item->GetPacket ()->GetSize());
               bmh1.SetLength(1);
               packet->AddHeader(bmh1);
               this->SetCurrentPacket (packet);
               m_onePacketSend =true;
               if (!m_txCompleteCb.IsNull ())
                 m_txCompleteCb (Ptr<BleLinkManager>(this));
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
                 // RACAD (H-2026-06-09): MD-bit ledger uses the OR
                 // helper so audio/video pendings count when the
                 // mechanism is on (Pass-A watch-item 1).
                 this->SetMyLastMD(AnyQueueNonEmpty ());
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
                     this);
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
         if (m_endOfCurrentWindow.IsPending())
           m_endOfCurrentWindow.Cancel();
         Time slotTime;
         if (m_superframeManaged || m_cigManaged)
         {
           // Extend by one PDU round-trip, but cap total CE at txWindow.
           Time elapsed = Simulator::Now () - GetLastTransmitWindowTime ();
           Time remaining = GetTransmitWindowSize () - elapsed;
           slotTime = std::min (MicroSeconds (1500), remaining);
           if (slotTime <= MicroSeconds (0))
           {
             this->GetBBManager()->SetActiveLinkManager(0);
             return;
           }
         }
         else
         {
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
          if (m_endOfCurrentWindow.IsPending()) m_endOfCurrentWindow.Cancel();
          m_endOfCurrentWindow = Simulator::Schedule(MicroSeconds(1500),
              &BleLinkManager::EndTransmitWindow, this);
          this->GetBBManager()->GetLinkController()->PrepareForReception(this);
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
           int numLinks = 0;
           for (auto& lm2 : this->GetBBManager()->GetAllLinkManagers())
             if (lm2->GetExpectedRole() == MASTER_ROLE || lm2->GetExpectedRole() == SLAVE_ROLE)
               numLinks++;
           if (numLinks < 2) numLinks = 2;
           slotTime = GetConnInterval() / numLinks;
           // Cap non-CIG CE duration so background links don't block CIG fires.
           if (this->GetBBManager()->HasCig())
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
         ManageChannelSelection ();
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
     BleLinkManager::ManageChannelSelection ()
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
      
       // Make sure PHY listens / sends on this channel
       this->GetBBManager()->GetPhy()->SetChannel(
           this->GetBBManager()->GetLinkController()->
           GetChannelBasedOnChannelIndex (m_dataChannelIndex));
       this->GetBBManager()->GetPhy()->SetChannelIndex(m_dataChannelIndex);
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

