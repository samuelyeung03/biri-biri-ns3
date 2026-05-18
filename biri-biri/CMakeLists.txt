# biri-biri/CMakeLists.txt
# Registers both the legacy suite and the new test/suite targets.
# Without this file, CMake only scans one level deep and misses test/suite.cc.

set(biri_biri_prefix scratch_biri-biri_)
set(biri_biri_outdir ${CMAKE_OUTPUT_DIRECTORY}/scratch/biri-biri)

# ── Legacy suite (biri-biri/suite.cc) ────────────────────────────────────
build_exec(
  EXECNAME suite
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES suite.cc
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}
)

# ── New test suite (biri-biri/test/suite.cc) ─────────────────────────────
build_exec(
  EXECNAME test_suite
  EXECNAME_PREFIX ${biri_biri_prefix}
  SOURCE_FILES test/suite.cc
  LIBRARIES_TO_LINK "${ns3-libs}" "${ns3-contrib-libs}"
  EXECUTABLE_DIRECTORY_PATH ${biri_biri_outdir}/test
)
