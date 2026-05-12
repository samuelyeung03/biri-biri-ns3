/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BleAttHeader — ATT (Attribute Protocol) PDU header.
 *
 * Models the ATT layer as defined in BLE Core Spec Vol 3 Part F §3.4.
 * Sits between L2CAP and the application payload in the BLE stack:
 *
 *   [BleMacHeader 8B] [BleL2capHeader 4B] [BleAttHeader 3B] [payload]
 *
 * Supported opcodes (the two used by bit-chat for data transfer):
 *   ATT_WRITE_CMD        (0x52) — WNR write, no ATT-level response
 *   ATT_HANDLE_VALUE_NTF (0x1B) — server notification, no response
 *   ATT_WRITE_REQ        (0x12) — write with response (flow-controlled)
 *   ATT_WRITE_RSP        (0x13) — response to ATT_WRITE_REQ
 *
 * Serialized size: 3 bytes (opcode 1B + handle 2B little-endian).
 */
#ifndef BLE_ATT_HEADER_H
#define BLE_ATT_HEADER_H

#include <ns3/header.h>
#include <cstdint>

namespace ns3 {

// ATT opcodes (BLE Core Spec Vol 3 Part F §3.4.5 / §3.4.7)
enum class AttOpcode : uint8_t {
    WRITE_REQ          = 0x12,  // ATT_WRITE_REQ  — write with response
    WRITE_RSP          = 0x13,  // ATT_WRITE_RSP  — response to write req
    HANDLE_VALUE_NTF   = 0x1B,  // ATT_HANDLE_VALUE_NTF — notification (no response)
    WRITE_CMD          = 0x52,  // ATT_WRITE_CMD  — WNR write (no response)
};

/**
 * \ingroup ble
 * \brief ATT PDU header (3 bytes: opcode + handle).
 *
 * Used by BleHciController::SendAclData to add the ATT layer when sending
 * GATT data over an ACL connection, and stripped by OnAclReceived on receipt.
 */
class BleAttHeader : public Header
{
public:
    static TypeId GetTypeId ();

    BleAttHeader ();
    BleAttHeader (AttOpcode opcode, uint16_t handle);
    ~BleAttHeader () override = default;

    AttOpcode GetOpcode () const;
    uint16_t  GetHandle () const;
    void SetOpcode (AttOpcode opcode);
    void SetHandle (uint16_t handle);

    // Header interface
    TypeId GetInstanceTypeId () const override;
    void Print (std::ostream& os) const override;
    uint32_t GetSerializedSize () const override;   // 3 bytes
    void Serialize (Buffer::Iterator start) const override;
    uint32_t Deserialize (Buffer::Iterator start) override;

private:
    uint8_t  m_opcode{static_cast<uint8_t>(AttOpcode::WRITE_CMD)};
    uint16_t m_handle{0x0001};  // default: first characteristic handle
};

} // namespace ns3

#endif // BLE_ATT_HEADER_H
