// The parts of the tt_build.h shims that every library shares: the result
// buffers, the checks of a request, the callbacks, the capture of the C++
// standard streams, and the mapping of exceptions to statuses.
//
// Each library shim includes this header once. Everything here has internal
// linkage, so the archives of several libraries link into one program without
// duplicate symbols.
#pragma once

// The libraries compile with hidden symbols (scripts/main); the functions of
// tt_build.h are the only ones with default visibility, which the archive keeps
// external.
#pragma GCC visibility push(default)
#include <tt_build.h>
#pragma GCC visibility pop

#include <algorithm>
#include <atomic>
#include <cstring>
#include <exception>
#include <functional>
#include <ios>
#include <iostream>
#include <mutex>
#include <new>
#include <streambuf>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace {

// A failure that the shim detects, with its status.
class Failure : public std::exception {
 public:
  Failure(tt_status status, std::string message) : status_(status), message_(std::move(message)) {}

  [[nodiscard]] tt_status status() const noexcept { return status_; }

  [[nodiscard]] const char* what() const noexcept override { return message_.c_str(); }

 private:
  tt_status status_;
  std::string message_;
};

// Thrown by Call::checkpoint() when the consumer cancels the call.
class Cancelled : public std::exception {
 public:
  [[nodiscard]] const char* what() const noexcept override { return "The tree build was cancelled"; }
};

// The buffers of a result, owned by the archive until free_result().
struct ResultBuffers {
  std::string newick;
  std::string version;
  std::string message;
};

// The message of a result whose buffers could not be allocated.
constexpr std::string_view kNoMemoryMessage = "Out of memory";

tt_str view_of(const std::string& text) { return tt_str{text.data(), text.size()}; }

std::string_view view_of(const tt_str& text) {
  return text.len == 0 ? std::string_view{} : std::string_view{text.ptr, text.len};
}

void free_result(tt_build_result* result) {
  if (result == nullptr) {
    return;
  }
  delete static_cast<ResultBuffers*>(result->internal);
  *result = tt_build_result{};
}

// Remove the spaces and line ends around a message.
std::string trimmed(std::string_view text) {
  constexpr std::string_view kSpace = " \t\r\n";
  const auto start = text.find_first_not_of(kSpace);
  if (start == std::string_view::npos) {
    return {};
  }
  const auto end = text.find_last_not_of(kSpace);
  return std::string{text.substr(start, end - start + 1)};
}

// Fail unless a byte string is valid UTF-8 (no overlong forms, no surrogates,
// at most U+10FFFF).
bool is_utf8(std::string_view text) {
  size_t i = 0;
  while (i < text.size()) {
    const auto byte = static_cast<unsigned char>(text[i]);
    size_t length = 0;
    uint32_t code = 0;
    if (byte < 0x80) {
      ++i;
      continue;
    }
    if (byte >= 0xC2 && byte <= 0xDF) {
      length = 2;
      code = byte & 0x1Fu;
    } else if (byte >= 0xE0 && byte <= 0xEF) {
      length = 3;
      code = byte & 0x0Fu;
    } else if (byte >= 0xF0 && byte <= 0xF4) {
      length = 4;
      code = byte & 0x07u;
    } else {
      return false;
    }
    if (i + length > text.size()) {
      return false;
    }
    for (size_t k = 1; k < length; ++k) {
      const auto next = static_cast<unsigned char>(text[i + k]);
      if ((next & 0xC0u) != 0x80u) {
        return false;
      }
      code = (code << 6) | (next & 0x3Fu);
    }
    const bool overlong = (length == 3 && code < 0x800) || (length == 4 && code < 0x10000);
    if (overlong || (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF) {
      return false;
    }
    i += length;
  }
  return true;
}

// The characters that a name must not hold: they separate the fields of the
// alignment and tree formats that the libraries read and write.
bool is_name_separator(char c) {
  const auto byte = static_cast<unsigned char>(c);
  return byte <= 0x20 || byte == 0x7F || std::strchr("()[]:;,'\"", c) != nullptr;
}

// Throw a Failure with TT_STATUS_INVALID_INPUT unless the alignment of a
// request follows the encoding of tt_build.h, apart from the letters of the
// sequences, which the library checks against its alphabet. min_sequences is the
// smallest alignment that the library accepts.
void check_alignment(const tt_build_request& request, size_t min_sequences) {
  const auto invalid = [](const std::string& message) { return Failure(TT_STATUS_INVALID_INPUT, message); };
  min_sequences = std::max<size_t>(min_sequences, 1);
  if (request.num_sequences < min_sequences) {
    throw invalid("The alignment has " + std::to_string(request.num_sequences) + " sequences; the library needs at least " +
                  std::to_string(min_sequences));
  }
  if (request.names == nullptr || request.sequences == nullptr) {
    throw invalid("The request has no names or no sequences");
  }
  std::unordered_set<std::string_view> seen;
  seen.reserve(request.num_sequences);
  const size_t length = request.sequences[0].len;
  for (size_t i = 0; i < request.num_sequences; ++i) {
    const tt_str& name_str = request.names[i];
    const tt_str& sequence_str = request.sequences[i];
    if ((name_str.ptr == nullptr && name_str.len != 0) || (sequence_str.ptr == nullptr && sequence_str.len != 0)) {
      throw invalid("Sequence " + std::to_string(i + 1) + " has a null pointer with a length");
    }
    const std::string_view name = view_of(name_str);
    const std::string_view sequence = view_of(sequence_str);
    const std::string label = "Sequence " + std::to_string(i + 1);
    if (name.empty()) {
      throw invalid(label + " has an empty name");
    }
    if (!is_utf8(name)) {
      throw invalid(label + " has a name that is not valid UTF-8");
    }
    for (const char c : name) {
      if (is_name_separator(c)) {
        throw invalid(label + " has a name with a space, a control character, or one of ( ) [ ] : ; , ' \"");
      }
    }
    if (!seen.insert(name).second) {
      throw invalid(label + " repeats the name of an earlier sequence");
    }
    if (sequence.size() != length) {
      throw invalid(label + " has " + std::to_string(sequence.size()) + " characters, sequence 1 has " +
                    std::to_string(length));
    }
    for (size_t k = 0; k < sequence.size(); ++k) {
      const char c = sequence[k];
      const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
      if (!letter && c != '-') {
        throw invalid(label + " has a character other than a letter or - at position " + std::to_string(k + 1));
      }
    }
  }
  if (length == 0) {
    throw invalid("The sequences are empty");
  }
}

// The callbacks of a request.
class Call {
 public:
  explicit Call(const tt_build_request& request) : request_(request) {}

  // Send one line to the log callback.
  void log(tt_log_level level, std::string_view line) const {
    if (request_.log != nullptr) {
      request_.log(request_.ctx, level, line.data(), line.size());
    }
  }

  // Report the fraction of the work done when it grew, and throw Cancelled when
  // the consumer cancels the call.
  void checkpoint(double fraction) {
    if (request_.progress != nullptr && fraction > reported_) {
      reported_ = fraction;
      request_.progress(request_.ctx, fraction);
    }
    if (request_.is_cancelled != nullptr && request_.is_cancelled(request_.ctx) != 0) {
      throw Cancelled();
    }
  }

  // The status of a library exception from now on: what a failure of the next
  // step of the library means (TT_STATUS_INVALID_INPUT while it reads the
  // alignment, TT_STATUS_INTERNAL during the search).
  void set_failure_status(tt_status status) { failure_status_ = status; }

  [[nodiscard]] tt_status failure_status() const { return failure_status_; }

 private:
  const tt_build_request& request_;
  double reported_ = -1;
  tt_status failure_status_ = TT_STATUS_INTERNAL;
};

// A stream buffer that sends each line written to it to the log callback. The
// buffers of the three streams share one mutex, because threads of a library
// write at the same time, and the consumer receives one log call at a time.
class LogLineBuffer : public std::streambuf {
 public:
  LogLineBuffer(const Call& call, tt_log_level level, std::mutex& mutex) : call_(call), level_(level), mutex_(mutex) {}

  // Send the last line, also without a line end.
  void flush_pending() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!line_.empty()) {
      emit();
    }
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
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::streamsize i = 0; i < count; ++i) {
      if (data[i] == '\n') {
        emit();
      } else {
        line_.push_back(data[i]);
      }
    }
    return count;
  }

 private:
  // Send the line without its carriage return, at the level that its prefix
  // names (ERROR, WARNING), else at the level of the stream.
  void emit() {
    if (!line_.empty() && line_.back() == '\r') {
      line_.pop_back();
    }
    tt_log_level level = level_;
    if (line_.rfind("ERROR", 0) == 0) {
      level = TT_LOG_ERROR;
    } else if (line_.rfind("WARNING", 0) == 0) {
      level = TT_LOG_WARNING;
    }
    call_.log(level, line_);
    line_.clear();
  }

  const Call& call_;
  tt_log_level level_;
  std::mutex& mutex_;
  std::string line_;
};

// While it exists, std::cout and std::clog write to the log callback at the
// info level and std::cerr at the warning level. The destructor restores the
// original stream buffers and format settings (flags, precision, width, fill)
// on every exit path, also after an exception, and so also repairs a library
// that redirects std::cout or changes its format and does not restore them.
class StreamCapture {
 public:
  explicit StreamCapture(const Call& call)
      : out_(call, TT_LOG_INFO, mutex_),
        err_(call, TT_LOG_WARNING, mutex_),
        log_(call, TT_LOG_INFO, mutex_),
        saved_out_(std::cout.rdbuf(&out_)),
        saved_err_(std::cerr.rdbuf(&err_)),
        saved_log_(std::clog.rdbuf(&log_)) {
    out_format_.copyfmt(std::cout);
    err_format_.copyfmt(std::cerr);
    log_format_.copyfmt(std::clog);
  }

  ~StreamCapture() {
    std::cout.rdbuf(saved_out_);
    std::cerr.rdbuf(saved_err_);
    std::clog.rdbuf(saved_log_);
    std::cout.copyfmt(out_format_);
    std::cerr.copyfmt(err_format_);
    std::clog.copyfmt(log_format_);
    std::cout.clear();
    std::cerr.clear();
    std::clog.clear();
    out_.flush_pending();
    err_.flush_pending();
    log_.flush_pending();
  }

  StreamCapture(const StreamCapture&) = delete;
  StreamCapture& operator=(const StreamCapture&) = delete;

 private:
  std::mutex mutex_;
  LogLineBuffer out_;
  LogLineBuffer err_;
  LogLineBuffer log_;
  std::streambuf* saved_out_;
  std::streambuf* saved_err_;
  std::streambuf* saved_log_;
  // The format settings of the streams, in streams without a buffer
  std::ios out_format_{nullptr};
  std::ios err_format_{nullptr};
  std::ios log_format_{nullptr};
};

// Set the message of a result, or leave it empty when the copy fails.
void set_message(ResultBuffers& buffers, const char* text) noexcept {
  try {
    buffers.message = text;
  } catch (...) {
    buffers.message.clear();
  }
}

// Set a result to a failure without buffers, for a failure to allocate them.
void set_no_memory(tt_build_result* result) {
  *result = tt_build_result{};
  result->message = tt_str{kNoMemoryMessage.data(), kNoMemoryMessage.size()};
}

// Run the body of a build function for a library and fill the result: the
// Newick string that the body writes on success, else the status and the
// message of the exception that ends the body. busy marks a running call of the
// library. Catches every exception.
tt_status run_build(std::atomic<bool>& busy, const char* version, const tt_build_request* request,
                    tt_build_result* result, const std::function<void(Call&, std::string&)>& body) noexcept {
  if (result == nullptr) {
    return TT_STATUS_INTERNAL;
  }
  *result = tt_build_result{};
  auto* buffers = new (std::nothrow) ResultBuffers;
  if (buffers == nullptr) {
    set_no_memory(result);
    return TT_STATUS_OUT_OF_MEMORY;
  }
  result->internal = buffers;

  tt_status status = TT_STATUS_OK;
  try {
    buffers->version = version;
    if (request == nullptr) {
      throw Failure(TT_STATUS_INVALID_PARAMETERS, "The request is NULL");
    }
    if (busy.exchange(true)) {
      throw Failure(TT_STATUS_INTERNAL, "Another call of this library runs; the calls must run one at a time");
    }
    struct Release {
      std::atomic<bool>& busy;
      ~Release() { busy.store(false); }
    } release{busy};

    Call call(*request);
    try {
      const StreamCapture capture(call);
      body(call, buffers->newick);
    } catch (const Failure&) {
      throw;
    } catch (const Cancelled&) {
      throw;
    } catch (const std::bad_alloc&) {
      throw;
    } catch (const std::exception& e) {
      throw Failure(call.failure_status(), trimmed(e.what()));
    } catch (const char* e) {
      throw Failure(call.failure_status(), trimmed(e != nullptr ? e : ""));
    } catch (const std::string& e) {
      throw Failure(call.failure_status(), trimmed(e));
    }
  } catch (const Failure& e) {
    status = e.status();
    set_message(*buffers, e.what());
  } catch (const Cancelled& e) {
    status = TT_STATUS_CANCELLED;
    set_message(*buffers, e.what());
  } catch (const std::bad_alloc&) {
    status = TT_STATUS_OUT_OF_MEMORY;
  } catch (...) {
    status = TT_STATUS_INTERNAL;
  }

  try {
    if (status != TT_STATUS_OK) {
      buffers->newick.clear();
      if (buffers->message.empty()) {
        buffers->message = status == TT_STATUS_OUT_OF_MEMORY ? std::string(kNoMemoryMessage)
                                                             : std::string("The library failed with an unknown error");
      }
    }
  } catch (...) {
    delete buffers;
    set_no_memory(result);
    return status == TT_STATUS_OK ? TT_STATUS_OUT_OF_MEMORY : status;
  }
  result->newick = view_of(buffers->newick);
  result->version = view_of(buffers->version);
  result->message = view_of(buffers->message);
  return status;
}

}  // namespace
