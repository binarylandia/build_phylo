# FastTree as a library and the tt_build.h shim, built with the same compiler
# and flags. scripts/main configures this project with the patched FastTree
# source in FASTTREE_SOURCE_DIR, builds the targets fasttree and
# tt_fasttree_shim, and merges their static libraries into libtt_fasttree.a.
cmake_minimum_required(VERSION 3.16)
project(tt_fasttree C CXX)

set(FASTTREE_SOURCE_DIR "" CACHE PATH "The patched FastTree source")
set(TT_LIBRARY_COMMIT "" CACHE STRING "The upstream commit of the FastTree source")
option(FASTTREE_OPENMP "Build FastTree with OpenMP" OFF)
if(NOT EXISTS "${FASTTREE_SOURCE_DIR}/FastTree.h" OR TT_LIBRARY_COMMIT STREQUAL "")
  message(FATAL_ERROR "Set FASTTREE_SOURCE_DIR to the patched FastTree source and TT_LIBRARY_COMMIT to its commit")
endif()

# The version of FastTree, from its source.
file(STRINGS "${FASTTREE_SOURCE_DIR}/FastTree.c" version_line REGEX "^#define FT_VERSION \"[^\"]+\"$")
if(NOT version_line MATCHES "^#define FT_VERSION \"([^\"]+)\"$")
  message(FATAL_ERROR "${FASTTREE_SOURCE_DIR}/FastTree.c defines no FT_VERSION")
endif()
set(FASTTREE_VERSION "${CMAKE_MATCH_1}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# FASTTREE_LIBRARY leaves out the main() of the program (patch 0002); OPENMP
# turns on the parallel regions of FastTree.
add_library(fasttree STATIC "${FASTTREE_SOURCE_DIR}/FastTree.c")
target_compile_definitions(fasttree PRIVATE FASTTREE_LIBRARY)
# FastTree returns from an error with longjmp (patch 0003). On WebAssembly,
# setjmp and longjmp take the encoding of WebAssembly exceptions, which the
# C++ code of the module uses.
if(EMSCRIPTEN)
  target_compile_options(fasttree PRIVATE -fwasm-exceptions)
endif()

add_library(tt_fasttree_shim STATIC tt_fasttree.cpp)
target_compile_definitions(tt_fasttree_shim PRIVATE
  "TT_LIBRARY_VERSION=\"${FASTTREE_VERSION}\""
  "TT_LIBRARY_COMMIT=\"${TT_LIBRARY_COMMIT}\""
)
target_include_directories(tt_fasttree_shim PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common"
  "${FASTTREE_SOURCE_DIR}"
)

# The shim checks _OPENMP for the thread counts that it accepts, so it compiles
# with the OpenMP setting of FastTree.
if(FASTTREE_OPENMP)
  target_compile_definitions(fasttree PRIVATE OPENMP)
  target_compile_options(fasttree PRIVATE -fopenmp)
  target_compile_options(tt_fasttree_shim PRIVATE -fopenmp)
endif()
message(STATUS "FastTree ${FASTTREE_VERSION}, OpenMP: ${FASTTREE_OPENMP}")
