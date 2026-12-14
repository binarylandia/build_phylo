// The tt_build.h interface of RAxML 8: tt_raxml8_build() and
// tt_raxml8_free_result().
//
// The shim checks the request (include/tt_raxml8.h) and calls the library
// entry of RAxML 8 (raxmlLibraryBuild(), patches/raxml8/0001) with the names
// and sequences of the request, the model as -m, the seed as -p, the thread
// count as -T in the archive with threads, and the checked option tokens; the
// entry adds -s and -n. The entry sends the lines that RAxML writes to the log
// callback, asks the checkpoint of the shim for progress and cancel on the
// calling thread, and returns the status of a failure with the error report of
// RAxML as its message.
//
// TT_LIBRARY_VERSION and TT_LIBRARY_COMMIT name the RAxML version and the
// upstream commit of the build, and RAXML8_PTHREADS the archive with threads
// (shim/raxml8/CMakeLists.txt).
#include "tt_shim.hpp"

#pragma GCC visibility push(default)
#include <tt_raxml8.h>
#pragma GCC visibility pop

#include "library.h"

#if defined(_WIN32) && defined(__x86_64__)
#include <xmmintrin.h>
#elif !defined(__EMSCRIPTEN__)
#include <cfenv>
#endif
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {

#ifdef RAXML8_PTHREADS
constexpr const char* kVersion = "RAxML " TT_LIBRARY_VERSION " (" TT_LIBRARY_COMMIT ", threads)";
#else
constexpr const char* kVersion = "RAxML " TT_LIBRARY_VERSION " (" TT_LIBRARY_COMMIT ")";
#endif

// Marks a running call: the library runs one call at a time.
std::atomic<bool> busy{false};

// The longest name that RAxML 8 reads (nmlngth - 1 in axml.h).
constexpr size_t kMaxNameBytes = 255;

// The DNA models of RAxML 8 (modelExists() in axml.c).
const std::set<std::string_view> kModels = {
    "GTRCAT",     "GTRCATX",       "GTRCATI",     "GTRCATIX",      "GTRGAMMA",   "GTRGAMMAX",
    "GTRGAMMAI",  "GTRGAMMAIX",    "ASC_GTRCAT",  "ASC_GTRCATX",   "ASC_GTRGAMMA", "ASC_GTRGAMMAX"};

// The options without a value.
const std::set<std::string_view> kFlags = {"-y", "-X", "-d", "-F", "-V", "-u", "-D", "-H", "-U", "-O",
                                           "--no-bfgs", "--JC69", "--K80", "--HKY85"};

// The options with a value, in the order of the message that lists them.
const std::vector<std::string_view> kValueOptions = {"-f", "-N", "-c", "-e", "-i", "-o", "--asc-corr"};

Failure invalid_parameters(const std::string& message) { return Failure(TT_STATUS_INVALID_PARAMETERS, message); }

std::string quoted(std::string_view text) { return "\"" + std::string(text) + "\""; }

// The whole number of a token: decimal digits without sign or leading zero,
// from min to max.
uint64_t count_of(std::string_view option, std::string_view value, uint64_t min, uint64_t max) {
  const auto fail = [&]() {
    return invalid_parameters(std::string(option) + " takes a whole number from " + std::to_string(min) + " to " +
                              std::to_string(max) + "; the request has " + quoted(value));
  };
  if (value.empty() || value.size() > 19 || (value.size() > 1 && value[0] == '0')) {
    throw fail();
  }
  uint64_t number = 0;
  for (const char c : value) {
    if (c < '0' || c > '9') {
      throw fail();
    }
    number = number * 10 + static_cast<uint64_t>(c - '0');
  }
  if (number < min || number > max) {
    throw fail();
  }
  return number;
}

// The number of a token: a finite decimal number without sign, at least min.
double number_of(std::string_view option, std::string_view value, double min, const std::string& min_text) {
  const auto fail = [&]() {
    return invalid_parameters(std::string(option) + " takes a decimal number of " + min_text +
                              " or above; the request has " + quoted(value));
  };
  size_t i = 0;
  size_t digits = 0;
  while (i < value.size() && value[i] >= '0' && value[i] <= '9') {
    ++i;
    ++digits;
  }
  if (i < value.size() && value[i] == '.') {
    ++i;
    while (i < value.size() && value[i] >= '0' && value[i] <= '9') {
      ++i;
      ++digits;
    }
  }
  if (digits == 0) {
    throw fail();
  }
  if (i < value.size() && (value[i] == 'e' || value[i] == 'E')) {
    ++i;
    if (i < value.size() && (value[i] == '+' || value[i] == '-')) {
      ++i;
    }
    const size_t exponent_start = i;
    while (i < value.size() && value[i] >= '0' && value[i] <= '9') {
      ++i;
    }
    if (i == exponent_start) {
      throw fail();
    }
  }
  if (i != value.size()) {
    throw fail();
  }
  const std::string text(value);
  char* end = nullptr;
  const double number = std::strtod(text.c_str(), &end);
  if (end != text.c_str() + text.size() || !std::isfinite(number) || number < min) {
    throw fail();
  }
  return number;
}

// Check the outgroup names: names of the request separated by a comma, each
// at most once.
void check_outgroup(std::string_view value, const std::unordered_set<std::string_view>& names) {
  std::unordered_set<std::string_view> seen;
  size_t start = 0;
  while (true) {
    const size_t end = value.find(',', start);
    const std::string_view name = value.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if (name.empty()) {
      throw invalid_parameters("-o takes names of the request separated by a comma; the request has " + quoted(value));
    }
    if (names.count(name) == 0) {
      throw invalid_parameters("-o names " + quoted(name) + ", which is no name of the request");
    }
    if (!seen.insert(name).second) {
      throw invalid_parameters("-o names " + quoted(name) + " twice");
    }
    if (end == std::string_view::npos) {
      return;
    }
    start = end + 1;
  }
}

// Check the option tokens of the request and return them.
std::vector<std::string> options_of(const tt_build_request& request) {
  if (request.num_options > 0 && request.options == nullptr) {
    throw invalid_parameters("The request has options but no option list");
  }
  std::unordered_set<std::string_view> names;
  for (size_t i = 0; i < request.num_sequences; ++i) {
    names.insert(view_of(request.names[i]));
  }
  std::vector<std::string> tokens;
  std::set<std::string_view> given;
  for (size_t i = 0; i < request.num_options; ++i) {
    const std::string_view option = parameter_text(request.options[i], "Option " + std::to_string(i + 1));
    const bool flag = kFlags.count(option) > 0;
    const bool takes_value =
        std::find(kValueOptions.begin(), kValueOptions.end(), option) != kValueOptions.end();
    if (!flag && !takes_value) {
      std::string list;
      for (const std::string_view& name : kValueOptions) {
        list += (list.empty() ? "" : ", ") + std::string(name);
      }
      for (const std::string_view& name : kFlags) {
        list += ", " + std::string(name);
      }
      throw invalid_parameters("RAxML 8 takes only the options " + list + "; the request has " + quoted(option));
    }
    if (!given.insert(option).second) {
      throw invalid_parameters("The request has the option " + std::string(option) + " twice");
    }
    tokens.emplace_back(option);
    if (flag) {
      continue;
    }
    if (i + 1 == request.num_options) {
      throw invalid_parameters("The option " + std::string(option) + " has no value");
    }
    ++i;
    const std::string_view value = parameter_text(request.options[i], "Option " + std::to_string(i + 1));
    if (option == "-f") {
      if (value.size() != 1 || std::string_view("dotTEF").find(value[0]) == std::string_view::npos) {
        throw invalid_parameters("-f takes one of d, o, t, T, E, F; the request has " + quoted(value));
      }
    } else if (option == "-N") {
      count_of(option, value, 1, 1000);
    } else if (option == "-c") {
      count_of(option, value, 1, 1000);
    } else if (option == "-i") {
      count_of(option, value, 1, std::numeric_limits<int32_t>::max());
    } else if (option == "-e") {
      number_of(option, value, 1e-6, "1e-6");
    } else if (option == "-o") {
      check_outgroup(value, names);
    } else if (option == "--asc-corr") {
      if (value != "lewis") {
        throw invalid_parameters("--asc-corr takes lewis; the request has " + quoted(value));
      }
    }
    tokens.emplace_back(value);
  }
  return tokens;
}

void check_threads(uint32_t threads) {
#ifdef RAXML8_PTHREADS
  const uint32_t max_threads = std::max(1u, std::thread::hardware_concurrency());
  if (threads < 1 || threads > max_threads) {
    throw invalid_parameters("This archive of RAxML 8 runs with 1 to " + std::to_string(max_threads) +
                             " threads (the hardware threads); the request has " + std::to_string(threads));
  }
#else
  if (threads != 1) {
    throw invalid_parameters("This archive of RAxML 8 runs with 1 thread; the request has " + std::to_string(threads));
  }
#endif
}

void check_names(const tt_build_request& request) {
  for (size_t i = 0; i < request.num_sequences; ++i) {
    if (request.names[i].len > kMaxNameBytes) {
      throw Failure(TT_STATUS_INVALID_INPUT, "Sequence " + std::to_string(i + 1) + " has a name of " +
                                                 std::to_string(request.names[i].len) +
                                                 " bytes; RAxML 8 takes names of at most 255 bytes");
    }
  }
}

void log_line(void* ctx, int level, const char* line, size_t length) {
  static_cast<Call*>(ctx)->log(static_cast<tt_log_level>(level), std::string_view(line, length));
}

// The checkpoint of the library, which RAxML calls from C code: a cancel is a
// return value there, never an exception.
int checkpoint(void* ctx, double fraction) {
  try {
    static_cast<Call*>(ctx)->checkpoint(fraction);
    return 0;
  } catch (...) {
    return 1;
  }
}

tt_status status_of(int library_status) {
  switch (library_status) {
    case RAXML_LIBRARY_INVALID_INPUT:
      return TT_STATUS_INVALID_INPUT;
    case RAXML_LIBRARY_INVALID_OPTIONS:
      return TT_STATUS_INVALID_PARAMETERS;
    case RAXML_LIBRARY_OUT_OF_MEMORY:
      return TT_STATUS_OUT_OF_MEMORY;
    default:
      return TT_STATUS_INTERNAL;
  }
}

// Owns calling-thread floating-point state for one RAxML 8 call: saves the
// caller's environment before modifying anything, installs the default
// environment (round to nearest, all exceptions masked, no flush to zero,
// default x87/SSE/FPCR control), runs the call, and restores the saved
// environment on success, exception, and setup failure without throwing from
// a destructor. No-op on WebAssembly, which has no floating-point control
// register. On Windows x86_64, x87 (fnstenv/fninit/fldenv) and MXCSR
// (_mm_getcsr/_mm_setcsr) are saved, reset, and restored directly because
// mingw-w64 v14 fesetenv() delegates FE_DFL_ENV and encoded {0, 0} to
// _fpreset(), and CRT_fp10.o runs only fninit without resetting MXCSR.
class FpEnvGuard {
 public:
  template <typename Fn>
  static void run(Fn&& fn) {
#ifdef __EMSCRIPTEN__
    fn();
#else
    FpEnvGuard guard;
    std::exception_ptr body_error;
    try {
      fn();
    } catch (...) {
      body_error = std::current_exception();
    }
    if (!guard.restore()) {
      throw Failure(TT_STATUS_INTERNAL, "Could not restore the floating-point environment");
    }
    if (body_error) {
      std::rethrow_exception(body_error);
    }
#endif
  }

  FpEnvGuard(const FpEnvGuard&) = delete;
  FpEnvGuard& operator=(const FpEnvGuard&) = delete;

 private:
#ifndef __EMSCRIPTEN__
#if defined(_WIN32) && defined(__x86_64__)
  static constexpr unsigned int kDefaultMxcsr = 0x1F80u;

  struct X87Env {
    uint16_t control_word;
    uint16_t unused1;
    uint16_t status_word;
    uint16_t unused2;
    uint16_t tag_word;
    uint16_t unused3;
    uint32_t ip_offset;
    uint16_t ip_selector;
    uint16_t opcode;
    uint32_t data_offset;
    uint16_t data_selector;
    uint16_t unused4;
  };
  static_assert(sizeof(X87Env) == 28, "x87 environment block must be 28 bytes");

  FpEnvGuard() noexcept {
    __asm__ __volatile__("fnstenv %0" : "=m"(saved_x87_));
    saved_mxcsr_ = _mm_getcsr();
    __asm__ __volatile__("fninit" : : : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    _mm_setcsr(kDefaultMxcsr);
    active_ = true;
  }

  bool restore_saved() noexcept {
    __asm__ __volatile__("fldenv %0"
                         :
                         : "m"(saved_x87_)
                         : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    _mm_setcsr(saved_mxcsr_);
    return true;
  }

  X87Env saved_x87_{};
  unsigned int saved_mxcsr_ = 0;
#else
  FpEnvGuard() {
    if (std::fegetenv(&env_) != 0) {
      throw Failure(TT_STATUS_INTERNAL, "Could not save the floating-point environment");
    }
#if defined(__aarch64__) && defined(_WIN32)
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(saved_fpcr_));
#endif
    if (std::fesetenv(FE_DFL_ENV) != 0) {
      const bool restored = restore_saved();
      throw Failure(TT_STATUS_INTERNAL,
                    restored ? "Could not set the default floating-point environment"
                             : "Could not set the default floating-point environment or restore the caller state");
    }
#if defined(__aarch64__) && defined(_WIN32)
    // mingw-w64 fesetenv() leaves non-IEEE FPCR bits such as FZ untouched.
    const uint64_t zero = 0;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(zero));
#endif
    active_ = true;
  }

  bool restore_saved() noexcept {
    const bool ok = std::fesetenv(&env_) == 0;
#if defined(__aarch64__) && defined(_WIN32)
    __asm__ __volatile__("msr fpcr, %0" : : "r"(saved_fpcr_));
#endif
    return ok;
  }

  std::fenv_t env_{};
#if defined(__aarch64__) && defined(_WIN32)
  uint64_t saved_fpcr_ = 0;
#endif
#endif

  bool restore() noexcept {
    if (!active_) {
      return true;
    }
    active_ = false;
    return restore_saved();
  }

  ~FpEnvGuard() noexcept {
    if (active_) {
      active_ = false;
      restore_saved();
    }
  }

  bool active_ = false;
#endif
};

// Frees the buffers of a library result on every exit path.
struct LibraryResult {
  raxmlLibraryResult result{};
  ~LibraryResult() { raxmlLibraryFreeResult(&result); }
};

void build(const tt_build_request& request, Call& call, std::string& newick) {
  call.set_failure_status(TT_STATUS_INVALID_PARAMETERS);
  check_threads(request.num_threads);
  check_alignment(request, 1);
  check_names(request);
  const std::string_view model = parameter_text(request.model, "The model");
  if (kModels.count(model) == 0) {
    throw invalid_parameters(
        "RAxML 8 takes the DNA models GTRCAT, GTRGAMMA with I and then X appended, and ASC_GTRCAT, ASC_GTRGAMMA "
        "with X appended; the request has " +
        quoted(model));
  }
  if (request.seed < 1 || request.seed > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
    throw invalid_parameters("RAxML 8 takes seeds from 1 to 9223372036854775807; the request has " +
                             std::to_string(request.seed));
  }

  std::vector<std::string> tokens = {"raxmlHPC", "-m", std::string(model), "-p", std::to_string(request.seed)};
#ifdef RAXML8_PTHREADS
  tokens.insert(tokens.end(), {"-T", std::to_string(request.num_threads)});
#endif
  for (std::string& token : options_of(request)) {
    tokens.push_back(std::move(token));
  }
  std::vector<char*> argv;
  argv.reserve(tokens.size());
  for (std::string& token : tokens) {
    argv.push_back(token.data());
  }

  std::vector<const char*> names(request.num_sequences);
  std::vector<size_t> name_lengths(request.num_sequences);
  std::vector<const char*> sequences(request.num_sequences);
  std::vector<size_t> sequence_lengths(request.num_sequences);
  for (size_t i = 0; i < request.num_sequences; ++i) {
    names[i] = request.names[i].ptr;
    name_lengths[i] = request.names[i].len;
    sequences[i] = request.sequences[i].ptr;
    sequence_lengths[i] = request.sequences[i].len;
  }

  raxmlLibraryRequest library_request{};
  library_request.argc = static_cast<int>(argv.size());
  library_request.argv = argv.data();
  library_request.numSequences = request.num_sequences;
  library_request.names = names.data();
  library_request.nameLengths = name_lengths.data();
  library_request.sequences = sequences.data();
  library_request.sequenceLengths = sequence_lengths.data();
  library_request.ctx = &call;
  library_request.log = log_line;
  library_request.checkpoint = checkpoint;

  call.checkpoint(0);
  LibraryResult library;
  raxmlLibraryBuild(&library_request, &library.result);
  const std::string message = library.result.message != nullptr ? library.result.message : "";
  switch (library.result.status) {
    case RAXML_LIBRARY_OK:
      break;
    case RAXML_LIBRARY_CANCELLED:
      throw Cancelled();
    default:
      throw Failure(status_of(library.result.status), message.empty() ? "RAxML failed without a message" : message);
  }
  newick = trimmed(library.result.newick != nullptr ? library.result.newick : "");
  if (newick.empty() || newick.back() != ';') {
    throw Failure(TT_STATUS_INTERNAL, "RAxML returned no tree in Newick format");
  }
  call.checkpoint(1);
}

}  // namespace

extern "C" tt_status tt_raxml8_build(const tt_build_request* request, tt_build_result* result) {
  return run_build(busy, kVersion, request, result, [request](Call& call, std::string& newick) {
    FpEnvGuard::run([&]() { build(*request, call, newick); });
  });
}

extern "C" void tt_raxml8_free_result(tt_build_result* result) { free_result(result); }
