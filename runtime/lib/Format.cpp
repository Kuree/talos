//===- Format.cpp - Talos runtime formatting and display ----------------===//

#include "DesignBytecodeNets.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/LiteralFormat.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// Snapshot of the context's $timeformat override, taken under the context lock
// so a concurrent $timeformat cannot tear the suffix out from under %t.
struct TimeOverride {
  bool active = false;
  // Decimal exponent, in seconds, of the unit %t reports in.
  int32_t units = 0;
  uint32_t fractionDigits = 0;
  uint32_t width = 20;
  std::string suffix;
};

struct FormatOptions {
  std::optional<uint32_t> width;
  std::optional<uint32_t> precision;
  bool left = false;
  bool zero = false;
};

struct LogicView {
  uint64_t width = 0;
  bool isSigned = false;
  const uint64_t *value = nullptr;
  const uint64_t *unknown = nullptr;
};

uint64_t wordCount(uint64_t width) { return (width + 63) / 64; }

uint64_t lowMask(unsigned bits) {
  if (bits == 0 || bits == 64)
    return std::numeric_limits<uint64_t>::max();
  return (uint64_t{1} << bits) - 1;
}

uint64_t finalWordMask(uint64_t width) {
  return lowMask(static_cast<unsigned>(width % 64));
}

bool getLogicView(const talos_rt_arg_v1 &argument, LogicView &view) {
  if (argument.kind == TALOS_RT_ARG_LOGIC) {
    if (argument.size == 0 ||
        argument.size > std::numeric_limits<uint32_t>::max() || !argument.data)
      return false;
    view = {argument.size, (argument.flags & TALOS_RT_ARG_SIGNED) != 0,
            static_cast<const uint64_t *>(argument.data), argument.unknown};
    return true;
  }
  if (argument.kind == TALOS_RT_ARG_TIME) {
    if (!argument.data)
      return false;
    view = {64, false, static_cast<const uint64_t *>(argument.data), nullptr};
    return true;
  }
  if (argument.kind == TALOS_RT_ARG_ENUM) {
    if (argument.size != 0 || argument.unknown || !argument.data ||
        (argument.flags & ~TALOS_RT_ARG_SIGNED) != 0)
      return false;
    const auto *enumeration =
        static_cast<const talos_rt_enum_arg_v1 *>(argument.data);
    if (enumeration->width == 0 ||
        enumeration->width > std::numeric_limits<uint32_t>::max() ||
        !enumeration->value || enumeration->reserved != 0 ||
        enumeration->flags != argument.flags)
      return false;
    view = {enumeration->width, (enumeration->flags & TALOS_RT_ARG_SIGNED) != 0,
            enumeration->value, enumeration->unknown};
    return true;
  }
  if (argument.kind == TALOS_RT_ARG_NET) {
    if (argument.size != 0 || argument.unknown || !argument.data ||
        (argument.flags & ~TALOS_RT_ARG_SIGNED) != 0)
      return false;
    const auto *net = static_cast<const talos_rt_net_arg_v1 *>(argument.data);
    if (net->width == 0 || net->width > std::numeric_limits<uint32_t>::max() ||
        !net->value || net->native_state > 1 || net->flags != argument.flags)
      return false;
    view = {net->width, (net->flags & TALOS_RT_ARG_SIGNED) != 0, net->value,
            net->unknown};
    return true;
  }
  return false;
}

// The text that %p prints for an enum or net argument, or nothing.
bool getValueName(const talos_rt_arg_v1 &argument, char scratch[8],
                  const char *&data, uint64_t &size) {
  data = "";
  size = 0;
  LogicView ignored;
  if ((argument.kind != TALOS_RT_ARG_ENUM &&
       argument.kind != TALOS_RT_ARG_NET) ||
      !getLogicView(argument, ignored))
    return false;
  talos_rt_string_v1 name =
      argument.kind == TALOS_RT_ARG_ENUM
          ? static_cast<const talos_rt_enum_arg_v1 *>(argument.data)->name
          : static_cast<const talos_rt_net_arg_v1 *>(argument.data)->name;
  return talos_rt_v1_string_view(name, scratch, &data, &size) == TALOS_RT_OK;
}

bool getStringBytes(const talos_rt_arg_v1 &argument, char scratch[8],
                    const char *&data, uint64_t &size) {
  data = "";
  size = 0;
  if (argument.kind == TALOS_RT_ARG_STRING) {
    if (!validBytes(argument.data, argument.size))
      return false;
    data = argument.data ? static_cast<const char *>(argument.data) : "";
    size = argument.size;
    return true;
  }
  if (argument.kind != TALOS_RT_ARG_MANAGED_STRING || argument.size != 0 ||
      !argument.data)
    return false;
  talos_rt_string_v1 string = 0;
  std::memcpy(&string, argument.data, sizeof(string));
  return talos_rt_v1_string_view(string, scratch, &data, &size) == TALOS_RT_OK;
}

bool getStringLogicView(const talos_rt_arg_v1 &argument,
                        std::vector<uint64_t> &storage, LogicView &view) {
  char scratch[8];
  const char *bytes = nullptr;
  uint64_t size = 0;
  if (!getStringBytes(argument, scratch, bytes, size) || size == 0 ||
      size > std::numeric_limits<uint32_t>::max() / 8)
    return false;
  uint64_t width = size * 8;
  storage.assign(static_cast<size_t>(wordCount(width)), 0);
  // A SystemVerilog string's first byte is its most-significant byte when it
  // participates in an integral format conversion.
  for (uint64_t index = 0; index != size; ++index) {
    uint64_t bit = (size - index - 1) * 8;
    storage[bit / 64] |= uint64_t{static_cast<unsigned char>(bytes[index])}
                         << (bit % 64);
  }
  view = {width, false, storage.data(), nullptr};
  return true;
}

bool valueBit(const LogicView &view, uint64_t bit) {
  return ((view.value[bit / 64] >> (bit % 64)) & 1) != 0;
}

bool unknownBit(const LogicView &view, uint64_t bit) {
  return view.unknown && ((view.unknown[bit / 64] >> (bit % 64)) & 1) != 0;
}

void applyPadding(std::string &output, std::string_view field, uint32_t width,
                  bool left, char padding) {
  if (field.size() >= width) {
    output += field;
    return;
  }
  // Append the pad and field directly into the output rather than building a
  // separate pad string and a `pad + field` temporary. For pathological field
  // widths this keeps peak memory to a single copy of the padded field.
  size_t padCount = width - field.size();
  if (left) {
    output += field;
    output.append(padCount, padding);
  } else {
    output.append(padCount, padding);
    output += field;
  }
}

char groupDigit(const LogicView &view, uint64_t lowBit, unsigned groupBits) {
  static constexpr char digits[] = "0123456789abcdef";
  unsigned validBits =
      static_cast<unsigned>(std::min<uint64_t>(groupBits, view.width - lowBit));
  unsigned mask = (1u << validBits) - 1;
  auto extract = [&](const uint64_t *plane) -> unsigned {
    if (!plane)
      return 0;
    uint64_t word = lowBit / 64;
    unsigned shift = lowBit % 64;
    uint64_t bits = plane[word] >> shift;
    // Octal groups can straddle a word. validBits excludes padding in the
    // final limb, so the second load is present only when that limb exists.
    if (shift + validBits > 64)
      bits |= plane[word + 1] << (64 - shift);
    return static_cast<unsigned>(bits) & mask;
  };
  unsigned value = extract(view.value);
  unsigned unknown = extract(view.unknown);
  if (!unknown)
    return digits[value];
  if (unknown == mask && value == 0)
    return 'x';
  if (unknown == mask && value == mask)
    return 'z';
  if ((unknown & ~value) != 0)
    return 'X';
  return 'Z';
}

std::string baseDigits(const LogicView &view, unsigned groupBits) {
  uint64_t groups = (view.width + groupBits - 1) / groupBits;
  std::string result(static_cast<size_t>(groups), '\0');
  for (uint64_t group = groups; group > 0; --group)
    result[groups - group] =
        groupDigit(view, (group - 1) * groupBits, groupBits);

  size_t leading = 0;
  while (leading + 1 < result.size() && result[leading] == '0')
    ++leading;
  bool stripped = leading != 0;
  result.erase(0, leading);
  if (stripped && !result.empty() &&
      (result.front() == 'x' || result.front() == 'z'))
    result.insert(result.begin(), '0');
  return result;
}

std::vector<uint64_t> magnitudeWords(const LogicView &view, bool &negative) {
  uint64_t words = wordCount(view.width);
  std::vector<uint64_t> result(view.value, view.value + words);
  result.back() &= finalWordMask(view.width);
  negative = view.isSigned && valueBit(view, view.width - 1);
  if (!negative)
    return result;

  for (uint64_t &word : result)
    word = ~word;
  result.back() &= finalWordMask(view.width);
  uint64_t carry = 1;
  for (uint64_t &word : result) {
    uint64_t old = word;
    word += carry;
    carry = carry && word < old;
    if (!carry)
      break;
  }
  result.back() &= finalWordMask(view.width);
  return result;
}

bool wordsAreZero(const std::vector<uint64_t> &words) {
  return std::all_of(words.begin(), words.end(),
                     [](uint64_t word) { return word == 0; });
}

unsigned divideWordsBy10(std::vector<uint64_t> &words) {
  unsigned remainder = 0;
  for (size_t index = words.size(); index > 0; --index) {
#if defined(__SIZEOF_INT128__)
    __uint128_t dividend =
        (static_cast<__uint128_t>(remainder) << 64) | words[index - 1];
    words[index - 1] = static_cast<uint64_t>(dividend / 10);
    remainder = static_cast<unsigned>(dividend % 10);
#else
    uint64_t quotient = 0;
    for (int bit = 63; bit >= 0; --bit) {
      remainder = remainder * 2 + ((words[index - 1] >> bit) & 1);
      if (remainder >= 10) {
        remainder -= 10;
        quotient |= uint64_t{1} << bit;
      }
    }
    words[index - 1] = quotient;
#endif
  }
  return remainder;
}

uint64_t multiplyHigh(uint64_t left, uint64_t right) {
#if defined(__SIZEOF_INT128__)
  return static_cast<uint64_t>((static_cast<__uint128_t>(left) * right) >> 64);
#else
  uint64_t leftLow = static_cast<uint32_t>(left);
  uint64_t leftHigh = left >> 32;
  uint64_t rightLow = static_cast<uint32_t>(right);
  uint64_t rightHigh = right >> 32;
  uint64_t lowProduct = leftLow * rightLow;
  uint64_t crossLow = leftLow * rightHigh;
  uint64_t crossHigh = leftHigh * rightLow;
  uint64_t middle = (lowProduct >> 32) + static_cast<uint32_t>(crossLow) +
                    static_cast<uint32_t>(crossHigh);
  return leftHigh * rightHigh + (crossLow >> 32) + (crossHigh >> 32) +
         (middle >> 32);
#endif
}

void multiplyWords(std::vector<uint64_t> &words, uint64_t multiplier) {
  uint64_t carry = 0;
  for (uint64_t &word : words) {
    uint64_t high = multiplyHigh(word, multiplier);
    uint64_t low = word * multiplier;
    uint64_t scaled = low + carry;
    high += scaled < low;
    word = scaled;
    carry = high;
  }
  if (carry)
    words.push_back(carry);
}

std::string knownDecimal(const LogicView &view, uint64_t multiplier = 1) {
  if (view.width && view.width <= 64) {
    uint64_t mask = finalWordMask(view.width);
    uint64_t value = view.value[0] & mask;
    bool negative = view.isSigned && (value >> (view.width - 1));
    uint64_t magnitude = negative ? (-value & mask) : value;
    if (multiplier == 1 || !magnitude || multiplier <= UINT64_MAX / magnitude) {
      char digits[21];
      bool sign = negative && multiplier;
      if (sign)
        digits[0] = '-';
      auto end = std::to_chars(digits + sign, digits + sizeof(digits),
                               magnitude * multiplier)
                     .ptr;
      return {digits, end};
    }
  }
  bool negative = false;
  std::vector<uint64_t> words = magnitudeWords(view, negative);
  multiplyWords(words, multiplier);
  if (wordsAreZero(words))
    return "0";
  std::string result;
  while (!wordsAreZero(words))
    result.push_back(static_cast<char>('0' + divideWordsBy10(words)));
  if (negative)
    result.push_back('-');
  std::reverse(result.begin(), result.end());
  return result;
}

std::optional<char> decimalUnknown(const LogicView &view) {
  if (!view.unknown)
    return std::nullopt;
  uint64_t anyX = 0, anyZ = 0, anyKnown = 0;
  uint64_t count = wordCount(view.width);
  for (uint64_t i = 0; i < count; ++i) {
    uint64_t mask = i + 1 == count ? finalWordMask(view.width) : UINT64_MAX;
    uint64_t unknown = view.unknown[i] & mask;
    anyX |= unknown & ~view.value[i];
    anyZ |= unknown & view.value[i];
    anyKnown |= ~unknown & mask;
  }
  if (!(anyX | anyZ))
    return std::nullopt;
  if (!anyKnown && !anyZ)
    return 'x';
  if (!anyKnown && !anyX)
    return 'z';
  return anyX ? 'X' : 'Z';
}

uint32_t defaultDecimalWidth(const LogicView &view) {
  // The field holds the largest value the operand can represent. A signed
  // operand spends its most significant bit on the sign, so it contributes one
  // magnitude bit fewer and one character more.
  uint64_t magnitudeBits =
      view.isSigned && view.width > 0 ? view.width - 1 : view.width;
  double digits =
      std::ceil(static_cast<double>(magnitudeBits) * 0.30102999566398119521);
  uint64_t width = std::max<uint64_t>(static_cast<uint64_t>(digits), 1) +
                   (view.isSigned ? 1 : 0);
  return static_cast<uint32_t>(
      std::min<uint64_t>(width, std::numeric_limits<uint32_t>::max()));
}

talos_rt_status formatDecimal(std::string &output, const LogicView &view,
                              const FormatOptions &options,
                              uint64_t multiplier = 1) {
  std::string field;
  if (std::optional<char> unknown = decimalUnknown(view))
    field.push_back(*unknown);
  else
    field = knownDecimal(view, multiplier);
  uint32_t width = options.width.value_or(defaultDecimalWidth(view));
  applyPadding(output, field, width, options.left, ' ');
  return TALOS_RT_OK;
}

talos_rt_status formatInteger(std::string &output, const LogicView &view,
                              char specifier, const FormatOptions &options) {
  char spec =
      static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
  unsigned groupBits = spec == 'b' ? 1 : spec == 'o' ? 3 : 4;
  if (view.width && view.width <= 64) {
    uint64_t mask = finalWordMask(view.width);
    if (!view.unknown || !(view.unknown[0] & mask)) {
      uint64_t magnitude = view.value[0] & mask;
      bool negative =
          spec == 'd' && view.isSigned && (magnitude >> (view.width - 1));
      char digits[64];
      if (negative) {
        digits[0] = '-';
        magnitude = (-magnitude) & mask;
      }
      char *end = std::to_chars(digits + negative, digits + sizeof(digits),
                                magnitude, spec == 'd' ? 10 : 1 << groupBits)
                      .ptr;
      uint32_t width = options.width ? *options.width
                       : spec == 'd' ? defaultDecimalWidth(view)
                                     : (view.width + groupBits - 1) / groupBits;
      applyPadding(output, {digits, static_cast<size_t>(end - digits)}, width,
                   options.left, spec == 'd' ? ' ' : '0');
      return TALOS_RT_OK;
    }
  }
  if (spec == 'd')
    return formatDecimal(output, view, options);

  std::string field = baseDigits(view, groupBits);
  uint64_t defaultWidth64 = (view.width + groupBits - 1) / groupBits;
  uint32_t width =
      options.width.value_or(static_cast<uint32_t>(std::min<uint64_t>(
          defaultWidth64, std::numeric_limits<uint32_t>::max())));
  applyPadding(output, field, width, options.left, '0');
  return TALOS_RT_OK;
}

std::string logicToString(const LogicView &view, bool trimLeadingNulls) {
  std::string result;
  uint64_t bytes = (view.width + 7) / 8;
  result.reserve(static_cast<size_t>(
      std::min<uint64_t>(bytes, std::numeric_limits<size_t>::max())));
  unsigned leadingBits = static_cast<unsigned>(view.width % 8);
  bool seenNonNull = false;
  for (uint64_t byteIndex = bytes; byteIndex > 0; --byteIndex) {
    unsigned bits = byteIndex == bytes && leadingBits ? leadingBits : 8;
    uint64_t low = (byteIndex - 1) * 8;
    uint8_t character = 0;
    for (unsigned bit = 0; bit < bits; ++bit) {
      uint64_t sourceBit = low + bit;
      if (!unknownBit(view, sourceBit) && valueBit(view, sourceBit))
        character |= static_cast<uint8_t>(1u << bit);
    }
    if (trimLeadingNulls && !seenNonNull && character == 0)
      continue;
    seenNonNull |= character != 0;
    // IEEE string formatting preserves the remaining packed byte positions.
    // A null byte is rendered as a space instead of terminating the field.
    result.push_back(character == 0 ? ' ' : static_cast<char>(character));
  }
  return result;
}

talos_rt_status formatStringValue(std::string &output, std::string_view field,
                                  const FormatOptions &options) {
  uint32_t width = options.width.value_or(0);
  applyPadding(output, field, width, options.left, ' ');
  return TALOS_RT_OK;
}

// IEEE 1800-2023 21.2.1.7 treats %s as a sequence of 8-bit characters.
// Apply field padding and translate embedded nulls in the final buffer.
void appendStringBytes(std::string &output, std::string_view source,
                       const FormatOptions &options) {
  if (options.zero) {
    size_t first = source.find_first_not_of('\0');
    source.remove_prefix(first == std::string_view::npos ? source.size()
                                                         : first);
  }
  size_t width = options.width.value_or(0);
  size_t padding = width > source.size() ? width - source.size() : 0;
  if (!options.left)
    output.append(padding, ' ');
  size_t offset = output.size();
  output.append(source);
  if (source.find('\0') != std::string_view::npos)
    std::replace(output.begin() + offset, output.end(), '\0', ' ');
  if (options.left)
    output.append(padding, ' ');
}

talos_rt_status formatFloat(std::string &output, double value, char specifier,
                            const FormatOptions &options) {
  std::string format = "%";
  if (options.left)
    format.push_back('-');
  if (options.zero)
    format.push_back('0');
  if (options.width)
    format += std::to_string(*options.width);
  if (options.precision) {
    format.push_back('.');
    format += std::to_string(*options.precision);
  }
  format.push_back(specifier);
  int required = std::snprintf(nullptr, 0, format.c_str(), value);
  if (required < 0)
    return TALOS_RT_FORMAT_ERROR;
  size_t offset = output.size();
  output.resize(offset + static_cast<size_t>(required) + 1);
  int written =
      std::snprintf(output.data() + offset, static_cast<size_t>(required) + 1,
                    format.c_str(), value);
  if (written != required)
    return TALOS_RT_FORMAT_ERROR;
  output.pop_back();
  return TALOS_RT_OK;
}

double logicToDouble(const LogicView &view) {
  // IEEE 1800-2017 6.12.2: an x or z bit converts to zero, per bit rather
  // than poisoning the whole value.
  std::vector<uint64_t> known;
  LogicView defined = view;
  if (view.unknown) {
    uint64_t words = wordCount(view.width);
    known.assign(view.value, view.value + words);
    for (uint64_t index = 0; index < words; ++index)
      known[index] &= ~view.unknown[index];
    defined.value = known.data();
    defined.unknown = nullptr;
  }
  bool negative = false;
  std::vector<uint64_t> words = magnitudeWords(defined, negative);
  long double value = 0;
  for (size_t index = words.size(); index > 0; --index)
    value = std::ldexp(value, 64) + words[index - 1];
  return static_cast<double>(negative ? -value : value);
}

talos_rt_status appendRaw(std::string &output, const LogicView &view,
                          bool fourState) {
  uint64_t chunks = (view.width + 31) / 32;
  if (chunks > std::numeric_limits<size_t>::max() / (fourState ? 8 : 4))
    return TALOS_RT_OUT_OF_MEMORY;
  for (uint64_t chunk = 0; chunk < chunks; ++chunk) {
    uint32_t value = 0;
    uint32_t unknown = 0;
    for (unsigned bit = 0; bit < 32; ++bit) {
      uint64_t sourceBit = chunk * 32 + bit;
      if (sourceBit >= view.width)
        break;
      if (valueBit(view, sourceBit))
        value |= uint32_t{1} << bit;
      if (unknownBit(view, sourceBit))
        unknown |= uint32_t{1} << bit;
    }
    uint32_t aval = fourState ? value ^ unknown : value & ~unknown;
    output.append(reinterpret_cast<const char *>(&aval), sizeof(aval));
    if (fourState)
      output.append(reinterpret_cast<const char *>(&unknown), sizeof(unknown));
  }
  return TALOS_RT_OK;
}

} // namespace

// IEEE 1800-2017 21.2.1.7: a singular value that is neither a packed
// structure, an enumeration, nor a string prints "as they would unformatted",
// and 21.2.1 makes that the default decimal format of $display -- unpadded
// here, matching the compact spelling the clause's own examples use for
// pattern elements.
std::string talos_rt_pattern_integer_text(uint64_t width, bool isSigned,
                                          const uint64_t *value,
                                          const uint64_t *unknown) {
  LogicView view;
  view.width = width;
  view.isSigned = isSigned;
  view.value = value;
  view.unknown = unknown;
  if (std::optional<char> symbol = decimalUnknown(view))
    return std::string(1, *symbol);
  return knownDecimal(view);
}

std::string talos_rt_pattern_real_text(double value) {
  std::string text;
  (void)formatFloat(text, value, 'f', FormatOptions{});
  return text;
}

namespace {

std::optional<uint32_t>
realtimeFractionDigits(const talos_rt_format_env_v1 *environment) {
  if (!environment || environment->time_multiplier == 0)
    return std::nullopt;
  uint64_t multiplier = environment->time_multiplier;
  uint32_t digits = 0;
  while (multiplier > 1 && multiplier % 10 == 0) {
    multiplier /= 10;
    ++digits;
  }
  if (multiplier != 1)
    return std::nullopt;
  return digits;
}

std::string scalarPattern(const talos_rt_arg_v1 &argument,
                          const talos_rt_format_env_v1 *environment) {
  LogicView view;
  if (getLogicView(argument, view))
    return talos_rt_pattern_integer_text(view.width, view.isSigned, view.value,
                                         view.unknown);
  char scratch[8];
  const char *bytes = nullptr;
  uint64_t size = 0;
  if (getStringBytes(argument, scratch, bytes, size) &&
      size <= std::numeric_limits<size_t>::max())
    return std::string(bytes, static_cast<size_t>(size));
  if (argument.kind == TALOS_RT_ARG_REAL && argument.data) {
    double real = *static_cast<const double *>(argument.data);
    if ((argument.flags & TALOS_RT_ARG_REAL_TIME) != 0)
      if (std::optional<uint32_t> digits =
              realtimeFractionDigits(environment)) {
        // %p of $realtime keeps the precision of its unformatted output.
        FormatOptions options;
        options.precision = *digits;
        std::string text;
        (void)formatFloat(text, real, 'f', options);
        return text;
      }
    return talos_rt_pattern_real_text(real);
  }
  return {};
}

TimeOverride snapshotTimeFormat(talos_rt_context *context) {
  TimeOverride result;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  if (!context->timeFormat.active)
    return result;
  result.active = true;
  result.units = context->timeFormat.units;
  result.fractionDigits = context->timeFormat.fractionDigits;
  result.width = context->timeFormat.width;
  result.suffix = context->timeFormat.suffix;
  return result;
}

void appendOverriddenTime(std::string &output, std::string rendered,
                          const TimeOverride &timeFormat, uint32_t width) {
  rendered += timeFormat.suffix;
  // IEEE 1800-2023 20.4.3 (LRM 41101–41104): width includes the suffix.
  applyPadding(output, rendered, width, false, ' ');
}

// IEEE 1800-2023 20.4.3 and 21.2.1.1 (LRM 41101–41104, 43301–43303):
// report an integral time in the requested decimal unit and precision.
// Keep the scaled ticks exact until rounding at the last displayed digit.
talos_rt_status formatIntegralTime(std::string &output, const LogicView &view,
                                  uint64_t multiplier,
                                  int32_t precisionExponent,
                                  const TimeOverride &timeFormat,
                                  uint32_t width) {
  std::string digits = knownDecimal(view, multiplier);
  bool negative = digits.front() == '-';
  if (negative)
    digits.erase(0, 1);
  size_t fraction = timeFormat.fractionDigits;
  int64_t shift = int64_t{precisionExponent} - timeFormat.units +
                  static_cast<int64_t>(fraction);
  if (shift >= 0) {
    // Guard the public formatter against unbounded ABI-supplied exponents.
    constexpr int64_t maxScaleDigits = 512;
    if (shift > maxScaleDigits)
      return TALOS_RT_ARGUMENT_MISMATCH;
    if (digits != "0")
      digits.append(static_cast<size_t>(shift), '0');
  } else if (static_cast<uint64_t>(-shift) > digits.size()) {
    digits = "0";
  } else {
    size_t kept = digits.size() - static_cast<size_t>(-shift);
    bool odd = kept != 0 && (digits[kept - 1] - '0') % 2 != 0;
    // Match the real formatter's round-to-nearest, ties-to-even behavior.
    bool roundUp =
        digits[kept] > '5' ||
        (digits[kept] == '5' &&
         (odd || digits.find_first_not_of('0', kept + 1) != std::string::npos));
    digits.resize(kept);
    if (roundUp) {
      size_t carry = digits.find_last_not_of('9');
      if (carry == std::string::npos) {
        digits.assign(kept + 1, '0');
        digits.front() = '1';
      } else {
        ++digits[carry];
        std::fill(digits.begin() + carry + 1, digits.end(), '0');
      }
    }
  }
  if (digits.size() <= fraction)
    digits.insert(0, fraction + 1 - digits.size(), '0');
  if (fraction != 0)
    digits.insert(digits.size() - fraction, 1, '.');
  // Match real formatting when rounding a negative value to zero.
  if (negative)
    digits.insert(digits.begin(), '-');
  appendOverriddenTime(output, std::move(digits), timeFormat, width);
  return TALOS_RT_OK;
}

// Render a real time in the units $timeformat selected. `ticks` counts design
// precision units, whose own magnitude comes from the format environment, so
// the two exponents give the factor between them.
talos_rt_status formatOverriddenTime(std::string &output, long double ticks,
                                     int32_t precisionExponent,
                                     const TimeOverride &timeFormat,
                                     uint32_t width) {
  long double scaled =
      ticks * std::pow(10.0L, static_cast<long double>(precisionExponent -
                                                       timeFormat.units));
  char buffer[512];
  int length =
      std::snprintf(buffer, sizeof(buffer), "%.*Lf",
                    static_cast<int>(timeFormat.fractionDigits), scaled);
  if (length < 0 || static_cast<size_t>(length) >= sizeof(buffer))
    return TALOS_RT_ARGUMENT_MISMATCH;
  appendOverriddenTime(output, std::string(buffer, static_cast<size_t>(length)),
                       timeFormat, width);
  return TALOS_RT_OK;
}

talos_rt_status getManagedContainer(const talos_rt_arg_v1 &argument,
                                    talos_rt_object_v1 *&container) {
  if (argument.size != 0 || !argument.data)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_managed_word_v1 word = 0;
  std::memcpy(&word, argument.data, sizeof(word));
  container = talos_rt_object_from_managed_word(word);
  if (word != talos_rt_managed_word_from_object(container))
    return TALOS_RT_INVALID_HANDLE;
  return TALOS_RT_OK;
}

talos_rt_status formatArgument(talos_rt_context *context, std::string &output,
                               const talos_rt_arg_v1 &argument, char specifier,
                               const FormatOptions &options,
                               const talos_rt_format_env_v1 *environment,
                               const TimeOverride &timeFormat) {
  if ((argument.flags & TALOS_RT_ARG_REAL_TIME) != 0 &&
      argument.kind != TALOS_RT_ARG_REAL)
    return TALOS_RT_INVALID_ARGUMENT;
  char spec =
      static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
  // An unpacked aggregate prints with %p alone, except for %u and %z of a raw
  // one and %s of an array of bytes (IEEE 1800-2023 21.2.1.1, 21.2.1.7).
  if ((argument.flags & TALOS_RT_ARG_PATTERN) != 0 && spec != 'p')
    return TALOS_RT_ARGUMENT_MISMATCH;
  if (argument.kind == TALOS_RT_ARG_RAW_AGGREGATE) {
    if (spec != 'u' && spec != 'z' && spec != 'p')
      return TALOS_RT_ARGUMENT_MISMATCH;
    if (argument.flags != 0 || argument.size != 0 || argument.unknown ||
        !argument.data)
      return TALOS_RT_INVALID_ARGUMENT;
    const auto *aggregate =
        static_cast<const talos_rt_raw_aggregate_arg_v1 *>(argument.data);
    const talos_rt_string_v1 *selected = &aggregate->pattern;
    if (spec == 'u')
      selected = &aggregate->two_state;
    else if (spec == 'z')
      selected = &aggregate->four_state;
    talos_rt_arg_v1 stringArgument{TALOS_RT_ARG_MANAGED_STRING, 0, 0, selected,
                                   nullptr};
    // The compiler has already emitted each scalar raw record independently;
    // copying the selected managed string preserves that padding and keeps a
    // dynamic conversion O(total bytes).
    if (spec == 'u' || spec == 'z') {
      char scratch[8];
      const char *bytes = nullptr;
      uint64_t size = 0;
      if (!getStringBytes(stringArgument, scratch, bytes, size) ||
          size > std::numeric_limits<size_t>::max())
        return TALOS_RT_INVALID_ARGUMENT;
      output.append(bytes, static_cast<size_t>(size));
      return TALOS_RT_OK;
    }
    return formatArgument(context, output, stringArgument, specifier, options,
                          environment, timeFormat);
  }
  LogicView view;
  std::vector<uint64_t> stringLogic;
  switch (spec) {
  case 'b':
  case 'o':
  case 'd':
  case 'h':
  case 'x':
    if (!getLogicView(argument, view) &&
        !getStringLogicView(argument, stringLogic, view)) {
      if (argument.kind != TALOS_RT_ARG_REAL || !argument.data)
        return TALOS_RT_ARGUMENT_MISMATCH;
      double real = *static_cast<const double *>(argument.data);
      // A rounded infinity or NaN has no integral rendering. Name it instead
      // of failing the format, which would discard the whole output.
      if (std::isnan(real)) {
        output += "nan";
        return TALOS_RT_OK;
      }
      if (std::isinf(real)) {
        output += real < 0 ? "-inf" : "inf";
        return TALOS_RT_OK;
      }
      long double rounded = std::round(static_cast<long double>(real));
      if (rounded <
              static_cast<long double>(std::numeric_limits<int64_t>::min()) ||
          rounded >
              static_cast<long double>(std::numeric_limits<int64_t>::max()))
        return TALOS_RT_ARGUMENT_MISMATCH;
      uint64_t integer = static_cast<uint64_t>(static_cast<int64_t>(rounded));
      view = LogicView{64, true, &integer, nullptr};
      // IEEE 1800-2017 21.2.1.3 takes the default field width from the size
      // of the operand, and Table 21-3 covers a real only under %e, %f, and
      // %g, so an integer format of a real has no standard width. Render it at
      // its own length rather than at the width of the staging integer.
      FormatOptions realOptions = options;
      if (!realOptions.width)
        realOptions.width = 0;
      return formatInteger(output, view, spec, realOptions);
    }
    return formatInteger(output, view, spec, options);
  case 'v': {
    uint16_t strengths = 0;
    if (argument.kind == TALOS_RT_ARG_NET) {
      if (!context || !getLogicView(argument, view) || view.width != 1)
        return TALOS_RT_ARGUMENT_MISMATCH;
      const auto *net = static_cast<const talos_rt_net_arg_v1 *>(argument.data);
      talos_rt_status status = talos_rt_design_net_strength(
          context, net->handle, &strengths, net->native_state != 0);
      if (status != TALOS_RT_OK)
        return status;
      // An index that names no element of a net reads x: it has no strength
      // of its own, and `net` is another element.
      constexpr uint16_t highZ = uint16_t{1} << 7;
      bool drives0 = (strengths & (highZ - 1)) != 0;
      bool drives1 = (strengths & 0x7fff & ~(2 * highZ - 1)) != 0;
      bool ambiguous =
          (drives0 && drives1) || ((drives0 || drives1) && (strengths & highZ));
      if (unknownBit(view, 0) && !valueBit(view, 0) && !ambiguous)
        strengths = static_cast<uint16_t>(((uint16_t{1} << 13) - 1) << 1);
    } else {
      if (!getLogicView(argument, view) || view.width != 1)
        return TALOS_RT_ARGUMENT_MISMATCH;
      if (!unknownBit(view, 0))
        strengths = uint16_t{1} << (valueBit(view, 0) ? 7 + 6 : 7 - 6);
      else if (valueBit(view, 0))
        strengths = uint16_t{1} << 7;
      else
        strengths = static_cast<uint16_t>(((uint16_t{1} << 13) - 1) << 1);
    }
    std::string rendered = talos_rt_format_strength_range(strengths);
    if (rendered.empty())
      return TALOS_RT_INVALID_ARGUMENT;
    output += rendered;
    return TALOS_RT_OK;
  }
  case 'c': {
    if (!getLogicView(argument, view) &&
        !getStringLogicView(argument, stringLogic, view))
      return TALOS_RT_ARGUMENT_MISMATCH;
    uint8_t character = 0;
    for (unsigned bit = 0; bit < 8 && bit < view.width; ++bit)
      if (!unknownBit(view, bit) && valueBit(view, bit))
        character |= static_cast<uint8_t>(1u << bit);
    output.push_back(static_cast<char>(character));
    return TALOS_RT_OK;
  }
  case 's':
    // With a format made at run time, %s prints the name of an enum value, as
    // an extension. The pattern of a packed structure or string literal is for
    // %p alone (IEEE 1800-2023 21.2.1.6, 21.2.1.7); no name starts like one.
    if (argument.kind == TALOS_RT_ARG_ENUM) {
      char scratch[8];
      const char *bytes = nullptr;
      uint64_t size = 0;
      if (!getValueName(argument, scratch, bytes, size) ||
          size > std::numeric_limits<size_t>::max())
        return TALOS_RT_INVALID_ARGUMENT;
      std::string_view name(bytes, static_cast<size_t>(size));
      if (!name.empty() && name.front() != '\'' && name.front() != '"')
        return formatStringValue(output, name, options);
      if (name.empty()) {
        if (!getLogicView(argument, view))
          return TALOS_RT_ARGUMENT_MISMATCH;
        std::string numeric;
        if (std::optional<char> symbol = decimalUnknown(view))
          numeric.assign(1, *symbol);
        else
          numeric = knownDecimal(view);
        return formatStringValue(output, numeric, options);
      }
    }
    // IEEE 1800-2023 21.2.1.7 also takes an unpacked array of byte, such as
    // a dynamic array or queue.
    if (argument.kind == TALOS_RT_ARG_MANAGED_CONTAINER) {
      talos_rt_object_v1 *container = nullptr;
      if (talos_rt_status status = getManagedContainer(argument, container);
          status != TALOS_RT_OK)
        return status;
      std::string text;
      if (talos_rt_status status =
              talos_rt_container_byte_text(container, text);
          status != TALOS_RT_OK)
        return status;
      return formatStringValue(output, text, options);
    }
    if (argument.kind == TALOS_RT_ARG_STRING ||
        argument.kind == TALOS_RT_ARG_MANAGED_STRING) {
      char scratch[8];
      const char *bytes = nullptr;
      uint64_t size = 0;
      if (!getStringBytes(argument, scratch, bytes, size) ||
          size > std::numeric_limits<size_t>::max())
        return TALOS_RT_INVALID_ARGUMENT;
      appendStringBytes(output, {bytes, static_cast<size_t>(size)}, options);
      return TALOS_RT_OK;
    }
    if (!getLogicView(argument, view))
      return TALOS_RT_ARGUMENT_MISMATCH;
    return formatStringValue(output, logicToString(view, options.zero),
                             options);
  case 'e':
  case 'f':
  case 'g': {
    double value;
    if (argument.kind == TALOS_RT_ARG_REAL && argument.data)
      value = *static_cast<const double *>(argument.data);
    else if (getLogicView(argument, view))
      value = logicToDouble(view);
    else
      return TALOS_RT_ARGUMENT_MISMATCH;
    return formatFloat(output, value, specifier, options);
  }
  case 't': {
    FormatOptions timeOptions = options;
    if (!timeOptions.width)
      timeOptions.width =
          environment && environment->time_width ? environment->time_width : 20;
    uint64_t multiplier = environment && environment->time_multiplier
                              ? environment->time_multiplier
                              : 1;
    // An executed $timeformat replaces the width, units, and suffix the site
    // was compiled with. Values carrying unknown bits have no numeric
    // rendering, so those keep the default path's x-fill.
    if (timeFormat.active) {
      int32_t precisionExponent = environment ? environment->time_precision : 0;
      uint32_t width = options.width.value_or(timeFormat.width);
      if (argument.kind == TALOS_RT_ARG_REAL && argument.data) {
        double value = *static_cast<const double *>(argument.data);
        if (std::isfinite(value))
          return formatOverriddenTime(
              output, static_cast<long double>(value) * multiplier,
              precisionExponent, timeFormat, width);
      } else if (getLogicView(argument, view) && !decimalUnknown(view)) {
        return formatIntegralTime(output, view, multiplier, precisionExponent,
                                  timeFormat, width);
      }
    }
    talos_rt_status status;
    if (argument.kind == TALOS_RT_ARG_REAL && argument.data) {
      double value = *static_cast<const double *>(argument.data);
      long double scaled = static_cast<long double>(value) *
                           static_cast<long double>(multiplier);
      if (!std::isfinite(value) || scaled < 0 ||
          scaled >
              static_cast<long double>(std::numeric_limits<uint64_t>::max()))
        return TALOS_RT_ARGUMENT_MISMATCH;
      uint64_t rounded = static_cast<uint64_t>(std::round(scaled));
      LogicView realTime{64, false, &rounded, nullptr};
      status = formatDecimal(output, realTime, timeOptions);
    } else {
      if (!getLogicView(argument, view))
        return TALOS_RT_ARGUMENT_MISMATCH;
      status = formatDecimal(output, view, timeOptions, multiplier);
    }
    if (status != TALOS_RT_OK)
      return status;
    if (environment &&
        validBytes(environment->time_suffix, environment->time_suffix_size) &&
        environment->time_suffix_size <= std::numeric_limits<size_t>::max())
      output.append(environment->time_suffix,
                    static_cast<size_t>(environment->time_suffix_size));
    else if (environment && environment->time_suffix_size != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    return TALOS_RT_OK;
  }
  case 'u':
  case 'z':
    if (!getLogicView(argument, view))
      return TALOS_RT_ARGUMENT_MISMATCH;
    return appendRaw(output, view, spec == 'z');
  case 'p': {
    if (argument.kind == TALOS_RT_ARG_ENUM ||
        argument.kind == TALOS_RT_ARG_NET) {
      char scratch[8];
      const char *bytes = nullptr;
      uint64_t size = 0;
      if (!getValueName(argument, scratch, bytes, size) ||
          size > std::numeric_limits<size_t>::max())
        return TALOS_RT_INVALID_ARGUMENT;
      if (size != 0)
        return formatStringValue(
            output, std::string_view(bytes, static_cast<size_t>(size)), options);
    }
    if (argument.kind == TALOS_RT_ARG_MANAGED_CONTAINER) {
      talos_rt_object_v1 *container = nullptr;
      if (talos_rt_status status = getManagedContainer(argument, container);
          status != TALOS_RT_OK)
        return status;
      if (argument.unknown) {
        char scratch[8];
        const char *bytes = nullptr;
        uint64_t size = 0;
        talos_rt_string_v1 name = 0;
        std::memcpy(&name, argument.unknown, sizeof(name));
        if (talos_rt_v1_string_view(name, scratch, &bytes, &size) !=
                TALOS_RT_OK ||
            size > std::numeric_limits<size_t>::max())
          return TALOS_RT_INVALID_ARGUMENT;
        return formatStringValue(
            output, std::string_view(bytes, static_cast<size_t>(size)),
            options);
      }
      std::string value;
      talos_rt_status status = talos_rt_container_pattern(
          container, (argument.flags & TALOS_RT_ARG_SIGNED) != 0, value);
      if (status != TALOS_RT_OK)
        return status;
      return formatStringValue(output, value, options);
    }
    if (argument.kind == TALOS_RT_ARG_MANAGED_OBJECT) {
      if (argument.size != 0 || !argument.data || argument.unknown)
        return TALOS_RT_INVALID_ARGUMENT;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, argument.data, sizeof(word));
      talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
      if (word != talos_rt_managed_word_from_object(object))
        return TALOS_RT_INVALID_HANDLE;
      if (!object)
        return formatStringValue(output, "null", options);
      if (talos_rt_managed_object_kind(object) != TALOS_RT_MANAGED_CLASS)
        return TALOS_RT_INVALID_HANDLE;
      uint64_t identity = talos_rt_v1_object_id(object);
      if (identity == 0)
        return TALOS_RT_INVALID_HANDLE;
      // IEEE 1800-2017 leaves non-null handle rendering implementation
      // dependent. Use the stable object identity, not a host address, so
      // output remains deterministic across native and bytecode execution.
      std::string value = "class@" + std::to_string(identity);
      return formatStringValue(output, value, options);
    }
    if (argument.kind == TALOS_RT_ARG_VIRTUAL_INTERFACE) {
      if (argument.size != 0 || !argument.data || argument.unknown)
        return TALOS_RT_INVALID_ARGUMENT;
      uint64_t identity = 0;
      std::memcpy(&identity, argument.data, sizeof(identity));
      if (identity == 0)
        return formatStringValue(output, "null", options);
      // A virtual interface is represented by the stable identity of its
      // elaborated interface scope. Avoid host addresses so native and
      // bytecode execution produce the same deterministic rendering.
      std::string value = "virtual_interface@" + std::to_string(identity);
      return formatStringValue(output, value, options);
    }
    if (argument.kind == TALOS_RT_ARG_PROCESS) {
      if (argument.size != 0 || !argument.data || argument.unknown)
        return TALOS_RT_INVALID_ARGUMENT;
      uint64_t identity = 0;
      std::memcpy(&identity, argument.data, sizeof(identity));
      if (identity == 0)
        return formatStringValue(output, "null", options);
      // A process handle is the scheduler's stable process identity. Keep it
      // out of host addresses so a run renders the same way every time.
      std::string value = "process@" + std::to_string(identity);
      return formatStringValue(output, value, options);
    }
    if ((argument.flags & TALOS_RT_ARG_STRING_LITERAL) != 0) {
      char scratch[8];
      const char *bytes = nullptr;
      uint64_t size = 0;
      if (argument.kind != TALOS_RT_ARG_MANAGED_STRING ||
          !getStringBytes(argument, scratch, bytes, size) ||
          size > std::numeric_limits<size_t>::max())
        return TALOS_RT_INVALID_ARGUMENT;
      std::string literal;
      talos_rt_append_string_literal(
          literal, std::string_view(bytes, static_cast<size_t>(size)));
      return formatStringValue(output, literal, options);
    }
    std::string value = scalarPattern(argument, environment);
    if (value.empty() && argument.kind != TALOS_RT_ARG_STRING &&
        argument.kind != TALOS_RT_ARG_MANAGED_STRING)
      return TALOS_RT_ARGUMENT_MISMATCH;
    return formatStringValue(output, value, options);
  }
  default:
    return TALOS_RT_FORMAT_ERROR;
  }
}

bool parseUnsigned(std::string_view format, size_t &position,
                   uint32_t &result) {
  uint64_t value = 0;
  size_t start = position;
  while (position < format.size() && format[position] >= '0' &&
         format[position] <= '9') {
    value = value * 10 + static_cast<unsigned>(format[position] - '0');
    if (value > std::numeric_limits<uint32_t>::max())
      return false;
    ++position;
  }
  if (position == start)
    return false;
  result = static_cast<uint32_t>(value);
  return true;
}

talos_rt_status formatSequence(talos_rt_context *context, std::string &output,
                               std::string_view format,
                               const talos_rt_arg_v1 *arguments,
                               uint64_t argumentCount, uint64_t &argumentIndex,
                               const talos_rt_format_env_v1 *environment,
                               const TimeOverride &timeFormat,
                               std::string &error,
                               std::vector<std::string> *warnings = nullptr) {
  for (size_t position = 0; position < format.size();) {
    if (format[position] != '%') {
      size_t next = format.find('%', position);
      if (next == std::string_view::npos)
        next = format.size();
      output.append(format.data() + position, next - position);
      position = next;
      continue;
    }
    size_t formatOffset = position++;
    if (position < format.size() && format[position] == '%') {
      output.push_back('%');
      ++position;
      continue;
    }

    FormatOptions options;
    while (position < format.size()) {
      if (format[position] == '-' && !options.left) {
        options.left = true;
        ++position;
      } else if (format[position] == '0' && !options.zero) {
        options.zero = true;
        ++position;
      } else {
        break;
      }
    }

    if (position < format.size() && format[position] >= '0' &&
        format[position] <= '9') {
      uint32_t width;
      if (!parseUnsigned(format, position, width)) {
        error = "format width is too large";
        return TALOS_RT_FORMAT_ERROR;
      }
      options.width = width;
    }
    if (position < format.size() && format[position] == '.') {
      ++position;
      uint32_t precision = 0;
      if (position < format.size() && format[position] >= '0' &&
          format[position] <= '9') {
        if (!parseUnsigned(format, position, precision)) {
          error = "format precision is too large";
          return TALOS_RT_FORMAT_ERROR;
        }
      }
      options.precision = precision;
    }
    if (position == format.size()) {
      error =
          "missing format specifier at byte " + std::to_string(formatOffset);
      return TALOS_RT_FORMAT_ERROR;
    }

    char specifier = format[position++];
    char spec =
        static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
    bool integer =
        spec == 'b' || spec == 'o' || spec == 'd' || spec == 'h' || spec == 'x';
    bool floating = spec == 'e' || spec == 'f' || spec == 'g';
    bool widthAllowed = integer || floating || spec == 's' || spec == 't';
    bool nonConsuming = spec == 'm' || spec == 'l';
    bool recognized = widthAllowed || nonConsuming || spec == 'c' ||
                      spec == 'v' || spec == 'u' || spec == 'z' || spec == 'p';
    if (!recognized) {
      error =
          "unknown format specifier at byte " + std::to_string(formatOffset);
      return TALOS_RT_FORMAT_ERROR;
    }
    if ((options.width || options.left) && !widthAllowed && spec != 'p') {
      error = "field width is not allowed for this format specifier";
      return TALOS_RT_FORMAT_ERROR;
    }
    if (options.precision && !floating) {
      error = "precision is only allowed for floating-point formats";
      return TALOS_RT_FORMAT_ERROR;
    }
    if ((integer || spec == 't') && options.zero) {
      // IEEE 1800-2023 21.2.1.2 spells a field width as a plain decimal
      // constant, so a leading zero belongs to that constant rather than
      // selecting a pad character. `%0d` is its minimum-width form.
      if (!options.width)
        options.width = 0;
      options.zero = false;
    }

    if (nonConsuming) {
      const char *data = nullptr;
      uint64_t size = 0;
      if (environment) {
        if (spec == 'm') {
          data = environment->scope;
          size = environment->scope_size;
        } else {
          data = environment->library_cell;
          size = environment->library_cell_size;
        }
      }
      if (!validBytes(data, size) ||
          size > std::numeric_limits<size_t>::max()) {
        error = "invalid formatting environment";
        return TALOS_RT_INVALID_ARGUMENT;
      }
      if (data)
        output.append(data, static_cast<size_t>(size));
      continue;
    }

    if (argumentIndex >= argumentCount) {
      if (!warnings) {
        error = "not enough arguments for format string";
        return TALOS_RT_ARGUMENT_MISMATCH;
      }
      warnings->push_back("not enough arguments for format string");
      output.push_back('<');
      output.append(format.substr(formatOffset, position - formatOffset));
      output.push_back('>');
      continue;
    }
    talos_rt_status status =
        formatArgument(context, output, arguments[argumentIndex++], specifier,
                       options, environment, timeFormat);
    if (status != TALOS_RT_OK) {
      error = status == TALOS_RT_ARGUMENT_MISMATCH
                  ? "argument type does not match format specifier"
                  : "failed to format argument";
      return status;
    }
  }
  return TALOS_RT_OK;
}

char defaultSpecifier(const talos_rt_arg_v1 &argument, talos_rt_radix radix) {
  if ((argument.flags & TALOS_RT_ARG_PATTERN) != 0)
    return 'p';
  switch (argument.kind) {
  case TALOS_RT_ARG_LOGIC:
  case TALOS_RT_ARG_TIME:
  case TALOS_RT_ARG_ENUM:
  case TALOS_RT_ARG_NET:
    return radix == TALOS_RT_RADIX_BINARY  ? 'b'
           : radix == TALOS_RT_RADIX_OCTAL ? 'o'
           : radix == TALOS_RT_RADIX_HEX   ? 'h'
                                           : 'd';
  case TALOS_RT_ARG_STRING:
  case TALOS_RT_ARG_MANAGED_STRING:
    return 's';
  case TALOS_RT_ARG_REAL:
    return 'f';
  case TALOS_RT_ARG_MANAGED_CONTAINER: {
    // IEEE 1800-2023 21.2.1.1: an array of bytes is a character string, but not
    // one of enum values, which has a text for %p.
    talos_rt_object_v1 *container = nullptr;
    return !argument.unknown &&
                   getManagedContainer(argument, container) == TALOS_RT_OK &&
                   talos_rt_container_holds_bytes(container)
               ? 's'
               : 'p';
  }
  case TALOS_RT_ARG_RAW_AGGREGATE:
    return 'p';
  case TALOS_RT_ARG_MANAGED_OBJECT:
  case TALOS_RT_ARG_VIRTUAL_INTERFACE:
  case TALOS_RT_ARG_PROCESS:
    return 'p';
  default:
    return 0;
  }
}

talos_rt_status buildDisplay(talos_rt_context *context, std::string &output,
                             talos_rt_radix radix, const talos_rt_arg_v1 *items,
                             uint64_t itemCount,
                             const talos_rt_format_env_v1 *environment,
                             const TimeOverride &timeFormat, std::string &error,
                             std::vector<std::string> &warnings) {
  if (radix != TALOS_RT_RADIX_BINARY && radix != TALOS_RT_RADIX_OCTAL &&
      radix != TALOS_RT_RADIX_DECIMAL && radix != TALOS_RT_RADIX_HEX) {
    error = "invalid default display radix";
    return TALOS_RT_INVALID_ARGUMENT;
  }
  uint64_t index = 0;
  while (index < itemCount) {
    const talos_rt_arg_v1 &item = items[index++];
    constexpr uint32_t validFlags =
        TALOS_RT_ARG_SIGNED | TALOS_RT_ARG_FORMAT_STRING |
        TALOS_RT_ARG_DESIGNATED_FORMAT | TALOS_RT_ARG_REAL_TIME |
        TALOS_RT_ARG_STRING_LITERAL | TALOS_RT_ARG_PATTERN;
    if ((item.flags & ~validFlags) != 0 ||
        ((item.flags & TALOS_RT_ARG_DESIGNATED_FORMAT) != 0 &&
         ((item.flags & TALOS_RT_ARG_FORMAT_STRING) == 0 || index != 1)) ||
        ((item.flags & TALOS_RT_ARG_REAL_TIME) != 0 &&
         item.kind != TALOS_RT_ARG_REAL)) {
      error = "invalid display item flags";
      return TALOS_RT_INVALID_ARGUMENT;
    }
    if (item.kind == TALOS_RT_ARG_EMPTY) {
      output.push_back(' ');
      continue;
    }
    if ((item.flags & TALOS_RT_ARG_FORMAT_STRING) != 0) {
      char scratch[8];
      const char *bytes = nullptr;
      uint64_t size = 0;
      if ((item.kind != TALOS_RT_ARG_STRING &&
           item.kind != TALOS_RT_ARG_MANAGED_STRING) ||
          !getStringBytes(item, scratch, bytes, size) ||
          size > std::numeric_limits<size_t>::max()) {
        error = "format-string display item is not a valid string";
        return TALOS_RT_INVALID_ARGUMENT;
      }
      talos_rt_status status = formatSequence(
          context, output, std::string_view(bytes, static_cast<size_t>(size)),
          items, itemCount, index, environment, timeFormat, error, &warnings);
      if (status != TALOS_RT_OK) {
        // The format of $sformat and $sformatf can be a value that the source
        // text doesn't show (IEEE 1800-2023 21.3.3).
        constexpr uint64_t shown = 200;
        error += " in the format string \"";
        error.append(bytes, static_cast<size_t>(std::min(size, shown)));
        error += size > shown ? "...\"" : "\"";
        return status;
      }
      // IEEE 1800-2023 21.2.1.1: arguments left after a format string are
      // ordinary output-list items and use the task's default radix. The format
      // of $sformat and $sformatf is the only one of its call, and more
      // arguments than it has conversions are worth a warning (21.3.3). What
      // happens with them is open: they print as those of $display do.
      if ((item.flags & TALOS_RT_ARG_DESIGNATED_FORMAT) != 0 &&
          index < itemCount)
        warnings.push_back("too many arguments for format string");
      continue;
    }
    if ((item.flags & TALOS_RT_ARG_REAL_TIME) != 0) {
      std::optional<uint32_t> digits = realtimeFractionDigits(environment);
      if (!digits) {
        error = "invalid realtime display scale";
        return TALOS_RT_INVALID_ARGUMENT;
      }
      FormatOptions options;
      options.precision = *digits;
      talos_rt_status status = formatArgument(context, output, item, 'f',
                                              options, environment, timeFormat);
      if (status != TALOS_RT_OK) {
        error = "failed to format realtime display item";
        return status;
      }
      continue;
    }
    char specifier = defaultSpecifier(item, radix);
    if (!specifier) {
      error = "display item has no default scalar format";
      return TALOS_RT_ARGUMENT_MISMATCH;
    }
    talos_rt_status status = formatArgument(context, output, item, specifier,
                                            {}, environment, timeFormat);
    if (status != TALOS_RT_OK) {
      error = "failed to format display item";
      return status;
    }
  }
  return TALOS_RT_OK;
}

void reportFormatWarnings(talos_rt_context *context,
                          const std::vector<std::string> &warnings) {
  if (warnings.empty())
    return;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  for (const std::string &warning : warnings)
    std::fprintf(stderr, "warning: %s\n", warning.c_str());
}

} // namespace

extern "C" talos_rt_status talos_rt_v1_format(
    talos_rt_context *context, const char *format, uint64_t formatSize,
    const talos_rt_arg_v1 *arguments, uint64_t argumentCount,
    const talos_rt_format_env_v1 *environment, talos_rt_buffer_v1 *outBuffer) {
  if (!context || !outBuffer || !validBytes(format, formatSize) ||
      (argumentCount != 0 && !arguments) ||
      formatSize > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  outBuffer->data = nullptr;
  outBuffer->size = 0;
  return guarded(context, [&] {
    std::string output;
    std::string error;
    uint64_t index = 0;
    TimeOverride timeFormat = snapshotTimeFormat(context);
    talos_rt_status status = formatSequence(
        context, output, std::string_view(format ? format : "", formatSize),
        arguments, argumentCount, index, environment, timeFormat, error);
    if (status == TALOS_RT_OK && index != argumentCount) {
      status = TALOS_RT_ARGUMENT_MISMATCH;
      error = "too many arguments for format string";
    }
    if (status != TALOS_RT_OK) {
      setLastError(context, std::move(error));
      return status;
    }
    return makeBuffer(output, outBuffer);
  });
}

extern "C" talos_rt_status
talos_rt_v1_time_format(talos_rt_context *context, int32_t units,
                        uint32_t fractionDigits, const char *suffix,
                        uint64_t suffixSize, uint32_t width) {
  // The buffer %t renders through is fixed, so a precision that could not fit
  // is rejected rather than silently truncated.
  if (!context || !validBytes(suffix, suffixSize) || fractionDigits > 128 ||
      suffixSize > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::string text(suffix ? suffix : "", static_cast<size_t>(suffixSize));
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->timeFormat.active = true;
    context->timeFormat.units = units;
    context->timeFormat.fractionDigits = fractionDigits;
    context->timeFormat.width = width;
    context->timeFormat.suffix = std::move(text);
    return TALOS_RT_OK;
  });
}

extern "C" double talos_rt_v1_time_scan_scale(talos_rt_context *context,
                                              double value,
                                              uint64_t timeMultiplier,
                                              int32_t timePrecision) {
  if (!context || timeMultiplier == 0 || !std::isfinite(value))
    return value;

  int32_t units = timePrecision;
  uint32_t fractionDigits = 0;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (context->timeFormat.active) {
      units = context->timeFormat.units;
      fractionDigits = context->timeFormat.fractionDigits;
    }
  }
  TALOS_RT_CATCH_ALL { return value; }

  // Table 21-8 first rounds in the unit and decimal precision selected by
  // $timeformat, then returns the value in the invoking scope's time unit.
  // Long double keeps every supported decimal precision and exponent bounded
  // without generated-code expansion or a text-formatting round trip.
  long double decimalScale =
      std::pow(10.0L, static_cast<long double>(fractionDigits));
  long double rounded =
      std::round(static_cast<long double>(value) * decimalScale) / decimalScale;
  long double designTicks =
      rounded * std::pow(10.0L, static_cast<long double>(units) -
                                    static_cast<long double>(timePrecision));
  return static_cast<double>(designTicks /
                             static_cast<long double>(timeMultiplier));
}

extern "C" talos_rt_status talos_rt_v1_string_output_fields(
    talos_rt_context *context, const uint8_t *fields, uint64_t fieldSize,
    const uint64_t *words, uint64_t wordCount, talos_rt_string_v1 *outString) {
  namespace fmt = talos::runtime::literal_format;
  if (!context || !outString || (fieldSize && !fields) || (wordCount && !words))
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  return guarded(context, [&]() -> talos_rt_status {
    std::string output;
    uint64_t word = 0;
    for (uint64_t offset = 0; offset < fieldSize;) {
      uint8_t tag = fields[offset++];
      if (!(tag & fmt::Field)) {
        if (!tag || tag > fieldSize - offset)
          return TALOS_RT_INVALID_DESIGN;
        output.append(reinterpret_cast<const char *>(fields + offset), tag);
        offset += tag;
        continue;
      }
      if (fieldSize - offset < 2 || word == wordCount)
        return TALOS_RT_INVALID_DESIGN;
      uint8_t bits = fields[offset++], width = fields[offset++];
      FormatOptions options;
      if (width != fmt::DefaultWidth)
        options.width = width;
      options.left = tag & fmt::Left;
      options.zero = tag & fmt::TrimString;
      unsigned kind = tag & fmt::KindMask;
      if (kind == fmt::String && !bits) {
        if (tag & (fmt::Unknown | fmt::Signed))
          return TALOS_RT_INVALID_DESIGN;
        char scratch[8];
        const char *bytes = nullptr;
        uint64_t size = 0;
        if (talos_rt_v1_string_view(words[word++], scratch, &bytes, &size) !=
                TALOS_RT_OK ||
            size > std::numeric_limits<size_t>::max()) {
          setLastError(context, "failed to format argument");
          return TALOS_RT_INVALID_ARGUMENT;
        }
        appendStringBytes(output, {bytes, static_cast<size_t>(size)}, options);
        continue;
      }
      if (kind > fmt::String || !bits || bits > 64 ||
          ((tag & fmt::Unknown) && wordCount - word < 2))
        return TALOS_RT_INVALID_DESIGN;
      const uint64_t *value = words + word++;
      const uint64_t *unknown = (tag & fmt::Unknown) ? words + word++ : nullptr;
      LogicView view{bits, bool(tag & fmt::Signed), value, unknown};
      if (kind == fmt::String)
        formatStringValue(output, logicToString(view, options.zero), options);
      else {
        constexpr char specifiers[] = {'b', 'o', 'd', 'h'};
        formatInteger(output, view, specifiers[kind], options);
      }
    }
    if (word != wordCount)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    return lane ? talos_rt_v1_string_create(lane, output.data(), output.size(),
                                            outString)
                : TALOS_RT_INVALID_LIFECYCLE;
  });
}

extern "C" talos_rt_status talos_rt_v1_string_output_format(
    talos_rt_context *context, talos_rt_radix defaultRadix,
    const talos_rt_arg_v1 *items, uint64_t itemCount,
    const talos_rt_format_env_v1 *environment, talos_rt_string_v1 *outString) {
  if (!context || !outString || (itemCount != 0 && !items))
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  return guarded(context, [&] {
    std::string output;
    std::string error;
    std::vector<std::string> warnings;
    TimeOverride timeFormat = snapshotTimeFormat(context);
    talos_rt_status status =
        buildDisplay(context, output, defaultRadix, items, itemCount,
                     environment, timeFormat, error, warnings);
    if (status != TALOS_RT_OK) {
      setLastError(context, std::move(error));
      return status;
    }
    reportFormatWarnings(context, warnings);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    return talos_rt_v1_string_create(lane, output.data(), output.size(),
                                     outString);
  });
}

// A generated activation's display: argument snapshots only, never the
// $monitor callback (21.2.3), so no monitor state is consulted or changed.
// A string variable's word is read in place (6.16), allocating nothing.
// Channels follow talos_rt_v1_display for any other process.
extern "C" talos_rt_status
talos_rt_v1_eval_display(talos_rt_context *context, uint32_t descriptor,
                         uint32_t appendNewline, talos_rt_radix defaultRadix,
                         const talos_rt_arg_v1 *items, uint64_t itemCount,
                         const talos_rt_format_env_v1 *environment) {
  if (!context || (itemCount != 0 && !items))
    return TALOS_RT_INVALID_ARGUMENT;
  for (uint64_t i = 0; i != itemCount; ++i)
    if (items[i].kind != TALOS_RT_ARG_LOGIC &&
        items[i].kind != TALOS_RT_ARG_STRING &&
        items[i].kind != TALOS_RT_ARG_MANAGED_STRING &&
        items[i].kind != TALOS_RT_ARG_REAL &&
        items[i].kind != TALOS_RT_ARG_EMPTY)
      return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::string output, error;
    std::vector<std::string> warnings;
    talos_rt_status status =
        buildDisplay(context, output, defaultRadix, items, itemCount,
                     environment, snapshotTimeFormat(context), error, warnings);
    if (status != TALOS_RT_OK) {
      setLastError(context, std::move(error));
      return status;
    }
    reportFormatWarnings(context, warnings);
    if (appendNewline)
      output.push_back('\n');
    // An MCD with no selected bits writes nowhere (21.3.1).
    if (descriptor == 0)
      return TALOS_RT_OK;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    talos_rt_status written = writeUnlocked(context, descriptor, output.data(),
                                            output.size(), nullptr);
    if (written != TALOS_RT_INVALID_HANDLE)
      return written;
    // 21.3.4 leaves output to a channel that is not open undefined. Report it
    // and carry on, as talos_rt_v1_display does.
    std::fprintf(stderr, "warning: output descriptor %u is not open\n",
                 descriptor);
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_display(talos_rt_context *context, uint32_t descriptor,
                    uint32_t appendNewline, talos_rt_radix defaultRadix,
                    const talos_rt_arg_v1 *items, uint64_t itemCount,
                    const talos_rt_format_env_v1 *environment) {
  if (!context || (itemCount != 0 && !items))
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      // A monitor callback is the only display executed by the registered
      // monitor process. Suppress it while monitoring is disabled without
      // stealing a bit from the descriptor: all 30 MCD bits are public ABI.
      if (!context->monitorEnabled && context->activeLogicalProcessToken != 0 &&
          context->activeLogicalProcessToken ==
              context->monitorLogicalProcessToken)
        return TALOS_RT_OK;
    }
    std::string output;
    std::string error;
    std::vector<std::string> warnings;
    TimeOverride timeFormat = snapshotTimeFormat(context);
    talos_rt_status status =
        buildDisplay(context, output, defaultRadix, items, itemCount,
                     environment, timeFormat, error, warnings);
    if (status != TALOS_RT_OK) {
      setLastError(context, std::move(error));
      return status;
    }
    reportFormatWarnings(context, warnings);
    if (appendNewline)
      output.push_back('\n');
    // An MCD with no selected bits writes nowhere. Formatting and argument
    // evaluation still occur, but the void display task succeeds.
    if (descriptor == 0)
      return TALOS_RT_OK;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    uint64_t active = context->activeLogicalProcessToken;
    bool monitorReport =
        active != 0 && active == context->monitorLogicalProcessToken;
    auto fileMonitor = active != 0 ? context->fileMonitors.find(active)
                                   : context->fileMonitors.end();
    bool fileMonitorReport = fileMonitor != context->fileMonitors.end();
    if (monitorReport || fileMonitorReport) {
      // IEEE 1800-2017 21.2.3: the simulation time arguments never trigger a
      // report, so they are held at zero while rendering what the report is
      // compared against.
      std::string report = output;
      if (std::any_of(items, items + itemCount,
                      [](const talos_rt_arg_v1 &item) {
                        return item.kind == TALOS_RT_ARG_TIME;
                      })) {
        static const uint64_t frozenTime = 0;
        std::vector<talos_rt_arg_v1> untimed(items, items + itemCount);
        for (talos_rt_arg_v1 &item : untimed)
          if (item.kind == TALOS_RT_ARG_TIME)
            item.data = &frozenTime;
        std::string keyError;
        std::vector<std::string> keyWarnings;
        std::string keyed;
        if (buildDisplay(context, keyed, defaultRadix, untimed.data(),
                         untimed.size(), environment, timeFormat, keyError,
                         keyWarnings) == TALOS_RT_OK)
          report = std::move(keyed);
      }
      // IEEE 1800-2023 21.3.2: each $fmonitor reports on its own.
      std::string &last =
          monitorReport ? context->monitorReport : fileMonitor->second.report;
      bool &reported = monitorReport ? context->monitorReported
                                     : fileMonitor->second.reported;
      if (reported && last == report)
        return TALOS_RT_OK;
      last = std::move(report);
      reported = true;
    }
    talos_rt_status written = writeUnlocked(context, descriptor, output.data(),
                                            output.size(), nullptr);
    if (written != TALOS_RT_INVALID_HANDLE)
      return written;
    if (monitorReport) {
      // A $monitor whose channel is no longer open stops: unregistering it
      // leaves the monitor process nothing to resume for.
      context->monitorLogicalProcessToken = 0;
      context->monitorReported = false;
      context->monitorReport.clear();
      return TALOS_RT_OK;
    }
    // IEEE 1800-2023 21.3.1: so does an $fmonitor whose descriptor was
    // closed.
    if (fileMonitorReport) {
      context->fileMonitors.erase(fileMonitor);
      return TALOS_RT_OK;
    }
    // 21.3.4 leaves an output task on a channel that is not open undefined.
    // Report it and carry on: failing the display would end the simulation
    // without saying why.
    std::fprintf(stderr, "warning: output descriptor %u is not open\n",
                 descriptor);
    return TALOS_RT_OK;
  });
}
