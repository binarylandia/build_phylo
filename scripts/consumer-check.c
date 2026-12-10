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
//
// It writes nothing to stdout and stderr when every check passes, so the caller
// can check that the library wrote nothing there either. It prints each failed
// check to stderr and exits with 1.
//
// The library comes from macros (defaults for CMAPLE): TT_CHECK_BUILD and
// TT_CHECK_FREE name its functions, TT_CHECK_MODEL a model it accepts,
// TT_CHECK_BAD_MODEL one it rejects, TT_CHECK_REJECTED_LETTER a letter that it
// rejects with a message that contains TT_CHECK_REJECTED_MESSAGE, and
// TT_CHECK_VERSION_PREFIX the start of its version. TT_CHECK_MAX_THREADS is the
// largest thread count that the archive accepts (default 1), or 0 when the
// archive takes any thread count up to the CPU cores; a request with 2 threads
// must then build a tree. With TT_CHECK_THREADS, the checks run again on a
// second thread.

#include <tt_build.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef TT_CHECK_THREADS
#include <pthread.h>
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

#ifndef TT_CHECK_MAX_THREADS
#define TT_CHECK_MAX_THREADS 1
#endif

enum { kSequences = 24, kSites = 240, kNameSize = 8 };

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
  char names[kSequences][kNameSize];
  char sequences[kSequences][kSites];
  tt_str name_strs[kSequences];
  tt_str sequence_strs[kSequences];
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
} probe;

static uint32_t next_random(uint32_t *state) {
  *state = *state * 1664525u + 1013904223u;
  return *state >> 8;
}

// Fill an alignment that evolves along a random tree: each sequence copies an
// earlier one and mutates a few of its sites. Some sites hold a gap or an
// ambiguous code.
static void make_alignment(alignment *aln) {
  static const char bases[] = "ACGT";
  uint32_t state = 12345;
  for (int s = 0; s < kSites; s++) {
    aln->sequences[0][s] = bases[next_random(&state) % 4];
  }
  for (int i = 1; i < kSequences; i++) {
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
  for (int i = 0; i < kSequences; i++) {
    snprintf(aln->names[i], kNameSize, "s%d", i);
    aln->name_strs[i] = (tt_str){aln->names[i], strlen(aln->names[i])};
    aln->sequence_strs[i] = (tt_str){aln->sequences[i], kSites};
  }
}

// Copy an alignment, with its strings pointing into the copy.
static void copy_alignment(alignment *dst, const alignment *src) {
  *dst = *src;
  for (int i = 0; i < kSequences; i++) {
    dst->name_strs[i].ptr = dst->names[i];
    dst->sequence_strs[i].ptr = dst->sequences[i];
  }
}

static void on_log(void *ctx, tt_log_level level, const char *msg, size_t len) {
  probe *p = ctx;
  p->log_lines++;
  if (level < TT_LOG_ERROR || level > TT_LOG_DEBUG || (msg == NULL && len != 0) || memchr(msg, '\n', len) != NULL) {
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

static tt_build_request make_request(const alignment *aln, probe *p) {
  return (tt_build_request){
      .num_sequences = kSequences,
      .names = aln->name_strs,
      .sequences = aln->sequence_strs,
      .model = {TT_CHECK_MODEL, strlen(TT_CHECK_MODEL)},
      .num_options = 0,
      .options = NULL,
      .seed = 42,
      .num_threads = 1,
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

static void expect_status(const char *where, const tt_build_request *request, tt_status expected, const char *part) {
  probe p = {0};
  tt_build_request with_probe = *request;
  with_probe.ctx = &p;
  char message[512];
  const tt_status status = run(where, &with_probe, &p, NULL, NULL, message, sizeof(message));
  CHECK(where, status == expected, "status %d, expected %d: %s", (int)status, (int)expected, message);
  if (part != NULL) {
    CHECK(where, strstr(message, part) != NULL, "message \"%s\" does not contain \"%s\"", message, part);
  }
}

// Build the tree of the alignment and check it against the first tree, when
// one is given. Returns the number of is_cancelled questions.
static long expect_tree(const char *where, const alignment *aln, char **first, size_t *first_len) {
  probe p = {0};
  const tt_build_request request = make_request(aln, &p);
  char *newick = NULL;
  size_t newick_len = 0;
  char message[512];
  const tt_status status = run(where, &request, &p, &newick, &newick_len, message, sizeof(message));
  CHECK(where, status == TT_STATUS_OK, "status %d: %s", (int)status, message);
  if (status != TT_STATUS_OK) {
    return 0;
  }
  const tt_str tree = {newick, newick_len};
  for (int i = 0; i < kSequences; i++) {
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
    CHECK(where, newick_len == *first_len && memcmp(newick, *first, newick_len) == 0,
          "the tree differs from the first tree:\n  %.*s\n  %.*s", (int)*first_len, *first, (int)newick_len, newick);
    free(newick);
  }
  return p.cancel_questions;
}

static void expect_cancel(const char *where, const alignment *aln, long cancel_at) {
  probe p = {.cancel_at = cancel_at};
  const tt_build_request request = make_request(aln, &p);
  char message[512];
  const tt_status status = run(where, &request, &p, NULL, NULL, message, sizeof(message));
  CHECK(where, status == TT_STATUS_CANCELLED, "status %d, expected %d (cancel at question %ld): %s", (int)status,
        (int)TT_STATUS_CANCELLED, cancel_at, message);
  CHECK(where, p.cancel_questions == cancel_at, "%ld questions after the cancel at question %ld", p.cancel_questions,
        cancel_at);
}

// The checks in their order. first holds the tree of the first request of the
// process, which every later request must reproduce, also on another thread.
static void run_checks(const char *where, char **first, size_t *first_len) {
  alignment aln;
  make_alignment(&aln);
  char label[128];

  snprintf(label, sizeof(label), "%s, first request", where);
  const long questions = expect_tree(label, &aln, first, first_len);

  {
    alignment bad;
    copy_alignment(&bad, &aln);
    bad.sequences[3][17] = TT_CHECK_REJECTED_LETTER;
    probe p = {0};
    const tt_build_request request = make_request(&bad, &p);
    snprintf(label, sizeof(label), "%s, a letter that the library rejects", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, TT_CHECK_REJECTED_MESSAGE);
  }
  {
    alignment bad;
    copy_alignment(&bad, &aln);
    bad.sequence_strs[2].len = kSites - 1;
    probe p = {0};
    const tt_build_request request = make_request(&bad, &p);
    snprintf(label, sizeof(label), "%s, sequences of unequal length", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL);
  }
  {
    alignment bad;
    copy_alignment(&bad, &aln);
    bad.name_strs[4] = (tt_str){"s 4", 3};
    probe p = {0};
    const tt_build_request request = make_request(&bad, &p);
    snprintf(label, sizeof(label), "%s, a name with a space", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL);
  }
  {
    alignment bad;
    copy_alignment(&bad, &aln);
    bad.name_strs[6] = bad.name_strs[1];
    probe p = {0};
    const tt_build_request request = make_request(&bad, &p);
    snprintf(label, sizeof(label), "%s, a repeated name", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL);
  }
  {
    probe p = {0};
    tt_build_request request = make_request(&aln, &p);
    request.num_sequences = 2;
    snprintf(label, sizeof(label), "%s, 2 sequences", where);
    expect_status(label, &request, TT_STATUS_INVALID_INPUT, NULL);
  }
  {
    probe p = {0};
    tt_build_request request = make_request(&aln, &p);
    request.model = (tt_str){TT_CHECK_BAD_MODEL, strlen(TT_CHECK_BAD_MODEL)};
    snprintf(label, sizeof(label), "%s, a model that the library rejects", where);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL);
  }
  {
    probe p = {0};
    tt_build_request request = make_request(&aln, &p);
    request.num_threads = 0;
    snprintf(label, sizeof(label), "%s, 0 threads", where);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL);
  }
  {
    probe p = {0};
    tt_build_request request = make_request(&aln, &p);
#if TT_CHECK_MAX_THREADS > 0
    request.num_threads = TT_CHECK_MAX_THREADS + 1;
    snprintf(label, sizeof(label), "%s, %d threads", where, TT_CHECK_MAX_THREADS + 1);
    expect_status(label, &request, TT_STATUS_INVALID_PARAMETERS, NULL);
#else
    request.num_threads = 2;
    snprintf(label, sizeof(label), "%s, 2 threads", where);
    expect_status(label, &request, TT_STATUS_OK, NULL);
#endif
  }
  {
    snprintf(label, sizeof(label), "%s, a NULL request", where);
    tt_build_result result;
    const tt_status status = TT_CHECK_BUILD(NULL, &result);
    CHECK(label, status == TT_STATUS_INVALID_PARAMETERS, "status %d", (int)status);
    TT_CHECK_FREE(&result);
  }

  snprintf(label, sizeof(label), "%s, first request again", where);
  expect_tree(label, &aln, first, first_len);

  if (questions > 2) {
    snprintf(label, sizeof(label), "%s, cancel during the search", where);
    expect_cancel(label, &aln, questions / 2);
  }
  snprintf(label, sizeof(label), "%s, cancel at the first question", where);
  expect_cancel(label, &aln, 1);

  snprintf(label, sizeof(label), "%s, first request after the cancels", where);
  expect_tree(label, &aln, first, first_len);
}

#ifdef TT_CHECK_THREADS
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

int main(void) {
  char *first = NULL;
  size_t first_len = 0;
  run_checks("main thread", &first, &first_len);
#ifdef TT_CHECK_THREADS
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
