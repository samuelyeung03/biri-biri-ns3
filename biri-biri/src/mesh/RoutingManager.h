#pragma once
#include <cstdint>
#include <functional>
#include <vector>
#include "ns3/packet.h"
#include "ns3/simulator.h"

// Mirrors bitchat PacketRelayManager.kt — encapsulates routing decisions.
// Routing callbacks are injected at construction so node code never calls
// my-ble-test.cc free functions directly.
struct RoutingCallbacks
{
    // Start route discovery (AODV RREQ / DSR RREQ).
    std::function<void(uint32_t src, uint32_t dst)> sendRreq;

    // Send a data packet via the active routing protocol.
    std::function<void(uint32_t src, uint32_t dst, uint32_t seq,
                       ns3::Ptr<ns3::Packet>, uint32_t srcTxUs)> sendData;

    // Fires at the source node when the first RREP completes discovery.
    // path is the full ordered hop list [src, relay..., dst].
    std::function<void(uint32_t src, uint32_t dst,
                       const std::vector<uint32_t>& path)> onRouteFound;

    // Query next hop for src→dst (used by backpressure source).
    std::function<uint32_t(uint32_t src, uint32_t dst)> getNextHop;

    // Check if a route exists for src→dst.
    std::function<bool(uint32_t src, uint32_t dst)> hasRoute;
};

class RoutingManager
{
public:
    void SetCallbacks(RoutingCallbacks cb) { m_cb = std::move(cb); }
    const RoutingCallbacks& GetCallbacks() const { return m_cb; }

    // Start route discovery for src→dst.
    // For FLOOD: no-op (flooding is self-discovering).
    void StartDiscovery(uint32_t srcNode, uint32_t dstNode)
    {
        if (m_cb.sendRreq) m_cb.sendRreq(srcNode, dstNode);
    }

    // Schedule route discovery at a future simulation time.
    void ScheduleDiscovery(double atSeconds, uint32_t srcNode, uint32_t dstNode)
    {
        ns3::Simulator::Schedule(ns3::Seconds(atSeconds),
            [this, srcNode, dstNode]() { StartDiscovery(srcNode, dstNode); });
    }

    // Schedule multiple route discovery attempts at specified times.
    void ScheduleDiscoveryWithRetries(uint32_t srcNode, uint32_t dstNode,
                                      std::initializer_list<double> times)
    {
        for (double t : times)
            ScheduleDiscovery(t, srcNode, dstNode);
    }

    // Send a data packet via the active routing protocol.
    void SendData(uint32_t srcNode, uint32_t dstNode,
                  uint32_t seq, ns3::Ptr<ns3::Packet> payload,
                  uint32_t srcTxUs)
    {
        if (m_cb.sendData) m_cb.sendData(srcNode, dstNode, seq, payload, srcTxUs);
    }

    // Called when AODV RREP completes discovery at the source node.
    void NotifyRouteFound(uint32_t src, uint32_t dst,
                          const std::vector<uint32_t>& path)
    {
        if (m_cb.onRouteFound) m_cb.onRouteFound(src, dst, path);
    }

private:
    RoutingCallbacks m_cb;
};
