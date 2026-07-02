/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
#ifndef BLE_LATENCY_TAG_H
#define BLE_LATENCY_TAG_H

#include "ns3/tag.h"

#include <array>
#include <cstdint>
#include <iosfwd>

namespace ns3
{

class BleLatencyTag : public Tag
{
  public:
    static constexpr uint32_t MAX_HOP_RECORDS = 8;

    struct HopRecord
    {
        uint32_t txNode{0};
        uint32_t rxNode{0};
        uint32_t role{0};
        uint32_t rxRole{0};
        uint32_t routeHandoffUs{0};
        uint32_t netDeviceEnqueueUs{0};
        uint32_t bbDequeueUs{0};
        uint32_t lmEnqueueUs{0};
        uint32_t ceStartUs{0};
        uint32_t lmDequeueUs{0};
        uint32_t lcTxRequestUs{0};
        uint32_t phyTxStartUs{0};
        uint32_t phyRxStartUs{0};
        uint32_t phyRxEndUs{0};
        uint32_t macRxUs{0};
        uint32_t routeToNetDeviceUs{0};
        uint32_t netDeviceQueueUs{0};
        uint32_t bbToLmUs{0};
        uint32_t lmQueueUs{0};
        uint32_t lmEventWaitUs{0};
        uint32_t lmInEventWaitUs{0};
        uint32_t txPrepUs{0};
        uint32_t txAirUs{0};
        uint32_t txToRxStartUs{0};
        uint32_t rxAirUs{0};
        uint32_t rxEndToMacUs{0};
        uint32_t macToRouteUs{0};
    };

    static TypeId GetTypeId();
    TypeId GetInstanceTypeId() const override;

    BleLatencyTag();
    ~BleLatencyTag() override;

    uint32_t GetSerializedSize() const override;
    void Serialize(TagBuffer i) const override;
    void Deserialize(TagBuffer i) override;
    void Print(std::ostream& os) const override;

    void Init(uint32_t fragSeq, uint32_t origSeq, uint32_t srcNode,
              uint32_t dstNode, uint32_t genUs);
    void SetSourceDrain(uint32_t queuedUs, uint32_t emitUs);

    void StampRouteHandoff(uint32_t nowUs);
    void StampRouteReceive(uint32_t nowUs);
    void StampNetDeviceEnqueue(uint32_t nowUs);
    void StampBbDequeue(uint32_t nowUs);
    void StampLmEnqueue(uint32_t nowUs);
    void StampLmDequeue(uint32_t ceStartUs, uint32_t nowUs,
                        uint32_t txNode, uint32_t role);
    void StampLcTxRequest(uint32_t nowUs);
    void StampPhyTxStart(uint32_t nowUs, uint32_t durationUs);
    void StampPhyRxStart(uint32_t nowUs);
    void StampPhyRxEnd(uint32_t nowUs);
    void StampMacRx(uint32_t nowUs, uint32_t rxNode, uint32_t rxRole);

    uint32_t GetFragSeq() const { return m_fragSeq; }
    uint32_t GetOrigSeq() const { return m_origSeq; }
    uint32_t GetGenUs() const { return m_genUs; }
    uint32_t GetRouteHandoffUs() const { return m_routeHandoffUs; }
    uint32_t GetMacRxUs() const { return m_macRxUs; }

    uint32_t GetRouteToNetDeviceUs() const { return m_routeToNetDeviceUs; }
    uint32_t GetNetDeviceQueueUs() const { return m_netDeviceQueueUs; }
    uint32_t GetBbToLmUs() const { return m_bbToLmUs; }
    uint32_t GetLmQueueUs() const { return m_lmQueueUs; }
    uint32_t GetLmEventWaitUs() const { return m_lmEventWaitUs; }
    uint32_t GetLmInEventWaitUs() const { return m_lmInEventWaitUs; }
    uint32_t GetTxPrepUs() const { return m_txPrepUs; }
    uint32_t GetTxAirUs() const { return m_txAirUs; }
    uint32_t GetTxToRxStartUs() const { return m_txToRxStartUs; }
    uint32_t GetRxAirUs() const { return m_rxAirUs; }
    uint32_t GetRxEndToMacUs() const { return m_rxEndToMacUs; }
    uint32_t GetMacToRouteUs() const { return m_macToRouteUs; }
    uint32_t GetHopCount() const { return m_hopCount; }
    uint32_t GetPduAttempts() const { return m_pduAttempts; }
    uint32_t GetRecordedHopCount() const { return m_recordedHopCount; }
    const HopRecord& GetHopRecord(uint32_t idx) const { return m_hops[idx]; }
    uint32_t GetSourceDrainQueuedUs() const { return m_sourceDrainQueuedUs; }
    uint32_t GetSourceDrainEmitUs() const { return m_sourceDrainEmitUs; }
    uint32_t GetSourceDrainWaitUs() const { return m_sourceDrainWaitUs; }

  private:
    static void AddDelta(uint32_t startUs, uint32_t endUs, uint32_t& sumUs);
    HopRecord* CurrentHop();

    uint32_t m_fragSeq;
    uint32_t m_origSeq;
    uint32_t m_srcNode;
    uint32_t m_dstNode;
    uint32_t m_genUs;

    uint32_t m_routeHandoffUs;
    uint32_t m_netDeviceEnqueueUs;
    uint32_t m_bbDequeueUs;
    uint32_t m_lmEnqueueUs;
    uint32_t m_ceStartUs;
    uint32_t m_lmDequeueUs;
    uint32_t m_lcTxRequestUs;
    uint32_t m_phyTxStartUs;
    uint32_t m_phyTxEndUs;
    uint32_t m_phyRxStartUs;
    uint32_t m_phyRxEndUs;
    uint32_t m_macRxUs;

    uint32_t m_routeToNetDeviceUs;
    uint32_t m_netDeviceQueueUs;
    uint32_t m_bbToLmUs;
    uint32_t m_lmQueueUs;
    uint32_t m_lmEventWaitUs;
    uint32_t m_lmInEventWaitUs;
    uint32_t m_txPrepUs;
    uint32_t m_txAirUs;
    uint32_t m_txToRxStartUs;
    uint32_t m_rxAirUs;
    uint32_t m_rxEndToMacUs;
    uint32_t m_macToRouteUs;
    uint32_t m_hopCount;
    uint32_t m_pduAttempts;
    uint32_t m_sourceDrainQueuedUs;
    uint32_t m_sourceDrainEmitUs;
    uint32_t m_sourceDrainWaitUs;
    uint32_t m_recordedHopCount;
    std::array<HopRecord, MAX_HOP_RECORDS> m_hops;
};

} // namespace ns3

#endif /* BLE_LATENCY_TAG_H */
