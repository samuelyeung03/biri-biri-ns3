#pragma once
#include <cstdint>
#include <functional>
#include "ns3/simulator.h"
#include "ns3/callback.h"
#include "ns3/packet.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"

// Drain-driven watermark source: keeps a SMALL fixed watermark of fragments
// in flight in the source's next-hop pipe (a couple of fragments) so the
// controller always has data ready and its MD-bit logic can drain ~2 PDUs per
// connection event on 2M PHY. Refill is paced by ACKED local drain: the LM's
// TX-complete callback fires once per data fragment accepted by the next hop's
// LL ACK/NESN, and each fire tops the pipe back up to the watermark. When the
// path stalls (e.g. a CIG busy-miss storm) no fragment is acknowledged, the
// callback stops firing, and injection naturally halts —
// auto-throttle with no blind overfeed.
//
// In-flight is tracked by counters (injected fragments minus drained
// fragments), NOT by reading the LM queue depth: a freshly-injected app packet
// is staged in the net-device queue and only moved into the LM queue on a
// later deferred (ScheduleNow) event, so a direct GetCurrentSize() read lags
// the true outstanding count and would cause runaway over-injection.
//
// There is NO per-CI credit gate and NO credit limit: the controller decides
// "can I fit one more" via the CE air-time budget; the source just keeps the
// pipe primed to the watermark without unbounded growth.
//
// Usage:
//   BackpressureSource bp;
//   bp.pktSize = 200;
//   bp.ciUnits = 6;           // path CI in 1.25ms units (safety-poll period)
//   bp.simTime = 30.0;
//   bp.getNextHop = [&]() { return engine.GetNextHop(src, dst); };
//   bp.getLinkManager = [&](uint32_t nh) { ... return lm; };
//   bp.sendPacket = [&](uint32_t seq, ns3::Ptr<ns3::Packet> p, uint32_t ts) { ... };
//   bp.Start();
class BackpressureSource
{
public:
    uint32_t pktSize  = 200;
    uint32_t overhead = 7;
    uint32_t ciUnits  = 80;   // path CI in 1.25ms units; sets the safety-poll period
    uint32_t watermarkFrags = 2;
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
    uint32_t m_seq         = 0;   // app packets injected
    uint32_t m_delivered   = 0;
    uint64_t m_injFrags    = 0;   // fragments injected (= m_seq * fragsPerPkt)
    uint64_t m_drainFrags  = 0;   // next-hop ACKed fragments (TX-complete fires)
    bool     m_running     = false;
    ns3::BleLinkManager* m_registeredLm = nullptr;  // LM we hooked TX-complete on

    bool Expired() const
    {
        return ns3::Simulator::Now().GetSeconds() >= simTime - stopMargin;
    }

    uint32_t FragsPerPkt() const
    {
        // Account for L2CAP fragmentation: a large app packet becomes multiple
        // fragments in the LM queue. The watermark is compared in fragment units.
        uint32_t totalOnAir = pktSize + overhead;
        return (totalOnAir > MAX_PDU_PAYLOAD)
            ? ((totalOnAir - 8 + MAX_FRAG_DATA - 1) / MAX_FRAG_DATA)
            : 1;
    }

    void TopUp()
    {
        if (!m_running || Expired()) return;
        uint32_t fragsPerPkt = FragsPerPkt();
        // outstanding fragments not yet acknowledged by the next hop
        uint64_t inFlight = m_injFrags - m_drainFrags;
        while (inFlight < watermarkFrags)
        {
            auto pkt = ns3::Create<ns3::Packet>(pktSize + overhead);
            uint32_t nowUs = static_cast<uint32_t>(ns3::Simulator::Now().GetMicroSeconds());
            sendPacket(m_seq++, pkt, nowUs);
            m_injFrags += fragsPerPkt;
            inFlight   += fragsPerPkt;
        }
    }

    // Event-driven steady-state refill: fires once per real DATA fragment
    // accepted by the next hop. When the path stalls, no fragment is ACKed,
    // this never fires, and injection halts — the auto-throttle.
    void OnTxComplete(ns3::Ptr<ns3::BleLinkManager> /*lm*/)
    {
        ++m_drainFrags;
        TopUp();
    }

    // Slow safety poll (one path-CI): resolve the current next-hop LM, register
    // the TX-complete hook on it once, and re-prime if injection ever fully
    // stalls (no callback fires when nothing is draining). Steady-state refill
    // is carried by OnTxComplete, not by this poll.
    void Tick()
    {
        if (!m_running || Expired()) return;

        uint32_t nh = getNextHop();
        ns3::Ptr<ns3::BleLinkManager> lm = (nh == UINT32_MAX) ? nullptr : getLinkManager(nh);
        if (!lm)
        {
            ns3::Simulator::Schedule(ns3::MilliSeconds(50), &BackpressureSource::Tick, this);
            return;
        }

        // Register the drain hook once per (changed) next-hop LM.
        if (ns3::PeekPointer(lm) != m_registeredLm)
        {
            lm->SetTxCompleteCallback(
                ns3::MakeCallback(&BackpressureSource::OnTxComplete, this));
            m_registeredLm = ns3::PeekPointer(lm);
        }

        // Prime / re-prime the pipe to the watermark.
        TopUp();

        ns3::Simulator::Schedule(ns3::MicroSeconds(ciUnits * 1250),
                                 &BackpressureSource::Tick, this);
    }
};
