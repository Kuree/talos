//===- FileIO.cpp - Talos runtime libc file operations ------------------===//

#include "RuntimeInternal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <sys/stat.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

constexpr uint32_t kFDTag = uint32_t{1} << 31;
constexpr uint32_t kFDIndexMask = kFDTag - 1;

std::optional<std::string> copyCStringBytes(const char *data, uint64_t size) {
  if (!validBytes(data, size) || size > std::numeric_limits<size_t>::max())
    return std::nullopt;
  std::string result(data ? data : "", static_cast<size_t>(size));
  if (result.find('\0') != std::string::npos)
    return std::nullopt;
  return result;
}

bool normalizeMode(std::string_view mode, std::string &normalized) {
  static constexpr std::array<std::string_view, 15> modes = {
      "r",  "w",   "a",   "r+",  "w+",  "a+",  "rb", "wb",
      "ab", "r+b", "w+b", "a+b", "rb+", "wb+", "ab+"};
  if (std::find(modes.begin(), modes.end(), mode) == modes.end())
    return false;
  normalized.assign(mode);
  // SV file offsets and unformatted reads count bytes. Disable the Windows
  // CRT's CRLF and Ctrl-Z translation for every supported open mode.
  if (mode.find('b') == std::string_view::npos)
    normalized += 'b';
  return true;
}

FileEntry *getFileUnlocked(talos_rt_context *context, uint32_t descriptor) {
  if ((descriptor & kFDTag) == 0)
    return nullptr;
  uint32_t index = descriptor & kFDIndexMask;
  if (index >= context->files.size() || !context->files[index].stream)
    return nullptr;
  return &context->files[index];
}

// A file descriptor names one stream and an MCD at most 31 (21.3.1).
struct Outputs {
  FileEntry *files[31];
  unsigned count = 0;
  FileEntry **begin() { return files; }
  FileEntry **end() { return files + count; }
};

bool getOutputsUnlocked(talos_rt_context *context, uint32_t descriptor,
                        Outputs &outputs) {
  if (descriptor & kFDTag) {
    FileEntry *file = getFileUnlocked(context, descriptor);
    if (!file)
      return false;
    outputs.files[outputs.count++] = file;
    return true;
  }
  if (descriptor == 0)
    return false;
  for (uint32_t bit = 0; bit < 31; ++bit) {
    if ((descriptor & (uint32_t{1} << bit)) == 0)
      continue;
    if (!context->mcd[bit].stream)
      return false;
    outputs.files[outputs.count++] = &context->mcd[bit];
  }
  return outputs.count != 0;
}

// Marks that a descriptor now names another file, or none.
void changeFile(talos_rt_context *context, FileEntry &entry) {
  entry.changedAt = ++context->fileEpoch;
}

// IEEE 1800-2023 21.3.7 (lrm-2023.txt:44483-44489) describes the latest
// I/O operation. Talos interprets that as the latest operation on the file
// descriptor supplied to $ferror.
void beginFileIO(FileEntry &entry) {
  if (entry.lastError == 0)
    return;
  if (std::ferror(entry.stream))
    std::clearerr(entry.stream);
  entry.lastError = 0;
}

void recordIOError(talos_rt_context *context, FileEntry &entry,
                   std::string_view operation, int error = errno) {
  entry.lastError = error ? error : EIO;
  setLastErrorUnlocked(context, std::string(operation) + ": " +
                                    hostErrorMessage(entry.lastError));
}

// IEEE 1800-2023 21.3.6 (lrm-2023.txt:44454-44468) flushes buffered
// output. C17 7.21.5.2 only permits fflush on an output stream or an update
// stream whose most recent operation was not input.
bool flushOutput(talos_rt_context *context, FileEntry &entry) {
  if (!entry.writable ||
      (entry.readable && entry.direction != FileEntry::Direction::Output))
    return true;
  errno = 0;
  if (std::fflush(entry.stream) != 0) {
    recordIOError(context, entry, "fflush failed");
    return false;
  }
  entry.direction = FileEntry::Direction::None;
  return true;
}

// C17 7.21.5.3 requires a flush or seek between output and input on an
// update stream, and a seek between input and output unless input hit EOF.
bool prepareFileInput(talos_rt_context *context, FileEntry &entry) {
  if (!entry.readable)
    return true;
  if (entry.direction == FileEntry::Direction::Output &&
      !flushOutput(context, entry))
    return false;
  entry.direction = FileEntry::Direction::Input;
  return true;
}

int64_t hostFilePosition(FILE *stream) {
#if defined(_WIN32)
  return _ftelli64(stream);
#else
  return ::ftello(stream);
#endif
}

int64_t logicalFilePosition(const FileEntry &entry) {
  int64_t position = hostFilePosition(entry.stream);
  if (position > 0 && entry.readable)
    position -= std::min<uint64_t>(position, entry.pendingInput.size());
  return position;
}

bool checkNegativeEndSeek(FileEntry &entry, int64_t offset) {
#if defined(_WIN32)
  struct _stat64 info{};
  if (_fstat64(_fileno(entry.stream), &info) != 0)
    return false;
  bool regular = (info.st_mode & _S_IFMT) == _S_IFREG;
#else
  struct stat info{};
  if (::fstat(::fileno(entry.stream), &info) != 0)
    return false;
  bool regular = S_ISREG(info.st_mode);
#endif
  if (!regular)
    return true;
  int64_t end = info.st_size;
  if (entry.direction == FileEntry::Direction::Output) {
    // fstat does not count buffered bytes that will extend the file.
    int64_t position = hostFilePosition(entry.stream);
    if (position < 0)
      return false;
    end = std::max(end, position);
  }
  if (offset >= -end)
    return true;
  errno = EINVAL;
  return false;
}

bool seekFile(FileEntry &entry, int64_t offset, int origin) {
  errno = 0;
  // IEEE 1800-2023 21.3.5 (lrm-2023.txt:44406-44428, 44451-44452)
  // changes position and cancels pushed bytes on repositioning. Reject
  // impossible seeks before stdio can discard buffered input on failure.
  if (origin == SEEK_CUR &&
      (offset < 0 || (entry.readable && !entry.pendingInput.empty()))) {
    int64_t current = logicalFilePosition(entry);
    if (current < 0)
      return false;
    if (offset < -current ||
        offset > std::numeric_limits<int64_t>::max() - current) {
      errno = EINVAL;
      return false;
    }
    offset += current;
    origin = SEEK_SET;
  }
  if (origin == SEEK_SET && offset < 0) {
    errno = EINVAL;
    return false;
  }
  if (origin == SEEK_END && offset < 0 && !checkNegativeEndSeek(entry, offset))
    return false;
#if defined(_WIN32)
  if (_fseeki64(entry.stream, offset, origin) != 0)
    return false;
#else
  if (offset < std::numeric_limits<off_t>::min() ||
      offset > std::numeric_limits<off_t>::max()) {
    errno = EOVERFLOW;
    return false;
  }
  if (::fseeko(entry.stream, static_cast<off_t>(offset), origin) != 0)
    return false;
#endif
  entry.direction = FileEntry::Direction::None;
  entry.pendingInput.clear();
  return true;
}

int takePushback(FileEntry &entry) {
  int character = static_cast<unsigned char>(entry.pendingInput.back());
  entry.pendingInput.pop_back();
  return character;
}

bool scanSpace(int character) {
  return character == ' ' || character == '\t' || character == '\n' ||
         character == '\r' || character == '\f' || character == '\v';
}

bool scanDigit(int character, uint32_t radix) {
  if (character == '_')
    return true;
  if (radix != 10 && (character == 'x' || character == 'X' ||
                      character == 'z' || character == 'Z' || character == '?'))
    return true;
  uint32_t value = static_cast<unsigned char>(character);
  uint32_t digit = value >= '0' && value <= '9'   ? value - '0'
                   : value >= 'a' && value <= 'f' ? value - 'a' + 10
                   : value >= 'A' && value <= 'F' ? value - 'A' + 10
                                                  : UINT32_MAX;
  return digit < radix;
}

enum class ScanResult { Match, Mismatch, EndOfFile, Error };

// LRM 21.4: tokenization consumes one uninterrupted stream of characters,
// including comments and address records. Lock the host stream once per token
// rather than once per character; pushback and error handling use that stream.
class ReadMemStream {
public:
  explicit ReadMemStream(FileEntry &entry) : entry(entry), stream(entry.stream) {
#if defined(__linux__) || defined(__APPLE__)
    ::flockfile(stream);
#endif
  }
  ~ReadMemStream() {
#if defined(__linux__) || defined(__APPLE__)
    ::funlockfile(stream);
#endif
  }
  int get() {
    fromStream = entry.pendingInput.empty();
    if (!fromStream)
      return takePushback(entry);
#if defined(__linux__) || defined(__APPLE__)
    // Unqualified: Darwin's stdio defines getc_unlocked as a buffer macro.
    return getc_unlocked(stream);
#else
    return std::fgetc(stream);
#endif
  }

  // Complete an octet beginning at the character just returned by get().
  // Linux glibc exposes the same get area used by getc_unlocked. Inspect only
  // buffered bytes, under the stream lock, and advance only if all eight are
  // hexadecimal digits. Other libcs and buffer boundaries use scalar get().
  bool hexOctet(uint32_t &value) {
#if defined(__GLIBC__) && defined(__linux__)
    if (!fromStream)
      return false;
    char *position = stream->_IO_read_ptr;
    if (position <= stream->_IO_read_base ||
        stream->_IO_read_end - position < 7)
      return false;
    uint64_t bytes;
    std::memcpy(&bytes, position - 1, sizeof(bytes));
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    bytes = __builtin_bswap64(bytes);
#endif
    // Set each byte's high bit before subtraction so no borrow crosses a
    // byte boundary. Reject non-ASCII bytes separately, then recognize 0-9
    // and case-folded a-f in all eight lanes together.
    constexpr uint64_t highBits = UINT64_C(0x8080808080808080);
    uint64_t ascii = bytes | highBits;
    uint64_t letters = ascii | UINT64_C(0x2020202020202020);
    uint64_t decimal = (ascii - UINT64_C(0x3030303030303030)) &
                       ~(ascii - UINT64_C(0x3a3a3a3a3a3a3a3a));
    uint64_t alphabetic = (letters - UINT64_C(0x6161616161616161)) &
                          ~(letters - UINT64_C(0x6767676767676767));
    if ((bytes & highBits) || ((decimal | alphabetic) & highBits) != highBits)
      return false;
    // ASCII letters have bit 6 set; their low nibbles need an extra nine.
    uint64_t digits = (bytes & UINT64_C(0x0f0f0f0f0f0f0f0f)) +
                      ((bytes >> 6) & UINT64_C(0x0101010101010101)) * 9;
    digits = ((digits << 4) | (digits >> 8)) & UINT64_C(0x00ff00ff00ff00ff);
    digits = ((digits << 8) | (digits >> 16)) & UINT64_C(0x0000ffff0000ffff);
    value = static_cast<uint32_t>((digits << 16) | (digits >> 32));
    stream->_IO_read_ptr += 7;
    return true;
#else
    (void)value;
    return false;
#endif
  }

private:
  FileEntry &entry;
  FILE *stream;
  bool fromStream = false;
};

struct ReadMemHexPrefix {
  uint64_t low;
  uint64_t high;
  int next;
  bool haveDigit;
};

// Keep the two accumulators local to a small function. In the full tokenizer,
// register pressure and the stream refill call can otherwise spill them on
// every digit. Return the first non-hex character to the general X/Z parser;
// oversized words still retain their least significant 128 bits (LRM 21.4).
[[gnu::noinline]] ReadMemHexPrefix readMemHexPrefix(ReadMemStream &input,
                                                    int character) {
  uint64_t low = 0, high = 0;
  bool haveDigit = false;
  bool octets = true;
  for (;;) {
    if (octets) {
      uint32_t digits;
      if (input.hexOctet(digits)) {
        high = (high << 32) | (low >> 32);
        low = (low << 32) | digits;
        haveDigit = true;
        character = input.get();
        continue;
      }
      octets = false;
    }
    unsigned digit = static_cast<unsigned>(character - '0');
    if (digit >= 10) {
      unsigned letter = static_cast<unsigned>((character | 32) - 'a');
      if (letter >= 6)
        break;
      digit = letter + 10;
    }
    high = (high << 4) | (low >> 60);
    low = (low << 4) | digit;
    haveDigit = true;
    character = input.get();
  }
  return {low, high, character, haveDigit};
}

// Formatted input and $ungetc share the descriptor's pending input. The
// synthetic reader has no host input after consuming the pending byte.
template <bool Synthetic> class ScanReader {
public:
  explicit ScanReader(FileEntry &entry) : entry(entry) {}

  int get() {
    if (!entry.pendingInput.empty())
      return takePushback(entry);
    if constexpr (Synthetic)
      return EOF;
    return std::fgetc(entry.stream);
  }

  void putBack(int character) {
    if (character != EOF)
      entry.pendingInput.push_back(static_cast<char>(character));
  }

  void putBack(std::string_view field) {
    entry.pendingInput.append(field.rbegin(), field.rend());
    if constexpr (!Synthetic)
      if (!field.empty() && std::feof(entry.stream) && !std::ferror(entry.stream))
        std::clearerr(entry.stream);
  }

  bool error() const {
    if constexpr (Synthetic)
      return false;
    return std::ferror(entry.stream) != 0;
  }

private:
  FileEntry &entry;
};

template <bool Synthetic>
ScanResult scanFileField(FileEntry &entry, const char *prefix,
                         uint64_t prefixSize, uint32_t specifier,
                         uint64_t width, std::string &field) {
  ScanReader<Synthetic> reader(entry);
  for (uint64_t position = 0; position != prefixSize; ++position) {
    unsigned char expected = static_cast<unsigned char>(prefix[position]);
    if (scanSpace(expected)) {
      int character;
      do {
        character = reader.get();
      } while (character != EOF && scanSpace(character));
      reader.putBack(character);
      continue;
    }
    int character = reader.get();
    if (character == EOF)
      return reader.error() ? ScanResult::Error : ScanResult::EndOfFile;
    if (character != expected) {
      reader.putBack(character);
      return ScanResult::Mismatch;
    }
  }

  char letter =
      static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
  // IEEE 1800-2017 21.3.4.3: %m consumes no input field. The lexical scope is
  // materialized by lowering, while the runtime still owns prefix matching
  // and the descriptor position.
  if (letter == 'm')
    return ScanResult::Match;
  uint64_t remaining = width == 0 ? UINT64_MAX : width;
  auto readFieldCharacter = [&]() {
    if (remaining == 0)
      return EOF;
    int character = reader.get();
    if (character != EOF)
      --remaining;
    return character;
  };
  if (letter == 'c') {
    int character = readFieldCharacter();
    if (character == EOF)
      return reader.error() ? ScanResult::Error : ScanResult::EndOfFile;
    uint64_t count = width == 0 ? 1 : width;
    do {
      field.push_back(static_cast<char>(character));
      if (field.size() == count)
        break;
      character = readFieldCharacter();
    } while (character != EOF);
    return ScanResult::Match;
  }
  int character = reader.get();
  // Whitespace skipped by a conversion does not count toward its field
  // width, so read that prefix without the bounded helper.
  while (character != EOF && scanSpace(character))
    character = reader.get();
  if (character == EOF)
    return reader.error() ? ScanResult::Error : ScanResult::EndOfFile;

  remaining = width == 0 ? UINT64_MAX : width;
  if (remaining != UINT64_MAX)
    --remaining;

  if (letter == 's') {
    do {
      field.push_back(static_cast<char>(character));
      character = readFieldCharacter();
    } while (character != EOF && !scanSpace(character));
    reader.putBack(character);
    return ScanResult::Match;
  }

  if (letter == 'v') {
    field.push_back(static_cast<char>(character));
    for (unsigned index = 1; index != 3; ++index) {
      character = readFieldCharacter();
      if (character == EOF)
        break;
      field.push_back(static_cast<char>(character));
    }
    char logic = 0;
    if (talos_rt_parse_strength_field(field.data(), field.size(), logic)) {
      field.assign(1, logic);
      return ScanResult::Match;
    }
    reader.putBack(field);
    field.clear();
    return ScanResult::Mismatch;
  }

  bool real = letter == 'e' || letter == 'f' || letter == 'g' || letter == 't';
  if ((real || letter == 'd') && (character == '+' || character == '-')) {
    field.push_back(static_cast<char>(character));
    character = readFieldCharacter();
  }
  uint32_t radix = letter == 'b'   ? 2
                   : letter == 'o' ? 8
                   : letter == 'd' ? 10
                                   : 16;
  bool haveDigit = false;
  bool havePoint = false;
  bool wholeUnknown = false;
  // Decimal accepts one whole-value X/Z/? spelling, rather than unknown
  // digits mixed into an otherwise decimal number (Table 21-8).
  if (letter == 'd' && field.empty() &&
      (character == 'x' || character == 'X' || character == 'z' ||
       character == 'Z' || character == '?')) {
    field.push_back(static_cast<char>(character));
    haveDigit = true;
    wholeUnknown = true;
    character = readFieldCharacter();
  }
  while (!wholeUnknown && character != EOF) {
    if (scanDigit(character, real ? 10 : radix)) {
      field.push_back(static_cast<char>(character));
      haveDigit |= character != '_';
      character = readFieldCharacter();
      continue;
    }
    if (real && character == '.' && !havePoint) {
      havePoint = true;
      field.push_back('.');
      character = readFieldCharacter();
      continue;
    }
    break;
  }
  if (real && haveDigit && (character == 'e' || character == 'E')) {
    field.push_back(static_cast<char>(character));
    character = readFieldCharacter();
    if (character == '+' || character == '-') {
      field.push_back(static_cast<char>(character));
      character = readFieldCharacter();
    }
    while (character != EOF && scanDigit(character, 10)) {
      field.push_back(static_cast<char>(character));
      character = readFieldCharacter();
    }
  }
  reader.putBack(character);
  if (!haveDigit) {
    reader.putBack(field);
    field.clear();
    return ScanResult::Mismatch;
  }
  return ScanResult::Match;
}

template <bool Synthetic>
ScanResult scanFileRaw(FileEntry &entry, const char *prefix,
                       uint64_t prefixSize, uint64_t rawSize, uint64_t maxWidth,
                       std::string &raw) {
  ScanReader<Synthetic> reader(entry);
  for (uint64_t position = 0; position != prefixSize; ++position) {
    unsigned char expected = static_cast<unsigned char>(prefix[position]);
    if (scanSpace(expected)) {
      int character;
      do {
        character = reader.get();
      } while (character != EOF && scanSpace(character));
      reader.putBack(character);
      continue;
    }
    int character = reader.get();
    if (character == EOF)
      return reader.error() ? ScanResult::Error : ScanResult::EndOfFile;
    if (character != expected) {
      reader.putBack(character);
      return ScanResult::Mismatch;
    }
  }
  if (maxWidth != 0 && rawSize > maxWidth)
    return ScanResult::Mismatch;
  for (uint64_t index = 0; index != rawSize; ++index) {
    int character = reader.get();
    if (character == EOF) {
      if (reader.error())
        return ScanResult::Error;
      // A partial raw field cannot be assigned, but it already consumed
      // matching input (IEEE 1800-2023 21.3.4.3, lrm-2023.txt:44292-44296,
      // 44315-44318). Only exhaustion before the field is EOF here.
      return raw.empty() ? ScanResult::EndOfFile : ScanResult::Mismatch;
    }
    raw.push_back(static_cast<char>(character));
  }
  return ScanResult::Match;
}

} // namespace

talos_rt_status writeUnlocked(talos_rt_context *context, uint32_t descriptor,
                              const void *data, uint64_t size,
                              uint64_t *outWritten) {
  if (!validBytes(data, size) || size > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  ++context->hiddenChanges;
  Outputs outputs;
  if (!getOutputsUnlocked(context, descriptor, outputs)) {
    setLastErrorUnlocked(context, "invalid output descriptor");
    return TALOS_RT_INVALID_HANDLE;
  }
  if (size == 0) {
    if (outWritten)
      *outWritten = 0;
    return TALOS_RT_OK;
  }
  uint64_t minimum = size;
  for (FileEntry *entry : outputs) {
    beginFileIO(*entry);
    int error = 0;
    if (!entry->writable)
      error = EBADF;
    else if (entry->readable &&
             (!entry->pendingInput.empty() ||
              (entry->direction == FileEntry::Direction::Input &&
               !std::feof(entry->stream)))) {
      // Reconcile a seekable update stream's input position before writing.
      // Repositioning cancels pushback (21.3.5, lrm-2023.txt:44410, 44428).
      // Without repositioning, a write leaves pending input available, as on
      // a write-only descriptor (21.3.4.1, lrm-2023.txt:44099-44104).
      if (!seekFile(*entry, 0, SEEK_CUR) && errno != ESPIPE)
        error = errno ? errno : EIO;
    }
    if (error) {
      recordIOError(context, *entry, "file write failed", error);
      if (outWritten)
        *outWritten = 0;
      return TALOS_RT_IO_ERROR;
    }
    entry->direction = FileEntry::Direction::Output;
    errno = 0;
    size_t written =
        std::fwrite(data, 1, static_cast<size_t>(size), entry->stream);
    minimum = std::min<uint64_t>(minimum, written);
    if (written != size) {
      recordIOError(context, *entry, "file write failed");
      if (outWritten)
        *outWritten = minimum;
      return TALOS_RT_IO_ERROR;
    }
    // IEEE 1800-2023 D.7: a log file holds a copy of the standard output text.
    if (context->logFile && !context->logPaused && entry->stream == stdout)
      std::fwrite(data, 1, static_cast<size_t>(size), context->logFile);
  }
  if (outWritten)
    *outWritten = minimum;
  return TALOS_RT_OK;
}

namespace {

talos_rt_status checkFileArguments(talos_rt_context *context,
                                   uint32_t descriptor, FileEntry *&entry,
                                   std::unique_lock<TalosContextMutex> &lock) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  lock = std::unique_lock<TalosContextMutex>(context->mutex);
  entry = getFileUnlocked(context, descriptor);
  if (!entry) {
    setLastErrorUnlocked(context, "invalid file descriptor");
    return TALOS_RT_INVALID_HANDLE;
  }
  return TALOS_RT_OK;
}

} // namespace

bool talos_rt_file_name_unlocked(talos_rt_context *context, uint32_t descriptor,
                                 std::string_view &name) noexcept {
  name = {};
  if (!context)
    return false;
  FileEntry *entry = nullptr;
  if (descriptor & kFDTag) {
    entry = getFileUnlocked(context, descriptor);
  } else {
    if (descriptor == 0 || (descriptor & (descriptor - 1)) != 0)
      return false;
    uint32_t bit = 0;
    while ((descriptor & (uint32_t{1} << bit)) == 0)
      ++bit;
    if (bit >= context->mcd.size() || !context->mcd[bit].stream)
      return false;
    entry = &context->mcd[bit];
  }
  if (!entry || entry->name.empty())
    return false;
  name = entry->name;
  return true;
}

static void recordOpenError(talos_rt_context *context, int error) {
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  context->openError = error;
}

extern "C" talos_rt_status talos_rt_v1_file_open_mcd(talos_rt_context *context,
                                                     const char *path,
                                                     uint64_t pathSize,
                                                     uint32_t *outDescriptor) {
  if (!context || !outDescriptor)
    return TALOS_RT_INVALID_ARGUMENT;
  *outDescriptor = 0;
  return guarded(context, [&] {
    std::optional<std::string> pathString = copyCStringBytes(path, pathSize);
    if (!pathString) {
      setLastError(context, "file path is invalid or contains a NUL byte");
      recordOpenError(context, EINVAL);
      return TALOS_RT_INVALID_ARGUMENT;
    }
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (context->freeMCDs.empty()) {
      setLastErrorUnlocked(context, "no multichannel descriptor bits remain");
      context->openError = EMFILE;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    errno = 0;
    FILE *stream = std::fopen(pathString->c_str(), "wb");
    talos_rt_close_on_exec(stream);
    if (!stream) {
      int error = errno ? errno : EIO;
      setLastErrorUnlocked(context, "fopen failed: " + hostErrorMessage(error));
      context->openError = error;
      return TALOS_RT_IO_ERROR;
    }
    uint32_t bit = context->freeMCDs.back();
    context->freeMCDs.pop_back();
    context->mcd[bit] = {stream, 0, true, false, {}, std::move(*pathString)};
    changeFile(context, context->mcd[bit]);
    context->openError = 0;
    *outDescriptor = uint32_t{1} << bit;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_file_open(talos_rt_context *context, const char *path,
                      uint64_t pathSize, const char *mode, uint64_t modeSize,
                      uint32_t *outDescriptor) {
  if (!context || !outDescriptor)
    return TALOS_RT_INVALID_ARGUMENT;
  *outDescriptor = 0;
  return guarded(context, [&] {
    // Internal mode "\0m": `path` holds the text itself and the descriptor
    // reads it (IEEE 1800-2023 D.14, $sreadmemb/$sreadmemh). SystemVerilog
    // strings never hold NUL (6.16), so no $fopen mode can spell it.
    bool textStream = modeSize == 2 && mode[0] == '\0' && mode[1] == 'm';
    std::optional<std::string> pathString =
        textStream ? std::optional<std::string>(
                         std::string(path ? path : "", path ? pathSize : 0))
                   : copyCStringBytes(path, pathSize);
    std::optional<std::string> modeString =
        textStream ? std::optional<std::string>("r")
                   : copyCStringBytes(mode, modeSize);
    std::string normalized;
    if (!pathString) {
      setLastError(context, "file path is invalid or contains a NUL byte");
      recordOpenError(context, EINVAL);
      return TALOS_RT_INVALID_ARGUMENT;
    }
    if (!modeString || !normalizeMode(*modeString, normalized)) {
      setLastError(context, "invalid SystemVerilog file open mode");
      recordOpenError(context, EINVAL);
      return TALOS_RT_INVALID_ARGUMENT;
    }
    errno = 0;
    std::unique_ptr<FILE, decltype(&std::fclose)> stream(nullptr,
                                                         &std::fclose);
    if (textStream) {
      stream.reset(std::tmpfile());
      if (stream && ((!pathString->empty() &&
                      std::fwrite(pathString->data(), 1, pathString->size(),
                                  stream.get()) != pathString->size()) ||
                     std::fflush(stream.get()) != 0 ||
                     std::fseek(stream.get(), 0, SEEK_SET) != 0))
        stream.reset();
      pathString = "<string>";
    } else {
      stream.reset(std::fopen(pathString->c_str(), normalized.c_str()));
      talos_rt_close_on_exec(stream.get());
    }
    if (!stream) {
      int error = errno ? errno : EIO;
      setLastError(context, "fopen failed: " + hostErrorMessage(error));
      recordOpenError(context, error);
      return TALOS_RT_IO_ERROR;
    }
    // Access is tracked per descriptor so that reading a write-only file is
    // end-of-file, not a host I/O error that would abort the simulation.
    bool updating = normalized.find('+') != std::string::npos;
    bool writable = normalized.front() != 'r' || updating;
    bool readable = normalized.front() == 'r' || updating;
#if !defined(_WIN32)
    // On a POSIX pipe or other stream without a file position, stdio cannot
    // put unread read-ahead bytes back when an update stream switches to
    // output. Leave those bytes in the underlying stream.
    if (updating && ::lseek(::fileno(stream.get()), 0, SEEK_CUR) < 0 &&
        errno == ESPIPE &&
        std::setvbuf(stream.get(), nullptr, _IONBF, 0) != 0) {
      setLastError(context, "could not disable buffering for update stream");
      recordOpenError(context, EIO);
      return TALOS_RT_IO_ERROR;
    }
#endif
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    uint32_t index;
    if (!context->freeFiles.empty()) {
      index = context->freeFiles.back();
      context->freeFiles.pop_back();
      context->files[index] = {stream.get(), 0, writable, readable, {},
                               std::move(*pathString)};
    } else {
      if (context->files.size() > kFDIndexMask) {
        setLastErrorUnlocked(context, "file descriptor table is full");
        context->openError = EMFILE;
        return TALOS_RT_OUT_OF_RESOURCES;
      }
      index = static_cast<uint32_t>(context->files.size());
      context->files.push_back(
          {stream.get(), 0, writable, readable, {}, std::move(*pathString)});
    }
    changeFile(context, context->files[index]);
    context->openError = 0;
    stream.release();
    *outDescriptor = kFDTag | index;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_file_open_string_mcd(talos_rt_context *context,
                                 talos_rt_string_v1 path,
                                 uint32_t *outDescriptor) {
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(path, scratch, &bytes, &size);
  return status == TALOS_RT_OK
             ? talos_rt_v1_file_open_mcd(context, bytes, size, outDescriptor)
             : status;
}

extern "C" talos_rt_status
talos_rt_v1_file_open_string(talos_rt_context *context, talos_rt_string_v1 path,
                             talos_rt_string_v1 mode, uint32_t *outDescriptor) {
  char pathScratch[8] = {};
  char modeScratch[8] = {};
  const char *pathBytes = nullptr;
  const char *modeBytes = nullptr;
  uint64_t pathSize = 0;
  uint64_t modeSize = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(path, pathScratch, &pathBytes, &pathSize);
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_v1_string_view(mode, modeScratch, &modeBytes, &modeSize);
  return status == TALOS_RT_OK
             ? talos_rt_v1_file_open(context, pathBytes, pathSize, modeBytes,
                                     modeSize, outDescriptor)
             : status;
}

extern "C" talos_rt_status
talos_rt_v1_sdf_annotation_log(talos_rt_context *context,
                               talos_rt_string_v1 path,
                               talos_rt_string_v1 entries) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&]() -> talos_rt_status {
    char pathScratch[8] = {}, entryScratch[8] = {};
    const char *pathBytes = nullptr, *entryBytes = nullptr;
    uint64_t pathSize = 0, entrySize = 0;
    talos_rt_status status =
        talos_rt_v1_string_view(path, pathScratch, &pathBytes, &pathSize);
    if (status != TALOS_RT_OK)
      return status;
    status =
        talos_rt_v1_string_view(entries, entryScratch, &entryBytes, &entrySize);
    if (status != TALOS_RT_OK)
      return status;
    std::optional<std::string> name = copyCStringBytes(pathBytes, pathSize);
    if (!name || name->empty() || entrySize > SIZE_MAX) {
      setLastError(context, "invalid SDF annotation log path or data size");
      return TALOS_RT_INVALID_ARGUMENT;
    }
    std::error_code error;
    std::filesystem::path absolute = std::filesystem::absolute(*name, error);
    std::filesystem::path canonical;
    if (!error)
      canonical = std::filesystem::weakly_canonical(absolute, error);
    if (error) {
      setLastError(context, "could not resolve SDF annotation log '" + *name +
                                "': " + error.message());
      return TALOS_RT_IO_ERROR;
    }
    std::string key = canonical.generic_string();
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!context->sdfAnnotationLogs)
      context->sdfAnnotationLogs =
          std::make_unique<std::unordered_set<std::string>>();
    auto [position, first] = context->sdfAnnotationLogs->insert(std::move(key));
    // Truncate once per simulation. Further annotation calls naming this
    // file append even when their relative path spellings differ.
    errno = 0;
    FILE *stream = std::fopen(name->c_str(), first ? "wb" : "ab");
    talos_rt_close_on_exec(stream);
    if (!stream) {
      int failure = errno ? errno : EIO;
      if (first)
        context->sdfAnnotationLogs->erase(position);
      setLastErrorUnlocked(context, "could not open SDF annotation log '" +
                                        *name +
                                        "': " + hostErrorMessage(failure));
      return TALOS_RT_IO_ERROR;
    }
    int failure = 0;
    if (entrySize != 0 &&
        std::fwrite(entryBytes, 1, entrySize, stream) != entrySize)
      failure = errno ? errno : EIO;
    if (std::fclose(stream) != 0 && !failure)
      failure = errno ? errno : EIO;
    if (failure) {
      setLastErrorUnlocked(context, "could not write SDF annotation log '" +
                                        *name +
                                        "': " + hostErrorMessage(failure));
      return TALOS_RT_IO_ERROR;
    }
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_close(talos_rt_context *context,
                                                  uint32_t descriptor) {
  if (!context || descriptor == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (descriptor & kFDTag) {
      uint32_t index = descriptor & kFDIndexMask;
      if (index < 3) {
        setLastErrorUnlocked(context,
                             "predefined file descriptors cannot be closed");
        return TALOS_RT_INVALID_HANDLE;
      }
      FileEntry *entry = getFileUnlocked(context, descriptor);
      if (!entry) {
        setLastErrorUnlocked(context,
                             "invalid or already closed file descriptor");
        return TALOS_RT_INVALID_HANDLE;
      }
      // Add the slot first so an allocation failure leaves the descriptor open.
      context->freeFiles.push_back(index);
      errno = 0;
      int result = std::fclose(entry->stream);
      entry->stream = nullptr;
      std::string{}.swap(entry->pendingInput);
      entry->name.clear();
      changeFile(context, *entry);
      talos_rt_cancel_file_monitors_unlocked(context);
      if (result != 0) {
        recordIOError(context, *entry, "fclose failed");
        return TALOS_RT_IO_ERROR;
      }
      return TALOS_RT_OK;
    }

    for (uint32_t bit = 1; bit < 31; ++bit)
      if ((descriptor & (uint32_t{1} << bit)) && !context->mcd[bit].stream) {
        setLastErrorUnlocked(context, "invalid or already closed MCD channel");
        return TALOS_RT_INVALID_HANDLE;
      }
    talos_rt_status status = TALOS_RT_OK;
    for (uint32_t bit = 1; bit < 31; ++bit) {
      if ((descriptor & (uint32_t{1} << bit)) == 0)
        continue;
      errno = 0;
      int result = std::fclose(context->mcd[bit].stream);
      context->mcd[bit].stream = nullptr;
      context->mcd[bit].name.clear();
      context->freeMCDs.push_back(bit);
      changeFile(context, context->mcd[bit]);
      if (result != 0) {
        recordIOError(context, context->mcd[bit], "fclose failed");
        status = TALOS_RT_IO_ERROR;
      }
    }
    talos_rt_cancel_file_monitors_unlocked(context);
    return status;
  });
}

uint32_t talos_rt_bound_channels_unlocked(const talos_rt_context *context,
                                          uint32_t descriptor, uint64_t epoch) {
  if (descriptor & kFDTag) {
    uint32_t index = descriptor & kFDIndexMask;
    return index < context->files.size() &&
                   context->files[index].changedAt > epoch
               ? 0
               : descriptor;
  }
  for (uint32_t bit = 0; bit < 31; ++bit)
    if (context->mcd[bit].changedAt > epoch)
      descriptor &= ~(uint32_t{1} << bit);
  return descriptor;
}

extern "C" uint64_t talos_rt_v1_file_epoch(talos_rt_context *context) {
  if (!context)
    return 0;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  return context->fileEpoch;
}

extern "C" uint32_t talos_rt_v1_file_bound_channels(talos_rt_context *context,
                                                    uint32_t descriptor,
                                                    uint64_t epoch) {
  if (!context)
    return 0;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  return talos_rt_bound_channels_unlocked(context, descriptor, epoch);
}

extern "C" talos_rt_status talos_rt_v1_file_flush(talos_rt_context *context,
                                                  uint32_t descriptor) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto flush = [&](FileEntry &entry) {
      beginFileIO(entry);
      return flushOutput(context, entry);
    };
    if (descriptor == 0) {
      for (FileEntry &entry : context->mcd)
        if (entry.stream && entry.writable && !flush(entry))
          return TALOS_RT_IO_ERROR;
      // stdout is already represented by MCD bit zero. Include stderr and all
      // dynamically opened writable descriptors without flushing stdout twice.
      for (size_t index = 2; index < context->files.size(); ++index) {
        FileEntry &entry = context->files[index];
        if (entry.stream && entry.writable && !flush(entry))
          return TALOS_RT_IO_ERROR;
      }
      return TALOS_RT_OK;
    }
    Outputs outputs;
    if (!getOutputsUnlocked(context, descriptor, outputs)) {
      setLastErrorUnlocked(context, "invalid descriptor passed to flush");
      return TALOS_RT_INVALID_HANDLE;
    }
    for (FileEntry *entry : outputs)
      if (!flush(*entry))
        return TALOS_RT_IO_ERROR;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_file_write(talos_rt_context *context, uint32_t descriptor,
                       const void *data, uint64_t size, uint64_t *outWritten) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (outWritten)
    *outWritten = 0;
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    return writeUnlocked(context, descriptor, data, size, outWritten);
  });
}

extern "C" talos_rt_status talos_rt_v1_file_read(talos_rt_context *context,
                                                 uint32_t descriptor,
                                                 void *data, uint64_t size,
                                                 uint64_t *outRead) {
  if (!context || !outRead || !validBytes(data, size) ||
      size > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  *outRead = 0;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    if (size == 0)
      return TALOS_RT_OK;
    auto *bytes = static_cast<unsigned char *>(data);
    *outRead = std::min<uint64_t>(size, entry->pendingInput.size());
    for (uint64_t index = 0; index != *outRead; ++index)
      bytes[index] = static_cast<unsigned char>(takePushback(*entry));
    if (*outRead == size || !entry->readable)
      return TALOS_RT_OK;
    if (!prepareFileInput(context, *entry))
      return TALOS_RT_IO_ERROR;
    errno = 0;
    *outRead += std::fread(bytes + *outRead, 1,
                           static_cast<size_t>(size - *outRead), entry->stream);
    if (*outRead != size && std::ferror(entry->stream)) {
      recordIOError(context, *entry, "file read failed");
      return TALOS_RT_IO_ERROR;
    }
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_readmem_token(
    talos_rt_context *context, uint32_t descriptor, uint32_t radix,
    uint64_t bitWidth, void *value, uint64_t valueSize, void *unknown,
    uint64_t unknownSize, uint32_t *outKind, uint64_t *outAddress) {
  uint64_t requiredBytes = bitWidth / 8 + (bitWidth % 8 != 0);
  if (!context || (radix != 2 && radix != 16) || bitWidth == 0 ||
      valueSize != requiredBytes || unknownSize != requiredBytes ||
      !validBytes(value, valueSize) || !validBytes(unknown, unknownSize) ||
      !outKind || !outAddress)
    return TALOS_RT_INVALID_ARGUMENT;
  std::memset(value, 0, static_cast<size_t>(valueSize));
  std::memset(unknown, 0, static_cast<size_t>(unknownSize));
  *outKind = TALOS_RT_READMEM_EOF;
  *outAddress = 0;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    if (!entry->readable) {
      setLastErrorUnlocked(context, "$readmem input is not readable");
      return TALOS_RT_IO_ERROR;
    }
    if (!prepareFileInput(context, *entry))
      return TALOS_RT_IO_ERROR;
    ReadMemStream input(*entry);
    auto next = [&]() { return input.get(); };
    auto malformed = [&](std::string message) {
      setLastErrorUnlocked(context, std::move(message));
      return TALOS_RT_FORMAT_ERROR;
    };
    auto finishIO = [&]() {
      if (!std::ferror(entry->stream))
        return TALOS_RT_OK;
      recordIOError(context, *entry, "$readmem read failed");
      return TALOS_RT_IO_ERROR;
    };
    int character;
    for (;;) {
      character = next();
      while (character != EOF && scanSpace(character))
        character = next();
      if (character == EOF)
        return finishIO();
      if (character != '/')
        break;
      int second = next();
      if (second == '/') {
        do {
          character = next();
        } while (character != EOF && character != '\n' && character != '\r');
        if (character == EOF && std::ferror(entry->stream))
          return finishIO();
        continue;
      }
      if (second == '*') {
        int previous = 0;
        for (;;) {
          character = next();
          if (character == EOF)
            return std::ferror(entry->stream)
                       ? finishIO()
                       : malformed("unterminated $readmem block comment");
          if (previous == '*' && character == '/')
            break;
          previous = character;
        }
        continue;
      }
      if (second != EOF)
        entry->pendingInput.push_back(static_cast<char>(second));
      return malformed("invalid '/' in $readmem input");
    }
    if (character == '@') {
      uint64_t address = 0;
      bool haveDigit = false;
      for (;;) {
        character = next();
        unsigned digit =
            character >= '0' && character <= '9'   ? character - '0'
            : character >= 'a' && character <= 'f' ? character - 'a' + 10
            : character >= 'A' && character <= 'F' ? character - 'A' + 10
                                                   : 16;
        if (digit >= 16)
          break;
        haveDigit = true;
        if (address > (UINT64_MAX - digit) / 16)
          return malformed("$readmem address exceeds 64 bits");
        address = address * 16 + digit;
      }
      if (!haveDigit)
        return malformed("$readmem address marker has no hexadecimal digits");
      if (character != EOF)
        entry->pendingInput.push_back(static_cast<char>(character));
      if (character == EOF && std::ferror(entry->stream))
        return finishIO();
      *outKind = TALOS_RT_READMEM_ADDRESS;
      *outAddress = address;
      return TALOS_RT_OK;
    }
    // LRM 21.4 permits arbitrarily long binary/hex words and X/Z digits.
    // Destinations up to two machine words retain low bits as digits arrive,
    // avoiding a temporary string and a second parsing pass. Separate limbs
    // keep this path cheap on both native and wasm targets.
    bool scalarWord = bitWidth <= 64;
    bool doubleWord = bitWidth > 64 && bitWidth <= 128;
    uint64_t scalarValue = 0, scalarUnknown = 0;
    uint64_t highValue = 0, highUnknown = 0;
    unsigned bitsPerDigit = radix == 2 ? 1 : 4;
    unsigned digitMask = (1u << bitsPerDigit) - 1;
    bool haveCharacter = false;
    if (doubleWord && radix == 16) {
      // Known hexadecimal prefixes need only the value plane. Keep this
      // common memory-image loop free of per-digit width/radix tests and
      // unknown-plane shifts. The general loop resumes at the first X/Z or
      // underscore, preserving arbitrary-length words and low-bit truncation
      // (LRM 21.4), including a known prefix followed by unknown digits.
      ReadMemHexPrefix prefix = readMemHexPrefix(input, character);
      scalarValue = prefix.low;
      highValue = prefix.high;
      haveCharacter = prefix.haveDigit;
      character = prefix.next;
    }
    std::array<char, 64> shortDigits;
    size_t shortSize = 0;
    std::string digits;
    for (;;) {
      bool valid = character == '_' || character == 'x' || character == 'X' ||
                   character == 'z' || character == 'Z' ||
                   (character >= '0' && character <= '1') ||
                   (radix == 16 && ((character >= '2' && character <= '9') ||
                                    (character >= 'a' && character <= 'f') ||
                                    (character >= 'A' && character <= 'F')));
      if (!valid)
        break;
      haveCharacter = true;
      if (scalarWord || doubleWord) {
        if (character != '_') {
          unsigned digit =
              character >= '0' && character <= '9'   ? character - '0'
              : character >= 'a' && character <= 'f' ? character - 'a' + 10
              : character >= 'A' && character <= 'F' ? character - 'A' + 10
                                                     : 0;
          bool isX = character == 'x' || character == 'X';
          bool isZ = character == 'z' || character == 'Z';
          if (doubleWord) {
            highValue = (highValue << bitsPerDigit) |
                        (scalarValue >> (64 - bitsPerDigit));
            highUnknown = (highUnknown << bitsPerDigit) |
                          (scalarUnknown >> (64 - bitsPerDigit));
          }
          scalarValue =
              (scalarValue << bitsPerDigit) | (isZ ? digitMask : digit);
          scalarUnknown =
              (scalarUnknown << bitsPerDigit) | (isX || isZ ? digitMask : 0);
        }
      } else {
        if (shortSize == shortDigits.size()) {
          digits.append(shortDigits.data(), shortSize);
          shortSize = 0;
        }
        shortDigits[shortSize++] = static_cast<char>(character);
      }
      character = next();
    }
    if (!haveCharacter)
      return malformed("invalid character in $readmem input");
    if (character != EOF)
      entry->pendingInput.push_back(static_cast<char>(character));
    if (character == EOF && std::ferror(entry->stream))
      return finishIO();
    auto *valueBytes = static_cast<uint8_t *>(value);
    auto *unknownBytes = static_cast<uint8_t *>(unknown);
    if (scalarWord) {
      uint64_t mask =
          bitWidth == 64 ? UINT64_MAX : (uint64_t{1} << bitWidth) - 1;
      scalarValue &= mask;
      scalarUnknown &= mask;
      for (uint64_t byte = 0; byte != requiredBytes; ++byte) {
        valueBytes[byte] = static_cast<uint8_t>(scalarValue >> (byte * 8));
        unknownBytes[byte] = static_cast<uint8_t>(scalarUnknown >> (byte * 8));
      }
      *outKind = TALOS_RT_READMEM_DATA;
      return TALOS_RT_OK;
    }
    if (doubleWord) {
      uint64_t mask =
          bitWidth == 128 ? UINT64_MAX : (uint64_t{1} << (bitWidth - 64)) - 1;
      highValue &= mask;
      highUnknown &= mask;
      for (uint64_t byte = 0; byte != 8; ++byte) {
        valueBytes[byte] = static_cast<uint8_t>(scalarValue >> (byte * 8));
        unknownBytes[byte] = static_cast<uint8_t>(scalarUnknown >> (byte * 8));
      }
      for (uint64_t byte = 8; byte != requiredBytes; ++byte) {
        valueBytes[byte] = static_cast<uint8_t>(highValue >> ((byte - 8) * 8));
        unknownBytes[byte] =
            static_cast<uint8_t>(highUnknown >> ((byte - 8) * 8));
      }
      *outKind = TALOS_RT_READMEM_DATA;
      return TALOS_RT_OK;
    }
    // Most wide words fit in the local buffer; longer words remain unbounded
    // as required by LRM 21.4. Append full chunks rather than individual bytes.
    std::string_view wideDigits(shortDigits.data(), shortSize);
    if (!digits.empty()) {
      digits.append(shortDigits.data(), shortSize);
      wideDigits = digits;
    }
    uint64_t outputBit = 0;
    for (auto position = wideDigits.rbegin(); position != wideDigits.rend();
         ++position) {
      char digitCharacter = *position;
      if (digitCharacter == '_')
        continue;
      unsigned digit = digitCharacter >= '0' && digitCharacter <= '9'
                           ? digitCharacter - '0'
                       : digitCharacter >= 'a' && digitCharacter <= 'f'
                           ? digitCharacter - 'a' + 10
                       : digitCharacter >= 'A' && digitCharacter <= 'F'
                           ? digitCharacter - 'A' + 10
                           : 0;
      bool isX = digitCharacter == 'x' || digitCharacter == 'X';
      bool isZ = digitCharacter == 'z' || digitCharacter == 'Z';
      unsigned bits = std::min<uint64_t>(bitsPerDigit, bitWidth - outputBit);
      uint8_t mask = (1u << bits) - 1;
      unsigned shift = outputBit % 8;
      valueBytes[outputBit / 8] |= (isZ ? mask : digit & mask) << shift;
      if (isX || isZ)
        unknownBytes[outputBit / 8] |= mask << shift;
      outputBit += bits;
      if (outputBit == bitWidth)
        break;
    }
    *outKind = TALOS_RT_READMEM_DATA;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_getc(talos_rt_context *context,
                                                 uint32_t descriptor,
                                                 uint8_t *outByte) {
  if (!context || !outByte)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    if (!entry->pendingInput.empty()) {
      *outByte = static_cast<uint8_t>(takePushback(*entry));
      return TALOS_RT_OK;
    }
    if (!entry->readable) {
      // Reading a write-only descriptor is a read error (21.3.1,
      // 21.3.4.1, lrm-2023.txt:43853-43865, 44064-44079).
      recordIOError(context, *entry, "fgetc failed", EBADF);
      return TALOS_RT_EOF;
    }
    if (!prepareFileInput(context, *entry))
      return TALOS_RT_IO_ERROR;
    errno = 0;
    int character = std::fgetc(entry->stream);
    if (character != EOF) {
      *outByte = static_cast<uint8_t>(character);
      return TALOS_RT_OK;
    }
    if (std::ferror(entry->stream)) {
      recordIOError(context, *entry, "fgetc failed");
      return TALOS_RT_IO_ERROR;
    }
    return TALOS_RT_EOF;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_ungetc(talos_rt_context *context,
                                                   uint32_t descriptor,
                                                   uint8_t byte) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    // 21.3.4.1 (lrm-2023.txt:44099-44104) pushes a byte into the
    // descriptor. Host ungetc can reject an update stream before its first
    // read or after repositioning.
    if (!entry->readable && !entry->pendingInput.empty()) {
      recordIOError(context, *entry, "ungetc buffer is full", ENOSPC);
      return TALOS_RT_EOF;
    }
    entry->pendingInput.push_back(static_cast<char>(byte));
    std::clearerr(entry->stream);
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_file_getline(talos_rt_context *context, uint32_t descriptor,
                         uint64_t maxBytes, talos_rt_buffer_v1 *outLine) {
  if (!context || !outLine)
    return TALOS_RT_INVALID_ARGUMENT;
  outLine->data = nullptr;
  outLine->size = 0;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    std::string line;
    while (line.size() < maxBytes && !entry->pendingInput.empty()) {
      char character = static_cast<char>(takePushback(*entry));
      line.push_back(character);
      if (character == '\n')
        return makeBuffer(line, outLine);
    }
    if (entry->readable && line.size() < maxBytes) {
      if (!prepareFileInput(context, *entry))
        return TALOS_RT_IO_ERROR;
      errno = 0;
      while (line.size() < maxBytes) {
        int character = std::fgetc(entry->stream);
        if (character == EOF)
          break;
        line.push_back(static_cast<char>(character));
        if (character == '\n')
          break;
      }
    }
    if (line.empty() && entry->pendingInput.empty() &&
        (!entry->readable || std::feof(entry->stream)))
      return TALOS_RT_EOF;
    if (std::ferror(entry->stream)) {
      recordIOError(context, *entry, "line read failed");
      return TALOS_RT_IO_ERROR;
    }
    return makeBuffer(line, outLine);
  });
}

extern "C" talos_rt_status talos_rt_v1_file_getline_string(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane, uint32_t descriptor,
    talos_rt_string_v1 *outString, uint32_t *outCount) {
  if (!outString || !outCount)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  *outCount = 0;
  talos_rt_buffer_v1 line{};
  talos_rt_status status =
      talos_rt_v1_file_getline(context, descriptor, UINT64_MAX, &line);
  if (status == TALOS_RT_EOF)
    return TALOS_RT_OK;
  if (status != TALOS_RT_OK)
    return status;
  if (line.size > UINT32_MAX) {
    talos_rt_v1_buffer_release(&line);
    return TALOS_RT_OUT_OF_RESOURCES;
  }
  status = talos_rt_v1_string_create(
      lane, reinterpret_cast<const char *>(line.data), line.size, outString);
  if (status == TALOS_RT_OK)
    *outCount = static_cast<uint32_t>(line.size);
  talos_rt_v1_buffer_release(&line);
  return status;
}

extern "C" talos_rt_status talos_rt_v1_file_scan_field(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane, uint32_t descriptor,
    uint32_t enabled, const char *prefix, uint64_t prefixSize,
    uint32_t specifier, uint64_t width, talos_rt_string_v1 *outField,
    uint32_t *outOk, uint32_t *outEOF) {
  if (!context || !lane || !outField || !outOk || !outEOF || enabled > 1 ||
      (!prefix && prefixSize != 0))
    return TALOS_RT_INVALID_ARGUMENT;
  *outField = 0;
  *outOk = 0;
  *outEOF = 0;
  if (!enabled)
    return TALOS_RT_OK;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    // IEEE 1800-2017 21.3.4.3 ends $fscanf with EOF when the input ends before
    // the first conversion, and a descriptor that was never opened has no
    // input to begin with -- $fopen hands back 0 for a file it could not open.
    // That is a failed conversion, not a failed simulation, so it reads as end
    // of file like every other read on a descriptor that cannot deliver.
    if (status == TALOS_RT_INVALID_HANDLE) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    if (!prepareFileInput(context, *entry)) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    std::string field;
    errno = 0;
    // Dispatch once so ordinary readable streams retain direct stdio calls in
    // their specialized scan loop. A non-readable stream can still supply the
    // one byte held by $ungetc, after which its synthetic reader reports EOF.
    ScanResult result = entry->readable
                            ? scanFileField<false>(*entry, prefix, prefixSize,
                                                   specifier, width, field)
                            : scanFileField<true>(*entry, prefix, prefixSize,
                                                  specifier, width, field);
    if (result == ScanResult::Error) {
      recordIOError(context, *entry, "formatted file read failed");
      // A host read error is an fscanf input failure, not a simulation
      // failure. The lowering returns EOF when no conversion was assigned and
      // otherwise preserves the preceding assignment count; $ferror exposes
      // the recorded host error independently from $feof.
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (result == ScanResult::EndOfFile) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (result == ScanResult::Mismatch)
      return TALOS_RT_OK;
    status =
        talos_rt_v1_string_create(lane, field.data(), field.size(), outField);
    if (status == TALOS_RT_OK)
      *outOk = 1;
    return status;
  });
}

extern "C" TALOS_RT_FEATURE_TEXT talos_rt_status talos_rt_v1_file_scan_dynamic(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane, uint32_t descriptor,
    talos_rt_string_v1 format, uint32_t planCursor, uint32_t enabled,
    uint32_t finalize, uint64_t allowedSpecifiers, uint64_t rawTwoStateBytes,
    uint64_t rawFourStateBytes, talos_rt_string_v1 *outField,
    uint32_t *outPlanCursor, uint32_t *outSpecifier, uint32_t *outOk,
    uint32_t *outEOF) {
  if (!context || !lane || !outField || !outPlanCursor || !outSpecifier ||
      !outOk || !outEOF || enabled > 1 || finalize > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_lane_context(lane) != context)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status ownership = talos_rt_validate_string(context, format);
  if (ownership != TALOS_RT_OK)
    return ownership;
  *outField = 0;
  *outPlanCursor = planCursor;
  *outSpecifier = 0;
  *outOk = 0;
  *outEOF = 0;
  if (!enabled)
    return TALOS_RT_OK;

  std::shared_ptr<const DynamicScanPlan> plan;
  talos_rt_status status = talos_rt_dynamic_scan_plan(context, format, plan);
  if (status != TALOS_RT_OK)
    return status;
  if (!plan->error.empty()) {
    std::fprintf(stderr, "error: malformed dynamic $fscanf conversion '%s'\n",
                 plan->error.c_str());
    return TALOS_RT_INVALID_ARGUMENT;
  }
  if (planCursor > plan->conversions.size()) {
    std::fprintf(stderr, "error: invalid dynamic $fscanf format cursor\n");
    return TALOS_RT_INVALID_ARGUMENT;
  }

  return talos_rt_feature_guarded(context, [&]() {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status checked =
        checkFileArguments(context, descriptor, entry, lock);
    if (checked == TALOS_RT_INVALID_HANDLE) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (checked != TALOS_RT_OK)
      return checked;
    beginFileIO(*entry);
    if (!prepareFileInput(context, *entry)) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }

    auto letter = [](uint32_t specifier) {
      return static_cast<char>(std::tolower(
          static_cast<unsigned char>(static_cast<char>(specifier))));
    };
    auto allowed = [&](uint32_t specifier) {
      char normalized = letter(specifier);
      return normalized >= 'a' && normalized <= 'z' &&
             (allowedSpecifiers &
              (UINT64_C(1) << static_cast<unsigned>(normalized - 'a'))) != 0;
    };
    auto conversionKind = [&](uint32_t specifier) {
      switch (letter(specifier)) {
      case 's':
      case 'c':
        return TALOS_RT_SCAN_DYNAMIC_TEXT;
      case 'm':
        return TALOS_RT_SCAN_DYNAMIC_HIERARCHY;
      case 'e':
      case 'f':
      case 'g':
        return TALOS_RT_SCAN_DYNAMIC_REAL;
      case 't':
        return TALOS_RT_SCAN_DYNAMIC_TIME;
      case 'b':
      case 'v':
        return TALOS_RT_SCAN_DYNAMIC_LOGIC2;
      case 'o':
        return TALOS_RT_SCAN_DYNAMIC_LOGIC8;
      case 'd':
        return TALOS_RT_SCAN_DYNAMIC_LOGIC10;
      case 'u':
        return TALOS_RT_SCAN_DYNAMIC_RAW2;
      case 'z':
        return TALOS_RT_SCAN_DYNAMIC_RAW4;
      default:
        return TALOS_RT_SCAN_DYNAMIC_LOGIC16;
      }
    };
    auto interpret = [&](auto synthetic) -> talos_rt_status {
      constexpr bool Synthetic = decltype(synthetic)::value;
      for (size_t ordinal = planCursor; ordinal != plan->conversions.size();
           ++ordinal) {
        const DynamicScanConversion &conversion = plan->conversions[ordinal];
        char normalized = letter(conversion.specifier);
        if (!conversion.suppressed) {
          if (finalize) {
            std::fprintf(stderr, "error: dynamic $fscanf format has more "
                                 "conversions than destinations\n");
            return TALOS_RT_INVALID_ARGUMENT;
          }
          if (!allowed(conversion.specifier)) {
            std::fprintf(stderr,
                         "error: dynamic $fscanf %%%c is incompatible with "
                         "destination %u\n",
                         static_cast<char>(conversion.specifier),
                         planCursor + 1);
            return TALOS_RT_INVALID_ARGUMENT;
          }
        }

        ScanResult result;
        std::string field;
        if (normalized == 'u' || normalized == 'z') {
          uint64_t rawSize =
              normalized == 'u' ? rawTwoStateBytes : rawFourStateBytes;
          if (conversion.suppressed)
            rawSize = conversion.width;
          if (rawSize == 0) {
            std::fprintf(
                stderr,
                "error: dynamic $fscanf assignment suppression for raw "
                "%%%c requires an explicit byte count\n",
                static_cast<char>(conversion.specifier));
            return TALOS_RT_INVALID_ARGUMENT;
          }
          result = scanFileRaw<Synthetic>(*entry, conversion.prefix.data(),
                                          conversion.prefix.size(), rawSize,
                                          conversion.width, field);
        } else {
          result = scanFileField<Synthetic>(
              *entry, conversion.prefix.data(), conversion.prefix.size(),
              conversion.specifier, conversion.width, field);
        }
        if (result == ScanResult::Error) {
          recordIOError(context, *entry, "dynamic formatted file read failed");
          *outEOF = 1;
          return TALOS_RT_OK;
        }
        if (result == ScanResult::EndOfFile) {
          *outEOF = 1;
          return TALOS_RT_OK;
        }
        if (result == ScanResult::Mismatch)
          return TALOS_RT_OK;
        *outPlanCursor = static_cast<uint32_t>(ordinal + 1);
        if (!conversion.suppressed) {
          talos_rt_status created = talos_rt_v1_string_create(
              lane, field.data(), field.size(), outField);
          if (created != TALOS_RT_OK)
            return created;
          *outSpecifier = conversionKind(conversion.specifier);
          *outOk = 1;
          return TALOS_RT_OK;
        }
      }

      if (!finalize) {
        std::fprintf(stderr,
                     "error: dynamic $fscanf format has fewer conversions "
                     "than destinations\n");
        return TALOS_RT_INVALID_ARGUMENT;
      }
      std::string ignored;
      ScanResult result = scanFileField<Synthetic>(
          *entry, plan->suffix.data(), plan->suffix.size(), 'm', 0, ignored);
      if (result == ScanResult::Error) {
        recordIOError(context, *entry, "dynamic formatted file read failed");
        *outEOF = 1;
        return TALOS_RT_OK;
      }
      if (result == ScanResult::EndOfFile)
        *outEOF = 1;
      else if (result == ScanResult::Match)
        *outOk = 1;
      *outPlanCursor = static_cast<uint32_t>(plan->conversions.size());
      return TALOS_RT_OK;
    };
    errno = 0;
    return entry->readable ? interpret(std::integral_constant<bool, false>{})
                           : interpret(std::integral_constant<bool, true>{});
  });
}

extern "C" talos_rt_status talos_rt_v1_file_scan_raw(
    talos_rt_context *context, uint32_t descriptor, uint32_t enabled,
    const char *prefix, uint64_t prefixSize, uint64_t rawSize,
    uint64_t bitWidth, uint32_t fourState, uint64_t maxWidth, void *value,
    uint64_t valueSize, void *unknown, uint64_t unknownSize, uint32_t *outOk,
    uint32_t *outEOF) {
  auto expectedSize = bitWidth
                          ? talos_rt_scan_raw_size(bitWidth, fourState != 0)
                          : std::optional<uint64_t>(rawSize);
  uint64_t packedSize = bitWidth / 8 + (bitWidth % 8 != 0);
  if (!context || !outOk || !outEOF || enabled > 1 || fourState > 1 ||
      !expectedSize || rawSize == 0 || *expectedSize != rawSize ||
      rawSize > std::numeric_limits<size_t>::max() ||
      rawSize > std::string{}.max_size() ||
      packedSize > std::numeric_limits<size_t>::max() ||
      !validBytes(prefix, prefixSize) ||
      (bitWidth &&
       (!validBytes(value, valueSize) || !validBytes(unknown, unknownSize) ||
        valueSize < packedSize || unknownSize < packedSize)))
    return TALOS_RT_INVALID_ARGUMENT;
  *outOk = 0;
  *outEOF = 0;
  if (bitWidth) {
    std::memset(value, 0, static_cast<size_t>(packedSize));
    std::memset(unknown, 0, static_cast<size_t>(packedSize));
  }
  if (!enabled)
    return TALOS_RT_OK;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status == TALOS_RT_INVALID_HANDLE) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    if (!prepareFileInput(context, *entry)) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    std::string raw;
    raw.reserve(static_cast<size_t>(rawSize));
    errno = 0;
    ScanResult result = entry->readable
                            ? scanFileRaw<false>(*entry, prefix, prefixSize,
                                                 rawSize, maxWidth, raw)
                            : scanFileRaw<true>(*entry, prefix, prefixSize,
                                                rawSize, maxWidth, raw);
    if (result == ScanResult::Error) {
      recordIOError(context, *entry, "formatted raw file read failed");
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (result == ScanResult::EndOfFile) {
      *outEOF = 1;
      return TALOS_RT_OK;
    }
    if (result == ScanResult::Mismatch)
      return TALOS_RT_OK;
    if (bitWidth && !talos_rt_decode_scan_raw(raw.data(), raw.size(), bitWidth,
                                              fourState != 0, value, valueSize,
                                              unknown, unknownSize))
      return TALOS_RT_INVALID_ARGUMENT;
    *outOk = 1;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_eof(talos_rt_context *context,
                                                uint32_t descriptor,
                                                uint32_t *outIsEOF) {
  if (!context || !outIsEOF)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    // $feof only queries the stream's EOF state (21.3.8,
    // lrm-2023.txt:44490-44497), so it leaves the last I/O result alone.
    *outIsEOF = entry->pendingInput.empty() &&
                (!entry->readable || std::feof(entry->stream));
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_file_error(talos_rt_context *context, uint32_t descriptor,
                       int32_t *outErrorCode, talos_rt_buffer_v1 *outMessage) {
  if (!context || !outErrorCode || !outMessage)
    return TALOS_RT_INVALID_ARGUMENT;
  outMessage->data = nullptr;
  outMessage->size = 0;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    // IEEE 1800-2023 21.3.1: 0 is what $fopen returns for a file that could
    // not be opened, and 21.3.7 describes that error.
    if (descriptor == 0) {
      lock = std::unique_lock<TalosContextMutex>(context->mutex);
      *outErrorCode = context->openError;
      return makeBuffer(
          context->openError ? hostErrorMessage(context->openError) : "",
          outMessage);
    }
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    int error = entry->lastError;
    *outErrorCode = error;
    return makeBuffer(error ? hostErrorMessage(error) : "", outMessage);
  });
}

extern "C" talos_rt_status talos_rt_v1_file_error_string(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane, uint32_t descriptor,
    talos_rt_string_v1 *outMessage, int32_t *outErrorCode) {
  if (!outMessage || !outErrorCode)
    return TALOS_RT_INVALID_ARGUMENT;
  *outMessage = 0;
  *outErrorCode = 0;
  talos_rt_buffer_v1 message{};
  int32_t code = 0;
  talos_rt_status status =
      talos_rt_v1_file_error(context, descriptor, &code, &message);
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_v1_string_create(
      lane, reinterpret_cast<const char *>(message.data), message.size,
      outMessage);
  if (status == TALOS_RT_OK)
    *outErrorCode = code;
  talos_rt_v1_buffer_release(&message);
  return status;
}

extern "C" talos_rt_status talos_rt_v1_file_seek(talos_rt_context *context,
                                                 uint32_t descriptor,
                                                 int64_t offset,
                                                 talos_rt_seek_origin origin) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  int hostOrigin = origin == TALOS_RT_SEEK_SET   ? SEEK_SET
                   : origin == TALOS_RT_SEEK_CUR ? SEEK_CUR
                   : origin == TALOS_RT_SEEK_END ? SEEK_END
                                                 : -1;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    if (hostOrigin == -1) {
      recordIOError(context, *entry, "fseek failed", EINVAL);
      return TALOS_RT_INVALID_ARGUMENT;
    }
    if (!seekFile(*entry, offset, hostOrigin)) {
      recordIOError(context, *entry, "fseek failed");
      return TALOS_RT_IO_ERROR;
    }
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_tell(talos_rt_context *context,
                                                 uint32_t descriptor,
                                                 int64_t *outOffset) {
  if (!context || !outOffset)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    FileEntry *entry;
    std::unique_lock<TalosContextMutex> lock;
    talos_rt_status status =
        checkFileArguments(context, descriptor, entry, lock);
    if (status != TALOS_RT_OK)
      return status;
    beginFileIO(*entry);
    errno = 0;
    int64_t offset = logicalFilePosition(*entry);
    if (offset < 0) {
      recordIOError(context, *entry, "ftell failed");
      return TALOS_RT_IO_ERROR;
    }
    *outOffset = offset;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_file_rewind(talos_rt_context *context,
                                                   uint32_t descriptor) {
  return talos_rt_v1_file_seek(context, descriptor, 0, TALOS_RT_SEEK_SET);
}
