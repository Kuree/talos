//===- RandSolve.cpp - Constrained-random residual solver -----------------===//

#include "ExceptionSupport.h"
#include "RandSamplePlan.h"
#include "RandSolveOrder.h"
#include "RandSolveWeighted.h"
#include "talos/Runtime/RandomSamplerPlan.h"
#include "talos/Runtime/Runtime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <unordered_map>
#include <vector>

namespace {

struct Instruction {
  uint8_t opcode;
  uint8_t width;
  uint8_t flags;
  uint32_t operand;
  uint64_t immediate;
};

struct SolveBeforeEdge {
  uint64_t beforeMask;
  uint64_t afterMask;
  uint32_t constraintBlock;
  bool functionPriority = false;
};

struct DistRange {
  uint32_t constraintBlock;
  uint32_t targetOffset;
  uint16_t width;
  uint64_t lower;
  uint64_t cardinality;
  uint64_t coefficient;
  uint32_t weightCapture;
  uint32_t flags;
};

struct DomainPattern {
  uint64_t mask;
  uint64_t value;
  uint64_t freeMask;
  uint64_t cardinality;
  bool fullCardinality;
};

struct DomainGroup {
  uint32_t targetOffset;
  uint16_t width;
  uint64_t targetMask;
  std::vector<DomainPattern> patterns;
  uint64_t cardinality;
  bool fullCardinality;
};

struct Value {
  uint64_t bits;
  unsigned width;
};

uint16_t read16(const uint8_t *bytes) {
  return static_cast<uint16_t>(bytes[0]) |
         (static_cast<uint16_t>(bytes[1]) << 8);
}

uint32_t read32(const uint8_t *bytes) {
  return static_cast<uint32_t>(bytes[0]) |
         (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16) |
         (static_cast<uint32_t>(bytes[3]) << 24);
}

uint64_t read64(const uint8_t *bytes) {
  uint64_t value = 0;
  for (unsigned index = 0; index != 8; ++index)
    value |= static_cast<uint64_t>(bytes[index]) << (index * 8);
  return value;
}

uint64_t widthMask(unsigned width) {
  return width == 64 ? std::numeric_limits<uint64_t>::max()
                     : (uint64_t{1} << width) - 1;
}

uint64_t normalize(uint64_t value, unsigned width) {
  return value & widthMask(width);
}

uint64_t compressBits(uint64_t value, uint64_t mask) {
  uint64_t compressed = 0;
  unsigned output = 0;
  for (unsigned input = 0; input != 64; ++input) {
    uint64_t bit = uint64_t{1} << input;
    if ((mask & bit) == 0)
      continue;
    if ((value & bit) != 0)
      compressed |= uint64_t{1} << output;
    ++output;
  }
  return compressed;
}

uint64_t expandBits(uint64_t value, uint64_t mask) {
  uint64_t expanded = 0;
  unsigned input = 0;
  for (unsigned output = 0; output != 64; ++output) {
    uint64_t bit = uint64_t{1} << output;
    if ((mask & bit) == 0)
      continue;
    if ((value & (uint64_t{1} << input)) != 0)
      expanded |= bit;
    ++input;
  }
  return expanded;
}

unsigned countBits(uint64_t value) {
  unsigned count = 0;
  while (value != 0) {
    value &= value - 1;
    ++count;
  }
  return count;
}

bool constraintEnabled(uint32_t constraintBlock, uint64_t constraintMask) {
  return constraintBlock == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
         ((constraintMask >> constraintBlock) & 1) == 0;
}

std::vector<talos::runtime::SolveOrderEdge>
toSolveOrderEdges(const std::vector<SolveBeforeEdge> &edges) {
  std::vector<talos::runtime::SolveOrderEdge> orderEdges;
  for (const SolveBeforeEdge &edge : edges)
    orderEdges.push_back({{edge.beforeMask},
                          {edge.afterMask},
                          edge.constraintBlock,
                          edge.functionPriority});
  return orderEdges;
}

bool buildSolveBeforeLayers(const std::vector<SolveBeforeEdge> &edges,
                            uint64_t mutableMask, uint64_t constraintMask,
                            std::vector<uint64_t> &layers) {
  std::vector<talos::runtime::OrderMask> masks;
  if (!talos::runtime::buildSolveOrderLayers(toSolveOrderEdges(edges),
                                             {mutableMask}, constraintMask,
                                             false, masks))
    return false;
  layers.clear();
  for (const auto &mask : masks)
    layers.push_back(mask[0]);
  return true;
}

uint64_t extendSigned(uint64_t value, unsigned sourceWidth,
                      unsigned targetWidth) {
  value = normalize(value, sourceWidth);
  if (sourceWidth < targetWidth && ((value >> (sourceWidth - 1)) & 1) != 0)
    value |= widthMask(targetWidth) & ~widthMask(sourceWidth);
  return normalize(value, targetWidth);
}

bool isUnary(uint8_t opcode) {
  return (opcode >= TALOS_RT_RANDOM_CAST_V1 &&
          opcode <= TALOS_RT_RANDOM_LOGICAL_NOT_V1) ||
         opcode == TALOS_RT_RANDOM_COUNT_ONES_V1 ||
         opcode == TALOS_RT_RANDOM_CLOG2_V1 ||
         talos::random::isRealInstruction(opcode);
}

bool isBinary(uint8_t opcode) {
  return (opcode >= TALOS_RT_RANDOM_ADD_V1 &&
          opcode <= TALOS_RT_RANDOM_LOGICAL_EQUIV_V1) ||
         (opcode >= TALOS_RT_RANDOM_DIV_V1 &&
          opcode <= TALOS_RT_RANDOM_POWER_V1);
}

uint64_t signedMagnitude(uint64_t value, unsigned width) {
  value = normalize(value, width);
  return ((value >> (width - 1)) & 1) != 0
             ? normalize(uint64_t{0} - value, width)
             : value;
}

uint64_t power(uint64_t base, uint64_t exponent, unsigned width) {
  uint64_t result = 1;
  base = normalize(base, width);
  while (exponent != 0) {
    if ((exponent & 1) != 0)
      result = normalize(result * base, width);
    exponent >>= 1;
    if (exponent != 0)
      base = normalize(base * base, width);
  }
  return normalize(result, width);
}

bool validateInstruction(const Instruction &instruction,
                         uint32_t aggregateWidth, uint32_t captureCount,
                         std::vector<unsigned> &stackWidths,
                         std::vector<unsigned> &temporaryWidths,
                         size_t &maxDepth, bool &sawHard, bool &sawSoft,
                         talos::random::SoftPrioritySet &softPriorities,
                         uint32_t instructionCount, bool real) {
  size_t depth = stackWidths.size();
  if (instruction.width == 0 || instruction.width > 64 ||
      (instruction.flags & ~TALOS_RT_RANDOM_INSTRUCTION_SIGNED) != 0)
    return false;
  if (talos::random::isRealInstruction(instruction.opcode) &&
      (!real || stackWidths.empty() ||
       !talos::random::validRealInstruction(
           instruction.opcode, instruction.width, instruction.flags,
           instruction.operand, instruction.immediate, stackWidths.back())))
    return false;
  switch (instruction.opcode) {
  case TALOS_RT_RANDOM_PUSH_VARIABLE_V1:
    if (instruction.operand >= aggregateWidth ||
        instruction.width > aggregateWidth - instruction.operand)
      return false;
    ++depth;
    break;
  case TALOS_RT_RANDOM_PUSH_CAPTURE_V1:
    if (instruction.operand >= captureCount)
      return false;
    ++depth;
    break;
  case TALOS_RT_RANDOM_PUSH_LITERAL_V1:
    ++depth;
    break;
  case TALOS_RT_RANDOM_STORE_VALUE_V1:
    if (depth == 0 || instruction.flags != 0 || instruction.immediate != 0 ||
        instruction.operand != temporaryWidths.size() ||
        instruction.width != stackWidths.back())
      return false;
    temporaryWidths.push_back(instruction.width);
    break;
  case TALOS_RT_RANDOM_LOAD_VALUE_V1:
    if (instruction.flags != 0 || instruction.immediate != 0 ||
        instruction.operand >= temporaryWidths.size() ||
        instruction.width != temporaryWidths[instruction.operand])
      return false;
    ++depth;
    break;
  case TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1:
    if (instruction.width != 1 || instruction.flags != 0 ||
        instruction.operand >= 64 || instruction.immediate != 0)
      return false;
    ++depth;
    break;
  case TALOS_RT_RANDOM_END_HARD_V1:
  case TALOS_RT_RANDOM_END_SOFT_V1:
    if (instruction.width != 1 || depth != 1 ||
        (instruction.operand != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 &&
         instruction.operand >= 64) ||
        (instruction.opcode == TALOS_RT_RANDOM_END_HARD_V1 &&
         instruction.immediate != 0) ||
        (instruction.opcode == TALOS_RT_RANDOM_END_SOFT_V1 &&
         !softPriorities.insert(instruction.immediate, instructionCount)))
      return false;
    depth = 0;
    sawHard |= instruction.opcode == TALOS_RT_RANDOM_END_HARD_V1;
    sawSoft |= instruction.opcode == TALOS_RT_RANDOM_END_SOFT_V1;
    break;
  case TALOS_RT_RANDOM_END_DIST_GUARD_V1:
    if (instruction.width != 1 || instruction.flags != 0 || depth != 1 ||
        instruction.immediate != 0)
      return false;
    depth = 0;
    break;
  case TALOS_RT_RANDOM_END_DIST_WEIGHT_BIT_V1:
  case TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1:
  case TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1:
    if (instruction.flags || depth != 1 ||
        stackWidths.back() != instruction.width ||
        (instruction.opcode != TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1 &&
         instruction.operand >= captureCount) ||
        instruction.immediate >= instruction.width)
      return false;
    if (instruction.immediate + 1 == instruction.width)
      depth = 0;
    break;
  case TALOS_RT_RANDOM_SELECT_V1:
    if (depth < 3)
      return false;
    depth -= 2;
    break;
  default:
    if (isUnary(instruction.opcode)) {
      if (depth < 1)
        return false;
    } else if (isBinary(instruction.opcode)) {
      if (depth < 2)
        return false;
      --depth;
    } else {
      return false;
    }
    break;
  }
  stackWidths.resize(depth);
  if (depth != 0)
    stackWidths.back() = instruction.width;
  maxDepth = std::max(maxDepth, depth);
  return true;
}

bool compare(Value lhs, Value rhs, bool isSigned, uint8_t opcode) {
  unsigned width = std::max(lhs.width, rhs.width);
  uint64_t left = isSigned ? extendSigned(lhs.bits, lhs.width, width)
                           : normalize(lhs.bits, width);
  uint64_t right = isSigned ? extendSigned(rhs.bits, rhs.width, width)
                            : normalize(rhs.bits, width);
  if (isSigned) {
    uint64_t sign = uint64_t{1} << (width - 1);
    left ^= sign;
    right ^= sign;
  }
  switch (opcode) {
  case TALOS_RT_RANDOM_EQ_V1:
    return left == right;
  case TALOS_RT_RANDOM_NE_V1:
    return left != right;
  case TALOS_RT_RANDOM_GE_V1:
    return left >= right;
  case TALOS_RT_RANDOM_GT_V1:
    return left > right;
  case TALOS_RT_RANDOM_LE_V1:
    return left <= right;
  case TALOS_RT_RANDOM_LT_V1:
    return left < right;
  default:
    return false;
  }
}

bool evaluate(const std::vector<Instruction> &instructions,
              std::vector<Value> &stack, std::vector<Value> &temporaries,
              uint64_t assignment, uint64_t constraintMask,
              const uint64_t *captures, bool &hard,
              std::vector<uint8_t> &soft) {
  stack.clear();
  temporaries.clear();
  hard = true;
  std::fill(soft.begin(), soft.end(), uint8_t{1});
  for (const Instruction &instruction : instructions) {
    auto push = [&](uint64_t bits, unsigned width) {
      stack.push_back({normalize(bits, width), width});
    };
    if (instruction.opcode == TALOS_RT_RANDOM_PUSH_VARIABLE_V1) {
      push(assignment >> instruction.operand, instruction.width);
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_PUSH_CAPTURE_V1) {
      push(captures[instruction.operand], instruction.width);
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_PUSH_LITERAL_V1) {
      push(instruction.immediate, instruction.width);
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_STORE_VALUE_V1) {
      temporaries.push_back(stack.back());
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_LOAD_VALUE_V1) {
      stack.push_back(temporaries[instruction.operand]);
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1) {
      push(((constraintMask >> instruction.operand) & 1) == 0, 1);
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_END_HARD_V1 ||
        instruction.opcode == TALOS_RT_RANDOM_END_SOFT_V1) {
      bool truth = stack.back().bits != 0;
      stack.pop_back();
      bool enabled =
          instruction.operand == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
          ((constraintMask >> instruction.operand) & 1) == 0;
      truth |= !enabled;
      if (instruction.opcode == TALOS_RT_RANDOM_END_HARD_V1)
        hard &= truth;
      else
        soft[instruction.immediate] &= truth;
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_END_DIST_GUARD_V1) {
      stack.pop_back();
      continue;
    }
    if (talos::random::isDistExportInstruction(instruction.opcode)) {
      if (instruction.immediate + 1 == instruction.width)
        stack.pop_back();
      continue;
    }
    if (instruction.opcode == TALOS_RT_RANDOM_SELECT_V1) {
      Value falseValue = stack.back();
      stack.pop_back();
      Value trueValue = stack.back();
      stack.pop_back();
      Value condition = stack.back();
      stack.pop_back();
      Value selected = condition.bits != 0 ? trueValue : falseValue;
      bool isSigned =
          (instruction.flags & TALOS_RT_RANDOM_INSTRUCTION_SIGNED) != 0;
      push(isSigned
               ? extendSigned(selected.bits, selected.width, instruction.width)
               : normalize(selected.bits, instruction.width),
           instruction.width);
      continue;
    }
    if (isUnary(instruction.opcode)) {
      Value input = stack.back();
      stack.pop_back();
      uint64_t result = input.bits;
      switch (instruction.opcode) {
      case TALOS_RT_RANDOM_CAST_V1:
      case TALOS_RT_RANDOM_POS_V1:
        result = (instruction.flags & TALOS_RT_RANDOM_INSTRUCTION_SIGNED)
                     ? extendSigned(input.bits, input.width, instruction.width)
                     : normalize(input.bits, instruction.width);
        break;
      case TALOS_RT_RANDOM_NEG_V1:
        result = uint64_t{0} -
                 ((instruction.flags & TALOS_RT_RANDOM_INSTRUCTION_SIGNED)
                      ? extendSigned(input.bits, input.width, instruction.width)
                      : normalize(input.bits, instruction.width));
        break;
      case TALOS_RT_RANDOM_BIT_NOT_V1:
        result =
            ~((instruction.flags & TALOS_RT_RANDOM_INSTRUCTION_SIGNED)
                  ? extendSigned(input.bits, input.width, instruction.width)
                  : normalize(input.bits, instruction.width));
        break;
      case TALOS_RT_RANDOM_REDUCE_AND_V1:
        result = normalize(input.bits, input.width) == widthMask(input.width);
        break;
      case TALOS_RT_RANDOM_REDUCE_OR_V1:
        result = input.bits != 0;
        break;
      case TALOS_RT_RANDOM_REDUCE_XOR_V1:
        result = static_cast<uint64_t>(__builtin_parityll(input.bits));
        break;
      case TALOS_RT_RANDOM_REDUCE_NAND_V1:
        result = normalize(input.bits, input.width) != widthMask(input.width);
        break;
      case TALOS_RT_RANDOM_REDUCE_NOR_V1:
        result = input.bits == 0;
        break;
      case TALOS_RT_RANDOM_REDUCE_XNOR_V1:
        result = !__builtin_parityll(input.bits);
        break;
      case TALOS_RT_RANDOM_LOGICAL_NOT_V1:
        result = input.bits == 0;
        break;
      case TALOS_RT_RANDOM_COUNT_ONES_V1:
        result = static_cast<uint64_t>(__builtin_popcountll(input.bits));
        break;
      case TALOS_RT_RANDOM_CLOG2_V1:
        result = input.bits <= 1 ? 0 : 64 - __builtin_clzll(input.bits - 1);
        break;
      default:
        return false;
      }
      push(result, instruction.width);
      continue;
    }

    Value rhs = stack.back();
    stack.pop_back();
    Value lhs = stack.back();
    stack.pop_back();
    uint64_t result = 0;
    bool isSigned =
        (instruction.flags & TALOS_RT_RANDOM_INSTRUCTION_SIGNED) != 0;
    uint64_t left = isSigned
                        ? extendSigned(lhs.bits, lhs.width, instruction.width)
                        : normalize(lhs.bits, instruction.width);
    uint64_t right = isSigned
                         ? extendSigned(rhs.bits, rhs.width, instruction.width)
                         : normalize(rhs.bits, instruction.width);
    switch (instruction.opcode) {
    case TALOS_RT_RANDOM_ADD_V1:
      result = left + right;
      break;
    case TALOS_RT_RANDOM_SUB_V1:
      result = left - right;
      break;
    case TALOS_RT_RANDOM_MUL_V1:
      result = left * right;
      break;
    case TALOS_RT_RANDOM_BIT_AND_V1:
      result = left & right;
      break;
    case TALOS_RT_RANDOM_BIT_OR_V1:
      result = left | right;
      break;
    case TALOS_RT_RANDOM_BIT_XOR_V1:
      result = left ^ right;
      break;
    case TALOS_RT_RANDOM_BIT_XNOR_V1:
      result = ~(left ^ right);
      break;
    case TALOS_RT_RANDOM_DIV_V1:
    case TALOS_RT_RANDOM_MOD_V1:
      if (right == 0)
        return false;
      if (isSigned) {
        bool leftNegative = ((left >> (instruction.width - 1)) & 1) != 0;
        bool rightNegative = ((right >> (instruction.width - 1)) & 1) != 0;
        uint64_t leftMagnitude = signedMagnitude(left, instruction.width);
        uint64_t rightMagnitude = signedMagnitude(right, instruction.width);
        if (instruction.opcode == TALOS_RT_RANDOM_DIV_V1) {
          result = leftMagnitude / rightMagnitude;
          if (leftNegative != rightNegative)
            result = uint64_t{0} - result;
        } else {
          result = leftMagnitude % rightMagnitude;
          if (leftNegative)
            result = uint64_t{0} - result;
        }
      } else if (instruction.opcode == TALOS_RT_RANDOM_DIV_V1) {
        result = left / right;
      } else {
        result = left % right;
      }
      break;
    case TALOS_RT_RANDOM_SHIFT_LEFT_V1:
      result = rhs.bits >= instruction.width ? 0 : left << rhs.bits;
      break;
    case TALOS_RT_RANDOM_SHIFT_RIGHT_V1:
      result = rhs.bits >= instruction.width ? 0 : left >> rhs.bits;
      break;
    case TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1:
      if (rhs.bits >= instruction.width) {
        result = ((left >> (instruction.width - 1)) & 1) != 0
                     ? widthMask(instruction.width)
                     : 0;
      } else if (rhs.bits == 0) {
        result = left;
      } else {
        result = left >> rhs.bits;
        if (((left >> (instruction.width - 1)) & 1) != 0)
          result |= widthMask(instruction.width)
                    << (instruction.width - rhs.bits);
      }
      break;
    case TALOS_RT_RANDOM_POWER_V1:
      result = power(left, rhs.bits, instruction.width);
      break;
    case TALOS_RT_RANDOM_EQ_V1:
    case TALOS_RT_RANDOM_NE_V1:
    case TALOS_RT_RANDOM_GE_V1:
    case TALOS_RT_RANDOM_GT_V1:
    case TALOS_RT_RANDOM_LE_V1:
    case TALOS_RT_RANDOM_LT_V1:
      result = compare(lhs, rhs, isSigned, instruction.opcode);
      break;
    case TALOS_RT_RANDOM_LOGICAL_AND_V1:
      result = lhs.bits != 0 && rhs.bits != 0;
      break;
    case TALOS_RT_RANDOM_LOGICAL_OR_V1:
      result = lhs.bits != 0 || rhs.bits != 0;
      break;
    case TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1:
      result = lhs.bits == 0 || rhs.bits != 0;
      break;
    case TALOS_RT_RANDOM_LOGICAL_EQUIV_V1:
      result = (lhs.bits != 0) == (rhs.bits != 0);
      break;
    default:
      return false;
    }
    push(result, instruction.width);
  }
  return stack.empty();
}

} // namespace

static talos_rt_status
randomSolveModesImpl(talos_rt_context *context, const uint8_t *program,
                     uint64_t programSize, uint64_t start, uint64_t mutableMask,
                     uint64_t constraintMask, uint64_t maxAttempts,
                     const uint64_t *captures, uint64_t captureCount,
                     uint64_t *outAssignment, uint32_t *outSuccess,
                     talos_rt_random_state_v1 *randomState) {
  if (!context || !program || !outAssignment || !outSuccess ||
      (captureCount != 0 && !captures) ||
      programSize < TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE ||
      programSize > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  *outAssignment = 0;
  *outSuccess = 0;
  if (read32(program) != TALOS_RT_RANDOM_PROGRAM_MAGIC ||
      read16(program + 4) != TALOS_RT_RANDOM_PROGRAM_VERSION ||
      read16(program + 6) != TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    uint32_t aggregateWidth = read32(program + 8);
    uint32_t instructionCount = read32(program + 12);
    uint32_t encodedCaptures = read32(program + 16);
    uint32_t programFlags = read32(program + 20);
    if (aggregateWidth > 64 || encodedCaptures != captureCount ||
        (programFlags & ~(TALOS_RT_RANDOM_PROGRAM_HAS_SOFT |
                          TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE |
                          TALOS_RT_RANDOM_PROGRAM_HAS_DIST |
                          TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS |
                          TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                          TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED |
                          TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS |
                          TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_EDGE_ORIGINS |
                          TALOS_RT_RANDOM_PROGRAM_HAS_SAMPLER_PLAN |
                          TALOS_RT_RANDOM_PROGRAM_HAS_REAL |
                          TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY)) != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    bool real = (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_REAL) != 0;
    if (real && (!(programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_SAMPLER_PLAN) ||
                 !(programFlags & (TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                                   TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED))))
      return TALOS_RT_INVALID_ARGUMENT;
    size_t bundleSize = static_cast<size_t>(programSize);
    talos::random::SamplerPlanView plan;
    if (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_SAMPLER_PLAN) {
      if (!talos::random::readSamplerPlan(program, bundleSize, nullptr, plan))
        return TALOS_RT_INVALID_ARGUMENT;
      programSize = plan.coreSize;
    }
    uint64_t instructionEnd = TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE +
                              static_cast<uint64_t>(instructionCount) *
                                  TALOS_RT_RANDOM_INSTRUCTION_SIZE;
    bool encodedSolveBefore =
        (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE) != 0;
    bool encodedPriority =
        (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY) != 0;
    bool dynamicMasks =
        (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS) != 0;
    bool origins =
        (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_EDGE_ORIGINS) != 0;
    if ((dynamicMasks || origins) && !encodedPriority)
      return TALOS_RT_INVALID_ARGUMENT;
    if (encodedPriority &&
        (!encodedSolveBefore ||
         !(programFlags & TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM) ||
         (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_DIST)))
      return TALOS_RT_INVALID_ARGUMENT;
    uint32_t solveEdgeCount = 0;
    if (encodedSolveBefore) {
      if (programSize < instructionEnd + TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE)
        return TALOS_RT_INVALID_ARGUMENT;
      solveEdgeCount = read32(program + instructionEnd);
      instructionEnd += TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE +
                        static_cast<uint64_t>(solveEdgeCount) *
                            TALOS_RT_RANDOM_SOLVE_EDGE_SIZE;
    }
    bool sourceFunctionArguments = false;
    talos::runtime::PriorityInputs priorityInputs;
    if (encodedPriority) {
      if (instructionEnd > programSize)
        return TALOS_RT_INVALID_ARGUMENT;
      size_t offset = instructionEnd;
      if (!talos::runtime::readPriorityInputs(
              program, programSize, TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE,
              instructionCount, aggregateWidth, offset, priorityInputs,
              captureCount, dynamicMasks))
        return TALOS_RT_INVALID_ARGUMENT;
      instructionEnd = offset;
      for (const auto &input : priorityInputs)
        sourceFunctionArguments |= std::any_of(
            input.second.arguments.begin(), input.second.arguments.end(),
            [](uint64_t word) { return word != 0; });
    }
    bool encodedDist = (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_DIST) != 0;
    bool weighted =
        (programFlags & TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED) != 0;
    if (weighted && (!encodedDist || encodedPriority))
      return TALOS_RT_INVALID_ARGUMENT;
    uint32_t distGroupCount = 0;
    uint32_t distRecordCount = 0;
    uint64_t distRecordsOffset = 0;
    if (encodedDist) {
      if (programSize < instructionEnd + TALOS_RT_RANDOM_DIST_HEADER_SIZE)
        return TALOS_RT_INVALID_ARGUMENT;
      distGroupCount = read32(program + instructionEnd);
      distRecordCount = read32(program + instructionEnd + 4);
      distRecordsOffset = instructionEnd + TALOS_RT_RANDOM_DIST_HEADER_SIZE;
      instructionEnd =
          distRecordsOffset + static_cast<uint64_t>(distRecordCount) *
                                  TALOS_RT_RANDOM_DIST_RECORD_SIZE;
    }
    bool encodedDomains =
        (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS) != 0;
    uint32_t domainGroupCount = 0;
    uint32_t domainRecordCount = 0;
    uint64_t domainRecordsOffset = 0;
    if (encodedDomains) {
      if (instructionEnd > UINT64_MAX - TALOS_RT_RANDOM_DOMAIN_HEADER_SIZE ||
          programSize < instructionEnd + TALOS_RT_RANDOM_DOMAIN_HEADER_SIZE)
        return TALOS_RT_INVALID_ARGUMENT;
      domainGroupCount = read32(program + instructionEnd);
      domainRecordCount = read32(program + instructionEnd + 4);
      domainRecordsOffset = instructionEnd + TALOS_RT_RANDOM_DOMAIN_HEADER_SIZE;
      if (domainRecordCount > (UINT64_MAX - domainRecordsOffset) /
                                  TALOS_RT_RANDOM_DOMAIN_RECORD_SIZE)
        return TALOS_RT_INVALID_ARGUMENT;
      instructionEnd =
          domainRecordsOffset + static_cast<uint64_t>(domainRecordCount) *
                                    TALOS_RT_RANDOM_DOMAIN_RECORD_SIZE;
    }
    if (programSize != instructionEnd)
      return TALOS_RT_INVALID_ARGUMENT;

    std::vector<Instruction> instructions;
    instructions.reserve(instructionCount);
    std::vector<unsigned> stackWidths, temporaryWidths;
    size_t maxDepth = 0;
    bool sawHard = false, sawSoft = false;
    talos::random::SoftPrioritySet softPriorities;
    const uint8_t *cursor = program + TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE;
    talos::random::DistBitSequence distBits(encodedCaptures, std::nullopt,
                                            weighted);
    for (uint32_t index = 0; index != instructionCount; ++index) {
      Instruction instruction{cursor[0], cursor[1], cursor[2],
                              read32(cursor + 4), read64(cursor + 8)};
      if (cursor[3] != 0 ||
          !distBits.visit(instruction.opcode, instruction.width,
                          instruction.flags, instruction.operand,
                          instruction.immediate) ||
          !validateInstruction(instruction, aggregateWidth, encodedCaptures,
                               stackWidths, temporaryWidths, maxDepth, sawHard,
                               sawSoft, softPriorities, instructionCount, real))
        return TALOS_RT_INVALID_ARGUMENT;
      instructions.push_back(instruction);
      cursor += TALOS_RT_RANDOM_INSTRUCTION_SIZE;
    }
    bool encodedSoft = (programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_SOFT) != 0;
    size_t softCount = softPriorities.size();
    if (!stackWidths.empty() || !sawHard || sawSoft != encodedSoft ||
        !softPriorities.dense())
      return TALOS_RT_INVALID_ARGUMENT;

    std::vector<SolveBeforeEdge> solveEdges;
    solveEdges.reserve(solveEdgeCount);
    if (encodedSolveBefore) {
      cursor = program + TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE +
               static_cast<uint64_t>(instructionCount) *
                   TALOS_RT_RANDOM_INSTRUCTION_SIZE +
               TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE;
      uint64_t aggregateMask = widthMask(aggregateWidth);
      bool sawFunctionEdge = false;
      bool sawOrigin = false;
      for (uint32_t index = 0; index != solveEdgeCount; ++index) {
        SolveBeforeEdge edge{read64(cursor), read64(cursor + 8),
                             read32(cursor + 16)};
        uint32_t reserved = read32(cursor + 20);
        edge.functionPriority =
            (reserved & TALOS_RT_RANDOM_SOLVE_EDGE_FUNCTION_PRIORITY) != 0;
        sawFunctionEdge |= edge.functionPriority;
        sawOrigin |= (reserved >> TALOS_RT_RANDOM_SOLVE_EDGE_ORIGIN_SHIFT) != 0;
        cursor += TALOS_RT_RANDOM_SOLVE_EDGE_SIZE;
        if (edge.beforeMask == 0 || edge.afterMask == 0 ||
            (edge.beforeMask & ~aggregateMask) != 0 ||
            (edge.afterMask & ~aggregateMask) != 0 ||
            (edge.beforeMask & edge.afterMask) != 0 ||
            (!encodedPriority && reserved != 0) ||
            !talos::runtime::validateSolveEdgeOrigin(
                reserved, origins, edge.constraintBlock, priorityInputs,
                program, TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE, false) ||
            (edge.constraintBlock != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 &&
             edge.constraintBlock >= 64))
          return TALOS_RT_INVALID_ARGUMENT;
        solveEdges.push_back(edge);
      }
      if ((origins && !sawOrigin) || (!encodedPriority && solveEdges.empty()) ||
          (encodedPriority && !sawFunctionEdge && !sourceFunctionArguments) ||
          !talos::runtime::validateSolveOrderDeclarations(
              toSolveOrderEdges(solveEdges), {aggregateMask}, dynamicMasks))
        return TALOS_RT_INVALID_ARGUMENT;
    }

    std::vector<std::vector<DistRange>> distGroups;
    std::vector<talos::runtime::WeightedGroup> weightedGroups;
    if (weighted) {
      if (!talos::runtime::parseWeightedGroups(
              program + distRecordsOffset - TALOS_RT_RANDOM_DIST_HEADER_SIZE,
              TALOS_RT_RANDOM_DIST_HEADER_SIZE +
                  size_t(distRecordCount) * TALOS_RT_RANDOM_DIST_RECORD_SIZE,
              aggregateWidth, encodedCaptures, weightedGroups))
        return TALOS_RT_INVALID_ARGUMENT;
      for (const auto &group : weightedGroups)
        if (group.softPriority != UINT32_MAX &&
            !softPriorities.contains(group.softPriority))
          return TALOS_RT_INVALID_ARGUMENT;
    } else if (encodedDist) {
      if (distGroupCount == 0 || distRecordCount == 0)
        return TALOS_RT_INVALID_ARGUMENT;
      distGroups.resize(distGroupCount);
      cursor = program + distRecordsOffset;
      for (uint32_t index = 0; index != distRecordCount; ++index) {
        uint32_t group = read32(cursor);
        DistRange range{read32(cursor + 4),  read32(cursor + 8),
                        read16(cursor + 12), read64(cursor + 16),
                        read64(cursor + 24), read64(cursor + 32),
                        read32(cursor + 40), read32(cursor + 44)};
        uint16_t reserved = read16(cursor + 14);
        cursor += TALOS_RT_RANDOM_DIST_RECORD_SIZE;
        uint64_t rangeMask = range.width == 64 ? UINT64_MAX
                             : range.width == 0
                                 ? 0
                                 : (uint64_t{1} << range.width) - 1;
        bool fullDomain =
            range.cardinality == 0 && range.width == 64 && range.lower == 0;
        if (group >= distGroupCount || range.width == 0 || range.width > 64 ||
            range.targetOffset > aggregateWidth ||
            range.width > aggregateWidth - range.targetOffset ||
            reserved != 0 || range.lower > rangeMask ||
            (!fullDomain &&
             (range.cardinality == 0 ||
              range.cardinality - 1 > rangeMask - range.lower)) ||
            range.coefficient == 0 || range.weightCapture >= captureCount ||
            (range.flags & ~(TALOS_RT_RANDOM_DIST_WEIGHT_SIGNED |
                             TALOS_RT_RANDOM_DIST_TARGET_SIGNED)) != 0 ||
            (range.constraintBlock != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 &&
             range.constraintBlock >= 64))
          return TALOS_RT_INVALID_ARGUMENT;
        std::vector<DistRange> &groupRanges = distGroups[group];
        if (!groupRanges.empty()) {
          const DistRange &first = groupRanges.front();
          uint32_t targetFlag = TALOS_RT_RANDOM_DIST_TARGET_SIGNED;
          if (range.constraintBlock != first.constraintBlock ||
              range.targetOffset != first.targetOffset ||
              range.width != first.width ||
              (range.flags & targetFlag) != (first.flags & targetFlag))
            return TALOS_RT_INVALID_ARGUMENT;
        }
        groupRanges.push_back(range);
      }
      if (std::any_of(distGroups.begin(), distGroups.end(),
                      [](const auto &group) { return group.empty(); }))
        return TALOS_RT_INVALID_ARGUMENT;
      if (encodedSolveBefore)
        return TALOS_RT_INVALID_ARGUMENT;
    }
    std::vector<bool> guardSeen(weightedGroups.size(), false);
    for (const Instruction &instruction : instructions)
      if (instruction.opcode == TALOS_RT_RANDOM_END_DIST_GUARD_V1) {
        if (!weighted || instruction.operand >= guardSeen.size() ||
            guardSeen[instruction.operand])
          return TALOS_RT_INVALID_ARGUMENT;
        guardSeen[instruction.operand] = true;
      }

    std::vector<DomainGroup> domainGroups;
    uint64_t encodedDomainMask = 0;
    if (encodedDomains) {
      if (domainGroupCount == 0 || domainRecordCount == 0 ||
          domainGroupCount > domainRecordCount)
        return TALOS_RT_INVALID_ARGUMENT;
      domainGroups.resize(domainGroupCount);
      std::vector<uint8_t> seen(domainGroupCount, 0);
      cursor = program + domainRecordsOffset;
      for (uint32_t index = 0; index != domainRecordCount; ++index) {
        uint32_t groupIndex = read32(cursor);
        uint32_t targetOffset = read32(cursor + 4);
        uint16_t width = read16(cursor + 8);
        uint16_t reserved16 = read16(cursor + 10);
        uint32_t reserved32 = read32(cursor + 12);
        uint64_t patternMask = read64(cursor + 16);
        uint64_t patternValue = read64(cursor + 24);
        cursor += TALOS_RT_RANDOM_DOMAIN_RECORD_SIZE;
        uint64_t fieldMask = width == 64  ? UINT64_MAX
                             : width == 0 ? 0
                                          : (uint64_t{1} << width) - 1;
        if (groupIndex >= domainGroupCount || width == 0 || width > 64 ||
            targetOffset > aggregateWidth ||
            width > aggregateWidth - targetOffset || reserved16 != 0 ||
            reserved32 != 0 || (patternMask & ~fieldMask) != 0 ||
            (patternValue & ~patternMask) != 0 ||
            (width == 64 && patternMask == 0))
          return TALOS_RT_INVALID_ARGUMENT;
        DomainGroup &group = domainGroups[groupIndex];
        if (seen[groupIndex] &&
            (group.targetOffset != targetOffset || group.width != width))
          return TALOS_RT_INVALID_ARGUMENT;
        if (!seen[groupIndex]) {
          seen[groupIndex] = 1;
          group.targetOffset = targetOffset;
          group.width = width;
          group.targetMask = fieldMask << targetOffset;
          if ((group.targetMask & encodedDomainMask) != 0)
            return TALOS_RT_INVALID_ARGUMENT;
          encodedDomainMask |= group.targetMask;
        }
        for (const DomainPattern &other : group.patterns)
          if (((patternValue ^ other.value) & (patternMask & other.mask)) == 0)
            return TALOS_RT_INVALID_ARGUMENT;
        uint64_t freeMask = fieldMask & ~patternMask;
        unsigned freeBits = countBits(freeMask);
        bool fullCardinality = freeBits == 64;
        uint64_t cardinality = fullCardinality ? 0 : uint64_t{1} << freeBits;
        group.patterns.push_back({patternMask, patternValue, freeMask,
                                  cardinality, fullCardinality});
      }
      if (std::any_of(seen.begin(), seen.end(),
                      [](uint8_t value) { return value == 0; }))
        return TALOS_RT_INVALID_ARGUMENT;
      for (DomainGroup &group : domainGroups) {
        uint64_t cardinality = 0;
        bool fullCardinality = false;
        for (const DomainPattern &pattern : group.patterns) {
          if (fullCardinality || pattern.fullCardinality)
            return TALOS_RT_INVALID_ARGUMENT;
          uint64_t updated = 0;
          bool overflow = __builtin_add_overflow(cardinality,
                                                 pattern.cardinality, &updated);
          if (overflow) {
            if (updated != 0)
              return TALOS_RT_INVALID_ARGUMENT;
            fullCardinality = true;
          } else {
            cardinality = updated;
          }
        }
        group.cardinality = cardinality;
        group.fullCardinality = fullCardinality;
      }
    }

    uint64_t mask = widthMask(aggregateWidth);
    mutableMask &= mask;
    std::vector<uint64_t> solveLayers;
    bool activeSolveBefore = false;
    // Function-priority edges are filtered with the guarded source inventory
    // inside sampleRandomPlan before checking its effective ordering graph.
    if (encodedSolveBefore &&
        !(programFlags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY)) {
      if (!buildSolveBeforeLayers(solveEdges, mutableMask, constraintMask,
                                  solveLayers)) {
        talos::runtime::reportActiveSolveOrderCycle(context);
        return TALOS_RT_OK;
      }
      activeSolveBefore = !solveLayers.empty();
      // A stateless entry point cannot make exact non-power-of-two choices
      // for the conditional solve-order distribution. Compiler-generated
      // object randomization always uses the stateful entry point.
      if (activeSolveBefore && !randomState)
        return TALOS_RT_INVALID_ARGUMENT;
    }
    bool activeDist =
        std::any_of(distGroups.begin(), distGroups.end(),
                    [&](const std::vector<DistRange> &group) {
                      return constraintEnabled(group.front().constraintBlock,
                                               constraintMask);
                    });
    if (activeDist && !randomState)
      return TALOS_RT_INVALID_ARGUMENT;
    for (const std::vector<DistRange> &group : distGroups)
      if (constraintEnabled(group.front().constraintBlock, constraintMask))
        for (const DistRange &range : group)
          if ((range.flags & TALOS_RT_RANDOM_DIST_WEIGHT_SIGNED) != 0 &&
              (captures[range.weightCapture] & (uint64_t{1} << 63)) != 0)
            return TALOS_RT_OK;
    uint64_t domainMutableMask = 0;
    for (const DomainGroup &group : domainGroups) {
      uint64_t overlap = mutableMask & group.targetMask;
      if (overlap != 0 && overlap != group.targetMask)
        return TALOS_RT_INVALID_ARGUMENT;
      if (overlap != 0)
        domainMutableMask |= group.targetMask;
    }
    if (weighted || ((programFlags & TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM) &&
                     !encodedDist)) {
      if (!randomState)
        return TALOS_RT_INVALID_ARGUMENT;
      if (maxAttempts == 0)
        return TALOS_RT_OK;
      auto result = talos::runtime::sampleRandomPlan(
          program, bundleSize, &start, &mutableMask, 1, constraintMask,
          captures, nullptr, captureCount, outAssignment, randomState,
          solveLayers.data(), solveLayers.size(), nullptr,
          plan.nodes ? &plan : nullptr);
      if (result == talos::runtime::SamplerResult::Exhausted)
        return talos::runtime::reportSolverExhausted();
      if (result == talos::runtime::SamplerResult::OrderCycle) {
        talos::runtime::reportActiveSolveOrderCycle(context);
        return TALOS_RT_OK;
      }
      if (result == talos::runtime::SamplerResult::Satisfiable)
        *outSuccess = 1;
      return TALOS_RT_OK;
    }
    uint64_t ordinaryMutableMask = mutableMask & ~domainMutableMask;
    unsigned ordinaryMutableWidth = countBits(ordinaryMutableMask);
    uint64_t logicalDomain =
        ordinaryMutableWidth == 64 ? 0 : uint64_t{1} << ordinaryMutableWidth;
    bool fullLogicalDomain = ordinaryMutableWidth == 64;
    auto multiplyDomain = [&](uint64_t factor, bool fullFactor) -> bool {
      if (fullLogicalDomain || fullFactor) {
        if ((fullLogicalDomain && logicalDomain != 0) ||
            (fullFactor && factor != 0))
          return false;
        fullLogicalDomain = true;
        logicalDomain = 0;
        return true;
      }
      uint64_t updated = 0;
      bool overflow = __builtin_mul_overflow(logicalDomain, factor, &updated);
      if (overflow) {
        if (updated != 0)
          return false;
        fullLogicalDomain = true;
        logicalDomain = 0;
      } else {
        logicalDomain = updated;
      }
      return true;
    };
    for (const DomainGroup &group : domainGroups)
      if ((group.targetMask & mutableMask) != 0 &&
          !multiplyDomain(group.cardinality, group.fullCardinality))
        return TALOS_RT_INVALID_ARGUMENT;
    uint64_t attempts =
        fullLogicalDomain ? maxAttempts : std::min(maxAttempts, logicalDomain);
    bool complete = !fullLogicalDomain && attempts == logicalDomain;

    auto groupIndexForField = [&](const DomainGroup &group, uint64_t field,
                                  uint64_t &groupIndex) {
      uint64_t base = 0;
      for (const DomainPattern &pattern : group.patterns) {
        if ((field & pattern.mask) == pattern.value) {
          groupIndex = base + compressBits(field, pattern.freeMask);
          return true;
        }
        base += pattern.cardinality;
      }
      return false;
    };
    uint64_t candidateIndex = compressBits(start, ordinaryMutableMask);
    uint64_t multiplier =
        ordinaryMutableWidth == 64 ? 0 : uint64_t{1} << ordinaryMutableWidth;
    for (const DomainGroup &group : domainGroups) {
      if ((group.targetMask & mutableMask) == 0)
        continue;
      uint64_t field = (start >> group.targetOffset) & widthMask(group.width);
      uint64_t groupIndex = 0;
      if (!groupIndexForField(group, field, groupIndex)) {
        if (randomState && !group.fullCardinality) {
          talos_rt_status status = talos_rt_v1_random_state_bounded(
              randomState, group.cardinality, &groupIndex);
          if (status != TALOS_RT_OK)
            return status;
        } else {
          groupIndex = group.fullCardinality
                           ? field
                           : compressBits(field, widthMask(group.width)) %
                                 group.cardinality;
        }
      }
      candidateIndex += multiplier * groupIndex;
      multiplier *= group.cardinality;
    }
    auto materializeCandidate = [&](uint64_t index) {
      uint64_t candidate = (start & mask) & ~mutableMask;
      if (ordinaryMutableWidth == 64) {
        candidate |= expandBits(index, ordinaryMutableMask);
        return candidate;
      }
      uint64_t ordinaryRadix = uint64_t{1} << ordinaryMutableWidth;
      candidate |= expandBits(index & (ordinaryRadix - 1), ordinaryMutableMask);
      index >>= ordinaryMutableWidth;
      for (const DomainGroup &group : domainGroups) {
        if ((group.targetMask & mutableMask) == 0)
          continue;
        uint64_t groupIndex =
            group.fullCardinality ? index : index % group.cardinality;
        if (!group.fullCardinality)
          index /= group.cardinality;
        uint64_t base = 0;
        uint64_t field = 0;
        for (const DomainPattern &pattern : group.patterns) {
          if (pattern.fullCardinality ||
              groupIndex - base < pattern.cardinality) {
            field =
                pattern.value | expandBits(groupIndex - base, pattern.freeMask);
            break;
          }
          base += pattern.cardinality;
        }
        candidate |= field << group.targetOffset;
      }
      return candidate;
    };
    uint64_t candidate = materializeCandidate(candidateIndex);
    uint64_t hardFallback = 0;
    // The number of the assignments found so far that satisfy the same soft
    // constraints as the best one.
    uint64_t hardFallbackCount = 0;
    std::vector<uint8_t> bestSoft(softCount, 0);
    std::vector<uint8_t> soft(softCount, 1);
    std::vector<uint64_t> solveCandidates;
    struct WeightedCandidateGroup {
      uint64_t weight;
      std::vector<uint64_t> assignments;
    };
    std::vector<WeightedCandidateGroup> weightedCandidateGroups;
    std::unordered_map<uint64_t, size_t> weightedGroupIndices;
    uint64_t activeDistTargetMask = 0;
    for (const std::vector<DistRange> &group : distGroups) {
      const DistRange &first = group.front();
      if (!constraintEnabled(first.constraintBlock, constraintMask))
        continue;
      activeDistTargetMask |= widthMask(first.width) << first.targetOffset;
    }
    std::vector<Value> stack;
    stack.reserve(maxDepth);
    std::vector<Value> temporaries;
    temporaries.reserve(temporaryWidths.size());
    auto compareSoft = [&](const std::vector<uint8_t> &lhs,
                           const std::vector<uint8_t> &rhs) {
      for (size_t priority = softCount; priority != 0; --priority) {
        if (lhs[priority - 1] == rhs[priority - 1])
          continue;
        return lhs[priority - 1] > rhs[priority - 1] ? 1 : -1;
      }
      return 0;
    };
    auto candidateDistWeight = [&](uint64_t assignment, uint64_t &result) {
      result = 1;
      for (const std::vector<DistRange> &group : distGroups) {
        const DistRange &first = group.front();
        if (!constraintEnabled(first.constraintBlock, constraintMask))
          continue;
        uint64_t field =
            (assignment >> first.targetOffset) & widthMask(first.width);
        if ((first.flags & TALOS_RT_RANDOM_DIST_TARGET_SIGNED) != 0)
          field ^= uint64_t{1} << (first.width - 1);
        uint64_t groupWeight = 0;
        for (const DistRange &range : group) {
          bool matches =
              range.cardinality == 0 ||
              (field >= range.lower && field - range.lower < range.cardinality);
          if (!matches)
            continue;
          uint64_t weight = captures[range.weightCapture];
          if (weight != 0 && range.coefficient > UINT64_MAX / weight)
            return false;
          uint64_t contribution = weight * range.coefficient;
          if (groupWeight > UINT64_MAX - contribution)
            return false;
          groupWeight += contribution;
        }
        if (groupWeight == 0) {
          result = 0;
          return true;
        }
        if (result > UINT64_MAX / groupWeight)
          return false;
        result *= groupWeight;
      }
      return true;
    };
    for (uint64_t attempt = 0; attempt != attempts; ++attempt) {
      bool hard = false;
      if (!evaluate(instructions, stack, temporaries, candidate, constraintMask,
                    captures, hard, soft))
        return TALOS_RT_INVALID_ARGUMENT;
      bool satisfiesAllSoft = std::all_of(
          soft.begin(), soft.end(), [](uint8_t value) { return value != 0; });
      if (!activeSolveBefore && !activeDist && hard &&
          (!encodedSoft || satisfiesAllSoft)) {
        *outAssignment = candidate;
        *outSuccess = 1;
        return TALOS_RT_OK;
      }
      if (hard && activeDist) {
        uint64_t weight = 0;
        if (!candidateDistWeight(candidate, weight))
          return talos::runtime::reportSolverExhausted();
        int comparison =
            weightedCandidateGroups.empty() ? 1 : compareSoft(soft, bestSoft);
        if (weight != 0 && (!encodedSoft || comparison >= 0)) {
          if (encodedSoft && comparison > 0) {
            weightedCandidateGroups.clear();
            weightedGroupIndices.clear();
            bestSoft = soft;
          }
          uint64_t key = candidate & activeDistTargetMask;
          auto [found, inserted] = weightedGroupIndices.try_emplace(
              key, weightedCandidateGroups.size());
          if (inserted) {
            weightedCandidateGroups.push_back({weight, {candidate}});
          } else {
            WeightedCandidateGroup &group =
                weightedCandidateGroups[found->second];
            // A group's weight is a function only of its distributed target
            // fields and the entry captures. A mismatch therefore indicates
            // malformed metadata rather than a source-level distribution.
            if (group.weight != weight)
              return TALOS_RT_INVALID_ARGUMENT;
            group.assignments.push_back(candidate);
          }
        }
      } else if (hard && activeSolveBefore) {
        int comparison =
            solveCandidates.empty() ? 1 : compareSoft(soft, bestSoft);
        if (!encodedSoft || comparison >= 0) {
          if (encodedSoft && comparison > 0) {
            solveCandidates.clear();
            bestSoft = soft;
          }
          solveCandidates.push_back(candidate);
        }
      } else if (hard) {
        int comparison =
            hardFallbackCount == 0 ? 1 : compareSoft(soft, bestSoft);
        if (comparison > 0) {
          hardFallback = candidate;
          bestSoft = soft;
          hardFallbackCount = 1;
        } else if (comparison == 0 && randomState) {
          // Each of the best assignments has the same probability (IEEE
          // 1800-2023 18.5.9): the last of n replaces the choice in one case
          // out of n.
          uint64_t choice = 0;
          talos_rt_status status = talos_rt_v1_random_state_bounded(
              randomState, ++hardFallbackCount, &choice);
          if (status != TALOS_RT_OK)
            return status;
          if (choice == 0)
            hardFallback = candidate;
        }
      }
      ++candidateIndex;
      if (!fullLogicalDomain && candidateIndex == logicalDomain)
        candidateIndex = 0;
      candidate = materializeCandidate(candidateIndex);
    }
    // A search that ended before it has seen every assignment tells neither
    // that there is no solution, which 0 says (18.6.1), nor which soft
    // constraints cannot hold or how probable a solution is.
    if (!complete)
      return talos::runtime::reportSolverExhausted();
    if (activeDist) {
      if (weightedCandidateGroups.empty())
        return TALOS_RT_OK;
      uint64_t totalWeight = 0;
      for (const WeightedCandidateGroup &group : weightedCandidateGroups) {
        if (totalWeight > UINT64_MAX - group.weight)
          return talos::runtime::reportSolverExhausted();
        totalWeight += group.weight;
      }
      uint64_t selected = 0;
      talos_rt_status status =
          talos_rt_v1_random_state_bounded(randomState, totalWeight, &selected);
      if (status != TALOS_RT_OK)
        return status;
      for (const WeightedCandidateGroup &group : weightedCandidateGroups) {
        if (selected < group.weight) {
          uint64_t assignmentIndex = 0;
          if (group.assignments.size() != 1) {
            status = talos_rt_v1_random_state_bounded(
                randomState, group.assignments.size(), &assignmentIndex);
            if (status != TALOS_RT_OK)
              return status;
          }
          *outAssignment = group.assignments[assignmentIndex];
          *outSuccess = 1;
          return TALOS_RT_OK;
        }
        selected -= group.weight;
      }
      return TALOS_RT_INVALID_ARGUMENT;
    }
    if (activeSolveBefore) {
      if (solveCandidates.empty())
        return TALOS_RT_OK;

      auto chooseIndex = [&](uint64_t bound,
                             uint64_t &index) -> talos_rt_status {
        if (bound == 1) {
          index = 0;
          return TALOS_RT_OK;
        }
        return talos_rt_v1_random_state_bounded(randomState, bound, &index);
      };
      for (uint64_t layerMask : solveLayers) {
        std::vector<uint64_t> values;
        values.reserve(solveCandidates.size());
        for (uint64_t assignment : solveCandidates)
          values.push_back(assignment & layerMask);
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        uint64_t selectedIndex = 0;
        talos_rt_status status = chooseIndex(values.size(), selectedIndex);
        if (status != TALOS_RT_OK)
          return status;
        uint64_t selected = values[selectedIndex];
        solveCandidates.erase(
            std::remove_if(solveCandidates.begin(), solveCandidates.end(),
                           [&](uint64_t assignment) {
                             return (assignment & layerMask) != selected;
                           }),
            solveCandidates.end());
      }

      std::sort(solveCandidates.begin(), solveCandidates.end());
      uint64_t selectedIndex = 0;
      talos_rt_status status =
          chooseIndex(solveCandidates.size(), selectedIndex);
      if (status != TALOS_RT_OK)
        return status;
      *outAssignment = solveCandidates[selectedIndex];
      *outSuccess = 1;
      return TALOS_RT_OK;
    }
    // The best assignment satisfies the lexicographically best set of the soft
    // constraints.
    if (hardFallbackCount != 0) {
      *outAssignment = hardFallback;
      *outSuccess = 1;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_random_solve_modes(
    talos_rt_context *context, const uint8_t *program, uint64_t programSize,
    uint64_t start, uint64_t mutableMask, uint64_t constraintMask,
    uint64_t maxAttempts, const uint64_t *captures, uint64_t captureCount,
    uint64_t *outAssignment, uint32_t *outSuccess) {
  return randomSolveModesImpl(context, program, programSize, start, mutableMask,
                              constraintMask, maxAttempts, captures,
                              captureCount, outAssignment, outSuccess, nullptr);
}

extern "C" talos_rt_status talos_rt_v1_random_solve_modes_state(
    talos_rt_context *context, const uint8_t *program, uint64_t programSize,
    uint64_t start, uint64_t mutableMask, uint64_t constraintMask,
    uint64_t maxAttempts, uint64_t rngState, uint64_t rngIncrement,
    const uint64_t *captures, uint64_t captureCount, uint64_t *outAssignment,
    uint32_t *outSuccess, uint64_t *outRngState) {
  if (!outRngState)
    return TALOS_RT_INVALID_ARGUMENT;
  *outRngState = rngState;
  if ((rngIncrement & 1) == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_random_state_v1 randomState{rngState, rngIncrement};
  talos_rt_status status =
      randomSolveModesImpl(context, program, programSize, start, mutableMask,
                           constraintMask, maxAttempts, captures, captureCount,
                           outAssignment, outSuccess, &randomState);
  if (status == TALOS_RT_OK)
    *outRngState = randomState.state;
  return status;
}

extern "C" talos_rt_status talos_rt_v1_random_solve_masked(
    talos_rt_context *context, const uint8_t *program, uint64_t programSize,
    uint64_t start, uint64_t mutableMask, uint64_t maxAttempts,
    const uint64_t *captures, uint64_t captureCount, uint64_t *outAssignment,
    uint32_t *outSuccess) {
  return talos_rt_v1_random_solve_modes(
      context, program, programSize, start, mutableMask, 0, maxAttempts,
      captures, captureCount, outAssignment, outSuccess);
}

extern "C" talos_rt_status talos_rt_v1_random_solve(
    talos_rt_context *context, const uint8_t *program, uint64_t programSize,
    uint64_t start, uint64_t maxAttempts, const uint64_t *captures,
    uint64_t captureCount, uint64_t *outAssignment, uint32_t *outSuccess) {
  return talos_rt_v1_random_solve_masked(
      context, program, programSize, start, UINT64_MAX, maxAttempts, captures,
      captureCount, outAssignment, outSuccess);
}
