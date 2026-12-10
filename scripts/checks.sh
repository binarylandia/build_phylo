# shellcheck shell=bash
#
# Checks of the archives, which scripts/main runs on every build. They read the
# tools and the target from the environment of the build image: CC, CXX, NM,
# OBJDUMP, READELF, TARGET_CPU_FLAGS, TARGET_RUNNER, TARGET_NO_RUN,
# CROSS_TARGET, and CONSUMER_CC, the C compiler that links the consumer check
# program as consumers of the archives do (default CC).

CHECKS_DIR="$(dirname "$(realpath "${BASH_SOURCE[0]}")")"

# The program that checks the contract of tt_build.h (see its header).
CONSUMER_CHECK_SOURCE="${CHECKS_DIR}/consumer-check.c"

# The linker script that resolves -lgcc_s to the static unwinder libgcc_eh.a,
# as the glibc builds of TreeTime link (dev/cross/static-unwinder of TreeTime),
# so a program that links the archives needs no libgcc_s.so.1.
STATIC_UNWINDER_DIR="${CHECKS_DIR}/static-unwinder"

# Succeed when programs of the target run on the build machine, directly or in
# TARGET_RUNNER.
function target_runs() {
  [[ -z "${TARGET_NO_RUN:-}" ]]
}

function is_wasm() {
  [[ "${CROSS_TARGET}" == wasm32-* ]]
}

# Fail unless every compile command of a CMake build (compile_commands.json)
# produces machine code (no -flto), and, for each C++ command: on WebAssembly,
# carries -fwasm-exceptions in the default legacy encoding; on native targets,
# carries the CPU flags of the target.
function check_compile_commands() {
  local commands="${1}/compile_commands.json"
  local count
  count="$(jq 'length' "${commands}")" || return
  if ((count == 0)); then
    printf 'ERROR: %s has no compile commands\n' "${commands}" >&2
    return 1
  fi
  local bad
  bad="$(jq -r '.[] | select(.command | test("(^| )-flto")) | .file' "${commands}")" || return
  if [[ -n "${bad}" ]]; then
    printf 'ERROR: these files compile to LLVM bitcode (-flto), which only the linker of the same LLVM links:\n%s\n' "${bad}" >&2
    return 1
  fi
  local cxx='select(.file | test("\\.(cpp|cc|cxx)$"))'
  local openmp
  openmp="$(jq -r "[.[] | ${cxx} | .command | test(\"(^| )-fopenmp( |$)\")] | unique | map(tostring) | join(\" \")" "${commands}")" || return
  if [[ "${openmp}" != "true" && "${openmp}" != "false" ]]; then
    printf 'ERROR: some C++ files of %s compile with -fopenmp and others without\n' "${1}" >&2
    return 1
  fi
  if is_wasm; then
    bad="$(jq -r ".[] | ${cxx} | select((.command | test(\"(^| )-fwasm-exceptions( |$)\") | not) or (.command | test(\"WASM_LEGACY_EXCEPTIONS=0\"))) | .file" "${commands}")" || return
    if [[ -n "${bad}" ]]; then
      printf 'ERROR: these files compile without -fwasm-exceptions in the legacy encoding:\n%s\n' "${bad}" >&2
      return 1
    fi
  else
    bad="$(jq -r --arg flags " ${TARGET_CPU_FLAGS:?} " ".[] | ${cxx} | select((\" \" + .command + \" \") | contains(\$flags) | not) | .file" "${commands}")" || return
    if [[ -n "${bad}" ]]; then
      printf 'ERROR: these files compile without the CPU flags %s:\n%s\n' "${TARGET_CPU_FLAGS}" "${bad}" >&2
      return 1
    fi
    bad="$(jq -r ".[] | select(.command | test(\"(^| )-m(avx|fma|sse4a|march=native)\")) | .file" "${commands}")" || return
    if [[ -n "${bad}" ]]; then
      printf 'ERROR: these files compile with CPU flags beyond the target baseline:\n%s\n' "${bad}" >&2
      return 1
    fi
  fi
  printf 'Compile commands of %s: %s, machine code%s\n' "${1##*/}" "${count}" \
    "$(is_wasm && printf ', -fwasm-exceptions' || printf ', %s' "${TARGET_CPU_FLAGS}")"
}

# Fail when the x86_64 code of an archive uses the AVX registers, which CPUs of
# the x86-64-v2 baseline lack.
function check_no_avx() {
  local lib="${1}"
  [[ "${CROSS_TARGET}" == x86_64-* ]] || return 0
  local count
  count="$("${OBJDUMP}" -d --no-show-raw-insn "${lib}" | grep -cE '%[yz]mm[0-9]')" || (($? == 1)) || return
  if ((count > 0)); then
    printf 'ERROR: %s has %s instructions on AVX registers, beyond the CPU baseline %s\n' "${lib}" "${count}" "${TARGET_CPU_FLAGS}" >&2
    return 1
  fi
}

# Fail unless an OpenMP archive calls the OpenMP runtime (__kmpc_fork_call,
# which clang emits for a parallel region), and unless a single-threaded
# archive calls no OpenMP function.
#   check_openmp_calls <archive> <true|false: built with OpenMP>
function check_openmp_calls() {
  local lib="${1}"
  local openmp="${2}"
  local symbols
  symbols="$("${NM}" --undefined-only --format=just-symbols "${lib}")" || return
  local calls
  calls="$(LC_ALL=C sort -u <<<"${symbols}" | { grep -E '^(__kmpc_|omp_)' || (($? == 1)); })" || return
  if [[ "${openmp}" == "true" ]] && ! grep -qx '__kmpc_fork_call' <<<"${calls}"; then
    printf 'ERROR: %s is an OpenMP archive, but has no parallel region (no call of __kmpc_fork_call)\n' "${lib}" >&2
    return 1
  fi
  if [[ "${openmp}" == "false" && -n "${calls}" ]]; then
    printf 'ERROR: %s is a single-threaded archive, but calls OpenMP: %s\n' "${lib}" "$(paste -sd ' ' - <<<"${calls}")" >&2
    return 1
  fi
}

# Print the names of the defined external symbols of an archive, sorted.
function defined_symbols() {
  "${NM}" --defined-only --extern-only --format=just-symbols "${1}" | LC_ALL=C sort -u
}

# Fail unless an archive defines every given symbol.
function check_defines() {
  local lib="${1}"
  shift
  local symbols
  symbols="$(defined_symbols "${lib}")" || return
  local missing
  missing="$(LC_ALL=C comm -23 <(printf '%s\n' "$@" | LC_ALL=C sort -u) <(printf '%s\n' "${symbols}"))"
  if [[ -n "${missing}" ]]; then
    printf 'ERROR: %s does not define: %s\n' "${lib}" "$(paste -sd ' ' - <<<"${missing}")" >&2
    return 1
  fi
}

# Fail when an archive defines any of the given symbols, which belong to the
# runtime archive.
function check_defines_none() {
  local lib="${1}"
  shift
  local symbols
  symbols="$(defined_symbols "${lib}")" || return
  local present
  present="$(LC_ALL=C comm -12 <(printf '%s\n' "$@" | LC_ALL=C sort -u) <(printf '%s\n' "${symbols}"))"
  if [[ -n "${present}" ]]; then
    printf 'ERROR: %s defines symbols of the runtime archive: %s\n' "${lib}" "$(paste -sd ' ' - <<<"${present}")" >&2
    return 1
  fi
}

# Fail when a Linux program needs a shared library or a symbol version beyond
# what the oldest supported system provides: glibc 2.17 and its libraries on
# glibc targets (no libgcc_s.so.1, no libstdc++.so.6), nothing on musl targets.
function check_system_dependencies() {
  local program="${1}"
  local dynamic
  dynamic="$("${READELF}" --dynamic "${program}")" || return
  local needed
  needed="$(sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\1/p' <<<"${dynamic}")"
  case "${CROSS_TARGET}" in
  *-linux-gnu)
    local allowed='^(libc\.so\.6|libm\.so\.6|libpthread\.so\.0|libdl\.so\.2|librt\.so\.1|ld-linux-[a-z0-9_-]+\.so\.[0-9]+)$'
    local extra
    extra="$(grep -vE "${allowed}" <<<"${needed}" || true)"
    if [[ -n "${extra}" ]]; then
      printf 'ERROR: %s needs shared libraries beyond glibc: %s\n' "${program}" "$(paste -sd ' ' - <<<"${extra}")" >&2
      return 1
    fi
    local newest
    newest="$("${READELF}" --version-info "${program}" | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)+' | sort -uV | tail -1)" || return
    if [[ "$(printf '%s\n%s\n' "GLIBC_2.17" "${newest}" | sort -V | tail -1)" != "GLIBC_2.17" ]]; then
      printf 'ERROR: %s needs %s, newer than GLIBC_2.17\n' "${program}" "${newest}" >&2
      return 1
    fi
    printf 'System dependencies of %s: %s, symbols up to %s\n' "${program##*/}" "$(paste -sd ' ' - <<<"${needed}")" "${newest}"
    ;;
  *-linux-musl)
    if [[ -n "${needed}" ]] || "${READELF}" --program-headers "${program}" | grep -q 'INTERP'; then
      printf 'ERROR: %s is not a static executable: it needs %s\n' "${program}" "$(paste -sd ' ' - <<<"${needed}")" >&2
      return 1
    fi
    printf 'System dependencies of %s: none (static)\n' "${program##*/}"
    ;;
  *)
    printf 'ERROR: no system dependency rules for %s\n' "${CROSS_TARGET}" >&2
    return 1
    ;;
  esac
}

# Run the consumer check program with a command and fail unless it exits with 0
# and writes nothing to stdout and stderr: the library must send all its output
# to the log callback.
function run_consumer_check() {
  local label="${1}"
  shift
  local out_file
  local err_file
  out_file="$(mktemp)"
  err_file="$(mktemp)"
  local status=0
  timeout --kill-after=10s 900s "$@" >"${out_file}" 2>"${err_file}" || status=$?
  local out
  local err
  out="$(<"${out_file}")"
  err="$(<"${err_file}")"
  rm -f -- "${out_file}" "${err_file}"
  if ((status != 0)) || [[ -n "${out}" || -n "${err}" ]]; then
    printf 'ERROR: the consumer check (%s) exited with %s and wrote to stdout:\n%s\nand to stderr:\n%s\n' \
      "${label}" "${status}" "${out}" "${err}" >&2
    return 1
  fi
  printf 'Consumer check passed (%s): stdout and stderr empty\n' "${label}"
}

# Link the consumer check program against an installed library archive and the
# runtime archive of its target with the flags that their pkg-config files
# print, as a consumer does, check its system dependencies, and run it. The
# macros select the library and the thread count of each request
# (TT_CHECK_NUM_THREADS, see scripts/consumer-check.c).
#   check_consumer <pkg-config path> <module> <work dir> <variant> [-D... macros]
function check_consumer() {
  local pc_path="${1}"
  local module="${2}"
  local work_dir="${3}"
  local variant="${4}"
  shift 4
  local macros=("$@")
  rm -rf "${work_dir}"
  mkdir -p "${work_dir}"
  local flags
  flags="$(PKG_CONFIG_PATH="" PKG_CONFIG_LIBDIR="${pc_path}" pkg-config --static --cflags --libs "${module}")" || return
  local words=()
  read -ra words <<<"${flags}"

  if is_wasm; then
    # The link of TreeTime's modules: rustc passes -fwasm-exceptions to emcc, and
    # -sDEFAULT_TO_CXX links libc++ and libc++abi into a program whose main is
    # not C++. The threaded module runs the checks again on a pthread. Its
    # pthread pool holds that pthread and the OpenMP threads of both threads
    # that call the library, because a thread that a blocked thread starts
    # beyond the pool never runs: PTHREAD_POOL_SIZE_STRICT=2 makes that an
    # error instead of a hang.
    local link=(
      -O2 -fwasm-exceptions -sDEFAULT_TO_CXX -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=8MB -sEXIT_RUNTIME
    )
    if [[ "${variant}" == mt || "${variant}" == mt-* ]]; then
      link+=(-pthread -sPTHREAD_POOL_SIZE=8 -sPTHREAD_POOL_SIZE_STRICT=2 -DTT_CHECK_SECOND_THREAD)
    fi
    local program="${work_dir}/consumer-check.js"
    printf '{"type": "commonjs"}\n' >"${work_dir}/package.json"
    emcc "${link[@]}" ${macros[@]+"${macros[@]}"} "${CONSUMER_CHECK_SOURCE}" "${words[@]}" -o "${program}" || return
    run_consumer_check "node, ${variant} module" node "${program}" || return
    if [[ "${variant}" == "plain" ]]; then
      run_consumer_check "bun, ${variant} module" bun "${program}" || return
    fi
    return
  fi

  local program="${work_dir}/consumer-check"
  local link=(-O2 -pthread)
  if [[ "${CROSS_TARGET}" == *-linux-gnu ]]; then
    link+=("-L${STATIC_UNWINDER_DIR}")
  fi
  local consumer_cc
  read -ra consumer_cc <<<"${CONSUMER_CC:-${CC}}"
  "${consumer_cc[@]}" "${link[@]}" -DTT_CHECK_SECOND_THREAD ${macros[@]+"${macros[@]}"} -o "${program}" "${CONSUMER_CHECK_SOURCE}" "${words[@]}" || return
  check_system_dependencies "${program}" || return
  if ! target_runs; then
    printf 'Linked %s without running it: %s\n' "${program##*/}" "${TARGET_NO_RUN}"
    return
  fi
  # The program runs in the emulator or loader that TARGET_RUNNER names, or
  # directly when TARGET_RUNNER is empty.
  local runner=()
  read -ra runner <<<"${TARGET_RUNNER?TARGET_RUNNER names the runner of the target, empty when programs run directly}"
  run_consumer_check "${CROSS_TARGET}, main thread and a second thread" ${runner[@]+"${runner[@]}"} "${program}" || return
}
