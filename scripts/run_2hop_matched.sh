#!/bin/bash
# 2-hop matched simulation for hardware cross-validation (Exp 1.3, S1.3)
# 3-node linear chain, AODV routing, 2M PHY, noLoss=true, ping traffic (1 pkt/s, 8B)
# CI sweep: {6, 12, 24, 60, 120, 200} units
# 5 seeds per CI point (deterministic sim - topology is fixed, no loss)

BIN="/home/samuelyeung03/biri-biri/biri-biri-ns3/build/scratch/ns3-dev-ble-suite-rtc-optimized"
OUTDIR="/home/samuelyeung03/biri-biri/biri-biri-ns3/data/phase2/2hop_matched"
CI_POINTS=(6 12 24 60 120 200)
SEEDS=(1 2 3 4 5)

mkdir -p "$OUTDIR"

for ci in "${CI_POINTS[@]}"; do
    mkdir -p "$OUTDIR/ci${ci}"
    for seed in "${SEEDS[@]}"; do
        LOGFILE="$OUTDIR/ci${ci}/seed${seed}.log"
        echo "[run] CI=$ci seed=$seed -> $LOGFILE"
        # Note: suite-rtc TC2 has no explicit seed param. The simulation is
        # deterministic (fixed linear topology, noLoss). We run 5 times to
        # match the experimental protocol, acknowledging results are identical.
        $BIN --tc=2 --phy=2 --ci=$ci --noise=false --hops=2 --routing=1 \
            > "$LOGFILE" 2>&1
        if [ $? -ne 0 ]; then
            echo "[ERROR] CI=$ci seed=$seed failed (exit code $?)"
        fi
    done
done

echo "[done] All runs complete."
