#include "../lib/RuntimeInternal.h"
#include "talos/Runtime/Runtime.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <cstdint>
#include <vector>

#include "RandomSamplerTestSupport.h"

namespace {

void append16(std::vector<uint8_t> &bytes, uint16_t value) {
  bytes.push_back(static_cast<uint8_t>(value));
  bytes.push_back(static_cast<uint8_t>(value >> 8));
}

void append32(std::vector<uint8_t> &bytes, uint32_t value) {
  for (unsigned index = 0; index != 4; ++index)
    bytes.push_back(static_cast<uint8_t>(value >> (index * 8)));
}

void append64(std::vector<uint8_t> &bytes, uint64_t value) {
  for (unsigned index = 0; index != 8; ++index)
    bytes.push_back(static_cast<uint8_t>(value >> (index * 8)));
}

struct EncodedInstruction {
  uint8_t opcode;
  uint8_t width;
  uint8_t flags = 0;
  uint32_t operand = 0;
  uint64_t immediate = 0;
};

struct EncodedSolveBeforeEdge {
  uint64_t beforeMask;
  uint64_t afterMask;
  uint32_t constraintBlock = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
  bool functionPriority = false;
  uint32_t origin = 0;
};

struct EncodedDistRange {
  uint32_t group;
  uint32_t constraintBlock;
  uint32_t targetOffset;
  uint16_t width;
  uint64_t lower;
  uint64_t cardinality;
  uint64_t coefficient;
  uint32_t weightCapture;
  uint32_t flags = 0;
  uint16_t softPriority = 0;
};

struct EncodedDomainPattern {
  uint32_t group;
  uint32_t targetOffset;
  uint16_t width;
  uint64_t mask;
  uint64_t value;
};

struct EncodedPriorityInput {
  uint32_t instruction;
  uint64_t references;
  uint64_t arguments = 0;
  uint32_t maskCapture = 0;
};

std::vector<uint8_t>
program(uint32_t width, uint32_t captures,
        std::initializer_list<EncodedInstruction> instructions,
        bool hasSoft = false,
        std::initializer_list<EncodedSolveBeforeEdge> solveEdges = {},
        std::initializer_list<EncodedDistRange> distRanges = {},
        std::initializer_list<EncodedDomainPattern> domainPatterns = {},
        std::initializer_list<EncodedPriorityInput> priorityInputs = {}) {
  std::vector<uint8_t> bytes;
  append32(bytes, TALOS_RT_RANDOM_PROGRAM_MAGIC);
  append16(bytes, TALOS_RT_RANDOM_PROGRAM_VERSION);
  append16(bytes, TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE);
  append32(bytes, width);
  append32(bytes, static_cast<uint32_t>(instructions.size()));
  append32(bytes, captures);
  uint32_t flags = hasSoft ? TALOS_RT_RANDOM_PROGRAM_HAS_SOFT : 0;
  if (solveEdges.size() != 0)
    flags |= TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE;
  if (distRanges.size() != 0)
    flags |= TALOS_RT_RANDOM_PROGRAM_HAS_DIST;
  if (domainPatterns.size() != 0)
    flags |= TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS;
  for (const auto &edge : solveEdges)
    if (edge.functionPriority)
      flags |= TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
               TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  if (priorityInputs.size() != 0)
    flags |= TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
             TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
             TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  for (const auto &input : priorityInputs)
    if (input.maskCapture)
      flags |= TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS;
  for (const auto &range : distRanges)
    if (range.flags & TALOS_RT_RANDOM_DIST_RAW_WEIGHT)
      flags |= TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED;
  for (const auto &edge : solveEdges)
    if (edge.origin)
      flags |= TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_EDGE_ORIGINS;
  append32(bytes, flags);
  for (const EncodedInstruction &instruction : instructions) {
    bytes.push_back(instruction.opcode);
    bytes.push_back(instruction.width);
    bytes.push_back(instruction.flags);
    bytes.push_back(0);
    append32(bytes, instruction.operand);
    append64(bytes, instruction.immediate);
  }
  if (flags & TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE) {
    append32(bytes, static_cast<uint32_t>(solveEdges.size()));
    for (const EncodedSolveBeforeEdge &edge : solveEdges) {
      append64(bytes, edge.beforeMask);
      append64(bytes, edge.afterMask);
      append32(bytes, edge.constraintBlock);
      append32(bytes,
               (edge.functionPriority
                    ? TALOS_RT_RANDOM_SOLVE_EDGE_FUNCTION_PRIORITY
                    : 0u) |
                   (edge.origin << TALOS_RT_RANDOM_SOLVE_EDGE_ORIGIN_SHIFT));
    }
  }
  if (flags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY) {
    append32(bytes, static_cast<uint32_t>(priorityInputs.size()));
    for (const auto &input : priorityInputs) {
      append32(bytes, input.instruction);
      append32(bytes, input.maskCapture);
      append64(bytes, input.references);
      append64(bytes, input.arguments);
    }
  }
  if (distRanges.size() != 0) {
    uint32_t groupCount = 0;
    for (const EncodedDistRange &range : distRanges)
      groupCount = std::max(groupCount, range.group + 1);
    append32(bytes, groupCount);
    append32(bytes, static_cast<uint32_t>(distRanges.size()));
    for (const EncodedDistRange &range : distRanges) {
      append32(bytes, range.group);
      append32(bytes, range.constraintBlock);
      append32(bytes, range.targetOffset);
      append16(bytes, range.width);
      append16(bytes, range.softPriority);
      append64(bytes, range.lower);
      append64(bytes, range.cardinality);
      append64(bytes, range.coefficient);
      append32(bytes, range.weightCapture);
      append32(bytes, range.flags);
    }
  }
  if (domainPatterns.size() != 0) {
    uint32_t groupCount = 0;
    for (const EncodedDomainPattern &pattern : domainPatterns)
      groupCount = std::max(groupCount, pattern.group + 1);
    append32(bytes, groupCount);
    append32(bytes, static_cast<uint32_t>(domainPatterns.size()));
    for (const EncodedDomainPattern &pattern : domainPatterns) {
      append32(bytes, pattern.group);
      append32(bytes, pattern.targetOffset);
      append16(bytes, pattern.width);
      append16(bytes, 0);
      append32(bytes, 0);
      append64(bytes, pattern.mask);
      append64(bytes, pattern.value);
    }
  }
  appendTestSamplerPlan(bytes);
  return bytes;
}

class RandSolveTest : public testing::Test {
protected:
  void SetUp() override {
    ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
  }

  void TearDown() override {
    if (context)
      talos_rt_v1_context_destroy(context);
  }

  talos_rt_context *context = nullptr;
};

TEST_F(RandSolveTest, SolvesHardConstraintWithDynamicCapture) {
  std::vector<uint8_t> bytes =
      program(4, 1,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 4, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  uint64_t capture = 7;
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 16,
                                     &capture, 1, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 7u);
}

TEST_F(RandSolveTest, ExecutesConcatenationAndReplicationEncoding) {
  // The compiler encodes {x, 2'b01} as an unsigned widen/shift/or sequence
  // and {2{x}} as multiplication by the non-overlapping placement mask 5.
  // Exercise those exact residual-program shapes end to end.
  std::vector<uint8_t> bytes =
      program(10, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4, 0, 2},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 0},
               {TALOS_RT_RANDOM_CAST_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 2},
               {TALOS_RT_RANDOM_SHIFT_LEFT_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_BIT_OR_V1, 4},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4, 0, 6},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 5},
               {TALOS_RT_RANDOM_MUL_V1, 4},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0,
                                     1024, nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  uint64_t x = assignment & 3;
  EXPECT_EQ((assignment >> 2) & 15, (x << 2) | 1);
  EXPECT_EQ((assignment >> 6) & 15, x * 5);
}

TEST_F(RandSolveTest, TraversesSparseFiniteDomainInsteadOfUnderlyingBits) {
  std::vector<uint8_t> bytes = program(
      32, 0,
      {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 32, 0, 0, UINT32_C(0xdeadbeef)},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1}},
      false, {}, {},
      {{0, 0, 32, UINT32_MAX, 7},
       {0, 0, 32, UINT32_MAX, UINT32_C(0xdeadbeef)},
       {0, 0, 32, UINT32_MAX, UINT32_C(0xf00d)}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 7, 3,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, UINT32_C(0xdeadbeef));
}

TEST_F(RandSolveTest, MaterializesTaggedUnionPatternDomain) {
  // Six packed bits contain a four-bit payload and a two-bit tag. Arm zero has
  // a two-bit payload, arm one a four-bit payload, and arm two is void.
  std::vector<uint8_t> bytes =
      program(6, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {}, {},
              {{0, 0, 6, UINT64_C(0x3c), 0},
               {0, 0, 6, UINT64_C(0x30), UINT64_C(0x10)},
               {0, 0, 6, UINT64_C(0x3f), UINT64_C(0x20)}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 63, 1,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  bool arm0 = (assignment & UINT64_C(0x3c)) == 0;
  bool arm1 = (assignment & UINT64_C(0x30)) == UINT64_C(0x10);
  bool arm2 = (assignment & UINT64_C(0x3f)) == UINT64_C(0x20);
  EXPECT_TRUE(arm0 || arm1 || arm2);
}

TEST_F(RandSolveTest, TraversesCartesianProductOfFiniteSubdomains) {
  // Two disjoint two-bit enum subfields and one ordinary bit form an
  // eight-element semantic domain. Exercise the complete mixed-radix walk,
  // including the final assignment in that domain.
  std::vector<uint8_t> bytes = program(
      5, 0,
      {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 5},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 5, 0, 0, 30},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1}},
      false, {}, {},
      {{0, 0, 2, 3, 1}, {0, 0, 2, 3, 2}, {1, 2, 2, 3, 0}, {1, 2, 2, 3, 3}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 8,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 30u);
}

TEST_F(RandSolveTest, ReportsSolveOrderCycleOnlyAmongActiveBlocks) {
  // IEEE 1800-2023 18.9: blocks 0 (x before y) and 1 (y before x) only form
  // a cycle while both are enabled. With block 1 disabled the ordering is
  // legal; with both enabled randomize() fails and records an error.
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {{0b01, 0b10, 0}, {0b10, 0b01, 1}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 7, 11);
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 3, 0b10, 4, state.state,
                state.increment, nullptr, 0, &assignment, &success, &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 3, 0, 4, state.state,
                state.increment, nullptr, 0, &assignment, &success, &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveTest, SamplesDistAcrossSparseFiniteDomain) {
  // The first dist range contains the two legal values 1 and 4, despite
  // spanning five underlying encodings. A per-range weight of six therefore
  // gives each value the same mass as the singleton value 9 with weight three.
  std::vector<uint8_t> bytes =
      program(4, 2,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 4, 0, 5, 1, 0},
               {0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 4, 9, 1, 2, 1}},
              {{0, 0, 4, 15, 1}, {0, 0, 4, 15, 4}, {0, 0, 4, 15, 9}});
  uint64_t captures[] = {6, 3};
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 313, 41);
  unsigned counts[3] = {};
  for (unsigned iteration = 0; iteration != 6000; ++iteration) {
    uint64_t assignment = 0;
    uint64_t nextState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 15, 0, 3, state.state,
                  state.increment, captures, 2, &assignment, &success,
                  &nextState),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    if (assignment == 1)
      ++counts[0];
    else if (assignment == 4)
      ++counts[1];
    else if (assignment == 9)
      ++counts[2];
    else
      FAIL() << "out-of-domain assignment " << assignment;
    state.state = nextState;
  }
  for (unsigned count : counts) {
    EXPECT_GT(count, 1800u);
    EXPECT_LT(count, 2200u);
  }
}

TEST_F(RandSolveTest, AllowsInvalidFixedDomainValueButRejectsPartialMutation) {
  std::vector<uint8_t> bytes =
      program(4, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {}, {}, {{0, 0, 4, 15, 1}, {0, 0, 4, 15, 9}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           4, 0, 0, 2, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 4u);
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           1, 3, 0, 2, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, RejectsMalformedFiniteDomainMetadata) {
  auto rejects = [&](std::vector<uint8_t> bytes) {
    uint64_t assignment = 0;
    uint32_t success = 0;
    EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0,
                                       4, nullptr, 0, &assignment, &success),
              TALOS_RT_INVALID_ARGUMENT);
  };
  auto truth = std::initializer_list<EncodedInstruction>{
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
      {TALOS_RT_RANDOM_END_HARD_V1, 1}};

  rejects(
      program(4, 0, truth, false, {}, {}, {{0, 0, 2, 3, 1}, {1, 1, 2, 3, 2}}));
  rejects(program(4, 0, truth, false, {}, {}, {{1, 0, 2, 3, 1}}));
  rejects(
      program(4, 0, truth, false, {}, {}, {{0, 0, 4, 8, 0}, {0, 0, 4, 4, 0}}));
  rejects(program(64, 0, truth, false, {}, {}, {{0, 0, 64, 0, 0}}));

  std::vector<uint8_t> truncated =
      program(4, 0, truth, false, {}, {}, {{0, 0, 4, 15, 1}});
  truncated.pop_back();
  rejects(std::move(truncated));
}

TEST_F(RandSolveTest, PreservesFixedWidthSignedArithmetic) {
  // In four signed bits, 7 + 1 wraps to -8. This checks that arithmetic is
  // truncated before the signed comparison rather than widened as host C++.
  std::vector<uint8_t> bytes =
      program(4, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 1},
               {TALOS_RT_RANDOM_ADD_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0},
               {TALOS_RT_RANDOM_LT_V1, 1, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 16,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 7u);
}

TEST_F(RandSolveTest, ResizesSignedOperandsBeforeEvaluation) {
  // Candidate one is true only when width-changing operators sign-extend their
  // inputs before evaluating, matching the compiler's SMT and MLIR paths.
  std::vector<uint8_t> bytes = program(
      1, 0,
      {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0},
       {TALOS_RT_RANDOM_SELECT_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 15},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1},
       {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
       {TALOS_RT_RANDOM_POS_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 15},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1},
       {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
       {TALOS_RT_RANDOM_NEG_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 1},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1},
       {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
       {TALOS_RT_RANDOM_BIT_NOT_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 3},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
       {TALOS_RT_RANDOM_MUL_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 2},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 2,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 1u);
}

TEST_F(RandSolveTest, EvaluatesDivisionShiftsAndPowerAtFixedWidth) {
  std::vector<uint8_t> bytes =
      program(1, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 13},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 3},
               {TALOS_RT_RANDOM_DIV_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 4},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 13},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 3},
               {TALOS_RT_RANDOM_MOD_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 9},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 2},
               {TALOS_RT_RANDOM_DIV_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 13},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 9},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 2},
               {TALOS_RT_RANDOM_MOD_V1, 4, TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 15},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 3},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 1},
               {TALOS_RT_RANDOM_SHIFT_LEFT_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 6},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 12},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 2},
               {TALOS_RT_RANDOM_SHIFT_RIGHT_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 3},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 8},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 2},
               {TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1, 4,
                TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 14},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 8},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 7},
               {TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1, 4,
                TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 15},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 3},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 3},
               {TALOS_RT_RANDOM_POWER_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 11},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0},
               {TALOS_RT_RANDOM_POWER_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 2,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 0u);
}

TEST_F(RandSolveTest, PrefersSoftSolution) {
  std::vector<uint8_t> bytes =
      program(4, 2,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 4, 0, 0},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 4, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1}},
              true);
  uint64_t captures[] = {3, 2};
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 3, 16,
                                     captures, 2, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 2u);
}

TEST_F(RandSolveTest, DropsUnsatisfiableSoftOnlyAfterCompleteSearch) {
  std::vector<uint8_t> bytes =
      program(4, 2,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 4, 0, 0},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 4, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1}},
              true);
  uint64_t captures[] = {3, 7};
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 4, 16,
                                     captures, 2, &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 0u);

  assignment = 99;
  success = 1;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 4, 4,
                                     captures, 2, &assignment, &success),
            TALOS_RT_OUT_OF_RESOURCES);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
}

// IEEE 1800-2023 18.6.1: 0 says that there is no solution, which a search that
// stops without one does not know.
TEST_F(RandSolveTest, UnfinishedSearchWithoutASolutionIsNoAnswer) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 3},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_NE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false);
  uint64_t state = 1;
  auto solve = [&](uint64_t start, uint64_t mutableMask, uint64_t attempts,
                   uint32_t &success) {
    uint64_t assignment = 0;
    success = 0;
    return talos_rt_v1_random_solve_modes_state(
        context, bytes.data(), bytes.size(), start, mutableMask, 0, attempts,
        state, 5, nullptr, 0, &assignment, &success, &state);
  };
  uint32_t success;
  EXPECT_EQ(solve(0, 3, 2, success), TALOS_RT_OUT_OF_RESOURCES);
  EXPECT_EQ(solve(0, 3, 4, success), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  // All values of the only bit that the call chooses.
  EXPECT_EQ(solve(0, 1, 2, success), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
}

// IEEE 1800-2023 18.5.9, 18.6.1: the assignments left without a soft
// constraint that cannot hold have the same probability, and a search that
// stops after it has found one of them does not report that there is none.
TEST_F(RandSolveTest, DiscardedSoftLeavesAUniformChoice) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
               {TALOS_RT_RANDOM_NE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1}},
              true);
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 9, 5);
  unsigned counts[4] = {};
  for (unsigned index = 0; index != 1200; ++index) {
    uint64_t assignment = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), index % 4, 3, 0, 4,
                  state.state, state.increment, nullptr, 0, &assignment,
                  &success, &state.state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ++counts[assignment];
  }
  EXPECT_EQ(counts[2], 0u);
  for (unsigned value : {0, 1, 3})
    EXPECT_NEAR(counts[value], 400, 80);

  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 3, 0, 2, state.state,
                state.increment, nullptr, 0, &assignment, &success,
                &state.state),
            TALOS_RT_OUT_OF_RESOURCES);
}

TEST_F(RandSolveTest, MaskedSolvePreservesFixedAssignmentBits) {
  std::vector<uint8_t> bytes =
      program(4, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 15},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_masked(context, bytes.data(), bytes.size(),
                                            10, 5, 4, nullptr, 0, &assignment,
                                            &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 15u);
  EXPECT_EQ(assignment & ~uint64_t{5}, uint64_t{10});
}

TEST_F(RandSolveTest, MaskedSoftSearchUsesMutableDomainSize) {
  std::vector<uint8_t> bytes =
      program(4, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1}},
              true);
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_masked(context, bytes.data(), bytes.size(),
                                            10, 1, 2, nullptr, 0, &assignment,
                                            &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 10u);
}

TEST_F(RandSolveTest, ConstraintModesDisableOnlySelectedBlocks) {
  std::vector<uint8_t> bytes =
      program(4, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 3},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 7},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 5},
               {TALOS_RT_RANDOM_NE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           5, UINT64_MAX, 0, 16, nullptr, 0,
                                           &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           5, UINT64_MAX, 1, 16, nullptr, 0,
                                           &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 7u);

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           5, UINT64_MAX, 2, 16, nullptr, 0,
                                           &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 3u);

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           5, UINT64_MAX, 3, 16, nullptr, 0,
                                           &assignment, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 6u);
}

TEST_F(RandSolveTest, SamplesResidualCandidatesByDistWeight) {
  std::vector<uint8_t> bytes =
      program(1, 2,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 1, 0, 1, 1, 0},
               {0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 1, 1, 1, 1, 1}});
  uint64_t captures[] = {1, 3};
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 123, 17);
  unsigned ones = 0;
  for (unsigned iteration = 0; iteration != 4096; ++iteration) {
    uint64_t assignment = 0;
    uint64_t nextState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 1, 0, 2, state.state,
                  state.increment, captures, 2, &assignment, &success,
                  &nextState),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ones += assignment == 1;
    state.state = nextState;
  }
  EXPECT_GT(ones, 2900u);
  EXPECT_LT(ones, 3250u);
}

TEST_F(RandSolveTest, DistTargetWeightIgnoresCompanionSolutionMultiplicity) {
  // x is bit 0 and y is bit 1. The hard constraint allows both y values when
  // x is zero, but only y=0 when x is one. Equal x weights must still produce
  // equal x probability rather than weighting each complete assignment.
  std::vector<uint8_t> bytes =
      program(2, 1,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0, 0},
               {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1, 0},
               {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_OR_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 1, 0, 2, 1, 0}});
  uint64_t capture = 1;
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 123, 17);
  unsigned ones = 0;
  for (unsigned iteration = 0; iteration != 4096; ++iteration) {
    uint64_t assignment = 0;
    uint64_t nextState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 4, state.state,
                  state.increment, &capture, 1, &assignment, &success,
                  &nextState),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ones += assignment & 1;
    state.state = nextState;
  }
  EXPECT_GT(ones, 1850u);
  EXPECT_LT(ones, 2250u);
}

TEST_F(RandSolveTest, OverlappingDistRangesAccumulatePerValueWeight) {
  std::vector<uint8_t> bytes =
      program(2, 1,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 2, 0, 3, 1, 0},
               {0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 2, 1, 3, 1, 0}});
  uint64_t capture = 1;
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 71, 29);
  unsigned middle = 0;
  for (unsigned iteration = 0; iteration != 4096; ++iteration) {
    uint64_t assignment = 0;
    uint64_t nextState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 4, state.state,
                  state.increment, &capture, 1, &assignment, &success,
                  &nextState),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    middle += assignment == 1 || assignment == 2;
    state.state = nextState;
  }
  EXPECT_GT(middle, 2550u);
  EXPECT_LT(middle, 2900u);
}

TEST_F(RandSolveTest, SignedDistRangesUseBiasedCoordinates) {
  std::vector<uint8_t> bytes =
      program(2, 2,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 2, 0, 2, 1, 0,
                TALOS_RT_RANDOM_DIST_TARGET_SIGNED},
               {0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 2, 2, 2, 1, 1,
                TALOS_RT_RANDOM_DIST_TARGET_SIGNED}});
  uint64_t captures[] = {3, 1};
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 91, 7);
  unsigned negative = 0;
  for (unsigned iteration = 0; iteration != 4096; ++iteration) {
    uint64_t assignment = 0;
    uint64_t nextState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 4, state.state,
                  state.increment, captures, 2, &assignment, &success,
                  &nextState),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    negative += (assignment & 2) != 0;
    state.state = nextState;
  }
  EXPECT_GT(negative, 2900u);
  EXPECT_LT(negative, 3250u);
}

TEST_F(RandSolveTest, DisabledConstraintDisablesItsDistGroup) {
  std::vector<uint8_t> bytes =
      program(1, 1,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {}, {{0, 0, 0, 1, 1, 1, 1, 0}});
  uint64_t capture = 1;
  uint64_t assignment = 1;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 1, 1, 2, &capture, 1, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 0u);
}

TEST_F(RandSolveTest, RejectsNegativeDynamicDistWeight) {
  std::vector<uint8_t> bytes =
      program(1, 1,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{0, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 1, 0, 2, 1, 0,
                TALOS_RT_RANDOM_DIST_WEIGHT_SIGNED}});
  uint64_t capture = UINT64_MAX;
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 9, 5);
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 1;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 1, 0, 2, state.state,
                state.increment, &capture, 1, &assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(nextState, state.state);
}

TEST_F(RandSolveTest, RejectsMalformedDistGroupInventory) {
  std::vector<uint8_t> bytes =
      program(1, 1,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1}},
              false, {},
              {{1, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0, 1, 0, 1, 1, 0}});
  uint64_t capture = 1;
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 9, 5);
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 1, 0, 2, state.state,
                state.increment, &capture, 1, &assignment, &success,
                &nextState),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, DisabledSoftConstraintAcceptsFirstHardSolution) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_GE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, 0}},
              true);
  uint64_t assignment = 0;
  uint32_t success = 0;

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           1, 3, 0, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 2u);

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           1, 3, 1, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 1u);
}

TEST_F(RandSolveTest, HonorsMultipleSoftConstraintPriorities) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 1}},
              true);
  uint64_t assignment = 0;
  uint32_t success = 0;

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 3, 0, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 2u);
}

TEST_F(RandSolveTest, GuardedSoftPredicatesAreVacuouslySatisfied) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_GE_V1, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_SELECT_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 2}},
              true);
  uint64_t assignment = 0;
  uint32_t success = 0;

  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 3, 0, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 2u);
}

TEST_F(RandSolveTest, DisableSoftUsesLiveConstraintMask) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, 0, 63},
               {TALOS_RT_RANDOM_LOGICAL_OR_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0}},
              true);
  for (uint64_t disabled : {UINT64_C(0), UINT64_C(1) << 63}) {
    uint64_t assignment = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(),
                                             bytes.size(), 2, 3, disabled, 4,
                                             nullptr, 0, &assignment, &success),
              TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
    EXPECT_EQ(assignment, disabled == 0 ? 2u : 1u);
  }
}

TEST_F(RandSolveTest, IntegralSystemFunctionsKeepUnsignedSourcePrecision) {
  struct Case {
    uint64_t value;
    uint64_t ones;
    uint64_t logarithm;
  };
  for (Case test : {Case{0, 0, 0}, Case{1, 1, 0}, Case{2, 1, 1}, Case{3, 2, 2},
                    Case{UINT64_C(1) << 63, 1, 63}, Case{UINT64_MAX, 64, 64}}) {
    std::vector<uint8_t> bytes =
        program(64, 0,
                {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 64,
                  TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
                 {TALOS_RT_RANDOM_COUNT_ONES_V1, 32},
                 {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 32, 0, 0, test.ones},
                 {TALOS_RT_RANDOM_EQ_V1, 1},
                 {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 64,
                  TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
                 {TALOS_RT_RANDOM_CLOG2_V1, 32},
                 {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 32, 0, 0, test.logarithm},
                 {TALOS_RT_RANDOM_EQ_V1, 1},
                 {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                  TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
    uint64_t assignment = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(),
                                             bytes.size(), test.value, 0, 0, 1,
                                             nullptr, 0, &assignment, &success),
              TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
    EXPECT_EQ(assignment, test.value);
  }
}

TEST_F(RandSolveTest, RejectsMalformedConstraintEnabledInstructions) {
  for (EncodedInstruction instruction :
       {EncodedInstruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 2},
        EncodedInstruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1,
                           TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
        EncodedInstruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, 0,
                           64},
        EncodedInstruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, 0, 0,
                           1}}) {
    std::vector<uint8_t> bytes =
        program(2, 0,
                {instruction,
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                  TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
    uint64_t assignment = 7;
    uint32_t success = 1;
    EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0,
                                       4, nullptr, 0, &assignment, &success),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(success, 0u);
  }
}

TEST_F(RandSolveTest, RejectsNoncontiguousSoftPriorities) {
  std::vector<uint8_t> bytes =
      program(1, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 1}},
              true);
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 1, 0, 2, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, PreservesSolveBeforeConditionalDistribution) {
  // x <= y has solutions 00, 10, and 11 in aggregate bit order. Solving x
  // first selects x uniformly and then y uniformly from compatible values.
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 23, 11);
  talos_rt_random_state_v1 expectedState = state;
  uint64_t expectedX = 0;
  ASSERT_EQ(talos_rt_v1_random_state_bounded(&expectedState, 2, &expectedX),
            TALOS_RT_OK);
  uint64_t expectedY = 1;
  if (expectedX == 0) {
    ASSERT_EQ(talos_rt_v1_random_state_bounded(&expectedState, 2, &expectedY),
              TALOS_RT_OK);
  }

  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 1, 3, 0, 4, state.state,
                state.increment, nullptr, 0, &assignment, &success, &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, expectedX | (expectedY << 1));
  EXPECT_EQ(nextState, expectedState.state);
}

TEST_F(RandSolveTest,
       ExecutesExpandedConstraintFunctionProgramWithStateCapture) {
  // This is the residual form of x == map(y), where map returns y plus the
  // pre-solve value of rand field bias. The function argument orders y before
  // x, while the function-body read of bias is an immutable capture even
  // though the bias property itself is randomized to a different value.
  std::vector<uint8_t> bytes =
      program(6, 1,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 2},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 2, 0, 0},
               {TALOS_RT_RANDOM_ADD_V1, 2},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 4},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 3},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{UINT64_C(0x0c), UINT64_C(0x03)}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 41, 17);
  uint64_t oldBias = 1;
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, UINT64_C(0x3f), 0, 64,
                state.state, state.increment, &oldBias, 1, &assignment,
                &success, &nextState),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ((assignment >> 4) & 3, 3u);
  EXPECT_EQ(assignment & 3, (((assignment >> 2) & 3) + oldBias) & 3);
  EXPECT_NE(nextState, state.state);
}

TEST_F(RandSolveTest, StatelessEntryRejectsActiveSolveBefore) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 3, 0, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, ConstraintModeDisablesSolveBeforeEdge) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2, 0}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           1, 3, 1, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 2u);
}

TEST_F(RandSolveTest, StatefulSolveBeforeUsesUnbiasedBoundedDraw) {
  // x has exactly three legal values and is solved before y, which is fixed
  // by x. The stateful entry must use the PCG rejection-based bounded draw.
  std::vector<uint8_t> bytes =
      program(4, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 3},
               {TALOS_RT_RANDOM_LT_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 2},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{3, 12}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 17, 9);
  talos_rt_random_state_v1 expectedState = state;
  uint64_t expectedX = 0;
  ASSERT_EQ(talos_rt_v1_random_state_bounded(&expectedState, 3, &expectedX),
            TALOS_RT_OK);

  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 15, 0, 16, state.state,
                state.increment, nullptr, 0, &assignment, &success, &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment & 3, expectedX);
  EXPECT_EQ((assignment >> 2) & 3, expectedX);
  EXPECT_EQ(nextState, expectedState.state);
}

TEST_F(RandSolveTest, StatefulSolveBeforeRequiresOddIncrement) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}});
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 3, 0, 4, 17, 2, nullptr,
                0, &assignment, &success, &nextState),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(nextState, 17u);
}

TEST_F(RandSolveTest, HandlesManyDistinctSolveLayerValues) {
  std::vector<uint8_t> bytes =
      program(16, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{(uint64_t{1} << 15) - 1, uint64_t{1} << 15}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 29, 13);
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, UINT16_MAX, 0,
                uint64_t{1} << 16, state.state, state.increment, nullptr, 0,
                &assignment, &success, &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
}

TEST_F(RandSolveTest, SolveBeforeTreatsDisabledPropertyAsFixed) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           1, 2, 0, 2, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 3u);
}

TEST_F(RandSolveTest, SolveBeforeHonorsSoftPriority) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_LE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0}},
              true, {{1, 2}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 31, 15);
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 3, 3, 0, 4, state.state,
                state.increment, nullptr, 0, &assignment, &success, &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment & 1, 0u);
}

TEST_F(RandSolveTest, SolveBeforeRefusesIncompleteDomainTraversal) {
  std::vector<uint8_t> bytes =
      program(21, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}});
  talos_rt_random_state_v1 state;
  talos_rt_v1_random_state_seed(&state, 37, 17);
  uint64_t assignment = 0;
  uint64_t nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, (uint64_t{1} << 21) - 1,
                0, 1, state.state, state.increment, nullptr, 0, &assignment,
                &success, &nextState),
            TALOS_RT_OUT_OF_RESOURCES);
  EXPECT_EQ(success, 0u);
}

TEST_F(RandSolveTest, RejectsCyclicSolveBeforeMetadata) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}, {2, 1}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 3, 0, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, RejectsOverlappingPathSolveBeforeCycle) {
  // Whole and selected packed paths can overlap across distinct ordering
  // edges. Bit 1 -> bit 2 comes from the first edge, while bit 2 -> bit 1
  // comes from the second, so this is a cycle even though the serialized mask
  // nodes are not pairwise identical.
  std::vector<uint8_t> bytes = program(
      4, 0,
      {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
        TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
      false, {{UINT64_C(0x3), UINT64_C(0x4)}, {UINT64_C(0x4), UINT64_C(0x2)}});
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, UINT64_C(0xf), 0, 16, nullptr, 0,
                                           &assignment, &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, RejectsTruncatedSolveBeforeMetadata) {
  std::vector<uint8_t> bytes =
      program(2, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{1, 2}});
  bytes.pop_back();
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_modes(context, bytes.data(), bytes.size(),
                                           0, 3, 0, 4, nullptr, 0, &assignment,
                                           &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, RejectsMalformedPrograms) {
  std::vector<uint8_t> bytes = program(4, 0,
                                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
                                        {TALOS_RT_RANDOM_END_HARD_V1, 1}});
  bytes[0] ^= 0xff;
  uint64_t assignment = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 16,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveTest, PartialAndUnorderedFieldsJoinTheLatestLegalLayer) {
  auto check = [&](unsigned width,
                   std::initializer_list<EncodedInstruction> instructions,
                   std::initializer_list<EncodedSolveBeforeEdge> edges,
                   uint64_t observedMask) {
    auto bytes = program(width, 0, instructions, false, edges);
    uint64_t assignment = 0, state = 71;
    uint32_t success = 0;
    unsigned selected = 0;
    for (unsigned iteration = 0; iteration != 6000; ++iteration) {
      ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                    context, bytes.data(), bytes.size(), 0,
                    (uint64_t{1} << width) - 1, 0, uint64_t{1} << width, state,
                    15, nullptr, 0, &assignment, &success, &state),
                TALOS_RT_OK);
      ASSERT_EQ(success, 1u);
      selected += (assignment & observedMask) != 0;
    }
    // The last pair has three legal joint values, so its implication's
    // antecedent has probability 1/3. Solving it earlier gives probability 1/2.
    EXPECT_GT(selected, 1800u);
    EXPECT_LT(selected, 2200u);
#ifdef TALOS_TEST_COMPILED_SAMPLER
    bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
    appendTestSamplerPlan(bytes);
    selected = 0;
    for (unsigned iteration = 0; iteration != 768; ++iteration) {
      ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                    context, bytes.data(), bytes.size(), 0,
                    (uint64_t{1} << width) - 1, 0, 1, state, 15, nullptr, 0,
                    &assignment, &success, &state),
                TALOS_RT_OK);
      ASSERT_EQ(success, 1u);
      selected += (assignment & observedMask) != 0;
    }
    EXPECT_GT(selected, 200u);
    EXPECT_LT(selected, 312u);
#endif
  };
  // a before b, a before c, c before d: b is deferred to join d.
  check(4,
        {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
         {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 3},
         {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
         {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
          TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
        {{1, 2}, {1, 4}, {4, 8}}, 2);
  // a before b, with c unspecified: c joins b instead of following it.
  check(3,
        {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
         {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 2},
         {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
         {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
          TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
        {{1, 2}}, 2);
}

#ifdef TALOS_TEST_COMPILED_SAMPLER
static void checkGuardedFunctionCycle(talos_rt_context *context,
                                      uint32_t secondBlock, bool implicit) {
  auto bytes =
      program(2, 4,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, secondBlock}},
              false, {{1, 2, 0, implicit}, {2, 1, secondBlock, implicit}}, {},
              {}, {{1, 3, 1, 1}, {3, 3, 2, 3}});
  uint64_t captures[] = {3, 1, 0, 0};
  uint64_t assignment = 0, next = 0;
  uint32_t success = 0;
  auto invoke = [&] {
    return talos_rt_v1_random_solve_modes_state(
        context, bytes.data(), bytes.size(), 0, 3, 0, 1, 17, 3, captures, 4,
        &assignment, &success, &next);
  };
  if (!implicit) {
    EXPECT_EQ(invoke(), TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(success, 0u);
    EXPECT_EQ(next, 17u);
    EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
    return;
  }
  ASSERT_EQ(invoke(), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
  captures[2] = 3;
  captures[3] = 2;
  ASSERT_EQ(invoke(), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(next, 17u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveTest, FunctionPriorityChecksCyclesAfterGuardElimination) {
  checkGuardedFunctionCycle(context, 1, true);
}

TEST_F(RandSolveTest, FunctionPriorityChecksGuardedCyclesWithinOneBlock) {
  checkGuardedFunctionCycle(context, 0, true);
}

TEST_F(RandSolveTest, GuardMasksDoNotHideExplicitCycleDeclarations) {
  checkGuardedFunctionCycle(context, 0, false);
}

TEST_F(RandSolveTest, GuardedFunctionEdgesKeepOnlyLiveSelectedBits) {
  auto bytes =
      program(4, 6,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
              false, {{12, 3, 0, true}, {4, 1, 0, true}, {2, 8, 0, true}}, {},
              {}, {{1, 15, 12, 1}, {3, 5, 4, 3}, {5, 10, 2, 5}});
  uint64_t captures[] = {0, 0, 5, 4, 10, 2}, assignment = 0, next = 0;
  uint32_t success = 0;
  auto invoke = [&] {
    return talos_rt_v1_random_solve_modes_state(
        context, bytes.data(), bytes.size(), 0, 15, 0, 1, 17, 3, captures, 6,
        &assignment, &success, &next);
  };
  ASSERT_EQ(invoke(), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
  captures[0] = 15;
  captures[1] = 12;
  ASSERT_EQ(invoke(), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(next, 17u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveTest, FunctionEdgeOriginsPreserveSeparateArgumentPaths) {
  auto bytes = program(
      3, 4,
      {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
      false,
      {{2, 4, 0}, {6, 1, 0, true, 2}, {2, 1, 0, true, 4}, {4, 1, 0, true, 4}},
      {}, {}, {{1, 7, 6, 1}, {3, 7, 6, 3}});
  uint64_t captures[] = {0, 0, 7, 6}, assignment = 0, next = 0;
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 7, 0, 1, 17, 3,
                captures, 4, &assignment, &success, &next),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
}

TEST_F(RandSolveTest, FunctionOriginsRetainCyclesWithinOneAtom) {
  auto bytes = program(2, 2,
                       {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                       false, {{1, 2, 0, true, 2}, {2, 1, 0, true, 2}}, {}, {},
                       {{1, 3, 3, 1}});
  uint64_t captures[] = {3, 3}, assignment = 0, next = 0;
  uint32_t success = 1;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 3, 0, 1, 17, 3,
                captures, 2, &assignment, &success, &next),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(next, 17u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveTest, RejectsMalformedFunctionEdgeOrigins) {
  auto reject = [&](uint32_t origin, bool implicit, uint32_t block) {
    auto bytes =
        program(2, 0,
                {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                false, {{1, 2, block, implicit, origin}}, {}, {}, {{1, 3, 1}});
    uint64_t assignment = UINT64_MAX, next = 0;
    uint32_t success = 1;
    EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 1, 17, 3,
                  nullptr, 0, &assignment, &success, &next),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(assignment, 0u);
    EXPECT_EQ(success, 0u);
    EXPECT_EQ(next, 17u);
  };
  reject(3, true, 0);
  reject(1, true, 0);
  reject(2, false, 0);
  reject(2, true, 1);
}

TEST_F(RandSolveTest, FunctionPriorityPreservesSimplifiedSourceReferences) {
  auto bytes = program(2, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                       false, {{2, 1, 0, true}}, {}, {}, {{3, 3, 2}, {10, 3}});
  unsigned accepted = 0;
  for (unsigned seed = 0; seed != 256; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    uint64_t original = state.state, assignment = 7;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 1, state.state,
                  state.increment, nullptr, 0, &assignment, &success,
                  &state.state),
              TALOS_RT_OK);
    EXPECT_EQ(assignment, 0u);
    if (success) {
      ++accepted;
    } else {
      // Stage 0 drew y=1 before stage 1 failed; keep that draw consumed so
      // consecutive calls remain independent (IEEE 1800-2023 18.5.11, 18.14).
      talos_rt_random_state_v1 expected{original, state.increment};
      (void)talos_rt_v1_random_state_next64(&expected);
      EXPECT_EQ(state.state, expected.state);
    }
  }
  // y == 0 && x == x belongs to the lower stage by its source references,
  // even though Boolean simplification removes its dependence on x.
  EXPECT_GT(accepted, 96u);
  EXPECT_LT(accepted, 160u);
}

TEST_F(RandSolveTest,
       FunctionReturnOnlyConstraintsHaveAnIndependentArgumentStage) {
  auto bytes = program(2, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                       false, {}, {}, {}, {{2, 2, 2}, {6, 3}});
  unsigned accepted = 0;
  for (unsigned seed = 0; seed != 256; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    uint64_t original = state.state, assignment = 7;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 1, state.state,
                  state.increment, nullptr, 0, &assignment, &success,
                  &state.state),
              TALOS_RT_OK);
    EXPECT_EQ(assignment, 0u);
    if (success) {
      ++accepted;
    } else {
      // Stage 0 drew y=1 before stage 1 failed; keep that draw consumed so
      // consecutive calls remain independent (IEEE 1800-2023 18.5.11, 18.14).
      talos_rt_random_state_v1 expected{original, state.increment};
      (void)talos_rt_v1_random_state_next64(&expected);
      EXPECT_EQ(state.state, expected.state);
    }
  }
  EXPECT_GT(accepted, 96u);
  EXPECT_LT(accepted, 160u);
  uint64_t assignment = 0, state = 71;
  uint32_t success = 0;
  // Disabling the function removes its priority. The remaining equality has
  // an ordinary uniform joint distribution, including x=y=1.
  unsigned ones = 0;
  for (unsigned iteration = 0; iteration != 64; ++iteration) {
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 1, 1, state, 15,
                  nullptr, 0, &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_TRUE(assignment == 0 || assignment == 3);
    ones += assignment == 3;
  }
  EXPECT_GT(ones, 16u);
  EXPECT_LT(ones, 48u);
  // A frozen argument is already state. Its failed return check draws no RNG.
  uint64_t original = state;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 2, 1, 0, 1, state, 15,
                nullptr, 0, &assignment, &success, &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(state, original);
}

TEST_F(RandSolveTest, FunctionPriorityRejectsMalformedSourceRecords) {
  auto bytes = program(2, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                       false, {}, {}, {}, {{2, 2, 2}, {6, 3}});
  talos::random::SamplerPlanView plan;
  ASSERT_TRUE(talos::random::readSamplerPlan(bytes.data(), bytes.size(),
                                             nullptr, plan));
  size_t first = plan.coreSize - 48;
  auto reject = [&](size_t offset, uint8_t value) {
    auto malformed = bytes;
    malformed[offset] = value;
    uint64_t assignment = 0, state = 71;
    uint32_t success = 0;
    EXPECT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, malformed.data(), malformed.size(), 0, 3, 0, 1,
                  state, 15, nullptr, 0, &assignment, &success, &state),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(state, 71u);
  };
  reject(first, 7);      // Index outside the instruction stream.
  reject(first, 1);      // A source record must name an END instruction.
  reject(first + 4, 1);  // Reserved word.
  reject(first + 24, 2); // Duplicate index, missing the second constraint.
  reject(first + 8, 4);  // References outside aggregate width.
  reject(first + 16, 4); // Arguments outside aggregate width.
  reject(first + 16, 1); // Arguments not contained in references.
  reject(first - 4, 1);  // An incomplete set of source records.
}

TEST_F(RandSolveTest, FunctionPriorityCanFailAfterAnIndependentHigherSolve) {
  auto bytes = program(2, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                       false, {{2, 1, 0, true}});
  unsigned accepted = 0;
  for (unsigned seed = 0; seed != 256; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    uint64_t original = state.state, assignment = UINT64_MAX;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 1, state.state,
                  state.increment, nullptr, 0, &assignment, &success,
                  &state.state),
              TALOS_RT_OK);
    EXPECT_EQ(assignment, 0u);
    if (success) {
      ++accepted;
    } else {
      // Stage 0 drew y=1 before stage 1 failed; keep that draw consumed so
      // consecutive calls remain independent (IEEE 1800-2023 18.5.11, 18.14).
      talos_rt_random_state_v1 expected{original, state.increment};
      (void)talos_rt_v1_random_state_next64(&expected);
      EXPECT_EQ(state.state, expected.state);
    }
  }
  // Explicit ordering would always choose y=0 using the complete relation.
  // Function priority solves y independently and fails when it chooses y=1.
  EXPECT_GT(accepted, 96u);
  EXPECT_LT(accepted, 160u);
  uint64_t assignment = 0, state = 71;
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 3, 1, 1, state, 15,
                nullptr, 0, &assignment, &success, &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment & 1, 0u);
}

TEST_F(RandSolveTest,
       FunctionStagesResolveSoftPreferencesBeforeLowerConstraints) {
  auto bytes = program(2, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, 2, 0}},
                       true, {{2, 1, 0, true}});
  uint64_t assignment = 7, state = 71;
  uint32_t success = 1;
  auto solve = [&](uint64_t disabled) {
    return talos_rt_v1_random_solve_modes_state(
        context, bytes.data(), bytes.size(), 0, 3, disabled, 1, state, 15,
        nullptr, 0, &assignment, &success, &state);
  };
  ASSERT_EQ(solve(0), TALOS_RT_OK);
  // The higher preference selects y=1, so later hard constraints fail. It is
  // not discarded merely because the lower relation would prefer y=0.
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(state, 71u);
  ASSERT_EQ(solve(1), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 2u);
  ASSERT_EQ(solve(2), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 3u);
}

TEST_F(RandSolveTest, ExplicitOrderingRemainsConditionalWithinAFunctionStage) {
  auto bytes = program(3, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 2},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       false, {{2, 4, 0, true}, {1, 2}});
  unsigned beforeTrue = 0, argumentTrue = 0;
  for (unsigned seed = 0; seed != 512; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    uint64_t assignment = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 7, 0, 1, state.state,
                  state.increment, nullptr, 0, &assignment, &success,
                  &state.state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ((assignment >> 2) & 1, (assignment >> 1) & 1);
    EXPECT_NE(assignment & 3, 3u);
    beforeTrue += (assignment & 1) != 0;
    argumentTrue += (assignment & 2) != 0;
  }
  EXPECT_GT(beforeTrue, 216u);
  EXPECT_LT(beforeTrue, 296u);
  EXPECT_GT(argumentTrue, 88u);
  EXPECT_LT(argumentTrue, 168u);
}

TEST_F(RandSolveTest, FunctionPathConstraintsUseOnlyTheSelectedBits) {
  auto bytes =
      program(3, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 1},
               {TALOS_RT_RANDOM_CAST_V1, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 1},
               {TALOS_RT_RANDOM_CAST_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 2}},
              false, {{2, 1, 0, true}}, {}, {{0, 1, 2, 3, 1}, {0, 1, 2, 3, 2}});
  for (unsigned seed = 0; seed != 32; ++seed) {
    uint64_t state = seed + 71, assignment = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 7, 0, 1, state, 15,
                  nullptr, 0, &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(assignment, 4u);
    EXPECT_EQ(state, seed + 71u);
  }
}

TEST_F(RandSolveTest, OrderedResidualCountsProjectedValuesWithLiveModes) {
  constexpr uint64_t guardMask = uint64_t{1} << 32;
  std::vector<uint8_t> bytes =
      program(33, 1,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 32},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              false, {{guardMask, UINT32_MAX, 0}});
  bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  appendTestSamplerPlan(bytes);
  uint64_t assignment = 0, state = 71, endpoint = 7;
  uint32_t success = 0;
  auto solve = [&](uint64_t disabled, uint64_t mutableBits, uint64_t start) {
    return talos_rt_v1_random_solve_modes_state(
        context, bytes.data(), bytes.size(), start, mutableBits, disabled, 1,
        state, 15, &endpoint, 1, &assignment, &success, &state);
  };
  unsigned guardTrue = 0;
  uint32_t dataOnes = 0, dataZeros = 0;
  for (unsigned iteration = 0; iteration != 128; ++iteration) {
    endpoint = iteration & 1 ? 11 : 7;
    ASSERT_EQ(solve(0, guardMask | UINT32_MAX, 0), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    if (assignment & guardMask) {
      EXPECT_EQ(uint32_t(assignment), endpoint);
      ++guardTrue;
    } else {
      dataOnes |= uint32_t(assignment);
      dataZeros |= ~uint32_t(assignment);
    }
  }
  EXPECT_GT(guardTrue, 32u);
  EXPECT_LT(guardTrue, 96u);
  EXPECT_EQ(dataOnes, UINT32_MAX);
  EXPECT_EQ(dataZeros, UINT32_MAX);
  // Disabling only the order restores the full joint distribution. A true
  // guard now has probability 1/(2^32+1) instead of 1/2.
  for (unsigned iteration = 0; iteration != 32; ++iteration) {
    ASSERT_EQ(solve(1, guardMask | UINT32_MAX, 0), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(assignment & guardMask, 0u);
  }
  // A frozen guard is state, not a projected choice. Its unique completion
  // requires no extra draw and preserves the original upper bits.
  uint64_t originalState = state;
  ASSERT_EQ(solve(0, UINT32_MAX, guardMask), TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(assignment, guardMask | endpoint);
  EXPECT_EQ(state, originalState);
}

TEST_F(RandSolveTest, OrderedResidualParsesDomainsAfterSolveEdges) {
  constexpr uint64_t guardMask = uint64_t{1} << 32;
  auto bytes = program(33, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 32},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32, 0, 0},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       false, {{guardMask, UINT32_MAX}}, {},
                       {{0, 0, 32, UINT32_MAX, 7}, {0, 0, 32, UINT32_MAX, 11}});
  bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  appendTestSamplerPlan(bytes);
  uint64_t assignment = 0, state = 71, endpoint = 7;
  uint32_t success = 0;
  for (unsigned iteration = 0; iteration != 32; ++iteration) {
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0,
                  guardMask | UINT32_MAX, 0, 1, state, 15, &endpoint, 1,
                  &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_TRUE(uint32_t(assignment) == 7 || uint32_t(assignment) == 11);
    if (assignment & guardMask) {
      EXPECT_EQ(uint32_t(assignment), 7u);
    }
  }
}

TEST_F(RandSolveTest, OrderedResidualResolvesSoftPrioritiesBeforeProjection) {
  constexpr uint64_t guardMask = uint64_t{1} << 32;
  auto bytes = program(33, 2,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 32},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32, 0, 0},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32, 0, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, 1, 0}},
                       true, {{guardMask, UINT32_MAX}});
  bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  appendTestSamplerPlan(bytes);
  uint64_t captures[] = {7, 11}, assignment = 0, state = 71;
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, guardMask | UINT32_MAX,
                0, 1, state, 15, captures, 2, &assignment, &success, &state),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(assignment, 11u);
  EXPECT_EQ(state, 71u);
  unsigned guardTrue = 0;
  for (unsigned iteration = 0; iteration != 64; ++iteration) {
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0,
                  guardMask | UINT32_MAX, 2, 1, state, 15, captures, 2,
                  &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    if (assignment & guardMask) {
      EXPECT_EQ(uint32_t(assignment), 7u);
      ++guardTrue;
    }
  }
  EXPECT_GT(guardTrue, 16u);
  EXPECT_LT(guardTrue, 48u);
}

TEST_F(RandSolveTest, UniformResidualUsesWholeJointSetInsteadOfCyclicGaps) {
  std::vector<uint8_t> bytes =
      program(9, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 8},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  appendTestSamplerPlan(bytes);
  uint64_t assignment = 0, state = 71;
  uint32_t success = 0;
  std::vector<bool> seen(256, false);
  unsigned guardTrue = 0;
  for (unsigned iteration = 0; iteration != 128; ++iteration) {
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 256, 511, 0, 1, state,
                  15, nullptr, 0, &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ASSERT_LT(assignment, 512u);
    if (assignment & 256) {
      EXPECT_EQ(assignment & 255, 0u);
      ++guardTrue;
    } else {
      seen[assignment] = true;
    }
  }
  EXPECT_LT(guardTrue, 8u);
  EXPECT_GT(std::count(seen.begin(), seen.end(), true), 64);
  // No attempt, no draw; stateless callers cannot request unbiased sampling.
  uint64_t original = state;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 256, 511, 0, 0, state, 15,
                nullptr, 0, &assignment, &success, &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(state, original);
  EXPECT_EQ(talos_rt_v1_random_solve(context, bytes.data(), bytes.size(), 0, 1,
                                     nullptr, 0, &assignment, &success),
            TALOS_RT_INVALID_ARGUMENT);
}

#ifdef TALOS_TEST_COMPILED_SAMPLER
TEST_F(RandSolveTest, PreparedSamplesTrackProgramBytesAndFrozenBindings) {
  auto bytes = program(16, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 8, 0, 0},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}});
  bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  appendTestSamplerPlan(bytes);
  talos::random::SamplerPlanView plan;
  ASSERT_TRUE(talos::random::readSamplerPlan(bytes.data(), bytes.size(),
                                             nullptr, plan));
  size_t root = size_t(plan.roots - bytes.data()) + 4;
  size_t comparison = TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE + 2 * 16;
  uint64_t capture = 7, assignment = 0, nextState = 0;
  uint32_t success = 0;
  auto draw = [&](uint64_t start, uint64_t mask) {
    return talos_rt_v1_random_solve_modes_state(
        context, bytes.data(), bytes.size(), start, mask, 0, 1, 71, 15,
        &capture, 1, &assignment, &success, &nextState);
  };
  uint64_t original = 0, originalState = 0;
  for (unsigned iteration = 0; iteration != 4; ++iteration) {
    ASSERT_EQ(draw(0, 65535), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(assignment & 255, capture);
    if (iteration == 0) {
      original = assignment;
      originalState = nextState;
    } else {
      EXPECT_EQ(assignment, original);
      EXPECT_EQ(nextState, originalState);
    }
  }
  // Reuse the same address with a different valid program and plan. Exact
  // program bytes, rather than buffer identity, must select the rank table.
  bytes[comparison] = TALOS_RT_RANDOM_NE_V1;
  bytes[root] ^= 1;
  for (unsigned iteration = 0; iteration != 4; ++iteration) {
    ASSERT_EQ(draw(0, 65535), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_NE(assignment & 255, capture);
  }
  // Every invocation still validates the bundle, including a warm one.
  uint8_t high = bytes[root + 3];
  bytes[root + 3] |= 128;
  EXPECT_EQ(draw(0, 65535), TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(nextState, 71u);
  bytes[root + 3] = high;
  bytes[root] ^= 1;
  bytes[comparison] = TALOS_RT_RANDOM_EQ_V1;
  ASSERT_EQ(draw(0, 65535), TALOS_RT_OK);
  EXPECT_EQ(assignment, original);
  EXPECT_EQ(nextState, originalState);
  for (uint64_t frozen : {UINT64_C(0xa500), UINT64_C(0xb600)}) {
    for (unsigned iteration = 0; iteration != 4; ++iteration) {
      capture = 3 + iteration;
      ASSERT_EQ(draw(frozen, 255), TALOS_RT_OK);
      ASSERT_EQ(success, 1u);
      EXPECT_EQ(assignment, frozen | capture);
    }
  }
  for (unsigned iteration = 0; iteration != 4; ++iteration) {
    ASSERT_EQ(draw(0xa506, 0), TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
    EXPECT_EQ(assignment, 0xa506u);
    EXPECT_EQ(nextState, 71u);
    ASSERT_EQ(draw(0xa507, 0), TALOS_RT_OK);
    EXPECT_EQ(success, 0u);
    EXPECT_EQ(assignment, 0u);
    EXPECT_EQ(nextState, 71u);
  }
}

TEST_F(RandSolveTest, RepeatedSamplesFollowLiveCapturesModesAndFrozenValues) {
  auto bytes = program(16, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 8, 0, 0},
                        {TALOS_RT_RANDOM_LT_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 8},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}});
  bytes[20] |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  appendTestSamplerPlan(bytes);
  struct Result {
    uint64_t value, state;
  };
  std::vector<Result> first;
  // More specialized relations than the cache holds, followed by an exact
  // replay. Eviction and warm tables must preserve assignments and draws.
  for (unsigned pass = 0; pass != 2; ++pass)
    for (uint64_t capture = 0; capture != 97; ++capture)
      for (uint64_t disabled = 0; disabled != 4; ++disabled)
        for (bool frozen : {false, true}) {
          SCOPED_TRACE(::testing::Message()
                       << "pass=" << pass << " capture=" << capture
                       << " disabled=" << disabled << " frozen=" << frozen);
          uint64_t start = (capture ^ 1) << 8;
          uint64_t state = 12345, assignment = UINT64_MAX;
          uint32_t success = 0;
          ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                        context, bytes.data(), bytes.size(), start,
                        frozen ? 255 : 65535, disabled, 1, state, 15, &capture,
                        1, &assignment, &success, &state),
                    TALOS_RT_OK);
          bool possible = (disabled & 1) ||
                          (frozen && !(disabled & 2) ? (capture ^ 1) < capture
                                                     : capture != 0);
          ASSERT_EQ(success, possible);
          if (possible) {
            uint64_t x = assignment & 255, y = assignment >> 8;
            EXPECT_TRUE((disabled & 1) || x < capture);
            EXPECT_TRUE((disabled & 2) || x == y);
            if (frozen)
              EXPECT_EQ(y, capture ^ 1);
          } else {
            EXPECT_EQ(state, 12345u);
            // The ABI clears its tentative result; generated callers commit
            // it to the source variables only on success (LRM 18.6.3).
            EXPECT_EQ(assignment, 0u);
          }
          size_t index = (capture * 4 + disabled) * 2 + frozen;
          if (pass == 0)
            first.push_back({assignment, state});
          else {
            EXPECT_EQ(assignment, first[index].value);
            EXPECT_EQ(state, first[index].state);
          }
        }
}
#endif

TEST_F(RandSolveTest, WeightedRangesRetainOriginalMassAfterFiltering) {
  // LRM 18.5.3: x>101; x dist {[100:102]:=1, 103:=1} gives 102
  // three times 103's mass. With :/ the two items have equal mass.
  uint64_t capture = 1;
  for (bool perRange : {false, true}) {
    uint32_t flags = TALOS_RT_RANDOM_DIST_RAW_WEIGHT |
                     (perRange ? TALOS_RT_RANDOM_DIST_PER_RANGE : 0u);
    auto bytes = program(8, 1,
                         {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
                          {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 101},
                          {TALOS_RT_RANDOM_GT_V1, 1},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
                          {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 103},
                          {TALOS_RT_RANDOM_LE_V1, 1},
                          {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1}},
                         false, {},
                         {{0, UINT32_MAX, 0, 8, 100, 3, 0, 0, flags},
                          {0, UINT32_MAX, 0, 8, 103, 1, 1, 0, flags}});
    uint64_t state = 713, assignment = 0;
    unsigned first = 0;
    for (unsigned draw = 0; draw != 192; ++draw) {
      uint32_t success = 0;
      ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                    context, bytes.data(), bytes.size(), 0, 255, 0, 1, state,
                    15, &capture, 1, &assignment, &success, &state),
                TALOS_RT_OK);
      ASSERT_EQ(success, 1u);
      ASSERT_TRUE(assignment == 102 || assignment == 103);
      first += assignment == 102;
    }
    EXPECT_GT(first, perRange ? 66u : 118u);
    EXPECT_LT(first, perRange ? 126u : 173u);
  }
}

TEST_F(RandSolveTest, WeightedDefaultComplementRemainsOneItem) {
  // default :/ 1 is the noncontiguous set {0,2}. Filtering out 0 leaves
  // its entire mass at 2, matching the explicit singleton 1's mass.
  uint32_t raw =
      TALOS_RT_RANDOM_DIST_RAW_WEIGHT | TALOS_RT_RANDOM_DIST_PER_RANGE;
  auto bytes = program(2, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 1},
                        {TALOS_RT_RANDOM_GE_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 2},
                        {TALOS_RT_RANDOM_LE_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1}},
                       false, {},
                       {{0, UINT32_MAX, 0, 2, 1, 1, 0, 0, raw},
                        {0, UINT32_MAX, 0, 2, 0, 1, 1, 0, raw},
                        {0, UINT32_MAX, 0, 2, 2, 1, 1, 0, raw}});
  uint64_t capture = 1, state = 713, assignment = 0;
  unsigned twos = 0;
  for (unsigned draw = 0; draw != 192; ++draw) {
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 3, 0, 1, state, 15,
                  &capture, 1, &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ASSERT_TRUE(assignment == 1 || assignment == 2);
    twos += assignment == 2;
  }
  EXPECT_GT(twos, 66u);
  EXPECT_LT(twos, 126u);
}

TEST_F(RandSolveTest, WeightedSoftAndDisabledGuardsDoNotRestrictAssignments) {
  uint32_t raw = TALOS_RT_RANDOM_DIST_RAW_WEIGHT;
  auto bytes = program(1, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_SOFT_V1, 1}},
                       true, {}, {{0, UINT32_MAX, 0, 1, 0, 1, 0, 0, raw, 1}});
  uint64_t capture = UINT64_MAX, state = 713, assignment = 0;
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                context, bytes.data(), bytes.size(), 0, 1, 0, 1, state, 15,
                &capture, 1, &assignment, &success, &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, 1u);

  bytes = program(1, 1,
                  {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 1},
                   {TALOS_RT_RANDOM_END_HARD_V1, 1},
                   {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0},
                   {TALOS_RT_RANDOM_END_DIST_GUARD_V1, 1}},
                  false, {}, {{0, UINT32_MAX, 0, 1, 0, 1, 0, 0, raw}});
  unsigned seen = 0;
  for (unsigned draw = 0; draw != 24; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_modes_state(
                  context, bytes.data(), bytes.size(), 0, 1, 0, 1, state, 15,
                  &capture, 1, &assignment, &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    seen |= 1u << assignment;
  }
  EXPECT_EQ(seen, 3u);
}

#endif

} // namespace
