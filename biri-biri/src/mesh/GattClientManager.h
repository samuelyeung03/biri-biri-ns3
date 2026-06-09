#pragma once
#include <set>
#include <map>
#include <vector>
#include <string>
#include <sstream>
#include <functional>
#include <algorithm>
#include <cstdint>
#include "ns3/ble-hci-host.h"
#include "ns3/ble-hci-types.h"
#include "ns3/ble-hci-controller.h"
#include "ns3/mobility-model.h"
#include "ns3/ble-net-device.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"
#include "../model/BleConfig.h"

// Forward declaration — BleNode registry used to query peer slot state.
class BleNode;

// Mirrors bitchat BluetoothGattClientManager.kt — central role.
// Scans for advertisers, filters by range + capacity, connects to closest peers.
// Per-node slot tracking is PRIVATE to this instance (not in any global).
class GattClientManager
{
public:
    using ConnectedCallback = std::function<void(uint32_t peerId, bool isMaster)>;

    void Start(ns3::Ptr<ns3::BleHciHost> host,
               uint32_t selfId,
               const BleConfig& ble,
               const ns3::NetDeviceContainer& bleDevices,
               const ns3::NodeContainer& nodes,
               uint32_t nNodes,
               ConnectedCallback onConnected)
    {
        m_host        = host;
        m_selfId      = selfId;
        m_ble         = ble;
        m_bleDevices  = &bleDevices;
        m_nodes       = &nodes;
        m_nNodes      = nNodes;
        m_onConnected = std::move(onConnected);

        m_collecting = true;
        host->SetAdvertisingReportCallback(
            [this](const ns3::HciLeAdvertisingReportParams& r) { OnAdvReport(r); });

        ns3::HciLeSetScanParamsParams sp{};
        sp.scanType     = 0;   // passive
        sp.scanInterval = 160;
        sp.scanWindow   = 160;
        host->LeSetScanParameters(sp);
        host->LeSetScanEnable(true);

        m_collecting = false;
        ConnectToBuffered();
    }

    void Stop()
    {
        if (m_host) m_host->LeSetScanEnable(false);
    }

    // Expose used slots so peer nodes can coordinate slot assignment.
    const std::set<uint32_t>& GetUsedSlots() const { return m_usedSlots; }

private:
    struct PeerCandidate
    {
        uint32_t          peerId;
        double            dist;
        ns3::Mac16Address addr;
        uint8_t           buf[2];
    };

    void OnAdvReport(const ns3::HciLeAdvertisingReportParams& r)
    {
        ns3::Mac16Address peerAddr;
        uint8_t buf[2] = {r.address[0], r.address[1]};
        peerAddr.CopyFrom(buf);
        std::string key = AddrKey(peerAddr);

        if (m_attempted.count(key)) return;

        uint32_t peerId = FindNodeId(peerAddr);
        if (peerId == UINT32_MAX || peerId == m_selfId) return;

        auto selfMob = m_nodes->Get(m_selfId)->GetObject<ns3::MobilityModel>();
        auto peerMob = m_nodes->Get(peerId)->GetObject<ns3::MobilityModel>();
        if (!selfMob || !peerMob) return;
        double dist = selfMob->GetDistanceFrom(peerMob);
        // linkRange comes from SimConfig; passed via BleNode at construction.
        // We store it separately to avoid coupling to SimConfig here.
        if (dist > m_linkRange) return;

        if (m_collecting)
            m_candidates.push_back({peerId, dist, peerAddr, {buf[0], buf[1]}});
        else
            TryConnect(peerId, peerAddr, buf);
    }

    void ConnectToBuffered()
    {
        std::sort(m_candidates.begin(), m_candidates.end(),
                  [](const PeerCandidate& a, const PeerCandidate& b) {
                      return a.dist < b.dist;
                  });
        for (auto& c : m_candidates)
            TryConnect(c.peerId, c.addr, c.buf);
        m_candidates.clear();
    }

    void TryConnect(uint32_t peerId, const ns3::Mac16Address& peerAddr,
                    const uint8_t buf[2])
    {
        using namespace ns3;
        std::string key = AddrKey(peerAddr);
        if (m_attempted.count(key)) return;

        if (CountPeers(m_selfId) >= m_ble.maxConn) return;
        if (CountPeers(peerId)   >= m_ble.maxConn) return;

        auto myBbm = DynamicCast<BleNetDevice>(
                         m_bleDevices->Get(m_selfId))->GetBBManager();
        if (myBbm->LinkExists(peerAddr)) return;

        m_attempted.insert(key);

        // Assign a free slot at both endpoints — private to this instance.
        const uint32_t maxSlots    = m_ble.maxConn + 1;
        const uint32_t ci_us       = m_ble.connIntervalUnits * 1250u;
        const uint32_t slotStep_us = (ci_us / maxSlots / 1250u) * 1250u;

        uint32_t slot = FindFreeSlot(peerId, maxSlots);
        if (slot == maxSlots) slot = 0; // fallback

        m_usedSlots.insert(slot);
        m_linkSlotMap[{std::min(m_selfId, peerId), std::max(m_selfId, peerId)}] = slot;
        // Also mark the slot as used at the peer side (via BleNode registry).
        RegisterSlotAtPeer(peerId, slot);

        auto peerBbm = DynamicCast<BleNetDevice>(
                           m_bleDevices->Get(peerId))->GetBBManager();
        myBbm->CreateLinkScheduled(peerBbm,
                                   BleLinkManager::Role::MASTER_ROLE,
                                   true, slot, m_ble.connIntervalUnits);

        m_peerAddrMap[peerId] = peerAddr;

        const uint32_t offset_us = slot * slotStep_us;
        Mac16Address selfAddr = Mac16Address::ConvertFrom(
            m_bleDevices->Get(m_selfId)->GetAddress());
        auto lmMe   = myBbm->GetLinkManager(peerAddr);
        auto lmPeer = peerBbm->GetLinkManager(selfAddr);
        if (lmMe)
        {
            lmMe->SetConnSupervisionTimeout(
                Seconds(m_ble.supervisionTimeoutSec));
            lmMe->SetTransmitWindowSize(
                MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000.0)));
            lmMe->SetTransmitWindowOffset(MicroSeconds(offset_us));
        }
        if (lmPeer)
        {
            lmPeer->SetConnSupervisionTimeout(
                Seconds(m_ble.supervisionTimeoutSec));
            lmPeer->SetTransmitWindowSize(
                MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000.0)));
            lmPeer->SetTransmitWindowOffset(MicroSeconds(offset_us));
        }

        if (m_onConnected) m_onConnected(peerId, /*isMaster=*/true);
    }

    // Find a slot free at both this node and the peer.
    uint32_t FindFreeSlot(uint32_t peerId, uint32_t maxSlots) const;

    // Register the chosen slot at the peer's GattClientManager.
    void RegisterSlotAtPeer(uint32_t peerId, uint32_t slot);

    uint32_t CountPeers(uint32_t nodeId) const
    {
        uint32_t count = 0;
        auto bbm = ns3::DynamicCast<ns3::BleNetDevice>(
                       m_bleDevices->Get(nodeId))->GetBBManager();
        for (uint32_t i = 0; i < m_nNodes; ++i)
        {
            if (i == nodeId) continue;
            auto addr = ns3::Mac16Address::ConvertFrom(
                            m_bleDevices->Get(i)->GetAddress());
            if (bbm->LinkExists(addr)) count++;
        }
        return count;
    }

    uint32_t FindNodeId(const ns3::Mac16Address& addr) const
    {
        for (uint32_t i = 0; i < m_nNodes; ++i)
            if (ns3::Mac16Address::ConvertFrom(
                    m_bleDevices->Get(i)->GetAddress()) == addr)
                return i;
        return UINT32_MAX;
    }

    static std::string AddrKey(const ns3::Mac16Address& addr)
    {
        std::ostringstream ss; ss << addr; return ss.str();
    }

    // ── Members ───────────────────────────────────────────────────────────
    ns3::Ptr<ns3::BleHciHost>          m_host;
    uint32_t                           m_selfId   = 0;
    BleConfig                          m_ble;
    const ns3::NetDeviceContainer*     m_bleDevices = nullptr;
    const ns3::NodeContainer*          m_nodes      = nullptr;
    uint32_t                           m_nNodes     = 0;
    double                             m_linkRange  = 80.0;
    ConnectedCallback                  m_onConnected;
    bool                               m_collecting = false;
    std::set<std::string>              m_attempted;
    std::vector<PeerCandidate>         m_candidates;

    // ── Private slot tracking (not in any global) ─────────────────────────
    std::set<uint32_t>                              m_usedSlots;
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> m_linkSlotMap;
    std::map<uint32_t, ns3::Mac16Address>           m_peerAddrMap;

public:
    // Called by peer's GattClientManager to register a slot used on this node.
    void MarkSlotUsed(uint32_t slot) { m_usedSlots.insert(slot); }

    void SetLinkRange(double r) { m_linkRange = r; }

    // DUAL-PIPE: creates a second ACL connection to an already-connected peer,
    // bypassing TryConnect's LinkExists + m_attempted guards. The new link is
    // created at the same CI/slot parameters. Returns the master-side LM of
    // the new link (or nullptr if peerId is not already connected).
    ns3::Ptr<ns3::BleLinkManager> CreateDualPipeLink(uint32_t peerId)
    {
        using namespace ns3;
        auto it = m_peerAddrMap.find(peerId);
        if (it == m_peerAddrMap.end()) return nullptr;  // must be already connected

        const Mac16Address& peerAddr = it->second;
        auto myBbm = DynamicCast<BleNetDevice>(
                         m_bleDevices->Get(m_selfId))->GetBBManager();

        // Create a second link at slot 0 — this LM will be immediately
        // CIG-managed, so the slot scheduler assignment is vestigial.
        auto peerBbm = DynamicCast<BleNetDevice>(
                           m_bleDevices->Get(peerId))->GetBBManager();
        myBbm->CreateLinkScheduled(peerBbm,
                                   BleLinkManager::Role::MASTER_ROLE,
                                   true, 0, m_ble.connIntervalUnits);

        // The new LM is the LAST one matching peerAddr (we just appended it).
        auto lms = myBbm->GetLinkManagersTo(peerAddr);
        Ptr<BleLinkManager> newLm = lms.empty() ? nullptr : lms.back();
        if (newLm) {
            newLm->SetConnSupervisionTimeout(
                Seconds(m_ble.supervisionTimeoutSec));
            newLm->SetTransmitWindowSize(
                MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000.0)));
        }

        // Set slave-side parameters too.
        Mac16Address selfAddr = Mac16Address::ConvertFrom(
            m_bleDevices->Get(m_selfId)->GetAddress());
        auto slaveLms = peerBbm->GetLinkManagersTo(selfAddr);
        Ptr<BleLinkManager> slaveLm = slaveLms.empty() ? nullptr : slaveLms.back();
        if (slaveLm) {
            slaveLm->SetConnSupervisionTimeout(
                Seconds(m_ble.supervisionTimeoutSec));
            slaveLm->SetTransmitWindowSize(
                MicroSeconds(static_cast<uint64_t>(m_ble.txWindowMs * 1000.0)));
        }

        return newLm;
    }

    // Update CI and TX-window offset on the link to peerId.
    // Mirrors real BLE: master sends LL_CONNECTION_UPDATE_IND via HCI, slave
    // receives it and applies the same parameters.
    // newOffsetUs    = UINT32_MAX → keep existing offset
    // newTxWindowUs  = UINT32_MAX → keep existing TX window size
    // Skips silently if the CI is already at the requested value.
    void UpdateLinkCI(uint32_t peerId, uint32_t newCiUnits,
                      uint32_t newOffsetUs   = UINT32_MAX,
                      uint32_t newTxWindowUs = UINT32_MAX)
    {
        using namespace ns3;
        auto it = m_peerAddrMap.find(peerId);
        if (it == m_peerAddrMap.end()) return;

        const Mac16Address& peerAddr = it->second;
        auto myBbm = DynamicCast<BleNetDevice>(
                         m_bleDevices->Get(m_selfId))->GetBBManager();
        auto lm = myBbm->GetLinkManager(peerAddr);
        if (!lm) return;

        if (lm->GetConnInterval() == MicroSeconds(newCiUnits * 1250)) return;

        if (newTxWindowUs != UINT32_MAX)
            lm->SetTransmitWindowSize(MicroSeconds(newTxWindowUs));
        if (newOffsetUs != UINT32_MAX)
            lm->SetTransmitWindowOffset(MicroSeconds(newOffsetUs));

        // UpdateConnInterval reschedules the CE immediately and triggers the
        // coordinated stagger in BleBBManager::CoordinateConnIntervalUpdate.
        lm->UpdateConnInterval(MicroSeconds(newCiUnits * 1250));

        // ── Slave side ──
        Mac16Address selfAddr = Mac16Address::ConvertFrom(
            m_bleDevices->Get(m_selfId)->GetAddress());
        auto peerBbm = DynamicCast<BleNetDevice>(
                           m_bleDevices->Get(peerId))->GetBBManager();
        auto lmPeer = peerBbm->GetLinkManager(selfAddr);
        if (!lmPeer) return;

        if (newTxWindowUs != UINT32_MAX)
            lmPeer->SetTransmitWindowSize(MicroSeconds(newTxWindowUs));
        if (newOffsetUs != UINT32_MAX)
            lmPeer->SetTransmitWindowOffset(MicroSeconds(newOffsetUs));
        lmPeer->UpdateConnInterval(MicroSeconds(newCiUnits * 1250));
    }

    // Defined out-of-line after BleNode is complete (needs GetHciHost).
    void UpdatePeerLinkCI(uint32_t peerId, const ns3::Mac16Address& selfAddr,
                          ns3::Ptr<ns3::BleLinkManager> lmPeer,
                          uint32_t newCiUnits, uint32_t newOffsetUs,
                          uint32_t newTxWindowUs = UINT32_MAX);

    // Raise CI on every link that is NOT in pathPeerIds.
    // startOffsetUs: first CE offset (µs) — must be past the last path CE window.
    // Subsequent non-path CEs are staggered by bgSlotStep from startOffsetUs.
    void UpdateNonPathLinksCI(const std::set<uint32_t>& pathPeerIds,
                               uint32_t bgCiUnits,
                               uint32_t startOffsetUs = 0)
    {
        const uint32_t bgCi_us   = bgCiUnits * 1250u;
        const uint32_t maxSlots  = m_ble.maxConn + 1;
        const uint32_t slotStep  = (bgCi_us / maxSlots / 1250u) * 1250u;

        uint32_t idx = 0;
        for (auto& [peerId, addr] : m_peerAddrMap)
        {
            if (pathPeerIds.count(peerId)) continue;
            uint32_t offset = startOffsetUs + idx * slotStep;
            UpdateLinkCI(peerId, bgCiUnits, offset);
            ++idx;
        }
    }

    // Reschedule non-path links (no CI change) to avoid collisions with
    // newly staggered path CEs.  startOffsetUs is the first CE time.
    void RescheduleNonPathLinks(const std::set<uint32_t>& pathPeerIds,
                                 uint32_t startOffsetUs)
    {
        using namespace ns3;
        const uint32_t bgCi_us  = m_ble.connIntervalUnits * 1250u;
        const uint32_t maxSlots = m_ble.maxConn + 1;
        const uint32_t slotStep = (bgCi_us / maxSlots / 1250u) * 1250u;

        uint32_t idx = 0;
        for (auto& [peerId, addr] : m_peerAddrMap)
        {
            if (pathPeerIds.count(peerId)) continue;
            auto myBbm = DynamicCast<BleNetDevice>(
                             m_bleDevices->Get(m_selfId))->GetBBManager();
            auto lm = myBbm->GetLinkManager(addr);
            if (!lm) { ++idx; continue; }

            uint32_t offset = startOffsetUs + idx * slotStep;
            Time firstCe = Simulator::Now() + MicroSeconds(offset + 1250u);
            lm->RescheduleAbsolute(firstCe);

            Mac16Address selfAddr = Mac16Address::ConvertFrom(
                m_bleDevices->Get(m_selfId)->GetAddress());
            auto peerBbm = DynamicCast<BleNetDevice>(
                               m_bleDevices->Get(peerId))->GetBBManager();
            auto lmPeer = peerBbm->GetLinkManager(selfAddr);
            if (lmPeer) lmPeer->RescheduleAbsolute(firstCe);
            ++idx;
        }
    }

    // Legacy single-argument wrapper kept for call sites that don't re-stagger.
    void UpdateConnInterval(uint32_t peerId, uint32_t newCiUnits)
    {
        UpdateLinkCI(peerId, newCiUnits);
    }
};
