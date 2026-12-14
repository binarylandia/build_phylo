# shellcheck shell=bash
#
# Checks of the archives, which scripts/main runs on every build. They read the
# tools and the target from the environment of the build image: CC, CXX, NM,
# OBJDUMP, READELF, READOBJ, TARGET_CPU_FLAGS, TARGET_RUNNER, TARGET_NO_RUN,
# MACOSX_DEPLOYMENT_TARGET, CROSS_TARGET, and CONSUMER_CC, the C compiler that
# links the consumer check program as consumers of the archives do (default CC).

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

# The DLLs that programs of x86_64-win7-windows-gnu may import: the C runtime
# msvcrt.dll and the system DLLs that the MinGW GCC driver links by default,
# which every Windows since Windows 7 has.
WINDOWS7_SYSTEM_DLLS=(advapi32.dll kernel32.dll msvcrt.dll shell32.dll user32.dll)

# Print the object file format of the target: elf, macho, coff, or wasm.
function object_format() {
  case "${CROSS_TARGET}" in
  *-linux-*) printf 'elf\n' ;;
  *-apple-darwin) printf 'macho\n' ;;
  *-windows-*) printf 'coff\n' ;;
  wasm32-*) printf 'wasm\n' ;;
  *)
    printf 'ERROR: no object file format for %s\n' "${CROSS_TARGET}" >&2
    return 1
    ;;
  esac
}

# Print the prefix that the target puts in front of C symbol names: _ on Mach-O,
# nothing elsewhere.
function symbol_prefix() {
  local cc=()
  read -ra cc <<<"${CC}"
  "${cc[@]}" -dM -E -x c /dev/null | awk '$2 == "__USER_LABEL_PREFIX__" {print $3}'
}

# Fail unless every compile command of a CMake build (compile_commands.json)
# compiles for a link-time optimization (-flto) when the second argument is
# true, and to machine code otherwise; on WebAssembly, that each C++ command
# carries -fwasm-exceptions in the default legacy encoding; on native targets,
# that each C and C++ command carries the CPU flags of the target, and no CPU
# flags beyond them (-mavx, -march=native, ...), except the kernel files that
# the library selects by the CPU at run time (an extended regular expression of
# their paths).
#   check_compile_commands <CMake build folder> <true|false: link-time optimization> [kernel files]
function check_compile_commands() {
  local commands="${1}/compile_commands.json"
  local lto="${2}"
  local kernels="${3:-}"
  local count
  count="$(jq 'length' "${commands}")" || return
  if ((count == 0)); then
    printf 'ERROR: %s has no compile commands\n' "${commands}" >&2
    return 1
  fi
  local bad
  bad="$(jq -r --arg lto "${lto}" '.[] | select((.command | test("(^| )-flto")) != ($lto == "true")) | .file' "${commands}")" || return
  if [[ -n "${bad}" ]]; then
    printf 'ERROR: these files compile %s -flto:\n%s\n' "$([[ "${lto}" == true ]] && printf without || printf with)" "${bad}" >&2
    return 1
  fi
  local cxx='select(.file | test("\\.(cpp|cc|cxx)$"))'
  local sources='select(.file | test("\\.(c|cpp|cc|cxx)$"))'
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
    bad="$(jq -r --arg flags " ${TARGET_CPU_FLAGS:?} " ".[] | ${sources} | select((\" \" + .command + \" \") | contains(\$flags) | not) | .file" "${commands}")" || return
    if [[ -n "${bad}" ]]; then
      printf 'ERROR: these files compile without the CPU flags %s:\n%s\n' "${TARGET_CPU_FLAGS}" "${bad}" >&2
      return 1
    fi
    bad="$(jq -r --arg kernels "${kernels}" ".[] | select(.command | test(\"(^| )-m(avx|fma|sse4a|bmi|f16c|lzcnt|(arch|cpu|tune)=native)\")) | select(\$kernels == \"\" or (.file | test(\$kernels) | not)) | .file" "${commands}")" || return
    if [[ -n "${bad}" ]]; then
      printf 'ERROR: these files compile with CPU flags beyond the target baseline:\n%s\n' "${bad}" >&2
      return 1
    fi
  fi
  printf 'Compile commands of %s: %s, %s%s\n' "${1##*/}" "${count}" \
    "$([[ "${lto}" == true ]] && printf 'bitcode for the relocatable link' || printf 'machine code')" \
    "$(is_wasm && printf ', -fwasm-exceptions' || printf ', %s' "${TARGET_CPU_FLAGS}")"
}

# Fail unless every member of an archive is an object file of machine code, not
# LLVM bitcode, which only the linker of the same LLVM links.
function check_machine_code() {
  local lib="${1}"
  local members
  members="$("${AR}" t "${lib}" | grep -c .)" || return
  local headers
  headers="$("${READOBJ:?}" --file-headers "${lib}" 2>&1)" || {
    printf 'ERROR: %s holds a member that is no object file of machine code:\n%s\n' "${lib}" "$(grep -iE 'error|not recognized' <<<"${headers}" | head -5)" >&2
    return 1
  }
  local objects
  objects="$(grep -c '^Format: ' <<<"${headers}")" || return
  if ((objects != members)); then
    printf 'ERROR: %s has %s members, of which %s are object files of machine code\n' "${lib}" "${members}" "${objects}" >&2
    return 1
  fi
}

# Fail when the x86_64 code of an archive has AVX instructions, which CPUs of
# the x86-64-v2 baseline lack, outside the kernels that the library selects by
# the CPU at run time: instructions on the ymm and zmm registers, and the VEX and
# EVEX encodings of instructions on the xmm registers (their mnemonics start with
# v), which -mavx gives scalar and 128-bit code. Every function with AVX
# instructions must be defined in a kernel library, and no other library of the
# archive may define it, because the link could keep that copy for the code that
# runs without AVX. Names compare without the suffix of a compiler clone (.cold,
# .llvm.<n>), and without the private prefix that link_library_archive gives the
# symbols of a COFF archive, because the static libraries carry the names
# before it.
#   check_no_avx <archive> <private prefix> [<kernel static library>... -- <other static library>...]
function check_no_avx() {
  local lib="${1}"
  local private="${2}"
  shift 2
  local kernels=()
  while (($# > 0)) && [[ "${1}" != -- ]]; do
    kernels+=("${1}")
    shift
  done
  (($# == 0)) || shift
  local others=("$@")
  [[ "${CROSS_TARGET}" == x86_64-* ]] || return 0
  local disassembly
  disassembly="$("${OBJDUMP}" -d --no-show-raw-insn "${lib}")" || return
  local prefix
  prefix="$(symbol_prefix)" || return
  local functions
  functions="$(awk -v prefix="${prefix}" -v private="${private}" '
    /^[0-9a-f]+ <.+>:$/ {
      name = substr($0, index($0, "<") + 1); name = substr(name, 1, length(name) - 2); sub(/\..*/, "", name)
      if (index(name, prefix private) == 1) name = prefix substr(name, length(prefix private) + 1)
    }
    name != "" && (/%[yz]mm[0-9]/ || /\tv[a-z0-9]+[ \t].*%xmm[0-9]/) { print name }' <<<"${disassembly}" | LC_ALL=C sort -u)"
  [[ -n "${functions}" ]] || return 0
  if ((${#kernels[@]} == 0)); then
    printf 'ERROR: %s has %s functions with AVX instructions, beyond the CPU baseline %s:\n%s\n' \
      "${lib}" "$(grep -c . <<<"${functions}")" "${TARGET_CPU_FLAGS}" "$(head -10 <<<"${functions}")" >&2
    return 1
  fi
  local kernel_symbols
  kernel_symbols="$("${NM}" --quiet --defined-only --format=just-symbols "${kernels[@]}" | awk 'NF == 1 && $1 !~ /:$/ {sub(/\..*/, "", $1); print $1}' | LC_ALL=C sort -u)" || return
  local outside
  outside="$(LC_ALL=C comm -23 <(printf '%s\n' "${functions}") <(printf '%s\n' "${kernel_symbols}"))"
  if [[ -n "${outside}" ]]; then
    printf 'ERROR: %s has %s functions with AVX instructions outside its run-time dispatched kernels:\n%s\n' \
      "${lib}" "$(grep -c . <<<"${outside}")" "$(head -10 <<<"${outside}")" >&2
    return 1
  fi
  local other_symbols
  other_symbols="$("${NM}" --quiet --defined-only --extern-only --format=just-symbols "${others[@]}" | awk 'NF == 1 && $1 !~ /:$/ {sub(/\..*/, "", $1); print $1}' | LC_ALL=C sort -u)" || return
  local shared
  shared="$(LC_ALL=C comm -12 <(printf '%s\n' "${functions}") <(printf '%s\n' "${other_symbols}"))"
  if [[ -n "${shared}" ]]; then
    printf 'ERROR: %s has %s functions with AVX instructions that its libraries without AVX also define:\n%s\n' \
      "${lib}" "$(grep -c . <<<"${shared}")" "$(head -10 <<<"${shared}")" >&2
    return 1
  fi
  printf 'AVX instructions of %s: %s functions, all of its run-time dispatched kernels\n' "${lib##*/}" "$(grep -c . <<<"${functions}")"
}

# Fail unless an OpenMP archive calls the function of its OpenMP runtime that
# starts a parallel region (__kmpc_fork_call of libomp from clang, GOMP_parallel
# of libgomp from GCC), and unless a single-threaded archive (no function given)
# calls no OpenMP function.
#   check_openmp_calls <archive> [parallel region function]
function check_openmp_calls() {
  local lib="${1}"
  local parallel="${2:-}"
  local symbols
  symbols="$(archive_symbols "${lib}" --undefined-only)" || return
  local calls
  calls="$(grep -E '^(__kmpc_|omp_|GOMP_)' <<<"${symbols}" || (($? == 1)))" || return
  if [[ -n "${parallel}" ]] && ! grep -qxF "${parallel}" <<<"${calls}"; then
    printf 'ERROR: %s is an OpenMP archive, but has no parallel region (no call of %s)\n' "${lib}" "${parallel}" >&2
    return 1
  fi
  if [[ -z "${parallel}" && -n "${calls}" ]]; then
    printf 'ERROR: %s is a single-threaded archive, but calls OpenMP: %s\n' "${lib}" "$(paste -sd ' ' - <<<"${calls}")" >&2
    return 1
  fi
}

# Fail unless a pthreads archive starts threads: it calls pthread_create, the
# std::thread start of libstdc++ (std::thread::_M_start_thread) or of libc++
# with Windows threads (std::__libcpp_thread_create, llvm-mingw), or
# _beginthreadex of the Windows C runtime.
function check_thread_start() {
  local lib="${1}"
  local symbols
  symbols="$(archive_symbols "${lib}" --undefined-only)" || return
  local starts
  starts="$(grep -E '^(pthread_create|_ZNSt6thread15_M_start_thread.*|_ZNSt3__122__libcpp_thread_create.*|_beginthreadex)$' <<<"${symbols}" || (($? == 1)))" || return
  if [[ -z "${starts}" ]]; then
    printf 'ERROR: %s is a pthreads archive, but starts no thread (no call of pthread_create, std::thread::_M_start_thread, std::__libcpp_thread_create, or _beginthreadex)\n' "${lib}" >&2
    return 1
  fi
  printf 'Thread start of %s: %s\n' "${lib##*/}" "$(paste -sd ' ' - <<<"${starts}")"
}

# Print the names of the defined (--defined-only) or undefined (--undefined-only)
# external symbols of an archive, or all symbols with --no-extern-only, without
# the symbol prefix of the target, sorted and without duplicates.
#   archive_symbols <archive> <--defined-only|--undefined-only> [--no-extern-only]
function archive_symbols() {
  local lib="${1}"
  local selection="${2}"
  local prefix
  prefix="$(symbol_prefix)" || return
  local args=("${selection}" --format=just-symbols)
  [[ "${3:-}" == --no-extern-only ]] || args+=(--extern-only)
  local symbols
  symbols="$("${NM}" "${args[@]}" "${lib}")" || return
  awk -v prefix="${prefix}" 'NF == 1 && $1 !~ /:$/ {
    name = $1
    if (prefix != "" && index(name, prefix) == 1) name = substr(name, length(prefix) + 1)
    print name
  }' <<<"${symbols}" | LC_ALL=C sort -u
}

# Print the names of the defined external symbols of an archive, sorted.
function defined_symbols() {
  archive_symbols "${1}" --defined-only
}

# Fail unless a library archive defines no external symbol beyond its interface
# (the functions of tt_build.h for the library) and symbols with the private
# prefix of the library, so that the symbols of two libraries never collide
# (see link_library_archive of scripts/main).
#   check_exported_symbols <archive> <private prefix> <interface symbol>...
function check_exported_symbols() {
  local lib="${1}"
  local private_prefix="${2}"
  shift 2
  local symbols
  symbols="$(defined_symbols "${lib}")" || return
  local others
  others="$(LC_ALL=C comm -23 <(printf '%s\n' "${symbols}") <(printf '%s\n' "$@" | LC_ALL=C sort -u))"
  local count
  count="$(awk -v p="${private_prefix}" 'index($0, p) == 1' <<<"${others}" | grep -c . || (($? == 1)))" || return
  others="$(awk -v p="${private_prefix}" 'NF && index($0, p) != 1' <<<"${others}")"
  if [[ -n "${others}" ]]; then
    printf 'ERROR: %s exports symbols beyond %s:\n%s\n' "${lib}" "$*" "$(head -20 <<<"${others}")" >&2
    return 1
  fi
  printf 'Exported symbols of %s: %s, and %s symbols with the private prefix %s\n' "${lib##*/}" "$*" "${count}" "${private_prefix}"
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
# runtime archive, also as a local symbol.
function check_defines_none() {
  local lib="${1}"
  shift
  local symbols
  symbols="$(archive_symbols "${lib}" --defined-only --no-extern-only)" || return
  local present
  present="$(LC_ALL=C comm -12 <(printf '%s\n' "$@" | LC_ALL=C sort -u) <(printf '%s\n' "${symbols}"))"
  if [[ -n "${present}" ]]; then
    printf 'ERROR: %s defines symbols of the runtime archive: %s\n' "${lib}" "$(paste -sd ' ' - <<<"${present}")" >&2
    return 1
  fi
}

# Fail when a program needs a shared library or a symbol version beyond what
# the oldest supported system of the target provides: glibc 2.17 and its
# libraries on glibc targets (no libgcc_s.so.1, no libstdc++.so.6), nothing on
# musl targets, libSystem and the system libc++ on macOS (with the minimum macOS
# version MACOSX_DEPLOYMENT_TARGET), the system DLLs and msvcrt.dll of Windows 7
# on x86_64-win7-windows-gnu, and the system DLLs and the UCRT on the other
# Windows targets.
function check_system_dependencies() {
  local program="${1}"
  case "${CROSS_TARGET}" in
  *-apple-darwin)
    check_macos_dependencies "${program}"
    return
    ;;
  *-win7-windows-gnu)
    check_windows_dependencies "${program}" "${WINDOWS7_SYSTEM_DLLS[@]}"
    return
    ;;
  *-windows-*)
    check_windows_dependencies "${program}" kernel32.dll 'api-ms-win-crt-*-l1-1-0.dll'
    return
    ;;
  esac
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

# Print a macOS version without trailing zero components (11.0.0 -> 11).
function macos_version_normalized() {
  local version="${1}"
  while [[ "${version}" == *.0 ]]; do
    version="${version%.0}"
  done
  printf '%s\n' "${version}"
}

# Print the distinct minimum macOS versions of the Mach-O files in the given
# files (objects, archives, executables), without trailing zero components:
# the version of LC_VERSION_MIN_MACOSX, which the linker writes for deployment
# targets before 10.14, or the minos of LC_BUILD_VERSION.
function macos_versions_min() {
  local versions
  versions="$("${OBJDUMP}" --macho --private-headers "$@" |
    awk '$1 == "cmd" {cmd = $2} cmd == "LC_VERSION_MIN_MACOSX" && $1 == "version" {print $2} cmd == "LC_BUILD_VERSION" && $1 == "minos" {print $2}')" || return
  local version
  for version in ${versions}; do
    macos_version_normalized "${version}"
  done | sort -uV
}

# Fail when an object of an archive needs a newer macOS than
# MACOSX_DEPLOYMENT_TARGET, which would raise the minimum macOS version of the
# programs that link it.
function check_macos_version_min() {
  local lib="${1}"
  local versions
  versions="$(macos_versions_min "${lib}")" || return
  local target
  target="$(macos_version_normalized "${MACOSX_DEPLOYMENT_TARGET:?}")"
  if [[ -z "${versions}" ]]; then
    printf 'ERROR: %s has no minimum macOS version\n' "${lib}" >&2
    return 1
  fi
  if [[ "$(printf '%s\n%s\n' "${versions}" "${target}" | sort -V | tail -1)" != "${target}" ]]; then
    printf 'ERROR: %s has objects for macOS %s, newer than the deployment target %s\n' "${lib}" "$(paste -sd ' ' - <<<"${versions}")" "${MACOSX_DEPLOYMENT_TARGET}" >&2
    return 1
  fi
  printf 'Minimum macOS versions of the objects of %s: %s\n' "${lib##*/}" "$(paste -sd ' ' - <<<"${versions}")"
}

# Fail unless a macOS program loads only libSystem and the libc++ of the system,
# and has the minimum macOS version MACOSX_DEPLOYMENT_TARGET.
function check_macos_dependencies() {
  local program="${1}"
  local dylibs
  dylibs="$("${OBJDUMP}" --macho --dylibs-used "${program}")" || return
  local used
  used="$(sed -n 's/^[[:space:]]*\(\/[^ ]*\) (.*$/\1/p' <<<"${dylibs}")"
  local extra
  extra="$(grep -vxE '/usr/lib/(libSystem\.B|libc\+\+\.1)\.dylib' <<<"${used}" || true)"
  if [[ -z "${used}" || -n "${extra}" ]]; then
    printf 'ERROR: %s loads libraries beyond libSystem and libc++: %s\n' "${program}" "$(paste -sd ' ' - <<<"${used}")" >&2
    return 1
  fi
  local versions
  versions="$(macos_versions_min "${program}")" || return
  if [[ "${versions}" != "$(macos_version_normalized "${MACOSX_DEPLOYMENT_TARGET:?}")" ]]; then
    printf 'ERROR: %s has the minimum macOS version "%s", not the deployment target %s\n' "${program}" "$(paste -sd ' ' - <<<"${versions}")" "${MACOSX_DEPLOYMENT_TARGET}" >&2
    return 1
  fi
  printf 'System dependencies of %s: %s, macOS %s or newer\n' "${program##*/}" "$(paste -sd ' ' - <<<"${used}")" "${MACOSX_DEPLOYMENT_TARGET}"
}

# Fail unless a Windows program imports only DLLs that match the given glob
# patterns (case-insensitive) and has no export table: a program that links the
# archives exports none of their symbols.
#   check_windows_dependencies <program> <DLL pattern>...
function check_windows_dependencies() {
  local program="${1}"
  shift
  local imports
  imports="$("${READOBJ:?}" --coff-imports "${program}")" || return
  local dlls
  dlls="$(sed -n 's/^[[:space:]]*Name: //p' <<<"${imports}" | tr '[:upper:]' '[:lower:]' | LC_ALL=C sort -u)"
  local extra=()
  local dll
  local pattern
  local allowed
  for dll in ${dlls}; do
    allowed=false
    for pattern in "$@"; do
      # shellcheck disable=SC2053 # the pattern is a glob
      [[ "${dll}" == ${pattern} ]] && allowed=true
    done
    "${allowed}" || extra+=("${dll}")
  done
  if [[ -z "${dlls}" || ${#extra[@]} -gt 0 ]]; then
    printf 'ERROR: %s imports DLLs beyond %s: %s\n' "${program}" "$*" "${extra[*]:-none}" >&2
    return 1
  fi
  local exports
  exports="$("${READOBJ}" --coff-exports "${program}")" || return
  local names
  names="$(sed -n 's/^[[:space:]]*Name: //p' <<<"${exports}")"
  if [[ -n "${names}" ]]; then
    printf 'ERROR: %s exports symbols: %s\n' "${program}" "$(paste -sd ' ' - <<<"${names}")" >&2
    return 1
  fi
  printf 'System dependencies of %s: %s, no exports\n' "${program##*/}" "$(paste -sd ' ' - <<<"${dlls}")"
}

# Fail when an object of a Windows archive carries an export directive
# (-export:<symbol> in its .drectve section). The linker adds each such symbol
# to the export table of every program and DLL that links the archive, and no
# linker option of the consumer removes it. The linker reads the directives
# case-insensitively, with - or / in front.
function check_archive_exports() {
  local lib="${1}"
  local directives
  directives="$("${READOBJ:?}" --coff-directives "${lib}")" || return
  local exports
  exports="$(awk '/^File: / {member = $2} {
    for (i = 1; i <= NF; i++) if (tolower($i) ~ /^[-\/]export:/) print member " " $i
  }' <<<"${directives}")" || return
  if [[ -n "${exports}" ]]; then
    printf 'ERROR: %s has %s export directives, which make consumers export its symbols:\n%s\n' "${lib}" "$(wc -l <<<"${exports}")" "${exports}" >&2
    return 1
  fi
}

# The time limits of one consumer check run: natively, and in an emulator (the
# runner of the target, such as qemu or Wine, and the emulator of the baseline
# CPU), which runs the OpenMP checks of IQ-TREE in 6 to more than 15 minutes on
# a loaded build machine.
CONSUMER_CHECK_TIMEOUT=900s
BASELINE_CHECK_TIMEOUT=2700s

# Run the consumer check program with a command in an empty working folder and
# fail unless it exits with 0 within the time limit, writes nothing to stdout
# and stderr, and leaves the folder empty: the library must send all its output
# to the log callback and write no file. Print the seconds of the run with the
# load average of the machine, which the time of a check depends on.
#   run_consumer_check <label> <time limit> <command>...
function run_consumer_check() {
  local label="${1}"
  local limit="${2}"
  shift 2
  local out_file
  local err_file
  local work_dir
  out_file="$(mktemp)"
  err_file="$(mktemp)"
  work_dir="$(mktemp -d)"
  local status=0
  local start="${EPOCHREALTIME}"
  timeout --kill-after=10s "${limit}" env -C "${work_dir}" "$@" >"${out_file}" 2>"${err_file}" || status=$?
  local seconds
  seconds="$(awk -v start="${start}" -v end="${EPOCHREALTIME}" 'BEGIN { printf "%.0f", end - start }')"
  local load
  load="$(cut -d' ' -f1-3 /proc/loadavg)"
  local out
  local err
  local files
  # The sizes, because the text loses its trailing line ends: output of only
  # line ends is output too.
  local out_bytes
  local err_bytes
  out_bytes="$(stat -c %s -- "${out_file}")"
  err_bytes="$(stat -c %s -- "${err_file}")"
  out="$(<"${out_file}")"
  err="$(<"${err_file}")"
  files="$(find "${work_dir}" -mindepth 1 -printf '%P\n')"
  rm -f -- "${out_file}" "${err_file}"
  rm -rf -- "${work_dir}"
  if ((status != 0 || out_bytes != 0 || err_bytes != 0)); then
    printf 'ERROR: the consumer check (%s) exited with %s after %s s (load average %s) and wrote %s bytes to stdout:\n%s\nand %s bytes to stderr:\n%s\n' \
      "${label}" "${status}" "${seconds}" "${load}" "${out_bytes}" "${out}" "${err_bytes}" "${err}" >&2
    return 1
  fi
  if [[ -n "${files}" ]]; then
    printf 'ERROR: the consumer check (%s) wrote files into its working folder:\n%s\n' "${label}" "${files}" >&2
    return 1
  fi
  printf 'Consumer check passed (%s) in %s s (load average %s): stdout and stderr empty, no file written\n' "${label}" "${seconds}" "${load}"
}

# Succeed when the macro list already disables the large-alignment check.
function macros_disable_large() {
  local macro
  for macro in "$@"; do
    [[ "${macro}" == -DTT_CHECK_LARGE=0 ]] && return 0
  done
  return 1
}

# Link the consumer check program against installed library archives and the
# runtime archive of their target with the flags that their pkg-config files
# print, as a consumer does, check its system dependencies, and run it, also in
# TARGET_BASELINE_RUNNER, the emulator of the oldest CPU of the target baseline,
# where the image names one. The macros select the library and the thread
# count of each request (TT_CHECK_NUM_THREADS, see scripts/consumer-check.c).
# A pthreads archive gets a second program without a thread of its own, linked
# without -pthread and with the pkg-config flags of the first module alone (no
# joint CMAPLE link, whose OpenMP flags could add the thread library), which
# proves that its pkg-config file names the thread library. With
# --no-baseline-large, a native program that runs the large alignment gets a
# separate binary compiled with -DTT_CHECK_LARGE=0 for TARGET_BASELINE_RUNNER,
# so the large alignment still runs natively and the small checks still run in
# TARGET_BASELINE_RUNNER.
#   check_consumer [--no-baseline-large] <pkg-config path> <modules> <work dir> <variant> [-D... macros]
function check_consumer() {
  local baseline_large=true
  if [[ "${1:-}" == --no-baseline-large ]]; then
    baseline_large=false
    shift
  fi
  local pc_path="${1}"
  local modules=()
  read -ra modules <<<"${2}"
  local work_dir="${3}"
  local variant="${4}"
  shift 4
  local macros=("$@")
  rm -rf "${work_dir}"
  mkdir -p "${work_dir}"
  local flags
  flags="$(PKG_CONFIG_PATH="" PKG_CONFIG_LIBDIR="${pc_path}" pkg-config --static --cflags --libs "${modules[@]}")" || return
  local words=()
  read -ra words <<<"${flags}"
  local own_flags
  own_flags="$(PKG_CONFIG_PATH="" PKG_CONFIG_LIBDIR="${pc_path}" pkg-config --static --cflags --libs "${modules[0]}")" || return
  local own_words=()
  read -ra own_words <<<"${own_flags}"
  local own_macros=()
  local macro
  for macro in ${macros[@]+"${macros[@]}"}; do
    [[ "${macro}" == -DTT_CHECK_JOINT_CMAPLE ]] || own_macros+=("${macro}")
  done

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
    local second_thread=()
    if [[ "${variant}" == mt || "${variant}" == mt-* ]]; then
      link+=(-sPTHREAD_POOL_SIZE=8 -sPTHREAD_POOL_SIZE_STRICT=2)
      second_thread=(-pthread -DTT_CHECK_SECOND_THREAD)
    fi
    printf '{"type": "commonjs"}\n' >"${work_dir}/package.json"
    # The threads of a pthreads library block the thread that calls it until
    # they end, which the main thread of the browser and of node must not do:
    # main() runs on a pthread, as a program that calls the library from a
    # worker does. A first program, which starts no thread of its own, links
    # with the -pthread of the pkg-config file alone and runs every check;
    # the second-thread program then skips the large alignment.
    if [[ "${variant}" == *-pthreads ]]; then
      link+=(-sPROXY_TO_PTHREAD)
      local main_program="${work_dir}/consumer-check-main.js"
      emcc "${link[@]}" ${own_macros[@]+"${own_macros[@]}"} "${CONSUMER_CHECK_SOURCE}" "${own_words[@]}" -o "${main_program}" || return
      run_consumer_check "node, ${variant} module, pkg-config flags only" "${CONSUMER_CHECK_TIMEOUT}" node "${main_program}" || return
      second_thread+=(-DTT_CHECK_LARGE=0)
    fi
    local program="${work_dir}/consumer-check.js"
    emcc "${link[@]}" ${second_thread[@]+"${second_thread[@]}"} ${macros[@]+"${macros[@]}"} "${CONSUMER_CHECK_SOURCE}" "${words[@]}" -o "${program}" || return
    run_consumer_check "node, ${variant} module" "${CONSUMER_CHECK_TIMEOUT}" node "${program}" || return
    if [[ "${variant}" == "plain" ]]; then
      run_consumer_check "bun, ${variant} module" "${CONSUMER_CHECK_TIMEOUT}" bun "${program}" || return
    fi
    return
  fi

  local program="${work_dir}/consumer-check"
  local exe=""
  local link=(-O2)
  case "${CROSS_TARGET}" in
  *-linux-gnu) link+=("-L${STATIC_UNWINDER_DIR}") ;;
  # Static programs, as TreeTime links them: musl, and on Windows everything
  # but the C runtime and the system DLLs (also the winpthreads of the check's
  # second thread).
  *-linux-musl | *-windows-*) link+=(-static) ;;
  esac
  [[ "${CROSS_TARGET}" == *-windows-* ]] && exe=".exe"
  local consumer_cc
  read -ra consumer_cc <<<"${CONSUMER_CC:-${CC}}"
  # A runner that prepares its state on the first run (the Wine prefix) does
  # that before the checks, which must find stdout and stderr empty.
  if target_runs && [[ -n "${TARGET_RUNNER_INIT:-}" ]]; then
    local init=()
    read -ra init <<<"${TARGET_RUNNER_INIT}"
    local init_log
    init_log="$("${init[@]}" 2>&1)" || {
      printf 'ERROR: %s failed:\n%s\n' "${TARGET_RUNNER_INIT}" "${init_log}" >&2
      return 1
    }
  fi
  local second_thread=(-pthread -DTT_CHECK_SECOND_THREAD)
  local split_baseline=false
  if ! "${baseline_large}" && target_runs && [[ -n "${TARGET_BASELINE_RUNNER:-}" ]] &&
    [[ "${variant}" == omp || "${variant}" == pthreads ]] && ! macros_disable_large ${macros[@]+"${macros[@]}"}; then
    split_baseline=true
  fi
  # The program of a pthreads archive that starts no thread of its own links
  # with the thread library of the pkg-config file alone and runs every check;
  # the second-thread program then skips the large alignment.
  if [[ "${variant}" == pthreads ]]; then
    "${consumer_cc[@]}" "${link[@]}" ${own_macros[@]+"${own_macros[@]}"} -o "${program}-main${exe}" "${CONSUMER_CHECK_SOURCE}" "${own_words[@]}" || return
    local main_baseline="${program}-main${exe}"
    if "${split_baseline}"; then
      main_baseline="${program}-main-baseline${exe}"
      "${consumer_cc[@]}" "${link[@]}" -DTT_CHECK_LARGE=0 ${own_macros[@]+"${own_macros[@]}"} -o "${main_baseline}" "${CONSUMER_CHECK_SOURCE}" "${own_words[@]}" || return
    fi
    run_native_consumer_check "${program}-main${exe}" "main thread, pkg-config flags only" "${main_baseline}" || return
    second_thread+=(-DTT_CHECK_LARGE=0)
    split_baseline=false
  fi
  "${consumer_cc[@]}" "${link[@]}" "${second_thread[@]}" ${macros[@]+"${macros[@]}"} -o "${program}${exe}" "${CONSUMER_CHECK_SOURCE}" "${words[@]}" || return
  local baseline_program="${program}${exe}"
  if "${split_baseline}"; then
    baseline_program="${program}-baseline${exe}"
    "${consumer_cc[@]}" "${link[@]}" "${second_thread[@]}" -DTT_CHECK_LARGE=0 ${macros[@]+"${macros[@]}"} -o "${baseline_program}" "${CONSUMER_CHECK_SOURCE}" "${words[@]}" || return
  fi
  run_native_consumer_check "${program}${exe}" "main thread and a second thread" "${baseline_program}"
}

# Check the system dependencies of a native consumer check program and run it
# in the emulator or loader that TARGET_RUNNER names (directly when it is
# empty), and in TARGET_BASELINE_RUNNER where the image names one; only link it
# when programs of the target do not run on the build machine. When a separate
# baseline program is given, check its system dependencies too and run it in
# TARGET_BASELINE_RUNNER in place of the first program.
#   run_native_consumer_check <program> <label> [baseline program]
function run_native_consumer_check() {
  local program="${1}"
  local label="${2}"
  local baseline_program="${3:-${program}}"
  check_system_dependencies "${program}" || return
  if [[ "${baseline_program}" != "${program}" ]]; then
    check_system_dependencies "${baseline_program}" || return
  fi
  if ! target_runs; then
    printf 'Linked %s without running it: %s\n' "${program##*/}" "${TARGET_NO_RUN}"
    return
  fi
  local runner=()
  read -ra runner <<<"${TARGET_RUNNER?TARGET_RUNNER names the runner of the target, empty when programs run directly}"
  local limit="${CONSUMER_CHECK_TIMEOUT}"
  ((${#runner[@]} == 0)) || limit="${BASELINE_CHECK_TIMEOUT}"
  run_consumer_check "${CROSS_TARGET}, ${label}" "${limit}" ${runner[@]+"${runner[@]}"} "${program}" || return
  if [[ -n "${TARGET_BASELINE_RUNNER:-}" ]]; then
    local baseline=()
    read -ra baseline <<<"${TARGET_BASELINE_RUNNER}"
    local baseline_label="${label}"
    [[ "${baseline_program}" == "${program}" ]] || baseline_label+=", without the large alignment"
    run_consumer_check "${TARGET_BASELINE_RUNNER}, ${baseline_label}" "${BASELINE_CHECK_TIMEOUT}" "${baseline[@]}" "${baseline_program}" || return
  fi
}
