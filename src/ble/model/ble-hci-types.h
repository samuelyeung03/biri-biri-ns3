/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BLE HCI Types — opcodes, error codes, event codes, parameter structs.
 * Covers BT Core Spec 5.4 Vol 4 Part E (all BLE-relevant commands).
 * Pure header, no ns-3 dependencies.
 */
#ifndef BLE_HCI_TYPES_H
#define BLE_HCI_TYPES_H

#include <cstdint>
#include <array>

namespace ns3 {

// ── Error codes (Vol 1 Part F §1.3) ──────────────────────────────────────
enum HciError : uint8_t {
  HCI_SUCCESS                       = 0x00,
  HCI_ERROR_UNKNOWN_HCI_COMMAND     = 0x01,
  HCI_ERROR_UNKNOWN_CONN_ID         = 0x02,
  HCI_ERROR_HARDWARE_FAILURE        = 0x03,
  HCI_ERROR_PAGE_TIMEOUT            = 0x04,
  HCI_ERROR_AUTH_FAILURE            = 0x05,
  HCI_ERROR_PIN_OR_KEY_MISSING      = 0x06,
  HCI_ERROR_MEM_CAPACITY_EXCEEDED   = 0x07,
  HCI_ERROR_CONN_TIMEOUT            = 0x08,
  HCI_ERROR_CONN_LIMIT_EXCEEDED     = 0x09,
  HCI_ERROR_COMMAND_DISALLOWED      = 0x0C,
  HCI_ERROR_CONN_REJECTED_RESOURCES = 0x0D,
  HCI_ERROR_CONN_REJECTED_SECURITY  = 0x0E,
  HCI_ERROR_CONN_REJECTED_ADDR      = 0x0F,
  HCI_ERROR_CONN_ACCEPT_TIMEOUT     = 0x10,
  HCI_ERROR_UNSUPPORTED_FEATURE     = 0x11,
  HCI_ERROR_INVALID_PARAMS          = 0x12,
  HCI_ERROR_REMOTE_USER_TERM        = 0x13,
  HCI_ERROR_REMOTE_LOW_RESOURCES    = 0x14,
  HCI_ERROR_REMOTE_POWER_OFF        = 0x15,
  HCI_ERROR_CONN_TERM_LOCAL_HOST    = 0x16,
  HCI_ERROR_REPEATED_ATTEMPTS       = 0x17,
  HCI_ERROR_PAIRING_NOT_ALLOWED     = 0x18,
  HCI_ERROR_UNSUPPORTED_LMP_PARAM   = 0x19,
  HCI_ERROR_UNSPECIFIED             = 0x1F,
  HCI_ERROR_ROLE_CHANGE_NOT_ALLOWED = 0x21,
  HCI_ERROR_LMP_RESPONSE_TIMEOUT    = 0x22,
  HCI_ERROR_LMP_TRANSACTION_COLLISION = 0x23,
  HCI_ERROR_INSTANT_PASSED          = 0x28,
  HCI_ERROR_PAIRING_WITH_UNIT_KEY   = 0x29,
  HCI_ERROR_DIFF_TRANSACTION_COLLISION = 0x2A,
  HCI_ERROR_CHANNEL_CLASS_NOT_SUPPORTED = 0x2E,
  HCI_ERROR_INSUFFICIENT_SECURITY   = 0x2F,
  HCI_ERROR_PARAM_OUT_OF_RANGE      = 0x30,
  HCI_ERROR_ROLE_SWITCH_PENDING     = 0x32,
  HCI_ERROR_RESERVED_SLOT_VIOLATION = 0x34,
  HCI_ERROR_ROLE_SWITCH_FAILED      = 0x35,
  HCI_ERROR_EXTENDED_INQUIRY_RESP_TOO_LARGE = 0x36,
  HCI_ERROR_SECURE_SIMPLE_PAIRING_NOT_SUPPORTED = 0x37,
  HCI_ERROR_HOST_BUSY_PAIRING       = 0x38,
  HCI_ERROR_CONN_REJECTED_NO_SUITABLE_CHANNEL = 0x39,
  HCI_ERROR_CONTROLLER_BUSY         = 0x3A,
  HCI_ERROR_UNACCEPTABLE_CONN_PARAMS = 0x3B,
  HCI_ERROR_ADV_TIMEOUT             = 0x3C,
  HCI_ERROR_CONN_TERM_MIC_FAILURE   = 0x3D,
  HCI_ERROR_CONN_FAILED_TO_ESTABLISH = 0x3E,
  HCI_ERROR_COARSE_CLOCK_ADJ_REJECTED = 0x40,
  HCI_ERROR_TYPE0_SUBMAP_NOT_DEFINED = 0x41,
  HCI_ERROR_UNKNOWN_ADV_ID          = 0x42,
  HCI_ERROR_LIMIT_REACHED           = 0x43,
  HCI_ERROR_OP_CANCELLED_BY_HOST    = 0x44,
  HCI_ERROR_PACKET_TOO_LONG         = 0x45,
  HCI_ERROR_TOO_LATE                = 0x46,
  HCI_ERROR_TOO_EARLY               = 0x47,
};

// ── Opcode packing: opcode = (OGF << 10) | OCF ───────────────────────────
constexpr uint16_t HCI_OPCODE(uint8_t ogf, uint16_t ocf) noexcept {
  return static_cast<uint16_t>((static_cast<uint16_t>(ogf) << 10) | (ocf & 0x03FFu));
}
constexpr uint16_t HCI_HANDLE_INVALID = 0xFFFFu;

// ── Link Control commands (OGF = 0x01) ───────────────────────────────────
constexpr uint16_t HCI_OP_DISCONNECT                          = HCI_OPCODE(0x01, 0x0006);
constexpr uint16_t HCI_OP_READ_REMOTE_VERSION_INFO            = HCI_OPCODE(0x01, 0x001D);

// ── Controller & Baseband commands (OGF = 0x03) ───────────────────────────
constexpr uint16_t HCI_OP_SET_EVENT_MASK                      = HCI_OPCODE(0x03, 0x0001);
constexpr uint16_t HCI_OP_RESET                               = HCI_OPCODE(0x03, 0x0003);
constexpr uint16_t HCI_OP_READ_TX_POWER_LEVEL                 = HCI_OPCODE(0x03, 0x002D);
constexpr uint16_t HCI_OP_SET_CTRL_TO_HOST_FLOW_CTRL          = HCI_OPCODE(0x03, 0x0031);
constexpr uint16_t HCI_OP_HOST_BUFFER_SIZE                    = HCI_OPCODE(0x03, 0x0033);
constexpr uint16_t HCI_OP_HOST_NUM_COMPLETED_PKTS             = HCI_OPCODE(0x03, 0x0035);
constexpr uint16_t HCI_OP_SET_EVENT_MASK_PAGE2                = HCI_OPCODE(0x03, 0x0063);

// ── Informational commands (OGF = 0x04) ──────────────────────────────────
constexpr uint16_t HCI_OP_READ_LOCAL_VERSION_INFO             = HCI_OPCODE(0x04, 0x0001);
constexpr uint16_t HCI_OP_READ_LOCAL_SUPPORTED_COMMANDS       = HCI_OPCODE(0x04, 0x0002);
constexpr uint16_t HCI_OP_READ_LOCAL_SUPPORTED_FEATURES       = HCI_OPCODE(0x04, 0x0003);
constexpr uint16_t HCI_OP_READ_BD_ADDR                        = HCI_OPCODE(0x04, 0x0009);

// ── Status commands (OGF = 0x05) ─────────────────────────────────────────
constexpr uint16_t HCI_OP_READ_RSSI                           = HCI_OPCODE(0x05, 0x0005);

// ── LE Controller commands (OGF = 0x08) ──────────────────────────────────
constexpr uint16_t HCI_OP_LE_SET_EVENT_MASK                   = HCI_OPCODE(0x08, 0x0001);
constexpr uint16_t HCI_OP_LE_READ_BUFFER_SIZE_V1              = HCI_OPCODE(0x08, 0x0002);
constexpr uint16_t HCI_OP_LE_READ_LOCAL_SUPPORTED_FEATURES    = HCI_OPCODE(0x08, 0x0003);
constexpr uint16_t HCI_OP_LE_SET_RANDOM_ADDRESS               = HCI_OPCODE(0x08, 0x0005);
constexpr uint16_t HCI_OP_LE_SET_ADV_PARAMS                   = HCI_OPCODE(0x08, 0x0006);
constexpr uint16_t HCI_OP_LE_READ_ADV_TX_POWER                = HCI_OPCODE(0x08, 0x0007);
constexpr uint16_t HCI_OP_LE_SET_ADV_DATA                     = HCI_OPCODE(0x08, 0x0008);
constexpr uint16_t HCI_OP_LE_SET_SCAN_RESPONSE_DATA           = HCI_OPCODE(0x08, 0x0009);
constexpr uint16_t HCI_OP_LE_SET_ADV_ENABLE                   = HCI_OPCODE(0x08, 0x000A);
constexpr uint16_t HCI_OP_LE_SET_SCAN_PARAMS                  = HCI_OPCODE(0x08, 0x000B);
constexpr uint16_t HCI_OP_LE_SET_SCAN_ENABLE                  = HCI_OPCODE(0x08, 0x000C);
constexpr uint16_t HCI_OP_LE_CREATE_CONN                      = HCI_OPCODE(0x08, 0x000D);
constexpr uint16_t HCI_OP_LE_CREATE_CONN_CANCEL               = HCI_OPCODE(0x08, 0x000E);
constexpr uint16_t HCI_OP_LE_READ_FILTER_ACCEPT_LIST_SIZE     = HCI_OPCODE(0x08, 0x000F);
constexpr uint16_t HCI_OP_LE_CLEAR_FILTER_ACCEPT_LIST         = HCI_OPCODE(0x08, 0x0010);
constexpr uint16_t HCI_OP_LE_ADD_DEVICE_TO_FAL                = HCI_OPCODE(0x08, 0x0011);
constexpr uint16_t HCI_OP_LE_REMOVE_DEVICE_FROM_FAL           = HCI_OPCODE(0x08, 0x0012);
constexpr uint16_t HCI_OP_LE_CONN_UPDATE                      = HCI_OPCODE(0x08, 0x0013);
constexpr uint16_t HCI_OP_LE_SET_HOST_CHANNEL_CLASS           = HCI_OPCODE(0x08, 0x0014);
constexpr uint16_t HCI_OP_LE_READ_CHANNEL_MAP                 = HCI_OPCODE(0x08, 0x0015);
constexpr uint16_t HCI_OP_LE_READ_REMOTE_FEATURES             = HCI_OPCODE(0x08, 0x0016);
constexpr uint16_t HCI_OP_LE_ENCRYPT                          = HCI_OPCODE(0x08, 0x0017);
constexpr uint16_t HCI_OP_LE_RAND                             = HCI_OPCODE(0x08, 0x0018);
constexpr uint16_t HCI_OP_LE_ENABLE_ENCRYPTION                = HCI_OPCODE(0x08, 0x0019);
constexpr uint16_t HCI_OP_LE_LTK_REQUEST_REPLY                = HCI_OPCODE(0x08, 0x001A);
constexpr uint16_t HCI_OP_LE_LTK_REQUEST_NEG_REPLY            = HCI_OPCODE(0x08, 0x001B);
constexpr uint16_t HCI_OP_LE_READ_SUPPORTED_STATES            = HCI_OPCODE(0x08, 0x001C);
constexpr uint16_t HCI_OP_LE_RECEIVER_TEST_V1                 = HCI_OPCODE(0x08, 0x001D);
constexpr uint16_t HCI_OP_LE_TRANSMITTER_TEST_V1              = HCI_OPCODE(0x08, 0x001E);
constexpr uint16_t HCI_OP_LE_TEST_END                         = HCI_OPCODE(0x08, 0x001F);
constexpr uint16_t HCI_OP_LE_REMOTE_CONN_PARAM_REQ_REPLY      = HCI_OPCODE(0x08, 0x0020);
constexpr uint16_t HCI_OP_LE_REMOTE_CONN_PARAM_REQ_NEG_REPLY  = HCI_OPCODE(0x08, 0x0021);
constexpr uint16_t HCI_OP_LE_SET_DATA_LENGTH                  = HCI_OPCODE(0x08, 0x0022);
constexpr uint16_t HCI_OP_LE_READ_SUGGESTED_DEFAULT_DL        = HCI_OPCODE(0x08, 0x0023);
constexpr uint16_t HCI_OP_LE_WRITE_SUGGESTED_DEFAULT_DL       = HCI_OPCODE(0x08, 0x0024);
constexpr uint16_t HCI_OP_LE_READ_LOCAL_P256_PUBLIC_KEY       = HCI_OPCODE(0x08, 0x0025);
constexpr uint16_t HCI_OP_LE_GENERATE_DHKEY_V1                = HCI_OPCODE(0x08, 0x0026);
constexpr uint16_t HCI_OP_LE_ADD_DEVICE_TO_RL                 = HCI_OPCODE(0x08, 0x0027);
constexpr uint16_t HCI_OP_LE_REMOVE_DEVICE_FROM_RL            = HCI_OPCODE(0x08, 0x0028);
constexpr uint16_t HCI_OP_LE_CLEAR_RESOLVING_LIST             = HCI_OPCODE(0x08, 0x0029);
constexpr uint16_t HCI_OP_LE_READ_RESOLVING_LIST_SIZE         = HCI_OPCODE(0x08, 0x002A);
constexpr uint16_t HCI_OP_LE_READ_PEER_RESOLVABLE_ADDR        = HCI_OPCODE(0x08, 0x002B);
constexpr uint16_t HCI_OP_LE_READ_LOCAL_RESOLVABLE_ADDR       = HCI_OPCODE(0x08, 0x002C);
constexpr uint16_t HCI_OP_LE_SET_ADDR_RESOLUTION_ENABLE       = HCI_OPCODE(0x08, 0x002D);
constexpr uint16_t HCI_OP_LE_SET_RESOLVABLE_PRIVATE_ADDR_TO   = HCI_OPCODE(0x08, 0x002E);
constexpr uint16_t HCI_OP_LE_READ_MAX_DATA_LENGTH             = HCI_OPCODE(0x08, 0x002F);
constexpr uint16_t HCI_OP_LE_READ_PHY                         = HCI_OPCODE(0x08, 0x0030);
constexpr uint16_t HCI_OP_LE_SET_DEFAULT_PHY                  = HCI_OPCODE(0x08, 0x0031);
constexpr uint16_t HCI_OP_LE_SET_PHY                          = HCI_OPCODE(0x08, 0x0032);
constexpr uint16_t HCI_OP_LE_RECEIVER_TEST_V2                 = HCI_OPCODE(0x08, 0x0033);
constexpr uint16_t HCI_OP_LE_TRANSMITTER_TEST_V2              = HCI_OPCODE(0x08, 0x0034);
constexpr uint16_t HCI_OP_LE_SET_ADV_SET_RANDOM_ADDR          = HCI_OPCODE(0x08, 0x0035);
constexpr uint16_t HCI_OP_LE_SET_EXT_ADV_PARAMS_V1            = HCI_OPCODE(0x08, 0x0036);
constexpr uint16_t HCI_OP_LE_SET_EXT_ADV_DATA                 = HCI_OPCODE(0x08, 0x0037);
constexpr uint16_t HCI_OP_LE_SET_EXT_SCAN_RESPONSE_DATA       = HCI_OPCODE(0x08, 0x0038);
constexpr uint16_t HCI_OP_LE_SET_EXT_ADV_ENABLE               = HCI_OPCODE(0x08, 0x0039);
constexpr uint16_t HCI_OP_LE_READ_MAX_ADV_DATA_LENGTH         = HCI_OPCODE(0x08, 0x003A);
constexpr uint16_t HCI_OP_LE_READ_NUM_SUPPORTED_ADV_SETS      = HCI_OPCODE(0x08, 0x003B);
constexpr uint16_t HCI_OP_LE_REMOVE_ADV_SET                   = HCI_OPCODE(0x08, 0x003C);
constexpr uint16_t HCI_OP_LE_CLEAR_ADV_SETS                   = HCI_OPCODE(0x08, 0x003D);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_PARAMS_V1       = HCI_OPCODE(0x08, 0x003E);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_DATA            = HCI_OPCODE(0x08, 0x003F);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_ENABLE          = HCI_OPCODE(0x08, 0x0040);
constexpr uint16_t HCI_OP_LE_SET_EXT_SCAN_PARAMS              = HCI_OPCODE(0x08, 0x0041);
constexpr uint16_t HCI_OP_LE_SET_EXT_SCAN_ENABLE              = HCI_OPCODE(0x08, 0x0042);
constexpr uint16_t HCI_OP_LE_EXT_CREATE_CONN_V1               = HCI_OPCODE(0x08, 0x0043);
constexpr uint16_t HCI_OP_LE_PERIODIC_ADV_CREATE_SYNC         = HCI_OPCODE(0x08, 0x0044);
constexpr uint16_t HCI_OP_LE_PERIODIC_ADV_CREATE_SYNC_CANCEL  = HCI_OPCODE(0x08, 0x0045);
constexpr uint16_t HCI_OP_LE_PERIODIC_ADV_TERMINATE_SYNC      = HCI_OPCODE(0x08, 0x0046);
constexpr uint16_t HCI_OP_LE_ADD_DEVICE_TO_PAL                = HCI_OPCODE(0x08, 0x0047);
constexpr uint16_t HCI_OP_LE_REMOVE_DEVICE_FROM_PAL           = HCI_OPCODE(0x08, 0x0048);
constexpr uint16_t HCI_OP_LE_CLEAR_PERIODIC_ADV_LIST          = HCI_OPCODE(0x08, 0x0049);
constexpr uint16_t HCI_OP_LE_READ_PERIODIC_ADV_LIST_SIZE      = HCI_OPCODE(0x08, 0x004A);
constexpr uint16_t HCI_OP_LE_READ_TX_POWER                    = HCI_OPCODE(0x08, 0x004B);
constexpr uint16_t HCI_OP_LE_READ_RF_PATH_COMPENSATION        = HCI_OPCODE(0x08, 0x004C);
constexpr uint16_t HCI_OP_LE_WRITE_RF_PATH_COMPENSATION       = HCI_OPCODE(0x08, 0x004D);
constexpr uint16_t HCI_OP_LE_SET_PRIVACY_MODE                 = HCI_OPCODE(0x08, 0x004E);
constexpr uint16_t HCI_OP_LE_RECEIVER_TEST_V3                 = HCI_OPCODE(0x08, 0x004F);
constexpr uint16_t HCI_OP_LE_TRANSMITTER_TEST_V3              = HCI_OPCODE(0x08, 0x0050);
constexpr uint16_t HCI_OP_LE_SET_CONNLESS_CTE_TX_PARAMS       = HCI_OPCODE(0x08, 0x0051);
constexpr uint16_t HCI_OP_LE_SET_CONNLESS_CTE_TX_ENABLE       = HCI_OPCODE(0x08, 0x0052);
constexpr uint16_t HCI_OP_LE_SET_CONNLESS_IQ_SAMPLING_ENABLE  = HCI_OPCODE(0x08, 0x0053);
constexpr uint16_t HCI_OP_LE_SET_CONN_CTE_RX_PARAMS           = HCI_OPCODE(0x08, 0x0054);
constexpr uint16_t HCI_OP_LE_SET_CONN_CTE_TX_PARAMS           = HCI_OPCODE(0x08, 0x0055);
constexpr uint16_t HCI_OP_LE_CONN_CTE_REQ_ENABLE              = HCI_OPCODE(0x08, 0x0056);
constexpr uint16_t HCI_OP_LE_CONN_CTE_RSP_ENABLE              = HCI_OPCODE(0x08, 0x0057);
constexpr uint16_t HCI_OP_LE_READ_ANTENNA_INFO                = HCI_OPCODE(0x08, 0x0058);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_RECV_ENABLE     = HCI_OPCODE(0x08, 0x0059);
constexpr uint16_t HCI_OP_LE_PERIODIC_ADV_SYNC_TRANSFER       = HCI_OPCODE(0x08, 0x005A);
constexpr uint16_t HCI_OP_LE_PERIODIC_ADV_SET_INFO_TRANSFER   = HCI_OPCODE(0x08, 0x005B);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_SYNC_XFER_PARAMS = HCI_OPCODE(0x08, 0x005C);
constexpr uint16_t HCI_OP_LE_SET_DEFAULT_PERIODIC_ADV_SYNC_XFER_PARAMS = HCI_OPCODE(0x08, 0x005D);
constexpr uint16_t HCI_OP_LE_GENERATE_DHKEY_V2                = HCI_OPCODE(0x08, 0x005E);
constexpr uint16_t HCI_OP_LE_MODIFY_SLEEP_CLOCK_ACCURACY      = HCI_OPCODE(0x08, 0x005F);
constexpr uint16_t HCI_OP_LE_READ_BUFFER_SIZE_V2              = HCI_OPCODE(0x08, 0x0060);
constexpr uint16_t HCI_OP_LE_READ_ISO_TX_SYNC                 = HCI_OPCODE(0x08, 0x0061);
constexpr uint16_t HCI_OP_LE_SET_CIG_PARAMS                   = HCI_OPCODE(0x08, 0x0062);
constexpr uint16_t HCI_OP_LE_SET_CIG_PARAMS_TEST              = HCI_OPCODE(0x08, 0x0063);
constexpr uint16_t HCI_OP_LE_CREATE_CIS                       = HCI_OPCODE(0x08, 0x0064);
constexpr uint16_t HCI_OP_LE_REMOVE_CIG                       = HCI_OPCODE(0x08, 0x0065);
constexpr uint16_t HCI_OP_LE_ACCEPT_CIS_REQUEST               = HCI_OPCODE(0x08, 0x0066);
constexpr uint16_t HCI_OP_LE_REJECT_CIS_REQUEST               = HCI_OPCODE(0x08, 0x0067);
constexpr uint16_t HCI_OP_LE_CREATE_BIG                       = HCI_OPCODE(0x08, 0x0068);
constexpr uint16_t HCI_OP_LE_CREATE_BIG_TEST                  = HCI_OPCODE(0x08, 0x0069);
constexpr uint16_t HCI_OP_LE_TERMINATE_BIG                    = HCI_OPCODE(0x08, 0x006A);
constexpr uint16_t HCI_OP_LE_BIG_CREATE_SYNC                  = HCI_OPCODE(0x08, 0x006B);
constexpr uint16_t HCI_OP_LE_BIG_TERMINATE_SYNC               = HCI_OPCODE(0x08, 0x006C);
constexpr uint16_t HCI_OP_LE_REQUEST_PEER_SCA                 = HCI_OPCODE(0x08, 0x006D);
constexpr uint16_t HCI_OP_LE_SETUP_ISO_DATA_PATH              = HCI_OPCODE(0x08, 0x006E);
constexpr uint16_t HCI_OP_LE_REMOVE_ISO_DATA_PATH             = HCI_OPCODE(0x08, 0x006F);
constexpr uint16_t HCI_OP_LE_ISO_TX_TEST                      = HCI_OPCODE(0x08, 0x0070);
constexpr uint16_t HCI_OP_LE_ISO_RX_TEST                      = HCI_OPCODE(0x08, 0x0071);
constexpr uint16_t HCI_OP_LE_ISO_READ_TEST_COUNTERS           = HCI_OPCODE(0x08, 0x0072);
constexpr uint16_t HCI_OP_LE_ISO_TEST_END                     = HCI_OPCODE(0x08, 0x0073);
constexpr uint16_t HCI_OP_LE_SET_HOST_FEATURE                 = HCI_OPCODE(0x08, 0x0074);
constexpr uint16_t HCI_OP_LE_READ_ISO_LINK_QUALITY            = HCI_OPCODE(0x08, 0x0075);
constexpr uint16_t HCI_OP_LE_ENHANCED_READ_TX_POWER_LEVEL     = HCI_OPCODE(0x08, 0x0076);
constexpr uint16_t HCI_OP_LE_READ_REMOTE_TX_POWER_LEVEL       = HCI_OPCODE(0x08, 0x0077);
constexpr uint16_t HCI_OP_LE_SET_PATH_LOSS_REPORTING_PARAMS   = HCI_OPCODE(0x08, 0x0078);
constexpr uint16_t HCI_OP_LE_SET_PATH_LOSS_REPORTING_ENABLE   = HCI_OPCODE(0x08, 0x0079);
constexpr uint16_t HCI_OP_LE_SET_TX_POWER_REPORTING_ENABLE    = HCI_OPCODE(0x08, 0x007A);
constexpr uint16_t HCI_OP_LE_TRANSMITTER_TEST_V4              = HCI_OPCODE(0x08, 0x007B);
constexpr uint16_t HCI_OP_LE_SET_DATA_RELATED_ADDR_CHANGES    = HCI_OPCODE(0x08, 0x007C);
constexpr uint16_t HCI_OP_LE_SET_DEFAULT_SUBRATE              = HCI_OPCODE(0x08, 0x007D);
constexpr uint16_t HCI_OP_LE_SUBRATE_REQUEST                  = HCI_OPCODE(0x08, 0x007E);
constexpr uint16_t HCI_OP_LE_SET_EXT_ADV_PARAMS_V2            = HCI_OPCODE(0x08, 0x007F);
constexpr uint16_t HCI_OP_LE_SET_DECISION_DATA                = HCI_OPCODE(0x08, 0x0080);
constexpr uint16_t HCI_OP_LE_SET_DECISION_INSTRUCTIONS        = HCI_OPCODE(0x08, 0x0081);
constexpr uint16_t HCI_OP_LE_EXT_CREATE_CONN_V2               = HCI_OPCODE(0x08, 0x0082);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_PARAMS_V2       = HCI_OPCODE(0x08, 0x0083);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_SUBEVENT_DATA   = HCI_OPCODE(0x08, 0x0084);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_ADV_RESPONSE_DATA   = HCI_OPCODE(0x08, 0x0085);
constexpr uint16_t HCI_OP_LE_SET_PERIODIC_SYNC_SUBEVENT       = HCI_OPCODE(0x08, 0x0086);
constexpr uint16_t HCI_OP_LE_CS_READ_LOCAL_SUPPORTED_CAP      = HCI_OPCODE(0x08, 0x0089);
constexpr uint16_t HCI_OP_LE_CS_READ_REMOTE_SUPPORTED_CAP     = HCI_OPCODE(0x08, 0x008A);
constexpr uint16_t HCI_OP_LE_CS_WRITE_CACHED_REMOTE_CAP       = HCI_OPCODE(0x08, 0x008B);
constexpr uint16_t HCI_OP_LE_CS_SET_DEFAULT_SETTINGS          = HCI_OPCODE(0x08, 0x008C);
constexpr uint16_t HCI_OP_LE_CS_READ_REMOTE_FAE_TABLE         = HCI_OPCODE(0x08, 0x008D);
constexpr uint16_t HCI_OP_LE_CS_WRITE_CACHED_REMOTE_FAE_TABLE = HCI_OPCODE(0x08, 0x008E);
constexpr uint16_t HCI_OP_LE_CS_CREATE_CONFIG                 = HCI_OPCODE(0x08, 0x008F);
constexpr uint16_t HCI_OP_LE_CS_REMOVE_CONFIG                 = HCI_OPCODE(0x08, 0x0090);
constexpr uint16_t HCI_OP_LE_CS_SET_CHANNEL_CLASSIFICATION    = HCI_OPCODE(0x08, 0x0091);
constexpr uint16_t HCI_OP_LE_CS_SET_PROCEDURE_PARAMS          = HCI_OPCODE(0x08, 0x0092);
constexpr uint16_t HCI_OP_LE_CS_PROCEDURE_ENABLE              = HCI_OPCODE(0x08, 0x0093);
constexpr uint16_t HCI_OP_LE_CS_TEST                          = HCI_OPCODE(0x08, 0x0094);
constexpr uint16_t HCI_OP_LE_CS_TEST_END                      = HCI_OPCODE(0x08, 0x0095);
constexpr uint16_t HCI_OP_LE_MONITORING_ADV_REPORT_ENABLE     = HCI_OPCODE(0x08, 0x0097);

// ── Event codes ───────────────────────────────────────────────────────────
constexpr uint8_t HCI_EVT_DISCONNECTION_COMPLETE              = 0x05;
constexpr uint8_t HCI_EVT_READ_REMOTE_VERSION_INFO_COMPLETE   = 0x0C;
constexpr uint8_t HCI_EVT_COMMAND_COMPLETE                    = 0x0E;
constexpr uint8_t HCI_EVT_COMMAND_STATUS                      = 0x0F;
constexpr uint8_t HCI_EVT_NUMBER_OF_COMPLETED_PACKETS         = 0x13;
constexpr uint8_t HCI_EVT_LE_META                             = 0x3E;

// ── LE Meta subevents ─────────────────────────────────────────────────────
constexpr uint8_t HCI_LE_SUBEVENT_CONNECTION_COMPLETE         = 0x01;
constexpr uint8_t HCI_LE_SUBEVENT_ADVERTISING_REPORT          = 0x02;
constexpr uint8_t HCI_LE_SUBEVENT_CONNECTION_UPDATE_COMPLETE  = 0x03;
constexpr uint8_t HCI_LE_SUBEVENT_READ_REMOTE_FEATURES_COMPLETE = 0x04;
constexpr uint8_t HCI_LE_SUBEVENT_LONG_TERM_KEY_REQUEST       = 0x05;
constexpr uint8_t HCI_LE_SUBEVENT_REMOTE_CONN_PARAM_REQUEST   = 0x06;
constexpr uint8_t HCI_LE_SUBEVENT_DATA_LENGTH_CHANGE          = 0x07;
constexpr uint8_t HCI_LE_SUBEVENT_READ_LOCAL_P256_PUBLIC_KEY_COMPLETE = 0x08;
constexpr uint8_t HCI_LE_SUBEVENT_GENERATE_DHKEY_COMPLETE     = 0x09;
constexpr uint8_t HCI_LE_SUBEVENT_ENHANCED_CONNECTION_COMPLETE_V1 = 0x0A;
constexpr uint8_t HCI_LE_SUBEVENT_DIRECTED_ADV_REPORT         = 0x0B;
constexpr uint8_t HCI_LE_SUBEVENT_PHY_UPDATE_COMPLETE         = 0x0C;
constexpr uint8_t HCI_LE_SUBEVENT_EXT_ADV_REPORT              = 0x0D;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_SYNC_ESTABLISHED_V1 = 0x0E;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_REPORT_V1      = 0x0F;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_SYNC_LOST      = 0x10;
constexpr uint8_t HCI_LE_SUBEVENT_SCAN_TIMEOUT                = 0x11;
constexpr uint8_t HCI_LE_SUBEVENT_ADV_SET_TERMINATED          = 0x12;
constexpr uint8_t HCI_LE_SUBEVENT_SCAN_REQUEST_RECEIVED       = 0x13;
constexpr uint8_t HCI_LE_SUBEVENT_CHANNEL_SELECTION_ALGORITHM = 0x14;
constexpr uint8_t HCI_LE_SUBEVENT_CONNLESS_IQ_REPORT          = 0x15;
constexpr uint8_t HCI_LE_SUBEVENT_CONN_IQ_REPORT              = 0x16;
constexpr uint8_t HCI_LE_SUBEVENT_CTE_REQUEST_FAILED          = 0x17;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_SYNC_XFER_RECEIVED_V1 = 0x18;
constexpr uint8_t HCI_LE_SUBEVENT_CIS_ESTABLISHED             = 0x19;
constexpr uint8_t HCI_LE_SUBEVENT_CIS_REQUEST                 = 0x1A;
constexpr uint8_t HCI_LE_SUBEVENT_CREATE_BIG_COMPLETE         = 0x1B;
constexpr uint8_t HCI_LE_SUBEVENT_TERMINATE_BIG_COMPLETE      = 0x1C;
constexpr uint8_t HCI_LE_SUBEVENT_BIG_SYNC_ESTABLISHED        = 0x1D;
constexpr uint8_t HCI_LE_SUBEVENT_BIG_SYNC_LOST               = 0x1E;
constexpr uint8_t HCI_LE_SUBEVENT_REQUEST_PEER_SCA_COMPLETE   = 0x1F;
constexpr uint8_t HCI_LE_SUBEVENT_PATH_LOSS_THRESHOLD         = 0x20;
constexpr uint8_t HCI_LE_SUBEVENT_TX_POWER_REPORTING          = 0x21;
constexpr uint8_t HCI_LE_SUBEVENT_BIG_INFO_ADV_REPORT         = 0x22;
constexpr uint8_t HCI_LE_SUBEVENT_SUBRATE_CHANGE              = 0x23;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_SYNC_ESTABLISHED_V2 = 0x24;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_REPORT_V2      = 0x25;
constexpr uint8_t HCI_LE_SUBEVENT_PERIODIC_ADV_SYNC_XFER_RECEIVED_V2 = 0x26;
constexpr uint8_t HCI_LE_SUBEVENT_ENHANCED_CONNECTION_COMPLETE_V2 = 0x29;
constexpr uint8_t HCI_LE_SUBEVENT_CS_READ_REMOTE_SUPPORTED_CAP_COMPLETE = 0x2C;
constexpr uint8_t HCI_LE_SUBEVENT_CS_READ_REMOTE_FAE_TABLE_COMPLETE = 0x2D;
constexpr uint8_t HCI_LE_SUBEVENT_CS_SECURITY_ENABLE_COMPLETE = 0x2E;
constexpr uint8_t HCI_LE_SUBEVENT_CS_CONFIG_COMPLETE          = 0x2F;
constexpr uint8_t HCI_LE_SUBEVENT_CS_PROCEDURE_ENABLE_COMPLETE = 0x30;
constexpr uint8_t HCI_LE_SUBEVENT_CS_SUBEVENT_RESULT          = 0x31;
constexpr uint8_t HCI_LE_SUBEVENT_CS_SUBEVENT_RESULT_CONTINUE = 0x32;
constexpr uint8_t HCI_LE_SUBEVENT_CS_TEST_END_COMPLETE        = 0x33;
constexpr uint8_t HCI_LE_SUBEVENT_MONITORING_ADV_REPORT       = 0x34;

// ── PHY bitmask values ────────────────────────────────────────────────────
constexpr uint8_t HCI_PHY_1M      = 0x01;
constexpr uint8_t HCI_PHY_2M      = 0x02;
constexpr uint8_t HCI_PHY_CODED   = 0x04;
constexpr uint8_t HCI_PHY_NO_PREF = 0x00;

// ── Address type ──────────────────────────────────────────────────────────
constexpr uint8_t HCI_ADDR_TYPE_PUBLIC  = 0x00;
constexpr uint8_t HCI_ADDR_TYPE_RANDOM  = 0x01;

// ── Advertising type ──────────────────────────────────────────────────────
constexpr uint8_t HCI_ADV_TYPE_IND          = 0x00; // connectable undirected
constexpr uint8_t HCI_ADV_TYPE_DIRECT_IND   = 0x01; // connectable directed
constexpr uint8_t HCI_ADV_TYPE_SCAN_IND     = 0x02; // scannable undirected
constexpr uint8_t HCI_ADV_TYPE_NONCONN_IND  = 0x03; // non-connectable undirected
constexpr uint8_t HCI_ADV_TYPE_DIRECT_IND_LO = 0x04; // connectable directed low duty

// ── Role ──────────────────────────────────────────────────────────────────
constexpr uint8_t HCI_ROLE_MASTER = 0x00;
constexpr uint8_t HCI_ROLE_SLAVE  = 0x01;

// ─────────────────────────────────────────────────────────────────────────
// Command parameter structs (implemented commands)
// ─────────────────────────────────────────────────────────────────────────

struct HciDisconnectParams {
  uint16_t connectionHandle;
  uint8_t  reason;
};

struct HciLeSetEventMaskParams {
  uint8_t leEventMask[8];
};

struct HciLeSetRandomAddressParams {
  uint8_t randomAddress[6];
};

struct HciLeSetAdvParamsParams {
  uint16_t advIntervalMin;   // units: 0.625 ms
  uint16_t advIntervalMax;
  uint8_t  advType;          // HCI_ADV_TYPE_*
  uint8_t  ownAddressType;
  uint8_t  peerAddressType;
  uint8_t  peerAddress[6];
  uint8_t  advChannelMap;    // bitmask: bit0=ch37, bit1=ch38, bit2=ch39
  uint8_t  advFilterPolicy;
};

struct HciLeSetAdvDataParams {
  uint8_t advDataLength;
  uint8_t advData[31];
};

struct HciLeSetScanResponseDataParams {
  uint8_t scanResponseDataLength;
  uint8_t scanResponseData[31];
};

struct HciLeSetAdvEnableParams {
  uint8_t enable; // 0x00=disable, 0x01=enable
};

struct HciLeSetScanParamsParams {
  uint8_t  scanType;         // 0=passive, 1=active
  uint16_t scanInterval;     // units: 0.625 ms
  uint16_t scanWindow;
  uint8_t  ownAddressType;
  uint8_t  scanningFilterPolicy;
};

struct HciLeSetScanEnableParams {
  uint8_t enable;
  uint8_t filterDuplicates;
};

struct HciLeCreateConnParams {
  uint16_t scanInterval;
  uint16_t scanWindow;
  uint8_t  initiatorFilterPolicy;
  uint8_t  peerAddressType;
  uint8_t  peerAddress[6];
  uint8_t  ownAddressType;
  uint16_t connIntervalMin;  // units: 1.25 ms
  uint16_t connIntervalMax;
  uint16_t connLatency;
  uint16_t supervisionTimeout; // units: 10 ms
  uint16_t minCeLength;
  uint16_t maxCeLength;
};

struct HciLeConnUpdateParams {
  uint16_t connectionHandle;
  uint16_t connIntervalMin;
  uint16_t connIntervalMax;
  uint16_t connLatency;
  uint16_t supervisionTimeout;
  uint16_t minCeLength;
  uint16_t maxCeLength;
};

struct HciLeReadPhyParams {
  uint16_t connectionHandle;
};

struct HciLeSetDefaultPhyParams {
  uint8_t allPhys;   // bit0=no TX pref, bit1=no RX pref
  uint8_t txPhys;    // HCI_PHY_* bitmask
  uint8_t rxPhys;
};

struct HciLeSetPhyParams {
  uint16_t connectionHandle;
  uint8_t  allPhys;
  uint8_t  txPhys;
  uint8_t  rxPhys;
  uint16_t phyOptions; // 0=no pref, 1=S=2, 2=S=8
};

// CIG / CIS structs
struct HciLeCisConfig {
  uint8_t  cisId;
  uint16_t maxSduMToS;
  uint16_t maxSduSToM;
  uint8_t  phyMToS;
  uint8_t  phySToM;
  uint8_t  rtnMToS;
  uint8_t  rtnSToM;
};

struct HciLeSetCigParamsParams {
  uint8_t  cigId;
  uint32_t sduIntervalMToS; // microseconds (3 bytes in spec, use uint32)
  uint32_t sduIntervalSToM;
  uint8_t  sca;             // sleep clock accuracy
  uint8_t  packing;         // 0=sequential, 1=interleaved
  uint8_t  framing;         // 0=unframed, 1=framed
  uint16_t maxTransportLatencyMToS; // ms
  uint16_t maxTransportLatencySToM;
  uint8_t  cisCount;
  HciLeCisConfig cisConfigs[31]; // max 31 CIS per CIG
};

struct HciLeCisEntry {
  uint16_t cisHandle;
  uint16_t aclHandle;
};

struct HciLeCreateCisParams {
  uint8_t      cisCount;
  HciLeCisEntry entries[31];
};

struct HciLeRemoveCigParams {
  uint8_t cigId;
};

struct HciLeAcceptCisRequestParams {
  uint16_t connectionHandle;
};

struct HciLeRejectCisRequestParams {
  uint16_t connectionHandle;
  uint8_t  reason;
};

struct HciLeSetupIsoDataPathParams {
  uint16_t connectionHandle;
  uint8_t  dataPathDirection; // 0=input (host→ctrl), 1=output (ctrl→host)
  uint8_t  dataPathId;        // 0=HCI
  uint8_t  codecId[5];
  uint32_t controllerDelay;   // microseconds
  uint8_t  codecConfigLength;
  uint8_t  codecConfig[255];
};

struct HciLeRemoveIsoDataPathParams {
  uint16_t connectionHandle;
  uint8_t  dataPathDirection;
};

// ─────────────────────────────────────────────────────────────────────────
// Return / event parameter structs
// ─────────────────────────────────────────────────────────────────────────

// HCI_Command_Complete return params for simple status-only commands
struct HciStatusReturnParams {
  uint8_t status;
};

struct HciReadBdAddrReturnParams {
  uint8_t status;
  uint8_t bdAddr[6];
};

struct HciReadLocalVersionInfoReturnParams {
  uint8_t  status;
  uint8_t  hciVersion;
  uint16_t hciRevision;
  uint8_t  lmpPalVersion;
  uint16_t manufacturerName;
  uint16_t lmpPalSubversion;
};

struct HciLeReadBufferSizeV1ReturnParams {
  uint8_t  status;
  uint16_t leAclDataPacketLength;
  uint8_t  totalNumLeAclDataPackets;
};

struct HciLeReadPhyReturnParams {
  uint8_t  status;
  uint16_t connectionHandle;
  uint8_t  txPhy;
  uint8_t  rxPhy;
};

struct HciLeSetCigParamsReturnParams {
  uint8_t  status;
  uint8_t  cigId;
  uint8_t  cisCount;
  uint16_t cisHandles[31];
};

// ── HCI_Disconnection_Complete event ─────────────────────────────────────
struct HciDisconnectionCompleteParams {
  uint8_t  status;
  uint16_t connectionHandle;
  uint8_t  reason;
};

// ── HCI_Number_Of_Completed_Packets event ────────────────────────────────
struct HciNumCompletedPacketsEntry {
  uint16_t connectionHandle;
  uint16_t numCompletedPackets;
};

// ── LE_Connection_Complete (subevent 0x01) ────────────────────────────────
struct HciLeConnectionCompleteParams {
  uint8_t  status;
  uint16_t connectionHandle;
  uint8_t  role;             // HCI_ROLE_MASTER / HCI_ROLE_SLAVE
  uint8_t  peerAddressType;
  uint8_t  peerAddress[6];
  uint16_t connInterval;     // units: 1.25 ms
  uint16_t connLatency;
  uint16_t supervisionTimeout;
  uint8_t  masterClockAccuracy;
};

// ── LE_Advertising_Report (subevent 0x02) ────────────────────────────────
struct HciLeAdvertisingReportParams {
  uint8_t  eventType;        // HCI_ADV_TYPE_*
  uint8_t  addressType;
  uint8_t  address[6];
  uint8_t  dataLength;
  uint8_t  data[31];
  int8_t   rssi;
};

// ── LE_Connection_Update_Complete (subevent 0x03) ────────────────────────
struct HciLeConnectionUpdateCompleteParams {
  uint8_t  status;
  uint16_t connectionHandle;
  uint16_t connInterval;
  uint16_t connLatency;
  uint16_t supervisionTimeout;
};

// ── LE_PHY_Update_Complete (subevent 0x0C) ───────────────────────────────
struct HciLePhyUpdateCompleteParams {
  uint8_t  status;
  uint16_t connectionHandle;
  uint8_t  txPhy;
  uint8_t  rxPhy;
};

// ── LE_CIS_Established (subevent 0x19) ───────────────────────────────────
struct HciLeCisEstablishedParams {
  uint8_t  status;
  uint16_t connectionHandle;
  uint32_t cigSyncDelay;     // microseconds
  uint32_t cisSyncDelay;
  uint32_t transportLatencyMToS;
  uint32_t transportLatencySToM;
  uint8_t  phyMToS;
  uint8_t  phySToM;
  uint8_t  nse;
  uint8_t  burstNumberMToS;
  uint8_t  burstNumberSToM;
  uint8_t  flushTimeoutMToS;
  uint8_t  flushTimeoutSToM;
  uint16_t maxPduMToS;
  uint16_t maxPduSToM;
  uint16_t isoInterval;      // units: 1.25 ms
};

// ── LE_CIS_Request (subevent 0x1A) ───────────────────────────────────────
struct HciLeCisRequestParams {
  uint16_t aclConnectionHandle;
  uint16_t cisConnectionHandle;
  uint8_t  cigId;
  uint8_t  cisId;
};

// ── HCI ACL data packet ───────────────────────────────────────────────────
// pb_flag: 0x00=first non-auto-flushable, 0x01=continuing, 0x02=first auto-flushable
struct HciAclDataPacket {
  uint16_t connectionHandle; // lower 12 bits = handle, bits 12-13 = pb_flag
  uint16_t dataLength;
  // payload follows (carried as ns3::Packet)
};

} // namespace ns3

#endif // BLE_HCI_TYPES_H
