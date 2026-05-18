#pragma once
#include <string>
#include <vector>
#include <cstdio>

// Captures per-run statistics for the comparison table.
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
    static void Record(const std::string& label);
    static void PrintTable();

private:
    inline static std::vector<RunResult> s_results;
};

inline void FloodStats::Record(const std::string& label)
{
    // g_* globals are static in my-ble-test.cc, accessible here because
    // ble-common.h #includes my-ble-test.cc into the same translation unit.
    // FLOOD mode increments g_sourceSeq, not g_sduSentCount.
    uint32_t pktsTxRaw = (g_sduSentCount > 0) ? g_sduSentCount : g_sourceSeq;

    RunResult r;
    r.label       = label;
    r.pktsTx      = pktsTxRaw;
    r.pktsRx      = g_dstDeliveredCount;
    r.pdr         = (pktsTxRaw > 0)
                        ? 100.0 * g_dstDeliveredCount / pktsTxRaw : 0.0;
    r.latencyMs   = (g_dstDeliveredCount > 0)
                        ? static_cast<double>(g_dstLatencySumUs) / g_dstDeliveredCount / 1000.0
                        : 0.0;
    r.avgHops     = (g_dstDeliveredCount > 0)
                        ? static_cast<double>(g_dstHopSum) / g_dstDeliveredCount : 0.0;
    // Divide by active data time (excludes warm-up) for accurate goodput.
    double activeTime = g_simTime - g_dataStartTime;
    r.bitrateKbps = (activeTime > 0)
                        ? (g_dstDeliveredCount * g_packetSize * 8.0) / activeTime / 1000.0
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
