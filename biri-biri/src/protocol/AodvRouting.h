#pragma once
#include <cstdint>
#include <functional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "ns3/nstime.h"
#include "ns3/packet.h"
#include "ns3/header.h"
#include "ns3/simulator.h"

// AODV/AOMDV routing constants (BLE-tuned per RFC 3561)
namespace AodvConst {
    constexpr uint32_t ROUTE_TIMEOUT_MS     = 30000;
    constexpr uint32_t DISCOVERY_TIMEOUT_MS = 60000;
    constexpr uint32_t RREQ_RETRIES         = 3;
    constexpr uint32_t RETRY_INTERVAL_MS    = 15000;
    constexpr uint32_t MAX_PENDING          = 10;
    constexpr uint32_t RREQ_JITTER_MAX_MS   = 240;
}

// Packet type discriminator (first byte of every non-Flood packet)
enum AppPktType : uint8_t {
    PKT_AODV_RREQ      = 0x01,
    PKT_AODV_RREP      = 0x02,
    PKT_AODV_RERR      = 0x03,
    PKT_AODV_DATA      = 0x04,
    PKT_DSR_RREQ       = 0x05,
    PKT_DSR_RREP       = 0x06,
    PKT_DSR_DATA       = 0x07,
    PKT_AODV_CI_REDUCE = 0x08,
};

// Route table entry
struct AodvRoute {
    uint32_t nextHop  = UINT32_MAX;
    uint32_t hopCount = UINT32_MAX;
    uint32_t dstSeq   = 0;
    bool     valid    = false;
    ns3::Time expiry;
};

struct AomdvRoute {
    uint32_t nextHop  = UINT32_MAX;
    uint32_t hopCount = UINT32_MAX;
    uint32_t dstSeq   = 0;
    bool     valid    = false;
    ns3::Time expiry;
};

struct PendingPkt {
    ns3::Ptr<ns3::Packet> payload;
    uint32_t dst;
    uint32_t seq;
    uint32_t srcTxUs;
    ns3::Time expiry;
};

// ---- AODV Route Request (26 bytes) ----
class AodvRreqHeader : public ns3::Header
{
  public:
    AodvRreqHeader() {}
    AodvRreqHeader(uint32_t rreqId, uint32_t src, uint32_t srcSeq,
                   uint32_t dst, uint32_t dstSeq, uint8_t hopCount, uint32_t prevHop)
        : m_rreqId(rreqId), m_src(src), m_srcSeq(srcSeq),
          m_dst(dst), m_dstSeq(dstSeq), m_hopCount(hopCount), m_prevHop(prevHop) {}
    static ns3::TypeId GetTypeId() {
        static ns3::TypeId tid = ns3::TypeId("AodvRreqHeader").SetParent<ns3::Header>().AddConstructor<AodvRreqHeader>();
        return tid;
    }
    ns3::TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 26; }
    void Serialize(ns3::Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_RREQ);
        i.WriteHtonU32(m_rreqId); i.WriteHtonU32(m_src); i.WriteHtonU32(m_srcSeq);
        i.WriteHtonU32(m_dst); i.WriteHtonU32(m_dstSeq); i.WriteU8(m_hopCount); i.WriteHtonU32(m_prevHop);
    }
    uint32_t Deserialize(ns3::Buffer::Iterator i) override {
        i.ReadU8(); m_rreqId = i.ReadNtohU32(); m_src = i.ReadNtohU32(); m_srcSeq = i.ReadNtohU32();
        m_dst = i.ReadNtohU32(); m_dstSeq = i.ReadNtohU32(); m_hopCount = i.ReadU8(); m_prevHop = i.ReadNtohU32();
        return 26;
    }
    void Print(std::ostream& os) const override { os << "AODV-RREQ src=" << m_src << " dst=" << m_dst; }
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
    uint32_t m_rreqId = 0, m_src = 0, m_srcSeq = 0, m_dst = 0, m_dstSeq = 0;
    uint8_t  m_hopCount = 0;
    uint32_t m_prevHop  = UINT32_MAX;
};

// ---- AODV Route Reply (18 bytes) ----
class AodvRrepHeader : public ns3::Header
{
  public:
    AodvRrepHeader() {}
    AodvRrepHeader(uint32_t src, uint32_t dst, uint32_t dstSeq, uint8_t hopCount, uint32_t prevHop)
        : m_src(src), m_dst(dst), m_dstSeq(dstSeq), m_hopCount(hopCount), m_prevHop(prevHop) {}
    static ns3::TypeId GetTypeId() {
        static ns3::TypeId tid = ns3::TypeId("AodvRrepHeader").SetParent<ns3::Header>().AddConstructor<AodvRrepHeader>();
        return tid;
    }
    ns3::TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 18; }
    void Serialize(ns3::Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_RREP); i.WriteHtonU32(m_src); i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_dstSeq); i.WriteU8(m_hopCount); i.WriteHtonU32(m_prevHop);
    }
    uint32_t Deserialize(ns3::Buffer::Iterator i) override {
        i.ReadU8(); m_src = i.ReadNtohU32(); m_dst = i.ReadNtohU32();
        m_dstSeq = i.ReadNtohU32(); m_hopCount = i.ReadU8(); m_prevHop = i.ReadNtohU32();
        return 18;
    }
    void Print(std::ostream& os) const override { os << "AODV-RREP src=" << m_src << " dst=" << m_dst; }
    uint32_t GetSrc()      const { return m_src; }
    uint32_t GetDst()      const { return m_dst; }
    uint32_t GetDstSeq()   const { return m_dstSeq; }
    uint8_t  GetHopCount() const { return m_hopCount; }
    uint32_t GetPrevHop()  const { return m_prevHop; }
    void SetHopCount(uint8_t h)  { m_hopCount = h; }
    void SetPrevHop(uint32_t p)  { m_prevHop  = p; }
  private:
    uint32_t m_src = 0, m_dst = 0, m_dstSeq = 0;
    uint8_t  m_hopCount = 0;
    uint32_t m_prevHop  = UINT32_MAX;
};

// ---- AODV Route Error (9 bytes) ----
class AodvRerrHeader : public ns3::Header
{
  public:
    AodvRerrHeader() {}
    AodvRerrHeader(uint32_t unreachDst, uint32_t dstSeq) : m_unreachDst(unreachDst), m_dstSeq(dstSeq) {}
    static ns3::TypeId GetTypeId() {
        static ns3::TypeId tid = ns3::TypeId("AodvRerrHeader").SetParent<ns3::Header>().AddConstructor<AodvRerrHeader>();
        return tid;
    }
    ns3::TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 9; }
    void Serialize(ns3::Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_RERR); i.WriteHtonU32(m_unreachDst); i.WriteHtonU32(m_dstSeq);
    }
    uint32_t Deserialize(ns3::Buffer::Iterator i) override {
        i.ReadU8(); m_unreachDst = i.ReadNtohU32(); m_dstSeq = i.ReadNtohU32(); return 9;
    }
    void Print(std::ostream& os) const override { os << "AODV-RERR dst=" << m_unreachDst; }
    uint32_t GetUnreachDst() const { return m_unreachDst; }
    uint32_t GetDstSeq()     const { return m_dstSeq; }
  private:
    uint32_t m_unreachDst = 0, m_dstSeq = 0;
};

// ---- AODV Data (26 bytes) ----
class AodvDataHeader : public ns3::Header
{
  public:
    AodvDataHeader() {}
    AodvDataHeader(uint32_t src, uint32_t dst, uint32_t seq, uint32_t srcTxUs, uint32_t nextHop)
        : m_src(src), m_dst(dst), m_seq(seq), m_srcTxUs(srcTxUs), m_nextHop(nextHop),
          m_hops(0), m_lastTxUs(srcTxUs) {}
    static ns3::TypeId GetTypeId() {
        static ns3::TypeId tid = ns3::TypeId("AodvDataHeader").SetParent<ns3::Header>().AddConstructor<AodvDataHeader>();
        return tid;
    }
    ns3::TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 26; }
    void Serialize(ns3::Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_DATA); i.WriteHtonU32(m_src); i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_seq); i.WriteHtonU32(m_srcTxUs); i.WriteHtonU32(m_nextHop);
        i.WriteU8(m_hops); i.WriteHtonU32(m_lastTxUs);
    }
    uint32_t Deserialize(ns3::Buffer::Iterator i) override {
        i.ReadU8(); m_src = i.ReadNtohU32(); m_dst = i.ReadNtohU32();
        m_seq = i.ReadNtohU32(); m_srcTxUs = i.ReadNtohU32(); m_nextHop = i.ReadNtohU32();
        m_hops = i.ReadU8(); m_lastTxUs = i.ReadNtohU32(); return 26;
    }
    void Print(std::ostream& os) const override { os << "AODV-DATA src=" << m_src << " dst=" << m_dst; }
    uint32_t GetSrc()      const { return m_src; }
    uint32_t GetDst()      const { return m_dst; }
    uint32_t GetSeq()      const { return m_seq; }
    uint32_t GetSrcTxUs()  const { return m_srcTxUs; }
    uint32_t GetNextHop()  const { return m_nextHop; }
    uint8_t  GetHops()     const { return m_hops; }
    uint32_t GetLastTxUs() const { return m_lastTxUs; }
    void SetNextHop(uint32_t nh) { m_nextHop  = nh; }
    void SetHops(uint8_t h)      { m_hops     = h; }
    void SetLastTxUs(uint32_t t) { m_lastTxUs = t; }
  private:
    uint32_t m_src = 0, m_dst = 0, m_seq = 0, m_srcTxUs = 0, m_nextHop = UINT32_MAX;
    uint8_t  m_hops = 0;
    uint32_t m_lastTxUs = 0;
};

// ---- AODV CI-Reduce (17 bytes) ----
class AodvCiReduceHeader : public ns3::Header
{
  public:
    AodvCiReduceHeader() {}
    AodvCiReduceHeader(uint32_t src, uint32_t dst, uint32_t nextHop, uint32_t prevHop)
        : m_src(src), m_dst(dst), m_nextHop(nextHop), m_prevHop(prevHop) {}
    static ns3::TypeId GetTypeId() {
        static ns3::TypeId tid = ns3::TypeId("AodvCiReduceHeader").SetParent<ns3::Header>().AddConstructor<AodvCiReduceHeader>();
        return tid;
    }
    ns3::TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 17; }
    void Serialize(ns3::Buffer::Iterator i) const override {
        i.WriteU8(PKT_AODV_CI_REDUCE); i.WriteHtonU32(m_src); i.WriteHtonU32(m_dst);
        i.WriteHtonU32(m_nextHop); i.WriteHtonU32(m_prevHop);
    }
    uint32_t Deserialize(ns3::Buffer::Iterator i) override {
        i.ReadU8(); m_src = i.ReadNtohU32(); m_dst = i.ReadNtohU32();
        m_nextHop = i.ReadNtohU32(); m_prevHop = i.ReadNtohU32(); return 17;
    }
    void Print(std::ostream& os) const override { os << "CI-REDUCE src=" << m_src << " dst=" << m_dst; }
    uint32_t GetSrc()     const { return m_src; }
    uint32_t GetDst()     const { return m_dst; }
    uint32_t GetNextHop() const { return m_nextHop; }
    uint32_t GetPrevHop() const { return m_prevHop; }
    void SetNextHop(uint32_t nh) { m_nextHop = nh; }
    void SetPrevHop(uint32_t ph) { m_prevHop = ph; }
  private:
    uint32_t m_src = 0, m_dst = 0, m_nextHop = UINT32_MAX, m_prevHop = UINT32_MAX;
};

enum class RoutingMode : uint8_t { FLOOD = 0, AODV = 1, AOMDV = 2, DSR = 3, ZRP = 4, CLUSTER = 5 };

// Phase 5: legacy `AodvTransport` struct + `AodvEngine` class deleted.
// All routing now flows through the per-node `AodvNodeEngine` (and its
// `RoutingEngine`-derived siblings: `ZrpNodeEngine`, `ClusterNodeEngine`,
// `FloodNodeEngine`, `DsrNodeEngine`) instantiated per BleNode. The
// legacy N-node-indexed engine had no remaining callers tree-wide post-
// Phase 6g.
