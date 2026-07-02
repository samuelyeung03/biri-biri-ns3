/* -*- Mode:Ci++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2009 CTTC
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
 * Author: Nicola Baldo <nbaldo@cttc.es>
 * Author: Stijn Geysen <stijn.geysen@student.kuleuven.be>
 *          Based on the lora ns-3 module written by Brecht Reynders.
 *          This module can be found here:
 *https://github.com/networkedsystems/lora-ns3/blob/master/model/lora-mac-header.h
 */

#include "ble-phy.h"
#include "ble-spectrum-signal-parameters.h"
#include <ns3/ble-net-device.h>
#include <ns3/ble-bb-manager.h>
#include <ns3/ble-mac-header.h>
#include <ns3/ble-latency-tag.h>
#include <ns3/object.h>
#include <ns3/spectrum-phy.h>
#include <ns3/net-device.h>
#include <ns3/mobility-model.h>
#include <ns3/spectrum-value.h>
#include <ns3/spectrum-channel.h>
#include <ns3/log.h>
#include <ns3/spectrum-model.h>
#include <ns3/antenna-model.h>
#include <ns3/simulator.h>
#include <ns3/event-id.h>
#include <ns3/random-variable-stream.h>
#include <ns3/double.h>
#include <ns3/boolean.h>
#include <ns3/enum.h>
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

	NS_LOG_COMPONENT_DEFINE ("BlePhy");

	NS_OBJECT_ENSURE_REGISTERED (BlePhy);


	TypeId
		BlePhy::GetTypeId (void)
		{
			static TypeId tid = TypeId ("ns3::BlePhy")
				.SetParent<Object> ()
				.AddConstructor<BlePhy> ()
				.AddAttribute ("EnableErrorModel",
				               "Enable BLE PHY bit-error model (set false for ideal channel)",
				               BooleanValue (true),
				               MakeBooleanAccessor (&BlePhy::m_enableErrorModel),
				               MakeBooleanChecker ())
				.AddAttribute ("CoChanRejection",
				               "Co-channel rejection ratio (linear power ratio; 12.6 ~= 11 dB). "
				               "Shared capture threshold applied identically to every system's "
				               "StartRx collision resolution, so cross-system comparisons are "
				               "channel-fair and the capture threshold can be swept.",
				               DoubleValue (12.6),
				               MakeDoubleAccessor (&BlePhy::m_coChanRejection),
				               MakeDoubleChecker<double> (1.0))
				.AddAttribute ("ConnectionlessRx",
				               "Accept broadcast (FF:FF) PDUs from any in-range neighbor without "
				               "an ACL link (models the Bluetooth Mesh advertising bearer). "
				               "Default false: connection-oriented systems keep the strict "
				               "per-link RX admission filter.",
				               BooleanValue (false),
				               MakeBooleanAccessor (&BlePhy::m_connectionlessRx),
				               MakeBooleanChecker ())
				.AddAttribute ("PhyMode",
				               "BLE PHY mode: 0=1M, 1=2M, 2=CodedS8, 3=CodedS2",
				               EnumValue (BlePhy::PHY_1M),
				               MakeEnumAccessor<BlePhy::PhyMode> (&BlePhy::m_phyMode),
				               MakeEnumChecker (BlePhy::PHY_1M,       "1M",
				                                BlePhy::PHY_2M,       "2M",
				                                BlePhy::PHY_CODED_S8, "CodedS8",
				                                BlePhy::PHY_CODED_S2, "CodedS2"))
				;
			return tid;
		}

	BlePhy::BlePhy ()
	{
		NS_LOG_FUNCTION (this);
        m_currentState = IDLE;
		m_k = 1.38e-23;
		m_temperature = 273;
		m_bandWidth = BANDWIDTH;
			 m_antenna = nullptr;
		m_phyMode = PHY_1M;
		m_mobility = 0;
		m_channelIndex = 20;
		m_receiver = false;
		m_channel = nullptr;
		m_netDevice = nullptr;
		m_enableErrorModel = true;
		m_coChanRejection = 12.6;   // 11 dB co-channel capture; overridable via attribute
		m_connectionlessRx = false; // strict per-link RX admission unless enabled for mesh
		m_random=CreateObject<UniformRandomVariable> ();
		m_channelSelector=CreateObject<UniformRandomVariable> ();
		m_random->SetAttribute ("Min",DoubleValue(0.0));
		m_random->SetAttribute ("Max",DoubleValue(1.0));
		m_equivalentNoiseTemperature = 293;
		m_power = 0.001;
                // 1 mW = 0 dBm — typical BLE device TX power.
                // BLE spec range: -20 dBm (0.01 mW) to +20 dBm (100 mW).
			 m_errorModel =CreateObject<BleErrorModel> (); 
		InitTxPowerSpectralDensity (m_channelIndex,m_power); //0.001);
		m_receivingPower = Create<SpectrumValue> (m_txPsd->GetSpectrumModel ());
	}

	BlePhy::~BlePhy ()
	{
		NS_LOG_FUNCTION (this);
		m_netDevice = nullptr;
		m_mobility = 0;
		m_channel = nullptr;
			 m_antenna = nullptr;
		m_txPsd = 0;
	}

	void
		BlePhy::SetDevice (Ptr<NetDevice> d)
		{
			NS_LOG_FUNCTION (this);
			m_netDevice = d;
		}

	Ptr<NetDevice>
		BlePhy::GetDevice () const
		{
			NS_LOG_FUNCTION (this);
			return m_netDevice;
		}

    Ptr<BleBBManager>
      BlePhy::GetBBManager ()
      {
        NS_LOG_FUNCTION (this);
        Ptr<BleNetDevice> nd = DynamicCast<BleNetDevice> (this->GetDevice());
        return nd->GetBBManager ();
      }
	void
		BlePhy::SetMobility (Ptr<MobilityModel> m)
		{
			NS_LOG_FUNCTION (this);
			m_mobility = m;
		}

	Ptr<MobilityModel>
		BlePhy::GetMobility () const
		{
			return m_mobility;
		}

	void
		BlePhy::SetChannel (Ptr<SpectrumChannel> c)
		{
			NS_LOG_FUNCTION (this);
			c->AddRx(this);
			m_channel = c;
		}

    Ptr<SpectrumChannel>
		BlePhy::GetChannel ()
        {
          return m_channel;
        }

	void
		BlePhy::InitTxPowerSpectralDensity (uint8_t channeloffset, double power)
		{
			NS_LOG_FUNCTION (this);
			Bands bands;
			for (int i= 0; i < NB_BANDS+6;i++){ //0 to 40
				BandInfo bi;
                bi.fc = 2402e6+(i-3)*BANDWIDTH;
				bi.fl = bi.fc-BANDWIDTH/2;
				bi.fh = bi.fc+BANDWIDTH/2;
				bands.push_back (bi);
			}
			Ptr<SpectrumModel> sm = Create<SpectrumModel> (bands);
			m_txPsd = Create <SpectrumValue> (sm);
			double txPowerDensity = power;
//			channeloffset = 0;
            NS_ASSERT(channeloffset >= 0);
            NS_ASSERT(channeloffset <= 40);
			(*m_txPsd)[channeloffset + 3] = txPowerDensity*0.7737; 
			(*m_txPsd)[channeloffset + 2] = txPowerDensity*0.0787;
			(*m_txPsd)[channeloffset + 1] = txPowerDensity*0.0140;
			(*m_txPsd)[channeloffset + 0] = txPowerDensity*0.0059;
			(*m_txPsd)[channeloffset + 4] = txPowerDensity*0.0787;
			(*m_txPsd)[channeloffset + 5] = txPowerDensity*0.0140;
			(*m_txPsd)[channeloffset + 6] = txPowerDensity*0.0059;
		}

	void
		BlePhy::SetTxPowerSpectralDensity (uint8_t channeloffset, double power)
		{
			NS_LOG_FUNCTION(this << channeloffset << power);
			double txPowerDensity = power/m_bandWidth;
			//reset m_txPsd
			for (uint32_t i = 0; i<NB_BANDS+6; i++) //40
			{
				(*m_txPsd)[i]=0;
			}
            NS_ASSERT(channeloffset >= 0);
            NS_ASSERT(channeloffset <= 40);
			(*m_txPsd)[channeloffset + 3] = txPowerDensity*0.7737; 
			(*m_txPsd)[channeloffset + 2] = txPowerDensity*0.0787;
			(*m_txPsd)[channeloffset + 1] = txPowerDensity*0.0140;
			(*m_txPsd)[channeloffset + 0] = txPowerDensity*0.0059;
			(*m_txPsd)[channeloffset + 4] = txPowerDensity*0.0787;
			(*m_txPsd)[channeloffset + 5] = txPowerDensity*0.0140;
			(*m_txPsd)[channeloffset + 6] = txPowerDensity*0.0059;
		}

	Ptr<const SpectrumModel>
		BlePhy::GetRxSpectrumModel () const
		{
			NS_LOG_FUNCTION (this);
			return m_txPsd->GetSpectrumModel ();
		}

    void
      BlePhy::SetRxSpectrumModel (Ptr<const SpectrumModel> model)
      {
        m_txPsd = 0;
        m_txPsd = Create <SpectrumValue> (model);
        m_receivingPower = Create<SpectrumValue> (m_txPsd->GetSpectrumModel ());
      }

	void
		BlePhy::SetRxAntenna (Ptr<AntennaModel> a)
		{
			NS_LOG_FUNCTION (this);
			m_antenna = a;
		}

	Ptr<AntennaModel>
		BlePhy::GetRxAntenna () const
		{
			NS_LOG_FUNCTION (this);
			return m_antenna;
		}

	Ptr<Object>
		BlePhy::GetAntenna () const
		{
			NS_LOG_FUNCTION (this);
			return m_antenna;
		}

    void
		BlePhy::SetTransmissionEndCallback (Callback<void, 
            Ptr<const Packet> > callback)
		{
			NS_LOG_FUNCTION (this);
			m_transmissionEnd = callback;
		}

	void
		BlePhy::SetReceptionStartCallback (Callback<void> callback)
		{
			NS_LOG_FUNCTION (this);
			m_ReceptionStart = callback;
		}

	void 
		BlePhy::SetReceptionErrorCallback (Callback<void> callback)
		{
			NS_LOG_FUNCTION (this);
			m_ReceptionError = callback;
		}

	void
		BlePhy::SetReceptionEndCallback (Callback<void,Ptr<Packet>, bool > callback)
		{
			NS_LOG_FUNCTION (this);
			m_ReceptionEnd = callback;
		}

	bool
		BlePhy::StartTx (Ptr<Packet> packet)
		{
			NS_LOG_FUNCTION (this);
			if(this->GetState() == BlePhy::State::TX)
			{
							if (BleDiagEnabled ())
							{
								NS_LOG_UNCOND ("BLE_DIAG PHY_TX_START t=" << Simulator::Now ().GetSeconds ()
									<< " node=" << this->GetDevice ()->GetNode ()->GetId ()
									<< " size=" << packet->GetSize ()
									<< " ch=" << int (m_channelIndex));
							}
              this->ChangeState(BlePhy::State::TX_BUSY);
				Ptr<BleSpectrumSignalParameters> txParams =
                  Create<BleSpectrumSignalParameters> ();
                // BLE on-air time (Vol 6 Part B §2.2):
                //   1M PHY: preamble(1B) + AA(4B) + PDU_hdr(2B) + payload + CRC(3B) = +10B
                //   2M PHY: preamble(2B) + AA(4B) + PDU_hdr(2B) + payload + CRC(3B) = +11B
                //   Coded : same fixed overhead as 1M (FEC applied to PDU+CRC only)
	                txParams->duration = GetTxDurationForBytes (packet->GetSize ());
                {
                  BleLatencyTag latencyTag;
                  if (packet->PeekPacketTag (latencyTag))
                  {
                    latencyTag.StampPhyTxStart (
                        static_cast<uint32_t> (Simulator::Now ().GetMicroSeconds ()),
                        static_cast<uint32_t> (txParams->duration.GetMicroSeconds ()));
                    packet->ReplacePacketTag (latencyTag);
                  }
                }
				txParams->packet = packet;
				txParams->txPhy = GetObject<SpectrumPhy> ();
                SetTxPowerSpectralDensity(m_channelIndex,m_power);
				txParams->psd = m_txPsd;
				txParams->txAntenna = m_antenna;
				txParams->SetChannel(m_channelIndex);
                NS_ASSERT(m_channel != nullptr);
				m_channel->StartTx (txParams);
				m_pendingEndTx = Simulator::Schedule(txParams->duration,
                    &BlePhy::EndTx,this,packet->Copy());
                NS_LOG_INFO ("EndTx event scheduled in: " << txParams->duration);
				return true;
			}
			return false;  
		}

	void 
	BlePhy::EndTx (Ptr<Packet> packet)
	{
      NS_LOG_FUNCTION (this);
	if (BleDiagEnabled ())
	{
				NS_LOG_UNCOND ("BLE_DIAG PHY_TX_END t=" << Simulator::Now ().GetSeconds ()
					<< " node=" << this->GetDevice ()->GetNode ()->GetId ()
	    << " size=" << packet->GetSize ());
	}
      this->ChangeState(BlePhy::State::IDLE);
			Ptr<BleLinkManager> activeLm = this->GetBBManager()->GetActiveLinkManager();
			if (activeLm != nullptr)
			{
				activeLm->HandleTXDone();
			}
			else
			{
				NS_LOG_WARN ("TX ended but no active link manager is available");
			}
      NS_LOG_INFO ("Packet transmission done");
      m_transmissionEnd (packet);
	}


	void
		BlePhy::StartRx (Ptr<SpectrumSignalParameters> params)
		{
          NS_LOG_FUNCTION (this);
			// Accept RX_BUSY (normal) OR RX (warmup) when we have an active
			// MASTER or SLAVE connection event.  In real BLE hardware, the RF
			// front-end locks onto an incoming preamble during the 50µs setup
			// phase — a preamble arriving while state==RX should not be dropped.
			//
			// For MASTER role: only promote on frames from the active CE's own
			// peer — otherwise a keepalive from a sibling CE arriving during
			// warmup triggers the activeLM redirect and corrupts the ARQ state.
			//
			// For SLAVE role: always promote — a slave has exactly one master
			// and must catch the master's TX that arrives during RX setup.
			bool rxReady = (this->GetState() == BlePhy::State::RX_BUSY);
			if (!rxReady
			    && (this->GetState() == BlePhy::State::RX
			        || this->GetState() == BlePhy::State::IDLE))
			{
			  Ptr<BleSpectrumSignalParameters> sfBle =
			      DynamicCast<BleSpectrumSignalParameters>(params);
			  if (sfBle != nullptr)
			  {
			    BleMacHeader bmhPeek;
			    sfBle->packet->PeekHeader(bmhPeek);
			    Mac16Address myAddr = this->GetBBManager()->GetNetDevice()->GetAddress16();
			    // Only accept packets addressed to this node.
			    if (bmhPeek.GetDestAddr() == myAddr
			        || bmhPeek.GetDestAddr() == Mac16Address("FF:FF"))
			    {
			      bool promote = false;
			      // Check if ANY link on this node has the source as peer.
			      // This handles the case where the slave's window was skipped
			      // (active LM points to a different link or is null).
			      if (this->GetBBManager()->LinkExists(bmhPeek.GetSrcAddr()))
			      {
			        promote = true;
			      }
			      if (!promote && m_connectionlessRx
				          && bmhPeek.GetDestAddr() == Mac16Address("FF:FF"))
				      {
				        // Connectionless (mesh advertising-bearer) RX: accept a broadcast
				        // PDU from any in-range neighbor even without an ACL link.
				        promote = true;
				      }
				      if (promote)
			      {
			        m_currentState = RX_BUSY;
			        rxReady = true;
			      }
			    }
			  }
			}
			if (rxReady)
			{
                NS_LOG_INFO ("Receiving starts now");
				//update BER
				UpdateBer();
				NS_LOG_FUNCTION (this);
				// do something with params
				Ptr<BleSpectrumSignalParameters> sfParams = 
                  DynamicCast<BleSpectrumSignalParameters> (params);
				// add power to received power
				Simulator::Schedule(params->duration,
                    &BlePhy::EndNoise,this,params->psd);
				*m_receivingPower += *params->psd;
				//m_ReceptionStart();
				if (sfParams != nullptr){
					{
						BleLatencyTag latencyTag;
						if (sfParams->packet->PeekPacketTag (latencyTag))
						{
							latencyTag.StampPhyRxStart (
								static_cast<uint32_t> (Simulator::Now ().GetMicroSeconds ()));
							sfParams->packet->ReplacePacketTag (latencyTag);
						}
					}
					if (BleDiagEnabled ())
					{
						NS_LOG_UNCOND ("BLE_DIAG PHY_RX_START t=" << Simulator::Now ().GetSeconds ()
						  << " node=" << this->GetDevice ()->GetNode ()->GetId ()
						  << " size=" << sfParams->packet->GetSize ()
						  << " ch=" << int (sfParams->GetChannel ())); 
					}
					uint8_t channel = sfParams->GetChannel();
					//Choose highest SNR if multiple
					if (m_params.size()<1){
						m_params.push_back(sfParams);
						sfParams->SetBer(0);
						//generate ending event
						sfParams->SetEvent(Simulator::Schedule(
                              sfParams->duration,&BlePhy::EndRx,this,sfParams));
					}
					else {
						//check if there is a collision
						sfParams->SetBer(0);
						sfParams->SetEvent(Simulator::Schedule(
                              sfParams->duration,&BlePhy::EndRx,this,sfParams));  
						if (m_enableErrorModel)
						{
						for (auto &it : m_params)
						{
							if (it->GetChannel() == channel){
                                // Co-channel rejection (shared attribute so every
                                // system uses the same capture threshold):
                                // 6 dB ==> 4.0
                                // 11 dB ==> 12.6
                                double ccrejection = m_coChanRejection;

								//if there is a collision, 
                                //  No problem if 6dB power difference, 
                                //  but other is corrupted;
								if (Integral(*it->psd)*ccrejection 
                                    < Integral(*sfParams->psd)){
									it->SetBer(10);
								}
								else{
									//if 6dB lower power, there is no detection
									if (Integral(*it->psd) 
                                        > ccrejection*Integral(*sfParams->psd)){
										sfParams->SetBer(10);
									}
									else
									{
										// in all the other cases, 
                                        // the signal gets not detected, 
                                        // but the other packet is corrupted.
										sfParams->SetBer(10);
										it->SetBer(10);
									}
								}
							}
						}
						} // end if (m_enableErrorModel)
						m_params.push_back(sfParams);
					}
				}
			}
            else
            {
              NS_LOG_INFO ("Cannot start "
                  "receiving without being in receive state");
						if (BleDiagEnabled ())
						{
							NS_LOG_UNCOND ("BLE_DIAG PHY_RX_REJECT t=" << Simulator::Now ().GetSeconds ()
								<< " node=" << this->GetDevice ()->GetNode ()->GetId ()
								<< " state=" << int (this->GetState ())); 
						}
            }
		}

	void
		BlePhy::EndNoise (Ptr<SpectrumValue> sv)
		{
			NS_LOG_FUNCTION(this);
			UpdateBer();
			*m_receivingPower -= *sv;
		}

	void 
		BlePhy::EndRx (Ptr<BleSpectrumSignalParameters> params)
		{
			NS_LOG_FUNCTION(this);
            NS_LOG_INFO ("Receiving stops now");
			//update BER
			UpdateBer();
			int temp = 0;
			for (auto &it : m_params)
			{
				if (it==params)
				{
					m_params.erase(m_params.begin()+temp);
				}
				temp++;
			}
			//decide packet error or not
			//if(m_random->GetValue()>=per)
			if(params->GetBer()<1)
			{
				{
					BleLatencyTag latencyTag;
					if (params->packet->PeekPacketTag (latencyTag))
					{
						latencyTag.StampPhyRxEnd (
							static_cast<uint32_t> (Simulator::Now ().GetMicroSeconds ()));
						params->packet->ReplacePacketTag (latencyTag);
					}
				}
				//no packet error
				if (BleDiagEnabled ())
				{
					NS_LOG_UNCOND ("BLE_DIAG PHY_RX_END_OK t=" << Simulator::Now ().GetSeconds ()
					  << " node=" << this->GetDevice ()->GetNode ()->GetId ()
					  << " size=" << params->packet->GetSize ()
					  << " ber=" << params->GetBer ());
				}
				m_ReceptionEnd(params->packet, false);
			}
			else
			{
				//packet error
				if (BleDiagEnabled ())
				{
					NS_LOG_UNCOND ("BLE_DIAG PHY_RX_END_ERR t=" << Simulator::Now ().GetSeconds ()
					  << " node=" << this->GetDevice ()->GetNode ()->GetId ()
					  << " size=" << params->packet->GetSize ()
					  << " ber=" << params->GetBer ());
				}
				m_ReceptionEnd(params->packet, true);
			}
            this->ChangeState(BlePhy::State::IDLE);
            // Real-world BLE: after receiving any frame the master re-arms
            // its receiver so it stays in the window and can capture the
            // slave's ACK/response.  Guard: skip re-arm if another master CE
            // is due to fire within 500 µs to avoid occupying the RX window
            // just as the next CE needs to start transmitting.
            // Also skip re-arm if the master's LM queue is non-empty — the
            // master will send the next packet immediately (after T_IFS) and
            // does not need to be in RX mode first.
            {
                Ptr<BleLinkManager> lmRearm =
                    this->GetBBManager()->GetActiveLinkManager();
                if (lmRearm != nullptr &&
                    lmRearm->GetExpectedRole() == BleLinkManager::MASTER_ROLE &&
                    lmRearm->IsInsideLastTransmitWindow(Simulator::Now()))
                {
                    // Skip re-arm if master has more data to send
                    bool masterHasMoreData = lmRearm->HasPendingData();
                    if (!masterHasMoreData) {
                        Time untilNextCe =
                            this->GetBBManager()->GetMinTimeUntilNextMasterCe(lmRearm);
                        if (untilNextCe > MicroSeconds(500))
                        {
                            PrepareRX();
                        }
                    }
                }
            }
		}

   BlePhy::State
     BlePhy::GetState ()
     {
       return m_currentState;
     }

   void
     BlePhy::ChangeState (BlePhy::State state)
     {
       NS_LOG_FUNCTION (this);
       switch (m_currentState) {
          case IDLE : 
              NS_ASSERT(state != TX_BUSY);
              NS_ASSERT(state != RX_BUSY);
              m_currentState = state;
              break;
          case TX :
              NS_ASSERT (state != RX);
              NS_ASSERT (state != RX_BUSY);
              m_currentState = state;
              break;
          case RX :
              NS_ASSERT (state != TX);
              NS_ASSERT (state != TX_BUSY);
              m_currentState = state;
              break;
          case TX_BUSY :
              NS_ASSERT (state != RX);
              NS_ASSERT (state != RX_BUSY);
              NS_ASSERT (state != TX);
              m_currentState = state;
              break;
          case RX_BUSY :
              NS_ASSERT (state != TX);
              NS_ASSERT (state != TX_BUSY);
              NS_ASSERT (state != RX);
              m_currentState = state;
              break;   
          default :
              NS_LOG_ERROR (" Current PHY state is not part of the FSM "); 
              m_currentState = state;
              break;
       }
     }

   void
     BlePhy::SetBandwidth (uint32_t bandwidth)
     {
       NS_LOG_FUNCTION (this);
       m_bandWidth = bandwidth;
     }

   void
     BlePhy::SetPhyMode (BlePhy::PhyMode mode)
     {
       NS_LOG_FUNCTION (this);
       m_phyMode = mode;
     }

   BlePhy::PhyMode
     BlePhy::GetPhyMode () const
     {
       return m_phyMode;
     }

	   double
	     BlePhy::GetBitrate () const
	     {
	       switch (m_phyMode)
	         {
           case PHY_2M:       return 2e6;
           case PHY_CODED_S8: return 125e3;
           case PHY_CODED_S2: return 500e3;
           default:           return 1e6;   // PHY_1M
	         }
	     }

	   Time
	     BlePhy::GetTxDurationForBytes (size_t payloadBytes) const
	     {
	       // BLE on-air time (Vol 6 Part B section 2.2):
	       // 1M PHY uses a 1-byte preamble; 2M uses a 2-byte preamble.
	       // The coded PHYs use the same fixed byte accounting as 1M here, with
	       // their lower effective bitrate carrying the FEC expansion.
	       uint32_t phyOverheadBytes = (m_phyMode == PHY_2M) ? 11u : 10u;
	       return Seconds ((payloadBytes + phyOverheadBytes) * 8.0 / GetBitrate ());
	     }

	   void
	     BlePhy::SetChannelIndex (uint8_t channelIndex)
     {
        m_channelIndex = channelIndex;
     }

   bool
    BlePhy::PrepareTX (Ptr<Packet> packet)
    {
			NS_LOG_FUNCTION(this);

      // Can only be the case if coming from IDLE or TX
      if (m_currentState == IDLE || m_currentState == TX)
      {
        this->ChangeState(TX);
        SetReceiverMode (false);
        // Schedule TX on event
        Simulator::Schedule(MicroSeconds(TX_PREP_TIME), 
            &BlePhy::StartTx, this, packet);
        // Manage battery?
        return true;
      }
      else
      {
        return false;
      }

    }


  bool
    BlePhy::PrepareRX ()
    {
			NS_LOG_FUNCTION(this);

      // Can only be the case if current state is RX or IDLE
      if (m_currentState == RX || m_currentState == IDLE)
      {
        this->ChangeState(RX);
        Simulator::Schedule(MicroSeconds(RX_PREP_TIME), 
            &BlePhy::ChangeState, this, BlePhy::State::RX_BUSY);
        SetReceiverMode (true);
        // Reset look for preamble timer
        return true;
      }
      else
      {
        return false;
      }
    }


  bool
    BlePhy::SetIdle ()
    {
			NS_LOG_FUNCTION(this);
      // Delete possible scheduled events

      m_currentState = IDLE;
      SetReceiverMode (false);
      return true;
    }

  void 
		BlePhy::UpdateBer ()
		{
			if (!m_enableErrorModel) return;
			double timeNow = Simulator::Now().GetSeconds(); 
			for (auto &i : m_params) {
              uint8_t paramsChannelIndex = i->GetChannel();
              if (m_channelIndex == paramsChannelIndex )
              {
				int m_bitErrors = 0;
				//calculate SNR
				Ptr<SpectrumValue> noise = m_receivingPower->Copy();
				*noise -= *i->psd;
				uint32_t channel = i->GetChannel();
				double snr = 
                  (*i->psd)[channel+3]/((*noise)[channel+3]+m_k*m_temperature);
				//getBER
				long double berEs = m_errorModel->GetBER (snr, static_cast<int>(m_phyMode));
				int bits = static_cast<int>((timeNow - m_lastCheck) * GetBitrate());
				for ( int it = 0; it < bits; it++)
				{
					if(m_random->GetValue()<berEs)
					{
						//calculate numbers of biterrors	
						m_bitErrors += 1;
					}
				}
				i->SetBer(m_bitErrors+i->GetBer());
              }
			}
			m_lastCheck = timeNow;
		}

		void
			BlePhy::SetReceiverMode (bool receiver)
			{
				m_receiver = receiver;
			}

		} // namespace
