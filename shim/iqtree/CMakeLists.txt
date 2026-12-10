# The IQ-TREE libraries and the tt_build.h shim, built with the same compiler and
# flags. scripts/main configures this project with the patched IQ-TREE source in
# IQTREE_SOURCE_DIR, builds the target iqtree3, which builds every library that
# the analysis links, and merges their static libraries into libtt_iqtree.a.
cmake_minimum_required(VERSION 3.16)
project(tt_iqtree C CXX)

set(IQTREE_SOURCE_DIR "" CACHE PATH "The patched IQ-TREE source")
set(TT_LIBRARY_COMMIT "" CACHE STRING "The upstream commit of the IQ-TREE source")
if(NOT EXISTS "${IQTREE_SOURCE_DIR}/CMakeLists.txt" OR TT_LIBRARY_COMMIT STREQUAL "")
  message(FATAL_ERROR "Set IQTREE_SOURCE_DIR to the IQ-TREE source and TT_LIBRARY_COMMIT to its commit")
endif()

add_subdirectory("${IQTREE_SOURCE_DIR}" iqtree)

# The shim compiles in the library main, next to the library entry of IQ-TREE,
# with the definitions, include folders, and flags (C++ standard, OpenMP) that
# IQ-TREE sets for its own folders.
target_sources(main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tt_iqtree.cpp")
target_compile_definitions(main PRIVATE "TT_LIBRARY_COMMIT=\"${TT_LIBRARY_COMMIT}\"")
target_include_directories(main PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common"
)
