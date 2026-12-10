// The tt_build.h interface of FastTree: tt_fasttree_build() and
// tt_fasttree_free_result().
//
// The shim calls the library entry of FastTree (FastTreeBuild(),
// patches/fasttree/0002) with the names and sequences of the request, the
// option tokens of the request followed by -seed <seed>, and the thread count.
// FastTree is C: its errors return a status (patches/fasttree/0003), and the
// callbacks of the shim catch every C++ exception, so none crosses the C code.
// FastTree reports its progress and asks for a cancel through one checkpoint
// callback (patches/fasttree/0005), from the thread of the call. An archive
// built without OpenMP runs with 1 thread; with OpenMP, it runs with the thread
// count of the request, at most the CPU cores that OpenMP detects.
//
// TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the FastTree version and the
// upstream commit of the build (shim/fasttree/CMakeLists.txt).
#include "tt_shim.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "FastTree.h"

#if !defined(TT_LIBRARY_VERSION) || !defined(TT_LIBRARY_COMMIT)
#error "TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the version and the upstream commit of FastTree"
#endif

namespace {

#ifdef _OPENMP
#define TT_THREADING ", OpenMP"
#else
#define TT_THREADING ""
#endif

constexpr const char* kVersion = "FastTree " TT_LIBRARY_VERSION " (" TT_LIBRARY_COMMIT TT_THREADING ")";

// FastTree needs 3 sequences for a tree.
constexpr size_t kMinSequences = 3;

// The seeds of FastTree's random number generator: it keeps 30 bits of a seed,
// so a larger seed would repeat the stream of a smaller one.
constexpr uint64_t kSeedLimit = uint64_t{1} << 30;

// The largest number of rate categories of -cat.
constexpr unsigned long kMaxRateCategories = 1000;

// The options that a request may pass to FastTree, each at most once:
// nucleotide alignments (required), no support values, the GTR model, the
// number of rate categories of the CAT model or none, and the gamma
// likelihood. Every other option of FastTree stays out, because some read or
// write files, and others change what the result means.
enum class OptionValue { kRateCategories, kNone };
struct AllowedOption {
  std::string_view name;
  OptionValue value;
};
constexpr AllowedOption kAllowedOptions[] = {
    {"-nt", OptionValue::kNone},    {"-nosupport", OptionValue::kNone},
    {"-gtr", OptionValue::kNone},   {"-cat", OptionValue::kRateCategories},
    {"-nocat", OptionValue::kNone}, {"-gamma", OptionValue::kNone},
};

// The IUPAC nucleotide codes, which FastTree reads as A, C, G, T, or an unknown
// base. FastTree reads every other letter as a gap without a message.
constexpr std::string_view kNucleotideCodes = "ACGTURYSWKMBDHVN";

std::atomic<bool> busy{false};

// The status of each error of FastTree.
tt_status status_of(fasttree_status status) {
  switch (status) {
    case FASTTREE_OK:
      return TT_STATUS_OK;
    case FASTTREE_INVALID_INPUT:
      return TT_STATUS_INVALID_INPUT;
    case FASTTREE_INVALID_OPTIONS:
      return TT_STATUS_INVALID_PARAMETERS;
    case FASTTREE_CANCELLED:
      return TT_STATUS_CANCELLED;
    case FASTTREE_OUT_OF_MEMORY:
      return TT_STATUS_OUT_OF_MEMORY;
    case FASTTREE_INTERNAL:
      return TT_STATUS_INTERNAL;
  }
  return TT_STATUS_INTERNAL;
}

// The callbacks of a call of FastTree. Each catches every exception: an
// exception of the checkpoint stops FastTree, and the shim raises it again
// after FastTreeBuild() returns.
struct Bridge {
  Call& call;
  std::exception_ptr error;
};

void bridge_log(void* ctx, int level, const char* line, size_t len) noexcept {
  const auto* bridge = static_cast<const Bridge*>(ctx);
  const auto log_level =
      level >= TT_LOG_ERROR && level <= TT_LOG_DEBUG ? static_cast<tt_log_level>(level) : TT_LOG_INFO;
  try {
    bridge->call.log(log_level, std::string_view(line, len));
  } catch (...) {
    // A line that fails to send is dropped, as in the stream capture.
  }
}

int bridge_checkpoint(void* ctx, double fraction) noexcept {
  auto* bridge = static_cast<Bridge*>(ctx);
  try {
    bridge->call.checkpoint(fraction);
    return 0;
  } catch (...) {
    bridge->error = std::current_exception();
    return 1;
  }
}

// A text that FastTreeBuild() returned, freed with FastTreeFree().
struct FastTreeText {
  void operator()(char* text) const noexcept { FastTreeFree(text); }
};
using FastTreeTextPtr = std::unique_ptr<char, FastTreeText>;

// Fail unless the archive can run with the thread count of a request.
void check_threads(uint32_t threads) {
#ifdef _OPENMP
  const auto cores = static_cast<uint32_t>(omp_get_num_procs());
  if (threads < 1 || threads > cores) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "FastTree runs with 1 to " + std::to_string(cores) +
                      " threads (the CPU cores that OpenMP detects); the request asks for " + std::to_string(threads));
  }
#else
  if (threads != 1) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "This FastTree archive is built without OpenMP and runs with 1 thread (the OpenMP archive is "
                  "tt_fasttree_omp); the request asks for " +
                      std::to_string(threads));
  }
#endif
}

// Fail unless the model is empty: FastTree takes its model from the options.
void check_model(const tt_build_request& request) {
  const std::string_view model = parameter_text(request.model, "The model");
  if (!model.empty()) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "FastTree takes its model from the options (-gtr, -cat <n> or -nocat, -gamma) and an empty model; "
                  "the request names \"" +
                      std::string(model) + "\"");
  }
}

// The value of a decimal count without sign or leading zero, or 0 when the text
// is no such count or exceeds max.
unsigned long count_of(std::string_view text, unsigned long max) {
  if (text.empty() || text.size() > 7 || text[0] == '0') {
    return 0;
  }
  unsigned long value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return 0;
    }
    value = value * 10 + static_cast<unsigned long>(c - '0');
  }
  return value <= max ? value : 0;
}

// The option tokens of FastTree: the options of the request from
// kAllowedOptions with their values, then -seed and the seed of the request.
std::vector<std::string> options_of(const tt_build_request& request) {
  if (request.num_options != 0 && request.options == nullptr) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "The request has options but no option list");
  }
  if (request.seed >= kSeedLimit) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "FastTree takes a seed below 2^30; the request has " + std::to_string(request.seed));
  }
  std::vector<std::string> options;
  std::vector<std::string_view> seen;
  for (size_t i = 0; i < request.num_options; ++i) {
    const std::string_view token = parameter_text(request.options[i], "Option " + std::to_string(i + 1));
    const auto* allowed = std::find_if(std::begin(kAllowedOptions), std::end(kAllowedOptions),
                                       [&](const AllowedOption& option) { return option.name == token; });
    if (allowed == std::end(kAllowedOptions)) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS,
                    "FastTree takes only the options -nt, -nosupport, -gtr, -cat <count> "
                    "or -nocat, and -gamma; the request has \"" +
                        std::string(token) + "\"");
    }
    if (std::find(seen.begin(), seen.end(), allowed->name) != seen.end()) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, "The option " + std::string(token) + " occurs twice");
    }
    seen.push_back(allowed->name);
    options.emplace_back(token);
    if (allowed->value == OptionValue::kNone) {
      continue;
    }
    if (++i == request.num_options) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, "The option " + std::string(token) + " needs a value");
    }
    const std::string label = "The value of " + std::string(token);
    const std::string_view value = parameter_text(request.options[i], label);
    if (count_of(value, kMaxRateCategories) == 0) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, label + " needs a count from 1 to " +
                                                      std::to_string(kMaxRateCategories) + "; the request has \"" +
                                                      std::string(value) + "\"");
    }
    options.emplace_back(value);
  }
  const auto has = [&](std::string_view name) { return std::find(seen.begin(), seen.end(), name) != seen.end(); };
  if (!has("-nt")) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "FastTree needs the option -nt, which reads the alignment as nucleotides");
  }
  if (has("-cat") && has("-nocat")) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "The options -cat and -nocat exclude each other");
  }
  options.emplace_back("-seed");
  options.emplace_back(std::to_string(request.seed));
  return options;
}

// The sequences of the request in upper case, as FastTree reads an alignment
// file. Fail on a letter that is no IUPAC nucleotide code.
std::vector<std::string> sequences_of(const tt_build_request& request) {
  std::vector<std::string> sequences(request.num_sequences);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    std::string& sequence = sequences[i];
    sequence = std::string(view_of(request.sequences[i]));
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
                                                   std::string(1, sequence[k]) + " at position " +
                                                   std::to_string(k + 1) + ", which is no IUPAC nucleotide code");
      }
    }
  }
  return sequences;
}

void build(const tt_build_request& request, Call& call, std::string& newick) {
  check_threads(request.num_threads);
  check_model(request);
  const std::vector<std::string> options = options_of(request);
  check_alignment(request, kMinSequences);
  // FastTree counts the sequences and their sites as int.
  if (request.num_sequences > static_cast<size_t>(std::numeric_limits<int>::max()) ||
      request.sequences[0].len > static_cast<size_t>(std::numeric_limits<int>::max())) {
    throw Failure(TT_STATUS_INVALID_INPUT,
                  "FastTree takes at most " + std::to_string(std::numeric_limits<int>::max()) + " sequences and sites");
  }
  const std::vector<std::string> sequences = sequences_of(request);

  std::vector<std::string> name_storage(request.num_sequences);
  std::vector<const char*> names(request.num_sequences);
  std::vector<const char*> sequence_texts(request.num_sequences);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    name_storage[i] = std::string(view_of(request.names[i]));
    names[i] = name_storage[i].c_str();
    sequence_texts[i] = sequences[i].c_str();
  }
  std::vector<const char*> option_texts(options.size());
  std::transform(options.begin(), options.end(), option_texts.begin(), [](const std::string& o) { return o.c_str(); });

  Bridge bridge{call, nullptr};
  const fasttree_callbacks callbacks{&bridge, &bridge_log, &bridge_checkpoint};
  const fasttree_request fasttree{
      static_cast<int>(option_texts.size()),
      option_texts.data(),
      static_cast<int>(request.num_sequences),
      names.data(),
      sequence_texts.data(),
      static_cast<int>(request.num_threads),
      &callbacks,
  };

  call.checkpoint(0);
  char* tree_text = nullptr;
  char* message_text = nullptr;
  const fasttree_status status = FastTreeBuild(&fasttree, &tree_text, &message_text);
  const FastTreeTextPtr tree(tree_text);
  const FastTreeTextPtr message(message_text);
  if (bridge.error) {
    std::rethrow_exception(bridge.error);
  }
  if (status == FASTTREE_CANCELLED) {
    throw Cancelled();
  }
  if (status != FASTTREE_OK) {
    // FastTree returns no message when the allocation of its copy fails.
    std::string text = trimmed(message ? message.get() : "");
    if (text.empty()) {
      text = status == FASTTREE_OUT_OF_MEMORY ? std::string(kNoMemoryMessage) : "FastTree failed without a message";
    }
    throw Failure(status_of(status), text);
  }
  if (!tree || *tree == '\0') {
    throw Failure(TT_STATUS_INTERNAL, "FastTree returned an empty tree");
  }
  newick = trimmed(tree.get());
  if (newick.back() != ';') {
    newick += ';';
  }
  call.checkpoint(1);
}

}  // namespace

extern "C" tt_status tt_fasttree_build(const tt_build_request* request, tt_build_result* result) {
  return run_build(busy, kVersion, request, result,
                   [request](Call& call, std::string& newick) { build(*request, call, newick); });
}

extern "C" void tt_fasttree_free_result(tt_build_result* result) { free_result(result); }
