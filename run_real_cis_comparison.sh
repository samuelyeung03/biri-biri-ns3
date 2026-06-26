#!/bin/bash
# Run comparative validation: real-CIS vs ACL-stagger vs original-fake-CIS on 50-node mesh
# 3 configs x 5 seeds = 15 runs

BASE_DIR="/home/samuelyeung03/biri-biri/biri-biri-ns3"
BIN="$BASE_DIR/build/scratch/ns3-dev-my-ble-test-optimized"
export LD_LIBRARY_PATH="$BASE_DIR/build/lib"

# Common parameters
COMMON="--nNodes=50 --area=100 --linkRange=50 --maxPeers=6 --noLoss=true --routing=1 --connInterval=200 --postRouteCi=6 --saturate=true --credits=2 --packetSize=200 --simTime=30 --relayMove=false --ns3::BlePhy::PhyMode=2M"

# Config 1: Original CIS (ACL+timer): --biri-biri=true --realCis=false --bgPriority=true
echo "=== Config 1: Original CIS ==="
for seed in 1 2 3 4 5; do
  echo "  Running seed $seed..."
  $BIN $COMMON --biri-biri=true --realCis=false --bgPriority=true --RngRun=$seed \
    > "$BASE_DIR/data/real_cis/original_cis/seed${seed}.log" 2>&1
  echo "  Seed $seed done."
done

# Config 2: Real CIS (unacknowledged): --biri-biri=true --realCis=true --bgPriority=true
echo "=== Config 2: Real CIS ==="
for seed in 1 2 3 4 5; do
  echo "  Running seed $seed..."
  $BIN $COMMON --biri-biri=true --realCis=true --bgPriority=true --RngRun=$seed \
    > "$BASE_DIR/data/real_cis/real_cis/seed${seed}.log" 2>&1
  echo "  Seed $seed done."
done

# Config 3: ACL highway (no CIS, just stagger+priority): --biri-biri=false --bgPriority=true --postRouteCi=6
echo "=== Config 3: ACL Highway ==="
for seed in 1 2 3 4 5; do
  echo "  Running seed $seed..."
  $BIN $COMMON --biri-biri=false --bgPriority=true --RngRun=$seed \
    > "$BASE_DIR/data/real_cis/acl_highway/seed${seed}.log" 2>&1
  echo "  Seed $seed done."
done

echo "=== All runs complete ==="
