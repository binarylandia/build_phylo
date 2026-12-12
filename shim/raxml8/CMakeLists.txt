# RAxML 8 as a library and the tt_build.h shim, built with the same compiler
# and flags. scripts/main configures this project with the patched RAxML 8
# source in RAXML8_SOURCE_DIR and merges the static libraries raxml8 and
# tt_raxml8_shim into libtt_raxml8.a or libtt_raxml8_pthreads.a.
#
# The project compiles the sources of Makefile.SSE3.gcc and
# Makefile.SSE3.PTHREADS.gcc with the flags of the build (CMAKE_C_FLAGS, which
# carry the CPU flags of the target): the SSE3 kernels (__SIM_SSE3) on x86_64
# and, through sse2neon.h, on aarch64, the generic kernels on WebAssembly, and
# the Pthreads version (_USE_PTHREADS) with RAXML8_PTHREADS. As upstream,
# eigen.c compiles without optimization (-O0), which upstream chose for the
# numerical stability of the eigen decomposition.
#
# With RAXML8_UPSTREAM_SOURCE_DIR, the project also builds the program
# raxml8-upstream from that unpatched source with the same compiler and flags,
# for the comparison of the library with upstream.
cmake_minimum_required(VERSION 3.16)
project(tt_raxml8 C CXX)

set(RAXML8_SOURCE_DIR "" CACHE PATH "The patched RAxML 8 source")
set(RAXML8_UPSTREAM_SOURCE_DIR "" CACHE PATH "The unpatched RAxML 8 source, for the program raxml8-upstream")
set(TT_LIBRARY_VERSION "" CACHE STRING "The release of the RAxML 8 source")
set(TT_LIBRARY_COMMIT "" CACHE STRING "The upstream commit of the RAxML 8 source")
option(RAXML8_PTHREADS "Build the Pthreads version of RAxML 8 (_USE_PTHREADS)" OFF)
if(NOT EXISTS "${RAXML8_SOURCE_DIR}/library.h" OR TT_LIBRARY_VERSION STREQUAL "" OR TT_LIBRARY_COMMIT STREQUAL "")
  message(FATAL_ERROR "Set RAXML8_SOURCE_DIR to the patched RAxML 8 source, TT_LIBRARY_VERSION to its release, and TT_LIBRARY_COMMIT to its commit")
endif()

# The version that the RAxML 8 source names itself.
file(STRINGS "${RAXML8_SOURCE_DIR}/axml.h" version_line REGEX "^#define programVersion +\"[^\"]+\"$")
if(NOT version_line MATCHES "^#define programVersion +\"([^\"]+)\"$")
  message(FATAL_ERROR "${RAXML8_SOURCE_DIR}/axml.h defines no programVersion")
endif()
set(RAXML8_PROGRAM_VERSION "${CMAKE_MATCH_1}")

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The objects of Makefile.SSE3.gcc and Makefile.SSE3.PTHREADS.gcc.
set(RAXML8_SOURCES
  axml.c optimizeModel.c multiple.c searchAlgo.c topologies.c parsePartitions.c treeIO.c models.c
  bipartitionList.c rapidBootstrap.c evaluatePartialGenericSpecial.c evaluateGenericSpecial.c
  newviewGenericSpecial.c makenewzGenericSpecial.c classify.c fastDNAparsimony.c fastSearch.c
  leaveDropping.c rmqs.c rogueEPA.c ancestralStates.c mem_alloc.c eigen.c)

# The defines of RAxML 8 for the target: the SSE3 kernels where the CPU has
# them (natively or through sse2neon.h).
set(RAXML8_DEFINITIONS _GNU_SOURCE)
if(NOT EMSCRIPTEN)
  list(APPEND RAXML8_DEFINITIONS __SIM_SSE3)
endif()
if(RAXML8_PTHREADS)
  list(APPEND RAXML8_DEFINITIONS _USE_PTHREADS)
endif()

# Add a static library or program (kind) of the RAxML 8 sources of a folder,
# with the extra sources and definitions.
function(raxml8_target kind name source_dir extra_sources extra_definitions)
  set(sources "")
  foreach(source IN LISTS RAXML8_SOURCES extra_sources)
    list(APPEND sources "${source_dir}/${source}")
  endforeach()
  if(kind STREQUAL "library")
    add_library(${name} STATIC ${sources})
  else()
    add_executable(${name} ${sources})
    target_link_libraries(${name} PRIVATE m)
    if(RAXML8_PTHREADS)
      target_link_options(${name} PRIVATE -pthread)
    endif()
  endif()
  target_compile_definitions(${name} PRIVATE ${RAXML8_DEFINITIONS} ${extra_definitions})
  target_include_directories(${name} PRIVATE "${source_dir}")
  set_source_files_properties("${source_dir}/eigen.c" PROPERTIES COMPILE_OPTIONS "-O0")
  if(RAXML8_PTHREADS)
    target_compile_options(${name} PRIVATE -pthread)
  endif()
  # An error returns to the library entry with longjmp (patch 0004). On
  # WebAssembly, setjmp and longjmp take the encoding of WebAssembly
  # exceptions, which the C++ code of the module uses.
  if(EMSCRIPTEN)
    target_compile_options(${name} PRIVATE -fwasm-exceptions)
  endif()
endfunction()

raxml8_target(library raxml8 "${RAXML8_SOURCE_DIR}" "library.c" "RAXML_LIBRARY")

add_library(tt_raxml8_shim STATIC tt_raxml8.cpp)
target_compile_definitions(tt_raxml8_shim PRIVATE
  "TT_LIBRARY_VERSION=\"${TT_LIBRARY_VERSION}\""
  "TT_LIBRARY_COMMIT=\"${TT_LIBRARY_COMMIT}\""
  $<$<BOOL:${RAXML8_PTHREADS}>:RAXML8_PTHREADS>
)
target_include_directories(tt_raxml8_shim PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common"
  "${RAXML8_SOURCE_DIR}"
)

if(NOT RAXML8_UPSTREAM_SOURCE_DIR STREQUAL "")
  raxml8_target(program raxml8-upstream "${RAXML8_UPSTREAM_SOURCE_DIR}" "" "")
endif()
message(STATUS "RAxML ${TT_LIBRARY_VERSION} (program version ${RAXML8_PROGRAM_VERSION}), threads: ${RAXML8_PTHREADS}")
