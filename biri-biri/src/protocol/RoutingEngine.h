#pragma once
#include <cstdint>
#include <functional>
#include <vector>
#include "ns3/packet.h"

// Per-node transport seam for routing engines.
//
// The wiring layer (BleNode in the BLE-mesh project) supplies a NodeTransport
// instance that closes over the simulation's BLE devices/sockets. The engine
// itself never reaches into other nodes' state directly — every cross-node
// operation goes through one of these callbacks.
//
// All node IDs are absolute peer IDs. selfNodeId is fixed for the lifetime
// of an engine instance.
struct NodeTransport
{
    uint32_t selfNodeId = UINT32_MAX;

    // Send a unicast packet to a single connected peer.
    std::function<void(uint32_t toNode, ns3::Ptr<ns3::Packet>)>
        sendUnicast;

    // Broadcast a copy of pkt to every connected peer except excludeNode.
    // Pass UINT32_MAX as excludeNode to include all peers.
    std::function<void(uint32_t excludeNode, ns3::Ptr<ns3::Packet>)>
        broadcastToPeers;

    // True when peerId is a currently-connected BLE peer of this node.
    std::function<bool(uint32_t peerId)> isConnected;

    // Optional: query a peer node's engine for its current next hop toward
    // dst. Used by AODV BuildPath to walk the discovered route. Returns
    // UINT32_MAX when the peer has no route.
    std::function<uint32_t(uint32_t peerId, uint32_t dst)> peerNextHop;
};

// Abstract per-node routing engine. One instance per simulated node;
// no statics indexed by node ID, no globals reaching into other nodes' state.
class RoutingEngine
{
public:
    virtual ~RoutingEngine() = default;

    // Wire the transport (called once after construction).
    virtual void SetTransport(NodeTransport tx) = 0;

    // Start route discovery for dst. No-op for self-discovering protocols
    // such as flood.
    virtual void StartDiscovery(uint32_t dst) = 0;

    // Submit a data SDU for delivery to dst. The engine encapsulates and
    // dispatches according to its routing mode.
    virtual void SendData(uint32_t dst, uint32_t seq,
                          ns3::Ptr<ns3::Packet> payload,
                          uint32_t srcTxUs) = 0;

    // Process a packet received on the transport. The engine demuxes by
    // header (e.g., AppPktType for AODV/DSR, FloodHeader for flood).
    virtual void HandlePacket(ns3::Ptr<ns3::Packet> pkt) = 0;

    // Routing-table queries.
    virtual uint32_t GetNextHop(uint32_t dst) const = 0;
    virtual bool     HasRoute  (uint32_t dst) const = 0;

    // ── Hooks (set by the wiring layer; the engine fires them) ──

    // Fires at the source when route discovery completes.
    // path[0] is selfNodeId, path.back() is dst.
    std::function<void(uint32_t dst, const std::vector<uint32_t>& path)>
        onRouteFound;

    // Fires when an AODV CI-Reduce control packet asks this node to lower
    // the link CI on the link from prevHop. Flood/DSR engines never invoke.
    std::function<void(uint32_t prevHop, uint32_t newCiUnits)>
        onCiReduce;

    // Fires when a packet is delivered at this node (self == dst).
    // pktSize is the post-routing-header packet size; owdUs is the
    // end-to-end one-way delay; hops is the routed-hops field from
    // the protocol header (FloodHeader.hops / AodvDataHeader.hops).
    // Phase 4 added `hops` so the wiring layer can accumulate per-pkt
    // hop sums (legacy HandleAodvData wrote g_dstHopSum += hdr.GetHops()
    // at the dst-node hook; engine now exposes that here).
    std::function<void(uint32_t pktSize, uint64_t owdUs, uint8_t hops)>
        onDelivery;

    // Fires by FLOOD-style engines on every non-origin relay receive,
    // BEFORE forwarding (and including arrivals at the destination).
    // Phase 6d: ports the per-hop SimContext stat writes from
    // BleNode::HandleFloodReceive (hopDelaySumUs / hopDelayCount /
    // hopDelayMinUs / rxCount) to the engine layer so a FLOOD TC can
    // flip useLegacyDispatch=false without silently zeroing those
    // metrics. AODV/AOMDV/ZRP/Cluster/DSR engines leave this unset
    // (legacy behavior — those modes never wrote per-hop delay
    // accumulators in HandleFloodReceive's branch).
    //
    // - nodeId: the receiving node (== selfNodeId at the engine's
    //   instance).
    // - hopUs: nowUs - hdr.GetLastTxUs(), or 0 if LastTxUs is unset
    //   (engine guards: only fires when LastTxUs > 0 && nowUs >=
    //   LastTxUs, mirroring HandleFloodReceive:598-604).
    // - newHopCount: the post-receive hop count (hdr.GetHops() of the
    //   incoming packet — the source-stamped hop counter at this
    //   point in the path).
    std::function<void(uint32_t nodeId, uint64_t hopUs, uint8_t newHopCount)>
        onPerHop;

    // Fires at the source when a route is committed AND the highway upgrade
    // gate is satisfied (engine-side: m_cfg.biriBiri && m_cfg.postRouteCiUnits > 0).
    // The wiring layer installs hop-staggered CIS sub-events along the path.
    // path[0] is selfNodeId, path.back() is dst. Distinct from onRouteFound:
    // onRouteFound fires unconditionally on every route commit; onPathInstall
    // fires only when the highway is enabled AND the engine has taken the
    // delayed-flush path — so the wiring layer's `UpgradePathToCis` body runs
    // exactly once per upgraded route. Default-off: never fires when biriBiri
    // is false or postRouteCiUnits is zero.
    std::function<void(uint32_t dst, const std::vector<uint32_t>& path)>
        onPathInstall;

    // Fires when a route the engine previously fired onPathInstall on is
    // invalidated (RERR). The wiring layer tears down the per-hop CIS state
    // and restores ACL anchors. Default-off: never fires when biriBiri is
    // false or postRouteCiUnits is zero. Mirrors legacy `g_cisPath` map
    // teardown at my-ble-test.cc:1846-1847 / route-flap handling at :4133.
    std::function<void(uint32_t dst)>
        onPathTeardown;
};
