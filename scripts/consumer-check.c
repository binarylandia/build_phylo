// A program that links a library archive of build_phylo and the runtime archive
// of its target as a consumer does, and checks the contract of tt_build.h in one
// process:
//
//   - a request builds a tree with every name of the alignment
//   - a sequence with a letter that the library rejects returns
//     TT_STATUS_INVALID_INPUT with the library's message, which the library
//     raises as a C++ exception inside the archive
//   - sequences of unequal length, bad names, a bad model, and a bad thread
//     count return TT_STATUS_INVALID_INPUT or TT_STATUS_INVALID_PARAMETERS
//   - the first request again returns a byte-identical tree, so a call leaves no
//     state behind
//   - a cancel during the search and a cancel at the first question return
//     TT_STATUS_CANCELLED, and the first request still gives the same tree after
//   - the log callback receives the output of the library, the progress grows
//     to 1, and the library asks is_cancelled
//   - with several threads per request (TT_CHECK_LARGE): an alignment large
//     enough for the parallel placement of CMAPLE gives the same tree twice,
//     with the options TT_CHECK_LARGE_OPTIONS where the library has them; these
//     options also give the same tree twice on the small alignment, with the
//     thread count of every request; --skip-large omits the large alignment
//   - with TT_CHECK_JOINT_CMAPLE: the CMAPLE archive of the same variant, linked
//     into the same program, builds a tree after the checks
//
// It writes nothing to stdout and stderr when every check passes, so the caller
// can check that the library wrote nothing there either. It prints each failed
// check to stderr and exits with 1.
//
// The library comes from macros (defaults for CMAPLE): TT_CHECK_BUILD and
// TT_CHECK_FREE name its functions, TT_CHECK_MODEL a model it accepts,
// TT_CHECK_BAD_MODEL one it rejects, TT_CHECK_REJECTED_LETTER a letter that it
// rejects with a message that contains TT_CHECK_REJECTED_MESSAGE, and
// TT_CHECK_VERSION_PREFIX the start of its version, TT_CHECK_OPTIONS the option
// tokens of every request (tt_str initializers), and TT_CHECK_REJECTED_OPTION an
// option that it rejects. TT_CHECK_REJECTED_FULL_MESSAGE,
// TT_CHECK_BAD_MODEL_MESSAGE, and TT_CHECK_REJECTED_OPTION_MESSAGE give the
// whole message of these failures, and TT_CHECK_FEW_SEQUENCES_MESSAGE the whole
// message of an alignment of 3 sequences, which the library rejects with
// TT_STATUS_INVALID_INPUT. TT_CHECK_FILE_MODEL is a model whose parameters name
// the file TT_CHECK_MODEL_FILE, which the check writes with the valid values
// TT_CHECK_MODEL_FILE_TEXT for the request and removes after it: a library
// that reads no file rejects the model with TT_STATUS_INVALID_PARAMETERS.
// TT_CHECK_INVALID_MODELS lists more models (tt_str initializers) that the
// library rejects with TT_STATUS_INVALID_PARAMETERS.
// Every request asks for
// TT_CHECK_NUM_THREADS threads (default 1). A single-threaded archive must
// reject 2 threads, and an OpenMP archive (TT_CHECK_NUM_THREADS above 1) a
// count above the CPU cores. TT_CHECK_SAME_TREE=0 accepts a different valid
// tree for the same request, for a library whose threads change its result.
// With TT_CHECK_SECOND_THREAD, the checks run again on a second thread.
// TT_CHECK_PRECISION_OPTIONS names the option tokens of a request in single
// precision, for a library whose TT_CHECK_OPTIONS ask for double precision:
// the checks then run a single, a double, and a single precision request in
// one process, the two single precision requests must give the same tree and
// the double precision request the first tree, and only the double precision
// request may log a line that contains TT_CHECK_PRECISION_LINE.
// TT_CHECK_NAME_LIMIT gives the longest name in bytes that the library takes:
// a name of that length must reach the tree, and a name one byte longer
// returns TT_STATUS_INVALID_INPUT with the whole message
// TT_CHECK_NAME_LIMIT_MESSAGE (for the third sequence). With
// TT_CHECK_CALLER_STATE, a successful, a failing, and a cancelled request run
// with the getopt() variables and, on x86 (MXCSR and x87 control word) and
// aarch64 (FPCR), nondefault floating-point control bits set, and must leave
// them as set; the successful request must give the first tree. With
// TT_CHECK_CALLER_STATE_OPTIONS and TT_CHECK_CALLER_STATE_BAD_OPTIONS, a
// request with numeric options and an option-rejected request also run under
// that caller state.

#include <tt_build.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef TT_CHECK_SECOND_THREAD
#include <pthread.h>
#endif

#ifdef TT_CHECK_CALLER_STATE
#include <getopt.h>
#if defined(__x86_64__) || defined(__i386__)
#define TT_CHECK_X86_FP 1
#include <xmmintrin.h>
#elif defined(__aarch64__)
#define TT_CHECK_AARCH64_FP 1
#endif
#endif

#ifndef TT_CHECK_BUILD
#define TT_CHECK_BUILD tt_cmaple_build
#define TT_CHECK_FREE tt_cmaple_free_result
#define TT_CHECK_MODEL "GTR"
#define TT_CHECK_BAD_MODEL "HKY"
#define TT_CHECK_REJECTED_LETTER 'J'
#define TT_CHECK_REJECTED_MESSAGE "Unrecognized character"
#define TT_CHECK_VERSION_PREFIX "CMAPLE "
#endif

#ifndef TT_CHECK_NUM_THREADS
#define TT_CHECK_NUM_THREADS 1
#endif

#ifndef TT_CHECK_SAME_TREE
#define TT_CHECK_SAME_TREE 1
#endif

#ifndef TT_CHECK_LARGE
#define TT_CHECK_LARGE (TT_CHECK_NUM_THREADS > 1)
#endif

#ifndef TT_CHECK_REJECTED_FULL_MESSAGE
#define TT_CHECK_REJECTED_FULL_MESSAGE NULL
#endif
#ifndef TT_CHECK_BAD_MODEL_MESSAGE
#define TT_CHECK_BAD_MODEL_MESSAGE NULL
#endif
#ifndef TT_CHECK_REJECTED_OPTION_MESSAGE
#define TT_CHECK_REJECTED_OPTION_MESSAGE NULL
#endif

// A thread count that the archive rejects: 2 for a single-threaded archive,
// else a count above the CPU cores of any machine.
#if TT_CHECK_NUM_THREADS > 1
#define TT_CHECK_REJECTED_THREADS (1u << 20)
#else
#define TT_CHECK_REJECTED_THREADS 2u
#endif

// The alignment of most checks, and the large alignment, whose sequences after
// the first 1000 CMAPLE places in parallel.
enum { kSequences = 24, kLargeSequences = 1200, kSites = 240, kNameSize = 8 };

static int failures = 0;

#define CHECK(where, condition, ...)                     \
  do {                                                   \
    if (!(condition)) {                                  \
      fprintf(stderr, "FAIL %s: ", (where));             \
      fprintf(stderr, __VA_ARGS__);                      \
      fprintf(stderr, " (%s:%d)\n", __FILE__, __LINE__); \
      failures++;                                        \
    }                                                    \
  } while (0)

// The alignment of a request, which a check may change.
typedef struct alignment {
  int count;
  char (*names)[kNameSize];
  char (*sequences)[kSites];
  tt_str *name_strs;
  tt_str *sequence_strs;
} alignment;

// What the callbacks saw during one call.
typedef struct probe {
  long log_lines;
  long bad_log_lines;
  long progress_calls;
  double last_progress;
  bool progress_decreased;
  bool progress_out_of_range;
  long cancel_questions;
  // is_cancelled returns 1 from this question on (counted from 1); 0: never
  long cancel_at;
  // the log lines that contain log_part, when it is not NULL
  const char *log_part;
  long log_part_lines;
} probe;

static uint32_t next_random(uint32_t *state) {
  *state = *state * 1664525u + 1013904223u;
  return *state >> 8;
}

// Allocate an alignment of count sequences, or exit when memory runs out.
static alignment *alloc_alignment(int count) {
  alignment *aln = calloc(1, sizeof(alignment));
  if (aln != NULL) {
    aln->count = count;
    aln->names = calloc((size_t)count, sizeof(*aln->names));
    aln->sequences = calloc((size_t)count, sizeof(*aln->sequences));
    aln->name_strs = calloc((size_t)count, sizeof(tt_str));
    aln->sequence_strs = calloc((size_t)count, sizeof(tt_str));
  }
  if (aln == NULL || aln->names == NULL || aln->sequences == NULL || aln->name_strs == NULL ||
      aln->sequence_strs == NULL) {
    fprintf(stderr, "FAIL: cannot allocate an alignment of %d sequences\n", count);
    exit(1);
  }
  return aln;
}

static void free_alignment(alignment *aln) {
  free(aln->names);
  free(aln->sequences);
  free(aln->name_strs);
  free(aln->sequence_strs);
  free(aln);
}

// Point the strings of an alignment at its names and sequences.
static void point_strings(alignment *aln) {
  for (int i = 0; i < aln->count; i++) {
    aln->name_strs[i] = (tt_str){aln->names[i], strlen(aln->names[i])};
    aln->sequence_strs[i] = (tt_str){aln->sequences[i], kSites};
  }
}

// Make an alignment of count sequences that evolves along a random tree: each
// sequence copies an earlier one and mutates a few of its sites. Some sites
// hold a gap or an ambiguous code.
static alignment *make_alignment(int count) {
  static const char bases[] = "ACGT";
  alignment *aln = alloc_alignment(count);
  uint32_t state = 12345;
  for (int s = 0; s < kSites; s++) {
    aln->sequences[0][s] = bases[next_random(&state) % 4];
  }
  for (int i = 1; i < count; i++) {
    const int parent = (int)(next_random(&state) % (uint32_t)i);
    memcpy(aln->sequences[i], aln->sequences[parent], kSites);
    for (int k = 0; k < 4; k++) {
      const int site = (int)(next_random(&state) % kSites);
      aln->sequences[i][site] = bases[next_random(&state) % 4];
    }
  }
  aln->sequences[5][10] = '-';
  aln->sequences[7][20] = 'N';
  aln->sequences[9][30] = 'R';
  for (int i = 0; i < count; i++) {
    snprintf(aln->names[i], kNameSize, "s%d", i);
  }
  point_strings(aln);
  return aln;
}

// Copy an alignment, with its strings pointing into the copy.
static alignment *copy_alignment(const alignment *src) {
  alignment *dst = alloc_alignment(src->count);
  memcpy(dst->names, src->names, (size_t)src->count * sizeof(*src->names));
  memcpy(dst->sequences, src->sequences, (size_t)src->count * sizeof(*src->sequences));
  point_strings(dst);
  return dst;
}

// Succeed when the text holds the part, which is not empty.
static bool contains(const char *text, size_t len, const char *part) {
  const size_t n = strlen(part);
  for (size_t i = 0; text != NULL && i + n <= len; i++) {
    if (memcmp(text + i, part, n) == 0) {
      return true;
    }
  }
  return false;
}

static void on_log(void *ctx, tt_log_level level, const char *msg, size_t len) {
  probe *p = ctx;
  p->log_lines++;
  if (p->log_part != NULL && contains(msg, len, p->log_part)) {
    p->log_part_lines++;
  }
  if (level < TT_LOG_ERROR || level > TT_LOG_DEBUG || (msg == NULL && len != 0) || (len != 0 && memchr(msg, '\n', len) != NULL)) {
    p->bad_log_lines++;
  }
}

static void on_progress(void *ctx, double fraction) {
  probe *p = ctx;
  if (fraction < 0 || fraction > 1) {
    p->progress_out_of_range = true;
  }
  if (p->progress_calls > 0 && fraction < p->last_progress) {
    p->progress_decreased = true;
  }
  p->progress_calls++;
  p->last_progress = fraction;
}

static int32_t on_is_cancelled(void *ctx) {
  probe *p = ctx;
  p->cancel_questions++;
  return p->cancel_at > 0 && p->cancel_questions >= p->cancel_at;
}

#ifdef TT_CHECK_OPTIONS
static const tt_str kOptions[] = {TT_CHECK_OPTIONS};
#define TT_CHECK_NUM_OPTIONS (sizeof(kOptions) / sizeof(kOptions[0]))
#define TT_CHECK_OPTION_LIST kOptions
#else
#define TT_CHECK_NUM_OPTIONS 0
#define TT_CHECK_OPTION_LIST NULL
#endif

static tt_build_request make_request(const alignment *aln, probe *p) {
  return (tt_build_request){
      .num_sequences = (size_t)aln->count,
      .names = aln->name_strs,
      .sequences = aln->sequence_strs,
      .model = {TT_CHECK_MODEL, strlen(TT_CHECK_MODEL)},
      .num_options = TT_CHECK_NUM_OPTIONS,
      .options = TT_CHECK_OPTION_LIST,
      .seed = 42,
      .num_threads = TT_CHECK_NUM_THREADS,
      .ctx = p,
      .log = on_log,
      .progress = on_progress,
      .is_cancelled = on_is_cancelled,
  };
}

static bool starts_with(tt_str text, const char *prefix) {
  const size_t n = strlen(prefix);
  return text.len >= n && memcmp(text.ptr, prefix, n) == 0;
}

static bool is_empty(tt_str text) { return text.len == 0; }

// Succeed when the Newick string has a leaf with the name: the name after "("
// or ",", followed by ":", "," or ")".
static bool has_leaf(tt_str newick, const char *name) {
  const size_t n = strlen(name);
  for (size_t i = 1; i + n < newick.len; i++) {
    const char before = newick.ptr[i - 1];
    const char after = newick.ptr[i + n];
    if ((before == '(' || before == ',') && memcmp(newick.ptr + i, name, n) == 0 &&
        (after == ':' || after == ',' || after == ')')) {
      return true;
    }
  }
  return false;
}

// Run one request, check the fields that every result has, and return its
// status. On success, copy the tree into *newick (malloc), when newick is not
// NULL.
static tt_status run(const char *where, const tt_build_request *request, probe *p, char **newick, size_t *newick_len,
                     char *message, size_t message_size) {
  tt_build_result result;
  memset(&result, 0xAB, sizeof(result));
  const tt_status status = TT_CHECK_BUILD(request, &result);
  CHECK(where, starts_with(result.version, TT_CHECK_VERSION_PREFIX), "version \"%.*s\" does not start with \"%s\"",
        (int)result.version.len, result.version.ptr, TT_CHECK_VERSION_PREFIX);
  if (status == TT_STATUS_OK) {
    CHECK(where, is_empty(result.message), "a message on success: %.*s", (int)result.message.len, result.message.ptr);
    CHECK(where, result.newick.len > 0 && result.newick.ptr[result.newick.len - 1] == ';',
          "the tree does not end with ';'");
    if (newick != NULL) {
      *newick = malloc(result.newick.len);
      memcpy(*newick, result.newick.ptr, result.newick.len);
      *newick_len = result.newick.len;
    }
  } else {
    CHECK(where, is_empty(result.newick), "a tree with status %d", (int)status);
    CHECK(where, result.message.len > 0, "no message with status %d", (int)status);
  }
  if (message != NULL) {
    snprintf(message, message_size, "%.*s", (int)result.message.len, result.message.ptr);
  }
  if (p != NULL) {
    CHECK(where, p->bad_log_lines == 0, "%ld log lines with a bad level, pointer, or line end", p->bad_log_lines);
    CHECK(where, !p->progress_decreased && !p->progress_out_of_range, "the progress decreased or left [0, 1]");
  }
  TT_CHECK_FREE(&result);
  CHECK(where, result.newick.len == 0 && result.version.len == 0 && result.message.len == 0 && result.internal == NULL,
        "free_result left buffers in the result");
  TT_CHECK_FREE(&result);
  return status;
}

// Run a request that fails with the expected status, and check its message:
// that it contains part, when part is not NULL, and that it is whole, when
// whole is not NULL.
static void expect_status(const char *where, const tt_build_request *request, tt_status expected, const char *part,
                          const char *whole) {
  probe p = {0};
  tt_build_request with_probe = *request;
  with_probe.ctx = &p;
  char message[2048];
  const tt_status status = run(where, &with_probe, &p, NULL, NULL, message, sizeof(message));
  CHECK(where, status == expected, "status %d, expected %d: %s", (int)status, (int)expected, message);
  if (part != NULL) {
    CHECK(where, strstr(message, part) != NULL, "message \"%s\" does not contain \"%s\"", message, part);
  }
  if (whole != NULL) {
    CHECK(where, strcmp(message, whole) == 0, "message \"%s\", expected \"%s\"", message, whole);
  }
}

// Build the tree of the alignment, with the options of every request or the
// given ones, and check it against the first tree, when one is given. Count
// the log lines that contain log_part into *log_part_lines, when log_part is
// not NULL. Returns the number of is_cancelled questions.
static long expect_tree_logging(const char *where, const alignment *aln, const tt_str *options, size_t num_options,
                                char **first, size_t *first_len, const char *log_part, long *log_part_lines) {
  probe p = {.log_part = log_part};
  tt_build_request request = make_request(aln, &p);
  if (options != NULL) {
    request.options = options;
    request.num_options = num_options;
  }
  char *newick = NULL;
  size_t newick_len = 0;
  char message[2048];
  const tt_status status = run(where, &request, &p, &newick, &newick_len, message, sizeof(message));
  if (log_part != NULL) {
    *log_part_lines = p.log_part_lines;
  }
  CHECK(where, status == TT_STATUS_OK, "status %d: %s", (int)status, message);
  if (status != TT_STATUS_OK) {
    return 0;
  }
  const tt_str tree = {newick, newick_len};
  for (int i = 0; i < aln->count; i++) {
    CHECK(where, has_leaf(tree, aln->names[i]), "the tree has no leaf %s", aln->names[i]);
  }
  CHECK(where, p.log_lines > 0, "the log callback received nothing");
  CHECK(where, p.progress_calls > 0 && p.last_progress == 1.0, "the progress ended at %g after %ld calls",
        p.last_progress, p.progress_calls);
  CHECK(where, p.cancel_questions > 0, "the library never asked is_cancelled");
  if (*first == NULL) {
    *first = newick;
    *first_len = newick_len;
  } else {
    CHECK(where, !TT_CHECK_SAME_TREE || (newick_len == *first_len && memcmp(newick, *first, newick_len) == 0),
          "the tree differs from the first tree:\n  %.*s\n  %.*s", (int)*first_len, *first, (int)newick_len, newick);
    free(newick);
  }
  return p.cancel_questions;
}

static long expect_tree_with(const char *where, const alignment *aln, const tt_str *options, size_t num_options,
                             char **first, size_t *first_len) {
  return expect_tree_logging(where, aln, options, num_options, first, first_len, NULL, NULL);
}

static long expect_tree(const char *where, const alignment *aln, char **first, size_t *first_len) {
  return expect_tree_with(where, aln, NULL, 0, first, first_len);
}

static void expect_cancel(const char *where, const alignment *aln, long cancel_at) {
  probe p = {.cancel_at = cancel_at};
  const tt_build_request request = make_request(aln, &p);
  char message[2048];
  const tt_status status = run(where, &request, &p, NULL, NULL, message, sizeof(message));
  CHECK(where, status == TT_STATUS_CANCELLED, "status %d, expected %d (cancel at question %ld): %s", (int)status,
        (int)TT_STATUS_CANCELLED, cancel_at, message);
  CHECK(where, p.cancel_questions == cancel_at, "%ld questions after the cancel at question %ld", p.cancel_questions,
        cancel_at);
}

#ifdef TT_CHECK_CALLER_STATE
// The caller state of the requests of expect_caller_state(): getopt() variables
// other than their defaults and nondefault floating-point control on x86
// (MXCSR with round toward zero, denormals are zero, and all exceptions masked,
// plus x87 round toward zero) and aarch64 (FPCR with round toward zero and
// flush to zero).
static char caller_optarg[] = "caller";
#ifdef TT_CHECK_X86_FP
enum { kCallerMxcsr = 0x7FC0, kMxcsrControlBits = 0xFFC0, kX87RoundTowardZero = 0x0C00 };
static unsigned int saved_mxcsr;
static uint16_t saved_x87_cw;
static uint16_t caller_x87_cw;
#elif defined(TT_CHECK_AARCH64_FP)
static const uint64_t kFpcrTestMask = (3ULL << 22) | (1ULL << 24);
static const uint64_t kCallerFpcrBits = (3ULL << 22) | (1ULL << 24);
static uint64_t saved_fpcr;
#endif

static void set_caller_state(void) {
  optind = 3;
  opterr = 5;
  optopt = 'q';
  optarg = caller_optarg;
#ifdef TT_CHECK_X86_FP
  saved_mxcsr = _mm_getcsr();
  _mm_setcsr(kCallerMxcsr);
  __asm__ __volatile__("fnstcw %0" : "=m"(saved_x87_cw));
  caller_x87_cw = (uint16_t)(saved_x87_cw | kX87RoundTowardZero);
  __asm__ __volatile__("fldcw %0" : : "m"(caller_x87_cw));
#elif defined(TT_CHECK_AARCH64_FP)
  __asm__ __volatile__("mrs %0, fpcr" : "=r"(saved_fpcr));
  const uint64_t caller_fpcr = (saved_fpcr & ~kFpcrTestMask) | kCallerFpcrBits;
  __asm__ __volatile__("msr fpcr, %0" : : "r"(caller_fpcr));
#endif
}

// Check the caller state after a request, and restore the FP state of the check.
static void check_caller_state(const char *where) {
#ifdef TT_CHECK_X86_FP
  const unsigned int mxcsr = _mm_getcsr();
  uint16_t x87_cw = 0;
  __asm__ __volatile__("fnstcw %0" : "=m"(x87_cw));
  __asm__ __volatile__("fldcw %0" : : "m"(saved_x87_cw));
  _mm_setcsr(saved_mxcsr);
  CHECK(where, (mxcsr & kMxcsrControlBits) == kCallerMxcsr, "MXCSR control bits %#x after the call, %#x before it",
        mxcsr & kMxcsrControlBits, (unsigned int)kCallerMxcsr);
  CHECK(where, x87_cw == caller_x87_cw, "x87 control word %#x after the call, %#x before it", (unsigned int)x87_cw,
        (unsigned int)caller_x87_cw);
#elif defined(TT_CHECK_AARCH64_FP)
  uint64_t fpcr = 0;
  __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
  __asm__ __volatile__("msr fpcr, %0" : : "r"(saved_fpcr));
  CHECK(where, (fpcr & kFpcrTestMask) == kCallerFpcrBits, "FPCR control bits %#llx after the call, %#llx before it",
        (unsigned long long)(fpcr & kFpcrTestMask), (unsigned long long)kCallerFpcrBits);
#endif
  CHECK(where, optind == 3 && opterr == 5 && optopt == 'q' && optarg == caller_optarg,
        "getopt state optind %d, opterr %d, optopt %d, optarg %s after the call, 3, 5, %d, caller before it", optind,
        opterr, optopt, optarg == caller_optarg ? "caller" : "changed", 'q');
}

// Run a successful, numeric-option, option-rejected, failing, and cancelled
// request with the caller state.
static void expect_caller_state(const char *where, const alignment *aln, long questions, char **first,
                                size_t *first_len) {
  char label[160];
  snprintf(label, sizeof(label), "%s, the caller state of a successful request", where);
  set_caller_state();
  expect_tree(label, aln, first, first_len);
  check_caller_state(label);

#ifdef TT_CHECK_CALLER_STATE_OPTIONS
  {
    static const tt_str options[] = {TT_CHECK_CALLER_STATE_OPTIONS};
    const size_t num_options = sizeof(options) / sizeof(options[0]);
    char *opt_first = NULL;
    size_t opt_first_len = 0;
    snprintf(label, sizeof(label), "%s, the caller state of a numeric option request", where);
    set_caller_state();
    expect_tree_with(label, aln, options, num_options, &opt_first, &opt_first_len);
    check_caller_state(label);
    free(opt_first);
  }
#endif

#ifdef TT_CHECK_CALLER_STATE_BAD_OPTIONS
  {
    static const tt_str bad_options[] = {TT_CHECK_CALLER_STATE_BAD_OPTIONS};
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.options = bad_options;
    request.num_options = sizeof(bad_options) / sizeof(bad_options[0]);
    snprintf(label, sizeof(label), "%s, the caller state of an option-rejected request", where);
    set_caller_state();
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, NULL);
    check_caller_state(label);
  }
#endif

  alignment *bad = copy_alignment(aln);
  bad->sequences[3][17] = TT_CHECK_REJECTED_LETTER;
  probe p = {0};
  const tt_build_request request = make_request(bad, &p);
  snprintf(label, sizeof(label), "%s, the caller state of a failing request", where);
  set_caller_state();
  expect_status(label, &request, TT_STATUS_INVALID_INPUT, TT_CHECK_REJECTED_MESSAGE, TT_CHECK_REJECTED_FULL_MESSAGE);
  check_caller_state(label);
  free_alignment(bad);

  snprintf(label, sizeof(label), "%s, the caller state of a cancelled request", where);
  set_caller_state();
  expect_cancel(label, aln, questions > 2 ? questions / 2 : 1);
  check_caller_state(label);
}
#endif

#ifdef TT_CHECK_NAME_LIMIT
// Run a request with a name of TT_CHECK_NAME_LIMIT bytes for the third
// sequence, which the tree must carry, and one with a name one byte longer.
static void expect_name_limit(const char *where, const alignment *aln) {
  static char name[TT_CHECK_NAME_LIMIT + 2];
  memset(name, 'n', TT_CHECK_NAME_LIMIT + 1);
  name[TT_CHECK_NAME_LIMIT] = '\0';
  alignment *named = copy_alignment(aln);
  named->name_strs[2] = (tt_str){name, TT_CHECK_NAME_LIMIT};
  char label[160];
  snprintf(label, sizeof(label), "%s, a name of %d bytes", where, TT_CHECK_NAME_LIMIT);
  probe p = {0};
  const tt_build_request request = make_request(named, &p);
  char *newick = NULL;
  size_t newick_len = 0;
  char message[2048];
  const tt_status status = run(label, &request, &p, &newick, &newick_len, message, sizeof(message));
  CHECK(label, status == TT_STATUS_OK, "status %d: %s", (int)status, message);
  if (status == TT_STATUS_OK) {
    CHECK(label, has_leaf((tt_str){newick, newick_len}, name), "the tree has no leaf with the name");
    free(newick);
  }

  name[TT_CHECK_NAME_LIMIT] = 'n';
  named->name_strs[2] = (tt_str){name, TT_CHECK_NAME_LIMIT + 1};
  probe longer_probe = {0};
  const tt_build_request longer = make_request(named, &longer_probe);
  snprintf(label, sizeof(label), "%s, a name of %d bytes", where, TT_CHECK_NAME_LIMIT + 1);
  expect_status(label, &longer, TT_STATUS_INVALID_INPUT, NULL, TT_CHECK_NAME_LIMIT_MESSAGE);
  free_alignment(named);
}
#endif

// The checks in their order. first holds the tree of the first request of the
// process, which every later request must reproduce, also on another thread.
static void run_checks(const char *where, char **first, size_t *first_len) {
  alignment *aln = make_alignment(kSequences);
  char label[128];

  snprintf(label, sizeof(label), "%s, first request", where);
  const long questions = expect_tree(label, aln, first, first_len);

  {
    alignment *bad = copy_alignment(aln);
    bad->sequences[3][17] = TT_CHECK_REJECTED_LETTER;
    probe p = {0};
    const tt_build_request request = make_request(bad, &p);
    snprintf(label, sizeof(label), "%s, a letter that the library rejects", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, TT_CHECK_REJECTED_MESSAGE, TT_CHECK_REJECTED_FULL_MESSAGE);
    free_alignment(bad);
  }
  {
    alignment *bad = copy_alignment(aln);
    bad->sequence_strs[2].len = kSites - 1;
    probe p = {0};
    const tt_build_request request = make_request(bad, &p);
    snprintf(label, sizeof(label), "%s, sequences of unequal length", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL, NULL);
    free_alignment(bad);
  }
  {
    alignment *bad = copy_alignment(aln);
    bad->name_strs[4] = (tt_str){"s 4", 3};
    probe p = {0};
    const tt_build_request request = make_request(bad, &p);
    snprintf(label, sizeof(label), "%s, a name with a space", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL, NULL);
    free_alignment(bad);
  }
  {
    alignment *bad = copy_alignment(aln);
    bad->name_strs[6] = bad->name_strs[1];
    probe p = {0};
    const tt_build_request request = make_request(bad, &p);
    snprintf(label, sizeof(label), "%s, a repeated name", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL, NULL);
    free_alignment(bad);
  }
  {
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.num_sequences = 2;
    snprintf(label, sizeof(label), "%s, 2 sequences", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL, NULL);
  }
#ifdef TT_CHECK_FEW_SEQUENCES_MESSAGE
  {
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.num_sequences = 3;
    snprintf(label, sizeof(label), "%s, 3 sequences", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL, TT_CHECK_FEW_SEQUENCES_MESSAGE);
  }
#endif
  {
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.model = (tt_str){TT_CHECK_BAD_MODEL, strlen(TT_CHECK_BAD_MODEL)};
    snprintf(label, sizeof(label), "%s, a model that the library rejects", where);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, TT_CHECK_BAD_MODEL_MESSAGE);
  }
#ifdef TT_CHECK_LARGE_OPTIONS
  {
    static const tt_str options[] = {TT_CHECK_LARGE_OPTIONS};
    const size_t num_options = sizeof(options) / sizeof(options[0]);
    char *options_first = NULL;
    size_t options_first_len = 0;
    snprintf(label, sizeof(label), "%s, the options of the large alignment", where);
    expect_tree_with(label, aln, options, num_options, &options_first, &options_first_len);
    snprintf(label, sizeof(label), "%s, the options of the large alignment again", where);
    expect_tree_with(label, aln, options, num_options, &options_first, &options_first_len);
    free(options_first);
  }
#endif
#ifdef TT_CHECK_INVALID_MODELS
  {
    static const tt_str models[] = {TT_CHECK_INVALID_MODELS};
    for (size_t i = 0; i < sizeof(models) / sizeof(models[0]); ++i) {
      probe p = {0};
      tt_build_request request = make_request(aln, &p);
      request.model = models[i];
      snprintf(label, sizeof(label), "%s, the invalid model %.*s", where, (int)models[i].len, models[i].ptr);
      expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, NULL);
    }
  }
#endif
#ifdef TT_CHECK_FILE_MODEL
  {
    snprintf(label, sizeof(label), "%s, a model that names a file", where);
    FILE *file = fopen(TT_CHECK_MODEL_FILE, "w");
    if (file == NULL || fputs(TT_CHECK_MODEL_FILE_TEXT, file) < 0 || fclose(file) != 0) {
      fprintf(stderr, "FAILED (%s): cannot write the file %s\n", label, TT_CHECK_MODEL_FILE);
      ++failures;
    } else {
      probe p = {0};
      tt_build_request request = make_request(aln, &p);
      request.model = (tt_str){TT_CHECK_FILE_MODEL, strlen(TT_CHECK_FILE_MODEL)};
      expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, NULL);
    }
    remove(TT_CHECK_MODEL_FILE);
  }
#endif
#ifdef TT_CHECK_REJECTED_OPTION
  {
    static const tt_str rejected[] = {{TT_CHECK_REJECTED_OPTION, sizeof(TT_CHECK_REJECTED_OPTION) - 1}};
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.num_options = 1;
    request.options = rejected;
    snprintf(label, sizeof(label), "%s, an option that the library rejects", where);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, TT_CHECK_REJECTED_OPTION_MESSAGE);
  }
#endif
  {
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.num_threads = 0;
    snprintf(label, sizeof(label), "%s, 0 threads", where);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, NULL);
  }
  {
    probe p = {0};
    tt_build_request request = make_request(aln, &p);
    request.num_threads = TT_CHECK_REJECTED_THREADS;
    snprintf(label, sizeof(label), "%s, %u threads", where, TT_CHECK_REJECTED_THREADS);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL, NULL);
  }
  {
    snprintf(label, sizeof(label), "%s, a NULL request", where);
    tt_build_result result;
    const tt_status status = TT_CHECK_BUILD(NULL, &result);
    CHECK(label, status == TT_STATUS_INVALID_PARAMETERS, "status %d", (int)status);
    TT_CHECK_FREE(&result);
  }

#ifdef TT_CHECK_NAME_LIMIT
  expect_name_limit(where, aln);
#endif

  snprintf(label, sizeof(label), "%s, first request again", where);
  expect_tree(label, aln, first, first_len);

#ifdef TT_CHECK_CALLER_STATE
  expect_caller_state(where, aln, questions, first, first_len);
#endif

  if (questions > 2) {
    snprintf(label, sizeof(label), "%s, cancel during the search", where);
    expect_cancel(label, aln, questions / 2);
  }
  snprintf(label, sizeof(label), "%s, cancel at the first question", where);
  expect_cancel(label, aln, 1);

  snprintf(label, sizeof(label), "%s, first request after the cancels", where);
  expect_tree(label, aln, first, first_len);

#ifdef TT_CHECK_PRECISION_OPTIONS
  {
    static const tt_str single_options[] = {TT_CHECK_PRECISION_OPTIONS};
    const size_t num_single_options = sizeof(single_options) / sizeof(single_options[0]);
    char *single = NULL;
    size_t single_len = 0;
    long lines = 0;
    snprintf(label, sizeof(label), "%s, single precision", where);
    expect_tree_logging(label, aln, single_options, num_single_options, &single, &single_len, TT_CHECK_PRECISION_LINE,
                        &lines);
    CHECK(label, lines == 0, "%ld log lines contain \"%s\"", lines, TT_CHECK_PRECISION_LINE);
    snprintf(label, sizeof(label), "%s, double precision after single precision", where);
    expect_tree_logging(label, aln, NULL, 0, first, first_len, TT_CHECK_PRECISION_LINE, &lines);
    CHECK(label, lines > 0, "no log line contains \"%s\"", TT_CHECK_PRECISION_LINE);
    snprintf(label, sizeof(label), "%s, single precision after double precision", where);
    expect_tree_logging(label, aln, single_options, num_single_options, &single, &single_len, TT_CHECK_PRECISION_LINE,
                        &lines);
    CHECK(label, lines == 0, "%ld log lines contain \"%s\"", lines, TT_CHECK_PRECISION_LINE);
    free(single);
  }
#endif
  free_alignment(aln);
}

#if TT_CHECK_LARGE
#ifdef TT_CHECK_LARGE_OPTIONS
static const tt_str kLargeOptions[] = {TT_CHECK_LARGE_OPTIONS};
#define TT_CHECK_LARGE_OPTION_LIST kLargeOptions
#define TT_CHECK_NUM_LARGE_OPTIONS (sizeof(kLargeOptions) / sizeof(kLargeOptions[0]))
#else
#define TT_CHECK_LARGE_OPTION_LIST NULL
#define TT_CHECK_NUM_LARGE_OPTIONS 0
#endif

// Build the tree of the large alignment twice: with several threads, CMAPLE
// places its sequences after the first 1000 in parallel.
static void run_large_checks(void) {
  alignment *aln = make_alignment(kLargeSequences);
  char *first = NULL;
  size_t first_len = 0;
  expect_tree_with("large alignment", aln, TT_CHECK_LARGE_OPTION_LIST, TT_CHECK_NUM_LARGE_OPTIONS, &first, &first_len);
  expect_tree_with("large alignment again", aln, TT_CHECK_LARGE_OPTION_LIST, TT_CHECK_NUM_LARGE_OPTIONS, &first,
                   &first_len);
  free(first);
  free_alignment(aln);
}
#endif

#ifdef TT_CHECK_JOINT_CMAPLE
// Build a tree with the CMAPLE archive that the program also links.
static void run_joint_cmaple_check(void) {
  alignment *aln = make_alignment(kSequences);
  probe p = {0};
  tt_build_request request = make_request(aln, &p);
  request.model = (tt_str){"GTR", 3};
  request.num_options = 0;
  request.options = NULL;
  tt_build_result result;
  const tt_status status = tt_cmaple_build(&request, &result);
  CHECK("CMAPLE in the same program", status == TT_STATUS_OK && starts_with(result.version, "CMAPLE "),
        "status %d, version \"%.*s\": %.*s", (int)status, (int)result.version.len, result.version.ptr,
        (int)result.message.len, result.message.ptr);
  tt_cmaple_free_result(&result);
  free_alignment(aln);
}
#endif

#ifdef TT_CHECK_SECOND_THREAD
typedef struct thread_args {
  char **first;
  size_t *first_len;
} thread_args;

static void *run_checks_on_thread(void *arg) {
  thread_args *args = arg;
  run_checks("second thread", args->first, args->first_len);
  return NULL;
}
#endif

int main(int argc, char **argv) {
  bool skip_large = false;
  if (argc == 2 && strcmp(argv[1], "--skip-large") == 0) {
    skip_large = true;
  } else if (argc != 1) {
    fprintf(stderr, "FAIL: unexpected argument\n");
    return 1;
  }
  char *first = NULL;
  size_t first_len = 0;
  run_checks("main thread", &first, &first_len);
#if TT_CHECK_LARGE
  if (!skip_large) {
    run_large_checks();
  }
#else
  (void)skip_large;
#endif
#ifdef TT_CHECK_JOINT_CMAPLE
  run_joint_cmaple_check();
#endif
#ifdef TT_CHECK_SECOND_THREAD
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 8u << 20);
  pthread_t thread;
  thread_args args = {&first, &first_len};
  if (pthread_create(&thread, &attr, run_checks_on_thread, &args) != 0) {
    fprintf(stderr, "FAIL: cannot start the second thread\n");
    failures++;
  } else {
    pthread_join(thread, NULL);
  }
  pthread_attr_destroy(&attr);
#endif
  free(first);
  return failures == 0 ? 0 : 1;
}
