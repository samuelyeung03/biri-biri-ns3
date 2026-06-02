#pragma once
#include "RoutingEngine.h"

// DsrNodeEngine — placeholder stub matching the legacy empty handlers.
// All routing operations are no-ops. HasRoute returns false so that any
// would-be DSR traffic is suppressed at the source rather than silently
// dropped on the wire.
class DsrNodeEngine : public RoutingEngine
{
public:
    void SetTransport(NodeTransport tx) override { m_tx = std::move(tx); }

    void StartDiscovery(uint32_t /*dst*/) override {}
    void SendData(uint32_t /*dst*/, uint32_t /*seq*/,
                  ns3::Ptr<ns3::Packet> /*payload*/,
                  uint32_t /*srcTxUs*/) override {}
    void HandlePacket(ns3::Ptr<ns3::Packet> /*pkt*/) override {}

    uint32_t GetNextHop(uint32_t /*dst*/) const override { return UINT32_MAX; }
    bool     HasRoute  (uint32_t /*dst*/) const override { return false; }

private:
    NodeTransport m_tx;
};
