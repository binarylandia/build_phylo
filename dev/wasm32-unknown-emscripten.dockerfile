# syntax=docker/dockerfile:1
# check=experimental=all
#
# Build image of the wasm32-unknown-emscripten target. Emscripten compiles the
# libraries, Node runs emcc and the consumer checks of both modules, and Bun
# runs the consumer check of the single-threaded module.
FROM debian:13.7-slim@sha256:62bd423aeee912639ca8ee681c2b762cb3e25137e0a92b20be455898a9f034ad

SHELL ["bash", "-euxo", "pipefail", "-c"]

COPY docker/files/fetch /usr/local/bin/fetch

RUN set -euxo pipefail >/dev/null \
&& export DEBIAN_FRONTEND=noninteractive \
&& apt-get update -qq \
&& apt-get install --no-install-recommends --yes -qq \
  bash \
  ca-certificates \
  cmake \
  curl \
  file \
  jq \
  make \
  patch \
  pkg-config \
  python3 \
  sudo \
  unzip \
  xz-utils \
>/dev/null \
&& apt-get clean autoclean >/dev/null \
&& apt-get autoremove --yes >/dev/null \
&& rm -rf /var/lib/apt/lists/* /var/cache/apt/archives/*

COPY --link "docker/files/distrust-compromised-roots" "/"
RUN /distrust-compromised-roots

ARG YQ_VERSION="4.53.6"
ARG YQ_SHA256="c5f056448f973ae7d39b5401949648a78f2dc1947d6a8eb65be60d5c504b9385"
# yq reads the pin files of the libraries (pins/*.yaml).
RUN set -euxo pipefail >/dev/null \
&& fetch "https://github.com/mikefarah/yq/releases/download/v${YQ_VERSION}/yq_linux_amd64" "${YQ_SHA256}" /usr/local/bin/yq \
&& chmod +x /usr/local/bin/yq \
&& yq --version

ARG NODE_VERSION="24.22.1"
ARG NODE_SHA256="6c172a9ab6718f7b801fb5a7bd486af2ee5e32758086a04b84fcce2aa77095e6"
ARG NODE_DIR="/opt/node"
RUN set -euxo pipefail >/dev/null \
&& fetch "https://nodejs.org/dist/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-x64.tar.xz" "${NODE_SHA256}" /tmp/node.tar.xz \
&& mkdir -p "${NODE_DIR}" \
&& tar -xJf "/tmp/node.tar.xz" --strip-components=1 -C "${NODE_DIR}" \
&& rm "/tmp/node.tar.xz" \
&& ln -s "${NODE_DIR}/bin/node" "/usr/local/bin/node" \
&& node --version

ARG BUN_VERSION="1.4.5"
ARG BUN_SHA256="94559b3b528995a49452f9f2404cec74f2efd7d06e0a000a8cd214b02c3666eb"
# The Bun of TreeTime's tool pins, which runs the single-threaded TreeTime module
# in its tests.
RUN set -euxo pipefail >/dev/null \
&& fetch "https://github.com/oven-sh/bun/releases/download/bun-v${BUN_VERSION}/bun-linux-x64.zip" "${BUN_SHA256}" /tmp/bun.zip \
&& unzip -q -j /tmp/bun.zip "bun-linux-x64/bun" -d /usr/local/bin \
&& rm /tmp/bun.zip \
&& bun --version

ARG EMSCRIPTEN_VERSION="6.0.13"
ARG EMSCRIPTEN_BUILD="eb132757325583b787fe9414b09afea9442b72ad"
ARG EMSCRIPTEN_SHA256="cda6801012ff3319a539111826ed02a9abd7eff135c2ef261c8941caf5a3763e"
ARG EMSCRIPTEN_DIR="/opt/emscripten"
ENV PATH="${EMSCRIPTEN_DIR}/emscripten:${PATH}"
# Emscripten: the archive that `emsdk install <version>` downloads; the build id
# is the entry of the version in emscripten-releases-tags.json of emsdk, and the
# version is the one of TreeTime's tool pins. The configuration names the LLVM
# and Binaryen of the archive. Only the emcc front end goes on PATH. The cache
# holds the prebuilt system libraries and stays writable for its lock and sanity
# files, because the container runs as the host user.
RUN set -euxo pipefail >/dev/null \
&& fetch "https://storage.googleapis.com/webassembly/emscripten-releases-builds/linux/${EMSCRIPTEN_BUILD}/wasm-binaries.tar.xz" "${EMSCRIPTEN_SHA256}" /tmp/wasm-binaries.tar.xz \
&& mkdir -p "${EMSCRIPTEN_DIR}" \
&& tar -xJf "/tmp/wasm-binaries.tar.xz" --strip-components=1 -C "${EMSCRIPTEN_DIR}" \
&& rm "/tmp/wasm-binaries.tar.xz" \
&& printf "LLVM_ROOT = '%s/bin'\nBINARYEN_ROOT = '%s'\n" "${EMSCRIPTEN_DIR}" "${EMSCRIPTEN_DIR}" >"${EMSCRIPTEN_DIR}/emscripten/.emscripten" \
&& grep -qxF "${EMSCRIPTEN_VERSION}-git" "${EMSCRIPTEN_DIR}/emscripten/emscripten-version.txt" \
&& emcc --version \
&& chmod -R a+rwX "${EMSCRIPTEN_DIR}/emscripten/cache"

ENV CC="emcc"
ENV CXX="em++"
ENV AR="emar"
ENV NM="emnm"
# wasm-ld for the relocatable link of each library archive, and llvm-readobj
# for its checks, from the LLVM of Emscripten.
ENV LD="/opt/emscripten/bin/wasm-ld"
ENV READOBJ="/opt/emscripten/bin/llvm-readobj"
ENV RANLIB="emranlib"
ENV TARGET_CPU_FLAGS=""
# IQ-TREE has no mt-omp archive here: the OpenMP runtime of Emscripten calls a
# parallel region with at most 32 arguments.
ENV IQTREE_OPENMP_UNAVAILABLE="The OpenMP runtime of Emscripten (libopenmp) passes at most 32 arguments to a parallel region and exits on more, and IQ-TREE has a parallel region with 36, so its threaded check hangs"
ENV TARGET_RUNNER="node"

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
&& touch "${HOME}/.hushlogin" \
&& chown -R "${UID}:${GID}" "${HOME}"

USER ${USER}
