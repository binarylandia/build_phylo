/*
 * The C interface of the tree builder archives of build_phylo.
 *
 * Each library archive (CMAPLE, IQ-TREE, FastTree) exports the two functions
 * of its library below, tt_<lib>_build() and tt_<lib>_free_result(). A shim in
 * the archive calls the library, catches every C++ exception, and reports it as
 * a status, so no exception crosses this interface.
 *
 * Each library has two variants with the same functions; a program links one:
 *   single-threaded  libtt_<lib>.a, pkg-config module tt_<lib>: runs with 1
 *                    thread, on every target
 *   OpenMP           libtt_<lib>_omp.a, pkg-config module tt_<lib>_omp: runs
 *                    with the thread count of the request, on Linux, macOS,
 *                    and WebAssembly modules with threads (not on Windows, and
 *                    not for every library: the build record field
 *                    openmp_unavailable names the reason), and links an
 *                    OpenMP runtime: LLVM libomp on Linux and macOS
 *                    (pkg-config module openmp), the libopenmp of Emscripten
 *                    on WebAssembly (-fopenmp at the link)
 * The archive names mark the OpenMP variant with "-omp"; "-mt" marks the
 * archives of WebAssembly modules with threads, of both variants.
 *
 * A consumer links the archives of exactly one build_phylo release: the
 * pkg-config files of an archive carry the release as their version, and this
 * header is the contract of that release.
 *
 * Encoding
 *   - A sequence is a byte string of IUPAC nucleotide codes and "-"; all
 *     sequences of a request have one length
 *   - A name is a UTF-8 byte string without spaces, control characters, and the
 *     characters ( ) [ ] : ; , ' "; the names of a request are distinct
 *   - Strings are a pointer and a length (tt_str), never NUL-terminated
 *
 * Lifetimes
 *   - The request, its buffers, its callbacks, and ctx are valid only during
 *     the call of tt_<lib>_build()
 *   - The buffers of a result belong to the archive and are valid until
 *     tt_<lib>_free_result(), which frees them after every status
 *
 * Calls
 *   - The libraries keep global state, share the C++ standard streams and the
 *     OpenMP runtime. The consumer runs one call into any build_phylo archive
 *     at a time, for all libraries together. A call of a function while another
 *     call of the same library runs returns TT_STATUS_INTERNAL
 *   - During a call, the archive sends everything that the library writes to
 *     the C++ standard streams to the log callback, so nothing reaches the
 *     stdout and stderr of the process
 *   - The archive calls the callbacks one at a time, from the thread of the
 *     call or, for the log callback, from any thread of the library
 *   - The same request with 1 thread gives the same tree. With more threads,
 *     CMAPLE gives the same tree for the same thread count, and IQ-TREE and
 *     FastTree can give another tree on each call
 */
#ifndef TT_BUILD_H
#define TT_BUILD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The version of this interface, the start of the version of each build_phylo
 * release (phylo-<interface version>-<release time>). */
#define TT_BUILD_INTERFACE_VERSION 1

/* The result of a call. */
typedef int32_t tt_status;
enum {
  /* The library built a tree */
  TT_STATUS_OK = 0,
  /* The sequences or names break the encoding above, or the library rejects
   * them */
  TT_STATUS_INVALID_INPUT = 1,
  /* The model, the options, or the thread count are not valid for the
   * library */
  TT_STATUS_INVALID_PARAMETERS = 2,
  /* is_cancelled returned a value other than 0 */
  TT_STATUS_CANCELLED = 3,
  /* An allocation failed (std::bad_alloc, or a failed malloc in a patched C
   * library); the message names no size */
  TT_STATUS_OUT_OF_MEMORY = 4,
  /* Any other failure of the library or the archive */
  TT_STATUS_INTERNAL = 5
};

/* The level of a log message. */
typedef int32_t tt_log_level;
enum {
  TT_LOG_ERROR = 0,
  TT_LOG_WARNING = 1,
  TT_LOG_INFO = 2,
  TT_LOG_DEBUG = 3
};

/* A byte string: a pointer to len bytes. ptr may be NULL when len is 0. */
typedef struct tt_str {
  const char *ptr;
  size_t len;
} tt_str;

/* Write a log message: one line without its line end, msg is not
 * NUL-terminated. */
typedef void (*tt_log_fn)(void *ctx, tt_log_level level, const char *msg, size_t len);

/* Report the fraction of the work done, from 0 to 1, never decreasing within
 * a call. */
typedef void (*tt_progress_fn)(void *ctx, double fraction);

/* Return a value other than 0 to stop the call with TT_STATUS_CANCELLED. The
 * library asks at least once per placed sequence and per node of each tree
 * traversal of its search. */
typedef int32_t (*tt_is_cancelled_fn)(void *ctx);

/* The input of a tree build. */
typedef struct tt_build_request {
  /* The alignment: num_sequences names and sequences, in the same order */
  size_t num_sequences;
  const tt_str *names;
  const tt_str *sequences;
  /* The model:
   *   CMAPLE    a DNA model name: JC, GTR, or UNREST
   *   IQ-TREE   a DNA model name (JC, F81, K2P, HKY, TNe, TN, K3P, K3Pu,
   *             TPM2, TPM2u, TPM3, TPM3u, TIMe, TIM, TIM2e, TIM2, TIM3e, TIM3,
   *             TVMe, TVM, SYM, GTR), then in this order the optional +F, +I,
   *             and +G<n> or +R<n> with n >= 2, such as GTR+F+I+G4
   *   FastTree  empty: the options select the model */
  tt_str model;
  /* The options:
   *   CMAPLE    none
   *   IQ-TREE   the tokens -ninit <count>, -n <count>, --epsilon <decimal
   *             number above 0 and up to 1>, and --polytomy, each option at
   *             most once; any other token returns
   *             TT_STATUS_INVALID_PARAMETERS
   *   FastTree  -nt (required), and the tokens -nosupport, -gtr, -cat <count
   *             from 1 to 1000> or -nocat, and -gamma, each option at most
   *             once; any other token returns TT_STATUS_INVALID_PARAMETERS.
   *             FastTree reads the letters of the sequences in upper case and
   *             rejects a letter that is no IUPAC nucleotide code
   *             (ACGTURYSWKMBDHVN) with TT_STATUS_INVALID_INPUT */
  size_t num_options;
  const tt_str *options;
  /* The seed of every random choice of the library. IQ-TREE takes seeds below
   * 2^31 and FastTree seeds below 2^30: a larger seed returns
   * TT_STATUS_INVALID_PARAMETERS. */
  uint64_t seed;
  /* The number of threads, at least 1. The single-threaded archives accept
   * only 1; the OpenMP archives accept 1 to the CPU cores that the OpenMP
   * runtime detects. A tree can depend on the thread count. */
  uint32_t num_threads;
  /* The callbacks, each may be NULL, and the context passed to each call */
  void *ctx;
  tt_log_fn log;
  tt_progress_fn progress;
  tt_is_cancelled_fn is_cancelled;
} tt_build_request;

/* The output of a tree build. tt_<lib>_build() sets every field, also on
 * failure. */
typedef struct tt_build_result {
  /* The tree in Newick format, with the names of the request, on
   * TT_STATUS_OK; empty otherwise */
  tt_str newick;
  /* The library name and version, with ", OpenMP" for the OpenMP variant,
   * for example "CMAPLE 2.0.0 (6942674)" or "CMAPLE 2.0.0 (6942674, OpenMP)" */
  tt_str version;
  /* The error message on failure; empty on TT_STATUS_OK */
  tt_str message;
  /* The buffers of the result, owned by the archive */
  void *internal;
} tt_build_result;

/* Build a tree. Returns the status, which result->message explains on
 * failure. request and result must not be NULL. */
tt_status tt_cmaple_build(const tt_build_request *request, tt_build_result *result);
tt_status tt_iqtree_build(const tt_build_request *request, tt_build_result *result);
tt_status tt_fasttree_build(const tt_build_request *request, tt_build_result *result);

/* Free the buffers of a result and set its fields to empty. A result that is
 * already empty is left as it is. */
void tt_cmaple_free_result(tt_build_result *result);
void tt_iqtree_free_result(tt_build_result *result);
void tt_fasttree_free_result(tt_build_result *result);

#ifdef __cplusplus
}
#endif

#endif /* TT_BUILD_H */
