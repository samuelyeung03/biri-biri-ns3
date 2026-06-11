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
    // with pipeline scheduling (--cis).
    bool     superframeEnabled     = false;
    uint32_t superframePeriodUnits = 160;   // 200ms
    uint32_t maintWindowUnits      = 16;    // 20ms (0 = auto-compute from peer count)
    uint32_t sfPathCiUnits         = 6;     // 7.5ms path CI in data window

    // ── Backpressure source ────────────────────────────────────────────
    // Max packets in next-hop LM queue before source pauses injection.
    // 0 = disabled (fixed-interval). 1 = strict 1-pkt-per-CE.
    uint32_t backpressureLimit     = 0;

    // ── Pipeline scheduling (--cis) ───────────────────────────────
    bool     cis              = false;
    bool     noCig                 = false;  // skip StartCig in UpgradePathToCis (CI compress only, no CIG hop-stagger)
    double   bgCiMult              = 2.0;

    // ── BG-COALESCE ──────────────────────────────────────────────────────
    // When >0, every M-th CIG fire becomes a bg-maintenance window instead
    // of a CIS data event. During maintenance, non-CIG master LMs get one
    // CE each. CIS-WIDE: cisWindow = ciUs - 250 (full CI minus guard).
    // 0 = disabled (legacy byte-identical). Typical value: 20 (=150ms at
    // postRouteCi=6).
    uint32_t bgCoalesceM           = 0;

    // PDUs per CE needed by source (from FRAME-ALIGN). Adaptive CIG only
    // widens when > 1 (multi-PDU drain needed). At 1 PDU/CE (e.g., V175),
    // narrow window is sufficient and avoids airtime waste.
    uint32_t frameAlignPdus        = 1;

    // QUEUE-WIDEN: also widen cisWindow when relay LM queue depth >= 2,
    // even at single-PDU source rates. Addresses V200 PDR loss on deep paths.
    bool     queueWiden            = false;

    // ── Capacity Load Metric (CLM) ──────────────────────────────────────
    // Max active relay flows per relay node. 0 = disabled (no spatial mux).
    // Read by AodvNodeEngine when m_sim.routingMode is AODV/AOMDV.
    uint32_t clmMax                = 0;

    // RACAD-AUDIO (round 12): per-LM audio drain-first
    bool     racadAudio            = false;

    // TRIGGER-FORWARD: event-driven relay forwarding. When the inbound CIG-
    // managed slave CE completes on a relay node, immediately trigger the
    // outbound CIG entry instead of waiting for the next fixed CIG tick.
    // Default false (byte-identical to legacy).
    bool     triggerForward        = false;
};
