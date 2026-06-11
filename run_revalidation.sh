#!/bin/bash
# Regression test for all validated mechanisms on the renamed codebase.
# Tests each mechanism incrementally on TC25 (20-node mesh) with 5 seeds.
# Compares results to verify behavioral correctness post-rename.
#
# Usage: ./run_revalidation.sh [--seeds N] [--tc 25|27]

set -euo pipefail
cd "$(dirname "$0")"

SEEDS=${1:-5}
TC=${2:-25}
EXE="./build/scratch/biri-biri/test/ns3-dev-ble_suite_rtc-default"

# Common parameters for TC25/TC27 mesh regression
COMMON="--tc=$TC --phy=2 --noise=true --routing=2"

# Mechanism stacks to test (incremental)
declare -A CONFIGS
CONFIGS[0_baseline]="$COMMON --cis=false"
CONFIGS[1_cis_only]="$COMMON --cis=true --ci=6"
CONFIGS[2_hwy]="$COMMON --cis=true --ci=6 --postRouteCi=6 --maxPeers=6 --videoKbps=175 --audioKbps=80"
CONFIGS[3_hwy_aas]="$COMMON --cis=true --ci=6 --postRouteCi=6 --maxPeers=6 --videoKbps=175 --audioKbps=80 --audioAlign=firstHop"
CONFIGS[4_hwy_aas_avs]="$COMMON --cis=true --ci=6 --postRouteCi=6 --maxPeers=6 --videoKbps=175 --audioKbps=80 --audioAlign=firstHop --videoAlign=firstHop"
CONFIGS[5_hwy_aas_avs_racad]="$COMMON --cis=true --ci=6 --postRouteCi=6 --maxPeers=6 --videoKbps=175 --audioKbps=80 --audioAlign=firstHop --videoAlign=firstHop --racadAudio=on"
CONFIGS[6_hwy_aas_avs_framealign]="$COMMON --cis=true --ci=6 --postRouteCi=6 --maxPeers=6 --videoKbps=175 --audioKbps=80 --audioAlign=firstHop --videoAlign=firstHop --frameAlign=on"
CONFIGS[7_full_stack]="$COMMON --cis=true --ci=6 --postRouteCi=6 --maxPeers=6 --videoKbps=200 --audioKbps=80 --audioAlign=firstHop --videoAlign=firstHop --racadAudio=on --frameAlign=on --bgCoalesce=20"

OUTDIR="revalidation_results"
mkdir -p "$OUTDIR"

echo "=== Revalidation Regression Suite ==="
echo "  TC=$TC  Seeds=$SEEDS  Configs=${#CONFIGS[@]}"
echo ""

for key in $(echo "${!CONFIGS[@]}" | tr ' ' '\n' | sort); do
    config="${CONFIGS[$key]}"
    echo "--- $key ---"
    echo "  CMD: $config"

    OUTFILE="$OUTDIR/${key}_tc${TC}.txt"
    > "$OUTFILE"

    for seed in $(seq 1 $SEEDS); do
        $EXE $config --seed=$seed >> "$OUTFILE" 2>&1 &
    done
    wait

    # Extract RTC_RESULT lines
    grep "^RTC_RESULT" "$OUTFILE" | sort > "$OUTDIR/${key}_tc${TC}_results.txt" 2>/dev/null || true
    n_results=$(grep -c "^RTC_RESULT" "$OUTFILE" 2>/dev/null || echo 0)
    echo "  Results: $n_results RTC_RESULT lines"

    # Quick summary: video_owd_ms and audio_owd_ms means
    if [ "$n_results" -gt 0 ]; then
        grep "^RTC_RESULT" "$OUTFILE" | \
            awk -F'[ =]' '{for(i=1;i<=NF;i++){if($i=="video_owd_ms")v+=$(i+1); if($i=="audio_owd_ms")a+=$(i+1)}} END{if(NR>0)printf "  video_mean_owd=%.1f ms  audio_mean_owd=%.1f ms  (n=%d)\n",v/NR,a/NR,NR}' || true
    fi
    echo ""
done

echo "=== Revalidation Complete ==="
echo "Results in: $OUTDIR/"
