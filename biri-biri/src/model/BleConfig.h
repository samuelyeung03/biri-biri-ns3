#pragma once
#include <cstdint>

// BLE radio/link parameters — mirrors Zephyr CONFIG_BT_* knobs from prj.conf.
// These are hardware-level settings that would be flashed to a real device.
struct BleConfig
{
    // Connection interval in 1.25ms units (CONFIG_BT_PERIPHERAL_PREF_MIN/MAX_INT)
    uint32_t connIntervalUnits     = 80;    // 80 × 1.25ms = 100ms

    // Max simultaneous connections (CONFIG_BT_MAX_CONN)
    uint32_t maxConn               = 5;

    // ATT MTU in bytes (CONFIG_BT_L2CAP_TX_MTU + headers)
    uint32_t mtu                   = 543;   // 517 ATT + 26 routing header

    // Max connection event length in ms
    // (CONFIG_BT_CTLR_SDC_MAX_CONN_EVENT_LEN_DEFAULT / 1000)
    double   txWindowMs            = 3.0;

    // Link supervision timeout in seconds
    double   supervisionTimeoutSec = 3600.0;

    // PHY rate: 1=1M, 2=2M (CONFIG_BT_USER_PHY_UPDATE)
    uint32_t phyMode               = 2;

    // Disable PHY bit-error model for clean stats
    bool     noLoss                = true;

    // Keepalive broadcast interval in seconds (mirrors bitchat ANNOUNCE every 30s)
    double   keepaliveIntervalSec  = 5.0;

    // If non-zero, update the CI on path hops to this value (1.25ms units)
    // after AODV route discovery completes. 0 = disabled.
    uint32_t postRouteCiUnits      = 0;

    // CI for non-path links after post-route reduction (1.25ms units).
    // Should be coprime with postRouteCiUnits to avoid phase-lock collisions.
    // 0 = auto: NearestCoprimePrime(80, postRouteCiUnits) ≈ 100ms.
    uint32_t bgCiUnits             = 0;

    // ── Superframe scheduling ──────────────────────────────────────────
    // Time-partitions the radio into a maintenance window (non-path links)
    // followed by a data window (path links at fast CI). Mutually exclusive
    // with pipeline scheduling (--biri-biri).
    bool     superframeEnabled     = false;
    uint32_t superframePeriodUnits = 160;   // 200ms
    uint32_t maintWindowUnits      = 16;    // 20ms (0 = auto-compute from peer count)
    uint32_t sfPathCiUnits         = 6;     // 7.5ms path CI in data window

    // ── Backpressure source ────────────────────────────────────────────
    // Max packets in next-hop LM queue before source pauses injection.
    // 0 = disabled (fixed-interval). 1 = strict 1-pkt-per-CE.
    uint32_t backpressureLimit     = 0;

    // ── Pipeline scheduling (--biri-biri) ───────────────────────────────
    bool     biriBiri              = false;
    double   bgCiMult              = 2.0;

    // ── Capacity Load Metric (CLM) ──────────────────────────────────────
    // Max active relay flows per relay node. 0 = disabled (no spatial mux).
    // Read by AodvNodeEngine when m_sim.routingMode is AODV/AOMDV.
    uint32_t clmMax                = 0;

    // ── DEFER-RELAY (H-2026-06-06) ──────────────────────────────────────
    // Anchor-aware deferred relay forwarding. When true, AodvNodeEngine
    // relay-side data forward defers `m_tx.sendUnicast(nextHop, pkt)`
    // until ≈ (next outbound CE-anchor toward nextHop − deferPadUs).
    // Default false preserves byte-identical legacy behavior.
    // Composes with AAS+AVS (source-side pacing) at the AAS+AVS-on chain
    // regime; not combined with HWY.
    bool     deferRelay            = false;

    // DEFER-RELAY safety pad (microseconds): how far ahead of the next
    // CE-anchor the deferred sendUnicast should fire. 200 µs mirrors
    // AUDIO_ALIGN_SAFE / VIDEO_ALIGN_SAFE precedent. Read by
    // AodvNodeEngine::MaybeDeferUnicast when deferRelay==true.
    uint32_t deferPadUs            = 200;
};
