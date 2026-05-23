#pragma once
#include <cstdint>
#include <functional>
#include "ns3/simulator.h"
#include "ns3/packet.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"

// Credit-based saturating source: fills the next-hop BLE queue up to a credit
// limit, then waits one CI for drain before injecting more. Maximizes
// throughput without overflowing the controller queue.
//
// Usage:
//   BackpressureSource bp;
//   bp.credits = 6;
//   bp.pktSize = 200;
//   bp.ciUnits = 24;
//   bp.simTime = 30.0;
//   bp.getNextHop = [&]() { return engine.GetNextHop(src, dst); };
//   bp.getLinkManager = [&](uint32_t nh) { ... return lm; };
//   bp.sendPacket = [&](uint32_t seq, ns3::Ptr<ns3::Packet> p, uint32_t ts) { ... };
//   bp.Start();
class BackpressureSource
{
public:
    // credits should be <= PDUs_per_CE to avoid relay overflow
    // At pathCI=7.5ms, txWindow=3.5ms, RT=1248us: PDUs/CE = 2
    uint32_t credits  = 2;
    uint32_t pktSize  = 200;
    uint32_t overhead = 7;
    uint32_t ciUnits  = 80;
    double   simTime  = 30.0;
    double   stopMargin = 2.0;

    std::function<uint32_t()> getNextHop;
    std::function<ns3::Ptr<ns3::BleLinkManager>(uint32_t nextHop)> getLinkManager;
    std::function<void(uint32_t seq, ns3::Ptr<ns3::Packet> pkt, uint32_t srcTxUs)> sendPacket;

    uint32_t GetSentCount() const { return m_seq; }

    double GetThroughputKbps(double dataStartTime) const
    {
        double dur = std::max(0.01, simTime - dataStartTime - stopMargin);
        return static_cast<double>(m_delivered) * pktSize * 8.0 / 1000.0 / dur;
    }

    void SetDelivered(uint32_t n) { m_delivered = n; }

    void Start()
    {
        m_running = true;
        Tick();
    }

    void Stop() { m_running = false; }

private:
    uint32_t m_seq       = 0;
    uint32_t m_delivered = 0;
    bool     m_running   = false;

    void Tick()
    {
        if (!m_running) return;
        if (ns3::Simulator::Now().GetSeconds() >= simTime - stopMargin) return;

        uint32_t nh = getNextHop();
        if (nh == UINT32_MAX)
        {
            ns3::Simulator::Schedule(ns3::MilliSeconds(50), &BackpressureSource::Tick, this);
            return;
        }

        auto lm = getLinkManager(nh);
        if (!lm)
        {
            ns3::Simulator::Schedule(ns3::MilliSeconds(50), &BackpressureSource::Tick, this);
            return;
        }

        // Account for L2CAP fragmentation: a large app packet becomes multiple
        // fragments in the LM queue. Compare in app-packet units.
        uint32_t totalOnAir = pktSize + overhead;
        uint32_t fragsPerPkt = (totalOnAir > MAX_PDU_PAYLOAD)
            ? ((totalOnAir - 8 + MAX_FRAG_DATA - 1) / MAX_FRAG_DATA)
            : 1;
        uint32_t qDepth = lm->GetQueue()->GetCurrentSize().GetValue();
        uint32_t appPktsInQueue = qDepth / fragsPerPkt;
        uint32_t room = (appPktsInQueue < credits) ? (credits - appPktsInQueue) : 0;
        for (uint32_t i = 0; i < room; ++i)
        {
            auto pkt = ns3::Create<ns3::Packet>(pktSize + overhead);
            uint32_t nowUs = static_cast<uint32_t>(ns3::Simulator::Now().GetMicroSeconds());
            sendPacket(m_seq++, pkt, nowUs);
        }

        ns3::Simulator::Schedule(ns3::MicroSeconds(ciUnits * 1250),
                                 &BackpressureSource::Tick, this);
    }
};
