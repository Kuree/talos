//===- SDFLabel.h - Expressions of specparams for SDF LABEL ----*- C++ -*-===//
//
// A LABEL changes a specparam and everything that is computed from it (IEEE
// 1800-2023 32.4.3). The compiler writes the expressions as text in prefix
// order, a token on each line, so that `?:`, `&&` and `||` can leave out an
// operand (11.3.5, 11.4.7). The types are explicit:
//
//   i<width>,<s or u>,<value>  an integer, value in hexadecimal digits
//   r<bits>, f<bits>           a real or a shortreal, the bits of a double
//   p<number>                  the value of a specparam
//   c<width>,<s or u>          converts to an integer
//   e<width>,<s or u>          the same, but the new type decides whether to
//                              extend the sign (11.8.2)
//   cr, cf                     converts to a real or a shortreal
//   u<operator>, b<operator>   applies an operator
//   ?                          condition, true value, false value
//   x<count>                   has no value that this evaluator can compute
//                              from its operands
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_SDFLABEL_H
#define TALOS_RUNTIME_SDFLABEL_H

#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace talos::sdf {

/// A real, or an integer of `width` bits without x and z.
class LabelValue {
public:
  // The source integer type has a 24-bit width. Bound the expensive
  // arithmetic operators separately from values and conversions.
  static constexpr unsigned maxWidth = (1 << 24) - 1;

  static LabelValue makeReal(double value, bool isShort = false) {
    LabelValue result;
    result.number =
        isShort ? static_cast<double>(static_cast<float>(value)) : value;
    result.shortReal = isShort;
    return result;
  }
  /// `words` has the lowest bits first; missing words are 0.
  static LabelValue makeInteger(std::vector<uint64_t> words, unsigned width,
                                bool isSigned) {
    LabelValue result;
    result.words = std::move(words);
    result.bitWidth = width;
    result.signedValue = isSigned;
    result.words.resize((width + 63) / 64);
    if (width % 64)
      result.words.back() &= (uint64_t{1} << width % 64) - 1;
    return result;
  }

  bool isReal() const { return bitWidth == 0; }
  bool isShortReal() const { return shortReal; }
  unsigned width() const { return bitWidth; }
  bool isSigned() const { return signedValue; }
  bool bit(uint64_t index) const {
    return index < bitWidth && (words[index / 64] >> index % 64 & 1);
  }
  bool isNegative() const {
    return isReal() ? number < 0 : signedValue && bit(bitWidth - 1);
  }
  bool isTrue() const {
    return isReal() ? number != 0
                    : std::any_of(words.begin(), words.end(),
                                  [](uint64_t word) { return word != 0; });
  }
  bool operator==(const LabelValue &other) const {
    return bitWidth == other.bitWidth && signedValue == other.signedValue &&
           shortReal == other.shortReal && words == other.words &&
           std::memcmp(&number, &other.number, sizeof(number)) == 0;
  }

  /// An integer of another width. `extendSign` fills new bits with the sign.
  LabelValue resize(unsigned width, bool isSigned, bool extendSign) const {
    LabelValue result = makeInteger(words, width, isSigned);
    if (extendSign && bit(bitWidth - 1))
      for (unsigned i = bitWidth; i < width; ++i)
        result.words[i / 64] |= uint64_t{1} << i % 64;
    return result;
  }

  /// This value as an integer; none if it is infinite or not a number.
  std::optional<LabelValue> toInteger(unsigned width, bool isSigned) const {
    if (!isReal())
      return resize(width, isSigned, signedValue);
    if (!std::isfinite(number))
      return std::nullopt;
    // Rounds to the nearest integer, ties away from zero (6.12.1).
    int exponent = 0;
    double fraction = std::frexp(std::round(std::fabs(number)), &exponent);
    LabelValue result = makeInteger(
        {static_cast<uint64_t>(std::ldexp(fraction, 53))}, width + 64, true);
    exponent -= 53;
    result = exponent < 0 ? result.shiftRight(static_cast<uint64_t>(-exponent))
                          : result.shiftLeft(static_cast<uint64_t>(exponent));
    if (number < 0)
      result = result.negate();
    return result.resize(width, isSigned, false);
  }

  double toReal() const {
    if (isReal())
      return number;
    const LabelValue magnitude = isNegative() ? negate() : *this;
    unsigned top = bitWidth;
    while (top != 0 && !magnitude.bit(top - 1))
      --top;
    if (top <= 64) {
      double value = static_cast<double>(magnitude.words[0]);
      return isNegative() ? -value : value;
    }
    // The highest 64 bits, and in the lowest of them whether a lower bit is
    // set, so that the conversion rounds only once.
    uint64_t high = magnitude.shiftRight(top - 64).words[0];
    for (unsigned i = 0; i != top - 64; ++i)
      if (magnitude.bit(i)) {
        high |= 1;
        break;
      }
    double value =
        std::ldexp(static_cast<double>(high), static_cast<int>(top - 64));
    return isNegative() ? -value : value;
  }

  /// The value if it is an integer from 0 to 2^64-1.
  std::optional<uint64_t> toUInt64() const {
    if (isReal() || isNegative())
      return std::nullopt;
    for (size_t i = 1; i < words.size(); ++i)
      if (words[i])
        return std::nullopt;
    return words[0];
  }

  LabelValue invert() const {
    LabelValue result = *this;
    for (uint64_t &word : result.words)
      word = ~word;
    return makeInteger(std::move(result.words), bitWidth, signedValue);
  }
  LabelValue negate() const {
    if (isReal())
      return makeReal(-number, shortReal);
    return invert().add(makeInteger({1}, bitWidth, signedValue));
  }
  LabelValue add(const LabelValue &other) const {
    std::vector<uint64_t> sum(words.size());
    uint64_t carry = 0;
    for (size_t i = 0; i != words.size(); ++i) {
      uint64_t partial = words[i] + other.words[i];
      sum[i] = partial + carry;
      carry = partial < words[i] || sum[i] < partial;
    }
    return makeInteger(std::move(sum), bitWidth, signedValue);
  }
  LabelValue multiply(const LabelValue &other) const {
    // Products of 32 bits keep the carry in 64 bits.
    auto half = [](const LabelValue &value, size_t i) {
      return value.words[i / 2] >> (i % 2 * 32) & UINT32_MAX;
    };
    const size_t count = words.size() * 2;
    std::vector<uint64_t> product(words.size());
    for (size_t i = 0; i != count; ++i) {
      uint64_t carry = 0, factor = half(*this, i);
      for (size_t j = 0; factor && i + j < count; ++j) {
        uint64_t &word = product[(i + j) / 2];
        const unsigned shift = (i + j) % 2 * 32;
        uint64_t sum =
            factor * half(other, j) + (word >> shift & UINT32_MAX) + carry;
        word = (word & ~(uint64_t{UINT32_MAX} << shift)) | (sum & UINT32_MAX)
                                                               << shift;
        carry = sum >> 32;
      }
    }
    return makeInteger(std::move(product), bitWidth, signedValue);
  }
  LabelValue shiftLeft(uint64_t amount) const {
    LabelValue result = makeInteger({}, bitWidth, signedValue);
    for (uint64_t i = amount; i < bitWidth; ++i)
      if (bit(i - amount))
        result.words[i / 64] |= uint64_t{1} << i % 64;
    return result;
  }
  LabelValue shiftRight(uint64_t amount, bool fill = false) const {
    LabelValue result = makeInteger({}, bitWidth, signedValue);
    for (uint64_t i = 0; i != bitWidth; ++i)
      if (amount < bitWidth - i ? bit(i + amount) : fill)
        result.words[i / 64] |= uint64_t{1} << i % 64;
    return result;
  }
  /// Compares the bits as unsigned numbers of equal width.
  int compareBits(const LabelValue &other) const {
    for (size_t i = words.size(); i-- != 0;)
      if (words[i] != other.words[i])
        return words[i] < other.words[i] ? -1 : 1;
    return 0;
  }
  /// The quotient and the remainder of unsigned numbers; `other` is not 0.
  std::pair<LabelValue, LabelValue> divideBits(const LabelValue &other) const {
    LabelValue quotient = makeInteger({}, bitWidth, signedValue);
    // One more bit, for a remainder that is shifted before it is reduced.
    LabelValue rest = makeInteger({}, bitWidth + 1, false);
    const LabelValue divisor = other.resize(bitWidth + 1, false, false);
    const LabelValue minus = divisor.negate();
    for (unsigned i = bitWidth; i-- != 0;) {
      rest = rest.add(rest);
      rest.words[0] |= bit(i);
      if (rest.compareBits(divisor) >= 0) {
        rest = rest.add(minus);
        quotient.words[i / 64] |= uint64_t{1} << i % 64;
      }
    }
    return {quotient, rest.resize(bitWidth, signedValue, false)};
  }
  template <typename Operation>
  LabelValue combine(const LabelValue &other, Operation operation) const {
    std::vector<uint64_t> result(words.size());
    for (size_t i = 0; i != words.size(); ++i)
      result[i] = operation(words[i], other.words[i]);
    return makeInteger(std::move(result), bitWidth, signedValue);
  }

  /// As a token of an expression.
  std::string encode() const {
    char digits[17];
    auto hex = [&](uint64_t value) {
      auto end = std::to_chars(digits, digits + sizeof(digits), value, 16).ptr;
      return std::string(digits, end);
    };
    if (isReal()) {
      uint64_t bits;
      std::memcpy(&bits, &number, sizeof(bits));
      return (shortReal ? "f" : "r") + hex(bits);
    }
    std::string text;
    for (size_t i = words.size(); i-- != 0;) {
      std::string word = hex(words[i]);
      if (!text.empty())
        text.append(16 - word.size(), '0');
      if (!text.empty() || words[i] || i == 0)
        text += word;
    }
    return "i" + std::to_string(bitWidth) + (signedValue ? ",s," : ",u,") +
           text;
  }

private:
  std::vector<uint64_t> words;
  double number = 0;
  unsigned bitWidth = 0;
  bool signedValue = false;
  bool shortReal = false;
};

/// The time `value` in femtoseconds, rounded to `precisionFs` (3.14.1); none if
/// it does not fit. A negative path delay is 0 (30.5.1).
inline std::optional<int64_t> labelFemtoseconds(const LabelValue &value,
                                                uint64_t unitFs,
                                                uint64_t precisionFs,
                                                bool isDelay) {
  if (!unitFs || !precisionFs || unitFs % precisionFs)
    return std::nullopt;
  if (isDelay && value.isNegative())
    return 0;
  if (value.isReal())
    return timing::realFemtoseconds(value.toReal(), unitFs, precisionFs);
  const bool negative = value.isNegative();
  LabelValue magnitude = negative ? value.negate() : value;
  auto amount = magnitude.resize(magnitude.width(), false, false).toUInt64();
  if (!amount || *amount > uint64_t(INT64_MAX) / unitFs)
    return std::nullopt;
  auto result = static_cast<int64_t>(*amount * unitFs);
  return negative ? -result : result;
}

/// The value of a specparam after a LABEL of `femtoseconds` (32.4.3). An
/// integer rounds once, from the exact sum.
inline std::optional<LabelValue> applyLabel(const LabelValue &old,
                                            int64_t femtoseconds,
                                            uint64_t unitFs, bool increment) {
  if (!unitFs)
    return std::nullopt;
  if (old.isReal()) {
    double value =
        static_cast<double>(femtoseconds) / static_cast<double>(unitFs) +
        (increment ? old.toReal() : 0);
    LabelValue result = LabelValue::makeReal(value, old.isShortReal());
    return std::isfinite(result.toReal()) ? std::optional(result)
                                          : std::nullopt;
  }
  // Divide the increment first, then round the sum. At an exact half
  // the sign of the sum decides which way is away from zero (6.12.1).
  const bool negative = femtoseconds < 0;
  const uint64_t magnitude =
      negative ? uint64_t{0} - uint64_t(femtoseconds) : uint64_t(femtoseconds);
  const unsigned width = std::max(66u, old.width() + 2);
  auto signedTerm = [&](uint64_t amount) {
    auto term = LabelValue::makeInteger({amount}, width, true);
    return negative ? term.negate() : term;
  };
  auto sum = signedTerm(magnitude / unitFs);
  if (increment)
    sum = sum.add(old.resize(width, true, old.isSigned()));
  const uint64_t rest = magnitude % unitFs;
  if (rest > unitFs - rest || (rest == unitFs - rest &&
                               (!sum.isTrue() || sum.isNegative() == negative)))
    sum = sum.add(signedTerm(1));
  return sum.resize(old.width(), old.isSigned(), false);
}

class LabelExpression {
  using Text = std::string_view;
  using Result = std::optional<LabelValue>;

  static LabelValue truth(bool value) {
    return LabelValue::makeInteger({value}, 1, false);
  }

  static Result power(const LabelValue &a, const LabelValue &b) {
    auto one = LabelValue::makeInteger({1}, a.width(), a.isSigned());
    if (b.isNegative()) {
      // Table 11-4.
      if (!a.isTrue())
        return std::nullopt;
      if (a == one)
        return a;
      if (a.isNegative() && a == one.negate())
        return b.bit(0) ? a : one;
      return LabelValue::makeInteger({}, a.width(), a.isSigned());
    }
    LabelValue result = one;
    for (unsigned i = b.width(); i-- != 0;) {
      result = result.multiply(result);
      if (b.bit(i))
        result = result.multiply(a);
    }
    return result;
  }

  static Result real(double value, bool isShort) {
    LabelValue result = LabelValue::makeReal(value, isShort);
    return std::isfinite(result.toReal()) ? Result(result) : std::nullopt;
  }

  static Result binary(Text op, const LabelValue &a, const LabelValue &b) {
    if (op == "<->")
      return truth(a.isTrue() == b.isTrue());
    const bool isReal = a.isReal() || b.isReal();
    if (!isReal && (op == "**" || op == "*" || op == "/" || op == "%") &&
        std::max(a.width(), b.width()) > (1u << 16))
      return std::nullopt;
    if (op == "**" && !isReal)
      return power(a, b);
    if (op == "<<" || op == ">>" || op == ">>>") {
      if (isReal)
        return std::nullopt;
      const uint64_t amount =
          b.resize(b.width(), false, false).toUInt64().value_or(UINT64_MAX);
      return op == "<<" ? a.shiftLeft(amount)
                        : a.shiftRight(amount, op == ">>>" && a.isNegative());
    }
    if (isReal) {
      const double x = a.toReal(), y = b.toReal();
      const bool isShort = a.isShortReal() && b.isShortReal();
      if (op == "+")
        return real(x + y, isShort);
      if (op == "-")
        return real(x - y, isShort);
      if (op == "*")
        return real(x * y, isShort);
      if (op == "/")
        return real(x / y, isShort);
      if (op == "**")
        return real(std::pow(x, y), isShort);
      return order(op, x < y ? -1 : x > y);
    }
    if (a.width() != b.width())
      return std::nullopt;
    const bool isSigned = a.isSigned() && b.isSigned();
    if (op == "+")
      return a.add(b);
    if (op == "-")
      return a.add(b.negate());
    if (op == "*")
      return a.multiply(b);
    if (op == "/" || op == "%") {
      if (!b.isTrue())
        return std::nullopt;
      const bool minusA = isSigned && a.isNegative();
      const bool minusB = isSigned && b.isNegative();
      auto [quotient, rest] =
          (minusA ? a.negate() : a).divideBits(minusB ? b.negate() : b);
      if (op == "%")
        return minusA ? rest.negate() : rest;
      return minusA != minusB ? quotient.negate() : quotient;
    }
    if (op == "&")
      return a.combine(b, [](uint64_t x, uint64_t y) { return x & y; });
    if (op == "|")
      return a.combine(b, [](uint64_t x, uint64_t y) { return x | y; });
    if (op == "^")
      return a.combine(b, [](uint64_t x, uint64_t y) { return x ^ y; });
    if (op == "~^")
      return a.combine(b, [](uint64_t x, uint64_t y) { return ~(x ^ y); });
    if (isSigned && a.isNegative() != b.isNegative())
      return order(op, a.isNegative() ? -1 : 1);
    return order(op, a.compareBits(b));
  }

  /// A comparison whose operands compare as `sign` does with 0.
  static Result order(Text op, int sign) {
    if (op == "==")
      return truth(sign == 0);
    if (op == "!=")
      return truth(sign != 0);
    if (op == "<")
      return truth(sign < 0);
    if (op == "<=")
      return truth(sign <= 0);
    if (op == ">")
      return truth(sign > 0);
    if (op == ">=")
      return truth(sign >= 0);
    return std::nullopt;
  }

  static Result unary(Text op, const LabelValue &a) {
    if (op == "+")
      return a;
    if (op == "-")
      return a.negate();
    if (op == "!")
      return truth(!a.isTrue());
    if (a.isReal())
      return std::nullopt;
    if (op == "~")
      return a.invert();
    const bool inverted = op.size() == 2 && op[0] == '~';
    if (inverted)
      op.remove_prefix(1);
    bool parity = false;
    for (unsigned i = 0; i != a.width(); ++i)
      parity ^= a.bit(i);
    if (op == "&")
      return truth(!a.invert().isTrue() != inverted);
    if (op == "|")
      return truth(a.isTrue() != inverted);
    if (op == "^")
      return truth(parity != inverted);
    return std::nullopt;
  }

  template <typename Number>
  static bool number(Text &text, Number &value, int base = 10) {
    auto parsed =
        std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (parsed.ec != std::errc())
      return false;
    text.remove_prefix(static_cast<size_t>(parsed.ptr - text.data()));
    return true;
  }

  // "<width>,<s or u>"
  static bool type(Text &text, unsigned &width, bool &isSigned) {
    if (!number(text, width) || width == 0 || width > LabelValue::maxWidth ||
        text.size() < 2)
      return false;
    isSigned = text[1] == 's';
    text.remove_prefix(2);
    return true;
  }

  static Result constant(Text token) {
    Text rest = token.substr(1);
    if (token[0] == 'i') {
      unsigned width;
      bool isSigned;
      if (!type(rest, width, isSigned) || rest.size() < 2)
        return std::nullopt;
      rest.remove_prefix(1);
      std::vector<uint64_t> words;
      while (!rest.empty()) {
        Text digits =
            rest.substr(rest.size() - std::min<size_t>(rest.size(), 16));
        rest.remove_suffix(digits.size());
        if (!number(digits, words.emplace_back(), 16) || !digits.empty())
          return std::nullopt;
      }
      return LabelValue::makeInteger(std::move(words), width, isSigned);
    }
    uint64_t bits;
    double value;
    if (!number(rest, bits, 16))
      return std::nullopt;
    std::memcpy(&value, &bits, sizeof(value));
    return LabelValue::makeReal(value, token[0] == 'f');
  }

  static Result convert(Text token, const LabelValue &value) {
    Text rest = token.substr(1);
    if (rest == "r" || rest == "f")
      return real(value.toReal(), rest == "f");
    unsigned width;
    bool isSigned;
    if (!type(rest, width, isSigned))
      return std::nullopt;
    if (token[0] == 'e' && !value.isReal())
      return value.resize(width, isSigned, isSigned);
    return value.toInteger(width, isSigned);
  }

  // Takes one expression from `text`. Without `needed` it has no value.
  template <typename Parameter>
  static Result evaluate(Text &text, Parameter &parameter, bool needed,
                         unsigned depth) {
    Text token = text.substr(0, text.find('\n'));
    text.remove_prefix(std::min(token.size() + 1, text.size()));
    if (token.empty() || depth == maxDepth)
      return std::nullopt;
    auto operand = [&](bool operandNeeded) {
      return evaluate(text, parameter, operandNeeded, depth + 1);
    };
    Text rest = token.substr(1);
    switch (token[0]) {
    case 'i':
    case 'r':
    case 'f':
      return needed ? constant(token) : std::nullopt;
    case 'p': {
      uint32_t index;
      return needed && number(rest, index) ? parameter(index) : std::nullopt;
    }
    case 'c':
    case 'e': {
      Result value = operand(needed);
      return value ? convert(token, *value) : std::nullopt;
    }
    case 'u': {
      Result value = operand(needed);
      return value ? unary(rest, *value) : std::nullopt;
    }
    case 'b': {
      Result left = operand(needed);
      if (rest == "&&" || rest == "||" || rest == "->") {
        // This value of the left operand decides alone. With an unknown left
        // operand the right one can still decide (11.4.7).
        const bool deciding = rest == "||";
        const bool result = rest != "&&";
        if (left && left->isTrue() == deciding) {
          operand(false);
          return truth(result);
        }
        Result right = operand(needed);
        if (right && (left || right->isTrue() == result))
          return truth(right->isTrue());
        return std::nullopt;
      }
      Result right = operand(needed);
      return left && right ? binary(rest, *left, *right) : std::nullopt;
    }
    case '?': {
      Result condition = operand(needed);
      Result yes = operand(condition && condition->isTrue());
      Result no = operand(condition && !condition->isTrue());
      return yes ? yes : no;
    }
    case 'x': {
      unsigned count = 0;
      if (number(rest, count))
        while (count-- && !text.empty())
          operand(false);
      return std::nullopt;
    }
    default:
      return std::nullopt;
    }
  }

public:
  static constexpr unsigned maxDepth = 1000;

  /// Calls `visit` with the number of each specparam that `expression` names.
  template <typename Visit>
  static void forEachParameter(Text expression, Visit visit) {
    while (!expression.empty()) {
      Text token = expression.substr(0, expression.find('\n'));
      expression.remove_prefix(std::min(token.size() + 1, expression.size()));
      uint32_t index;
      if (token.empty() || token[0] != 'p')
        continue;
      token.remove_prefix(1);
      if (number(token, index))
        visit(index);
    }
  }

  /// The value of `expression`, or none if it is unknown. `parameter` gives the
  /// value of the specparam with a number, or none.
  template <typename Parameter>
  static Result evaluate(Text expression, Parameter parameter) {
    Result value = evaluate(expression, parameter, true, 0);
    return expression.empty() ? value : std::nullopt;
  }
};

} // namespace talos::sdf

#endif
