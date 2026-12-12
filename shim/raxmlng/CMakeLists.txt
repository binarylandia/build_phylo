# RAxML-NG as a library and the tt_build.h shim, built with the same compiler
# and flags. scripts/main configures this project with the patched RAxML-NG
# source in RAXMLNG_SOURCE_DIR and merges the static libraries into
# libtt_raxmlng.a or libtt_raxmlng_pthreads.a.
#
# The project compiles coraxlib, its difficulty prediction CPythia, and EBG
# from their sources instead of their own CMake projects: coraxlib's CMake
# compiles with -march=native, or in its portable mode with -march=<host CPU>
# and without vectorization, and puts the AVX and AVX2 kernels into the one
# coraxlib library. Here every file compiles with the flags of the build
# (CMAKE_C_FLAGS, CMAKE_CXX_FLAGS, which carry the CPU flags of the target),
# and on x86_64 the AVX and AVX2 kernels, which coraxlib selects by the CPU at
# run time, compile into their own libraries corax_avx and corax_avx2.
#
# With RAXMLNG_UPSTREAM_SOURCE_DIR, the project also builds the program
# raxml-ng-upstream from that unpatched source with the same compiler and
# flags, for the comparison of the library with upstream.
cmake_minimum_required(VERSION 3.16)
project(tt_raxmlng C CXX)

set(RAXMLNG_SOURCE_DIR "" CACHE PATH "The patched RAxML-NG source with its submodules")
set(RAXMLNG_UPSTREAM_SOURCE_DIR "" CACHE PATH "The unpatched RAxML-NG source, for the program raxml-ng-upstream")
set(TT_LIBRARY_COMMIT "" CACHE STRING "The upstream commit of the RAxML-NG source")
option(RAXMLNG_PTHREADS "Build RAxML-NG with its threads (_RAXML_PTHREADS)" OFF)
if(NOT EXISTS "${RAXMLNG_SOURCE_DIR}/src/library.hpp" OR TT_LIBRARY_COMMIT STREQUAL "")
  message(FATAL_ERROR "Set RAXMLNG_SOURCE_DIR to the patched RAxML-NG source and TT_LIBRARY_COMMIT to its commit")
endif()

# The version of RAxML-NG, from its source.
file(STRINGS "${RAXMLNG_SOURCE_DIR}/src/version.h" version_line REGEX "^#define RAXML_VERSION \"[^\"]+\"$")
if(NOT version_line MATCHES "^#define RAXML_VERSION \"([^\"]+)\"$")
  message(FATAL_ERROR "${RAXMLNG_SOURCE_DIR}/src/version.h defines no RAXML_VERSION")
endif()
set(RAXMLNG_VERSION "${CMAKE_MATCH_1}")

# The vector kernels of the target and their defines (cmake/simd.cmake of
# coraxlib): SSE3 on x86_64, SSE3 through sse2neon.h on aarch64, and AVX and
# AVX2 kernels on x86_64; WebAssembly has the generic kernels only. The
# processor comes from the predefined macros of the compiler, because the
# cross builds name only the compilers, so CMAKE_SYSTEM_PROCESSOR is the
# processor of the build machine.
set(TT_X86_64 OFF)
set(TT_AARCH64 OFF)
if(NOT EMSCRIPTEN)
  include(CheckSymbolExists)
  check_symbol_exists(__x86_64__ "" TT_COMPILER_X86_64)
  check_symbol_exists(__aarch64__ "" TT_COMPILER_AARCH64)
  if(TT_COMPILER_X86_64)
    set(TT_X86_64 ON)
  elseif(TT_COMPILER_AARCH64)
    set(TT_AARCH64 ON)
  else()
    message(FATAL_ERROR "No vector kernels for the target of ${CMAKE_C_COMPILER}")
  endif()
endif()
set(simd_definitions "")
if(TT_X86_64)
  set(simd_definitions HAVE_SSE3 HAVE_AVX HAVE_AVX2 HAVE_X86INTRIN_H)
elseif(TT_AARCH64)
  set(simd_definitions HAVE_SSE3 HAVE_SSE2NEON SSE2NEON_SUPPRESS_WARNINGS)
endif()

# coraxlib compiles into static libraries: no dllexport on Windows
# (patches/raxmlng/0011).
add_compile_definitions(CORAX_STATIC)

# Build the RAxML-NG, coraxlib, CPythia, and EBG libraries of one source tree
# with the given prefix: <prefix>corax (with corax_avx and corax_avx2 on
# x86_64), <prefix>cpythia, <prefix>ebg, and <prefix>raxmlng, whose C++ files
# compile with the given definitions.
function(raxmlng_libraries source_dir prefix)
  set(corax_dir "${source_dir}/libs/coraxlib/src/corax")
  set(cpythia_dir "${source_dir}/libs/coraxlib/lib/difficulty_prediction/src")
  set(ebg_dir "${source_dir}/libs/ebg")
  set(raxml_dir "${source_dir}/src")

  file(GLOB_RECURSE corax_sources "${corax_dir}/*.c" "${corax_dir}/*.cpp")
  file(GLOB corax_avx_sources "${corax_dir}/kernel/avx/*.c")
  file(GLOB corax_avx2_sources "${corax_dir}/kernel/avx2/*.c")
  file(GLOB corax_sse_sources "${corax_dir}/kernel/sse/*.c")
  list(REMOVE_ITEM corax_sources ${corax_avx_sources} ${corax_avx2_sources})
  # RAxML-NG does not use the EvolModel class of coraxlib, whose file defines
  # sysutil_file_exists() and isprefix() of RAxML-NG again; the raxml-ng program
  # never links it.
  list(REMOVE_ITEM corax_sources "${corax_dir}/model/evolmodel.cpp")
  if(NOT (TT_X86_64 OR TT_AARCH64))
    list(REMOVE_ITEM corax_sources ${corax_sse_sources})
  endif()
  set(corax_includes "${source_dir}/libs/coraxlib/src")

  add_library(${prefix}corax STATIC ${corax_sources})
  target_include_directories(${prefix}corax PRIVATE ${corax_includes} "${cpythia_dir}/corax")
  target_compile_definitions(${prefix}corax PRIVATE _GNU_SOURCE ${simd_definitions})
  set_target_properties(${prefix}corax PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
  # The SSE3 kernels need no flags: SSE3 is part of the x86_64 baseline of the
  # target (x86-64-v2), and NEON of aarch64.
  if(TT_X86_64)
    foreach(kernel avx avx2)
      add_library(${prefix}corax_${kernel} STATIC ${corax_${kernel}_sources})
      target_include_directories(${prefix}corax_${kernel} PRIVATE ${corax_includes})
      target_compile_definitions(${prefix}corax_${kernel} PRIVATE _GNU_SOURCE ${simd_definitions})
    endforeach()
    target_compile_options(${prefix}corax_avx PRIVATE -mavx)
    target_compile_options(${prefix}corax_avx2 PRIVATE -mfma -mavx2)
  endif()

  # CPythia and EBG compile with -O1, as their CMake projects do (EBG: for
  # numerical stability with GCC 12 and later).
  file(GLOB cpythia_sources "${cpythia_dir}/corax/difficulty.c" "${cpythia_dir}/corax/difficulty/prediction.c"
       "${cpythia_dir}/corax/difficulty/tu*.c")
  add_library(${prefix}cpythia STATIC ${cpythia_sources})
  target_include_directories(${prefix}cpythia PRIVATE ${corax_includes} "${cpythia_dir}" "${cpythia_dir}/corax")
  target_compile_options(${prefix}cpythia PRIVATE -O1)

  file(GLOB ebg_sources "${ebg_dir}/ebg.c" "${ebg_dir}/median_light/prediction.c" "${ebg_dir}/median_light/tu*.c")
  add_library(${prefix}ebg STATIC ${ebg_sources})
  target_include_directories(${prefix}ebg PRIVATE "${ebg_dir}")
  target_compile_options(${prefix}ebg PRIVATE -O1)

  # The sources of the program raxml-ng (src/CMakeLists.txt of RAxML-NG),
  # without VCF input and terraphast.
  file(GLOB raxml_sources "${raxml_dir}/*.cpp" "${raxml_dir}/util/*.cpp" "${raxml_dir}/io/*.cpp"
       "${raxml_dir}/bootstrap/*.cpp" "${raxml_dir}/autotune/*.cpp" "${raxml_dir}/loadbalance/*.cpp"
       "${raxml_dir}/topology/*.cpp" "${raxml_dir}/adaptive/*.cpp" "${raxml_dir}/modeltest/*.cpp")
  list(REMOVE_ITEM raxml_sources "${raxml_dir}/io/VCFStream.cpp")
  # The include folders, definitions, and thread flags of the RAxML-NG sources
  # are public, so that the program raxml-ng-upstream compiles main.cpp with
  # them.
  add_library(${prefix}raxmlng STATIC ${raxml_sources})
  target_include_directories(${prefix}raxmlng PUBLIC ${corax_includes} "${cpythia_dir}" "${cpythia_dir}/corax"
                             "${ebg_dir}")
  # _GNU_SOURCE, which the C++ compilers of Linux define, gives RAxML-NG
  # asprintf() and M_PI also with the MinGW headers.
  target_compile_definitions(${prefix}raxmlng PUBLIC _GNU_SOURCE ${simd_definitions})
  set_target_properties(${prefix}raxmlng PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

  if(RAXMLNG_PTHREADS)
    foreach(target corax cpythia ebg)
      target_compile_definitions(${prefix}${target} PRIVATE _RAXML_PTHREADS)
      target_compile_options(${prefix}${target} PRIVATE -pthread)
    endforeach()
    target_compile_definitions(${prefix}raxmlng PUBLIC _RAXML_PTHREADS)
    target_compile_options(${prefix}raxmlng PUBLIC -pthread)
  endif()
endfunction()

raxmlng_libraries("${RAXMLNG_SOURCE_DIR}" "")
# The library mode of the sources: the library entry instead of main()
# (patches/raxmlng/0001), the C asserts compiled out, which would end the
# calling program, and the C stdio output to stdout and stderr sent to the C++
# streams (src/library_stdio.h, patches/raxmlng/0003), first in every file.
target_compile_definitions(raxmlng PRIVATE RAXML_LIBRARY)
foreach(target raxmlng corax corax_avx corax_avx2 cpythia ebg)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE NDEBUG)
    target_compile_options(${target} PRIVATE "SHELL:-include ${RAXMLNG_SOURCE_DIR}/src/library_stdio.h")
  endif()
endforeach()

add_library(tt_raxmlng_shim STATIC tt_raxmlng.cpp)
target_compile_definitions(tt_raxmlng_shim PRIVATE
  "TT_LIBRARY_VERSION=\"${RAXMLNG_VERSION}\""
  "TT_LIBRARY_COMMIT=\"${TT_LIBRARY_COMMIT}\""
)
target_include_directories(tt_raxmlng_shim PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../common"
  "${RAXMLNG_SOURCE_DIR}/src"
)
set_target_properties(tt_raxmlng_shim PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(RAXMLNG_PTHREADS)
  target_compile_definitions(tt_raxmlng_shim PRIVATE _RAXML_PTHREADS)
  target_compile_options(tt_raxmlng_shim PRIVATE -pthread)
endif()

if(NOT RAXMLNG_UPSTREAM_SOURCE_DIR STREQUAL "")
  raxmlng_libraries("${RAXMLNG_UPSTREAM_SOURCE_DIR}" "upstream_")
  set(upstream_libraries upstream_raxmlng upstream_ebg upstream_cpythia upstream_corax)
  if(TT_X86_64)
    list(APPEND upstream_libraries upstream_corax_avx upstream_corax_avx2)
  endif()
  add_executable(raxml-ng-upstream "${RAXMLNG_UPSTREAM_SOURCE_DIR}/src/main.cpp")
  set_target_properties(raxml-ng-upstream PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  target_link_libraries(raxml-ng-upstream PRIVATE ${upstream_libraries} m)
  if(RAXMLNG_PTHREADS)
    target_link_options(raxml-ng-upstream PRIVATE -pthread)
  endif()
endif()
message(STATUS "RAxML-NG ${RAXMLNG_VERSION}, threads: ${RAXMLNG_PTHREADS}")
