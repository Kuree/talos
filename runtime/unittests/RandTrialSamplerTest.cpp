#include "../lib/RandTrialSampler.h"

#include "gtest/gtest.h"

#include <cmath>
#include <map>
#include <random>

using talos::random::BooleanCircuit;
using talos::random::PlanOpcode;
using talos::runtime::SplitTrialSampler;
using talos::runtime::TrialSampler;
using ID = BooleanCircuit::ID;
using Word = std::vector<ID>;

namespace {

/// Relations over few inputs, each compared with all of its solutions.
class RandTrialSamplerTest : public ::testing::Test {
protected:
  Word field(unsigned width) {
    Word result;
    for (unsigned bit = 0; bit != width; ++bit) {
      inputs.push_back(
          circuit.input(PlanOpcode::RandomBit, 0, uint32_t(inputs.size())));
      result.push_back(inputs.back());
    }
    return result;
  }

  static Word constant(uint64_t value, size_t width) {
    Word result(width);
    for (size_t bit = 0; bit != width; ++bit)
      result[bit] = (value >> bit) & 1;
    return result;
  }

  Word add(const Word &a, const Word &b, size_t width) {
    Word result;
    ID carry = 0;
    for (size_t bit = 0; bit != width; ++bit) {
      ID x = bit < a.size() ? a[bit] : 0, y = bit < b.size() ? b[bit] : 0;
      ID half = circuit.exclusiveOr(x, y);
      // Like the compiler, without a common gate for a ^ b and a ~^ b.
      ID same = circuit.conjunction(circuit.conjunction(x, y ^ 1) ^ 1,
                                    circuit.conjunction(x ^ 1, y) ^ 1);
      ID differ = circuit.conjunction(circuit.conjunction(x, y) ^ 1,
                                      circuit.conjunction(x ^ 1, y ^ 1) ^ 1);
      result.push_back(
          circuit.disjunction(circuit.conjunction(carry, same),
                              circuit.conjunction(carry ^ 1, differ)));
      carry = circuit.disjunction(circuit.conjunction(x, y),
                                  circuit.conjunction(half, carry));
    }
    return result;
  }

  Word multiply(const Word &a, const Word &b, size_t width) {
    Word result(width, 0);
    for (size_t shift = 0; shift != b.size(); ++shift) {
      Word row(shift, 0);
      for (ID bit : a)
        row.push_back(circuit.conjunction(bit, b[shift]));
      result = add(result, row, width);
    }
    return result;
  }

  ID equal(const Word &a, const Word &b) {
    ID result = 1;
    for (size_t bit = 0; bit != a.size(); ++bit)
      result =
          circuit.conjunction(result, circuit.exclusiveOr(a[bit], b[bit]) ^ 1);
    return result;
  }

  ID below(const Word &a, uint64_t bound) {
    ID result = 0;
    for (size_t bit = 0; bit != a.size(); ++bit)
      result = (bound >> bit) & 1 ? circuit.disjunction(a[bit] ^ 1, result)
                                  : circuit.conjunction(a[bit] ^ 1, result);
    return result;
  }

  bool holds(ID root, uint64_t assignment) {
    std::vector<bool> values(circuit.getNodes().size(), false);
    auto value = [&](ID id) { return values[id / 2] != bool(id & 1); };
    for (size_t node = 1; node != values.size(); ++node) {
      const auto &plan = circuit.getNodes()[node];
      values[node] = plan.opcode == PlanOpcode::RandomBit
                         ? (assignment >> plan.b) & 1
                         : value(plan.a) && value(plan.b);
    }
    return value(root);
  }

  /// Every solution of `root` appears, nothing else does, and the counts fit a
  /// uniform choice: chi square lies within five deviations of its mean.
  void expectUniform(ID root) {
    TrialSampler sampler(circuit, inputs, root);
    expectUniform(root, sampler);
    SplitTrialSampler split(circuit, inputs.size(), root);
    expectUniform(root, split);
  }

  template <typename Sampler> void expectUniform(ID root, Sampler &sampler) {
    std::map<uint64_t, size_t> counts;
    for (uint64_t value = 0; value != uint64_t{1} << inputs.size(); ++value)
      if (holds(root, value))
        counts[value] = 0;
    ASSERT_GT(counts.size(), 1u);
    size_t solutions = counts.size(), draws = 200 * solutions;
    std::mt19937_64 random(1);
    for (uint64_t draw = 0; draw != draws; ++draw) {
      uint64_t budget = 1 << 24;
      auto solution =
          sampler.sample({random(), random(), random(), random()}, budget);
      ASSERT_TRUE(solution);
      uint64_t value = 0;
      for (size_t input = 0; input != inputs.size(); ++input)
        value |= uint64_t((*solution)[input]) << input;
      auto found = counts.find(value);
      ASSERT_NE(found, counts.end()) << value;
      ++found->second;
    }
    double square = 0, expected = double(draws) / solutions;
    for (auto [value, count] : counts)
      square += (count - expected) * (count - expected) / expected;
    double freedom = double(solutions - 1);
    EXPECT_LT(std::abs(square - freedom), 5 * std::sqrt(2 * freedom))
        << solutions << " solutions";
  }

  BooleanCircuit circuit;
  Word inputs;
};

TEST_F(RandTrialSamplerTest, BoundedProduct) {
  Word a = field(5), b = field(5);
  expectUniform(below(multiply(a, b, 10), 37));
}

TEST_F(RandTrialSamplerTest, SumDefinesInputs) {
  Word a = field(4), b = field(4), c = field(4);
  expectUniform(equal(add(add(a, b, 6), c, 6), constant(17, 6)));
}

TEST_F(RandTrialSamplerTest, DefinitionsDependOnEachOther) {
  Word a = field(4), b = field(4), c = field(4);
  expectUniform(circuit.conjunction(
      equal(add(a, b, 4), c),
      circuit.conjunction(equal(add(b, c, 4), constant(5, 4)), below(a, 13))));
}

TEST_F(RandTrialSamplerTest, JoinedGroups) {
  Word a = field(3), b = field(3), c = field(3), d = field(3);
  Word difference;
  for (unsigned bit = 0; bit != 3; ++bit)
    difference.push_back(circuit.exclusiveOr(c[bit], d[bit]));
  ID root = circuit.conjunction(equal(add(a, c, 4), constant(6, 4)),
                                below(multiply(b, d, 6), 9));
  // Joins a and c with b and d, and rarely fails.
  expectUniform(
      circuit.conjunction(root, equal(difference, constant(5, 3)) ^ 1));
}

TEST_F(RandTrialSamplerTest, SharedProductAndMask) {
  Word a = field(5), b = field(5);
  Word mask;
  for (unsigned bit = 0; bit != 5; ++bit)
    mask.push_back(circuit.conjunction(a[bit], b[bit]));
  expectUniform(circuit.conjunction(below(multiply(a, b, 10), 200),
                                    equal(mask, constant(6, 5))));
}

TEST_F(RandTrialSamplerTest, SumOfWideFields) {
  // Only one assignment in 2^48 satisfies this, but the sum defines c.
  Word a = field(48), b = field(48), c = field(48);
  ID root = equal(add(add(a, b, 48), c, 48), constant(12345, 48));
  TrialSampler sampler(circuit, inputs, root);
  uint64_t budget = 1 << 16;
  auto solution = sampler.sample({1, 2, 3, 4}, budget);
  ASSERT_TRUE(solution);
  uint64_t sum = 0;
  for (size_t input = 0; input != inputs.size(); ++input)
    sum += uint64_t((*solution)[input]) << (input % 48);
  EXPECT_EQ(sum % (uint64_t{1} << 48), 12345u);
}

TEST_F(RandTrialSamplerTest, KnownProduct) {
  for (uint64_t value : {0, 5, 12, 32}) {
    SCOPED_TRACE(value);
    circuit = BooleanCircuit();
    inputs.clear();
    Word a = field(6), b = field(6);
    expectUniform(equal(multiply(a, b, 6), constant(value, 6)));
  }
}

TEST_F(RandTrialSamplerTest, KnownProductAndBound) {
  Word a = field(6), b = field(6);
  expectUniform(
      circuit.conjunction(equal(multiply(a, b, 6), constant(8, 6)),
                          circuit.conjunction(below(a, 40), below(b, 50))));
}

TEST_F(RandTrialSamplerTest, WideKnownProduct) {
  // One assignment in 2^32 satisfies this.
  Word a = field(32), b = field(32);
  SplitTrialSampler sampler(circuit, inputs.size(),
                            equal(multiply(a, b, 32), constant(3u << 20, 32)));
  unsigned odd = 0;
  for (uint64_t draw = 0; draw != 200; ++draw) {
    uint64_t budget = 1 << 24;
    auto solution = sampler.sample({draw, 2, 3, 4}, budget);
    ASSERT_TRUE(solution);
    uint64_t x = 0, y = 0;
    for (size_t bit = 0; bit != 32; ++bit) {
      x |= uint64_t((*solution)[bit]) << bit;
      y |= uint64_t((*solution)[bit + 32]) << bit;
    }
    EXPECT_EQ(uint32_t(x * y), 3u << 20);
    odd += x & 1;
  }
  // A factor has between 0 and 20 trailing zeros, each number equally often.
  EXPECT_GT(odd, 0u);
  EXPECT_LT(odd, 40u);
}

/// Each value of the first field is equally likely, whatever number of values
/// of the second go with it, as for `solve first before second`.
TEST_F(RandTrialSamplerTest, Projection) {
  // Few values satisfy the first relation, each with few completions, and most
  // satisfy the second, with many.
  for (bool dense : {false, true}) {
    SCOPED_TRACE(dense);
    circuit = BooleanCircuit();
    inputs.clear();
    Word a = field(9), b = field(6);
    ID small = below(multiply(a, b, 15), 40);
    ID root = dense ? small ^ 1 : circuit.conjunction(small, below(b, 2) ^ 1);
    auto holds = [&](uint64_t x, uint64_t y) {
      return dense ? x * y >= 40 : x * y < 40 && y > 1;
    };
    std::vector<uint64_t> completed(512);
    size_t values = 0;
    for (uint64_t x = 0; x != completed.size(); ++x) {
      for (uint64_t y = 0; y != 64; ++y)
        completed[x] += holds(x, y);
      values += completed[x] != 0;
    }
    std::vector<bool> kept(15, false);
    std::fill(kept.begin(), kept.begin() + 9, true);
    auto valueOf = [](const std::vector<bool> &solution) {
      uint64_t value = 0;
      for (size_t bit = 0; bit != 9; ++bit)
        value |= uint64_t(solution[bit]) << bit;
      return value;
    };
    talos::runtime::RelationTrials trials(circuit, inputs, root);
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, 7, 1);
    std::vector<uint64_t> seen(completed.size());
    size_t draws = values * 100;
    for (size_t draw = 0; draw != draws; ++draw) {
      auto solution = talos::runtime::sampleProjection(
          trials, kept, uint64_t{1} << 24,
          [&](const std::vector<bool> &value) {
            return std::optional(
                talos::runtime::ModelCount(completed[valueOf(value)]));
          },
          state);
      ASSERT_TRUE(solution);
      ++seen[valueOf(*solution)];
    }
    double square = 0;
    for (size_t x = 0; x != completed.size(); ++x) {
      if (completed[x])
        square += (seen[x] - 100.0) * (seen[x] - 100.0) / 100.0;
      else
        EXPECT_EQ(seen[x], 0u) << x;
    }
    double freedom = values - 1;
    EXPECT_LT(square, freedom + 5 * std::sqrt(2 * freedom));
  }
}

TEST_F(RandTrialSamplerTest, FreeInputs) {
  Word a = field(2), b = field(3);
  expectUniform(circuit.exclusiveOr(a[0], b[1]));
}

TEST_F(RandTrialSamplerTest, NoSolution) {
  Word a = field(4), b = field(4);
  // A square is never 2 modulo 4.
  Word square = multiply(a, a, 4);
  ID root = circuit.conjunction(square[1], square[0] ^ 1);
  root = circuit.conjunction(root, below(b, 9));
  TrialSampler sampler(circuit, inputs, root);
  uint64_t budget = 1 << 20;
  EXPECT_FALSE(sampler.sample({1, 2, 3, 4}, budget));
  TrialSampler never(circuit, inputs, 0);
  EXPECT_FALSE(never.sample({1, 2, 3, 4}, budget));
}

} // namespace
