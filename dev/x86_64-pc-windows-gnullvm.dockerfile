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

# The static OpenMP runtime of LLVM 23.1.4 (libomp) that binarylandia/staticbourg
# builds with the clang, llvm-mingw sysroot, and CPU baseline of this image. The OpenMP archives require it through its pkg-config module
# openmp, and their consumer check links it. Each build_phylo release carries an
# unchanged copy of it for the programs that link the OpenMP archives.
ENV OPENMP_RUNTIME="libomp"
ENV OPENMP_VERSION="23.1.4"
ENV OPENMP_URL="https://github.com/binarylandia/staticbourg/releases/download/2026-12-10_10-13-21/openmp-23.1.4-static-x86_64-pc-windows-gnullvm-2026-12-10_10-13-21.tar.xz"
ENV OPENMP_SHA256="be77a7874dca2dc2648995169980db29e44e0a05f644c468160ce6e083ce9e3d"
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

# The runtime libraries of the runtime archive (scripts/main): the static libc++
# and libunwind of llvm-mingw, with the LLVM license (share/llvm/), and its
# static winpthreads, which the pthreads code of IQ-TREE, RAxML-NG, and RAxML 8
# calls, with its own license (share/winpthread/).
ENV CXX_RUNTIME_LIBS="libc++.a libunwind.a libwinpthread.a"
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
