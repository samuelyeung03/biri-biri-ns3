#!/bin/bash
set -e
cd /home/samuelyeung03/ns3/biri-biri-ns3
BIN=./build/scratch/biri-biri/test/ns3-dev-my_ble_test-optimized
COMMON="--routing=1 --nNodes=50 --maxPeers=6 --area=100 --linkRange=50 --noLoss=true --relayMove=false --simTime=30 --anim=false"
OUTDIR=/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_c1c2_raw

mkdir -p "$OUTDIR"

# Latency mode configs
for seed in 1 2 3 4 5; do
  echo "=== LATENCY seed=$seed baseline ==="
  $BIN $COMMON --connInterval=14 --postRouteCi=0 --srcIntervalMs=1000 --RngRun=$seed 2>&1 | tee "$OUTDIR/lat_baseline_s${seed}.txt" | grep "CONCLUSION\|OWD\|PDR\|hops"

  echo "=== LATENCY seed=$seed highway-15ms ==="
  $BIN $COMMON --connInterval=200 --postRouteCi=12 --biri-biri --srcIntervalMs=1000 --RngRun=$seed 2>&1 | tee "$OUTDIR/lat_hw15_s${seed}.txt" | grep "CONCLUSION\|OWD\|PDR\|hops"

  echo "=== LATENCY seed=$seed highway-7.5ms ==="
  $BIN $COMMON --connInterval=200 --postRouteCi=6 --biri-biri --srcIntervalMs=1000 --RngRun=$seed 2>&1 | tee "$OUTDIR/lat_hw75_s${seed}.txt" | grep "CONCLUSION\|OWD\|PDR\|hops"
done

# Throughput mode configs
for seed in 1 2 3 4 5; do
  echo "=== THROUGHPUT seed=$seed baseline ==="
  $BIN $COMMON --connInterval=14 --postRouteCi=0 --saturate --credits=3 --packetSize=200 --RngRun=$seed 2>&1 | tee "$OUTDIR/tput_baseline_s${seed}.txt" | grep "CONCLUSION\|OWD\|PDR\|hops\|Throughput\|kbps\|delivered"

  echo "=== THROUGHPUT seed=$seed highway-15ms ==="
  $BIN $COMMON --connInterval=200 --postRouteCi=12 --biri-biri --saturate --credits=3 --packetSize=200 --RngRun=$seed 2>&1 | tee "$OUTDIR/tput_hw15_s${seed}.txt" | grep "CONCLUSION\|OWD\|PDR\|hops\|Throughput\|kbps\|delivered"

  echo "=== THROUGHPUT seed=$seed highway-7.5ms ==="
  $BIN $COMMON --connInterval=200 --postRouteCi=6 --biri-biri --saturate --credits=3 --packetSize=200 --RngRun=$seed 2>&1 | tee "$OUTDIR/tput_hw75_s${seed}.txt" | grep "CONCLUSION\|OWD\|PDR\|hops\|Throughput\|kbps\|delivered"
done

echo "ALL DONE"
