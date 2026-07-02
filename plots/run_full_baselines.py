#!/usr/bin/env python3
"""Full fair-baseline head-to-head: biri-biri vs faithful Bluetooth Mesh (managed
flooding + SAR), Mind-the-Gap (randomized CI, static tree) and IPv6-over-BLE (static
CI, static tree), inside one shared ns-3 driver.

Fairness controls (see .plan/baseline_blueprint.md):
  * Symmetric channel  — every system runs the SAME channel model; mesh collisions go
    through the real PHY (CoChanRejection capture). Channel realism (ideal vs. the
    error model) is an explicit independent variable (--channels).
  * Symmetric supervision timeout — --linkTimeout applied to every system; per-system
    Link-drops reported.
  * Faithful baselines — MtG/IPv6 use RoutingMode::STATIC (precomputed shortest path,
    no RREQ); Mesh uses connectionless advertising-bearer flooding with Lower-Transport
    SAR (200 B -> 17x12 B segments) and a SIG-realistic ~5% relay fraction (all-relay
    reported as a labeled stress point).

Leaves plots/run_fair_baselines.py untouched. Defaults run a small validation sweep;
pass --seeds 1-10 --channels ideal,lossy --sim-time 60 for the full artifact.
"""
import argparse
import json
import math
import re
import statistics
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Timing (validation defaults; --sim-time 60 for the full artifact).
DATA_START_S = 3.0
STOP_MARGIN_S = 2.0
PAYLOAD_BYTES = 200
CONTROLLER_PDU_BYTES = 241
CI_UNIT_MS = 1.25  # BLE connection-interval unit


def ci_units(ci_ms):
    return int(round(ci_ms / CI_UNIT_MS))


def svto_ms(ci_ms):
    """Mind-the-Gap supervision timeout ~= 15 x CI (rounded to the 10 ms LL grid)."""
    return int(round(15.0 * ci_ms / 10.0) * 10)


# ---------------------------------------------------------------------------
# Config matrix. family drives the ns-3 argument construction.
#   biri-biri : routing=1 + CIS highway (postRouteCi, fastIso)
#   mesh      : routing=5 connectionless flooding + SAR
#   static-mtg: routing=4 STATIC tree, randomized CI (MtG survival strategy)
#   static-ipv6: routing=4 STATIC tree, fixed CI (RFC 7668 connection-oriented)
# ---------------------------------------------------------------------------
def media_configs():
    cfgs = [
        {
            "slug": "biri_biri_25ms", "label": "Biri-Biri scheduled highway (25 ms path CI)",
            "family": "biri-biri", "routing": 1, "connInterval": 200, "postRouteCi": 20,
            "txWindowMs": 5.0, "saturate": True, "fastIso": True, "ciPolicy": "static",
            "linkTimeoutMs": 4000,
        },
        {
            "slug": "mesh_flood_relay05_sar", "label": "Bluetooth Mesh flood, 5% relays, SAR",
            "family": "mesh", "routing": 5, "meshRelayFraction": 0.05, "meshSegPayload": 12,
            "meshTxCount": 1, "srcIntervalMs": 100, "meshTtl": 10, "linkTimeoutMs": 4000,
        },
        {
            "slug": "mesh_flood_allrelay_sar", "label": "Bluetooth Mesh flood, all-relay (stress), SAR",
            "family": "mesh", "routing": 5, "meshRelayFraction": 1.0, "meshSegPayload": 12,
            "meshTxCount": 1, "srcIntervalMs": 100, "meshTtl": 10, "linkTimeoutMs": 4000,
        },
        {
            "slug": "mtg_i65r85", "label": "Mind-the-Gap randomized CI 65-85 ms (static tree)",
            "family": "static-mtg", "routing": 4, "ciPolicy": "random",
            "ciMinMs": 65, "ciMaxMs": 85, "connInterval": ci_units(75), "txWindowMs": 5.0,
            "saturate": True, "linkTimeoutMs": svto_ms(75),
        },
        {
            "slug": "mtg_i50r100", "label": "Mind-the-Gap randomized CI 50-100 ms (static tree)",
            "family": "static-mtg", "routing": 4, "ciPolicy": "random",
            "ciMinMs": 50, "ciMaxMs": 100, "connInterval": ci_units(75), "txWindowMs": 5.0,
            "saturate": True, "linkTimeoutMs": svto_ms(75),
        },
        {
            "slug": "ipv6_ble_50ms", "label": "IPv6-over-BLE static CI 50 ms (static tree)",
            "family": "static-ipv6", "routing": 4, "ciPolicy": "static",
            "connInterval": ci_units(50), "txWindowMs": 5.0, "saturate": True,
            "linkTimeoutMs": svto_ms(50),
        },
        {
            "slug": "ipv6_ble_75ms", "label": "IPv6-over-BLE static CI 75 ms (static tree)",
            "family": "static-ipv6", "routing": 4, "ciPolicy": "static",
            "connInterval": ci_units(75), "txWindowMs": 5.0, "saturate": True,
            "linkTimeoutMs": svto_ms(75),
        },
        {
            "slug": "ipv6_ble_100ms", "label": "IPv6-over-BLE static CI 100 ms (static tree)",
            "family": "static-ipv6", "routing": 4, "ciPolicy": "static",
            "connInterval": ci_units(100), "txWindowMs": 10.0, "saturate": True,
            "linkTimeoutMs": svto_ms(100),
        },
    ]
    for c in cfgs:
        c["workload"] = "media"
    return cfgs


def calib_configs():
    """Native low-rate CoAP operating point (39 B, ~1 pkt/s) for model calibration
    against Mind-the-Gap's published figures and Rondon-style mesh latency-per-hop."""
    cfgs = [
        {
            "slug": "calib_ipv6_75ms", "label": "Calib: IPv6-over-BLE 75 ms, 39 B, 1 pkt/s",
            "family": "static-ipv6", "routing": 4, "ciPolicy": "static",
            "connInterval": ci_units(75), "txWindowMs": 5.0, "saturate": False,
            "srcIntervalMs": 1000, "payloadBytes": 39, "linkTimeoutMs": svto_ms(75),
        },
        {
            "slug": "calib_mtg_i65r85", "label": "Calib: MtG 65-85 ms, 39 B, 1 pkt/s",
            "family": "static-mtg", "routing": 4, "ciPolicy": "random",
            "ciMinMs": 65, "ciMaxMs": 85, "connInterval": ci_units(75), "txWindowMs": 5.0,
            "saturate": False, "srcIntervalMs": 1000, "payloadBytes": 39,
            "linkTimeoutMs": svto_ms(75),
        },
        {
            "slug": "calib_mesh_sar", "label": "Calib: Mesh flood 5% relays, 39 B, 1 pkt/s, SAR",
            "family": "mesh", "routing": 5, "meshRelayFraction": 0.05, "meshSegPayload": 12,
            "meshTxCount": 1, "srcIntervalMs": 1000, "payloadBytes": 39, "meshTtl": 10,
            "linkTimeoutMs": 4000,
        },
    ]
    for c in cfgs:
        c["workload"] = "calib"
    return cfgs


PATTERNS = {
    "links": re.compile(r"BLE links created total=(\d+)"),
    "route": re.compile(r"Route chain from src=.*"),
    "sent": re.compile(r"Pkts sent\s+:\s+(\d+)"),
    "delivered": re.compile(r"Pkts delivered:\s+(\d+)"),
    "pdr": re.compile(r"PDR\s+:\s+([0-9.]+)%"),
    "owd": re.compile(r"Avg OWD\s+:\s+([0-9.]+) ms"),
    "owdTail": re.compile(
        r"OWD tail\s+:\s+median=([0-9.]+) ms p95=([0-9.]+) ms "
        r"p99=([0-9.]+) ms max=([0-9.]+) ms"
    ),
    "owdDeadlines": re.compile(r"OWD deadlines\s+:\s+le100=(\d+) le150=(\d+) le300=(\d+)"),
    "relayDrops": re.compile(r"App relay-drops:\s+(\d+)"),
    "linkDrops": re.compile(r"Link-drops\s+:\s+(\d+)"),
    "rtcSuccess": re.compile(r"RTC-success\s+:\s+(\d+)"),
    "avgHops": re.compile(r"Avg hops\s+:\s+([0-9.]+)"),
}


def parse_seeds(spec):
    seeds = []
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            start, end = part.split("-", 1)
            seeds.extend(range(int(start), int(end) + 1))
        else:
            seeds.append(int(part))
    return sorted(dict.fromkeys(seeds))


def bool_arg(value):
    return "true" if value else "false"


def payload_of(cfg):
    return cfg.get("payloadBytes", PAYLOAD_BYTES)


def ns3_args(cfg, seed, channel, sim_time):
    fam = cfg["family"]
    args = [
        "scratch/my-ble-test",
        f"--routing={cfg['routing']}",
        "--phyMode=2M",
        "--nNodes=50",
        f"--noLoss={bool_arg(channel == 'ideal')}",
        "--maxPeers=6",
        f"--packetSize={payload_of(cfg)}",
        f"--simTime={int(sim_time)}",
        f"--dataStartTime={DATA_START_S}",
        f"--sourceStopMargin={STOP_MARGIN_S}",
        "--area=100",
        "--linkRange=50",
        "--relayMove=false",
        f"--RngRun={seed}",
        "--anim=false",
        f"--linkTimeout={cfg.get('linkTimeoutMs', 4000)}",
    ]
    if fam == "mesh":
        args += [
            "--connInterval=80",  # unused by mesh but required by the driver
            f"--meshRelayFraction={cfg['meshRelayFraction']}",
            f"--meshSegPayload={cfg['meshSegPayload']}",
            f"--meshTxCount={cfg['meshTxCount']}",
            f"--meshTtl={cfg.get('meshTtl', 10)}",
            f"--srcIntervalMs={cfg['srcIntervalMs']}",
            "--saturate=false",
        ]
    else:
        args += [
            f"--connInterval={cfg['connInterval']}",
            f"--txWindowMs={cfg['txWindowMs']}",
            f"--saturate={bool_arg(cfg.get('saturate', True))}",
            f"--biri-biri={bool_arg(fam == 'biri-biri')}",
            f"--postRouteCi={cfg.get('postRouteCi', 0)}",
            f"--fastIso={bool_arg(cfg.get('fastIso', False))}",
            f"--ciPolicy={cfg.get('ciPolicy', 'static')}",
        ]
        if cfg.get("ciMinMs") is not None:
            args.append(f"--ciMin={ci_units(cfg['ciMinMs'])}")
            args.append(f"--ciMax={ci_units(cfg['ciMaxMs'])}")
        if not cfg.get("saturate", True):
            args.append(f"--srcIntervalMs={cfg['srcIntervalMs']}")
    return args


def parse_output(text):
    row = {}
    for name, pattern in PATTERNS.items():
        m = pattern.search(text)
        if not m:
            continue
        if name == "route":
            row["route"] = m.group(0)
        elif name == "owdTail":
            row["owdMedianPkt"] = float(m.group(1))
            row["owdP95"] = float(m.group(2))
            row["owdP99"] = float(m.group(3))
            row["owdMax"] = float(m.group(4))
        elif name == "owdDeadlines":
            row["owdLe100"] = int(m.group(1))
            row["owdLe150"] = int(m.group(2))
            row["owdLe300"] = int(m.group(3))
        elif name in {"links", "sent", "delivered", "relayDrops", "linkDrops", "rtcSuccess"}:
            row[name] = int(m.group(1))
        else:
            row[name] = float(m.group(1))
    return row


def run_one(cfg, seed, channel, out_dir, sim_time, active_s):
    argv = ns3_args(cfg, seed, channel, sim_time)
    cmd = ["./ns3", "run", " ".join(argv)]
    print(f"running seed {seed} ch={channel} {cfg['label']}", flush=True)
    proc = subprocess.run(cmd, cwd=ROOT, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=True)
    stem = f"seed_{seed:02d}_{channel}_{cfg['slug']}"
    (out_dir / f"{stem}.log").write_text(proc.stdout)
    # Per-run reproducibility manifest.
    (out_dir / f"{stem}.config.json").write_text(json.dumps({
        "slug": cfg["slug"], "seed": seed, "channel": channel, "sim_time": sim_time,
        "argv": argv, "assumptions": {
            "symmetric_channel": "all systems share the PHY + CoChanRejection capture; "
                                 "channel realism (ideal/lossy) is the IV",
            "symmetric_supervision_timeout_ms": cfg.get("linkTimeoutMs", 4000),
            "mesh_sar": cfg.get("meshSegPayload", 0),
            "mesh_relay_fraction": cfg.get("meshRelayFraction"),
            "note": "PHY error model uncalibrated; lossy channel is a sensitivity axis, "
                    "not a calibrated RF result",
        },
    }, indent=2))

    row = parse_output(proc.stdout)
    if "sent" not in row or "delivered" not in row:
        raise RuntimeError(f"failed to parse {stem}: missing sent/delivered")
    delivered = row.get("delivered", 0)
    if delivered == 0:
        for k in ("owd", "owdMedianPkt", "owdP95", "owdP99", "owdMax"):
            row[k] = math.nan
        for k in ("owdLe100", "owdLe150", "owdLe300"):
            row[k] = 0
    row.setdefault("linkDrops", 0)
    row.setdefault("rtcSuccess", 0)
    row.setdefault("avgHops", math.nan)
    pl = payload_of(cfg)
    row["appThroughputKbps"] = delivered * pl * 8 / active_s / 1000
    for dl in (100, 150, 300):
        cnt = row.get(f"owdLe{dl}", 0)
        row[f"owdLe{dl}GenPct"] = (100.0 * cnt / row["sent"]) if row["sent"] else 0.0
    for k in ("slug", "label", "family", "workload"):
        row[k] = cfg.get(k, "")
    row["seed"] = seed
    row["channel"] = channel
    return row


def mean_ci95(values):
    """(mean, half-width of the 95% CI). Normal approx; small-n is approximate."""
    vals = [v for v in values if not (isinstance(v, float) and math.isnan(v))]
    if not vals:
        return (math.nan, math.nan)
    m = statistics.mean(vals)
    if len(vals) < 2:
        return (m, 0.0)
    sd = statistics.stdev(vals)
    return (m, 1.96 * sd / math.sqrt(len(vals)))


def summarize(rows):
    groups = {}
    for r in rows:
        groups.setdefault((r["channel"], r["slug"]), []).append(r)
    summary = []
    for (channel, slug), rs in sorted(groups.items()):
        tput_m, tput_ci = mean_ci95([r["appThroughputKbps"] for r in rs])
        pdr_m, pdr_ci = mean_ci95([r["pdr"] for r in rs])
        p99_m, p99_ci = mean_ci95([r.get("owdP99", math.nan) for r in rs])
        pdrs = [r["pdr"] for r in rs]
        summary.append({
            "channel": channel, "slug": slug, "label": rs[0]["label"],
            "family": rs[0]["family"], "workload": rs[0]["workload"], "seeds": len(rs),
            "throughputKbps_mean": tput_m, "throughputKbps_ci95": tput_ci,
            "pdr_mean": pdr_m, "pdr_ci95": pdr_ci, "pdr_min": min(pdrs), "pdr_max": max(pdrs),
            "owdP99_mean": p99_m, "owdP99_ci95": p99_ci,
            "deliverySeeds": sum(1 for r in rs if r["delivered"] > 0),
            "rtcSuccessSeeds": sum(int(r.get("rtcSuccess", 0)) for r in rs),
            "linkDrops_mean": mean_ci95([r.get("linkDrops", 0) for r in rs])[0],
            "avgHops_mean": mean_ci95([r.get("avgHops", math.nan) for r in rs])[0],
            "owdLe150GenPct_mean": mean_ci95([r.get("owdLe150GenPct", 0.0) for r in rs])[0],
        })
    return summary


def write_csv(rows, path, keys):
    lines = [",".join(keys)]
    for r in rows:
        lines.append(",".join(str(r.get(k, "")) for k in keys))
    path.write_text("\n".join(lines) + "\n")


def write_readme(summary, out_dir, seeds, channels, sim_time):
    lines = [
        "# Full fair-baseline head-to-head\n",
        "biri-biri vs faithful **Bluetooth Mesh** (managed flooding + Lower-Transport SAR), "
        "**Mind-the-Gap** (randomized CI over a static shortest-path tree) and "
        "**IPv6-over-BLE** (static CI over a static tree), in one shared ns-3 driver.\n",
        f"\nSeeds: {seeds} | Channels: {channels} | simTime: {sim_time}s | "
        "50 nodes, 100x100 m, linkRange 50 m, 200 B media (39 B calibration).\n",
        "\n## Fairness controls\n"
        "- **Symmetric channel**: all systems transmit through the same PHY + shared "
        "`CoChanRejection` capture model; channel realism (ideal vs. error model) is the "
        "`channel` column. Mesh collisions are modelled by the real PHY, not a bespoke rule.\n"
        "- **Symmetric supervision timeout**: `--linkTimeout` applies to every system; "
        "`linkDrops` is reported per system (mesh has no ACL links -> 0).\n"
        "- **Faithful baselines**: MtG/IPv6 use `RoutingMode::STATIC` (precomputed shortest "
        "path, no RREQ) matching MtG's static connection tree; Mesh floods on the "
        "advertising bearer with SAR (200 B -> 17x12 B segments) and a SIG-realistic 5% "
        "relay fraction (all-relay reported as a labelled stress point).\n",
        "\n## Head-to-head under media load (200 B)\n",
        "| Channel | System | Throughput (kbps) | PDR % (min) | p99 OWD (ms) | %<=150ms | RTC-ok seeds | Link-drops | Hops |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    for s in summary:
        if s["workload"] != "media":
            continue
        lines.append(
            f"| {s['channel']} | {s['label']} | {s['throughputKbps_mean']:.1f} +/- {s['throughputKbps_ci95']:.1f} "
            f"| {s['pdr_mean']:.1f} ({s['pdr_min']:.1f}) | {s['owdP99_mean']:.1f} +/- {s['owdP99_ci95']:.1f} "
            f"| {s['owdLe150GenPct_mean']:.1f} | {s['rtcSuccessSeeds']}/{s['seeds']} "
            f"| {s['linkDrops_mean']:.1f} | {s['avgHops_mean']:.1f} |"
        )
    calib = [s for s in summary if s["workload"] == "calib"]
    if calib:
        lines += [
            "\n## Native operating-point calibration (39 B, ~1 pkt/s)\n",
            "| Channel | System | Throughput (kbps) | PDR % | p99 OWD (ms) | Hops |",
            "|---|---|---|---|---|---|",
        ]
        for s in calib:
            lines.append(
                f"| {s['channel']} | {s['label']} | {s['throughputKbps_mean']:.2f} "
                f"| {s['pdr_mean']:.1f} | {s['owdP99_mean']:.1f} | {s['avgHops_mean']:.1f} |"
            )
    lines += [
        "\n## Caveats\n"
        "- The PHY error model is uncalibrated; the `lossy` channel is a sensitivity axis, "
        "not a calibrated RF result. Treat ideal-channel numbers as scheduler/queueing "
        "upper bounds.\n"
        "- Mesh security (NetKey/AppKey), friendship/LPN and GATT-proxy bearer are out of "
        "scope; this is a managed-flooding performance model.\n"
        "- MtG/IPv6 use AODV-family STATIC routing over the shared random topology, not "
        "RPL over their line/tree testbed; the calibration rows probe the native low-rate "
        "regime for a trend comparison.\n"
        f"- Validation defaults are small; rerun with `--seeds 1-10 --channels ideal,lossy "
        f"--sim-time 60` for the submission artifact.\n",
    ]
    (out_dir / "README.md").write_text("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", default="1-2")
    ap.add_argument("--channels", default="ideal", help="comma list: ideal,lossy")
    ap.add_argument("--sim-time", type=float, default=30.0)
    ap.add_argument("--workload", default="both", choices=["media", "calib", "both"])
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--configs", default="", help="comma list of slugs (default: all)")
    ap.add_argument("--out-dir", default="")
    args = ap.parse_args()

    seeds = parse_seeds(args.seeds)
    channels = [c.strip() for c in args.channels.split(",") if c.strip()]
    active_s = args.sim_time - STOP_MARGIN_S - DATA_START_S
    out_dir = Path(args.out_dir) if args.out_dir else (ROOT / "plots" / "full_baselines")
    out_dir.mkdir(parents=True, exist_ok=True)

    configs = []
    if args.workload in ("media", "both"):
        configs += media_configs()
    if args.workload in ("calib", "both"):
        configs += calib_configs()
    if args.configs:
        want = set(s.strip() for s in args.configs.split(","))
        configs = [c for c in configs if c["slug"] in want]

    jobs = [(c, s, ch) for c in configs for s in seeds for ch in channels]
    print(f"{len(jobs)} runs -> {out_dir}", flush=True)

    rows = []
    if args.jobs > 1:
        with ThreadPoolExecutor(max_workers=args.jobs) as ex:
            futs = [ex.submit(run_one, c, s, ch, out_dir, args.sim_time, active_s)
                    for (c, s, ch) in jobs]
            for f in futs:
                rows.append(f.result())
    else:
        for (c, s, ch) in jobs:
            rows.append(run_one(c, s, ch, out_dir, args.sim_time, active_s))

    detail_keys = ["channel", "slug", "family", "workload", "seed", "sent", "delivered",
                   "pdr", "appThroughputKbps", "owd", "owdP99", "owdMax",
                   "owdLe150GenPct", "rtcSuccess", "linkDrops", "avgHops"]
    write_csv(rows, out_dir / "full_baselines.csv", detail_keys)
    summary = summarize(rows)
    summ_keys = ["channel", "slug", "label", "family", "workload", "seeds",
                 "throughputKbps_mean", "throughputKbps_ci95", "pdr_mean", "pdr_ci95",
                 "pdr_min", "owdP99_mean", "owdP99_ci95", "deliverySeeds",
                 "rtcSuccessSeeds", "linkDrops_mean", "avgHops_mean", "owdLe150GenPct_mean"]
    write_csv(summary, out_dir / "full_baselines_summary.csv", summ_keys)
    write_readme(summary, out_dir, seeds, channels, args.sim_time)
    print(f"wrote {out_dir}/README.md, full_baselines.csv, full_baselines_summary.csv")


if __name__ == "__main__":
    main()
