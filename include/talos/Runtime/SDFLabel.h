//===- SDFLabel.h - Expressions of specparams for SDF LABEL ----*- C++ -*-===//
//
// A LABEL during simulation changes a specparam and everything that is computed
// from it (IEEE 1800-2023 32.4.3). The compiler writes the expressions of these
// delays as text in postfix order, a token on each line. The types are explicit:
//
//   i<width>,<s or u>,<value>  an integer of up to 64 bits, value in decimal
//   r<bits>                    a real, its bits in decimal
//   p<path>                    the value of a specparam
//   c<width>,<s or u>          converts to an integer
//   cr, cf                     converts to a real or a shortreal
//   u<operator>, b<operator>   applies an operator
//   ?                          selects with the third value from the top
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_SDFLABEL_H
#define TALOS_RUNTIME_SDFLABEL_H

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

namespace talos::sdf {

/// A real, or an integer of `width` bits.
struct LabelValue {
  uint64_t bits = 0;
  double real = 0;
  unsigned width = 0;
  bool isSigned = false;

  static LabelValue makeReal(double value) { return {0, value, 0, false}; }
  static LabelValue makeInteger(uint64_t bits, unsigned width, bool isSigned) {
    if (width < 64)
      bits &= (uint64_t{1} << width) - 1;
    return {bits, 0, width, isSigned};
  }
  bool isReal() const { return width == 0; }
  bool isNegative() const {
    return isReal() ? real < 0 : isSigned && (bits >> (width - 1)) != 0;
  }
  int64_t asSigned() const {
    return isNegative() && width < 64
               ? static_cast<int64_t>(bits | ~uint64_t{0} << width)
               : static_cast<int64_t>(bits);
  }
  double asReal() const {
    return isReal()     ? real
           : isSigned   ? static_cast<double>(asSigned())
                        : static_cast<double>(bits);
  }
  bool isTrue() const { return isReal() ? real != 0 : bits != 0; }

  /// This value as an integer; none if it does not fit 64 bits.
  std::optional<LabelValue> castTo(unsigned toWidth, bool toSigned) const {
    if (!isReal())
      return makeInteger(static_cast<uint64_t>(asSigned()), toWidth, toSigned);
    // Rounds to the nearest integer, ties away from zero (6.12.1).
    double rounded = std::round(real);
    if (!(rounded >= -0x1p63 && rounded < 0x1p63))
      return std::nullopt;
    return makeInteger(static_cast<uint64_t>(static_cast<int64_t>(rounded)),
                       toWidth, toSigned);
  }
};

class LabelExpression {
  using Text = std::string_view;
  using Result = std::optional<LabelValue>;

  static LabelValue truth(bool value) {
    return LabelValue::makeInteger(value, 1, false);
  }

  static Result power(const LabelValue &a, const LabelValue &b) {
    if (b.isNegative()) {
      // Table 11-4.
      if (a.bits == 0)
        return std::nullopt;
      int64_t base = a.asSigned();
      bool minusOne = a.isSigned && base == -1;
      if (!minusOne && a.bits != 1)
        return LabelValue::makeInteger(0, a.width, a.isSigned);
      return LabelValue::makeInteger(
          minusOne && (b.bits & 1) ? ~uint64_t{0} : uint64_t{1}, a.width,
          a.isSigned);
    }
    uint64_t result = 1, base = a.bits;
    for (uint64_t exponent = b.bits; exponent; exponent >>= 1, base *= base)
      if (exponent & 1)
        result *= base;
    return LabelValue::makeInteger(result, a.width, a.isSigned);
  }

  static Result binary(Text op, const LabelValue &a, const LabelValue &b) {
    if (op == "&&")
      return truth(a.isTrue() && b.isTrue());
    if (op == "||")
      return truth(a.isTrue() || b.isTrue());
    const bool real = a.isReal() || b.isReal();
    const bool isSigned = !real && a.isSigned && b.isSigned;
    auto compare = [&](auto order) {
      return real       ? order(a.asReal(), b.asReal())
             : isSigned ? order(a.asSigned(), b.asSigned())
                        : order(a.bits, b.bits);
    };
    if (op == "==" || op == "===")
      return truth(compare([](auto x, auto y) { return x == y; }));
    if (op == "!=" || op == "!==")
      return truth(compare([](auto x, auto y) { return x != y; }));
    if (op == "<")
      return truth(compare([](auto x, auto y) { return x < y; }));
    if (op == "<=")
      return truth(compare([](auto x, auto y) { return x <= y; }));
    if (op == ">")
      return truth(compare([](auto x, auto y) { return x > y; }));
    if (op == ">=")
      return truth(compare([](auto x, auto y) { return x >= y; }));
    if (real) {
      double x = a.asReal(), y = b.asReal();
      double result = op == "+"    ? x + y
                      : op == "-"  ? x - y
                      : op == "*"  ? x * y
                      : op == "/"  ? x / y
                      : op == "**" ? std::pow(x, y)
                                   : std::nan("");
      return std::isfinite(result) ? Result(LabelValue::makeReal(result))
                                   : std::nullopt;
    }
    auto integer = [&](uint64_t bits) {
      return LabelValue::makeInteger(bits, a.width, a.isSigned);
    };
    if (op == "+")
      return integer(a.bits + b.bits);
    if (op == "-")
      return integer(a.bits - b.bits);
    if (op == "*")
      return integer(a.bits * b.bits);
    if (op == "/" || op == "%") {
      if (b.bits == 0)
        return std::nullopt;
      bool divide = op == "/";
      if (!isSigned)
        return integer(divide ? a.bits / b.bits : a.bits % b.bits);
      // The smallest integer has no negative of its own.
      if (b.asSigned() == -1)
        return integer(divide ? uint64_t{0} - a.bits : 0);
      return integer(static_cast<uint64_t>(divide ? a.asSigned() / b.asSigned()
                                                  : a.asSigned() %
                                                        b.asSigned()));
    }
    if (op == "**")
      return power(a, b);
    if (op == "&")
      return integer(a.bits & b.bits);
    if (op == "|")
      return integer(a.bits | b.bits);
    if (op == "^")
      return integer(a.bits ^ b.bits);
    if (op == "~^")
      return integer(~(a.bits ^ b.bits));
    const bool far = b.bits >= a.width;
    if (op == "<<" || op == "<<<")
      return integer(far ? 0 : a.bits << b.bits);
    if (op == ">>" || (op == ">>>" && !a.isSigned))
      return integer(far ? 0 : a.bits >> b.bits);
    if (op == ">>>")
      return integer(static_cast<uint64_t>(
          a.asSigned() >> std::min<uint64_t>(b.bits, 63)));
    return std::nullopt;
  }

  static Result unary(Text op, const LabelValue &a) {
    if (op == "+")
      return a;
    if (op == "!")
      return truth(!a.isTrue());
    if (a.isReal())
      return op == "-" ? Result(LabelValue::makeReal(-a.real)) : std::nullopt;
    if (op == "-")
      return LabelValue::makeInteger(uint64_t{0} - a.bits, a.width, a.isSigned);
    if (op == "~")
      return LabelValue::makeInteger(~a.bits, a.width, a.isSigned);
    return std::nullopt;
  }

  template <typename Number>
  static bool number(Text &text, Number &value) {
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc())
      return false;
    text.remove_prefix(parsed.ptr - text.data());
    return true;
  }

  // "<width>,<s or u>"
  static bool type(Text &text, unsigned &width, bool &isSigned) {
    if (!number(text, width) || width == 0 || width > 64 || text.size() < 2)
      return false;
    isSigned = text[1] == 's';
    text.remove_prefix(2);
    return true;
  }

public:
  /// Calls `visit` with each token.
  template <typename Visit>
  static void forEachToken(Text expression, Visit visit) {
    while (!expression.empty()) {
      Text token = expression.substr(0, expression.find('\n'));
      expression.remove_prefix(std::min(token.size() + 1, expression.size()));
      visit(token);
    }
  }

  /// The value of `expression`, or none if it is unknown. `parameter` gives the
  /// value of a specparam.
  template <typename Parameter>
  static Result evaluate(Text expression, Parameter parameter) {
    std::vector<LabelValue> stack;
    bool valid = true;
    auto pop = [&] {
      LabelValue value = stack.back();
      stack.pop_back();
      return value;
    };
    auto push = [&](const Result &value) {
      valid = bool(value);
      if (value)
        stack.push_back(*value);
    };
    forEachToken(expression, [&](Text token) {
      if (!valid)
        return;
      Text rest = token.substr(1);
      size_t operands = token[0] == 'b'                      ? 2
                        : token[0] == '?'                    ? 3
                        : token[0] == 'u' || token[0] == 'c' ? 1
                                                             : 0;
      if (stack.size() < operands) {
        valid = false;
        return;
      }
      LabelValue value;
      switch (token[0]) {
      case 'i':
        valid = type(rest, value.width, value.isSigned) && !rest.empty();
        if (valid) {
          rest.remove_prefix(1);
          valid = number(rest, value.bits);
        }
        stack.push_back(value);
        return;
      case 'r':
        valid = number(rest, value.bits);
        std::memcpy(&value.real, &value.bits, sizeof(value.real));
        stack.push_back(LabelValue::makeReal(value.real));
        return;
      case 'p':
        return push(parameter(rest));
      case 'c': {
        LabelValue operand = pop();
        if (rest == "r")
          return push(LabelValue::makeReal(operand.asReal()));
        if (rest == "f")
          return push(LabelValue::makeReal(
              static_cast<double>(static_cast<float>(operand.asReal()))));
        valid = type(rest, value.width, value.isSigned);
        if (valid)
          push(operand.castTo(value.width, value.isSigned));
        return;
      }
      case 'u':
        return push(unary(rest, pop()));
      case 'b': {
        LabelValue right = pop(), left = pop();
        return push(binary(rest, left, right));
      }
      case '?': {
        LabelValue right = pop(), left = pop(), condition = pop();
        return push(condition.isTrue() ? left : right);
      }
      default:
        valid = false;
      }
    });
    return valid && stack.size() == 1 ? Result(stack.back()) : std::nullopt;
  }
};

} // namespace talos::sdf

#endif
