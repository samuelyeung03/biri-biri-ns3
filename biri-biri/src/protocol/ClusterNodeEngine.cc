#include "ClusterNodeEngine.h"
#include "PacketTypes.h"
#include "ns3/simulator.h"
#include <cstring>

void ClusterNodeEngine::StartElection(double simTime)
{
    m_simTime = simTime;
    ScheduleAdv();
}

void ClusterNodeEngine::ScheduleAdv()
{
    ns3::Simulator::Schedule(ns3::MilliSeconds(m_cfg.advIntervalMs),
        &ClusterNodeEngine::AdvTick, this);
}

void ClusterNodeEngine::AdvTick()
{
    if (ns3::Simulator::Now().GetSeconds() >= m_simTime) return;

    uint32_t self = m_tx.selfNodeId;
    bool isHead = true;
    if (m_tx.isConnected) {
        // Election: am I the highest ID among my 1-hop neighbors?
        // We don't have a getPeers callback in NodeTransport; iterate by
        // probing isConnected for all node IDs above self. Capping at
        // 256 keeps the loop bounded; nNodes for the bench scenarios
        // (≤50) is well below that.
        for (uint32_t peer = self + 1; peer < self + 256; ++peer) {
            if (m_tx.isConnected(peer)) { isHead = false; break; }
        }
    }

    m_info.isHead = isHead;
    if (isHead) {
        m_info.headId    = self;
        m_info.hopToHead = 0;

        uint32_t seq = m_advSeq++;
        uint8_t buf[10];
        buf[0] = 0x0D;
        buf[1] = (self >> 24); buf[2] = (self >> 16); buf[3] = (self >> 8); buf[4] = self;
        buf[5] = (seq >> 24);  buf[6] = (seq >> 16);  buf[7] = (seq >> 8);  buf[8] = seq;
        buf[9] = 0;
        auto pkt = ns3::Create<ns3::Packet>(buf, 10);
        if (m_tx.broadcastToPeers) m_tx.broadcastToPeers(UINT32_MAX, pkt);
    }

    ScheduleAdv();
}

void ClusterNodeEngine::HandlePacket(ns3::Ptr<ns3::Packet> pkt)
{
    if (pkt->GetSize() < 1) return;
    uint8_t typeByte = 0;
    pkt->CopyData(&typeByte, 1);

    // Cluster head-advert demux. Anything else (PKT_AODV_*) goes to the
    // AODV substrate so cluster-mode runs full AODV data forwarding.
    if (typeByte == 0x0D) {
        uint8_t buf[10];
        uint32_t copyLen = std::min<uint32_t>(pkt->GetSize(), 10u);
        pkt->CopyData(buf, copyLen);
        HandleHeadAdv(buf);
        return;
    }

    // AODV substrate demux (covers PKT_AODV_RREQ / RREP / RERR / DATA /
    // CI_REDUCE — same packet types BleNode::OnReceive's switch handles
    // for non-cluster modes).
    m_aodvSubstrate->HandlePacket(pkt);
}

void ClusterNodeEngine::HandleHeadAdv(const uint8_t* buf)
{
    uint32_t headId = (buf[1] << 24) | (buf[2] << 16) | (buf[3] << 8) | buf[4];
    uint32_t seq    = (buf[5] << 24) | (buf[6] << 16) | (buf[7] << 8) | buf[8];
    uint8_t  hops   = buf[9];

    uint64_t uid = (static_cast<uint64_t>(headId) << 32) | seq;
    if (m_advSeen.count(uid)) return;
    m_advSeen.insert(uid);

    if (headId > m_info.headId
        || (headId == m_info.headId && hops + 1u < m_info.hopToHead))
    {
        m_info.headId    = headId;
        m_info.hopToHead = hops + 1;
        m_info.isHead    = (m_tx.selfNodeId == headId);
    }

    if (hops < m_cfg.maxAdvHops) {
        uint8_t fwd[10];
        std::memcpy(fwd, buf, 10);
        fwd[9] = hops + 1;
        auto fp = ns3::Create<ns3::Packet>(fwd, 10);
        if (m_tx.broadcastToPeers) m_tx.broadcastToPeers(UINT32_MAX, fp);
    }
}
