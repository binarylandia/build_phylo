# Prebuilt static phylogenetic tree builder libraries

## [Releases](https://github.com/binarylandia/build_phylo/releases)

Builds the tree inference libraries [CMAPLE](https://github.com/iqtree/cmaple), IQ-TREE, and FastTree as patched static archives with one C interface, `include/tt_build.h`, for programs that call them in-process, such as [TreeTime](https://github.com/neherlab/treetime). Each archive holds the library and a C++ shim that catches every exception and reports a status, so a program in C or Rust links it without a C++ toolchain and no exception crosses into the caller.

This release line has CMAPLE for `x86_64-unknown-linux-gnu` and `wasm32-unknown-emscripten`.

## Release versions

A release has the name `phylo-<release version>`, and every pkg-config file of its archives carries the release version:

- Native archives: `<interface version>-<build time>`, for example `1-2026-12-10_09-00-00`
- WebAssembly archives: `<interface version>-emscripten-<Emscripten version>-<build time>`, for example `1-emscripten-6.0.13-2026-12-10_09-00-00`, because Emscripten has no ABI guarantee between versions

The interface version is `TT_BUILD_INTERFACE_VERSION` of `tt_build.h`; the build time is UTC. A consumer accepts exactly the release that it names, for example with `pkg-config --exact-version=<release version> tt_cmaple`, so it never links an archive of another interface, library version, or runtime set.

## The C interface

`include/tt_build.h` is the contract of every library archive. A library exports `tt_<lib>_build()` and `tt_<lib>_free_result()`:

- The request holds the alignment (names and sequences as pointer and length), the input of the library (a model string and a list of option tokens), the seed, the thread count, and three callbacks with one context: `log`, `progress`, and `is_cancelled`
- The result holds the tree in Newick format, the library version, and on failure the message. Its buffers stay valid until `tt_<lib>_free_result()`
- The status is one of `TT_STATUS_OK`, `TT_STATUS_INVALID_INPUT`, `TT_STATUS_INVALID_PARAMETERS`, `TT_STATUS_CANCELLED`, `TT_STATUS_OUT_OF_MEMORY`, and `TT_STATUS_INTERNAL`
- During a call, everything that the library writes to `std::cout`, `std::cerr`, and `std::clog` goes to the log callback, line by line, so nothing reaches the stdout and stderr of the process. The shim restores the stream buffers on every exit path, also after an exception
- The libraries keep global state: the caller runs one call into any of the archives at a time

The CMAPLE archive reads the model name (`JC`, `GTR`, or `UNREST`) and no options, builds the tree with the defaults of the `cmaple` program (normal tree search, no shallow search, bifurcating tree), and runs with 1 thread: it is built without OpenMP, as its WebAssembly archives are. `CMAPLE_OPENMP=on` builds a native archive with OpenMP that runs with the thread count of the request.

## Archives

Each target has one archive per library and one runtime archive, per variant:

- `cmaple-static[-mt]-<CMAPLE version>-<target>-<build time>.tar.xz`: `lib/libtt_cmaple.a` (CMAPLE and its shim), `include/tt_build.h`, `lib/pkgconfig/tt_cmaple.pc`, and in `share/doc/cmaple/` the license, the pin file (upstream commit and source archive), and the patches
- `phylo-runtime-static[-mt]-<target>-<build time>.tar.xz`: the static runtimes that every library archive of the target links, with `lib/pkgconfig/tt_phylo_runtime.pc` and their licenses in `share/doc/`

The runtimes ship once per target beside the library archives and never inside them, because two archives that each carry a runtime leave the copy that the linker takes to the link order:

| Target                      | Runtime archive                                                                                              |
| --------------------------- | ------------------------------------------------------------------------------------------------------------ |
| `x86_64-unknown-linux-gnu`  | `libstdc++.a` of GCC 16.2.0 (crosstool-NG toolchain), zlib 1.3.2, and `libgomp.a` when a library uses OpenMP |
| `wasm32-unknown-emscripten` | zlib 1.3.2; Emscripten links its own libc++ and libc++abi                                                    |

The pkg-config file of a library requires the runtime of the same release, so `pkg-config --static --libs tt_cmaple` prints both, in link order. WebAssembly archive names carry the Emscripten version after the target (`wasm32-unknown-emscripten.6.0.13`). Its variants:

- **plain**: for single-threaded modules
- **mt**: for modules with threads (`-pthread`): every object is compiled with atomics, which `wasm-ld` requires for shared memory

### Linking

- Linux: the archives need glibc 2.17 or newer. The C++ code unwinds with the GCC unwinder; a program that resolves `-lgcc_s` to the static `libgcc_eh.a` (a linker script `GROUP(-lgcc_eh -lgcc)` named `libgcc_s.so` first on the library path, see `scripts/static-unwinder/`) needs no `libgcc_s.so.1`
- WebAssembly: every archive is compiled with `-fwasm-exceptions` in the default legacy encoding. The final link needs `-fwasm-exceptions`, which rustc passes to emcc, and `-sDEFAULT_TO_CXX`, so that emcc links libc++ and libc++abi into a program whose `main` is not C++. `-fexceptions` does not link with Rust modules, and the encoding `-sWASM_LEGACY_EXCEPTIONS=0` makes Bun reject a module whose Rust standard library uses the legacy encoding

## Compilation

- `x86_64-unknown-linux-gnu`: clang of LLVM 23.1.4 ([binarylandia/build_llvm](https://github.com/binarylandia/build_llvm), release `llvm-23.1.4-2026-10-27_17-07-15`) on the glibc 2.17 sysroot and the GCC 16.2.0 runtime of [binarylandia/build_crosstool-ng](https://github.com/binarylandia/build_crosstool-ng), with `-march=x86-64-v2`, the CPU baseline of the programs that link the archives. With `CMAPLE_OPENMP=on`, GCC 16.2.0 of the same toolchain compiles CMAPLE, because clang emits OpenMP calls only for libomp
- `wasm32-unknown-emscripten`: Emscripten 6.0.13, the version of TreeTime's tool pins
- Flags: `-g0 -O3 -ftree-vectorize -funroll-loops`, plus `-fPIC` on native targets; no LTO, because the objects of an archive must be machine code that any linker links

CMAPLE builds with its own CMake (`shim/cmaple/CMakeLists.txt` adds the shim with the same flags) from the commit of `pins/cmaple.yaml`, with zlib of the runtime archive in place of its bundled zlib 1.2.7, and the patches of `patches/cmaple/`, applied in file name order with `patch --fuzz=0`. Each patch has one purpose, its reason, its upstream status, and the check to repeat on a version bump in its header:

- `0001-cmake-ipo-option.patch`: a link-time optimization setting of the command line wins over the default of CMakeLists.txt
- `0002-cmake-cpu-flags-option.patch`: `CMAPLE_CPU_FLAGS=OFF` leaves the CPU flags to the build, in place of `-msse` to `-mavx` on every x86 target
- `0003-cmake-tests-option.patch`: `CMAPLE_BUILD_TESTS=OFF` skips the unverified GoogleTest download
- `0004-library-errors-throw.patch`: `outError()` throws instead of calling `exit()` when CMAPLE runs as a library
- `0005-seed-required.patch`: a tree needs an explicit seed, in place of the clock
- `0006-no-debug-tree-files.patch`: only the `cmaple` program writes the intermediate debug trees
- `0007-progress-and-cancel.patch`: the inference reports its progress to a handler that can stop it, per placed sample and per node of each search traversal, and never inside an OpenMP parallel region
- `0008-parallel-region-exceptions.patch`: an exception inside an OpenMP parallel region or critical construct is caught there and rethrown after the construct, so it reaches the shim instead of ending the program
- `0009-parallel-spr-order.patch`: the parallel tree search applies SPR moves of the same improvement in node order, so the tree does not depend on the thread timing

## Checks

Every build checks each archive:

- the compile commands of the library and the shim produce machine code (no `-flto`), carry the CPU flags of the target and none beyond it, and on WebAssembly carry `-fwasm-exceptions` in the legacy encoding
- on x86_64, the library code uses no AVX registers
- the library archive defines `tt_<lib>_build` and `tt_<lib>_free_result`, and no zlib function
- pkg-config, with the pkg-config files of the library and the runtime as its only search path, prints the release version and the folders and libraries of both archives
- a C program (`scripts/consumer-check.c`) links both archives with the flags of their pkg-config files and checks the interface in one process: a tree for a good alignment; `TT_STATUS_INVALID_INPUT` for a letter that the library rejects, which it raises as a C++ exception inside the archive, and for unequal lengths, bad names, and too few sequences; `TT_STATUS_INVALID_PARAMETERS` for a bad model and thread count; the first tree byte for byte again; `TT_STATUS_CANCELLED` for a cancel during the search and at the first question; the first tree again after the cancels; log lines, a progress that grows to 1, and questions to `is_cancelled`. Its stdout and stderr must stay empty
- Linux: the program links with the static unwinder, needs no shared library beyond glibc 2.17 (no `libgcc_s.so.1`, no `libstdc++.so.6`), and runs the checks on the main thread and on a second thread
- WebAssembly: the program links as a module of each variant and runs in Node; the threaded module runs the checks on the main thread and on a pthread, and the single-threaded module also runs in Bun

## Building and releasing

```bash
CROSS_TARGET=x86_64-unknown-linux-gnu ./build
CROSS_TARGET=x86_64-unknown-linux-gnu ./build 'CMAPLE_OPENMP=on ./scripts/main'
CROSS_TARGET=wasm32-unknown-emscripten ./build
CROSS_TARGET=wasm32-unknown-emscripten ./build 'VARIANTS=mt ./scripts/main'

# Check, then publish one build time as a release
./scripts/release --dry-run <build time>
./scripts/release <build time>
```

- Native and WebAssembly archives build with different build times and become different releases
- The base images are pinned by digest, and every download by sha256: the sources of `pins/*.yaml`, and the toolchains, Node, Bun, and yq of the build images. `scripts/check-downloads` fails for a file that downloads without such a check. The Debian packages of the images come from the Debian mirrors, signed by the Debian archive keys, and are not pinned
- `share/gcc/` holds the license of the GCC runtime libraries (GPL-3.0 with the GCC Runtime Library Exception 3.1) from the `releases/gcc-16.2.0` tag of GCC, which the runtime archives carry for `libstdc++.a` and `libgomp.a`
- Archives list their files in sorted order with one owner and the commit time, so the same files give the same archive
- `scripts/release` publishes only a build of a clean, pushed commit, and never changes a published release
- Each release has `SHA256SUMS` and `manifest.json` with the build record of every archive, which the archive also holds as `share/build_phylo/build.json`: target, variant, kind, release version and tag, interface version, compiler and flags, the toolchains of native archives, the Emscripten version of WebAssembly archives; for a library archive the library, its version, upstream commit, source archive and sha256, license, patches, OpenMP, and thread count; for a runtime archive each library with its version, source, and sha256; the files of the archive, the build image file and its sha256, the build commit, and the build time

### Build caches

The builds keep their caches in `.cache/` of the main checkout, which all worktrees of the clone share: the verified downloads of `pins/*.yaml` (`container/sources/`, files named after their sha256) and ccache of each build image. Any cache folder can be deleted; the next build is then only slower. `CACHE_ROOT_COMMAND` names a program that prints another cache folder for a checkout path (see `dev/lib/cache.sh`).

## License

The archives contain GPL code: CMAPLE is GPL-2.0-or-later, and IQ-TREE compiles GPL-3.0-or-later files. A program that links them is distributable under GPL-3.0-or-later.
