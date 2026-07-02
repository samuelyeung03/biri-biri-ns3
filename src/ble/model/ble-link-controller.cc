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


#include "ble-link-controller.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"
#include "ns3/ble-phy.h"
#include "ns3/ble-latency-tag.h"
#include "ns3/log.h"
#include "ns3/ble-mac-header.h"
#include <ns3/simulator.h>
#include <cstdlib>

namespace ns3 {

namespace {
bool
BleDiagEnabled ()
{
  static const bool enabled = (std::getenv ("BLE_DIAG") != nullptr);
  return enabled;
}
}

  NS_LOG_COMPONENT_DEFINE ("BleLinkController");
  
  NS_OBJECT_ENSURE_REGISTERED (BleLinkController);

  TypeId
    BleLinkController::GetTypeId (void)
    {
      static TypeId tid = TypeId ("ns3::BleLinkController")
        .SetParent<Object> ()
        .AddConstructor<BleLinkController> ()
        // Add attributes and tracesources
        .AddTraceSource ("MacTx",
            "Trace source indicating a packet has arrived "
            "for transmission by this device",
            MakeTraceSourceAccessor (&BleLinkController::m_macTxTrace),
            "ns3::Packet::TracedCallback")
        ;
      return tid;
    }

  BleLinkController::BleLinkController ()
  {
    NS_LOG_FUNCTION (this);
    m_currentPkt = nullptr;
    retransmissionCount = 0;
  }

  BleLinkController::~BleLinkController ()
  {
    NS_LOG_FUNCTION (this);
  }

  void
    BleLinkController::DoDispose (void)
    {
      NS_LOG_FUNCTION (this);
      m_netDevice = nullptr;
      m_currentPkt = nullptr;
      retransmissionCount = 0;

    }

  /***********************
   * GETTERS AND SETTERS *
   ***********************/

  void
    BleLinkController::SetNetDevice(Ptr<BleNetDevice> netDevice)
    {
      m_netDevice = netDevice;
    }

  Ptr<BleNetDevice>
    BleLinkController::GetNetDevice()
    {
      return m_netDevice;
    }


  void
    BleLinkController::SetPhy(Ptr<BlePhy> phy)
    {
      this->GetNetDevice()->SetPhy(phy);
    }

  Ptr<BlePhy>
    BleLinkController::GetPhy()
    {
      return this->GetNetDevice()->GetPhy();
    }


  void
    BleLinkController::SetBBManager(Ptr<BleBBManager> bbManager)
    {
      this->GetNetDevice()->SetBBManager(bbManager); 
    }

  Ptr<BleBBManager>
    BleLinkController::GetBBManager()
    {
      return this->GetNetDevice()->GetBBManager();
    }

  Ptr<Packet>
    BleLinkController::GetCurrentPacket()
    {
      return this->m_currentPkt;
    }

  void
    BleLinkController::SetCurrentPacket(Ptr<Packet> packet)
    {
      NS_LOG_FUNCTION (this);
      this->m_currentPkt = packet;
    }

  uint8_t
    BleLinkController::GetRetransmissionCount ()
    {
      return this->retransmissionCount;
    }

  void
    BleLinkController::SetRetransmissionCount (uint8_t count)
    {
      this->retransmissionCount = count;
    }

  Time
    BleLinkController::GetStartTimePacket()
    {
      return startTimePacket;
    }
    
  void
    BleLinkController::SetStartTimePacket(Time time)
    {
      startTimePacket = Time(time);
    }

  void
    BleLinkController::SetCheckedAckCallback (Callback<void, 
        Ptr<Packet> > callback)
    {
      NS_LOG_FUNCTION (this);
      m_ackChecked = callback;
    }

  void
    BleLinkController::SetCheckedAckErrorCallback (Callback<void, 
        Ptr<Packet> > callback)
    {
      NS_LOG_FUNCTION (this);
      m_ackCheckedError = callback;
    }


  void 
    BleLinkController::SetAllChannels (
        std::vector<Ptr<SpectrumChannel>> allChannels)
    {
      NS_LOG_FUNCTION (this);
      m_allChannels = allChannels;
    }

  Ptr<SpectrumChannel>
    BleLinkController::GetChannelBasedOnChannelIndex (uint8_t channelIndex)
    {
      if (m_allChannels.size() == 0)
      {
        return 0;
      }
      NS_ASSERT (channelIndex < m_allChannels.size());
      return m_allChannels.at(channelIndex); 

    }



  /******************************
   * END OF GETTERS AND SETTERS *
   ******************************/

  /******************************
   * CALLBACK related functions *
   ******************************/

  void
    BleLinkController::SetGenericPhyTxStartCallback (GenericPhyTxStartCallback c)
    {
      NS_LOG_FUNCTION (this);
      m_phyMacTxStartCallback = c;
    }
  
  void
    BleLinkController::StartTransmissionNoArgs()
    {
      NS_LOG_FUNCTION(this);
      NS_ASSERT (this->GetCurrentPacket() != nullptr);

      if (StartTransmission (this->GetCurrentPacket()->Copy(), false))
      {
        retransmissionCount++;
        m_macTxTrace (this->GetCurrentPacket());
        // Get lastSend time
        lastSend = Simulator::Now();
      }
      else
      {
        NS_LOG_FUNCTION(" Start transmission failed " );
      }
    }

  bool
    BleLinkController::StartTransmission (Ptr<Packet> packet, bool ackPacket)
    {
      NS_LOG_FUNCTION (this);
      // Set parameters of phy device
      
      if (this->GetPhy()->GetState() != BlePhy::State::IDLE)
      {
        NS_LOG_WARN ("Phy is busy at the moment, "
            "not possible to change to TX state, current PHY State = " 
            << this->GetPhy()->GetState());
        return false;
      }
      return this->GetPhy()->PrepareTX (packet);
    }

  void
    BleLinkController::PrepareForReception (Ptr<BleLinkManager> lm)
    {
      NS_LOG_FUNCTION (this);
      if (this->GetBBManager()->GetActiveLinkManager() != nullptr)
      {
        if (this->GetPhy()->GetState() == BlePhy::State::IDLE)
        {
          if (BleDiagEnabled ())
          {
            NS_LOG_UNCOND ("BLE_DIAG LC_PREP_RX t=" << Simulator::Now ().GetSeconds ()
              << " node=" << this->GetNetDevice ()->GetNode ()->GetId ());
          }
          this->GetPhy()->PrepareRX();
        }
        else
          NS_LOG_WARN ("Phy is still busy, "
              "not possible to RX, current PHY state = " 
              << this->GetPhy()->GetState());
      }
      else
      {
        this->GetPhy()->ChangeState(BlePhy::State::IDLE);
      }
    }

  void
    BleLinkController::StartPacketTransmission (Ptr<BleLinkManager> lm)
    {
      NS_LOG_FUNCTION(this);
      NS_ASSERT (lm->GetCurrentPacket() != nullptr);
      if (BleDiagEnabled ())
      {
        BleMacHeader bmh;
        lm->GetCurrentPacket ()->PeekHeader (bmh);
        NS_LOG_UNCOND ("BLE_DIAG LC_TX_START t=" << Simulator::Now ().GetSeconds ()
          << " node=" << this->GetNetDevice ()->GetNode ()->GetId ()
          << " src=" << bmh.GetSrcAddr ()
          << " dst=" << bmh.GetDestAddr ()
          << " size=" << lm->GetCurrentPacket ()->GetSize ());
      }
      {
        BleLatencyTag latencyTag;
        if (lm->GetCurrentPacket ()->PeekPacketTag (latencyTag))
        {
          latencyTag.StampLcTxRequest (
              static_cast<uint32_t> (Simulator::Now ().GetMicroSeconds ()));
          lm->GetCurrentPacket ()->ReplacePacketTag (latencyTag);
        }
      }
      
      if (StartTransmission (lm->GetCurrentPacket()->Copy(), false)) 
      {
        m_macTxTrace (lm->GetCurrentPacket());
      }
      else
      {
        NS_LOG_FUNCTION(" Start transmission failed " );
      }
    }

  // Checks if a received packet is arrived correctly or 
  // needs an acknowledgement and also sends this acknowledgement
  void
    BleLinkController::CheckReceivedAckPacket (Ptr<Packet> packet,
        bool receptionError)
    {
      NS_LOG_FUNCTION (this);
      // Connectionless (Bluetooth Mesh advertising-bearer) reception: a node with NO
      // link managers at all (pure connectionless mesh node) still delivers a good
      // broadcast/own-addressed PDU up to the NetDevice. Gated on an empty link-manager
      // set so connection-oriented nodes (which always have >=1 link manager) are never
      // affected, even when their active-LM pointer is momentarily null between CEs.
      if (this->GetBBManager()->GetActiveLinkManager() == nullptr &&
          this->GetBBManager()->GetAllLinkManagers().empty())
      {
        if (!receptionError)
        {
          BleMacHeader bmh;
          packet->PeekHeader(bmh);
          if (bmh.GetDestAddr() == Mac16Address("FF:FF") ||
              bmh.GetDestAddr() == this->GetNetDevice()->GetAddress16())
          {
            m_ackChecked (packet);
          }
        }
        return;
      }
      if (this->GetBBManager()->GetActiveLinkManager() != nullptr)
      {
      if (receptionError) // Error during packet reception,
      {
        // Ber was too high
        BleMacHeader bmh;
        packet->PeekHeader(bmh); 
        if (BleDiagEnabled ())
        {
          NS_LOG_UNCOND ("BLE_DIAG LC_RX_ERR t=" << Simulator::Now ().GetSeconds ()
            << " node=" << this->GetNetDevice ()->GetNode ()->GetId ()
            << " src=" << bmh.GetSrcAddr ()
            << " dst=" << bmh.GetDestAddr ()
            << " size=" << packet->GetSize ());
        }
        
        // Ignore broadcast for error callback
        if (bmh.GetDestAddr() != Mac16Address("FF:FF") 
            || this->GetBBManager()->GetActiveLinkManager()->GetState() 
            == BleLinkManager::State::SCANNER)
        {
          NS_LOG_ERROR("Reception ERROR: packet for " << bmh.GetDestAddr() 
              << " arrived with a too high BER. Here addr: " 
              << this->GetNetDevice()->GetAddress16() 
              << " My active channel index: " << 
              (int) this->GetBBManager()->GetActiveLinkManager()
              ->GetCurrentChannelIndex());
          m_ackCheckedError (packet);
        }
      }
      else
      {
        BleMacHeader bmh;
        Ptr<BleLinkManager> lm = this->GetBBManager()->GetActiveLinkManager();
        NS_ASSERT (lm != nullptr);
        packet->PeekHeader(bmh);
        if (BleDiagEnabled ())
        {
          NS_LOG_UNCOND ("BLE_DIAG LC_RX_OK t=" << Simulator::Now ().GetSeconds ()
            << " node=" << this->GetNetDevice ()->GetNode ()->GetId ()
            << " src=" << bmh.GetSrcAddr ()
            << " dst=" << bmh.GetDestAddr ()
            << " llid=" << int (bmh.GetLLID ())
            << " len=" << int (bmh.GetLength ())); 
        }
        NS_LOG_DEBUG ("Header received. LLID = " <<
            int(bmh.GetLLID()) << " MD = " << bmh.GetMD() <<
            " SN = " << bmh.GetSN() << " NESN = " <<
            bmh.GetNESN() ); //<< " length = " << int(bmh.GetLength()));
        if (bmh.GetDestAddr() == this->GetNetDevice()->GetAddress16() ||
            bmh.GetDestAddr() == Mac16Address("FF:FF") )
        {
          if (lm->GetState() == BleLinkManager::State::SCANNER )
          {
            NS_LOG_INFO ("Received an ADVERTISING packet, length = " 
                << int(bmh.GetLength()));
            m_ackChecked (packet);
          }
          else
          {
            bool srcMatchesActiveLink = false;
            Ptr<BleLink> activeLink = lm->GetAssociatedLink();
            if (activeLink != nullptr)
            {
              for (auto peerBbm : activeLink->GetLinkedDevices())
              {
                if (peerBbm == nullptr || peerBbm->GetNetDevice() == nullptr)
                {
                  continue;
                }
                if (peerBbm->GetNetDevice()->GetAddress16() == bmh.GetSrcAddr())
                {
                  srcMatchesActiveLink = true;
                  break;
                }
              }
            }

            if (!srcMatchesActiveLink)
            {
              // In real BLE each connection event runs in its own hardware
              // timer context.  In this simulator a single activeLM pointer
              // serialises all CEs, so a slave CE can arrive while activeLM
              // still points to a master CE that fired at the same tick.
              // Recovery (unicast only): for a packet addressed directly to
              // THIS device (not broadcast), look up the LM whose associated
              // link has bmh.GetSrcAddr() as a peer and temporarily redirect
              // to it.  Broadcast frames from non-active-link peers are simply
              // discarded to avoid corrupting other links' ARQ state.
              bool doRedirect = false;
              Ptr<BleLinkManager> srcLm;
              // Keepalives (LLID=01, length=0) must NOT trigger redirect even
              // though Bug-1 fix gave them dest=myAddr.  A stale keepalive from
              // a previous CE arriving during a different CE would hijack
              // activeLM and corrupt the running CE's ARQ state.
              bool isKeepaliveFrame = (bmh.GetLLID() == 0b01 && bmh.GetLength() == 0);
              if (!isKeepaliveFrame
                  && bmh.GetDestAddr() == this->GetNetDevice()->GetAddress16())
              {
                srcLm = this->GetBBManager()->GetLinkManager(bmh.GetSrcAddr());
                if (srcLm != nullptr && srcLm->GetAssociatedLink() != nullptr
                    && srcLm->GetAssociatedLink()->GetLinkType()
                           != BleLink::LinkType::BROADCAST)
                {
                  // Verify srcLm actually has this src as a peer (GetLinkManager
                  // returns a fresh object when not found).
                  for (auto peerBbm : srcLm->GetAssociatedLink()->GetLinkedDevices())
                  {
                    if (peerBbm && peerBbm->GetNetDevice()
                        && peerBbm->GetNetDevice()->GetAddress16() == bmh.GetSrcAddr())
                    {
                      doRedirect = true;
                      break;
                    }
                  }
                }
              }
              if (!doRedirect)
              {
                NS_LOG_INFO ("Ignoring packet from non-peer source "
                    << bmh.GetSrcAddr() << " dst=" << bmh.GetDestAddr()
                    << " (not unicast-to-me or no matching LM)");
                // Radio stays in RX — do NOT call ChangeState(IDLE) here.
                return;
              }
              // Redirect: process this unicast packet under the correct LM.

              this->GetBBManager()->SetActiveLinkManager(srcLm);
              lm = srcLm;
            }

            bool keepAlive = (bmh.GetLLID() == 0b01) 
              && (bmh.GetLength() == 0);

            // Acknowledgements and flow control.
            // Fix E: provide both peer ARQ fields via the correct method so
            // local tracking state (m_sequenceNumber, m_nextExpectedSequenceNumber)
            // is preserved.  The old SetNESN/SetSN calls overwrote those locals
            // with peer values, making both ManageSequenceNumber* comparisons
            // meaningless (comparing two peer values against each other).
            lm->SetReceivedPeerFields(bmh.GetSN(), bmh.GetNESN());
            lm->NotifyTxCompleteIfAcked();
            bool receivedNew = lm->ManageSequenceNumberRX();
            if (receivedNew)
            {
              lm->SetPeerHasMoreData(bmh.GetMD());
              if (keepAlive)
              {
                NS_LOG_INFO ("Received a Keep Alive packet");
              }
              else // Received data, callback upper layers
              {
                //NS_ASSERT (bmh.GetLength() > 0);
                NS_LOG_INFO ("Received a data packet, length = " 
                    << int(bmh.GetLength()));
                m_ackChecked (packet);
              }
            }
            else
            {
              NS_LOG_INFO ("Received an old packet, will be ignored");
            }
 
            // Set phy back to IDLE
            this->GetPhy()->ChangeState(BlePhy::State::IDLE);
            
            // In real BLE the slave ALWAYS sends at least one PDU per
            // connection event, carrying its current NESN back to the master.
            // Without this the master never learns the slave's NESN, so the
            // master's m_receivedPeerNESN is stuck at its initial value and
            // the ARQ SN never advances beyond the first packet.
            bool slaveMustRespond =
              (lm->GetExpectedRole() == BleLinkManager::SLAVE_ROLE
               && !lm->GetOnePacketSend());
            
            // Check if I need to send another packet
            if (! (lm->GetMyLastMD() == false && bmh.GetMD() == false && keepAlive)
                || slaveMustRespond)
            {
              if (! (lm->GetState() == BleLinkManager::State::SCANNER))
              {
                Simulator::Schedule(
                    MicroSeconds(T_IFS),&BleLinkManager::SendNextPacket, lm);
              }
            }
            else
            {
              NS_LOG_INFO ("This connection event is closed");
              lm->SetPeerHasMoreData(false);
              this->GetBBManager()->SetActiveLinkManager(0);
            }
          }
        }
        else // packet was not for me
        {
          NS_LOG_INFO ("Received a packet that was not for me");
        }
      }
      }
    }
}
