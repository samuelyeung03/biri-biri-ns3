# BLE Physical Layer Constraints (Core Spec 5.x Reference)

This document defines the BLE timing and throughput constraints that the simulator
MUST respect. All sub-agents and test code should reference this before making
claims about throughput or latency.

## Packet Structure (Data PDU, no encryption)

| Field | 1M PHY | 2M PHY |
|-------|--------|--------|
| Preamble | 1 B | 2 B |
| Access Address | 4 B | 4 B |
| PDU Header | 2 B | 2 B |
| PDU Payload | 0–251 B (DLE) | 0–251 B (DLE) |
| CRC | 3 B | 3 B |
| **Total overhead** | **10 B** | **11 B** |

Without DLE: PDU Payload max = 27 B.
With DLE: PDU Payload max = 251 B.

## Empty Packet (ACK)

| PHY | Size | TX Time |
|-----|------|---------|
| 1M | 10 B = 80 bits | 80 µs |
| 2M | 11 B = 88 bits | 44 µs |

## Data Packet TX Time

```
TX_time = (PDU_payload + overhead_bytes) × 8 / bitrate
```

| App Payload | PDU Payload (+ L2CAP 4B + ATT 3B) | Total on-air (2M) | TX Time (2M) |
|-------------|-----------------------------------|-------------------|--------------|
| 20 B | 27 B | 38 B | 152 µs |
| 200 B | 207 B | 218 B | 872 µs |
| 244 B (max ATT) | 251 B | 262 B | 1048 µs |
| 460 B | 467 B | 478 B | 1912 µs |

Note: Our simulator adds MAC header (8B) on top, so actual `packet->GetSize()` = app + 15B headers.
PHY adds 11B overhead. Total on-air = packet->GetSize() + 11.

## Round-Trip Time per PDU

```
RT = TX_data + T_IFS + TX_ack + T_IFS
```

| Parameter | Value |
|-----------|-------|
| T_IFS | 150 µs (mandatory, both PHYs) |
| TX_ack (2M) | 44 µs |
| TX_ack (1M) | 80 µs |

**Examples (2M PHY):**

| App Payload | TX_data | RT per PDU |
|-------------|---------|-----------|
| 200 B | 904 µs | 904 + 150 + 44 + 150 = **1248 µs** |
| 244 B | 1048 µs | 1048 + 150 + 44 + 150 = **1392 µs** |
| 460 B | 1912 µs | 1912 + 150 + 44 + 150 = **2256 µs** |

## Connection Interval

| Parameter | BLE Spec Range |
|-----------|---------------|
| CI minimum | 7.5 ms (6 units × 1.25 ms) |
| CI maximum | 4000 ms (3200 units) |
| CI granularity | 1.25 ms |

## PDUs per Connection Event

```
PDUs_per_CE = floor(CE_length / RT_per_PDU)
```

CE_length depends on scheduling. For a single connection:
- CE_length ≈ CI (entire interval available)

For multiple connections (maxPeers = N):
- CE_length = slotStep = floor(CI / (N+1) / 1250) × 1250 µs (Vizing coloring)
- Or: slotStep = CI / N (bipartite/chain topology)

**Examples (2M PHY, 200B payload, RT=1248µs):**

| CI | maxPeers | slotStep | PDUs/CE | Throughput |
|----|----------|----------|---------|-----------|
| 7.5 ms | 2 | 2500 µs | 2 | 2×200×8/7.5ms = **427 kbps** |
| 15 ms | 4 | 3000 µs | 2 | 2×200×8/15ms = **213 kbps** |
| 30 ms | 4 | 6000 µs | 4 | 4×200×8/30ms = **213 kbps** |
| 30 ms | 2 | 10000 µs | 8 | 8×200×8/30ms = **427 kbps** |

## Throughput Formula

```
Throughput (kbps) = PDUs_per_CE × app_payload_bytes × 8 / CI_ms
```

## Maximum Theoretical Throughput (single link, 2M PHY, DLE, ATT MTU=247)

| CI | PDUs/CE | Throughput |
|----|---------|-----------|
| 7.5 ms | 5 | 5 × 244 × 8 / 7.5ms = **1301 kbps** |
| 50 ms | 36 | 36 × 244 × 8 / 50ms = **1404 kbps** |
| 400 ms | 291 | 291 × 244 × 8 / 400ms = **1421 kbps** |

(Source: Novel Bits measured ~1200 kbps on nRF52 at CI=7.5ms, 2M PHY, ATT MTU=247)

## Multi-Hop Throughput

For a relay node with maxPeers connections:
- Relay receives on slot A, forwards on slot B
- Max relay throughput = PDUs_per_CE × payload × 8 / CI (same as single-link)
- The relay is the bottleneck: it can only forward what it receives per CE

**Pipeline (CIS) throughput**: Once pipeline is full, one packet exits per CI period
regardless of hop count. Throughput = payload × PDUs_per_CE × 8 / CI.

## Slot Feasibility Constraint

A configuration is feasible only if:
```
slotStep > RT_per_PDU (at minimum, 1 PDU must fit)
```

Infeasible configurations (2M PHY, 200B):
- CI=7.5ms, maxPeers≥4: slotStep = 7500/5 = 1500 µs < 1248 µs RT... actually feasible!
- CI=7.5ms, maxPeers≥4: slotStep = 1500 µs, but txWindow needs guard time (250µs), so effective = 1250 µs ≈ 1 PDU barely fits

## Key Constants for Simulator

```
T_IFS           = 150 µs
PREAMBLE_1M     = 1 B
PREAMBLE_2M     = 2 B
ACCESS_ADDR     = 4 B
PDU_HEADER      = 2 B
CRC             = 3 B
PHY_OVERHEAD_1M = 10 B
PHY_OVERHEAD_2M = 11 B
MAX_PDU_PAYLOAD = 251 B (with DLE)
MIN_CI          = 7.5 ms (6 units)
CI_UNIT         = 1.25 ms
GUARD_TIME      = 250 µs (between slots)
```
