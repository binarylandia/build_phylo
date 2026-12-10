# shellcheck shell=bash
#
# Helpers of scripts/main and scripts/checks.sh: sources, packaging, build
# records, and pkg-config files.
#
# shellcheck disable=SC2034 # the sourcing scripts use the constants

export NICE="nice -19 ionice -c2 -n5"

ROOT_DIR="$(dirname "$(dirname "$(realpath "${BASH_SOURCE[0]}")")")"

# The build record inside each archive (see package_with_record).
BUILD_RECORD="share/build_phylo/build.json"

# The folder of the verified downloads, shared by the builds of a checkout
# (./build mounts it). Each file is named after its sha256.
SOURCES_DIR="${SOURCES_DIR:-/sources}"

function abspath() {
  readlink -m "$1"
}

function log() {
  # grep exits 1 when the command prints nothing, which is no failure.
  tee -a "${1}" | { stdbuf -oL grep --color=always -iE "error|fail|cannot|can't|unable|" || (($? == 1)); }
}

# Print the version of the C interface of tt_build.h, a part of the release
# name.
function interface_version() {
  local version
  version="$(awk '$1 == "#define" && $2 == "TT_BUILD_INTERFACE_VERSION" {print $3}' "${ROOT_DIR}/include/tt_build.h")"
  if [[ ! "${version}" =~ ^[0-9]+$ ]]; then
    printf 'ERROR: include/tt_build.h defines no TT_BUILD_INTERFACE_VERSION\n' >&2
    return 1
  fi
  printf '%s\n' "${version}"
}

# Print a field of the pin file of a library or runtime (pins/<name>.yaml).
function pin() {
  local name="${1}"
  local field="${2}"
  local value
  value="$(yq -r ".${field}" "${ROOT_DIR}/pins/${name}.yaml")" || return
  if [[ -z "${value}" || "${value}" == "null" ]]; then
    printf 'ERROR: pins/%s.yaml has no %s\n' "${name}" "${field}" >&2
    return 1
  fi
  printf '%s\n' "${value}"
}

# Download a file into the folder of verified downloads once, check its sha256,
# and print its path. A cached file is checked again on every use.
function fetch_verified() {
  local url="${1}"
  local sha256="${2}"
  local file="${SOURCES_DIR}/${sha256}-${url##*/}"
  mkdir -p "${SOURCES_DIR}"
  if [[ ! -f "${file}" ]]; then
    curl -fsSLo "${file}.part.$$" --retry 3 "${url}" || {
      rm -f "${file}.part.$$"
      printf 'ERROR: cannot download %s\n' "${url}" >&2
      return 1
    }
    mv "${file}.part.$$" "${file}"
  fi
  local actual
  actual="$(sha256sum "${file}" | cut -d' ' -f1)"
  if [[ "${actual}" != "${sha256}" ]]; then
    rm -f "${file}"
    printf 'ERROR: checksum mismatch for %s: expected %s, got %s\n' "${url}" "${sha256}" "${actual}" >&2
    return 1
  fi
  printf '%s\n' "${file}"
}

# Unpack the pinned source of a library into a new folder, with its submodules,
# and apply the patches of patches/<name>/ in file name order. A pin with
# source.paths unpacks only these parts, relative to the top folder of its
# archive.
function fetch_pinned_source() {
  local name="${1}"
  local src_dir="${2}"
  local tarball
  tarball="$(fetch_verified "$(pin "${name}" source.url)" "$(pin "${name}" source.sha256)")" || return
  local paths
  paths="$(yq -r '.source.paths // [] | .[] | "*/" + .' "${ROOT_DIR}/pins/${name}.yaml")" || return
  local members=()
  if [[ -n "${paths}" ]]; then
    mapfile -t members <<<"${paths}"
    members=(--wildcards --no-wildcards-match-slash "${members[@]}")
  fi
  rm -rf "${src_dir}"
  mkdir -p "${src_dir}"
  tar -xzf "${tarball}" -C "${src_dir}" --strip-components=1 ${members[@]+"${members[@]}"} || return

  local count
  count="$(yq -r '.submodules | length' "${ROOT_DIR}/pins/${name}.yaml")" || return
  local i
  local path
  for ((i = 0; i < count; i++)); do
    path="$(pin "${name}" "submodules[${i}].path")" || return
    tarball="$(fetch_verified "$(pin "${name}" "submodules[${i}].url")" "$(pin "${name}" "submodules[${i}].sha256")")" || return
    rm -rf "${src_dir:?}/${path:?}"
    mkdir -p "${src_dir}/${path}"
    tar -xzf "${tarball}" -C "${src_dir}/${path}" --strip-components=1 || return
  done

  local patch_file
  for patch_file in "${ROOT_DIR}/patches/${name}/"*.patch; do
    [[ -f "${patch_file}" ]] || continue
    printf 'Applying %s\n' "${patch_file#"${ROOT_DIR}/"}"
    patch -d "${src_dir}" -p1 --forward --fuzz=0 --quiet <"${patch_file}" || {
      printf 'ERROR: %s does not apply to %s %s\n' "${patch_file}" "${name}" "$(pin "${name}" version)" >&2
      return 1
    }
  done
}

# Print the patches of a library as a JSON array of their file names.
function patch_names() {
  local name="${1}"
  find "${ROOT_DIR}/patches/${name}" -maxdepth 1 -name '*.patch' -printf '%f\n' 2>/dev/null | LC_ALL=C sort | jq -R . | jq -s .
}

# Write a directory as an xz-compressed tar archive. The entries are sorted,
# owned by root, and carry the time SOURCE_DATE_EPOCH, and xz runs in its
# multi-threaded mode, whose output does not depend on the thread count, so the
# same files always give the same archive.
function package() {
  local input_dir="${1}"
  local output_tarball="${2}"
  local threads
  threads="$(nproc)"
  ((threads > 1)) || threads=2
  mkdir -p "$(dirname "${output_tarball}")"
  find "${input_dir}" -mindepth 1 -printf "%P\n" | LC_ALL=C sort |
    ${NICE} tar --posix --no-recursion --mtime="@${SOURCE_DATE_EPOCH:?}" --owner=0 --group=0 --numeric-owner \
      --pax-option=exthdr.name=%d/PaxHeaders/%f,delete=atime,delete=ctime \
      -cf - -C "${input_dir}" --files-from=- |
    ${NICE} xz -T"${threads}" >"${output_tarball}"
}

# Write a pkg-config file whose folders are relative to the file, so the
# unpacked archive works in any folder, with further variables as lines of
# name=value:
#   write_pkg_config <file> <name> <description> <version> <requires> <libs> <libs.private> <cflags> [<variables>]
function write_pkg_config() {
  local file="${1}"
  mkdir -p "$(dirname "${file}")"
  # shellcheck disable=SC2016 # pkg-config expands ${pcfiledir}, ${libdir}, ${includedir}
  {
    printf '%s\n' 'libdir=${pcfiledir}/..' 'includedir=${pcfiledir}/../../include'
    [[ -z "${9:-}" ]] || printf '%s\n' "${9}"
    printf '\n'
    printf 'Name: %s\n' "${2}"
    printf 'Description: %s\n' "${3}"
    printf 'URL: https://github.com/binarylandia/build_phylo\n'
    printf 'Version: %s\n' "${4}"
    [[ -z "${5}" ]] || printf 'Requires: %s\n' "${5}"
    printf 'Libs: %s\n' "${6}"
    [[ -z "${7}" ]] || printf 'Libs.private: %s\n' "${7}"
    [[ -z "${8}" ]] || printf 'Cflags: %s\n' "${8}"
  } >"${file}"
}

# Fail unless pkg-config, with the given pkg-config folders as its only search
# path, prints the given version and, with --static, every given flag for a
# module. Library folders are compared after resolution.
function check_pkg_config() {
  local pc_path="${1}"
  local module="${2}"
  local version="${3}"
  shift 3
  local actual_version
  actual_version="$(PKG_CONFIG_PATH="" PKG_CONFIG_LIBDIR="${pc_path}" pkg-config --modversion "${module}")" || return
  if [[ "${actual_version}" != "${version}" ]]; then
    printf 'ERROR: pkg-config prints the version %s for %s, expected %s\n' "${actual_version}" "${module}" "${version}" >&2
    return 1
  fi
  if ! PKG_CONFIG_PATH="" PKG_CONFIG_LIBDIR="${pc_path}" pkg-config --exact-version="${version}" "${module}"; then
    printf 'ERROR: pkg-config rejects %s = %s\n' "${module}" "${version}" >&2
    return 1
  fi
  local flags
  flags="$(PKG_CONFIG_PATH="" PKG_CONFIG_LIBDIR="${pc_path}" pkg-config --static --libs --cflags "${module}")" || return
  local words=()
  read -ra words <<<"${flags}"
  local expected
  local word
  local found
  for expected in "$@"; do
    found=false
    for word in "${words[@]}"; do
      if [[ "${expected}" == -[LI]/* && "${word}" == "${expected:0:2}"* ]]; then
        [[ "$(realpath -m "${word:2}")" == "$(realpath -m "${expected:2}")" ]] && found=true
      elif [[ "${word}" == "${expected}" ]]; then
        found=true
      fi
    done
    if ! "${found}"; then
      printf 'ERROR: pkg-config prints "%s" for %s, without %s\n' "${flags}" "${module}" "${expected}" >&2
      return 1
    fi
  done
}

# Package an installation into an archive with its build record, and write the
# record next to the archive as <archive>.json, which scripts/release puts into
# the manifest of a release. The record holds the given fields of a JSON
# object, the files of the archive (contents), and the build provenance that
# ./build passes in; the archive holds it as share/build_phylo/build.json.
function package_with_record() {
  local install_dir="${1}"
  local archive="${2}"
  local fields="${3}"
  local contents
  contents="$(archive_contents "${install_dir}")" || return
  local record
  record="$(archive_record "${archive}" "${fields}" "${contents}")" || return
  mkdir -p "$(dirname "${install_dir}/${BUILD_RECORD}")"
  printf '%s\n' "${record}" >"${install_dir}/${BUILD_RECORD}"
  package "${install_dir}" "${archive}" || return
  check_archive_contents "${archive}" "${record}" || return
  printf '%s\n' "${record}" >"${archive%.tar.xz}.json"
}

# Print the files of an installation, with the build record that
# package_with_record adds, as a sorted JSON array.
function archive_contents() {
  local install_dir="${1}"
  local files
  files="$(find "${install_dir}" -type f -printf '%P\n')" || {
    printf 'ERROR: cannot list the files of %s\n' "${install_dir}" >&2
    return 1
  }
  printf '%s\n' ${files:+"${files}"} "${BUILD_RECORD}" | LC_ALL=C sort -u | jq -R . | jq -s .
}

# Print the build record of an archive as JSON.
function archive_record() {
  local archive="${1}"
  local fields="${2}"
  local contents="${3}"
  local file="${archive##*/}"
  jq -n \
    --argjson fields "${fields}" \
    --argjson contents "${contents}" \
    --arg name "${file%.tar.xz}" \
    --arg target "${CROSS_TARGET:?}" \
    --arg dockerfile "dev/${CROSS_TARGET}.dockerfile" \
    --arg dockerfile_sha256 "${DOCKERFILE_SHA256:?}" \
    --arg build_commit "${BUILD_COMMIT:?}" \
    --arg build_dirty "${BUILD_DIRTY:?}" \
    --arg build_time "${build_time:?}" \
    --arg file "${file}" \
    '$fields + {
      contents: $contents,
      name: $name,
      target: $target,
      dockerfile: $dockerfile,
      dockerfile_sha256: $dockerfile_sha256,
      build_commit: $build_commit,
      build_dirty: ($build_dirty == "true"),
      build_time: $build_time,
      files: [$file]
    }'
}

# Fail unless the files of an archive are the contents of its build record.
function check_archive_contents() {
  local archive="${1}"
  local record="${2}"
  local listed
  local expected
  listed="$(tar -tJf "${archive}" | sed '/\/$/d' | LC_ALL=C sort)" || return
  expected="$(jq -r '.contents[]' <<<"${record}")" || return
  if [[ "${listed}" != "${expected}" ]]; then
    printf 'ERROR: the files of %s differ from the contents of its build record:\n%s\n' "${archive}" \
      "$(diff <(printf '%s\n' "${expected}") <(printf '%s\n' "${listed}"))" >&2
    return 1
  fi
}
