#!/usr/bin/env bash
#
# The cache folders of the build scripts.
#
# The caches of a checkout live below its cache root: a cache of one tool
# version in <root>/<side>/<tool>/<version>-<d8>, where <d8> starts the sha256
# of the tool, so a changed tool never reads the entries of another one; a cache
# whose entries are checked by content, such as verified downloads, in
# <root>/<side>/<name>. <side> is "container" for the caches of build
# containers. All worktrees of a clone share the root, so a new worktree starts
# with warm caches. Each cache folder can be deleted; the next build is then
# only slower.
#
# The root is .cache/ of the main worktree of the clone, or .cache/ of the
# checkout itself outside of git and in a bare clone. CACHE_ROOT_COMMAND, when
# set and not empty, names a program that chooses the root instead: it runs with
# the path of the checkout as its only argument and prints one absolute folder,
# or nothing for the default root. Any other result stops the build.

# Print the cache root of the checkout in the given folder.
function cache_root() {
  local checkout="${1:?checkout}"
  if [[ -n "${CACHE_ROOT_COMMAND:-}" ]]; then
    local root message err status=0
    err="$(mktemp)"
    root="$("${CACHE_ROOT_COMMAND}" "${checkout}" 2>"${err}")" || status=$?
    message="$(<"${err}")"
    rm -f -- "${err}"
    if ((status != 0)); then
      printf 'CACHE_ROOT_COMMAND=%s failed for %s with exit code %s%s\n' \
        "${CACHE_ROOT_COMMAND}" "${checkout}" "${status}" "${message:+: ${message}}" >&2
      return 1
    fi
    if [[ -n "${message}" ]]; then
      printf '%s\n' "${message}" >&2
    fi
    if [[ -n "${root}" ]]; then
      if [[ "${root}" == *$'\n'* || "${root}" != /* ]]; then
        printf 'CACHE_ROOT_COMMAND=%s printed %q for %s, but must print one absolute folder or nothing\n' \
          "${CACHE_ROOT_COMMAND}" "${root}" "${checkout}" >&2
        return 1
      fi
      printf '%s\n' "${root}"
      return
    fi
  fi
  default_cache_root "${checkout}"
}

# Print .cache/ of the main worktree of the clone of the checkout in the given
# folder: the first entry of "git worktree list", unless the clone is bare. Print
# .cache/ of the checkout itself when it is no git checkout or git is missing.
function default_cache_root() {
  local checkout="${1:?checkout}"
  local main="" list first
  if [[ -e "${checkout}/.git" ]] && command -v git >/dev/null && git -C "${checkout}" rev-parse --git-dir >/dev/null 2>&1; then
    list="$(git -C "${checkout}" worktree list --porcelain)"
    first="${list%%$'\n\n'*}"
    if [[ "${first}" == "worktree "* && $'\n'"${first}"$'\n' != *$'\n'bare$'\n'* ]]; then
      main="${first%%$'\n'*}"
      main="${main#worktree }"
    fi
  fi
  if [[ -z "${main}" ]]; then
    main="$(cd -P -- "${checkout}" && pwd -P)"
  fi
  printf '%s/.cache\n' "${main}"
}

# Create a cache folder below a cache root and print its path:
#   cache_dir <root> <side> <name>                      a cache checked by content
#   cache_dir <root> <side> <tool> <version> <sha256>   the cache of one tool version
function cache_dir() {
  local root="${1:?cache root}"
  while [[ "${root}" == */ ]]; do
    root="${root%/}"
  done
  local side="${2:?side}"
  local name="${3:?name}"
  local dir="${root}/${side}/${name}"
  if (($# > 3)); then
    local version="${4:?version}"
    local sha256="${5:?sha256}"
    if [[ ! "${version}" =~ ^[A-Za-z0-9][A-Za-z0-9.+~:_-]*$ || ! "${sha256}" =~ ^[0-9a-f]{64}$ ]]; then
      printf 'Cache of %s: invalid version %q or sha256 %q\n' "${name}" "${version}" "${sha256}" >&2
      return 1
    fi
    dir+="/${version}-${sha256:0:8}"
  fi
  mkdir -p -- "${dir}"
  printf '%s\n' "${dir}"
}
