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


#ifndef BLE_LINK_MANAGER_H
#define BLE_LINK_MANAGER_H

// Includes
#include <ns3/callback.h>
#include <ns3/traced-callback.h>
#include <ns3/object.h>
#include <ns3/pointer.h>
#include <ns3/ptr.h>
#include <ns3/ble-link.h>
#include <ns3/nstime.h>
#include <ns3/constants.h>
#include <ns3/packet.h>
#include <ns3/ble-phy.h>
#include <ns3/simulator.h>
#include <ns3/multi-model-spectrum-channel.h>
#include <deque>

namespace ns3 {

  // Classes
  template <typename Item> class DropTailQueue;
  class BleBBManager;
  class BleLinkController;
  class BleNetDevice;
  class QueueItem;
/** 
 * \ingroup ble
 * \brief Implementation for the Link Manager of the BLE protocol
 * This implements the following features:
 *
 */
  class BleLinkManager : public Object
  {
    public:

      // State variable
      enum State
      {
        STANDBY, ADVERTISER, SCANNER, INITIATOR, SLAVE, MASTER
      };

      enum Role
      {
        SLAVE_ROLE, MASTER_ROLE, STANDBY_ROLE, CONNECTIONLESS_ROLE 
      };

      enum StateType
      {
        CONNECTIONLESS, CONNECTED
      };

      BleLinkManager ();
      ~BleLinkManager ();

      void DoDispose ();

      static TypeId GetTypeId (void);
      static void PrintCeDiag();

      void SetState(State state);
      State GetState();

      bool IsConnected();

      void NextState();

      // ── RACAD (H-2026-06-09): Relay Adaptive Class-Aware Drop ─────────
      // Static defaults read at LM construction time. The harness must
      // call these BEFORE creating BleNodes so every LM in the run picks
      // up the same configuration (mirrors ARID precedent
      // `s_defaultRelayAudioPriorityEnabled` pattern). Default values
      // preserve byte-identical legacy single-FIFO behavior.
      static void SetDefaultRelayClassQueueEnabled (bool v);
      static void SetDefaultVideoRelayCap          (uint32_t cap);
      static void SetDefaultAudioPromoteEnabled    (bool v);
      static bool     GetDefaultRelayClassQueueEnabled ();
      static uint32_t GetDefaultVideoRelayCap          ();
      static bool     GetDefaultAudioPromoteEnabled    ();
      // RACAD aggregate counters — summed across all LMs at end of run
      // by the harness's RTC_RESULT line. Pure telemetry; reset by
      // ResetRtcCounters() between runs.
      static uint64_t s_racadVideoEvictions;
      static uint64_t s_racadAudioDrains;

      // Setup a Link to a specific receiver with the role as 
      // expected role at the end of the setup process.

      // nbConnectionInterval == 0 means random connectioninterval
      void SetupLink(Role myRole, 
          Ptr<BleLinkManager> otherLinkManager, bool scheduled, 
          uint32_t nbTxWindowOffset, uint32_t nbConnectionInterval);

      void SetupLink(
          std::vector<Ptr<BleLinkManager>> otherLinkManagers,
          bool scheduled, uint32_t nbTxWindowOffset,
          uint32_t nbConnectionInterval, bool collAvoid);

      Ptr<BleLink> GetAssociatedLink();
      void SetAssociatedLink(Ptr<BleLink> link);

      Ptr<BleBBManager> GetBBManager();
      void SetBBManager (Ptr<BleBBManager> bbm);

      // Getters and setters for scheduling parameters
      void SetConnInterval (Time connInterval);
      void SetConnSlaveLatency (uint16_t connSlaveLatency);
      void SetConnSupervisionTimeout (Time connSupervisionTimeout);

      // CIS support: cancel any pending window timer and start a CE immediately.
      // Used by the --biri-biri CIS path upgrade to trigger on-demand forwarding.
      void TriggerWindowNow ();

      // PHY update procedure (BLE 5.x Vol 6, Part B §5.1.10).
      // Switches the PHY on the associated BlePhy and reschedules the next CE.
      void RequestPhyUpdate (BlePhy::PhyMode newMode);

      // Connection parameter update (BLE spec Vol 6 Part B §5.1.7).
      // Updates the connection interval and reschedules the next CE so the
      // new interval takes effect immediately (mirrors LL_CONNECTION_UPDATE_IND).
      void UpdateConnInterval (Time newInterval);

      // Reduce CI on this single link without affecting other links on the node.
      // Uses BleBBManager::UpdateSingleLinkCI to find a free slot.
      void UpdateSingleConnInterval (Time newInterval);

      // CIS support: cancel the pending CE timer and reschedule it to fire at
      // an exact absolute simulation time.  Used after a triggered-early CE to
      // snap the link back to its original slot offset so it does not drift
      // into another peer's CE window.
      void RescheduleAbsolute (Time absoluteTime);

      // CIG-managed flag: when true, PrepareNextTransmitWindow is suppressed so
      // the LM does not self-reschedule.  Only the CigScheduler in BleBBManager
      // drives the next firing.  This prevents ghost GATT-style timers from
      // accumulating and causing supervision-miss cascades.
      void SetCigManaged (bool v) { m_cigManaged = v; }
      bool IsCigManaged  ()       { return m_cigManaged; }

      // Superframe gating: when true, PrepareNextTransmitWindow is suppressed.
      // Only the superframe scheduler in BleBBManager drives this LM's firing.
      void SetSuperframeManaged (bool v) { m_superframeManaged = v; }
      bool IsSuperframeManaged  ()       { return m_superframeManaged; }

      // HCI-style TX-complete callback: fires each time a PDU is dequeued
      // and transmitted over the air. Used for app-level flow control.
      void SetTxCompleteCallback (ns3::Callback<void, Ptr<BleLinkManager>> cb)
      { m_txCompleteCb = cb; }

      // CIS pipeline: cancel the pending CE timer, re-anchor the transmit-window
      // offset to newOffset, and schedule the next window using offset-based
      // timing (i.e. fire at now + 1250µs + newOffset).  After that first window
      // the LM reverts to CI-based scheduling so subsequent windows fire every
      // connInterval apart, maintaining the sequential pipeline spacing.
      void ResetWindowOffset (Time newOffset);
      void SetConnEventCounter (uint16_t connEventCounter);
      void SetTransmitWindowOffset (Time transmitWindowOffset);
      void SetTransmitWindowSize (Time transmitWindowSize);

      // Pending CI update: applied atomically when m_connEventCounter reaches
      // m_pendingInstant, mirroring the BLE LL_CONNECTION_UPDATE_IND Instant field.
      void SetPendingUpdate (uint16_t instant, Time ci, Time offset);
      bool HasPendingUpdate () const { return m_pendingInstant != 0; }
      Time GetConnInterval (void);
      uint16_t GetConnSlaveLatency (void);
      Time GetConnSupervisionTimeout (void);
      uint16_t GetConnEventCounter (void);
      Time GetTransmitWindowOffset (void);
      Time GetTransmitWindowSize (void);

      /*
       * Returns the last Time that the connection was established
       * this equals the end of the last CONNECT_REQ PDU that was received.
       */
      Time GetLastTimeConnectionEstablished (void);
      void SetLastTimeConnectionEstablished (Time lasttime);

      /*
       * Returns the start of the previous transmit window.
       */
      Time GetLastTransmitWindowTime (void);
      void SetLastTransmitWindowTime (Time lasttime);



      // Returns the next time that the device can send
      // a packet over the associated link
      // Also, this time is set to be the beginning of
      // the last transmit window and will be used for the
      // calculation of the next transmit window.
      Time GetNextTransmitWindowTime (void);

      // Returns the absolute simulation time at which the next CE anchor
      // (StartTransmitWindow) is scheduled to fire on this LM, computed
      // from the pending m_nextWindow EventId via Simulator::GetDelayLeft.
      // Returns Time(0) when no CE is currently scheduled (e.g., link torn
      // down, or after a TriggerWindowNow before the next PrepareNext-
      // TransmitWindow). Read-only — does not modify any LL state.
      Time GetNextCeAnchor (void) const;

      /*
       * Returns true if 'thisTime' is inside the transmitWindow
       * that was last calculated.
       */
      bool IsInsideLastTransmitWindow (Time thisTime);

      /*
       * Put packet in the queue / buffer, so it can be transmitted
       */
      Ptr<DropTailQueue<QueueItem>> GetQueue (void);
      // Returns true if the LM queue has pending data to send.
      bool HasPendingData () const;

      // ── RACAD (H-2026-06-09) virtual-queue helpers ────────────────────
      // Single-helper discipline: ALL queue mutations go through this
      // pair (plus EvictOldestVideoFrame). The BleBBManager and the
      // SendNextPacket dequeue path use these instead of touching
      // m_queue / m_audioQueue / m_videoQueue directly. Default-off path
      // (m_relayClassQueueEnabled=false) collapses to legacy single-FIFO
      // m_queue Enqueue/Dequeue, byte-identical with the pre-RACAD code.
      //
      // EnqueueClassed: classifies `item` by inspecting the
      // BleTxClassTag on the packet (PRIORITY -> audio, VIDEO -> video,
      // BULK / no tag -> m_queue). When relayClassQueue is disabled,
      // every call routes to m_queue. Returns true on success.
      // Pass-A watch-item 5: the eviction predicate fires BEFORE the
      // enqueue; this method is the canonical site that enforces
      // evict-then-enqueue order.
      bool EnqueueClassed (Ptr<QueueItem> item);

      // DequeueNextForTx: returns the next QueueItem the LM should TX.
      // Drain order when relayClassQueue is enabled:
      //   1. m_audioQueue (when audioPromote is enabled)
      //   2. m_videoQueue
      //   3. m_queue (legacy bulk FIFO)
      // Returns nullptr if all queues are empty. When the mechanism is
      // disabled, falls through to m_queue->Dequeue() byte-identically.
      // Pass-A watch-item 6: counter increments happen AFTER successful
      // dequeue, inside this helper.
      Ptr<QueueItem> DequeueNextForTx ();

      // AnyQueueNonEmpty: OR across all three queues. Used as the MD-bit
      // and HasPendingData predicate. At default-off, the audio/video
      // queues are null/empty, so this collapses to !m_queue->IsEmpty().
      // Pass-A watch-item 1: every MD-bit / HasPendingData call site
      // routes through this helper, NOT mixed with direct m_queue
      // checks.
      bool AnyQueueNonEmpty () const;

      // EvictOldestVideoFrame: locate the smallest queued frame_id in
      // m_videoQueueShadow and remove ALL PDUs sharing that frame_id
      // from BOTH the underlying DropTailQueue and the shadow deque.
      // Returns the number of PDUs evicted. Increments
      // s_racadVideoEvictions by that count. Called only by
      // EnqueueClassed when relayClassQueue is enabled and the incoming
      // PDU is VIDEO-classed and current video depth >= videoRelayCap.
      // Pass-A watch-item 5 (evict-then-enqueue): this method runs
      // BEFORE the new arrival is appended.
      uint32_t EvictOldestVideoFrame ();

      // GetVideoQueueDepth: PDU count in m_videoQueue. Returns 0 when
      // the mechanism is disabled (m_videoQueue stays nullptr).
      uint32_t GetVideoQueueDepth () const;

      void SetCurrentPacket (Ptr<Packet> packet);
      Ptr<Packet> GetCurrentPacket (void);

      void StartTransmitWindow (void);
      void EndTransmitWindow (void);
      void ForceEndTransmitWindow (void);
      void PrepareNextTransmitWindow (void);

      void HandleTXDone (void);
      void SendNextPacket (void);

      void SetPeerHasMoreData (bool md);
      bool GetPeerHasMoreData (void);
      bool GetOnePacketSend (void) { return m_onePacketSend; }
      void SetOnePacketSend (bool v) { m_onePacketSend = v; }
      Role GetExpectedRole (void) { return expectedRole; }

      /*
       * If true: SLAVE will answer so the connection is not lost
       * if there is no data to send.
       */
      void SetKeepAliveActive (bool keepAliveActive);

      /*
       * Returns true if the device needs to send at least
       * one packet in this TX window, even though it has
       * no data in the queue
       */
      bool NeedToSendAtLeastOne();

     // void SetPreviousNeedsAck(bool needsAck);
      void SetMyLastMD(bool md); // The last md bit that I have send to peer.
      bool GetMyLastMD ();


      // Returns true if TX new data
      bool ManageSequenceNumberTX (void);
      // Returns true if RX new data
      bool ManageSequenceNumberRX (void);

      void SetSN (bool sn);
      void SetNESN (bool nesn);

      // Fix E: Store the SN and NESN fields received from the peer in a single
      // call so that ManageSequenceNumberRX and ManageSequenceNumberTX can use
      // the correct peer-supplied values instead of clobbering local state.
      //   peerSN   = SN field from the received packet header
      //              (used by ManageSequenceNumberRX for duplicate detection)
      //   peerNESN = NESN field from the received packet header
      //              (used by ManageSequenceNumberTX to detect peer's ACK)
      void SetReceivedPeerFields (bool peerSN, bool peerNESN);

      // Hop increment is used for channel selection algorithm, 
      // should be a random number
      void SetHopIncrement (uint8_t hopIncrement);

      void ManageChannelSelection ();

      bool IsUsedChannel (uint8_t channelIndex);
      void SetUsedChannels (std::vector<uint8_t> usedChannels);

      uint8_t GetCurrentChannelIndex ();

      void SetAdvSleepCounter (uint16_t cntr);
      void SetMaxAdvSleep (uint16_t max_counter);
      void SetAdvCollisionAvoidance (bool collAvoid);

      // Supervision-timeout enforcement: drop the link after too many missed windows.
      // The callback receives this LM so the caller can identify both peers and
      // clean up any application-level bookkeeping (e.g. slot maps).
      void SetLinkDropCallback (Callback<void, Ptr<BleLinkManager>> cb);
      void DropLink ();

    private:

      // This is false as long as no transmit window has past
      // sinds last connection establishment. This value is
      // set to false by the SetLastTimeConnectionEstablished()
      // function, set to true by SetLastTransmitWindowTime ()
      bool m_firstTransmitWindowDone;
      bool m_cigManaged = false;    // true ⇒ PrepareNextTransmitWindow is a no-op
      bool m_superframeManaged = false; // true ⇒ driven by superframe scheduler
      Callback<void, Ptr<BleLinkManager>> m_txCompleteCb;

      EventId m_nextWindow;
      EventId m_endOfCurrentWindow;

      State currentState;
      Role expectedRole;
      Ptr<BleLink> m_associatedLink; 
      //<! there is a link manager for each link, 
      // this is the link associated to this link manager

      Time m_lastTimeConnectionEstablished;
      Time m_lastTransmitWindowTime;

      // Scheduling parameters 
      Time m_connInterval;
      uint16_t m_connSlaveLatency;
      // Max time between two received 
      // Data packet PDUs before connection is considered lost
      Time m_connSupervisionTimeout; 
      uint16_t m_connEventCounter;
      Time m_transmitWindowOffset;
      Time m_transmitWindowSize;

      // Pending CI update (BLE Instant mechanism).
      uint16_t m_pendingInstant        = 0;
      Time     m_pendingConnInterval;
      Time     m_pendingTxWindowOffset;

      // Packet buffer
      Ptr<DropTailQueue<QueueItem>> m_queue;

      // ── RACAD (H-2026-06-09) virtual-queue state ────────────────────
      // Two additional class-aware FIFOs for audio (PRIORITY) and video
      // (subject to head-eviction). The shadow std::deque parallels
      // m_videoQueue in lockstep so the eviction helper can iterate to
      // locate all PDUs belonging to the oldest queued frame_id
      // (DropTailQueue does not expose iteration). Pass-0 adjudication
      // 3 chose the shadow deque over extending DropTailQueue to keep
      // mechanism state in hypothesis-domain.
      //
      // INVARIANT: every mutation of m_videoQueue MUST happen inside
      // EnqueueClassed / DequeueNextForTx / EvictOldestVideoFrame so the
      // shadow stays in lockstep. Pass-A watch-item 3.
      //
      // m_relayClassQueueEnabled is latched at construction time from
      // s_defaultRelayClassQueueEnabled. When false: m_audioQueue and
      // m_videoQueue stay null, the shadow stays empty, and every
      // helper short-circuits to the legacy m_queue path -> byte-
      // identical to pre-RACAD behavior. Latching at construction
      // mirrors ARID precedent so per-LM behavior is stable for the
      // lifetime of the run.
      Ptr<DropTailQueue<QueueItem>> m_audioQueue;
      Ptr<DropTailQueue<QueueItem>> m_videoQueue;
      std::deque<Ptr<QueueItem>>    m_videoQueueShadow;
      bool     m_relayClassQueueEnabled;
      uint32_t m_videoRelayCap;
      bool     m_audioPromoteEnabled;

      Ptr<BleBBManager> m_bbManager;
      Ptr<Packet> m_currentPacket;
      bool m_currentIsDummy;

      bool m_nextExpectedSequenceNumber;
      bool m_sequenceNumber;
      bool m_receivedPeerSN;   // SN from last received packet (for ManageSequenceNumberRX)
      bool m_receivedPeerNESN; // NESN from last received packet (for ManageSequenceNumberTX)
      bool m_peerHasMoreData;
      bool m_onePacketSend; 
      //m_onePacketSend is true if there was one packet send inside this TX window
      bool m_keepAliveActive;

      bool m_lastMD;

      uint16_t m_advSleepCounter; 
      // Keeps track of the number of advertising events in which 
      // this link manager cannot send a packet. 
      // Only valid if broadcastCollisionAvoidance is enabled.

      uint16_t m_advSleepMax;
      bool m_broadcastCollisionAvoidance;

      uint8_t m_lastUnmappedChannelIndex;
      uint8_t m_unmappedChannelIndex;
      uint8_t m_hopIncrement;
      uint8_t m_dataChannelIndex;
      std::vector<uint8_t> m_usedChannels;

      // Supervision-timeout enforcement
      uint32_t m_missedWindowCount;         // consecutive skipped TX windows
      uint32_t m_cePduCount = 0;
      bool m_linkDropDone = false;          // guard against double DropLink execution
      Callback<void, Ptr<BleLinkManager>> m_linkDropCallback;
  };
}
#endif /* BLE_LINK_MANAGER_H */

