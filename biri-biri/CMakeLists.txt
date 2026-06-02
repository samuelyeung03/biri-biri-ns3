# biri-biri/CMakeLists.txt
# All BLE test/simulation targets live under biri-biri/test/.

set(biri_biri_prefix scratch_biri-biri_)
set(biri_biri_outdir ${CMAKE_OUTPUT_DIRECTORY}/scratch/biri-biri)

# Per-node routing engines (the Phase 1-6 structural refactor result).
# Phase 5 deleted the legacy N-node AodvEngine.cc — all routing flows
# through these per-node implementations now.
set(biri_biri_routing_srcs
  src/protocol/AodvNodeEngine.cc
  src/protocol/ZrpNodeEngine.cc
  src/protocol/ClusterNodeEngine.cc
)

# ── test/suite.cc ────────────────────────────────────────────────────────
build_exec(
  EXECNAME test_suite
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/suite.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/routing_comparison.cc ───────────────────────────────────────────
build_exec(
  EXECNAME routing_comparison
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/routing_comparison.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/my-ble-test.cc ─────────────────────────────────────────────────
build_exec(
  EXECNAME my_ble_test
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/my-ble-test.cc src/protocol/AodvNodeEngine.cc src/protocol/ZrpNodeEngine.cc src/protocol/ClusterNodeEngine.cc
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-suite-rtc.cc ───────────────────────────────────────────────
build_exec(
  EXECNAME ble_suite_rtc
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-suite-rtc.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-suite2.cc ──────────────────────────────────────────────────
build_exec(
  EXECNAME ble_suite2
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-suite2.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-suite3.cc ──────────────────────────────────────────────────
build_exec(
  EXECNAME ble_suite3
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-suite3.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-suite4.cc ──────────────────────────────────────────────────
build_exec(
  EXECNAME ble_suite4
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-suite4.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-3hop-test.cc ───────────────────────────────────────────────
build_exec(
  EXECNAME ble_3hop_test
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-3hop-test.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-topo-test.cc ───────────────────────────────────────────────
build_exec(
  EXECNAME ble_topo_test
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-topo-test.cc ${biri_biri_routing_srcs}
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/ble-tput-test.cc ───────────────────────────────────────────────
build_exec(
  EXECNAME ble_tput_test
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/ble-tput-test.cc
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)

# ── test/connectivity_check.cc ──────────────────────────────────────────
build_exec(
  EXECNAME connectivity_check
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/connectivity_check.cc
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)
