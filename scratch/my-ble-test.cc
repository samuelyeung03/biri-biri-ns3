#include "ns3/applications-module.h"
#include "ns3/ble-helper.h"
#include "ns3/ble-bb-manager.h"
#include "ns3/ble-latency-tag.h"
#include "ns3/ble-link-manager.h"
#include "ns3/ble-mac-header.h"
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
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Credit-based saturating source (needs only ns3 headers + the BLE constants
// pulled in transitively via ble-bb-manager.h / ble-link-manager.h above).
// Does NOT depend on the deleted AodvRouting.h.
#include "../biri-biri/src/mesh/BackpressureSource.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("MyBleTest");

class FloodHeader : public Header
{
  public:
    FloodHeader()
        : m_origin(0),
          m_seq(0),
                    m_ttl(0),
                    m_prevHop(UINT32_MAX),
                                        m_dst(UINT32_MAX),
                                        m_hops(0),
                                        m_srcTxUs(0),
                                        m_lastTxUs(0)
    {
    }

                FloodHeader(uint32_t origin,
                                        uint32_t seq,
                                        uint8_t ttl,
                                        uint32_t prevHop,
                                        uint32_t dst,
                                        uint8_t hops,
                                        uint32_t srcTxUs,
                                        uint32_t lastTxUs)
        : m_origin(origin),
          m_seq(seq),
                    m_ttl(ttl),
                    m_prevHop(prevHop),
                                        m_dst(dst),
                                        m_hops(hops),
                                        m_srcTxUs(srcTxUs),
                                        m_lastTxUs(lastTxUs)
    {
    }

    static TypeId GetTypeId()
    {
        static TypeId tid =
            TypeId("FloodHeader").SetParent<Header>().AddConstructor<FloodHeader>();
        return tid;
    }

    TypeId GetInstanceTypeId() const override
    {
        return GetTypeId();
    }

    void Serialize(Buffer::Iterator start) const override
    {
        start.WriteHtonU32(m_origin);
        start.WriteHtonU32(m_seq);
        start.WriteU8(m_ttl);
        start.WriteHtonU32(m_prevHop);
        start.WriteHtonU32(m_dst);
        start.WriteU8(m_hops);
        start.WriteHtonU32(m_srcTxUs);
        start.WriteHtonU32(m_lastTxUs);
    }

    uint32_t Deserialize(Buffer::Iterator start) override
    {
        m_origin = start.ReadNtohU32();
        m_seq = start.ReadNtohU32();
        m_ttl = start.ReadU8();
        m_prevHop = start.ReadNtohU32();
        m_dst = start.ReadNtohU32();
        m_hops = start.ReadU8();
        m_srcTxUs = start.ReadNtohU32();
        m_lastTxUs = start.ReadNtohU32();
        return GetSerializedSize();
    }

    uint32_t GetSerializedSize() const override
    {
        return 26;
    }

    void Print(std::ostream& os) const override
    {
        os << "origin=" << m_origin << " seq=" << m_seq << " ttl=" << uint32_t(m_ttl)
            << " prevHop=" << m_prevHop
            << " dst=" << m_dst
            << " hops=" << uint32_t(m_hops)
            << " srcTxUs=" << m_srcTxUs
            << " lastTxUs=" << m_lastTxUs;
    }

    uint32_t GetOrigin() const
    {
        return m_origin;
    }

    uint32_t GetSeq() const
    {
        return m_seq;
    }

    uint8_t GetTtl() const
    {
        return m_ttl;
    }

    uint32_t GetPrevHop() const
    {
        return m_prevHop;
    }

    uint32_t GetDst() const
    {
        return m_dst;
    }

    uint8_t GetHops() const
    {
        return m_hops;
    }

    uint32_t GetSrcTxUs() const
    {
        return m_srcTxUs;
    }

    uint32_t GetLastTxUs() const
    {
        return m_lastTxUs;
    }

    void SetHops(uint8_t hops)
    {
        m_hops = hops;
    }

    void SetSrcTxUs(uint32_t srcTxUs)
    {
        m_srcTxUs = srcTxUs;
    }

    void SetLastTxUs(uint32_t lastTxUs)
    {
        m_lastTxUs = lastTxUs;
    }

    void SetTtl(uint8_t ttl)
    {
        m_ttl = ttl;
    }

  private:
    uint32_t m_origin;
    uint32_t m_seq;
    uint8_t m_ttl;
        uint32_t m_prevHop;
        uint32_t m_dst;
    uint8_t m_hops;
    uint32_t m_srcTxUs;
    uint32_t m_lastTxUs;
};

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
static std::string g_topology = "random";
static uint16_t g_port = 5000;
static uint32_t g_ttl = 6;
static uint32_t g_srcNode = 0;
static uint32_t g_dstNode = UINT32_MAX;
static bool g_dstRelay = false;          // --dstRelay: allow destination to keep relaying
static uint32_t g_sourceSeq = 0;
static bool g_r4BgFlow = false;
static uint32_t g_r4BgSrcNode = UINT32_MAX;
static uint32_t g_r4BgDstNode = UINT32_MAX;
static uint32_t g_r4BgSeq = 0;
static uint32_t g_r4BgPacketSize = 20;
static uint32_t g_r4BgIntervalMs = 1000;
static double g_r4BgStartDelay = 1.0;
static bool g_r4BgStarted = false;
static uint32_t g_r4HighDutyCiUnits = 0;
static uint32_t g_rngRun = 1;
static uint32_t g_rngSeed = 1;
static double g_areaSize = 200.0;
static constexpr uint32_t g_maxTtl = 10; // Enforce maximum flood TTL of 10
static bool g_visualHeartbeat = true;
static AnimationInterface* g_anim = nullptr;
static uint32_t g_lastSourceFwdCount = 0;


static Time g_discoveryInterval = MilliSeconds(100); // adv 100 ms, scan interval 100 ms
static uint32_t g_srcIntervalMs = 100;                // fixed-source interval, 10 packets/s
static Time g_sourceInterval = MilliSeconds(100);
static double g_sourceStopMargin = 2.0;               // final drain-only window for all sources
// Drain-driven watermark source (ported from biri-biri/test). When --saturate
// is set, the BackpressureSource keeps the next-hop BLE link queue primed to a
// small fixed watermark (a couple of fragments), refilling on ACKed local drain
// via the LM TX-complete hook. This keeps the CIG pipeline full so multi-PDU relay
// forwarding can deliver many packets per connection event instead of one
// packet per fixed 100ms SourceTick, while stalls auto-throttle injection.
static bool     g_saturate    = false;
static BackpressureSource g_bpSource;
static bool     g_sourceDrainShape = false;
static uint32_t g_sourceDrainShapeWatermark = 0; // 0 = estimate from source CE capacity
static uint32_t g_sourceDrainShapeIntervalUs = 0; // 0 = infer from route CI
static uint64_t g_sourceDrainShapeQueued = 0;
static uint64_t g_sourceDrainShapeReleased = 0;
static uint64_t g_sourceDrainShapeMaxDepth = 0;
static uint64_t g_sourceDrainShapeWaitSumUs = 0;
static uint64_t g_sourceDrainShapeWaitMaxUs = 0;
static bool     g_roleAwareRouting = false;
static bool     g_roleOrientRandomLinks = false;
static bool     g_roleSwitchHighway = false;
// --fastIso: tie the CIG ISO_Interval to postRouteCi (e.g. 7.5ms) instead of
// the 250ms connInterval. This is the dominant throughput lever — without it
// the CIG fires only 4x/s and throughput is capped near 13kbps regardless of
// the source rate. Off by default to preserve the 100%-PDR baseline.
static bool     g_fastIso      = false;
// (g_cacheWindow removed — seenCache is now a permanent set, no time expiry)
static Time g_linkTimeout = Seconds(3600); // Large supervision timeout — links should never time out during simulation.
static double g_linkTimeoutMs = 3600000.0;  // --linkTimeout: supervision timeout (ms) applied to EVERY link on ALL systems (symmetric connection-loss). Recomputed into g_linkTimeout after CLI parse. Default 3600 s keeps legacy "never drop" behavior.
// (Real BLE spec max is 32s; the simulator warns but accepts larger values.)
static double g_speedMin = 1;          // m/s — slow enough to stay in BLE radio range
static double g_speedMax = 5;          // m/s
static bool g_relayMove = true;          // if true, relay nodes move randomly
static double g_relayPause = 0.0;        // seconds pause between relay waypoints
static double g_relayStepMs = 100.0;     // relay movement update period in ms
static double g_relayWaypointMs = 1000.0; // choose a new waypoint every 1 second
static bool g_noLoss = false;            // --noLoss: disable PHY bit-error model
static std::string g_phyModeArg = "2M";
static BlePhy::PhyMode g_selectedPhyMode = BlePhy::PHY_2M;
static uint32_t g_bpWatermark = 0;        // 0 = estimate from event-window airtime
static bool g_traceFlood = false;        // --traceFlood: per-packet flood routing traces

// Hook set by FloodTest.h after BleNode is available.
// Called at the source node when AODV route discovery completes.
static std::function<void(uint32_t, uint32_t, const std::vector<uint32_t>&)>
    g_onRouteFound;

struct FlowStats
{
    uint64_t sent{0};
    uint64_t delivered{0};
    uint64_t latencySumUs{0};
    uint64_t hopSum{0};
    uint64_t le100{0};
    uint64_t le150{0};
    uint64_t le300{0};
    std::vector<uint64_t> owdSamplesUs;
};

static std::map<uint64_t, FlowStats> g_flowStats;
static std::vector<uint32_t> g_activeRoutePath;

static inline uint64_t
FlowKey(uint32_t src, uint32_t dst)
{
    return (static_cast<uint64_t>(src) << 32) | static_cast<uint64_t>(dst);
}

// ============================================================
//  APPLICATION-LAYER ROUTING  (above BLE)
// ============================================================
// --routing 0 = Flood (default), 1 = AODV, 2 = AOMDV, 3 = DSR
// FLOOD, AODV, AOMDV, and DSR are fully implemented above the BLE link-layer
// using PacketSocket unicast for DATA / RREP and broadcast for RREQ.
enum class RoutingMode : uint8_t { FLOOD = 0, AODV = 1, AOMDV = 2, DSR = 3, STATIC = 4, MESH = 5 };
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

static bool
ParsePhyMode(const std::string& s, BlePhy::PhyMode& mode)
{
    if (s == "1M")
    {
        mode = BlePhy::PHY_1M;
        return true;
    }
    if (s == "2M")
    {
        mode = BlePhy::PHY_2M;
        return true;
    }
    if (s == "CodedS8")
    {
        mode = BlePhy::PHY_CODED_S8;
        return true;
    }
    if (s == "CodedS2")
    {
        mode = BlePhy::PHY_CODED_S2;
        return true;
    }
    return false;
}

static const char*
PhyModeName(BlePhy::PhyMode mode)
{
    switch (mode)
    {
    case BlePhy::PHY_1M:
        return "1M";
    case BlePhy::PHY_2M:
        return "2M";
    case BlePhy::PHY_CODED_S8:
        return "CodedS8";
    case BlePhy::PHY_CODED_S2:
        return "CodedS2";
    default:
        return "unknown";
    }
}

static double
PhyBitrateMbps(BlePhy::PhyMode mode)
{
    switch (mode)
    {
    case BlePhy::PHY_2M:
        return 2.0;
    case BlePhy::PHY_CODED_S8:
        return 0.125;
    case BlePhy::PHY_CODED_S2:
        return 0.5;
    default:
        return 1.0;
    }
}

// First byte of every non-Flood packet — tells the receiver how to parse it.
enum AppPktType : uint8_t {
    PKT_AODV_RREQ      = 0x01,
    PKT_AODV_RREP      = 0x02,
    PKT_AODV_RERR      = 0x03,
    PKT_AODV_DATA      = 0x04,
    PKT_DSR_RREQ       = 0x05,
    PKT_DSR_RREP       = 0x06,
    PKT_DSR_DATA       = 0x07,
    // Highway setup: travels the AODV path; each relay reduces CI on its
    // incoming link, creating a low-latency lane for the src→dst flow.
    PKT_AODV_CI_REDUCE = 0x08,
};

// ---- AODV Route Request  (26 bytes) ----------------------------------------
// type(1) rreqId(4) src(4) srcSeq(4) dst(4) dstSeq(4) hopCount(1) prevHop(4)
class AodvRreqHeader : public Header
{
  public:
    AodvRreqHeader() {}
    AodvRreqHeader(uint32_t rreqId, uint32_t src, uint32_t srcSeq,
                   uint32_t dst,    uint32_t dstSeq, uint8_t hopCount, uint32_t prevHop)
        : m_rreqId(rreqId), m_src(src), m_srcSeq(srcSeq),
          m_dst(dst), m_dstSeq(dstSeq), m_hopCount(hopCount), m_prevHop(prevHop) {}
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("AodvRreqHeader").SetParent<Header>().AddConstructor<AodvRreqHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 26; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_RREQ);
        i.WriteHtonU32(m_rreqId);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_srcSeq);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_dstSeq);
        i.WriteU8(m_hopCount);
        i.WriteHtonU32(m_prevHop);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8(); // type byte
        m_rreqId   = i.ReadNtohU32();
        m_src      = i.ReadNtohU32();
        m_srcSeq   = i.ReadNtohU32();
        m_dst      = i.ReadNtohU32();
        m_dstSeq   = i.ReadNtohU32();
        m_hopCount = i.ReadU8();
        m_prevHop  = i.ReadNtohU32();
        return 26;
    }
    void Print(std::ostream& os) const override {
        os << "AODV-RREQ rreqId=" << m_rreqId << " src=" << m_src << " dst=" << m_dst;
    }
    uint32_t GetRreqId()   const { return m_rreqId; }
    uint32_t GetSrc()      const { return m_src; }
    uint32_t GetSrcSeq()   const { return m_srcSeq; }
    uint32_t GetDst()      const { return m_dst; }
    uint32_t GetDstSeq()   const { return m_dstSeq; }
    uint8_t  GetHopCount() const { return m_hopCount; }
    uint32_t GetPrevHop()  const { return m_prevHop; }
    void SetHopCount(uint8_t h)  { m_hopCount = h; }
    void SetPrevHop(uint32_t p)  { m_prevHop  = p; }
  private:
    uint32_t m_rreqId   = 0;
    uint32_t m_src      = 0;
    uint32_t m_srcSeq   = 0;
    uint32_t m_dst      = 0;
    uint32_t m_dstSeq   = 0;
    uint8_t  m_hopCount = 0;
    uint32_t m_prevHop  = UINT32_MAX;
};

// ---- AODV Route Reply  (18 bytes) ------------------------------------------
// type(1) src(4) dst(4) dstSeq(4) hopCount(1) prevHop(4)
class AodvRrepHeader : public Header
{
  public:
    AodvRrepHeader() {}
    AodvRrepHeader(uint32_t src, uint32_t dst, uint32_t dstSeq,
                   uint8_t hopCount, uint32_t prevHop)
        : m_src(src), m_dst(dst), m_dstSeq(dstSeq),
          m_hopCount(hopCount), m_prevHop(prevHop) {}
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("AodvRrepHeader").SetParent<Header>().AddConstructor<AodvRrepHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 18; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_RREP);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_dstSeq);
        i.WriteU8(m_hopCount);
        i.WriteHtonU32(m_prevHop);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8();
        m_src      = i.ReadNtohU32();
        m_dst      = i.ReadNtohU32();
        m_dstSeq   = i.ReadNtohU32();
        m_hopCount = i.ReadU8();
        m_prevHop  = i.ReadNtohU32();
        return 18;
    }
    void Print(std::ostream& os) const override {
        os << "AODV-RREP src=" << m_src << " dst=" << m_dst << " hops=" << (int)m_hopCount;
    }
    uint32_t GetSrc()      const { return m_src; }
    uint32_t GetDst()      const { return m_dst; }
    uint32_t GetDstSeq()   const { return m_dstSeq; }
    uint8_t  GetHopCount() const { return m_hopCount; }
    uint32_t GetPrevHop()  const { return m_prevHop; }
    void SetHopCount(uint8_t h)  { m_hopCount = h; }
    void SetPrevHop(uint32_t p)  { m_prevHop  = p; }
  private:
    uint32_t m_src      = 0;
    uint32_t m_dst      = 0;
    uint32_t m_dstSeq   = 0;
    uint8_t  m_hopCount = 0;
    uint32_t m_prevHop  = UINT32_MAX;
};

// ---- AODV Route Error  (9 bytes) -------------------------------------------
// type(1) unreachDst(4) dstSeq(4)
class AodvRerrHeader : public Header
{
  public:
    AodvRerrHeader() {}
    AodvRerrHeader(uint32_t unreachDst, uint32_t dstSeq)
        : m_unreachDst(unreachDst), m_dstSeq(dstSeq) {}
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("AodvRerrHeader").SetParent<Header>().AddConstructor<AodvRerrHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 9; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_RERR);
        i.WriteHtonU32(m_unreachDst);
        i.WriteHtonU32(m_dstSeq);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8();
        m_unreachDst = i.ReadNtohU32();
        m_dstSeq     = i.ReadNtohU32();
        return 9;
    }
    void Print(std::ostream& os) const override {
        os << "AODV-RERR unreachDst=" << m_unreachDst;
    }
    uint32_t GetUnreachDst() const { return m_unreachDst; }
    uint32_t GetDstSeq()     const { return m_dstSeq; }
  private:
    uint32_t m_unreachDst = 0;
    uint32_t m_dstSeq     = 0;
};

// ---- AODV Data  (26 bytes) -------------------------------------------------
// type(1) src(4) dst(4) seq(4) srcTxUs(4) nextHop(4) hops(1) lastTxUs(4)
class AodvDataHeader : public Header
{
  public:
    AodvDataHeader() {}
        AodvDataHeader(uint32_t src, uint32_t dst, uint32_t seq, uint32_t srcTxUs, uint32_t nextHop)
                : m_src(src), m_dst(dst), m_seq(seq), m_srcTxUs(srcTxUs), m_nextHop(nextHop),
                  m_hops(0), m_lastTxUs(srcTxUs) {}
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("AodvDataHeader").SetParent<Header>().AddConstructor<AodvDataHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 26; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_DATA);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_seq);
        i.WriteHtonU32(m_srcTxUs);
        i.WriteHtonU32(m_nextHop);
        i.WriteU8(m_hops);
        i.WriteHtonU32(m_lastTxUs);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8();
        m_src      = i.ReadNtohU32();
        m_dst      = i.ReadNtohU32();
        m_seq      = i.ReadNtohU32();
        m_srcTxUs  = i.ReadNtohU32();
        m_nextHop  = i.ReadNtohU32();
        m_hops     = i.ReadU8();
        m_lastTxUs = i.ReadNtohU32();
        return 26;
    }
    void Print(std::ostream& os) const override {
        os << "AODV-DATA src=" << m_src << " dst=" << m_dst << " seq=" << m_seq
           << " nextHop=" << m_nextHop;
    }
    uint32_t GetSrc()     const { return m_src; }
    uint32_t GetDst()     const { return m_dst; }
    uint32_t GetSeq()     const { return m_seq; }
    uint32_t GetSrcTxUs() const { return m_srcTxUs; }
    uint32_t GetNextHop()  const { return m_nextHop; }
    uint8_t  GetHops()     const { return m_hops; }
    uint32_t GetLastTxUs() const { return m_lastTxUs; }
    void SetNextHop(uint32_t nh) { m_nextHop  = nh; }
    void SetHops(uint8_t h)      { m_hops     = h; }
    void SetLastTxUs(uint32_t t) { m_lastTxUs = t; }
  private:
    uint32_t m_src      = 0;
    uint32_t m_dst      = 0;
    uint32_t m_seq      = 0;
    uint32_t m_srcTxUs  = 0;
    uint32_t m_nextHop  = UINT32_MAX;
    uint8_t  m_hops     = 0;
    uint32_t m_lastTxUs = 0;
};

// ---- AODV CI-Reduce (highway setup)  (17 bytes) ----------------------------
// type(1) src(4) dst(4) nextHop(4) prevHop(4)
// Travels the src→dst unicast path.  Each relay reduces CI on its incoming
// link (prevHop→self) and forwards to nextHop.
class AodvCiReduceHeader : public Header
{
  public:
    AodvCiReduceHeader() {}
    AodvCiReduceHeader(uint32_t src, uint32_t dst, uint32_t nextHop, uint32_t prevHop)
        : m_src(src), m_dst(dst), m_nextHop(nextHop), m_prevHop(prevHop) {}
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("AodvCiReduceHeader")
            .SetParent<Header>().AddConstructor<AodvCiReduceHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 17; }
    void Serialize(Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_CI_REDUCE);
        i.WriteHtonU32(m_src);
        i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_nextHop);
        i.WriteHtonU32(m_prevHop);
    }
    uint32_t Deserialize(Buffer::Iterator i) override {
        i.ReadU8();
        m_src     = i.ReadNtohU32();
        m_dst     = i.ReadNtohU32();
        m_nextHop = i.ReadNtohU32();
        m_prevHop = i.ReadNtohU32();
        return 17;
    }
    void Print(std::ostream& os) const override {
        os << "CI-REDUCE src=" << m_src << " dst=" << m_dst
           << " via=" << m_nextHop << " from=" << m_prevHop;
    }
    uint32_t GetSrc()     const { return m_src; }
    uint32_t GetDst()     const { return m_dst; }
    uint32_t GetNextHop() const { return m_nextHop; }
    uint32_t GetPrevHop() const { return m_prevHop; }
    void SetNextHop(uint32_t nh) { m_nextHop = nh; }
    void SetPrevHop(uint32_t ph) { m_prevHop = ph; }
  private:
    uint32_t m_src     = 0;
    uint32_t m_dst     = 0;
    uint32_t m_nextHop = UINT32_MAX;
    uint32_t m_prevHop = UINT32_MAX;
};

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

class SourceDrainHeader : public Header {
public:
    uint32_t m_origSeq{0};
    uint32_t m_queuedUs{0};
    uint32_t m_emitUs{0};
    uint16_t m_fragSeqLow{0};
    uint8_t  m_stream{0};
    uint8_t  m_flags{0};

    enum : uint8_t
    {
        STREAM_MAGIC = 0xa0,
        FLAG_SOURCE_SHAPED = 0x01
    };

    static TypeId GetTypeId() {
        static TypeId tid = TypeId("SourceDrainHeader")
            .SetParent<Header>().AddConstructor<SourceDrainHeader>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 16; }
    void Serialize(Buffer::Iterator it) const override {
        it.WriteHtonU32(m_origSeq);
        it.WriteHtonU32(m_queuedUs);
        it.WriteHtonU32(m_emitUs);
        it.WriteHtonU16(m_fragSeqLow);
        it.WriteU8(m_stream);
        it.WriteU8(m_flags);
    }
    uint32_t Deserialize(Buffer::Iterator it) override {
        m_origSeq = it.ReadNtohU32();
        m_queuedUs = it.ReadNtohU32();
        m_emitUs = it.ReadNtohU32();
        m_fragSeqLow = it.ReadNtohU16();
        m_stream = it.ReadU8();
        m_flags = it.ReadU8();
        return 16;
    }
    void Print(std::ostream& os) const override {
        os << "source-drain origSeq=" << m_origSeq
           << " queuedUs=" << m_queuedUs
           << " emitUs=" << m_emitUs
           << " stream=" << static_cast<uint32_t>(m_stream & 0x0fu)
           << " flags=0x" << std::hex << static_cast<uint32_t>(m_flags) << std::dec;
    }

    bool IsSourceShaped() const {
        return ((m_stream & 0xf0u) == STREAM_MAGIC) &&
               ((m_flags & FLAG_SOURCE_SHAPED) != 0);
    }
};

// g_llFragPayload: max app payload bytes per LL PDU when L2CAP fragmentation
// is enabled.  0 = disabled (legacy, one full packet per LL PDU).
// Compute per-suite as: floor((txWindow_us - T_IFS_us - ACK_tx_us) / 2)
// minus BleMacHeader + AodvDataHeader + FragHeader overhead.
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
    uint64_t bytes{0};    // sum of reassembled chunk sizes = true SDU size
    uint64_t fragOwdSumUs{0};
};
static std::vector<std::map<uint64_t, FragState>> g_fragBuf;

struct SourceDrainFragment
{
    uint32_t srcNode{0};
    uint32_t dstNode{0};
    uint32_t fragSeq{0};
    uint32_t origSeq{0};
    uint32_t srcTxUs{0};
    uint32_t queuedUs{0};
    Ptr<Packet> pkt;
};

static std::deque<SourceDrainFragment> g_sourceDrainQueue;
static uint32_t g_sourceDrainInFlight = 0;
static uint32_t g_sourceDrainWatermarkActive = 0;
static bool g_sourceDrainScheduled = false;
static BleLinkManager* g_sourceDrainRegisteredLm = nullptr;

static void
ResetSourceDrainShapeState()
{
    g_sourceDrainQueue.clear();
    g_sourceDrainInFlight = 0;
    g_sourceDrainWatermarkActive = 0;
    g_sourceDrainScheduled = false;
    g_sourceDrainRegisteredLm = nullptr;
    g_sourceDrainShapeQueued = 0;
    g_sourceDrainShapeReleased = 0;
    g_sourceDrainShapeMaxDepth = 0;
    g_sourceDrainShapeWaitSumUs = 0;
    g_sourceDrainShapeWaitMaxUs = 0;
}

// ============================================================
//  AODV data structures
// ============================================================
struct AodvRoute {
    uint32_t nextHop  = UINT32_MAX;
    uint32_t hopCount = UINT32_MAX;
    uint32_t dstSeq   = 0;
    bool     valid    = false;
    Time     expiry;
};
// BLE mesh is much slower than WiFi: with 80ms connection intervals,
// a 9-hop path takes ~9 x (up to 1s queuing) = up to ~10s one-way.
// Route and discovery timeouts must be large enough to cover this.
static constexpr uint32_t AODV_ROUTE_TIMEOUT_MS    = 30000; // route lifetime (30s)
static constexpr uint32_t AODV_DISCOVERY_TIMEOUT_MS = 60000; // max wait for RREP (BLE mesh is slow)
// RFC 3561: RREQ_RETRIES=3, retry every NET_TRAVERSAL_TIME
static constexpr uint32_t AODV_RREQ_RETRIES         = 3;
static constexpr uint32_t AODV_RETRY_INTERVAL_MS    = 15000; // 15s per retry (BLE end-to-end can take 30+s)
// Maximum pending packets per-dst while discovering route.
// BLE can drain ~12 pkt/s per link; a burst of 300+ packets blocks the link
// for 30+ seconds and starves all intermediate-node forwarding queues.
static constexpr uint32_t AODV_MAX_PENDING           = 10;

// STATIC routing (Mind-the-Gap / IPv6-over-BLE baselines): a precomputed
// shortest-path tree with no reactive discovery. Prepopulates g_aodvTable so the
// AODV data plane forwards without RREQ/RREP. Defined below near ShortestPathHops.
static bool g_staticRoutesBuilt = false;
static void BuildStaticRoutesToDst(uint32_t dst);
static void MaybeBuildStaticRoutes();

// ---- Bluetooth Mesh managed-flooding baseline (connectionless advertising bearer) ----
static uint32_t g_meshTtl           = 6;    // --meshTtl: network-layer TTL (max relay hops)
static double   g_meshRelayFraction = 1.0;  // --meshRelayFraction: fraction of nodes with the relay feature
static uint32_t g_meshTxCount       = 1;    // --meshTxCount: (re)transmits per originated/relayed msg; cycles adv channels 37/38/39
static double   g_meshTxIntervalMs  = 20.0; // --meshTxIntervalMs: spacing between successive (re)transmits
static uint32_t g_meshCacheSize     = 0;    // --meshCacheSize: message-cache bound per node (0 = unbounded)
static std::vector<bool>          g_isMeshRelay; // per-node relay feature
static Ptr<UniformRandomVariable> g_meshRv;      // relay selection + 0-10ms advertising delay
// Lower-Transport segmentation & reassembly (SAR): a mesh Network PDU on the adv bearer
// carries only ~11 B unsegmented, so a media-size SDU is segmented into g_meshSegPayload-byte
// segments that each flood independently and are reassembled at the destination.
static uint32_t g_meshSegPayload   = 0;       // --meshSegPayload: segment payload bytes (0 = no SAR)
static double   g_meshSarTimeoutMs = 10000.0; // --meshSarTimeoutMs: reassembly discard timeout
struct MeshSarEntry
{
    uint32_t          total = 0;
    uint32_t          got   = 0;
    std::vector<bool> mask;
    uint64_t          srcTxUs = 0;
    uint32_t          hops = 0;
    Time              firstSeen;
    bool              delivered = false;
};
static std::map<uint64_t, MeshSarEntry> g_meshSar; // dst reassembly, key=(origin<<32)|seq
// RFC 3561 §6.3: intermediate nodes add a random jitter before rebroadcasting
// RREQ to avoid synchronized flooding. Range: 0..RREQ_JITTER_MAX_MS.
// Use 1-3 connection intervals so the jitter is meaningful on BLE timescales.
static constexpr uint32_t AODV_RREQ_JITTER_MAX_MS   = 240; // ~3 × 80ms conn interval

// Per-node route tables: g_aodvTable[nodeId][dstNode] = AodvRoute
static std::vector<std::unordered_map<uint32_t, AodvRoute>> g_aodvTable;
// Per-node own sequence number (incremented when originating RREP or on send)
static std::vector<uint32_t> g_aodvOwnSeq;
// Per-node RREQ ID counter
static std::vector<uint32_t> g_aodvRreqId;
// Seen-RREQ cache: (src<<32)|rreqId
static std::vector<std::unordered_set<uint64_t>> g_aodvRreqSeen;
// Pending data waiting for route: nodeId -> queue of (payload, dst, seq, srcTxUs, expiry)
struct PendingPkt {
    Ptr<Packet> payload;
    uint32_t dst;
    uint32_t seq;
    uint32_t srcTxUs;
    Time     expiry;
};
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
//  AOMDV data structures (mode 2)
// ============================================================
struct AomdvRoute
{
    uint32_t nextHop = UINT32_MAX;
    uint32_t hopCount = UINT32_MAX;
    uint32_t dstSeq = 0;
    bool valid = false;
    Time expiry;
};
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
// Superframe period in 1.25ms units (maintenance window + path data window).
// 160 units = 200 ms.  Path CI reuses g_postRouteCiUnits (or 6 if disabled).
static uint32_t g_sfPeriodUnits = 160;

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
static uint64_t g_lastCigHops = 0;
static uint64_t g_lastCigIsoUs = 0;
static uint64_t g_lastCigSubOffsetUs = 0;
static uint64_t g_lastCigHopSpacingUs = 0;
static uint64_t g_lastCigWindowUs = 0;
static uint64_t g_lastCigPathSpanUs = 0;
static uint64_t g_lastCigScheduleEndUs = 0;
static bool     g_lastCigPipelineFitsIso = true;
static uint64_t g_lastCigAdjacentPairSpanUs = 0;
static uint64_t g_lastCigAdjacentPairGuardUs = 0;
static bool     g_lastCigAdjacentPairFitsIso = true;
static uint64_t g_lastRoleSwitchHighwayHops = 0;
static uint64_t g_lastRoleSwitchHighwaySkips = 0;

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
static std::string g_ciPolicy = "static"; // static or random, applied to initial background links
static uint32_t g_ciMinUnits = 0;          // 0 = use g_nbConnInterval
static uint32_t g_ciMaxUnits = 0;          // 0 = use g_nbConnInterval
static Ptr<UniformRandomVariable> g_ciPolicyRv;
// Hook set by FloodTest.h: called when a CI-reduce packet arrives at a relay.
static std::function<void(uint32_t nodeId, uint32_t prevHop, uint32_t newCiUnits)>
    g_onCiReduce;
// Per-node set of already-assigned TX-window offset slots.
// Used by TryCreateDynamicLinks to avoid assigning the same slot to two
// connections on the same node (which would cause a permanent skip cascade).
static std::vector<std::set<uint32_t>> g_nodeUsedSlots;
// Maps (min_node, max_node) -> TX-window slot, for cleanup when links are dropped.
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_linkSlotMap;

// Nordic-realistic interleaved scheduling: per-node count of path links assigned.
// Used to compute staggered CE offsets within the path connection interval.
static std::vector<uint32_t> g_nodePathLinkCount;
// Per-node: absolute time (us) when the first path link's CE was anchored.
// Used to phase-synchronize subsequent path links on the same node.
static std::vector<uint64_t> g_nodePathAnchorUs;
// T_IFS (inter-frame space) in milliseconds - BLE spec 150us.
static constexpr double T_IFS_MS = 0.15;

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
static std::vector<uint32_t>              g_nodeLinkDropCount; // stat: BLE links torn down by supervision timeout, per node (symmetric-timeout evidence)

// Fired by BleBBManager::ForwardLinkDrop (supervision-timeout teardown). Bound per node
// via MakeBoundCallback so connection-loss is counted identically for every system.
static void
OnLinkDropped (uint32_t nodeId, Ptr<BleLinkManager> /*lm*/)
{
    if (nodeId < g_nodeLinkDropCount.size ())
        g_nodeLinkDropCount[nodeId]++;
}

static void DrainRelayBuffer(uint32_t fromNode); // forward declaration

// End-to-end path metrics (computed from packets first-received at dst).
static uint64_t g_dstDeliveredCount = 0;
static uint64_t g_dstLatencySumUs = 0;
static uint64_t g_dstHopSum = 0;
static std::vector<uint64_t> g_dstOwdSamplesUs;
static uint64_t g_dstOwdLe100Ms = 0;
static uint64_t g_dstOwdLe150Ms = 0;
static uint64_t g_dstOwdLe300Ms = 0;
static uint64_t g_hopDelayCount = 0;
static uint64_t g_hopDelaySumUs = 0;
static uint64_t g_hopDelayMinUs = std::numeric_limits<uint64_t>::max();
static bool     g_debugVerbose  = false; // set true by --debug=verbose

// Optional per-packet delivery hook for multi-stream test suites.
// Called whenever a new (non-duplicate) data packet is delivered to g_dstNode.
// Args: nodeId, payload size (bytes, after routing header strip), OWD (µs).
// Set by ble-suite-rtc.cc; nullptr by default (no-op).
static std::function<void(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs, uint32_t origSeq)>
    g_perPktDeliveryHook;
static std::function<void(uint32_t nodeId, uint32_t pktSize, uint64_t owdUs, uint32_t origSeq)>
    g_perFragmentDeliveryHook;
static std::function<void(uint32_t nodeId,
                          uint32_t pktSize,
                          uint64_t genToRxUs,
                          uint64_t firstTxToRxUs,
                          uint64_t lastHopToRxUs,
                          uint64_t genToFirstTxUs,
                          uint64_t genToFirstRelayRxUs,
                          uint64_t routeToNetDeviceUs,
                          uint64_t netDeviceQueueUs,
                          uint64_t bbToLmUs,
                          uint64_t lmQueueUs,
                          uint64_t lmEventWaitUs,
                          uint64_t lmInEventWaitUs,
                          uint64_t txPrepUs,
                          uint64_t txAirUs,
                          uint64_t txToRxStartUs,
                          uint64_t rxAirUs,
                          uint64_t rxEndToMacUs,
                          uint64_t macToRouteUs,
                          uint32_t bleHopCount,
                          uint32_t pduAttempts,
	                          uint32_t fragSeq,
	                          uint8_t fragIdx,
	                          uint8_t fragTotal,
	                          uint32_t origSeq,
                              uint32_t sourceDrainWaitUs,
                              uint32_t sourceDrainQueuedUs,
                              uint32_t sourceDrainEmitUs,
	                          const BleLatencyTag& latencyTag)>
    g_perFragmentLatencyHook;

struct DataLatencyTiming
{
    uint32_t srcTxUs{0};
    uint32_t firstTxUs{0};       // source routing handoff to BLE path
    uint32_t lastTxUs{0};        // most recent relay/source handoff
    uint32_t firstRelayRxUs{0};  // first relay receive/forward processing time
};

static std::unordered_map<uint32_t, DataLatencyTiming> g_dataLatencyTiming;

static void
MarkDataSourceHandoff(uint32_t seq, uint32_t srcTxUs)
{
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    auto& t = g_dataLatencyTiming[seq];
    t.srcTxUs = srcTxUs;
    if (t.firstTxUs == 0)
        t.firstTxUs = nowUs;
    t.lastTxUs = nowUs;
}

static void
MarkDataRelayHandoff(uint32_t seq, uint32_t srcTxUs)
{
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    auto& t = g_dataLatencyTiming[seq];
    if (t.srcTxUs == 0)
        t.srcTxUs = srcTxUs;
    if (t.firstTxUs == 0)
        t.firstTxUs = nowUs;
    if (t.firstRelayRxUs == 0)
        t.firstRelayRxUs = nowUs;
    t.lastTxUs = nowUs;
}

static uint32_t
PeekOrigSeqForLatency(Ptr<Packet> pkt, uint32_t fallbackSeq)
{
    if (pkt && g_llFragPayload > 0 &&
        pkt->GetSize() >= FragHeader().GetSerializedSize())
    {
        Ptr<Packet> copy = pkt->Copy();
        FragHeader fh;
        copy->RemoveHeader(fh);
        return fh.m_origSeq;
    }
    return fallbackSeq;
}

struct SourceDrainStamp
{
    uint32_t queuedUs{0};
    uint32_t emitUs{0};
};

static SourceDrainStamp
RemoveSourceDrainHeaderIfPresent(Ptr<Packet> pkt)
{
    SourceDrainStamp stamp;
    if (!pkt || pkt->GetSize() < SourceDrainHeader().GetSerializedSize() + FragHeader().GetSerializedSize())
        return stamp;

    SourceDrainHeader sh;
    Ptr<Packet> copy = pkt->Copy();
    copy->RemoveHeader(sh);
    if (!sh.IsSourceShaped())
        return stamp;

    pkt->RemoveHeader(sh);
    stamp.queuedUs = sh.m_queuedUs;
    stamp.emitUs = sh.m_emitUs;
    return stamp;
}

static void
AddOrReplaceBleLatencyTag(Ptr<Packet> pkt, BleLatencyTag& tag, bool replace)
{
    if (!pkt)
        return;
    if (replace)
        pkt->ReplacePacketTag(tag);
    else
        pkt->AddPacketTag(tag);
}

static void
StampBleLatencySourceHandoff(Ptr<Packet> pkt,
                             uint32_t fragSeq,
                             uint32_t origSeq,
                             uint32_t srcNode,
                             uint32_t dstNode,
                             uint32_t srcTxUs,
                             uint32_t sourceDrainQueuedUs = 0,
                             uint32_t sourceDrainEmitUs = 0)
{
    if (!pkt)
        return;
    BleLatencyTag tag;
    bool have = pkt->PeekPacketTag(tag);
    if (!have || tag.GetFragSeq() != fragSeq)
    {
        tag.Init(fragSeq, origSeq, srcNode, dstNode, srcTxUs);
        have = false;
    }
    if (sourceDrainQueuedUs > 0 && sourceDrainEmitUs >= sourceDrainQueuedUs)
    {
        tag.SetSourceDrain(sourceDrainQueuedUs, sourceDrainEmitUs);
    }
    tag.StampRouteHandoff(
        static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
    AddOrReplaceBleLatencyTag(pkt, tag, have);
}

static void
StampBleLatencyRelayHandoff(Ptr<Packet> pkt)
{
    if (!pkt)
        return;
    BleLatencyTag tag;
    if (pkt->PeekPacketTag(tag))
    {
        tag.StampRouteHandoff(
            static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
        pkt->ReplacePacketTag(tag);
    }
}

// Network setup time: time of last BLE link creation (µs since sim start).
static uint64_t g_lastLinkCreateTimeUs = 0;
// Network convergence time: time of first data delivery at dst (µs since sim start).
static uint64_t g_firstDeliveryTimeUs  = 0;

static void
RecordDstDelivery(uint64_t owdUs, uint32_t hops)
{
    g_dstLatencySumUs += owdUs;
    g_dstHopSum += hops;
    g_dstDeliveredCount++;
    g_dstOwdSamplesUs.push_back(owdUs);
    if (owdUs <= 100000ULL)
        g_dstOwdLe100Ms++;
    if (owdUs <= 150000ULL)
        g_dstOwdLe150Ms++;
    if (owdUs <= 300000ULL)
        g_dstOwdLe300Ms++;
    if (g_firstDeliveryTimeUs == 0)
        g_firstDeliveryTimeUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
}

static double
PercentileMs(const std::vector<uint64_t>& sortedUs, double q)
{
    if (sortedUs.empty())
    {
        return 0.0;
    }
    q = std::max(0.0, std::min(1.0, q));
    const double pos = std::ceil(q * static_cast<double>(sortedUs.size())) - 1.0;
    const size_t idx = static_cast<size_t>(std::max(0.0, pos));
    return static_cast<double>(sortedUs[std::min(idx, sortedUs.size() - 1)]) / 1000.0;
}

static void
RecordFlowSent(uint32_t src, uint32_t dst)
{
    g_flowStats[FlowKey(src, dst)].sent++;
}

static void
RecordFlowDelivery(uint32_t src, uint32_t dst, uint64_t owdUs, uint32_t hops)
{
    FlowStats& fs = g_flowStats[FlowKey(src, dst)];
    fs.delivered++;
    fs.latencySumUs += owdUs;
    fs.hopSum += hops;
    fs.owdSamplesUs.push_back(owdUs);
    if (owdUs <= 100000ULL)
        fs.le100++;
    if (owdUs <= 150000ULL)
        fs.le150++;
    if (owdUs <= 300000ULL)
        fs.le300++;
}

static double
FlowPdrPct(const FlowStats& fs)
{
    return fs.sent ? (100.0 * static_cast<double>(fs.delivered) /
                      static_cast<double>(fs.sent)) : 0.0;
}

static double
FlowAvgOwdMs(const FlowStats& fs)
{
    return fs.delivered ? (static_cast<double>(fs.latencySumUs) /
                           static_cast<double>(fs.delivered) / 1000.0)
                        : 0.0;
}

static double
FlowAvgHops(const FlowStats& fs)
{
    return fs.delivered ? (static_cast<double>(fs.hopSum) /
                           static_cast<double>(fs.delivered))
                        : 0.0;
}

static double
FlowDeadlinePct(const FlowStats& fs, uint64_t count)
{
    return fs.sent ? (100.0 * static_cast<double>(count) /
                      static_cast<double>(fs.sent)) : 0.0;
}

static double
FlowP99OwdMs(const FlowStats& fs)
{
    if (fs.owdSamplesUs.empty())
        return 0.0;
    std::vector<uint64_t> sorted = fs.owdSamplesUs;
    std::sort(sorted.begin(), sorted.end());
    return PercentileMs(sorted, 0.99);
}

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
GetDataRoutingHeaderSize()
{
    switch (g_routingMode)
    {
    case RoutingMode::FLOOD:
        return FloodHeader().GetSerializedSize();
    case RoutingMode::AODV:
    case RoutingMode::AOMDV:
        return AodvDataHeader().GetSerializedSize();
    default:
        return DsrDataHeader().GetSerializedSize();
    }
}

static uint32_t
GetControllerDataPduBytes()
{
    return g_packetSize + g_gattOverhead + GetDataRoutingHeaderSize() +
           BleMacHeader().GetSerializedSize();
}

static uint32_t
EstimateBackpressureWatermark(Ptr<BlePhy> phy, Time eventWindow, uint32_t dataPduBytes)
{
    if (!phy || eventWindow <= MicroSeconds(0))
    {
        return 2;
    }

    const Time txPrep = MicroSeconds(static_cast<uint64_t>(TX_PREP_TIME));
    const Time tIfs = MicroSeconds(T_IFS);
    const Time emptyAck = phy->GetTxDurationForBytes(BleMacHeader().GetSerializedSize());
    const Time fullData = phy->GetTxDurationForBytes(dataPduBytes);
    const Time exchange = txPrep + fullData + tIfs + txPrep + emptyAck + tIfs;
    if (exchange <= MicroSeconds(0))
    {
        return 2;
    }

    uint32_t n = static_cast<uint32_t>(eventWindow.GetMicroSeconds() /
                                       exchange.GetMicroSeconds());
    return std::max(2u, n);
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

static const char*
BleRoleName(BleLinkManager::Role role)
{
    switch (role)
    {
    case BleLinkManager::MASTER_ROLE:
        return "master";
    case BleLinkManager::SLAVE_ROLE:
        return "slave";
    case BleLinkManager::STANDBY_ROLE:
        return "standby";
    case BleLinkManager::CONNECTIONLESS_ROLE:
        return "connectionless";
    }
    return "unknown";
}

static bool
SwitchHighwayHopRole(uint32_t fromNode,
                     uint32_t toNode,
                     Ptr<BleLinkManager> lmFrom,
                     Ptr<BleLinkManager> lmTo)
{
    if (!g_roleSwitchHighway || !lmFrom || !lmTo)
    {
        return false;
    }

    BleLinkManager::Role oldFrom = lmFrom->GetExpectedRole();
    BleLinkManager::Role oldTo = lmTo->GetExpectedRole();
    if (oldFrom == BleLinkManager::MASTER_ROLE && oldTo == BleLinkManager::SLAVE_ROLE)
    {
        return false;
    }
    if (oldFrom != BleLinkManager::SLAVE_ROLE || oldTo != BleLinkManager::MASTER_ROLE)
    {
        g_lastRoleSwitchHighwaySkips++;
        std::cout << "[t=" << Simulator::Now().GetSeconds()
                  << "s] ROLE-SWITCH-HIGHWAY-SKIP from=" << fromNode
                  << " to=" << toNode
                  << " fromRole=" << BleRoleName(oldFrom)
                  << " toRole=" << BleRoleName(oldTo)
                  << " reason=unsupported_role_pair" << std::endl;
        return false;
    }

    lmFrom->SetExpectedRoleForExperiment(BleLinkManager::MASTER_ROLE);
    lmTo->SetExpectedRoleForExperiment(BleLinkManager::SLAVE_ROLE);
    lmFrom->ResetArqState();
    lmTo->ResetArqState();
    g_lastRoleSwitchHighwayHops++;

    std::cout << "[t=" << Simulator::Now().GetSeconds()
              << "s] ROLE-SWITCH-HIGHWAY from=" << fromNode
              << " to=" << toNode
              << " oldFromRole=" << BleRoleName(oldFrom)
              << " oldToRole=" << BleRoleName(oldTo)
              << " newFromRole=" << BleRoleName(lmFrom->GetExpectedRole())
              << " newToRole=" << BleRoleName(lmTo->GetExpectedRole())
              << std::endl;
    return true;
}

static uint32_t
ForwardHopRolePenalty(uint32_t fromNode, uint32_t toNode)
{
    if (!g_roleAwareRouting || fromNode >= g_nNodes || toNode >= g_nNodes ||
        fromNode >= g_bleDevices.GetN() || toNode >= g_bleDevices.GetN())
    {
        return 0;
    }
    Ptr<BleNetDevice> from = GetBleDevice(fromNode);
    if (!from)
    {
        return 1;
    }
    Mac16Address toAddr = Mac16Address::ConvertFrom(g_bleDevices.Get(toNode)->GetAddress());
    Ptr<BleLinkManager> lm = from->GetBBManager()->GetLinkManager(toAddr);
    if (!lm)
    {
        return 1;
    }
    return (lm->GetExpectedRole() == BleLinkManager::MASTER_ROLE) ? 0u : 1u;
}

static bool
RouteCandidateBetter(uint32_t nodeId,
                     uint32_t candNext,
                     uint32_t candHops,
                     uint32_t bestNext,
                     uint32_t bestHops)
{
    if (bestNext == UINT32_MAX)
    {
        return true;
    }
    if (g_roleAwareRouting)
    {
        uint32_t candPenalty = ForwardHopRolePenalty(nodeId, candNext);
        uint32_t bestPenalty = ForwardHopRolePenalty(nodeId, bestNext);
        if (candPenalty != bestPenalty)
        {
            return candPenalty < bestPenalty;
        }
    }
    if (candHops != bestHops)
    {
        return candHops < bestHops;
    }
    return candNext < bestNext;
}

static uint32_t
SelectInitialConnIntervalUnits()
{
    if (g_ciPolicy != "random")
    {
        return g_nbConnInterval;
    }
    uint32_t lo = (g_ciMinUnits > 0) ? g_ciMinUnits : g_nbConnInterval;
    uint32_t hi = (g_ciMaxUnits > 0) ? g_ciMaxUnits : g_nbConnInterval;
    if (lo > hi)
    {
        std::swap(lo, hi);
    }
    if (lo == hi)
    {
        return lo;
    }
    return g_ciPolicyRv->GetInteger(lo, hi);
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

        uint32_t linkCiUnits = SelectInitialConnIntervalUnits();

        bbmI->CreateLinkScheduled(
            bbmJ,
            BleLinkManager::Role::MASTER_ROLE,
            true,
            slottedOffset,
            linkCiUnits);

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
            const uint32_t ci_us       = linkCiUnits * 1250u;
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
                      << " ci=" << (linkCiUnits * 1.25) << "ms"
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

static uint32_t
GetSourceDrainShapeIntervalUs()
{
    if (g_sourceDrainShapeIntervalUs > 0)
        return g_sourceDrainShapeIntervalUs;
    uint32_t ciUnits = (g_postRouteCiUnits > 0) ? g_postRouteCiUnits : g_nbConnInterval;
    return std::max<uint32_t>(1250u, ciUnits * 1250u);
}

static uint32_t
GetSourceDrainShapeWatermark()
{
    if (g_sourceDrainShapeWatermark > 0)
        return g_sourceDrainShapeWatermark;

    uint64_t windowUs =
        std::max<uint64_t>(1, static_cast<uint64_t>(g_txWindowMs * 1000.0));
    if (g_fastIso && g_postRouteCiUnits > 0)
    {
        uint64_t ciUs = g_postRouteCiUnits * 1250ULL;
        windowUs = (ciUs > 500) ? (ciUs / 2 - 250) : windowUs;
    }

    uint32_t autoWatermark = EstimateBackpressureWatermark(
        GetBleDevice(g_srcNode)->GetPhy(),
        MicroSeconds(windowUs),
        GetControllerDataPduBytes());
    return std::max<uint32_t>(1u, autoWatermark);
}

static uint32_t
GetPrimaryNextHopForFlow(uint32_t srcNode, uint32_t dstNode)
{
    if (g_routingMode == RoutingMode::AOMDV)
    {
        auto tableIt = g_aomdvTable[srcNode].find(dstNode);
        if (tableIt != g_aomdvTable[srcNode].end())
        {
            for (const auto& route : tableIt->second)
            {
                if (route.valid && Simulator::Now() <= route.expiry)
                    return route.nextHop;
            }
        }
    }
    auto it = g_aodvTable[srcNode].find(dstNode);
    if (it != g_aodvTable[srcNode].end() && it->second.valid)
        return it->second.nextHop;
    return UINT32_MAX;
}

static void SourceDrainShapeTick();

static void
OnSourceDrainTxComplete(Ptr<BleLinkManager> /*lm*/)
{
    if (g_sourceDrainInFlight > 0)
        g_sourceDrainInFlight--;
    if (!g_sourceDrainQueue.empty() && !g_sourceDrainScheduled)
    {
        g_sourceDrainScheduled = true;
        Simulator::ScheduleNow(&SourceDrainShapeTick);
    }
}

static void
RegisterSourceDrainTxComplete(uint32_t srcNode, uint32_t dstNode)
{
    uint32_t nh = GetPrimaryNextHopForFlow(srcNode, dstNode);
    if (nh == UINT32_MAX || nh >= g_bleDevices.GetN())
        return;
    Mac16Address nhAddr = Mac16Address::ConvertFrom(g_bleDevices.Get(nh)->GetAddress());
    Ptr<BleLinkManager> lm = GetBleDevice(srcNode)->GetBBManager()->GetLinkManager(nhAddr);
    if (!lm || PeekPointer(lm) == g_sourceDrainRegisteredLm)
        return;
    lm->SetTxCompleteCallback(MakeCallback(&OnSourceDrainTxComplete));
    g_sourceDrainRegisteredLm = PeekPointer(lm);
}

static void
ReleaseSourceDrainFragment(const SourceDrainFragment& frag)
{
    RegisterSourceDrainTxComplete(frag.srcNode, frag.dstNode);

    Ptr<Packet> pkt = frag.pkt ? frag.pkt->Copy() : nullptr;
    if (!pkt)
        return;

    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    SourceDrainHeader sh;
    sh.m_origSeq = frag.origSeq;
    sh.m_queuedUs = frag.queuedUs;
    sh.m_emitUs = nowUs;
    sh.m_fragSeqLow = static_cast<uint16_t>(frag.fragSeq & 0xffffu);
    sh.m_stream = static_cast<uint8_t>(
        SourceDrainHeader::STREAM_MAGIC | ((frag.origSeq >> 28) & 0x0fu));
    sh.m_flags = SourceDrainHeader::FLAG_SOURCE_SHAPED;
    pkt->AddHeader(sh);

    uint64_t waitUs = (nowUs >= frag.queuedUs) ? (nowUs - frag.queuedUs) : 0;
    g_sourceDrainShapeReleased++;
    g_sourceDrainShapeWaitSumUs += waitUs;
    g_sourceDrainShapeWaitMaxUs = std::max(g_sourceDrainShapeWaitMaxUs, waitUs);

    if (g_routingMode == RoutingMode::AOMDV)
        AomdvSend(frag.srcNode, frag.dstNode, frag.fragSeq, pkt, frag.srcTxUs);
    else
        AodvSend(frag.srcNode, frag.dstNode, frag.fragSeq, pkt, frag.srcTxUs);
}

static void
SourceDrainShapeTick()
{
    g_sourceDrainScheduled = false;
    g_sourceDrainWatermarkActive = GetSourceDrainShapeWatermark();

    while (!g_sourceDrainQueue.empty() && g_sourceDrainInFlight < g_sourceDrainWatermarkActive)
    {
        SourceDrainFragment frag = g_sourceDrainQueue.front();
        g_sourceDrainQueue.pop_front();
        g_sourceDrainInFlight++;
        ReleaseSourceDrainFragment(frag);
    }

    if (!g_sourceDrainQueue.empty())
    {
        g_sourceDrainScheduled = true;
        Simulator::Schedule(MicroSeconds(GetSourceDrainShapeIntervalUs()),
                            &SourceDrainShapeTick);
    }
}

static void
EnqueueOrSendSourceDrainFragment(uint32_t srcNode,
                                 uint32_t dstNode,
                                 uint32_t fragSeq,
                                 uint32_t origSeq,
                                 Ptr<Packet> fragPkt,
                                 uint32_t srcTxUs)
{
    if (!g_sourceDrainShape || g_routingMode == RoutingMode::FLOOD ||
        g_routingMode == RoutingMode::DSR)
    {
        if (g_routingMode == RoutingMode::AOMDV)
            AomdvSend(srcNode, dstNode, fragSeq, fragPkt, srcTxUs);
        else
            AodvSend(srcNode, dstNode, fragSeq, fragPkt, srcTxUs);
        return;
    }

    SourceDrainFragment frag;
    frag.srcNode = srcNode;
    frag.dstNode = dstNode;
    frag.fragSeq = fragSeq;
    frag.origSeq = origSeq;
    frag.srcTxUs = srcTxUs;
    frag.queuedUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    frag.pkt = fragPkt->Copy();
    g_sourceDrainQueue.push_back(frag);
    g_sourceDrainShapeQueued++;
    g_sourceDrainShapeMaxDepth =
        std::max<uint64_t>(g_sourceDrainShapeMaxDepth, g_sourceDrainQueue.size());

    if (!g_sourceDrainScheduled)
    {
        g_sourceDrainScheduled = true;
        Simulator::ScheduleNow(&SourceDrainShapeTick);
    }
}

// ============================================================
//  SendSdu: fragment a large SDU into LL-PDU-sized pieces when
//  g_llFragPayload > 0, exactly as BLE L2CAP does on real hardware.
//  Each fragment is routed independently; the destination reassembles.
// ============================================================
static void
SendSdu(uint32_t srcNode, uint32_t dstNode, uint32_t origSeq,
        Ptr<Packet> payload, uint32_t srcTxUs)
{
    if (g_llFragPayload == 0) {
        // Fragmentation disabled (legacy default): send origSeq, no FragHeader.
        if (g_routingMode == RoutingMode::AOMDV)
            AomdvSend(srcNode, dstNode, origSeq, payload, srcTxUs);
        else
            AodvSend(srcNode, dstNode, origSeq, payload, srcTxUs);
        return;
    }
    if (payload->GetSize() <= g_llFragPayload) {
        // SYMMETRIC SINGLE-FRAGMENT PATH (Defect-1 fix): the receiver does an
        // unconditional RemoveHeader(FragHeader) whenever g_llFragPayload>0, so
        // even a 1-PDU SDU MUST carry a FragHeader{total=1,idx=0} or it is
        // mis-reassembled and dropped (small B-frames rot). Route with a fresh
        // g_sourceSeq so AODV dedup stays unique (origSeq lives in the header).
        Ptr<Packet> fragPkt = payload->Copy();
        FragHeader fh;
        fh.m_origSeq = origSeq;
        fh.m_total   = 1;
        fh.m_idx     = 0;
        fragPkt->AddHeader(fh);
        uint32_t fragSeq = g_sourceSeq++;
        EnqueueOrSendSourceDrainFragment(srcNode, dstNode, fragSeq, origSeq,
                                         fragPkt, srcTxUs);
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
        EnqueueOrSendSourceDrainFragment(srcNode, dstNode, fragSeq, origSeq,
                                         fragPkt, srcTxUs);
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
        auto it = g_aodvTable[cur].find(dst);
        if (it == g_aodvTable[cur].end() || !it->second.valid) break;
        uint32_t next = it->second.nextHop;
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
//     the CIG retries every 200 us inside the current ISO interval. If the
//     interval expires first, that CIG event is missed rather than sliding
//     into the next period.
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

    Time isoInterval = MicroSeconds(g_nbConnInterval * 1250);
    // Diagnostic lever (ported from biri-biri/test): tie the CIG ISO_Interval to
    // the path CI (postRouteCi) so the pipeline fires every 7.5ms instead of
    // every 250ms. This is the actual throughput lever — at 250ms the CIG fires
    // 4x/s and multi-PDU only delivers ~2 PDUs/fire, capping throughput at
    // ~13kbps regardless of the source. Gated by g_fastIso so the default
    // 100%-PDR behavior is preserved unless explicitly enabled.
    uint32_t ciUnitsCig = g_nbConnInterval;
    if (g_fastIso && g_postRouteCiUnits > 0) {
        ciUnitsCig  = g_postRouteCiUnits;
        isoInterval = MicroSeconds(ciUnitsCig * 1250);
    }
    // Each GATT slot occupies slotStep µs.  Place the CIS sub-event at the
    // midpoint of the largest gap (between last GATT slot and end of CI).
    // slotStep = floor(CI / maxPeers / 1250) * 1250
    uint64_t slotStepUs = (g_nbConnInterval * 1250ULL / g_maxPeers / 1250) * 1250;
    // Last GATT slot ends at (maxPeers-1)*slotStep + txWindow
    uint64_t lastGattEndUs = (g_maxPeers - 1) * slotStepUs
                           + static_cast<uint64_t>(g_txWindowMs * 1000);
    // Place CIS sub-event midway in the remaining idle gap.
    uint64_t subOffsetUs = lastGattEndUs
                         + (g_nbConnInterval * 1250ULL - lastGattEndUs) / 2;
    // Fast-ISO: path links are dedicated and the CI is small (7.5ms), so place
    // the sub-event at a small guard offset and spread hops across the CI.
    uint64_t ciUs        = ciUnitsCig * 1250ULL;
    uint64_t configuredWindowUs =
        std::max<uint64_t>(1, static_cast<uint64_t>(g_txWindowMs * 1000.0));
    const uint64_t fastIsoGuardUs = 500;
    uint64_t cisBudgetUs = (ciUs / 2 > fastIsoGuardUs)
                               ? (ciUs / 2 - fastIsoGuardUs)
                               : configuredWindowUs;
    uint64_t cisWindowUs = (g_fastIso && g_postRouteCiUnits > 0)
                               ? cisBudgetUs
                               : configuredWindowUs;
    if (g_fastIso && g_postRouteCiUnits > 0) {
        subOffsetUs = static_cast<uint64_t>(g_txWindowMs * 1000) + fastIsoGuardUs;
        if (subOffsetUs > ciUs / 2) subOffsetUs = fastIsoGuardUs;
    }
    Time subOffset = MicroSeconds(subOffsetUs);

    std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] CIS-UPGRADE"
              << "  src=" << src << "  dst=" << dst
              << "  hops=" << (path.size() - 1) << "  path=";
    for (uint32_t n : path) std::cout << n << " ";
    std::cout << " ISO_Interval=" << isoInterval.GetMicroSeconds() << "us"
              << "  subOffset=" << subOffsetUs << "us"
              << "  baseHopSpacing=" << (g_txWindowMs * 2000) << "us" << std::endl;

    // Each successive hop is staggered by 2×txWindow so that an intermediate
    // node (slave for hop k−1, master for hop k) has time to finish its
    // upstream CE before its downstream CIG fires.  All hops fire at the
    // same ISO_Interval cadence; the absolute anchor offsets are:
    //   hop k : now + subOffset + k * 2*txWindow
    // For a 3-hop path with txWindow=3ms this produces:
    //   hop 0 → 26.5ms,  hop 1 → 32.5ms (ISO 1, 2.5ms),  hop 2 → 38.5ms (ISO 1, 8.5ms)
    uint64_t numHops = (path.size() > 1) ? (path.size() - 1) : 1;
    const Time hopSpacing = MicroSeconds(static_cast<uint64_t>(g_txWindowMs * 1000 * 2));

    // Fast-ISO: spread hops across the ISO interval, then clamp spacing to the
    // reserved CIS window plus guard. If the clamped path spills beyond one ISO,
    // expose that through the CIG diagnostics instead of hiding it in OWD.
    Time hopSpacingFast = hopSpacing;
    if (g_fastIso && g_postRouteCiUnits > 0) {
        uint64_t hopSpacingUs = (numHops > 1) ? (ciUs / numHops) : ciUs;
        uint64_t minSpacing   = cisWindowUs + fastIsoGuardUs;
        if (hopSpacingUs < minSpacing) hopSpacingUs = minSpacing;
        hopSpacingFast = MicroSeconds(hopSpacingUs);
    }
    uint64_t hopSpacingFastUs = hopSpacingFast.GetMicroSeconds();
    uint64_t pathSpanUs = (numHops > 0 ? (numHops - 1) * hopSpacingFastUs : 0) + cisWindowUs;
    uint64_t scheduleEndUs = subOffsetUs + pathSpanUs;
    uint64_t isoIntervalUs = static_cast<uint64_t>(isoInterval.GetMicroSeconds());
    bool pipelineFitsIso = scheduleEndUs <= isoIntervalUs;
    uint64_t adjacentPairSpanUs = (numHops > 1) ? hopSpacingFastUs + cisWindowUs : cisWindowUs;
    uint64_t adjacentPairGuardUs = (hopSpacingFastUs > cisWindowUs) ? hopSpacingFastUs - cisWindowUs : 0;
    bool adjacentPairFitsIso = adjacentPairSpanUs <= isoIntervalUs;

    g_lastCigHops = numHops;
    g_lastCigIsoUs = isoIntervalUs;
    g_lastCigSubOffsetUs = subOffsetUs;
    g_lastCigHopSpacingUs = hopSpacingFastUs;
    g_lastCigWindowUs = cisWindowUs;
    g_lastCigPathSpanUs = pathSpanUs;
    g_lastCigScheduleEndUs = scheduleEndUs;
    g_lastCigPipelineFitsIso = pipelineFitsIso;
    g_lastCigAdjacentPairSpanUs = adjacentPairSpanUs;
    g_lastCigAdjacentPairGuardUs = adjacentPairGuardUs;
    g_lastCigAdjacentPairFitsIso = adjacentPairFitsIso;

    std::cout << "[t=" << Simulator::Now().GetSeconds()
              << "s] CIS-SCHED ISO_Interval=" << isoInterval.GetMicroSeconds()
              << "us subOffset=" << subOffsetUs
              << "us hopSpacing=" << hopSpacingFastUs
              << "us cisWindow=" << cisWindowUs
              << "us pathSpan=" << pathSpanUs
              << "us scheduleEnd=" << scheduleEndUs
              << "us pathFitsOneIso=" << (pipelineFitsIso ? 1 : 0)
              << " adjacentPairSpan=" << adjacentPairSpanUs
              << "us adjacentPairGuard=" << adjacentPairGuardUs
              << "us adjacentPairFitsIso=" << (adjacentPairFitsIso ? 1 : 0)
              << std::endl;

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

        SwitchHighwayHopRole(from, to, lmFrom, lmTo);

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
        Time hopAnchorOffset = subOffset + hopSpacingFast * (int64_t)k;
        Time anchorTime      = Simulator::Now() + hopAnchorOffset;
        masterBbm->StartCig(masterLm, slaveLm, anchorTime, isoInterval);

        // Fast-ISO: shrink the per-CIS TX window to fit two sub-events (upstream
        // + downstream) inside the small path CI.
        if (g_fastIso && g_postRouteCiUnits > 0) {
            masterLm->SetTransmitWindowSize(MicroSeconds(cisWindowUs));
            slaveLm->SetTransmitWindowSize(MicroSeconds(cisWindowUs));
        }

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

    // ── Superframe = ACL + background-priority ────────────────────────────────
    // The path and background links are ordinary ACL connections firing on their
    // own connection-event schedules (NOT a central cascade). The superframe's
    // only job is connection-event priority: BACKGROUND links outrank PATH links.
    // When a relay's bg CE and path CE collide on the single radio, the bg CE
    // wins and the path CE yields (skips that interval) — exactly how MPSL /
    // NimBLE / Zephyr resolve slot contention by priority. This is safe because
    // path CI is tiny (≈7.5ms) so path CEs fire far more often than the rare,
    // large-CI bg CEs: a path CE lost to a bg CE costs ≈1–2% of path CEs and the
    // next one 7.5ms later carries the data, so the path never trips supervision
    // timeout. Collision-freedom on the path becomes deterministic (bg always
    // wins) rather than the probabilistic path-CI≪bg-CI ratio argument.
    //
    // Path-link CI is already driven to the highway value by the AODV CI-reduce
    // (g_postRouteCiUnits); here we (a) raise background links on path nodes to a
    // large coprime CI and (b) mark them higher CE priority than path links.
    // Both link classes keep firing as normal ACL — nothing is superframe-managed.

    constexpr uint8_t PATH_PRIO = 0;   // path links: default (lower) priority
    constexpr uint8_t BG_PRIO   = 1;   // background links: higher priority (win)

    // Background CI: large multiple of the original connection interval, not
    // the fast path CI.  Using pathCI here makes background links fire every
    // few milliseconds and overwhelms the path; the superframe model needs
    // rare maintenance CEs plus fast path CEs.
    const uint32_t pathCiUnits = (g_postRouteCiUnits > 0 ? g_postRouteCiUnits : 6u);
    double mult = (g_cisBgCiMult > 1.0) ? g_cisBgCiMult : 8.0;
    uint32_t rawBg     = (uint32_t)std::round(g_nbConnInterval * mult);
    uint32_t targetBg  = std::max((uint32_t)(g_nbConnInterval + 2), rawBg);
    uint32_t bgCiUnits = NearestCoprimePrime(targetBg, pathCiUnits);
    Time bgCI = MicroSeconds(bgCiUnits * 1250);

    // Build per-node adjacent path peers so we can tell path links from bg links.
    std::map<uint32_t, std::vector<uint32_t>> pathPeers;
    for (std::size_t i = 0; i + 1 < path.size(); ++i)
    {
        pathPeers[path[i]].push_back(path[i + 1]);
        pathPeers[path[i + 1]].push_back(path[i]);
    }

    uint32_t nPathLinksTagged = 0, nBgLinksTagged = 0;
    std::unordered_set<uint64_t> bgDone;   // dedup shared bg edges

    for (auto& [nodeId, peers] : pathPeers)
    {
        std::set<uint32_t> pathPeerSet(peers.begin(), peers.end());

        for (uint32_t peerId : GetConnectedPeers(nodeId))
        {
            Mac16Address addrPeer =
                Mac16Address::ConvertFrom(g_bleDevices.Get(peerId)->GetAddress());
            Mac16Address addrNode =
                Mac16Address::ConvertFrom(g_bleDevices.Get(nodeId)->GetAddress());
            Ptr<BleLinkManager> lmNode =
                GetBleDevice(nodeId)->GetBBManager()->GetLinkManager(addrPeer);
            Ptr<BleLinkManager> lmPeer =
                GetBleDevice(peerId)->GetBBManager()->GetLinkManager(addrNode);
            if (!lmNode || !lmPeer) continue;

            if (pathPeerSet.count(peerId) != 0)
            {
                // Path link: keep at the highway CI (already reduced), low priority.
                lmNode->SetCePriority(PATH_PRIO);
                nPathLinksTagged++;
            }
            else
            {
                uint64_t linkKey =
                    (static_cast<uint64_t>(std::min(nodeId, peerId)) << 32)
                    | static_cast<uint64_t>(std::max(nodeId, peerId));
                if (bgDone.count(linkKey)) continue;
                bgDone.insert(linkKey);

                // Background link on a path node: slow to coprime bg CI + raise
                // priority so its CE wins any collision with a path CE.
                lmNode->SetConnInterval(bgCI);
                lmPeer->SetConnInterval(bgCI);
                lmNode->SetCePriority(BG_PRIO);
                lmPeer->SetCePriority(BG_PRIO);
                nBgLinksTagged++;
            }
        }
    }

    std::cout << "[t=" << Simulator::Now().GetSeconds()
              << "s] SUPERFRAME-ACTIVATE(ACL+bgPrio) hops=" << (path.size() - 1)
              << " pathCi=" << (pathCiUnits * 1250) << "us"
              << " bgCi=" << (bgCiUnits * 1250) << "us"
              << " pathLinks=" << nPathLinksTagged
              << " bgLinks=" << nBgLinksTagged << std::endl;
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
                           (fwd.dstSeq == hdr.GetDstSeq() &&
                            RouteCandidateBetter(nodeId, prevHop, newHops,
                                                 fwd.nextHop, fwd.hopCount)));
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
        bool isPrimaryFlow = (nodeId == g_srcNode && hdr.GetDst() == g_dstNode);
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
                    if (RouteCandidateBetter(nodeId, route.nextHop, route.hopCount,
                                             bestNext, bestHop))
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
            if (isPrimaryFlow && g_biriBiri) UpgradePathToCis(nodeId, hdr.GetDst());

            // --superframe: activate superframe scheduling on path nodes.
            if (isPrimaryFlow && g_superframe)
            {
                std::vector<uint32_t> path = BuildPath(nodeId, hdr.GetDst());
                if (path.size() >= 2)
                    ActivatePathSuperframe(path);
            }

            // Send highway-setup packet first.  Delay data flush by
            // (hopCount + 1) * CI so the highway packet reaches every relay
            // before data arrives, ensuring CI is already reduced at each hop.
            if (isPrimaryFlow)
                SendAodvCiReduce(nodeId, hdr.GetDst());

            if (isPrimaryFlow && g_postRouteCiUnits > 0)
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
            uint64_t nowUs2 = Simulator::Now().GetMicroSeconds();
            BleLatencyTag latencyTag;
            bool haveLatencyTag = pkt->PeekPacketTag(latencyTag);
            if (haveLatencyTag)
            {
                latencyTag.StampRouteReceive(static_cast<uint32_t>(nowUs2));
                pkt->ReplacePacketTag(latencyTag);
            }
            uint64_t macToRouteUs = haveLatencyTag ? latencyTag.GetMacToRouteUs() : 0;
            uint64_t fragOwdUs = 0;
            bool haveFragOwd = false;
	            if (hdr.GetSrcTxUs() > 0 && nowUs2 >= static_cast<uint64_t>(hdr.GetSrcTxUs())) {
	                fragOwdUs = nowUs2 - hdr.GetSrcTxUs();
	                haveFragOwd = true;
	                if (g_perFragmentDeliveryHook &&
	                    hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode)
	                    g_perFragmentDeliveryHook(nodeId, pkt->GetSize(), fragOwdUs, fh.m_origSeq);
	                if (g_perFragmentLatencyHook &&
	                    hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode) {
	                    auto timingIt = g_dataLatencyTiming.find(hdr.GetSeq());
	                    uint32_t firstTxUs = 0;
	                    uint32_t lastTxUs = hdr.GetLastTxUs();
	                    uint32_t firstRelayRxUs = 0;
	                    if (timingIt != g_dataLatencyTiming.end()) {
	                        firstTxUs = timingIt->second.firstTxUs;
	                        if (timingIt->second.lastTxUs > 0)
	                            lastTxUs = timingIt->second.lastTxUs;
	                        firstRelayRxUs = timingIt->second.firstRelayRxUs;
	                    }
	                    uint64_t firstTxToRxUs = 0;
	                    uint64_t lastHopToRxUs = 0;
	                    uint64_t genToFirstTxUs = 0;
	                    uint64_t genToFirstRelayRxUs = 0;
	                    if (firstTxUs > 0 && nowUs2 >= firstTxUs)
	                        firstTxToRxUs = nowUs2 - firstTxUs;
	                    if (lastTxUs > 0 && nowUs2 >= lastTxUs)
	                        lastHopToRxUs = nowUs2 - lastTxUs;
	                    if (firstTxUs > 0 && firstTxUs >= hdr.GetSrcTxUs())
	                        genToFirstTxUs = firstTxUs - hdr.GetSrcTxUs();
	                    if (firstRelayRxUs > 0 && firstRelayRxUs >= hdr.GetSrcTxUs())
	                        genToFirstRelayRxUs = firstRelayRxUs - hdr.GetSrcTxUs();
	                    g_perFragmentLatencyHook(nodeId, pkt->GetSize(), fragOwdUs,
	                                             firstTxToRxUs, lastHopToRxUs,
	                                             genToFirstTxUs, genToFirstRelayRxUs,
	                                             haveLatencyTag ? latencyTag.GetRouteToNetDeviceUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetNetDeviceQueueUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetBbToLmUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetLmQueueUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetLmEventWaitUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetLmInEventWaitUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetTxPrepUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetTxAirUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetTxToRxStartUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetRxAirUs() : 0,
	                                             haveLatencyTag ? latencyTag.GetRxEndToMacUs() : 0,
	                                             macToRouteUs,
	                                             haveLatencyTag ? latencyTag.GetHopCount() : 0,
	                                             haveLatencyTag ? latencyTag.GetPduAttempts() : 0,
	                                             hdr.GetSeq(),
		                                             fh.m_idx,
		                                             fh.m_total,
		                                             fh.m_origSeq,
                                                     haveLatencyTag ? latencyTag.GetSourceDrainWaitUs() : 0,
                                                     haveLatencyTag ? latencyTag.GetSourceDrainQueuedUs() : 0,
                                                     haveLatencyTag ? latencyTag.GetSourceDrainEmitUs() : 0,
		                                             latencyTag);
	                }
	                g_dataLatencyTiming.erase(hdr.GetSeq());
	            }
            uint64_t key = (static_cast<uint64_t>(hdr.GetSrc()) << 32) | fh.m_origSeq;
            auto& fs = g_fragBuf[nodeId][key];
            if (fs.total == 0) {
                fs.total   = fh.m_total;
                fs.srcTxUs = hdr.GetSrcTxUs();
                fs.hops    = hdr.GetHops();
            }
	            fs.bytes += pkt->GetSize();   // accumulate true reassembled SDU size
	            if (haveFragOwd)
	                fs.fragOwdSumUs += fragOwdUs;
	            if (++fs.rxed >= fs.total) {
	                if (fs.srcTxUs > 0 && haveFragOwd) {
	                    uint64_t owdUs2 = fragOwdUs;
                    RecordFlowDelivery(hdr.GetSrc(), hdr.GetDst(), owdUs2, fs.hops);
                    if (hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode)
                    {
                        RecordDstDelivery(owdUs2, fs.hops);
                    }
                    if (g_perPktDeliveryHook &&
                        hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode)
                        g_perPktDeliveryHook(nodeId, static_cast<uint32_t>(fs.bytes), owdUs2, fh.m_origSeq);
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
            RecordFlowDelivery(hdr.GetSrc(), hdr.GetDst(), owdUs, hdr.GetHops());
            if (hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode)
            {
                RecordDstDelivery(owdUs, hdr.GetHops());
            }
            if (g_perPktDeliveryHook &&
                hdr.GetSrc() == g_srcNode && hdr.GetDst() == g_dstNode)
                g_perPktDeliveryHook(nodeId, pkt->GetSize(), owdUs, hdr.GetSeq());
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
	    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
	    MarkDataRelayHandoff(hdr.GetSeq(), hdr.GetSrcTxUs());
	    hdr.SetLastTxUs(nowUs);
	    StampBleLatencyRelayHandoff(pkt);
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
                SourceDrainStamp sourceDrain = RemoveSourceDrainHeaderIfPresent(pkt);
		        AodvDataHeader dh(nodeId, dstNode, seq, srcTxUs, nextHop);
		        MarkDataSourceHandoff(seq, srcTxUs);
		        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
		        dh.SetLastTxUs(nowUs);
		        StampBleLatencySourceHandoff(pkt, seq, PeekOrigSeqForLatency(pkt, seq),
		                                     nodeId, dstNode, srcTxUs,
                                             sourceDrain.queuedUs,
                                             sourceDrain.emitUs);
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
    if (g_routingMode == RoutingMode::STATIC && !g_staticRoutesBuilt)
        MaybeBuildStaticRoutes();
    auto it = g_aodvTable[srcNode].find(dstNode);
    if (it != g_aodvTable[srcNode].end() && it->second.valid &&
        IsConnectedPeer(srcNode, it->second.nextHop))
    {
        uint32_t nextHop = it->second.nextHop;
        bool softExp = (Simulator::Now() > it->second.expiry);
        if (!softExp)
            it->second.expiry = Simulator::Now() + MilliSeconds(AODV_ROUTE_TIMEOUT_MS);
	        AodvDataHeader hdr(srcNode, dstNode, seq, srcTxUs, nextHop);
	        MarkDataSourceHandoff(seq, srcTxUs);
	        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
	        hdr.SetLastTxUs(nowUs);
		        Ptr<Packet> p = payload->Copy();
                SourceDrainStamp sourceDrain = RemoveSourceDrainHeaderIfPresent(p);
		        StampBleLatencySourceHandoff(p, seq, PeekOrigSeqForLatency(p, seq),
		                                     srcNode, dstNode, srcTxUs,
                                             sourceDrain.queuedUs,
                                             sourceDrain.emitUs);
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
        if (g_routingMode == RoutingMode::STATIC)
        {
            // Static routing has no reactive discovery. Re-converge the toward-dst
            // tree (e.g. after a supervision-timeout link drop) and retry once; if
            // still unreachable, drop rather than flooding RREQs.
            BuildStaticRoutesToDst(dstNode);
            auto sit = g_aodvTable[srcNode].find(dstNode);
            if (sit != g_aodvTable[srcNode].end() && sit->second.valid &&
                IsConnectedPeer(srcNode, sit->second.nextHop))
            {
                uint32_t nextHop = sit->second.nextHop;
                AodvDataHeader hdr(srcNode, dstNode, seq, srcTxUs, nextHop);
                MarkDataSourceHandoff(seq, srcTxUs);
                uint32_t nowUs2 = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
                hdr.SetLastTxUs(nowUs2);
                Ptr<Packet> p = payload->Copy();
                SourceDrainStamp sourceDrain = RemoveSourceDrainHeaderIfPresent(p);
                StampBleLatencySourceHandoff(p, seq, PeekOrigSeqForLatency(p, seq),
                                             srcNode, dstNode, srcTxUs,
                                             sourceDrain.queuedUs, sourceDrain.emitUs);
                p->AddHeader(hdr);
                g_seenCache[srcNode].insert((static_cast<uint64_t>(srcNode) << 32) | seq);
                SendRoutedDataHop(srcNode, nextHop, p);
            }
            return; // unreachable under the static tree → drop (no RREQ)
        }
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
              [nodeId](const AomdvRoute& a, const AomdvRoute& b)
              {
                  return RouteCandidateBetter(nodeId, a.nextHop, a.hopCount,
                                              b.nextHop, b.hopCount);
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
    if (!g_roleAwareRouting && primaryIt != primaryMap.end())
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
        if (RouteCandidateBetter(nodeId, routes[index].nextHop, routes[index].hopCount,
                                 (bestIdx == routes.size()) ? UINT32_MAX : routes[bestIdx].nextHop,
                                 bestHop))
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
                SourceDrainStamp sourceDrain = RemoveSourceDrainHeaderIfPresent(pkt);
		        AodvDataHeader dh(nodeId, dstNode, seq, srcTxUs, nextHop);
		        MarkDataSourceHandoff(seq, srcTxUs);
		        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
		        dh.SetLastTxUs(nowUs);
		        StampBleLatencySourceHandoff(pkt, seq, PeekOrigSeqForLatency(pkt, seq),
		                                     nodeId, dstNode, srcTxUs,
                                             sourceDrain.queuedUs,
                                             sourceDrain.emitUs);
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
	        MarkDataSourceHandoff(seq, srcTxUs);
	        uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
	        hdr.SetLastTxUs(nowUs);
		        Ptr<Packet> p = payload->Copy();
                SourceDrainStamp sourceDrain = RemoveSourceDrainHeaderIfPresent(p);
		        StampBleLatencySourceHandoff(p, seq, PeekOrigSeqForLatency(p, seq),
		                                     srcNode, dstNode, srcTxUs,
                                             sourceDrain.queuedUs,
                                             sourceDrain.emitUs);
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
        uint64_t nowUs = static_cast<uint64_t>(Simulator::Now().GetMicroSeconds());
        if (hdr.m_srcTxUs > 0 && nowUs >= hdr.m_srcTxUs) {
            uint64_t owdUs = nowUs - hdr.m_srcTxUs;
            RecordDstDelivery(owdUs, hdr.m_pathLen - 1);
            if (g_perPktDeliveryHook)
                g_perPktDeliveryHook(nodeId, pkt->GetSize(), owdUs, hdr.m_seq);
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
HandleMeshReceive(uint32_t nodeId, Ptr<Packet> packet);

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
            HandleFloodReceive(nodeId, packet);
        }
        else if (g_routingMode == RoutingMode::MESH)
        {
            HandleMeshReceive(nodeId, packet);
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
                case PKT_AODV_RREQ: HandleAodvRreq(nodeId, packet); break;
                case PKT_AODV_RREP: HandleAodvRrep(nodeId, packet); break;
                case PKT_AODV_RERR: HandleAodvRerr(nodeId, packet); break;
                case PKT_AODV_DATA: HandleAodvData(nodeId, packet); break;
                case PKT_DSR_RREQ:  HandleDsrRreq(nodeId, packet);  break;
                case PKT_DSR_RREP:  HandleDsrRrep(nodeId, packet);  break;
                case PKT_DSR_DATA:  HandleDsrData(nodeId, packet);  break;
                case PKT_AODV_CI_REDUCE: HandleAodvCiReduce(nodeId, packet); break;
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
                RecordDstDelivery(owdUs, hdr.GetHops());
                if (g_perPktDeliveryHook)
                    g_perPktDeliveryHook(nodeId, packet->GetSize(), owdUs, hdr.GetSeq());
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

// ---- Bluetooth Mesh managed flooding: connectionless broadcast + relay logic ----

// Transmit ONE copy of a mesh PDU on advertising channel `channel` via the
// connectionless broadcast path (BleNetDevice FF:FF -> BleBBManager -> PHY). Setting
// the PHY channel just before the socket send is race-free: successive transmits are
// spaced by meshTxIntervalMs, far larger than the ~1 ms on-air time.
static void
MeshTxOnce(uint32_t fromNode, Ptr<Packet> pkt, uint8_t channel)
{
    Ptr<BleNetDevice> dev = GetBleDevice(fromNode);
    if (dev == nullptr)
        return;
    if (dev->GetPhy())
        dev->GetPhy()->SetChannelIndex(channel);
    PacketSocketAddress dst;
    dst.SetSingleDevice(dev->GetIfIndex());
    dst.SetPhysicalAddress(dev->GetBroadcast());   // FF:FF
    dst.SetProtocol(g_port);
    g_rxSockets[fromNode]->SendTo(pkt->Copy(), 0, dst);
    g_nodeFwdCount[fromNode]++;
}

// Originate or relay a mesh Network PDU: stamp the FloodHeader (hops+1, lastTxUs=now)
// and broadcast it meshTxCount times, cycling adv channels 37/38/39, each after a
// 0-10 ms random advertising delay (Mesh Profile advDelay). Airtime = txCount PDUs.
static void
MeshBroadcast(uint32_t fromNode, Ptr<Packet> payload, const FloodHeader& hdr)
{
    FloodHeader txHdr = hdr;
    txHdr.SetHops(static_cast<uint8_t>(hdr.GetHops() + 1));
    txHdr.SetLastTxUs(static_cast<uint32_t>(Simulator::Now().GetMicroSeconds()));
    Ptr<Packet> out = payload->Copy();
    out->AddHeader(txHdr);
    uint32_t reps = std::max<uint32_t>(1, g_meshTxCount);
    for (uint32_t k = 0; k < reps; ++k)
    {
        uint8_t ch = static_cast<uint8_t>(37 + (k % 3));
        double advDelay = g_meshRv ? g_meshRv->GetValue(0.0, 10.0) : 0.0;
        Time off = MilliSeconds(k * g_meshTxIntervalMs + advDelay);
        Simulator::Schedule(off, &MeshTxOnce, fromNode, out, ch);
    }
}

static void
HandleMeshReceive(uint32_t nodeId, Ptr<Packet> packet)
{
    FloodHeader hdr;
    if (packet->GetSize() < hdr.GetSerializedSize())
        return;
    packet->RemoveHeader(hdr);

    // Radio-range gate: the connectionless broadcast reaches every PHY on the shared
    // channel, but under an ideal channel there is no distance attenuation, so enforce
    // the same linkRange neighbor graph that ACL link creation uses. This keeps the
    // topology (and thus hop count) identical across all systems.
    {
        uint32_t prevHop = hdr.GetPrevHop();
        if (prevHop < g_nNodes && prevHop != nodeId)
        {
            Ptr<MobilityModel> a = g_nodes.Get(nodeId)->GetObject<MobilityModel>();
            Ptr<MobilityModel> b = g_nodes.Get(prevHop)->GetObject<MobilityModel>();
            if (a && b && a->GetDistanceFrom(b) > g_linkRange)
                return;   // out of radio range — should not have heard this broadcast
        }
    }

    // Lower-Transport SAR header (segIdx, segTotal) when segmentation is enabled.
    uint8_t segIdx = 0, segTotal = 1;
    if (g_meshSegPayload > 0 && packet->GetSize() >= 2)
    {
        uint8_t sar[2];
        packet->CopyData(sar, 2);
        segIdx = sar[0];
        segTotal = sar[1];
    }

    // Message (replay) cache: (origin, seq, segIdx) dedup.
    uint64_t uid = (static_cast<uint64_t>(hdr.GetOrigin()) << 40) |
                   (static_cast<uint64_t>(hdr.GetSeq() & 0xFFFFFF) << 8) |
                   segIdx;
    auto& cache = g_seenCache.at(nodeId);
    if (!cache.insert(uid).second)
    {
        g_nodeDupDropCount[nodeId]++;
        return;
    }
    if (g_meshCacheSize > 0 && cache.size() > 4 * g_meshCacheSize)
        cache.clear();   // bounded cache: coarse eviction of old uids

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
    if (nodeId != hdr.GetOrigin())
        g_rxCount++;

    // Destination delivery.
    if (nodeId == g_dstNode)
    {
        uint64_t srcTxUs = hdr.GetSrcTxUs();
        if (g_meshSegPayload > 0 && segTotal > 1)
        {
            // Reassemble: the SDU is delivered only when every segment arrives within
            // the SAR discard timeout (a single lost segment sinks the whole SDU).
            uint64_t key = (static_cast<uint64_t>(hdr.GetOrigin()) << 32) | hdr.GetSeq();
            MeshSarEntry& e = g_meshSar[key];
            if (e.delivered)
                return;
            if (e.total == 0)
            {
                e.total = segTotal;
                e.mask.assign(segTotal, false);
                e.srcTxUs = srcTxUs;
                e.hops = hdr.GetHops();
                e.firstSeen = Simulator::Now();
            }
            if (Simulator::Now() - e.firstSeen > MilliSeconds(g_meshSarTimeoutMs))
                return;   // reassembly window expired — SDU discarded (counts as loss)
            if (segIdx < e.mask.size() && !e.mask[segIdx])
            {
                e.mask[segIdx] = true;
                e.got++;
            }
            e.hops = std::max<uint32_t>(e.hops, hdr.GetHops());
            if (e.got >= e.total && e.srcTxUs > 0 && nowUs >= e.srcTxUs)
            {
                uint64_t owdUs = nowUs - e.srcTxUs;
                RecordDstDelivery(owdUs, e.hops);
                if (g_perPktDeliveryHook)
                    g_perPktDeliveryHook(nodeId, g_packetSize, owdUs, hdr.GetSeq());
                e.delivered = true;
            }
            return;
        }
        if (srcTxUs > 0 && nowUs >= srcTxUs)
        {
            uint64_t owdUs = nowUs - srcTxUs;
            RecordDstDelivery(owdUs, hdr.GetHops());
            if (g_perPktDeliveryHook)
                g_perPktDeliveryHook(nodeId, packet->GetSize(), owdUs, hdr.GetSeq());
        }
        return;
    }

    // Managed-flooding relay: only relay-feature nodes re-broadcast, TTL permitting.
    if (hdr.GetTtl() <= 1)
    {
        g_nodeTtlDropCount[nodeId]++;
        return;
    }
    if (nodeId < g_isMeshRelay.size() && !g_isMeshRelay[nodeId])
        return;   // non-relay node: receive-only

    FloodHeader fwd(hdr.GetOrigin(), hdr.GetSeq(),
                    static_cast<uint8_t>(hdr.GetTtl() - 1),
                    nodeId, hdr.GetDst(), hdr.GetHops(),
                    hdr.GetSrcTxUs(), hdr.GetLastTxUs());
    MeshBroadcast(nodeId, packet, fwd);   // packet is now payload-only
}

static void
SourceTick()
{
    if (Simulator::Now().GetSeconds() >= g_simTime - g_sourceStopMargin)
    {
        return;
    }

    // Packet size = app payload + GATT/ATT/L2CAP overhead (models NUS upper layer).
    Ptr<Packet> payload = Create<Packet>(g_packetSize + g_gattOverhead);
    uint32_t seq = g_sourceSeq++;
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());

    if (g_routingMode == RoutingMode::FLOOD)
    {
        uint64_t uid = (static_cast<uint64_t>(g_srcNode) << 32) | seq;
        g_seenCache[g_srcNode].insert(uid);
        FloodHeader hdr(g_srcNode,
                        seq,
                        static_cast<uint8_t>(g_ttl),
                        g_srcNode,
                        g_dstNode,
                        0,
                        nowUs,
                        nowUs);
        ForwardToPeers(g_srcNode, UINT32_MAX, payload, hdr);
        TraceFloodEvent("source-tick origin=" + std::to_string(g_srcNode) +
                        " seq=" + std::to_string(seq) +
                        " ttl=" + std::to_string(g_ttl) +
                        " dst=" + std::to_string(g_dstNode));
    }
    else if (g_routingMode == RoutingMode::AODV)
    {
        g_sduSentCount++;
        RecordFlowSent(g_srcNode, g_dstNode);
        SendSdu(g_srcNode, g_dstNode, seq, payload, nowUs);
    }
    else if (g_routingMode == RoutingMode::AOMDV)
    {
        g_sduSentCount++;
        RecordFlowSent(g_srcNode, g_dstNode);
        SendSdu(g_srcNode, g_dstNode, seq, payload, nowUs);
    }
    else if (g_routingMode == RoutingMode::STATIC)
    {
        // Static shortest-path routing (MtG / IPv6-over-BLE): build the toward-dst
        // tree once, then forward through the AODV data plane with no discovery.
        MaybeBuildStaticRoutes();
        g_sduSentCount++;
        RecordFlowSent(g_srcNode, g_dstNode);
        SendSdu(g_srcNode, g_dstNode, seq, payload, nowUs);
    }
    else if (g_routingMode == RoutingMode::MESH)
    {
        // Bluetooth Mesh managed flooding: originate a Network PDU broadcast.
        g_sduSentCount++;
        RecordFlowSent(g_srcNode, g_dstNode);
        if (g_meshSegPayload > 0)
        {
            // Lower-Transport SAR: segment the SDU; each segment floods independently
            // and carries a 2-byte SAR header (segIdx, segTotal). Reassembled at dst.
            uint32_t app = g_packetSize + g_gattOverhead;
            uint32_t segN = std::max<uint32_t>(1, (app + g_meshSegPayload - 1) / g_meshSegPayload);
            segN = std::min<uint32_t>(segN, 255);
            for (uint32_t k = 0; k < segN; ++k)
            {
                uint32_t segBytes = std::min(g_meshSegPayload, app - k * g_meshSegPayload);
                uint8_t sar[2] = { static_cast<uint8_t>(k), static_cast<uint8_t>(segN) };
                Ptr<Packet> segPkt = Create<Packet>(sar, 2);
                segPkt->AddAtEnd(Create<Packet>(segBytes));
                FloodHeader hdr(g_srcNode, seq, static_cast<uint8_t>(g_meshTtl),
                                g_srcNode, g_dstNode, 0, nowUs, nowUs);
                // Space segments by the segment transmit interval so they do not all
                // collide on-air; srcTxUs stays at the SDU origination instant so OWD
                // includes the (large) serialization spread of a segmented media SDU.
                Simulator::Schedule(MilliSeconds(k * g_meshTxIntervalMs),
                                    &MeshBroadcast, g_srcNode, segPkt, hdr);
            }
        }
        else
        {
            FloodHeader hdr(g_srcNode, seq, static_cast<uint8_t>(g_meshTtl),
                            g_srcNode, g_dstNode, 0, nowUs, nowUs);
            MeshBroadcast(g_srcNode, payload, hdr);
        }
    }
    else if (g_routingMode == RoutingMode::DSR)
    {
        g_sduSentCount++;
        DsrSend(g_srcNode, g_dstNode, seq, payload, nowUs);
    }

    Simulator::Schedule(g_sourceInterval, &SourceTick);
}

static int
ShortestPathHops(uint32_t src, uint32_t dst, const std::vector<bool>& allowed)
{
    if (src >= g_nNodes || dst >= g_nNodes || !allowed[src] || !allowed[dst])
        return -1;
    std::vector<int> dist(g_nNodes, -1);
    std::queue<uint32_t> q;
    dist[src] = 0;
    q.push(src);
    while (!q.empty())
    {
        uint32_t cur = q.front();
        q.pop();
        if (cur == dst)
            return dist[cur];
        for (uint32_t peer : GetConnectedPeers(cur))
        {
            if (peer >= g_nNodes || !allowed[peer] || dist[peer] >= 0)
                continue;
            dist[peer] = dist[cur] + 1;
            q.push(peer);
        }
    }
    return -1;
}

// STATIC routing: build a shortest-path route tree toward `dst` over the
// established ACL-link graph (GetConnectedPeers), populating g_aodvTable for every
// node that can reach dst. Faithful to Mind-the-Gap's statconn static tree — fixed
// routes, no reactive RREQ discovery. Re-invocable to re-converge after a link drop.
static void
BuildStaticRoutesToDst(uint32_t dst)
{
    if (dst >= g_nNodes)
        return;
    std::vector<uint32_t> nextHop(g_nNodes, UINT32_MAX);
    std::vector<int> dist(g_nNodes, -1);
    std::queue<uint32_t> q;
    dist[dst] = 0;
    q.push(dst);
    while (!q.empty())
    {
        uint32_t cur = q.front();
        q.pop();
        for (uint32_t peer : GetConnectedPeers(cur))
        {
            if (peer >= g_nNodes || dist[peer] >= 0)
                continue;
            dist[peer]    = dist[cur] + 1;
            nextHop[peer] = cur; // one hop closer to dst
            q.push(peer);
        }
    }
    const Time farExpiry = Simulator::Now() + Seconds(1e9);
    for (uint32_t n = 0; n < g_nNodes; ++n)
    {
        if (n == dst || dist[n] < 0)
            continue;
        AodvRoute& r = g_aodvTable[n][dst];
        r.nextHop  = nextHop[n];
        r.hopCount = static_cast<uint32_t>(dist[n]);
        r.dstSeq   = 1;
        r.valid    = true;
        r.expiry   = farExpiry; // never soft-expires → no background RREQ
    }
}

static void
MaybeBuildStaticRoutes()
{
    if (g_routingMode != RoutingMode::STATIC)
        return;
    BuildStaticRoutesToDst(g_dstNode);
    g_staticRoutesBuilt = true;
}

static bool
SelectR4BackgroundPair(const std::vector<uint32_t>& activePath,
                       uint32_t& outSrc,
                       uint32_t& outDst,
                       int& outHops)
{
    std::vector<bool> offPath(g_nNodes, true);
    for (uint32_t node : activePath)
    {
        if (node < g_nNodes)
            offPath[node] = false;
    }

    if (g_r4BgSrcNode != UINT32_MAX || g_r4BgDstNode != UINT32_MAX)
    {
        if (g_r4BgSrcNode >= g_nNodes || g_r4BgDstNode >= g_nNodes ||
            g_r4BgSrcNode == g_r4BgDstNode)
            return false;
        outSrc = g_r4BgSrcNode;
        outDst = g_r4BgDstNode;
        std::vector<bool> allNodes(g_nNodes, true);
        outHops = ShortestPathHops(outSrc, outDst, allNodes);
        return outHops >= 0;
    }

    int bestHops = -1;
    uint32_t bestSrc = UINT32_MAX;
    uint32_t bestDst = UINT32_MAX;
    for (uint32_t i = 0; i < g_nNodes; ++i)
    {
        if (!offPath[i])
            continue;
        for (uint32_t j = i + 1; j < g_nNodes; ++j)
        {
            if (!offPath[j])
                continue;
            int hops = ShortestPathHops(i, j, offPath);
            if (hops > bestHops)
            {
                bestHops = hops;
                bestSrc = i;
                bestDst = j;
            }
        }
    }

    if (bestHops < 0)
        return false;
    outSrc = bestSrc;
    outDst = bestDst;
    outHops = bestHops;
    return true;
}

static void
R4BackgroundTick()
{
    if (!g_r4BgFlow || g_r4BgSrcNode == UINT32_MAX || g_r4BgDstNode == UINT32_MAX)
        return;
    if (Simulator::Now().GetSeconds() >= g_simTime - g_sourceStopMargin)
        return;

    Ptr<Packet> payload = Create<Packet>(g_r4BgPacketSize + g_gattOverhead);
    uint32_t seq = g_r4BgSeq++;
    uint32_t nowUs = static_cast<uint32_t>(Simulator::Now().GetMicroSeconds());
    RecordFlowSent(g_r4BgSrcNode, g_r4BgDstNode);

    if (g_routingMode == RoutingMode::AODV)
    {
        SendSdu(g_r4BgSrcNode, g_r4BgDstNode, seq, payload, nowUs);
    }
    else if (g_routingMode == RoutingMode::AOMDV)
    {
        SendSdu(g_r4BgSrcNode, g_r4BgDstNode, seq, payload, nowUs);
    }

    Simulator::Schedule(MilliSeconds(g_r4BgIntervalMs), &R4BackgroundTick);
}

static void
StartR4BackgroundFlow(const std::vector<uint32_t>& activePath)
{
    if (!g_r4BgFlow || g_r4BgStarted)
        return;
    g_r4BgStarted = true;

    uint32_t src = UINT32_MAX;
    uint32_t dst = UINT32_MAX;
    int bgHops = -1;
    if (!SelectR4BackgroundPair(activePath, src, dst, bgHops))
    {
        std::cout << "R4 background  : enabled=1 selected=0 reason=no-offpath-connected-pair"
                  << std::endl;
        return;
    }

    g_r4BgSrcNode = src;
    g_r4BgDstNode = dst;
    std::set<uint32_t> pathNodes(activePath.begin(), activePath.end());
    bool offPathEndpoints =
        pathNodes.count(g_r4BgSrcNode) == 0 && pathNodes.count(g_r4BgDstNode) == 0;
    std::cout << "R4 background  : enabled=1 selected=1 src=" << g_r4BgSrcNode
              << " dst=" << g_r4BgDstNode
              << " shortestHops=" << bgHops
              << " offPathEndpoints=" << (offPathEndpoints ? 1 : 0)
              << " intervalMs=" << g_r4BgIntervalMs
              << " payloadB=" << g_r4BgPacketSize
              << std::endl;

    if (g_routingMode == RoutingMode::AODV || g_routingMode == RoutingMode::AOMDV)
    {
        AodvSendRreq(g_r4BgSrcNode, g_r4BgDstNode);
    }

    double now = Simulator::Now().GetSeconds();
    double startAt = std::max(now + g_r4BgStartDelay, g_dataStartTime + g_r4BgStartDelay);
    Simulator::Schedule(Seconds(std::max(0.0, startAt - now)), &R4BackgroundTick);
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
    bool nNodesProvided = false;
    for (int i = 1; i < argc; ++i)
    {
        std::string arg(argv[i]);
        if (arg == "--nNodes" || arg.rfind("--nNodes=", 0) == 0)
        {
            nNodesProvided = true;
            break;
        }
    }

    CommandLine cmd(__FILE__);
	    cmd.AddValue("nNodes", "Number of BLE nodes", g_nNodes);
	    cmd.AddValue("topology",
	                 "Topology fixture: random (default) or chain2 (deterministic A->B->C)",
	                 g_topology);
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
    cmd.AddValue("ciPolicy",
                 "Initial background-link CI policy: static or random. Static uses "
                 "--connInterval for every link. Random samples each initial link "
                 "uniformly from [ciMin, ciMax] in 1.25 ms units.",
                 g_ciPolicy);
    cmd.AddValue("ciMin",
                 "Minimum CI in 1.25 ms units for --ciPolicy=random; 0 uses --connInterval.",
                 g_ciMinUnits);
    cmd.AddValue("ciMax",
                 "Maximum CI in 1.25 ms units for --ciPolicy=random; 0 uses --connInterval.",
                 g_ciMaxUnits);
    cmd.AddValue("srcIntervalMs",
                 "Fixed-source packet interval in milliseconds when --saturate=false. "
                 "The drain-matched backpressure source ignores this knob.",
                 g_srcIntervalMs);
    cmd.AddValue("sourceStopMargin",
                 "Seconds before simTime at which application sources stop injecting. "
                 "The remaining time lets in-flight packets drain before metrics are read.",
                 g_sourceStopMargin);
    cmd.AddValue("r4BgFlow",
                 "Enable the R4 sparse background flow. The simulator selects "
                 "an off-active-path source/destination pair after the media route forms.",
                 g_r4BgFlow);
    cmd.AddValue("r4BgSrcNode",
                 "Optional explicit R4 background source node; UINT32_MAX means auto.",
                 g_r4BgSrcNode);
    cmd.AddValue("r4BgDstNode",
                 "Optional explicit R4 background destination node; UINT32_MAX means auto.",
                 g_r4BgDstNode);
    cmd.AddValue("r4BgPacketSize",
                 "Application payload bytes for the sparse R4 background flow.",
                 g_r4BgPacketSize);
    cmd.AddValue("r4BgIntervalMs",
                 "Inter-packet interval in milliseconds for the sparse R4 background flow.",
                 g_r4BgIntervalMs);
    cmd.AddValue("r4BgStartDelay",
                 "Seconds after active-route discovery/data start before sparse R4 background traffic begins.",
                 g_r4BgStartDelay);
    cmd.AddValue("r4HighDutyCi",
                 "CI threshold in 1.25ms units for R4 high-duty accounting; 0 uses postRouteCi when set, else connInterval.",
                 g_r4HighDutyCiUnits);
    cmd.AddValue("RngRun",  "ns-3 RNG run number (change to get different random topology/mobility)", g_rngRun);
    cmd.AddValue("RngSeed", "ns-3 RNG seed (change together with RngRun for independent trials)",    g_rngSeed);
    cmd.AddValue("speedMin", "Min node speed m/s (0 = stationary, controls how far nodes drift from initial position)", g_speedMin);
    cmd.AddValue("speedMax", "Max node speed m/s", g_speedMax);
    cmd.AddValue("relayMove", "Enable random movement for relay nodes (all nodes except src/dst)", g_relayMove);
    cmd.AddValue("relayPause", "Pause time in seconds between relay random waypoints", g_relayPause);
    cmd.AddValue("relayStepMs", "Relay movement update period in milliseconds", g_relayStepMs);
    cmd.AddValue("relayWaypointMs", "Relay waypoint selection period in milliseconds", g_relayWaypointMs);
	    cmd.AddValue("noLoss",   "Disable BLE PHY bit-error model (ideal channel, no random bit errors)", g_noLoss);
	    cmd.AddValue("linkTimeout",
	                 "Connection supervision timeout in MILLISECONDS applied to EVERY BLE link "
	                 "on ALL systems (biri-biri and every baseline), so connection loss is "
	                 "symmetric across the comparison. Default 3600000 (=3600 s: links "
	                 "effectively never drop, legacy behavior). MtG/IPv6-over-BLE set this to "
	                 "~15x CI. Values outside BLE's 100 ms..32 s range are warn-and-accepted.",
	                 g_linkTimeoutMs);
	    cmd.AddValue("phyMode",
	                 "BLE PHY mode: 1M, 2M, CodedS8, or CodedS2 (default 2M)",
	                 g_phyModeArg);
	    cmd.AddValue("traceFlood", "Enable per-packet flood routing trace logs", g_traceFlood);
    cmd.AddValue("routing",
                 "Application-layer routing: 0=Flood (default), 1=AODV, 2=AOMDV, "
                 "4=STATIC (precomputed shortest-path tree, no reactive discovery; "
                 "used by the Mind-the-Gap / IPv6-over-BLE baselines). 3=DSR is not implemented.",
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
    cmd.AddValue("sfPeriod",
                 "Superframe period in 1.25ms units; maintenance window + path "
                 "data window. Default 160 (=200ms).",
                 g_sfPeriodUnits);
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
                 "route discovery.  0 = disabled (path links keep the global connInterval).",
                 g_postRouteCiUnits);
	    cmd.AddValue("saturate",
	                 "Enable drain-driven watermark backpressure source: keeps the "
	                 "next-hop BLE link queue primed to a small fixed watermark so the "
	                 "CIG pipeline stays saturated (replaces the fixed 100ms SourceTick).",
	                 g_saturate);
	    cmd.AddValue("bpWatermark",
	                 "Backpressure source watermark in LL fragments; 0 estimates from "
	                 "the configured TX window and PHY, minimum 2.",
	                 g_bpWatermark);
    cmd.AddValue("sourceDrainShape",
                 "Enable source-side frame-fragment drain shaping. When enabled, "
                 "SendSdu queues fragments behind a small source credit window and "
                 "adds a temporary SourceDrainHeader until route admission.",
                 g_sourceDrainShape);
    cmd.AddValue("sourceDrainWatermark",
                 "Source drain shaper outstanding-fragment watermark; 0 estimates "
                 "one source connection event worth of fragments.",
                 g_sourceDrainShapeWatermark);
    cmd.AddValue("sourceDrainIntervalUs",
                 "Source drain shaper retry/release interval in microseconds; "
                 "0 uses the route CI.",
                 g_sourceDrainShapeIntervalUs);
    cmd.AddValue("roleAwareRouting",
                 "Prefer route next-hops where the forwarding node is BLE master.",
                 g_roleAwareRouting);
    cmd.AddValue("roleOrientRandomLinks",
                 "For suite random meshes, orient each random BLE link so the endpoint "
                 "closer to the source is master.",
                 g_roleOrientRandomLinks);
    cmd.AddValue("roleSwitchHighway",
                 "Experiment-only: when the BiriBiri highway forms, flip each selected "
                 "path hop so the upstream endpoint is BLE master.",
                 g_roleSwitchHighway);
    cmd.AddValue("fastIso",
                 "Tie the CIG ISO_Interval to postRouteCi (e.g. 7.5ms) instead "
                 "of the 250ms connInterval. Dominant throughput lever; requires "
                 "--biri-biri=true and postRouteCi>0.",
                 g_fastIso);
	    cmd.AddValue("meshTtl",
	                 "Bluetooth Mesh baseline (--routing=5): network-layer TTL / max relay hops.",
	                 g_meshTtl);
	    cmd.AddValue("meshRelayFraction",
	                 "Bluetooth Mesh baseline: fraction of nodes with the relay feature "
	                 "(SIG guidance ~0.05; 1.0 = all-relay stress case).",
	                 g_meshRelayFraction);
	    cmd.AddValue("meshTxCount",
	                 "Bluetooth Mesh baseline: (re)transmits per originated/relayed message "
	                 "(Network/Relay Transmit count); each cycles adv channels 37/38/39.",
	                 g_meshTxCount);
	    cmd.AddValue("meshTxIntervalMs",
	                 "Bluetooth Mesh baseline: spacing (ms) between successive (re)transmits.",
	                 g_meshTxIntervalMs);
	    cmd.AddValue("meshCacheSize",
	                 "Bluetooth Mesh baseline: per-node message-cache bound (0 = unbounded).",
	                 g_meshCacheSize);
	    cmd.AddValue("meshSegPayload",
	                 "Bluetooth Mesh baseline: Lower-Transport segment payload bytes for SAR "
	                 "(0 = no segmentation; 12 models the spec segment size, e.g. 200 B -> 17 segments).",
	                 g_meshSegPayload);
	    cmd.AddValue("meshSarTimeoutMs",
	                 "Bluetooth Mesh baseline: SAR reassembly discard timeout (ms).",
	                 g_meshSarTimeoutMs);
	    cmd.Parse(argc, argv);
	    g_debugVerbose = (debugLevel == "verbose");
    if (g_srcIntervalMs == 0)
    {
        std::cerr << "ERROR: --srcIntervalMs must be >= 1" << std::endl;
        return 1;
    }
    if (g_r4BgFlow && g_r4BgIntervalMs == 0)
    {
        std::cerr << "ERROR: --r4BgIntervalMs must be >= 1 when --r4BgFlow=true"
                  << std::endl;
        return 1;
    }
    if (g_sourceStopMargin < 0.0 || g_sourceStopMargin >= g_simTime)
    {
        std::cerr << "ERROR: --sourceStopMargin must satisfy 0 <= margin < simTime"
                  << std::endl;
        return 1;
    }
    if (g_ciPolicy != "static" && g_ciPolicy != "random")
    {
        std::cerr << "ERROR: --ciPolicy must be static or random" << std::endl;
        return 1;
    }
    if (g_ciPolicy == "random")
    {
        if (g_ciMinUnits == 0)
        {
            g_ciMinUnits = g_nbConnInterval;
        }
        if (g_ciMaxUnits == 0)
        {
            g_ciMaxUnits = g_nbConnInterval;
        }
        if (g_ciMinUnits < 6 || g_ciMaxUnits > 3200)
        {
            std::cerr << "ERROR: --ciMin/--ciMax must stay within BLE's 6..3200 CI-unit range"
                      << std::endl;
            return 1;
        }
    }
    g_sourceInterval = MilliSeconds(g_srcIntervalMs);

    // Supervision timeout is applied to EVERY link (all systems) for symmetric
    // connection-loss accounting. Warn-and-accept outside the BLE 100 ms..32 s guard
    // (the LinkManager also warns); MtG needs up to ~15 s. The 3600 s sentinel default
    // stays silent so legacy runs are unchanged.
    if (g_linkTimeoutMs != 3600000.0 &&
        (g_linkTimeoutMs < 100.0 || g_linkTimeoutMs > 32000.0))
    {
        std::cout << "[config] linkTimeout=" << g_linkTimeoutMs
                  << " ms is outside the spec-legal BLE 100 ms..32 s supervision range "
                     "(accepted anyway)" << std::endl;
    }
    g_linkTimeout = MilliSeconds(g_linkTimeoutMs);

    if (!ParsePhyMode(g_phyModeArg, g_selectedPhyMode))
	    {
	        std::cerr << "ERROR: --phyMode must be one of 1M, 2M, CodedS8, CodedS2"
	                  << std::endl;
	        return 1;
	    }
	    if (g_topology != "random" && g_topology != "chain2")
	    {
	        std::cerr << "ERROR: --topology must be random or chain2" << std::endl;
	        return 1;
	    }
		    if (g_topology == "chain2")
		    {
		        if (g_nNodes != 3)
		        {
		            if (nNodesProvided)
		            {
		                std::cerr << "ERROR: --topology=chain2 requires --nNodes=3" << std::endl;
		                return 1;
		            }
		            g_nNodes = 3;
		        }
		        g_srcNode = 0;
	        g_dstNode = 2;
	        g_maxPeers = std::max(g_maxPeers, 2u);
	        g_relayMove = false;
	    }

	    // --superframe and --biri-biri are mutually exclusive scheduling schemes
    // on the route path; refuse to run both at once.
    if (g_superframe && g_biriBiri)
    {
        std::cerr << "ERROR: --superframe and --biri-biri are mutually exclusive."
                  << std::endl;
        return 1;
    }

    if (g_relayStepMs <= 0.0)
    {
        g_relayStepMs = 100.0;
    }
    if (g_relayWaypointMs <= 0.0)
    {
        g_relayWaypointMs = 1000.0;
    }

    g_onRouteFound = [](uint32_t src, uint32_t dst, const std::vector<uint32_t>& path) {
        if (src == g_srcNode && dst == g_dstNode)
        {
            g_activeRoutePath = path;
            StartR4BackgroundFlow(path);
        }
    };

    // Set up CI-reduce callback: Nordic-realistic non-preemptive interleaved
    // scheduling.  Path links get staggered CE offsets within the path CI period
    // (CENTRAL_ACL_EVENT_SPACING model).  Uses absolute time anchoring so that
    // all path links on a relay fire at correctly separated absolute times
    // regardless of when each CI-REDUCE packet arrives.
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

            // Determine slot index: MAX of both endpoints' path-link counts.
            uint32_t linkIdxMe   = g_nodePathLinkCount[nodeId];
            uint32_t linkIdxPeer = g_nodePathLinkCount[prevHop];
            uint32_t linkIdx     = std::max(linkIdxMe, linkIdxPeer);
            g_nodePathLinkCount[nodeId]  = linkIdx + 1;
            g_nodePathLinkCount[prevHop] = linkIdx + 1;

            double slotStepMs = g_txWindowMs + T_IFS_MS;
            uint64_t slotStepUs = static_cast<uint64_t>(slotStepMs * 1000.0);
            uint64_t nowUs = Simulator::Now().GetMicroSeconds();

            // Compute absolute anchor time for this path link.  All path links
            // on a node share a common base anchor; subsequent links offset from
            // it by linkIdx * slotStep.  This ensures correct phase separation
            // even when CI-REDUCE packets arrive at different simulator times.
            uint64_t anchorUs;
            if (linkIdx == 0) {
                // First path link on BOTH endpoints: anchor at now + 1250us.
                anchorUs = nowUs + 1250;
                g_nodePathAnchorUs[nodeId]  = anchorUs;
                g_nodePathAnchorUs[prevHop] = anchorUs;
            } else {
                // Subsequent path link: anchor relative to the first link's base.
                // Use the MAX anchor from both nodes (in case one was set earlier).
                uint64_t baseMe   = g_nodePathAnchorUs[nodeId];
                uint64_t basePeer = g_nodePathAnchorUs[prevHop];
                uint64_t base     = std::max(baseMe, basePeer);
                if (base == 0) base = nowUs + 1250; // fallback
                anchorUs = base + linkIdx * slotStepUs;
                // Update both nodes' anchors to this new base if not already set
                if (g_nodePathAnchorUs[nodeId] == 0)
                    g_nodePathAnchorUs[nodeId] = base;
                if (g_nodePathAnchorUs[prevHop] == 0)
                    g_nodePathAnchorUs[prevHop] = base;
            }

            // Apply CI change and reschedule at exact absolute anchor time.
            // Both LMs get the same CI and anchor -> perfectly synchronized.
            // If anchor is in the past, advance to the next valid fire time
            // (preserving the phase relative to the base anchor).
            lmMe->UpdateSingleConnIntervalWithOffset(newCI, MicroSeconds(0));
            lmPeer->UpdateSingleConnIntervalWithOffset(newCI, MicroSeconds(0));
            uint64_t ciUsVal = newCiUnits * 1250ULL;
            if (anchorUs <= nowUs) {
                uint64_t elapsed = nowUs - anchorUs;
                uint64_t periods = elapsed / ciUsVal + 1;
                anchorUs += periods * ciUsVal;
            }
            Time anchorTime = MicroSeconds(anchorUs);
            lmMe->RescheduleAbsolute(anchorTime);
            lmPeer->RescheduleAbsolute(anchorTime);

            // Reset ARQ sequence state on BOTH endpoints together so the link
            // restarts the SN/NESN handshake in lockstep after the re-anchor.
            // Without this, keepalive/data exchanged before the re-anchor leaves
            // the two endpoints' SN counters mismatched: every subsequent poll
            // looks like a duplicate (ManageSequenceNumberRX==false), so a slave
            // never accepts its master's poll and its queued forward data is
            // never sent — the slave→master path hop silently stalls.
            lmMe->ResetArqState();
            lmPeer->ResetArqState();

            // Enable non-preemptive mode (Nordic same-priority model).
            me->GetBBManager()->SetNonPreemptive(true);
            peer->GetBBManager()->SetNonPreemptive(true);

            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds()
                          << "s] CI-REDUCE node=" << nodeId
                          << " prevHop=" << prevHop
                          << " pathCI=" << (newCiUnits * 1.25) << "ms"
                          << " linkIdx=" << linkIdx
                          << " anchor=" << anchorUs << "us"
                          << " slotStep=" << slotStepUs << "us"
                          << " (non-preemptive interleaved)"
                          << std::endl;
            }
        };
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
    g_dataLatencyTiming.clear();
    g_sduSentCount = 0; // CLM flow tracking

    // App-layer relay buffer
    g_relayBuffer.resize(g_nNodes);
    g_relayDrainPending.assign(g_nNodes, false);
    g_nodeRelayDrop.assign(g_nNodes, 0);
    g_nodeLinkDropCount.assign(g_nNodes, 0);

    // BLE MAC diagnostic counters
    g_nodeBleMacTx.assign(g_nNodes, 0);
    g_nodeBleMacTxDrop.assign(g_nNodes, 0);
    g_nodeBleMacRx.assign(g_nNodes, 0);
    g_nodeBleMacRxErr.assign(g_nNodes, 0);
    g_nodeTxWinSkip.assign(g_nNodes, 0);
    // Per-node slot tracking (Fix A-2)
    g_nodeUsedSlots.assign(g_nNodes, std::set<uint32_t>{});
    g_nodePathLinkCount.assign(g_nNodes, 0);
    g_nodePathAnchorUs.assign(g_nNodes, 0);
    ResetSourceDrainShapeState();

    // ---- Routing mode initialisation ----------------------------------------
    if (g_routingModeArg == 3 || g_routingModeArg > 5)
    {
        std::cerr << "[WARNING] Unsupported --routing value " << g_routingModeArg
                  << " (3=DSR is not implemented), defaulting to Flood (0)" << std::endl;
        g_routingModeArg = 0;
    }
    g_routingMode = static_cast<RoutingMode>(g_routingModeArg);
    {
        const char* modeNames[] = {"Flood", "AODV", "AOMDV", "DSR", "STATIC", "MESH"};
        std::cout << "[config] routing=" << modeNames[g_routingModeArg] << std::endl;
    }
    if (g_routingMode == RoutingMode::STATIC && g_relayMove)
    {
        std::cout << "[config] STATIC routing uses precomputed shortest-path routes and "
                     "requires a static topology; forcing relayMove=false." << std::endl;
        g_relayMove = false;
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
	    if (g_topology == "chain2")
	    {
	        const double hop = std::max(1.0, g_linkRange * 0.60);
	        const double y = std::max(1.0, std::min(g_areaSize * 0.5, g_linkRange));
	        g_nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(1.0, y, 0.0));
	        g_nodes.Get(1)->GetObject<MobilityModel>()->SetPosition(Vector(1.0 + hop, y, 0.0));
	        g_nodes.Get(2)->GetObject<MobilityModel>()->SetPosition(Vector(1.0 + 2.0 * hop, y, 0.0));
	    }
    if (g_ciPolicy == "random")
    {
        // Create after topology placement so randomized-CI baselines do not
        // perturb the topology stream used by static-CI runs.
        g_ciPolicyRv = CreateObject<UniformRandomVariable>();
    }
	    InitRelayWaypointMotion();

	    if (g_noLoss)
	    {
	        Config::SetDefault("ns3::BlePhy::EnableErrorModel", BooleanValue(false));
	    }
	    if (g_routingMode == RoutingMode::MESH)
	    {
	        // Mesh flooding is connectionless: every node's PHY must accept broadcast
	        // (FF:FF) PDUs from any in-range neighbor without an ACL link.
	        Config::SetDefault("ns3::BlePhy::ConnectionlessRx", BooleanValue(true));
	        g_meshRv = CreateObject<UniformRandomVariable>();
	        g_isMeshRelay.assign(g_nNodes, false);
	        for (uint32_t i = 0; i < g_nNodes; ++i)
	        {
	            // Interior nodes get the relay feature with probability meshRelayFraction
	            // (SIG guidance ~5%; 1.0 = all-relay stress). src/dst participate anyway.
	            g_isMeshRelay[i] = (g_meshRv->GetValue(0.0, 1.0) < g_meshRelayFraction);
	        }
	    }
	    Config::SetDefault("ns3::BlePhy::PhyMode", EnumValue(g_selectedPhyMode));
	    BleHelper bleHelper;
	    g_bleDevices = bleHelper.Install(g_nodes);
	    for (uint32_t i = 0; i < g_nNodes; ++i)
	    {
	        Ptr<BleNetDevice> dev = GetBleDevice(i);
	        if (dev && dev->GetPhy())
	        {
	            dev->GetPhy()->SetPhyMode(g_selectedPhyMode);
	        }
	        if (dev && dev->GetBBManager())
	        {
	            // Symmetric connection-loss accounting: count every supervision-timeout
	            // link teardown on this node, for all systems alike.
	            dev->GetBBManager()->SetLinkDroppedCallback(
	                MakeBoundCallback(&OnLinkDropped, i));
	        }
	    }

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
		    uint32_t headerSize = GetDataRoutingHeaderSize();
		    uint32_t bleMacHeaderSize = BleMacHeader().GetSerializedSize();
		    uint32_t controllerPduBytes = GetControllerDataPduBytes();
		    double bleBitrateMbps = PhyBitrateMbps(g_selectedPhyMode);
		    uint64_t txTimeApproxUs = GetBleDevice(0)->GetPhy()
		        ->GetTxDurationForBytes(controllerPduBytes)
		        .GetMicroSeconds();

	    std::cout << "[config] simTime=" << g_simTime
	              << " topology=" << g_topology
	              << " routing=" << (g_routingMode == RoutingMode::FLOOD ? "Flood" :
	                                 g_routingMode == RoutingMode::AODV  ? "AODV"  :
	                                 g_routingMode == RoutingMode::AOMDV ? "AOMDV" :
	                                 g_routingMode == RoutingMode::STATIC ? "STATIC" :
	                                 g_routingMode == RoutingMode::MESH ? "MESH" : "DSR")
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
              << " sourceStopMargin_s=" << g_sourceStopMargin
			              << " packetSize=" << g_packetSize
		              << " gattOverhead=" << g_gattOverhead
		              << " headerSize=" << headerSize
		              << " bleMacHeaderSize=" << bleMacHeaderSize
		              << " totalPktSz=" << controllerPduBytes
	              << " phyMode=" << PhyModeName(g_selectedPhyMode)
	              << " ble_bitrate_Mbps=" << bleBitrateMbps
	              << " tx_time_us_approx=" << txTimeApproxUs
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

    if (g_routingMode != RoutingMode::MESH)
    {
        // Mesh flooding is connectionless (no ACL links); every other mode builds
        // the dynamic link topology.
        Simulator::Schedule(Seconds(0.5), &TryCreateDynamicLinks);
    }
    // Proactive route discovery: kick off RREQ for AODV/AOMDV as soon as
    // links are formed (t=0.6 s) so the route is stable well before data
    // starts at g_dataStartTime.  Routing code only queues packets on
    // existing sockets — it never creates or modifies BLE connections.
    if (g_routingMode != RoutingMode::FLOOD)
    {
        Simulator::Schedule(Seconds(0.7), [&](){
            if (g_routingMode == RoutingMode::AODV)
                AodvSendRreq(g_srcNode, g_dstNode);
            else
                AodvSendRreq(g_srcNode, g_dstNode); // AOMDV also uses AodvSendRreq
            if (g_debugVerbose) {
                std::cout << "[t=" << Simulator::Now().GetSeconds() << "s] PREFETCH-RREQ"
                          << " src=" << g_srcNode << " dst=" << g_dstNode << std::endl;
            }
        });
    }
	    if (g_saturate && g_routingMode != RoutingMode::FLOOD)
	    {
        // Drain-driven watermark source. ciUnits sets the slow safety-poll
        // period (tie to the path CI when a highway CI is configured, else the
        // global connInterval) used to re-prime a fully-idle queue; steady-state
	        // refill is carried by the LM TX-complete hook on ACKed local drain. This does
        // NOT change the CIG isoInterval — the throughput gain comes from keeping
        // the relay pipeline primed so the already-present multi-PDU-per-CE
        // forwarding can deliver many packets per connection event.
	        g_bpSource.pktSize  = g_packetSize;
	        g_bpSource.overhead = g_gattOverhead;
	        g_bpSource.ciUnits  = (g_postRouteCiUnits > 0) ? g_postRouteCiUnits
	                                                       : g_nbConnInterval;
	        {
	            uint64_t windowUs =
	                std::max<uint64_t>(1, static_cast<uint64_t>(g_txWindowMs * 1000.0));
	            if (g_fastIso && g_postRouteCiUnits > 0)
	            {
	                uint64_t ciUs = g_postRouteCiUnits * 1250ULL;
	                windowUs = (ciUs > 500) ? (ciUs / 2 - 250) : windowUs;
	            }
		            uint32_t autoWatermark = EstimateBackpressureWatermark(
		                GetBleDevice(g_srcNode)->GetPhy(),
		                MicroSeconds(windowUs),
		                GetControllerDataPduBytes());
	            g_bpSource.watermarkFrags =
	                (g_bpWatermark == 0) ? autoWatermark : g_bpWatermark;
	            std::cout << "[config] bpWatermark=" << g_bpSource.watermarkFrags
	                      << " auto=" << autoWatermark
	                      << " eventWindow_us=" << windowUs
	                      << std::endl;
	        }
		        g_bpSource.simTime  = g_simTime;
	        g_bpSource.stopMargin = g_sourceStopMargin;
        g_bpSource.getNextHop = []() -> uint32_t {
            if (g_routingMode == RoutingMode::AOMDV) {
                if (g_srcNode < g_aomdvTable.size() &&
                    g_aomdvTable[g_srcNode].count(g_dstNode) &&
                    !g_aomdvTable[g_srcNode][g_dstNode].empty())
                    return g_aomdvTable[g_srcNode][g_dstNode][0].nextHop;
            } else {
                if (g_srcNode < g_aodvTable.size() &&
                    g_aodvTable[g_srcNode].count(g_dstNode) &&
                    g_aodvTable[g_srcNode][g_dstNode].valid)
                    return g_aodvTable[g_srcNode][g_dstNode].nextHop;
            }
            return UINT32_MAX;
        };
        g_bpSource.getLinkManager = [](uint32_t nh) -> Ptr<BleLinkManager> {
            Mac16Address nhAddr =
                Mac16Address::ConvertFrom(g_bleDevices.Get(nh)->GetAddress());
            return GetBleDevice(g_srcNode)->GetBBManager()->GetLinkManager(nhAddr);
        };
        g_bpSource.sendPacket = [](uint32_t seq, Ptr<Packet> pkt, uint32_t srcTxUs) {
            g_sduSentCount++;
            RecordFlowSent(g_srcNode, g_dstNode);
            g_sourceSeq = seq + 1;
            SendSdu(g_srcNode, g_dstNode, seq, pkt, srcTxUs);
        };
        Simulator::Schedule(Seconds(g_dataStartTime),
                            []() { g_bpSource.Start(); });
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
	        uint32_t routingHeaderSize = GetDataRoutingHeaderSize();
	        uint32_t controllerPduBytes = GetControllerDataPduBytes();
	        double txTimeUs = GetBleDevice(0)->GetPhy()
	            ->GetTxDurationForBytes(controllerPduBytes)
	            .GetMicroSeconds();
	        double connIntervalUs = g_nbConnInterval * 1250.0;
	        double txWindowUs = g_txWindowMs * 1000.0;
	        std::cout << "Payload/bitrate check:"
	                  << " payload=" << g_packetSize << "B"
	                  << " + gattOverhead=" << g_gattOverhead << "B"
	                  << " + routingHdr=" << routingHeaderSize << "B"
	                  << " + bleMacHdr=" << BleMacHeader().GetSerializedSize() << "B"
	                  << " = " << controllerPduBytes << "B controller PDU"
	                  << " | phy=" << PhyModeName(g_selectedPhyMode)
	                  << " | tx_time=" << txTimeUs << "us"
	                  << " | connInterval=" << connIntervalUs << "us"
	                  << " | txWindow=" << txWindowUs << "us"
                  << " | fits_in_window=" << (txTimeUs < txWindowUs ? "YES" : "NO")
                  << " | MTU=255B cap=" << (controllerPduBytes <= 255 ? "OK" : "EXCEEDED")
                  << std::endl;
    }

    // ---- CONCLUSION ----
    {
        const char* routingName =
            (g_routingMode == RoutingMode::FLOOD)  ? "FLOOD"  :
            (g_routingMode == RoutingMode::AODV)   ? "AODV"   :
            (g_routingMode == RoutingMode::AOMDV)  ? "AOMDV"  :
            (g_routingMode == RoutingMode::STATIC) ? "STATIC" :
            (g_routingMode == RoutingMode::MESH)   ? "MESH"   : "UNKNOWN";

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
        double medianOwdMs  = 0.0;
        double p95OwdMs     = 0.0;
        double p99OwdMs     = 0.0;
        double maxOwdMs     = 0.0;
        double avgHopDelayMs = 0.0;
        double minHopDelayMs = 0.0;
        double estConnWaitMs = 0.0;
        double estServiceMs  = 0.0;
        if (g_dstDeliveredCount > 0) {
            avgHops  = static_cast<double>(g_dstHopSum) /
                       static_cast<double>(g_dstDeliveredCount);
            avgOwdMs = static_cast<double>(g_dstLatencySumUs) /
                       static_cast<double>(g_dstDeliveredCount) / 1000.0;
            if (!g_dstOwdSamplesUs.empty()) {
                std::vector<uint64_t> sortedOwd = g_dstOwdSamplesUs;
                std::sort(sortedOwd.begin(), sortedOwd.end());
                medianOwdMs = PercentileMs(sortedOwd, 0.50);
                p95OwdMs    = PercentileMs(sortedOwd, 0.95);
                p99OwdMs    = PercentileMs(sortedOwd, 0.99);
                maxOwdMs    = static_cast<double>(sortedOwd.back()) / 1000.0;
            }
            if (g_hopDelayCount > 0) {
                avgHopDelayMs = static_cast<double>(g_hopDelaySumUs) /
                                static_cast<double>(g_hopDelayCount) / 1000.0;
                minHopDelayMs = static_cast<double>(g_hopDelayMinUs) / 1000.0;
            }
            estConnWaitMs = std::max(0.0, avgOwdMs - avgHops * minHopDelayMs);
            estServiceMs  = std::max(0.0, avgOwdMs - estConnWaitMs);
        }

        std::cout << "\n=== CONCLUSION ===" << std::endl;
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
            std::cout << "  OWD tail      : median=" << std::fixed << std::setprecision(1)
                      << medianOwdMs << " ms"
                      << " p95=" << p95OwdMs << " ms"
                      << " p99=" << p99OwdMs << " ms"
                      << " max=" << maxOwdMs << " ms" << std::endl;
            std::cout << "  OWD deadlines : le100=" << g_dstOwdLe100Ms
                      << " le150=" << g_dstOwdLe150Ms
                      << " le300=" << g_dstOwdLe300Ms << std::endl;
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
	        {
	            // Symmetric supervision-timeout evidence: total BLE links torn down by
	            // supervision timeout across all nodes. Connectionless mesh has no ACL
	            // links so it correctly reports 0.
	            uint64_t totalLinkDrops = 0;
	            for (uint32_t i = 0; i < g_nodeLinkDropCount.size(); ++i)
	                totalLinkDrops += g_nodeLinkDropCount[i];
	            std::cout << "  Link-drops    : " << totalLinkDrops << std::endl;
	        }
	        {
	            // RTC-success (per-run 0/1; the harness aggregates into seeds-meeting-RTC):
	            // media-grade iff PDR >= 95% AND p99 one-way delay <= 150 ms.
	            int rtcSuccess = (g_dstDeliveredCount > 0 && pdr >= 95.0 && p99OwdMs <= 150.0) ? 1 : 0;
	            std::cout << "  RTC-success   : " << rtcSuccess << std::endl;
	        }
	        if (g_r4BgFlow || g_r4HighDutyCiUnits > 0) {
	            const FlowStats& activeFlow = g_flowStats[FlowKey(g_srcNode, g_dstNode)];
            std::cout << "  R4 active-flow: sent=" << activeFlow.sent
                      << " delivered=" << activeFlow.delivered
                      << " pdr=" << std::fixed << std::setprecision(1)
                      << FlowPdrPct(activeFlow)
                      << "% owdAvg=" << FlowAvgOwdMs(activeFlow)
                      << "ms owdP99=" << FlowP99OwdMs(activeFlow)
                      << "ms le150GenPct=" << FlowDeadlinePct(activeFlow, activeFlow.le150)
                      << "% avgHops=" << FlowAvgHops(activeFlow)
                      << std::endl;

	            bool bgSelected = (g_r4BgFlow && g_r4BgSrcNode != UINT32_MAX &&
	                               g_r4BgDstNode != UINT32_MAX);
            const FlowStats& bgFlow = bgSelected
                                          ? g_flowStats[FlowKey(g_r4BgSrcNode, g_r4BgDstNode)]
                                          : g_flowStats[FlowKey(UINT32_MAX, UINT32_MAX)];
	            std::cout << "  R4 background-flow: enabled=" << (g_r4BgFlow ? 1 : 0)
	                      << " selected=" << (bgSelected ? 1 : 0)
                      << " src=" << (bgSelected ? g_r4BgSrcNode : 0)
                      << " dst=" << (bgSelected ? g_r4BgDstNode : 0)
                      << " sent=" << (bgSelected ? bgFlow.sent : 0)
                      << " delivered=" << (bgSelected ? bgFlow.delivered : 0)
                      << " pdr=" << std::fixed << std::setprecision(1)
                      << (bgSelected ? FlowPdrPct(bgFlow) : 0.0)
                      << "% owdAvg=" << (bgSelected ? FlowAvgOwdMs(bgFlow) : 0.0)
                      << "ms owdP99=" << (bgSelected ? FlowP99OwdMs(bgFlow) : 0.0)
                      << "ms le150GenPct="
                      << (bgSelected ? FlowDeadlinePct(bgFlow, bgFlow.le150) : 0.0)
                      << "% avgHops=" << (bgSelected ? FlowAvgHops(bgFlow) : 0.0)
                      << std::endl;

            std::set<uint32_t> pathNodes(g_activeRoutePath.begin(), g_activeRoutePath.end());
            std::set<uint64_t> activePathLinks;
            for (size_t idx = 0; idx + 1 < g_activeRoutePath.size(); ++idx)
            {
                uint32_t a = std::min(g_activeRoutePath[idx], g_activeRoutePath[idx + 1]);
                uint32_t b = std::max(g_activeRoutePath[idx], g_activeRoutePath[idx + 1]);
                activePathLinks.insert((static_cast<uint64_t>(a) << 32) | b);
            }

            uint32_t highDutyThreshold =
                (g_r4HighDutyCiUnits > 0)
                    ? g_r4HighDutyCiUnits
                    : ((g_postRouteCiUnits > 0) ? g_postRouteCiUnits : g_nbConnInterval);
            uint32_t totalLinks = 0;
            uint32_t highDutyLinks = 0;
            uint32_t highDutyPathLinks = 0;
            std::set<uint32_t> highDutyNodes;
            for (uint32_t i = 0; i < g_nNodes; ++i)
            {
                for (uint32_t peer : GetConnectedPeers(i))
                {
                    if (peer <= i)
                        continue;
                    Mac16Address peerAddr =
                        Mac16Address::ConvertFrom(g_bleDevices.Get(peer)->GetAddress());
                    Ptr<BleLinkManager> lm =
                        GetBleDevice(i)->GetBBManager()->GetLinkManager(peerAddr);
                    if (!lm)
                        continue;
                    totalLinks++;
                    uint32_t ciUnits = static_cast<uint32_t>(
                        std::llround(static_cast<double>(lm->GetConnInterval().GetMicroSeconds()) /
                                     1250.0));
                    bool highDuty = ciUnits <= highDutyThreshold;
                    if (highDuty)
                    {
                        highDutyLinks++;
                        highDutyNodes.insert(i);
                        highDutyNodes.insert(peer);
                        uint64_t linkKey = (static_cast<uint64_t>(i) << 32) | peer;
                        if (activePathLinks.count(linkKey))
                            highDutyPathLinks++;
                    }
                }
            }

            uint32_t offPathHighDutyNodes = 0;
            for (uint32_t node : highDutyNodes)
            {
                if (pathNodes.count(node) == 0)
                    offPathHighDutyNodes++;
            }

            uint64_t pathMacEvents = 0;
            uint64_t offPathMacEvents = 0;
            uint64_t pathMaxMacEvents = 0;
            uint64_t offPathMaxMacEvents = 0;
            uint32_t pathNodeCount = 0;
            uint32_t offPathNodeCount = 0;
            for (uint32_t i = 0; i < g_nNodes; ++i)
            {
                uint64_t events = static_cast<uint64_t>(g_nodeBleMacTx[i]) +
                                  static_cast<uint64_t>(g_nodeBleMacRx[i]) +
                                  static_cast<uint64_t>(g_nodeTxWinSkip[i]);
                if (pathNodes.count(i))
                {
                    pathNodeCount++;
                    pathMacEvents += events;
                    pathMaxMacEvents = std::max(pathMaxMacEvents, events);
                }
                else
                {
                    offPathNodeCount++;
                    offPathMacEvents += events;
                    offPathMaxMacEvents = std::max(offPathMaxMacEvents, events);
                }
            }

            double retunedLinkFrac = totalLinks
                                         ? static_cast<double>(highDutyLinks) /
                                               static_cast<double>(totalLinks)
                                         : 0.0;
            double highDutyNodeFrac = g_nNodes
                                          ? static_cast<double>(highDutyNodes.size()) /
                                                static_cast<double>(g_nNodes)
                                          : 0.0;
            double pathMeanMac = pathNodeCount
                                     ? static_cast<double>(pathMacEvents) /
                                           static_cast<double>(pathNodeCount)
                                     : 0.0;
            double offPathMeanMac = offPathNodeCount
                                        ? static_cast<double>(offPathMacEvents) /
                                              static_cast<double>(offPathNodeCount)
                                        : 0.0;
            std::cout << "  R4 locality   : thresholdCiUnits=" << highDutyThreshold
                      << " totalLinks=" << totalLinks
                      << " highDutyLinks=" << highDutyLinks
                      << " activePathLinks=" << activePathLinks.size()
                      << " highDutyPathLinks=" << highDutyPathLinks
                      << " highDutyNodes=" << highDutyNodes.size()
                      << " pathNodes=" << pathNodes.size()
                      << " offPathHighDutyNodes=" << offPathHighDutyNodes
                      << " retunedLinkFrac=" << std::fixed << std::setprecision(3)
                      << retunedLinkFrac
                      << " highDutyNodeFrac=" << highDutyNodeFrac
                      << " pathMeanMacEvents=" << pathMeanMac
                      << " offPathMeanMacEvents=" << offPathMeanMac
                      << " pathMaxMacEvents=" << pathMaxMacEvents
                      << " offPathMaxMacEvents=" << offPathMaxMacEvents
                      << std::endl;
        }
        if (g_biriBiri) {
            uint32_t cigActive    = 0;
            uint32_t cigBusyMiss  = 0;
            uint32_t cigExpiredMiss = 0;
            for (auto& kv : g_cisPath) {
                if (kv.second.cigBbm && kv.second.cigBbm->HasCig()) {
                    cigActive++;
                    cigBusyMiss += kv.second.cigBbm->GetCigBusyMissCount();
                    cigExpiredMiss += kv.second.cigBbm->GetCigExpiredMissCount();
                }
            }
            std::cout << "  CIS path hops : " << g_cisPath.size() << std::endl;
            std::cout << "  CIG active    : " << cigActive << " hops" << std::endl;
            std::cout << "  CIG busy-miss : " << cigBusyMiss
                      << " events (radio busy at ISO anchor)" << std::endl;
            std::cout << "  CIG expired   : " << cigExpiredMiss
                      << " events (busy until ISO interval expired)" << std::endl;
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
