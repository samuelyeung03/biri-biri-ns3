#include "ZrpNodeEngine.h"
#include "ns3/simulator.h"
#include <cstring>

// Wire format mirrors ZrpRouting.h byte-for-byte:
//   IARP (14B)  : 0x09 src(4) seq(4) ttl(1) prevHop(4)
//   IERP REQ(18): 0x0A src(4) dst(4) rreqId(4) hops(1) prevHop(4)
//   IERP REP(18): 0x0B src(4) dst(4) rreqId(4) hops(1) prevHop(4)

void ZrpNodeEngine::StartBeacons(double simTime)
{
    m_simTime = simTime;
    ScheduleIarp();
}

void ZrpNodeEngine::ScheduleIarp()
{
    ns3::Simulator::Schedule(ns3::MilliSeconds(m_cfg.iarpIntervalMs),
        &ZrpNodeEngine::IarpTick, this);
}

void ZrpNodeEngine::IarpTick()
{
    if (ns3::Simulator::Now().GetSeconds() >= m_simTime) return;
    uint32_t self = m_tx.selfNodeId;
    uint32_t seq  = m_iarpSeq++;
    uint8_t buf[14];
    buf[0] = 0x09;
    buf[1] = (self >> 24); buf[2] = (self >> 16); buf[3] = (self >> 8); buf[4] = self;
    buf[5] = (seq >> 24);  buf[6] = (seq >> 16);  buf[7] = (seq >> 8);  buf[8] = seq;
    buf[9] = static_cast<uint8_t>(m_cfg.zoneRadius);
    buf[10] = buf[1]; buf[11] = buf[2]; buf[12] = buf[3]; buf[13] = buf[4];
    auto pkt = ns3::Create<ns3::Packet>(buf, 14);
    if (m_tx.broadcastToPeers) m_tx.broadcastToPeers(UINT32_MAX, pkt);
    ScheduleIarp();
}

void ZrpNodeEngine::HandlePacket(ns3::Ptr<ns3::Packet> pkt)
{
    if (pkt->GetSize() < 1) return;
    uint8_t buf[18];
    uint32_t copyLen = std::min<uint32_t>(pkt->GetSize(), 18u);
    pkt->CopyData(buf, copyLen);
    switch (buf[0]) {
        case 0x09: HandleIarp(buf); break;
        case 0x0A: HandleIerpReq(buf); break;
        case 0x0B: HandleIerpRep(buf); break;
        default: break;
    }
}

void ZrpNodeEngine::HandleIarp(const uint8_t* buf)
{
    uint32_t src = (buf[1] << 24) | (buf[2] << 16) | (buf[3] << 8) | buf[4];
    uint32_t seq = (buf[5] << 24) | (buf[6] << 16) | (buf[7] << 8) | buf[8];
    uint8_t  ttl = buf[9];
    uint32_t prevHop = (buf[10] << 24) | (buf[11] << 16) | (buf[12] << 8) | buf[13];

    if (src == m_tx.selfNodeId) return;  // own beacon echo

    uint64_t uid = (static_cast<uint64_t>(src) << 32) | seq;
    if (m_iarpSeen.count(uid)) return;
    m_iarpSeen.insert(uid);

    uint32_t hops = m_cfg.zoneRadius - ttl + 1;
    int64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
    auto& entry = m_zoneTable[src];
    if (hops < entry.hops || !entry.valid(nowUs)) {
        entry.nextHop  = prevHop;
        entry.hops     = hops;
        entry.expiryUs = nowUs + m_cfg.routeTimeoutMs * 1000LL;
    }

    if (ttl <= 1) return;
    uint8_t fwd[14];
    std::memcpy(fwd, buf, 14);
    fwd[9]  = ttl - 1;
    uint32_t self = m_tx.selfNodeId;
    fwd[10] = (self >> 24); fwd[11] = (self >> 16); fwd[12] = (self >> 8); fwd[13] = self;
    auto fp = ns3::Create<ns3::Packet>(fwd, 14);
    if (m_tx.broadcastToPeers) m_tx.broadcastToPeers(prevHop, fp);
}

void ZrpNodeEngine::HandleIerpReq(const uint8_t* buf)
{
    uint32_t src    = (buf[1] << 24) | (buf[2] << 16) | (buf[3] << 8) | buf[4];
    uint32_t dst    = (buf[5] << 24) | (buf[6] << 16) | (buf[7] << 8) | buf[8];
    uint32_t rreqId = (buf[9] << 24) | (buf[10] << 16) | (buf[11] << 8) | buf[12];
    uint8_t  hops   = buf[13];
    uint32_t prevHop = (buf[14] << 24) | (buf[15] << 16) | (buf[16] << 8) | buf[17];

    uint64_t uid = (static_cast<uint64_t>(src) << 32) | rreqId;
    if (m_ierpSeen.count(uid)) return;
    m_ierpSeen.insert(uid);

    int64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
    auto& rev = m_interTable[src];
    if (static_cast<uint32_t>(hops) < rev.hops || !rev.valid(nowUs)) {
        rev.nextHop  = prevHop;
        rev.hops     = hops;
        rev.expiryUs = nowUs + m_cfg.routeTimeoutMs * 1000LL;
    }

    uint32_t self = m_tx.selfNodeId;
    if (self == dst || m_zoneTable.count(dst)) {
        uint8_t rep[18];
        rep[0] = 0x0B;
        rep[1] = buf[1]; rep[2] = buf[2]; rep[3] = buf[3]; rep[4] = buf[4];
        rep[5] = buf[5]; rep[6] = buf[6]; rep[7] = buf[7]; rep[8] = buf[8];
        rep[9] = buf[9]; rep[10] = buf[10]; rep[11] = buf[11]; rep[12] = buf[12];
        rep[13] = hops + 1;
        rep[14] = (self >> 24); rep[15] = (self >> 16); rep[16] = (self >> 8); rep[17] = self;
        auto rpkt = ns3::Create<ns3::Packet>(rep, 18);
        if (m_tx.sendUnicast) m_tx.sendUnicast(prevHop, rpkt);
        return;
    }

    uint8_t fwd[18];
    std::memcpy(fwd, buf, 18);
    fwd[13] = hops + 1;
    fwd[14] = (self >> 24); fwd[15] = (self >> 16); fwd[16] = (self >> 8); fwd[17] = self;
    auto fp = ns3::Create<ns3::Packet>(fwd, 18);
    if (m_tx.broadcastToPeers) m_tx.broadcastToPeers(prevHop, fp);
}

void ZrpNodeEngine::HandleIerpRep(const uint8_t* buf)
{
    uint32_t src    = (buf[1] << 24) | (buf[2] << 16) | (buf[3] << 8) | buf[4];
    uint32_t dst    = (buf[5] << 24) | (buf[6] << 16) | (buf[7] << 8) | buf[8];
    uint8_t  hops   = buf[13];
    uint32_t prevHop = (buf[14] << 24) | (buf[15] << 16) | (buf[16] << 8) | buf[17];

    int64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
    auto& entry = m_interTable[dst];
    entry.nextHop  = prevHop;
    entry.hops     = hops;
    entry.expiryUs = nowUs + m_cfg.routeTimeoutMs * 1000LL;

    uint32_t self = m_tx.selfNodeId;
    if (self == src) {
        // Flush pending
        for (auto it = m_pending.begin(); it != m_pending.end(); ) {
            if (it->dst == dst) {
                SendData(dst, it->seq, it->payload, it->srcTxUs);
                it = m_pending.erase(it);
            } else {
                ++it;
            }
        }
        return;
    }
    auto it = m_interTable.find(src);
    if (it != m_interTable.end() && it->second.valid(nowUs)) {
        uint8_t fwd[18];
        std::memcpy(fwd, buf, 18);
        fwd[14] = (self >> 24); fwd[15] = (self >> 16); fwd[16] = (self >> 8); fwd[17] = self;
        auto fp = ns3::Create<ns3::Packet>(fwd, 18);
        if (m_tx.sendUnicast) m_tx.sendUnicast(it->second.nextHop, fp);
    }
}

bool ZrpNodeEngine::HasRoute(uint32_t dst) const
{
    int64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
    auto it = m_zoneTable.find(dst);
    if (it != m_zoneTable.end() && it->second.valid(nowUs)) return true;
    auto it2 = m_interTable.find(dst);
    return it2 != m_interTable.end() && it2->second.valid(nowUs);
}

uint32_t ZrpNodeEngine::GetNextHop(uint32_t dst) const
{
    int64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
    auto it = m_zoneTable.find(dst);
    if (it != m_zoneTable.end() && it->second.valid(nowUs))
        return it->second.nextHop;
    auto it2 = m_interTable.find(dst);
    if (it2 != m_interTable.end() && it2->second.valid(nowUs))
        return it2->second.nextHop;
    return UINT32_MAX;
}

void ZrpNodeEngine::SendData(uint32_t dst, uint32_t seq,
                             ns3::Ptr<ns3::Packet> payload, uint32_t srcTxUs)
{
    int64_t nowUs = ns3::Simulator::Now().GetMicroSeconds();
    uint32_t nextHop = UINT32_MAX;
    auto it = m_zoneTable.find(dst);
    if (it != m_zoneTable.end() && it->second.valid(nowUs))
        nextHop = it->second.nextHop;
    else {
        auto it2 = m_interTable.find(dst);
        if (it2 != m_interTable.end() && it2->second.valid(nowUs))
            nextHop = it2->second.nextHop;
    }

    if (nextHop != UINT32_MAX) {
        if (m_tx.sendUnicast) m_tx.sendUnicast(nextHop, payload);
        return;
    }

    if (m_pending.size() >= m_cfg.maxPending)
        m_pending.erase(m_pending.begin());
    m_pending.push_back({payload, dst, seq, srcTxUs});
    SendIerp(dst);
}

void ZrpNodeEngine::SendIerp(uint32_t dst)
{
    uint32_t self = m_tx.selfNodeId;
    uint32_t rreqId = m_ierpReqId++;
    uint8_t buf[18];
    buf[0]  = 0x0A;
    buf[1]  = (self >> 24);  buf[2]  = (self >> 16);  buf[3]  = (self >> 8);  buf[4]  = self;
    buf[5]  = (dst >> 24);   buf[6]  = (dst >> 16);   buf[7]  = (dst >> 8);   buf[8]  = dst;
    buf[9]  = (rreqId >> 24); buf[10] = (rreqId >> 16); buf[11] = (rreqId >> 8); buf[12] = rreqId;
    buf[13] = 0;
    buf[14] = (self >> 24); buf[15] = (self >> 16); buf[16] = (self >> 8); buf[17] = self;
    auto pkt = ns3::Create<ns3::Packet>(buf, 18);
    if (m_tx.broadcastToPeers) m_tx.broadcastToPeers(UINT32_MAX, pkt);
}
