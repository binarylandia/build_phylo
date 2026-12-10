# The CMAPLE libraries and the tt_build.h shim, built with the same compiler and
# flags. scripts/main configures this project with the patched CMAPLE source in
# CMAPLE_SOURCE_DIR, builds the targets tt_cmaple_shim and maple, and merges
# their static libraries into libtt_cmaple.a.
cmake_minimum_required(VERSION 3.16)
project(tt_cmaple C CXX)

set(CMAPLE_SOURCE_DIR "" CACHE PATH "The patched CMAPLE source")
set(TT_LIBRARY_COMMIT "" CACHE STRING "The upstream commit of the CMAPLE source")
if(NOT EXISTS "${CMAPLE_SOURCE_DIR}/CMakeLists.txt" OR TT_LIBRARY_COMMIT STREQUAL "")
  message(FATAL_ERROR "Set CMAPLE_SOURCE_DIR to the CMAPLE source and TT_LIBRARY_COMMIT to its commit")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory("${CMAPLE_SOURCE_DIR}" cmaple)

add_library(tt_cmaple_shim STATIC tt_cmaple.cpp)
target_link_libraries(tt_cmaple_shim PRIVATE maple)
# The definitions and include folders that CMAPLE sets for its own directory
# only: the CMAPLE headers depend on them.
target_compile_definitions(tt_cmaple_shim PRIVATE CMAPLE "TT_LIBRARY_COMMIT=\"${TT_LIBRARY_COMMIT}\"")
# CMAPLE adds -fopenmp to the flags of its own directory only; the shim checks
# _OPENMP for the thread counts that it accepts, so it compiles with the same
# OpenMP setting.
if(NOT CMAPLE_FLAGS MATCHES "single")
  target_compile_options(tt_cmaple_shim PRIVATE -fopenmp)
endif()
target_include_directories(tt_cmaple_shim PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common"
  "${CMAPLE_SOURCE_DIR}"
  "${cmaple_BINARY_DIR}"
)
