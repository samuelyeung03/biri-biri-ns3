/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleL2capHeader — L2CAP Basic Frame (B-Frame) header.
 *
 * Models the L2CAP layer as defined in BLE Core Spec Vol 3 Part A §3.1.
 * Sits between the BleMacHeader and the ATT header in the BLE stack:
 *
 *   [BleMacHeader 8B] [BleL2capHeader 4B] [BleAttHeader 3B] [payload]
 *
 * L2CAP B-Frame structure (4 bytes):
 *   Length    (2B, little-endian): size of the L2CAP payload (ATT PDU)
 *   ChannelId (2B, little-endian): fixed channel identifier
 *     0x0004 = ATT (Attribute Protocol)
 *     0x0006 = Security Manager Protocol (peripheral)
 *     0x0007 = Security Manager Protocol (central)
 *
 * Serialized size: 4 bytes.
 */
#ifndef BLE_L2CAP_HEADER_H
#define BLE_L2CAP_HEADER_H

#include <ns3/header.h>
#include <cstdint>

namespace ns3 {

// L2CAP fixed channel IDs for BLE (Core Spec Vol 3 Part A §2.1)
constexpr uint16_t L2CAP_CID_ATT  = 0x0004;  // Attribute Protocol
constexpr uint16_t L2CAP_CID_SMPB = 0x0006;  // Security Manager (peripheral)
constexpr uint16_t L2CAP_CID_SMPC = 0x0007;  // Security Manager (central)

/**
 * \ingroup ble
 * \brief L2CAP Basic Frame header (4 bytes: length + channelId).
 *
 * Used by BleHciController::SendAclData to add the L2CAP layer when sending
 * GATT data over an ACL connection, and stripped by OnAclReceived on receipt.
 *
 * The Length field carries the size of the L2CAP payload (i.e. the ATT PDU
 * including the ATT header), matching the real BLE wire format.
 */
class BleL2capHeader : public Header
{
public:
    static TypeId GetTypeId ();

    BleL2capHeader ();
    BleL2capHeader (uint16_t length, uint16_t channelId = L2CAP_CID_ATT);
    ~BleL2capHeader () override = default;

    uint16_t GetLength ()    const;
    uint16_t GetChannelId () const;
    void SetLength    (uint16_t length);
    void SetChannelId (uint16_t channelId);

    // Header interface
    TypeId GetInstanceTypeId () const override;
    void Print (std::ostream& os) const override;
    uint32_t GetSerializedSize () const override;   // 4 bytes
    void Serialize (Buffer::Iterator start) const override;
    uint32_t Deserialize (Buffer::Iterator start) override;

private:
    uint16_t m_length{0};                  // L2CAP payload length
    uint16_t m_channelId{L2CAP_CID_ATT};   // default: ATT channel
};

} // namespace ns3

#endif // BLE_L2CAP_HEADER_H
