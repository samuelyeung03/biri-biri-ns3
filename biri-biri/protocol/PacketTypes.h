#pragma once
#include <cstdint>

// Mirrors bitchat BinaryProtocol.kt MessageType enum.
// Only KEEPALIVE is actively used in this module.
// Values 0x01–0x07 are reserved by AppPktType in my-ble-test.cc.
// 0xFE is safe: HandleFloodReceive drops packets smaller than FloodHeader
// (26 bytes), so a 1-byte keepalive is silently discarded.
namespace PacketType
{
    constexpr uint8_t KEEPALIVE = 0xFE;
} // namespace PacketType
