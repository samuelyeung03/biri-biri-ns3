#include "AodvNodeEngine.h"
// Phase-1 compile-check: pull in the sibling per-node engines so the
// CMake target that owns this .cc validates all four headers in one TU.
#include "FloodNodeEngine.h"  // NOLINT(misc-include-cleaner)
#include "DsrNodeEngine.h"    // NOLINT(misc-include-cleaner)
#include <algorithm>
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
            // Highway gate: when biribiri && postRouteCiUnits > 0, the
            // legacy semantics (my-ble-test.cc:2095-2126) are:
            //   1. Upgrade path to CIS (UpgradePathToCis) and send the
            //      CI-reduce TLV (SendAodvCiReduce) BEFORE flushing
            //      pending data, so the TLV reaches every relay before
            //      data flows;
            //   2. Delay the data flush by (hops+1)*CI seconds so the
            //      CI shrink has propagated. Critically, this REPLACES
            //      the immediate flush — legacy at :2110-2126 either
            //      does the delayed flush (postRouteCiUnits>0 branch)
            //      OR the immediate flush, never both.
            const bool highwayGate =
                m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0;

            if (highwayGate)
            {
                // (1) Fire onPathInstall first so the wiring layer's
                //     UpgradePathToCis runs while the route is still on
                //     the table. Mirrors legacy :2095 ordering.
                auto path = BuildPath(hdr.GetDst());
                if (onPathInstall && path.size() >= 2)
                {
                    m_highwayInstalled.insert(hdr.GetDst());
                    onPathInstall(hdr.GetDst(), path);
                }
                // (2) Fire onRouteFound for the wiring layer's
                //     RoutingManager.NotifyRouteFound (legacy :2129-2133).
                if (onRouteFound) onRouteFound(hdr.GetDst(), path);
                // (3) Send the CI-reduce TLV down the path.
                SendCiReduce(hdr.GetDst());
                // (4) Schedule the delayed flush — DO NOT fire the
                //     immediate flush. Mirrors legacy :2110-2126:
                //     delayS = (hops+1) * ciUnits * 1.25e-3 seconds
                //            = (hops+1) * ciUnits * 1250 microseconds.
                uint32_t hops = static_cast<uint32_t>(path.size() > 1
                                ? path.size() - 1 : 1);
                Time delay = MicroSeconds(
                    static_cast<uint64_t>(hops + 1u)
                    * m_cfg.connIntervalUnits
                    * 1250u);
                uint32_t dst2 = hdr.GetDst();
                if (m_cfg.mode == RoutingMode::AOMDV)
                    Simulator::Schedule(delay,
                        [this, dst2]() { AomdvFlushPending(dst2); });
                else
                    Simulator::Schedule(delay,
                        [this, dst2]() { FlushPending(dst2); });
            }
            else
            {
                // Legacy default-off path: flush pending data
                // immediately, then notify wiring layer.
                if (m_cfg.mode == RoutingMode::AOMDV) AomdvFlushPending(hdr.GetDst());
                else                                  FlushPending(hdr.GetDst());
                if (onRouteFound)
                {
                    auto path = BuildPath(hdr.GetDst());
                    onRouteFound(hdr.GetDst(), path);
                }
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
    // Telemetry-only: count every accepted RERR-receive across all
    // engine instances. Read-only on routing logic; no behavior change.
    ++s_rerrReceivedTotal;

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

    // Highway teardown: only fire when this node previously installed a
    // highway to the unreachable destination (i.e., we are the original
    // source that ran onPathInstall). Idempotent on repeated RERRs.
    auto hIt = m_highwayInstalled.find(hdr.GetUnreachDst());
    if (hIt != m_highwayInstalled.end())
    {
        m_highwayInstalled.erase(hIt);
        if (m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0 && onPathTeardown)
            onPathTeardown(hdr.GetUnreachDst());
    }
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

    // PKT_TRACE: relay arrival
    if (s_pktTrace) {
        std::cout << "[RELAY_ARRIVE] t=" << Simulator::Now().GetMicroSeconds()
                  << " relay=" << m_tx.selfNodeId
                  << " src=" << hdr.GetSrc() << " dst=" << hdr.GetDst()
                  << " seq=" << hdr.GetSeq() << " hops=" << (int)hdr.GetHops()
                  << "\n";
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
        // Telemetry-only: count fresh RERR generation by a relay
        // due to missing next-hop. Read-only; no behavior change.
        ++s_rerrEmittedTotal;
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
    // PKT_TRACE: relay forward
    if (s_pktTrace) {
        std::cout << "[RELAY_FWD] t=" << Simulator::Now().GetMicroSeconds()
                  << " relay=" << m_tx.selfNodeId
                  << " nextHop=" << nextHop
                  << " seq=" << hdr.GetSeq() << " hops=" << (int)hdr.GetHops()
                  << "\n";
    }
    m_tx.sendUnicast(nextHop, pkt);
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

// ── SendCiReduce (source-side highway TLV emitter) ──────────────────────
// Mirrors legacy my-ble-test.cc:1453-1465 SendAodvCiReduce. Builds a
// single AodvCiReduceHeader unicast addressed to the next hop along the
// AODV-primary route to dst. Each forwarder shrinks its incoming-link CI
// to m_cfg.postRouteCiUnits via HandleCiReduce → onCiReduce. Idempotent
// at receiver (UpdateLinkCI is set-not-add).
void AodvNodeEngine::SendCiReduce(uint32_t dst)
{
    if (m_cfg.postRouteCiUnits == 0) return;
    auto it = m_aodvTable.find(dst);
    if (it == m_aodvTable.end() || !it->second.valid) return;
    uint32_t nextHop = it->second.nextHop;
    if (!m_tx.isConnected(nextHop)) return;

    AodvCiReduceHeader hdr(m_tx.selfNodeId, dst, nextHop, m_tx.selfNodeId);
    Ptr<Packet> pkt = Create<Packet>();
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
