#pragma once
#include <cstdint>

// Documents the keepalive drop contract for HandleFloodReceive.
//
// In FLOOD mode, HandleReceive() passes every packet to HandleFloodReceive(),
// which tries to strip a FloodHeader (26 bytes). Any packet smaller than
// 26 bytes is silently discarded before touching any stats. The KEEPALIVE
// packet (1 byte) is guaranteed to be dropped without affecting PDR or
// latency counters.
//
// Mirrors bitchat MessageHandler.kt dispatch logic — each MessageType maps
// to a dedicated handler. See docs/bitchat-packet-flow.md for the full table.
class MessageHandler
{
public:
    // Returns true if a packet of the given size will be silently dropped
    // by HandleFloodReceive() before touching any stats.
    static constexpr bool WillDropSilently(uint32_t packetSizeBytes)
    {
        return packetSizeBytes < kFloodHeaderBytes;
    }

private:
    // FloodHeader::GetSerializedSize() == 26 bytes (my-ble-test.cc).
    static constexpr uint32_t kFloodHeaderBytes = 26;
};
