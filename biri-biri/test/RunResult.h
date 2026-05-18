#pragma once
#include <string>
#include <vector>
#include <cstdio>
#include <memory>
#include "../src/model/SimContext.h"

// Captures per-run statistics for the comparison table.
// Reads from SimContext instead of g_* globals.
struct RunResult
{
    std::string label;
    double      pdr         = 0.0;
    double      latencyMs   = 0.0;
    double      avgHops     = 0.0;
    double      bitrateKbps = 0.0;
    uint64_t    pktsTx      = 0;
    uint64_t    pktsRx      = 0;
};

class FloodStats
{
public:
    static void Record(const std::string& label,
                       const SimContext& ctx,
                       uint32_t packetSize,
                       double simTime,
                       double dataStartTime);
    static void PrintTable();

    static const RunResult& GetLastResult() { return s_results.back(); }
    static void Clear() { s_results.clear(); }

private:
    inline static std::vector<RunResult> s_results;
};

inline void FloodStats::Record(const std::string& label,
                                const SimContext& ctx,
                                uint32_t packetSize,
                                double simTime,
                                double dataStartTime)
{
    // FLOOD mode increments ctx.sourceSeq, not ctx.sduSentCount.
    uint32_t pktsTxRaw = (ctx.sduSentCount > 0) ? ctx.sduSentCount : ctx.sourceSeq;

    RunResult r;
    r.label   = label;
    r.pktsTx  = pktsTxRaw;
    r.pktsRx  = ctx.dstDeliveredCount;
    r.pdr     = (pktsTxRaw > 0)
                    ? 100.0 * ctx.dstDeliveredCount / pktsTxRaw : 0.0;
    r.latencyMs = (ctx.dstDeliveredCount > 0)
                    ? static_cast<double>(ctx.dstLatencySumUs)
                      / ctx.dstDeliveredCount / 1000.0
                    : 0.0;
    r.avgHops   = (ctx.dstDeliveredCount > 0)
                    ? static_cast<double>(ctx.dstHopSum) / ctx.dstDeliveredCount
                    : 0.0;
    double activeTime = simTime - dataStartTime;
    r.bitrateKbps = (activeTime > 0)
                    ? (ctx.dstDeliveredCount * packetSize * 8.0) / activeTime / 1000.0
                    : 0.0;
    s_results.push_back(std::move(r));
}

inline void FloodStats::PrintTable()
{
    std::printf("\n=== Flood Test Comparison ===\n");
    std::printf("%-20s %8s %9s %7s %10s %12s\n",
                "Label", "PDR(%)", "OWD(ms)", "Hops", "Kbps", "Rx/Tx");
    std::printf("%-20s %8s %9s %7s %10s %12s\n",
                "--------------------", "-------", "-------", "------",
                "----------", "------------");
    for (const auto& r : s_results)
    {
        std::printf("%-20s %7.1f%% %9.2f %7.2f %10.2f %5lu/%5lu\n",
                    r.label.c_str(), r.pdr, r.latencyMs, r.avgHops,
                    r.bitrateKbps,
                    static_cast<unsigned long>(r.pktsRx),
                    static_cast<unsigned long>(r.pktsTx));
    }
    std::printf("\n");
}
