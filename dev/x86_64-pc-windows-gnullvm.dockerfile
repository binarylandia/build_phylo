# syntax=docker/dockerfile:1
# check=experimental=all
#
# Build image of the x86_64-pc-windows-gnullvm target: clang and lld of build_llvm with the
# llvm-mingw sysroot of the same release (UCRT, libc++, libunwind).
FROM debian:13.7-slim@sha256:62bd423aeee912639ca8ee681c2b762cb3e25137e0a92b20be455898a9f034ad AS base

SHELL ["bash", "-euxo", "pipefail", "-c"]

COPY docker/files/fetch /usr/local/bin/fetch

RUN set -euxo pipefail >/dev/null \
&& export DEBIAN_FRONTEND=noninteractive \
&& apt-get update -qq \
&& apt-get install --no-install-recommends --yes -qq \
  bash \
  ca-certificates \
  ccache \
  cmake \
  curl \
  file \
  jq \
  make \
  patch \
  pkg-config \
  wine \
  wine64 \
  sudo \
  tar \
  xz-utils \
  zstd \
>/dev/null \
&& apt-get clean autoclean >/dev/null \
&& apt-get autoremove --yes >/dev/null \
&& rm -rf /var/lib/apt/lists/* /var/cache/apt/archives/*

# The identity of each cached tool of this image, one file per tool with the line
# "<tool> <version> <sha256>". The build wrapper reads the stage
# tool-digests-out first and puts the values on the image as labels, which name
# the cache folder of each tool.
FROM base AS tool-digests
RUN mkdir /digests \
&& printf 'ccache %s %s\n' "$(dpkg-query -W -f='${Version}' ccache)" "$(sha256sum /usr/bin/ccache | cut -d' ' -f1)" >/digests/ccache

FROM tool-digests AS tool-digests-out

FROM base

COPY --link "docker/files/distrust-compromised-roots" "/"
RUN /distrust-compromised-roots

ARG YQ_VERSION="4.53.6"
ARG YQ_SHA256="c5f056448f973ae7d39b5401949648a78f2dc1947d6a8eb65be60d5c504b9385"
# yq reads the pin files of the libraries (pins/*.yaml).
RUN set -euxo pipefail >/dev/null \
&& fetch "https://github.com/mikefarah/yq/releases/download/v${YQ_VERSION}/yq_linux_amd64" "${YQ_SHA256}" /usr/local/bin/yq \
&& chmod +x /usr/local/bin/yq \
&& yq --version

# clang, lld, and the LLVM binary tools.
ENV LLVM_RELEASE="llvm-23.1.4-2026-10-27_17-07-15"
ENV LLVM_DIR="/opt/llvm"
RUN set -euxo pipefail >/dev/null \
&& mkdir -p "${LLVM_DIR}" \
&& fetch "https://github.com/binarylandia/build_llvm/releases/download/${LLVM_RELEASE}/${LLVM_RELEASE}.tar.zst" "f573259228dd5735461eb6e8dd466e535e23e0488848e1b89410dbbc85bddee9" /tmp/download \
&& zstd -dc /tmp/download | tar -C "${LLVM_DIR}" -x \
&& rm /tmp/download \
&& "${LLVM_DIR}/bin/clang" --version

# llvm-mingw: the static UCRT sysroot of the target, compiler-rt, libc++,
# libunwind, and the <triple>-clang wrappers, which load the configuration
# <triple>.cfg from the bin directory of LLVM (sysroot, compiler-rt, libc++,
# libunwind, lld). The archive unpacks into the LLVM installation of the same
# release.
ENV TRIPLET="x86_64-w64-mingw32"
ENV TARGET_TOOLCHAIN_URL="https://github.com/binarylandia/build_llvm/releases/download/${LLVM_RELEASE}/llvm-mingw-23.1.4-2026-10-27_17-07-15.tar.zst"
ENV TARGET_TOOLCHAIN_SHA256="31d696d1ca5b8ebb3bd697cda985b0abc15375c5af35ad8d198d13fb0ba3d956"
RUN set -euxo pipefail >/dev/null \
&& fetch "${TARGET_TOOLCHAIN_URL}" "${TARGET_TOOLCHAIN_SHA256}" /tmp/download \
&& zstd -dc /tmp/download | tar -C "${LLVM_DIR}" -x \
&& rm /tmp/download \
&& ls "${LLVM_DIR}/lib/clang/23/lib/windows/libclang_rt.builtins-x86_64.a" \
&& "${LLVM_DIR}/bin/${TRIPLET}-clang" --version

# No OpenMP runtime works for this target, so its libraries are
# single-threaded only (scripts/main records the reason): LLVM builds no static
# libomp for Windows, and the OpenMP archive that the MinGW GCC of crosstool-NG
# compiles for msvcrt.dll (x86_64-win7-windows-gnu), linked by llvm-mingw with
# its libstdc++, libgomp, and winpthreads and with LLVM libunwind, imports only
# system DLLs, but its consumer check stops at the first call.
ENV OPENMP_RUNTIME=""
ENV OPENMP_UNAVAILABLE="LLVM builds no static libomp for Windows; the OpenMP archive of MinGW GCC 16.2.0 (msvcrt.dll), linked by llvm-mingw with its libstdc++, libgomp, and winpthreads and LLVM libunwind, links without duplicate symbols and imports only system DLLs, but its consumer check ends with 'Windows error: Invalid parameter' (exit status 3) in Wine"

# The CPU baseline of the programs that link the archives: x86-64-v2 (SSE4.2,
# POPCNT, CMPXCHG16B; Intel Nehalem, AMD Bulldozer, or newer).
ENV TARGET_CPU_FLAGS="-march=x86-64-v2"

ENV CMAKE_SYSTEM_NAME="Windows"
ENV CC="${LLVM_DIR}/bin/${TRIPLET}-clang"
ENV CXX="${LLVM_DIR}/bin/${TRIPLET}-clang++"
ENV AR="${LLVM_DIR}/bin/llvm-ar"
ENV LD="${LLVM_DIR}/bin/ld.lld"
ENV NM="${LLVM_DIR}/bin/llvm-nm"
ENV OBJCOPY="${LLVM_DIR}/bin/llvm-objcopy"
ENV OBJDUMP="${LLVM_DIR}/bin/llvm-objdump"
ENV RANLIB="${LLVM_DIR}/bin/llvm-ranlib"
ENV READELF="${LLVM_DIR}/bin/llvm-readelf"
ENV READOBJ="${LLVM_DIR}/bin/llvm-readobj"

# The C++ runtime of the runtime archive (scripts/main): the static libc++ and
# libunwind of llvm-mingw, with the LLVM license (share/llvm/).
ENV CXX_RUNTIME_LIBS="libc++.a libunwind.a"
ENV CXX_RUNTIME_LICENSE="llvm"
ENV CXX_RUNTIME_VERSION="LLVM 23.1.4"
ENV SYSTEM_LIBS=""
ENV WINEDEBUG="-all"
# Wine runs the programs of the target without a display (no Wayland driver,
# which writes to stderr without a session) and creates its prefix before the
# first check (TARGET_RUNNER_INIT).
ENV WINEDLLOVERRIDES="mscoree=;mshtml=;winewayland.drv=d"
ENV TARGET_RUNNER="wine"
ENV TARGET_RUNNER_INIT="wineboot --init"

ARG USER=user
ARG GROUP=user
ARG UID
ARG GID

ENV USER=$USER
ENV GROUP=$GROUP
ENV UID=$UID
ENV GID=$GID
ENV TERM="xterm-256color"
ENV HOME="/home/${USER}"

COPY docker/files /

RUN set -euxo pipefail >/dev/null \
&& /create-user \
&& sed -i /etc/sudoers -re 's/^%sudo.*/%sudo ALL=(ALL:ALL) NOPASSWD: ALL/g' \
&& sed -i /etc/sudoers -re 's/^root.*/root ALL=(ALL:ALL) NOPASSWD: ALL/g' \
&& sed -i /etc/sudoers -re 's/^#includedir.*/## **Removed the include directive** ##"/g' \
&& echo "%sudo ALL=(ALL) NOPASSWD:ALL" >> /etc/sudoers \
&& echo "${USER} ALL=(ALL) NOPASSWD:ALL" >> /etc/sudoers \
&& touch ${HOME}/.hushlogin \
&& chown -R ${UID}:${GID} "${HOME}"

USER ${USER}
