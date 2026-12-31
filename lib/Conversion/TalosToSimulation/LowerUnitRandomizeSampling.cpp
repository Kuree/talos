//===- LowerUnitRandomizeSampling.cpp - The randomize() sampler -----------===//
//
// Emits the sampler of one randomize() call and builds the check of its
// constraints.
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"

#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"

#include <functional>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

Value RandomizeLowering::drawStart(Value &streamState, Value &draw) {
  draw = hasRealProgram || useCyclicPlan ? currentAssignment
                                         : nextAssignment(streamState);
  Value drawn = arith::AndIOp::create(builder, location, draw, mutableMask);
  return arith::OrIOp::create(builder, location, drawn, fixedAssignment);
}

Value RandomizeLowering::getModeStart() {
  if (modeStart)
    return modeStart;
  Value drawState = modeDrawState;
  Value draw;
  return drawStart(drawState, draw);
}

Value RandomizeLowering::areProposalInputsAvailable() {
  Value result = randomizationEnabled;
  for (auto [index, property] : llvm::enumerate(planned)) {
    if (!property.nestedObjectReference ||
        !proposalInputs.intersects(propertyMasks[index]))
      continue;
    Value active = property.nestedEnabled;
    if (Value bitmap = property.disabledElements) {
      Value zero =
          arith::ConstantOp::create(builder, location, bitmap.getType(),
                                    builder.getZeroAttr(bitmap.getType()));
      Value allActive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, bitmap, zero);
      active = arith::AndIOp::create(builder, location, active, allActive);
    }
    Value available = guardOr(active, property.nestedAbsent);
    result = guardAnd(result, available);
  }
  return result;
}

StringAttr RandomizeLowering::getSamplerProgram() {
  if (!samplerProgram)
    samplerProgram = builder.getStringAttr(StringRef(
        reinterpret_cast<const char *>(program.data()), program.size()));
  return samplerProgram;
}

Value RandomizeLowering::sampleBoundedIndex(uint64_t cardinality, Value draw,
                                            Value &streamState) {
  // Assignment draws may span several words; table cardinalities and the
  // rejection sampler use one uniformly random 64-bit word.
  if (draw.getType() != i64)
    draw = arith::TruncIOp::create(builder, location, i64, draw);
  if ((cardinality & (cardinality - 1)) == 0)
    return arith::AndIOp::create(builder, location, draw,
                                 constant64(cardinality - 1));
  uint64_t remainder = ((UINT64_MAX % cardinality) + 1) % cardinality;
  uint64_t limit = UINT64_MAX - (remainder - 1);
  Block *boundedLoop = unit.addBlock();
  Block *boundedDone = unit.addBlock();
  Value boundedState = boundedLoop->addArgument(i64, location);
  Value boundedDraw = boundedLoop->addArgument(i64, location);
  Value finalState = boundedDone->addArgument(i64, location);
  Value boundedIndex = boundedDone->addArgument(i64, location);

  cf::BranchOp::create(builder, location, boundedLoop,
                       ValueRange{streamState, draw});
  unit.setCurrent(boundedLoop);
  Value index = arith::RemUIOp::create(builder, location, boundedDraw,
                                       constant64(cardinality));
  Value accepted =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                            boundedDraw, constant64(limit));
  Value retryState = boundedState;
  Value retryDraw = next64(retryState);
  cf::CondBranchOp::create(builder, location, accepted, boundedDone,
                           ValueRange{boundedState, index}, boundedLoop,
                           ValueRange{retryState, retryDraw});

  unit.setCurrent(boundedDone);
  streamState = finalState;
  return boundedIndex;
}

Value RandomizeLowering::sampleDynamicBoundedIndex(Value cardinality,
                                                   Value draw,
                                                   Value &streamState) {
  // A zero cardinality represents the full 2^64-element domain. Use one as
  // a safe modulo divisor in that case, then select the original draw as the
  // index. Otherwise, rejecting values at or above the unsigned limit
  // removes the short tail of modulo buckets.
  Value fullCardinality = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, cardinality, constant64(0));
  Value safeCardinality = arith::SelectOp::create(
      builder, location, fullCardinality, constant64(1), cardinality);
  Value negativeCardinality =
      arith::SubIOp::create(builder, location, constant64(0), safeCardinality);
  Value rejectionSize = arith::RemUIOp::create(
      builder, location, negativeCardinality, safeCardinality);
  Value limit =
      arith::SubIOp::create(builder, location, constant64(0), rejectionSize);
  Value acceptsAll =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                            rejectionSize, constant64(0));
  Block *boundedLoop = unit.addBlock();
  Block *boundedDone = unit.addBlock();
  Value boundedState = boundedLoop->addArgument(i64, location);
  Value boundedDraw = boundedLoop->addArgument(i64, location);
  Value finalState = boundedDone->addArgument(i64, location);
  Value boundedIndex = boundedDone->addArgument(i64, location);

  cf::BranchOp::create(builder, location, boundedLoop,
                       ValueRange{streamState, draw});
  unit.setCurrent(boundedLoop);
  Value reducedIndex =
      arith::RemUIOp::create(builder, location, boundedDraw, safeCardinality);
  Value index = arith::SelectOp::create(builder, location, fullCardinality,
                                        boundedDraw, reducedIndex);
  Value belowLimit = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ult, boundedDraw, limit);
  Value accepted =
      arith::OrIOp::create(builder, location, acceptsAll, belowLimit);
  Value retryState = boundedState;
  Value retryDraw = next64(retryState);
  cf::CondBranchOp::create(builder, location, accepted, boundedDone,
                           ValueRange{boundedState, index}, boundedLoop,
                           ValueRange{retryState, retryDraw});

  unit.setCurrent(boundedDone);
  streamState = finalState;
  return boundedIndex;
}

SmallVector<Value>
RandomizeLowering::sampleProposalDomainIndices(Value &streamState) {
  SmallVector<Value> sampledIndices;
  for (const ProposalDomain &domain : proposalDomains) {
    if (domain.powerOfTwo)
      continue;
    Value draw = next64(streamState);
    sampledIndices.push_back(
        sampleBoundedIndex(domain.cardinality, draw, streamState));
  }
  for (const ProposalFiniteDomain &domain : proposalFiniteDomains) {
    Value draw = next64(streamState);
    sampledIndices.push_back(
        domain.cardinality == 0
            ? draw
            : sampleBoundedIndex(domain.cardinality, draw, streamState));
  }
  for (const ProposalCaptureDomain &bound : proposalCaptureDomains) {
    Value draw = next64(streamState);
    sampledIndices.push_back(
        sampleDynamicBoundedIndex(bound.cardinality, draw, streamState));
  }
  return sampledIndices;
}

Value RandomizeLowering::createDomainCheck(Value assignment, Value active,
                                           ArrayRef<bool> fixed) {
  Value satisfied = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  uint64_t propertyOffset = 0;
  size_t group = 0;
  for (const Property &property : planned) {
    for (const PropertyDomain &domain : property.domains) {
      // Only a domain that can be disabled can invalidate the proof
      // with a kept value (18.3, 18.8). A nested object may be absent
      // and a container may retain its size independently of rand_mode.
      bool alwaysActive = group < fixed.size() && fixed[group];
      ++group;
      if (alwaysActive && !property.nestedObjectReference &&
          !property.isContainerSize && !property.isContainerElements)
        continue;
      uint64_t offset = propertyOffset + domain.offset;
      Type fieldType = builder.getIntegerType(domain.width);
      Value shift;
      if (offset != 0) {
        shift = constant64(offset);
        if (assignmentType != i64)
          shift =
              arith::ExtUIOp::create(builder, location, assignmentType, shift);
      }
      auto extractField = [&](Value bits) -> Value {
        if (shift)
          bits = arith::ShRUIOp::create(builder, location, bits, shift);
        if (bits.getType() != fieldType)
          bits = arith::TruncIOp::create(builder, location, fieldType, bits);
        return bits;
      };
      auto fieldConstant = [&](const APInt &bits) -> Value {
        return arith::ConstantOp::create(
            builder, location, fieldType,
            builder.getIntegerAttr(fieldType, bits));
      };
      // Keep each predicate at its domain width, including enum array
      // leaves, instead of copying parent-width pattern literals.
      Value field = extractField(assignment);
      Value member = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(false));
      for (const DomainPattern &pattern : domain.patterns) {
        Value masked = arith::AndIOp::create(builder, location, field,
                                             fieldConstant(pattern.mask));
        Value matches =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  masked, fieldConstant(pattern.value));
        member = arith::OrIOp::create(builder, location, member, matches);
      }
      Value activeField = extractField(active);
      Value inactive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, activeField,
          fieldConstant(APInt(domain.width, 0)));
      Value accepted =
          arith::OrIOp::create(builder, location, member, inactive);
      satisfied = arith::AndIOp::create(builder, location, satisfied, accepted);
    }
    propertyOffset += property.width;
  }
  return satisfied;
}

Value RandomizeLowering::createProvenFailure() {
  if (analysis.unsatisfiableInEveryMode)
    return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                     builder.getBoolAttr(true));
  // The proof has every constraint and the domain of every variable. A
  // variable that is not active keeps its value, which can be outside its
  // domain (IEEE 1800-2023 18.3, 18.8).
  if (!hasFiniteDomains)
    return allConstraintsEnabled;
  Value allActive = constantAssignment(APInt::getAllOnes(assignmentWidth));
  Value inactiveBits =
      arith::XOrIOp::create(builder, location, activeGuardBits, allActive);
  ArrayRef<bool> fixed;
  if (!elementBindings)
    if (auto domains = sim::get<sim::metadata::RandomFixedDomains>(op))
      fixed = domains.asArrayRef();
  Value inDomains = createDomainCheck(currentAssignment, inactiveBits, fixed);
  return arith::AndIOp::create(builder, location, allConstraintsEnabled,
                               inDomains);
}

void RandomizeLowering::emitSampler() {
  // An ordered residual solve must start from the single aggregate draw and
  // evaluate the original formula. Do not speculatively consume draws for a
  // compile-time proposal that this path cannot use, or reject a dynamic
  // capture bound before the residual solver sees the complete relation.
  if (solveBeforeRequiresRuntime) {
    solveBeforeTableRoot.reset();
    solveBeforeComponentTableRoots.clear();
    validAssignmentTable = false;
    validAssignmentTables = false;
    proposalDomains.clear();
    proposalCaptureDomains.clear();
  }

  cyclicPlanEntry = useCyclicPlan ? unit.addBlock() : nullptr;
  if (useCyclicPlan) {
    cyclicKeys.resize(cyclicFields.size());
    cyclicPositions.resize(cyclicFields.size());
    cyclicDomains.resize(cyclicFields.size());
    Value remainingMask = activeGuardBits;
    Type referenceType = sim::RefType::get(function.getContext(), i64);
    for (auto [index, field] : llvm::enumerate(cyclicFields)) {
      // Tentative histories live in automatic storage. A later cyclic field
      // or ordinary solve may still fail, so none is published before commit.
      cyclicKeys[index] = sim::SimRefAllocOp::create(builder, location,
                                                     referenceType, field.key);
      cyclicPositions[index] = sim::SimRefAllocOp::create(
          builder, location, referenceType, field.position);
      cyclicDomains[index] = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(),
                            sim::StringType::get(function.getContext())),
          field.domain);
      Value inverseMask = arith::XOrIOp::create(builder, location, field.mask,
                                                domainMaskConstant);
      // The current field and all later random fields are free at this stage.
      cyclicMasks.push_back(remainingMask);
      remainingMask =
          arith::AndIOp::create(builder, location, remainingMask, inverseMask);
    }
  }

  // The compiler plan is proven for the all-enabled constraint set. If a
  // block is disabled at runtime, bypass plan-specific bounds, tables, and
  // extra draws; start a plain masked-domain search from the one object-stream
  // draw already consumed above. This avoids accidentally retaining the
  // distribution or failure conditions of a disabled constraint.
  disabledCheckBlock = unit.addBlock();
  Block *enabledSamplingBlock = unit.addBlock();
  cf::CondBranchOp::create(builder, location, allPropertiesDisabled,
                           disabledCheckBlock, ValueRange{},
                           enabledSamplingBlock, ValueRange{});
  unit.setCurrent(enabledSamplingBlock);
  // A frozen field outside the formula cannot change its solutions (18.5.8,
  // 18.8). Its own enum domain constrains only draws, never a kept value.
  // The program includes template slices and alias equalities. A runtime
  // foreach or native stage can read additional fields outside the program.
  proposalInputs = APInt::getZero(assignmentWidth);
  APInt nestedInputs = proposalInputs;
  // A single field with one mode reaches this block only when active.
  bool canBePartial =
      planned.size() > 1 || !plannedContainers.empty() || hasArrayElementModes;
  if (canBePartial && llvm::any_of(planned, [](const Property &p) {
        return bool(p.nestedObjectReference);
      })) {
    for (const auto &inst : programInstructions)
      if (inst.opcode == TALOS_RT_RANDOM_PUSH_VARIABLE_V1)
        proposalInputs.setBits(inst.operand, inst.operand + inst.width);
    if (hasRuntimeForeachConstraint || hasNativeFunctionStages ||
        hasFunctionPriority || !distPlans.empty())
      for (auto [index, child] : llvm::enumerate(children))
        if (!isReceiverChild(index))
          proposalInputs |= sourceReferences(child);
    for (auto [index, property] : llvm::enumerate(planned))
      if (property.nestedObjectReference &&
          proposalInputs.intersects(propertyMasks[index]))
        nestedInputs |= propertyMasks[index];
  }
  // A plain proposal can be checked with the frozen fields restored.
  // Ordering, weighting and preferences depend on the active relation
  // itself (18.5.9), so retain the masked solver for those inputs.
  bool needsActiveInputs = hasSolveBefore || !distPlans.empty() ||
                           hasSoftConstraint || hasRandC || hasRealProgram;
  bool provesFailure =
      analysis.satisfiability == solver::Satisfiability::Unsatisfiable;
  // A function of a constraint may read the state of the generator.
  auto hasCall = [](Operation *child) {
    return child
        ->walk([](semantic::SVCallExpressionOp) {
          return WalkResult::interrupt();
        })
        .wasInterrupted();
  };
  bool testsModesOnce = exactProposal && !provesFailure && !needsActiveInputs &&
                        !nestedInputs.isZero() && assignmentWidth <= 64 &&
                        llvm::none_of(children, hasCall);
  modeDrawState = state;
  Value randomDraw;
  modeStart = {};
  if (testsModesOnce)
    nextAssignment(state);
  else
    modeStart = start = drawStart(state, randomDraw);
  modeState = state;
  modeSamplingDispatchBlock = unit.addBlock();
  Block *plannedSamplingBlock = unit.addBlock();
  proposalInputsEnabled = nestedInputs.isZero() ? randomizationEnabled
                                                : areProposalInputsAvailable();
  proposalInputsActive = {};
  if (testsModesOnce) {
    Value inputs = constantAssignment(nestedInputs);
    Value active =
        arith::AndIOp::create(builder, location, mutableMask, inputs);
    proposalInputsActive = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, active, inputs);
  }
  Value usePlannedSampling = allConstraintsEnabled;
  if (provesFailure) {
    // The plan fails at once.
    provenFailure = createProvenFailure();
    usePlannedSampling = provenFailure;
  } else if (weightedRequiresRuntime ||
             (hasFiniteDomains && !distPlans.empty())) {
    usePlannedSampling = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  } else if (hasSolveBefore || !distPlans.empty() || hasFiniteDomains ||
             validAssignmentTable || validAssignmentTables ||
             !proposalDomains.empty() || !proposalFiniteDomains.empty() ||
             !proposalCaptureDomains.empty() || !proposalAliases.empty() ||
             !proposalDefinitions.empty()) {
    usePlannedSampling = arith::AndIOp::create(
        builder, location, usePlannedSampling,
        needsActiveInputs ? proposalInputsEnabled : randomizationEnabled);
  }
  if (hasArrayElementModes && !provenFailure)
    usePlannedSampling = arith::AndIOp::create(
        builder, location, usePlannedSampling, randomizationEnabled);
  if (useCyclicPlan) {
    cf::BranchOp::create(builder, location, cyclicPlanEntry);
  } else
    cf::CondBranchOp::create(builder, location, usePlannedSampling,
                             plannedSamplingBlock, ValueRange{},
                             modeSamplingDispatchBlock, ValueRange{})
        .setBranchWeights(likelyWeights);
  unit.setCurrent(plannedSamplingBlock);
  if (testsModesOnce) {
    Value drawState = modeDrawState;
    start = drawStart(drawState, randomDraw);
  }

  struct MaterializedDistPlan {
    const DistPlan *plan;
    SmallVector<Value> weights;
    Value totalWeight;
  };
  SmallVector<MaterializedDistPlan> materializedDistPlans;
  Value distWeightsValid;
  auto requireValidDistWeights = [&](Value valid) {
    distWeightsValid =
        distWeightsValid
            ? arith::AndIOp::create(builder, location, distWeightsValid, valid)
                  .getResult()
            : valid;
  };
  for (const DistPlan &plan : distPlans) {
    if (weightedRequiresRuntime)
      break;
    MaterializedDistPlan materialized{&plan, {}, constant64(0)};
    for (const DistRangePlan &range : plan.ranges) {
      if (range.weightSigned)
        requireValidDistWeights(
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sge,
                                  range.weight, constant64(0)));
      Value zero =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                range.weight, constant64(0));
      Value safeWeight = arith::SelectOp::create(builder, location, zero,
                                                 constant64(1), range.weight);
      Value scaled =
          arith::MulIOp::create(builder, location, range.weight,
                                constant64(range.selectionCoefficient));
      Value recovered =
          arith::DivUIOp::create(builder, location, scaled, safeWeight);
      Value productValid = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, recovered,
          constant64(range.selectionCoefficient));
      productValid =
          arith::OrIOp::create(builder, location, zero, productValid);
      requireValidDistWeights(productValid);
      Value updated = arith::AddIOp::create(builder, location,
                                            materialized.totalWeight, scaled);
      Value sumValid =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::uge,
                                updated, materialized.totalWeight);
      requireValidDistWeights(sumValid);
      materialized.totalWeight = updated;
      materialized.weights.push_back(scaled);
    }
    requireValidDistWeights(
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              materialized.totalWeight, constant64(0)));
    materializedDistPlans.push_back(std::move(materialized));
  }

  Block *invalidDistWeightsBlock = nullptr;
  Value invalidDistWeightsState;
  if (distWeightsValid) {
    invalidDistWeightsState = state;
    Block *validDistWeightsBlock = unit.addBlock();
    invalidDistWeightsBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, distWeightsValid,
                             validDistWeightsBlock, ValueRange{},
                             invalidDistWeightsBlock, ValueRange{});
    unit.setCurrent(validDistWeightsBlock);
  }

  if (!materializedDistPlans.empty()) {
    sampledDistAssignment = constantAssignment64(0);
    for (const MaterializedDistPlan &materialized : materializedDistPlans) {
      Value choice = sampleDynamicBoundedIndex(materialized.totalWeight,
                                               next64(state), state);
      const DistRangePlan *first = &materialized.plan->ranges.front();
      Value selectedLower = constant64(first->lower);
      Value selectedCardinality = constant64(first->cardinality);
      Value cumulative = materialized.weights.front();
      for (size_t index = 1; index != materialized.plan->ranges.size();
           ++index) {
        const DistRangePlan &range = materialized.plan->ranges[index];
        Value selected = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::uge, choice, cumulative);
        selectedLower =
            arith::SelectOp::create(builder, location, selected,
                                    constant64(range.lower), selectedLower);
        selectedCardinality = arith::SelectOp::create(
            builder, location, selected, constant64(range.cardinality),
            selectedCardinality);
        cumulative = arith::AddIOp::create(builder, location, cumulative,
                                           materialized.weights[index]);
      }
      Value field = arith::AddIOp::create(
          builder, location, selectedLower,
          sampleDynamicBoundedIndex(selectedCardinality, next64(state), state));
      const DistTarget &target = materialized.plan->target;
      if (target.isSigned)
        field = arith::XOrIOp::create(
            builder, location, field,
            constant64(uint64_t{1} << (target.width - 1)));
      uint64_t localFieldMask =
          target.width == 64 ? UINT64_MAX : (uint64_t{1} << target.width) - 1;
      field = arith::AndIOp::create(builder, location, field,
                                    constant64(localFieldMask));
      if (field.getType() != assignmentType)
        field =
            arith::ExtUIOp::create(builder, location, assignmentType, field);
      if (target.offset != 0) {
        field = arith::ShLIOp::create(builder, location, field,
                                      constantAssignment64(target.offset));
      }
      APInt fieldMask = APInt::getLowBitsSet(assignmentWidth, target.width)
                            .shl(target.offset);
      sampledDistAssignment =
          arith::OrIOp::create(builder, location, sampledDistAssignment, field);
      sampledDistMask |= fieldMask;
    }
  }

  Value captureBoundsValid;
  auto requireValidCaptureBounds = [&](Value valid) {
    captureBoundsValid = captureBoundsValid
                             ? arith::AndIOp::create(builder, location,
                                                     captureBoundsValid, valid)
                                   .getResult()
                             : valid;
  };
  for (ProposalCaptureDomain &domain : proposalCaptureDomains) {
    uint64_t valueMask =
        domain.width == 64 ? UINT64_MAX : (uint64_t{1} << domain.width) - 1;
    auto captureValue = [&](uint32_t index) {
      Value value = arith::AndIOp::create(
          builder, location, programCaptures[index], constant64(valueMask));
      if (domain.isSigned)
        value = arith::XOrIOp::create(
            builder, location, value,
            constant64(uint64_t{1} << (domain.width - 1)));
      return value;
    };
    domain.lower = constant64(domain.staticLower.value_or(0));
    Value upper = constant64(domain.staticUpper.value_or(valueMask));
    if (domain.lowerCapture) {
      Value capturedLower = captureValue(*domain.lowerCapture);
      if (domain.lowerExclusive) {
        requireValidCaptureBounds(
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  capturedLower, constant64(valueMask)));
        capturedLower = arith::AddIOp::create(builder, location, capturedLower,
                                              constant64(1));
      }
      domain.lower = domain.staticLower
                         ? arith::MaxUIOp::create(builder, location,
                                                  domain.lower, capturedLower)
                               .getResult()
                         : capturedLower;
    }
    if (domain.upperCapture) {
      Value capturedUpper = captureValue(*domain.upperCapture);
      if (domain.upperExclusive) {
        requireValidCaptureBounds(
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  capturedUpper, constant64(0)));
        capturedUpper = arith::SubIOp::create(builder, location, capturedUpper,
                                              constant64(1));
      }
      upper = domain.staticUpper ? arith::MinUIOp::create(builder, location,
                                                          upper, capturedUpper)
                                       .getResult()
                                 : capturedUpper;
    }
    if ((domain.lowerCapture && domain.upperCapture) || domain.staticLower ||
        domain.staticUpper) {
      requireValidCaptureBounds(arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, domain.lower, upper));
    }
    Value distance =
        arith::SubIOp::create(builder, location, upper, domain.lower);
    domain.cardinality =
        arith::AddIOp::create(builder, location, distance, constant64(1));
  }

  Block *invalidCaptureBoundsBlock = nullptr;
  Value invalidCaptureBoundsState;
  if (captureBoundsValid) {
    invalidCaptureBoundsState = state;
    Block *validCaptureBoundsBlock = unit.addBlock();
    invalidCaptureBoundsBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, captureBoundsValid,
                             validCaptureBoundsBlock, ValueRange{},
                             invalidCaptureBoundsBlock, ValueRange{});
    unit.setCurrent(validCaptureBoundsBlock);
  }

  std::function<Value(unsigned, std::optional<Value>)> sampleSolveTable;
  if (solveBeforeTableRoot || !solveBeforeComponentTableRoots.empty()) {
    sampleSolveTable = [&](unsigned nodeIndex,
                           std::optional<Value> availableDraw) -> Value {
      const SolveBeforeTableNode &node = solveBeforeTableNodes[nodeIndex];
      if (node.children.empty()) {
        if (node.assignments.size() == 1)
          return constantAssignment(node.assignments.front());
        Value draw = availableDraw ? *availableDraw : next64(state);
        Value index = sampleBoundedIndex(node.assignments.size(), draw, state);
        return selectAssignmentTable(node.assignments, index);
      }
      if (node.children.size() == 1)
        return sampleSolveTable(node.children.front(), availableDraw);

      Value draw = availableDraw ? *availableDraw : next64(state);
      Value index = sampleBoundedIndex(node.children.size(), draw, state);
      Value branchState = state;
      Block *merge = unit.addBlock();
      Value mergedState = merge->addArgument(i64, location);
      Value mergedAssignment = merge->addArgument(assignmentType, location);
      SmallVector<Block *> branches;
      for (size_t child = 0; child != node.children.size(); ++child)
        branches.push_back(unit.addBlock());

      for (size_t child = 0; child + 1 != node.children.size(); ++child) {
        Block *nextDispatch = unit.addBlock();
        Value selected =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  index, constant64(child));
        cf::CondBranchOp::create(builder, location, selected, branches[child],
                                 ValueRange{}, nextDispatch, ValueRange{});
        unit.setCurrent(nextDispatch);
      }
      cf::BranchOp::create(builder, location, branches.back(), ValueRange{});

      for (auto [child, branch] : llvm::enumerate(branches)) {
        unit.setCurrent(branch);
        state = branchState;
        Value assignment = sampleSolveTable(node.children[child], std::nullopt);
        cf::BranchOp::create(builder, location, merge,
                             ValueRange{state, assignment});
      }
      unit.setCurrent(merge);
      state = mergedState;
      return mergedAssignment;
    };
  }
  if (solveBeforeTableRoot) {
    sampledSolveBeforeAssignment =
        sampleSolveTable(*solveBeforeTableRoot, randomDraw);
  }

  // A table index needs a full draw. A fixed low field of the assignment
  // must not select the same row every time (18.5.9).
  if (validAssignmentTable && !solveBeforeTableRoot &&
      powerOfTwoAssignmentTable) {
    start = randomDraw;
  } else if (validAssignmentTable && !solveBeforeTableRoot) {
    Value tableDraw =
        assignmentType == i64
            ? randomDraw
            : arith::TruncIOp::create(builder, location, i64, randomDraw)
                  .getResult();
    Value boundedIndex =
        sampleBoundedIndex(proposalAssignments.size(), tableDraw, state);
    start = assignmentType == i64
                ? boundedIndex
                : arith::ExtUIOp::create(builder, location, assignmentType,
                                         boundedIndex)
                      .getResult();
  }

  if (validAssignmentTables) {
    sampledComponentAssignment = constantAssignment64(0);
    if (!solveBeforeComponentTableRoots.empty()) {
      for (unsigned root : solveBeforeComponentTableRoots) {
        Value selected = sampleSolveTable(root, std::nullopt);
        sampledComponentAssignment = arith::OrIOp::create(
            builder, location, sampledComponentAssignment, selected);
      }
    } else {
      for (const ProposalAssignmentTable &table : proposalAssignmentTables) {
        Value index = constant64(0);
        if (table.assignments.size() != 1) {
          Value draw = next64(state);
          index = sampleBoundedIndex(table.assignments.size(), draw, state);
        }
        Value selected = selectAssignmentTable(table.assignments, index);
        sampledComponentAssignment = arith::OrIOp::create(
            builder, location, sampledComponentAssignment, selected);
      }
    }
  }
  sampledDomainIndices = sampleProposalDomainIndices(state);
  plannedState = state;
  if (!proposalInputsActive)
    storeRandomState(state);

  dispatchBlock = current;
  loop = unit.addBlock();
  advance = unit.addBlock();
  fallbackBlock = unit.addBlock();
  modeLoop = unit.addBlock();
  modeAdvance = unit.addBlock();
  modeFallbackBlock = unit.addBlock();
  commit = unit.addBlock();
  postBlock = unit.addBlock();
  failedBlock = elementFailure ? elementFailure : unit.addBlock();
  doneBlock = unit.addBlock();
  foreachRankEntry =
      useForeachRankSampler && !checkerOnly ? unit.addBlock() : nullptr;
  if (!useCyclicPlan && !checkerOnly && planned.size() == 1 &&
      planned.front().isRandC) {
    singleRandCLoop = unit.addBlock();
    singleRandCAdvance = unit.addBlock();
    singleRandCCommit = unit.addBlock();
  }
  counter = loop->addArgument(assignmentType, location);
  attempt = loop->addArgument(i64, location);
  loopSampledDomainIndices.reserve(sampledDomainIndices.size());
  for (size_t index = 0; index != sampledDomainIndices.size(); ++index)
    loopSampledDomainIndices.push_back(loop->addArgument(i64, location));
  fallbackStart = fallbackBlock->addArgument(assignmentType, location);
  modeCounter = modeLoop->addArgument(assignmentType, location);
  modeAttempt = modeLoop->addArgument(i64, location);
  modeFallbackStart = modeFallbackBlock->addArgument(assignmentType, location);
  commitCounter = commit->addArgument(assignmentType, location);
  doneResult = doneBlock->addArgument(builder.getI1Type(), location);

  if (invalidCaptureBoundsBlock) {
    unit.setCurrent(invalidCaptureBoundsBlock);
    storeRandomState(invalidCaptureBoundsState);
    cf::BranchOp::create(builder, location, failedBlock, ValueRange{});
  }
  if (invalidDistWeightsBlock) {
    unit.setCurrent(invalidDistWeightsBlock);
    storeRandomState(invalidDistWeightsState);
    cf::BranchOp::create(builder, location, failedBlock, ValueRange{});
  }
}

FailureOr<RandomizeLowering::ConstraintCheck>
RandomizeLowering::materializeConstraintCheck(Value assignment) {
  FailureOr<SmallVector<Value>> candidates = materializeCandidates(assignment);
  if (failed(candidates))
    return failure();
  Value savedThis = thisObject;
  Value savedEnclosingThis = enclosingThisObject;
  SmallVector<Value> savedCandidates = std::move(randomizeCandidateValues);
  llvm::scope_exit restoreBindings([&] {
    thisObject = savedThis;
    enclosingThisObject = savedEnclosingThis;
    randomizeCandidateValues = std::move(savedCandidates);
  });
  if (!scopeRandomize) {
    enclosingThisObject = savedThis;
    thisObject = receiver;
  }
  randomizeCandidateValues = *candidates;
  llvm::SaveAndRestore candidateBits(candidateAssignment, assignment);

  Value softSatisfied;
  if (hasSoftConstraint)
    softSatisfied = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));

  auto requireArithmeticValidity = [&](Operation *expression,
                                       Value predicate) -> FailureOr<Value> {
    Operation *validity = arithmeticValidity(expression);
    if (!validity)
      return predicate;
    auto value = safeConstraintValue(validity);
    auto valid = succeeded(value) ? unit.truthValue(value->value, location)
                                  : FailureOr<Value>(failure());
    if (failed(valid))
      return failure();
    return guardAnd(predicate, *valid);
  };

  std::function<FailureOr<Value>(Operation *, Operation *)> lowerConstraint =
      [&](Operation *constraint, Operation *softTarget) -> FailureOr<Value> {
    SmallVector<Operation *> nested = getChildren(constraint);
    if (isa<semantic::SVConstraintListOp>(constraint)) {
      Value result = arith::ConstantOp::create(
          builder, getSemanticLocation(constraint), builder.getI1Type(),
          builder.getBoolAttr(true));
      for (Operation *item : nested) {
        FailureOr<Value> itemResult = lowerConstraint(item, softTarget);
        if (failed(itemResult))
          return failure();
        result = arith::AndIOp::create(builder, getSemanticLocation(item),
                                       result, *itemResult);
      }
      return result;
    }
    if (isa<semantic::SVSolveBeforeConstraintOp,
            semantic::SVDisableSoftConstraintOp>(constraint))
      return arith::ConstantOp::create(builder, getSemanticLocation(constraint),
                                       builder.getI1Type(),
                                       builder.getBoolAttr(true))
          .getResult();
    if (auto expression =
            dyn_cast<semantic::SVExpressionConstraintOp>(constraint)) {
      bool selected =
          softTarget ? softTarget == constraint : !expression.getIsSoft();
      Operation *arithmeticValid =
          nested.size() == 1 ? arithmeticValidity(nested.front()) : nullptr;
      bool safetyOnly =
          !softTarget && expression.getIsSoft() && arithmeticValid;
      if (!selected && !safetyOnly)
        return arith::ConstantOp::create(
                   builder, getSemanticLocation(constraint),
                   builder.getI1Type(), builder.getBoolAttr(true))
            .getResult();
      if (nested.size() != 1) {
        emitError(getSemanticLocation(constraint))
            << "expression constraint does not contain one predicate";
        return failure();
      }
      if (isa<semantic::SVDistExpressionOp>(nested.front())) {
        if (emptyDistributions.contains(nested.front()))
          return guardConstant(false);
        auto plan = llvm::find_if(distPlans, [&](const DistPlan &candidate) {
          return candidate.source == nested.front();
        });
        if (plan == distPlans.end() ||
            (plan->target.property &&
             *plan->target.property >= randomizeCandidateValues.size())) {
          emitError(getSemanticLocation(nested.front()))
              << "dist constraint has no frozen weighted plan";
          return failure();
        }
        const DistTarget &property = plan->target;
        FailureOr<Value> candidate;
        if (property.property) {
          candidate = randomizeCandidateValues[*property.property];
        } else {
          FailureOr<SafeConstraintValue> value =
              safeConstraintValue(property.value);
          candidate = succeeded(value) ? FailureOr<Value>(value->value)
                                       : FailureOr<Value>(failure());
        }
        FailureOr<Value> scalar =
            succeeded(candidate)
                ? unit.toPackedScalar(*candidate,
                                      getSemanticLocation(nested.front()))
                : FailureOr<Value>(failure());
        FailureOr<Value> extended =
            succeeded(scalar)
                ? unit.convert(*scalar, i64, false,
                               getSemanticLocation(nested.front()), false)
                : FailureOr<Value>(failure());
        if (failed(extended))
          return failure();
        Value field = *extended;
        uint64_t valueMask = property.width == 64
                                 ? UINT64_MAX
                                 : (uint64_t{1} << property.width) - 1;
        field = arith::AndIOp::create(builder, location, field,
                                      constant64(valueMask));
        if (property.isSigned)
          field = arith::XOrIOp::create(
              builder, location, field,
              constant64(uint64_t{1} << (property.width - 1)));
        Value supported = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(false));
        Value mentioned = supported;
        SmallVector<Value> intervalMatches;
        for (const DistRangePlan &range : plan->ranges) {
          Value matches;
          if (range.intervalFlags & TALOS_RT_RANDOM_DIST_DEFAULT_COMPLEMENT) {
            intervalMatches.push_back({});
            continue;
          } else if (auto found = expressionBounds.find(range.lower);
                     (range.intervalFlags &
                      TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL) &&
                     found != expressionBounds.end()) {
            const DistIntervalExpression &interval = found->second.interval;
            auto first = safeConstraintValue(interval.first);
            auto last = safeConstraintValue(interval.last);
            if (failed(first) || failed(last))
              return failure();
            Type compareType = builder.getIntegerType(interval.comparisonWidth);
            Type orderedType =
                builder.getIntegerType(interval.comparisonWidth + 1);
            auto ordered = [&](Value input, bool isSigned) -> FailureOr<Value> {
              auto contextual =
                  unit.convert(input, compareType, isSigned, location, false);
              if (failed(contextual))
                return failure();
              return unit.convert(*contextual, orderedType, interval.isSigned,
                                  location, false);
            };
            auto firstBound = ordered(
                first->value, UnitLowering::isSignedNode(interval.first));
            auto lastBound =
                ordered(last->value, UnitLowering::isSignedNode(interval.last));
            auto target = ordered(*scalar, property.isSigned);
            if (failed(firstBound) || failed(lastBound) || failed(target))
              return failure();
            auto orderedMatch = [&](Value low, Value high) {
              Value above = arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::sge, *target, low);
              Value below = arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::sle, *target, high);
              return guardAnd(above, below);
            };
            Value inRange = orderedMatch(*firstBound, *lastBound);
            for (Operation *endpoint : {interval.first, interval.last}) {
              auto valid = requireArithmeticValidity(endpoint, inRange);
              if (failed(valid))
                return failure();
              inRange = *valid;
            }
            matches = inRange;
          } else if (range.intervalFlags &
                     TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL) {
            Value atOrAbove = arith::CmpIOp::create(builder, location,
                                                    arith::CmpIPredicate::uge,
                                                    field, range.capturedLower);
            Value atOrBelow = arith::CmpIOp::create(builder, location,
                                                    arith::CmpIPredicate::ule,
                                                    field, range.capturedUpper);
            matches =
                arith::AndIOp::create(builder, location, atOrAbove, atOrBelow);
          } else if (range.cardinality == 0) {
            matches = arith::ConstantOp::create(builder, location,
                                                builder.getI1Type(),
                                                builder.getBoolAttr(true));
          } else {
            Value atOrAbove = arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::uge, field,
                constant64(range.lower));
            Value distance = arith::SubIOp::create(builder, location, field,
                                                   constant64(range.lower));
            Value belowEnd = arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::ult, distance,
                constant64(range.cardinality));
            matches =
                arith::AndIOp::create(builder, location, atOrAbove, belowEnd);
          }
          intervalMatches.push_back(matches);
          mentioned =
              arith::OrIOp::create(builder, location, mentioned, matches);
        }
        for (auto [index, range] : llvm::enumerate(plan->ranges)) {
          Value matches = intervalMatches[index];
          if (range.intervalFlags & TALOS_RT_RANDOM_DIST_DEFAULT_COMPLEMENT)
            matches = arith::XOrIOp::create(
                builder, location, mentioned,
                arith::ConstantOp::create(builder, location,
                                          builder.getI1Type(),
                                          builder.getBoolAttr(true)));
          arith::CmpIPredicate positivePredicate =
              range.weightSigned ? arith::CmpIPredicate::sgt
                                 : arith::CmpIPredicate::ugt;
          uint32_t weightCapture = range.weightCapture;
          if (auto mass = expressionMasses.find(weightCapture);
              mass != expressionMasses.end())
            weightCapture = mass->second.weightCapture;
          Value weight = programCaptures[weightCapture];
          Value weightValid;
          if (weightCapture < expressionWeightSources.size() &&
              expressionWeightSources[weightCapture]) {
            auto safe =
                safeConstraintValue(expressionWeightSources[weightCapture]);
            auto scalar = succeeded(safe)
                              ? unit.toPackedScalar(safe->value, location)
                              : FailureOr<Value>(failure());
            auto converted = succeeded(scalar)
                                 ? unit.convert(*scalar, weight.getType(),
                                                false, location, false)
                                 : FailureOr<Value>(failure());
            if (failed(converted))
              return failure();
            weight = *converted;
            auto valid = requireArithmeticValidity(
                expressionWeightSources[weightCapture], guardConstant(true));
            if (failed(valid))
              return failure();
            weightValid = *valid;
            if (expressionWeightScales[weightCapture]) {
              auto scale = unit.convert(
                  programCaptures[*expressionWeightScales[weightCapture]],
                  weight.getType(), false, location, false);
              if (failed(scale))
                return failure();
              weight = arith::MulIOp::create(builder, location, weight, *scale);
            }
          }
          Value positive = arith::CmpIOp::create(
              builder, location, positivePredicate, weight,
              arith::ConstantOp::create(
                  builder, location, weight.getType(),
                  builder.getIntegerAttr(weight.getType(), 0)));
          if (weightValid)
            positive = guardAnd(positive, weightValid);
          Value active =
              arith::AndIOp::create(builder, location, matches, positive);
          supported =
              arith::OrIOp::create(builder, location, supported, active);
        }
        return supported;
      }
      FailureOr<SafeConstraintValue> value =
          safeConstraintValue(nested.front());
      if (failed(value))
        return failure();
      FailureOr<Value> predicate =
          unit.truthValue(value->value, getSemanticLocation(constraint));
      if (failed(predicate))
        return failure();
      Value result = *predicate;
      if (arithmeticValid) {
        auto safe = safeConstraintValue(arithmeticValid);
        auto valid =
            succeeded(safe)
                ? unit.truthValue(safe->value, getSemanticLocation(constraint))
                : FailureOr<Value>(failure());
        if (failed(valid))
          return failure();
        result = safetyOnly ? *valid : guardAnd(result, *valid);
      }
      if (softTarget)
        for (const SoftDisabler &disabler : softDisablers.lookup(softTarget)) {
          const SoftDisable *disable = disabler.declaration;
          Value enabled =
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true));
          if (disable->block != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1) {
            Value selected = arith::AndIOp::create(
                builder, location, relevantConstraintMode,
                constant64(uint64_t{1} << disable->block));
            enabled = arith::CmpIOp::create(builder, location,
                                            arith::CmpIPredicate::eq, selected,
                                            constant64(0));
          }
          // Only the solver knows whether this one applies.
          if (disabler.matchesInRow)
            return guardConstant(false);
          if (disabler.referenceMatch)
            enabled = guardAnd(enabled, disabler.referenceMatch);
          for (auto [guard, positive] : disable->guards) {
            FailureOr<SafeConstraintValue> value = safeConstraintValue(guard);
            if (failed(value))
              return failure();
            FailureOr<Value> condition =
                unit.truthValue(value->value, getSemanticLocation(guard));
            if (failed(condition))
              return failure();
            Value guardValue = *condition;
            if (!positive) {
              Value falseValue = arith::ConstantOp::create(
                  builder, location, builder.getI1Type(),
                  builder.getBoolAttr(false));
              guardValue = arith::CmpIOp::create(builder, location,
                                                 arith::CmpIPredicate::eq,
                                                 guardValue, falseValue);
            }
            enabled =
                arith::AndIOp::create(builder, location, enabled, guardValue);
          }
          result = arith::OrIOp::create(builder, location, result, enabled);
        }
      return result;
    }
    if (isa<semantic::SVImplicationConstraintOp>(constraint)) {
      if (nested.size() != 2) {
        emitError(getSemanticLocation(constraint))
            << "implication constraint does not contain a predicate and body";
        return failure();
      }
      FailureOr<SafeConstraintValue> predicateValue =
          safeConstraintValue(nested.front());
      FailureOr<Value> body = lowerConstraint(nested.back(), softTarget);
      if (failed(predicateValue) || failed(body))
        return failure();
      FailureOr<Value> predicate = unit.truthValue(
          predicateValue->value, getSemanticLocation(nested.front()));
      if (failed(predicate))
        return failure();
      Value falseValue = arith::ConstantOp::create(
          builder, getSemanticLocation(constraint), builder.getI1Type(),
          builder.getBoolAttr(false));
      Value notPredicate = arith::CmpIOp::create(
          builder, getSemanticLocation(constraint), arith::CmpIPredicate::eq,
          *predicate, falseValue);
      Value result = arith::OrIOp::create(
          builder, getSemanticLocation(constraint), notPredicate, *body);
      return softTarget ? FailureOr<Value>(result)
                        : requireArithmeticValidity(nested.front(), result);
    }
    if (auto conditional =
            dyn_cast<semantic::SVConditionalConstraintOp>(constraint)) {
      size_t expected = conditional.getHasElse() ? 3 : 2;
      if (nested.size() != expected) {
        emitError(getSemanticLocation(constraint))
            << "conditional constraint has inconsistent branch inventory";
        return failure();
      }
      FailureOr<SafeConstraintValue> predicateValue =
          safeConstraintValue(nested[0]);
      FailureOr<Value> thenValue = lowerConstraint(nested[1], softTarget);
      if (failed(predicateValue) || failed(thenValue))
        return failure();
      FailureOr<Value> predicate = unit.truthValue(
          predicateValue->value, getSemanticLocation(nested[0]));
      if (failed(predicate))
        return failure();
      Value elseValue;
      if (conditional.getHasElse()) {
        FailureOr<Value> loweredElse = lowerConstraint(nested[2], softTarget);
        if (failed(loweredElse))
          return failure();
        elseValue = *loweredElse;
      } else {
        elseValue = arith::ConstantOp::create(
            builder, getSemanticLocation(constraint), builder.getI1Type(),
            builder.getBoolAttr(true));
      }
      Value result =
          arith::SelectOp::create(builder, getSemanticLocation(constraint),
                                  *predicate, *thenValue, elseValue);
      return softTarget ? FailureOr<Value>(result)
                        : requireArithmeticValidity(nested.front(), result);
    }
    if (isa<semantic::SVUniquenessConstraintOp>(constraint)) {
      if (softTarget)
        return arith::ConstantOp::create(
                   builder, getSemanticLocation(constraint),
                   builder.getI1Type(), builder.getBoolAttr(true))
            .getResult();
      SmallVector<Value> itemValues;
      for (Operation *item : nested) {
        FailureOr<SafeConstraintValue> value = safeConstraintValue(item);
        if (failed(value))
          return failure();
        itemValues.push_back(value->value);
      }
      Value result = arith::ConstantOp::create(
          builder, getSemanticLocation(constraint), builder.getI1Type(),
          builder.getBoolAttr(true));
      for (size_t left = 0; left < itemValues.size(); ++left)
        for (size_t right = left + 1; right < itemValues.size(); ++right) {
          if (itemValues[left].getType() != itemValues[right].getType()) {
            emitError(getSemanticLocation(constraint))
                << "uniqueness operands do not have one normalized type";
            return failure();
          }
          FailureOr<Value> equal = unit.conditionalEqual(
              itemValues[left], itemValues[right], itemValues[left].getType(),
              getSemanticLocation(constraint), true);
          if (failed(equal))
            return failure();
          Value falseValue = arith::ConstantOp::create(
              builder, getSemanticLocation(constraint), builder.getI1Type(),
              builder.getBoolAttr(false));
          Value distinct = arith::CmpIOp::create(
              builder, getSemanticLocation(constraint),
              arith::CmpIPredicate::eq, *equal, falseValue);
          result = arith::AndIOp::create(
              builder, getSemanticLocation(constraint), result, distinct);
        }
      for (Operation *operand : nested) {
        auto valid = requireArithmeticValidity(operand, result);
        if (failed(valid))
          return failure();
        result = *valid;
      }
      return result;
    }
    if (auto foreach = dyn_cast<semantic::SVForeachConstraintOp>(constraint)) {
      if (nested.size() != 2) {
        emitError(getSemanticLocation(constraint))
            << "foreach constraint does not contain an array and body";
        return failure();
      }
      ArrayAttr metadata = foreach.getLoopDimensions();
      if (metadata.size() != 1) {
        emitError(getSemanticLocation(constraint))
            << "executable foreach constraints currently require one "
               "array dimension";
        return failure();
      }
      // constraintCreationValid rejects one that cannot be read, and an error
      // of the state in the body.
      FailureOr<SafeConstraintValue> safe = safeConstraintValue(nested.front());
      if (failed(safe))
        return failure();
      Value collection = safe->value;
      if (!isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
              collection.getType())) {
        emitError(getSemanticLocation(nested.front()))
            << "runtime foreach constraint requires a dynamic array, queue or "
               "associative array";
        return failure();
      }
      auto results = unit.lowerElementLoop(
          collection, guardConstant(true), getSemanticLocation(constraint),
          [&](Value index,
              ValueRange carried) -> FailureOr<SmallVector<Value>> {
            Value result;
            if (failed(withIterator(foreach, collection, index, [&] {
                  FailureOr<Value> item =
                      lowerConstraint(nested.back(), softTarget);
                  if (failed(item))
                    return failure();
                  result = guardAnd(carried.front(), *item);
                  return success();
                })))
              return failure();
            return SmallVector<Value>{result};
          });
      return succeeded(results) ? FailureOr<Value>(results->front())
                                : FailureOr<Value>(failure());
    }
    emitError(getSemanticLocation(constraint))
        << "unsupported executable constraint node " << constraint->getName();
    return failure();
  };

  Value satisfied = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  for (const CreationCheck &check : creationChecks) {
    Value enabled = isBlockEnabled(check.block);
    satisfied = guardAnd(satisfied, guardOr(guardNot(enabled), check.valid));
  }
  // The solver program equates the fields of active aliases (18.5.8: one
  // variable per object); the checker must accept exactly those candidates.
  // Otherwise both slices of one object are written back and the later one
  // publishes a value that no constraint, soft or hard, ever checked.
  for (const AliasEquality &alias : aliasEqualities) {
    Type fieldType = builder.getIntegerType(alias.width);
    auto field = [&](uint32_t offset) -> Value {
      Value bits = assignment;
      if (offset != 0)
        bits = arith::ShRUIOp::create(
            builder, location, bits,
            constantAssignment(APInt(assignmentWidth, offset)));
      return bits.getType() == fieldType
                 ? bits
                 : arith::TruncIOp::create(builder, location, fieldType, bits)
                       .getResult();
    };
    Value left = field(alias.leftOffset);
    Value right = field(alias.rightOffset);
    Value equal = arith::CmpIOp::create(builder, location,
                                        arith::CmpIPredicate::eq, left, right);
    satisfied = guardAnd(satisfied, guardOr(guardNot(alias.active), equal));
  }
  satisfied = arith::AndIOp::create(builder, location, satisfied,
                                    createDomainCheck(assignment, mutableMask));
  if (constraintTemplate) {
    llvm::DenseMap<Value, Value> checkedTemplateValues;
    std::function<FailureOr<Value>(Value)> materializeTemplateCheckValue;
    materializeTemplateCheckValue = [&](Value value) -> FailureOr<Value> {
      if (Value checked = checkedTemplateValues.lookup(value))
        return checked;
      FailureOr<bool> dependsOnVariable = templateDependsOnVariable(value);
      if (failed(dependsOnVariable))
        return failure();
      if (!*dependsOnVariable) {
        // State subgraphs were captured before the sampling CFG was built,
        // so their materialized SSA values dominate every checker. Constants
        // that were encoded directly have no such binding and must be cloned
        // into this checker invocation rather than cached across sibling
        // blocks.
        if (Value materialized = materializedTemplateValues.lookup(value)) {
          checkedTemplateValues[value] = materialized;
          return materialized;
        }
      }

      Operation *operation = value.getDefiningOp();
      auto result = dyn_cast<OpResult>(value);
      if (!operation || !result) {
        emitError(value.getLoc())
            << "random constraint template checker value is not an operation "
               "result";
        return failure();
      }
      if (auto valueOp = dyn_cast<sim::SimRandomConstraintValueOp>(operation)) {
        FailureOr<sim::RandomValueReferenceAttr> reference =
            lookupTemplateReference(valueOp);
        if (failed(reference))
          return failure();
        FailureOr<std::optional<uint32_t>> variable =
            templateVariableOffset(*reference, valueOp.getLoc());
        if (failed(variable))
          return failure();
        if (!variable->has_value()) {
          emitError(valueOp.getLoc())
              << "random constraint template state escaped checker "
                 "materialization";
          return failure();
        }
        for (auto [index, property] : llvm::enumerate(planned)) {
          if (property.field != reference->getTarget())
            continue;
          FailureOr<Value> checked = sliceTemplateValue(
              randomizeCandidateValues[index], reference->getLow(),
              reference->getWidth(), valueOp.getLoc());
          if (failed(checked))
            return failure();
          checkedTemplateValues[value] = *checked;
          return *checked;
        }
        emitError(valueOp.getLoc())
            << "random constraint template variable has no checker binding";
        return failure();
      }

      IRMapping mapping;
      for (Value operand : operation->getOperands()) {
        FailureOr<Value> checked = materializeTemplateCheckValue(operand);
        if (failed(checked))
          return failure();
        mapping.map(operand, *checked);
      }
      Operation *cloned = builder.clone(*operation, mapping);
      for (auto [original, replacement] :
           llvm::zip_equal(operation->getResults(), cloned->getResults()))
        checkedTemplateValues[original] = replacement;
      return checkedTemplateValues.lookup(value);
    };

    auto applyTemplateConstraintMode = [&](Value predicate,
                                           uint32_t block) -> FailureOr<Value> {
      if (block >= constraintCount) {
        emitError(location)
            << "random constraint template block index is malformed";
        return failure();
      }
      uint64_t blockBit = uint64_t{1} << block;
      Value selected = arith::AndIOp::create(
          builder, location, relevantConstraintMode, constant64(blockBit));
      Value disabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, selected, constant64(0));
      Value trueValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      return arith::SelectOp::create(builder, location, disabled, trueValue,
                                     predicate)
          .getResult();
    };

    for (Operation &templateOperation : constraintTemplate.getBody().front()) {
      if (auto hard =
              dyn_cast<sim::SimRandomHardConstraintOp>(templateOperation)) {
        FailureOr<Value> predicate =
            materializeTemplateCheckValue(hard.getPredicate());
        if (failed(predicate))
          return failure();
        predicate = applyTemplateConstraintMode(*predicate, hard.getBlock());
        if (failed(predicate))
          return failure();
        satisfied =
            arith::AndIOp::create(builder, location, satisfied, *predicate);
        continue;
      }
      if (auto soft =
              dyn_cast<sim::SimRandomSoftConstraintOp>(templateOperation)) {
        FailureOr<Value> predicate =
            materializeTemplateCheckValue(soft.getPredicate());
        if (failed(predicate))
          return failure();
        predicate = applyTemplateConstraintMode(*predicate, soft.getBlock());
        if (failed(predicate))
          return failure();
        softSatisfied =
            arith::AndIOp::create(builder, location, softSatisfied, *predicate);
      }
    }
  }
  for (auto [index, constraint] : llvm::enumerate(children)) {
    if (isReceiverChild(index))
      continue;
    bool hasHard = false;
    SmallVector<semantic::SVExpressionConstraintOp> softConstraints;
    constraint->walk([&](Operation *nested) {
      if (auto expression =
              dyn_cast<semantic::SVExpressionConstraintOp>(nested)) {
        if (expression.getIsSoft())
          softConstraints.push_back(expression);
        else
          hasHard = true;
      } else if (isa<semantic::SVUniquenessConstraintOp,
                     semantic::SVForeachConstraintOp>(nested)) {
        // An iteration that is an error fails also with soft constraints only
        // (18.5.12).
        hasHard = true;
      }
    });
    FailureOr<Value> hard =
        hasHard ? lowerConstraint(constraint, /*softTarget=*/nullptr)
                : FailureOr<Value>(arith::ConstantOp::create(
                                       builder, getSemanticLocation(constraint),
                                       builder.getI1Type(),
                                       builder.getBoolAttr(true))
                                       .getResult());
    if (failed(hard))
      return failure();
    SmallVector<Value> softValues;
    for (semantic::SVExpressionConstraintOp soft : softConstraints) {
      FailureOr<Value> value = lowerConstraint(constraint, soft);
      if (failed(value))
        return failure();
      softValues.push_back(*value);
    }
    if (auto block =
            sim::get<sim::metadata::RandomConstraintBlock>(constraint)) {
      APInt blockIndex = block.getValue();
      if (blockIndex.isNegative() || blockIndex.getActiveBits() > 64 ||
          blockIndex.getZExtValue() >= constraintCount) {
        emitError(getSemanticLocation(constraint))
            << "random constraint block index is malformed";
        return failure();
      }
      uint64_t blockBit = uint64_t{1} << blockIndex.getZExtValue();
      Value selected = arith::AndIOp::create(
          builder, location, relevantConstraintMode, constant64(blockBit));
      Value disabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, selected, constant64(0));
      Value trueValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      hard =
          arith::SelectOp::create(builder, location, disabled, trueValue, *hard)
              .getResult();
      for (Value &soft : softValues)
        soft = arith::SelectOp::create(builder, location, disabled, trueValue,
                                       soft);
    }
    satisfied = arith::AndIOp::create(builder, location, satisfied, *hard);
    for (Value soft : softValues)
      softSatisfied =
          arith::AndIOp::create(builder, location, softSatisfied, soft);
  }
  thisObject = savedThis;
  enclosingThisObject = savedEnclosingThis;
  randomizeCandidateValues = std::move(savedCandidates);
  restoreBindings.release();
  Value preferred =
      hasSoftConstraint
          ? arith::AndIOp::create(builder, location, satisfied, softSatisfied)
                .getResult()
          : satisfied;
  return ConstraintCheck{satisfied, preferred};
}

} // namespace talos::simlowering
