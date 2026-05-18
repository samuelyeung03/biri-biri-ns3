#pragma once
#include <cstdint>

// Mirrors bitchat BinaryProtocol.kt MessageType enum.
// 0xFE is safe for keepalive: HandleFloodReceive drops packets smaller than
// FloodHeader (26 bytes), so a 1-byte keepalive is silently discarded.
namespace PacketType
{
    constexpr uint8_t ANNOUNCE         = 0x01;
    constexpr uint8_t MESSAGE          = 0x02;
    constexpr uint8_t LEAVE            = 0x03;
    constexpr uint8_t PING             = 0x04;
    constexpr uint8_t PONG             = 0x05;
    constexpr uint8_t NOISE_HANDSHAKE  = 0x10;
    constexpr uint8_t NOISE_ENCRYPTED  = 0x11;
    constexpr uint8_t VOICE            = 0x12;
    constexpr uint8_t VOICE_ACK        = 0x13;
    constexpr uint8_t VOICE_INVITE     = 0x14;
    constexpr uint8_t VIDEO            = 0x15;
    constexpr uint8_t VIDEO_ACK        = 0x16;
    constexpr uint8_t VIDEO_INVITE     = 0x17;
    constexpr uint8_t RTC_SYNC         = 0x18;
    constexpr uint8_t FRAGMENT         = 0x20;
    constexpr uint8_t REQUEST_SYNC     = 0x21;
    constexpr uint8_t FILE_TRANSFER    = 0x22;
    constexpr uint8_t KEEPALIVE        = 0xFE; // ns-3 only, not in bitchat
} // namespace PacketType
