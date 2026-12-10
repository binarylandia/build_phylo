// The tt_build.h interface of IQ-TREE: tt_iqtree_build() and
// tt_iqtree_free_result().
//
// The shim calls the library entry of IQ-TREE (build_tree_with_exceptions(),
// patches/iqtree/0003) with the sequences of the request as DNA under the names
// s0, s1, ..., the model string, the seed, the thread count, and the option
// tokens of the request joined with spaces. It reads the tree from the YAML
// result, whose leaves carry the sequence numbers, and puts the names of the
// request at the leaves. The progress handler of IQ-TREE (patches/iqtree/0009)
// reports the stage of the analysis, which decides the status of an error of
// IQ-TREE, and gives the consumer its points to cancel. An archive built
// without OpenMP runs with 1 thread; with OpenMP, it runs with the thread count
// of the request, at most the CPU cores that OpenMP detects, as the iqtree
// program does with -nt.
//
// TT_LIBRARY_COMMIT names the upstream commit of the build (scripts/main).
#include "tt_shim.hpp"

#include <iqtree_config.h>

#include <atomic>
#include <cstdint>
#include <ios>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "main/libiqtree_fun.h"

#ifndef TT_LIBRARY_COMMIT
#error "TT_LIBRARY_COMMIT names the upstream commit of IQ-TREE"
#endif

#define TT_STRINGIFY(x) #x
#define TT_EXPAND(x) TT_STRINGIFY(x)

namespace {

#ifdef _OPENMP
#define TT_THREADING ", OpenMP"
#else
#define TT_THREADING ""
#endif

constexpr const char* kVersion = "IQ-TREE " TT_EXPAND(iqtree_VERSION_MAJOR) "." TT_EXPAND(
    iqtree_VERSION_MINOR) iqtree_VERSION_PATCH " (" TT_LIBRARY_COMMIT TT_THREADING ")";

// IQ-TREE needs 3 sequences for a tree.
constexpr size_t kMinSequences = 3;

// The options that the request sets through its own fields: the alignment, the
// model, the seed, the threads, and the sequence type.
constexpr std::string_view kRequestOptions[] = {
    "-s",  "--aln",     "--msa", "-m",     "--model",       "-seed", "--seed",   "-nt",
    "-T",  "--threads", "-c",    "-ntmax", "--threads-max", "-st",   "--seqtype",
};

std::atomic<bool> busy{false};

// The status of an error of IQ-TREE in each stage of its analysis.
tt_status stage_failure_status(AnalysisStage stage) {
  switch (stage) {
    case STAGE_OPTIONS:
    case STAGE_MODEL:
      return TT_STATUS_INVALID_PARAMETERS;
    case STAGE_ALIGNMENT:
      return TT_STATUS_INVALID_INPUT;
    case STAGE_START_TREES:
    case STAGE_SEARCH:
      return TT_STATUS_INTERNAL;
  }
  return TT_STATUS_INTERNAL;
}

// The fraction of the whole call at the start of each stage, and at its end the
// start of the next stage: the start trees and the search take most of the
// time.
double stage_progress(AnalysisStage stage, double fraction) {
  constexpr double kStageStarts[] = {0.0, 0.01, 0.02, 0.03, 0.4, 1.0};
  const auto index = static_cast<size_t>(stage);
  return kStageStarts[index] + fraction * (kStageStarts[index + 1] - kStageStarts[index]);
}

void handle_progress(void* ctx, AnalysisStage stage, double fraction) {
  auto* call = static_cast<Call*>(ctx);
  call->set_failure_status(stage_failure_status(stage));
  call->checkpoint(stage_progress(stage, fraction));
}

// While it exists, IQ-TREE reports its progress to the call. The destructor
// also restores the OpenMP settings of the process that IQ-TREE changes: the
// thread count of parallel regions and the nesting of active regions.
class Session {
 public:
  explicit Session(Call& call) {
#ifdef _OPENMP
    saved_threads_ = omp_get_max_threads();
    saved_active_levels_ = omp_get_max_active_levels();
#endif
    setProgressHandler(&handle_progress, &call);
  }

  ~Session() {
    setProgressHandler(nullptr, nullptr);
#ifdef _OPENMP
    omp_set_num_threads(saved_threads_);
    omp_set_max_active_levels(saved_active_levels_);
#endif
  }

  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

 private:
#ifdef _OPENMP
  int saved_threads_ = 1;
  int saved_active_levels_ = 1;
#endif
};

// Fail unless the archive can run with the thread count of a request.
void check_threads(uint32_t threads) {
#ifdef _OPENMP
  const auto cores = static_cast<uint32_t>(omp_get_num_procs());
  if (threads < 1 || threads > cores) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "IQ-TREE runs with 1 to " + std::to_string(cores) +
                                                    " threads (the CPU cores that OpenMP detects); the request asks for " +
                                                    std::to_string(threads));
  }
#else
  if (threads != 1) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "This IQ-TREE archive is built without OpenMP and runs with 1 thread (the OpenMP archive is "
                  "tt_iqtree_omp); the request asks for " +
                      std::to_string(threads));
  }
#endif
}

// The model argument of IQ-TREE. "MF" (ModelFinder alone) returns models
// without a tree.
std::string model_of(const tt_build_request& request) {
  const std::string_view model = view_of(request.model);
  if (model.empty()) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "IQ-TREE needs a model, for example GTR+G4 or MFP");
  }
  if (model == "MF") {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "The model MF selects a model without a tree; MFP selects a model and builds the tree");
  }
  return std::string(model);
}

// The option string of IQ-TREE: the sequence type DNA and the option tokens of
// the request, joined with spaces.
std::string options_of(const tt_build_request& request) {
  if (request.num_options != 0 && request.options == nullptr) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "The request has options but no option list");
  }
  std::string options = "-st DNA";
  for (size_t i = 0; i < request.num_options; ++i) {
    const tt_str& token_str = request.options[i];
    if (token_str.ptr == nullptr && token_str.len != 0) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, "Option " + std::to_string(i + 1) + " has a null pointer with a length");
    }
    const std::string_view token = view_of(token_str);
    const std::string label = "Option " + std::to_string(i + 1);
    if (token.empty()) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, label + " is empty");
    }
    for (const char c : token) {
      const auto byte = static_cast<unsigned char>(c);
      if (byte <= 0x20 || byte == 0x7F) {
        throw Failure(TT_STATUS_INVALID_PARAMETERS, label + " has a space or a control character");
      }
    }
    for (const std::string_view reserved : kRequestOptions) {
      if (token == reserved) {
        throw Failure(TT_STATUS_INVALID_PARAMETERS,
                      "The option " + std::string(token) +
                          " sets what the request sets: the alignment, the model, the seed, the threads, or the "
                          "sequence type");
      }
    }
    options += ' ';
    options += token;
  }
  return options;
}

// The tree of the YAML result of IQ-TREE: the value of "newick" in the
// structure "PhyloTree" (Checkpoint::dump: a structure is a line "<name>:",
// each of its keys a line " <key>: <value>").
std::string_view tree_of(std::string_view result) {
  constexpr std::string_view kStructure = "PhyloTree:";
  constexpr std::string_view kKey = " newick: ";
  bool in_structure = false;
  size_t start = 0;
  while (start < result.size()) {
    size_t end = result.find('\n', start);
    if (end == std::string_view::npos) {
      end = result.size();
    }
    std::string_view line = result.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    if (!line.empty() && line.front() != ' ') {
      in_structure = line == kStructure;
    } else if (in_structure && line.rfind(kKey, 0) == 0) {
      return line.substr(kKey.size());
    }
    start = end + 1;
  }
  throw Failure(TT_STATUS_INTERNAL, "The result of IQ-TREE has no tree (PhyloTree/newick)");
}

// Put the names of the request at the leaves of a tree whose leaves carry the
// sequence numbers (a number after "(" or "," and before ":", "," or ")").
std::string named_tree(std::string_view tree, const tt_build_request& request) {
  std::string named;
  named.reserve(tree.size() + request.num_sequences * 8);
  std::vector<bool> seen(request.num_sequences, false);
  size_t i = 0;
  while (i < tree.size()) {
    const char c = tree[i];
    named += c;
    ++i;
    if (c != '(' && c != ',') {
      continue;
    }
    size_t end = i;
    while (end < tree.size() && tree[end] >= '0' && tree[end] <= '9') {
      ++end;
    }
    if (end == i || end == tree.size() || (tree[end] != ':' && tree[end] != ',' && tree[end] != ')')) {
      continue;
    }
    const std::string number(tree.substr(i, end - i));
    const unsigned long long index = std::stoull(number);
    if (index >= request.num_sequences || seen[index]) {
      throw Failure(TT_STATUS_INTERNAL, "The tree of IQ-TREE has an unknown or repeated leaf " + number);
    }
    seen[index] = true;
    named += view_of(request.names[index]);
    i = end;
  }
  for (size_t k = 0; k < seen.size(); ++k) {
    if (!seen[k]) {
      throw Failure(TT_STATUS_INTERNAL, "The tree of IQ-TREE has no leaf for sequence " + std::to_string(k + 1));
    }
  }
  return named;
}

void build(const tt_build_request& request, Call& call, std::string& newick) {
  check_threads(request.num_threads);
  if (request.seed > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "IQ-TREE takes a seed below 2^31; the request has " + std::to_string(request.seed));
  }
  const std::string model = model_of(request);
  const std::string options = options_of(request);
  check_alignment(request, kMinSequences);

  std::vector<std::string> name_storage(request.num_sequences);
  std::vector<std::string> sequence_storage(request.num_sequences);
  std::vector<const char*> names(request.num_sequences);
  std::vector<const char*> sequences(request.num_sequences);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    name_storage[i] = "s" + std::to_string(i);
    sequence_storage[i] = std::string(view_of(request.sequences[i]));
    names[i] = name_storage[i].c_str();
    sequences[i] = sequence_storage[i].c_str();
  }
  StringArray name_array{names.data(), names.size()};
  StringArray sequence_array{sequences.data(), sequences.size()};

  const Session session(call);
  call.set_failure_status(TT_STATUS_INVALID_PARAMETERS);
  call.checkpoint(0);
  const std::string result =
      build_tree_with_exceptions(name_array, sequence_array, model.c_str(), static_cast<int>(request.seed), 0,
                                 static_cast<int>(request.num_threads), options.c_str());
  call.set_failure_status(TT_STATUS_INTERNAL);
  newick = named_tree(tree_of(result), request);
  if (newick.empty()) {
    throw Failure(TT_STATUS_INTERNAL, "The result of IQ-TREE has an empty tree");
  }
  if (newick.back() != ';') {
    newick += ';';
  }
  call.checkpoint(1);
}

}  // namespace

extern "C" tt_status tt_iqtree_build(const tt_build_request* request, tt_build_result* result) {
  return run_build(busy, kVersion, request, result,
                   [request](Call& call, std::string& newick) { build(*request, call, newick); });
}

extern "C" void tt_iqtree_free_result(tt_build_result* result) { free_result(result); }
