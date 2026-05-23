# Claim C2: Highway Increases Path Throughput via CIG Preemption

## Setup
- 50 nodes, mp=6, AODV, 2M PHY, 200B packets, noLoss, area=100m, linkRange=50m
- Credit-based backpressure (saturate, credits=2)
- Seeds 1-5 (seed 4 excluded: no route found in all configs)
- Data window: 27s (simTime=30s, dataStartTime=3s)

## Configs
| Config | Global CI | Path CI | CIS Pipeline |
|--------|-----------|---------|--------------|
| Baseline | 17.5ms (ci=14) | same | No |
| CIS+Highway 15ms | 250ms (ci=200) | 15ms (postRouteCi=12) | Yes |
| CIS+Highway 7.5ms | 250ms (ci=200) | 7.5ms (postRouteCi=6) | Yes |

## Results (mean over 4 seeds)

| Config | Throughput (kbps) | PDR | OWD (ms) |
|--------|-------------------|-----|----------|
| Baseline (CI=17.5ms) | 47.1 +/- 43.4 | 28.1% | 1854 |
| CIS+Highway (15ms) | 155.3 +/- 44.8 | 99.8% | 40 |
| CIS+Highway (7.5ms) | 267.5 +/- 73.4 | 88.2% | 311 |

## Analysis

**CIS+Highway at 15ms delivers 3.3x throughput vs baseline** with near-perfect PDR (99.8%) and 46x lower latency (40ms vs 1854ms). The CIG preemption mechanism gives path links guaranteed radio time, eliminating contention from the 50-node mesh's background connections.

**CIS+Highway at 7.5ms delivers 5.7x throughput** but PDR drops to 88.2% and OWD rises to 311ms. The aggressive 7.5ms CI creates scheduling pressure — with mp=6, the slot step at CI=7.5ms is only 1250us which barely fits one 200B PDU round-trip (1248us). This causes queuing at relay nodes.

**Baseline struggles** because at CI=17.5ms with mp=6, each node must service 6 connections in 17.5ms. The slot step is 17500/7 = 2500us (2 PDUs/CE), but contention from 50 nodes' background traffic causes massive txWinSkip events (18k-23k), starving the data path.

**Key insight**: CIG preemption works by giving path links priority scheduling independent of background connections. The background CI is relaxed to 250ms (reducing their radio-time demand by 14x), while path links get dedicated fast-CI slots with pipeline stagger.

## Verdict
CLAIM SUPPORTED. Highway with CIG preemption increases throughput 3.3-5.7x over the best feasible global CI baseline. The 15ms config is optimal for reliability (99.8% PDR, 155 kbps), while 7.5ms maximizes raw throughput (267 kbps) at some PDR cost.

## Plot
![C2 Throughput](claim_c2_throughput.png)
