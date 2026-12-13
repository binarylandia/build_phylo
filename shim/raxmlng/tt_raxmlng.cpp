// The tt_build.h interface of RAxML-NG: tt_raxmlng_build() and
// tt_raxmlng_free_result().
//
// The shim calls the library entry of RAxML-NG (raxml_library::build_tree(),
// patches/raxmlng/0001) with the sequences of the request under the names @0,
// @1, ..., the model of the request as --model, the checked option tokens of
// the request, --seed <seed>, and --threads <threads>; the entry adds --search,
// --data-type dna, --nofiles, and --force perf_threads. The shim puts the names
// of the request at the leaves of the tree that the entry returns. RAxML-NG
// writes its log to a stream of the shim, which sends each line to the log
// callback and keeps the lines that start with ERROR for the message of a
// failure. The progress handler of the entry (patches/raxmlng/0008) reports
// the stage of the call, which decides the status of an error, and gives the
// consumer its points to cancel.
//
// The archive without threads (libtt_raxmlng.a) runs with 1 thread. The
// archive with threads (libtt_raxmlng_pthreads.a, built with _RAXML_PTHREADS)
// runs with the thread count of the request, at most the hardware threads that
// std::thread::hardware_concurrency() reports.
//
// TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the RAxML-NG version and the
// upstream commit of the build (shim/raxmlng/CMakeLists.txt).
#include "tt_shim.hpp"

#pragma GCC visibility push(default)
#include <tt_raxmlng.h>
#pragma GCC visibility pop

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <ostream>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "library.hpp"

#if !defined(TT_LIBRARY_VERSION) || !defined(TT_LIBRARY_COMMIT)
#error "TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the version and the upstream commit of RAxML-NG"
#endif

namespace {

#ifdef _RAXML_PTHREADS
#define TT_THREADING ", pthreads"
#else
#define TT_THREADING ""
#endif

constexpr const char* kVersion = "RAxML-NG " TT_LIBRARY_VERSION " (" TT_LIBRARY_COMMIT TT_THREADING ")";

// The largest seed: RAxML-NG reads --seed as a non-negative int.
constexpr uint64_t kMaxSeed = static_cast<uint64_t>(std::numeric_limits<int32_t>::max());

// The largest count of random or parsimony start trees: RAxML-NG adds the
// counts of both kinds as unsigned int.
constexpr uint64_t kMaxStartTrees = static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) / 2;

// The range of the parsimony trees of the difficulty prediction: CPythia
// compares at least 2 trees.
constexpr uint64_t kMinPythiaTrees = 2;
constexpr uint64_t kMaxPythiaTrees = 65535;

// The smallest minimum branch length: RAxML-NG writes the branch lengths with
// as many decimals as the minimum needs.
constexpr double kMinBranchLength = 1e-300;

// The defaults of --blmin and --blmax (RAXML_BRLEN_MIN, RAXML_BRLEN_MAX).
constexpr double kDefaultBranchLengthMin = 1e-6;
constexpr double kDefaultBranchLengthMax = 100.;

// The most ERROR lines of the log that the message of a failure repeats.
constexpr size_t kMaxErrorLines = 20;

// The kinds of values of the options.
enum class Value {
  kNone,
  kKeyword,
  kPositiveReal,
  kNonNegativeReal,
  kPositiveRealOrOff,
  kBranchLengthMin,
  kSprRadius,
  kPythiaTrees,
  kStartTrees,
  kOutgroup,
};

// An option that a request may pass to RAxML-NG, with the kind of its value
// and, for keywords, the values it takes.
struct AllowedOption {
  std::string_view name;
  Value value;
  std::vector<std::string_view> keywords;
};

// The options of a tree search that a request may pass, each at most once
// except --extra. Every other option of RAxML-NG stays out, because some read
// or write files, and others select another command or change what the result
// means.
const std::vector<AllowedOption>& allowed_options() {
  static const std::vector<AllowedOption> options = {
      {"--fast", Value::kNone, {}},
      {"--opt-topology", Value::kKeyword, {"adaptive", "adafast", "simplified", "classic", "nni", "rbs", "none"}},
      {"--nni-tolerance", Value::kPositiveReal, {}},
      {"--nni-epsilon", Value::kPositiveReal, {}},
      {"--stop-rule", Value::kKeyword, {"off", "kh", "kh-mult", "sn-rell", "sn-normal"}},
      {"--tree", Value::kStartTrees, {}},
      {"--pythia-trees", Value::kPythiaTrees, {}},
      {"--lh-epsilon", Value::kPositiveReal, {}},
      {"--lh-epsilon-triplet", Value::kNonNegativeReal, {}},
      {"--spr-radius", Value::kSprRadius, {}},
      {"--spr-cutoff", Value::kPositiveRealOrOff, {}},
      {"--blmin", Value::kBranchLengthMin, {}},
      {"--blmax", Value::kPositiveReal, {}},
      {"--blopt", Value::kKeyword, {"nr_fast", "nr_safe", "nr_oldfast", "nr_oldsafe", "nr_fallback", "nr_global"}},
      {"--opt-model", Value::kKeyword, {"on", "off"}},
      {"--opt-branches", Value::kKeyword, {"on", "off"}},
      {"--opt-freerate", Value::kKeyword, {"auto", "em-bfgs", "em-brent", "lbfgsb"}},
      {"--pat-comp", Value::kKeyword, {"on", "off"}},
      {"--site-repeats", Value::kKeyword, {"on", "off"}},
      {"--tip-inner", Value::kKeyword, {"on", "off"}},
      {"--rate-scalers", Value::kKeyword, {"on", "off"}},
      {"--outgroup", Value::kOutgroup, {}},
      {"--extra", Value::kKeyword,
       {"pars-spr", "pars-nospr", "brlen-start-pars", "brlen-start-fixed", "seq-allgap-keep", "seq-allgap-remove",
        "seq-allgap-error", "seq-dup-keep", "seq-dup-regraft", "seq-dup-remove", "seq-dup-error"}},
  };
  return options;
}

// The group of a value of --extra: a request sets each group at most once.
std::string_view extra_group(std::string_view keyword) {
  if (keyword == "pars-spr" || keyword == "pars-nospr") {
    return "pars-spr, pars-nospr";
  }
  if (keyword.rfind("brlen-start-", 0) == 0) {
    return "brlen-start-pars, brlen-start-fixed";
  }
  if (keyword.rfind("seq-allgap-", 0) == 0) {
    return "seq-allgap-keep, seq-allgap-remove, seq-allgap-error";
  }
  return "seq-dup-keep, seq-dup-regraft, seq-dup-remove, seq-dup-error";
}

std::atomic<bool> busy{false};

Failure invalid_parameters(const std::string& message) { return Failure(TT_STATUS_INVALID_PARAMETERS, message); }

// The status of an error in each stage of a call.
tt_status status_of(raxml_library::Stage stage) {
  switch (stage) {
    case raxml_library::Stage::options:
    case raxml_library::Stage::model:
      return TT_STATUS_INVALID_PARAMETERS;
    case raxml_library::Stage::alignment:
      return TT_STATUS_INVALID_INPUT;
    case raxml_library::Stage::search:
      return TT_STATUS_INTERNAL;
  }
  return TT_STATUS_INTERNAL;
}

// Fail unless the archive can run with the thread count of a request.
void check_threads(uint32_t threads) {
#ifdef _RAXML_PTHREADS
  const unsigned int hardware = std::max(1u, std::thread::hardware_concurrency());
  if (threads < 1 || threads > hardware) {
    throw invalid_parameters("RAxML-NG runs with 1 to " + std::to_string(hardware) +
                             " threads (the hardware threads of the host); the request asks for " +
                             std::to_string(threads));
  }
#else
  if (threads != 1) {
    throw invalid_parameters(
        "This RAxML-NG archive is built without threads and runs with 1 thread (the archive with threads is "
        "tt_raxmlng_pthreads); the request asks for " +
        std::to_string(threads));
  }
#endif
}

// The value of a decimal count without sign or leading zero, or 0 when the text
// is no such count or exceeds max.
uint64_t count_of(std::string_view text, uint64_t max) {
  if (text.empty() || text.size() > 19 || text[0] == '0') {
    return 0;
  }
  uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return 0;
    }
    value = value * 10 + static_cast<uint64_t>(c - '0');
  }
  return value <= max ? value : 0;
}

// The value of a finite decimal number without sign, such as 10, 0.5, .5, or
// 1e-6, which RAxML-NG reads with %lf; false for any other text, including
// nan, inf, and hexadecimal numbers, which %lf also reads.
bool real_of(std::string_view text, double& value) {
  if (text.empty() || text.size() > 64 || !((text[0] >= '0' && text[0] <= '9') || text[0] == '.')) {
    return false;
  }
  for (const char c : text) {
    const bool digit = c >= '0' && c <= '9';
    if (!digit && c != '.' && c != 'e' && c != 'E' && c != '+' && c != '-') {
      return false;
    }
  }
  const std::string copy(text);
  char* end = nullptr;
  errno = 0;
  value = std::strtod(copy.c_str(), &end);
  return end == copy.c_str() + copy.size() && errno == 0 && std::isfinite(value);
}

// The names of a request with their sequence numbers.
using NameIndex = std::unordered_map<std::string_view, size_t>;

NameIndex index_of(const tt_build_request& request) {
  NameIndex index;
  index.reserve(request.num_sequences);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    index.emplace(view_of(request.names[i]), i);
  }
  return index;
}

// The mark of the names of the sequences in RAxML-NG. No text of a request that
// reaches RAxML-NG holds it: the model check rejects it, and the option values
// are numbers, keywords, and these names, so every mark with a number in the
// output of RAxML-NG names a sequence.
constexpr char kNameMark = '@';

// The name of sequence i in RAxML-NG.
std::string library_name(size_t i) { return kNameMark + std::to_string(i); }

// The value of --tree: auto, or a comma-separated list of rand{<count>} and
// pars{<count>}, each kind at most once. RAxML-NG reads any other text as the
// name of a tree file.
std::string start_trees_of(std::string_view value, const std::string& label) {
  if (value == "auto") {
    return std::string(value);
  }
  bool seen_random = false;
  bool seen_parsimony = false;
  size_t start = 0;
  while (start <= value.size()) {
    const size_t comma = std::min(value.find(',', start), value.size());
    const std::string_view item = value.substr(start, comma - start);
    bool* seen = nullptr;
    std::string_view count;
    if (item.rfind("rand{", 0) == 0 && item.size() > 6 && item.back() == '}') {
      seen = &seen_random;
      count = item.substr(5, item.size() - 6);
    } else if (item.rfind("pars{", 0) == 0 && item.size() > 6 && item.back() == '}') {
      seen = &seen_parsimony;
      count = item.substr(5, item.size() - 6);
    }
    if (seen == nullptr || *seen || count_of(count, kMaxStartTrees) == 0) {
      throw invalid_parameters(label + " needs auto, or rand{<count>} and pars{<count>} with counts from 1 to " +
                               std::to_string(kMaxStartTrees) + ", each at most once and separated by a comma; the " +
                               "request has \"" + std::string(value) + "\"");
    }
    *seen = true;
    start = comma + 1;
  }
  return std::string(value);
}

// The value of --outgroup with the names of RAxML-NG: a comma-separated list of
// distinct names of the request.
std::string outgroup_of(std::string_view value, const NameIndex& names, const std::string& label) {
  std::string outgroup;
  std::vector<size_t> seen;
  size_t start = 0;
  while (start <= value.size()) {
    const size_t comma = std::min(value.find(',', start), value.size());
    const std::string_view name = value.substr(start, comma - start);
    const auto found = names.find(name);
    if (found == names.end()) {
      throw invalid_parameters(label + " names \"" + std::string(name) + "\", which is no sequence of the request");
    }
    if (std::find(seen.begin(), seen.end(), found->second) != seen.end()) {
      throw invalid_parameters(label + " names \"" + std::string(name) + "\" twice");
    }
    seen.push_back(found->second);
    outgroup += (outgroup.empty() ? "" : ",") + library_name(found->second);
    start = comma + 1;
  }
  return outgroup;
}

// The arguments of RAxML-NG for a request, and whether they remove sequences
// from the tree.
struct Arguments {
  std::vector<std::string> tokens;
  bool removes_sequences = false;
};

// Check a value of an option and return it as RAxML-NG takes it.
std::string value_of(const AllowedOption& option, std::string_view value, const std::string& label,
                     const NameIndex& names, std::vector<double>& branch_lengths) {
  double real = 0.;
  const std::string quoted = "; the request has \"" + std::string(value) + "\"";
  switch (option.value) {
    case Value::kNone:
      break;
    case Value::kKeyword:
      if (std::find(option.keywords.begin(), option.keywords.end(), value) == option.keywords.end()) {
        std::string list;
        for (const auto& keyword : option.keywords) {
          list += (list.empty() ? "" : ", ") + std::string(keyword);
        }
        throw invalid_parameters(label + " needs one of " + list + quoted);
      }
      return std::string(value);
    case Value::kPositiveReal:
      if (!real_of(value, real) || real <= 0.) {
        throw invalid_parameters(label + " needs a decimal number above 0" + quoted);
      }
      if (option.name == "--blmax") {
        branch_lengths[1] = real;
      }
      return std::string(value);
    case Value::kNonNegativeReal:
      if (!real_of(value, real)) {
        throw invalid_parameters(label + " needs a decimal number from 0" + quoted);
      }
      return std::string(value);
    case Value::kPositiveRealOrOff:
      if (value != "off" && (!real_of(value, real) || real <= 0.)) {
        throw invalid_parameters(label + " needs off or a decimal number above 0" + quoted);
      }
      return std::string(value);
    case Value::kBranchLengthMin:
      if (!real_of(value, real) || real < kMinBranchLength) {
        throw invalid_parameters(label + " needs a decimal number from 1e-300" + quoted);
      }
      branch_lengths[0] = real;
      return std::string(value);
    case Value::kSprRadius:
      if (count_of(value, static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) == 0) {
        throw invalid_parameters(label + " needs a count from 1 to " +
                                 std::to_string(std::numeric_limits<int32_t>::max()) + quoted);
      }
      return std::string(value);
    case Value::kPythiaTrees:
      if (count_of(value, kMaxPythiaTrees) < kMinPythiaTrees) {
        throw invalid_parameters(label + " needs a count from " + std::to_string(kMinPythiaTrees) + " to " +
                                 std::to_string(kMaxPythiaTrees) + quoted);
      }
      return std::string(value);
    case Value::kStartTrees:
      return start_trees_of(value, label);
    case Value::kOutgroup:
      return outgroup_of(value, names, label);
  }
  return std::string(value);
}

// The arguments of RAxML-NG: --model and the model of the request, the options
// of the request from allowed_options() with their values, then --seed and
// --threads.
Arguments arguments_of(const tt_build_request& request, const NameIndex& names) {
  const std::string_view model = parameter_text(request.model, "The model");
  if (model.empty()) {
    throw invalid_parameters("RAxML-NG needs a model, such as GTR+G4, or DNA for the model selection");
  }
  if (model.find(kNameMark) != std::string_view::npos) {
    throw invalid_parameters("A RAxML-NG model has no " + std::string(1, kNameMark) + ": " + std::string(model));
  }
  if (request.num_options != 0 && request.options == nullptr) {
    throw invalid_parameters("The request has options but no option list");
  }
  if (request.seed > kMaxSeed) {
    throw invalid_parameters("RAxML-NG takes a seed from 0 to " + std::to_string(kMaxSeed) + "; the request has " +
                             std::to_string(request.seed));
  }

  Arguments arguments;
  arguments.tokens = {"--model", std::string(model)};
  std::vector<std::string_view> seen;
  std::vector<std::string_view> extra_groups;
  // The minimum and the maximum branch length, by default those of RAxML-NG
  std::vector<double> branch_lengths = {kDefaultBranchLengthMin, kDefaultBranchLengthMax};
  for (size_t i = 0; i < request.num_options; ++i) {
    const std::string_view token = parameter_text(request.options[i], "Option " + std::to_string(i + 1));
    const auto& options = allowed_options();
    const auto option = std::find_if(options.begin(), options.end(),
                                     [&](const AllowedOption& allowed) { return allowed.name == token; });
    if (option == options.end()) {
      std::string list;
      for (const auto& allowed : options) {
        list += (list.empty() ? "" : ", ") + std::string(allowed.name);
      }
      throw invalid_parameters("RAxML-NG takes only the options " + list + "; the request has \"" +
                               std::string(token) + "\"");
    }
    if (option->name != "--extra" && std::find(seen.begin(), seen.end(), option->name) != seen.end()) {
      throw invalid_parameters("The option " + std::string(token) + " occurs twice");
    }
    seen.push_back(option->name);
    arguments.tokens.emplace_back(token);
    if (option->value == Value::kNone) {
      continue;
    }
    if (++i == request.num_options) {
      throw invalid_parameters("The option " + std::string(token) + " needs a value");
    }
    const std::string label = "The value of " + std::string(token);
    const std::string_view value = parameter_text(request.options[i], label);
    arguments.tokens.push_back(value_of(*option, value, label, names, branch_lengths));
    if (option->name == "--extra") {
      const std::string_view group = extra_group(value);
      if (std::find(extra_groups.begin(), extra_groups.end(), group) != extra_groups.end()) {
        throw invalid_parameters("The values " + std::string(group) + " of --extra exclude each other");
      }
      extra_groups.push_back(group);
      arguments.removes_sequences |= value == "seq-allgap-remove" || value == "seq-dup-remove";
    }
  }
  if (branch_lengths[0] >= branch_lengths[1]) {
    throw invalid_parameters("The minimum branch length (--blmin, by default 1e-6) must be below the maximum (--blmax, "
                             "by default 100)");
  }
  arguments.tokens.insert(arguments.tokens.end(), {"--seed", std::to_string(request.seed), "--threads",
                                                   std::to_string(request.num_threads)});
  return arguments;
}

// Replace each name of a sequence in RAxML-NG (library_name()) by the name of
// the request.
std::string with_request_names(const std::string& text, const tt_build_request& request) {
  std::string named;
  named.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    if (text[i] == kNameMark) {
      size_t end = i + 1;
      size_t index = 0;
      bool fits = true;
      while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
        fits = fits && index <= (request.num_sequences - 1) / 10;
        index = index * 10 + static_cast<size_t>(text[end] - '0');
        ++end;
      }
      const bool digits = end > i + 1 && (end == i + 2 || text[i + 1] != '0');
      if (digits && fits && index < request.num_sequences) {
        named += view_of(request.names[index]);
        i = end;
        continue;
      }
    }
    named.push_back(text[i]);
    ++i;
  }
  return named;
}

// The log stream of RAxML-NG: sends each line to the log callback, at the level
// that its prefix names (ERROR, WARNING), else at the info level, skips blank
// lines, and keeps the ERROR lines, with the names of the request for the
// sequence names of RAxML-NG. Several threads of RAxML-NG write at once, so
// each thread collects its own line.
class LibraryLog : public std::streambuf {
 public:
  LibraryLog(const Call& call, const tt_build_request& request) : call_(call), request_(request) {}

  // Send the last line of every thread, also without a line end.
  void flush_pending() {
    std::map<std::thread::id, std::string> pending;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      pending.swap(pending_);
    }
    for (auto& entry : pending) {
      emit(entry.second);
    }
  }

  // The message of a failure: the ERROR lines of the log without their
  // prefix, then the text of the exception, unless the last ERROR line says
  // it.
  std::string failure_message(const std::string& what) {
    flush_pending();
    const std::lock_guard<std::mutex> lock(mutex_);
    std::string message;
    for (const auto& line : errors_) {
      message += line + "\n";
    }
    const std::string text = trimmed(with_request_names(what, request_));
    if (errors_.empty() || errors_.back() != text) {
      message += text;
    } else if (!message.empty()) {
      message.pop_back();
    }
    return message;
  }

 protected:
  int_type overflow(int_type c) override {
    if (traits_type::eq_int_type(c, traits_type::eof())) {
      return traits_type::not_eof(c);
    }
    const char ch = traits_type::to_char_type(c);
    xsputn(&ch, 1);
    return c;
  }

  std::streamsize xsputn(const char* data, std::streamsize count) override {
    std::vector<std::string> lines;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      std::string& line = pending_[std::this_thread::get_id()];
      for (std::streamsize i = 0; i < count; ++i) {
        if (data[i] == '\n') {
          lines.emplace_back();
          lines.back().swap(line);
        } else {
          line.push_back(data[i]);
        }
      }
    }
    for (std::string& line : lines) {
      emit(line);
    }
    return count;
  }

 private:
  void emit(std::string& line) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    line = with_request_names(line, request_);
    const std::string text = trimmed(line);
    if (text.empty()) {
      return;
    }
    tt_log_level level = TT_LOG_INFO;
    if (text.rfind("ERROR", 0) == 0) {
      level = TT_LOG_ERROR;
      std::string error = text.substr(5);
      if (!error.empty() && error[0] == ':') {
        error.erase(0, 1);
      }
      error = trimmed(error);
      const std::lock_guard<std::mutex> lock(mutex_);
      if (!error.empty() && errors_.size() < kMaxErrorLines) {
        errors_.push_back(error);
      }
    } else if (text.rfind("WARNING", 0) == 0) {
      level = TT_LOG_WARNING;
    }
    call_.log(level, line);
  }

  const Call& call_;
  const tt_build_request& request_;
  std::mutex mutex_;
  std::map<std::thread::id, std::string> pending_;
  std::vector<std::string> errors_;
};

// Put the names of the request at the leaves of a tree whose leaves carry the
// names of library_name() (a name after "(" or "," and before ":", "," or ")"). Every
// sequence of the request must be a leaf, unless the arguments remove
// sequences.
std::string named_tree(std::string_view tree, const tt_build_request& request, bool removes_sequences) {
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
    if (i == tree.size() || tree[i] != kNameMark) {
      continue;
    }
    size_t end = i + 1;
    while (end < tree.size() && tree[end] >= '0' && tree[end] <= '9') {
      ++end;
    }
    if (end == i + 1 || end == tree.size() || (tree[end] != ':' && tree[end] != ',' && tree[end] != ')')) {
      throw Failure(TT_STATUS_INTERNAL, "The tree of RAxML-NG has a leaf with an unknown name at offset " +
                                            std::to_string(i));
    }
    const std::string number(tree.substr(i + 1, end - i - 1));
    const uint64_t index = number == "0" ? 0 : count_of(number, request.num_sequences - 1);
    if ((index == 0 && number != "0") || seen[index]) {
      throw Failure(TT_STATUS_INTERNAL, std::string("The tree of RAxML-NG has an unknown or repeated leaf ") + kNameMark + number);
    }
    seen[index] = true;
    named += view_of(request.names[index]);
    i = end;
  }
  for (size_t k = 0; k < seen.size() && !removes_sequences; ++k) {
    if (!seen[k]) {
      throw Failure(TT_STATUS_INTERNAL, "The tree of RAxML-NG has no leaf for sequence " + std::to_string(k + 1));
    }
  }
  return named;
}

void build(const tt_build_request& request, Call& call, std::string& newick) {
  call.set_failure_status(TT_STATUS_INVALID_PARAMETERS);
  check_threads(request.num_threads);
  check_alignment(request, 1);
  const NameIndex names = index_of(request);
  Arguments arguments = arguments_of(request, names);

  raxml_library::Request library_request;
  library_request.arguments = std::move(arguments.tokens);
  library_request.labels.reserve(request.num_sequences);
  library_request.sequences.reserve(request.num_sequences);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    library_request.labels.push_back(library_name(i));
    library_request.sequences.emplace_back(view_of(request.sequences[i]));
  }
  LibraryLog log(call, request);
  std::ostream log_stream(&log);
  library_request.log = &log_stream;
  library_request.progress = [&call](raxml_library::Stage stage, double fraction) {
    call.set_failure_status(status_of(stage));
    call.checkpoint(fraction);
  };

  call.checkpoint(0);
  std::string tree;
  try {
    tree = raxml_library::build_tree(library_request);
  } catch (const Cancelled&) {
    throw;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& e) {
    throw Failure(call.failure_status(), log.failure_message(e.what()));
  }
  log.flush_pending();
  tree = trimmed(tree);
  if (tree.empty()) {
    throw Failure(TT_STATUS_INTERNAL, "RAxML-NG returned an empty tree");
  }
  newick = named_tree(tree, request, arguments.removes_sequences);
  if (newick.back() != ';') {
    newick += ';';
  }
  call.checkpoint(1);
}

}  // namespace

extern "C" tt_status tt_raxmlng_build(const tt_build_request* request, tt_build_result* result) {
  return run_build(busy, kVersion, request, result,
                   [request](Call& call, std::string& newick) { build(*request, call, newick); });
}

extern "C" void tt_raxmlng_free_result(tt_build_result* result) { free_result(result); }
