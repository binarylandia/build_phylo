# VeryFastTree as a library and the tt_veryfasttree.h shim, built with the same
# compiler and flags. scripts/main configures this project with the patched
# VeryFastTree source in VERYFASTTREE_SOURCE_DIR, builds the targets
# veryfasttree and tt_veryfasttree_shim, and merges their static libraries into
# libtt_veryfasttree.a.
cmake_minimum_required(VERSION 3.16)
project(tt_veryfasttree CXX)

set(VERYFASTTREE_SOURCE_DIR "" CACHE PATH "The patched VeryFastTree source")
set(TT_LIBRARY_COMMIT "" CACHE STRING "The upstream commit of the VeryFastTree source")
option(VERYFASTTREE_OPENMP "Build VeryFastTree with OpenMP" OFF)
if(NOT EXISTS "${VERYFASTTREE_SOURCE_DIR}/src/Checkpoint.h" OR TT_LIBRARY_COMMIT STREQUAL "")
  message(FATAL_ERROR "Set VERYFASTTREE_SOURCE_DIR to the patched VeryFastTree source and TT_LIBRARY_COMMIT to its commit")
endif()

# The version of VeryFastTree, from its source.
file(STRINGS "${VERYFASTTREE_SOURCE_DIR}/src/Constants.h" version_line REGEX "const std::string version = \"[^\"]+\"")
if(NOT version_line MATCHES "const std::string version = \"([^\"]+)\"")
  message(FATAL_ERROR "${VERYFASTTREE_SOURCE_DIR}/src/Constants.h defines no version")
endif()
set(VERYFASTTREE_VERSION "${CMAKE_MATCH_1}")

# The sources of the VeryFastTree program (its CMakeLists.txt) without the
# alignment decompression (bxzstr, bzip2, zlib), which only main() uses, and
# without the memory-mapped files of mman-win32, which the library leaves out
# (patch 0004), plus the option parser and the run of the shim, which compile
# with the C++ standard of VeryFastTree.
file(GLOB veryfasttree_sources "${VERYFASTTREE_SOURCE_DIR}/src/*.cpp")
file(GLOB veryfasttree_kernels "${VERYFASTTREE_SOURCE_DIR}/src/impl/*.cpp")
add_library(veryfasttree STATIC
  ${veryfasttree_sources}
  ${veryfasttree_kernels}
  "${VERYFASTTREE_SOURCE_DIR}/main.cpp"
  tt_veryfasttree_run.cpp
)
set_target_properties(veryfasttree PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON)
# VERYFASTTREE_LIBRARY leaves out main() and the files of the program
# (patches 0001, 0004, 0005); the other definitions are those of the program.
target_compile_definitions(veryfasttree PRIVATE VERYFASTTREE_LIBRARY NDEBUG CLI11_BOOST_OPTIONAL=0 USE_CUDA=0)
target_include_directories(veryfasttree PRIVATE
  "${VERYFASTTREE_SOURCE_DIR}"
  "${VERYFASTTREE_SOURCE_DIR}/libs/CLI11/include"
  "${VERYFASTTREE_SOURCE_DIR}/libs/boost-align/include"
  "${VERYFASTTREE_SOURCE_DIR}/libs/boost-core/include"
  "${VERYFASTTREE_SOURCE_DIR}/libs/robin-map/include"
  "${VERYFASTTREE_SOURCE_DIR}/libs/xxhash/include"
)
# The explicit instantiations of src/impl/ have more sections than a COFF
# object allows without the big object format, which upstream sets for MSVC
# (/bigobj).
if(WIN32)
  set_source_files_properties(${veryfasttree_kernels} PROPERTIES COMPILE_OPTIONS "-Wa,-mbig-obj")
endif()

add_library(tt_veryfasttree_shim STATIC tt_veryfasttree.cpp)
set_target_properties(tt_veryfasttree_shim PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(tt_veryfasttree_shim PRIVATE
  "TT_LIBRARY_VERSION=\"${VERYFASTTREE_VERSION}\""
  "TT_LIBRARY_COMMIT=\"${TT_LIBRARY_COMMIT}\""
)
target_include_directories(tt_veryfasttree_shim PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common"
  "${VERYFASTTREE_SOURCE_DIR}"
)

# The shim checks _OPENMP for the thread counts that it accepts, so it compiles
# with the OpenMP setting of VeryFastTree.
if(VERYFASTTREE_OPENMP)
  target_compile_options(veryfasttree PRIVATE -fopenmp)
  target_compile_options(tt_veryfasttree_shim PRIVATE -fopenmp)
endif()
message(STATUS "VeryFastTree ${VERYFASTTREE_VERSION}, OpenMP: ${VERYFASTTREE_OPENMP}")
