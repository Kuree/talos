//===- SDFDecimal.h - Exact Standard Delay Format values --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_SDFDECIMAL_H
#define TALOS_RUNTIME_SDFDECIMAL_H

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace talos::sdf {

struct ExactDecimal {
  bool negative = false;
  // The shared typed importer retains the source spelling; canonicalize only
  // when applying the value at the destination precision.
  std::string significand = "0";
  int64_t exponent10 = 0;
};

inline std::optional<ExactDecimal> parseDecimal(std::string_view spelling) {
  constexpr std::string_view whitespace = " \t\n\v\f\r";
  size_t first = spelling.find_first_not_of(whitespace);
  if (first == std::string_view::npos)
    return std::nullopt;
  spelling =
      spelling.substr(first, spelling.find_last_not_of(whitespace) - first + 1);
  bool negative = spelling.front() == '-';
  if (negative || spelling.front() == '+')
    spelling.remove_prefix(1);
  std::string_view mantissa = spelling;
  int64_t exponent = 0;
  size_t exponentAt = spelling.find_first_of("eE");
  if (exponentAt != std::string_view::npos) {
    mantissa = spelling.substr(0, exponentAt);
    std::string_view exponentText = spelling.substr(exponentAt + 1);
    if (exponentText.empty())
      return std::nullopt;
    bool exponentNegative = exponentText.front() == '-';
    if (exponentNegative || exponentText.front() == '+')
      exponentText.remove_prefix(1);
    if (exponentText.empty())
      return std::nullopt;
    uint64_t magnitude = 0;
    bool exponentOverflow = false;
    for (char value : exponentText) {
      if (!std::isdigit(static_cast<unsigned char>(value)))
        return std::nullopt;
      unsigned digit = static_cast<unsigned>(value - '0');
      if (magnitude >
          (static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) - digit) /
              10) {
        exponentOverflow = true;
      } else if (!exponentOverflow) {
        magnitude = magnitude * 10 + digit;
      }
    }
    if (exponentOverflow)
      exponent = exponentNegative ? std::numeric_limits<int64_t>::min()
                                  : std::numeric_limits<int64_t>::max();
    else
      exponent = exponentNegative ? -static_cast<int64_t>(magnitude)
                                  : static_cast<int64_t>(magnitude);
  }
  size_t dot = mantissa.find('.');
  if (dot != std::string_view::npos &&
      mantissa.find('.', dot + 1) != std::string_view::npos)
    return std::nullopt;
  std::string_view whole =
      dot == std::string_view::npos ? mantissa : mantissa.substr(0, dot);
  std::string_view fraction = dot == std::string_view::npos
                                  ? std::string_view{}
                                  : mantissa.substr(dot + 1);
  if (whole.empty() && fraction.empty())
    return std::nullopt;
  std::string digits(whole);
  digits.append(fraction);
  for (char value : digits) {
    if (!std::isdigit(static_cast<unsigned char>(value)))
      return std::nullopt;
  }
  size_t firstNonzero = digits.find_first_not_of('0');
  if (firstNonzero == std::string::npos)
    return ExactDecimal{negative, "0", 0};
  digits.erase(0, firstNonzero);
  size_t trailingZeros = 0;
  while (digits.size() > 1 && digits.back() == '0') {
    digits.pop_back();
    ++trailingZeros;
  }
  // Clause 32 decimals remain exact, but work is deterministically bounded.
  constexpr size_t maxSignificantDecimalDigits = 16 * 1024;
  if (digits.size() > maxSignificantDecimalDigits)
    return std::nullopt;
  int64_t scale = exponent;
  auto addScale = [&](size_t amount) {
    if (amount > static_cast<size_t>(std::numeric_limits<int64_t>::max()) ||
        scale >
            std::numeric_limits<int64_t>::max() - static_cast<int64_t>(amount))
      scale = std::numeric_limits<int64_t>::max();
    else
      scale += static_cast<int64_t>(amount);
  };
  auto subtractScale = [&](size_t amount) {
    if (amount > static_cast<size_t>(std::numeric_limits<int64_t>::max()) ||
        scale <
            std::numeric_limits<int64_t>::min() + static_cast<int64_t>(amount))
      scale = std::numeric_limits<int64_t>::min();
    else
      scale -= static_cast<int64_t>(amount);
  };
  subtractScale(fraction.size());
  addScale(trailingZeros);
  return ExactDecimal{negative, std::move(digits), scale};
}

inline std::optional<unsigned> powerOfTenOrder(uint64_t value) {
  unsigned order = 0;
  while (value > 1 && value % 10 == 0) {
    value /= 10;
    ++order;
  }
  return value == 1 ? std::optional<unsigned>(order) : std::nullopt;
}

inline int64_t addDecimalOrder(int64_t exponent, int64_t adjustment) {
  if (adjustment > 0 &&
      exponent > std::numeric_limits<int64_t>::max() - adjustment)
    return std::numeric_limits<int64_t>::max();
  if (adjustment < 0 &&
      exponent < std::numeric_limits<int64_t>::min() - adjustment)
    return std::numeric_limits<int64_t>::min();
  return exponent + adjustment;
}

// Base 10^9 keeps a limb product, its carry and its accumulated limb
// within uint64_t. Both the file and scale-factor decimal parsers bound
// their operand lengths before reaching this routine.
inline constexpr size_t digitsPerDecimalLimb = 9;

inline size_t decimalLimbCount(std::string_view digits) {
  return (digits.size() + digitsPerDecimalLimb - 1) / digitsPerDecimalLimb;
}

inline ExactDecimal multiplyDecimal(const ExactDecimal &value,
                                    const ExactDecimal &factor) {
  if (value.significand == "0" || factor.significand == "0")
    return {};
  bool negative = value.negative != factor.negative;
  int64_t exponent = addDecimalOrder(value.exponent10, factor.exponent10);
  if (factor.significand == "1")
    return {negative, value.significand, exponent};
  if (value.significand == "1")
    return {negative, factor.significand, exponent};

  constexpr uint64_t base = 1'000'000'000;
  auto unpack = [](std::string_view digits) {
    std::vector<uint32_t> limbs;
    limbs.reserve(decimalLimbCount(digits));
    while (!digits.empty()) {
      size_t size = std::min(digits.size(), digitsPerDecimalLimb);
      uint32_t limb = 0;
      for (char digit : digits.substr(digits.size() - size))
        limb = 10 * limb + static_cast<unsigned>(digit - '0');
      limbs.push_back(limb);
      digits.remove_suffix(size);
    }
    return limbs;
  };
  auto left = unpack(value.significand);
  auto right = unpack(factor.significand);
  std::vector<uint32_t> product(left.size() + right.size());
  for (size_t lo = 0; lo < left.size(); ++lo) {
    uint64_t carry = 0;
    for (size_t hi = 0; hi < right.size(); ++hi) {
      uint64_t sum = uint64_t(left[lo]) * right[hi] + product[lo + hi] + carry;
      product[lo + hi] = sum % base;
      carry = sum / base;
    }
    product[lo + right.size()] = carry;
  }
  if (product.back() == 0)
    product.pop_back();
  std::string digits = std::to_string(product.back());
  for (size_t index = product.size() - 1; index > 0; --index) {
    std::string limb = std::to_string(product[index - 1]);
    digits.append(digitsPerDecimalLimb - limb.size(), '0');
    digits += limb;
  }
  return {negative, std::move(digits), exponent};
}

inline std::optional<uint64_t> parseBoundedDecimal(std::string_view digits,
                                                   uint64_t limit) {
  uint64_t result = 0;
  for (char value : digits) {
    unsigned digit = static_cast<unsigned>(value - '0');
    if (digit > limit || result > (limit - digit) / 10)
      return std::nullopt;
    result = result * 10 + digit;
  }
  return result;
}

/// Round canonical `significand * 10^order` half upward to a bounded integer.
/// Decimal-order classification makes the residual arithmetic at most 19
/// digits even for adversarially long exponent spellings.
inline std::optional<uint64_t>
roundDecimalToLimit(const ExactDecimal &value, int64_t order, uint64_t limit) {
  std::string_view digits = value.significand;
  if (digits == "0")
    return 0;
  size_t limitDigits = std::to_string(limit).size();
  if (order >= 0) {
    uint64_t zeroCount = static_cast<uint64_t>(order);
    if (zeroCount > limitDigits || digits.size() > limitDigits - zeroCount)
      return std::nullopt;
    std::optional<uint64_t> result = parseBoundedDecimal(digits, limit);
    if (!result)
      return std::nullopt;
    for (uint64_t index = 0; index < zeroCount; ++index) {
      if (*result > limit / 10)
        return std::nullopt;
      *result *= 10;
    }
    return result;
  }
  uint64_t discarded = order == std::numeric_limits<int64_t>::min()
                           ? uint64_t(std::numeric_limits<int64_t>::max()) + 1
                           : static_cast<uint64_t>(-order);
  if (discarded > digits.size())
    return 0;
  size_t kept = digits.size() - static_cast<size_t>(discarded);
  if (kept > limitDigits)
    return std::nullopt;
  std::optional<uint64_t> result =
      parseBoundedDecimal(digits.substr(0, kept), limit);
  if (!result)
    return std::nullopt;
  if (kept < digits.size() && digits[kept] >= '5') {
    if (*result == limit)
      return std::nullopt;
    ++*result;
  }
  return result;
}

inline std::optional<uint64_t>
scaleDecimalExactlyToLimit(const ExactDecimal &value, int64_t order,
                           uint64_t limit) {
  if (value.significand == "0")
    return 0;
  // parseDecimal transfers every significand trailing zero to exponent10, so
  // a remaining negative order is necessarily a non-integral femtosecond.
  if (order < 0)
    return std::nullopt;
  return roundDecimalToLimit(value, order, limit);
}

inline std::optional<int64_t> roundDelay(const ExactDecimal &delay,
                                         uint64_t sdfUnitFs,
                                         uint64_t targetPrecisionFs) {
  if (targetPrecisionFs == 0)
    return std::nullopt;
  if (delay.significand == "0")
    return 0;
  std::optional<unsigned> unitOrder = powerOfTenOrder(sdfUnitFs);
  std::optional<unsigned> precisionOrder = powerOfTenOrder(targetPrecisionFs);
  if (!unitOrder || !precisionOrder)
    return std::nullopt;
  int adjustment =
      static_cast<int>(*unitOrder) - static_cast<int>(*precisionOrder);
  int64_t order = addDecimalOrder(delay.exponent10, adjustment);
  uint64_t magnitudeLimit =
      delay.negative
          ? static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1
          : static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
  uint64_t stepLimit = magnitudeLimit / targetPrecisionFs;
  std::optional<uint64_t> steps = roundDecimalToLimit(delay, order, stepLimit);
  if (!steps)
    return std::nullopt;
  // IEEE 1800-2023 3.14.1 (lrm-2023.txt:3209–3212) rounds a time value to the
  // destination scope's precision. Keep this calculation rational so decimal
  // SDF text cannot pick up binary floating-point error at a half quantum.
  uint64_t femtoseconds = *steps * targetPrecisionFs;
  if (!delay.negative)
    return static_cast<int64_t>(femtoseconds);
  if (femtoseconds ==
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1)
    return std::numeric_limits<int64_t>::min();
  return -static_cast<int64_t>(femtoseconds);
}

} // namespace talos::sdf

#endif
