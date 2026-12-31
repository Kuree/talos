//===- LowerUnitRandomizeProposals.cpp - randomize() proposals ------------===//
//
// Serializes the constraint program of one randomize() call and plans what its
// sampler proposes: proposal tables, domains and definitions.
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"

#include "talos/Runtime/Runtime.h"
#include "talos/Solver/ConstraintSolver.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"

#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {
unsigned RandomizeLowering::buildSolveBeforeTable(ArrayRef<APInt> rows,
                                                  unsigned layer) {
  unsigned node = solveBeforeTableNodes.size();
  solveBeforeTableNodes.emplace_back();
  if (layer == solveBeforeLayerMasks.size()) {
    solveBeforeTableNodes[node].assignments.append(rows.begin(), rows.end());
    return node;
  }
  SmallVector<std::pair<APInt, SmallVector<APInt>>> groups;
  for (const APInt &row : rows) {
    APInt key = row & solveBeforeLayerMasks[layer];
    auto group = llvm::find_if(
        groups, [&](const auto &entry) { return entry.first == key; });
    if (group == groups.end()) {
      groups.emplace_back(key, SmallVector<APInt>{});
      group = std::prev(groups.end());
    }
    group->second.push_back(row);
  }
  llvm::sort(groups, [](const auto &lhs, const auto &rhs) {
    return lhs.first.ult(rhs.first);
  });
  SmallVector<unsigned> childNodes;
  for (const auto &group : groups)
    childNodes.push_back(buildSolveBeforeTable(group.second, layer + 1));
  solveBeforeTableNodes[node].children = std::move(childNodes);
  return node;
}

SmallVector<uint8_t> RandomizeLowering::serializeStateDefinitions() {
  // Predicates that share no state cannot contradict each other.
  bool shared = stateDefinitions.reads > stateDefinitions.states.size();
  for (auto [key, index] : stateDefinitions.states)
    shared |= programExpressionCaptures.contains(key);
  SmallVector<uint8_t> bytes;
  if (!shared)
    return bytes;
  auto append = [&](uint64_t value, unsigned size) {
    for (unsigned index = 0; index != size; ++index)
      bytes.push_back(static_cast<uint8_t>(value >> (index * 8)));
  };
  SmallVector<uint32_t> captures;
  uint32_t captureCount = static_cast<uint32_t>(programCaptures.size());
  for (auto [key, index] : stateDefinitions.states) {
    auto found = programExpressionCaptures.find(key);
    captures.push_back(found == programExpressionCaptures.end()
                           ? captureCount++
                           : found->second);
  }
  SmallVector<uint64_t> literals;
  SmallVector<uint32_t> literalIndices;
  for (const EncodedInstruction &encoded : stateDefinitions.instructions) {
    literalIndices.push_back(static_cast<uint32_t>(literals.size()));
    if (encoded.opcode != TALOS_RT_RANDOM_PUSH_LITERAL_V1) {
      literalIndices.back() = 0;
      continue;
    }
    APInt literal =
        encoded.literal.value_or(APInt(encoded.width, encoded.immediate));
    literals.append(literal.getRawData(),
                    literal.getRawData() + literal.getNumWords());
  }
  append(TALOS_RT_RANDOM_PROGRAM_MAGIC, 4);
  append(TALOS_RT_RANDOM_PROGRAM_VERSION_V2, 2);
  append(TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2, 2);
  append(totalWidth, 4);
  append(stateDefinitions.instructions.size(), 4);
  append(captureCount, 4);
  append(0, 4);
  append(literals.size(), 4);
  append(0, 4);
  for (auto [encoded, literal] :
       llvm::zip_equal(stateDefinitions.instructions, literalIndices)) {
    uint32_t operand = encoded.operand;
    if (encoded.opcode == TALOS_RT_RANDOM_PUSH_CAPTURE_V1 &&
        (operand & StateDefinitions::stateFlag))
      operand = captures[operand & ~StateDefinitions::stateFlag];
    append(encoded.opcode, 1);
    append(encoded.flags, 1);
    append(0, 2);
    append(encoded.width, 4);
    append(operand, 4);
    append(literal, 4);
  }
  for (uint64_t word : literals)
    append(word, 8);
  return bytes;
}

LogicalResult RandomizeLowering::serializeProgram() {
  if (hasNativeFunctionStages) {
    nativeSample = unit.addBlock();
    Block *legacy = unit.addBlock();
    Value staged = guardConstant(true);
    cf::CondBranchOp::create(builder, location, staged, nativeSample,
                             ValueRange{}, legacy, ValueRange{});
    unit.setCurrent(legacy);
  }

  auto append16 = [&](uint16_t value) {
    program.push_back(static_cast<uint8_t>(value));
    program.push_back(static_cast<uint8_t>(value >> 8));
  };
  auto append32 = [&](uint32_t value) {
    for (unsigned index = 0; index != 4; ++index)
      program.push_back(static_cast<uint8_t>(value >> (index * 8)));
  };
  auto append64 = [&](uint64_t value) {
    for (unsigned index = 0; index != 8; ++index)
      program.push_back(static_cast<uint8_t>(value >> (index * 8)));
  };
  bool hasFunctionEdgeOrigins = false;
  for (SolveBeforeEdge &edge : solveBeforeEdges)
    if (edge.source && !edge.origin) {
      auto found = prioritySourceInstructions.find(edge.source);
      if (found == prioritySourceInstructions.end() ||
          found->second >= (UINT32_MAX >> 1)) {
        emitError(location)
            << "constraint function ordering source was not encoded";
        return failure();
      }
      edge.origin = found->second + 1;
      hasFunctionEdgeOrigins = true;
    }
  hasFunctionEdgeOrigins |= !conditionalOrderGroups.empty();
  if (hasSequenceQueries && (hasNativeFunctionStages || useCyclicPlan)) {
    emitError(location) << "state sequence membership is not supported in "
                           "staged function or randc plans";
    return failure();
  }
#ifndef TALOS_ENABLE_Z3
  if (hasSequenceQueries) {
    emitError(location)
        << "state sequence membership requires compiler sampling plans";
    return failure();
  }
#endif
  uint32_t programFlags = emittedSoft ? TALOS_RT_RANDOM_PROGRAM_HAS_SOFT : 0;
  if (hasSequenceQueries)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES;
  if (hasFunctionEdgeOrigins)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_EDGE_ORIGINS;
  if (hasRealProgram)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_REAL;
#ifdef TALOS_ENABLE_Z3
  if (distPlans.empty())
    programFlags |= TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM;
  else
    programFlags |= TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED;
#endif
  if (hasSolveBefore)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE;
  if (hasFunctionPriority)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY;
  if (hasDynamicGuardInputs)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS;
  if (!distPlans.empty())
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_DIST;
  hasFiniteDomains = llvm::any_of(planned, [](const Property &property) {
    return !property.domains.empty();
  });
  if (hasFiniteDomains)
    programFlags |= TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS;
  wideProgram =
      hasSequenceQueries || hasNativeFunctionStages || useCyclicPlan ||
      totalWidth > 64 ||
      llvm::any_of(programInstructions, [](const EncodedInstruction &encoded) {
        return encoded.width > 64;
      });
  append32(TALOS_RT_RANDOM_PROGRAM_MAGIC);
  append16(wideProgram ? TALOS_RT_RANDOM_PROGRAM_VERSION_V2
                       : TALOS_RT_RANDOM_PROGRAM_VERSION_V1);
  append16(wideProgram ? TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2
                       : TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE);
  append32(static_cast<uint32_t>(totalWidth));
  append32(static_cast<uint32_t>(programInstructions.size()));
  append32(static_cast<uint32_t>(programCaptures.size()));
  append32(programFlags);
  SmallVector<uint64_t> literalWords;
  SmallVector<uint32_t> instructionAuxiliaries;
  llvm::DenseMap<const DomainPattern *, std::pair<uint32_t, uint32_t>>
      domainLiteralIndices;
  if (wideProgram) {
    for (const EncodedInstruction &encoded : programInstructions) {
      uint32_t auxiliary = 0;
      if (encoded.opcode == TALOS_RT_RANDOM_PUSH_LITERAL_V1) {
        APInt literal =
            encoded.literal.value_or(APInt(encoded.width, encoded.immediate));
        uint64_t words = literal.getNumWords();
        if (literalWords.size() > UINT32_MAX ||
            words > UINT32_MAX - literalWords.size()) {
          emitError(location) << "wide random literal pool exceeds 32 bits";
          return failure();
        }
        auxiliary = static_cast<uint32_t>(literalWords.size());
        literalWords.append(literal.getRawData(), literal.getRawData() + words);
      } else if (encoded.opcode == TALOS_RT_RANDOM_END_SOFT_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_END_SOFT_ROWS_V2 ||
                 encoded.opcode == TALOS_RT_RANDOM_END_DIST_WEIGHT_BIT_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1) {
        if (encoded.immediate > UINT32_MAX) {
          emitError(location) << "random soft priority exceeds 32 bits";
          return failure();
        }
        auxiliary = static_cast<uint32_t>(encoded.immediate);
      } else if (encoded.opcode == TALOS_RT_RANDOM_INSIDE_SEQUENCE_V2 ||
                 encoded.opcode == TALOS_RT_RANDOM_FOREACH_BEGIN_V2 ||
                 encoded.opcode == TALOS_RT_RANDOM_FOREACH_END_V2) {
        auxiliary = static_cast<uint32_t>(encoded.immediate);
      } else if (encoded.immediate != 0) {
        emitError(location)
            << "wide random instruction has an unencodable auxiliary";
        return failure();
      }
      instructionAuxiliaries.push_back(auxiliary);
    }
    for (const Property &property : planned)
      for (const PropertyDomain &domain : property.domains) {
        if (domain.width <= 64)
          continue;
        for (const DomainPattern &pattern : domain.patterns) {
          uint64_t words = pattern.mask.getNumWords();
          if (literalWords.size() > UINT32_MAX ||
              words * 2 > UINT32_MAX - literalWords.size()) {
            emitError(location) << "wide random literal pool exceeds 32 bits";
            return failure();
          }
          uint32_t maskIndex = static_cast<uint32_t>(literalWords.size());
          literalWords.append(pattern.mask.getRawData(),
                              pattern.mask.getRawData() + words);
          uint32_t valueIndex = static_cast<uint32_t>(literalWords.size());
          literalWords.append(pattern.value.getRawData(),
                              pattern.value.getRawData() + words);
          domainLiteralIndices[&pattern] = {maskIndex, valueIndex};
        }
      }
    append32(static_cast<uint32_t>(literalWords.size()));
    append32(0);
  }
  for (auto [index, encoded] : llvm::enumerate(programInstructions)) {
    program.push_back(encoded.opcode);
    if (wideProgram) {
      program.push_back(encoded.flags);
      append16(0);
      append32(encoded.width);
      append32(encoded.operand);
      append32(instructionAuxiliaries[index]);
    } else {
      program.push_back(static_cast<uint8_t>(encoded.width));
      program.push_back(encoded.flags);
      program.push_back(0);
      append32(encoded.operand);
      append64(encoded.literal ? encoded.literal->getZExtValue()
                               : encoded.immediate);
    }
  }
  for (uint64_t word : literalWords)
    append64(word);
  if (hasSolveBefore) {
    append32(static_cast<uint32_t>(solveBeforeEdges.size()));
    for (const SolveBeforeEdge &edge : solveBeforeEdges) {
      for (const APInt *bits : {&edge.beforeMask, &edge.afterMask}) {
        if (wideProgram) {
          for (unsigned word = 0; word != bits->getNumWords(); ++word)
            append64(bits->getRawData()[word]);
        } else {
          append64(bits->getZExtValue());
        }
      }
      append32(edge.constraintBlock);
      append32((edge.functionPriority
                    ? TALOS_RT_RANDOM_SOLVE_EDGE_FUNCTION_PRIORITY
                    : 0u) |
               (edge.origin << TALOS_RT_RANDOM_SOLVE_EDGE_ORIGIN_SHIFT));
    }
  }
  if (hasFunctionPriority) {
    // Give the sampler the boundaries of possible partial arguments. Only
    // the live calls determine which bits share a stage (18.5.11, 18.5.12).
    SmallVector<std::pair<unsigned, unsigned>> ranges;
    for (auto [index, property] : llvm::enumerate(planned)) {
      if (getRandomRealElementType(property.type))
        continue;
      auto array = getFixedRandomArrayLayout(property.type);
      unsigned width = array ? array->elementWidth : property.width;
      if (width <= 1)
        continue;
      for (unsigned i = 0; i < property.width; i += width) {
        unsigned first = propertyOffsets[index] + i;
        APInt mask = APInt::getBitsSet(assignmentWidth, first, first + width);
        if (llvm::any_of(priorityInputRecords, [&](const auto &record) {
              APInt part = record.arguments & mask;
              return !part.isZero() && (record.maskCapture || part != mask);
            }))
          ranges.emplace_back(first, width);
      }
    }
    if (!ranges.empty()) {
      append32(UINT32_MAX);
      append32(ranges.size());
      for (auto [first, width] : ranges) {
        append32(first);
        append32(width);
      }
    }
    append32(static_cast<uint32_t>(priorityInputRecords.size()));
    for (const auto &record : priorityInputRecords) {
      append32(record.index);
      append32(record.maskCapture);
      for (const APInt *inputs : {&record.references, &record.arguments})
        for (unsigned word = 0; word != inputs->getNumWords(); ++word)
          append64(inputs->getRawData()[word]);
    }
  }
  if (!distPlans.empty()) {
    append32(static_cast<uint32_t>(distPlans.size()));
    uint32_t recordCount = 0;
    for (const DistPlan &plan : distPlans)
      recordCount += static_cast<uint32_t>(plan.ranges.size());
    append32(recordCount);
    for (auto [group, plan] : llvm::enumerate(distPlans)) {
      for (const DistRangePlan &range : plan.ranges) {
        append32(static_cast<uint32_t>(group));
        append32(plan.constraintBlock);
        append32(plan.target.exported ? 0 : plan.target.offset);
        append16(static_cast<uint16_t>(plan.target.width));
        append16(rawDistWeights && plan.softSource
                     ? static_cast<uint16_t>(
                           softPriorities.lookup(plan.softSource) + 1)
                     : 0);
        append64(range.lower);
        append64(range.cardinality);
        append64(rawDistWeights ? range.itemIdentity : range.coefficient);
        append32(range.weightCapture);
        uint32_t flags =
            range.weightSigned ? TALOS_RT_RANDOM_DIST_WEIGHT_SIGNED : 0;
        if (rawDistWeights) {
          flags |= TALOS_RT_RANDOM_DIST_RAW_WEIGHT;
          if (range.perRange)
            flags |= TALOS_RT_RANDOM_DIST_PER_RANGE;
          flags |= range.intervalFlags;
          if (hasExpressionWeight(range.weightCapture))
            flags |= TALOS_RT_RANDOM_DIST_EXPRESSION_WEIGHT;
        }
        if (plan.target.isSigned)
          flags |= TALOS_RT_RANDOM_DIST_TARGET_SIGNED;
        if (plan.target.exported)
          flags |= TALOS_RT_RANDOM_DIST_EXPRESSION_TARGET;
        append32(flags);
      }
    }
  }
  if (hasFiniteDomains) {
    uint32_t groupCount = 0;
    uint32_t recordCount = 0;
    for (const Property &property : planned) {
      groupCount += static_cast<uint32_t>(property.domains.size());
      for (const PropertyDomain &domain : property.domains)
        recordCount += static_cast<uint32_t>(domain.patterns.size());
    }
    append32(groupCount);
    append32(recordCount);
    uint32_t group = 0;
    uint32_t propertyOffset = 0;
    for (const Property &property : planned) {
      for (const PropertyDomain &domain : property.domains) {
        for (const DomainPattern &pattern : domain.patterns) {
          append32(group);
          append32(propertyOffset + domain.offset);
          append32(domain.width);
          if (domain.width > 64) {
            append32(TALOS_RT_RANDOM_DOMAIN_LITERAL_WORDS);
            auto [maskIndex, valueIndex] =
                domainLiteralIndices.lookup(&pattern);
            append64(maskIndex);
            append64(valueIndex);
          } else {
            append32(0);
            append64(pattern.mask.getZExtValue());
            append64(pattern.value.getZExtValue());
          }
        }
        ++group;
      }
      propertyOffset += property.width;
    }
  }
  constexpr uint64_t maxFallbackAttempts = uint64_t{1} << 20;
  for (const Property &property : planned) {
    if (property.isRandC)
      continue;
    uint64_t cardinality = propertyDomainCardinality(property);
    if (cardinality == 0 || cardinality > maxFallbackAttempts ||
        fallbackAttempts > maxFallbackAttempts / cardinality) {
      fallbackAttempts = maxFallbackAttempts;
      completeFallbackDomain = false;
      break;
    }
    fallbackAttempts *= cardinality;
  }
  useForeachRankSampler =
      hasRuntimeForeachConstraint && completeFallbackDomain && !hasRandC &&
      !hasSoftConstraint && !hasRealProgram && !hasFunctionPriority &&
      !hasSolveBefore && distPlans.empty() && plannedContainers.empty();
  // The candidate checker decides a foreach that the solver does not take.
  // Only a search of every value can then tell that no solution exists, which
  // is when randomize() returns 0 (IEEE 1800-2023 18.6.1).
  bool triesEachRandC = hasRandC && planned.size() == 1 && !hasSoftConstraint &&
                        plannedContainers.empty();
  if (hasRuntimeForeachConstraint && !checkerOnly && !useForeachRankSampler &&
      !triesEachRandC) {
    emitError(location)
        << "a foreach constraint over a dynamic array, queue or associative "
           "array with this body requires at most 2^20 values of the random "
           "variables, no soft or dist constraint and no random container, or "
           "a single randc variable";
    return failure();
  }
  if (!rawDistWeights && hasFiniteDomains && !distPlans.empty() &&
      !completeFallbackDomain) {
    emitError(location)
        << "dist over a finite semantic domain currently requires exhaustive "
           "fallback traversal of at most 2^20 aggregate assignments";
    return failure();
  }
  if (!hasRealProgram) {
    solver::RandomFixedModes fixedModes;
    SmallVector<bool> fixedDomains;
    fixedModes.constraintBlocks = getFixedConstraintModes();
    if (auto fixed = sim::get<sim::metadata::RandomFixedDomains>(op))
      fixedModes.domainGroups = fixed.asArrayRef();
    if (scopeRandomize) {
      for (const Property &property : planned)
        fixedDomains.append(property.domains.size(), true);
      fixedModes.domainGroups = fixedDomains;
    }
    // Z3 also takes the value of a capture that is constant, such as a cast or
    // arithmetic with localparams that the frontend did not fold. The layout of
    // the captures at run time stays the same.
    DenseMap<Value, Attribute> foldedValues;
    unsigned foldedNodes = 0;
    std::function<Attribute(Value)> foldValue = [&](Value value) -> Attribute {
      if (auto found = foldedValues.find(value); found != foldedValues.end())
        return found->second;
      constexpr unsigned maxNodes = 256;
      Operation *defining = value.getDefiningOp();
      if (!defining || ++foldedNodes > maxNodes ||
          defining->getNumRegions() != 0 || defining->getNumResults() != 1 ||
          !isMemoryEffectFree(defining))
        return {};
      foldedValues[value] = {};
      // The scalar of an enum or structure that was built from one.
      if (auto flatten = dyn_cast<sim::SimPackedFlattenOp>(defining))
        if (auto unflatten =
                flatten.getInput().getDefiningOp<sim::SimPackedUnflattenOp>())
          return foldedValues[value] = foldValue(unflatten.getInput());
      SmallVector<Attribute> operands;
      for (Value operand : defining->getOperands())
        operands.push_back(foldValue(operand));
      SmallVector<OpFoldResult> folded;
      if (failed(defining->fold(operands, folded)) || folded.size() != 1)
        return {};
      auto result = dyn_cast<Attribute>(folded.front());
      if (auto same = dyn_cast<Value>(folded.front()); same && same != value)
        result = foldValue(same);
      return foldedValues[value] = result;
    };
    auto evaluateConstantCapture = [&](Value root) -> std::optional<APInt> {
      foldedNodes = 0;
      auto integer = isa<IntegerType>(root.getType())
                         ? dyn_cast_or_null<IntegerAttr>(foldValue(root))
                         : IntegerAttr{};
      return integer ? std::optional<APInt>(integer.getValue()) : std::nullopt;
    };
    SmallVector<std::optional<APInt>> constantCaptures(programCaptures.size());
    bool anyConstantCapture = false;
    for (uint32_t index = 0; index != programCaptures.size(); ++index) {
      if (hasExpressionWeight(index) || expressionBounds.contains(index))
        continue;
      if (std::optional<APInt> folded =
              evaluateConstantCapture(programCaptures[index])) {
        constantCaptures[index] = std::move(*folded);
        anyConstantCapture = true;
      }
    }
    SmallVector<uint8_t> definitions = serializeStateDefinitions();
    // A plan for the elements of a container runs once for each element, and
    // not at all without one.
    analysis = solver::analyzeRandomProgram(
        program.data(), program.size(), /*resourceLimit=*/100000,
        /*preferGlobalAssignmentTable=*/hasSolveBefore,
        elementBindings ? nullptr : &fixedModes,
        anyConstantCapture ? ArrayRef(constantCaptures)
                           : ArrayRef<std::optional<APInt>>(),
        definitions);
  }
  softProposalExact = !hasSoftConstraint || analysis.softPreferencesResolved;

  aggregateMask = domainMask;
  validAssignmentTable =
      distPlans.empty() && analysis.assignmentTables.empty() &&
      !analysis.assignmentTable.empty() &&
      analysis.assignmentTable.size() <= maxMaterializedAssignmentTableSize &&
      llvm::all_of(analysis.assignmentTable, [&](const APInt &assignment) {
        return assignment.getBitWidth() <= assignmentWidth &&
               (assignment.zextOrTrunc(assignmentWidth) & ~aggregateMask)
                   .isZero();
      });
  powerOfTwoAssignmentTable =
      validAssignmentTable && (analysis.assignmentTable.size() &
                               (analysis.assignmentTable.size() - 1)) == 0;
  if (validAssignmentTable)
    for (const APInt &assignment : analysis.assignmentTable)
      proposalAssignments.push_back(assignment.zextOrTrunc(assignmentWidth));

  if (hasSolveBefore) {
    if (validAssignmentTable && softProposalExact)
      solveBeforeTableRoot = buildSolveBeforeTable(proposalAssignments, 0);
  }
  return success();
}

uint64_t RandomizeLowering::getFixedConstraintModes() {
  if (scopeRandomize || constraintCount == 0)
    return UINT64_MAX;
  auto attribute = sim::get<sim::metadata::RandomFixedConstraintModes>(op);
  uint64_t fixed = attribute ? attribute.getValue().getZExtValue() : 0;
  if (!nestedConstraintModes)
    return fixed;
  // A null handle has no constraints (IEEE 1800-2023 18.4, 18.5.8). Only a
  // dispatch that selected this alternative for an object rules that out.
  auto selectedPlans = sim::get<sim::metadata::RandomizeNestedPlans>(op);
  auto isSelectedObject = [&](sim::RandomNestedObjectAttr object) {
    if (!selectedPlans)
      return false;
    SmallVector<Attribute> path;
    path.push_back(object.getField());
    if (auto element = object.getElement())
      path.push_back(element);
    if (ArrayAttr steps = object.getPath())
      for (auto step : steps.getAsRange<sim::RandomObjectStepAttr>()) {
        path.push_back(step.getField());
        if (auto element = step.getElement())
          path.push_back(element);
      }
    return llvm::any_of(
        selectedPlans.getAsRange<sim::RandomNestedSelectionAttr>(),
        [&](sim::RandomNestedSelectionAttr selection) {
          if (!selection.getTarget())
            return false;
          if (ArrayAttr selected = selection.getPath())
            return selected.getValue() == ArrayRef<Attribute>(path);
          return path.size() == 1 && selection.getField() == object.getField();
        });
  };
  for (auto entry :
       nestedConstraintModes.getAsRange<sim::RandomNestedConstraintsAttr>()) {
    if (isSelectedObject(entry.getObject()))
      continue;
    for (int64_t index : entry.getGlobalIndices().asArrayRef())
      if (index >= 0 && index < 64)
        fixed &= ~(uint64_t{1} << index);
  }
  return fixed;
}

uint32_t RandomizeLowering::canonicalProposalField(uint32_t offset,
                                                   unsigned width) {
  auto alias = llvm::find_if(proposalAliases, [&](const ProposalAlias &item) {
    return item.targetOffset == offset && item.width == width;
  });
  return alias == proposalAliases.end() ? offset : alias->sourceOffset;
}

bool RandomizeLowering::isDefinitionUnary(uint8_t opcode) {
  return (opcode >= TALOS_RT_RANDOM_CAST_V1 &&
          opcode <= TALOS_RT_RANDOM_LOGICAL_NOT_V1) ||
         opcode == TALOS_RT_RANDOM_COUNT_ONES_V1 ||
         opcode == TALOS_RT_RANDOM_CLOG2_V1;
}

bool RandomizeLowering::isDefinitionBinary(uint8_t opcode) {
  return (opcode >= TALOS_RT_RANDOM_ADD_V1 &&
          opcode <= TALOS_RT_RANDOM_LOGICAL_EQUIV_V1) ||
         (opcode >= TALOS_RT_RANDOM_DIV_V1 &&
          opcode <= TALOS_RT_RANDOM_POWER_V1);
}

Value RandomizeLowering::selectAssignmentTable(ArrayRef<APInt> assignments,
                                               Value index) {
  Value assignment = constantAssignment(assignments.front());
  for (auto [tableIndex, tableAssignment] :
       llvm::enumerate(llvm::drop_begin(assignments))) {
    Value selected =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              index, constantLike(index, tableIndex + 1));
    assignment = arith::SelectOp::create(builder, location, selected,
                                         constantAssignment(tableAssignment),
                                         assignment);
  }
  return assignment;
}

FailureOr<Value>
RandomizeLowering::materializeProposal(Value rawAssignment,
                                       ArrayRef<Value> domainIndices) {
  size_t sampledDomainIndex = 0;
  if (sampledSolveBeforeAssignment)
    return sampledSolveBeforeAssignment;
  if (!proposalAssignments.empty()) {
    if (proposalAssignments.size() == 1)
      return constantAssignment(proposalAssignments.front());
    Value index =
        powerOfTwoAssignmentTable
            ? arith::AndIOp::create(
                  builder, location, rawAssignment,
                  constantAssignment64(proposalAssignments.size() - 1))
                  .getResult()
            : arith::RemUIOp::create(
                  builder, location, rawAssignment,
                  constantAssignment64(proposalAssignments.size()))
                  .getResult();
    return selectAssignmentTable(proposalAssignments, index);
  }
  Value assignment = rawAssignment;
  if (sampledComponentAssignment)
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~proposalAssignmentTableMask)),
        sampledComponentAssignment);
  for (const ProposalDomain &domain : proposalDomains) {
    Value fieldBits;
    if (domain.powerOfTwo) {
      fieldBits = rawAssignment;
      if (domain.offset != 0)
        fieldBits = arith::ShRUIOp::create(builder, location, fieldBits,
                                           constantAssignment64(domain.offset));
      fieldBits =
          arith::AndIOp::create(builder, location, fieldBits,
                                constantAssignment64(domain.cardinality - 1));
    } else {
      fieldBits = domainIndices[sampledDomainIndex++];
    }
    if (domain.lower != 0)
      fieldBits = arith::AddIOp::create(builder, location, fieldBits,
                                        constantLike(fieldBits, domain.lower));
    if (domain.isSigned)
      fieldBits = arith::XOrIOp::create(
          builder, location, fieldBits,
          constantLike(fieldBits, uint64_t{1} << (domain.width - 1)));
    if (fieldBits.getType() != assignmentType)
      fieldBits =
          arith::ExtUIOp::create(builder, location, assignmentType, fieldBits);
    if (domain.offset != 0)
      fieldBits = arith::ShLIOp::create(builder, location, fieldBits,
                                        constantAssignment64(domain.offset));
    APInt fieldMask =
        APInt::getLowBitsSet(assignmentWidth, domain.width).shl(domain.offset);
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~fieldMask)),
        fieldBits);
  }
  for (const ProposalFiniteDomain &domain : proposalFiniteDomains) {
    Value fieldIndex = domainIndices[sampledDomainIndex++];
    Value fieldBits =
        materializePropertyDomainIndex(*domain.property, fieldIndex);
    if (fieldBits.getType() != assignmentType)
      fieldBits =
          arith::ExtUIOp::create(builder, location, assignmentType, fieldBits);
    if (domain.offset != 0)
      fieldBits = arith::ShLIOp::create(builder, location, fieldBits,
                                        constantAssignment64(domain.offset));
    APInt fieldMask =
        APInt::getLowBitsSet(assignmentWidth, domain.property->width)
            .shl(domain.offset);
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~fieldMask)),
        fieldBits);
  }
  for (const ProposalCaptureDomain &bound : proposalCaptureDomains) {
    Value fieldBits = domainIndices[sampledDomainIndex++];
    fieldBits =
        arith::AddIOp::create(builder, location, fieldBits, bound.lower);
    if (bound.isSigned)
      fieldBits =
          arith::XOrIOp::create(builder, location, fieldBits,
                                constant64(uint64_t{1} << (bound.width - 1)));
    if (fieldBits.getType() != assignmentType)
      fieldBits =
          arith::ExtUIOp::create(builder, location, assignmentType, fieldBits);
    if (bound.offset != 0)
      fieldBits = arith::ShLIOp::create(builder, location, fieldBits,
                                        constantAssignment64(bound.offset));
    APInt fieldMask =
        APInt::getLowBitsSet(assignmentWidth, bound.width).shl(bound.offset);
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~fieldMask)),
        fieldBits);
  }
  assert(sampledDomainIndex == sampledDomainIndices.size() &&
         "proposal domain sample count must match the materialized domains");
  struct DefinitionValue {
    Value bits;
    unsigned width;
  };
  auto maskDefinitionValue = [&](Value bits, unsigned width) {
    if (assignmentWidth <= 64) {
      if (width == 64)
        return bits;
      return arith::AndIOp::create(builder, location, bits,
                                   constant64((uint64_t{1} << width) - 1))
          .getResult();
    }
    auto inputType = cast<IntegerType>(bits.getType());
    if (inputType.getWidth() == width)
      return bits;
    auto outputType = IntegerType::get(function.getContext(), width);
    if (inputType.getWidth() > width)
      return arith::TruncIOp::create(builder, location, outputType, bits)
          .getResult();
    return arith::ExtUIOp::create(builder, location, outputType, bits)
        .getResult();
  };
  auto resizeDefinitionValue = [&](DefinitionValue input, unsigned width,
                                   bool signExtend) {
    if (assignmentWidth <= 64) {
      Value bits = input.bits;
      if (input.width < width && signExtend) {
        unsigned shift = 64 - input.width;
        bits =
            arith::ShLIOp::create(builder, location, bits, constant64(shift));
        bits =
            arith::ShRSIOp::create(builder, location, bits, constant64(shift));
      }
      return maskDefinitionValue(bits, width);
    }
    if (input.width == width)
      return input.bits;
    auto outputType = IntegerType::get(function.getContext(), width);
    if (input.width > width)
      return arith::TruncIOp::create(builder, location, outputType, input.bits)
          .getResult();
    if (signExtend)
      return arith::ExtSIOp::create(builder, location, outputType, input.bits)
          .getResult();
    return arith::ExtUIOp::create(builder, location, outputType, input.bits)
        .getResult();
  };
  auto definitionTruth = [&](Value bits) {
    return arith::CmpIOp::create(
               builder, location, arith::CmpIPredicate::ne, bits,
               assignmentWidth <= 64 ? constant64(0) : constantLike(bits, 0))
        .getResult();
  };
  auto definitionBooleanBits = [&](Value condition) {
    if (assignmentWidth <= 64)
      return arith::ExtUIOp::create(builder, location, i64, condition)
          .getResult();
    return condition;
  };
  auto definitionConstant = [&](unsigned width, const APInt &value) {
    if (assignmentWidth <= 64)
      return constant64(value.zextOrTrunc(64).getZExtValue());
    auto type = IntegerType::get(function.getContext(), width);
    return arith::ConstantOp::create(
               builder, location, type,
               builder.getIntegerAttr(type, value.zextOrTrunc(width)))
        .getResult();
  };
  for (const ProposalDefinition &definition : proposalDefinitions) {
    SmallVector<DefinitionValue> stack;
    for (const EncodedInstruction &encoded :
         llvm::ArrayRef(programInstructions)
             .slice(definition.expressionBegin,
                    definition.expressionEnd - definition.expressionBegin)) {
      bool signedOperation =
          (encoded.flags & TALOS_RT_RANDOM_INSTRUCTION_SIGNED) != 0;
      if (encoded.opcode == TALOS_RT_RANDOM_PUSH_VARIABLE_V1) {
        uint32_t sourceOffset =
            canonicalProposalField(encoded.operand, encoded.width);
        Value bits = assignment;
        if (sourceOffset != 0)
          bits = arith::ShRUIOp::create(builder, location, bits,
                                        constantAssignment64(sourceOffset));
        stack.push_back(
            {maskDefinitionValue(bits, encoded.width), encoded.width});
        continue;
      }
      if (encoded.opcode == TALOS_RT_RANDOM_PUSH_CAPTURE_V1) {
        stack.push_back({maskDefinitionValue(programCaptures[encoded.operand],
                                             encoded.width),
                         encoded.width});
        continue;
      }
      if (encoded.opcode == TALOS_RT_RANDOM_PUSH_LITERAL_V1) {
        APInt literal =
            encoded.literal.value_or(APInt(encoded.width, encoded.immediate));
        stack.push_back(
            {definitionConstant(encoded.width, literal), encoded.width});
        continue;
      }
      if (encoded.opcode == TALOS_RT_RANDOM_SELECT_V1) {
        if (stack.size() < 3)
          return failure();
        DefinitionValue falseValue = stack.pop_back_val();
        DefinitionValue trueValue = stack.pop_back_val();
        DefinitionValue condition = stack.pop_back_val();
        Value isTrue = definitionTruth(condition.bits);
        Value whenTrue =
            resizeDefinitionValue(trueValue, encoded.width, signedOperation);
        Value whenFalse =
            resizeDefinitionValue(falseValue, encoded.width, signedOperation);
        Value bits = arith::SelectOp::create(builder, location, isTrue,
                                             whenTrue, whenFalse);
        stack.push_back(
            {maskDefinitionValue(bits, encoded.width), encoded.width});
        continue;
      }
      if (isDefinitionUnary(encoded.opcode)) {
        if (stack.empty())
          return failure();
        DefinitionValue input = stack.pop_back_val();
        Value bits = input.bits;
        if (encoded.opcode <= TALOS_RT_RANDOM_BIT_NOT_V1)
          bits = resizeDefinitionValue(input, encoded.width, signedOperation);
        if (encoded.opcode == TALOS_RT_RANDOM_NEG_V1)
          bits = arith::SubIOp::create(builder, location, constantLike(bits, 0),
                                       bits);
        else if (encoded.opcode == TALOS_RT_RANDOM_BIT_NOT_V1)
          bits = arith::XOrIOp::create(
              builder, location, bits,
              definitionConstant(encoded.width,
                                 APInt::getAllOnes(encoded.width)));
        else if (encoded.opcode == TALOS_RT_RANDOM_REDUCE_AND_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_REDUCE_NAND_V1) {
          Value allOnes =
              definitionConstant(input.width, APInt::getAllOnes(input.width));
          arith::CmpIPredicate predicate =
              encoded.opcode == TALOS_RT_RANDOM_REDUCE_AND_V1
                  ? arith::CmpIPredicate::eq
                  : arith::CmpIPredicate::ne;
          bits = definitionBooleanBits(arith::CmpIOp::create(
              builder, location, predicate, input.bits, allOnes));
        } else if (encoded.opcode == TALOS_RT_RANDOM_REDUCE_OR_V1) {
          bits = definitionBooleanBits(definitionTruth(input.bits));
        } else if (encoded.opcode == TALOS_RT_RANDOM_REDUCE_XOR_V1 ||
                   encoded.opcode == TALOS_RT_RANDOM_REDUCE_XNOR_V1) {
          bits = assignmentWidth <= 64
                     ? constant64(0)
                     : arith::ConstantOp::create(builder, location,
                                                 builder.getI1Type(),
                                                 builder.getBoolAttr(false))
                           .getResult();
          for (unsigned bit = 0; bit != input.width; ++bit) {
            Value bitValue = input.bits;
            if (bit != 0)
              bitValue = arith::ShRUIOp::create(builder, location, bitValue,
                                                constantLike(bitValue, bit));
            bitValue = arith::AndIOp::create(builder, location, bitValue,
                                             constantLike(bitValue, 1));
            // IEEE 1800-2017 11.4.9: each step applies the operator between
            // the one-bit result of the prior step and the next bit of the
            // operand. The accumulator is a value of this program, which
            // holds every value in an i64 below 65 bits, so the folded bit
            // joins it in that representation rather than as a bare i1.
            bits = arith::XOrIOp::create(
                builder, location, bits,
                definitionBooleanBits(definitionTruth(bitValue)));
          }
          if (encoded.opcode == TALOS_RT_RANDOM_REDUCE_XNOR_V1)
            bits = arith::XOrIOp::create(
                builder, location, bits,
                assignmentWidth <= 64
                    ? constant64(1)
                    : arith::ConstantOp::create(builder, location,
                                                builder.getI1Type(),
                                                builder.getBoolAttr(true))
                          .getResult());
        } else if (encoded.opcode == TALOS_RT_RANDOM_COUNT_ONES_V1 ||
                   encoded.opcode == TALOS_RT_RANDOM_CLOG2_V1) {
          // Use the same unsigned bit-vector meaning as the SMT and
          // residual interpreters. Arithmetic shifts are unnecessary here.
          bits = definitionConstant(encoded.width, APInt(encoded.width, 0));
          for (unsigned bit = 0; bit != input.width; ++bit) {
            Value bitValue = input.bits;
            if (encoded.opcode == TALOS_RT_RANDOM_COUNT_ONES_V1) {
              if (bit != 0)
                bitValue = arith::ShRUIOp::create(builder, location, bitValue,
                                                  constantLike(bitValue, bit));
              bitValue = arith::AndIOp::create(builder, location, bitValue,
                                               constantLike(bitValue, 1));
              bits = arith::AddIOp::create(
                  builder, location, bits,
                  resizeDefinitionValue({maskDefinitionValue(bitValue, 1), 1},
                                        encoded.width, false));
            } else {
              Value threshold = definitionConstant(
                  input.width, APInt::getOneBitSet(input.width, bit));
              Value above = arith::CmpIOp::create(builder, location,
                                                  arith::CmpIPredicate::ugt,
                                                  bitValue, threshold);
              bits = arith::SelectOp::create(
                  builder, location, above,
                  definitionConstant(encoded.width,
                                     APInt(encoded.width, bit + 1)),
                  bits);
            }
          }
        } else if (encoded.opcode == TALOS_RT_RANDOM_REDUCE_NOR_V1 ||
                   encoded.opcode == TALOS_RT_RANDOM_LOGICAL_NOT_V1) {
          bits = definitionBooleanBits(
              arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                    input.bits, constantLike(input.bits, 0)));
        }
        stack.push_back(
            {maskDefinitionValue(bits, encoded.width), encoded.width});
        continue;
      }
      if (!isDefinitionBinary(encoded.opcode) || stack.size() < 2)
        return failure();
      DefinitionValue rhs = stack.pop_back_val();
      DefinitionValue lhs = stack.pop_back_val();
      if (encoded.opcode == TALOS_RT_RANDOM_SHIFT_LEFT_V1 ||
          encoded.opcode == TALOS_RT_RANDOM_SHIFT_RIGHT_V1 ||
          encoded.opcode == TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1) {
        bool arithmeticRight =
            encoded.opcode == TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1;
        unsigned operationWidth = std::max(encoded.width, rhs.width);
        Value left =
            resizeDefinitionValue(lhs, operationWidth, arithmeticRight);
        Value right =
            resizeDefinitionValue(rhs, operationWidth, /*signExtend=*/false);
        Value oversized =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::uge,
                                  right, constantLike(right, encoded.width));
        Value safeAmount = arith::SelectOp::create(
            builder, location, oversized, constantLike(right, 0), right);
        Value shifted;
        if (encoded.opcode == TALOS_RT_RANDOM_SHIFT_LEFT_V1)
          shifted = arith::ShLIOp::create(builder, location, left, safeAmount);
        else if (arithmeticRight)
          shifted = arith::ShRSIOp::create(builder, location, left, safeAmount);
        else
          shifted = arith::ShRUIOp::create(builder, location, left, safeAmount);
        Value oversizedResult = constantLike(left, 0);
        if (arithmeticRight) {
          Value negative = arith::CmpIOp::create(builder, location,
                                                 arith::CmpIPredicate::slt,
                                                 left, constantLike(left, 0));
          oversizedResult = arith::SelectOp::create(
              builder, location, negative,
              definitionConstant(operationWidth,
                                 APInt::getAllOnes(operationWidth)),
              constantLike(left, 0));
        }
        Value bits = arith::SelectOp::create(builder, location, oversized,
                                             oversizedResult, shifted);
        stack.push_back(
            {maskDefinitionValue(bits, encoded.width), encoded.width});
        continue;
      }
      if (encoded.opcode == TALOS_RT_RANDOM_POWER_V1) {
        Value base = resizeDefinitionValue(lhs, encoded.width, signedOperation);
        Value bits = definitionConstant(encoded.width, APInt(encoded.width, 1));
        for (unsigned bit = 0; bit != rhs.width; ++bit) {
          Value exponentBit = rhs.bits;
          if (bit != 0)
            exponentBit = arith::ShRUIOp::create(
                builder, location, exponentBit, constantLike(exponentBit, bit));
          exponentBit = arith::AndIOp::create(builder, location, exponentBit,
                                              constantLike(exponentBit, 1));
          Value multiplied =
              arith::MulIOp::create(builder, location, bits, base);
          multiplied = maskDefinitionValue(multiplied, encoded.width);
          bits = arith::SelectOp::create(builder, location,
                                         definitionTruth(exponentBit),
                                         multiplied, bits);
          if (bit + 1 != rhs.width)
            base = maskDefinitionValue(
                arith::MulIOp::create(builder, location, base, base),
                encoded.width);
        }
        stack.push_back(
            {maskDefinitionValue(bits, encoded.width), encoded.width});
        continue;
      }
      bool logical = encoded.opcode >= TALOS_RT_RANDOM_LOGICAL_AND_V1 &&
                     encoded.opcode <= TALOS_RT_RANDOM_LOGICAL_EQUIV_V1;
      unsigned operandWidth = encoded.opcode >= TALOS_RT_RANDOM_EQ_V1 &&
                                      encoded.opcode <= TALOS_RT_RANDOM_LT_V1
                                  ? std::max(lhs.width, rhs.width)
                                  : encoded.width;
      Value left =
          logical ? lhs.bits
                  : resizeDefinitionValue(lhs, operandWidth, signedOperation);
      Value right =
          logical ? rhs.bits
                  : resizeDefinitionValue(rhs, operandWidth, signedOperation);
      Value bits;
      switch (encoded.opcode) {
      case TALOS_RT_RANDOM_ADD_V1:
        bits = arith::AddIOp::create(builder, location, left, right);
        break;
      case TALOS_RT_RANDOM_SUB_V1:
        bits = arith::SubIOp::create(builder, location, left, right);
        break;
      case TALOS_RT_RANDOM_MUL_V1:
        bits = arith::MulIOp::create(builder, location, left, right);
        break;
      case TALOS_RT_RANDOM_DIV_V1:
      case TALOS_RT_RANDOM_MOD_V1:
        if (signedOperation) {
          Value isMinimum = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, left,
              definitionConstant(operandWidth,
                                 APInt::getSignedMinValue(operandWidth)));
          Value isMinusOne = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, right,
              definitionConstant(operandWidth,
                                 APInt::getAllOnes(operandWidth)));
          Value overflow =
              arith::AndIOp::create(builder, location, isMinimum, isMinusOne);
          Value safeRight = arith::SelectOp::create(
              builder, location, overflow, constantLike(right, 1), right);
          if (encoded.opcode == TALOS_RT_RANDOM_DIV_V1) {
            Value quotient =
                arith::DivSIOp::create(builder, location, left, safeRight);
            bits = arith::SelectOp::create(builder, location, overflow, left,
                                           quotient);
          } else {
            Value remainder =
                arith::RemSIOp::create(builder, location, left, safeRight);
            bits = arith::SelectOp::create(builder, location, overflow,
                                           constantLike(left, 0), remainder);
          }
        } else if (encoded.opcode == TALOS_RT_RANDOM_DIV_V1) {
          bits = arith::DivUIOp::create(builder, location, left, right);
        } else {
          bits = arith::RemUIOp::create(builder, location, left, right);
        }
        break;
      case TALOS_RT_RANDOM_BIT_AND_V1:
        bits = arith::AndIOp::create(builder, location, left, right);
        break;
      case TALOS_RT_RANDOM_BIT_OR_V1:
        bits = arith::OrIOp::create(builder, location, left, right);
        break;
      case TALOS_RT_RANDOM_BIT_XOR_V1:
        bits = arith::XOrIOp::create(builder, location, left, right);
        break;
      case TALOS_RT_RANDOM_BIT_XNOR_V1:
        bits = arith::XOrIOp::create(builder, location, left, right);
        bits = arith::XOrIOp::create(
            builder, location, bits,
            definitionConstant(encoded.width,
                               APInt::getAllOnes(encoded.width)));
        break;
      case TALOS_RT_RANDOM_EQ_V1:
      case TALOS_RT_RANDOM_NE_V1:
      case TALOS_RT_RANDOM_GE_V1:
      case TALOS_RT_RANDOM_GT_V1:
      case TALOS_RT_RANDOM_LE_V1:
      case TALOS_RT_RANDOM_LT_V1: {
        arith::CmpIPredicate predicate;
        switch (encoded.opcode) {
        case TALOS_RT_RANDOM_EQ_V1:
          predicate = arith::CmpIPredicate::eq;
          break;
        case TALOS_RT_RANDOM_NE_V1:
          predicate = arith::CmpIPredicate::ne;
          break;
        case TALOS_RT_RANDOM_GE_V1:
          predicate = signedOperation ? arith::CmpIPredicate::sge
                                      : arith::CmpIPredicate::uge;
          break;
        case TALOS_RT_RANDOM_GT_V1:
          predicate = signedOperation ? arith::CmpIPredicate::sgt
                                      : arith::CmpIPredicate::ugt;
          break;
        case TALOS_RT_RANDOM_LE_V1:
          predicate = signedOperation ? arith::CmpIPredicate::sle
                                      : arith::CmpIPredicate::ule;
          break;
        case TALOS_RT_RANDOM_LT_V1:
          predicate = signedOperation ? arith::CmpIPredicate::slt
                                      : arith::CmpIPredicate::ult;
          break;
        default:
          return failure();
        }
        bits = definitionBooleanBits(
            arith::CmpIOp::create(builder, location, predicate, left, right));
        break;
      }
      case TALOS_RT_RANDOM_LOGICAL_AND_V1:
      case TALOS_RT_RANDOM_LOGICAL_OR_V1:
      case TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1:
      case TALOS_RT_RANDOM_LOGICAL_EQUIV_V1: {
        Value leftTruth = definitionTruth(lhs.bits);
        Value rightTruth = definitionTruth(rhs.bits);
        Value predicate;
        if (encoded.opcode == TALOS_RT_RANDOM_LOGICAL_AND_V1)
          predicate =
              arith::AndIOp::create(builder, location, leftTruth, rightTruth);
        else if (encoded.opcode == TALOS_RT_RANDOM_LOGICAL_OR_V1)
          predicate =
              arith::OrIOp::create(builder, location, leftTruth, rightTruth);
        else if (encoded.opcode == TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1) {
          Value leftFalse =
              arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                    lhs.bits, constantLike(lhs.bits, 0));
          predicate =
              arith::OrIOp::create(builder, location, leftFalse, rightTruth);
        } else {
          predicate =
              arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                    leftTruth, rightTruth);
        }
        bits = definitionBooleanBits(predicate);
        break;
      }
      default:
        return failure();
      }
      stack.push_back(
          {maskDefinitionValue(bits, encoded.width), encoded.width});
    }
    if (stack.size() != 1 || stack.back().width != definition.width)
      return failure();
    Value fieldBits = stack.back().bits;
    if (fieldBits.getType() != assignmentType)
      fieldBits =
          arith::ExtUIOp::create(builder, location, assignmentType, fieldBits);
    if (definition.targetOffset != 0)
      fieldBits =
          arith::ShLIOp::create(builder, location, fieldBits,
                                constantAssignment64(definition.targetOffset));
    APInt targetMask = APInt::getLowBitsSet(assignmentWidth, definition.width)
                           .shl(definition.targetOffset);
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~targetMask)),
        fieldBits);
  }
  SmallVector<std::tuple<uint32_t, unsigned, Value>> aliasSources;
  for (const ProposalAlias &alias : proposalAliases) {
    auto cachedSource = llvm::find_if(aliasSources, [&](const auto &source) {
      return std::get<0>(source) == alias.sourceOffset &&
             std::get<1>(source) == alias.width;
    });
    Value sourceBits;
    if (cachedSource != aliasSources.end()) {
      sourceBits = std::get<2>(*cachedSource);
    } else {
      sourceBits = assignment;
      if (alias.sourceOffset != 0)
        sourceBits =
            arith::ShRUIOp::create(builder, location, sourceBits,
                                   constantAssignment64(alias.sourceOffset));
      sourceBits = maskDefinitionValue(sourceBits, alias.width);
      aliasSources.emplace_back(alias.sourceOffset, alias.width, sourceBits);
    }
    if (sourceBits.getType() != assignmentType)
      sourceBits =
          arith::ExtUIOp::create(builder, location, assignmentType, sourceBits);
    if (alias.targetOffset != 0)
      sourceBits =
          arith::ShLIOp::create(builder, location, sourceBits,
                                constantAssignment64(alias.targetOffset));
    APInt targetMask = APInt::getLowBitsSet(assignmentWidth, alias.width)
                           .shl(alias.targetOffset);
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~targetMask)),
        sourceBits);
  }
  if (sampledDistAssignment)
    assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, assignment,
                              constantAssignment(~sampledDistMask)),
        sampledDistAssignment);
  return assignment;
}

LogicalResult RandomizeLowering::planProposals() {
  proposalAssignmentTableMask = APInt::getZero(assignmentWidth);
  auto coversWholeProperties = [&](const APInt &tableMask) {
    unsigned offset = 0;
    for (const Property &property : planned) {
      APInt propertyMask =
          APInt::getLowBitsSet(assignmentWidth, property.width).shl(offset);
      APInt overlap = tableMask & propertyMask;
      if (!overlap.isZero() && overlap != propertyMask)
        return false;
      offset += property.width;
    }
    return true;
  };
  // Component tables are sampled once and then held while the residual
  // proposal advances. Use them for soft constraints only after the solver has
  // incorporated the selected preference set into the analyzed formula.
  validAssignmentTables = analysis.assignmentTable.empty() &&
                          distPlans.empty() && softProposalExact &&
                          !analysis.assignmentTables.empty();
  for (const solver::RandomAssignmentTable &table : analysis.assignmentTables) {
    APInt normalizedMask = table.mask.zextOrTrunc(assignmentWidth);
    bool valid =
        table.mask.getBitWidth() <= assignmentWidth && !table.mask.isZero() &&
        (normalizedMask & ~aggregateMask).isZero() &&
        coversWholeProperties(normalizedMask) &&
        (normalizedMask & proposalAssignmentTableMask).isZero() &&
        !table.assignments.empty() &&
        table.assignments.size() <= maxMaterializedAssignmentTableSize &&
        llvm::all_of(table.assignments, [&](const APInt &assignment) {
          return assignment.getBitWidth() <= assignmentWidth &&
                 (assignment.zextOrTrunc(assignmentWidth) & ~normalizedMask)
                     .isZero();
        });
    if (!valid) {
      validAssignmentTables = false;
      break;
    }
    proposalAssignmentTableMask |= normalizedMask;
    SmallVector<APInt> normalizedAssignments;
    for (const APInt &assignment : table.assignments)
      normalizedAssignments.push_back(assignment.zextOrTrunc(assignmentWidth));
    proposalAssignmentTables.push_back(
        {normalizedMask, std::move(normalizedAssignments)});
  }
  if (!validAssignmentTables) {
    proposalAssignmentTables.clear();
    proposalAssignmentTableMask = APInt::getZero(assignmentWidth);
  }

  size_t materializedCaptureBounds = 0;
  // A proposal draws no value of a domain that is wider than 64 bits, so the
  // candidate needs a check (IEEE 1800-2023 18.3).
  bool proposesEveryDomain = true;
  uint32_t propertyOffset = 0;
  for (const Property &property : planned) {
    APInt propertyMask = APInt::getLowBitsSet(assignmentWidth, property.width)
                             .shl(propertyOffset);
    if (!property.domains.empty()) {
      if (!property.isRandC && !validAssignmentTable &&
          (proposalAssignmentTableMask & propertyMask) != propertyMask) {
        if (property.width <= 64)
          proposalFiniteDomains.push_back(
              {propertyOffset, &property, propertyDomainCardinality(property)});
        else
          proposesEveryDomain = false;
      }
      propertyOffset += property.width;
      continue;
    }
    auto found = llvm::find_if(analysis.domains,
                               [&](const solver::RandomVariableDomain &domain) {
                                 return domain.offset == propertyOffset &&
                                        domain.width == property.width;
                               });
    if (found != analysis.domains.end() && property.width <= 64 &&
        found->lower.getBitWidth() == property.width &&
        found->upper.getBitWidth() == property.width &&
        found->lower.ule(found->upper)) {
      uint64_t fullMaximum = property.width == 64
                                 ? UINT64_MAX
                                 : (uint64_t{1} << property.width) - 1;
      uint64_t lower = found->lower.getZExtValue();
      uint64_t upper = found->upper.getZExtValue();
      uint64_t distance = upper - lower;
      uint64_t cardinality = distance + 1;
      if (upper <= fullMaximum && cardinality != 0)
        proposalDomains.push_back(
            {propertyOffset, property.width, lower, cardinality,
             (cardinality & (cardinality - 1)) == 0, found->isSigned});
    }
    propertyOffset += property.width;
  }
  llvm::erase_if(proposalDomains, [&](const ProposalDomain &domain) {
    return llvm::any_of(distPlans, [&](const DistPlan &plan) {
      return !plan.target.exported && plan.target.offset == domain.offset &&
             plan.target.width == domain.width;
    });
  });
  size_t materializedDomains = proposalDomains.size();
  auto isPropertyField = [&](uint32_t offset, uint32_t width) {
    uint32_t currentOffset = 0;
    for (const Property &property : planned) {
      if (currentOffset == offset && property.width == width)
        return true;
      currentOffset += property.width;
    }
    return false;
  };
  for (const solver::RandomVariableCaptureBound &bound :
       analysis.captureBounds) {
    bool targetsDist = llvm::any_of(distPlans, [&](const DistPlan &plan) {
      return !plan.target.exported && plan.target.offset == bound.offset &&
             plan.target.width == bound.width;
    });
    if (targetsDist)
      continue;
    bool conflicts = bound.width == 0 || bound.width > 64 ||
                     bound.captureIndex >= programCaptures.size() ||
                     !isPropertyField(bound.offset, bound.width);
    if (conflicts)
      continue;
    // This proposal optimization uses scalar intervals. Wider captures remain
    // complete Boolean-plan parameters; narrowing one here would alias indices
    // and incorrectly constrain otherwise legal state-valued relations.
    if (cast<IntegerType>(programCaptures[bound.captureIndex].getType())
            .getWidth() > 64)
      continue;
    auto found = llvm::find_if(proposalCaptureDomains,
                               [&](const ProposalCaptureDomain &selected) {
                                 return selected.offset == bound.offset &&
                                        selected.width == bound.width;
                               });
    if (found != proposalCaptureDomains.end() &&
        found->isSigned != bound.isSigned)
      continue;
    if (found == proposalCaptureDomains.end()) {
      auto staticDomain =
          llvm::find_if(proposalDomains, [&](const ProposalDomain &domain) {
            return domain.offset == bound.offset && domain.width == bound.width;
          });
      if (staticDomain != proposalDomains.end() &&
          staticDomain->isSigned != bound.isSigned)
        continue;
      std::optional<uint64_t> staticLower;
      std::optional<uint64_t> staticUpper;
      if (staticDomain != proposalDomains.end()) {
        staticLower = staticDomain->lower;
        staticUpper = staticDomain->lower + staticDomain->cardinality - 1;
        proposalDomains.erase(staticDomain);
      }
      proposalCaptureDomains.push_back({bound.offset,
                                        bound.width,
                                        std::nullopt,
                                        std::nullopt,
                                        false,
                                        false,
                                        bound.isSigned,
                                        staticLower,
                                        staticUpper,
                                        {},
                                        {}});
      found = std::prev(proposalCaptureDomains.end());
    }
    bool lower = bound.kind == solver::RandomCaptureBoundKind::LowerInclusive ||
                 bound.kind == solver::RandomCaptureBoundKind::LowerExclusive;
    std::optional<uint32_t> &capture =
        lower ? found->lowerCapture : found->upperCapture;
    if (capture)
      continue;
    capture = bound.captureIndex;
    if (lower)
      found->lowerExclusive =
          bound.kind == solver::RandomCaptureBoundKind::LowerExclusive;
    else
      found->upperExclusive =
          bound.kind == solver::RandomCaptureBoundKind::UpperExclusive;
    ++materializedCaptureBounds;
  }
  llvm::DenseMap<uint32_t, unsigned> aliasTargetCounts;
  for (const solver::RandomVariableAlias &alias : analysis.aliases)
    ++aliasTargetCounts[alias.targetOffset];
  for (const solver::RandomVariableAlias &alias : analysis.aliases) {
    if (!distPlans.empty())
      break;
    bool sourceIsTarget = aliasTargetCounts.contains(alias.sourceOffset);
    unsigned targetCount = aliasTargetCounts.lookup(alias.targetOffset);
    if (alias.targetOffset != alias.sourceOffset &&
        isPropertyField(alias.targetOffset, alias.width) &&
        isPropertyField(alias.sourceOffset, alias.width) && !sourceIsTarget &&
        targetCount == 1)
      proposalAliases.push_back(
          {alias.targetOffset, alias.sourceOffset, alias.width});
  }
  if (hasSolveBefore && !proposalAliases.empty()) {
    auto solveLayerForField = [&](uint32_t fieldOffset, unsigned fieldWidth) {
      APInt fieldMask =
          APInt::getLowBitsSet(assignmentWidth, fieldWidth).shl(fieldOffset);
      for (auto [layerIndex, layerMask] :
           llvm::enumerate(solveBeforeLayerMasks))
        if ((fieldMask & layerMask) == fieldMask)
          return static_cast<unsigned>(layerIndex);
      return static_cast<unsigned>(solveBeforeLayerMasks.size());
    };
    SmallVector<ProposalAlias> orientedAliases;
    SmallVector<bool> consumed(proposalAliases.size(), false);
    for (unsigned index = 0; index != proposalAliases.size(); ++index) {
      if (consumed[index])
        continue;
      const ProposalAlias &first = proposalAliases[index];
      SmallVector<uint32_t> members{first.sourceOffset};
      for (unsigned other = index; other != proposalAliases.size(); ++other) {
        const ProposalAlias &alias = proposalAliases[other];
        if (alias.sourceOffset != first.sourceOffset ||
            alias.width != first.width)
          continue;
        consumed[other] = true;
        members.push_back(alias.targetOffset);
      }
      bool hasDefinition = llvm::any_of(
          analysis.definitions,
          [&](const solver::RandomVariableDefinition &definition) {
            return definition.width == first.width &&
                   llvm::is_contained(members, definition.targetOffset);
          });
      uint32_t source = first.sourceOffset;
      if (!hasDefinition)
        source = *llvm::min_element(members, [&](uint32_t lhs, uint32_t rhs) {
          return std::pair(solveLayerForField(lhs, first.width), lhs) <
                 std::pair(solveLayerForField(rhs, first.width), rhs);
        });
      for (uint32_t member : members)
        if (member != source)
          orientedAliases.push_back({member, source, first.width});
    }
    proposalAliases = std::move(orientedAliases);
  }
  llvm::erase_if(proposalDomains, [&](const ProposalDomain &domain) {
    auto alias =
        llvm::find_if(proposalAliases, [&](const ProposalAlias &candidate) {
          return candidate.targetOffset == domain.offset &&
                 candidate.width == domain.width;
        });
    if (alias == proposalAliases.end())
      return false;
    auto sourceDomain =
        llvm::find_if(proposalDomains, [&](const ProposalDomain &candidate) {
          return candidate.offset == alias->sourceOffset &&
                 candidate.width == alias->width;
        });
    return sourceDomain != proposalDomains.end() &&
           sourceDomain->lower == domain.lower &&
           sourceDomain->cardinality == domain.cardinality &&
           sourceDomain->isSigned == domain.isSigned;
  });

  for (const solver::RandomVariableDefinition &definition :
       analysis.definitions) {
    if (!distPlans.empty())
      break;
    if (!isPropertyField(definition.targetOffset, definition.width) ||
        definition.expressionBegin >= definition.expressionEnd ||
        definition.expressionEnd > programInstructions.size())
      continue;
    SmallVector<unsigned> widths;
    bool supported = true;
    for (const EncodedInstruction &encoded :
         llvm::ArrayRef(programInstructions)
             .slice(definition.expressionBegin,
                    definition.expressionEnd - definition.expressionBegin)) {
      // The scalar proposal evaluator uses 64-bit intermediate values. A
      // small random assignment can still depend on much wider state indices;
      // retain such definitions in the complete compiler-generated plan.
      if (assignmentWidth <= 64 && encoded.width > 64) {
        supported = false;
        break;
      }
      if (encoded.opcode == TALOS_RT_RANDOM_PUSH_VARIABLE_V1) {
        uint32_t sourceOffset =
            canonicalProposalField(encoded.operand, encoded.width);
        uint64_t variableEnd =
            static_cast<uint64_t>(sourceOffset) + encoded.width;
        uint64_t targetEnd =
            static_cast<uint64_t>(definition.targetOffset) + definition.width;
        bool overlapsTarget =
            sourceOffset < targetEnd && definition.targetOffset < variableEnd;
        if (overlapsTarget || sourceOffset >= totalWidth ||
            encoded.width > totalWidth - sourceOffset) {
          supported = false;
          break;
        }
        widths.push_back(encoded.width);
      } else if (encoded.opcode == TALOS_RT_RANDOM_PUSH_CAPTURE_V1) {
        if (encoded.operand >= programCaptures.size() ||
            (assignmentWidth <= 64 &&
             cast<IntegerType>(programCaptures[encoded.operand].getType())
                     .getWidth() > 64)) {
          supported = false;
          break;
        }
        widths.push_back(encoded.width);
      } else if (encoded.opcode == TALOS_RT_RANDOM_PUSH_LITERAL_V1) {
        widths.push_back(encoded.width);
      } else if (isDefinitionUnary(encoded.opcode)) {
        if (widths.empty()) {
          supported = false;
          break;
        }
        widths.back() = encoded.width;
      } else if (isDefinitionBinary(encoded.opcode)) {
        if (widths.size() < 2) {
          supported = false;
          break;
        }
        widths.pop_back();
        widths.back() = encoded.width;
      } else if (encoded.opcode == TALOS_RT_RANDOM_SELECT_V1) {
        if (widths.size() < 3) {
          supported = false;
          break;
        }
        widths.pop_back();
        widths.pop_back();
        widths.back() = encoded.width;
      } else {
        supported = false;
        break;
      }
    }
    if (supported && widths.size() == 1 && widths.front() == definition.width)
      proposalDefinitions.push_back({definition.targetOffset, definition.width,
                                     definition.expressionBegin,
                                     definition.expressionEnd});
  }

  sampledDistMask = APInt::getZero(assignmentWidth);
  auto overwritesFiniteDomain = [&](const ProposalFiniteDomain &domain) {
    bool definitionTarget = llvm::any_of(
        proposalDefinitions, [&](const ProposalDefinition &definition) {
          return definition.targetOffset == domain.offset &&
                 definition.width == domain.property->width;
        });
    bool aliasTarget =
        llvm::any_of(proposalAliases, [&](const ProposalAlias &alias) {
          return alias.targetOffset == domain.offset &&
                 alias.width == domain.property->width;
        });
    return definitionTarget || aliasTarget;
  };
  bool overwritesProposalDomain =
      llvm::any_of(proposalDomains,
                   [&](const ProposalDomain &domain) {
                     bool definitionTarget = llvm::any_of(
                         proposalDefinitions,
                         [&](const ProposalDefinition &definition) {
                           return definition.targetOffset == domain.offset &&
                                  definition.width == domain.width;
                         });
                     auto alias = llvm::find_if(
                         proposalAliases, [&](const ProposalAlias &candidate) {
                           return candidate.targetOffset == domain.offset &&
                                  candidate.width == domain.width;
                         });
                     if (alias == proposalAliases.end())
                       return definitionTarget;
                     auto sourceDomain = llvm::find_if(
                         proposalDomains, [&](const ProposalDomain &candidate) {
                           return candidate.offset == alias->sourceOffset &&
                                  candidate.width == alias->width;
                         });
                     bool sameAliasDomain =
                         sourceDomain != proposalDomains.end() &&
                         sourceDomain->lower == domain.lower &&
                         sourceDomain->cardinality == domain.cardinality &&
                         sourceDomain->isSigned == domain.isSigned;
                     return definitionTarget || !sameAliasDomain;
                   }) ||
      llvm::any_of(proposalFiniteDomains, overwritesFiniteDomain) ||
      llvm::any_of(
          proposalCaptureDomains, [&](const ProposalCaptureDomain &bound) {
            bool definitionTarget = llvm::any_of(
                proposalDefinitions, [&](const ProposalDefinition &definition) {
                  return definition.targetOffset == bound.offset &&
                         definition.width == bound.width;
                });
            bool aliasTarget =
                llvm::any_of(proposalAliases, [&](const ProposalAlias &alias) {
                  return alias.targetOffset == bound.offset &&
                         alias.width == bound.width;
                });
            return definitionTarget || aliasTarget;
          });
  bool tableProposal = !analysis.assignmentTable.empty();
  bool componentTableProposal = !analysis.assignmentTables.empty();
  bool materializesCompleteProposal =
      tableProposal
          ? proposalAssignments.size() == analysis.assignmentTable.size()
      : componentTableProposal
          ? proposalAssignmentTables.size() ==
                    analysis.assignmentTables.size() &&
                materializedDomains == analysis.domains.size() &&
                materializedCaptureBounds == analysis.captureBounds.size() &&
                proposalAliases.size() == analysis.aliases.size() &&
                proposalDefinitions.size() == analysis.definitions.size()
          : materializedDomains == analysis.domains.size() &&
                materializedCaptureBounds == analysis.captureBounds.size() &&
                proposalAliases.size() == analysis.aliases.size() &&
                proposalDefinitions.size() == analysis.definitions.size();
  materializesCompleteProposal &= proposesEveryDomain;
  exactProposal = !hasRuntimeForeachConstraint && analysis.proposalExact &&
                  softProposalExact && !hasRandC && distPlans.empty() &&
                  !overwritesProposalDomain && materializesCompleteProposal;

  // A closed definition has no randomized or captured inputs, so applying it
  // after a solver-derived target interval cannot invalidate that interval.
  // This common constant-expression case is complete even though the generic
  // overwrite check above must remain conservative for dependent definitions.
  auto isClosedDefinition = [&](const ProposalDefinition &definition) {
    return llvm::none_of(
        llvm::ArrayRef(programInstructions)
            .slice(definition.expressionBegin,
                   definition.expressionEnd - definition.expressionBegin),
        [](const EncodedInstruction &encoded) {
          return encoded.opcode == TALOS_RT_RANDOM_PUSH_VARIABLE_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_PUSH_CAPTURE_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_DIV_V1 ||
                 encoded.opcode == TALOS_RT_RANDOM_MOD_V1;
        });
  };
  bool closedDefinitionProposal =
      analysis.proposalExact && softProposalExact && !hasRandC &&
      distPlans.empty() && materializesCompleteProposal &&
      !proposalDefinitions.empty() && proposalAliases.empty() &&
      proposalFiniteDomains.empty() && proposalCaptureDomains.empty() &&
      llvm::all_of(proposalDefinitions, isClosedDefinition);
  exactProposal |= closedDefinitionProposal;
  // Mode changes can reach residuals even when the default proposal is exact.
  // Wide ordered metadata requires compiler-generated sampling plans.
  bool unsupportedWideOrder = false;
#ifndef TALOS_ENABLE_Z3
  unsupportedWideOrder = hasSolveBefore;
#endif
  if (wideProgram &&
      (unsupportedWideOrder || (!rawDistWeights && !distPlans.empty()))) {
    emitError(location)
        << "wide residual random fallback does not yet support solve before "
           "or dist";
    return failure();
  }

  auto structuralProposalFollowsSolveOrder = [&]() {
    auto propertyIndexForField =
        [&](uint32_t fieldOffset,
            unsigned fieldWidth) -> std::optional<unsigned> {
      uint32_t offset = 0;
      for (auto [index, property] : llvm::enumerate(planned)) {
        if (offset == fieldOffset && property.width == fieldWidth)
          return index;
        offset += property.width;
      }
      return std::nullopt;
    };

    SmallVector<uint64_t> dependencies(planned.size(), 0);
    for (const ProposalAlias &alias : proposalAliases) {
      std::optional<unsigned> target =
          propertyIndexForField(alias.targetOffset, alias.width);
      std::optional<unsigned> source =
          propertyIndexForField(alias.sourceOffset, alias.width);
      if (!target || !source)
        return false;
      dependencies[*target] |= uint64_t{1} << *source;
    }
    for (const ProposalDefinition &definition : proposalDefinitions) {
      std::optional<unsigned> target =
          propertyIndexForField(definition.targetOffset, definition.width);
      if (!target)
        return false;
      for (const EncodedInstruction &encoded :
           llvm::ArrayRef(programInstructions)
               .slice(definition.expressionBegin,
                      definition.expressionEnd - definition.expressionBegin)) {
        if (encoded.opcode != TALOS_RT_RANDOM_PUSH_VARIABLE_V1)
          continue;
        uint32_t sourceOffset =
            canonicalProposalField(encoded.operand, encoded.width);
        std::optional<unsigned> source =
            propertyIndexForField(sourceOffset, encoded.width);
        if (!source)
          return false;
        dependencies[*target] |= uint64_t{1} << *source;
      }
    }

    // Compute transitive property dependencies so an unordered intermediate
    // cannot hide a later-to-earlier solve dependency.
    for (unsigned intermediate = 0; intermediate != planned.size();
         ++intermediate) {
      uint64_t intermediateBit = uint64_t{1} << intermediate;
      for (uint64_t &propertyDependencies : dependencies)
        if ((propertyDependencies & intermediateBit) != 0)
          propertyDependencies |= dependencies[intermediate];
    }

    SmallVector<std::optional<unsigned>> propertyLayers(planned.size());
    for (auto [property, propertyMask] : llvm::enumerate(propertyMasks)) {
      std::optional<unsigned> selectedLayer;
      APInt orderedBits = APInt::getZero(assignmentWidth);
      for (auto [layerIndex, layerMask] :
           llvm::enumerate(solveBeforeLayerMasks)) {
        APInt bits = propertyMask & layerMask;
        if (bits.isZero())
          continue;
        orderedBits |= bits;
        if (selectedLayer && *selectedLayer != layerIndex)
          return false;
        selectedLayer = layerIndex;
      }
      // Generated structural definitions and aliases operate on whole
      // properties. A path-level order that covers only part of a property
      // must stay in the bit-mask-aware table or residual runtime paths.
      if (!orderedBits.isZero() && orderedBits != propertyMask)
        return false;
      propertyLayers[property] = selectedLayer;
    }
    for (unsigned target = 0; target != planned.size(); ++target) {
      if (!propertyLayers[target])
        continue;
      for (unsigned source = 0; source != planned.size(); ++source) {
        if ((dependencies[target] & (uint64_t{1} << source)) == 0 ||
            !propertyLayers[source])
          continue;
        if (*propertyLayers[source] > *propertyLayers[target])
          return false;
      }
    }
    return true;
  };

  weightedRequiresRuntime = rawDistWeights && !distPlans.empty();
  solveBeforeRequiresRuntime = modeDependentSolveCycle || hasRealProgram ||
                               weightedRequiresRuntime || hasFunctionPriority ||
                               !discardAwareSizes.empty() ||
                               (hasSolveBefore && !softProposalExact);
  if (hasSolveBefore && !solveBeforeTableRoot &&
      analysis.satisfiability != solver::Satisfiability::Unsatisfiable) {
    APInt orderedPropertyMask = APInt::getZero(assignmentWidth);
    for (const APInt &layerMask : solveBeforeLayerMasks)
      orderedPropertyMask |= layerMask;

    APInt uncoveredOrderedMask =
        orderedPropertyMask & ~proposalAssignmentTableMask;
    if (!uncoveredOrderedMask.isZero()) {
      // This also rejects a path-level order that covers only part of a
      // property. Whole-property aliases and definitions cannot preserve that
      // distribution even when component partitioning happens not to expose a
      // cross-layer component.
      bool validStructuralOrder = structuralProposalFollowsSolveOrder();
      if (!exactProposal || !analysis.hasConstraintComponentPartition ||
          !validStructuralOrder)
        solveBeforeRequiresRuntime = true;
    }
    if (!solveBeforeRequiresRuntime && validAssignmentTables)
      for (const ProposalAssignmentTable &table : proposalAssignmentTables)
        solveBeforeComponentTableRoots.push_back(
            buildSolveBeforeTable(table.assignments, 0));
  }

#ifndef TALOS_ENABLE_Z3
  if (solveBeforeRequiresRuntime && !completeFallbackDomain) {
    emitError(location)
        << "solve before residual fallback requires exhaustive traversal of "
           "at most 2^20 semantic assignments; compile-time planning could "
           "not preserve the ordered distribution";
    return failure();
  }
#endif
  return success();
}

} // namespace talos::simlowering
