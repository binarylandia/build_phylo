# syntax=docker/dockerfile:1
# check=experimental=all
#
# Build image of the x86_64-apple-darwin target: clang and ld64.lld of build_llvm with the
# macOS SDK and the wrappers of osxcross (build_osxcross).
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

# osxcross: the macOS SDK, compiler wrappers that run the clang and ld64.lld of
# LLVM_DIR from PATH with the SDK and the deployment target, Apple's ld64, and
# compiler-rt for macOS in the layout of the clang resource directory.
ENV TRIPLET="x86_64-apple-darwin20.2"
ENV MACOSX_DEPLOYMENT_TARGET="10.12"
ENV OSXCROSS_DIR="/opt/osxcross"
ENV SDKROOT="${OSXCROSS_DIR}/SDK/MacOSX11.1.sdk"
ENV TARGET_TOOLCHAIN_URL="https://github.com/binarylandia/build_osxcross/releases/download/osxcross-27d21e4-sdk11.1-2026-12-10_15-11-25/osxcross-27d21e4-2026-12-10_15-11-25.tar.zst"
ENV TARGET_TOOLCHAIN_SHA256="ede62acf3841ba13ffbdfd311c9822b18892aac7a97a090a13ea3e9c592c9cfe"
ENV PATH="${OSXCROSS_DIR}/bin:${LLVM_DIR}/bin:${PATH}"
RUN set -euxo pipefail >/dev/null \
&& mkdir -p "${OSXCROSS_DIR}" \
&& fetch "${TARGET_TOOLCHAIN_URL}" "${TARGET_TOOLCHAIN_SHA256}" /tmp/download \
&& zstd -dc /tmp/download | tar -C "${OSXCROSS_DIR}" -x \
&& rm /tmp/download \
&& cp -r "${OSXCROSS_DIR}/compiler-rt/." "$("${LLVM_DIR}/bin/clang" -print-resource-dir)/" \
&& ls "${SDKROOT}/usr/lib/libSystem.B.tbd" \
&& "${TRIPLET}-clang" --version

# The static OpenMP runtime of LLVM 23.1.4 (libomp) that binarylandia/staticbourg
# builds with the clang and the SDK of this image. The OpenMP archives require
# it through its pkg-config module openmp, and their consumer check links it.
# Each build_phylo release carries an unchanged copy of it for the programs
# that link the OpenMP archives.
ENV OPENMP_RUNTIME="libomp"
ENV OPENMP_VERSION="23.1.4"
ENV OPENMP_URL="https://github.com/binarylandia/staticbourg/releases/download/2026-12-10_10-13-21/openmp-23.1.4-static-x86_64-apple-darwin-2026-12-10_10-13-21.tar.xz"
ENV OPENMP_SHA256="0bab536f5a3a4261f596019df3b72ff17ea1fdd9e23ed167334c33e4fa6fd64e"
ENV OPENMP_DIR="/opt/openmp"
RUN set -euxo pipefail >/dev/null \
&& mkdir -p "${OPENMP_DIR}" \
&& fetch "${OPENMP_URL}" "${OPENMP_SHA256}" /tmp/download \
&& tar -C "${OPENMP_DIR}" -xJf /tmp/download \
&& rm /tmp/download \
&& PKG_CONFIG_LIBDIR="${OPENMP_DIR}/lib/pkgconfig" pkg-config --exact-version="${OPENMP_VERSION}" openmp

# The CPU baseline of the programs that link the archives: x86-64-v2 (SSE4.2,
# POPCNT, CMPXCHG16B; Intel Nehalem, AMD Bulldozer, or newer).
ENV TARGET_CPU_FLAGS="-march=x86-64-v2"

ENV CMAKE_SYSTEM_NAME="Darwin"
ENV CC="${OSXCROSS_DIR}/bin/${TRIPLET}-clang"
ENV CXX="${OSXCROSS_DIR}/bin/${TRIPLET}-clang++"
ENV AR="${LLVM_DIR}/bin/llvm-ar"
# The linker of the relocatable link of each library archive: Apple's ld64,
# because ld64.lld has no -r. The programs link with ld64.lld.
ENV LD="${OSXCROSS_DIR}/bin/osxcross-cctools-ld64"
ENV NM="${LLVM_DIR}/bin/llvm-nm"
ENV OBJCOPY="${LLVM_DIR}/bin/llvm-objcopy"
ENV OBJDUMP="${LLVM_DIR}/bin/llvm-objdump"
ENV RANLIB="${LLVM_DIR}/bin/llvm-ranlib"
ENV READELF="${LLVM_DIR}/bin/llvm-readelf"
ENV READOBJ="${LLVM_DIR}/bin/llvm-readobj"

# The C++ runtime is the libc++ of macOS, which the programs load from
# /usr/lib/, so the runtime archive holds zlib alone.
ENV CXX_RUNTIME_LIBS=""
ENV CXX_RUNTIME_LICENSE=""
ENV CXX_RUNTIME_VERSION=""
ENV SYSTEM_LIBS="-lc++"
ENV TARGET_RUNNER=""
ENV TARGET_NO_RUN="macOS programs do not run on the Linux build machine"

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
