// The tt_build.h interface of CMAPLE: tt_cmaple_build() and
// tt_cmaple_free_result().
//
// The shim writes the alignment as FASTA into a stream that CMAPLE reads, builds
// the model and a tree with the seed of the request through the typed C++ API of
// CMAPLE, runs the inference with the defaults of the cmaple program (normal
// tree search, no shallow search, bifurcating tree), and returns the tree in
// Newick format. An archive built without OpenMP runs with 1 thread; with
// OpenMP, it runs with the thread count of the request, at most the CPU cores
// that OpenMP detects, as the cmaple program does with -nt: the parallel
// placement and the parallel tree search both take the count.
//
// TT_LIBRARY_COMMIT names the upstream commit of the build (scripts/main).
#include "tt_shim.hpp"

#include <cmaple_config.h>

#include <atomic>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include "maple/cmaple.h"

#ifdef _OPENMP
#include <omp.h>
#endif

#ifndef TT_LIBRARY_COMMIT
#error "TT_LIBRARY_COMMIT names the upstream commit of CMAPLE"
#endif

#define TT_STRINGIFY(x) #x
#define TT_EXPAND(x) TT_STRINGIFY(x)

namespace {

#ifdef _OPENMP
#define TT_THREADING ", OpenMP"
#else
#define TT_THREADING ""
#endif

constexpr const char* kVersion = "CMAPLE " TT_EXPAND(cmaple_VERSION_MAJOR) "." TT_EXPAND(
    cmaple_VERSION_MINOR) cmaple_VERSION_PATCH " (" TT_LIBRARY_COMMIT TT_THREADING ")";

// CMAPLE needs 3 sequences to start its placement.
constexpr size_t kMinSequences = 3;

std::atomic<bool> busy{false};

void handle_progress(void* ctx, double fraction) { static_cast<Call*>(ctx)->checkpoint(fraction); }

// While it exists, CMAPLE reports its progress to the call and prints its steps
// (the medium verbose mode), which the stream capture sends to the log. The
// destructor also restores the OpenMP settings of the process that CMAPLE
// changes: the thread count of parallel regions and the nesting of active
// regions.
class Session {
 public:
  explicit Session(Call& call) : saved_verbose_mode_(cmaple::verbose_mode) {
#ifdef _OPENMP
    saved_threads_ = omp_get_max_threads();
    saved_active_levels_ = omp_get_max_active_levels();
#endif
    cmaple::verbose_mode = cmaple::VB_MED;
    cmaple::setProgressHandler(&handle_progress, &call);
  }

  ~Session() {
    cmaple::setProgressHandler(nullptr, nullptr);
    cmaple::verbose_mode = saved_verbose_mode_;
#ifdef _OPENMP
    omp_set_num_threads(saved_threads_);
    omp_set_max_active_levels(saved_active_levels_);
#endif
  }

  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

 private:
  cmaple::VerboseMode saved_verbose_mode_;
#ifdef _OPENMP
  int saved_threads_ = 1;
  int saved_active_levels_ = 1;
#endif
};

cmaple::ModelBase::SubModel dna_model(std::string_view name) {
  if (name == "JC") {
    return cmaple::ModelBase::JC;
  }
  if (name == "GTR") {
    return cmaple::ModelBase::GTR;
  }
  if (name == "UNREST") {
    return cmaple::ModelBase::UNREST;
  }
  throw Failure(TT_STATUS_INVALID_PARAMETERS,
                "CMAPLE has no DNA model \"" + std::string(name) + "\"; its DNA models are JC, GTR, and UNREST");
}

std::string fasta_of(const tt_build_request& request) {
  size_t size = 0;
  for (size_t i = 0; i < request.num_sequences; ++i) {
    size += request.names[i].len + request.sequences[i].len + 3;
  }
  std::string fasta;
  fasta.reserve(size);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    fasta += '>';
    fasta += view_of(request.names[i]);
    fasta += '\n';
    fasta += view_of(request.sequences[i]);
    fasta += '\n';
  }
  return fasta;
}

// Fail unless the archive can run with the thread count of a request.
void check_threads(uint32_t threads) {
#ifdef _OPENMP
  const auto cores = static_cast<uint32_t>(omp_get_num_procs());
  if (threads < 1 || threads > cores) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS, "CMAPLE runs with 1 to " + std::to_string(cores) +
                                                    " threads (the CPU cores that OpenMP detects); the request asks for " +
                                                    std::to_string(threads));
  }
#else
  if (threads != 1) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "This CMAPLE archive is built without OpenMP and runs with 1 thread (the OpenMP archive is "
                  "tt_cmaple_omp); the request asks for " +
                      std::to_string(threads));
  }
#endif
}

void build(const tt_build_request& request, Call& call, std::string& newick) {
  check_threads(request.num_threads);
  if (request.num_options != 0) {
    throw Failure(TT_STATUS_INVALID_PARAMETERS,
                  "CMAPLE takes no options; the request has " + std::to_string(request.num_options));
  }
  const cmaple::ModelBase::SubModel sub_model = dna_model(parameter_text(request.model, "The model"));
  check_alignment(request, kMinSequences);

  const Session session(call);
  call.checkpoint(0);

  call.set_failure_status(TT_STATUS_INVALID_INPUT);
  cmaple::Alignment alignment;
  {
    std::istringstream input(fasta_of(request));
    alignment.read(input, "", cmaple::Alignment::IN_FASTA, cmaple::SeqRegion::SEQ_DNA);
  }

  call.set_failure_status(TT_STATUS_INVALID_PARAMETERS);
  cmaple::Model model(sub_model, cmaple::SeqRegion::SEQ_DNA);

  std::unique_ptr<cmaple::Params> params = cmaple::ParamsBuilder().withRandomSeed(request.seed).build();
  // The thread count of the parallel placement, which takes it from the
  // parameters, while the tree search takes the argument of infer().
  params->num_threads = request.num_threads;
  const cmaple::Tree::TreeSearchType search = cmaple::Tree::parseTreeSearchType(params->tree_search_type_str);
  const bool shallow_search = params->shallow_tree_search;
  const cmaple::Tree::TreeType tree_type = cmaple::Tree::parseTreeType(params->tree_format_str);

  call.set_failure_status(TT_STATUS_INVALID_INPUT);
  cmaple::Tree tree(&alignment, &model, std::string(), false, std::move(params));

  call.set_failure_status(TT_STATUS_INTERNAL);
  tree.infer(static_cast<int>(request.num_threads), search, shallow_search, false, std::cout);
  newick = tree.exportNewick(tree_type);
  call.checkpoint(1);
}

}  // namespace

extern "C" tt_status tt_cmaple_build(const tt_build_request* request, tt_build_result* result) {
  return run_build(busy, kVersion, request, result,
                   [request](Call& call, std::string& newick) { build(*request, call, newick); });
}

extern "C" void tt_cmaple_free_result(tt_build_result* result) { free_result(result); }
