//===- RandSolveWideTest.cpp - Wide residual solver tests ----------------===//

#include "../lib/RandSamplePlan.h"
#include "../lib/RuntimeInternal.h"
#include "talos/Runtime/Runtime.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <set>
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

struct Instruction {
  uint8_t opcode;
  uint32_t width;
  uint8_t flags = 0;
  uint32_t operand = 0;
  uint32_t auxiliary = 0;
  std::vector<uint64_t> literal{};
};

struct DomainRecord {
  uint32_t group;
  uint32_t targetOffset;
  uint16_t width;
  uint64_t mask;
  uint64_t value;
};

struct SolveBeforeEdge {
  std::vector<uint64_t> before;
  std::vector<uint64_t> after;
  uint32_t block = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
  bool functionPriority = false;
  uint32_t origin = 0;
};

struct WeightedRecord {
  uint32_t group;
  uint32_t block;
  uint32_t offset;
  uint16_t width;
  uint64_t lower;
  uint64_t cardinality;
  uint64_t item;
  uint32_t capture;
  uint32_t flags;
};

struct PriorityInput {
  uint32_t instruction;
  std::vector<uint64_t> references, arguments;
  uint32_t maskCapture = 0;
};

std::vector<uint8_t>
program(uint32_t aggregateWidth, uint32_t captureCount,
        std::vector<Instruction> instructions, uint32_t flags = 0,
        std::vector<DomainRecord> domains = {},
        std::vector<SolveBeforeEdge> edges = {},
        std::vector<WeightedRecord> weighted = {},
        std::vector<PriorityInput> priorityInputs = {},
        std::vector<std::pair<uint32_t, uint32_t>> ranges = {}) {
  std::vector<uint64_t> literals;
  for (Instruction &instruction : instructions) {
    if (instruction.opcode != TALOS_RT_RANDOM_PUSH_LITERAL_V1)
      continue;
    instruction.auxiliary = static_cast<uint32_t>(literals.size());
    literals.insert(literals.end(), instruction.literal.begin(),
                    instruction.literal.end());
  }
  std::vector<uint8_t> bytes;
  append32(bytes, TALOS_RT_RANDOM_PROGRAM_MAGIC);
  append16(bytes, TALOS_RT_RANDOM_PROGRAM_VERSION_V2);
  append16(bytes, TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2);
  append32(bytes, aggregateWidth);
  append32(bytes, static_cast<uint32_t>(instructions.size()));
  append32(bytes, captureCount);
  for (const auto &edge : edges)
    if (edge.origin)
      flags |= TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_EDGE_ORIGINS;
  append32(bytes, flags);
  append32(bytes, static_cast<uint32_t>(literals.size()));
  append32(bytes, 0);
  for (const Instruction &instruction : instructions) {
    bytes.push_back(instruction.opcode);
    bytes.push_back(instruction.flags);
    append16(bytes, 0);
    append32(bytes, instruction.width);
    append32(bytes, instruction.operand);
    append32(bytes, instruction.auxiliary);
  }
  for (uint64_t literal : literals)
    append64(bytes, literal);
  if ((flags & TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE) != 0) {
    append32(bytes, static_cast<uint32_t>(edges.size()));
    for (const SolveBeforeEdge &edge : edges) {
      for (uint64_t word : edge.before)
        append64(bytes, word);
      for (uint64_t word : edge.after)
        append64(bytes, word);
      append32(bytes, edge.block);
      append32(bytes,
               (edge.functionPriority
                    ? TALOS_RT_RANDOM_SOLVE_EDGE_FUNCTION_PRIORITY
                    : 0u) |
                   (edge.origin << TALOS_RT_RANDOM_SOLVE_EDGE_ORIGIN_SHIFT));
    }
  }
  if (flags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY) {
    if (!ranges.empty()) {
      append32(bytes, UINT32_MAX);
      append32(bytes, ranges.size());
      for (auto [first, width] : ranges) {
        append32(bytes, first);
        append32(bytes, width);
      }
    }
    append32(bytes, priorityInputs.size());
    for (const auto &input : priorityInputs) {
      append32(bytes, input.instruction);
      append32(bytes, input.maskCapture);
      for (const auto &row : {input.references, input.arguments})
        for (uint64_t word : row)
          append64(bytes, word);
    }
  }
  if (flags & TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED) {
    uint32_t groups = 0;
    for (const auto &record : weighted)
      groups = std::max(groups, record.group + 1);
    append32(bytes, groups);
    append32(bytes, weighted.size());
    for (const auto &record : weighted) {
      append32(bytes, record.group);
      append32(bytes, record.block);
      append32(bytes, record.offset);
      append16(bytes, record.width);
      append16(bytes, 0);
      append64(bytes, record.lower);
      append64(bytes, record.cardinality);
      append64(bytes, record.item);
      append32(bytes, record.capture);
      append32(bytes, record.flags);
    }
  }
  if ((flags & TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS) != 0) {
    uint32_t groupCount = 0;
    for (const DomainRecord &domain : domains)
      groupCount = std::max(groupCount, domain.group + 1);
    append32(bytes, groupCount);
    append32(bytes, static_cast<uint32_t>(domains.size()));
    for (const DomainRecord &domain : domains) {
      append32(bytes, domain.group);
      append32(bytes, domain.targetOffset);
      append16(bytes, domain.width);
      append16(bytes, 0);
      append32(bytes, 0);
      append64(bytes, domain.mask);
      append64(bytes, domain.value);
    }
  }
  appendTestSamplerPlan(bytes);
  return bytes;
}

class RandSolveWideTest : public testing::Test {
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

TEST_F(RandSolveWideTest, SolvesHardConstraintWithWideCapture) {
  std::vector<uint8_t> bytes =
      program(128, 1,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0, 1};
  uint64_t mutableMask[] = {7, 0};
  uint64_t capture[] = {5, 1};
  uint32_t captureWidths[] = {128};
  uint64_t assignment[] = {UINT64_MAX, UINT64_MAX};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                8, 17, 3, capture, 2, captureWidths, 1, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 5u);
  EXPECT_EQ(assignment[1], 1u);
  EXPECT_EQ(nextState, 17u);
}

TEST_F(RandSolveWideTest, SupportsWideExpressionsOverNarrowAssignments) {
  std::vector<uint8_t> bytes =
      program(8, 1,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
               {TALOS_RT_RANDOM_CAST_V1, 128},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0};
  uint64_t mutableMask[] = {7};
  uint64_t capture[] = {5, 0};
  uint32_t captureWidths[] = {128};
  uint64_t assignment[] = {0};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 1, 0,
                8, 23, 3, capture, 2, captureWidths, 1, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 5u);
}

TEST_F(RandSolveWideTest, AcceptsWordPaddedNarrowCaptureStorage) {
  std::vector<uint8_t> bytes =
      program(1, 1,
              {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 8, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {5}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0};
  uint64_t mutableMask[] = {0};
  uint64_t capture[] = {5};
  uint32_t captureWidths[] = {64};
  uint64_t assignment[] = {UINT64_MAX};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 1, 0,
                1, 21, 3, capture, 1, captureWidths, 1, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
}

TEST_F(RandSolveWideTest, UsesMaximumWidthForRepeatedCaptureReferences) {
  std::vector<uint8_t> bytes =
      program(1, 1,
              {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 64, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, 0, 0, 0, {5}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {5, 1}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0};
  uint64_t mutableMask[] = {0};
  uint64_t capture[] = {5, 1};
  uint32_t captureWidths[] = {128};
  uint64_t assignment[] = {UINT64_MAX};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 1, 0,
                1, 27, 3, capture, 2, captureWidths, 1, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
}

TEST_F(RandSolveWideTest, RejectsMismatchedCaptureBoundaries) {
  std::vector<uint8_t> bytes =
      program(1, 2,
              {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 64, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, 0, 0, 0, {5}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {6, 1}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0};
  uint64_t mutableMask[] = {0};
  uint64_t captures[] = {5, 6, 1};
  uint32_t swappedWidths[] = {128, 64};
  uint64_t assignment[] = {UINT64_MAX};
  uint32_t success = 1;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 1, 0,
                1, 25, 3, captures, 3, swappedWidths, 2, assignment, &success,
                &nextState),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(nextState, 25u);
}

TEST_F(RandSolveWideTest, EvaluatesWideLiteralArithmetic) {
  std::vector<uint8_t> bytes =
      program(128, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {1, 1}},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {3, 0}},
               {TALOS_RT_RANDOM_MUL_V1, 128},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0, 3};
  uint64_t mutableMask[] = {7, 0};
  uint64_t assignment[] = {0, 0};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                8, 29, 5, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 3u);
  EXPECT_EQ(assignment[1], 3u);
  EXPECT_EQ(nextState, 29u);
}

TEST_F(RandSolveWideTest, EvaluatesWideSignedDivisionRemainderAndShift) {
  constexpr uint8_t signedFlag = TALOS_RT_RANDOM_INSTRUCTION_SIGNED;
  std::vector<uint8_t> bytes =
      program(1, 1,
              {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {2, 0}},
               {TALOS_RT_RANDOM_DIV_V1, 128, signedFlag},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1,
                128,
                0,
                0,
                0,
                {UINT64_MAX - 3, UINT64_MAX}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {2, 0}},
               {TALOS_RT_RANDOM_MOD_V1, 128, signedFlag},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1,
                128,
                0,
                0,
                0,
                {UINT64_MAX, UINT64_MAX}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 128, 0, 0, 0, {1, 0}},
               {TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1, 128, signedFlag},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1,
                128,
                0,
                0,
                0,
                {UINT64_MAX - 4, UINT64_MAX}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0};
  uint64_t mutableMask[] = {0};
  uint64_t capture[] = {UINT64_MAX - 8, UINT64_MAX};
  uint32_t captureWidths[] = {128};
  uint64_t assignment[] = {UINT64_MAX};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 1, 0,
                1, 31, 5, capture, 2, captureWidths, 1, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
  EXPECT_EQ(nextState, 31u);
}

TEST_F(RandSolveWideTest, CarriesEnumerationAcrossWordBoundary) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {0, 1}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {UINT64_MAX, 0};
  uint64_t mutableMask[] = {UINT64_MAX, 1};
  uint64_t assignment[] = {0, 0};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                2, 41, 7, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
  EXPECT_EQ(assignment[1], 1u);
}

TEST_F(RandSolveWideTest, TraversesFiniteDomainAcrossWordBoundary) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 63},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 0, {2}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS,
              {{0, 63, 2, 3, 1}, {0, 63, 2, 3, 2}});
  uint64_t start[] = {0, 0};
  uint64_t mutableMask[] = {uint64_t{1} << 63, 1};
  uint64_t assignment[] = {UINT64_MAX, UINT64_MAX};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                2, 73, 17, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
  EXPECT_EQ(assignment[1], 1u);
  EXPECT_NE(nextState, 73u);
}

TEST_F(RandSolveWideTest, AllowsUnnamedValueInInactiveFiniteDomain) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS,
              {{0, 63, 2, 3, 1}, {0, 63, 2, 3, 2}});
  uint64_t start[] = {0, 0};
  uint64_t mutableMask[] = {0, 0};
  uint64_t assignment[] = {UINT64_MAX, UINT64_MAX};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                1, 79, 19, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
  EXPECT_EQ(assignment[1], 0u);
  EXPECT_EQ(nextState, 79u);

  mutableMask[0] = uint64_t{1} << 63;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                1, 79, 19, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(success, 0u);
}

TEST_F(RandSolveWideTest, RejectsMalformedFiniteDomainMetadata) {
  auto rejects = [&](std::vector<uint8_t> bytes) {
    uint64_t start[] = {0, 0};
    uint64_t mutableMask[] = {UINT64_MAX, 1};
    uint64_t assignment[] = {0, 0};
    uint32_t success = 1;
    uint64_t nextState = 0;
    EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                  1, 83, 21, nullptr, 0, nullptr, 0, assignment, &success,
                  &nextState),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(success, 0u);
  };
  std::vector<Instruction> truth = {
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
       TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}};

  rejects(program(65, 0, truth, TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS,
                  {{1, 63, 2, 3, 1}}));
  rejects(program(65, 0, truth, TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS,
                  {{0, 63, 2, 3, 1}, {1, 64, 1, 1, 0}}));
  std::vector<uint8_t> truncated = program(
      65, 0, truth, TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS, {{0, 63, 2, 3, 1}});
  truncated.pop_back();
  rejects(std::move(truncated));
}

TEST_F(RandSolveWideTest, RejectsMalformedWideSolveOrderMetadata) {
  auto rejects = [&](const std::vector<uint8_t> &bytes) {
    uint64_t start[] = {0, 0}, mutableMask[] = {UINT64_MAX, 1};
    uint64_t assignment[] = {0, 0}, nextState = 0;
    uint32_t success = 1;
    EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2,
                  UINT64_MAX, 1, 83, 21, nullptr, 0, nullptr, 0, assignment,
                  &success, &nextState),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(success, 0u);
    EXPECT_EQ(nextState, 83u);
  };
  std::vector<Instruction> truth = {
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
       TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}};
  auto encode = [&](std::vector<SolveBeforeEdge> edges) {
    return program(65, 0, truth,
                   TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                       TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE,
                   {}, std::move(edges));
  };
  rejects(encode({}));
  rejects(encode({{{0, 0}, {0, 1}}}));
  rejects(encode({{{0, 2}, {1, 0}}}));
  rejects(encode({{{1, 0}, {1, 1}}}));
  rejects(encode({{{1, 0}, {0, 1}, 64}}));
  // A cycle within one block or within the unmaskable edges is invalid even
  // while that block is disabled.
  rejects(encode({{{1, 0}, {0, 1}, 0}, {{0, 1}, {1, 0}, 0}}));
  rejects(encode({{{1, 0}, {0, 1}}, {{0, 1}, {1, 0}}}));
  auto bytes = encode({{{1, 0}, {0, 1}}});
  bytes.back() = 1;
  rejects(bytes);
  bytes.back() = 0;
  bytes.pop_back();
  rejects(bytes);
  bytes = encode({{{1, 0}, {0, 1}}});
  bytes[20] &= ~TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  rejects(bytes);
}

TEST_F(RandSolveWideTest, ReportsSolveOrderCycleOnlyAmongActiveBlocks) {
  // IEEE 1800-2023 18.9: blocks 0 and 1 order the two words in opposite
  // directions. Disabling either leaves a legal order; enabling both makes
  // randomize() fail and records an error.
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                  TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE,
              {}, {{{1, 0}, {0, 1}, 0}, {{0, 1}, {1, 0}, 1}});
  uint64_t start[] = {0, 0}, mutableMask[] = {UINT64_MAX, 1};
  uint64_t assignment[] = {0, 0}, nextState = 0;
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2,
                0b10, 4, 83, 21, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);

  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                4, 83, 21, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveWideTest, HonorsConstraintModeMask) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {5, 0}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {6, 0}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}});
  uint64_t start[] = {0, 0};
  uint64_t mutableMask[] = {7, 0};
  uint64_t assignment[] = {0, 0};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 1,
                8, 61, 11, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 5u);
  EXPECT_EQ(assignment[1], 0u);
}

TEST_F(RandSolveWideTest, SelectsBestSoftPriorityAfterCompleteTraversal) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {3, 0}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {5, 0}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 1}},
              TALOS_RT_RANDOM_PROGRAM_HAS_SOFT);
  uint64_t start[] = {0, 0};
  uint64_t mutableMask[] = {7, 0};
  uint64_t assignment[] = {0, 0};
  uint32_t success = 0;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                8, 67, 13, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 5u);
  EXPECT_EQ(assignment[1], 0u);
}

// IEEE 1800-2023 18.6.1: 0 says that there is no solution, which a search that
// stops without one does not know.
TEST_F(RandSolveWideTest, UnfinishedSearchWithoutASolutionIsNoAnswer) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {3, 0}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              0);
  uint64_t state = 67;
  auto solve = [&](uint64_t mutableBits, uint64_t attempts, uint32_t &success) {
    uint64_t mutableMask[] = {mutableBits, 0};
    uint64_t assignment[] = {0, 0};
    uint64_t start[] = {0, 0};
    success = 0;
    return talos_rt_v1_random_solve_wide_modes_state(
        context, bytes.data(), bytes.size(), start, mutableMask, 2, 0, attempts,
        state, 13, nullptr, 0, nullptr, 0, assignment, &success, &state);
  };
  uint32_t success;
  EXPECT_EQ(solve(3, 2, success), TALOS_RT_OUT_OF_RESOURCES);
  EXPECT_EQ(solve(3, 4, success), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(solve(1, 2, success), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
}

// IEEE 1800-2023 18.5.9, 18.6.1: the assignments left without a soft
// constraint that cannot hold have the same probability, and a search that
// stops before it has seen them all does not report that there is none.
TEST_F(RandSolveWideTest, DiscardedSoftLeavesAUniformChoice) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {2, 0}},
               {TALOS_RT_RANDOM_NE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {0}},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0}},
              TALOS_RT_RANDOM_PROGRAM_HAS_SOFT);
  uint64_t mutableMask[] = {3, 0};
  uint64_t assignment[] = {0, 0};
  uint32_t success = 0;
  uint64_t state = 67;
  unsigned counts[4] = {};
  for (uint64_t index = 0; index != 1200; ++index) {
    uint64_t start[] = {index % 4, 0};
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                  4, state, 13, nullptr, 0, nullptr, 0, assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ASSERT_LT(assignment[0], 4u);
    ++counts[assignment[0]];
  }
  EXPECT_EQ(counts[2], 0u);
  for (unsigned value : {0, 1, 3})
    EXPECT_NEAR(counts[value], 400, 80);

  uint64_t start[] = {0, 0};
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                2, state, 13, nullptr, 0, nullptr, 0, assignment, &success,
                &state),
            TALOS_RT_OUT_OF_RESOURCES);
}

TEST_F(RandSolveWideTest, DisableSoftUsesLiveConstraintMask) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {1, 0}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, 0, 63},
               {TALOS_RT_RANDOM_LOGICAL_OR_V1, 1},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 0}},
              TALOS_RT_RANDOM_PROGRAM_HAS_SOFT);
  for (uint64_t disabled : {UINT64_C(0), UINT64_C(1) << 63}) {
    uint64_t start[] = {2, 0};
    uint64_t mutableMask[] = {3, 0};
    uint64_t assignment[] = {0, 0};
    uint32_t success = 0;
    uint64_t nextState = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2,
                  disabled, 4, 67, 13, nullptr, 0, nullptr, 0, assignment,
                  &success, &nextState),
              TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
    EXPECT_EQ(assignment[0], disabled == 0 ? 2u : 1u);
    EXPECT_EQ(assignment[1], 0u);
    // The search draws among equally good candidates before it finds this one.
    EXPECT_EQ(nextState == 67u, disabled == 0);
  }
}

TEST_F(RandSolveWideTest, IntegralSystemFunctionsCountAcrossWordBoundaries) {
  struct Case {
    uint64_t low;
    uint64_t high;
    uint64_t ones;
    uint64_t logarithm;
  };
  for (Case test : {Case{0, 0, 0, 0}, Case{1, 0, 1, 0}, Case{0, 1, 1, 64},
                    Case{1, 1, 2, 65}, Case{0, UINT64_C(1) << 63, 1, 127},
                    Case{1, UINT64_C(1) << 63, 2, 128},
                    Case{UINT64_MAX, UINT64_MAX, 128, 128}}) {
    std::vector<uint8_t> bytes = program(
        128, 0,
        {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
         {TALOS_RT_RANDOM_COUNT_ONES_V1, 32},
         {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 32, 0, 0, 0, {test.ones}},
         {TALOS_RT_RANDOM_EQ_V1, 1},
         {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
         {TALOS_RT_RANDOM_CLOG2_V1, 32},
         {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 32, 0, 0, 0, {test.logarithm}},
         {TALOS_RT_RANDOM_EQ_V1, 1},
         {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
          TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
    uint64_t start[] = {test.low, test.high};
    uint64_t mutableMask[] = {0, 0};
    uint64_t assignment[] = {0, 0};
    uint32_t success = 0;
    uint64_t nextState = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                  1, 67, 13, nullptr, 0, nullptr, 0, assignment, &success,
                  &nextState),
              TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
    EXPECT_EQ(assignment[0], test.low);
    EXPECT_EQ(assignment[1], test.high);
    EXPECT_EQ(nextState, 67u);
  }
}

TEST_F(RandSolveWideTest, RejectsMalformedConstraintEnabledInstructions) {
  for (Instruction instruction :
       {Instruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 2},
        Instruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1,
                    TALOS_RT_RANDOM_INSTRUCTION_SIGNED},
        Instruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, 0, 64},
        Instruction{TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, 0, 0, 1}}) {
    std::vector<uint8_t> bytes =
        program(65, 0,
                {instruction,
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                  TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
    uint64_t start[] = {0, 0}, mutableMask[] = {3, 0}, assignment[] = {0, 0};
    uint32_t success = 1;
    uint64_t nextState = 0;
    EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                  4, 67, 13, nullptr, 0, nullptr, 0, assignment, &success,
                  &nextState),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(success, 0u);
  }
}

TEST_F(RandSolveWideTest, RejectsNonCanonicalLiteralPadding) {
  std::vector<uint8_t> bytes =
      program(65, 0,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 65},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 65, 0, 0, 0, {0, 2}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}});
  uint64_t start[] = {0, 0};
  uint64_t mutableMask[] = {UINT64_MAX, 1};
  uint64_t assignment[] = {UINT64_MAX, UINT64_MAX};
  uint32_t success = 1;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                2, 53, 9, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(nextState, 53u);
}

TEST_F(RandSolveWideTest, RejectsNonContiguousSoftPriorities) {
  std::vector<uint8_t> bytes =
      program(1, 0,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1, 1}},
              TALOS_RT_RANDOM_PROGRAM_HAS_SOFT);
  uint64_t start[] = {0};
  uint64_t mutableMask[] = {0};
  uint64_t assignment[] = {UINT64_MAX};
  uint32_t success = 1;
  uint64_t nextState = 0;
  EXPECT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 1, 0,
                1, 71, 15, nullptr, 0, nullptr, 0, assignment, &success,
                &nextState),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(nextState, 71u);
}

#ifdef TALOS_TEST_COMPILED_SAMPLER
static void checkGuardedFunctionStageCycle(talos_rt_context *context,
                                           uint32_t secondBlock,
                                           bool implicit) {
  // Both predicates are enabled, but a false state guard eliminates the second
  // atom and its y -> x function edge. The remaining x -> y ordering is legal.
  auto bytes =
      program(2, 4,
              {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, secondBlock}},
              TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                  TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                  TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                  TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS,
              {}, {{{1}, {2}, 0, implicit}, {{2}, {1}, secondBlock, implicit}},
              {}, {{1, {3}, {1}, 1}, {3, {3}, {2}, 3}});
  uint64_t start = 0, mask = 3, captures[] = {3, 1, 0, 0};
  uint32_t widths[] = {2, 2, 2, 2}, success = 0, complete = 0;
  uint64_t assignment = 0, remaining = 0, next = 0;
  if (!implicit) {
    EXPECT_EQ(talos_rt_v1_random_function_stage(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  17, 3, captures, 4, widths, 4, &assignment, &success, &next,
                  &remaining, &complete),
              TALOS_RT_INVALID_ARGUMENT);
    EXPECT_EQ(success, 0u);
    EXPECT_EQ(remaining, 0u);
    EXPECT_EQ(complete, 0u);
    EXPECT_EQ(next, 17u);
    EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
    return;
  }
  ASSERT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, captures, 4, widths, 4, &assignment, &success, &next,
                &remaining, &complete),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(remaining, 2u);
  EXPECT_EQ(complete, 0u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, captures, 4, widths, 4, &assignment, &success, &next),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);

  // Restoring that guarded atom makes the active graph cyclic. Report an
  // ordering error and leave every output and tentative RNG uncommitted.
  captures[2] = 3;
  captures[3] = 2;
  ASSERT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, captures, 4, widths, 4, &assignment, &success, &next,
                &remaining, &complete),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(remaining, 0u);
  EXPECT_EQ(complete, 0u);
  EXPECT_EQ(next, 17u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveWideTest, FunctionStageABIChecksOnlyLiveGuardedOrderEdges) {
  checkGuardedFunctionStageCycle(context, 1, true);
}

TEST_F(RandSolveWideTest, FunctionStageABIChecksGuardedCyclesWithinOneBlock) {
  checkGuardedFunctionStageCycle(context, 0, true);
}

TEST_F(RandSolveWideTest, GuardMasksDoNotHideExplicitCycleDeclarations) {
  checkGuardedFunctionStageCycle(context, 0, false);
}

TEST_F(RandSolveWideTest, GuardedFunctionEdgesKeepOnlyLiveSelectedBits) {
  // Inactive whole-b -> whole-a must not coalesce the two independent live
  // edges b[0] -> a[0] and a[1] -> b[1] into an artificial cycle.
  auto bytes = program(
      4, 6,
      {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
      TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
          TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
          TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
          TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS,
      {}, {{{12}, {3}, 0, true}, {{4}, {1}, 0, true}, {{2}, {8}, 0, true}}, {},
      {{1, {15}, {12}, 1}, {3, {5}, {4}, 3}, {5, {10}, {2}, 5}});
  uint64_t start = 0, mask = 15, captures[] = {0, 0, 5, 4, 10, 2};
  uint32_t widths[] = {4, 4, 4, 4, 4, 4}, success = 0, complete = 0;
  uint64_t assignment = 0, remaining = 0, next = 0;
  auto invoke = [&] {
    return talos_rt_v1_random_function_stage(
        context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17, 3,
        captures, 6, widths, 6, &assignment, &success, &next, &remaining,
        &complete);
  };
  ASSERT_EQ(invoke(), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(remaining, 9u);
  EXPECT_EQ(complete, 0u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
  captures[0] = 15;
  captures[1] = 12;
  ASSERT_EQ(invoke(), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(remaining, 0u);
  EXPECT_EQ(next, 17u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveWideTest, GuardedFunctionEdgesRetainPartiallyLiveTargets) {
  // b -> whole-a has only a[1] live outside function arguments: a[0] is
  // another argument of the same atom. Keep b -> a[1] before a[1] -> c;
  // full-mask containment would drop this edge and sample a[1] too early.
  auto bytes = program(4, 4,
                       {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                           TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS,
                       {}, {{{4}, {3}, 0, true}, {{2}, {8}, 0, true}}, {},
                       {{1, {7}, {5}, 1}, {3, {10}, {2}, 3}});
  uint64_t start = 0, mask = 15, captures[] = {7, 5, 10, 2};
  uint32_t widths[] = {4, 4, 4, 4}, success = 0, complete = 0;
  uint64_t assignment = 0, remaining = 0, next = 0;
  ASSERT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, captures, 4, widths, 4, &assignment, &success, &next,
                &remaining, &complete),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(remaining, 11u);
  EXPECT_EQ(complete, 0u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
}

TEST_F(RandSolveWideTest, FunctionEdgeOriginsPreserveSeparateArgumentPaths) {
  // An inactive whole-b -> a edge must not borrow combine(b[0], b[1])'s
  // identical union masks. Its live origin has separate argument paths,
  // allowing the explicit b[0] before b[1] projection within that stage.
  auto bytes = program(3, 4,
                       {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                           TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS,
                       {},
                       {{{2}, {4}, 0},
                        {{6}, {1}, 0, true, 2},
                        {{2}, {1}, 0, true, 4},
                        {{4}, {1}, 0, true, 4}},
                       {}, {{1, {7}, {6}, 1}, {3, {7}, {6}, 3}});
  uint64_t start = 0, mask = 7, captures[] = {0, 0, 7, 6};
  uint32_t widths[] = {3, 3, 3, 3}, success = 0, complete = 0;
  uint64_t assignment = 0, remaining = 0, next = 0;
  ASSERT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, captures, 4, widths, 4, &assignment, &success, &next,
                &remaining, &complete),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(remaining, 1u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_OK);
}

TEST_F(RandSolveWideTest, FunctionOriginsKeepTargetsUsedByAnotherCall) {
  // The same atom contains c -> b and b -> a. Both b and c are arguments,
  // but b's after-role must survive so c is sampled in the first stage.
  auto bytes = program(3, 0,
                       {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY,
                       {}, {{{4}, {2}, 0, true, 2}, {{2}, {1}, 0, true, 2}}, {},
                       {{1, {7}, {6}}});
  uint64_t start = 0, mask = 7, assignment = 0, remaining = 0, next = 0;
  uint32_t success = 0, complete = 0;
  ASSERT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, nullptr, 0, nullptr, 0, &assignment, &success, &next,
                &remaining, &complete),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(remaining, 3u);
  EXPECT_EQ(complete, 0u);
}

TEST_F(RandSolveWideTest, FunctionOriginsRetainCyclesWithinOneAtom) {
  auto bytes = program(2, 2,
                       {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                           TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS,
                       {}, {{{1}, {2}, 0, true, 2}, {{2}, {1}, 0, true, 2}}, {},
                       {{1, {3}, {3}, 1}});
  uint64_t start = 0, mask = 3, captures[] = {3, 3};
  uint32_t widths[] = {2, 2}, success = 1, complete = 1;
  uint64_t assignment = 0, remaining = 0, next = 0;
  ASSERT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, captures, 2, widths, 2, &assignment, &success, &next,
                &remaining, &complete),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(remaining, 0u);
  EXPECT_EQ(next, 17u);
  EXPECT_EQ(context->schedulerFinishStatus, TALOS_RT_FATAL);
}

TEST_F(RandSolveWideTest, RejectsMalformedFunctionEdgeOrigins) {
  auto reject = [&](uint32_t origin, bool implicit, uint32_t block) {
    auto bytes =
        program(2, 0,
                {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, 0, 0, 0, {1}},
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                    TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                    TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY,
                {}, {{{1}, {2}, block, implicit, origin}}, {}, {{1, {3}, {1}}});
    uint64_t start = 0, mask = 3, assignment = UINT64_MAX, remaining = 9,
             next = 0;
    uint32_t success = 1, complete = 1;
    EXPECT_EQ(talos_rt_v1_random_function_stage(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  17, 3, nullptr, 0, nullptr, 0, &assignment, &success, &next,
                  &remaining, &complete),
              TALOS_RT_INVALID_ARGUMENT);
    // Invalid metadata leaves the word buffers unpublished.
    EXPECT_EQ(assignment, UINT64_MAX);
    EXPECT_EQ(success, 0u);
    EXPECT_EQ(remaining, 9u);
    EXPECT_EQ(complete, 0u);
    EXPECT_EQ(next, 17u);
  };
  reject(3, true, 0);  // Beyond the instruction stream.
  reject(1, true, 0);  // A literal has no source record.
  reject(2, false, 0); // An explicit edge cannot name a function origin.
  reject(2, true, 1);  // Origin belongs to another constraint block.
}

TEST_F(RandSolveWideTest, FunctionStageABIValidatesAndClearsFailureOutputs) {
  constexpr uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                             TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                             TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY;
  auto bytes = program(1, 1,
                       {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}},
                       flags, {}, {}, {}, {{1, {1}, {1}}});
  uint64_t start = 0, mask = 1, capture = 0;
  uint32_t width = 1, success = 99, complete = 99;
  uint64_t assignment = 99, remaining = 99, next = 99;
  auto invoke = [&](uint64_t attempts) {
    return talos_rt_v1_random_function_stage(
        context, bytes.data(), bytes.size(), &start, &mask, 1, 0, attempts, 17,
        3, &capture, 1, &width, 1, &assignment, &success, &next, &remaining,
        &complete);
  };
  ASSERT_EQ(invoke(0), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(remaining, 0u);
  EXPECT_EQ(complete, 0u);
  EXPECT_EQ(next, 17u);

  ASSERT_EQ(invoke(1), TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(remaining, 0u);
  EXPECT_EQ(complete, 0u); // No remaining bits, but f(y) still needs checking.
  start = assignment;
  mask = remaining;
  ASSERT_EQ(invoke(1), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment, 0u);
  EXPECT_EQ(remaining, 0u);
  EXPECT_EQ(complete, 0u);
  EXPECT_EQ(next, 17u);
  capture = 1;
  ASSERT_EQ(invoke(1), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment, start);
  EXPECT_EQ(complete, 1u);

  auto valid = bytes;
  // Flags and compiled plan are mandatory, and invalid metadata never claims
  // completion. The regular whole-call API still accepts non-priority plans.
  bytes[20] &= ~TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY;
  EXPECT_EQ(invoke(1), TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(complete, 0u);
  bytes = valid;
  bytes.resize(bytes.size() - 1);
  EXPECT_EQ(invoke(1), TALOS_RT_INVALID_ARGUMENT);
  bytes = valid;
  EXPECT_EQ(talos_rt_v1_random_function_stage(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, 17,
                3, &capture, 1, &width, 1, &assignment, &success, &next,
                nullptr, &complete),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(RandSolveWideTest, FunctionStageABIResumesPartialSemanticDomains) {
  // An enum e has encodings 00 and 11; x == f(e[0]). Choosing the argument bit
  // first must retain the enum domain when only its upper bit remains mutable.
  auto bytes = program(3, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 2},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                           TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS,
                       {{0, 0, 2, 3, 0}, {0, 0, 2, 3, 3}},
                       {{{1}, {4}, UINT32_MAX, true}}, {}, {{3, {5}, {1}}});
  bool sawZero = false, sawOne = false;
  for (unsigned seed = 0; seed != 16; ++seed) {
    talos_rt_random_state_v1 rng;
    talos_rt_v1_random_state_seed(&rng, seed, 17);
    uint64_t start = 0, mask = 7, capture = 0;
    uint32_t width = 1, success = 0, complete = 0;
    uint64_t assignment = 0, remaining = 0, next = 0;
    auto invoke = [&] {
      return talos_rt_v1_random_function_stage(
          context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
          rng.state, rng.increment, &capture, 1, &width, 1, &assignment,
          &success, &next, &remaining, &complete);
    };
    ASSERT_EQ(invoke(), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ASSERT_EQ(complete, 0u);
    ASSERT_EQ(remaining, 6u);
    capture = assignment & 1;
    start = assignment;
    mask = remaining;
    rng.state = next;
    ASSERT_EQ(invoke(), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(complete, 1u);
    EXPECT_EQ(remaining, 0u);
    EXPECT_EQ(assignment, capture ? 7u : 0u);
    sawZero |= !capture;
    sawOne |= capture;
    EXPECT_EQ(next, rng.state); // The remaining bits are forced by the domain.
  }
  EXPECT_TRUE(sawZero);
  EXPECT_TRUE(sawOne);
}

talos::runtime::SamplerResult sampleFunctionStage(
    const std::vector<uint8_t> &bytes, const std::vector<uint64_t> &start,
    const std::vector<uint64_t> &mask, const std::vector<uint64_t> &captures,
    const std::vector<uint32_t> &widths, talos_rt_random_state_v1 &state,
    std::vector<uint64_t> &assignment,
    talos::runtime::FunctionStageSampleRequest &stage,
    uint64_t disabledBlocks = 0) {
  return talos::runtime::sampleRandomPlan(
      bytes.data(), bytes.size(), start.data(), mask.data(), start.size(),
      disabledBlocks, captures.data(), widths.data(), widths.size(),
      assignment.data(), &state, nullptr, 0, nullptr, nullptr, &stage);
}

TEST_F(RandSolveWideTest, PackedArgumentDrawFollowsOnlyEnabledRows) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  // f(v[0]) == 1, v[2:1] == 3, v[1:0] == 3. The second row
  // becomes relevant only after following the third row across bit 64.
  const auto bytes =
      program(66, 1,
              {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 64},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 0, {3}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 63},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 0, {3}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
              TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                  TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                  TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY,
              {}, {}, {},
              {{1, {UINT64_C(1) << 63, 0}, {UINT64_C(1) << 63, 0}},
               {5, {0, 3}, {0, 0}},
               {9, {UINT64_C(1) << 63, 1}, {0, 0}}},
              {{63, 3}});
  talos_rt_random_state_v1 state{17, 3};
  std::vector<uint64_t> mask{UINT64_C(1) << 63, 3}, result(2);
  FunctionStageSampleRequest stage;
  for (unsigned disabled : {0u, 2u}) {
    ASSERT_EQ(sampleFunctionStage(bytes, {0, 0}, mask, {0}, {64}, state, result,
                                  stage, disabled),
              SamplerResult::Satisfiable);
    EXPECT_EQ(stage.remainingMask,
              (std::vector<uint64_t>{0, disabled ? 3u : 0u}));
    if (!disabled)
      EXPECT_EQ(result, mask);
  }
}

TEST_F(RandSolveWideTest, FrozenFunctionInputAllowsPackedStage) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  // f(v[0]) == 1, v[1:0] == g(w). Bit 64 (w) is state and g(w) is 3.
  // Both bits of v must be fixed before evaluating f (18.5.11, 18.8).
  auto bytes =
      program(65, 2,
              {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 2, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
              TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                  TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                  TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY,
              {}, {}, {}, {{1, {1, 0}, {1, 0}}, {5, {3, 1}, {0, 1}}}, {{0, 2}});
  talos_rt_random_state_v1 state{17, 3};
  std::vector<uint64_t> result(2);
  FunctionStageSampleRequest stage;
  ASSERT_EQ(sampleFunctionStage(bytes, {0, 0}, {3, 0}, {0, 3}, {1, 2}, state,
                                result, stage),
            SamplerResult::Satisfiable);
  EXPECT_EQ(stage.remainingMask, (std::vector<uint64_t>{0, 0}));
  EXPECT_EQ(result[0], 3u);
}

TEST_F(RandSolveWideTest, YieldedFunctionStagesMatchWholeCallFailureSemantics) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  const uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                         TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY;
  const std::vector<uint64_t> lower{UINT64_MAX, UINT64_MAX, 3},
      argument{0, 0, 4}, all{UINT64_MAX, UINT64_MAX, 7};
  auto opaque = program(131, 1,
                        {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                         {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 130},
                         {TALOS_RT_RANDOM_EQ_V1, 1},
                         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                         {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                         {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                        flags, {}, {{argument, lower, 0, true}}, {},
                        {{3, all, argument}, {6, lower, {0, 0, 0}}});
  auto inlined = program(131, 0,
                         {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 130},
                          {TALOS_RT_RANDOM_CAST_V1, 130},
                          {TALOS_RT_RANDOM_EQ_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                          {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                         flags, {}, {{argument, lower, 0, true}});
  bool sawSuccess = false, sawFailure = false;
  for (unsigned seed = 0; seed != 32; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    const auto original = state;
    std::vector<uint64_t> start{17, 23, 2}, assignment(3, UINT64_MAX),
        captures(3, 0);
    FunctionStageSampleRequest stage;
    ASSERT_EQ(sampleFunctionStage(opaque, start, all, captures, {130}, state,
                                  assignment, stage),
              SamplerResult::Satisfiable);
    EXPECT_FALSE(stage.complete);
    EXPECT_EQ(stage.remainingMask, lower);
    EXPECT_EQ(assignment[0], start[0]);
    EXPECT_EQ(assignment[1], start[1]);
    EXPECT_EQ(assignment[2] & 3, start[2]);
    // Generated MLIR evaluates f(y) here, after y has been chosen and before
    // any x-only constraint is considered. Its result is a live state capture.
    captures[0] = (assignment[2] >> 2) & 1;
    const auto chosen = assignment;
    const auto afterArgument = state;
    auto status =
        sampleFunctionStage(opaque, chosen, stage.remainingMask, captures,
                            {130}, state, assignment, stage);
    uint64_t expected[3] = {}, expectedState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, inlined.data(), inlined.size(), start.data(),
                  all.data(), 3, 0, 1, original.state, original.increment,
                  nullptr, 0, nullptr, 0, expected, &success, &expectedState),
              TALOS_RT_OK);
    ASSERT_EQ(status, success ? SamplerResult::Satisfiable
                              : SamplerResult::Unsatisfiable);
    if (success) {
      sawSuccess = true;
      EXPECT_TRUE(stage.complete);
      EXPECT_EQ(stage.remainingMask, (std::vector<uint64_t>{0, 0, 0}));
      EXPECT_EQ(assignment, (std::vector<uint64_t>(expected, expected + 3)));
      EXPECT_EQ(state.state, expectedState);
    } else {
      sawFailure = true;
      EXPECT_EQ(assignment, chosen);
      EXPECT_EQ(state.state, afterArgument.state);
      EXPECT_EQ(stage.remainingMask, lower);
      EXPECT_FALSE(stage.complete);
      EXPECT_EQ(expectedState, afterArgument.state);
    }
  }
  EXPECT_TRUE(sawSuccess);
  EXPECT_TRUE(sawFailure);
}

TEST_F(RandSolveWideTest, FunctionPriorityFailureAdvancesPastRejectionDraws) {
  // IEEE 1800-2023 18.5.11, 18.14: stage 0 has non-power-of-two cardinality
  // (a < 129), so rejection sampling may consume multiple draws. A later stage
  // failure (b == f(a); b < 64) must retain those draws so consecutive calls
  // remain independent and match between whole-call and staged execution.
  const uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                         TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY;
  const std::vector<uint64_t> maskA{0xff}, maskB{0xff00}, maskAll{0xffff},
      zero{0};
  auto inlined = program(16, 0,
                         {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 0},
                          {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {129}},
                          {TALOS_RT_RANDOM_LT_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 8},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 0},
                          {TALOS_RT_RANDOM_EQ_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 8},
                          {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 1, {64}},
                          {TALOS_RT_RANDOM_LT_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 2}},
                         flags, {}, {{maskA, maskB, 1, true}}, {},
                         {{3, maskA, zero}, {7, maskAll, maskA}, {11, maskB, zero}});
  auto opaque = program(16, 1,
                        {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 0},
                         {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {129}},
                         {TALOS_RT_RANDOM_LT_V1, 1},
                         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                         {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 8},
                         {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 8, 0, 0},
                         {TALOS_RT_RANDOM_EQ_V1, 1},
                         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
                         {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8, 0, 8},
                         {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 1, {64}},
                         {TALOS_RT_RANDOM_LT_V1, 1},
                         {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 2}},
                        flags, {}, {{maskA, maskB, 1, true}}, {},
                        {{3, maskA, zero}, {7, maskAll, maskA}, {11, maskB, zero}});
  for (bool stepInitial : {true, false}) {
    talos_rt_random_state_v1 inlinedRng, stagedRng;
    talos_rt_v1_random_state_seed(&inlinedRng, 7, 17);
    stagedRng = inlinedRng;
    unsigned succeeded = 0, prevFailed = 0, failAfterFail = 0, totalFailed = 0;
    for (unsigned call = 0; call != 1024; ++call) {
      if (stepInitial) {
        (void)talos_rt_v1_random_state_next64(&inlinedRng);
        (void)talos_rt_v1_random_state_next64(&stagedRng);
      }
      uint64_t start = 0, mask = 0xffff, assignment = 0, nextInlined = 0;
      uint32_t okInlined = 0;
      ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                    context, inlined.data(), inlined.size(), &start, &mask, 1,
                    0, 1, inlinedRng.state, inlinedRng.increment, nullptr, 0,
                    nullptr, 0, &assignment, &okInlined, &nextInlined),
                TALOS_RT_OK);
      inlinedRng.state = nextInlined;

      uint64_t capture = 0, stage0Assign = 0, stage0Rem = 0, stage0Next = 0;
      uint32_t captureWidth = 8, stage0Ok = 0, stage0Done = 0;
      ASSERT_EQ(talos_rt_v1_random_function_stage(
                    context, opaque.data(), opaque.size(), &start, &mask, 1, 0,
                    1, stagedRng.state, stagedRng.increment, &capture, 1,
                    &captureWidth, 1, &stage0Assign, &stage0Ok, &stage0Next,
                    &stage0Rem, &stage0Done),
                TALOS_RT_OK);
      ASSERT_EQ(stage0Ok, 1u);
      ASSERT_EQ(stage0Done, 0u);
      capture = stage0Assign & 0xff;
      uint64_t stage1Assign = 0, stage1Rem = 0, stage1Next = 0;
      uint32_t stage1Ok = 0, stage1Done = 0;
      ASSERT_EQ(talos_rt_v1_random_function_stage(
                    context, opaque.data(), opaque.size(), &stage0Assign,
                    &stage0Rem, 1, 0, 1, stage0Next, stagedRng.increment,
                    &capture, 1, &captureWidth, 1, &stage1Assign, &stage1Ok,
                    &stage1Next, &stage1Rem, &stage1Done),
                TALOS_RT_OK);
      stagedRng.state = stage1Next;

      ASSERT_EQ(stage1Ok, okInlined);
      ASSERT_EQ(stagedRng.state, inlinedRng.state);
      if (okInlined) {
        ASSERT_EQ(stage1Done, 1u);
        EXPECT_EQ(stage1Assign, assignment);
        EXPECT_LT(assignment & 0xff, 64u);
        ++succeeded;
      } else {
        ASSERT_EQ(stage1Done, 0u);
        if (prevFailed)
          ++failAfterFail;
        ++totalFailed;
      }
      prevFailed = !okInlined;
    }
    // Exact rate is 64/129 (508.0 / 1024); replay bug yielded ~338 or 0.
    EXPECT_GT(succeeded, 450u);
    EXPECT_LT(succeeded, 570u);
    EXPECT_LT(failAfterFail * 100u, totalFailed * 60u);
  }
}

TEST_F(RandSolveWideTest, YieldedFunctionOnlyConstraintNeedsFinalEmptyStage) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  auto bytes = program(1, 1,
                       {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY,
                       {}, {}, {}, {{1, {1}, {1}}});
  talos_rt_random_state_v1 state{17, 3};
  std::vector<uint64_t> assignment{UINT64_MAX};
  FunctionStageSampleRequest stage;
  // f(y) == 1 cannot be checked with the placeholder before choosing y.
  ASSERT_EQ(
      sampleFunctionStage(bytes, {0}, {1}, {0}, {64}, state, assignment, stage),
      SamplerResult::Satisfiable);
  EXPECT_EQ(stage.remainingMask, std::vector<uint64_t>{0});
  EXPECT_FALSE(stage.complete);
  auto chosen = assignment;
  auto afterArgument = state;
  // An empty remaining mask is not permission to commit: f(y) may fail.
  ASSERT_EQ(sampleFunctionStage(bytes, chosen, stage.remainingMask, {0}, {64},
                                state, assignment, stage),
            SamplerResult::Unsatisfiable);
  EXPECT_EQ(assignment, chosen);
  EXPECT_EQ(state.state, afterArgument.state);
  EXPECT_FALSE(stage.complete);
  ASSERT_EQ(sampleFunctionStage(bytes, chosen, stage.remainingMask, {1}, {64},
                                state, assignment, stage),
            SamplerResult::Satisfiable);
  EXPECT_TRUE(stage.complete);
  EXPECT_EQ(assignment, chosen);
  EXPECT_EQ(state.state, afterArgument.state);
}

TEST_F(RandSolveWideTest, YieldedThreeStageChainPreservesExplicitProjections) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  // c/d -> b=f(c,d) -> a=g(b), with c solved before d under !(c && d).
  // Explicit ordering makes (c,d) conditionally uniform, so compare exact
  // replay against the existing all-in-one sampler rather than just checking
  // legal assignments. The fields deliberately cross three machine words.
  const uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                         TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY;
  const std::vector<uint64_t> a{1, 0, 0}, b{0, 2, 0}, c{0, 0, 1}, d{0, 0, 4},
      cd{0, 0, 5}, bcd{0, 2, 5}, ab{1, 2, 0}, all{1, 2, 5}, zero{0, 0, 0};
  const std::vector<SolveBeforeEdge> edges{
      {c, d, 0}, {c, b, 1, true}, {d, b, 1, true}, {b, a, 2, true}};
  auto opaque =
      program(131, 2,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 128},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 130},
               {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
               {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 65},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 2}},
              flags, {}, edges, {}, {{4, cd, zero}, {8, bcd, cd}, {12, ab, b}});
  auto inlined = program(131, 0,
                         {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 128},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 130},
                          {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
                          {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 65},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 128},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 130},
                          {TALOS_RT_RANDOM_BIT_XOR_V1, 1},
                          {TALOS_RT_RANDOM_EQ_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
                          {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 65},
                          {TALOS_RT_RANDOM_EQ_V1, 1},
                          {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 2}},
                         flags, {}, edges);
  for (unsigned seed = 0; seed != 16; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    const auto original = state;
    const std::vector<uint64_t> start{19, 23, 3};
    std::vector<uint64_t> assignment(3, UINT64_MAX), captures{0, 0};
    FunctionStageSampleRequest stage;
    ASSERT_EQ(sampleFunctionStage(opaque, start, all, captures, {64, 64}, state,
                                  assignment, stage),
              SamplerResult::Satisfiable);
    EXPECT_EQ(stage.remainingMask, ab);
    EXPECT_FALSE(stage.complete);
    EXPECT_EQ(assignment[0], start[0]);
    EXPECT_EQ(assignment[1], start[1]);
    const auto sampled = state;
    captures[0] = (assignment[2] ^ (assignment[2] >> 2)) & 1;
    auto chosen = assignment;
    ASSERT_EQ(sampleFunctionStage(opaque, chosen, stage.remainingMask, captures,
                                  {64, 64}, state, assignment, stage),
              SamplerResult::Satisfiable);
    EXPECT_EQ(stage.remainingMask, a);
    EXPECT_FALSE(stage.complete);
    EXPECT_EQ(assignment[0], start[0]);
    EXPECT_EQ((assignment[1] >> 1) & 1, captures[0]);
    captures[1] = (assignment[1] >> 1) & 1;
    chosen = assignment;
    ASSERT_EQ(sampleFunctionStage(opaque, chosen, stage.remainingMask, captures,
                                  {64, 64}, state, assignment, stage),
              SamplerResult::Satisfiable);
    EXPECT_EQ(stage.remainingMask, zero);
    EXPECT_TRUE(stage.complete);
    EXPECT_EQ(assignment[0] & 1, captures[1]);
    EXPECT_EQ(state.state, sampled.state);
    uint64_t expected[3] = {}, expectedState = 0;
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, inlined.data(), inlined.size(), start.data(),
                  all.data(), 3, 0, 1, original.state, original.increment,
                  nullptr, 0, nullptr, 0, expected, &success, &expectedState),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(assignment, std::vector<uint64_t>(expected, expected + 3));
    EXPECT_EQ(state.state, expectedState);
    for (size_t word = 0; word != start.size(); ++word)
      EXPECT_EQ(assignment[word] & ~all[word], start[word] & ~all[word]);
  }
}

TEST_F(RandSolveWideTest, YieldedFunctionStagesKeepPreferencesIndependent) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  auto bytes = program(2, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, UINT32_MAX, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, UINT32_MAX, 1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOFT,
                       {}, {{{2}, {1}, 0, true}}, {},
                       {{1, {2}, {0}}, {5, {3}, {2}}, {8, {1}, {0}}});
  talos_rt_random_state_v1 state{17, 3};
  std::vector<uint64_t> assignment{UINT64_MAX};
  FunctionStageSampleRequest stage;
  ASSERT_EQ(
      sampleFunctionStage(bytes, {0}, {3}, {0}, {64}, state, assignment, stage),
      SamplerResult::Satisfiable);
  EXPECT_EQ(assignment[0], 2u);
  EXPECT_EQ(stage.remainingMask, std::vector<uint64_t>{1});
  EXPECT_FALSE(stage.complete);
  const auto chosen = assignment;
  ASSERT_EQ(sampleFunctionStage(bytes, chosen, stage.remainingMask, {1}, {64},
                                state, assignment, stage),
            SamplerResult::Satisfiable);
  EXPECT_EQ(assignment[0], 3u);
  EXPECT_TRUE(stage.complete);
}

TEST_F(RandSolveWideTest, YieldedFunctionStagesRespectDynamicGuardInventories) {
  using talos::runtime::FunctionStageSampleRequest;
  using talos::runtime::SamplerResult;
  auto bytes = program(2, 4,
                       {{TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, 0, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY |
                           TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS,
                       {}, {{{2}, {1}, 0, true}}, {}, {{5, {3}, {2}, 3}});
  talos_rt_random_state_v1 state{17, 3};
  std::vector<uint64_t> assignment{UINT64_MAX};
  FunctionStageSampleRequest stage;
  ASSERT_EQ(sampleFunctionStage(bytes, {0}, {3}, {0, 0, 0, 0}, {64, 64, 64, 64},
                                state, assignment, stage),
            SamplerResult::Satisfiable);
  EXPECT_TRUE(stage.complete);
  EXPECT_EQ(stage.remainingMask, std::vector<uint64_t>{0});
  ASSERT_EQ(sampleFunctionStage(bytes, {0}, {3}, {0, 1, 3, 2}, {64, 64, 64, 64},
                                state, assignment, stage),
            SamplerResult::Satisfiable);
  EXPECT_FALSE(stage.complete);
  EXPECT_EQ(stage.remainingMask, std::vector<uint64_t>{1});
  const auto chosen = assignment;
  const uint64_t argument = assignment[0] >> 1;
  ASSERT_EQ(sampleFunctionStage(bytes, chosen, stage.remainingMask,
                                {argument, 1, 3, 2}, {64, 64, 64, 64}, state,
                                assignment, stage),
            SamplerResult::Satisfiable);
  EXPECT_EQ(assignment[0], argument * 3);
  EXPECT_TRUE(stage.complete);
}

TEST_F(RandSolveWideTest, FunctionArgumentStagesPreserveWideFailureSemantics) {
  auto bytes = program(131, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 130},
                        {TALOS_RT_RANDOM_CAST_V1, 130},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                        {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, 1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY,
                       {}, {{{0, 0, 4}, {UINT64_MAX, UINT64_MAX, 3}, 0, true}});
  unsigned accepted = 0;
  uint64_t start[] = {0, 0, 0}, mask[] = {UINT64_MAX, UINT64_MAX, 7};
  for (unsigned seed = 0; seed != 128; ++seed) {
    talos_rt_random_state_v1 state;
    talos_rt_v1_random_state_seed(&state, seed, 17);
    uint64_t original = state.state, assignment[3] = {};
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mask, 3, 0, 1,
                  state.state, state.increment, nullptr, 0, nullptr, 0,
                  assignment, &success, &state.state),
              TALOS_RT_OK);
    EXPECT_EQ(assignment[0] | assignment[1] | assignment[2], 0u);
    if (success) {
      ++accepted;
    } else {
      talos_rt_random_state_v1 expected{original, state.increment};
      (void)talos_rt_v1_random_state_next64(&expected);
      EXPECT_EQ(state.state, expected.state);
    }
  }
  EXPECT_GT(accepted, 40u);
  EXPECT_LT(accepted, 88u);
}

TEST_F(RandSolveWideTest, OrderedProjectionSpansWordsAndHonorsModes) {
  auto bytes = program(131, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 130},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 130},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 130},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE,
                       {}, {{{0, 0, 4}, {UINT64_MAX, UINT64_MAX, 3}, 0}});
  uint64_t start[] = {0, 0, 0}, mutableMask[] = {UINT64_MAX, UINT64_MAX, 7};
  uint64_t captures[] = {7, UINT64_C(0x123456789abcdef0), 2},
           assignment[3] = {};
  uint32_t widths[] = {130}, success = 0;
  uint64_t state = 71;
  auto solve = [&](uint64_t disabled) {
    return talos_rt_v1_random_solve_wide_modes_state(
        context, bytes.data(), bytes.size(), start, mutableMask, 3, disabled, 1,
        state, 15, captures, 3, widths, 1, assignment, &success, &state);
  };
  unsigned guardTrue = 0;
  uint64_t ones[3] = {}, zeros[3] = {};
  for (unsigned iteration = 0; iteration != 128; ++iteration) {
    captures[0] = iteration & 1 ? 11 : 7;
    ASSERT_EQ(solve(0), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    if (assignment[2] & 4) {
      ++guardTrue;
      EXPECT_EQ(assignment[0], captures[0]);
      EXPECT_EQ(assignment[1], captures[1]);
      EXPECT_EQ(assignment[2] & 3, captures[2]);
    } else {
      for (unsigned word = 0; word != 3; ++word) {
        ones[word] |= assignment[word];
        zeros[word] |= ~assignment[word];
      }
    }
    EXPECT_EQ(assignment[2] & ~uint64_t{7}, 0u);
  }
  EXPECT_GT(guardTrue, 32u);
  EXPECT_LT(guardTrue, 96u);
  EXPECT_EQ(ones[0], UINT64_MAX);
  EXPECT_EQ(ones[1], UINT64_MAX);
  EXPECT_EQ(ones[2] & 3, 3u);
  EXPECT_EQ(zeros[0], UINT64_MAX);
  EXPECT_EQ(zeros[1], UINT64_MAX);
  EXPECT_EQ(zeros[2] & 3, 3u);
  // Disabling the ordering block restores the ordinary joint distribution.
  for (unsigned iteration = 0; iteration != 16; ++iteration) {
    ASSERT_EQ(solve(1), TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(assignment[2] & 4, 0u);
  }
  // Freezing the guard leaves exactly one completion and consumes no draw.
  start[2] = 4;
  mutableMask[2] = 3;
  uint64_t unchanged = state;
  ASSERT_EQ(solve(0), TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], captures[0]);
  EXPECT_EQ(assignment[1], captures[1]);
  EXPECT_EQ(assignment[2], 4 | captures[2]);
  EXPECT_EQ(state, unchanged);
}

TEST_F(RandSolveWideTest, OrderedDomainsFollowVariableLengthEdges) {
  auto bytes = program(65, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 64},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                           TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS,
                       {{0, 0, 32, UINT32_MAX, 7}, {0, 0, 32, UINT32_MAX, 11}},
                       {{{0, 1}, {UINT64_MAX, 0}}});
  uint64_t start[] = {0, 0}, mutableMask[] = {UINT64_MAX, 1};
  uint64_t capture = 7, assignment[2] = {}, state = 71;
  uint32_t width = 32, success = 0;
  unsigned guardTrue = 0;
  for (unsigned iteration = 0; iteration != 64; ++iteration) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 2, 0,
                  1, state, 15, &capture, 1, &width, 1, assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_TRUE(uint32_t(assignment[0]) == 7 || uint32_t(assignment[0]) == 11);
    if (assignment[1]) {
      ++guardTrue;
      EXPECT_EQ(uint32_t(assignment[0]), 7u);
    }
  }
  EXPECT_GT(guardTrue, 16u);
  EXPECT_LT(guardTrue, 48u);
}

TEST_F(RandSolveWideTest, UniformSparseComponentWithWideFreeAndFrozenFields) {
  auto bytes = program(192, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 32},
                        {TALOS_RT_RANDOM_MUL_V1, 32},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32, 0, 0},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  uint64_t start[] = {0, 0, UINT64_C(0x1234567800000000)};
  uint64_t mutableMask[] = {UINT64_MAX, UINT64_MAX, UINT32_MAX};
  uint64_t captures[] = {49}, assignment[3] = {};
  uint32_t widths[] = {32}, success = 0;
  uint64_t state = 71;
  uint32_t seen = 0;
  uint64_t freeOnes = 0, freeZeros = 0;
  for (unsigned iteration = 0; iteration != 64; ++iteration) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 3, 0,
                  1, state, 15, captures, 1, widths, 1, assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    uint32_t root = assignment[0];
    EXPECT_EQ(uint32_t(uint64_t(root) * root), 49u);
    EXPECT_EQ(assignment[2] >> 32, UINT64_C(0x12345678));
    if (root == 7)
      seen |= 1;
    else if (root == UINT32_C(0x7ffffff9))
      seen |= 2;
    else if (root == UINT32_C(0x80000007))
      seen |= 4;
    else if (root == UINT32_C(0xfffffff9))
      seen |= 8;
    freeOnes |= assignment[1];
    freeZeros |= ~assignment[1];
  }
  EXPECT_EQ(seen, 15u);
  EXPECT_EQ(freeOnes, UINT64_MAX);
  EXPECT_EQ(freeZeros, UINT64_MAX);
  captures[0] = 2;
  uint64_t unchanged = state;
  ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mutableMask, 3, 0,
                1, state, 15, captures, 1, widths, 1, assignment, &success,
                &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(state, unchanged);
  EXPECT_EQ(assignment[0] | assignment[1] | assignment[2], 0u);
}

TEST_F(RandSolveWideTest, RanksLargeFreeCubeAroundFrozenGaps) {
  auto bytes = program(513, 1,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 512},
                        {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, 0, 0},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  uint64_t start[9] = {}, mutableMask[9], assignment[9] = {};
  std::fill_n(mutableMask, 8, UINT64_MAX);
  mutableMask[8] = 1;
  start[4] = UINT64_C(0x12345678abcdef01);
  mutableMask[4] = 0;
  uint64_t state = 71, capture = 0, freeOnes = 0, freeZeros = 0;
  uint32_t captureWidth = 1, success = 0;
  // One constrained bit and 448 free bits, separated by a frozen word.
  // Local input order crosses a radix byte boundary and has a gap; both the
  // rank cardinality and returned rank exceed the inline count storage.
  for (unsigned iteration = 0; iteration != 64; ++iteration) {
    capture = iteration & 1;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mutableMask, 9, 0,
                  1, state, 15, &capture, 1, &captureWidth, 1, assignment,
                  &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(assignment[8], capture);
    EXPECT_EQ(assignment[4], start[4]);
    freeOnes |= assignment[1];
    freeZeros |= ~assignment[1];
  }
  EXPECT_EQ(freeOnes, UINT64_MAX);
  EXPECT_EQ(freeZeros, UINT64_MAX);
}

TEST_F(RandSolveWideTest, SolvesWideSystemFunctionsWithCaptureBoundaries) {
  std::vector<uint8_t> bytes =
      program(128, 2,
              {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
               {TALOS_RT_RANDOM_COUNT_ONES_V1, 32},
               {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 32, 0, 0, 0, {1}},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
               {TALOS_RT_RANDOM_CLOG2_V1, 32},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 32, 0, 0},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
               {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 128},
               {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 128, 0, 1},
               {TALOS_RT_RANDOM_EQ_V1, 1},
               {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
              TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  uint64_t start[] = {0, 0}, mutableMask[] = {UINT64_MAX, UINT64_MAX};
  uint64_t captures[] = {96, 0, uint64_t{1} << 32};
  uint32_t captureWidths[] = {32, 128};
  uint64_t assignment[] = {0, 0}, nextState = 0;
  uint32_t success = 0;
  auto solve = [&] {
    return talos_rt_v1_random_solve_wide_modes_state(
        context, bytes.data(), bytes.size(), start, mutableMask, 2, 0, 1, 71,
        15, captures, 3, captureWidths, 2, assignment, &success, &nextState);
  };
  ASSERT_EQ(solve(), TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], 0u);
  EXPECT_EQ(assignment[1], uint64_t{1} << 32);
  EXPECT_EQ(nextState, 71u);
  // Freezing the required bit at zero makes the relation unsatisfiable.
  mutableMask[1] ^= uint64_t{1} << 32;
  ASSERT_EQ(solve(), TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(assignment[0], 0u);
  EXPECT_EQ(assignment[1], 0u);
  EXPECT_EQ(nextState, 71u);
}

TEST_F(RandSolveWideTest, WeightedWideMassIgnoresCompanionMultiplicity) {
  // A 129-bit companion has 2^129 completions for x=0, one for x=1.
  // The wide unsigned weights 2^64 and 3*2^64 still require x's ratio 1:3.
  auto bytes = program(
      130, 2,
      {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1},
       {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
       {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 129, 0, 1},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 129, 0, 0, 0, {0, 0, 0}},
       {TALOS_RT_RANDOM_EQ_V1, 1},
       {TALOS_RT_RANDOM_LOGICAL_OR_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX},
       {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 129, 0, 0},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 129, 0, 0, 0, {0, 0, 0}},
       {TALOS_RT_RANDOM_GT_V1, 1},
       {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 129, 0, 1},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 129, 0, 0, 0, {0, 0, 0}},
       {TALOS_RT_RANDOM_GT_V1, 1},
       {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}},
      TALOS_RT_RANDOM_PROGRAM_HAS_DIST | TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED,
      {}, {},
      {{0, UINT32_MAX, 0, 1, 0, 1, 0, 0, TALOS_RT_RANDOM_DIST_RAW_WEIGHT},
       {0, UINT32_MAX, 0, 1, 1, 1, 1, 1, TALOS_RT_RANDOM_DIST_RAW_WEIGHT}});
  uint64_t start[] = {0, 0, 0}, mask[] = {UINT64_MAX, UINT64_MAX, 3};
  uint64_t captures[] = {0, 1, 0, 0, 3, 0}, assignment[3] = {};
  uint32_t widths[] = {129, 129}, success = 0;
  uint64_t state = 713, companionSeen = 0;
  unsigned ones = 0;
  for (unsigned draw = 0; draw != 192; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start, mask, 3, 0, 1,
                  state, 15, captures, 6, widths, 2, assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    if (assignment[0] & 1) {
      ++ones;
      EXPECT_EQ(assignment[0], 1u);
      EXPECT_EQ(assignment[1], 0u);
      EXPECT_EQ(assignment[2], 0u);
    } else {
      companionSeen |= assignment[1];
    }
  }
  EXPECT_GT(ones, 118u);
  EXPECT_LT(ones, 173u);
  EXPECT_EQ(companionSeen, UINT64_MAX);
}

TEST_F(RandSolveWideTest, WeightedFull64BitRangeAndLargeMassNeverOverflow) {
  // :/ can describe a full 2^64 range, and := mass can exceed 128 bits.
  // Other constraints leave only the value 3; weights cannot make it fail.
  for (bool perRange : {false, true}) {
    uint32_t flags = TALOS_RT_RANDOM_DIST_RAW_WEIGHT |
                     (perRange ? TALOS_RT_RANDOM_DIST_PER_RANGE : 0u);
    auto bytes =
        program(64, 1,
                {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 64},
                 {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, 0, 0, 0, {3}},
                 {TALOS_RT_RANDOM_EQ_V1, 1},
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX},
                 {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 129},
                 {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 129, 0, 0, 0, {0, 0, 0}},
                 {TALOS_RT_RANDOM_GT_V1, 1},
                 {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}},
                TALOS_RT_RANDOM_PROGRAM_HAS_DIST |
                    TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED,
                {}, {}, {{0, UINT32_MAX, 0, 64, 0, 0, 0, 0, flags}});
    uint64_t start = 0, mask = UINT64_MAX,
             captures[] = {UINT64_MAX, UINT64_MAX, 1};
    uint64_t assignment = 0, state = 713;
    uint32_t width = 129, success = 0;
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  state, 15, captures, 3, &width, 1, &assignment, &success,
                  &state),
              TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
    EXPECT_EQ(assignment, 3u);
  }
}

TEST_F(RandSolveWideTest, RetainsMoreThanSixtyFourSoftPriorities) {
  // IEEE 1800-2023 18.5.13.1 places no bound on the number of soft
  // constraints: 70 preferences that each set one bit are all retained except
  // the one a hard constraint contradicts.
  std::vector<Instruction> instructions = {
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, 5},
      {TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}};
  for (uint32_t priority = 0; priority != 70; ++priority) {
    instructions.push_back({TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 1, 0, priority});
    instructions.push_back(
        {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, UINT32_MAX, priority});
  }
  auto bytes = program(70, 0, instructions,
                       TALOS_RT_RANDOM_PROGRAM_HAS_SOFT |
                           TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  uint64_t start[] = {0, 0}, mask[] = {UINT64_MAX, 63}, assignment[2] = {};
  uint64_t state = 713;
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), start, mask, 2, 0, 1,
                state, 15, nullptr, 0, nullptr, 0, assignment, &success,
                &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(assignment[0], ~(uint64_t{1} << 5));
  EXPECT_EQ(assignment[1], 63u);
}

TEST_F(RandSolveWideTest, WeightedExpressionTargetWeighsEachValue) {
  // IEEE 1800-2023 18.5.3: (a + b) dist {0 := 1, [1:6] :/ 1} over two 2-bit
  // fields weighs values of the expression, not (a, b) pairs: the value 3
  // has four witnesses and 6 has one, yet both get 1/12 of the draws.
  std::vector<Instruction> sum = {
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {3}},
      {TALOS_RT_RANDOM_BIT_AND_V1, 4},
      {TALOS_RT_RANDOM_CAST_V1, 3},
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {2}},
      {TALOS_RT_RANDOM_SHIFT_RIGHT_V1, 4},
      {TALOS_RT_RANDOM_CAST_V1, 3},
      {TALOS_RT_RANDOM_ADD_V1, 3}};
  std::vector<Instruction> instructions = sum;
  instructions.push_back({TALOS_RT_RANDOM_PUSH_LITERAL_V1, 3, 0, 0, 0, {6}});
  instructions.push_back({TALOS_RT_RANDOM_LE_V1, 1});
  instructions.push_back({TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX});
  instructions.push_back({TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 64});
  instructions.push_back({TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, 0, 0, 0, {0}});
  instructions.push_back({TALOS_RT_RANDOM_GT_V1, 1});
  instructions.push_back({TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX});
  instructions.insert(instructions.end(), sum.begin(), sum.end());
  for (uint32_t bit = 0; bit != 3; ++bit)
    instructions.push_back(
        {TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1, 3, 0, 0, bit});
  uint32_t target =
      TALOS_RT_RANDOM_DIST_RAW_WEIGHT | TALOS_RT_RANDOM_DIST_EXPRESSION_TARGET;
  auto bytes = program(4, 1, instructions,
                       TALOS_RT_RANDOM_PROGRAM_HAS_DIST |
                           TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED,
                       {}, {},
                       {{0, UINT32_MAX, 0, 3, 0, 1, 0, 0, target},
                        {0, UINT32_MAX, 0, 3, 1, 6, 1, 0,
                         target | TALOS_RT_RANDOM_DIST_PER_RANGE}});
  uint64_t start = 0, mask = 15, weight = 1, assignment = 0, state = 713;
  uint32_t width = 64, success = 0;
  unsigned values[8] = {};
  for (unsigned draw = 0; draw != 1200; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  state, 15, &weight, 1, &width, 1, &assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ASSERT_LT(assignment, 16u);
    ++values[(assignment & 3) + (assignment >> 2)];
  }
  EXPECT_EQ(values[7], 0u);
  EXPECT_GT(values[0], 530u);
  EXPECT_LT(values[0], 670u);
  for (unsigned value : {3u, 6u}) {
    EXPECT_GT(values[value], 65u);
    EXPECT_LT(values[value], 140u);
  }
}

TEST_F(RandSolveWideTest, WeightedProjectionNormalizesHugeLegalCardinalities) {
  // The full-range item has 2^64-1 legal values after excluding zero, yet
  // retains the same :/ mass as singleton 1. This exercises a large exact
  // denominator and overlapping contributions without traversing the domain.
  uint32_t raw =
      TALOS_RT_RANDOM_DIST_RAW_WEIGHT | TALOS_RT_RANDOM_DIST_PER_RANGE;
  auto bytes = program(
      64, 1,
      {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 64},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, 0, 0, 0, {0}},
       {TALOS_RT_RANDOM_NE_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX},
       {TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 129},
       {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 129, 0, 0, 0, {0, 0, 0}},
       {TALOS_RT_RANDOM_GT_V1, 1},
       {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, UINT32_MAX}},
      TALOS_RT_RANDOM_PROGRAM_HAS_DIST | TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED,
      {}, {},
      {{0, UINT32_MAX, 0, 64, 0, 0, 0, 0, raw},
       {0, UINT32_MAX, 0, 64, 1, 1, 1, 0, raw}});
  uint64_t start = 0, mask = UINT64_MAX,
           captures[] = {UINT64_MAX, UINT64_MAX, 1};
  uint64_t assignment = 0, state = 713, otherBits = 0;
  uint32_t width = 129, success = 0;
  unsigned ones = 0;
  for (unsigned draw = 0; draw != 64; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  state, 15, captures, 3, &width, 1, &assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ASSERT_NE(assignment, 0u);
    ones += assignment == 1;
    otherBits |= assignment;
  }
  EXPECT_GT(ones, 14u);
  EXPECT_LT(ones, 50u);
  EXPECT_EQ(otherBits, UINT64_MAX);
}

// IEEE 1800-2023 18.5.9: independent fields are sampled apart. One diagram
// over their interleaved bits multiplied the states of every comparison, so
// 64 range-constrained fields could not finish; apart, they are linear.
TEST_F(RandSolveWideTest, SamplesIndependentFieldsApart) {
  constexpr unsigned fields = 64, fieldWidth = 16;
  std::vector<Instruction> instructions;
  for (unsigned field = 0; field != fields; ++field) {
    instructions.push_back(
        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, fieldWidth, 0, field * fieldWidth});
    instructions.push_back(
        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, fieldWidth, 0, 0, 0, {1000}});
    instructions.push_back({TALOS_RT_RANDOM_LT_V1, 1});
    if (field)
      instructions.push_back({TALOS_RT_RANDOM_LOGICAL_AND_V1, 1});
  }
  instructions.push_back({TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                          TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1});
  auto bytes = program(fields * fieldWidth, 0, instructions,
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  constexpr size_t words = fields * fieldWidth / 64;
  std::vector<uint64_t> start(words, 0), mask(words, UINT64_MAX),
      assignment(words, 0);
  std::vector<std::set<uint64_t>> seen(fields);
  uint64_t state = 71;
  uint32_t success = 0;
  for (unsigned draw = 0; draw != 16; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), start.data(),
                  mask.data(), words, 0, 1, state, 15, nullptr, 0, nullptr, 0,
                  assignment.data(), &success, &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    for (unsigned field = 0; field != fields; ++field) {
      uint64_t value =
          (assignment[field * fieldWidth / 64] >> (field * fieldWidth % 64)) &
          0xffff;
      EXPECT_LT(value, 1000u);
      seen[field].insert(value);
    }
  }
  for (const auto &values : seen)
    EXPECT_GT(values.size(), 1u);
}

// A uniform choice from a product of independent relations is a uniform
// choice from each, and an unconstrained field stays uniform alongside them.
TEST_F(RandSolveWideTest, IndependentComponentsStayJointlyUniform) {
  auto bytes = program(6, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 0, {0}},
                        {TALOS_RT_RANDOM_NE_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 2, 0, 2},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 2, 0, 0, 0, {3}},
                        {TALOS_RT_RANDOM_NE_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  uint64_t start = 0, mask = 0x3f, assignment = 0, state = 71;
  uint32_t success = 0;
  unsigned pairs[16] = {}, free[4] = {};
  for (unsigned draw = 0; draw != 9000; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  state, 15, nullptr, 0, nullptr, 0, &assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    ++pairs[assignment & 15];
    ++free[assignment >> 4];
  }
  for (unsigned a = 0; a != 4; ++a)
    for (unsigned b = 0; b != 4; ++b) {
      unsigned count = pairs[a | (b << 2)];
      if (a == 0 || b == 3) {
        EXPECT_EQ(count, 0u);
      } else {
        EXPECT_GT(count, 800u);
        EXPECT_LT(count, 1200u);
      }
    }
  for (unsigned count : free) {
    EXPECT_GT(count, 1950u);
    EXPECT_LT(count, 2550u);
  }
}

// The dynamic array shape: a size solved first (18.5.7.1) guards each
// element's constraint. Projecting onto the size eliminates every element
// apart; once the size is chosen, the elements separate again.
TEST_F(RandSolveWideTest, SizeLayerSeparatesGuardedElements) {
  std::vector<Instruction> instructions{
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {3}},
      {TALOS_RT_RANDOM_LE_V1, 1},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
       TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}};
  for (unsigned element = 0; element != 3; ++element) {
    instructions.push_back(
        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {element}});
    instructions.push_back({TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4});
    instructions.push_back({TALOS_RT_RANDOM_LT_V1, 1});
    instructions.push_back(
        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4, 0, 4 + 4 * element});
    instructions.push_back({TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {5}});
    instructions.push_back({TALOS_RT_RANDOM_LT_V1, 1});
    instructions.push_back({TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1});
    if (element)
      instructions.push_back({TALOS_RT_RANDOM_LOGICAL_AND_V1, 1});
  }
  instructions.push_back({TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                          TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1});
  auto bytes = program(16, 0, instructions,
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE,
                       {}, {{{0xf}, {0xfff0}}});
  uint64_t start = 0, mask = 0xffff, assignment = 0, state = 71;
  uint32_t success = 0;
  unsigned sizes[4] = {}, unguardedLarge = 0, unguarded = 0;
  for (unsigned draw = 0; draw != 4000; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  state, 15, nullptr, 0, nullptr, 0, &assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    uint64_t size = assignment & 0xf;
    ASSERT_LE(size, 3u);
    ++sizes[size];
    for (unsigned element = 0; element != 3; ++element) {
      uint64_t value = (assignment >> (4 + 4 * element)) & 0xf;
      if (element < size) {
        EXPECT_LT(value, 5u);
      } else {
        ++unguarded;
        unguardedLarge += value >= 5;
      }
    }
  }
  // The size is uniform over its own legal values, not weighted by how many
  // element completions each one has.
  for (unsigned count : sizes) {
    EXPECT_GT(count, 850u);
    EXPECT_LT(count, 1150u);
  }
  EXPECT_GT(unguardedLarge * 16, unguarded * 10);
  EXPECT_LT(unguardedLarge * 16, unguarded * 12);
}

// A guarded element whose body excludes some sizes restricts the size layer:
// eliminating it does not leave a true projection, so it is not a free field
// and the projection keeps it. (1 < s) -> (e < s - 2) excludes s == 2.
TEST_F(RandSolveWideTest, SizeLayerKeepsGuardsThatRestrictIt) {
  auto bytes = program(8, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {3}},
                        {TALOS_RT_RANDOM_LE_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
                        {TALOS_RT_RANDOM_LT_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4, 0, 4},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {2}},
                        {TALOS_RT_RANDOM_SUB_V1, 4},
                        {TALOS_RT_RANDOM_LT_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                           TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE,
                       {}, {{{0xf}, {0xf0}}});
  uint64_t start = 0, mask = 0xff, assignment = 0, state = 71;
  uint32_t success = 0;
  unsigned sizes[4] = {};
  for (unsigned draw = 0; draw != 3000; ++draw) {
    ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                  context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                  state, 15, nullptr, 0, nullptr, 0, &assignment, &success,
                  &state),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    uint64_t size = assignment & 0xf, element = (assignment >> 4) & 0xf;
    ASSERT_LE(size, 3u);
    ++sizes[size];
    if (size == 3)
      EXPECT_EQ(element, 0u);
  }
  EXPECT_EQ(sizes[2], 0u);
  for (unsigned size : {0u, 1u, 3u}) {
    EXPECT_GT(sizes[size], 850u);
    EXPECT_LT(sizes[size], 1150u);
  }
}

// With every input frozen, nothing is left to choose, but the relation must
// still be checked: violated frozen values fail without consuming a draw.
TEST_F(RandSolveWideTest, FrozenViolatedRelationFailsWithoutDraws) {
  auto bytes = program(8, 0,
                       {{TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {3}},
                        {TALOS_RT_RANDOM_EQ_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  uint64_t start = 5, mask = 0, assignment = 0, state = 71;
  uint32_t success = 1;
  ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                state, 15, nullptr, 0, nullptr, 0, &assignment, &success,
                &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);
  EXPECT_EQ(state, 71u);
  EXPECT_EQ(assignment, 0u);
  start = 3;
  ASSERT_EQ(talos_rt_v1_random_solve_wide_modes_state(
                context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1,
                state, 15, nullptr, 0, nullptr, 0, &assignment, &success,
                &state),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  EXPECT_EQ(state, 71u);
  EXPECT_EQ(assignment, 3u);
}

// The compiler records free fields of guarded conjuncts; a malformed free
// field section is rejected before specialization.
TEST_F(RandSolveWideTest, RejectsMalformedFreeFields) {
  auto bytes = program(8, 0,
                       {{TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {1}},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4},
                        {TALOS_RT_RANDOM_LT_V1, 1},
                        {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 4, 0, 4},
                        {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 4, 0, 0, 0, {5}},
                        {TALOS_RT_RANDOM_LT_V1, 1},
                        {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
                        {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
                         TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}},
                       TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM);
  const uint8_t magic[] = {'F', 'R', 'E', 'E'};
  auto section = std::search(bytes.begin(), bytes.end(), std::begin(magic),
                             std::end(magic));
  ASSERT_NE(section, bytes.end());
  size_t entry = size_t(section - bytes.begin()) + 8;
  auto solve = [&](const std::vector<uint8_t> &variant) {
    uint64_t start = 0, mask = 0xff, assignment = 0, state = 71;
    uint32_t success = 0;
    return talos_rt_v1_random_solve_wide_modes_state(
        context, variant.data(), variant.size(), &start, &mask, 1, 0, 1, state,
        15, nullptr, 0, nullptr, 0, &assignment, &success, &state);
  };
  EXPECT_EQ(solve(bytes), TALOS_RT_OK);
  auto zeroWidth = bytes;
  std::fill_n(zeroWidth.begin() + entry + 8, 4, 0);
  EXPECT_EQ(solve(zeroWidth), TALOS_RT_INVALID_ARGUMENT);
  auto outside = bytes;
  outside[entry + 4] = 8;
  EXPECT_EQ(solve(outside), TALOS_RT_INVALID_ARGUMENT);
  auto badMagic = bytes;
  badMagic[section - bytes.begin()] = 'X';
  EXPECT_EQ(solve(badMagic), TALOS_RT_INVALID_ARGUMENT);
}

/// Queues of 64-bit words that programs over 8-bit variables take as captures.
class RowQueue {
public:
  RowQueue(talos_rt_context *context, unsigned count)
      : context(context), queues(count), roots(count) {
    EXPECT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
    element.version = TALOS_RT_VERSION;
    element.kind = TALOS_RT_ELEMENT_BITS;
    element.type_id = 64;
    element.value_size = 8;
    element.alignment = 8;
    element.bit_width = 64;
    for (unsigned index = 0; index != count; ++index) {
      EXPECT_EQ(
          talos_rt_v1_queue_create(lane, &element, UINT64_MAX, &queues[index]),
          TALOS_RT_OK);
      EXPECT_EQ(talos_rt_v1_gc_root_push(lane, &roots[index], &queues[index]),
                TALOS_RT_OK);
    }
  }
  ~RowQueue() {
    for (size_t index = roots.size(); index-- != 0;)
      EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[index]), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  }

  void push(unsigned index, std::initializer_list<uint64_t> words) {
    for (uint64_t word : words)
      EXPECT_EQ(talos_rt_v1_queue_push(lane, queues[index], 0, &word, nullptr),
                TALOS_RT_OK);
  }
  talos_rt_status solve(const std::vector<uint8_t> &bytes) {
    std::vector<uint64_t> captures;
    for (talos_rt_object_v1 *queue : queues)
      captures.push_back(talos_rt_managed_word_from_object(queue));
    std::vector<uint32_t> widths(queues.size(), 64);
    uint64_t start = 0, mask = 0xff;
    return talos_rt_v1_random_solve_wide_modes_state(
        context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, state, 15,
        captures.data(), captures.size(), widths.data(), widths.size(),
        &assignment, &success, &state);
  }
  std::set<uint64_t> values(const std::vector<uint8_t> &bytes) {
    std::set<uint64_t> seen;
    for (unsigned draw = 0; draw != 200; ++draw) {
      EXPECT_EQ(solve(bytes), TALOS_RT_OK);
      if (success)
        seen.insert(assignment);
    }
    return seen;
  }

private:
  talos_rt_context *context;
  // The queues refer to it.
  talos_rt_element_type_v1 element{};
  talos_rt_gc_lane_v1 *lane = nullptr;
  std::vector<talos_rt_object_v1 *> queues;
  std::vector<talos_rt_gc_root_v1> roots;
  uint64_t state = 71, assignment = 0;
  uint32_t success = 0;
};

// A foreach body holds for every row of its queue (IEEE 1800-2023 18.5.7.1),
// and a program that reads a row outside of its body is rejected.
TEST_F(RandSolveWideTest, ForeachBodyHoldsForEveryRow) {
  const uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES;
  // The second word of a row says whether the first is a lower bound of the
  // variable. A guard outside the body takes the conjunction as its operand.
  const std::vector<Instruction> body = {
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {9}},
      {TALOS_RT_RANDOM_LT_V1, 1},
      {TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 2, 0, 0},
      {TALOS_RT_RANDOM_PUSH_ROW_V2, 1, 0, 1},
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_ROW_V2, 8, 0, 0},
      {TALOS_RT_RANDOM_STORE_VALUE_V1, 8, 0, 0},
      {TALOS_RT_RANDOM_GT_V1, 1},
      {TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1},
      {TALOS_RT_RANDOM_FOREACH_END_V2, 1, 0, 3},
      {TALOS_RT_RANDOM_LOGICAL_AND_V1, 1},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
       TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}};
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  talos_rt_element_type_v1 element{};
  element.version = TALOS_RT_VERSION;
  element.kind = TALOS_RT_ELEMENT_BITS;
  element.type_id = 64;
  element.value_size = 8;
  element.alignment = 8;
  element.bit_width = 64;
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &element, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &queue), TALOS_RT_OK);
  auto push = [&](uint64_t bound, uint64_t enabled) {
    for (uint64_t word : {bound, enabled})
      ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &word, nullptr),
                TALOS_RT_OK);
  };
  const uint32_t captureWidth = 64;
  uint64_t state = 71;
  auto solve = [&](const std::vector<uint8_t> &bytes, uint32_t &success,
                   uint64_t &assignment) {
    uint64_t start = 0, mask = 0xff;
    uint64_t capture = talos_rt_managed_word_from_object(queue);
    return talos_rt_v1_random_solve_wide_modes_state(
        context, bytes.data(), bytes.size(), &start, &mask, 1, 0, 1, state, 15,
        &capture, 1, &captureWidth, 1, &assignment, &success, &state);
  };
  auto values = [&](const std::vector<uint8_t> &bytes) {
    std::set<uint64_t> seen;
    for (unsigned draw = 0; draw != 200; ++draw) {
      uint32_t success = 0;
      uint64_t assignment = 0;
      EXPECT_EQ(solve(bytes, success, assignment), TALOS_RT_OK);
      if (success)
        seen.insert(assignment);
    }
    return seen;
  };
  auto bytes = program(8, 1, body, flags);
  EXPECT_EQ(values(bytes).size(), 9u);
  push(3, 1);
  push(200, 0);
  push(6, 1);
  EXPECT_EQ(values(bytes), (std::set<uint64_t>{7, 8}));
  push(8, 1);
  EXPECT_TRUE(values(bytes).empty());

  auto rejects = [&](unsigned index, auto change) {
    auto variant = bytes;
    change(variant.data() + 32 + size_t(index) * 16);
    uint32_t success = 0;
    uint64_t assignment = 0;
    EXPECT_EQ(solve(variant, success, assignment), TALOS_RT_INVALID_ARGUMENT)
        << index;
  };
  // Three words in a row, which the queue does not divide into.
  rejects(3, [](uint8_t *p) { p[4] = 3; });
  // A row without the word that the body reads.
  rejects(3, [](uint8_t *p) { p[4] = 1; });
  // A capture that does not exist.
  rejects(3, [](uint8_t *p) { p[8] = 1; });
  // A value of the row that is read, or an end, without a body.
  rejects(3, [](uint8_t *p) { p[0] = TALOS_RT_RANDOM_PUSH_ROW_V2; });
  // The end of another body.
  rejects(10, [](uint8_t *p) { p[8] = 2; });
  // A body inside a body, without an end of its own.
  rejects(4, [](uint8_t *p) { p[0] = TALOS_RT_RANDOM_FOREACH_BEGIN_V2; });
  // A constraint that ends inside a body.
  rejects(10, [](uint8_t *p) { p[0] = TALOS_RT_RANDOM_END_HARD_V1; });
  // A temporary of the body that is read after it.
  rejects(11, [](uint8_t *p) {
    p[0] = TALOS_RT_RANDOM_LOAD_VALUE_V1;
    p[4] = 8;
  });
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
}

// A body inside another one covers the part of its queue that the outer row
// names, and holds for one of these rows here, as membership does.
TEST_F(RandSolveWideTest, NestedForeachBodyReadsPartOfItsQueue) {
  RowQueue rows(context, 2);
  const uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES;
  const std::vector<Instruction> body = {
      {TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 2, 0, 0},
      {TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 1, 0, 1, 0},
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_ROW_V2, 8, 0, 0},
      {TALOS_RT_RANDOM_EQ_V1, 1},
      {TALOS_RT_RANDOM_FOREACH_END_V2, 1, 0, 1, 1},
      {TALOS_RT_RANDOM_FOREACH_END_V2, 1, 0, 0},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0,
       TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1}};
  auto bytes = program(8, 2, body, flags);
  rows.push(1, {3, 5, 7, 5, 7, 9, 200});
  // Without an outer row every value is legal.
  EXPECT_GT(rows.values(bytes).size(), 50u);
  rows.push(0, {0, 3});
  EXPECT_EQ(rows.values(bytes), (std::set<uint64_t>{3, 5, 7}));
  rows.push(0, {3, 6});
  EXPECT_EQ(rows.values(bytes), (std::set<uint64_t>{5, 7}));
  // An empty part has no member.
  rows.push(0, {4, 4});
  EXPECT_TRUE(rows.values(bytes).empty());
  // A part that ends after the queue does.
  RowQueue shorter(context, 2);
  shorter.push(1, {3});
  shorter.push(0, {0, 2});
  EXPECT_EQ(shorter.solve(bytes), TALOS_RT_INVALID_ARGUMENT);

  // The part is in words that the outer row does not have.
  auto outside = bytes;
  outside[32 + 16 + 12] = 1;
  EXPECT_EQ(rows.solve(outside), TALOS_RT_INVALID_ARGUMENT);
  // The bodies end in the wrong order.
  auto crossed = bytes;
  crossed[32 + 5 * 16 + 8] = 0;
  EXPECT_EQ(rows.solve(crossed), TALOS_RT_INVALID_ARGUMENT);
}

// Each row of END_SOFT_ROWS is a soft constraint with a place of its own among
// all of them (IEEE 1800-2023 18.5.13.1).
TEST_F(RandSolveWideTest, SoftRowsHaveTheirOwnPlaces) {
  RowQueue rows(context, 1);
  const uint32_t flags = TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SOFT |
                         TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES;
  const uint32_t unmasked = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
  // x < 100, soft x == 1, a loop of soft x == row, soft x == 200.
  const std::vector<Instruction> body = {
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {100}},
      {TALOS_RT_RANDOM_LT_V1, 1},
      {TALOS_RT_RANDOM_END_HARD_V1, 1, 0, unmasked},
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {1}},
      {TALOS_RT_RANDOM_EQ_V1, 1},
      {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, unmasked, 0},
      {TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 3, 0, 0},
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_ROW_V2, 8, 0, 2},
      {TALOS_RT_RANDOM_EQ_V1, 1},
      {TALOS_RT_RANDOM_END_SOFT_ROWS_V2, 2, 0, unmasked, 1},
      {TALOS_RT_RANDOM_PUSH_VARIABLE_V1, 8},
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, 8, 0, 0, 0, {200}},
      {TALOS_RT_RANDOM_EQ_V1, 1},
      {TALOS_RT_RANDOM_END_SOFT_V1, 1, 0, unmasked, 2}};
  auto bytes = program(8, 1, body, flags);
  EXPECT_EQ(rows.values(bytes), (std::set<uint64_t>{1}));
  // The order of the rows is not the order of their places.
  rows.push(0, {1, 5, 50});
  rows.push(0, {1, 7, 70});
  rows.push(0, {1, 6, 60});
  rows.push(0, {1, 8, 180});
  EXPECT_EQ(rows.values(bytes), (std::set<uint64_t>{70}));

  // More words of the place than a row has.
  auto places = bytes;
  places[32 + 12 * 16 + 4] = 4;
  EXPECT_EQ(rows.solve(places), TALOS_RT_INVALID_ARGUMENT);
  // A row outside of its body.
  auto row = bytes;
  row[32 + 14 * 16] = TALOS_RT_RANDOM_PUSH_ROW_V2;
  EXPECT_EQ(rows.solve(row), TALOS_RT_INVALID_ARGUMENT);
}

#endif

} // namespace
