//===- CoverageFunctionalValues.cpp - Functional coverage integers --------===//
//
// Functional coverage integer arithmetic: arbitrary-width integers and
// magnitudes, wildcard cubes, state intervals, cross bin profiles and the
// union of integral value shapes (shapes are built and tested in
// CoverageFunctionalAnalysis.cpp).
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

namespace {

void normalizeMagnitude(FunctionalInteger &value) {
  while (!value.magnitude.empty() && !value.magnitude.back())
    value.magnitude.pop_back();
  if (value.magnitude.empty())
    value.negative = false;
}

} // namespace

int coverage::compareFunctionalInteger(const FunctionalInteger &left,
                                       const FunctionalInteger &right) {
  if (left.negative != right.negative)
    return left.negative ? -1 : 1;
  int magnitude = compareMagnitude(left.magnitude, right.magnitude);
  return left.negative ? -magnitude : magnitude;
}

FunctionalInteger coverage::functionalIntegerFromBits(
    std::vector<uint64_t> bits, uint32_t bitWidth,
    talos::coverage::CoverageSignedness signedness) {
  FunctionalInteger result;
  result.negative = signedness == talos::coverage::CoverageSignedness::Signed &&
                    ((bits.back() >> ((bitWidth - 1) % 64)) & 1);
  result.magnitude = std::move(bits);
  if (result.negative) {
    uint64_t carry = 1;
    for (uint64_t &limb : result.magnitude) {
      limb = ~limb;
      uint64_t previous = limb;
      limb += carry;
      carry = carry && limb < previous;
    }
    if (bitWidth % 64)
      result.magnitude.back() &= lowBitsMask(bitWidth % 64);
  }
  normalizeMagnitude(result);
  return result;
}

bool coverage::decodeFunctionalInteger(
    const talos_rt_functional_value_v1 &descriptor,
    talos::coverage::CoverageSignedness signedness, FunctionalInteger &result,
    bool &hasUnknown) {
  if ((descriptor.kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL &&
       descriptor.kind != TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) ||
      !descriptor.bit_width ||
      descriptor.value_size != (descriptor.bit_width + 7) / 8 ||
      !descriptor.value ||
      (descriptor.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) !=
          (descriptor.unknown != nullptr) ||
      (signedness != talos::coverage::CoverageSignedness::Signed &&
       signedness != talos::coverage::CoverageSignedness::Unsigned) ||
      descriptor.bit_width > UINT32_MAX)
    return false;

  uint32_t limbCount = static_cast<uint32_t>((descriptor.bit_width + 63) / 64);
  std::vector<uint64_t> bits(limbCount);
  hasUnknown = false;
  for (uint32_t limb = 0; limb != limbCount; ++limb) {
    uint64_t unknown =
        readLittleEndianLimb(descriptor.unknown, descriptor.value_size, limb);
    uint64_t encoded =
        readLittleEndianLimb(descriptor.value, descriptor.value_size, limb);
    bits[limb] = descriptor.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                     ? encoded ^ unknown
                     : encoded;
    if (limb + 1 == limbCount && descriptor.bit_width % 64) {
      uint64_t mask = lowBitsMask(descriptor.bit_width % 64);
      bits[limb] &= mask;
      unknown &= mask;
    }
    hasUnknown |= unknown != 0;
  }

  result = functionalIntegerFromBits(
      std::move(bits), static_cast<uint32_t>(descriptor.bit_width), signedness);
  return true;
}

namespace {

bool cubeBit(const std::vector<uint64_t> &plane, uint32_t index) {
  return (plane[index / 64] >> (index % 64)) & 1;
}

} // namespace

bool coverage::decodeFunctionalWildcardCube(
    const talos_rt_functional_value_v1 &descriptor,
    talos::coverage::CoverageSignedness signedness,
    FunctionalWildcardCube &result) {
  if ((descriptor.kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL &&
       descriptor.kind != TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) ||
      !descriptor.bit_width || descriptor.bit_width > UINT32_MAX ||
      descriptor.value_size != (descriptor.bit_width + 7) / 8 ||
      !descriptor.value ||
      (descriptor.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) !=
          (descriptor.unknown != nullptr) ||
      (signedness != talos::coverage::CoverageSignedness::Signed &&
       signedness != talos::coverage::CoverageSignedness::Unsigned))
    return false;
  result.bitWidth = static_cast<uint32_t>(descriptor.bit_width);
  result.signedness = signedness;
  uint32_t limbCount = (descriptor.bit_width + 63) / 64;
  result.aval.resize(limbCount);
  result.wildcard.resize(limbCount);
  for (uint32_t limb = 0; limb != limbCount; ++limb) {
    uint64_t unknown =
        readLittleEndianLimb(descriptor.unknown, descriptor.value_size, limb);
    uint64_t encoded =
        readLittleEndianLimb(descriptor.value, descriptor.value_size, limb);
    uint64_t aval = descriptor.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                        ? encoded ^ unknown
                        : encoded;
    result.wildcard[limb] = unknown;
    result.aval[limb] = aval & ~unknown;
  }
  if (result.bitWidth % 64) {
    uint64_t mask = lowBitsMask(result.bitWidth % 64);
    result.aval.back() &= mask;
    result.wildcard.back() &= mask;
  }
  return true;
}

FunctionalInteger
coverage::wildcardCubeExtreme(const FunctionalWildcardCube &cube,
                              bool maximum) {
  std::vector<uint64_t> bits = cube.aval;
  for (uint32_t bit = 0; bit != cube.bitWidth; ++bit)
    if (cubeBit(cube.wildcard, bit))
      setCubeBit(bits, bit, maximum);
  if (cube.signedness == talos::coverage::CoverageSignedness::Signed) {
    uint32_t sign = cube.bitWidth - 1;
    const bool signCanZero =
        cubeBit(cube.wildcard, sign) || !cubeBit(cube.aval, sign);
    const bool signCanOne =
        cubeBit(cube.wildcard, sign) || cubeBit(cube.aval, sign);
    setCubeBit(bits, sign, maximum ? !signCanZero : signCanOne);
  }
  return functionalIntegerFromBits(std::move(bits), cube.bitWidth,
                                   cube.signedness);
}

std::vector<FunctionalWildcardCube> coverage::castFunctionalWildcardCube(
    const FunctionalWildcardCube &source, uint32_t targetWidth,
    talos::coverage::CoverageSignedness targetSignedness) {
  using talos::coverage::CoverageSignedness;
  auto constrain = [](FunctionalWildcardCube &cube, uint32_t begin,
                      uint32_t end, bool value) {
    for (uint32_t bit = begin; bit < end; ++bit) {
      if (cubeBit(cube.wildcard, bit)) {
        setCubeBit(cube.wildcard, bit, false);
        setCubeBit(cube.aval, bit, value);
      } else if (cubeBit(cube.aval, bit) != value) {
        return false;
      }
    }
    return true;
  };
  auto addConstrained = [&](std::vector<FunctionalWildcardCube> &candidates,
                            uint32_t begin, bool value) {
    FunctionalWildcardCube cube = source;
    if (begin >= source.bitWidth ||
        constrain(cube, begin, source.bitWidth, value))
      candidates.push_back(std::move(cube));
  };

  const bool sourceSigned = source.signedness == CoverageSignedness::Signed;
  const bool targetSigned = targetSignedness == CoverageSignedness::Signed;
  std::vector<FunctionalWildcardCube> candidates;
  if (sourceSigned && targetSigned && source.bitWidth > targetWidth) {
    // A narrowing signed conversion retains the representable positive and
    // negative sign-extension prefixes as two disjoint subcubes.
    addConstrained(candidates, targetWidth - 1, false);
    addConstrained(candidates, targetWidth - 1, true);
  } else if (sourceSigned && !targetSigned) {
    // Unsigned targets exclude every negative source value. Wider sources
    // must additionally have zero in every bit discarded by the conversion.
    addConstrained(candidates, std::min(targetWidth, source.bitWidth - 1),
                   false);
  } else if (!sourceSigned && targetSigned) {
    // The target sign bit and every wider source bit must be zero.
    addConstrained(candidates, std::min(targetWidth - 1, source.bitWidth),
                   false);
  } else {
    // Unsigned narrowing only retains values whose discarded prefix is zero.
    addConstrained(candidates, std::min(targetWidth, source.bitWidth), false);
  }

  if (sourceSigned && targetSigned && targetWidth > source.bitWidth &&
      cubeBit(source.wildcard, source.bitWidth - 1)) {
    std::vector<FunctionalWildcardCube> split;
    for (const FunctionalWildcardCube &candidate : candidates) {
      FunctionalWildcardCube positive = candidate;
      FunctionalWildcardCube negative = candidate;
      if (constrain(positive, source.bitWidth - 1, source.bitWidth, false))
        split.push_back(std::move(positive));
      if (constrain(negative, source.bitWidth - 1, source.bitWidth, true))
        split.push_back(std::move(negative));
    }
    candidates = std::move(split);
  }

  std::vector<FunctionalWildcardCube> result;
  result.reserve(candidates.size());
  for (const FunctionalWildcardCube &candidate : candidates) {
    FunctionalWildcardCube cube;
    cube.bitWidth = targetWidth;
    cube.signedness = targetSignedness;
    cube.aval.resize((uint64_t{targetWidth} + 63) / 64);
    cube.wildcard.resize(cube.aval.size());
    uint32_t copiedBits = std::min(source.bitWidth, targetWidth);
    for (uint32_t bit = 0; bit != copiedBits; ++bit) {
      setCubeBit(cube.aval, bit, cubeBit(candidate.aval, bit));
      setCubeBit(cube.wildcard, bit, cubeBit(candidate.wildcard, bit));
    }
    bool sign = false;
    if (sourceSigned)
      sign = cubeBit(candidate.aval, source.bitWidth - 1);
    for (uint32_t bit = source.bitWidth; bit < targetWidth; ++bit)
      setCubeBit(cube.aval, bit, sign);
    if (targetWidth % 64) {
      uint64_t mask = lowBitsMask(targetWidth % 64);
      cube.aval.back() &= mask;
      cube.wildcard.back() &= mask;
    }
    result.push_back(std::move(cube));
  }
  return result;
}

FunctionalInteger coverage::functionalPowerOfTwo(uint32_t exponent,
                                                 bool negative) {
  FunctionalInteger result;
  result.negative = negative;
  result.magnitude.resize(exponent / 64 + 1);
  result.magnitude[exponent / 64] = uint64_t{1} << (exponent % 64);
  return result;
}

FunctionalInteger coverage::functionalMaximum(uint32_t bitWidth,
                                              bool isSigned) {
  uint32_t magnitudeBits = bitWidth - (isSigned ? 1 : 0);
  FunctionalInteger result;
  result.magnitude.resize((uint64_t{magnitudeBits} + 63) / 64, UINT64_MAX);
  if (magnitudeBits % 64)
    result.magnitude.back() = lowBitsMask(magnitudeBits % 64);
  normalizeMagnitude(result);
  return result;
}

bool coverage::functionalIntegerRepresentable(
    const FunctionalInteger &value, uint32_t bitWidth,
    talos::coverage::CoverageSignedness signedness) {
  bool isSigned = signedness == talos::coverage::CoverageSignedness::Signed;
  if (value.negative) {
    if (!isSigned)
      return false;
    FunctionalInteger minimum = functionalPowerOfTwo(bitWidth - 1, true);
    return compareFunctionalInteger(value, minimum) >= 0;
  }
  return compareFunctionalInteger(value,
                                  functionalMaximum(bitWidth, isSigned)) <= 0;
}

std::vector<uint64_t>
coverage::encodeFunctionalInteger(const FunctionalInteger &value,
                                  uint32_t bitWidth) {
  uint32_t limbCount = (uint64_t{bitWidth} + 63) / 64;
  std::vector<uint64_t> result(limbCount);
  std::copy_n(value.magnitude.begin(),
              std::min<size_t>(value.magnitude.size(), result.size()),
              result.begin());
  if (value.negative) {
    uint64_t carry = 1;
    for (uint64_t &limb : result) {
      limb = ~limb;
      uint64_t previous = limb;
      limb += carry;
      carry = carry && limb < previous;
    }
  }
  if (bitWidth % 64)
    result.back() &= lowBitsMask(bitWidth % 64);
  return result;
}

bool coverage::functionalIntegerFromReal(double source,
                                         FunctionalInteger &result) {
  result = {};
  if (!std::isfinite(source))
    return false;
  const double rounded = std::round(source);
  // IEEE 1800-2023 19.5.7 drops a singleton when conversion changes its
  // value under normal equality. The rounding rule itself is from 6.12.1.
  if (rounded != source)
    return false;
  if (rounded == 0.0)
    return true;

  uint64_t encoding = 0;
  static_assert(sizeof(encoding) == sizeof(rounded));
  std::memcpy(&encoding, &rounded, sizeof(encoding));
  const uint64_t exponent = (encoding >> 52) & UINT64_C(0x7ff);
  if (!exponent || exponent == UINT64_C(0x7ff))
    return false;
  const int unbiasedExponent = static_cast<int>(exponent) - 1023;
  if (unbiasedExponent < 0)
    return false;
  uint64_t significand =
      (encoding & ((UINT64_C(1) << 52) - 1)) | (UINT64_C(1) << 52);
  const int shift = unbiasedExponent - 52;
  if (shift < 0)
    significand >>= static_cast<unsigned>(-shift);
  const uint32_t magnitudeBits = static_cast<uint32_t>(unbiasedExponent) + 1;
  result.magnitude.resize((uint64_t{magnitudeBits} + 63) / 64);
  if (shift >= 0) {
    const uint32_t limb = static_cast<uint32_t>(shift) / 64;
    const uint32_t offset = static_cast<uint32_t>(shift) % 64;
    result.magnitude[limb] |= significand << offset;
    if (offset && limb + 1 < result.magnitude.size())
      result.magnitude[limb + 1] |= significand >> (64 - offset);
  } else {
    result.magnitude.front() = significand;
  }
  result.negative = std::signbit(rounded);
  normalizeMagnitude(result);
  return true;
}

FunctionalMagnitude
coverage::addFunctionalMagnitudes(const FunctionalMagnitude &left,
                                  const FunctionalMagnitude &right) {
  FunctionalMagnitude result(std::max(left.size(), right.size()));
  uint64_t carry = 0;
  for (size_t index = 0; index != result.size(); ++index) {
    uint64_t a = index < left.size() ? left[index] : 0;
    uint64_t b = index < right.size() ? right[index] : 0;
    uint64_t first = a + b;
    uint64_t firstCarry = first < a;
    uint64_t second = first + carry;
    uint64_t secondCarry = second < first;
    result[index] = second;
    carry = firstCarry | secondCarry;
  }
  if (carry)
    result.push_back(carry);
  return result;
}

namespace {

bool multiplyFunctionalMagnitudes(const FunctionalMagnitude &left,
                                  const FunctionalMagnitude &right,
                                  FunctionalMagnitude &result) {
  result.clear();
  if (left.empty() || right.empty())
    return true;
  if (left.size() > SIZE_MAX - right.size())
    return false;
  result.assign(left.size() + right.size(), 0);
  for (size_t leftIndex = 0; leftIndex != left.size(); ++leftIndex) {
    uint64_t carry = 0;
    for (size_t rightIndex = 0; rightIndex != right.size(); ++rightIndex) {
      const size_t index = leftIndex + rightIndex;
      unsigned __int128 product =
          static_cast<unsigned __int128>(left[leftIndex]) * right[rightIndex] +
          result[index] + carry;
      result[index] = static_cast<uint64_t>(product);
      carry = static_cast<uint64_t>(product >> 64);
    }
    size_t index = leftIndex + right.size();
    while (carry) {
      unsigned __int128 sum =
          static_cast<unsigned __int128>(result[index]) + carry;
      result[index] = static_cast<uint64_t>(sum);
      carry = static_cast<uint64_t>(sum >> 64);
      ++index;
    }
  }
  normalizeFunctionalMagnitude(result);
  return true;
}

} // namespace

long double
coverage::floatingFunctionalMagnitude(const FunctionalMagnitude &value) {
  long double result = 0.0L;
  for (size_t index = value.size(); index != 0; --index)
    result =
        std::ldexp(result, 64) + static_cast<long double>(value[index - 1]);
  return result;
}

namespace {

using FunctionalCrossNodeKey =
    std::tuple<uint64_t, talos::coverage::Digest, uint64_t, uint64_t>;
using FunctionalCrossBinKey =
    std::tuple<uint64_t, talos::coverage::Digest, uint64_t>;

} // namespace

/// Count the union of canonical automatic-cross graphs without enumerating
/// tuples. Each state identifies the profile nodes that still accept a prefix;
/// equal labels are merged and equal successor states carry a multiplicity.
bool coverage::countFunctionalCrossProfileUnion(
    const talos::coverage::Database &schema,
    const std::vector<FunctionalCrossProfile> &profiles,
    FunctionalMagnitude &result) {
  using namespace talos::coverage;
  result.clear();
  if (profiles.empty())
    return true;
  const uint32_t targetCount = profiles.front().targetCount;
  if (!targetCount)
    return false;
  for (const auto &profile : profiles)
    if (!profile.type || !profile.cross || !profile.root ||
        profile.targetCount != targetCount)
      return false;

  std::map<FunctionalCrossNodeKey, const ResolvedCrossAutomaticNode *> nodes;
  for (const auto &node : schema.resolvedCrossAutomaticNodes)
    nodes.emplace(FunctionalCrossNodeKey{node.type, node.configuration,
                                         node.cross, node.id},
                  &node);
  std::map<FunctionalCrossBinKey, std::string> binNames;
  for (const auto &bin : schema.resolvedFunctionalBins)
    binNames.emplace(FunctionalCrossBinKey{bin.type, bin.configuration, bin.id},
                     bin.name);

  using Active = std::pair<size_t, uint64_t>;
  using State = std::vector<Active>;
  std::map<State, FunctionalMagnitude> states;
  State initial;
  initial.reserve(profiles.size());
  for (size_t index = 0; index != profiles.size(); ++index)
    initial.emplace_back(index, profiles[index].root);
  states.emplace(std::move(initial), FunctionalMagnitude{1});
  for (uint32_t target = 0; target != targetCount; ++target) {
    std::map<State, FunctionalMagnitude> successors;
    for (const auto &[active, prefixes] : states) {
      std::map<std::string, State> labels;
      for (const auto &[profileIndex, nodeID] : active) {
        const FunctionalCrossProfile &profile = profiles[profileIndex];
        auto node = nodes.find(
            {profile.type, profile.configuration, profile.cross, nodeID});
        if (node == nodes.end() || node->second->targetOrdinal != target ||
            uint64_t{node->second->firstEdge} + node->second->edgeCount >
                schema.resolvedCrossAutomaticEdges.size())
          return false;
        for (uint32_t ordinal = 0; ordinal != node->second->edgeCount;
             ++ordinal) {
          const ResolvedCrossAutomaticEdge &edge =
              schema.resolvedCrossAutomaticEdges[node->second->firstEdge +
                                                 ordinal];
          auto name =
              binNames.find({profile.type, profile.configuration, edge.bin});
          const bool finalTarget = target + 1 == targetCount;
          if (name == binNames.end() || edge.node != nodeID ||
              (finalTarget != (edge.child == 0)))
            return false;
          labels[name->second].emplace_back(profileIndex, edge.child);
        }
      }
      std::map<State, uint64_t> multiplicities;
      for (auto &[name, next] : labels) {
        (void)name;
        std::sort(next.begin(), next.end());
        next.erase(std::unique(next.begin(), next.end()), next.end());
        uint64_t &multiplicity = multiplicities[next];
        if (multiplicity == UINT64_MAX)
          return false;
        ++multiplicity;
      }
      for (const auto &[next, multiplicity] : multiplicities) {
        FunctionalMagnitude contribution;
        if (!multiplyFunctionalMagnitudes(
                prefixes, FunctionalMagnitude{multiplicity}, contribution))
          return false;
        FunctionalMagnitude &count = successors[next];
        count = addFunctionalMagnitudes(count, contribution);
      }
    }
    states = std::move(successors);
  }
  for (const auto &[state, count] : states) {
    (void)state;
    result = addFunctionalMagnitudes(result, count);
  }
  return true;
}

FunctionalMagnitude
coverage::subtractFunctionalMagnitudes(const FunctionalMagnitude &left,
                                       const FunctionalMagnitude &right) {
  FunctionalMagnitude result = left;
  uint64_t borrow = 0;
  for (size_t index = 0; index != result.size(); ++index) {
    uint64_t subtrahend = index < right.size() ? right[index] : 0;
    uint64_t withBorrow = subtrahend + borrow;
    uint64_t carry = withBorrow < subtrahend;
    uint64_t previous = result[index];
    result[index] -= withBorrow;
    borrow = carry | (previous < withBorrow);
  }
  normalizeFunctionalMagnitude(result);
  return result;
}

FunctionalMagnitude
coverage::divideFunctionalMagnitude(const FunctionalMagnitude &value,
                                    uint32_t divisor, uint32_t &remainder) {
  FunctionalMagnitude quotient(value.size());
  uint64_t carried = 0;
  for (size_t reverse = value.size(); reverse != 0; --reverse) {
    size_t index = reverse - 1;
    // Divide one 64-bit limb a bit at a time. This remains portable C++17 and
    // avoids a compiler-specific 128-bit integer in the runtime ABI library.
    uint64_t limbQuotient = 0;
    for (uint32_t bit = 64; bit != 0; --bit) {
      carried = (carried << 1) | ((value[index] >> (bit - 1)) & 1);
      if (carried >= divisor) {
        carried -= divisor;
        limbQuotient |= uint64_t{1} << (bit - 1);
      }
    }
    quotient[index] = limbQuotient;
  }
  normalizeFunctionalMagnitude(quotient);
  remainder = static_cast<uint32_t>(carried);
  return quotient;
}

std::string coverage::functionalMagnitudeDecimal(FunctionalMagnitude value) {
  if (value.empty())
    return "0";
  std::string digits;
  while (!value.empty()) {
    uint32_t remainder = 0;
    value = divideFunctionalMagnitude(value, 10, remainder);
    digits.push_back(static_cast<char>('0' + remainder));
  }
  std::reverse(digits.begin(), digits.end());
  return digits;
}

/// Enumerate the canonical union of signed-biased integral shapes.  Prefix
/// blocks make the cardinality check exact before any individual values are
/// materialized, including for overlapping wildcard cubes.
talos_rt_status coverage::enumerateIntegralShapeUnion(
    const std::vector<IntegralCoverageShape> &shapes, uint32_t bitWidth,
    uint64_t maxValues, std::vector<FunctionalMagnitude> &values) {
  struct Block {
    FunctionalMagnitude prefix;
    int64_t remainingBit = -1;
  };
  struct Frame {
    FunctionalMagnitude prefix;
    int64_t remainingBit = -1;
    std::vector<size_t> candidates;
  };

  values.clear();
  if (shapes.empty())
    return TALOS_RT_OK;
  const uint64_t limit = talos::coverage::ParseLimits{}.maxRecords;
  const uint32_t limbCount = functionalLimbCount(bitWidth);
  Frame root;
  root.prefix.resize(limbCount);
  root.remainingBit = static_cast<int64_t>(bitWidth) - 1;
  root.candidates.resize(shapes.size());
  std::iota(root.candidates.begin(), root.candidates.end(), size_t{0});

  std::vector<Block> blocks;
  std::vector<Frame> search;
  search.push_back(std::move(root));
  FunctionalMagnitude cardinality;
  uint64_t visited = 0;
  while (!search.empty()) {
    if (visited++ == limit)
      return TALOS_RT_OUT_OF_RESOURCES;
    Frame frame = std::move(search.back());
    search.pop_back();
    std::vector<size_t> intersecting;
    intersecting.reserve(frame.candidates.size());
    bool contained = false;
    for (size_t index : frame.candidates) {
      const IntegralCoverageShape &shape = shapes[index];
      if (!coverageShapeIntersectsPrefix(shape, frame.prefix,
                                         frame.remainingBit, bitWidth))
        continue;
      if (coverageShapeContainsPrefix(shape, frame.prefix, frame.remainingBit,
                                      bitWidth)) {
        contained = true;
        break;
      }
      intersecting.push_back(index);
    }
    if (!contained && intersecting.empty())
      continue;
    if (contained || frame.remainingBit < 0) {
      FunctionalMagnitude blockCardinality =
          frame.remainingBit < 0
              ? FunctionalMagnitude{1}
              : functionalPowerOfTwoMagnitude(
                    static_cast<uint32_t>(frame.remainingBit) + 1);
      cardinality = addFunctionalMagnitudes(cardinality, blockCardinality);
      if (!functionalMagnitudeFitsU32(cardinality) ||
          functionalMagnitudeAsU32(cardinality) > maxValues ||
          blocks.size() == limit)
        return TALOS_RT_OUT_OF_RESOURCES;
      blocks.push_back({std::move(frame.prefix), frame.remainingBit});
      continue;
    }
    if (search.size() > limit - 2)
      return TALOS_RT_OUT_OF_RESOURCES;
    Frame one{frame.prefix, frame.remainingBit - 1, intersecting};
    setCubeBit(one.prefix, static_cast<uint32_t>(frame.remainingBit), true);
    search.push_back(std::move(one));
    search.push_back({std::move(frame.prefix), frame.remainingBit - 1,
                      std::move(intersecting)});
  }

  values.reserve(functionalMagnitudeAsU32(cardinality));
  for (const Block &block : blocks) {
    FunctionalMagnitude blockCardinality =
        block.remainingBit < 0
            ? FunctionalMagnitude{1}
            : functionalPowerOfTwoMagnitude(
                  static_cast<uint32_t>(block.remainingBit) + 1);
    const uint32_t count = functionalMagnitudeAsU32(blockCardinality);
    for (uint32_t offset = 0; offset != count; ++offset) {
      FunctionalMagnitude value =
          addFunctionalMagnitudes(block.prefix, FunctionalMagnitude{offset});
      value.resize(limbCount);
      values.push_back(std::move(value));
    }
  }
  return TALOS_RT_OK;
}

bool coverage::advanceStateCoverageEndpoint(std::vector<uint64_t> &endpoint,
                                            bool increment) {
  for (size_t reverse = endpoint.size(); reverse != 0; --reverse) {
    uint64_t &limb = endpoint[reverse - 1];
    if (increment ? ++limb != 0 : limb-- != 0)
      return true;
  }
  return false;
}

namespace {

template <typename Real>
bool makeRealStateCoverageInterval(
    const talos::coverage::ResolvedFunctionalValueAtom &atom,
    StateCoverageInterval &interval) {
  using namespace talos::coverage;
  double sourceLow, sourceHigh;
  std::memcpy(&sourceLow, &atom.realLowBits, sizeof(sourceLow));
  std::memcpy(&sourceHigh, &atom.realHighBits, sizeof(sourceHigh));
  bool lowerUnbounded = atom.flags & FunctionalValueAtomLowerUnbounded;
  bool upperUnbounded = atom.flags & FunctionalValueAtomUpperUnbounded;
  Real low = lowerUnbounded ? -std::numeric_limits<Real>::infinity()
                            : static_cast<Real>(sourceLow);
  Real high = upperUnbounded ? std::numeric_limits<Real>::infinity()
                             : static_cast<Real>(sourceHigh);
  if (std::isnan(low) || std::isnan(high))
    return false;
  if (!lowerUnbounded &&
      (low < sourceLow ||
       (low == sourceLow && !(atom.flags & FunctionalValueAtomLowerInclusive))))
    low = std::nextafter(low, std::numeric_limits<Real>::infinity());
  if (!upperUnbounded && (high > sourceHigh ||
                          (high == sourceHigh &&
                           !(atom.flags & FunctionalValueAtomUpperInclusive))))
    high = std::nextafter(high, -std::numeric_limits<Real>::infinity());
  interval.empty = low > high;
  auto rank = [](Real value) -> uint64_t {
    using Bits = std::conditional_t<sizeof(Real) == sizeof(uint32_t), uint32_t,
                                    uint64_t>;
    Bits bits;
    std::memcpy(&bits, &value, sizeof(bits));
    constexpr Bits sign = Bits{1} << (sizeof(Bits) * 8 - 1);
    // Collapse -0 and +0 into one rank. Adjacent representable values then
    // have adjacent ranks, including at zero and at the infinity boundaries.
    return bits & sign ? static_cast<Bits>(~bits)
                       : static_cast<Bits>((bits | sign) - 1);
  };
  interval.low = {rank(low)};
  interval.high = {rank(high)};
  return true;
}

} // namespace

bool coverage::makeStateCoverageInterval(
    const talos::coverage::Database &schema,
    const talos::coverage::ResolvedFunctionalValueSet &set,
    const talos::coverage::ResolvedFunctionalValueAtom &atom, bool shortReal,
    StateCoverageInterval &interval) {
  using namespace talos::coverage;
  if (set.kind == FunctionalValueSetKind::Real)
    return shortReal ? makeRealStateCoverageInterval<float>(atom, interval)
                     : makeRealStateCoverageInterval<double>(atom, interval);
  IntegralCoverageShape shape;
  if (!makeIntegralCoverageShape(schema, atom, set.bitWidth, set.signedness,
                                 shape))
    return false;
  if (shape.interval) {
    interval.low.assign(shape.low.rbegin(), shape.low.rend());
    interval.high.assign(shape.high.rbegin(), shape.high.rend());
    if (!(atom.flags & FunctionalValueAtomLowerInclusive) &&
        !advanceStateCoverageEndpoint(interval.low, true))
      interval.empty = true;
    if (!(atom.flags & FunctionalValueAtomUpperInclusive) &&
        !advanceStateCoverageEndpoint(interval.high, false))
      interval.empty = true;
  } else {
    // A prefix cube is one interval. Other cubes retain symbolic subtraction.
    bool fixed = false;
    for (size_t ordinal = 0; ordinal != shape.wildcard.size(); ++ordinal) {
      uint64_t wildcard = shape.wildcard[ordinal];
      uint64_t valid = ordinal + 1 == shape.wildcard.size() && set.bitWidth % 64
                           ? lowBitsMask(set.bitWidth % 64)
                           : UINT64_MAX;
      if ((fixed && wildcard) || (wildcard & (wildcard + 1)))
        return false;
      fixed |= wildcard != valid;
    }
    interval.low.assign(shape.value.rbegin(), shape.value.rend());
    interval.high = interval.low;
    for (size_t ordinal = 0; ordinal != shape.wildcard.size(); ++ordinal)
      interval.high[shape.wildcard.size() - ordinal - 1] |=
          shape.wildcard[ordinal];
  }
  interval.empty |= interval.high < interval.low;
  return true;
}

void coverage::mergeStateCoverageIntervals(
    std::vector<StateCoverageInterval> &intervals) {
  talos::coverage::detail::sortByKey(
      intervals.begin(), intervals.end(),
      [](const auto &interval) -> const auto & { return interval.low; });
  std::vector<StateCoverageInterval> merged;
  merged.reserve(intervals.size());
  for (auto &interval : intervals) {
    if (interval.empty)
      continue;
    bool adjacent = false;
    if (!merged.empty()) {
      adjacent = interval.low <= merged.back().high;
      if (!adjacent) {
        auto successor = merged.back().high;
        adjacent = advanceStateCoverageEndpoint(successor, true) &&
                   interval.low <= successor;
      }
    }
    if (adjacent) {
      if (merged.back().high < interval.high)
        merged.back().high = std::move(interval.high);
    } else
      merged.push_back(std::move(interval));
  }
  intervals = std::move(merged);
}
