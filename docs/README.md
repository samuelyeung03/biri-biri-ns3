# Biri-Biri: BLE Mesh Network Simulator

Connection-based BLE 5.x mesh networking simulator built on ns-3, with application-layer routing (AODV, Flooding, AOMDV, DSR) over BLE connection events.

## Quick Start

```bash
./ns3 configure --enable-examples
./ns3 build

# Run a basic AODV test (5 nodes, 4-hop chain, 2M PHY, DLE)
LD_LIBRARY_PATH=build/lib:$LD_LIBRARY_PATH \
  ./build/scratch/ns3-dev-my-ble-test-optimized \
  --routing=1 --simTime=15 --nNodes=5 --area=50 --linkRange=30 \
  --noLoss=1 --relayMove=0 --packetSize=517 --connInterval=6 \
  --maxPeers=2 --txWindowMs=3.0 --phy2m=1 \
  --RngSeed=30624700 --RngRun=8 --dataStartTime=5.0 --srcIntervalMs=0
```

## Parameters

| Parameter | Description | Default |
|-----------|-------------|---------|
| `--routing` | 0=Flood, 1=AODV, 2=AOMDV, 3=DSR | 0 |
| `--nNodes` | Number of nodes | 20 |
| `--area` | Square area side length (m) | 200 |
| `--linkRange` | BLE link range (m) | 50 |
| `--connInterval` | Connection interval in 1.25ms units (6=7.5ms) | 80 |
| `--maxPeers` | Max BLE connections per node | 4 |
| `--txWindowMs` | Nominal TX window size (ms) | 3.0 |
| `--phy2m` | Use 2M PHY (0=1M, 1=2M) | 0 |
| `--packetSize` | Application payload bytes | 200 |
| `--srcIntervalMs` | Source packet interval (0=saturating) | 100 |
| `--llFragPayload` | L2CAP fragment size (0=no fragmentation) | 0 |
| `--noLoss` | Disable PHY error model | 0 |
| `--relayMove` | Enable relay node mobility | 1 |
| `--dataStartTime` | When source starts sending (s) | 3.0 |

## Architecture

```
┌─────────────────────────────────────────────┐
│  Application Layer (my-ble-test.cc)         │
│  ┌─────────┐ ┌──────┐ ┌───────┐ ┌─────┐   │
│  │  Flood  │ │ AODV │ │ AOMDV │ │ DSR │   │
│  └────┬────┘ └──┬───┘ └───┬───┘ └──┬──┘   │
│       └─────────┴─────────┴────────┘       │
│                     │                       │
│         SendRoutedDataHop / SendUnicast     │
├─────────────────────────────────────────────┤
│  BLE Link Layer (src/ble/model/)            │
│  ┌──────────────┐  ┌───────────────────┐   │
│  │ BleNetDevice │  │  BleBBManager     │   │
│  │  (queue)     │──│  (activeLM, PHY)  │   │
│  └──────────────┘  └───────┬───────────┘   │
│                    ┌───────┴───────┐        │
│              ┌─────┴─────┐  ┌─────┴─────┐  │
│              │BleLinkMgr │  │BleLinkMgr │  │
│              │ (master)  │  │ (slave)   │  │
│              └───────────┘  └───────────┘  │
├─────────────────────────────────────────────┤
│  BLE PHY (BlePhy)                           │
│  1M / 2M / Coded S2 / Coded S8             │
└─────────────────────────────────────────────┘
```

## Test Scripts

- `run_throughput_test.py` — Throughput characterization (1-hop, 4-hop, saturating)
- `run_flood_vs_aodv.py` — Flood vs AODV comparison sweep across maxPeers
- `run_maxpeers_tests.py` — MaxPeers parameter sweep

## Key Results (2M PHY, DLE 517B, CI=7.5ms)

| Topology | Max Throughput | PDR | Latency |
|----------|---------------|-----|---------|
| 1-hop (direct) | 827 kbps | 100% | 6ms |
| 4-hop chain (saturating) | 552 kbps | 100% | ~400ms |
| 4-hop chain (fixed 10ms) | 414 kbps | 100% | 17ms |

See `docs/REPORT.md` for full analysis.
