# Bitchat-RTC Packet Flow

This document describes how bitchat-RTC sends and receives packets over BLE mesh,
as the reference architecture for the ns-3 biri-biri simulation.

---

## Architecture Overview

```
BluetoothMeshService          ← top-level coordinator (mirrors BleNode in ns-3)
├── BluetoothConnectionManager
│     ├── BluetoothGattServerManager   ← peripheral role (advertiser)
│     ├── BluetoothGattClientManager   ← central role (scanner/connector)
│     ├── BluetoothConnectionTracker   ← live connection state + RSSI
│     └── BluetoothPacketBroadcaster   ← outbound serialization + fragmentation
├── PacketProcessor                    ← inbound dispatch (per-peer actor queue)
└── MessageHandler                     ← typed packet handlers
```

---

## Receive Path

### Step 1 — BLE Callback

**Server side** (`BluetoothGattServerManager.onCharacteristicWriteRequest`):
A remote central writes to our GATT characteristic. The callback:
1. Reads `value: ByteArray` from the write request.
2. Calls `BitchatPacket.fromBinaryData(value)` to deserialize.
3. Derives `peerID` from the first 8 bytes of `packet.senderID` as hex.
4. Calls `delegate.onPacketReceived(packet, peerID, device)`.

**Client side** (`BluetoothGattClientManager.onCharacteristicChanged`):
A remote peripheral notifies our subscribed characteristic. Same deserialization
and `delegate.onPacketReceived` call.

### Step 2 — ConnectionManager delegate

`BluetoothConnectionManager.componentDelegate.onPacketReceived`:
1. Looks up current RSSI via `connectionTracker.getBestRSSI(device.address)`.
2. Fires `delegate.onRSSIUpdated(address, rssi)` to update peer signal strength.
3. Drops self-echoes (`peerID == myPeerID`).
4. Forwards to `BluetoothMeshService` delegate: `delegate.onPacketReceived(packet, peerID, device)`.

### Step 3 — MeshService → PacketProcessor

`BluetoothMeshService` delegate wraps the packet:
```kotlin
packetProcessor.processPacket(RoutedPacket(packet, peerID, device?.address))
```
`device.address` becomes `relayAddress` — used later to prevent loopback relay.

### Step 4 — PacketProcessor (per-peer actor)

Each sender peer gets its own Kotlin coroutine actor (unbounded channel).
Packets from the same peer are processed **strictly sequentially** to prevent
Noise session race conditions.

`handleReceivedPacket` does:
1. `delegate.validatePacketSecurity(packet, peerID)` — duplicate detection,
   TTL check, Ed25519 signature verification.
2. Dispatch on `MessageType`:

| Type | Scope | Handler |
|------|-------|---------|
| ANNOUNCE | public | `handleAnnounce` → peer discovery, key exchange |
| MESSAGE / FILE_TRANSFER | public | `handleMessage` → broadcast or private |
| LEAVE | public | `handleLeave` → peer disconnect |
| FRAGMENT | public | `handleFragment` → reassembly via FragmentManager |
| REQUEST_SYNC | public | `handleRequestSync` → GCS gossip sync |
| PING | private (addressed to me) | `handlePing` → send PONG |
| PONG | private | `handlePong` → record RTT |
| NOISE_HANDSHAKE | private | `handleNoiseHandshake` → Noise XX handshake |
| NOISE_ENCRYPTED | private | `handleNoiseEncrypted` → decrypt + dispatch payload |
| VOICE | private | `handleAudio` → Opus frame → RTCConnectionManager |
| VOICE_ACK | private | `onVoiceAckReceived` |
| VOICE_INVITE | private | `handleVoiceInvite` |
| VIDEO | private | `handleVideo` → H.264 frame → RTCConnectionManager |
| VIDEO_ACK | private | `onVideoAckReceived` |
| RTC_SYNC | private | `onRtcSyncReceived` → session params |

3. `packetRelayManager.handlePacketRelay(routed)` — decrements TTL and
   re-broadcasts packets not addressed to this node.

### Step 5 — MessageHandler

Each handler receives `RoutedPacket` and uses `MessageHandlerDelegate`
(implemented by `BluetoothMeshService`) for all side effects.

Key handlers:
- **handleAnnounce**: decodes TLV (nickname + Noise public key + Ed25519 key),
  verifies signature, updates peer table.
- **handleNoiseEncrypted**: decrypts Noise transport message, dispatches inner
  payload type (PRIVATE_MESSAGE, FILE_TRANSFER, DELIVERED, READ_RECEIPT).
- **handleAudio / handleVideo**: forwards raw frame bytes to `RTCConnectionManager`.
- **handlePing**: builds PONG packet and calls `delegate.sendPacket`.

---

## Send Path

### Step 1 — MeshService constructs packet

```kotlin
val packet = BitchatPacket(
    version   = 1u,
    type      = MessageType.MESSAGE.value,
    senderID  = hexStringToByteArray(myPeerID),   // 8 bytes
    recipientID = SpecialRecipients.BROADCAST,     // all-0xFF for broadcast
    timestamp = System.currentTimeMillis().toULong(),
    payload   = content.toByteArray(),
    ttl       = MAX_TTL
)
val signed = signPacketBeforeBroadcast(packet)
connectionManager.broadcastPacket(RoutedPacket(signed))
```

`signPacketBeforeBroadcast`: serializes packet **without** signature field
(TTL fixed to 0 for relay compatibility), signs with Ed25519, attaches signature.

For private messages the payload is first Noise-encrypted before wrapping in
a `NOISE_ENCRYPTED` packet.

### Step 2 — ConnectionManager → PacketBroadcaster

```kotlin
fun broadcastPacket(routed: RoutedPacket) {
    packetBroadcaster.broadcastPacket(
        routed,
        serverManager.getGattServer(),
        serverManager.getCharacteristic()
    )
}
```

### Step 3 — BluetoothPacketBroadcaster

1. **Fragmentation**: `fragmentManager.createFragments(packet)` splits payloads
   larger than 469 bytes (BLE MTU minus headers) into `FRAGMENT` packets.
2. **Flow control**: before each fragment, awaits a per-device `Semaphore(1)`:
   - Server path: `awaitNotifyPermit(address)` — released in `onNotificationSent`.
   - Client path: `awaitWritePermit(address)` — released in `onCharacteristicWrite`.
3. **Serialization**: all broadcast ops go through a single coroutine actor
   (unbounded channel) to prevent concurrent GATT writes.

### Step 4 — broadcastSinglePacketInternal (actor context)

Serializes `packet.toBinaryData()` to bytes, then:

- **Unicast** (`recipientID != BROADCAST`): finds target in `subscribedDevices`
  (server connections) or `connectedDevices` (client connections) by matching
  `addressPeerMap[address] == recipientID`. Sends directly and returns.
- **Broadcast**: iterates all connections, skipping `relayAddress` (loopback
  guard) and the original sender.

For each target:
- **Server connection** (peer connected to our GATT server):
  `gattServer.notifyCharacteristicChanged(device, char, confirm=true)`
- **Client connection** (we connected to peer's GATT server):
  `char.writeType = WRITE_TYPE_DEFAULT; gatt.writeCharacteristic(char)`
  Video fragments use `WRITE_TYPE_NO_RESPONSE` to eliminate the ATT round-trip.

---

## RSSI Collection

| When | How |
|------|-----|
| Scan time | `connectionTracker.updateScanRSSI(address, rssi)` from BLE advertisement |
| Periodic | `gatt.readRemoteRssi()` every `RSSI_UPDATE_INTERVAL_MS` → `onReadRemoteRssi` |
| On packet receive | `connectionTracker.getBestRSSI(address)` → `delegate.onRSSIUpdated` |

RSSI is stored per-device in `BluetoothConnectionTracker` and exposed to
`PeerManager` as a signal-strength metric for connection quality decisions.

---

## Key Data Structures

### RoutedPacket
```kotlin
data class RoutedPacket(
    val packet: BitchatPacket,
    val peerID: String? = null,        // sender hex peer ID
    val relayAddress: String? = null,  // BLE MAC of inbound device (loopback guard)
    val transferId: String? = null     // SHA-256 of payload (progress tracking)
)
```

### BitchatPacket wire format (v1)
```
Version     1 byte
Type        1 byte   (MessageType enum)
TTL         1 byte
Timestamp   8 bytes  (ms since epoch, big-endian)
Flags       1 byte   (bit0=hasRecipient, bit1=hasSignature, bit2=isCompressed)
PayloadLen  2 bytes  (big-endian; 4 bytes for v2)
SenderID    8 bytes
RecipientID 8 bytes  (if hasRecipient)
Payload     variable (prepended with 2-byte original size if compressed)
Signature   64 bytes (Ed25519, if hasSignature)
```

### MessageType enum
```
ANNOUNCE(0x01)  MESSAGE(0x02)   LEAVE(0x03)
PING(0x04)      PONG(0x05)
NOISE_HANDSHAKE(0x10)  NOISE_ENCRYPTED(0x11)
VOICE(0x12)     VOICE_ACK(0x13)  VOICE_INVITE(0x14)
VIDEO(0x15)     VIDEO_ACK(0x16)  VIDEO_INVITE(0x17)
RTC_SYNC(0x18)
FRAGMENT(0x20)  REQUEST_SYNC(0x21)  FILE_TRANSFER(0x22)
```

---

## ns-3 Mapping

| bitchat class | ns-3 equivalent |
|---|---|
| `BluetoothMeshService` | `BleNode` (ns3::Application) |
| `BluetoothConnectionManager` | `ConnectionManager` |
| `BluetoothGattServerManager` | `GattServerManager` |
| `BluetoothGattClientManager` | `GattClientManager` |
| `PacketProcessor` | `PacketProcessor` |
| `MessageHandler` | `MessageHandler` |
| `BluetoothPacketBroadcaster` | `BleNode::SendUnicast` + `ForwardToPeers` |
| `BluetoothConnectionTracker` | `PeerManager` (queries BBManager) |
| Per-peer coroutine actor | ns-3 single-threaded event loop (no locking needed) |
| `Semaphore(1)` flow control | BLE LM queue + `DrainRelayBuffer` retry |
| `FragmentManager` | `FloodHeader` + `FragHeader` in `my-ble-test.cc` |
| `RoutedPacket.relayAddress` | `FloodHeader.prevHop` (loopback guard) |
| `BitchatPacket.ttl` | `FloodHeader.ttl` |
