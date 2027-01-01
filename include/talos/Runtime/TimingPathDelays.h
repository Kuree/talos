//===- TimingPathDelays.h - Canonical delay transitions --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_TIMINGPATHDELAYS_H
#define TALOS_RUNTIME_TIMINGPATHDELAYS_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace talos::timing {

inline uint64_t scaledDelayTicks(uint64_t amount, uint64_t scale) {
  return amount > UINT64_MAX / scale ? UINT64_MAX : amount * scale;
}

// Round at lexical precision in binary64, as in simulation.time.from_real
// lowering, before converting to design ticks (IEEE 1800-2023 3.14.1).
inline uint64_t realDelayTicks(double value, uint64_t scale, uint64_t quantum) {
  double steps = (value >= 0 ? value : 0) * (double(scale) / double(quantum));
  double rounded = std::round(steps);
  return rounded >= 0x1p64 ? UINT64_MAX
                           : scaledDelayTicks(uint64_t(rounded), quantum);
}

/// `value` units of time in femtoseconds, rounded to `precisionFs` with ties
/// away from zero (IEEE 1800-2023 3.14.1); none if it does not fit. The product
/// is exact, so each host gives the same result.
inline std::optional<int64_t> realFemtoseconds(double value, uint64_t unitFs,
                                               uint64_t precisionFs) {
  if (!std::isfinite(value))
    return std::nullopt;
  const double scale = static_cast<double>(unitFs / precisionFs);
  const double magnitude = std::fabs(value);
  const double product = magnitude * scale;
  if (product >= 0x1p63)
    return std::nullopt;
  // The exact product is `product` + `error`.
  const double error = std::fma(magnitude, scale, -product);
  const double whole = std::floor(product);
  auto steps = static_cast<uint64_t>(whole);
  if (std::fabs(error) < 0.5) {
    steps += (product - whole) - 0.5 >= -error;
  } else {
    // Here `product` is an integer.
    const double lower = std::floor(error);
    steps += static_cast<uint64_t>(static_cast<int64_t>(lower));
    steps += error - lower >= 0.5;
  }
  if (steps > uint64_t(INT64_MAX) / precisionFs)
    return std::nullopt;
  const auto result = static_cast<int64_t>(steps * precisionFs);
  return value < 0 ? -result : result;
}

constexpr bool isPathDelayCount(size_t count) {
  return count == 1 || count == 2 || count == 3 || count == 6 || count == 12;
}

/// IEEE 1800-2023 28.16: the rise, fall and turn-off delays of a gate or net
/// given one to three delay values. "When one delay value is given, then this
/// value shall be used for all propagation delays"; with two, the turn-off
/// delay "shall be the lesser of the two delay values". The caller has checked
/// the arity.
template <typename T>
std::array<T, 3> expandGateDelays(const T *values, size_t count) {
  const T rise = values[0];
  const T fall = count == 1 ? rise : values[1];
  return {rise, fall, count == 3 ? values[2] : std::min(rise, fall)};
}

/// IEEE 1800-2023 Tables 30-2 and 30-3. The caller has checked the arity.
/// The ordering is 01, 10, 0z, z1, 1z, z0, 0x, x1, 1x, x0, xz, zx.
template <typename T, typename Minimum, typename Maximum>
std::array<T, 12> expandPathDelays(const T *values, size_t count,
                                   Minimum minimum, Maximum maximum) {
  std::array<T, 12> result{};
  if (count == 1) {
    result.fill(values[0]);
  } else if (count != 12) {
    const T rise = values[0], fall = values[1];
    const T zeroToZ = count == 2 ? rise : values[2];
    const T oneToZ = count == 2 ? fall : count == 3 ? values[2] : values[4];
    const T zToOne = count == 6 ? values[3] : rise;
    const T zToZero = count == 6 ? values[5] : fall;
    result = {rise,
              fall,
              zeroToZ,
              zToOne,
              oneToZ,
              zToZero,
              minimum(rise, zeroToZ),
              maximum(rise, zToOne),
              minimum(fall, oneToZ),
              maximum(fall, zToZero),
              maximum(oneToZ, zeroToZ),
              minimum(zToOne, zToZero)};
  } else {
    std::copy_n(values, result.size(), result.begin());
  }
  return result;
}

template <typename T>
std::array<T, 12> expandPathDelays(const T *values, size_t count) {
  return expandPathDelays(
      values, count, [](T a, T b) { return std::min(a, b); },
      [](T a, T b) { return std::max(a, b); });
}

} // namespace talos::timing

#endif
