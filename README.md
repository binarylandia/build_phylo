# Prebuilt static phylogenetic tree builder libraries

## [Releases](https://github.com/binarylandia/build_phylo/releases)

Builds the tree inference libraries [CMAPLE](https://github.com/iqtree/cmaple), [IQ-TREE](https://github.com/iqtree/iqtree3), [FastTree](https://github.com/morgannprice/fasttree), [VeryFastTree](https://github.com/citiususc/veryfasttree), [RAxML-NG](https://github.com/amkozlov/raxml-ng), and [RAxML 8](https://github.com/stamatak/standard-RAxML) as patched static archives with one C interface, `include/tt_build.h`, for programs that call them in-process, such as [TreeTime](https://github.com/neherlab/treetime). Each archive holds the library and a C++ shim that catches every exception and reports a status, so a program in C or Rust links it without a C++ toolchain and no exception crosses into the caller.

Every library builds for Linux (`x86_64` and `aarch64`, glibc and musl), macOS (`x86_64-apple-darwin`, `aarch64-apple-darwin`), Windows (`x86_64-pc-windows-gnullvm`, `aarch64-pc-windows-gnullvm`, `x86_64-win7-windows-gnu`), and `wasm32-unknown-emscripten`.

## Release versions

One release holds everything that a program needs to link the libraries: every library, variant, and target, the WebAssembly archives, the runtime archives, and a copy of the static libomp of each target whose OpenMP archives link it. A release has the name `phylo-<release version>`, and every pkg-config file of its archives carries the release version `<interface version>-<release time>`, for example `1-2026-12-10_12-00-00`. The interface version is `TT_BUILD_INTERFACE_VERSION` of `tt_build.h`, and the release time is a UTC time that every build of the release takes as `RELEASE_VERSION`. A consumer accepts exactly the release that it names, for example with `pkg-config --exact-version=<release version> tt_cmaple`, so it never links an archive of another interface, library version, or runtime set.

A release only gains archives: a later build adds archives of another library, variant, or target, with the same release version. An archive never changes after its publication, because consumers lock the checksum of each archive; a changed archive or `tt_build.h` goes into a new release version.

Emscripten has no ABI guarantee between versions, so a WebAssembly archive links only with the Emscripten version that built it. Its name carries that version after the target (`wasm32-unknown-emscripten.6.0.13`), its pkg-config files carry it in the variable `emscripten_version` (`pkg-config --variable=emscripten_version tt_cmaple`), and its build record in the field `emscripten`.

## The C interface

`include/tt_build.h` is the contract of every library archive. A library exports `tt_<lib>_build()` and `tt_<lib>_free_result()`:

- The request holds the alignment (names and sequences as pointer and length), the input of the library (a model string and a list of option tokens), the seed, the thread count, and three callbacks with one context: `log`, `progress`, and `is_cancelled`
- The result holds the tree in Newick format, the library version, and on failure the message. Its buffers stay valid until `tt_<lib>_free_result()`
- The status is one of `TT_STATUS_OK`, `TT_STATUS_INVALID_INPUT`, `TT_STATUS_INVALID_PARAMETERS`, `TT_STATUS_CANCELLED`, `TT_STATUS_OUT_OF_MEMORY`, and `TT_STATUS_INTERNAL`
- During a call, everything that the library writes to `std::cout`, `std::cerr`, and `std::clog` goes to the log callback, line by line, so nothing reaches the stdout and stderr of the process. The shim restores the stream buffers on every exit path, also after an exception. A library whose C code writes to stdout and stderr gets the same capture from its patches
- The libraries keep global state: the caller runs one call into any of the archives at a time
- The archive calls the callbacks one at a time: `progress` and `is_cancelled` from the thread of the call, `log` from any thread of the library
- A call returns `TT_STATUS_CANCELLED` after `is_cancelled` returns nonzero, at the next point where the library asks. The points and what is known of the time from a cancel to the return differ per library (see [Libraries](#libraries))

The VeryFastTree, RAxML-NG, and RAxML 8 archives also carry `include/tt_<lib>.h`, which includes `tt_build.h`, declares the two functions, and is the reference of the model, options, seed, names, threads, result, errors, log, and cancel points of the library. `tt_build.h` stays unchanged within interface version 1, so its text names only CMAPLE, IQ-TREE, and FastTree and only the single-threaded and OpenMP variants; for the other libraries, their header states what applies.

Each library has a single-threaded and a threaded variant with the same functions, and a program links one of them:

- **Single-threaded**: `libtt_<lib>.a` with the pkg-config module `tt_<lib>`, on every target. It accepts only 1 thread
- **OpenMP**: `libtt_<lib>_omp.a` with the pkg-config module `tt_<lib>_omp`, for CMAPLE, IQ-TREE, FastTree, and VeryFastTree, on the native targets with a static OpenMP runtime (see [OpenMP runtime](#openmp-runtime)) and for WebAssembly modules with threads. It runs the library with the thread count of the request, from 1 to the CPU cores that the OpenMP runtime detects
- **Threads of the library**: `libtt_<lib>_pthreads.a` with the pkg-config module `tt_<lib>_pthreads`, for RAxML-NG and RAxML 8, which start their own threads, on every native target and for WebAssembly modules with threads. It uses no OpenMP, starts the threads of the library in each call and joins them before the call returns, and accepts 1 to the hardware threads that `std::thread::hardware_concurrency()` reports (see [Threads of the library](#threads-of-the-library))

A larger thread count returns `TT_STATUS_INVALID_PARAMETERS`.

## Libraries

Each library reads the model string and the option tokens of a request as its own program reads its model and options. Every archive accepts only the options that the section of its library lists, and returns `TT_STATUS_INVALID_PARAMETERS` for every other option, because the programs have options that read or write files or end the process. CMAPLE, IQ-TREE, FastTree, and VeryFastTree need at least 3 sequences; RAxML-NG and RAxML 8 need 4, and return `TT_STATUS_INVALID_INPUT` with their own message for fewer.

| Library      | Version | Threaded variant | Seed                                       | The same request gives the same tree                                                                                 |
| ------------ | ------- | ---------------- | ------------------------------------------ | -------------------------------------------------------------------------------------------------------------------- |
| CMAPLE       | 2.0.0   | OpenMP           | any 64-bit value                           | for the same thread count                                                                                            |
| IQ-TREE      | 3.1.4   | OpenMP           | below 2^31                                 | with 1 thread; the OpenMP archive can give another tree on each call                                                 |
| FastTree     | 2.2.0   | OpenMP           | below 2^30                                 | with 1 thread; the OpenMP archive can give another tree on each call                                                 |
| VeryFastTree | 4.0.5   | OpenMP           | not used                                   | for the same thread count, target, and CPU with `-threads-mode 1` (the default); `-threads-mode 0` can vary per call |
| RAxML-NG     | 2.0.4   | pthreads         | 0 to 2^31 - 1                              | for the same thread count, target, CPU kernel, and C library                                                         |
| RAxML 8      | 8.2.13  | pthreads         | 1 to 2^63 - 1, of which RAxML uses 32 bits | for the same thread count, target, and CPU kernel                                                                    |

Note. A seed outside the range returns `TT_STATUS_INVALID_PARAMETERS`. The CPU kernel is the vector code that a library runs (see [Compilation](#compilation)). RAxML-NG draws the seeds of its start trees with `rand()` of the C library.

The options of each library at its pinned commit are listed in `pins/<library>.options.yaml`: per option its upstream flag, type, range, default, the conditions under which it applies, and what calling the library in-process needs for it. These catalogs are the reference for adding an option to the interface.

### CMAPLE

The CMAPLE archives read the model name (`JC`, `GTR`, or `UNREST`) and no options, and build the tree with the defaults of the `cmaple` program (normal tree search, no shallow search, bifurcating tree). The OpenMP archive gives the thread count to the parallel placement and to the parallel tree search, as `cmaple -nt <threads>` does, so its tree can differ from the tree of 1 thread.

CMAPLE asks `is_cancelled` at least once per second, and a call returns within 0.2 s after `is_cancelled` returns nonzero, in each phase (measured with 4 threads on 2,000 RSV-A genomes).

### IQ-TREE

The IQ-TREE archives call the library entry of IQ-TREE (`build_tree()` of `main/libiqtree_fun.h`, through the C++ entry `build_tree_with_exceptions()` of patch 0003) with the sequences as DNA, the model string, the seed, the thread count, and the options of the request joined with spaces, which IQ-TREE reads as its command-line options. The model is a DNA substitution model (`JC`, `F81`, `K2P`, `HKY`, `TNe`, `TN`, `K3P`, `K3Pu`, `TPM2`, `TPM2u`, `TPM3`, `TPM3u`, `TIMe`, `TIM`, `TIM2e`, `TIM2`, `TIM3e`, `TIM3`, `TVMe`, `TVM`, `SYM`, `GTR`) followed in this order by the optional `+F`, `+I`, and `+G<n>` or `+R<n>` (n >= 2), such as `GTR+F+I+G4`; model selection (`MF`, `MFP`, `TEST`) and every other model return `TT_STATUS_INVALID_PARAMETERS`. The options are `-ninit <count>`, `-n <count>`, `--epsilon <number above 0 and up to 1>`, and `--polytomy`, each at most once. An error of IQ-TREE gets the status of the stage in which it happens: `TT_STATUS_INVALID_PARAMETERS` while it reads the options or builds the model, `TT_STATUS_INVALID_INPUT` while it reads the alignment, `TT_STATUS_INTERNAL` during the start trees and the search. The threads of IQ-TREE change its results also at a fixed thread count (seeds per thread under a dynamic schedule, likelihood sums in thread order), so the OpenMP archive can give another tree on each call.

A call returns within 0.2 s after `is_cancelled` returns nonzero, in each phase (measured with 4 threads on 2,000 RSV-A genomes). The time between two `is_cancelled` calls has no bound: IQ-TREE asks nothing for 1.3 to 2.3 s on an idle host, and up to 4.5 s on a loaded one, while it fixes the branch lengths and computes the likelihood of the RapidNJ tree. In its search with the defaults of the `iqtree` program, IQ-TREE also leaves up to 3 s between calls.

### FastTree

The FastTree archives call the library entry of FastTree (`FastTreeBuild()` of `FastTree.h`, patch 0002) with the names and the sequences in upper case, the options of the request followed by `-seed <seed>`, and the thread count. The model is empty, because FastTree's options select its model: Jukes-Cantor without `-gtr`, 20 CAT rate categories without `-cat <n>` or `-nocat`. The options are `-nt` (required, nucleotides), `-nosupport`, `-gtr`, `-cat <count from 1 to 1000>` or `-nocat`, and `-gamma`, each at most once. FastTree's random number generator keeps 30 bits of the seed. A letter that is no IUPAC nucleotide code (`ACGTURYSWKMBDHVN`, either case) returns `TT_STATUS_INVALID_INPUT`, because FastTree reads it as a gap without a message. An error of FastTree has the status that FastTree gives it: `TT_STATUS_INVALID_PARAMETERS` for an option, `TT_STATUS_INVALID_INPUT` for the alignment, `TT_STATUS_OUT_OF_MEMORY` for a failed allocation, `TT_STATUS_INTERNAL` for a failed check. The OpenMP archive computes the top hits in a parallel loop whose results depend on the thread timing, which FastTree's source names as a change of the tree, so it can give another tree on each call: with 4 threads, two calls on 1200 generated sequences gave two trees, and on 1999 RSV-A genomes the archive gave another tree than the `FastTreeMP` program of the same commit, which gave its tree of 1 thread in three runs; on 200 RSV-A genomes all of them gave one tree. The single-threaded archive gives the tree of the `FastTree` program for the same options and seed (measured on 1999 RSV-A genomes with `-nt -nosupport -seed 42`).

FastTree asks per join, NNI, SPR, and optimized branch, with gaps of up to 2.8 s in its maximum-likelihood NNI rounds with `-gtr -gamma`. It returns within 0.03 s after `is_cancelled` returns nonzero, in each phase (measured with 1 and 4 threads on 200 RSV-A genomes under LeakSanitizer on a loaded host).

### VeryFastTree

The VeryFastTree archives (`include/tt_veryfasttree.h`) read the option tokens with the option parser of the VeryFastTree program (`cli()` of `main.cpp`, CLI11 1.7.1) after the archive checked the form of each value and the range of each whole-number option, and run VeryFastTree on the alignment in memory with the letters in upper case. The model is empty, because the options select it, as for FastTree. `-nt` and `-nosupport` are required; the other options are `-gtr`, `-gtrrates`, `-gtrfreq`, `-cat`, `-nocat`, `-gamma`, `-double-precision`, `-slow`, `-fastest`, `-notop`, `-topm`, `-close`, `-refresh`, `-2nd`, `-no2nd`, `-nj`, `-bionj`, `-rawdist`, `-pseudo`, `-nome`, `-nni`, `-spr`, `-sprlength`, `-slownni`, `-noml`, `-mllen`, `-mlnni`, `-mlacc`, `-threads-mode`, `-threads-level`, `-threads-ptw`, and `-fastexp`, each at most once; the header gives the values and ranges of each. Without `-double-precision`, VeryFastTree computes in single precision, which sets a minimum branch length of 5e-4 during maximum-likelihood optimization (5e-9 with `-double-precision`); `-noml` keeps minimum-evolution lengths, and `-gamma` can rescale the final lengths. The parser of VeryFastTree 4.0.5 has defects that the archive keeps, because the archive passes the options to it: `-close` always fails, `-refresh` checks the value that it replaces in place of the given one, and `-gtrfreq` works only together with `-gtrrates` whose first 4 rates sum to 1 within 0.01.

The seed is not used: VeryFastTree draws random numbers only for support values, which `-nosupport` leaves out, and its `-seed` option has no effect in 4.0.5. A letter that is no IUPAC nucleotide code returns `TT_STATUS_INVALID_INPUT`, as for FastTree. An error of VeryFastTree returns `TT_STATUS_INVALID_PARAMETERS` while it reads the options, `TT_STATUS_INVALID_INPUT` while it reads the alignment, `TT_STATUS_INTERNAL` while it builds the tree, and `TT_STATUS_OUT_OF_MEMORY` for a failed allocation, also inside an OpenMP parallel region. The OpenMP archive ignores `OMP_NUM_THREADS` and restores the OpenMP thread count and nesting of the calling thread. In the deterministic mode, the archive adds the floating-point sums of the threads in thread order and breaks ties of parallel join searches by node order, so the tree repeats for the same thread count; with more than 1 thread, these sums can differ from those of the VeryFastTree program in the last bits. With 1 thread, the archive gives the tree of the program. `-threads-level 4` runs SPR like level 3, because the parallel SPR pass of level 4 visits the wrong nodes.

VeryFastTree asks per join, per seed and node of the top hits, and per node of each NNI, SPR, branch length, likelihood, and split test traversal; a cancel inside a parallel region stops the other threads at their next node. On the 2,000 sequences of TreeTime's `data/rsv/a/2000` (x86_64 Linux, default options, a shared host at load average 50 to 80 on 20 threads), the call returned 0.004 to 0.135 s after `is_cancelled` answered nonzero. Only the thread of the call asks, so the longest time between two questions bounds the cancel latency: 1.2 to 2.3 s with 1 thread, during the joins, and 3.6 to 5.7 s with 4 threads, where the thread of the call waits at the end of a parallel ML NNI pass for the other threads. Both grow with the alignment and the host load.

### RAxML-NG

The RAxML-NG archives (`include/tt_raxmlng.h`) run one ML tree search of RAxML-NG on the alignment in memory, as `raxml-ng --search` with `--data-type dna --nofiles --force perf_threads`, the seed as `--seed`, and the thread count as `--threads`. The model is a RAxML-NG model string for DNA, such as `GTR+G4` or `GTR{1/2/1/1/2/1}+FU{0.3/0.2/0.2/0.3}+G4m`, or `DNA` for the model selection of RAxML-NG. The archive reads no file: a model that names a file stays a model string, and `auto=` and `all=` (partition files), non-DNA selections and protein mixtures (`AA`, `BIN`, `auto`, `LG4M`, `LG4X`), the character map modifier (`+M`), and models containing `@` return `TT_STATUS_INVALID_PARAMETERS`. The options are `--fast`, `--opt-topology`, `--nni-tolerance`, `--nni-epsilon`, `--stop-rule`, `--tree`, `--pythia-trees`, `--lh-epsilon`, `--lh-epsilon-triplet`, `--spr-radius`, `--spr-cutoff`, `--blmin`, `--blmax`, `--blopt`, `--opt-model`, `--opt-branches`, `--opt-freerate`, `--pat-comp`, `--site-repeats`, `--tip-inner`, `--rate-scalers`, `--outgroup`, and `--extra`, each at most once except `--extra`, applied in the order of the request; the header gives the values and ranges of each. The archive checks every number before RAxML-NG reads it, because the parser of RAxML-NG accepts NaN and overflows. RAxML-NG checks the combinations, such as `--pat-comp off` with the adaptive search, and returns `TT_STATUS_INVALID_PARAMETERS` with its own message.

Names have no length limit; the archive passes generated names (`@0`, `@1`, ...) to RAxML-NG and puts the names of the request at the leaves of the tree and in the log and messages. RAxML-NG reads DNA sequences as IUPAC codes and `O`, `X` (either case) as undetermined with `-` as gap, while non-letter bytes other than `-` (such as `?` and `.`) fail the alignment check. The result is the best ML tree with branch lengths, without support values; with `--extra seq-allgap-remove` or `--extra seq-dup-remove`, it lacks the removed sequences. An error of RAxML-NG returns `TT_STATUS_INVALID_PARAMETERS` while it reads the options and the model, `TT_STATUS_INVALID_INPUT` while it reads the alignment, `TT_STATUS_INTERNAL` during the search, and `TT_STATUS_OUT_OF_MEMORY` for a failed allocation, also in a worker thread. The message holds the `ERROR` lines of the RAxML-NG log (at most 20), then the error that ended the call, such as `Your alignment contains less than 4 sequences!` and `Alignment check failed (see details above)!` on two lines. The thread count and the split of the threads into workers depend only on the request and the alignment, never on the memory or load of the host.

RAxML-NG asks `is_cancelled` on the thread of the call per start tree and tree search, per added sequence of each parsimony tree and per pruned subtree of its SPR rounds, per search step and SPR round, per model optimization round and parameter, per model evaluation, per optimized branch, per node of an NNI round, and per pruned subtree of an SPR round. The other threads stop at their next such point, and the call returns after it joined them. These points are coarser than the rule of `tt_build.h`, because the likelihood traversals inside one optimization of a model parameter ask no question. The time from a cancel to the return is the work of each thread up to its next point, such as one optimization of a model parameter over the whole alignment; it grows with the sequence count and the alignment length and has no measured bound.

### RAxML 8

The RAxML 8 archives (`include/tt_raxml8.h`) run the `raxmlHPC` program of RAxML 8 in-process on the alignment in memory, with the seed as `-p` and, for the pthreads archive, the thread count as `-T`. The model is `GTRCAT` or `GTRGAMMA` with `I` and then `X` appended, or `ASC_GTRCAT` or `ASC_GTRGAMMA` with an optional `X`. The options are `-f d|o|t|T|E|F`, `-y`, `-X`, `-d`, `-N`, `-c`, `-e`, `-i`, `-F`, `-V`, `-u`, `-D`, `-H`, `-U`, `-O`, `-o`, `--no-bfgs`, one of `--JC69`, `--K80`, and `--HKY85`, and `--asc-corr lewis`, each at most once; the header gives the values and ranges of each, and which algorithms apply `-N`, `-e`, `-i`, `-D`, and `-O`. `-U` returns `TT_STATUS_INVALID_PARAMETERS` on WebAssembly, whose generic kernels lack it. RAxML 8 checks the other combinations, such as `-V` with `GTRGAMMA`, with its own message.

Names have at most 255 bytes; a longer name returns `TT_STATUS_INVALID_INPUT`, and the tree carries the names of the request unchanged. RAxML reads DNA sequences as IUPAC codes (`U` as `T`) and `O`, `X` (either case) as undetermined with `-` as gap, while non-letter bytes other than `-` (such as `?`) fail the alignment check. The result is the tree that the program writes as its result: the best tree of `-f d`, `o`, `t`, and `T`, the fast tree of `-f E` and `F`, the starting tree of `-y` and `-X`, or the best run of `-F`; the trees of `-f E`, `-f F`, `-y`, `-X`, and `-F` have no branch lengths. With 1 thread, both archives give the same tree. An error of RAxML returns `TT_STATUS_INVALID_PARAMETERS` while it checks the options and the model, `TT_STATUS_INVALID_INPUT` while it reads and checks the alignment, `TT_STATUS_INTERNAL` during the search, and `TT_STATUS_OUT_OF_MEMORY` for a failed allocation, also in a worker thread. The message is the error report of RAxML, at most 20 lines, with a clarification where RAxML's text names no reason, such as `TOO FEW SPECIES (RAxML 8 needs at least 4 sequences)`. The log names the files of the program, which the archive does not write.

A call leaves the process state of the caller as it found it, after every status: the variables `optind`, `opterr`, `optopt`, and `optarg` of `getopt_long()`, and the floating-point environment (control modes and pre-call exception flags) of the calling thread (x87 and MXCSR on x86_64, FPCR and FPSR on aarch64, no-op on WebAssembly). Before parsing options (including `-e`) and running RAxML, the shim installs the default floating-point environment (round to nearest, all exceptions masked, no flush to zero; via `FE_DFL_ENV` on most targets and direct x87 and MXCSR reset on Windows x86_64), whatever the caller set; during the run, RAxML enables flush to zero on x86_64, while `sse2neon.h` on aarch64 sets only the rounding mode without flush to zero. The C library keeps more state of an option parse (the ordering of glibc), which a caller resets with `optind = 0` before a new parse.

RAxML 8 asks `is_cancelled` on the thread of the call before the search, per added sequence of each starting tree, per node of its parsimony SPRs, per pruned subtree of each SPR round, and per likelihood evaluation and branch length optimization. A worker thread finishes its running job first, and the call returns after it joined the workers. The time from a cancel to the return has no measured bound.

## Archives

Each target has one archive per library and variant, one runtime archive per module, and on the targets whose OpenMP archives link libomp a copy of it:

- `<library>-static<flavor>-<version>-<target>-<release version>.tar.xz` for `cmaple`, `iqtree`, `fasttree`, `veryfasttree`, `raxmlng`, and `raxml8`, such as `raxmlng-static-pthreads-2.0.4-x86_64-unknown-linux-gnu-<release version>.tar.xz`: `lib/libtt_<library><suffix>.a` (the library and its shim), `include/tt_build.h` and, where the library has one, `include/tt_<library>.h`, `lib/pkgconfig/tt_<library><suffix>.pc`, and in `share/doc/<library>/` the licenses, the pin file (upstream commit and source archive), and the patches. The IQ-TREE archives also carry the licenses and pins of the Eigen and Boost headers that IQ-TREE compiles, in `share/doc/eigen/` and `share/doc/boost/`; the CMAPLE archives the license of SIMDe in `share/doc/cmaple/simde/`; the RAxML-NG archives the license of the GNU C Library code of coraxlib in `share/doc/raxmlng/glibc/`
- `phylo-runtime-static<flavor>-<target>-<release version>.tar.xz`: the static runtimes that every library archive of the module links, with `lib/pkgconfig/tt_phylo_runtime.pc` and their licenses in `share/doc/`
- `openmp-static-<version>-<target>-<release version>.tar.xz`: the archive of the static libomp of [binarylandia/staticbourg](https://github.com/binarylandia/staticbourg), unchanged (see [OpenMP runtime](#openmp-runtime))

The variants, with the flavor of their archive names and the suffix of their library and pkg-config names. "omp" always marks OpenMP, "pthreads" the threads of the library, and "mt" a WebAssembly module with threads:

| Variant       | Flavor         | Suffix      | Targets     | Runtime archive | Library threads                                              |
| ------------- | -------------- | ----------- | ----------- | --------------- | ------------------------------------------------------------ |
| `plain`       |                |             | all         | plain           | 1                                                            |
| `omp`         | `-omp`         | `_omp`      | native      | plain           | OpenMP, with LLVM libomp                                     |
| `pthreads`    | `-pthreads`    | `_pthreads` | native      | plain           | the threads of RAxML-NG or RAxML 8                           |
| `mt`          | `-mt`          |             | WebAssembly | `-mt`           | 1, in a module with threads                                  |
| `mt-omp`      | `-mt-omp`      | `_omp`      | WebAssembly | `-mt`           | OpenMP, with the libopenmp of Emscripten                     |
| `mt-pthreads` | `-mt-pthreads` | `_pthreads` | WebAssembly | `-mt`           | the threads of RAxML-NG or RAxML 8, in a module with threads |

CMAPLE, IQ-TREE, FastTree, and VeryFastTree have the `omp` and `mt-omp` variants, and RAxML-NG and RAxML 8 the `pthreads` and `mt-pthreads` variants. The objects of the `mt` module are compiled with atomics (`-pthread`), which `wasm-ld` requires for shared memory. WebAssembly archive names carry the Emscripten version after the target (`wasm32-unknown-emscripten.6.0.13`).

The runtimes ship once per module beside the library archives and never inside them, because two archives that each carry a runtime leave the copy that the linker takes to the link order:

| Target                      | Runtime archive                                                                       |
| --------------------------- | ------------------------------------------------------------------------------------- |
| Linux (gnu and musl)        | `libstdc++.a` of GCC 16.2.0 (crosstool-NG toolchain) and zlib 1.3.2                   |
| macOS                       | zlib 1.3.2; the programs load the libc++ of macOS                                     |
| `*-pc-windows-gnullvm`      | `libc++.a`, `libunwind.a`, and `libwinpthread.a` of llvm-mingw 23.1.4, and zlib 1.3.2 |
| `x86_64-win7-windows-gnu`   | `libstdc++.a` and `libwinpthread.a` of MinGW GCC 16.2.0, and zlib 1.3.2               |
| `wasm32-unknown-emscripten` | zlib 1.3.2; Emscripten links its own libc++ and libc++abi                             |

The pkg-config file of a library requires the runtime of the same release, so `pkg-config --static --libs tt_cmaple` prints both, in link order. On Windows the runtime archive carries the static winpthreads (mingw-w64 14.0.0) of the toolchain, which the pthreads code of IQ-TREE, RAxML-NG, and RAxML 8 calls. A consumer that links with the pkg-config flags finds this static library first, also on the MinGW GCC toolchain, whose sysroot holds the import library of `libwinpthread-1.dll` too.

### OpenMP runtime

The OpenMP archives contain no OpenMP runtime; the program links one runtime for all of them:

- Linux, macOS, and Windows: the static LLVM libomp 23.1.4 of [binarylandia/staticbourg](https://github.com/binarylandia/staticbourg) (release `2026-12-10_10-13-21`, archives `openmp-23.1.4-static-<target>-*`; for `x86_64-win7-windows-gnu` the archive of `x86_64-pc-windows-gnu`, built for Windows 7 with the MinGW GCC 16.2.0 sysroot), built with the same clang and sysroot as the archives. The build images hold that archive in `/opt/openmp`, pinned by sha256, and the consumer check links it. The release carries the same archive, byte for byte, as `openmp-static-23.1.4-<target>-<release version>.tar.xz`, so a program needs no staticbourg download. The pkg-config file of each native OpenMP archive requires its pkg-config module `openmp` (`openmp >= 23.1.4`), so the pkg-config path needs `lib/pkgconfig/` of the unpacked libomp archive
- WebAssembly: the `libopenmp` that Emscripten builds from its own copy of LLVM's OpenMP runtime. The pkg-config files `tt_<lib>_omp.pc` name `-fopenmp`, with which emcc links it. Each thread that calls an OpenMP archive starts up to `num_threads - 1` OpenMP threads, which the pthread pool of the module must hold when the calling thread cannot return to the event loop. This runtime passes at most 32 arguments to a parallel region and exits on more; IQ-TREE's patch 0020 keeps its regions below that

### Threads of the library

The pthreads archives of RAxML-NG and RAxML 8 start the threads of the library in each call (`std::thread` in RAxML-NG, `pthread_create` in RAxML 8) and join them on every exit path, also after an error or a cancel, so no thread outlives a call. Their pkg-config files name the thread library of the target in `Libs.private`, so that `pkg-config --static --libs` links it: `-pthread` on Linux and WebAssembly, `-lwinpthread` (the winpthreads of the MinGW toolchain) on Windows, and nothing on macOS, whose libSystem holds the threads.

On WebAssembly, a call blocks its thread until the threads of the library end, which the main thread of a browser or of Node must not do: a program calls an `mt-pthreads` archive from a pthread or a worker, as `-sPROXY_TO_PTHREAD` does for `main()`, and its pthread pool holds the threads of the library.

### Exported symbols

Each library archive defines no external symbol beyond `tt_<lib>_build` and `tt_<lib>_free_result`, so that the archives of several libraries link into one program although they bundle the same code (CMAPLE and IQ-TREE both carry NCL, and share helper functions). The libraries compile with `-fvisibility=hidden`, and the shim declares the functions of `tt_build.h` with default visibility. Then `scripts/main` (`link_library_archive`) makes every other symbol private:

- ELF (Linux) and WebAssembly: one relocatable link (`ld.lld -r`, `wasm-ld -r`) merges the library into one object, which resolves its COMDAT groups. Then every other defined symbol becomes local (`llvm-objcopy --localize-symbols`, `scripts/wasm-localize`, which rewrites the symbol flags of the WebAssembly linking section because `llvm-objcopy` edits only the sections there). Weak undefined references stay global, because libstdc++ detects threads through them. An ELF common symbol (the lock of an unnamed OpenMP critical construct) cannot be local in a relocatable object, so it gets the prefix of the COFF archives. The archive holds this one object; the program link drops the code that it does not call (`-ffunction-sections -fdata-sections`)
- Mach-O (macOS): `ld64.lld` has no relocatable link, so Apple's ld64 of [binarylandia/build_osxcross](https://github.com/binarylandia/build_osxcross) (`osxcross-cctools-ld64 -r`) merges the members that the interface functions need into one object. Its `-exported_symbols_list` names the interface functions, so every other global symbol becomes private extern, which the relocatable link makes local. ld64 leaves the common symbols external, so `-d` defines them and `llvm-objcopy --localize-symbols` makes them local. The archive holds this one object
- COFF (Windows): lld has no relocatable link for it, so every other external symbol of the library objects gets the prefix `__phylo_<lib>_` (`llvm-objcopy --redefine-syms`), in its definition and in every reference. On `x86_64-win7-windows-gnu`, whose programs link with GNU ld, a COMDAT section named after a symbol (`.text$<symbol>`, `.rdata$.refptr.<symbol>`) gets the new name of its symbol as well (`objcopy --rename-section` of the MinGW binutils, because `llvm-objcopy` renames no COFF section): GNU ld finds the COMDAT symbol of such a section by the name after the `$`, and without it keeps only the section of the archive linked first, so the renamed symbols of the other archive stay undefined. lld finds COMDAT symbols by the symbol table, so the `gnullvm` archives keep their section names

Every build checks this with `llvm-nm`. On Windows it also checks that no object carries an export directive.

### Linking

- Linux: the archives need glibc 2.17 or newer. The C++ code unwinds with the GCC unwinder; a program that resolves `-lgcc_s` to the static `libgcc_eh.a` (a linker script `GROUP(-lgcc_eh -lgcc)` named `libgcc_s.so` first on the library path, see `scripts/static-unwinder/`) needs no `libgcc_s.so.1`
- WebAssembly: every archive is compiled with `-fwasm-exceptions` in the default legacy encoding. The final link needs `-fwasm-exceptions`, which rustc passes to emcc, and `-sDEFAULT_TO_CXX`, so that emcc links libc++ and libc++abi into a program whose `main` is not C++. `-fexceptions` does not link with Rust modules, and the encoding `-sWASM_LEGACY_EXCEPTIONS=0` makes Bun reject a module whose Rust standard library uses the legacy encoding

## Compilation

Every native target compiles with clang of LLVM 23.1.4 ([binarylandia/build_llvm](https://github.com/binarylandia/build_llvm), release `llvm-23.1.4-2026-10-27_17-07-15`), with the CPU baseline of TreeTime's shipped programs (`dev/lib/dist-flags.sh` of TreeTime):

- Linux: the glibc 2.17 or musl sysroot and the GCC 16.2.0 runtime of [binarylandia/build_crosstool-ng](https://github.com/binarylandia/build_crosstool-ng); `-march=x86-64-v2`, or `-march=armv8-a -moutline-atomics` on aarch64. The aarch64 checks run in `qemu-aarch64`
- macOS: the SDK 11.1 and wrappers of [binarylandia/build_osxcross](https://github.com/binarylandia/build_osxcross), for macOS 10.12 (x86_64, `-march=x86-64-v2`) and 11.0 (aarch64, `-mcpu=apple-m1`). The consumer check links and is not run
- `*-pc-windows-gnullvm`: the llvm-mingw of the same LLVM release (UCRT, libc++, libunwind); `-march=x86-64-v2`, or `-march=armv8-a+lse` on aarch64. The x86_64 check runs in Wine; the aarch64 check links only
- `x86_64-win7-windows-gnu`: the sysroot (msvcrt.dll, Windows 7) and libstdc++ of the MinGW GCC 16.2.0 of build_crosstool-ng, `-march=x86-64-v2`. The consumer check links with the GCC driver and runs in Wine
- `wasm32-unknown-emscripten`: Emscripten 6.0.13, the version of TreeTime's tool pins
- Flags: `-g0 -O3 -ftree-vectorize -funroll-loops -fvisibility=hidden`, plus `-fPIC -ffunction-sections -fdata-sections` on native targets

IQ-TREE and RAxML-NG select kernels by the CPU at run time on x86_64; the other libraries follow the CPU flags of the target (these are the CPU kernels of the [Libraries](#libraries) table):

- IQ-TREE: `-march=x86-64-v2` at the baseline, and AVX and AVX+FMA kernels in their own static libraries (see [Sources and patches](#sources-and-patches))
- RAxML-NG: SSE3 kernels at the baseline, and AVX and AVX2 kernels of coraxlib, compiled with `-mavx` and `-mavx2 -mfma` in their own static libraries, which coraxlib selects by CPUID; it selects the AVX2 kernels only on a CPU that also has FMA. aarch64 runs the SSE3 kernels through `sse2neon.h`, WebAssembly the generic C kernels
- RAxML 8: the SSE3 kernels on x86_64, through `sse2neon.h` on aarch64, and the generic C kernels on WebAssembly
- VeryFastTree: its vector operations of 128-bit SSE on x86_64 (`-ext AUTO`, chosen at compile time), and its generic operations on aarch64 and WebAssembly

### Link-time optimization

On Linux, CMAPLE compiles with `-flto`, and the relocatable link of its archive (`ld.lld -r --lto-O3`) optimizes the whole library and writes machine code. The archives never hold bitcode, which only the linker of the same LLVM links, while TreeTime links them with rustc and Emscripten. A library gets LTO only where it runs at least 5 % faster (`LTO_LIBRARIES` of `scripts/main`), timed on the 2000 RSV-A sequences of TreeTime's `data/rsv/a/2000` with 4 threads, one run each, on a shared build machine under load:

- CMAPLE: the `cmaple` program of the patched CMAPLE, built for `x86_64-unknown-linux-gnu` with OpenMP, took 746.6 s without and 598.3 s with LTO, with the same tree, so CMAPLE keeps LTO
- IQ-TREE: the OpenMP archive for `x86_64-unknown-linux-gnu`, called through `tt_iqtree_build()` with `GTR` and the options `-ninit 2 -n 2 --epsilon 0.05` (1999 sequences, 15225 sites), took 302.8 s without and 310.8 s with LTO, both runs at the same time, so IQ-TREE builds without LTO
- VeryFastTree: the OpenMP archive for `x86_64-unknown-linux-gnu`, called through `tt_veryfasttree_build()` with `-nt -nosupport -double-precision` (1999 sequences), took 266.6 s without and 267.3 s with LTO, both runs at the same time, with the same tree, so VeryFastTree builds without LTO. Each of its `src/impl/*.cpp` files already holds the whole tree code of one precision and vector width

FastTree builds without LTO: it is one C file, which the compiler already optimizes as a whole. RAxML-NG and RAxML 8 build without LTO, which no timing covers.

The ld64 of the macOS relocatable link reads no bitcode, and COFF has no relocatable link in lld, so the macOS and Windows archives hold machine code compiled without LTO. WebAssembly stays without LTO, because no timing covers it.

### Sources and patches

Every library builds from the commit of `pins/<library>.yaml` with the patches of `patches/<library>/`, applied in file name order with `patch --fuzz=0`. Each patch has one purpose, its reason, its upstream status, and the check to repeat on a version bump in its header. No patch is submitted upstream.

CMAPLE builds with its own CMake (`shim/cmaple/CMakeLists.txt` adds the shim with the same flags), with zlib of the runtime archive in place of its bundled zlib 1.2.7:

- `0001-cmake-ipo-option.patch`: a link-time optimization setting of the command line wins over the default of CMakeLists.txt
- `0002-cmake-cpu-flags-option.patch`: `CMAPLE_CPU_FLAGS=OFF` leaves the CPU flags to the build, in place of `-msse` to `-mavx` on every x86 target
- `0003-cmake-tests-option.patch`: `CMAPLE_BUILD_TESTS=OFF` skips the unverified GoogleTest download
- `0004-library-errors-throw.patch`: `outError()` throws instead of calling `exit()` when CMAPLE runs as a library
- `0005-seed-required.patch`: a tree needs an explicit seed, in place of the clock
- `0006-no-debug-tree-files.patch`: only the `cmaple` program writes the intermediate debug trees
- `0007-progress-and-cancel.patch`: the inference reports its progress to a handler that can stop it, per placed sample and per node of each search traversal
- `0008-parallel-region-exceptions.patch`: an exception inside an OpenMP parallel region or critical construct is caught there and rethrown after the construct, so it reaches the shim instead of ending the program; inside the parallel placement and SPR search, the thread of the call asks the handler per sample and per node
- `0009-parallel-spr-order.patch`: the parallel tree search applies SPR moves of the same improvement in node order, so the tree does not depend on the thread timing
- `0010-windows-header-case.patch`: the Windows header is included as `windows.h`, the file name of the mingw-w64 sysroots, so the Windows targets compile on a case-sensitive file system

IQ-TREE builds as a library (`BUILD_LIB`) with its own CMake (`shim/iqtree/CMakeLists.txt` compiles the shim into its library `main`), without its submodules CMAPLE and LSD2 and without Terraphast and Booster, which no option of the interface reaches, with the Eigen and Boost headers of `pins/eigen.yaml` and `pins/boost.yaml`, the zlib of the runtime archive in place of its bundled zlib 1.2.7 and prebuilt libraries:

- `0001-cmake-cpu-flags-option.patch`: `IQTREE_CPU_FLAGS=OFF` leaves the CPU flags of the files without a kernel to the build
- `0002-cmake-library-build.patch`: the library build runs no program step (lld lookup, bundled `libiomp5md.dll`, `strip`, merge scripts)
- `0003-library-entry-exceptions.patch`: the C++ entry `build_tree_with_exceptions()` throws the errors of the analysis, so the shim tells memory, cancel, and IQ-TREE errors apart
- `0004-library-no-files.patch`: the library writes no checkpoint, log, distance, tree, or result file
- `0005-library-console-log.patch`: the library writes its log only to `std::cout` and `std::cerr`, with the verbosity of the `iqtree` program
- `0006-library-seed.patch`: the seed of the call reaches every random choice, also after the options reset the parameters
- `0007-library-process-state.patch`: the library leaves the signal handlers and the network library of the process alone
- `0008-library-errors.patch`: every `exit()` and `abort()` that the library reaches becomes an error, and `ASSERT` throws; the build defines `NDEBUG`, which compiles out the C `assert()` of PLL, NCL, and IQ-TREE, and the two asserts with side effects keep their effect
- `0009-library-progress-and-cancel.patch`: a progress handler sees the stage and the progress of the analysis and can stop it, per start tree, search iteration, NNI round and branch, optimized branch, model optimization round, likelihood computation, row of the ML distance matrix, and step of the parsimony trees of IQ-TREE and PLL, and between the steps that build the alignment, check it, and hand it to PLL. Inside an OpenMP parallel region only the thread of the call asks the handler, and its exception leaves the region only after it; PLL gets a flag and returns before the exception is thrown, so no exception crosses a C frame
- `0010-library-c-stdio.patch`: the C stdio output of PLL and the other C code to stdout and stderr goes to `std::cout` and `std::cerr`
- `0011-arm-target-detection.patch`: Arm comes from the compiler target, not from `uname -m` of the build machine, also on Windows
- `0012-webassembly-target.patch`: IQ-TREE builds for WebAssembly (wasm32, which its CMake refused as a 32-bit target) with the SSE4.2 emulation of Emscripten, without CPUID and the MXCSR flush-to-zero setting, and with compiler builtins in place of the x86 bit-scan assembly
- `0013-library-free-on-error.patch`: an analysis frees what it allocated on every exit: the tree, alignment, and checkpoints after an error, the copy of the options, the model checkpoint, the random streams, and the state frequencies after every call
- `0014-mingw-build.patch`: IQ-TREE builds with MinGW on a case-sensitive file system: `windows.h` in lower case, and CPUID by inline assembly in place of the MSVC intrinsic
- `0015-aligned-alloc-name.patch`: the aligned allocation template of IQ-TREE is `iqtree_aligned_alloc`, because its name `aligned_alloc` is ambiguous with the `std::aligned_alloc` that libc++ declares for the UCRT of llvm-mingw, which has no `aligned_alloc`
- `0016-derived-seeds.patch`: the seeds that IQ-TREE derives from the seed of the run (per thread, parsimony tree, and PLL run) wrap into 0 to 2^31 - 1 instead of overflowing `int` and falling back to the clock
- `0017-parallel-region-exceptions.patch`: an exception inside the OpenMP regions of the likelihood kernel and of the parallel parsimony start trees is caught there and rethrown after the region, so it reaches the shim instead of ending the program
- `0018-library-out-of-memory.patch`: a failed allocation of the aligned allocator and of the likelihood and parsimony vectors stays a `std::bad_alloc` (`TT_STATUS_OUT_OF_MEMORY`) instead of becoming an error message
- `0019-kernel-std-templates.patch`: the kernel files share no inline function with the baseline files (`std::nth_element`, `_my_assert`), because the linker could keep the AVX copy for code that runs without AVX
- `0020-openmp-region-arguments.patch`: the parallel loop of the likelihood derivatives passes its body as one closure, so the region takes fewer than the 32 arguments of Emscripten's OpenMP runtime

On x86_64, IQ-TREE keeps its run-time dispatch: it compiles its AVX and AVX+FMA kernels (`tree/phylotreeavx.cpp`, `tree/phylokernelfma.cpp`, `pll/avxLikelihood.c`) with `-mavx` and `-mfma` in their own static libraries, everything else with `-march=x86-64-v2`, and selects the kernel by the CPU at run time. The archives have no AVX-512 kernel (`IQTREE_FLAGS=KNL`): IQ-TREE's own release builds leave it out, it did not compile against the current kernel templates without a patch, and no build host of this repository has an AVX-512 CPU or an emulator of one to check it, so a CPU with AVX-512 runs the AVX+FMA kernel.

FastTree builds from `FastTree.c` and `LICENSE` of its source archive only, because the archive also holds prebuilt programs. `shim/fasttree/CMakeLists.txt` compiles `FastTree.c` as a library (`FASTTREE_LIBRARY`, with `OPENMP` and `-fopenmp` for the OpenMP variant, and on WebAssembly with `-fwasm-exceptions`, so that its `setjmp` and `longjmp` take the encoding of the C++ code) and the shim, in double precision, the default of FastTree 2.2.0:

- `0001-library-console-log.patch`: every line that FastTree writes to stdout and stderr goes to the log function of the call
- `0002-library-entry.patch`: the library entry `FastTreeBuild()` takes the options, the alignment in memory, and the thread count, returns the tree, and sets the options, the random number generator, and the static state to their initial values on each call
- `0003-library-errors.patch`: every `exit(1)` and `assert()` becomes an error with a status, which returns to the library entry with `longjmp`
- `0004-library-free-on-error.patch`: a call frees every allocation and closes every file, also after an error
- `0005-library-progress-and-cancel.patch`: a checkpoint function receives the progress and can stop the call, per join, per seed of the top hits, per node of each NNI, SPR, and branch length round, and per node of each traversal of the tree; in a parallel region only the thread of the call asks
- `0006-parallel-region-errors.patch`: an error inside an OpenMP parallel region ends the call after the region, and no error can happen while a lock of the top hits is taken

VeryFastTree builds from `main.cpp`, `src/`, and the bundled CLI11, Boost.Align, Boost.Core, robin-map, and xxHash of its source archive, without its bundled zlib, bzip2, bxzstr, and mman-win32, which only file input needs. `shim/veryfasttree/CMakeLists.txt` compiles VeryFastTree in C++11, as upstream does, with `NDEBUG`, and on Windows with `-Wa,-mbig-obj` for `src/impl/`, as upstream's `/bigobj` for MSVC:

- `0001-library-entry.patch`: the library build leaves out `main()` and keeps the option parser `cli()`
- `0002-openmp-optional.patch`: VeryFastTree compiles without OpenMP and runs on the thread of its caller
- `0003-stable-sort.patch`: `psort()` sorts with `std::stable_sort` on the calling thread, in place of a parallel sort that starts its own threads beside the OpenMP threads
- `0004-library-no-disk-computing.patch`: the library keeps every buffer in memory and maps no files
- `0005-library-console-log.patch`: the library writes its progress lines and the joins of `-slow` to `std::clog` as whole lines
- `0006-parallel-region-exceptions.patch`: every exception stays inside the OpenMP construct that throws it, and the thread of the call throws it again after the construct
- `0007-library-progress-and-cancel.patch`: a run reports its progress to a checkpoint function that can stop it, per join, per seed and node of the top hits, and per node of each NNI, SPR, branch length, likelihood, and split test traversal
- `0008-library-random-reset.patch`: each run starts the random number generator from its initial state
- `0009-openmp-nesting-call.patch`: VeryFastTree turns off nested parallelism with `omp_set_max_active_levels(1)`, because libomp writes a deprecation message to stderr for `omp_set_nested()`
- `0010-distance-matrix-initialized.patch`: the distance matrix of a run is value-initialized, so a nucleotide run never reads its uninitialized flag
- `0011-partition-padding.patch`: `-slow` with more than 1 thread skips the padding of a tree partition when it locks nodes, in place of an access outside the arrays
- `0012-spr-round-count-overflow.patch`: the SPR interval is computed in 64 bits, so `-spr 2147483647` does not overflow
- `0013-shared-result-writers.patch`: one thread writes each shared result of a parallel region, and the threads add their top-hit counts atomically
- `0014-join-ties.patch`: the parallel join searches break ties by node order, so the deterministic mode gives the same join on each call
- `0015-level4-spr-pass.patch`: SPR runs at thread level 4 like at thread level 3
- `0016-thread-order-sums.patch`: the floating-point sums of the threads are added in thread order
- `0017-top-hit-count.patch`: the size of the top-hit lists is computed without overflow for a large `-topm`
- `0018-single-thread-debug-counters.patch`: the statistics counters change only in runs that log them, which the library never does, so no thread writes them

RAxML-NG builds with `shim/raxmlng/CMakeLists.txt`, which compiles RAxML-NG, coraxlib, its difficulty prediction CPythia, and EBG with the flags of the build, in place of coraxlib's CMake, which selects the CPU flags of the build machine. The archive leaves out Terraphast, MPI, VCF input, and the JSON output, which no option of the interface reaches, and keeps the AVX and AVX2 kernels of coraxlib in their own static libraries:

- `0001-library-entry.patch`: a library entry runs one tree search of an in-memory alignment without files
- `0002-library-no-files.patch`: a library call opens no file: model selection writes its thread log to no file, and the model parser reads no file of parameters
- `0003-library-log.patch`: the log of a library call goes to the log stream of its request, also the C stdio of RAxML-NG, coraxlib, CPythia, and EBG
- `0004-library-process-state.patch`: each library call starts from the state of a new process, and gives the host its `getopt` state back
- `0005-library-threads.patch`: a failure in one thread of a library call stops and joins all its threads
- `0006-library-errors.patch`: errors that end the process throw an exception instead
- `0007-library-free-on-error.patch`: the SPR round and the stepwise parsimony free their memory on every error
- `0008-library-progress-and-cancel.patch`: a library call reports its progress and stops at interruption points
- `0009-thread-counts.patch`: the thread and worker counts depend only on the options and the alignment, not on the memory of the host
- `0010-rbs-random-state.patch`: an ML search with `--opt-topology rbs` creates its random state, which upstream leaves null, so its search ends
- `0011-portability.patch`: RAxML-NG and coraxlib compile for every release target: Linux musl, macOS with the libc++ of the 11.1 SDK, Windows with MinGW, aarch64, and WebAssembly; the stepwise parsimony shuffle stays inside its array on Windows
- `0012-plain-thread-groups.patch`: a build without threads keeps one thread group per phase, as a build with threads does, in place of a failed assertion on every search
- `0013-library-wait-yield.patch`: a thread that waits at a barrier of a library call yields its CPU every 1024 turns
- `0014-aligned-free.patch`: every buffer of `corax_aligned_alloc()` goes back through `corax_aligned_free()`, and only those, in place of heap corruption on Windows
- `0015-atomic-thread-sync.patch`: the threads of RAxML-NG synchronize through atomics on every target
- `0016-avx2-needs-fma.patch`: coraxlib selects its AVX2 kernels only on a CPU with AVX2 and FMA
- `0017-rate-category-count.patch`: a model has a valid count of rate categories and one valid rate and weight per category
- `0018-checked-allocations.patch`: coraxlib reports a failed allocation of the random state, the gamma rates, a tip of the stepwise parsimony, a substitution model or mixture, the MSA invalid-character arrays, and Newick tree export as `TT_STATUS_OUT_OF_MEMORY` instead of writing through or formatting NULL

RAxML 8 builds with `shim/raxml8/CMakeLists.txt` from the C files of `Makefile.SSE3.gcc` and `Makefile.SSE3.PTHREADS.gcc` in C17, with the SSE3 kernels (`__SIM_SSE3`) on x86_64 and aarch64, the generic kernels on WebAssembly, and the Pthreads version (`_USE_PTHREADS`) for the pthreads variants; `eigen.c` compiles with `-O0`, as upstream chose against numerically unstable optimization:

- `0001-library-entry.patch`: `raxmlLibraryBuild()` runs RAxML on an alignment in memory and returns its result tree
- `0002-library-no-files.patch`: a call of the library writes and reads no file
- `0003-library-log.patch`: every line that RAxML writes to stdout and stderr goes to the log function of the call
- `0004-library-errors.patch`: an error of RAxML ends the call of the library with a status and a message, not the process
- `0005-library-memory.patch`: a call of the library frees every allocation, also after an error
- `0006-library-process-state.patch`: each call of the library starts from the global state of a new process
- `0007-library-threads.patch`: a call of the library starts and joins its worker threads, also after an error
- `0008-thread-count-one.patch`: the library runs the Pthreads version with 1 thread, where the program takes 2
- `0009-library-progress-and-cancel.patch`: a call of the library reports its progress to a checkpoint function that can stop it
- `0010-library-floating-point-state.patch`: worker threads match the `_mm_setcsr()` call of `main()`, and WebAssembly omits `<xmmintrin.h>` and `_mm_setcsr()` (the shim saves and restores the floating-point environment of the calling thread)
- `0011-cat-only-best-tree.patch`: with `-F`, the library returns the tree of the best run
- `0012-library-wait-yield.patch`: a thread that waits at a barrier of a library call yields its CPU every 1024 turns

## Checks

Every build checks each archive:

- the compile commands of the library and the shim compile with `-flto` exactly on the targets with link-time optimization, carry the CPU flags of the target and none beyond it, and on WebAssembly carry `-fwasm-exceptions` in the legacy encoding
- on x86_64, the library code uses no AVX registers outside its run-time dispatched kernels: every function with AVX instructions is defined in a kernel library and in no other library of the archive, whose copy the link could keep for the code without AVX
- every member of the library archive is an object file of machine code
- the library archive defines `tt_<lib>_build` and `tt_<lib>_free_result`, no other external symbol beyond the private prefix of COFF and of the ELF common symbols (see [Exported symbols](#exported-symbols)), and no zlib function, also as a local symbol
- an OpenMP archive has parallel regions (calls of `__kmpc_fork_call` of libomp), a pthreads archive starts threads (`pthread_create`, or the `std::thread` start of libstdc++ or of libc++ with Windows threads) and calls no OpenMP function, and a single-threaded archive calls no OpenMP function
- macOS: no object needs a newer macOS than the deployment target; Windows: no object carries an export directive
- pkg-config, with the pkg-config files of the library and the runtime as its only search path, prints the release version and the folders and libraries of both archives, and for a pthreads archive the thread library
- a C program (`scripts/consumer-check.c`) links the library archive, its runtime archive, and for an OpenMP archive the OpenMP runtime with the flags of their pkg-config files, and checks the interface in one process: a tree for a good alignment; `TT_STATUS_INVALID_INPUT` for a letter that the library rejects, which it raises as a C++ exception inside the archive, and for unequal lengths, bad names, and too few sequences; `TT_STATUS_INVALID_PARAMETERS` for a bad model, a rejected option, and a bad thread count (2 for a single-threaded archive, more than the CPU cores for a threaded archive); the first tree byte for byte again; `TT_STATUS_CANCELLED` for a cancel during the search and at the first question; the first tree again after the cancels; log lines, a progress that grows to 1, and questions to `is_cancelled`. For VeryFastTree, RAxML-NG, and RAxML 8 it also checks the whole message of the rejected letter, model, and option and of 3 sequences; for RAxML-NG that rejected model forms (file-named models, non-DNA mixtures, `+M`, and invalid rate categories or FreeRate parameters) return `TT_STATUS_INVALID_PARAMETERS`; for VeryFastTree that a single, a double, and a single precision request in one process give the tree of their precision; for RAxML 8 that a name of 255 bytes reaches the tree and one of 256 bytes is rejected, and that successful, numeric-option, option-rejected, failing, and cancelled requests leave the `getopt` variables and floating-point control bits (MXCSR and x87 control word on x86, FPCR on aarch64) of the caller as set. The program runs in an empty working folder, which must stay empty, and its stdout and stderr must stay empty, within 900 s, or 2,700 s in an emulator (qemu, Wine)
- a threaded archive runs every request of the program with 4 threads. The CMAPLE, VeryFastTree, RAxML-NG, and RAxML 8 archives also build the tree of a 1200-sequence alignment twice, whose sequences after the first 1000 CMAPLE places in parallel, with the options of a fast search where the library has them (RAxML-NG `--fast`, RAxML 8 `-f d -i 5`), and the same options on the small alignment twice: both trees must be the same. The IQ-TREE and FastTree archives must give a valid tree for each request, not the same tree, because their threads change the result. In `qemu-aarch64` (aarch64 Linux, glibc and musl), the RAxML-NG and RAxML 8 checks leave out the large alignment, whose threaded searches reach the time limit of the emulator on a loaded build machine
- a pthreads archive links a first program without a thread of its own and with the flags of its own pkg-config file alone, proving that the pkg-config file names the thread library; it runs the main-thread checks (including the large alignment where enabled) and omits the joint CMAPLE and second-thread checks. A second program links the joint CMAPLE archive and runs the main-thread, second-thread, and joint checks without the large alignment
- the consumer checks of every library other than CMAPLE also link the CMAPLE archive of the same module (for a pthreads archive the OpenMP archive) and build a CMAPLE tree in the same program, so the archives link together; CMAPLE and IQ-TREE both bundle NCL. A build of another library takes the CMAPLE archive from the release folder and fails without it
- x86_64 Linux: native runs cover all checks (including the RAxML 8 1200-sequence `-f d -i 5` repeat); the same program also runs in `qemu-x86_64 -cpu Nehalem` (SSE4.2, no AVX), the oldest CPU of the baseline, which skips only the RAxML 8 1200-sequence repeat (with `--skip-large`) and runs all small checks and all checks of the other libraries
- Linux: the glibc program links with the static unwinder and needs no shared library beyond glibc 2.17 (no `libgcc_s.so.1`, no `libstdc++.so.6`), the musl program links statically; both run the checks on the main thread and on a second thread
- macOS: the program loads only `libSystem` and the `libc++` of the system, with the deployment target as its minimum macOS version
- Windows: the program links statically and imports only system DLLs: `KERNEL32.dll` and the UCRT on the gnullvm targets, the DLLs of Windows 7 with `msvcrt.dll` on `x86_64-win7-windows-gnu`, and exports nothing
- WebAssembly: the program links as a module of each variant and runs in Node; the modules with threads run the checks on the main thread and on a pthread, an `mt-pthreads` module runs `main()` on a pthread (`-sPROXY_TO_PTHREAD`), and the single-threaded module also runs in Bun

## Known limits

- A log callback that writes to `std::cout`, `std::cerr`, or `std::clog` hangs the call in every archive: the shim sends the line that the callback writes back to the log callback on the same thread, while it holds the lock of the first line (`Call::log` of `shim/common/tt_shim.hpp`). A callback writes with C stdio or outside C++ streams. A fix sends a line that the callback writes without the lock, or `tt_build.h` names the rule, in the next release
- An OpenMP archive whose OpenMP runtime fails an allocation of its own, while it initializes or starts the threads of a parallel region, ends the program or hangs instead of returning `TT_STATUS_OUT_OF_MEMORY`: the static libomp formats a message about the failure, which allocates again (`__kmp_msg_format` and `__kmp_str_buf_detach` call each other until the stack overflows), or during its initialization waits for the lock of its message catalog that it already holds. A failed allocation of a library returns `TT_STATUS_OUT_OF_MEMORY`, also inside a parallel region
- IQ-TREE: when SPRNG fails to allocate its random stream (`init_rng()` returns `NULL`), `init_random()` keeps the null stream, and the next random draw or the cleanup of the call dereferences it, which ends the program instead of returning `TT_STATUS_OUT_OF_MEMORY`. A fix checks the stream after `init_random()` and returns the status
- IQ-TREE archives: `share/doc` lacks the disclaimer of `sprng/lcg64.c` and the additional terms in the header of `lbfgsb/lbfgsb_new.cpp`, which apply to the linked program. A fix adds both texts to the installed notices before the next release of IQ-TREE archives
- FastTree: the stop flag `ftStop` of `patches/fasttree/0006-parallel-region-errors.patch` is a `volatile int` that threads write inside the critical section `FastTreeStop` but read outside it, which is a data race when one thread stops the call (an error or a cancellation) while others run. A fix reads and writes the flag with atomic operations and keeps the first error
- FastTree and VeryFastTree: a sequence name with a space, a control character, or one of `( ) [ ] : ; , ' "` returns `TT_STATUS_INVALID_INPUT`, because the names go into the Newick result unquoted. A caller with such names passes its own identifiers and maps the result back
- FastTree: the shim trims the returned tree and then reads its last character without checking that the trimmed text is non-empty (`shim/fasttree/tt_fasttree.cpp`), so a result of only whitespace reads past the end of an empty string. A fix checks the trimmed text and returns `TT_STATUS_INTERNAL`
- FastTree: the library patches take the critical section `FastTreeBlocks` on every allocation and free (`patches/fasttree/0004-library-free-on-error.patch`), and `REGION_TRY` calls `setjmp` in every iteration of a parallel loop (`patches/fasttree/0006-parallel-region-errors.patch`). Their cost against upstream FastTree on large alignments with several threads is not measured
- VeryFastTree with several threads: only the thread of the call asks `is_cancelled`, and it waits at the end of each parallel pass over subtrees until the slowest thread ends, so the time between two questions grows with the subtree work of the other threads (3.6 to 5.7 s with 4 threads on 2,000 sequences under load)
- RAxML-NG and RAxML 8: the time from a cancel to the return of the call has no measured bound, and the cancel points of RAxML-NG are coarser than the rule of `tt_build.h` (see [RAxML-NG](#raxml-ng))
- Checks: the consumer checks cover alignments of 24 sequences and 1,200 short sequences of 240 sites, one request seed, and 4 threads; the threaded IQ-TREE and FastTree checks leave out the large case and the same-tree check, the aarch64 Linux (glibc and musl) checks of RAxML-NG and RAxML 8 leave out the large case, and the `qemu-x86_64 -cpu Nehalem` baseline check of RAxML 8 leaves out the large case (native x86_64 Linux runs it with `-f d -i 5`). No check compares the trees of the archives with those of the upstream programs, or makes an allocation or a thread start fail inside a call. The checks show the interface on these inputs, not accuracy, scaling, long or divergent alignments, alignments of identical or empty sequences, or browser memory limits

## Building and releasing

```bash
export RELEASE_VERSION=1-2026-12-10_12-00-00
CROSS_TARGET=x86_64-unknown-linux-gnu ./build
CROSS_TARGET=x86_64-unknown-linux-gnu ./build 'VARIANTS=omp ./scripts/main'
CROSS_TARGET=x86_64-unknown-linux-gnu ./build 'LIBRARIES="raxmlng raxml8 veryfasttree" ./scripts/main'
CROSS_TARGET=aarch64-apple-darwin ./build
CROSS_TARGET=wasm32-unknown-emscripten ./build
CROSS_TARGET=wasm32-unknown-emscripten ./build 'VARIANTS="mt mt-omp" ./scripts/main'

# Check, then publish the archives of the release, or add the ones that it lacks
./scripts/release --dry-run "${RELEASE_VERSION}"
./scripts/release "${RELEASE_VERSION}"
```

- Every target builds in its own image (`dev/<target>.dockerfile`) into the release folder `.out/<release version>/`. Without `RELEASE_VERSION`, a build takes `<interface version>-<build time>` and starts a new release
- `./build` passes `CROSS_TARGET` and `RELEASE_VERSION` into the image and runs its argument there, by default `./scripts/main`. `LIBRARIES` (default: all six libraries) and `VARIANTS` (default: every variant of the target) go into that command, as in the examples, because `./build` does not pass them into the image. `LIBRARIES` takes the library names separated by spaces
- A build that finds the runtime archive of its module in the release folder links its libraries against that archive and packages none, after it checks that the archive holds the zlib of `pins/zlib.yaml` and the runtime libraries of the image byte for byte. The consumer check of a library other than CMAPLE links the CMAPLE archive of the release folder when the build makes none. To add archives to a published release on another host, first download the runtime and CMAPLE archives of the release into the release folder (`gh release download phylo-<release version> --repo binarylandia/build_phylo --pattern 'phylo-runtime-*' --pattern 'cmaple-static-*' --dir .out/<release version>`)
- The base images are pinned by digest, and every download by sha256: the sources of `pins/*.yaml`, and the toolchains, the libomp of staticbourg, Node, Bun, and yq of the build images. `scripts/check-downloads` fails for a file that downloads without such a check. The Debian packages of the images come from the Debian mirrors, signed by the Debian archive keys, and are not pinned
- `share/gcc/` holds the license of the GCC runtime libraries (GPL-3.0 with the GCC Runtime Library Exception 3.1) from the `releases/gcc-16.2.0` tag of GCC, which the runtime archives carry for `libstdc++.a`
- `share/winpthread/` holds the license of winpthreads (`mingw-w64-libraries/winpthreads/COPYING` of mingw-w64 14.0.0, the version of both Windows toolchains), which the Windows runtime archives carry for `libwinpthread.a`
- Archives list their files in sorted order with one owner and the commit time, so the same files give the same archive
- `scripts/release` publishes only archives of builds without uncommitted changes, of commits that a branch of origin has. A build counts every untracked file of the checkout that `.gitignore` does not hide as a change, so build logs go into an ignored folder such as `tmp/`. The script adds the archives that the release lacks and stops before any upload when the release holds an archive with other content. A new release stays a draft until it holds every archive of the folder, and the uploads go in paced batches, because GitHub refuses a burst of uploads; a failed run resumes when it runs again
- GitHub shows the sha256 of every archive. Each archive holds its build record as `share/build_phylo/build.json`, and the release folder a copy as `<archive name>.json`: target, variant, kind, release version and tag, interface version, pkg-config module and version, the archives of the release that a library archive requires (`requires`), compiler and flags, the toolchains of native archives, the Emscripten version of WebAssembly archives; for a library archive the library, its version, upstream commit, source archive and sha256, license, patches, the header libraries that it compiles (`compiled_sources`), whether it uses OpenMP (`openmp`), its threading description (`threads`), the OpenMP runtime that it links (`openmp_runtime`), and its run-time CPU dispatch (`cpu_dispatch`); for a runtime archive each library with its version, source, and sha256; the files of the archive, the build image file and its sha256, the build commit, and the build time

### Build caches

The builds keep their caches in `.cache/` of the main checkout, which all worktrees of the clone share: the verified downloads of `pins/*.yaml` (`container/sources/`, files named after their sha256) and ccache of each build image. Any cache folder can be deleted; the next build is then only slower. `CACHE_ROOT_COMMAND` names a program that prints another cache folder for a checkout path (see `dev/lib/cache.sh`).

## License

The archives contain GPL and AGPL code; the license of a program depends on the archives that it links:

- CMAPLE, FastTree, and RAxML 8 are GPL-2.0-or-later (FastTree includes code of PhyML and Tree-Puzzle under the GPL; RAxML 8 ships the GPL-3.0 text as its license file). A program that links only these archives is distributable under GPL-2.0-or-later
- VeryFastTree is GPL-3.0-only. A program that links its archives without IQ-TREE and RAxML-NG is distributable under GPL-3.0-only
- IQ-TREE compiles GPL-3.0-or-later files and `lbfgsb/lbfgsb_new.cpp`, which is GPL-3.0-only with the additional terms of its header (clause 7 of the GPL). A program that links the IQ-TREE archives without RAxML-NG is distributable under GPL-3.0-only with those terms
- RAxML-NG, coraxlib, and EBG are AGPL-3.0-or-later, and CPythia is GPL-3.0-only. A program that links the RAxML-NG archives is distributable under the AGPL-3.0: section 13 of the GPL-3.0 permits the combination of its GPL-3.0 parts (CPythia, and the IQ-TREE and VeryFastTree archives where the program links them) with the AGPL-3.0 code, each part keeps its license, and section 13 of the AGPL-3.0 applies to the whole program. The archives hold a modified RAxML-NG, so a program that links them must offer its Corresponding Source to every user who interacts with it remotely through a computer network (section 13 of the AGPL-3.0)

The archives carry the license texts of their bundled code (see [Archives](#archives)): the CMAPLE archives the SIMDe headers (MIT); the IQ-TREE archives yaml-cpp (MIT), the Eigen headers (MPL-2.0), and the Boost headers (Boost Software License), and contain SPRNG (`sprng/`), whose only terms are the disclaimer of NCSA in the header of `sprng/lcg64.c`; the VeryFastTree archives CLI11 (BSD-3-Clause), Boost.Align and Boost.Core (Boost Software License), robin-map (MIT), and xxHash (BSD-2-Clause); the RAxML-NG archives L-BFGS-B of coraxlib (BSD-3-Clause), `sse2neon.h` (MIT), and the random number generator of coraxlib, which comes from the GNU C Library (LGPL-2.1-or-later, `share/doc/raxmlng/glibc/COPYING.LIB`) with a BSD-3-Clause notice of the University of California; the RAxML 8 archives `sse2neon.h` (MIT).
