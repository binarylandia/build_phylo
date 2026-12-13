// The tt_veryfasttree.h interface of VeryFastTree: tt_veryfasttree_build() and
// tt_veryfasttree_free_result().
//
// The shim checks the option tokens of the request against the options that it
// passes on, reads them with the parser of the VeryFastTree program (cli() of
// main.cpp, through tt_veryfasttree_run.cpp), and runs VeryFastTree on the
// alignment as FASTA text in memory, with the thread count of the request. The
// tree and the log of VeryFastTree stay in memory: the log goes to std::clog,
// which the stream capture of tt_shim.hpp sends to the log callback.
// VeryFastTree reports its progress and asks for a cancel through its
// checkpoint function (patches/veryfasttree/0007), from the thread of the call,
// and throws an error of an OpenMP construct after the construct (patch 0006).
// An archive built without OpenMP runs with 1 thread; with OpenMP, it runs with
// the thread count of the request, at most the CPU cores that OpenMP detects,
// and restores the OpenMP settings of the calling thread on return.
//
// TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the VeryFastTree version and
// the upstream commit of the build (shim/veryfasttree/CMakeLists.txt).
#include "tt_shim.hpp"

#pragma GCC visibility push(default)
#include <tt_veryfasttree.h>
#pragma GCC visibility pop

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "src/Checkpoint.h"
#include "tt_veryfasttree_run.hpp"

#if !defined(TT_LIBRARY_VERSION) || !defined(TT_LIBRARY_COMMIT)
#error "TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the version and the upstream commit of VeryFastTree"
#endif

namespace {

#ifdef _OPENMP
#define TT_THREADING ", OpenMP"
#else
#define TT_THREADING ""
#endif

constexpr const char* kVersion = "VeryFastTree " TT_LIBRARY_VERSION " (" TT_LIBRARY_COMMIT TT_THREADING ")";

// VeryFastTree needs 3 sequences for a tree.
constexpr size_t kMinSequences = 3;

// The values of an option: none (a flag), whole numbers, or decimal numbers.
enum class ValueKind { kNone, kInteger, kNumber };

// An option that a request may pass to VeryFastTree, with the count of its
// values and the range of whole numbers that the shim takes for it.
struct AllowedOption {
  std::string_view name;
  ValueKind kind;
  int count;
  int64_t min;
  int64_t max;
};

constexpr int64_t kIntMin = std::numeric_limits<int>::min();
constexpr int64_t kIntMax = std::numeric_limits<int>::max();

// The options that a request may pass, each at most once. The range of a
// whole number is that of the parser of VeryFastTree (cli() of main.cpp: Min
// and CLI::Range checks, the int range otherwise), so the message of the shim
// names it; the parser checks the other values. -cat and -sprlength stop at
// 1000, because VeryFastTree allocates memory in proportion to them (per site
// and rate category, per thread and SPR step) and computes -sprlength + 1 as
// int. Every other option of VeryFastTree stays out: some read or write files
// or set the thread count, and others change what the result means.
constexpr AllowedOption kAllowedOptions[] = {
    {"-nt", ValueKind::kNone, 0, 0, 0},
    {"-nosupport", ValueKind::kNone, 0, 0, 0},
    {"-gtr", ValueKind::kNone, 0, 0, 0},
    {"-gtrrates", ValueKind::kNumber, 6, 0, 0},
    {"-gtrfreq", ValueKind::kNumber, 4, 0, 0},
    {"-cat", ValueKind::kInteger, 1, 1, 1000},
    {"-nocat", ValueKind::kNone, 0, 0, 0},
    {"-gamma", ValueKind::kNone, 0, 0, 0},
    {"-double-precision", ValueKind::kNone, 0, 0, 0},
    {"-slow", ValueKind::kNone, 0, 0, 0},
    {"-fastest", ValueKind::kNone, 0, 0, 0},
    {"-notop", ValueKind::kNone, 0, 0, 0},
    {"-topm", ValueKind::kNumber, 1, 0, 0},
    {"-close", ValueKind::kNumber, 1, 0, 0},
    {"-refresh", ValueKind::kNumber, 1, 0, 0},
    {"-2nd", ValueKind::kNone, 0, 0, 0},
    {"-no2nd", ValueKind::kNone, 0, 0, 0},
    {"-nj", ValueKind::kNone, 0, 0, 0},
    {"-bionj", ValueKind::kNone, 0, 0, 0},
    {"-rawdist", ValueKind::kNone, 0, 0, 0},
    {"-pseudo", ValueKind::kNumber, 1, 0, 0},
    {"-nome", ValueKind::kNone, 0, 0, 0},
    {"-nni", ValueKind::kInteger, 1, kIntMin, kIntMax},
    {"-spr", ValueKind::kInteger, 1, kIntMin, kIntMax},
    {"-sprlength", ValueKind::kInteger, 1, kIntMin, 1000},
    {"-slownni", ValueKind::kNone, 0, 0, 0},
    {"-noml", ValueKind::kNone, 0, 0, 0},
    {"-mllen", ValueKind::kNone, 0, 0, 0},
    {"-mlnni", ValueKind::kInteger, 1, kIntMin, kIntMax},
    {"-mlacc", ValueKind::kInteger, 1, 1, kIntMax},
    {"-threads-mode", ValueKind::kInteger, 1, 0, 1},
    {"-threads-level", ValueKind::kInteger, 1, 0, 4},
    {"-threads-ptw", ValueKind::kInteger, 1, 10, kIntMax},
    {"-fastexp", ValueKind::kInteger, 1, 0, 3},
};

// The IUPAC nucleotide codes. VeryFastTree reads every other letter as a gap
// without a message.
constexpr std::string_view kNucleotideCodes = "ACGTURYSWKMBDHVN";

std::atomic<bool> busy{false};

// The callbacks of a call of VeryFastTree. The checkpoint catches every
// exception: an exception of the checkpoint stops VeryFastTree, and the shim
// raises it again after VeryFastTree returns.
struct Bridge {
  Call& call;
  std::exception_ptr error;
};

int bridge_checkpoint(void* ctx, veryfasttree::RunStage stage, double fraction) noexcept {
  auto* bridge = static_cast<Bridge*>(ctx);
  try {
    // An error of VeryFastTree has the status of the stage in which it
    // happens.
    bridge->call.set_failure_status(stage == veryfasttree::RunStage::Alignment ? TT_STATUS_INVALID_INPUT
                                                                                : TT_STATUS_INTERNAL);
    bridge->call.checkpoint(fraction);
    return 0;
  } catch (...) {
    bridge->error = std::current_exception();
    return 1;
  }
}

// Clears the checkpoint function of VeryFastTree on every exit path.
struct CheckpointScope {
  explicit CheckpointScope(Bridge& bridge) { veryfasttree::setCheckpoint(&bridge_checkpoint, &bridge); }
  ~CheckpointScope() { veryfasttree::setCheckpoint(nullptr, nullptr); }
  CheckpointScope(const CheckpointScope&) = delete;
  CheckpointScope& operator=(const CheckpointScope&) = delete;
};

#ifdef _OPENMP
// Restores the OpenMP settings of the calling thread, which VeryFastTree sets
// for its run (omp_set_num_threads, omp_set_max_active_levels), on every
// exit path.
struct OpenMpScope {
  int max_threads = omp_get_max_threads();
  int max_active_levels = omp_get_max_active_levels();
  OpenMpScope() = default;
  ~OpenMpScope() {
    omp_set_num_threads(max_threads);
    omp_set_max_active_levels(max_active_levels);
  }
  OpenMpScope(const OpenMpScope&) = delete;
  OpenMpScope& operator=(const OpenMpScope&) = delete;
};
#endif

// Fail unless the archive can run with the thread count of a request.
void check_threads(uint32_t threads) {
#ifdef _OPENMP
  const auto cores = static_cast<uint32_t>(omp_get_num_procs());
  if (threads < 1 || threads > cores) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "VeryFastTree runs with 1 to " + std::to_string(cores) +
                      " threads (the CPU cores that OpenMP detects); the request asks for " + std::to_string(threads));
  }
#else
  if (threads != 1) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "This VeryFastTree archive is built without OpenMP and runs with 1 thread (the OpenMP archive is "
                  "tt_veryfasttree_omp); the request asks for " +
                      std::to_string(threads));
  }
#endif
}

// Fail unless the model is empty: VeryFastTree takes its model from the
// options.
void check_model(const tt_build_request& request) {
  const std::string_view model = parameter_text(request.model, "The model");
  if (!model.empty()) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "VeryFastTree takes its model from the options (-gtr, -cat <n> or -nocat, -gamma) and an empty "
                  "model; the request names \"" +
                      std::string(model) + "\"");
  }
}

// Whether a text is a whole number in decimal digits, without sign other than
// a leading minus and without leading zero, from min to max. The parser of
// VeryFastTree reads a leading zero as an octal number.
bool is_integer(std::string_view text, int64_t min, int64_t max) {
  const bool negative = !text.empty() && text[0] == '-';
  const std::string_view digits = negative ? text.substr(1) : text;
  if (digits.empty() || digits.size() > 10 || (digits[0] == '0' && digits.size() > 1)) {
    return false;
  }
  int64_t value = 0;
  for (const char c : digits) {
    if (c < '0' || c > '9') {
      return false;
    }
    value = value * 10 + (c - '0');
  }
  value = negative ? -value : value;
  return value >= min && value <= max;
}

// The length of the run of decimal digits at the start of a text.
size_t digit_count(std::string_view text) {
  size_t count = 0;
  while (count < text.size() && text[count] >= '0' && text[count] <= '9') {
    ++count;
  }
  return count;
}

// Whether a text is a finite decimal number: an optional leading minus,
// digits with an optional decimal point (at least one digit), and an optional
// exponent of e or E, an optional sign, and digits. strtod would also read
// hexadecimal numbers, infinity, and NaN.
bool is_number(std::string_view text) {
  std::string_view rest = !text.empty() && text[0] == '-' ? text.substr(1) : text;
  size_t mantissa_digits = digit_count(rest);
  rest.remove_prefix(mantissa_digits);
  if (!rest.empty() && rest[0] == '.') {
    rest.remove_prefix(1);
    const size_t fraction_digits = digit_count(rest);
    rest.remove_prefix(fraction_digits);
    mantissa_digits += fraction_digits;
  }
  if (mantissa_digits == 0) {
    return false;
  }
  if (!rest.empty() && (rest[0] == 'e' || rest[0] == 'E')) {
    rest.remove_prefix(1);
    if (!rest.empty() && (rest[0] == '+' || rest[0] == '-')) {
      rest.remove_prefix(1);
    }
    const size_t exponent_digits = digit_count(rest);
    if (exponent_digits == 0) {
      return false;
    }
    rest.remove_prefix(exponent_digits);
  }
  if (!rest.empty()) {
    return false;
  }
  const std::string copy(text);
  char* end = nullptr;
  errno = 0;
  const double value = std::strtod(copy.c_str(), &end);
  return end == copy.c_str() + copy.size() && errno != ERANGE && std::isfinite(value);
}

// The option tokens of the request: the options of kAllowedOptions with their
// values, each option at most once, with -nt and -nosupport.
std::vector<std::string> options_of(const tt_build_request& request) {
  if (request.num_options != 0 && request.options == nullptr) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "The request has options but no option list");
  }
  std::vector<std::string> tokens;
  std::vector<std::string_view> seen;
  for (size_t i = 0; i < request.num_options; ++i) {
    const std::string_view token = parameter_text(request.options[i], "Option " + std::to_string(i + 1));
    const auto* allowed = std::find_if(std::begin(kAllowedOptions), std::end(kAllowedOptions),
                                       [&](const AllowedOption& option) { return option.name == token; });
    if (allowed == std::end(kAllowedOptions)) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS,
                    "VeryFastTree takes only the options of tt_veryfasttree.h; the request has \"" +
                        std::string(token) + "\"");
    }
    if (std::find(seen.begin(), seen.end(), allowed->name) != seen.end()) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, "The option " + std::string(token) + " occurs twice");
    }
    seen.push_back(allowed->name);
    tokens.emplace_back(token);
    for (int k = 0; k < allowed->count; ++k) {
      if (++i == request.num_options) {
        throw Failure(TT_STATUS_INVALID_PARAMETERS, "The option " + std::string(token) + " needs " +
                                                        std::to_string(allowed->count) +
                                                        (allowed->count == 1 ? " value" : " values"));
      }
      const std::string label = "Value " + std::to_string(k + 1) + " of " + std::string(token);
      const std::string_view value = parameter_text(request.options[i], label);
      if (allowed->kind == ValueKind::kInteger && !is_integer(value, allowed->min, allowed->max)) {
        throw Failure(TT_STATUS_INVALID_PARAMETERS, label + " needs a whole number in decimal digits from " +
                                                        std::to_string(allowed->min) + " to " +
                                                        std::to_string(allowed->max) + "; the request has \"" +
                                                        std::string(value) + "\"");
      }
      if (allowed->kind == ValueKind::kNumber && !is_number(value)) {
        throw Failure(TT_STATUS_INVALID_PARAMETERS,
                      label + " needs a finite decimal number; the request has \"" + std::string(value) + "\"");
      }
      tokens.emplace_back(value);
    }
  }
  const auto has = [&](std::string_view name) { return std::find(seen.begin(), seen.end(), name) != seen.end(); };
  if (!has("-nt")) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "VeryFastTree needs the option -nt, which reads the alignment as nucleotides");
  }
  if (!has("-nosupport")) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "VeryFastTree needs the option -nosupport: the archive computes no support values");
  }
  const std::string message = tt_veryfasttree::check_options(tokens);
  if (!message.empty()) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, trimmed(message));
  }
  return tokens;
}

// The alignment of the request as FASTA text with the sequences in upper
// case, as VeryFastTree reads an alignment file. Fail on a letter that is no
// IUPAC nucleotide code.
std::string fasta_of(const tt_build_request& request) {
  std::string fasta;
  for (size_t i = 0; i < request.num_sequences; ++i) {
    std::string sequence(view_of(request.sequences[i]));
    for (size_t k = 0; k < sequence.size(); ++k) {
      char& c = sequence[k];
      if (c == '-') {
        continue;
      }
      if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
      }
      if (kNucleotideCodes.find(c) == std::string_view::npos) {
        throw Failure(TT_STATUS_INVALID_INPUT, "Sequence " + std::to_string(i + 1) + " has the letter " +
                                                   std::string(1, view_of(request.sequences[i])[k]) +
                                                   " at position " + std::to_string(k + 1) +
                                                   ", which is no IUPAC nucleotide code");
      }
    }
    fasta += '>';
    fasta += view_of(request.names[i]);
    fasta += '\n';
    fasta += sequence;
    fasta += '\n';
  }
  return fasta;
}

void build(const tt_build_request& request, Call& call, std::string& newick) {
  check_threads(request.num_threads);
  check_model(request);
  const std::vector<std::string> tokens = options_of(request);
  check_alignment(request, kMinSequences);
  std::istringstream input(fasta_of(request));
  std::ostringstream output;

  Bridge bridge{call, nullptr};
  call.checkpoint(0);
  // A failure before the first checkpoint of VeryFastTree is one of its
  // options, which it checks before it reads the alignment.
  call.set_failure_status(TT_STATUS_INVALID_PARAMETERS);
  try {
#ifdef _OPENMP
    const OpenMpScope openmp;
#endif
    const CheckpointScope checkpoint(bridge);
    tt_veryfasttree::run(tokens, static_cast<int>(request.num_threads), input, output, std::clog);
  } catch (...) {
    if (bridge.error) {
      std::rethrow_exception(bridge.error);
    }
    throw;
  }
  if (bridge.error) {
    std::rethrow_exception(bridge.error);
  }
  newick = trimmed(output.str());
  if (newick.empty() || newick.back() != ';') {
    throw Failure(TT_STATUS_INTERNAL, "VeryFastTree returned no tree in Newick format");
  }
  call.checkpoint(1);
}

}  // namespace

extern "C" tt_status tt_veryfasttree_build(const tt_build_request* request, tt_build_result* result) {
  return run_build(busy, kVersion, request, result,
                   [request](Call& call, std::string& newick) { build(*request, call, newick); });
}

extern "C" void tt_veryfasttree_free_result(tt_build_result* result) { free_result(result); }
