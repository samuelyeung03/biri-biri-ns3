/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#include "ble-latency-tag.h"

#include "ns3/type-id.h"

#include <ostream>

namespace ns3
{

NS_OBJECT_ENSURE_REGISTERED(BleLatencyTag);

TypeId
BleLatencyTag::GetTypeId()
{
    static TypeId tid = TypeId("ns3::BleLatencyTag")
                            .SetParent<Tag>()
                            .SetGroupName("Ble")
                            .AddConstructor<BleLatencyTag>();
    return tid;
}

TypeId
BleLatencyTag::GetInstanceTypeId() const
{
    return GetTypeId();
}

BleLatencyTag::BleLatencyTag()
    : m_fragSeq(0),
      m_origSeq(0),
      m_srcNode(0),
      m_dstNode(0),
      m_genUs(0),
      m_routeHandoffUs(0),
      m_netDeviceEnqueueUs(0),
      m_bbDequeueUs(0),
      m_lmEnqueueUs(0),
      m_ceStartUs(0),
      m_lmDequeueUs(0),
      m_lcTxRequestUs(0),
      m_phyTxStartUs(0),
      m_phyTxEndUs(0),
      m_phyRxStartUs(0),
      m_phyRxEndUs(0),
      m_macRxUs(0),
      m_routeToNetDeviceUs(0),
      m_netDeviceQueueUs(0),
      m_bbToLmUs(0),
      m_lmQueueUs(0),
      m_lmEventWaitUs(0),
      m_lmInEventWaitUs(0),
      m_txPrepUs(0),
      m_txAirUs(0),
      m_txToRxStartUs(0),
      m_rxAirUs(0),
      m_rxEndToMacUs(0),
      m_macToRouteUs(0),
      m_hopCount(0),
      m_pduAttempts(0),
      m_sourceDrainQueuedUs(0),
      m_sourceDrainEmitUs(0),
      m_sourceDrainWaitUs(0),
      m_recordedHopCount(0),
      m_hops()
{
}

BleLatencyTag::~BleLatencyTag()
{
}

void
BleLatencyTag::Init(uint32_t fragSeq, uint32_t origSeq, uint32_t srcNode,
                    uint32_t dstNode, uint32_t genUs)
{
    *this = BleLatencyTag();
    m_fragSeq = fragSeq;
    m_origSeq = origSeq;
    m_srcNode = srcNode;
    m_dstNode = dstNode;
    m_genUs = genUs;
}

void
BleLatencyTag::SetSourceDrain(uint32_t queuedUs, uint32_t emitUs)
{
    m_sourceDrainQueuedUs = queuedUs;
    m_sourceDrainEmitUs = emitUs;
    m_sourceDrainWaitUs = (queuedUs > 0 && emitUs >= queuedUs) ? (emitUs - queuedUs) : 0;
}

void
BleLatencyTag::AddDelta(uint32_t startUs, uint32_t endUs, uint32_t& sumUs)
{
    if (startUs > 0 && endUs >= startUs)
    {
        sumUs += (endUs - startUs);
    }
}

BleLatencyTag::HopRecord*
BleLatencyTag::CurrentHop()
{
    if (m_recordedHopCount == 0)
    {
        return nullptr;
    }
    return &m_hops[m_recordedHopCount - 1];
}

void
BleLatencyTag::StampRouteHandoff(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_macRxUs, nowUs, deltaUs);
    m_macToRouteUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->macToRouteUs += deltaUs;
    }
    if (m_recordedHopCount < MAX_HOP_RECORDS)
    {
        m_hops[m_recordedHopCount] = HopRecord();
        m_hops[m_recordedHopCount].routeHandoffUs = nowUs;
        m_recordedHopCount++;
    }
    m_routeHandoffUs = nowUs;
}

void
BleLatencyTag::StampRouteReceive(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_macRxUs, nowUs, deltaUs);
    m_macToRouteUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->macToRouteUs += deltaUs;
    }
}

void
BleLatencyTag::StampNetDeviceEnqueue(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_routeHandoffUs, nowUs, deltaUs);
    m_routeToNetDeviceUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->routeToNetDeviceUs += deltaUs;
        hop->netDeviceEnqueueUs = nowUs;
    }
    m_netDeviceEnqueueUs = nowUs;
}

void
BleLatencyTag::StampBbDequeue(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_netDeviceEnqueueUs, nowUs, deltaUs);
    m_netDeviceQueueUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->netDeviceQueueUs += deltaUs;
        hop->bbDequeueUs = nowUs;
    }
    m_bbDequeueUs = nowUs;
}

void
BleLatencyTag::StampLmEnqueue(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_bbDequeueUs, nowUs, deltaUs);
    m_bbToLmUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->bbToLmUs += deltaUs;
        hop->lmEnqueueUs = nowUs;
    }
    m_lmEnqueueUs = nowUs;
}

void
BleLatencyTag::StampLmDequeue(uint32_t ceStartUs, uint32_t nowUs,
                              uint32_t txNode, uint32_t role)
{
    m_ceStartUs = ceStartUs;
    HopRecord* hop = CurrentHop();
    if (hop == nullptr && m_recordedHopCount < MAX_HOP_RECORDS)
    {
        m_hops[m_recordedHopCount] = HopRecord();
        hop = &m_hops[m_recordedHopCount];
        m_recordedHopCount++;
    }
    if (hop)
    {
        hop->txNode = txNode;
        hop->role = role;
        hop->ceStartUs = ceStartUs;
        hop->lmDequeueUs = nowUs;
    }

    uint32_t lmQueueDeltaUs = 0;
    AddDelta(m_lmEnqueueUs, nowUs, lmQueueDeltaUs);
    m_lmQueueUs += lmQueueDeltaUs;
    if (hop)
    {
        hop->lmQueueUs += lmQueueDeltaUs;
    }
    if (m_lmEnqueueUs > 0)
    {
        if (ceStartUs >= m_lmEnqueueUs)
        {
            uint32_t eventWaitUs = ceStartUs - m_lmEnqueueUs;
            m_lmEventWaitUs += eventWaitUs;
            if (hop)
            {
                hop->lmEventWaitUs += eventWaitUs;
            }
            if (nowUs >= ceStartUs)
            {
                uint32_t inEventWaitUs = nowUs - ceStartUs;
                m_lmInEventWaitUs += inEventWaitUs;
                if (hop)
                {
                    hop->lmInEventWaitUs += inEventWaitUs;
                }
            }
        }
        else if (nowUs >= m_lmEnqueueUs)
        {
            uint32_t inEventWaitUs = nowUs - m_lmEnqueueUs;
            m_lmInEventWaitUs += inEventWaitUs;
            if (hop)
            {
                hop->lmInEventWaitUs += inEventWaitUs;
            }
        }
    }
    m_lmDequeueUs = nowUs;
    m_hopCount++;
}

void
BleLatencyTag::StampLcTxRequest(uint32_t nowUs)
{
    m_lcTxRequestUs = nowUs;
    if (auto* hop = CurrentHop())
    {
        hop->lcTxRequestUs = nowUs;
    }
}

void
BleLatencyTag::StampPhyTxStart(uint32_t nowUs, uint32_t durationUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_lcTxRequestUs, nowUs, deltaUs);
    m_txPrepUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->txPrepUs += deltaUs;
        hop->phyTxStartUs = nowUs;
    }
    m_phyTxStartUs = nowUs;
    m_phyTxEndUs = nowUs + durationUs;
    m_txAirUs += durationUs;
    if (auto* hop = CurrentHop())
    {
        hop->txAirUs += durationUs;
    }
    m_pduAttempts++;
}

void
BleLatencyTag::StampPhyRxStart(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_phyTxStartUs, nowUs, deltaUs);
    m_txToRxStartUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->txToRxStartUs += deltaUs;
        hop->phyRxStartUs = nowUs;
    }
    m_phyRxStartUs = nowUs;
}

void
BleLatencyTag::StampPhyRxEnd(uint32_t nowUs)
{
    uint32_t deltaUs = 0;
    AddDelta(m_phyRxStartUs, nowUs, deltaUs);
    m_rxAirUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->rxAirUs += deltaUs;
        hop->phyRxEndUs = nowUs;
    }
    m_phyRxEndUs = nowUs;
}

void
BleLatencyTag::StampMacRx(uint32_t nowUs, uint32_t rxNode, uint32_t rxRole)
{
    uint32_t deltaUs = 0;
    AddDelta(m_phyRxEndUs, nowUs, deltaUs);
    m_rxEndToMacUs += deltaUs;
    if (auto* hop = CurrentHop())
    {
        hop->rxEndToMacUs += deltaUs;
        hop->rxNode = rxNode;
        hop->rxRole = rxRole;
        hop->macRxUs = nowUs;
    }
    m_macRxUs = nowUs;
}

uint32_t
BleLatencyTag::GetSerializedSize() const
{
    return (35 + MAX_HOP_RECORDS * 27) * 4;
}

void
BleLatencyTag::Serialize(TagBuffer i) const
{
    i.WriteU32(m_fragSeq);
    i.WriteU32(m_origSeq);
    i.WriteU32(m_srcNode);
    i.WriteU32(m_dstNode);
    i.WriteU32(m_genUs);
    i.WriteU32(m_routeHandoffUs);
    i.WriteU32(m_netDeviceEnqueueUs);
    i.WriteU32(m_bbDequeueUs);
    i.WriteU32(m_lmEnqueueUs);
    i.WriteU32(m_ceStartUs);
    i.WriteU32(m_lmDequeueUs);
    i.WriteU32(m_lcTxRequestUs);
    i.WriteU32(m_phyTxStartUs);
    i.WriteU32(m_phyTxEndUs);
    i.WriteU32(m_phyRxStartUs);
    i.WriteU32(m_phyRxEndUs);
    i.WriteU32(m_macRxUs);
    i.WriteU32(m_routeToNetDeviceUs);
    i.WriteU32(m_netDeviceQueueUs);
    i.WriteU32(m_bbToLmUs);
    i.WriteU32(m_lmQueueUs);
    i.WriteU32(m_lmEventWaitUs);
    i.WriteU32(m_lmInEventWaitUs);
    i.WriteU32(m_txPrepUs);
    i.WriteU32(m_txAirUs);
    i.WriteU32(m_txToRxStartUs);
    i.WriteU32(m_rxAirUs);
    i.WriteU32(m_rxEndToMacUs);
    i.WriteU32(m_macToRouteUs);
    i.WriteU32(m_hopCount);
    i.WriteU32(m_pduAttempts);
    i.WriteU32(m_sourceDrainQueuedUs);
    i.WriteU32(m_sourceDrainEmitUs);
    i.WriteU32(m_sourceDrainWaitUs);
    i.WriteU32(m_recordedHopCount);
    for (const auto& hop : m_hops)
    {
        i.WriteU32(hop.txNode);
        i.WriteU32(hop.rxNode);
        i.WriteU32(hop.role);
        i.WriteU32(hop.rxRole);
        i.WriteU32(hop.routeHandoffUs);
        i.WriteU32(hop.netDeviceEnqueueUs);
        i.WriteU32(hop.bbDequeueUs);
        i.WriteU32(hop.lmEnqueueUs);
        i.WriteU32(hop.ceStartUs);
        i.WriteU32(hop.lmDequeueUs);
        i.WriteU32(hop.lcTxRequestUs);
        i.WriteU32(hop.phyTxStartUs);
        i.WriteU32(hop.phyRxStartUs);
        i.WriteU32(hop.phyRxEndUs);
        i.WriteU32(hop.macRxUs);
        i.WriteU32(hop.routeToNetDeviceUs);
        i.WriteU32(hop.netDeviceQueueUs);
        i.WriteU32(hop.bbToLmUs);
        i.WriteU32(hop.lmQueueUs);
        i.WriteU32(hop.lmEventWaitUs);
        i.WriteU32(hop.lmInEventWaitUs);
        i.WriteU32(hop.txPrepUs);
        i.WriteU32(hop.txAirUs);
        i.WriteU32(hop.txToRxStartUs);
        i.WriteU32(hop.rxAirUs);
        i.WriteU32(hop.rxEndToMacUs);
        i.WriteU32(hop.macToRouteUs);
    }
}

void
BleLatencyTag::Deserialize(TagBuffer i)
{
    m_fragSeq = i.ReadU32();
    m_origSeq = i.ReadU32();
    m_srcNode = i.ReadU32();
    m_dstNode = i.ReadU32();
    m_genUs = i.ReadU32();
    m_routeHandoffUs = i.ReadU32();
    m_netDeviceEnqueueUs = i.ReadU32();
    m_bbDequeueUs = i.ReadU32();
    m_lmEnqueueUs = i.ReadU32();
    m_ceStartUs = i.ReadU32();
    m_lmDequeueUs = i.ReadU32();
    m_lcTxRequestUs = i.ReadU32();
    m_phyTxStartUs = i.ReadU32();
    m_phyTxEndUs = i.ReadU32();
    m_phyRxStartUs = i.ReadU32();
    m_phyRxEndUs = i.ReadU32();
    m_macRxUs = i.ReadU32();
    m_routeToNetDeviceUs = i.ReadU32();
    m_netDeviceQueueUs = i.ReadU32();
    m_bbToLmUs = i.ReadU32();
    m_lmQueueUs = i.ReadU32();
    m_lmEventWaitUs = i.ReadU32();
    m_lmInEventWaitUs = i.ReadU32();
    m_txPrepUs = i.ReadU32();
    m_txAirUs = i.ReadU32();
    m_txToRxStartUs = i.ReadU32();
    m_rxAirUs = i.ReadU32();
    m_rxEndToMacUs = i.ReadU32();
    m_macToRouteUs = i.ReadU32();
    m_hopCount = i.ReadU32();
    m_pduAttempts = i.ReadU32();
    m_sourceDrainQueuedUs = i.ReadU32();
    m_sourceDrainEmitUs = i.ReadU32();
    m_sourceDrainWaitUs = i.ReadU32();
    m_recordedHopCount = i.ReadU32();
    if (m_recordedHopCount > MAX_HOP_RECORDS)
    {
        m_recordedHopCount = MAX_HOP_RECORDS;
    }
    for (auto& hop : m_hops)
    {
        hop.txNode = i.ReadU32();
        hop.rxNode = i.ReadU32();
        hop.role = i.ReadU32();
        hop.rxRole = i.ReadU32();
        hop.routeHandoffUs = i.ReadU32();
        hop.netDeviceEnqueueUs = i.ReadU32();
        hop.bbDequeueUs = i.ReadU32();
        hop.lmEnqueueUs = i.ReadU32();
        hop.ceStartUs = i.ReadU32();
        hop.lmDequeueUs = i.ReadU32();
        hop.lcTxRequestUs = i.ReadU32();
        hop.phyTxStartUs = i.ReadU32();
        hop.phyRxStartUs = i.ReadU32();
        hop.phyRxEndUs = i.ReadU32();
        hop.macRxUs = i.ReadU32();
        hop.routeToNetDeviceUs = i.ReadU32();
        hop.netDeviceQueueUs = i.ReadU32();
        hop.bbToLmUs = i.ReadU32();
        hop.lmQueueUs = i.ReadU32();
        hop.lmEventWaitUs = i.ReadU32();
        hop.lmInEventWaitUs = i.ReadU32();
        hop.txPrepUs = i.ReadU32();
        hop.txAirUs = i.ReadU32();
        hop.txToRxStartUs = i.ReadU32();
        hop.rxAirUs = i.ReadU32();
        hop.rxEndToMacUs = i.ReadU32();
        hop.macToRouteUs = i.ReadU32();
    }
}

void
BleLatencyTag::Print(std::ostream& os) const
{
    os << "fragSeq=" << m_fragSeq
       << " origSeq=" << m_origSeq
       << " hops=" << m_hopCount
       << " recordedHops=" << m_recordedHopCount
       << " pduAttempts=" << m_pduAttempts
       << " sourceDrainWaitUs=" << m_sourceDrainWaitUs;
}

} // namespace ns3
