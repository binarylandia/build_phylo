# syntax=docker/dockerfile:1
# check=experimental=all
#
# Build image of the x86_64-win7-windows-gnu target: clang of build_llvm on the
# sysroot and the GCC runtime of the MinGW GCC toolchain of crosstool-NG
# (msvcrt.dll, Windows 7), with the GCC driver and GNU ld for program links.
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

# The MinGW GCC cross toolchain of crosstool-NG, for the C runtime msvcrt.dll
# that every Windows has: the sysroot of mingw-w64 (headers, crt files, import
# libraries), libgcc, libstdc++, and the GCC driver and GNU ld, which link
# programs as the Rust target x86_64-win7-windows-gnu does. Its bin directory is
# on PATH, where clang finds GNU ld.
ENV TRIPLET="x86_64-w64-mingw32"
ENV GCC_VERSION="16.2.0"
ENV GCC_DIR="/opt/gcc"
ENV PATH="${GCC_DIR}/bin:${PATH}"
ENV TARGET_TOOLCHAIN_URL="https://github.com/binarylandia/build_crosstool-ng/releases/download/gcc-12.5.0_14.4.0_15.3.0_16.2.0-2026-10-27_02-49-55/gcc-16.2.0-x86_64-w64-mingw32-2026-10-27_02-49-55.tar.xz"
ENV TARGET_TOOLCHAIN_SHA256="2394e12539f11718c5bf8414cde8f960968f9f1b66ac881051b3386ec2bdcdb5"
RUN set -euxo pipefail >/dev/null \
&& mkdir -p "${GCC_DIR}" \
&& fetch "${TARGET_TOOLCHAIN_URL}" "${TARGET_TOOLCHAIN_SHA256}" /tmp/download \
&& tar -C "${GCC_DIR}" -xJf /tmp/download \
&& rm /tmp/download \
&& "${GCC_DIR}/bin/${TRIPLET}-gcc" -v

# The static OpenMP runtime of LLVM 23.1.4 (libomp) that binarylandia/staticbourg
# builds with clang with the MinGW GCC 16.2.0 sysroot of this image, for Windows 7 (_WIN32_WINNT=0x0601), and its CPU baseline; staticbourg names this target x86_64-pc-windows-gnu. The OpenMP archives require it through its pkg-config module
# openmp, and their consumer check links it. Each build_phylo release carries an
# unchanged copy of it for the programs that link the OpenMP archives.
ENV OPENMP_RUNTIME="libomp"
ENV OPENMP_VERSION="23.1.4"
ENV OPENMP_URL="https://github.com/binarylandia/staticbourg/releases/download/2026-12-10_10-13-21/openmp-23.1.4-static-x86_64-pc-windows-gnu-2026-12-10_10-13-21.tar.xz"
ENV OPENMP_SHA256="71c8c0b0cad27786da529a5f7dcbe1a021e2a48370a4f5fcaaf56f26cfc54095"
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
# Windows 7, the oldest Windows version that the archives run on.
ENV WIN32_WINNT="0x0601"

# clang for the target: --target=<triple> loads <normalized triple>.cfg from the
# bin directory of LLVM (x86_64-w64-windows-gnu.cfg), which names the sysroot of
# the GCC toolchain, Windows 7 as the oldest Windows version (_WIN32_WINNT, so
# that the headers declare no API of a newer Windows), GNU ld, and static
# libgcc. The MinGW driver of clang ignores --gcc-install-dir and looks for GCC
# in <sysroot>/lib/gcc and the libstdc++ headers in <sysroot>/include/c++, so
# both link there to the directories of the toolchain.
RUN set -euxo pipefail >/dev/null \
&& sysroot="${GCC_DIR}/${TRIPLET}/sysroot" \
&& ln -s "../../../lib/gcc" "${sysroot}/lib/gcc" \
&& ln -s "../../include/c++" "${sysroot}/include/c++" \
&& normalized="$("${LLVM_DIR}/bin/clang" --target="${TRIPLET}" -print-target-triple)" \
&& printf -- '%s\n' \
  "--sysroot=${sysroot}" \
  "-D_WIN32_WINNT=${WIN32_WINNT}" \
  "-fuse-ld=bfd" \
  "-static-libgcc" \
  >"${LLVM_DIR}/bin/${normalized}.cfg" \
&& test "$("${LLVM_DIR}/bin/clang" --target="${TRIPLET}" -print-libgcc-file-name)" -ef "${GCC_DIR}/lib/gcc/${TRIPLET}/${GCC_VERSION}/libgcc.a" \
&& "${LLVM_DIR}/bin/clang++" --target="${TRIPLET}" -print-file-name=libstdc++.a | grep -q '^/'

ENV CMAKE_SYSTEM_NAME="Windows"
ENV CC="${LLVM_DIR}/bin/clang --target=${TRIPLET}"
ENV CXX="${LLVM_DIR}/bin/clang++ --target=${TRIPLET}"
ENV CONSUMER_CC="${GCC_DIR}/bin/${TRIPLET}-gcc"
ENV AR="${LLVM_DIR}/bin/llvm-ar"
ENV LD="${LLVM_DIR}/bin/ld.lld"
ENV NM="${LLVM_DIR}/bin/llvm-nm"
ENV OBJCOPY="${LLVM_DIR}/bin/llvm-objcopy"
# Programs of this target link with GNU ld, which finds the COMDAT symbol of a
# section .text$<name> by the name after the $, so the archive link renames
# these sections with their symbols (scripts/main, link_library_archive) with
# the GNU objcopy of the toolchain: llvm-objcopy renames no COFF section.
ENV COMDAT_SECTION_OBJCOPY="${GCC_DIR}/bin/${TRIPLET}-objcopy"
ENV OBJDUMP="${LLVM_DIR}/bin/llvm-objdump"
ENV RANLIB="${LLVM_DIR}/bin/llvm-ranlib"
ENV READELF="${LLVM_DIR}/bin/llvm-readelf"
ENV READOBJ="${LLVM_DIR}/bin/llvm-readobj"

# The runtime libraries of the runtime archive (scripts/main): the static
# libstdc++ of the MinGW GCC toolchain, with the GCC license (share/gcc/), and
# its static winpthreads, which the pthreads code of IQ-TREE, RAxML-NG, and
# RAxML 8 calls, with its own license (share/winpthread/). The toolchain also
# has the import library of libwinpthread-1.dll; a consumer that links with the
# pkg-config flags finds the static library in the runtime archive first.
ENV CXX_RUNTIME_LIBS="libstdc++.a libwinpthread.a"
ENV CXX_RUNTIME_LICENSE="gcc"
ENV CXX_RUNTIME_VERSION="GCC ${GCC_VERSION}"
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
