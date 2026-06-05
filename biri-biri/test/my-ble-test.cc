#include "ns3/applications-module.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-link-manager.h"
#include "ns3/ble-net-device.h"
#include "ns3/core-module.h"
#include "ns3/header.h"
#include "ns3/mobility-module.h"
#include "ns3/netanim-module.h"
#include "ns3/network-module.h"
#include "ns3/packet-socket-address.h"
#include "ns3/packet-socket-factory.h"
#include "ns3/packet-socket-helper.h"
#include "ns3/socket.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <queue>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../src/protocol/AodvRouting.h"
#include "../src/protocol/RoutingEngine.h"
#include "../src/protocol/AodvNodeEngine.h"
#include "../src/protocol/FloodNodeEngine.h"
#include "../src/protocol/DsrNodeEngine.h"
#include "../src/mesh/BackpressureSource.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("MyBleTest");

// FloodHeader is now defined canonically in src/protocol/FloodRouting.h.
// The 26-byte wire format and public API are byte-identical to the
// legacy in-place definition this block replaced (the only difference
// was a more verbose Print() — debug-only, no simulation impact).
// Phase 3b prerequisite (2026-06-02): dedup unblocks BleNode.h's
// transitive include of FloodNodeEngine.h from suite.cc's translation
// unit.
#include "../src/protocol/FloodRouting.h"

static NodeContainer g_nodes;
static NetDeviceContainer g_bleDevices;
static std::vector<Ptr<Socket>> g_rxSockets;
// Key = (origin << 32) | seq — permanent per-node set; never purged so a node
// never re-forwards the same packet regardless of how late a duplicate arrives.
static std::vector<std::unordered_set<uint64_t>> g_seenCache;

static double g_simTime = 30.0;
static uint32_t g_packetSize = 200;
// GATT/ATT/L2CAP overhead per data packet (bytes).
// Real BLE NUS: L2CAP header(4) + ATT opcode(1) + ATT handle(2) = 7 bytes.
// Added to every data packet at the source to model upper-layer overhead.
// Set to 0 to disable (raw PacketSocket mode).
static uint32_t g_gattOverhead = 7;
static uint32_t g_nNodes = 20;
static uint16_t g_port = 5000;
static uint32_t g_ttl = 6;
static uint32_t g_srcNode = 0;
static uint32_t g_dstNode = UINT32_MAX;
static bool g_dstRelay = false;          // --dstRelay: allow destination to keep relaying
static uint32_t g_sourceSeq = 0;
static uint32_t g_rngRun = 1;
static uint32_t g_rngSeed = 1;
static double g_areaSize = 200.0;
static constexpr uint32_t g_maxTtl = 10; // Enforce maximum flood TTL of 10
static bool g_visualHeartbeat = true;
static AnimationInterface* g_anim = nullptr;
static uint32_t g_lastSourceFwdCount = 0;


static Time g_discoveryInterval = MilliSeconds(100); // adv 100 ms, scan interval 100 ms
static Time g_sourceInterval = MilliSeconds(100);    // 10 packets/s
static double g_srcIntervalMs = 100.0;
// (g_cacheWindow removed — seenCache is now a permanent set, no time expiry)
static Time g_linkTimeout = Seconds(3600); // Large supervision timeout — links should never time out during simulation.
// (Real BLE spec max is 32s; the simulator warns but accepts larger values.)
static double g_speedMin = 1;          // m/s — slow enough to stay in BLE radio range
static double g_speedMax = 5;          // m/s
static bool g_relayMove = true;          // if true, relay nodes move randomly
static double g_relayPause = 0.0;        // seconds pause between relay waypoints
static double g_relayStepMs = 100.0;     // relay movement update period in ms
static double g_relayWaypointMs = 1000.0; // choose a new waypoint every 1 second
static bool g_noLoss = false;            // --noLoss: disable PHY bit-error model
static bool g_traceFlood = false;        // --traceFlood: per-packet flood routing traces

// Hook set by FloodTest.h after BleNode is available.
// Called at the source node when AODV route discovery completes.
static std::function<void(uint32_t, uint32_t, const std::vector<uint32_t>&)>
    g_onRouteFound;

// --routing 0 = Flood (default), 1 = AODV, 2 = AOMDV, 3 = DSR
// RoutingMode, AppPktType, and AODV headers are defined in AodvRouting.h
static RoutingMode g_routingMode = RoutingMode::FLOOD;
static uint32_t g_routingModeArg = 0; // parsed from --routing
static int32_t g_traceNodeA = -1;     // optional per-node data trace
static int32_t g_traceNodeB = -1;     // optional per-node data trace

// Real-world BLE connection-event TX window: 3 ms.
// At 1 Mbps a 71-byte PDU takes ~600 µs TX + 150 µs T_IFS + ACK ≈ 1 ms
// round-trip; 3 ms gives >2 ms of margin and fits inside the 5 ms per-slot
// budget (slotStep = 24 units / 5 slots × 1.25 ms = 6 ms, so 3 ms < 6 ms
// guarantees non-overlapping connection events and a clean BLE ARQ).
static double g_txWindowMs = 3.0;

// Time (seconds) at which the source node starts sending data packets.
// Route discovery completes by ~1.5 s; use >= 2 s to ensure routes are
// stable before data flows, avoiding a flood of pending packets that
// overwhelms the routing layer immediately after the first RREP arrives.
static double g_dataStartTime = 3.0;

static bool
IsTraceNode(uint32_t nodeId)
{
    return (g_traceNodeA >= 0 && nodeId == static_cast<uint32_t>(g_traceNodeA)) ||
           (g_traceNodeB >= 0 && nodeId == static_cast<uint32_t>(g_traceNodeB));
}

// First byte of every non-Flood packet — tells the receiver how to parse it.
// (AppPktType enum and all AODV header classes are defined in AodvRouting.h)


// ============================================================
//  L2CAP-style LL fragmentation header  (BLE spec Vol 3, Part A §7)
//
//  Real BLE 5.0 breaks large SDUs (up to 517 B ATT MTU) into multiple
//  LL PDUs using L2CAP fragmentation (BL2CAP Continuation PDUs, MD bit).
//  This header is prepended to every fragment payload when
//  g_llFragPayload > 0, letting the destination reassemble complete SDUs.
//
//  Wire format (6 bytes):
//    origSeq   [4 B] – original SDU sequence number from source
//    total     [1 B] – number of fragments this SDU was split into
//    idx       [1 B] – this fragment's 0-based index
// ============================================================
class FragHeader : public Header {
public:
    uint32_t m_origSeq{0};
    uint8_t  m_total{1};
    uint8_t  m_idx{0};

    static TypeId GetTypeId() {
        static TypeId tid = TypeId("FragHeader")
            .SetParent<Header>().AddConstructor<FragHeader>();
        return tid;
    }
    TypeId  GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize()  const override { return 6; }
    void Serialize(Buffer::Iterator it) const override {
        it.WriteHtonU32(m_origSeq);
        it.WriteU8(m_total);
        it.WriteU8(m_idx);
    }
    uint32_t Deserialize(Buffer::Iterator it) override {
        m_origSeq = it.ReadNtohU32();
        m_total   = it.ReadU8();
        m_idx     = it.ReadU8();
        return 6;
    }
    void Print(std::ostream& os) const override {
        os << "frag " << (int)m_idx << "/" << (int)m_total
           << " origSeq=" << m_origSeq;
    }
};

// g_llFragPayload: max app payload bytes per LL PDU when L2CAP fragmentation
// is enabled.  0 = disabled (legacy, one full packet per LL PDU).
// Compute per-suite as: floor((txWindow_us - T_IFS_us - ACK_tx_us) / 2) - 34
//   where 34 = BleMacHeader(8) + AodvDataHeader(26) + FragHeader(6) overhead.
static uint32_t g_llFragPayload = 0;

// g_sduSentCount: counts logical SDUs sent (denominator for PDR when
// fragmented, since g_sourceSeq counts individual fragments).
static uint32_t g_sduSentCount = 0;

// Fragment reassembly state per destination node.
// Key: (src << 32) | origSeq.  Cleared when all fragments arrive.
struct FragState {
    uint32_t total{0};    // expected fragment count
    uint32_t rxed{0};     // fragments received so far
    uint32_t srcTxUs{0};  // E2E OWD start time (from first fragment's header)
    uint8_t  hops{0};     // hop count (from first fragment)
};
static std::vector<std::map<uint64_t, FragState>> g_fragBuf;

// ============================================================
//  AODV data structures (defined in AodvRouting.h)
//
// PHASE 4g STATUS: the per-node engine (g_engines[i]->m_routingEngine)
// owns the live AODV/AOMDV state after 4cd. The legacy g_aodv*/g_aomdv*
// vectors below are kept ONLY for external consumers that the
// routing-engine refactor hasn't reached yet:
//   - SuiteHelpers.h (.resize/.assign init writes at lines 41+50) and
//     FloodTest.h (line 85) feed g_aodvTable/g_aomdvTable inside the
//     suite.cc cluster's `useLegacyDispatch=true` path. The cluster
//     consumes my-ble-test.cc as `ble-common.h` (symlink) and runs the
//     legacy free functions below.
//   - routing_comparison.cc has its OWN separate s_engine (an N-node
//     legacy AodvEngine instance for ZRP/Cluster substrate) and is NOT
//     a consumer of these tables.
// Deletable when SuiteHelpers.h + FloodTest.h migrate to per-node
// engines (Phase 6 ZRP/Cluster engine extraction is unrelated to that
// migration — separate prerequisite).
// AODV/AOMDV free functions below (HandleAodv*, AodvSend, AodvSendRreq,
// AomdvSelectNextHop, etc.) are reached via legacy dispatch in
// suite.cc TU's BleNode::OnReceive when useLegacyDispatch=true. Note:
// `AodvSendRreq` (and a few siblings) ALSO have routing_comparison.cc
// as a real caller (its setup-path discovery trigger lives there); the
// FUNCTIONS survive that consumer even after the suite cluster migrates.
// my-ble-test.cc's own HandleReceive at line 3042 dispatches AODV via
// the per-node engine (4cd), so those calls don't enter this block in
// the standalone binary. Full delete of the table state deferred to
// the SuiteHelpers.h + FloodTest.h migration.
// ============================================================
// Local aliases for the constants from AodvRouting.h
static constexpr uint32_t AODV_ROUTE_TIMEOUT_MS    = AodvConst::ROUTE_TIMEOUT_MS;
static constexpr uint32_t AODV_DISCOVERY_TIMEOUT_MS = AodvConst::DISCOVERY_TIMEOUT_MS;
static constexpr uint32_t AODV_RREQ_RETRIES         = AodvConst::RREQ_RETRIES;
static constexpr uint32_t AODV_RETRY_INTERVAL_MS    = AodvConst::RETRY_INTERVAL_MS;
static constexpr uint32_t AODV_MAX_PENDING           = AodvConst::MAX_PENDING;
static constexpr uint32_t AODV_RREQ_JITTER_MAX_MS   = AodvConst::RREQ_JITTER_MAX_MS;

// Per-node route tables: g_aodvTable[nodeId][dstNode] = AodvRoute
static std::vector<std::unordered_map<uint32_t, AodvRoute>> g_aodvTable;

// Phase 4 — per-node routing engine, one entry per node. Same parallel-array
// pattern as g_aodvTable. Populated in 4b after g_nNodes is known and the
// BLE device/socket setup has run; the legacy g_aodvTable / g_aomdvTable
// vectors are dropped in 4g once the per-node engine fully owns the state.
static std::vector<std::unique_ptr<RoutingEngine>> g_engines;
// Per-node own sequence number (incremented when originating RREP or on send)
static std::vector<uint32_t> g_aodvOwnSeq;
// Per-node RREQ ID counter
static std::vector<uint32_t> g_aodvRreqId;
// Seen-RREQ cache: (src<<32)|rreqId
static std::vector<std::unordered_set<uint64_t>> g_aodvRreqSeen;
// Pending data waiting for route: nodeId -> queue of (payload, dst, seq, srcTxUs, expiry)
// (PendingPkt struct defined in AodvRouting.h)
static std::vector<std::vector<PendingPkt>> g_aodvPending;
// Seen-RREP cache to prevent re-forwarding a RREP. Key = (src<<32)|dst.
static std::vector<std::unordered_set<uint64_t>> g_aodvRrepSeen;
// Nodes currently doing route discovery to dst (avoids duplicate RREQs)
static std::vector<std::unordered_set<uint32_t>> g_aodvSearching;
// Remaining RREQ retries per (nodeId -> dstNode -> retriesLeft)
static std::vector<std::unordered_map<uint32_t, uint32_t>> g_aodvRreqRetries;
// dsts that already have a rate-limited pending-flush scheduled (avoids double-scheduling)
static std::vector<std::unordered_set<uint32_t>> g_aodvFlushScheduled;

// ============================================================
//  AOMDV data structures (mode 2) — AomdvRoute defined in AodvRouting.h
// ============================================================
// Per-node multipath table: dst -> list of candidate next-hops.
static std::vector<std::unordered_map<uint32_t, std::vector<AomdvRoute>>> g_aomdvTable;
// Seen-RREP cache for AOMDV (allows multiple paths, dedups exact duplicates).
static std::vector<std::unordered_set<uint64_t>> g_aomdvRrepSeen;
// Per-node pinned primary next-hop for each destination (use shortest until break).
static std::vector<std::unordered_map<uint32_t, uint32_t>> g_aomdvPrimaryNextHop;

// ============================================================
//  DSR data structures (mode 3)
// ============================================================
// DSR (Dynamic Source Routing): the full path is embedded in every packet.
// Max path length = 8 hops (fixed-size headers, avoids variable serialization).
static constexpr uint8_t  DSR_MAX_HOPS           = 16;
static constexpr uint32_t DSR_ROUTE_TIMEOUT_MS   = 30000;
static constexpr uint32_t DSR_RETRY_INTERVAL_MS  = 15000;
static constexpr uint32_t DSR_RREQ_RETRIES       = 3;
static constexpr uint32_t DSR_MAX_PENDING        = 10;
static constexpr uint32_t DSR_RREQ_JITTER_MAX_MS = 240;

struct DsrRoute {
    uint8_t  pathLen = 0;
    uint32_t path[DSR_MAX_HOPS] = {};  // full src→dst node sequence
    bool     valid  = false;
    Time     expiry;
};
static std::vector<std::unordered_map<uint32_t, DsrRoute>>    g_dsrRouteCache;
static std::vector<std::unordered_set<uint64_t>>               g_dsrRreqSeen;
static std::vector<std::unordered_set<uint64_t>>               g_dsrRrepSeen;
static std::vector<std::vector<PendingPkt>>                    g_dsrPending;
static std::vector<std::unordered_map<uint32_t, uint32_t>>    g_dsrRreqId;
static std::vector<std::unordered_map<uint32_t, uint32_t>>    g_dsrRreqRetries;
static std::vector<std::unordered_set<uint32_t>>               g_dsrSearching;
static std::vector<std::unordered_set<uint32_t>>               g_dsrFlushScheduled;

// ---- DSR Route Request (type + rreqId + src + dst + prevHop + hopCount + path[8])
// Serialized: 1+4+4+4+4+1+8*4 = 50 bytes
class DsrRreqHeader : public Header
{
  public:
    DsrRreqHeader() : m_rreqId(0), m_src(0), m_dst(0), m_prevHop(0), m_hopCount(0)
    { std::fill(m_path, m_path + DSR_MAX_HOPS, UINT32_MAX); }
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("DsrRreqHeader").SetParent<Header>().AddConstructor<DsrRreqHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 1+4+4+4+4+1+DSR_MAX_HOPS*4; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_DSR_RREQ);
        i.WriteHtonU32(m_rreqId);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_prevHop);
        i.WriteU8(m_hopCount);
        for (int k = 0; k < DSR_MAX_HOPS; k++) i.WriteHtonU32(m_path[k]);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8(); // type byte
        m_rreqId   = i.ReadNtohU32();
        m_src      = i.ReadNtohU32();
        m_dst      = i.ReadNtohU32();
        m_prevHop  = i.ReadNtohU32();
        m_hopCount = i.ReadU8();
        for (int k = 0; k < DSR_MAX_HOPS; k++) m_path[k] = i.ReadNtohU32();
        return GetSerializedSize();
    }
    void Print(std::ostream& os) const override {
        os << "DSR-RREQ src=" << m_src << " dst=" << m_dst << " hops=" << (int)m_hopCount;
    }
    uint32_t m_rreqId, m_src, m_dst, m_prevHop;
    uint8_t  m_hopCount;
    uint32_t m_path[DSR_MAX_HOPS];
};

// ---- DSR Route Reply (type + src + dst + prevHop + pathLen + path[8])
// Serialized: 1+4+4+4+1+8*4 = 46 bytes
class DsrRrepHeader : public Header
{
  public:
    DsrRrepHeader() : m_src(0), m_dst(0), m_prevHop(0), m_pathLen(0)
    { std::fill(m_path, m_path + DSR_MAX_HOPS, UINT32_MAX); }
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("DsrRrepHeader").SetParent<Header>().AddConstructor<DsrRrepHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 1+4+4+4+1+DSR_MAX_HOPS*4; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_DSR_RREP);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_prevHop);
        i.WriteU8(m_pathLen);
        for (int k = 0; k < DSR_MAX_HOPS; k++) i.WriteHtonU32(m_path[k]);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8();
        m_src     = i.ReadNtohU32();
        m_dst     = i.ReadNtohU32();
        m_prevHop = i.ReadNtohU32();
        m_pathLen = i.ReadU8();
        for (int k = 0; k < DSR_MAX_HOPS; k++) m_path[k] = i.ReadNtohU32();
        return GetSerializedSize();
    }
    void Print(std::ostream& os) const override {
        os << "DSR-RREP src=" << m_src << " dst=" << m_dst << " pathLen=" << (int)m_pathLen;
    }
    uint32_t m_src, m_dst, m_prevHop;
    uint8_t  m_pathLen;
    uint32_t m_path[DSR_MAX_HOPS];
};

// ---- DSR Data (type + src + dst + seq + srcTxUs + pathLen + nextHopIdx + path[8])
// Serialized: 1+4+4+4+4+1+1+8*4 = 51 bytes
class DsrDataHeader : public Header
{
  public:
    DsrDataHeader() : m_src(0), m_dst(0), m_seq(0), m_srcTxUs(0),
                      m_pathLen(0), m_nextHopIdx(0)
    { std::fill(m_path, m_path + DSR_MAX_HOPS, UINT32_MAX); }
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("DsrDataHeader").SetParent<Header>().AddConstructor<DsrDataHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 1+4+4+4+4+1+1+DSR_MAX_HOPS*4; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_DSR_DATA);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_seq);
        i.WriteHtonU32(m_srcTxUs);
        i.WriteU8(m_pathLen);
        i.WriteU8(m_nextHopIdx);
        for (int k = 0; k < DSR_MAX_HOPS; k++) i.WriteHtonU32(m_path[k]);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8();
        m_src        = i.ReadNtohU32();
        m_dst        = i.ReadNtohU32();
        m_seq        = i.ReadNtohU32();
        m_srcTxUs    = i.ReadNtohU32();
        m_pathLen    = i.ReadU8();
        m_nextHopIdx = i.ReadU8();
        for (int k = 0; k < DSR_MAX_HOPS; k++) m_path[k] = i.ReadNtohU32();
        return GetSerializedSize();
    }
    void Print(std::ostream& os) const override {
        os << "DSR-DATA src=" << m_src << " dst=" << m_dst << " seq=" << m_seq
           << " hop=" << (int)m_nextHopIdx << "/" << (int)m_pathLen;
    }
    uint32_t m_src, m_dst, m_seq, m_srcTxUs;
    uint8_t  m_pathLen, m_nextHopIdx;
    uint32_t m_path[DSR_MAX_HOPS];
};

// ============================================================
//  CIS path upgrade state  (--biri-biri)
// ============================================================
// When enabled, the discovered AODV/AOMDV routing path is upgraded to use
// a shorter Connected Isochronous Stream (CIS) ISO interval.  Each hop on
// the path fires its CE on-demand (triggered forwarding) rather than
// waiting up to CI/2 for the next scheduled connection event, reducing
// per-hop latency from ~CI/2 ≈ 15 ms to the CE round-trip ≈ 1 ms.
static bool   g_biriBiri      = false;   // --biri-biri: enable CIS on route
static bool   g_superframe    = false;   // --superframe: enable superframe scheduling
static bool   g_saturate      = false;   // --saturate: credit-based backpressure source
static uint32_t g_creditLimit = 6;       // --credits: queue credit limit
static BackpressureSource g_bpSource;

// One CisHop per directed hop (fromNode → toNode) on the active route.
struct CisHop {
    Ptr<BleLinkManager> masterLm;          // MASTER LM for this link
    Ptr<BleLinkManager> slaveLm;           // SLAVE  LM for this link
    Ptr<BleBBManager>   cigBbm;            // BBM that owns the CIG scheduler
    Time                anchorOffset;      // sub-event offset within ISO_Interval
};
static std::unordered_map<uint64_t, CisHop> g_cisPath;

// CI multiplier applied to background GATT links of path nodes after CIS
// path formation.  A value of 2 doubles those links' CI from 30 ms to
// 60 ms, halving their radio-time share and freeing slots for the CIS path.
// Set to 1 to disable background slowdown.
static double   g_cisBgCiMult     = 2.0;
static uint64_t g_cisBgPrimeSlots = 0;  // actual prime-slot count chosen for BG CI

// Symmetric link keys (min<<32|max) of background links whose CI has been
// increased, used to avoid double-processing shared edges.
static std::unordered_set<uint64_t> g_cisSlowedLinks;

// ============================================================
//  Capacity Load Metric (CLM) — Biribiri CA-AOMDV
// ============================================================
// When g_clmMax > 0, an AOMDV relay node that is already forwarding
// g_clmMax distinct (src,dst) data flows will DROP any incoming RREQ
// for a NEW flow, forcing the requesting source to find an alternate path.
// Active flows are tracked per-node as a set of (src<<32|dst) keys.
static uint32_t g_clmMax = 0; // 0 = disabled
static std::vector<std::set<uint64_t>> g_nodeActiveFlows; // per-node active flow set

static inline uint64_t
CisHopKey(uint32_t from, uint32_t to)
{
    return (static_cast<uint64_t>(from) << 32) | static_cast<uint64_t>(to);
}

static uint32_t g_maxPeers = 5;
static double g_linkRange = 50.0;
// Fix C: default raised from 8 (10ms) to 64 (80ms).
// Real-world BLE connection interval: 24 units × 1.25 ms = 30 ms.
// This is a standard peripheral value in the valid range 6–3200 units
// (7.5 ms–4 s).  With ≤5 peers per node, each connection gets a dedicated
// 5 ms slot (slotStep = floor(30 000 µs / 5 / 1250) × 1250 = 5000 µs),
// leaving a ≥2 ms guard gap — above the BLE spec 1.25 ms minimum.
static uint32_t g_nbConnInterval = 80;
static uint32_t g_postRouteCiUnits = 0;  // 0 = disabled; >0 = highway CI (1.25ms units)
// Hook set by FloodTest.h: called when a CI-reduce packet arrives at a relay.
static std::function<void(uint32_t nodeId, uint32_t prevHop, uint32_t newCiUnits)>
    g_onCiReduce;
// Per-node set of already-assigned TX-window offset slots.
// Used by TryCreateDynamicLinks to avoid assigning the same slot to two
// connections on the same node (which would cause a permanent skip cascade).
static std::vector<std::set<uint32_t>> g_nodeUsedSlots;
// Maps (min_node, max_node) -> TX-window slot, for cleanup when links are dropped.
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_linkSlotMap;

static uint32_t g_txCount = 0;
static uint32_t g_rxCount = 0;
static uint32_t g_linkCreateCount = 0;
static std::vector<uint32_t> g_nodeLinkCreateCount;
static std::vector<uint32_t> g_nodeLastPeerCount;

static std::vector<uint32_t> g_nodeRecvCount;
static std::vector<uint32_t> g_nodeDupDropCount;
static std::vector<uint32_t> g_nodeTtlDropCount;
static std::vector<uint32_t> g_nodeFwdCount;
static std::vector<uint32_t> g_nodeSendFailCount;

// ============================================================
//  App-layer relay TX buffer
//
//  Mirrors real BLE L2CAP Credit-Based Flow Control:
//    - If the BLE LM queue is full / no connection event is open the
//      socket returns a negative sent value.
//    - The packet is enqueued here and retried after one BLE connection
//      interval (g_nbConnInterval * 1.25 ms, typically 80 ms).
//    - After RELAY_MAX_RETRIES failures the entry is silently dropped,
//      matching the BLE spec limit on PDU retransmissions (max-7).
// ============================================================
static constexpr int RELAY_MAX_RETRIES = 7;

struct RelayEntry
{
    Ptr<Packet> pkt;
    uint32_t    fromNode;
    uint32_t    toNode;
    int         retriesLeft;
};

static std::vector<std::deque<RelayEntry>> g_relayBuffer;     // [fromNode]
static std::vector<bool>                  g_relayDrainPending; // drain event inflight?
static std::vector<uint32_t>              g_nodeRelayDrop;    // stat: entries dropped

static void DrainRelayBuffer(uint32_t fromNode); // forward declaration

// End-to-end path metrics (computed from packets first-received at dst).
static uint64_t g_dstDeliveredCount = 0;
static uint64_t g_dstLatencySumUs = 0;
static uint64_t g_dstHopSum = 0;
static uint64_t g_hopDelayCount = 0;
static uint64_t g_hopDelaySumUs = 0;
static uint64_t g_hopDelayMinUs = std::numeric_limits<uint64_t>::max();
static bool     g_debugVerbose  = false; // set true by --debug=verbose

// Optional per-packet delivery hook for multi-stream test suites.
// Called whenever a new (non-duplicate) data packet is delivered to g_dstNode.
// Args: nodeId, payload size (bytes, after routing header strip), OWD (µs).
// Set by ble-suite-rtc.cc; nullptr by default (no-op).
// Phase 4: signature grew to (nodeId, pktSize, owdUs, hops) to mirror
// SimContext::perPktDeliveryHook so the engine.onDelivery hook can pass
// hops through unchanged.
static std::function<void(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs,
                          uint8_t hops)>
    g_perPktDeliveryHook;

// Network setup time: time of last BLE link creation (µs since sim start).
static uint64_t g_lastLinkCreateTimeUs = 0;
// Network convergence time: time of first data delivery at dst (µs since sim start).
static uint64_t g_firstDeliveryTimeUs  = 0;

// === BLE MAC-level diagnostic counters ===
// These count events at the BLE link-layer, below the flood application.
// ble_tx   : packets handed to the BLE link-layer PHY for transmission
// ble_txDrp: packets dropped because the BLE device queue was full
// ble_rx   : unicast packets successfully received at the BLE link-layer
// ble_rxErr: packets that arrived with too high BER (bit errors)
// txWinSkip: TX windows that were skipped because the shared PHY was busy
//            (a high skip count means heavy PHY contention among links)
static std::vector<uint32_t> g_nodeBleMacTx;
static std::vector<uint32_t> g_nodeBleMacTxDrop;
static std::vector<uint32_t> g_nodeBleMacRx;
static std::vector<uint32_t> g_nodeBleMacRxErr;
static std::vector<uint32_t> g_nodeTxWinSkip;

// Relay waypoint motion state: every relay chooses a new waypoint every
// g_relayWaypointMs and moves toward it every g_relayStepMs.
static std::vector<bool> g_isRelayNode;
static std::vector<Vector> g_relayWaypoint;
static std::vector<double> g_relaySpeed;
static std::vector<Time> g_relayNextWaypoint;
static Ptr<UniformRandomVariable> g_relayCoordRv;
static Ptr<UniformRandomVariable> g_relaySpeedRv;

static uint32_t CountPeers(uint32_t nodeId);

static Vector
SampleRelayWaypoint()
{
    return Vector(g_relayCoordRv->GetValue(0.0, g_areaSize),
                  g_relayCoordRv->GetValue(0.0, g_areaSize),
                  0.0);
}

static void
RelayMoveStep()
{
    if (!g_relayMove)
    {
        return;
    }

    const Time now = Simulator::Now();
    const double stepSeconds = g_relayStepMs / 1000.0;

    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (i >= g_isRelayNode.size() || !g_isRelayNode[i])
        {
            continue;
        }

        if (now.GetNanoSeconds() >= g_relayNextWaypoint[i].GetNanoSeconds())
        {
            g_relayWaypoint[i] = SampleRelayWaypoint();
            g_relaySpeed[i] = g_relaySpeedRv->GetValue(g_speedMin, g_speedMax);
            g_relayNextWaypoint[i] = now + MilliSeconds(g_relayWaypointMs);
        }

        Ptr<MobilityModel> mob = g_nodes.Get(i)->GetObject<MobilityModel>();
        Vector cur = mob->GetPosition();
        Vector dst = g_relayWaypoint[i];
        double dx = dst.x - cur.x;
        double dy = dst.y - cur.y;
        double dist = std::sqrt(dx * dx + dy * dy);
        if (dist < 1e-9)
        {
            continue;
        }

        double step = g_relaySpeed[i] * stepSeconds;
        Vector next;
        if (step >= dist)
        {
            next = dst;
        }
        else
        {
            double scale = step / dist;
            next = Vector(cur.x + dx * scale, cur.y + dy * scale, 0.0);
        }
        mob->SetPosition(next);
    }

    if (now.GetSeconds() + (g_relayStepMs / 1000.0) < g_simTime)
    {
        Simulator::Schedule(MilliSeconds(g_relayStepMs), &RelayMoveStep);
    }
}

static void
InitRelayWaypointMotion()
{
    if (!g_relayMove)
    {
        return;
    }

    g_isRelayNode.assign(g_nNodes, false);
    g_relayWaypoint.assign(g_nNodes, Vector(0.0, 0.0, 0.0));
    g_relaySpeed.assign(g_nNodes, 0.0);
    g_relayNextWaypoint.assign(g_nNodes, Seconds(0));
    g_relayCoordRv = CreateObject<UniformRandomVariable>();
    g_relaySpeedRv = CreateObject<UniformRandomVariable>();

    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (i == g_srcNode || i == g_dstNode)
        {
            continue;
        }
        g_isRelayNode[i] = true;
        g_relayWaypoint[i] = SampleRelayWaypoint();
        g_relaySpeed[i] = g_relaySpeedRv->GetValue(g_speedMin, g_speedMax);
        g_relayNextWaypoint[i] = Simulator::Now() + MilliSeconds(g_relayWaypointMs);
    }

    Simulator::Schedule(MilliSeconds(g_relayStepMs), &RelayMoveStep);
}

static void
TraceFloodEvent(const std::string& msg)
{
    if (!g_traceFlood)
    {
        return;
    }
    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] flood-trace "
              << msg << std::endl;
}

static void
RestoreSourceColor()
{
    if (!g_anim)
    {
        return;
    }
    g_anim->UpdateNodeColor(g_nodes.Get(g_srcNode), 0, 0, 255);
}

static void
PulseSourceHeartbeat()
{
    if (!g_visualHeartbeat || !g_anim)
    {
        return;
    }
    if (Simulator::Now().GetSeconds() >= g_simTime)
    {
        return;
    }

    uint32_t currentFwd = g_nodeFwdCount[g_srcNode];
    uint32_t deltaFwd = currentFwd - g_lastSourceFwdCount;
    g_lastSourceFwdCount = currentFwd;

    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] src-heartbeat"
              << " node=" << g_srcNode
              << " newFwd=" << deltaFwd
              << " totalFwd=" << currentFwd
              << std::endl;

    if (deltaFwd > 0)
    {
        g_anim->UpdateNodeColor(g_nodes.Get(g_srcNode), 255, 64, 64);
    }
    else
    {
        g_anim->UpdateNodeColor(g_nodes.Get(g_srcNode), 180, 180, 180);
    }
    Simulator::Schedule(MilliSeconds(150), &RestoreSourceColor);
    Simulator::Schedule(Seconds(1.0), &PulseSourceHeartbeat);
}

static void
PrintConnectionStats()
{
    if (Simulator::Now().GetSeconds() >= g_simTime)
    {
        return;
    }
    if (!g_debugVerbose) {
        Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
        return;
    }

    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] conn-stats";
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        uint32_t peers = CountPeers(i);
        std::cout << " N" << i << "(p=" << peers << ",new=" << g_nodeLinkCreateCount[i] << ")";
    }
    std::cout << std::endl;

    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
}

static void
PrintFloodStats()
{
    if (Simulator::Now().GetSeconds() >= g_simTime)
    {
        return;
    }
    if (!g_debugVerbose) {
        Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
        return;
    }

    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] flood-stats";
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        std::cout << " N" << i << "(rx=" << g_nodeRecvCount[i]
                  << ",dup=" << g_nodeDupDropCount[i]
                  << ",ttl=" << g_nodeTtlDropCount[i]
                  << ",fwd=" << g_nodeFwdCount[i]
                  << ",sf=" << g_nodeSendFailCount[i]
                  << ",rbuf=" << g_relayBuffer[i].size()
                  << ",rdrp=" << g_nodeRelayDrop[i] << ")";
    }
    std::cout << std::endl;

    Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
}

// -----------------------------------------------------------------------
// BLE MAC-layer trace callbacks
// -----------------------------------------------------------------------

static void
OnBleMacTx(uint32_t nodeId, Ptr<const Packet> /*p*/)
{
    g_nodeBleMacTx[nodeId]++;
}

static void
OnBleMacTxDrop(uint32_t nodeId, Ptr<const Packet> p)
{
    g_nodeBleMacTxDrop[nodeId]++;
    if (g_debugVerbose) {
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] BLE-TXDROP"
                  << " N" << nodeId
                  << " pktSz=" << p->GetSize()
                  << std::endl;
    }
}

static void
OnBleMacRx(uint32_t nodeId, Ptr<const Packet> /*p*/)
{
    g_nodeBleMacRx[nodeId]++;
}

static void
OnBleMacRxErr(uint32_t nodeId, Ptr<const Packet> /*p*/)
{
    g_nodeBleMacRxErr[nodeId]++;
}

static void
OnBleTxWinSkip(uint32_t nodeId, Ptr<const BleNetDevice> /*dev*/)
{
    g_nodeTxWinSkip[nodeId]++;
}

// Periodic print of BLE MAC statistics.
// Key things to watch:
//   skp  - if this climbs steeply, the single PHY is being shared among too
//          many concurrent connection intervals (PHY contention).  Each skipped
//          window means a connection event was missed, which can delay or lose
//          in-flight packets at the ARQ level.
//   mdrp - any non-zero value means the 100-packet BLE device queue overflowed;
//          those packets are permanently gone and cannot be retransmitted.
//   mrx  - BLE-layer deliveries.  Nodes whose mrx is stuck at a low value
//          are not receiving from their peers despite the link being "up".
static void
PrintBleStats()
{
    if (Simulator::Now().GetSeconds() >= g_simTime)
    {
        return;
    }
    if (!g_debugVerbose) {
        Simulator::Schedule(Seconds(1.0), &PrintBleStats);
        return;
    }

    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] ble-mac-stats";
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        std::cout << " N" << i
                  << "(mtx=" << g_nodeBleMacTx[i]
                  << ",mdrp=" << g_nodeBleMacTxDrop[i]
                  << ",mrx=" << g_nodeBleMacRx[i]
                  << ",merr=" << g_nodeBleMacRxErr[i]
                  << ",skp=" << g_nodeTxWinSkip[i]
                  << ")";
    }
    std::cout << std::endl;

    Simulator::Schedule(Seconds(1.0), &PrintBleStats);
}

// Connect trace sources on every BLE device.
// Must be called after g_bleDevices is populated.
static void
SetupBleTraces()
{
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        Ptr<BleNetDevice> dev = DynamicCast<BleNetDevice>(g_bleDevices.Get(i));
        if (!dev)
        {
            continue;
        }
        dev->TraceConnectWithoutContext(
            "MacTx", MakeBoundCallback(&OnBleMacTx, i));
        dev->TraceConnectWithoutContext(
            "MacTxDrop", MakeBoundCallback(&OnBleMacTxDrop, i));
        dev->TraceConnectWithoutContext(
            "MacRx", MakeBoundCallback(&OnBleMacRx, i));
        dev->TraceConnectWithoutContext(
            "MacRxError", MakeBoundCallback(&OnBleMacRxErr, i));
        dev->TraceConnectWithoutContext(
            "TXWindowSkipped", MakeBoundCallback(&OnBleTxWinSkip, i));
    }
}

static Ptr<BleNetDevice>
GetBleDevice(uint32_t nodeId)
{
    return DynamicCast<BleNetDevice>(g_bleDevices.Get(nodeId));
}

static uint32_t
CountPeers(uint32_t nodeId)
{
    Ptr<BleNetDevice> me = GetBleDevice(nodeId);
    if (!me)
    {
        return 0;
    }
    Ptr<BleBBManager> bbm = me->GetBBManager();
    uint32_t count = 0;
    for (uint32_t other = 0; other < g_nNodes; ++other)
    {
        if (other == nodeId)
        {
            continue;
        }
        Mac16Address otherAddr = Mac16Address::ConvertFrom(g_bleDevices.Get(other)->GetAddress());
        if (bbm->LinkExists(otherAddr))
        {
            count++;
        }
    }
    return count;
}

static std::vector<uint32_t>
GetConnectedPeers(uint32_t nodeId)
{
    std::vector<uint32_t> peers;
    Ptr<BleNetDevice> me = GetBleDevice(nodeId);
    if (!me)
    {
        return peers;
    }
    Ptr<BleBBManager> bbm = me->GetBBManager();

    for (uint32_t other = 0; other < g_nNodes; ++other)
    {
        if (other == nodeId)
        {
            continue;
        }
        Mac16Address otherAddr = Mac16Address::ConvertFrom(g_bleDevices.Get(other)->GetAddress());
        if (bbm->LinkExists(otherAddr))
        {
            peers.push_back(other);
        }
    }
    return peers;
}

static bool
IsConnectedPeer(uint32_t nodeId, uint32_t peerId)
{
    if (peerId >= g_nNodes)
    {
        return false;
    }
    const auto peers = GetConnectedPeers(nodeId);
    return std::find(peers.begin(), peers.end(), peerId) != peers.end();
}

static void
TryCreateDynamicLinks()
{
    if (Simulator::Now().GetSeconds() >= g_simTime)
    {
        return;
    }

    // Fix B: Collect ALL in-range, unconnected pairs and sort them by their
    // combined current degree (ascending) before creating links.  The original
    // greedy O(i < j) loop fills low-index nodes to maxPeers first, leaving
    // higher-index nodes isolated.  By prioritising low-degree pairs, every
    // node in the area gets connections before any single node saturates.
    struct Candidate
    {
        uint32_t i, j;
        double dist;
        uint32_t degreeSum;
    };
    std::vector<Candidate> candidates;

    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        Ptr<MobilityModel> mi = g_nodes.Get(i)->GetObject<MobilityModel>();
        for (uint32_t j = i + 1; j < g_nNodes; ++j)
        {
            Ptr<MobilityModel> mj = g_nodes.Get(j)->GetObject<MobilityModel>();
            double dist = mi->GetDistanceFrom(mj);
            if (dist > g_linkRange)
            {
                continue;
            }
            Ptr<BleBBManager> bbmI = GetBleDevice(i)->GetBBManager();
            Mac16Address addrJ =
                Mac16Address::ConvertFrom(g_bleDevices.Get(j)->GetAddress());
            if (bbmI->LinkExists(addrJ))
            {
                continue; // link already exists
            }
            candidates.push_back({i, j, dist, CountPeers(i) + CountPeers(j)});
        }
    }

    // Sort candidates: most under-connected pairs first
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) {
                  return a.degreeSum < b.degreeSum;
              });

    // Track how many in-range neighbours each node has (for node-state printing)
    std::vector<uint32_t> inRange(g_nNodes, 0);
    for (auto& c : candidates)
    {
        inRange[c.i]++;
        inRange[c.j]++;
    }
    // Nodes that already have links also count as having in-range neighbours
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (inRange[i] == 0)
        {
            // Check if this node has any in-range nodes at all (already linked)
            Ptr<MobilityModel> mi = g_nodes.Get(i)->GetObject<MobilityModel>();
            for (uint32_t j = 0; j < g_nNodes; ++j)
            {
                if (j == i) continue;
                double d = mi->GetDistanceFrom(g_nodes.Get(j)->GetObject<MobilityModel>());
                if (d <= g_linkRange) { inRange[i]++; }
            }
        }
    }

    // Fix A: ensure each of the g_maxPeers connections at any node gets its
    // OWN slot so no two connection events share a TX window (PHY contention).
    // With g_nbConnInterval/5 = 24/5 = 4 slots but g_maxPeers = 5, the 5th
    // connection at any full-mesh relay ALWAYS collides → its StartTransmitWindow
    // fires while BBM.activeLM != nullptr → the window is skipped → slave never
    // ACKs → ARQ deadlock.  Using g_maxPeers slots guarantees that as long as a
    // node has ≤ g_maxPeers connections there is always one free slot at both
    // endpoints.  slotStep = floor(ci_us / (maxPeers+1) / 1250) × 1250 µs; the
    // NS_ASSERT below confirms slotStep > g_txWindowMs for the actual values.
    // We use g_maxPeers+1 slots (Vizing's theorem: any graph with max degree Δ
    // can be edge-coloured with Δ+1 colours, so greedy ALWAYS finds a free
    // slot and never falls back to the collision path).  With g_maxPeers=5 and
    // ci=30ms: slotStep = floor(30000/6/1250)*1250 = 5000 µs > 3000 µs ✓.
    const uint32_t maxOffsetSlots =
        (g_maxPeers > 0) ? static_cast<uint32_t>(g_maxPeers + 1) : 2u;

    for (auto& cand : candidates)
    {
        uint32_t i = cand.i, j = cand.j;

        // Re-check: link might have been created by an earlier iteration in
        // this same call (e.g., when (i,j) and (j,k) both tried to use j).
        Ptr<BleBBManager> bbmI = GetBleDevice(i)->GetBBManager();
        Mac16Address addrJ =
            Mac16Address::ConvertFrom(g_bleDevices.Get(j)->GetAddress());
        if (bbmI->LinkExists(addrJ))
        {
            continue;
        }
        if (CountPeers(i) >= g_maxPeers || CountPeers(j) >= g_maxPeers)
        {
            continue;
        }

        Ptr<BleBBManager> bbmJ = GetBleDevice(j)->GetBBManager();

        // Choose first slot free at BOTH node i and node j.
        uint32_t slottedOffset = maxOffsetSlots; // sentinel = none found
        for (uint32_t k = 0; k < maxOffsetSlots; ++k)
        {
            uint32_t s = k % maxOffsetSlots;
            if (g_nodeUsedSlots[i].count(s) == 0 && g_nodeUsedSlots[j].count(s) == 0)
            {
                slottedOffset = s;
                break;
            }
        }
        if (slottedOffset == maxOffsetSlots)
        {
            // All slots already used at one endpoint; pick the slot with the
            // fewest conflicts (ideally conflicts at only one end).
            uint32_t bestConflicts = 3;
            slottedOffset = 0;
            for (uint32_t s = 0; s < maxOffsetSlots; ++s)
            {
                uint32_t c = (g_nodeUsedSlots[i].count(s) ? 1u : 0u)
                           + (g_nodeUsedSlots[j].count(s) ? 1u : 0u);
                if (c < bestConflicts)
                {
                    bestConflicts = c;
                    slottedOffset = s;
                }
            }
        }
        g_nodeUsedSlots[i].insert(slottedOffset);
        g_nodeUsedSlots[j].insert(slottedOffset);
        g_linkSlotMap[{std::min(i, j), std::max(i, j)}] = slottedOffset;

        bbmI->CreateLinkScheduled(
            bbmJ,
            BleLinkManager::Role::MASTER_ROLE,
            true,
            slottedOffset,
            g_nbConnInterval);

        Mac16Address addrI =
            Mac16Address::ConvertFrom(g_bleDevices.Get(i)->GetAddress());
        Ptr<BleLinkManager> lmI = bbmI->GetLinkManager(addrJ);
        Ptr<BleLinkManager> lmJ = bbmJ->GetLinkManager(addrI);
        if (lmI)
        {
            lmI->SetConnSupervisionTimeout(g_linkTimeout);
            lmI->SetTransmitWindowSize(MicroSeconds(static_cast<uint64_t>(g_txWindowMs * 1000.0)));
        }
        if (lmJ)
        {
            lmJ->SetConnSupervisionTimeout(g_linkTimeout);
            lmJ->SetTransmitWindowSize(MicroSeconds(static_cast<uint64_t>(g_txWindowMs * 1000.0)));
        }

        // Re-apply TX-window offset based on the ACTUAL g_txWindowMs.
        // SetupLink() inside CreateLinkScheduled() computes
        //   txWindowOffset = nbTxWindowOffset * (hardcoded_5ms / 1250 + 1)
        // using a hardcoded 5 ms window, giving 6.25 ms between slot starts.
        // If g_txWindowMs > 6.25 ms the windows overlap, permanently stalling
        // the BLE connection-level ARQ (master never receives ACK → retransmits
        // same PDU forever).  We recalculate the offset so that adjacent
        // connection events are spaced by exactly one slot step:
        //   slotStep_us = floor(connInterval_us / maxSlots / 1250) * 1250
        // This guarantees slotStep > g_txWindowMs (asserted below) and gives
        // the required ≥ 1.25 ms guard gap mandated by the BLE Core Spec.
        {
            const uint32_t ci_us       = g_nbConnInterval * 1250u;
            const uint32_t slotStep_us =
                (ci_us / maxOffsetSlots / 1250u) * 1250u;
            NS_ASSERT_MSG(
                (uint32_t)(g_txWindowMs * 1000.0) < slotStep_us,
                "g_txWindowMs must be strictly less than connInterval/maxSlots "
                "to guarantee non-overlapping BLE connection events. "
                "Lower g_txWindowMs or raise g_nbConnInterval.");
            const uint32_t offset_us = slottedOffset * slotStep_us;
            if (lmI) lmI->SetTransmitWindowOffset(MicroSeconds(offset_us));
            if (lmJ) lmJ->SetTransmitWindowOffset(MicroSeconds(offset_us));
            // Track when the last link's first CE fires (= mesh setup complete).
            uint64_t firstCeUs = 1250ULL + static_cast<uint64_t>(offset_us);
            if (firstCeUs > g_lastLinkCreateTimeUs)
                g_lastLinkCreateTimeUs = firstCeUs;
        }

        g_linkCreateCount++;
        g_nodeLinkCreateCount[i]++;
        g_nodeLinkCreateCount[j]++;
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] link-create"
                      << " N" << i << "<->N" << j
                      << " dist=" << cand.dist
                      << " slot=" << slottedOffset
                      << " peers(N" << i << ")=" << CountPeers(i)
                      << " peers(N" << j << ")=" << CountPeers(j)
                      << std::endl;
        }
    }

    // Print node-state for nodes whose peer count changed
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (inRange[i] > 0)
        {
            uint32_t peersNow = CountPeers(i);
            if (peersNow != g_nodeLastPeerCount[i])
            {
                if (g_debugVerbose) {
                    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] node-state"
                              << " N" << i
                              << " inRange=" << inRange[i]
                              << " peers=" << peersNow
                              << std::endl;
                }
                g_nodeLastPeerCount[i] = peersNow;
            }
        }
    }

    Simulator::Schedule(g_discoveryInterval, &TryCreateDynamicLinks);
}

static void SendUnicast(uint32_t fromNode, uint32_t toNode, Ptr<Packet> pkt,
                        bool dropOnFull, bool bypassHci);

static void
SendToPeer(uint32_t fromNode, uint32_t peer, Ptr<Packet> payload, const FloodHeader& hdr)
{
    Ptr<Packet> out = payload->Copy();
    FloodHeader txHdr = hdr;
    txHdr.SetHops(static_cast<uint8_t>(hdr.GetHops() + 1));
    txHdr.SetLastTxUs(static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
    out->AddHeader(txHdr);

    // BLE connection-mode: each peer requires its own connection event.
    // Apply the same HCI rate-limiting as AODV unicast so FLOOD is subject
    // to the same 1-packet-per-CI-per-link constraint as all other protocols.
    SendUnicast(fromNode, peer, out, /*dropOnFull=*/false, /*bypassHci=*/false);
}

static void
ForwardToPeers(uint32_t fromNode, uint32_t excludeNode, Ptr<Packet> payload, const FloodHeader& hdr)
{
    std::vector<uint32_t> peers = GetConnectedPeers(fromNode);

    // If destination is a directly connected peer, use targeted unicast and
    // skip flooding to all peers.
    uint32_t dstNode = hdr.GetDst();
    if (dstNode < g_nNodes && dstNode != excludeNode &&
        std::find(peers.begin(), peers.end(), dstNode) != peers.end())
    {
        TraceFloodEvent("direct-dst from=" + std::to_string(fromNode) +
                        " dst=" + std::to_string(dstNode) +
                        " origin=" + std::to_string(hdr.GetOrigin()) +
                        " seq=" + std::to_string(hdr.GetSeq()) +
                        " ttl=" + std::to_string(static_cast<uint32_t>(hdr.GetTtl())));
        SendToPeer(fromNode, dstNode, payload, hdr);
        return;
    }

    for (uint32_t peer : peers)
    {
        if (peer == excludeNode)
        {
            continue;
        }
        SendToPeer(fromNode, peer, payload, hdr);
    }
}

// ============================================================
//  Generic unicast / broadcast helpers (used by AODV & AOMDV)
// ============================================================

static void
SendUnicast(uint32_t fromNode, uint32_t toNode, Ptr<Packet> pkt,
            bool dropOnFull = false, bool bypassHci = false)
{
    // The BLE module's own CE scheduler enforces all physical constraints:
    //   - Single radio: m_activeLinkManager (only one CE active at a time)
    //   - CE timing: BleLinkManager fires on connInterval schedule
    //   - Non-overlapping slots: staggered by slotOffset in CreateBleLink()
    //   - Multiple PDUs per CE: SendNextPacket() loop with MD bit (BLE spec §4.5.1)
    // Packets go: PacketSocket → BleNetDevice queue → BBManager → per-link LM queue
    // → CE fires → PHY TX. No software rate-limiter needed.
    PacketSocketAddress dst;
    dst.SetSingleDevice(g_bleDevices.Get(fromNode)->GetIfIndex());
    dst.SetPhysicalAddress(g_bleDevices.Get(toNode)->GetAddress());
    dst.SetProtocol(g_port);
    int sent = g_rxSockets[fromNode]->SendTo(pkt->Copy(), 0, dst);
    if (sent >= 0)
    {
        g_txCount++;
        g_nodeFwdCount[fromNode]++;
    }
    else if (!dropOnFull)
    {
        // BLE LM queue full — buffer and retry after one CI.
        g_nodeSendFailCount[fromNode]++;
        RelayEntry entry{pkt->Copy(), fromNode, toNode, RELAY_MAX_RETRIES - 1};
        g_relayBuffer[fromNode].push_back(std::move(entry));
        if (!g_relayDrainPending[fromNode])
        {
            g_relayDrainPending[fromNode] = true;
            Simulator::Schedule(Seconds(g_nbConnInterval * 1.25e-3),
                                &DrainRelayBuffer, fromNode);
        }
    }
    if (g_debugVerbose && (IsTraceNode(toNode) || IsTraceNode(fromNode)))
    {
        uint8_t tb = 0; pkt->CopyData(&tb, 1);
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] DIAG-SEND"
                  << " from=" << fromNode << " to=" << toNode
                  << " type=0x" << std::hex << (int)tb << std::dec
                  << " sent=" << sent << std::endl;
    }
}

static void
BroadcastToPeers(uint32_t fromNode, uint32_t excludeNode, Ptr<Packet> pkt)
{
    auto peers = GetConnectedPeers(fromNode);
    if (g_debugVerbose && IsTraceNode(fromNode))
    {
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] DIAG-BCAST"
                  << " from=" << fromNode << " exclude=" << excludeNode
                  << " npeers=" << peers.size() << " peers=[";
        for (size_t k = 0; k < peers.size(); ++k)
            std::cout << peers[k] << (k+1 < peers.size() ? "," : "");
        std::cout << "]" << std::endl;
    }
    for (uint32_t peer : peers)
    {
        if (peer != excludeNode)
        {
            SendUnicast(fromNode, peer, pkt);
        }
    }
}

// Broadcast for control packets (RREQ/RREP/RERR): drop-on-full so control
// traffic never contaminates the relay buffer that DATA packets rely on.
static void
BroadcastControlToPeers(uint32_t fromNode, uint32_t excludeNode, Ptr<Packet> pkt)
{
    auto peers = GetConnectedPeers(fromNode);
    for (uint32_t peer : peers)
    {
        if (peer != excludeNode)
        {
            SendUnicast(fromNode, peer, pkt, /*dropOnFull=*/true);
        }
    }
}

// Drain the per-node relay buffer.  Called once per connection interval
// while entries remain.  Mirrors BLE L2CAP retransmission behaviour:
//   - try to hand each queued SDU to the BLE LM
//   - if it still fails, decrement the retry counter
//   - discard the entry when retriesLeft reaches zero (permanently lost)
static void
DrainRelayBuffer(uint32_t fromNode)
{
    g_relayDrainPending[fromNode] = false;
    auto& buf = g_relayBuffer[fromNode];

    // Work through the whole queue once per drain tick.
    // Entries that succeed are removed; entries that still fail are
    // re-appended (if retries remain) so earlier entries are tried first.
    std::size_t initialSize = buf.size();
    for (std::size_t i = 0; i < initialSize; ++i)
    {
        RelayEntry e = std::move(buf.front());
        buf.pop_front();

        PacketSocketAddress dst;
        dst.SetSingleDevice(g_bleDevices.Get(e.fromNode)->GetIfIndex());
        dst.SetPhysicalAddress(g_bleDevices.Get(e.toNode)->GetAddress());
        dst.SetProtocol(g_port);
        int sent = g_rxSockets[e.fromNode]->SendTo(e.pkt->Copy(), 0, dst);
        if (sent >= 0)
        {
            g_txCount++;
            g_nodeFwdCount[e.fromNode]++;
        }
        else
        {
            e.retriesLeft--;
            if (e.retriesLeft <= 0)
            {
                // Exhausted all retries — drop, matching BLE PDU retry limit
                g_nodeRelayDrop[e.fromNode]++;
            }
            else
            {
                buf.push_back(std::move(e));
            }
        }
    }

    // Reschedule if work remains
    if (!buf.empty())
    {
        g_relayDrainPending[fromNode] = true;
        Simulator::Schedule(Seconds(g_nbConnInterval * 1.25e-3),
                            &DrainRelayBuffer, fromNode);
    }
}

static void
SendRoutedDataHop(uint32_t fromNode, uint32_t nextHop, Ptr<Packet> pkt)
{
    // Data forwarding: send only to the known next-hop, not to all peers.
    // Broadcasting routed data wastes BLE bandwidth (all peers receive and
    // filter it at the app layer) and fills per-link LM queues unnecessarily.
    // bypassHci=true because AodvScheduledFlushNext already rate-limits the
    // source to 1 packet per connInterval; relay nodes receive at that same
    // rate so double-throttling is harmful here.
    if (nextHop != UINT32_MAX)
        SendUnicast(fromNode, nextHop, pkt, /*dropOnFull=*/false, /*bypassHci=*/true);
    else
        BroadcastToPeers(fromNode, UINT32_MAX, pkt);
    // --biri-biri: the CIG scheduler fires independently every ISO_Interval.
    // No per-packet trigger is needed here — the packet is already queued in
    // the LM and the CIG will deliver it at the next sub-event.
}

// ============================================================
//  AODV implementation
// ============================================================

static void AodvSend(uint32_t srcNode, uint32_t dstNode, uint32_t seq,
                     Ptr<Packet> payload, uint32_t srcTxUs);
static void AodvFlushPending(uint32_t nodeId, uint32_t dstNode);
static void AomdvSend(uint32_t srcNode, uint32_t dstNode, uint32_t seq,
                      Ptr<Packet> payload, uint32_t srcTxUs);
static void AomdvFlushPending(uint32_t nodeId, uint32_t dstNode);

// ============================================================
//  SendSdu: fragment a large SDU into LL-PDU-sized pieces when
//  g_llFragPayload > 0, exactly as BLE L2CAP does on real hardware.
//  Each fragment is routed independently; the destination reassembles.
// ============================================================
static void
SendSdu(uint32_t srcNode, uint32_t dstNode, uint32_t origSeq,
        Ptr<Packet> payload, uint32_t srcTxUs)
{
    if (g_llFragPayload == 0 || payload->GetSize() <= g_llFragPayload) {
        // No fragmentation: send as single AOMDV packet.
        // Phase 4c+4d: AODV/AOMDV go through the per-node engine; FLOOD
        // path doesn't enter SendSdu (it uses BleNode/legacy flood paths).
        if (g_routingMode == RoutingMode::AODV ||
            g_routingMode == RoutingMode::AOMDV) {
            if (srcNode < g_engines.size() && g_engines[srcNode])
                g_engines[srcNode]->SendData(dstNode, origSeq, payload, srcTxUs);
        } else if (g_routingMode == RoutingMode::AOMDV)
            AomdvSend(srcNode, dstNode, origSeq, payload, srcTxUs);
        else
            AodvSend(srcNode, dstNode, origSeq, payload, srcTxUs);
        return;
    }
    // Split into ceil(size / g_llFragPayload) fragments.
    uint32_t sduSize  = payload->GetSize();
    uint8_t totalFrags = static_cast<uint8_t>(
        (sduSize + g_llFragPayload - 1) / g_llFragPayload);
    uint32_t offset = 0;
    for (uint8_t idx = 0; idx < totalFrags; ++idx) {
        uint32_t chunkSz = std::min(g_llFragPayload, sduSize - offset);
        Ptr<Packet> fragPkt  = Create<Packet>(chunkSz);
        FragHeader fh;
        fh.m_origSeq = origSeq;
        fh.m_total   = totalFrags;
        fh.m_idx     = idx;
        fragPkt->AddHeader(fh);
        // Each fragment gets a unique seq so AODV dedup works correctly.
        uint32_t fragSeq = g_sourceSeq++;
        if (g_routingMode == RoutingMode::AODV ||
            g_routingMode == RoutingMode::AOMDV) {
            if (srcNode < g_engines.size() && g_engines[srcNode])
                g_engines[srcNode]->SendData(dstNode, fragSeq, fragPkt, srcTxUs);
        } else if (g_routingMode == RoutingMode::AOMDV)
            AomdvSend(srcNode, dstNode, fragSeq, fragPkt, srcTxUs);
        else
            AodvSend(srcNode, dstNode, fragSeq, fragPkt, srcTxUs);
        offset += chunkSz;
    }
}
static uint64_t AomdvRrepKey(const AodvRrepHeader& hdr);
static void AomdvAddRoute(uint32_t nodeId, uint32_t dstNode, uint32_t nextHop,
                          uint32_t hopCount, uint32_t dstSeq);
static bool AomdvSelectNextHop(uint32_t nodeId, uint32_t dstNode, uint32_t& nextHop);

// Forward declaration for retry
static void AodvRreqRetry(uint32_t nodeId, uint32_t dstNode);
// Forward declarations for rate-limited pending-flush
static void AodvScheduledFlushNext(uint32_t nodeId, uint32_t dstNode);
static void AomdvScheduledFlushNext(uint32_t nodeId, uint32_t dstNode);


// ── Highway setup: send CI-reduce packet along the discovered path ────────────
static void
SendAodvCiReduce(uint32_t src, uint32_t dst)
{
    if (g_postRouteCiUnits == 0) return;
    auto it = g_aodvTable[src].find(dst);
    if (it == g_aodvTable[src].end() || !it->second.valid) return;
    uint32_t nextHop = it->second.nextHop;
    if (!IsConnectedPeer(src, nextHop)) return;

    AodvCiReduceHeader hdr(src, dst, nextHop, src);
    Ptr<Packet> pkt = Create<Packet>();
    pkt->AddHeader(hdr);
    SendRoutedDataHop(src, nextHop, pkt);
}

// Each relay on the path reduces CI on its incoming link and forwards.
static void
HandleAodvCiReduce(uint32_t nodeId, Ptr<Packet> pkt)
{
    AodvCiReduceHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    uint32_t prevHop = hdr.GetPrevHop();
    uint32_t dst     = hdr.GetDst();

    // Reduce CI on the link we just received this packet from.
    if (prevHop != UINT32_MAX && g_postRouteCiUnits > 0 && g_onCiReduce)
        g_onCiReduce(nodeId, prevHop, g_postRouteCiUnits);

    if (nodeId == dst) return;  // reached destination — done

    // Forward to next hop.
    auto it = g_aodvTable[nodeId].find(dst);
    if (it == g_aodvTable[nodeId].end() || !it->second.valid) return;
    uint32_t nextHop = it->second.nextHop;
    if (!IsConnectedPeer(nodeId, nextHop)) return;

    hdr.SetNextHop(nextHop);
    hdr.SetPrevHop(nodeId);
    pkt->AddHeader(hdr);
    SendRoutedDataHop(nodeId, nextHop, pkt);
}

static void
AodvSendRreq(uint32_t nodeId, uint32_t dstNode)
{
    if (g_aodvSearching[nodeId].count(dstNode)) return; // already searching
    g_aodvSearching[nodeId].insert(dstNode);

    // Initialise retry counter on first discovery attempt
    if (!g_aodvRreqRetries[nodeId].count(dstNode))
        g_aodvRreqRetries[nodeId][dstNode] = AODV_RREQ_RETRIES;

    g_aodvOwnSeq[nodeId]++;
    uint32_t rid = ++g_aodvRreqId[nodeId];
    uint64_t cacheKey = (static_cast<uint64_t>(nodeId) << 32) | rid;
    g_aodvRreqSeen[nodeId].insert(cacheKey);

    uint32_t dstSeq = 0;
    auto it = g_aodvTable[nodeId].find(dstNode);
    if (it != g_aodvTable[nodeId].end()) dstSeq = it->second.dstSeq;

    AodvRreqHeader hdr(rid, nodeId, g_aodvOwnSeq[nodeId], dstNode, dstSeq, 0, nodeId);
    Ptr<Packet> pkt = Create<Packet>(0);
    pkt->AddHeader(hdr);
    BroadcastControlToPeers(nodeId, UINT32_MAX, pkt);
    if (g_debugVerbose) {
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-RREQ-ORIG"
                  << " src=" << nodeId << " dst=" << dstNode
                  << " rreqId=" << rid
                  << " retriesLeft=" << g_aodvRreqRetries[nodeId][dstNode]
                  << std::endl;
    }

    // RFC 3561: schedule retry if no RREP arrives within NET_TRAVERSAL_TIME
    Simulator::Schedule(MilliSeconds(AODV_RETRY_INTERVAL_MS),
                        &AodvRreqRetry, nodeId, dstNode);
}

// Called when the RREQ retry timer fires. If the route was already found,
// this is a no-op. Otherwise, clear searching state and re-flood a fresh
// RREQ with a new rreqId so intermediate nodes' dedup caches don't block it.
static void
AodvRreqRetry(uint32_t nodeId, uint32_t dstNode)
{
    // Route found — nothing to do
    if (!g_aodvSearching[nodeId].count(dstNode)) return;

    auto& retries = g_aodvRreqRetries[nodeId][dstNode];
    if (retries == 0)
    {
        // Exhausted all retries — cancel discovery, drop pending data
        g_aodvSearching[nodeId].erase(dstNode);
        g_aodvRreqRetries[nodeId].erase(dstNode);
        auto& pending = g_aodvPending[nodeId];
        pending.erase(
            std::remove_if(pending.begin(), pending.end(),
                [dstNode](const PendingPkt& p){ return p.dst == dstNode; }),
            pending.end());
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-RREQ-FAIL"
                      << " src=" << nodeId << " dst=" << dstNode
                      << " (no route after all retries)" << std::endl;
        }
        return;
    }

    retries--;
    // Clear searching so AodvSendRreq can enter; new rreqId bypasses
    // intermediate nodes' dedup caches automatically.
    g_aodvSearching[nodeId].erase(dstNode);
    if (g_debugVerbose) {
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-RREQ-RETRY"
                  << " src=" << nodeId << " dst=" << dstNode
                  << " retriesLeft=" << retries << std::endl;
    }
    AodvSendRreq(nodeId, dstNode);
}

static void
HandleAodvRreq(uint32_t nodeId, Ptr<Packet> pkt)
{
    AodvRreqHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    // Dedup
    uint64_t cacheKey = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetRreqId();
    if (!g_aodvRreqSeen[nodeId].insert(cacheKey).second) return;

    // Record reverse route to src via prevHop
    uint32_t prevHop = hdr.GetPrevHop();
    AodvRoute& rev = g_aodvTable[nodeId][hdr.GetSrc()];
    uint32_t newHops = hdr.GetHopCount() + 1;
    if (!rev.valid || newHops < rev.hopCount) {
        rev.nextHop  = prevHop;
        rev.hopCount = newHops;
        rev.valid    = true;
        rev.expiry   = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
    }

    if (nodeId == hdr.GetDst()) {
        // Broadcast RREP back toward src.
        // We use broadcast (not unicast) so BLE master/slave TX-window
        // asymmetry cannot silently drop the unicast reply.
        g_aodvOwnSeq[nodeId]++;
        AodvRrepHeader rrep(hdr.GetSrc(), nodeId, g_aodvOwnSeq[nodeId], 0, nodeId);
        Ptr<Packet> rpkt = Create<Packet>(0);
        rpkt->AddHeader(rrep);
        // Mark as seen so we don't re-forward our own RREP
        uint64_t rrepKey = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | nodeId;
        g_aodvRrepSeen[nodeId].insert(rrepKey);
        g_aomdvRrepSeen[nodeId].insert(AomdvRrepKey(rrep));
        BroadcastControlToPeers(nodeId, UINT32_MAX, rpkt);
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-RREP-ORIG"
                      << " src=" << hdr.GetSrc() << " dst=" << nodeId << std::endl;
        }
        return;
    }

    // CLM check: if this intermediate relay is already saturated with active
    // data flows, drop the RREQ instead of rebroadcasting — this forces the
    // requesting source to route around this node (Biribiri CA-AOMDV behaviour).
    if (g_clmMax > 0 && nodeId != hdr.GetDst()) {
        uint64_t fk = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetDst();
        if (!g_nodeActiveFlows[nodeId].count(fk) &&
            g_nodeActiveFlows[nodeId].size() >= g_clmMax) {
            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] CLM-DROP-RREQ"
                          << " node=" << nodeId
                          << " src=" << hdr.GetSrc() << " dst=" << hdr.GetDst()
                          << " clm=" << g_nodeActiveFlows[nodeId].size()
                          << "/" << g_clmMax << std::endl;
            }
            return;
        }
    }

    // Rebroadcast RREQ with incremented hopCount and updated prevHop.
    // RFC 3561 §6.3: add random jitter before rebroadcasting to avoid
    // synchronized flooding that saturates all BLE link queues simultaneously.
    if (static_cast<uint32_t>(hdr.GetHopCount()) + 1u < g_maxTtl) {
        AodvRreqHeader fwd = hdr;
        fwd.SetHopCount(hdr.GetHopCount() + 1);
        fwd.SetPrevHop(nodeId);
        Ptr<Packet> fpkt = Create<Packet>(0);
        fpkt->AddHeader(fwd);
        uint32_t jitterMs = static_cast<uint32_t>(
            static_cast<double>(std::rand()) / RAND_MAX * AODV_RREQ_JITTER_MAX_MS);
        uint32_t capturedPrevHop = prevHop;
        uint32_t capturedNodeId = nodeId;
        Simulator::Schedule(MilliSeconds(jitterMs),
            [capturedNodeId, capturedPrevHop, fpkt]() mutable {
                BroadcastControlToPeers(capturedNodeId, capturedPrevHop, fpkt);
            });
    }
}

// ============================================================
//  CIS path upgrade helpers  (--biri-biri)
// ============================================================

// Follow the per-node routing tables to reconstruct the hop sequence
// src → relay_1 → … → dst.  Returns an empty vector if the path is
// incomplete or contains a cycle.
// Phase 4e: walks the per-node engine's GetNextHop (m_routingEngine
// owns the routes after 4cd; the legacy g_aodvTable is sparse). Falls
// back to g_aodvTable if g_engines is empty (paranoia — should never
// fire in standalone, but harmless).
static std::vector<uint32_t>
BuildPath(uint32_t src, uint32_t dst)
{
    std::vector<uint32_t> path;
    path.reserve(16);
    path.push_back(src);
    std::unordered_set<uint32_t> visited;
    visited.insert(src);
    uint32_t cur = src;
    while (cur != dst && path.size() <= g_nNodes) {
        uint32_t next = UINT32_MAX;
        if (cur < g_engines.size() && g_engines[cur]) {
            next = g_engines[cur]->GetNextHop(dst);
        } else {
            // Legacy fallback (engine not populated): use g_aodvTable.
            auto it = g_aodvTable[cur].find(dst);
            if (it != g_aodvTable[cur].end() && it->second.valid)
                next = it->second.nextHop;
        }
        if (next == UINT32_MAX) break;
        if (visited.count(next)) break;          // cycle guard
        visited.insert(next);
        path.push_back(next);
        cur = next;
    }
    if (cur != dst) path.clear();                // incomplete path — discard
    return path;
}

// Upgrade every hop on the discovered route to use an independent CIG
// scheduler that models real BLE CIS:
//
//   - A dedicated periodic timer fires every ISO_Interval on the master-side
//     BleBBManager.  It is completely separate from all GATT m_nextWindow
//     timers — those are never cancelled or modified.
//   - Sub-event anchor offsets are computed once at setup so each hop's
//     sub-event lands in a gap between the node's existing GATT slots.
//   - If the radio is busy when the anchor fires (GATT CE in progress),
//     the CIG retries every 200 µs until the CE ends, then fires — still
//     within the same ISO_Interval.
//
// Called once after discoveryCompleted in HandleAodvRrep.

// Returns the prime p nearest to `start` (searching both directions) such
// that gcd(p, base) == 1.  Using a prime background CI that is coprime with
// the CIS ISO_Interval prevents the two periodic timers from locking into a
// repeating phase-collision pattern (which happens whenever bgCI is a
// harmonic of ISO_Interval, e.g. 2×, 3×, 4×…).
static uint32_t
NearestCoprimePrime(uint32_t start, uint32_t base)
{
    auto isPrime = [](uint32_t n) -> bool {
        if (n < 2) return false;
        for (uint32_t i = 2; i * i <= n; i++)
            if (n % i == 0) return false;
        return true;
    };
    auto gcd = [](uint32_t a, uint32_t b) -> uint32_t {
        while (b) { uint32_t t = a % b; a = b; b = t; }
        return a;
    };
    // Search outward from `start` in both directions.
    for (uint32_t d = 0; d < 200; d++) {
        if (start + d >= 2 && isPrime(start + d) && gcd(start + d, base) == 1)
            return start + d;
        if (start > d && isPrime(start - d) && gcd(start - d, base) == 1)
            return start - d;
    }
    return start; // fallback (shouldn't be needed)
}

static void
UpgradePathToCis(uint32_t src, uint32_t dst)
{
    if (!g_biriBiri) return;
    if (g_routingMode == RoutingMode::FLOOD) return;

    std::vector<uint32_t> path = BuildPath(src, dst);
    if (path.size() < 2) {
        std::cout << "[t=" << Simulator::Now().GetSeconds()
                  << "s] CIS-UPGRADE-FAIL src=" << src << " dst=" << dst
                  << " (incomplete routing path)" << std::endl;
        return;
    }

    uint32_t ciUnits = (g_postRouteCiUnits > 0) ? g_postRouteCiUnits : g_nbConnInterval;
    Time isoInterval = MicroSeconds(ciUnits * 1250);
    // Place CIS sub-event within the path CI.  When postRouteCi is active,
    // path links are dedicated so we place at a small guard offset.
    uint64_t ciUs = ciUnits * 1250ULL;
    uint64_t cisWindowUs = ciUs / 2 - 250;
    uint64_t subOffsetUs = static_cast<uint64_t>(g_txWindowMs * 1000) + 250;
    if (subOffsetUs > ciUs / 2) subOffsetUs = 250;
    Time subOffset = MicroSeconds(subOffsetUs);

    // Spread hops evenly across the ISO_Interval so the pipeline fits in one CI.
    uint64_t numHops = path.size() - 1;
    uint64_t hopSpacingUs = (numHops > 1) ? (ciUs / numHops) : ciUs;
    // Clamp to at least cisWindow + guard so consecutive hops don't overlap.
    uint64_t minSpacing = cisWindowUs + 250;
    if (hopSpacingUs < minSpacing) hopSpacingUs = minSpacing;
    const Time hopSpacing = MicroSeconds(hopSpacingUs);

    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] CIS-UPGRADE"
              << "  src=" << src << "  dst=" << dst
              << "  hops=" << (path.size() - 1) << "  path=";
    for (uint32_t n : path) std::cout << n << " ";
    std::cout << " ISO_Interval=" << isoInterval.GetMicroSeconds() << "us"
              << "  subOffset=" << subOffsetUs << "us"
              << "  hopSpacing=" << hopSpacingUs << "us" << std::endl;

    for (size_t k = 0; k + 1 < path.size(); ++k) {
        uint32_t from = path[k];
        uint32_t to   = path[k + 1];
        uint64_t hkey = CisHopKey(from, to);
        if (g_cisPath.count(hkey)) continue;     // already registered

        Mac16Address addrFrom =
            Mac16Address::ConvertFrom(g_bleDevices.Get(from)->GetAddress());
        Mac16Address addrTo =
            Mac16Address::ConvertFrom(g_bleDevices.Get(to)->GetAddress());
        Ptr<BleBBManager> bbmFrom = GetBleDevice(from)->GetBBManager();
        Ptr<BleBBManager> bbmTo   = GetBleDevice(to)->GetBBManager();
        Ptr<BleLinkManager> lmFrom = bbmFrom->GetLinkManager(addrTo);
        Ptr<BleLinkManager> lmTo   = bbmTo->GetLinkManager(addrFrom);
        if (!lmFrom || !lmTo) continue;

        // Identify MASTER/SLAVE roles.
        Ptr<BleLinkManager> masterLm, slaveLm;
        Ptr<BleBBManager>   masterBbm;
        if (lmFrom->GetExpectedRole() == BleLinkManager::MASTER_ROLE) {
            masterLm  = lmFrom;  slaveLm = lmTo;
            masterBbm = bbmFrom;
        } else {
            masterLm  = lmTo;   slaveLm = lmFrom;
            masterBbm = bbmTo;
        }

        // Anchor = now + subOffset + k*hopSpacing (pipeline stagger).
        // Subsequent fires are every isoInterval, managed entirely inside BleBBManager.
        Time hopAnchorOffset = subOffset + hopSpacing * (int64_t)k;
        Time anchorTime      = Simulator::Now() + hopAnchorOffset;

        uint32_t masterNode = masterBbm->GetNetDevice()->GetNode()->GetId();
        if (g_debugVerbose) {
            std::cout << "  CIG hop " << k << ": " << from << "->" << to
                      << " masterBBM=node" << masterNode
                      << " anchor=" << hopAnchorOffset.GetMicroSeconds() << "us"
                      << std::endl;
        }
        masterBbm->StartCig(masterLm, slaveLm, anchorTime, isoInterval);

        // CIS sub-event window = pathCI / 2 - guard (each relay has upstream + downstream)
        masterLm->SetTransmitWindowSize(MicroSeconds(cisWindowUs));
        slaveLm->SetTransmitWindowSize(MicroSeconds(cisWindowUs));

        g_cisPath[hkey] = CisHop{masterLm, slaveLm, masterBbm, hopAnchorOffset};
    }

    // Back off background GATT connections on path nodes to free radio time
    // for the CIS path hops.  SetConnInterval takes effect on the next CE
    // cycle automatically — no cancel/reschedule needed.
    // Always apply when g_cisBgCiMult > 0 (0 = disable entirely).
    // With mult=1 the raw target equals the ISO_Interval, which causes
    // perpetual RX_BUSY collisions on path nodes.  Clamp the search start
    // to g_nbConnInterval+2 so the chosen prime bgCI is always strictly
    // greater than ISO_Interval, giving the CIG breathing room.
    if (g_cisBgCiMult > 0.0) {
        // Pick a prime number of 1.25ms slots coprime with g_nbConnInterval.
        // A harmonic multiple (2×, 3×, 4×…) repeats the same phase offset
        // against the CIS sub-event every LCM/ISO_Interval CIS fires —
        // for a harmonic that LCM equals exactly mult×ISO_Interval, so the
        // collision recurs every mult cycles.  A coprime prime gives
        // LCM = prime × g_nbConnInterval >> ISO_Interval, uniformly
        // distributing background CEs across all CIS phase offsets.
        uint32_t rawTarget    = (uint32_t)std::round(g_nbConnInterval * g_cisBgCiMult);
        // Clamp so bgCI is always strictly above ISO_Interval.
        uint32_t targetSlots  = std::max((uint32_t)(g_nbConnInterval + 2), rawTarget);
        g_cisBgPrimeSlots     = NearestCoprimePrime(targetSlots, (uint32_t)g_nbConnInterval);
        Time bgCI = MicroSeconds(g_cisBgPrimeSlots * 1250);
        for (uint32_t node : path) {
            for (uint32_t peer : GetConnectedPeers(node)) {
                // Keep CIS path hops at their original CI (both directions).
                if (g_cisPath.count(CisHopKey(node, peer)) ||
                    g_cisPath.count(CisHopKey(peer, node))) continue;
                // Deduplicate: process each undirected link once.
                uint64_t linkKey =
                    (static_cast<uint64_t>(std::min(node, peer)) << 32)
                    | static_cast<uint64_t>(std::max(node, peer));
                if (g_cisSlowedLinks.count(linkKey)) continue;
                g_cisSlowedLinks.insert(linkKey);
                Mac16Address addrPeer =
                    Mac16Address::ConvertFrom(g_bleDevices.Get(peer)->GetAddress());
                Mac16Address addrNode =
                    Mac16Address::ConvertFrom(g_bleDevices.Get(node)->GetAddress());
                Ptr<BleLinkManager> lmNode =
                    GetBleDevice(node)->GetBBManager()->GetLinkManager(addrPeer);
                Ptr<BleLinkManager> lmPeer =
                    GetBleDevice(peer)->GetBBManager()->GetLinkManager(addrNode);
                if (!lmNode || !lmPeer) continue;
                lmNode->SetConnInterval(bgCI);
                lmPeer->SetConnInterval(bgCI);
            }
        }
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] CIS-BG-SLOW"
                  << "  slowed=" << g_cisSlowedLinks.size()
                  << "  bgCI_slots=" << g_cisBgPrimeSlots
                  << "  bgCI_ms=" << std::fixed << std::setprecision(3)
                  << (g_cisBgPrimeSlots * 1.25)
                  << "  (target=" << (g_nbConnInterval * 1.25 * g_cisBgCiMult)
                  << "ms, prime coprime w/ " << g_nbConnInterval << ")" << std::endl;
    }
}

// Activate superframe scheduling on all nodes in the given path.
// Time-partitions the radio: maintenance window (non-path, 1 CE each)
// then data window (path links at fast CI with pipeline stagger).
static void
ActivatePathSuperframe(const std::vector<uint32_t>& path)
{
    if (path.size() < 2) return;

    // Default superframe parameters (can be overridden via BleConfig in biribiri suite).
    const uint32_t sfPeriod_us = 160u * 1250u;  // 200ms
    const uint32_t pathCi_us   = 6u * 1250u;    // 7.5ms
    const uint32_t txWin_us    = static_cast<uint32_t>(g_txWindowMs * 1000.0);

    // Build per-node adjacent path peers.
    std::map<uint32_t, std::vector<uint32_t>> pathPeers;
    for (std::size_t i = 0; i + 1 < path.size(); ++i)
    {
        pathPeers[path[i]].push_back(path[i + 1]);
        pathPeers[path[i + 1]].push_back(path[i]);
    }

    // Compute hop index for pipeline stagger.
    std::map<uint32_t, uint32_t> hopIndex;
    for (std::size_t i = 0; i < path.size(); ++i)
        hopIndex[path[i]] = static_cast<uint32_t>(i);

    // First pass: compute max maintenance window across all path nodes
    // so all nodes use the same duration (SOS anchor sync).
    uint32_t commonMaintDur_us = 0;
    struct NodeSfInfo {
        Ptr<BleBBManager> bbm;
        std::vector<BleBBManager::SfPathLink> pathLinks;
        std::vector<Ptr<BleLinkManager>> maintLms;
        uint32_t hopIdx;
    };
    std::vector<NodeSfInfo> nodeInfos;

    for (auto& [nodeId, peers] : pathPeers)
    {
        auto bbm = GetBleDevice(nodeId)->GetBBManager();
        std::set<uint32_t> pathPeerSet(peers.begin(), peers.end());
        std::vector<BleBBManager::SfPathLink> pathLinks;
        std::vector<Ptr<BleLinkManager>> maintLms;

        for (auto& lm : bbm->GetAllLinkManagers())
        {
            auto link = lm->GetAssociatedLink();
            if (!link) continue;

            bool isPath = false;
            uint32_t pathPeerId = 0;
            for (uint32_t pid : pathPeerSet)
            {
                Mac16Address peerAddr =
                    Mac16Address::ConvertFrom(g_bleDevices.Get(pid)->GetAddress());
                if (link->GetLinkedDevice(peerAddr))
                    { isPath = true; pathPeerId = pid; break; }
            }

            if (isPath && lm->GetExpectedRole() == BleLinkManager::MASTER_ROLE)
            {
                Mac16Address selfAddr = Mac16Address::ConvertFrom(
                    g_bleDevices.Get(nodeId)->GetAddress());
                auto peerBbm = GetBleDevice(pathPeerId)->GetBBManager();
                auto slaveLm = peerBbm->GetLinkManager(selfAddr);
                if (slaveLm)
                    pathLinks.push_back({lm, slaveLm});
            }
            else if (!isPath)
            {
                maintLms.push_back(lm);
            }
        }

        uint32_t nodeMaint = static_cast<uint32_t>(maintLms.size())
                             * (txWin_us + 1250u);
        nodeMaint = ((nodeMaint + 1249u) / 1250u) * 1250u;
        if (nodeMaint > commonMaintDur_us) commonMaintDur_us = nodeMaint;

        nodeInfos.push_back({bbm, std::move(pathLinks), std::move(maintLms),
                             hopIndex[nodeId]});
    }

    if (commonMaintDur_us >= sfPeriod_us) commonMaintDur_us = sfPeriod_us / 2;
    if (commonMaintDur_us < 1250u) commonMaintDur_us = 1250u;

    // Second pass: activate with common maintenance duration (SOS anchor).
    for (auto& info : nodeInfos)
    {
        info.bbm->StartSuperframe(
            info.pathLinks, info.maintLms, info.hopIdx,
            MicroSeconds(sfPeriod_us),
            MicroSeconds(commonMaintDur_us),
            MicroSeconds(pathCi_us));
    }

    std::cout << "[t=" << Simulator::Now().GetSeconds()
              << "s] SUPERFRAME-ACTIVATE hops=" << (path.size() - 1)
              << " sfPeriod=" << sfPeriod_us << "us"
              << " maintWindow=" << commonMaintDur_us << "us"
              << " pathCi=" << pathCi_us << "us" << std::endl;
}

static void
HandleAodvRrep(uint32_t nodeId, Ptr<Packet> pkt)
{
    AodvRrepHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    if (g_routingMode == RoutingMode::AOMDV && nodeId == hdr.GetSrc())
    {
        // Source accepts one RREP per upstream next-hop to collect alternatives.
        uint64_t rrepKey = AomdvRrepKey(hdr);
        if (!g_aomdvRrepSeen[nodeId].insert(rrepKey).second) return;
    }
    else
    {
        // Transit behavior remains AODV-stable.
        // Key MUST include dstSeq: without it, a transit node that processed
        // an earlier RREQ cycle's RREP (and entered the key) will permanently
        // block later cycles' RREPs, leaving it without a forward route.
        // Format: bits[63:32]=src, bits[31:16]=dst(low16), bits[15:0]=dstSeq(low16)
        uint64_t rrepKey = (static_cast<uint64_t>(hdr.GetSrc()) << 32)
                         | ((hdr.GetDst()    & 0xFFFF) << 16)
                         | ((hdr.GetDstSeq() & 0xFFFF));
        if (!g_aodvRrepSeen[nodeId].insert(rrepKey).second) {
            return;
        }
    }

    uint32_t prevHop = hdr.GetPrevHop(); // who sent RREP to me (closer to dst)

    // Update/install forward route to hdr.dst
    AodvRoute& fwd = g_aodvTable[nodeId][hdr.GetDst()];
    uint32_t newHops = hdr.GetHopCount() + 1;
    bool shouldUpdateFwd = false;
    if (g_routingMode == RoutingMode::AOMDV && nodeId == hdr.GetSrc())
    {
        // At source in AOMDV mode we pin the primary next hop for this
        // discovery cycle (shortest-until-break behavior).
        shouldUpdateFwd = !fwd.valid;
    }
    else
    {
        shouldUpdateFwd = (!fwd.valid || fwd.dstSeq < hdr.GetDstSeq() ||
                           (fwd.dstSeq == hdr.GetDstSeq() && newHops < fwd.hopCount));
    }

    if (shouldUpdateFwd)
    {
        fwd.nextHop  = prevHop;
        fwd.hopCount = newHops;
        fwd.dstSeq   = hdr.GetDstSeq();
        fwd.valid    = true;
        fwd.expiry   = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
    }

    if (g_routingMode == RoutingMode::AOMDV && nodeId == hdr.GetSrc())
    {
        AomdvAddRoute(nodeId, hdr.GetDst(), prevHop, newHops, hdr.GetDstSeq());
    }

    if (nodeId == hdr.GetSrc()) {
        bool discoveryCompleted = g_aodvSearching[nodeId].erase(hdr.GetDst()) > 0;
        // We are the original requester — route established
        if (g_routingMode == RoutingMode::AOMDV && discoveryCompleted)
        {
            uint32_t bestHop = UINT32_MAX;
            uint32_t bestNext = UINT32_MAX;
            auto tableIt = g_aomdvTable[nodeId].find(hdr.GetDst());
            if (tableIt != g_aomdvTable[nodeId].end())
            {
                for (const auto& route : tableIt->second)
                {
                    if (!route.valid || Simulator::Now() > route.expiry) continue;
                    if (route.hopCount < bestHop)
                    {
                        bestHop = route.hopCount;
                        bestNext = route.nextHop;
                    }
                }
            }
            if (bestNext != UINT32_MAX)
            {
                g_aomdvPrimaryNextHop[nodeId][hdr.GetDst()] = bestNext;
                auto fit = g_aodvTable[nodeId].find(hdr.GetDst());
                if (fit != g_aodvTable[nodeId].end())
                {
                    fit->second.nextHop = bestNext;
                    fit->second.hopCount = bestHop;
                    fit->second.valid = true;
                    fit->second.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
                }
            }
            size_t pathCount = (tableIt == g_aomdvTable[nodeId].end()) ? 0 : tableIt->second.size();
            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AOMDV-ROUTE-EST"
                          << " node=" << nodeId
                          << " dst=" << hdr.GetDst()
                          << " via=" << bestNext
                          << " hops=" << bestHop
                          << " paths=" << pathCount << std::endl;
            }
        }
        else if (g_routingMode != RoutingMode::AOMDV && discoveryCompleted)
        {
            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-ROUTE-EST"
                          << " node=" << nodeId
                          << " dst=" << hdr.GetDst()
                          << " via=" << fwd.nextHop
                          << " hops=" << fwd.hopCount << std::endl;
            }
        }
        if (discoveryCompleted)
        {
            // --biri-biri: upgrade path links to CIS before flushing pending data.
            if (g_biriBiri) UpgradePathToCis(nodeId, hdr.GetDst());

            // --superframe: activate superframe scheduling on path nodes.
            if (g_superframe)
            {
                std::vector<uint32_t> path = BuildPath(nodeId, hdr.GetDst());
                if (path.size() >= 2)
                    ActivatePathSuperframe(path);
            }

            // Send highway-setup packet first.  Delay data flush by
            // (hopCount + 1) * CI so the highway packet reaches every relay
            // before data arrives, ensuring CI is already reduced at each hop.
            SendAodvCiReduce(nodeId, hdr.GetDst());

            if (g_postRouteCiUnits > 0)
            {
                uint32_t hops = fwd.hopCount > 0 ? fwd.hopCount : 7;
                double   delayS = (hops + 1) * g_nbConnInterval * 1.25e-3;
                uint32_t dst2 = hdr.GetDst();
                if (g_routingMode == RoutingMode::AOMDV)
                    Simulator::Schedule(Seconds(delayS),
                        [nodeId, dst2]() { AomdvFlushPending(nodeId, dst2); });
                else
                    Simulator::Schedule(Seconds(delayS),
                        [nodeId, dst2]() { AodvFlushPending(nodeId, dst2); });
            }
            else
            {
                if (g_routingMode == RoutingMode::AOMDV) AomdvFlushPending(nodeId, hdr.GetDst());
                else                                      AodvFlushPending(nodeId, hdr.GetDst());
            }

            // Notify application layer so onRouteFound can update the CI.
            if (g_onRouteFound)
            {
                auto path = BuildPath(nodeId, hdr.GetDst());
                g_onRouteFound(nodeId, hdr.GetDst(), path);
            }
        }
        return;
    }

    // Forward RREP toward src via the reverse route (unicast reduces queue load).
    // Fall back to broadcast if we have no reverse route yet.
    AodvRrepHeader fwdRrep(hdr.GetSrc(), hdr.GetDst(), hdr.GetDstSeq(),
                           (uint8_t)newHops, nodeId);
    Ptr<Packet> fpkt = Create<Packet>(0);
    fpkt->AddHeader(fwdRrep);
    auto revIt = g_aodvTable[nodeId].find(hdr.GetSrc());
    if (revIt != g_aodvTable[nodeId].end() && revIt->second.valid &&
        IsConnectedPeer(nodeId, revIt->second.nextHop) &&
        revIt->second.nextHop != prevHop)
    {
        SendUnicast(nodeId, revIt->second.nextHop, fpkt);
    }
    else
    {
        BroadcastControlToPeers(nodeId, prevHop, fpkt);
    }
}

static void
HandleAodvRerr(uint32_t nodeId, Ptr<Packet> pkt)
{
    AodvRerrHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    auto it = g_aodvTable[nodeId].find(hdr.GetUnreachDst());
    if (it != g_aodvTable[nodeId].end()) {
        it->second.valid = false;
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-RERR"
                      << " node=" << nodeId
                      << " invalidate-dst=" << hdr.GetUnreachDst() << std::endl;
        }
        // Propagate RERR to all peers
        Ptr<Packet> fpkt = Create<Packet>(0);
        fpkt->AddHeader(hdr);
        BroadcastControlToPeers(nodeId, UINT32_MAX, fpkt);
    }

    auto mIt = g_aomdvTable[nodeId].find(hdr.GetUnreachDst());
    if (mIt != g_aomdvTable[nodeId].end())
    {
        for (auto& route : mIt->second) route.valid = false;
    }
    g_aomdvPrimaryNextHop[nodeId].erase(hdr.GetUnreachDst());
}

static void
HandleAodvData(uint32_t nodeId, Ptr<Packet> pkt)
{
    AodvDataHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    if (nodeId == hdr.GetDst() || IsTraceNode(nodeId))
    {
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] "
                      << " node=" << nodeId
                      << " src=" << hdr.GetSrc()
                      << " dst=" << hdr.GetDst()
                      << " seq=" << hdr.GetSeq()
                      << " nextHop=" << hdr.GetNextHop() << std::endl;
        }
    }

    if (nodeId != hdr.GetDst() && hdr.GetNextHop() != UINT32_MAX && nodeId != hdr.GetNextHop())
    {
        return;
    }

    // Dedup using same seenCache as flood
    uint64_t uid = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetSeq();
    if (!g_seenCache[nodeId].insert(uid).second) {
        g_nodeDupDropCount[nodeId]++;
        if (g_debugVerbose && IsTraceNode(nodeId) && hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode)
        {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] "
                      << (g_routingMode == RoutingMode::AOMDV ? "AOMDV-DATA-DUPDROP" : "AODV-DATA-DUPDROP")
                      << " node=" << nodeId
                      << " src=" << hdr.GetSrc()
                      << " dst=" << hdr.GetDst()
                      << " seq=" << hdr.GetSeq() << std::endl;
        }
        return;
    }
    g_nodeRecvCount[nodeId]++;
    if (nodeId != hdr.GetSrc()) g_rxCount++;

    if (nodeId == hdr.GetDst()) {
        // ── L2CAP fragment reassembly ─────────────────────────────────────
        // When g_llFragPayload > 0 every DATA packet carries a FragHeader.
        // Buffer fragments keyed by (src<<32|origSeq); fire the delivery
        // metric only once the last fragment arrives (real-world behaviour:
        // app layer sees the SDU only after L2CAP reassembly completes).
        if (g_llFragPayload > 0) {
            FragHeader fh;
            pkt->RemoveHeader(fh);
            uint64_t key = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | fh.m_origSeq;
            auto& fs = g_fragBuf[nodeId][key];
            if (fs.total == 0) {
                fs.total   = fh.m_total;
                fs.srcTxUs = hdr.GetSrcTxUs();
                fs.hops    = hdr.GetHops();
            }
            if (++fs.rxed >= fs.total) {
                uint64_t nowUs2 = Simulator::Now().GetMicroSeconds();
                if (fs.srcTxUs > 0 && nowUs2 >= static_cast<uint64_t>(fs.srcTxUs)) {
                    uint64_t owdUs2 = nowUs2 - fs.srcTxUs;
                    g_dstLatencySumUs += owdUs2;
                    g_dstHopSum       += fs.hops;
                    g_dstDeliveredCount++;
                    if (g_firstDeliveryTimeUs == 0)
                        g_firstDeliveryTimeUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
                    if (g_perPktDeliveryHook)
                        g_perPktDeliveryHook(nodeId, g_packetSize + g_gattOverhead,
                                             owdUs2, fs.hops);
                }
                g_fragBuf[nodeId].erase(key);
            }
            return;  // do not fall through to standard delivery
        }
        // ── Unfragmented (standard) delivery ─────────────────────────────
        // Delivered!
        uint64_t nowUs = Simulator::Now().GetMicroSeconds();
        uint64_t srcTxUs = hdr.GetSrcTxUs();
        if (srcTxUs > 0 && nowUs >= srcTxUs) {
            uint64_t owdUs = nowUs - srcTxUs;
            g_dstLatencySumUs += owdUs;
            g_dstHopSum       += hdr.GetHops();
            g_dstDeliveredCount++;
            if (g_firstDeliveryTimeUs == 0)
                g_firstDeliveryTimeUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
            if (g_perPktDeliveryHook)
                g_perPktDeliveryHook(nodeId, pkt->GetSize(), owdUs, hdr.GetHops());
        }
        // Per-hop delay: time from last relay TX to this node
        uint64_t lastTxUs2 = hdr.GetLastTxUs();
        if (lastTxUs2 > 0 && nowUs >= lastTxUs2) {
            uint64_t hopDelayUs2 = nowUs - lastTxUs2;
            g_hopDelaySumUs += hopDelayUs2;
            g_hopDelayCount++;
            g_hopDelayMinUs = std::min(g_hopDelayMinUs, hopDelayUs2);
        }
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] "
                      << (g_routingMode == RoutingMode::AOMDV ? "AOMDV-DELIVERED" : "AODV-DELIVERED")
                      << " src=" << hdr.GetSrc() << " dst=" << nodeId
                      << " seq=" << hdr.GetSeq() << " hops=" << (int)hdr.GetHops()
                      << " owd_ms=" << (srcTxUs ? (nowUs - srcTxUs) / 1000.0 : 0.0)
                      << std::endl;
        }
        return;
    }

    auto it = g_aodvTable[nodeId].find(hdr.GetDst());
    uint32_t nextHop = UINT32_MAX;
    bool haveRoute = false;
    bool routeSoftExpired = false; // valid route but past lifetime — forward & re-discover
    if (it != g_aodvTable[nodeId].end() && it->second.valid &&
        IsConnectedPeer(nodeId, it->second.nextHop))
    {
        nextHop = it->second.nextHop;
        if (Simulator::Now() <= it->second.expiry)
        {
            // Fresh route — reset lifetime on use (RFC 3561 §6.2)
            it->second.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
        }
        else
        {
            // Soft-expired: continue forwarding to avoid stalling the flow,
            // but kick off a background re-discovery so the route gets refreshed.
            routeSoftExpired = true;
        }
        haveRoute = true;
    }

    if (!haveRoute)
    {
        if (g_routingMode == RoutingMode::AOMDV)
        {
            uint32_t altNextHop = UINT32_MAX;
            if (AomdvSelectNextHop(nodeId, hdr.GetDst(), altNextHop))
            {
                AodvRoute& route = g_aodvTable[nodeId][hdr.GetDst()];
                route.nextHop = altNextHop;
                route.valid = true;
                route.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
                nextHop = altNextHop;
                haveRoute = true;
            }
        }
    }

    if (!haveRoute)
    {
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] "
                      << (g_routingMode == RoutingMode::AOMDV ? "AOMDV-DATA-NOROUTE" : "AODV-DATA-NOROUTE")
                      << " node=" << nodeId
                      << " src=" << hdr.GetSrc()
                      << " dst=" << hdr.GetDst()
                      << " seq=" << hdr.GetSeq() << std::endl;
        }
        // Trigger a new route discovery and send RERR
        if (g_routingMode == RoutingMode::AOMDV)
        {
            AodvSendRreq(nodeId, hdr.GetDst());
        }
        AodvRerrHeader rerr(hdr.GetDst(), 0);
        Ptr<Packet> rpkt = Create<Packet>(0);
        rpkt->AddHeader(rerr);
        BroadcastControlToPeers(nodeId, UINT32_MAX, rpkt);
        return;
    }

    // CLM: record this (src,dst) flow as active on this relay node.
    if (g_clmMax > 0) {
        uint64_t fk = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetDst();
        g_nodeActiveFlows[nodeId].insert(fk);
    }

    hdr.SetNextHop(nextHop);
    hdr.SetHops(hdr.GetHops() + 1);
    hdr.SetLastTxUs(static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
    pkt->AddHeader(hdr); // re-add header for forwarding
    if (g_debugVerbose) {
        std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] "
                  << (g_routingMode == RoutingMode::AOMDV ? "AOMDV-DATA-FWD" : "AODV-DATA-FWD")
                  << " node=" << nodeId
                  << " src=" << hdr.GetSrc()
                  << " dst=" << hdr.GetDst()
                  << " seq=" << hdr.GetSeq()
                  << " via=" << nextHop
                  << (routeSoftExpired ? " [soft-exp]" : "")
                  << std::endl;
    }
    // Background route refresh for soft-expired routes (RFC 3561 §6.4)
    if (routeSoftExpired)
        AodvSendRreq(nodeId, hdr.GetDst());
    SendRoutedDataHop(nodeId, nextHop, pkt);
}

// Rate-limited drain of AODV pending queue: sends one packet per BLE connection
// interval so we never burst-flood the BLE LM queue.
static void
AodvScheduledFlushNext(uint32_t nodeId, uint32_t dstNode)
{
    g_aodvFlushScheduled[nodeId].erase(dstNode);
    auto& pending = g_aodvPending[nodeId];
    for (auto it = pending.begin(); it != pending.end(); )
    {
        if (it->dst != dstNode) { ++it; continue; }
        if (Simulator::Now() > it->expiry) { it = pending.erase(it); continue; }
        auto routeIt = g_aodvTable[nodeId].find(dstNode);
        if (routeIt == g_aodvTable[nodeId].end() || !routeIt->second.valid ||
            !IsConnectedPeer(nodeId, routeIt->second.nextHop))
            break; // route gone; remaining packets wait for next RREP
        uint32_t nextHop = routeIt->second.nextHop;
        bool softExp = (Simulator::Now() > routeIt->second.expiry);
        if (softExp) AodvSendRreq(nodeId, dstNode);
        else routeIt->second.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
        uint32_t seq = it->seq;
        uint32_t srcTxUs = it->srcTxUs;
        Ptr<Packet> pkt = it->payload ? it->payload->Copy() : nullptr;
        it = pending.erase(it);
        if (!pkt) break;
        AodvDataHeader dh(nodeId, dstNode, seq, srcTxUs, nextHop);
        pkt->AddHeader(dh);
        SendRoutedDataHop(nodeId, nextHop, pkt);
        g_seenCache[nodeId].insert((static_cast<uint64_t>(nodeId) << 32) | seq);
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-DATA-SEND"
                      << " src=" << nodeId << " dst=" << dstNode
                      << " via=" << nextHop << " seq=" << seq
                      << (softExp ? " [soft-exp]" : "") << std::endl;
        }
        // Schedule the next pending packet after one connection interval
        bool morePending = false;
        for (auto& p : pending) if (p.dst == dstNode) { morePending = true; break; }
        if (morePending && !g_aodvFlushScheduled[nodeId].count(dstNode))
        {
            g_aodvFlushScheduled[nodeId].insert(dstNode);
            Simulator::Schedule(MilliSeconds(g_nbConnInterval * 1.25),
                                &AodvScheduledFlushNext, nodeId, dstNode);
        }
        return;
    }
}

static void
AodvFlushPending(uint32_t nodeId, uint32_t dstNode)
{
    // Drop expired packets first
    auto& pending = g_aodvPending[nodeId];
    pending.erase(std::remove_if(pending.begin(), pending.end(),
        [dstNode](const PendingPkt& p) {
            return p.dst == dstNode && Simulator::Now() > p.expiry;
        }), pending.end());
    // Kick off rate-limited one-per-connInterval drain if not already running
    if (!g_aodvFlushScheduled[nodeId].count(dstNode))
    {
        g_aodvFlushScheduled[nodeId].insert(dstNode);
        AodvScheduledFlushNext(nodeId, dstNode);
    }
}

static void
AodvSend(uint32_t srcNode, uint32_t dstNode, uint32_t seq,
         Ptr<Packet> payload, uint32_t srcTxUs)
{
    // Check if route is valid (accept soft-expired: forward and refresh)
    auto it = g_aodvTable[srcNode].find(dstNode);
    if (it != g_aodvTable[srcNode].end() && it->second.valid &&
        IsConnectedPeer(srcNode, it->second.nextHop))
    {
        uint32_t nextHop = it->second.nextHop;
        bool softExp = (Simulator::Now() > it->second.expiry);
        if (!softExp)
            it->second.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
        AodvDataHeader hdr(srcNode, dstNode, seq, srcTxUs, nextHop);
        Ptr<Packet> p = payload->Copy();
        p->AddHeader(hdr);
        g_seenCache[srcNode].insert((static_cast<uint64_t>(srcNode) << 32) | seq);
        if (softExp) AodvSendRreq(srcNode, dstNode);
        SendRoutedDataHop(srcNode, nextHop, p);
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AODV-DATA-SEND"
                      << " src=" << srcNode << " dst=" << dstNode
                      << " via=" << nextHop << " seq=" << seq
                      << (softExp ? " [soft-exp]" : "") << std::endl;
        }
    }
    else
    {
        // Buffer and initiate route discovery
        PendingPkt pp;
        pp.payload  = payload->Copy();
        pp.dst      = dstNode;
        pp.seq      = seq;
        pp.srcTxUs  = srcTxUs;
        pp.expiry   = Simulator::Now() + MilliSeconds(AODV_DISCOVERY_TIMEOUT_MS);
        // Cap at AODV_MAX_PENDING per-dst: drop the oldest entry to keep
        // the BLE link from being saturated by a burst when route forms.
        {
            uint32_t cnt = 0;
            for (auto& p : g_aodvPending[srcNode]) if (p.dst == dstNode) cnt++;
            if (cnt >= AODV_MAX_PENDING)
            {
                for (auto it2 = g_aodvPending[srcNode].begin();
                         it2 != g_aodvPending[srcNode].end(); ++it2)
                {
                    if (it2->dst == dstNode) { g_aodvPending[srcNode].erase(it2); break; }
                }
            }
        }
        g_aodvPending[srcNode].push_back(pp);
        AodvSendRreq(srcNode, dstNode);
    }
}

static uint64_t
AomdvRrepKey(const AodvRrepHeader& hdr)
{
    // Include dstSeq so each RREQ retry cycle (different dstSeq) is treated
    // as a distinct RREP episode at the source (allows multi-path collection
    // across retries when topology changes between rounds).
    uint64_t key = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | hdr.GetDst();
    key ^= (static_cast<uint64_t>(hdr.GetPrevHop()) << 8);
    key ^= (static_cast<uint64_t>(hdr.GetDstSeq() & 0xFFFF) << 48);
    return key;
}

static void
AomdvAddRoute(uint32_t nodeId, uint32_t dstNode, uint32_t nextHop,
              uint32_t hopCount, uint32_t dstSeq)
{
    auto& routes = g_aomdvTable[nodeId][dstNode];
    Time now = Simulator::Now();
    for (auto it = routes.begin(); it != routes.end();)
    {
        if (!it->valid || now > it->expiry)
        {
            it = routes.erase(it);
        }
        else
        {
            ++it;
        }
    }

    for (auto& route : routes)
    {
        if (route.nextHop == nextHop)
        {
            route.hopCount = std::min(route.hopCount, hopCount);
            route.dstSeq = std::max(route.dstSeq, dstSeq);
            route.valid = true;
            route.expiry = now + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
            return;
        }
    }

    AomdvRoute route;
    route.nextHop = nextHop;
    route.hopCount = hopCount;
    route.dstSeq = dstSeq;
    route.valid = true;
    route.expiry = now + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
    routes.push_back(route);

    std::sort(routes.begin(), routes.end(),
              [](const AomdvRoute& a, const AomdvRoute& b)
              {
                  if (a.hopCount != b.hopCount) return a.hopCount < b.hopCount;
                  return a.nextHop < b.nextHop;
              });
    if (routes.size() > 3)
    {
        routes.resize(3);
    }
}

static bool
AomdvSelectNextHop(uint32_t nodeId, uint32_t dstNode, uint32_t& nextHop)
{
    auto tableIt = g_aomdvTable[nodeId].find(dstNode);
    if (tableIt == g_aomdvTable[nodeId].end()) return false;

    auto& routes = tableIt->second;
    const Time now = Simulator::Now();
    auto& primaryMap = g_aomdvPrimaryNextHop[nodeId];

    auto isRouteUsable = [&](const AomdvRoute& route)
    {
        if (!route.valid || now > route.expiry)
        {
            return false;
        }
        const auto peers = GetConnectedPeers(nodeId);
        return std::find(peers.begin(), peers.end(), route.nextHop) != peers.end();
    };

    auto primaryIt = primaryMap.find(dstNode);
    if (primaryIt != primaryMap.end())
    {
        uint32_t primaryHop = primaryIt->second;
        for (auto& route : routes)
        {
            if (route.nextHop != primaryHop) continue;
            if (!isRouteUsable(route)) break;
            nextHop = route.nextHop;
            route.expiry = now + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
            return true;
        }
        primaryMap.erase(primaryIt);
    }

    uint32_t bestHop = UINT32_MAX;
    size_t bestIdx = routes.size();
    for (size_t index = 0; index < routes.size(); ++index)
    {
        if (!isRouteUsable(routes[index])) continue;
        if (routes[index].hopCount < bestHop)
        {
            bestHop = routes[index].hopCount;
            bestIdx = index;
        }
    }

    if (bestIdx == routes.size()) return false;
    primaryMap[dstNode] = routes[bestIdx].nextHop;
    nextHop = routes[bestIdx].nextHop;
    routes[bestIdx].expiry = now + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
    return true;
}

// Rate-limited drain for AOMDV (uses AomdvSelectNextHop for multi-path selection)
static void
AomdvScheduledFlushNext(uint32_t nodeId, uint32_t dstNode)
{
    g_aodvFlushScheduled[nodeId].erase(dstNode);
    auto& pending = g_aodvPending[nodeId];
    for (auto it = pending.begin(); it != pending.end(); )
    {
        if (it->dst != dstNode) { ++it; continue; }
        if (Simulator::Now() > it->expiry) { it = pending.erase(it); continue; }
        uint32_t nextHop = UINT32_MAX;
        if (!AomdvSelectNextHop(nodeId, dstNode, nextHop)) break;
        // Soft-expiry: check if best route entry has expired
        bool softExp = false;
        {
            auto& tbl = g_aodvTable[nodeId];
            auto ri = tbl.find(dstNode);
            if (ri != tbl.end() && ri->second.valid && IsConnectedPeer(nodeId, ri->second.nextHop))
            {
                softExp = (Simulator::Now() > ri->second.expiry);
                if (!softExp) ri->second.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
            }
        }
        if (softExp) AodvSendRreq(nodeId, dstNode);
        uint32_t seq = it->seq;
        uint32_t srcTxUs = it->srcTxUs;
        Ptr<Packet> pkt = it->payload ? it->payload->Copy() : nullptr;
        it = pending.erase(it);
        if (!pkt) break;
        AodvDataHeader dh(nodeId, dstNode, seq, srcTxUs, nextHop);
        pkt->AddHeader(dh);
        SendRoutedDataHop(nodeId, nextHop, pkt);
        g_seenCache[nodeId].insert((static_cast<uint64_t>(nodeId) << 32) | seq);
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AOMDV-DATA-SEND"
                      << " src=" << nodeId << " dst=" << dstNode
                      << " via=" << nextHop << " seq=" << seq << std::endl;
        }
        bool morePending = false;
        for (auto& p : pending) if (p.dst == dstNode) { morePending = true; break; }
        if (morePending && !g_aodvFlushScheduled[nodeId].count(dstNode))
        {
            g_aodvFlushScheduled[nodeId].insert(dstNode);
            Simulator::Schedule(MilliSeconds(g_nbConnInterval * 1.25),
                                &AomdvScheduledFlushNext, nodeId, dstNode);
        }
        return;
    }
}

static void
AomdvFlushPending(uint32_t nodeId, uint32_t dstNode)
{
    auto& pending = g_aodvPending[nodeId];
    pending.erase(std::remove_if(pending.begin(), pending.end(),
        [dstNode](const PendingPkt& p) {
            return p.dst == dstNode && Simulator::Now() > p.expiry;
        }), pending.end());
    if (!g_aodvFlushScheduled[nodeId].count(dstNode))
    {
        g_aodvFlushScheduled[nodeId].insert(dstNode);
        AomdvScheduledFlushNext(nodeId, dstNode);
    }
}

static void
AomdvSend(uint32_t srcNode, uint32_t dstNode, uint32_t seq,
          Ptr<Packet> payload, uint32_t srcTxUs)
{
    uint32_t nextHop = UINT32_MAX;
    if (AomdvSelectNextHop(srcNode, dstNode, nextHop))
    {
        AodvDataHeader hdr(srcNode, dstNode, seq, srcTxUs, nextHop);
        Ptr<Packet> p = payload->Copy();
        p->AddHeader(hdr);
        g_seenCache[srcNode].insert((static_cast<uint64_t>(srcNode) << 32) | seq);
        SendRoutedDataHop(srcNode, nextHop, p);
        if (g_debugVerbose) {
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] AOMDV-DATA-SEND"
                      << " src=" << srcNode << " dst=" << dstNode
                      << " via=" << nextHop << " seq=" << seq << std::endl;
        }
        return;
    }

    PendingPkt pp;
    pp.payload  = payload->Copy();
    pp.dst      = dstNode;
    pp.seq      = seq;
    pp.srcTxUs  = srcTxUs;
    pp.expiry   = Simulator::Now() + MilliSeconds(AODV_DISCOVERY_TIMEOUT_MS);
    // Cap at AODV_MAX_PENDING per-dst (same as AODV)
    {
        uint32_t cnt = 0;
        for (auto& p : g_aodvPending[srcNode]) if (p.dst == dstNode) cnt++;
        if (cnt >= AODV_MAX_PENDING)
        {
            for (auto it2 = g_aodvPending[srcNode].begin();
                     it2 != g_aodvPending[srcNode].end(); ++it2)
            {
                if (it2->dst == dstNode) { g_aodvPending[srcNode].erase(it2); break; }
            }
        }
    }
    g_aodvPending[srcNode].push_back(pp);
    AodvSendRreq(srcNode, dstNode);
}

// ============================================================
//  DSR routing implementation (mode 3)
//
// PHASE 4g STATUS: dead code. main()'s --routing parser falls back to
// FLOOD when --routing=3 (line ~3508-3514), so PKT_DSR_* packets are
// never originated. HandleDsr*/Dsr* helpers stay alive ONLY to satisfy
// HandleReceive's switch case at line 3042-3044 (DSR dispatch link
// symbols must resolve). The whole block is removable once HandleReceive
// stops dispatching DSR types — Phase 6 (or later) cleanup.
// ============================================================

static void DsrSend(uint32_t srcNode, uint32_t dstNode, uint32_t seq,
                    Ptr<Packet> payload, uint32_t srcTxUs);
static void DsrFlushPending(uint32_t nodeId, uint32_t dstNode);
static void DsrScheduledFlushNext(uint32_t nodeId, uint32_t dstNode);
static void DsrRreqRetry(uint32_t nodeId, uint32_t dstNode);

static void
DsrSendRreq(uint32_t nodeId, uint32_t dstNode)
{
    if (g_dsrSearching[nodeId].count(dstNode)) return;
    g_dsrSearching[nodeId].insert(dstNode);

    if (!g_dsrRreqRetries[nodeId].count(dstNode))
        g_dsrRreqRetries[nodeId][dstNode] = DSR_RREQ_RETRIES;

    uint32_t rid = ++g_dsrRreqId[nodeId][dstNode];
    uint64_t cacheKey = (static_cast<uint64_t>(nodeId) << 32) | rid;
    g_dsrRreqSeen[nodeId].insert(cacheKey);

    DsrRreqHeader hdr;
    hdr.m_rreqId   = rid;
    hdr.m_src      = nodeId;
    hdr.m_dst      = dstNode;
    hdr.m_prevHop  = nodeId;
    hdr.m_hopCount = 0;
    hdr.m_path[0]  = nodeId;  // path starts with src

    Ptr<Packet> pkt = Create<Packet>(0);
    pkt->AddHeader(hdr);
    BroadcastControlToPeers(nodeId, UINT32_MAX, pkt);

    Simulator::Schedule(MilliSeconds(DSR_RETRY_INTERVAL_MS),
                        &DsrRreqRetry, nodeId, dstNode);
}

static void
DsrRreqRetry(uint32_t nodeId, uint32_t dstNode)
{
    if (!g_dsrSearching[nodeId].count(dstNode)) return;

    auto& retries = g_dsrRreqRetries[nodeId][dstNode];
    if (retries == 0) {
        g_dsrSearching[nodeId].erase(dstNode);
        g_dsrRreqRetries[nodeId].erase(dstNode);
        auto& pending = g_dsrPending[nodeId];
        pending.erase(
            std::remove_if(pending.begin(), pending.end(),
                [dstNode](const PendingPkt& p){ return p.dst == dstNode; }),
            pending.end());
        return;
    }
    retries--;
    g_dsrSearching[nodeId].erase(dstNode);
    DsrSendRreq(nodeId, dstNode);
}

static void
HandleDsrRreq(uint32_t nodeId, Ptr<Packet> pkt)
{
    DsrRreqHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    // Dedup
    uint64_t cacheKey = (static_cast<uint64_t>(hdr.m_src) << 32) | hdr.m_rreqId;
    if (!g_dsrRreqSeen[nodeId].insert(cacheKey).second) return;

    // Don't process if path is already full
    if (hdr.m_hopCount >= DSR_MAX_HOPS - 1) return;

    // Append self to path
    uint8_t newHop = hdr.m_hopCount + 1;
    hdr.m_path[newHop] = nodeId;
    hdr.m_hopCount     = newHop;
    hdr.m_prevHop      = nodeId;

    if (nodeId == hdr.m_dst) {
        // Send RREP back toward src — unicast along reverse path
        DsrRrepHeader rrep;
        rrep.m_src     = hdr.m_src;
        rrep.m_dst     = hdr.m_dst;
        rrep.m_pathLen = newHop + 1;
        for (int k = 0; k <= newHop; k++) rrep.m_path[k] = hdr.m_path[k];
        // prevHop for RREP = second-to-last node (next hop toward src)
        rrep.m_prevHop = (newHop >= 1) ? hdr.m_path[newHop - 1] : hdr.m_src;

        uint64_t rrepKey = (static_cast<uint64_t>(hdr.m_src) << 32) | hdr.m_dst;
        g_dsrRrepSeen[nodeId].insert(rrepKey);

        Ptr<Packet> rpkt = Create<Packet>(0);
        rpkt->AddHeader(rrep);
        BroadcastControlToPeers(nodeId, UINT32_MAX, rpkt);
        return;
    }

    // Rebroadcast RREQ with jitter
    Ptr<Packet> fpkt = Create<Packet>(0);
    fpkt->AddHeader(hdr);
    uint32_t jitterMs = static_cast<uint32_t>(
        static_cast<double>(std::rand()) / RAND_MAX * DSR_RREQ_JITTER_MAX_MS);
    uint32_t capturedNode = nodeId;
    Simulator::Schedule(MilliSeconds(jitterMs),
        [capturedNode, fpkt]() mutable {
            BroadcastControlToPeers(capturedNode, UINT32_MAX, fpkt);
        });
}

static void
HandleDsrRrep(uint32_t nodeId, Ptr<Packet> pkt)
{
    DsrRrepHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    uint64_t rrepKey = (static_cast<uint64_t>(hdr.m_src) << 32) | hdr.m_dst;
    if (!g_dsrRrepSeen[nodeId].insert(rrepKey).second) return;

    // Install route at source node
    if (nodeId == hdr.m_src) {
        DsrRoute& route = g_dsrRouteCache[nodeId][hdr.m_dst];
        if (!route.valid || hdr.m_pathLen < route.pathLen) {
            route.pathLen = hdr.m_pathLen;
            for (int k = 0; k < hdr.m_pathLen; k++) route.path[k] = hdr.m_path[k];
            route.valid  = true;
            route.expiry = Simulator::Now() + MilliSeconds(DSR_ROUTE_TIMEOUT_MS);
        }
        g_dsrSearching[nodeId].erase(hdr.m_dst);
        DsrFlushPending(nodeId, hdr.m_dst);
        return;
    }

    // Forward RREP toward src — find nodeId in path and send to previous node
    for (int k = 1; k < hdr.m_pathLen; k++) {
        if (hdr.m_path[k] == nodeId) {
            hdr.m_prevHop = hdr.m_path[k - 1];
            Ptr<Packet> fpkt = Create<Packet>(0);
            fpkt->AddHeader(hdr);
            BroadcastControlToPeers(nodeId, UINT32_MAX, fpkt);
            return;
        }
    }
}

static void
HandleDsrData(uint32_t nodeId, Ptr<Packet> pkt)
{
    DsrDataHeader hdr;
    if (pkt->GetSize() < hdr.GetSerializedSize()) return;
    pkt->RemoveHeader(hdr);

    if (nodeId == hdr.m_dst) {
        // Delivered
        uint64_t uid = (static_cast<uint64_t>(hdr.m_src) << 32) | hdr.m_seq;
        if (!g_seenCache[nodeId].insert(uid).second) {
            g_nodeDupDropCount[nodeId]++;
            return;
        }
        g_nodeRecvCount[nodeId]++;
        g_dstDeliveredCount++;
        if (g_firstDeliveryTimeUs == 0)
            g_firstDeliveryTimeUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
        uint64_t nowUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
        if (hdr.m_srcTxUs > 0 && nowUs >= hdr.m_srcTxUs) {
            uint64_t owdUs = nowUs - hdr.m_srcTxUs;
            g_dstLatencySumUs += owdUs;
            g_dstHopSum += hdr.m_pathLen - 1;
            if (g_perPktDeliveryHook)
                g_perPktDeliveryHook(nodeId, pkt->GetSize(), owdUs,
                                     static_cast<uint8_t>(hdr.m_pathLen - 1));
        }
        return;
    }

    // Forward: advance nextHopIdx
    uint8_t nextIdx = hdr.m_nextHopIdx + 1;
    if (nextIdx >= hdr.m_pathLen) return;  // no more hops

    hdr.m_nextHopIdx = nextIdx;
    uint32_t nextHop = hdr.m_path[nextIdx];

    Ptr<Packet> fpkt = Create<Packet>(pkt->GetSize());
    fpkt->AddHeader(hdr);
    g_nodeFwdCount[nodeId]++;
    SendUnicast(nodeId, nextHop, fpkt);
}

static void
DsrScheduledFlushNext(uint32_t nodeId, uint32_t dstNode)
{
    auto& pending = g_dsrPending[nodeId];
    auto it = std::find_if(pending.begin(), pending.end(),
                           [dstNode](const PendingPkt& p){ return p.dst == dstNode; });
    if (it == pending.end()) {
        g_dsrFlushScheduled[nodeId].erase(dstNode);
        return;
    }

    auto& route = g_dsrRouteCache[nodeId][dstNode];
    if (!route.valid || Simulator::Now() > route.expiry) {
        g_dsrFlushScheduled[nodeId].erase(dstNode);
        return;
    }

    PendingPkt pp = *it;
    pending.erase(it);

    DsrDataHeader dhdr;
    dhdr.m_src        = nodeId;
    dhdr.m_dst        = dstNode;
    dhdr.m_seq        = pp.seq;
    dhdr.m_srcTxUs    = pp.srcTxUs;
    dhdr.m_pathLen    = route.pathLen;
    dhdr.m_nextHopIdx = 1;  // first hop after src
    for (int k = 0; k < route.pathLen; k++) dhdr.m_path[k] = route.path[k];

    Ptr<Packet> fpkt = Create<Packet>(pp.payload->GetSize());
    fpkt->AddHeader(dhdr);
    SendUnicast(nodeId, route.path[1], fpkt);

    if (!pending.empty() &&
        std::any_of(pending.begin(), pending.end(),
                    [dstNode](const PendingPkt& p){ return p.dst == dstNode; })) {
        Simulator::Schedule(g_sourceInterval,
                            &DsrScheduledFlushNext, nodeId, dstNode);
    } else {
        g_dsrFlushScheduled[nodeId].erase(dstNode);
    }
}

static void
DsrFlushPending(uint32_t nodeId, uint32_t dstNode)
{
    if (g_dsrFlushScheduled[nodeId].count(dstNode)) return;
    auto& pending = g_dsrPending[nodeId];
    if (std::none_of(pending.begin(), pending.end(),
                     [dstNode](const PendingPkt& p){ return p.dst == dstNode; }))
        return;
    g_dsrFlushScheduled[nodeId].insert(dstNode);
    Simulator::ScheduleNow(&DsrScheduledFlushNext, nodeId, dstNode);
}

static void
DsrSend(uint32_t srcNode, uint32_t dstNode, uint32_t seq,
        Ptr<Packet> payload, uint32_t srcTxUs)
{
    auto it = g_dsrRouteCache[srcNode].find(dstNode);
    if (it != g_dsrRouteCache[srcNode].end() && it->second.valid &&
        Simulator::Now() <= it->second.expiry)
    {
        auto& route = it->second;
        if (route.pathLen < 2) return;  // degenerate route

        DsrDataHeader dhdr;
        dhdr.m_src        = srcNode;
        dhdr.m_dst        = dstNode;
        dhdr.m_seq        = seq;
        dhdr.m_srcTxUs    = srcTxUs;
        dhdr.m_pathLen    = route.pathLen;
        dhdr.m_nextHopIdx = 1;
        for (int k = 0; k < route.pathLen; k++) dhdr.m_path[k] = route.path[k];

        Ptr<Packet> fpkt = Create<Packet>(payload->GetSize());
        fpkt->AddHeader(dhdr);
        SendUnicast(srcNode, route.path[1], fpkt);
        return;
    }

    // No route — buffer and initiate discovery
    PendingPkt pp;
    pp.payload  = payload;
    pp.dst      = dstNode;
    pp.seq      = seq;
    pp.srcTxUs  = srcTxUs;
    pp.expiry   = Simulator::Now() + MilliSeconds(DSR_ROUTE_TIMEOUT_MS);

    auto& pending = g_dsrPending[srcNode];
    if (pending.size() >= DSR_MAX_PENDING) {
        for (auto it2 = pending.begin(); it2 != pending.end(); ++it2) {
            if (it2->dst == dstNode) { pending.erase(it2); break; }
        }
    }
    pending.push_back(pp);
    DsrSendRreq(srcNode, dstNode);
}

static void
HandleFloodReceive(uint32_t nodeId, Ptr<Packet> packet);

static void
HandleReceive(Ptr<Socket> socket)
{
    Ptr<Packet> packet;
    while ((packet = socket->Recv()))
    {
        uint32_t nodeId = socket->GetNode()->GetId();

        // Diagnostic: log raw packet arrival at traced nodes
        if (g_debugVerbose && IsTraceNode(nodeId))
        {
            uint8_t tb = 0; packet->CopyData(&tb, 1);
            std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] DIAG-RECV"
                      << " node=" << nodeId
                      << " size=" << packet->GetSize()
                      << " type=0x" << std::hex << (int)tb << std::dec << std::endl;
        }

        if (g_routingMode == RoutingMode::FLOOD)
        {
            // Phase 6f-continue: FLOOD now dispatches through
            // FloodNodeEngine via the per-node engine path. The 6d
            // onPerHop hook + the wiring lambda above port the
            // HandleFloodReceive per-hop SimContext-equivalent writes
            // to my-ble-test.cc's file-private g_hopDelay*/g_rxCount/
            // g_nodeRecvCount accumulators.
            if (nodeId < g_engines.size() && g_engines[nodeId])
                g_engines[nodeId]->HandlePacket(packet);
        }
        else
        {
            // Dispatch on the first byte (AppPktType discriminator)
            if (packet->GetSize() < 1) continue;
            uint8_t typeByte = 0;
            packet->CopyData(&typeByte, 1);
            // Global RREP trace — print on ALL nodes to track propagation
            if (g_debugVerbose && static_cast<AppPktType>(typeByte) == PKT_AODV_RREP)
            {
                std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] RREP-RX"
                          << " node=" << nodeId << std::endl;
            }
            // Debug: trace raw receive at destination node
            if (nodeId == g_dstNode)
            {
            }
            switch (static_cast<AppPktType>(typeByte))
            {
                // Phase 4c+4d: AODV/AOMDV go through the per-node engine.
                // Engine demuxes the type byte internally. CI_REDUCE is
                // also part of AODV's machinery (engine HandlePacket).
                case PKT_AODV_RREQ:
                case PKT_AODV_RREP:
                case PKT_AODV_RERR:
                case PKT_AODV_DATA:
                case PKT_AODV_CI_REDUCE:
                    if (nodeId < g_engines.size() && g_engines[nodeId])
                        g_engines[nodeId]->HandlePacket(packet);
                    break;
                case PKT_DSR_RREQ:  HandleDsrRreq(nodeId, packet);  break;
                case PKT_DSR_RREP:  HandleDsrRrep(nodeId, packet);  break;
                case PKT_DSR_DATA:  HandleDsrData(nodeId, packet);  break;
                default: break;
            }
        }
    }
}

static void
HandleFloodReceive(uint32_t nodeId, Ptr<Packet> packet)
{
    FloodHeader hdr;
    if (packet->GetSize() < hdr.GetSerializedSize())
    {
        return;
    }

        packet->RemoveHeader(hdr);
        // Unique packet ID: combines source node and per-source sequence number.
        uint64_t uid = (static_cast<uint64_t>(hdr.GetOrigin()) << 32) | hdr.GetSeq();

        auto& cache = g_seenCache.at(nodeId);
        if (!cache.insert(uid).second)
        {
            // Already seen this uid — duplicate from a different relay path, drop.
            g_nodeDupDropCount[nodeId]++;
            TraceFloodEvent("drop-dup node=" + std::to_string(nodeId) +
                            " origin=" + std::to_string(hdr.GetOrigin()) +
                            " seq=" + std::to_string(hdr.GetSeq()) +
                            " from=" + std::to_string(hdr.GetPrevHop()));
            return;
        }
        g_nodeRecvCount[nodeId]++;

        uint64_t nowUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
        uint64_t lastTxUs = hdr.GetLastTxUs();
        if (lastTxUs > 0 && nowUs >= lastTxUs)
        {
            uint64_t hopDelayUs = nowUs - lastTxUs;
            g_hopDelaySumUs += hopDelayUs;
            g_hopDelayCount++;
            g_hopDelayMinUs = std::min(g_hopDelayMinUs, hopDelayUs);
        }

        TraceFloodEvent("rx node=" + std::to_string(nodeId) +
                        " from=" + std::to_string(hdr.GetPrevHop()) +
                        " origin=" + std::to_string(hdr.GetOrigin()) +
                        " seq=" + std::to_string(hdr.GetSeq()) +
                        " ttl=" + std::to_string(static_cast<uint32_t>(hdr.GetTtl())) +
                        " dst=" + std::to_string(hdr.GetDst()));

        if (nodeId != hdr.GetOrigin())
        {
            g_rxCount++;
        }

        if (hdr.GetTtl() == 0)
        {
            g_nodeTtlDropCount[nodeId]++;
            TraceFloodEvent("drop-ttl node=" + std::to_string(nodeId) +
                            " origin=" + std::to_string(hdr.GetOrigin()) +
                            " seq=" + std::to_string(hdr.GetSeq()));
            return;
        }

        // Destination node accepts the packet and may optionally stop relaying.
        if (nodeId == g_dstNode)
        {
            uint64_t srcTxUs = hdr.GetSrcTxUs();
            if (srcTxUs > 0 && nowUs >= srcTxUs)
            {
                uint64_t owdUs = nowUs - srcTxUs;
                g_dstLatencySumUs += owdUs;
                g_dstHopSum += hdr.GetHops();
                g_dstDeliveredCount++;
                if (g_firstDeliveryTimeUs == 0)
                    g_firstDeliveryTimeUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
                if (g_perPktDeliveryHook)
                    g_perPktDeliveryHook(nodeId, packet->GetSize(), owdUs,
                                         hdr.GetHops());
            }

            if (g_traceFlood)
            {
                TraceFloodEvent("dst-metrics node=" + std::to_string(nodeId) +
                                " origin=" + std::to_string(hdr.GetOrigin()) +
                                " seq=" + std::to_string(hdr.GetSeq()) +
                                " hops=" + std::to_string(static_cast<uint32_t>(hdr.GetHops())) +
                                " owd_us=" + std::to_string(nowUs - hdr.GetSrcTxUs()));
            }

            if (!g_dstRelay)
            {
            TraceFloodEvent("stop-at-dst node=" + std::to_string(nodeId) +
                            " origin=" + std::to_string(hdr.GetOrigin()) +
                            " seq=" + std::to_string(hdr.GetSeq()) +
                            " ttl=" + std::to_string(static_cast<uint32_t>(hdr.GetTtl())));
            return;
            }
        }

        uint32_t senderNode = hdr.GetPrevHop();
        FloodHeader forwardHdr(hdr.GetOrigin(),
                               hdr.GetSeq(),
                               hdr.GetTtl() - 1,
                               nodeId,
                               hdr.GetDst(),
                               hdr.GetHops(),
                               hdr.GetSrcTxUs(),
                               hdr.GetLastTxUs());
        ForwardToPeers(nodeId, senderNode, packet, forwardHdr);
}

// ── HCI drain: app-level queue for backpressure source ──────────────────
static std::deque<Ptr<Packet>> g_appQueue;
static bool g_drainCbRegistered = false;

static void DrainAppQueueLegacy()
{
    if (g_appQueue.empty()) return;
    if (g_routingMode != RoutingMode::AODV && g_routingMode != RoutingMode::AOMDV) return;

    uint32_t nextHop = UINT32_MAX;
    if (g_routingMode == RoutingMode::AOMDV)
    {
        if (g_srcNode < g_aomdvTable.size() && g_aomdvTable[g_srcNode].count(g_dstNode))
            nextHop = g_aomdvTable[g_srcNode][g_dstNode][0].nextHop;
    }
    else
    {
        if (g_srcNode < g_aodvTable.size() && g_aodvTable[g_srcNode].count(g_dstNode))
            nextHop = g_aodvTable[g_srcNode][g_dstNode].nextHop;
    }
    if (nextHop == UINT32_MAX) return;

    Mac16Address nhAddr = Mac16Address::ConvertFrom(g_bleDevices.Get(nextHop)->GetAddress());
    auto lm = GetBleDevice(g_srcNode)->GetBBManager()->GetLinkManager(nhAddr);
    if (!lm) return;
    if (lm->GetQueue()->GetCurrentSize().GetValue() >= 2) return;

    auto pkt = g_appQueue.front();
    g_appQueue.pop_front();
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    g_sduSentCount++;
    SendSdu(g_srcNode, g_dstNode, g_sourceSeq++, pkt, nowUs);

    if (!g_drainCbRegistered)
    {
        lm->SetTxCompleteCallback(MakeCallback(
            +[](Ptr<BleLinkManager>) { DrainAppQueueLegacy(); }));
        g_drainCbRegistered = true;
    }
}

static void
SourceTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime) return;

    Ptr<Packet> payload = Create<Packet>(g_packetSize + g_gattOverhead);

    if (g_routingMode == RoutingMode::FLOOD)
    {
        uint32_t seq = g_sourceSeq++;
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
        uint64_t uid = (static_cast<uint64_t>(g_srcNode) << 32) | seq;
        g_seenCache[g_srcNode].insert(uid);
        FloodHeader hdr(g_srcNode, seq, static_cast<uint8_t>(g_ttl),
                        g_srcNode, g_dstNode, 0, nowUs, nowUs);
        ForwardToPeers(g_srcNode, UINT32_MAX, payload, hdr);
    }
    else if (g_superframe)
    {
        // HCI drain mode: queue at app level.
        g_appQueue.push_back(payload);
        DrainAppQueueLegacy();
    }
    else
    {
        uint32_t seq = g_sourceSeq++;
        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
        g_sduSentCount++;
        SendSdu(g_srcNode, g_dstNode, seq, payload, nowUs);
    }

    Simulator::Schedule(g_sourceInterval, &SourceTick);
}

static void
PrintRouteSnapshotToDst()
{
    if (g_routingMode == RoutingMode::FLOOD)
    {
        return;
    }

    std::cout << "Route snapshot to dst=" << g_dstNode << ":" << std::endl;
    for (uint32_t nodeId = 0; nodeId < g_nNodes; ++nodeId)
    {
        auto it = g_aodvTable[nodeId].find(g_dstNode);
        if (it == g_aodvTable[nodeId].end())
        {
            continue;
        }
        const AodvRoute& route = it->second;
        const bool notExpired = Simulator::Now() <= route.expiry;
        if (!route.valid || !notExpired)
        {
            continue;
        }

        std::cout << "  node=" << nodeId
                  << " -> nextHop=" << route.nextHop
                  << " hops=" << route.hopCount
                  << " connected=" << (IsConnectedPeer(nodeId, route.nextHop) ? 1 : 0)
                  << std::endl;
    }

    std::cout << "Route chain from src=" << g_srcNode << " to dst=" << g_dstNode << ":";
    std::unordered_set<uint32_t> visited;
    uint32_t cursor = g_srcNode;
    uint32_t maxSteps = g_nNodes + 2;
    for (uint32_t step = 0; step < maxSteps; ++step)
    {
        std::cout << " " << cursor;
        if (cursor == g_dstNode)
        {
            std::cout << " [reaches-dst]";
            break;
        }
        if (!visited.insert(cursor).second)
        {
            std::cout << " [loop]";
            break;
        }
        auto it = g_aodvTable[cursor].find(g_dstNode);
        if (it == g_aodvTable[cursor].end() || !it->second.valid ||
            Simulator::Now() > it->second.expiry)
        {
            std::cout << " [no-route]";
            break;
        }
        uint32_t nextHop = it->second.nextHop;
        if (!IsConnectedPeer(cursor, nextHop))
        {
            std::cout << " -> " << nextHop << " [disconnected-next-hop]";
            break;
        }
        cursor = nextHop;
        std::cout << " ->";
    }
    std::cout << std::endl;
}

// ============================================================
//  CreateBleLink — create a single BLE ACL link with a specific CI.
//  Only compiled when BLE_SUITE_SKIP_MAIN is defined (i.e. when this file
//  is #include-d by ble-common.h from a suite .cc).  This suppresses the
//  -Werror=unused-function error in regular my-ble-test standalone builds.
//  ciUnits    : CI in 1.25 ms units (6=7.5ms, 160=200ms, 800=1000ms)
//  slotOffset : TX-window slot index (0-based, must be unique per endpoint)
//  maxSlots   : number of available slots (0 = use g_maxPeers+1)
// ============================================================
#ifdef BLE_SUITE_SKIP_MAIN
static void
CreateBleLink(uint32_t i, uint32_t j, uint32_t ciUnits,
              uint32_t slotOffset = 0, uint32_t maxSlotsOverride = 0)
{
    const uint32_t maxSlots =
        (maxSlotsOverride > 0) ? maxSlotsOverride : (g_maxPeers + 1u);
    Ptr<BleBBManager> bbmI = GetBleDevice(i)->GetBBManager();
    Ptr<BleBBManager> bbmJ = GetBleDevice(j)->GetBBManager();
    Mac16Address addrJ =
        Mac16Address::ConvertFrom(g_bleDevices.Get(j)->GetAddress());
    if (bbmI->LinkExists(addrJ))
        return; // already connected

    g_nodeUsedSlots[i].insert(slotOffset);
    g_nodeUsedSlots[j].insert(slotOffset);
    g_linkSlotMap[{std::min(i, j), std::max(i, j)}] = slotOffset;

    bbmI->CreateLinkScheduled(bbmJ,
                               BleLinkManager::Role::MASTER_ROLE,
                               true, slotOffset, ciUnits);

    Mac16Address addrI =
        Mac16Address::ConvertFrom(g_bleDevices.Get(i)->GetAddress());
    Ptr<BleLinkManager> lmI = bbmI->GetLinkManager(addrJ);
    Ptr<BleLinkManager> lmJ = bbmJ->GetLinkManager(addrI);

    const uint32_t ci_us       = ciUnits * 1250u;
    const uint32_t slotStep_us = (ci_us / maxSlots / 1250u) * 1250u;
    const uint32_t offset_us   = slotOffset * slotStep_us;

    if (lmI) {
        lmI->SetConnSupervisionTimeout(g_linkTimeout);
        lmI->SetTransmitWindowSize(MicroSeconds(static_cast<uint64_t>(g_txWindowMs * 1000.0)));
        if (slotStep_us > static_cast<uint32_t>(g_txWindowMs * 1000.0))
            lmI->SetTransmitWindowOffset(MicroSeconds(offset_us));
    }
    if (lmJ) {
        lmJ->SetConnSupervisionTimeout(g_linkTimeout);
        lmJ->SetTransmitWindowSize(MicroSeconds(static_cast<uint64_t>(g_txWindowMs * 1000.0)));
        if (slotStep_us > static_cast<uint32_t>(g_txWindowMs * 1000.0))
            lmJ->SetTransmitWindowOffset(MicroSeconds(offset_us));
    }

    g_linkCreateCount++;
    g_nodeLinkCreateCount[i]++;
    g_nodeLinkCreateCount[j]++;
    // Track when the last link's first CE fires (= mesh setup complete time).
    {
        uint64_t firstCeUs = 1250ULL + static_cast<uint64_t>(offset_us);
        if (firstCeUs > g_lastLinkCreateTimeUs)
            g_lastLinkCreateTimeUs = firstCeUs;
    }
    std::cout << "[link] N" << i << "<->N" << j
              << " CI=" << (ciUnits * 1.25) << "ms"
              << " slot=" << slotOffset << std::endl;
}
#endif // BLE_SUITE_SKIP_MAIN

#ifndef BLE_SUITE_SKIP_MAIN
int
main(int argc, char* argv[])
{
    bool enableAnim = true;
    bool debugBle = false;
    std::string debugLevel;

    CommandLine cmd(__FILE__);
    cmd.AddValue("nNodes", "Number of BLE nodes", g_nNodes);
    cmd.AddValue("simTime", "Simulation time (seconds)", g_simTime);
    cmd.AddValue("packetSize", "Flood payload size", g_packetSize);
    cmd.AddValue("gattOverhead", "GATT/ATT/L2CAP overhead bytes per packet (default 7 = NUS)", g_gattOverhead);
    cmd.AddValue("area", "Square area side length in meters", g_areaSize);
    cmd.AddValue("linkRange", "Dynamic link creation range in meters", g_linkRange);
    cmd.AddValue("maxPeers", "Maximum active peers per node", g_maxPeers);
    cmd.AddValue("ttl", "Flood TTL", g_ttl);
    cmd.AddValue("srcNode", "Source node id", g_srcNode);
    cmd.AddValue("dstNode", "Destination node id for fixed corner placement", g_dstNode);
    cmd.AddValue("dstRelay", "If true, destination node also relays flood packets", g_dstRelay);
    cmd.AddValue("visualHeartbeat", "Pulse source node color each second in NetAnim", g_visualHeartbeat);
    cmd.AddValue("anim", "Enable NetAnim output", enableAnim);
    cmd.AddValue("debugBle", "Enable verbose BLE internal logs", debugBle);
    cmd.AddValue("debug", "Set to 'verbose' for per-packet/routing trace output", debugLevel);
    cmd.AddValue("connInterval",
                 "BLE connection interval in units of 1.25 ms (default 24 = 30 ms). "
                 "Real BLE range: 6 (7.5 ms) to 3200 (4 s). "
                 "Must satisfy: g_txWindowMs < connInterval_ms / maxOffsetSlots "
                 "to guarantee non-overlapping connection events.",
                 g_nbConnInterval);
    cmd.AddValue("RngRun",  "ns-3 RNG run number (change to get different random topology/mobility)", g_rngRun);
    cmd.AddValue("RngSeed", "ns-3 RNG seed (change together with RngRun for independent trials)",    g_rngSeed);
    cmd.AddValue("speedMin", "Min node speed m/s (0 = stationary, controls how far nodes drift from initial position)", g_speedMin);
    cmd.AddValue("speedMax", "Max node speed m/s", g_speedMax);
    cmd.AddValue("relayMove", "Enable random movement for relay nodes (all nodes except src/dst)", g_relayMove);
    cmd.AddValue("relayPause", "Pause time in seconds between relay random waypoints", g_relayPause);
    cmd.AddValue("relayStepMs", "Relay movement update period in milliseconds", g_relayStepMs);
    cmd.AddValue("relayWaypointMs", "Relay waypoint selection period in milliseconds", g_relayWaypointMs);
    cmd.AddValue("noLoss",   "Disable BLE PHY bit-error model (ideal channel, no random bit errors)", g_noLoss);
    cmd.AddValue("traceFlood", "Enable per-packet flood routing trace logs", g_traceFlood);
    cmd.AddValue("routing",
                 "Application-layer routing protocol: 0=Flood (default), 1=AODV, 2=AOMDV",
                 g_routingModeArg);
    cmd.AddValue("traceNodeA", "Optional node id to trace DATA receive/drop events (-1 disables)", g_traceNodeA);
    cmd.AddValue("traceNodeB", "Optional second node id to trace DATA receive/drop events (-1 disables)", g_traceNodeB);
    cmd.AddValue("txWindowMs",
                 "BLE connection-event TX window size in ms (default 3.0). "
                 "Real BLE: a 71-byte PDU at 1 Mbps takes ~600 us TX + 150 us T_IFS + ACK "
                 "= ~1 ms round-trip; 3 ms gives adequate margin. "
                 "Must be strictly less than connInterval_ms / maxOffsetSlots.",
                 g_txWindowMs);
    cmd.AddValue("dataStartTime",
                 "Time (s) at which source node begins sending data packets. "
                 "Should be > route-discovery time (~1.5 s) to avoid buffering "
                 "data before the route is established.",
                 g_dataStartTime);
    cmd.AddValue("biri-biri",
                 "Enable CIS (Connected Isochronous Stream) on the discovered "
                 "AODV/AOMDV routing path.  Each hop is re-anchored to fire "
                 "sequentially within the same 30 ms CI (pipeline step = "
                 "txWindowMs + 1.25 ms), reducing per-hop latency from CI/2 "
                 "(~15 ms) to ~4 ms with no change to CI or PDR. "
                 "No effect on FLOOD.",
                 g_biriBiri);
    cmd.AddValue("superframe",
                 "Enable superframe scheduling on the discovered route path. "
                 "Partitions radio time into a maintenance window (non-path "
                 "links, 1 CE each) then a data window (path links at fast CI "
                 "with pipeline stagger). Mutually exclusive with --biri-biri.",
                 g_superframe);
    cmd.AddValue("cis-bg-mult",
                 "CI multiplier for background GATT links of nodes on the CIS "
                 "path (requires --biri-biri=true).  E.g. 2 doubles those "
                 "links' interval from 30 ms to 60 ms, halving their radio-time "
                 "share and reducing contention for the CIS data path. "
                 "Set to 1 to disable background slowdown.",
                 g_cisBgCiMult);
    cmd.AddValue("clmMax",
                 "Capacity Load Metric max active relay flows per node (0=disabled). "
                 "When > 0, AOMDV relay nodes drop RREQs for new flows once they "
                 "are already relaying this many distinct (src,dst) streams, "
                 "forcing traffic onto disjoint paths (Biribiri CA-AOMDV, Suite 3).",
                 g_clmMax);
    cmd.AddValue("postRouteCi",
                 "Reduced CI (in 1.25ms units) applied to AODV path links after "
                 "route discovery.  A CI_REDUCE packet propagates along the path, "
                 "each relay lowers its incoming link CI to this value.  "
                 "0 = disabled (path links keep the global connInterval).",
                 g_postRouteCiUnits);
    cmd.AddValue("srcIntervalMs",
                 "Source packet send interval in milliseconds (default 100 = 10 pkt/s).",
                 g_srcIntervalMs);
    cmd.AddValue("saturate",
                 "Enable credit-based backpressure saturating source.",
                 g_saturate);
    cmd.AddValue("credits",
                 "Queue credit limit for saturating mode (default 6).",
                 g_creditLimit);
    cmd.Parse(argc, argv);
    g_sourceInterval = MilliSeconds(static_cast<int64_t>(g_srcIntervalMs));
    g_debugVerbose = (debugLevel == "verbose");

    if (g_relayStepMs <= 0.0)
    {
        g_relayStepMs = 100.0;
    }
    if (g_relayWaypointMs <= 0.0)
    {
        g_relayWaypointMs = 1000.0;
    }

    // Seed the global RNG BEFORE any random variables are instantiated so
    // that positions, waypoints, and slot assignments all vary across runs.
    RngSeedManager::SetSeed(g_rngSeed);
    RngSeedManager::SetRun(g_rngRun);

    if (debugBle)
    {
        LogComponentEnableAll(LOG_PREFIX_TIME);
        LogComponentEnableAll(LOG_PREFIX_NODE);
        LogComponentEnable("BleNetDevice", LOG_LEVEL_ALL);
        LogComponentEnable("BleBBManager", LOG_LEVEL_ALL);
        LogComponentEnable("BleLinkManager", LOG_LEVEL_ALL);
        LogComponentEnable("BleLinkController", LOG_LEVEL_ALL);
        LogComponentEnable("BlePhy", LOG_LEVEL_ALL);
        LogComponentEnable("BleHelper", LOG_LEVEL_ALL);
    }

    if (g_nNodes < 2)
    {
        std::cerr << "nNodes must be >= 2" << std::endl;
        return 1;
    }
    if (g_dstNode == UINT32_MAX)
    {
        g_dstNode = g_nNodes - 1;
    }
    if (g_srcNode >= g_nNodes)
    {
        std::cerr << "srcNode must be in [0, nNodes-1]" << std::endl;
        return 1;
    }
    if (g_dstNode >= g_nNodes)
    {
        std::cerr << "dstNode must be in [0, nNodes-1]" << std::endl;
        return 1;
    }
    if (g_dstNode == g_srcNode)
    {
        std::cerr << "dstNode must be different from srcNode" << std::endl;
        return 1;
    }
    if (g_ttl > g_maxTtl) // Clamp user-provided ttl values
    {
        std::cout << "ttl=" << g_ttl << " exceeds max " << g_maxTtl
                  << ", clamping to " << g_maxTtl << std::endl;
        g_ttl = g_maxTtl;
    }

    g_nodes.Create(g_nNodes);
    g_seenCache.resize(g_nNodes);
    g_nodeLinkCreateCount.assign(g_nNodes, 0);
    g_nodeLastPeerCount.assign(g_nNodes, 0);
    g_nodeRecvCount.assign(g_nNodes, 0);
    g_nodeDupDropCount.assign(g_nNodes, 0);
    g_nodeTtlDropCount.assign(g_nNodes, 0);
    g_nodeFwdCount.assign(g_nNodes, 0);
    g_nodeSendFailCount.assign(g_nNodes, 0);
    g_nodeActiveFlows.resize(g_nNodes);
    g_fragBuf.assign(g_nNodes, {});
    g_sduSentCount = 0; // CLM flow tracking

    // App-layer relay buffer
    g_relayBuffer.resize(g_nNodes);
    g_relayDrainPending.assign(g_nNodes, false);
    g_nodeRelayDrop.assign(g_nNodes, 0);

    // BLE MAC diagnostic counters
    g_nodeBleMacTx.assign(g_nNodes, 0);
    g_nodeBleMacTxDrop.assign(g_nNodes, 0);
    g_nodeBleMacRx.assign(g_nNodes, 0);
    g_nodeBleMacRxErr.assign(g_nNodes, 0);
    g_nodeTxWinSkip.assign(g_nNodes, 0);
    // Per-node slot tracking (Fix A-2)
    g_nodeUsedSlots.assign(g_nNodes, std::set<uint32_t>{});

    // ---- Routing mode initialisation ----------------------------------------
    if (g_routingModeArg > 2)
    {
        std::cerr << "[WARNING] Unknown --routing value " << g_routingModeArg
                  << ", defaulting to Flood (0)" << std::endl;
        g_routingModeArg = 0;
    }
    g_routingMode = static_cast<RoutingMode>(g_routingModeArg);
    {
        const char* modeNames[] = {"Flood", "AODV", "AOMDV"};
        std::cout << "[config] routing=" << modeNames[g_routingModeArg] << std::endl;
    }

    // AODV per-node structures
    g_aodvTable.resize(g_nNodes);
    g_aodvOwnSeq.assign(g_nNodes, 0);
    g_aodvRreqId.assign(g_nNodes, 0);
    g_aodvRreqSeen.resize(g_nNodes);
    g_aodvPending.resize(g_nNodes);
    g_aodvRrepSeen.resize(g_nNodes);
    g_aodvSearching.resize(g_nNodes);
    g_aodvRreqRetries.resize(g_nNodes);
    g_aodvFlushScheduled.resize(g_nNodes);

    // AOMDV per-node structures
    g_aomdvTable.resize(g_nNodes);
    g_aomdvRrepSeen.resize(g_nNodes);
    g_aomdvPrimaryNextHop.resize(g_nNodes);

    // Set up CI-reduce callback: reduce CI on the path link only.
    // Uses UpdateSingleConnInterval which finds a free slot within the new CI
    // without touching other links' CIs — models real BLE controller behaviour.
    if (g_postRouteCiUnits > 0) {
        g_onCiReduce = [](uint32_t nodeId, uint32_t prevHop, uint32_t newCiUnits) {
            Ptr<BleNetDevice> me = GetBleDevice(nodeId);
            Ptr<BleNetDevice> peer = GetBleDevice(prevHop);
            if (!me || !peer) return;
            Mac16Address addrPeer = Mac16Address::ConvertFrom(peer->GetAddress());
            Mac16Address addrMe   = Mac16Address::ConvertFrom(me->GetAddress());
            Ptr<BleLinkManager> lmMe   = me->GetBBManager()->GetLinkManager(addrPeer);
            Ptr<BleLinkManager> lmPeer = peer->GetBBManager()->GetLinkManager(addrMe);
            if (!lmMe || !lmPeer) return;

            Time newCI = MicroSeconds(newCiUnits * 1250);
            lmMe->UpdateSingleConnInterval(newCI);
            lmPeer->UpdateSingleConnInterval(newCI);

            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds()
                          << "s] CI-REDUCE node=" << nodeId
                          << " prevHop=" << prevHop
                          << " pathCI=" << (newCiUnits * 1.25) << "ms"
                          << std::endl;
            }
        };
    }

    Ptr<RandomRectanglePositionAllocator> pos = CreateObject<RandomRectanglePositionAllocator>();
    pos->SetAttribute("X", StringValue("ns3::UniformRandomVariable[Min=0.0|Max=" +
                                         std::to_string(g_areaSize) + "]"));
    pos->SetAttribute("Y", StringValue("ns3::UniformRandomVariable[Min=0.0|Max=" +
                                         std::to_string(g_areaSize) + "]"));

    NodeContainer fixedNodes;
    fixedNodes.Add(g_nodes.Get(g_srcNode));
    fixedNodes.Add(g_nodes.Get(g_dstNode));

    NodeContainer mobileNodes;
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (i == g_srcNode || i == g_dstNode)
        {
            continue;
        }
        mobileNodes.Add(g_nodes.Get(i));
    }

    MobilityHelper fixedMobility;
    fixedMobility.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    fixedMobility.Install(fixedNodes);
    g_nodes.Get(g_srcNode)->GetObject<MobilityModel>()->SetPosition(Vector(1.0, g_areaSize - 1.0, 0.0));
    g_nodes.Get(g_dstNode)->GetObject<MobilityModel>()->SetPosition(Vector(g_areaSize - 1.0, 1.0, 0.0));

    MobilityHelper mobileMobility;
    mobileMobility.SetPositionAllocator(pos);
    if (g_relayMove)
    {
        mobileMobility.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    }
    else
    {
        mobileMobility.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    }
    mobileMobility.Install(mobileNodes);
    for (uint32_t k = 0; k < mobileNodes.GetN(); ++k)
    {
        Ptr<Node> node = mobileNodes.Get(k);
        node->GetObject<MobilityModel>()->SetPosition(pos->GetNext());
    }
    InitRelayWaypointMotion();

    if (g_noLoss)
    {
        Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
    }
    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(BlePhy::PHY_2M));
    Config::SetDefault("ns3::BleNetDevice::Mtu", UintegerValue(543));
    BleHelper bleHelper;
    g_bleDevices = bleHelper.Install(g_nodes);

    PacketSocketHelper packetSocket;
    packetSocket.Install(g_nodes);

    g_rxSockets.resize(g_nNodes);
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        Ptr<Socket> sock = Socket::CreateSocket(g_nodes.Get(i), PacketSocketFactory::GetTypeId());
        PacketSocketAddress local;
        local.SetSingleDevice(g_bleDevices.Get(i)->GetIfIndex());
        local.SetPhysicalAddress(g_bleDevices.Get(i)->GetAddress());
        local.SetProtocol(g_port);
        sock->Bind(local);
        sock->SetRecvCallback(MakeCallback(&HandleReceive));
        g_rxSockets[i] = sock;
    }

    // ── Phase 4b — populate per-node routing engines ────────────────────
    // Engine choice mirrors g_routingMode. Transport closures wrap the same
    // g_rxSockets[from] / g_bleDevices unicast machinery the legacy
    // sendRoutedHop lambda uses elsewhere. NOT yet on the receive path —
    // 4c flips HandleReceive's AODV/AOMDV branches to engine.HandlePacket.
    // FLOOD branch stays on legacy HandleFloodReceive (FloodNodeEngine
    // SimContext-stat parity gap; deferred to Phase 6).
    g_engines.resize(g_nNodes);
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        switch (g_routingMode)
        {
        case RoutingMode::FLOOD:
        {
            FloodNodeEngine::Config fcfg;
            fcfg.ttl      = g_ttl;
            fcfg.dstRelay = g_dstRelay;
            g_engines[i]  = std::make_unique<FloodNodeEngine>(fcfg);
            break;
        }
        case RoutingMode::AODV:
        case RoutingMode::AOMDV:
        {
            AodvNodeEngine::Config acfg;
            acfg.connIntervalUnits = g_nbConnInterval;
            acfg.maxTtl            = g_ttl;
            acfg.clmMax            = g_clmMax;
            acfg.postRouteCiUnits  = g_postRouteCiUnits;
            acfg.biriBiri          = g_biriBiri;
            acfg.superframe        = g_superframe;
            acfg.debugVerbose      = g_debugVerbose;
            acfg.mode              = g_routingMode;
            g_engines[i] = std::make_unique<AodvNodeEngine>(acfg);
            break;
        }
        case RoutingMode::DSR:
        default:
            g_engines[i] = std::make_unique<DsrNodeEngine>();
            break;
        }

        NodeTransport tx;
        tx.selfNodeId = i;
        tx.sendUnicast = [i](uint32_t toNode, ns3::Ptr<ns3::Packet> pkt) {
            if (toNode == UINT32_MAX || i >= g_rxSockets.size() ||
                !g_rxSockets[i]) return;
            PacketSocketAddress dst;
            dst.SetSingleDevice(g_bleDevices.Get(i)->GetIfIndex());
            dst.SetPhysicalAddress(g_bleDevices.Get(toNode)->GetAddress());
            dst.SetProtocol(g_port);
            g_rxSockets[i]->SendTo(pkt->Copy(), 0, dst);
            g_txCount++;
        };
        tx.broadcastToPeers = [i](uint32_t excludeNode, ns3::Ptr<ns3::Packet> pkt) {
            auto bbm = DynamicCast<BleNetDevice>(g_bleDevices.Get(i))->GetBBManager();
            for (uint32_t j = 0; j < g_nNodes; ++j) {
                if (j == i || j == excludeNode) continue;
                Mac16Address addr = Mac16Address::ConvertFrom(
                    g_bleDevices.Get(j)->GetAddress());
                if (!bbm->LinkExists(addr)) continue;
                PacketSocketAddress dst;
                dst.SetSingleDevice(g_bleDevices.Get(i)->GetIfIndex());
                dst.SetPhysicalAddress(g_bleDevices.Get(j)->GetAddress());
                dst.SetProtocol(g_port);
                g_rxSockets[i]->SendTo(pkt->Copy(), 0, dst);
            }
        };
        tx.isConnected = [i](uint32_t peerId) -> bool {
            if (peerId >= g_nNodes) return false;
            auto bbm = DynamicCast<BleNetDevice>(g_bleDevices.Get(i))->GetBBManager();
            Mac16Address addr = Mac16Address::ConvertFrom(
                g_bleDevices.Get(peerId)->GetAddress());
            return bbm->LinkExists(addr);
        };
        tx.peerNextHop = [](uint32_t peerId, uint32_t dst) -> uint32_t {
            if (peerId >= g_engines.size() || !g_engines[peerId]) return UINT32_MAX;
            return g_engines[peerId]->GetNextHop(dst);
        };
        g_engines[i]->SetTransport(std::move(tx));

        // RoutingEngine::onRouteFound signature is (dst, path) — src is
        // implicit (== selfNodeId). Legacy g_onRouteFound takes (src, dst,
        // path); bridge by capturing i. Phase 4e: also trigger CIS pipeline
        // upgrade here. Legacy code called UpgradePathToCis from inside
        // HandleAodvRrep at the discoveryCompleted moment (line 2059); the
        // engine fires onRouteFound at the same instant on the source's
        // engine, so this is the equivalent trigger point.
        g_engines[i]->onRouteFound =
            [i](uint32_t dst, const std::vector<uint32_t>& path) {
                if (g_onRouteFound) g_onRouteFound(i, dst, path);
                if (g_biriBiri) UpgradePathToCis(i, dst);
            };
        // RoutingEngine::onCiReduce signature is (prevHop, newCiUnits) —
        // selfNodeId is implicit. Legacy g_onCiReduce takes (nodeId,
        // prevHop, newCiUnits); bridge by capturing i.
        g_engines[i]->onCiReduce =
            [i](uint32_t prevHop, uint32_t newCiUnits) {
                if (g_onCiReduce) g_onCiReduce(i, prevHop, newCiUnits);
            };
        // Per-engine onDelivery fires only when 4c flips dispatch. Until
        // then the legacy HandleAodvData accumulators run. TODO(4c):
        // mirror g_dstLatencySumUs / g_dstHopSum / g_dstDeliveredCount /
        // g_firstDeliveryTimeUs writes (g_perPktDeliveryHook fires too).
        // Per-hop delay (g_hopDelay*) needs hdr.GetLastTxUs() which the
        // engine peels internally; either expose it via onDelivery
        // (signature change) or accept the loss (per-hop delay only
        // matters for the my-ble-test conclusion print, never fed back).
        g_engines[i]->onDelivery =
            [i](uint32_t pktSize, uint32_t /*seq*/, uint64_t owdUs, uint8_t hops) {
                if (i != g_dstNode) return;
                g_dstLatencySumUs += owdUs;
                g_dstHopSum       += hops;
                g_dstDeliveredCount++;
                if (g_firstDeliveryTimeUs == 0)
                    g_firstDeliveryTimeUs =
                        static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
                if (g_perPktDeliveryHook)
                    g_perPktDeliveryHook(i, pktSize, owdUs, hops);
            };
        // Phase 6f-continue: per-hop SimContext-equivalent writes when
        // FLOOD goes through FloodNodeEngine. Mirrors HandleFloodReceive's
        // g_hopDelaySumUs/Count/MinUs + g_rxCount + g_nodeRecvCount writes.
        // FloodNodeEngine fires onPerHop after dedup-pass and only on
        // non-origin nodes; AODV/AOMDV/DSR engines leave it unset (legacy
        // AODV dispatch never wrote per-hop accumulators here). hopUs=0
        // when LastTxUs is unset, matching the legacy guard at
        // HandleFloodReceive:3111.
        g_engines[i]->onPerHop =
            [i](uint32_t /*nodeId*/, uint64_t hopUs, uint8_t /*hops*/) {
                if (hopUs > 0) {
                    g_hopDelaySumUs += hopUs;
                    g_hopDelayCount++;
                    g_hopDelayMinUs = std::min(g_hopDelayMinUs, hopUs);
                }
                g_rxCount++;
                if (i < g_nodeRecvCount.size())
                    g_nodeRecvCount[i]++;
            };
    }

    std::unique_ptr<AnimationInterface> anim;
    if (enableAnim)
    {
        anim = std::make_unique<AnimationInterface>("ble-animation.xml");
        anim->SetMobilityPollInterval(Seconds(1.0));
        g_anim = anim.get();
    }

    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (anim)
        {
            if (i == g_srcNode)
            {
                anim->UpdateNodeDescription(g_nodes.Get(i), "SENDER-" + std::to_string(i));
                anim->UpdateNodeColor(g_nodes.Get(i), 0, 0, 255);
            }
            else if (i == g_dstNode)
            {
                anim->UpdateNodeDescription(g_nodes.Get(i), "DEST-" + std::to_string(i));
                anim->UpdateNodeColor(g_nodes.Get(i), 0, 180, 0);
            }
            else
            {
                anim->UpdateNodeDescription(g_nodes.Get(i), "BLE-" + std::to_string(i));
            }
        }
    }
    if (g_anim)
    {
        g_anim->UpdateNodeColor(g_nodes.Get(g_srcNode), 0, 0, 255);
    }

    // Set up BLE MAC-level traces now that g_bleDevices is populated.
    // Diagnostic fields explained above PrintBleStats().
    SetupBleTraces();

    // Print a startup note about known BLE model limitations that affect
    // how this simulation behaves:
    //   1. PHY CONTENTION: every BLE device has ONE radio shared across ALL
    //      its connections.  With maxPeers=" + std::to_string(g_maxPeers) + "
    //      connections per node the PHY is heavily contested; many transmit
    //      windows will be skipped (see txWinSkip in ble-mac-stats).
    //   2. UNBOUNDED txWindowOffset: g_linkOffset increments globally and
    //      is never reset, so later-created links have very large first-window
    //      offsets (up to ~" + std::to_string(g_maxPeers*(g_nbConnInterval*5)) +
    //      " ms) delaying their first connection event.
    //   3. ARQ is now retransmission-capable: in-flight packets are kept until
    //      ACK/NACK decision, so missing ACK no longer causes immediate
    //      silent data loss.
    //   Remaining freezes are therefore mainly topology / scheduling effects.
    uint32_t headerSize = FloodHeader().GetSerializedSize();

    std::cout << "[config] simTime=" << g_simTime
              << " routing=" << (g_routingMode == RoutingMode::FLOOD ? "Flood" :
                                 g_routingMode == RoutingMode::AODV  ? "AODV"  :
                                 g_routingMode == RoutingMode::AOMDV ? "AOMDV" : "DSR")
              << " RngSeed=" << g_rngSeed
              << " RngRun=" << g_rngRun
              << " speedMin=" << g_speedMin
              << " speedMax=" << g_speedMax
              << " relayMove=" << (g_relayMove ? 1 : 0)
              << " relayPause_s=" << g_relayPause
              << " relayStepMs=" << g_relayStepMs
              << " relayWaypointMs=" << g_relayWaypointMs
              << " nNodes=" << g_nNodes
              << " area=" << g_areaSize
              << " linkRange=" << g_linkRange
              << " maxPeers=" << g_maxPeers
              << " ttl=" << g_ttl
              << " dstRelay=" << (g_dstRelay ? 1 : 0)
              << " connInterval_ms=" << g_nbConnInterval * 1.25
              << " srcInterval_ms=" << g_sourceInterval.GetMilliSeconds()
              << " packetSize=" << g_packetSize
              << " headerSize=" << headerSize
              << " totalPktSz=" << (g_packetSize + headerSize)
              << " ble_bitrate_Mbps=4"
              << " tx_time_us_approx="
              << ((g_packetSize + headerSize + 9 - 1) * 8 / 4)
              << " txWindow_ms=" << g_txWindowMs
              << " dataStartTime_s=" << g_dataStartTime
              << " BLE_MTU=255"
              << std::endl;
    uint32_t mtuCap = 543; // default; real suites set via Config::SetDefault
    if (g_packetSize + headerSize > mtuCap)
    {
        std::cout << "[WARNING] payload(" << g_packetSize
                  << ") + AodvDataHeader(" << headerSize << ") = "
                  << (g_packetSize + headerSize)
                  << " bytes may exceed BleNetDevice MTU. "
                  << "PacketSocket will silently drop over-MTU packets. "
                  << "Ensure Config::SetDefault(ns3::BleNetDevice::Mtu) >= "
                  << (g_packetSize + headerSize)
                  << std::endl;
    }

    Simulator::Schedule(Seconds(0.5), &TryCreateDynamicLinks);
    // Proactive route discovery: kick off RREQ for AODV/AOMDV as soon as
    // links are formed (t=0.6 s) so the route is stable well before data
    // starts at g_dataStartTime.  Routing code only queues packets on
    // existing sockets — it never creates or modifies BLE connections.
    if (g_routingMode != RoutingMode::FLOOD)
    {
        Simulator::Schedule(Seconds(0.7), [&](){
            // Phase 4c+4d: source-side discovery via per-node engine.
            // AODV and AOMDV both use StartDiscovery (engine config selects mode).
            if (g_srcNode < g_engines.size() && g_engines[g_srcNode])
                g_engines[g_srcNode]->StartDiscovery(g_dstNode);
            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] PREFETCH-RREQ"
                          << " src=" << g_srcNode << " dst=" << g_dstNode << std::endl;
            }
        });
    }
    if (g_saturate)
    {
        g_bpSource.credits  = g_creditLimit;
        g_bpSource.pktSize  = g_packetSize;
        g_bpSource.overhead = g_gattOverhead;
        g_bpSource.ciUnits  = (g_postRouteCiUnits > 0) ? g_postRouteCiUnits : g_nbConnInterval;
        g_bpSource.simTime  = g_simTime;
        g_bpSource.getNextHop = []() -> uint32_t {
            if (g_routingMode == RoutingMode::AOMDV) {
                if (g_srcNode < g_aomdvTable.size() && g_aomdvTable[g_srcNode].count(g_dstNode))
                    return g_aomdvTable[g_srcNode][g_dstNode][0].nextHop;
            } else {
                if (g_srcNode < g_aodvTable.size() && g_aodvTable[g_srcNode].count(g_dstNode)
                    && g_aodvTable[g_srcNode][g_dstNode].valid)
                    return g_aodvTable[g_srcNode][g_dstNode].nextHop;
            }
            return UINT32_MAX;
        };
        g_bpSource.getLinkManager = [](uint32_t nh) -> Ptr<BleLinkManager> {
            Mac16Address nhAddr = Mac16Address::ConvertFrom(g_bleDevices.Get(nh)->GetAddress());
            return GetBleDevice(g_srcNode)->GetBBManager()->GetLinkManager(nhAddr);
        };
        g_bpSource.sendPacket = [](uint32_t seq, Ptr<Packet> pkt, uint32_t srcTxUs) {
            g_sduSentCount++;
            g_sourceSeq = seq + 1;
            SendSdu(g_srcNode, g_dstNode, seq, pkt, srcTxUs);
        };
        Simulator::Schedule(Seconds(g_dataStartTime), []() { g_bpSource.Start(); });
    }
    else
    {
        Simulator::Schedule(Seconds(g_dataStartTime), &SourceTick);
    }
    Simulator::Schedule(Seconds(1.0), &PrintConnectionStats);
    Simulator::Schedule(Seconds(1.0), &PrintFloodStats);
    Simulator::Schedule(Seconds(1.0), &PrintBleStats);
    if (g_visualHeartbeat && g_anim)
    {
        Simulator::Schedule(Seconds(1.0), &PulseSourceHeartbeat);
    }

    Simulator::Stop(Seconds(g_simTime + 0.5));
    Simulator::Run();
    Simulator::Destroy();

    std::cout << "BLE links created total=" << g_linkCreateCount << std::endl;

    // Per-node forwarding summary — verbose only
    if (g_debugVerbose) {
        std::cout << "Flood forwarding summary:" << std::endl;
        for (uint32_t i = 0; i < g_nNodes; ++i)
        {
            std::cout << "  Node " << i << ": rx=" << g_nodeRecvCount[i]
                      << " dupDrop=" << g_nodeDupDropCount[i]
                      << " ttlDrop=" << g_nodeTtlDropCount[i]
                      << " fwd=" << g_nodeFwdCount[i]
                      << " sendFail=" << g_nodeSendFailCount[i] << std::endl;
        }
        std::cout << "BLE test done. TX=" << g_txCount << " RX=" << g_rxCount << std::endl;
    }

    // ---- BLE MAC-level final summary ----
    uint64_t totalSkip = 0;
    uint64_t totalDrop = 0;
    uint64_t totalRxErr = 0;
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (g_debugVerbose) {
            std::cout << "  BLE Node " << i
                      << ": tx=" << g_nodeBleMacTx[i]
                      << " txDrp=" << g_nodeBleMacTxDrop[i]
                      << " rx=" << g_nodeBleMacRx[i]
                      << " rxErr=" << g_nodeBleMacRxErr[i]
                      << " skip=" << g_nodeTxWinSkip[i]
                      << std::endl;
        }
        totalSkip  += g_nodeTxWinSkip[i];
        totalDrop  += g_nodeBleMacTxDrop[i];
        totalRxErr += g_nodeBleMacRxErr[i];
    }

    PrintRouteSnapshotToDst();

    // Payload / bitrate sanity check (verbose only)
    if (g_debugVerbose) {
        double txTimeUs = (g_packetSize + 13.0 + 9.0 - 1.0) * 8.0 / 4.0; // us
        double connIntervalUs = g_nbConnInterval * 1250.0;
        double txWindowUs = 5000.0;
        std::cout << "Payload/bitrate check:"
                  << " payload=" << g_packetSize << "B"
                  << " + FloodHdr=13B + BLE-MAC-hdr~9B = "
                  << (g_packetSize + 13 + 9) << "B total"
                  << " | tx_time=" << txTimeUs << "us"
                  << " | connInterval=" << connIntervalUs << "us"
                  << " | txWindow=" << txWindowUs << "us"
                  << " | fits_in_window=" << (txTimeUs < txWindowUs ? "YES" : "NO")
                  << " | MTU=255B cap=" << (g_packetSize + 13 <= 255 ? "OK" : "EXCEEDED")
                  << std::endl;
    }

    // ---- CONCLUSION ----
    {
        const char* routingName =
            (g_routingMode == RoutingMode::FLOOD)  ? "FLOOD"  :
            (g_routingMode == RoutingMode::AODV)   ? "AODV"   :
            (g_routingMode == RoutingMode::AOMDV)  ? "AOMDV"  : "UNKNOWN";

        uint64_t totalRelayDrop = 0;
        for (uint32_t i = 0; i < g_nNodes; ++i)
            totalRelayDrop += g_nodeRelayDrop[i];

        double pdr = (g_sourceSeq > 0)
                     ? 100.0 * static_cast<double>(g_dstDeliveredCount) /
                               static_cast<double>(g_sourceSeq)
                     : 0.0;

        // Path metrics (computed from delivered packets)
        double avgHops      = 0.0;
        double avgOwdMs     = 0.0;
        double avgHopDelayMs = 0.0;
        double minHopDelayMs = 0.0;
        double estConnWaitMs = 0.0;
        double estServiceMs  = 0.0;
        if (g_dstDeliveredCount > 0) {
            avgHops  = static_cast<double>(g_dstHopSum) /
                       static_cast<double>(g_dstDeliveredCount);
            avgOwdMs = static_cast<double>(g_dstLatencySumUs) /
                       static_cast<double>(g_dstDeliveredCount) / 1000.0;
            if (g_hopDelayCount > 0) {
                avgHopDelayMs = static_cast<double>(g_hopDelaySumUs) /
                                static_cast<double>(g_hopDelayCount) / 1000.0;
                minHopDelayMs = static_cast<double>(g_hopDelayMinUs) / 1000.0;
            }
            estConnWaitMs = std::max(0.0, avgOwdMs - avgHops * minHopDelayMs);
            estServiceMs  = std::max(0.0, avgOwdMs - estConnWaitMs);
        }

        std::cout << "\n=== CONCLUSION ===" << std::endl;
        BleLinkManager::PrintCeDiag();
        std::cout << "  Routing       : " << routingName << std::endl;
        std::cout << "  Nodes         : " << g_nNodes
                  << "  src=" << g_srcNode << "  dst=" << g_dstNode << std::endl;
        std::cout << "  SimTime       : " << g_simTime << "s" << std::endl;
        std::cout << "  Pkts sent     : " << g_sourceSeq << std::endl;
        std::cout << "  Pkts delivered: " << g_dstDeliveredCount << std::endl;
        std::cout << "  PDR           : " << std::fixed << std::setprecision(1)
                  << pdr << "%" << std::endl;
        if (g_dstDeliveredCount > 0) {
            std::cout << "  Avg OWD       : " << std::fixed << std::setprecision(1)
                      << avgOwdMs << " ms" << std::endl;
            std::cout << "  Avg hops      : " << std::fixed << std::setprecision(1)
                      << avgHops << std::endl;
            std::cout << "  OWD breakdown : service=" << std::setprecision(1)
                      << estServiceMs << " ms"
                      << " + conn-wait(est)=" << estConnWaitMs << " ms" << std::endl;
            std::cout << "  Per-hop delay : avg=" << std::setprecision(1)
                      << avgHopDelayMs << " ms"
                      << "  min=" << minHopDelayMs << " ms" << std::endl;
        }
        std::cout << "  BLE txWinSkip : " << totalSkip << std::endl;
        std::cout << "  BLE txDrop    : " << totalDrop << std::endl;
        std::cout << "  BLE rxErr     : " << totalRxErr << std::endl;
        std::cout << "  App relay-drops: " << totalRelayDrop << std::endl;
        if (g_biriBiri) {
            uint32_t cigActive    = 0;
            uint32_t cigBusyMiss  = 0;
            for (auto& kv : g_cisPath) {
                if (kv.second.cigBbm && kv.second.cigBbm->HasCig()) {
                    cigActive++;
                    cigBusyMiss += kv.second.cigBbm->GetCigBusyMissCount();
                }
            }
            std::cout << "  CIS path hops : " << g_cisPath.size() << std::endl;
            std::cout << "  CIG active    : " << cigActive << " hops" << std::endl;
            std::cout << "  CIG busy-miss : " << cigBusyMiss
                      << " events (radio busy at ISO anchor)" << std::endl;
            if (g_cisBgCiMult > 0.0)
                std::cout << "  CIS bg-slowed : " << g_cisSlowedLinks.size()
                          << " links  CI=" << g_cisBgPrimeSlots
                          << "slots (" << std::fixed << std::setprecision(3)
                          << (g_cisBgPrimeSlots * 1.25) << " ms)"
                          << "  target was " << (g_nbConnInterval * 1.25 * g_cisBgCiMult)
                          << " ms" << std::endl;
        }
        if (g_superframe) {
            uint32_t sfPathCe = 0, sfPathSkip = 0, sfMaintCe = 0;
            for (uint32_t i = 0; i < g_nNodes; ++i) {
                auto bbm = GetBleDevice(i)->GetBBManager();
                if (bbm->HasSuperframe()) {
                    sfPathCe   += bbm->GetSfPathCeCount();
                    sfPathSkip += bbm->GetSfPathSkipCount();
                    sfMaintCe  += bbm->GetSfMaintCeCount();
                }
            }
            std::cout << "  SF path-CEs   : " << sfPathCe << std::endl;
            std::cout << "  SF path-skips : " << sfPathSkip << std::endl;
            std::cout << "  SF maint-CEs  : " << sfMaintCe << std::endl;
        }
        std::cout << "==================" << std::endl;
    }

    return 0;
}
#endif // BLE_SUITE_SKIP_MAIN
