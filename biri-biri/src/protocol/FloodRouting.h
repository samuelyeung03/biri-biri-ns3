#pragma once
#include <cstdint>
#include "ns3/header.h"

// FloodHeader — 26-byte header for flood-routed packets.
// Extracted from ble-common.h for independent use by protocol modules.
class FloodHeader : public ns3::Header
{
  public:
    FloodHeader()
        : m_origin(0), m_seq(0), m_ttl(0), m_prevHop(UINT32_MAX),
          m_dst(UINT32_MAX), m_hops(0), m_srcTxUs(0), m_lastTxUs(0) {}

    FloodHeader(uint32_t origin, uint32_t seq, uint8_t ttl, uint32_t prevHop,
                uint32_t dst, uint8_t hops, uint32_t srcTxUs, uint32_t lastTxUs)
        : m_origin(origin), m_seq(seq), m_ttl(ttl), m_prevHop(prevHop),
          m_dst(dst), m_hops(hops), m_srcTxUs(srcTxUs), m_lastTxUs(lastTxUs) {}

    static ns3::TypeId GetTypeId() {
        static ns3::TypeId tid = ns3::TypeId("FloodHeader").SetParent<ns3::Header>().AddConstructor<FloodHeader>();
        return tid;
    }
    ns3::TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 26; }
    void Serialize(ns3::Buffer::Iterator start) const override {
        start.WriteHtonU32(m_origin); start.WriteHtonU32(m_seq); start.WriteU8(m_ttl);
        start.WriteHtonU32(m_prevHop); start.WriteHtonU32(m_dst); start.WriteU8(m_hops);
        start.WriteHtonU32(m_srcTxUs); start.WriteHtonU32(m_lastTxUs);
    }
    uint32_t Deserialize(ns3::Buffer::Iterator start) override {
        m_origin = start.ReadNtohU32(); m_seq = start.ReadNtohU32(); m_ttl = start.ReadU8();
        m_prevHop = start.ReadNtohU32(); m_dst = start.ReadNtohU32(); m_hops = start.ReadU8();
        m_srcTxUs = start.ReadNtohU32(); m_lastTxUs = start.ReadNtohU32();
        return GetSerializedSize();
    }
    void Print(std::ostream& os) const override {
        os << "origin=" << m_origin << " seq=" << m_seq << " ttl=" << (int)m_ttl
           << " dst=" << m_dst << " hops=" << (int)m_hops;
    }

    uint32_t GetOrigin()  const { return m_origin; }
    uint32_t GetSeq()     const { return m_seq; }
    uint8_t  GetTtl()     const { return m_ttl; }
    uint32_t GetPrevHop() const { return m_prevHop; }
    uint32_t GetDst()     const { return m_dst; }
    uint8_t  GetHops()    const { return m_hops; }
    uint32_t GetSrcTxUs() const { return m_srcTxUs; }
    uint32_t GetLastTxUs() const { return m_lastTxUs; }
    void SetHops(uint8_t hops)       { m_hops = hops; }
    void SetSrcTxUs(uint32_t t)      { m_srcTxUs = t; }
    void SetLastTxUs(uint32_t t)     { m_lastTxUs = t; }
    void SetTtl(uint8_t ttl)         { m_ttl = ttl; }

  private:
    uint32_t m_origin;
    uint32_t m_seq;
    uint8_t  m_ttl;
    uint32_t m_prevHop;
    uint32_t m_dst;
    uint8_t  m_hops;
    uint32_t m_srcTxUs;
    uint32_t m_lastTxUs;
};
