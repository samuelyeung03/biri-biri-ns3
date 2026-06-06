#include "AodvNodeEngine.h"
// Phase-1 compile-check: pull in the sibling per-node engines so the
// CMake target that owns this .cc validates all four headers in one TU.
#include "FloodNodeEngine.h"  // NOLINT(misc-include-cleaner)
#include "DsrNodeEngine.h"    // NOLINT(misc-include-cleaner)
#include <algorithm>
#include <cstdint>
#include <cstdlib>

using namespace ns3;

// ── Public API ───────────────────────────────────────────────────────────
void AodvNodeEngine::SendData(uint32_t dst, uint32_t seq,
                              Ptr<Packet> payload, uint32_t srcTxUs)
{
    if (m_cfg.mode == RoutingMode::AOMDV) AomdvSend(dst, seq, payload, srcTxUs);
    else                                  AodvSend (dst, seq, payload, srcTxUs);
}

void AodvNodeEngine::HandlePacket(Ptr<Packet> pkt)
{
    if (pkt->GetSize() < 1) return;
    uint8_t typeByte = 0;
    pkt->CopyData(&typeByte, 1);
    switch (static_cast<AppPktType>(typeByte))
    {
        case PKT_AODV_RREQ:      HandleRreq(pkt);      break;
        case PKT_AODV_RREP:      HandleRrep(pkt);      break;
        case PKT_AODV_RERR:      HandleRerr(pkt);      break;
        case PKT_AODV_DATA:      HandleData(pkt);      break;
        case PKT_AODV_CI_REDUCE: HandleCiReduce(pkt);  break;
        default: break;
    }
}

uint32_t AodvNodeEngine::GetNextHop(uint32_t dst) const
{
    auto mIt = m_aomdvTable.find(dst);
    if (mIt != m_aomdvTable.end() && !mIt->second.empty())
        return mIt->second.front().nextHop;
    auto it = m_aodvTable.find(dst);
    if (it != m_aodvTable.end() && it->second.valid)
        return it->second.nextHop;
    return UINT32_MAX;
}

bool AodvNodeEngine::HasRoute(uint32_t dst) const
{
    auto mIt = m_aomdvTable.find(dst);
    if (mIt != m_aomdvTable.end() && !mIt->second.empty()) return true;
    auto it = m_aodvTable.find(dst);
    if (it != m_aodvTable.end() && it->second.valid) return true;
    return false;
}

// ── RREQ ─────────────────────────────────────────────────────────────────
void AodvNodeEngine::SendRreq(uint32_t dstNode)
{
    if (m_searching.count(dstNode)) return;
    m_searching.insert(dstNode);

    if (!m_rreqRetries.count(dstNode))
        m_rreqRetries[dstNode] = AodvConst::RREQ_RETRIES;

    m_ownSeq++;
    uint32_t rid = ++m_rreqId;
    uint64_t cacheKey = (static_cast<uint64_t>(m_tx.selfNodeId) << 32) | rid;
    m_rreqSeen.insert(cacheKey);

    uint32_t dstSeq = 0;
    auto it = m_aodvTable.find(dstNode);
    if (it != m_aodvTable.end()) dstSeq = it->second.dstSeq;

    AodvRreqHeader hdr(rid, m_tx.selfNodeId, m_ownSeq, dstNode, dstSeq, 0,
                       m_tx.selfNodeId);
    Ptr<Packet> pkt = Create<Packet>(0);
    pkt->AddHeader(hdr);
    m_tx.broadcastToPeers(UINT32_MAX, pkt);

    Simulator::Schedule(MilliSeconds(AodvConst::RETRY_INTERVAL_MS),
        [this, dstNode]() { RreqRetry(dstNode); });
}

void AodvNodeEngine::RreqRetry(uint32_t dstNode)
{
    if (!m_searching.count(dstNode)) return;

    auto& retries = m_rreqRetries[dstNode];
    if (retries == 0)
    {
        m_searching.erase(dstNode);
        m_rreqRetries.erase(dstNode);
        m_pending.erase(
            std::remove_if(m_pending.begin(), m_pending.end(),
                [dstNode](const PendingPkt& p){ return p.dst == dstNode; }),
            m_pending.end());
        return;
    }
    retries--;
    m_searching.erase(dstNode);
    SendRreq(dstNode);
}

// ── Source Send (AODV/AOMDV) ─────────────────────────────────────────────
void AodvNodeEngine::AodvSend(uint32_t dstNode, uint32_t seq,
                              Ptr<Packet> payload, uint32_t srcTxUs)
{
    auto it = m_aodvTable.find(dstNode);
    if (it != m_aodvTable.end() && it->second.valid &&
        m_tx.isConnected(it->second.nextHop))
    {
        uint32_t nextHop = it->second.nextHop;
        bool softExp = (Simulator::Now() > it->second.expiry);
        if (!softExp)
            it->second.expiry = Simulator::Now()
                              + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
        AodvDataHeader hdr(m_tx.selfNodeId, dstNode, seq, srcTxUs, nextHop);
        Ptr<Packet> p = payload->Copy();
        p->AddHeader(hdr);
        DataSeen((static_cast<uint64_t>(m_tx.selfNodeId) << 32) | seq);
        if (softExp) SendRreq(dstNode);
        m_tx.sendUnicast(nextHop, p);
        return;
    }

    PendingPkt pp;
    pp.payload = payload->Copy();
    pp.dst     = dstNode;
    pp.seq     = seq;
    pp.srcTxUs = srcTxUs;
    pp.expiry  = Simulator::Now()
               + MilliSeconds(AodvConst::DISCOVERY_TIMEOUT_MS);

    uint32_t cnt = 0;
    for (auto& p : m_pending) if (p.dst == dstNode) cnt++;
    if (cnt >= AodvConst::MAX_PENDING)
    {
        for (auto it2 = m_pending.begin(); it2 != m_pending.end(); ++it2)
            if (it2->dst == dstNode) { m_pending.erase(it2); break; }
    }
    m_pending.push_back(pp);
    SendRreq(dstNode);
}

void AodvNodeEngine::AomdvSend(uint32_t dstNode, uint32_t seq,
                               Ptr<Packet> payload, uint32_t srcTxUs)
{
    uint32_t nextHop = UINT32_MAX;
    if (AomdvSelectNextHop(dstNode, nextHop))
    {
        AodvDataHeader hdr(m_tx.selfNodeId, dstNode, seq, srcTxUs, nextHop);
        Ptr<Packet> p = payload->Copy();
        p->AddHeader(hdr);
        DataSeen((static_cast<uint64_t>(m_tx.selfNodeId) << 32) | seq);
        m_tx.sendUnicast(nextHop, p);
        return;
    }

    PendingPkt pp;
    pp.payload = payload->Copy();
    pp.dst     = dstNode;
    pp.seq     = seq;
    pp.srcTxUs = srcTxUs;
    pp.expiry  = Simulator::Now()
               + MilliSeconds(AodvConst::DISCOVERY_TIMEOUT_MS);

    uint32_t cnt = 0;
    for (auto& p : m_pending) if (p.dst == dstNode) cnt++;
    if (cnt >= AodvConst::MAX_PENDING)
    {
        for (auto it2 = m_pending.begin(); it2 != m_pending.end(); ++it2)
            if (it2->dst == dstNode) { m_pending.erase(it2); break; }
    }
    m_pending.push_back(pp);
    SendRreq(dstNode);
}

// ── AOMDV multipath helpers ──────────────────────────────────────────────
bool AodvNodeEngine::AomdvSelectNextHop(uint32_t dstNode, uint32_t& nextHop)
{
    auto tableIt = m_aomdvTable.find(dstNode);
    if (tableIt == m_aomdvTable.end()) return false;

    auto& routes = tableIt->second;
    const Time now = Simulator::Now();

    auto isUsable = [&](const AomdvRoute& r) {
        return r.valid && now <= r.expiry && m_tx.isConnected(r.nextHop);
    };

    auto primaryIt = m_aomdvPrimaryNextHop.find(dstNode);
    if (primaryIt != m_aomdvPrimaryNextHop.end())
    {
        for (auto& r : routes)
        {
            if (r.nextHop != primaryIt->second) continue;
            if (!isUsable(r)) break;
            nextHop = r.nextHop;
            r.expiry = now + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
            return true;
        }
        m_aomdvPrimaryNextHop.erase(primaryIt);
    }

    uint32_t bestHop = UINT32_MAX;
    size_t bestIdx   = routes.size();
    for (size_t i = 0; i < routes.size(); ++i)
    {
        if (!isUsable(routes[i])) continue;
        if (routes[i].hopCount < bestHop)
        {
            bestHop = routes[i].hopCount;
            bestIdx = i;
        }
    }
    if (bestIdx == routes.size()) return false;
    m_aomdvPrimaryNextHop[dstNode] = routes[bestIdx].nextHop;
    nextHop = routes[bestIdx].nextHop;
    routes[bestIdx].expiry = now + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
    return true;
}

void AodvNodeEngine::AomdvAddRoute(uint32_t dstNode, uint32_t nextHop,
                                   uint32_t hopCount, uint32_t dstSeq)
{
    auto& routes = m_aomdvTable[dstNode];
    Time now = Simulator::Now();
    routes.erase(std::remove_if(routes.begin(), routes.end(),
        [&](const AomdvRoute& r){ return !r.valid || now > r.expiry; }),
        routes.end());

    for (auto& r : routes)
    {
        if (r.nextHop == nextHop)
        {
            r.hopCount = std::min(r.hopCount, hopCount);
            r.dstSeq   = std::max(r.dstSeq, dstSeq);
            r.valid    = true;
            r.expiry   = now + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
            return;
        }
    }
    AomdvRoute r;
    r.nextHop  = nextHop;
    r.hopCount = hopCount;
    r.dstSeq   = dstSeq;
    r.valid    = true;
    r.expiry   = now + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
    routes.push_back(r);
    std::sort(routes.begin(), routes.end(),
        [](const AomdvRoute& a, const AomdvRoute& b) {
            return a.hopCount != b.hopCount ? a.hopCount < b.hopCount
                                            : a.nextHop  < b.nextHop;
        });
    if (routes.size() > 3) routes.resize(3);
}

uint64_t AodvNodeEngine::AomdvRrepKey(const AodvRrepHeader& hdr)
{
    uint64_t key = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetDst();
    key ^= (static_cast<uint64_t>(hdr.GetPrevHop()) << 8);
    key ^= (static_cast<uint64_t>(hdr.GetDstSeq() & 0xFFFF) << 48);
    return key;
}

std::vector<uint32_t> AodvNodeEngine::BuildPath(uint32_t dst)
{
    std::vector<uint32_t> path;
    path.push_back(m_tx.selfNodeId);
    std::unordered_set<uint32_t> visited;
    visited.insert(m_tx.selfNodeId);
    uint32_t cur = m_tx.selfNodeId;

    // Hard cap = maxTtl + 1 (path can have maxTtl hops). Visited set is the
    // real cycle guard; cap is a backstop.
    const uint32_t maxLen = m_cfg.maxTtl + 1u;
    while (cur != dst && path.size() <= maxLen)
    {
        uint32_t next = UINT32_MAX;
        if (cur == m_tx.selfNodeId)
        {
            auto it = m_aodvTable.find(dst);
            if (it == m_aodvTable.end() || !it->second.valid) break;
            next = it->second.nextHop;
        }
        else
        {
            if (!m_tx.peerNextHop) break;
            next = m_tx.peerNextHop(cur, dst);
            if (next == UINT32_MAX) break;
        }
        if (visited.count(next)) break;
        visited.insert(next);
        path.push_back(next);
        cur = next;
    }
    if (cur != dst) path.clear();
    return path;
}

// ── HandleRreq ───────────────────────────────────────────────────────────
void AodvNodeEngine::HandleRreq(Ptr<Packet> pkt)
{
    AodvRreqHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    uint64_t cacheKey = (static_cast<uint64_t>(hdr.GetSrc()) << 32)
                      | hdr.GetRreqId();
    if (!m_rreqSeen.insert(cacheKey).second) return;

    uint32_t prevHop = hdr.GetPrevHop();
    AodvRoute& rev = m_aodvTable[hdr.GetSrc()];
    uint32_t newHops = hdr.GetHopCount() + 1;
    if (!rev.valid || newHops < rev.hopCount)
    {
        rev.nextHop  = prevHop;
        rev.hopCount = newHops;
        rev.valid    = true;
        rev.expiry   = Simulator::Now()
                     + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
    }

    if (m_tx.selfNodeId == hdr.GetDst())
    {
        m_ownSeq++;
        AodvRrepHeader rrep(hdr.GetSrc(), m_tx.selfNodeId, m_ownSeq, 0,
                            m_tx.selfNodeId);
        Ptr<Packet> rpkt = Create<Packet>(0);
        rpkt->AddHeader(rrep);
        uint64_t rrepKey = (static_cast<uint64_t>(hdr.GetSrc()) << 32)
                         | m_tx.selfNodeId;
        m_rrepSeen.insert(rrepKey);
        m_aomdvRrepSeen.insert(AomdvRrepKey(rrep));
        m_tx.broadcastToPeers(UINT32_MAX, rpkt);
        return;
    }

    if (m_cfg.clmMax > 0)
    {
        uint64_t fk = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetDst();
        if (!m_activeFlows.count(fk) && m_activeFlows.size() >= m_cfg.clmMax)
            return;
    }

    if (static_cast<uint32_t>(hdr.GetHopCount()) + 1u < m_cfg.maxTtl)
    {
        AodvRreqHeader fwd = hdr;
        fwd.SetHopCount(hdr.GetHopCount() + 1);
        fwd.SetPrevHop(m_tx.selfNodeId);
        Ptr<Packet> fpkt = Create<Packet>(0);
        fpkt->AddHeader(fwd);
        uint32_t jitterMs = static_cast<uint32_t>(
            static_cast<double>(std::rand()) / RAND_MAX
            * AodvConst::RREQ_JITTER_MAX_MS);
        uint32_t capPrev = prevHop;
        Simulator::Schedule(MilliSeconds(jitterMs),
            [this, capPrev, fpkt]() {
                m_tx.broadcastToPeers(capPrev, fpkt);
            });
    }
}

// ── HandleRrep ───────────────────────────────────────────────────────────
void AodvNodeEngine::HandleRrep(Ptr<Packet> pkt)
{
    AodvRrepHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    if (m_cfg.mode == RoutingMode::AOMDV && m_tx.selfNodeId == hdr.GetSrc())
    {
        if (!m_aomdvRrepSeen.insert(AomdvRrepKey(hdr)).second) return;
    }
    else
    {
        uint64_t rrepKey = (static_cast<uint64_t>(hdr.GetSrc()) << 32)
                         | ((hdr.GetDst() & 0xFFFF) << 16)
                         | ((hdr.GetDstSeq() & 0xFFFF));
        if (!m_rrepSeen.insert(rrepKey).second) return;
    }

    uint32_t prevHop = hdr.GetPrevHop();
    AodvRoute& fwd = m_aodvTable[hdr.GetDst()];
    uint32_t newHops = hdr.GetHopCount() + 1;

    bool shouldUpdate = false;
    if (m_cfg.mode == RoutingMode::AOMDV && m_tx.selfNodeId == hdr.GetSrc())
        shouldUpdate = !fwd.valid;
    else
        shouldUpdate = (!fwd.valid || fwd.dstSeq < hdr.GetDstSeq()
                       || (fwd.dstSeq == hdr.GetDstSeq()
                           && newHops < fwd.hopCount));

    if (shouldUpdate)
    {
        fwd.nextHop  = prevHop;
        fwd.hopCount = newHops;
        fwd.dstSeq   = hdr.GetDstSeq();
        fwd.valid    = true;
        fwd.expiry   = Simulator::Now()
                     + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
    }

    if (m_cfg.mode == RoutingMode::AOMDV && m_tx.selfNodeId == hdr.GetSrc())
        AomdvAddRoute(hdr.GetDst(), prevHop, newHops, hdr.GetDstSeq());

    if (m_tx.selfNodeId == hdr.GetSrc())
    {
        bool discoveryCompleted = m_searching.erase(hdr.GetDst()) > 0;
        if (m_cfg.mode == RoutingMode::AOMDV && discoveryCompleted)
        {
            uint32_t bestHop = UINT32_MAX, bestNext = UINT32_MAX;
            auto tableIt = m_aomdvTable.find(hdr.GetDst());
            if (tableIt != m_aomdvTable.end())
            {
                for (auto& r : tableIt->second)
                {
                    if (!r.valid || Simulator::Now() > r.expiry) continue;
                    if (r.hopCount < bestHop)
                    {
                        bestHop  = r.hopCount;
                        bestNext = r.nextHop;
                    }
                }
            }
            if (bestNext != UINT32_MAX)
            {
                m_aomdvPrimaryNextHop[hdr.GetDst()] = bestNext;
                auto fit = m_aodvTable.find(hdr.GetDst());
                if (fit != m_aodvTable.end())
                {
                    fit->second.nextHop  = bestNext;
                    fit->second.hopCount = bestHop;
                    fit->second.valid    = true;
                    fit->second.expiry   = Simulator::Now()
                                  + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
                }
            }
        }
        if (discoveryCompleted)
        {
            if (m_cfg.mode == RoutingMode::AOMDV) AomdvFlushPending(hdr.GetDst());
            else                                  FlushPending(hdr.GetDst());
            if (onRouteFound)
            {
                auto path = BuildPath(hdr.GetDst());
                onRouteFound(hdr.GetDst(), path);
            }
        }
        return;
    }

    AodvRrepHeader fwdRrep(hdr.GetSrc(), hdr.GetDst(), hdr.GetDstSeq(),
                           static_cast<uint8_t>(newHops), m_tx.selfNodeId);
    Ptr<Packet> fpkt = Create<Packet>(0);
    fpkt->AddHeader(fwdRrep);
    auto revIt = m_aodvTable.find(hdr.GetSrc());
    if (revIt != m_aodvTable.end() && revIt->second.valid &&
        m_tx.isConnected(revIt->second.nextHop) &&
        revIt->second.nextHop != prevHop)
        m_tx.sendUnicast(revIt->second.nextHop, fpkt);
    else
        m_tx.broadcastToPeers(prevHop, fpkt);
}

// ── HandleRerr ───────────────────────────────────────────────────────────
void AodvNodeEngine::HandleRerr(Ptr<Packet> pkt)
{
    AodvRerrHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    auto it = m_aodvTable.find(hdr.GetUnreachDst());
    if (it != m_aodvTable.end())
    {
        it->second.valid = false;
        Ptr<Packet> fpkt = Create<Packet>(0);
        fpkt->AddHeader(hdr);
        m_tx.broadcastToPeers(UINT32_MAX, fpkt);
    }
    auto mIt = m_aomdvTable.find(hdr.GetUnreachDst());
    if (mIt != m_aomdvTable.end())
        for (auto& r : mIt->second) r.valid = false;
    m_aomdvPrimaryNextHop.erase(hdr.GetUnreachDst());
}

// ── HandleData ───────────────────────────────────────────────────────────
void AodvNodeEngine::HandleData(Ptr<Packet> pkt)
{
    AodvDataHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    if (m_tx.selfNodeId != hdr.GetDst()
        && hdr.GetNextHop() != UINT32_MAX
        && m_tx.selfNodeId != hdr.GetNextHop())
        return;

    uint64_t uid = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetSeq();
    if (!DataSeen(uid)) return;

    if (m_tx.selfNodeId == hdr.GetDst())
    {
        uint64_t nowUs   = Simulator::Now().GetMicroSeconds();
        uint64_t srcTxUs = hdr.GetSrcTxUs();
        if (srcTxUs > 0 && nowUs >= srcTxUs)
        {
            uint64_t owdUs = nowUs - srcTxUs;
            latencySumUs += owdUs;
            hopSum       += hdr.GetHops();
            deliveredCount++;
            if (onDelivery) onDelivery(pkt->GetSize(), owdUs, hdr.GetHops());
        }
        return;
    }

    auto it = m_aodvTable.find(hdr.GetDst());
    uint32_t nextHop = UINT32_MAX;
    bool haveRoute = false;
    bool softExp   = false;

    if (it != m_aodvTable.end() && it->second.valid &&
        m_tx.isConnected(it->second.nextHop))
    {
        nextHop = it->second.nextHop;
        softExp = (Simulator::Now() > it->second.expiry);
        if (!softExp)
            it->second.expiry = Simulator::Now()
                              + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
        haveRoute = true;
    }

    if (!haveRoute && m_cfg.mode == RoutingMode::AOMDV)
    {
        uint32_t alt = UINT32_MAX;
        if (AomdvSelectNextHop(hdr.GetDst(), alt))
        {
            auto& route = m_aodvTable[hdr.GetDst()];
            route.nextHop = alt;
            route.valid   = true;
            route.expiry  = Simulator::Now()
                          + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
            nextHop   = alt;
            haveRoute = true;
        }
    }

    if (!haveRoute)
    {
        if (m_cfg.mode == RoutingMode::AOMDV) SendRreq(hdr.GetDst());
        AodvRerrHeader rerr(hdr.GetDst(), 0);
        Ptr<Packet> rpkt = Create<Packet>(0);
        rpkt->AddHeader(rerr);
        m_tx.broadcastToPeers(UINT32_MAX, rpkt);
        return;
    }

    if (m_cfg.clmMax > 0)
    {
        uint64_t fk = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetDst();
        m_activeFlows.insert(fk);
    }

    hdr.SetNextHop(nextHop);
    hdr.SetHops(hdr.GetHops() + 1);
    hdr.SetLastTxUs(static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
    pkt->AddHeader(hdr);
    if (softExp) SendRreq(hdr.GetDst());
    // DEFER-RELAY (H-2026-06-06): single-site hook. With deferRelay==false
    // (default), MaybeDeferUnicast's FIRST statement calls
    // m_tx.sendUnicast(nextHop, pkt); return — control flow + timing
    // byte-identical to today. Other sendUnicast call sites in this file
    // (RREQ/RREP/RERR/CI-reduce) are control plane and stay direct.
    MaybeDeferUnicast(nextHop, pkt);
}

// ── MaybeDeferUnicast ────────────────────────────────────────────────────
// DEFER-RELAY (H-2026-06-06): relay-side data-forward gate.
//
// Default-off byte-identity: the FIRST statement in the function body when
// m_cfg.deferRelay==false is m_tx.sendUnicast(nextHop, pkt); return; — no
// observable side effect, identical control flow and timing to a direct
// m_tx.sendUnicast call. This is the spec-methodology Pass 0 gating
// invariant.
//
// When deferRelay==true: query the relay's outbound LM toward nextHop for
// its next CE-anchor via BleNode::GetInstance(self)->GetNextOutboundCeAnchor(nextHop)
// and Simulator::Schedule the unicast to fire deferPadUs before that
// anchor. Three fail-safe gates fall through to immediate sendUnicast:
//   (i)   no pending CE on the LM (anchor == 0),
//   (ii)  defer target is at or before now (signed delay <= 0),
//   (iii) defer delay > 0.9 × CI_us (overshoot cap; bounds worst case at
//         the baseline uniform[S, CI]).
// Spec invariants preserved: defer is upstream of LM Enqueue; CE budget,
// MD bit semantics, T_IFS, per-connection anchor independence, and L2CAP
// CID semantics all run unchanged once the deferred sendUnicast finally
// fires. The accessor is read-only and never mutates anchor placement.
void AodvNodeEngine::MaybeDeferUnicast(uint32_t nextHop, Ptr<Packet> pkt)
{
    // Pass-0 byte-identity invariant: when m_cfg.deferRelay==false the
    // FIRST statement in the function body is m_tx.sendUnicast(nextHop,
    // pkt); return — no observable side effects on the off path. All
    // counter writes live inside the deferRelay==true branch below so
    // they do NOT execute under the default flag.
    if (!m_cfg.deferRelay) { m_tx.sendUnicast(nextHop, pkt); return; }

    auto& dc = GetDeferCounters();
    dc.total++;

    // The wiring layer (BleNode::BuildEngineTransport) provides
    // getNextOutboundCeAnchor as a thin closure over
    // BleNode::GetNextOutboundCeAnchor (which delegates to per-LM
    // BleLinkManager::GetNextCeAnchor). Read-only; returns Time(0) when
    // no LM exists toward nextHop or no CE is pending.
    if (!m_tx.getNextOutboundCeAnchor) {
        dc.fallthroughNoLm++;
        m_tx.sendUnicast(nextHop, pkt); return;
    }
    Time anchor = m_tx.getNextOutboundCeAnchor(nextHop);
    if (anchor == Time(0)) { dc.fallthroughNoLm++;
                             m_tx.sendUnicast(nextHop, pkt); return; }

    Time now = Simulator::Now();
    int64_t deferUs =
        anchor.GetMicroSeconds()
      - static_cast<int64_t>(m_cfg.deferPadUs)
      - now.GetMicroSeconds();

    // Fail-safe gate (ii): defer target already past — ride the next CE
    // without waiting (uniform[S, CI] tail at baseline, but cannot
    // overshoot to anchor+1).
    if (deferUs <= 0) { dc.fallthroughPast++;
                        m_tx.sendUnicast(nextHop, pkt); return; }

    // Fail-safe gate (iii): overshoot cap at 0.9 × CI. CI is in 1.25 ms
    // units; ×1250 → µs. Signed comparison; the gate-(ii) negative case
    // already short-circuited above (defensive: cap is checked on a
    // strictly-positive value).
    int64_t capUs =
        static_cast<int64_t>(m_cfg.connIntervalUnits) * 1250;
    capUs = (capUs * 9) / 10;
    if (deferUs > capUs) { dc.fallthroughCap++;
                           m_tx.sendUnicast(nextHop, pkt); return; }

    // Defer the unicast. Capture `m_tx`, `nextHop`, `pkt` by value so a
    // mid-defer route invalidation does not leave a dangling reference;
    // sendUnicast's existing failure path handles the case where the
    // route is no longer connected at fire time (baseline behavior).
    dc.deferred++;
    NodeTransport txCopy = m_tx;
    Simulator::Schedule(MicroSeconds(deferUs),
        [txCopy, nextHop, pkt]() {
            txCopy.sendUnicast(nextHop, pkt);
        });
}

AodvNodeEngine::DeferCounters& AodvNodeEngine::GetDeferCounters()
{
    static AodvNodeEngine::DeferCounters s_dc;
    return s_dc;
}

void AodvNodeEngine::ResetDeferCounters()
{
    GetDeferCounters() = AodvNodeEngine::DeferCounters{};
}

// ── HandleCiReduce ──────────────────────────────────────────────────────
void AodvNodeEngine::HandleCiReduce(Ptr<Packet> pkt)
{
    AodvCiReduceHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    if (hdr.GetPrevHop() != UINT32_MAX
        && m_cfg.postRouteCiUnits > 0
        && onCiReduce)
        onCiReduce(hdr.GetPrevHop(), m_cfg.postRouteCiUnits);

    if (m_tx.selfNodeId == hdr.GetDst()) return;

    auto it = m_aodvTable.find(hdr.GetDst());
    if (it == m_aodvTable.end() || !it->second.valid) return;
    uint32_t nextHop = it->second.nextHop;
    if (!m_tx.isConnected(nextHop)) return;

    hdr.SetNextHop(nextHop);
    hdr.SetPrevHop(m_tx.selfNodeId);
    pkt->AddHeader(hdr);
    m_tx.sendUnicast(nextHop, pkt);
}

// ── Pending flush (AODV) ─────────────────────────────────────────────────
void AodvNodeEngine::FlushPending(uint32_t dstNode)
{
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
        [dstNode](const PendingPkt& p) {
            return p.dst == dstNode && Simulator::Now() > p.expiry;
        }),
        m_pending.end());
    if (!m_flushScheduled.count(dstNode))
    {
        m_flushScheduled.insert(dstNode);
        ScheduledFlushNext(dstNode);
    }
}

void AodvNodeEngine::ScheduledFlushNext(uint32_t dstNode)
{
    m_flushScheduled.erase(dstNode);
    for (auto it = m_pending.begin(); it != m_pending.end(); )
    {
        if (it->dst != dstNode) { ++it; continue; }
        if (Simulator::Now() > it->expiry) { it = m_pending.erase(it); continue; }
        auto routeIt = m_aodvTable.find(dstNode);
        if (routeIt == m_aodvTable.end() || !routeIt->second.valid ||
            !m_tx.isConnected(routeIt->second.nextHop))
            break;
        uint32_t nextHop = routeIt->second.nextHop;
        bool softExp = (Simulator::Now() > routeIt->second.expiry);
        if (softExp) SendRreq(dstNode);
        else
            routeIt->second.expiry = Simulator::Now()
                                   + MilliSeconds(AodvConst::ROUTE_TIMEOUT_MS);
        Ptr<Packet> p = it->payload ? it->payload->Copy() : nullptr;
        uint32_t seq     = it->seq;
        uint32_t srcTxUs = it->srcTxUs;
        it = m_pending.erase(it);
        if (!p) break;
        AodvDataHeader dh(m_tx.selfNodeId, dstNode, seq, srcTxUs, nextHop);
        p->AddHeader(dh);
        DataSeen((static_cast<uint64_t>(m_tx.selfNodeId) << 32) | seq);
        m_tx.sendUnicast(nextHop, p);
        bool more = false;
        for (auto& pp : m_pending) if (pp.dst == dstNode) { more = true; break; }
        if (more && !m_flushScheduled.count(dstNode))
        {
            m_flushScheduled.insert(dstNode);
            Simulator::Schedule(MilliSeconds(m_cfg.connIntervalUnits * 1.25),
                [this, dstNode]() { ScheduledFlushNext(dstNode); });
        }
        return;
    }
}

// ── Pending flush (AOMDV) ────────────────────────────────────────────────
void AodvNodeEngine::AomdvFlushPending(uint32_t dstNode)
{
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
        [dstNode](const PendingPkt& p) {
            return p.dst == dstNode && Simulator::Now() > p.expiry;
        }),
        m_pending.end());
    if (!m_flushScheduled.count(dstNode))
    {
        m_flushScheduled.insert(dstNode);
        AomdvScheduledFlushNext(dstNode);
    }
}

void AodvNodeEngine::AomdvScheduledFlushNext(uint32_t dstNode)
{
    m_flushScheduled.erase(dstNode);
    for (auto it = m_pending.begin(); it != m_pending.end(); )
    {
        if (it->dst != dstNode) { ++it; continue; }
        if (Simulator::Now() > it->expiry) { it = m_pending.erase(it); continue; }
        uint32_t nextHop = UINT32_MAX;
        if (!AomdvSelectNextHop(dstNode, nextHop)) break;
        Ptr<Packet> p = it->payload ? it->payload->Copy() : nullptr;
        uint32_t seq     = it->seq;
        uint32_t srcTxUs = it->srcTxUs;
        it = m_pending.erase(it);
        if (!p) break;
        AodvDataHeader dh(m_tx.selfNodeId, dstNode, seq, srcTxUs, nextHop);
        p->AddHeader(dh);
        DataSeen((static_cast<uint64_t>(m_tx.selfNodeId) << 32) | seq);
        m_tx.sendUnicast(nextHop, p);
        bool more = false;
        for (auto& pp : m_pending) if (pp.dst == dstNode) { more = true; break; }
        if (more && !m_flushScheduled.count(dstNode))
        {
            m_flushScheduled.insert(dstNode);
            Simulator::Schedule(MilliSeconds(m_cfg.connIntervalUnits * 1.25),
                [this, dstNode]() { AomdvScheduledFlushNext(dstNode); });
        }
        return;
    }
}
