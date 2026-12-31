//===- LowerUnitRandomizeConstraints.cpp - randomize() constraints --------===//
//
// Emits the constraint program of one randomize() call: priority contexts,
// soft constraints and dist weights.
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Matchers.h"

#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {
LogicalResult RandomizeLowering::emitConstraintProgram() {
  SmallVector<Value> priorityContextValues(priorityContexts.size());
  priorityContextValues[0] = guardConstant(true);
  llvm::DenseMap<Operation *, SafeConstraintValue> priorityConditionValues;
  auto contextEnabled = [&](unsigned context) -> FailureOr<Value> {
    SmallVector<unsigned> pending;
    for (unsigned index = context; !priorityContextValues[index];
         index = priorityContexts[index].parent)
      pending.push_back(index);
    for (unsigned index : llvm::reverse(pending)) {
      const PriorityContext &entry = priorityContexts[index];
      auto found = priorityConditionValues.find(entry.condition);
      if (found == priorityConditionValues.end()) {
        auto condition = safeConstraintValue(entry.condition);
        if (failed(condition))
          return failure();
        found = priorityConditionValues.try_emplace(entry.condition, *condition)
                    .first;
      }
      if (entry.index) {
        auto address = unit.normalizeIndexValue(
            found->second.value, UnitLowering::isSignedNode(entry.condition),
            /*fillsTarget=*/false, /*constantInvalid=*/false,
            UnitLowering::IndexKind::Array, location);
        if (failed(address))
          return failure();
        Value addressBits = address->value;
        Value addressValid =
            address->isAlwaysInvalid()
                ? guardConstant(false)
                : (address->valid ? address->valid : guardConstant(true));
        if (isa<sim::LogicType>(addressBits.getType())) {
          auto [bits, known] = unit.splitKnownBits(addressBits, location);
          addressBits = bits;
          addressValid = guardAnd(addressValid, known);
        }
        auto type = cast<IntegerType>(addressBits.getType());
        Value expected = arith::ConstantOp::create(
            builder, location, type,
            builder.getIntegerAttr(
                type, APInt(type.getWidth(),
                            static_cast<uint64_t>(*entry.index), true)));
        Value equal = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, addressBits, expected);
        Value selected = guardAnd(
            found->second.errors,
            guardOr(
                found->second.random,
                guardAnd(guardAnd(found->second.valid, addressValid), equal)));
        priorityContextValues[index] =
            guardAnd(priorityContextValues[entry.parent], selected);
        continue;
      }
      auto eliminated = stateGuard(found->second, !entry.positive);
      if (failed(eliminated))
        return failure();
      priorityContextValues[index] =
          guardAnd(priorityContextValues[entry.parent],
                   guardAnd(found->second.errors, guardNot(*eliminated)));
    }
    return priorityContextValues[context];
  };
  struct LivePriorityInput {
    Value references, arguments;
  };
  llvm::DenseMap<Operation *, LivePriorityInput> livePriorityInventories;
  auto livePriorityInventory =
      [&](Operation *source) -> FailureOr<LivePriorityInput> {
    if (auto found = livePriorityInventories.find(source);
        found != livePriorityInventories.end())
      return found->second;
    LivePriorityInput input{constantAssignment64(0), constantAssignment64(0)};
    if (auto found = priorityPaths.find(source); found != priorityPaths.end()) {
      for (const PriorityPath &path : found->second) {
        if (!path.local)
          continue;
        auto enabled = contextEnabled(path.context);
        if (failed(enabled))
          return failure();
        Value mask = selectGuardInputs(*enabled, constantAssignment(path.mask));
        input.references = unionGuardInputs(input.references, mask);
        if (path.argument)
          input.arguments = unionGuardInputs(input.arguments, mask);
      }
    } else {
      input.references = constantAssignment(sourceReferences(source));
      input.arguments = constantAssignment(sourceFunctionArguments(source));
    }
    livePriorityInventories[source] = input;
    return input;
  };
  llvm::DenseMap<std::pair<Operation *, unsigned>, Value> liveCallArgumentMasks;
  auto liveCallArguments = [&](Operation *source,
                               unsigned call) -> FailureOr<Value> {
    auto key = std::make_pair(source, call);
    if (auto found = liveCallArgumentMasks.find(key);
        found != liveCallArgumentMasks.end())
      return found->second;
    auto found = priorityPaths.find(source);
    if (found == priorityPaths.end() || !call)
      return failure();
    Value arguments = constantAssignment64(0);
    for (const PriorityPath &path : found->second) {
      if (!path.argument || path.call != call)
        continue;
      auto enabled = contextEnabled(path.context);
      if (failed(enabled))
        return failure();
      arguments = unionGuardInputs(
          arguments,
          selectGuardInputs(*enabled, constantAssignment(path.mask)));
    }
    liveCallArgumentMasks[key] = arguments;
    return arguments;
  };
  struct PriorityGuards {
    LivePriorityInput input;
    Value enabled;
    Value modesEnabled;
    uint32_t block = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
  };
  llvm::DenseMap<Operation *, PriorityGuards> priorityGuardInventories;
  llvm::DenseMap<size_t, PriorityGuards> priorityPrefixInventories;
  std::function<FailureOr<PriorityGuards>(size_t)> priorityPrefixInventory;
  priorityPrefixInventory = [&](size_t index) -> FailureOr<PriorityGuards> {
    if (auto found = priorityPrefixInventories.find(index);
        found != priorityPrefixInventories.end())
      return found->second;
    PriorityGuards guards{{constantAssignment64(0), constantAssignment64(0)},
                          guardConstant(true),
                          Value{}};
    if (index) {
      GuardPrefix prefix = guardPrefixes[index];
      auto previous = priorityPrefixInventory(prefix.previous);
      if (failed(previous))
        return failure();
      guards = *previous;
      if (prefix.block) {
        // The old inward-to-outward walk retained the outermost block.
        if (guards.block == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1)
          guards.block = *prefix.block;
      } else if (!prefix.expressionBranch) {
        // Expression-arm dependencies already have their own path inventory;
        // only enclosing constraint guards contribute at this boundary.
        auto guard = safeConstraintValue(prefix.predicate);
        if (failed(guard))
          return failure();
        auto eliminated = stateGuard(*guard, !prefix.positive);
        if (failed(eliminated))
          return failure();
        guards.enabled = guardAnd(
            guards.enabled, guardAnd(guard->valid, guardNot(*eliminated)));
        guards.input.references =
            unionGuardInputs(guards.input.references, guard->inputs);
        guards.input.arguments =
            unionGuardInputs(guards.input.arguments, guard->arguments);
      }
    }
    priorityPrefixInventories[index] = guards;
    return guards;
  };
  auto applyPriorityGuards = [&](Operation *source, LivePriorityInput input,
                                 bool includeModes =
                                     false) -> FailureOr<LivePriorityInput> {
    auto found = priorityGuardInventories.find(source);
    if (found == priorityGuardInventories.end()) {
      auto prefix = guardChildPrefix(source);
      if (failed(prefix))
        return failure();
      auto guards = priorityPrefixInventory(*prefix);
      if (failed(guards))
        return failure();
      found = priorityGuardInventories.try_emplace(source, *guards).first;
    }
    PriorityGuards &guards = found->second;
    Value enabled = guards.enabled;
    if (includeModes &&
        guards.block != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1) {
      if (!guards.modesEnabled) {
        Value disabled =
            arith::AndIOp::create(builder, location, relevantConstraintMode,
                                  constant64(uint64_t{1} << guards.block));
        guards.modesEnabled =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  disabled, constant64(0));
      }
      enabled = guardAnd(enabled, guards.modesEnabled);
    }
    input.references = selectGuardInputs(
        enabled, unionGuardInputs(input.references, guards.input.references));
    input.arguments = selectGuardInputs(
        enabled, unionGuardInputs(input.arguments, guards.input.arguments));
    return input;
  };
  auto liveFunctionArguments = [&](Operation *source) -> FailureOr<Value> {
    Value arguments = constantAssignment64(0);
    auto result = source->walk([&](Operation *node) -> WalkResult {
      if (!priorityPaths.contains(node))
        return WalkResult::advance();
      auto input = livePriorityInventory(node);
      if (failed(input))
        return WalkResult::interrupt();
      input = applyPriorityGuards(node, *input);
      if (failed(input))
        return WalkResult::interrupt();
      arguments = unionGuardInputs(arguments, input->arguments);
      return WalkResult::advance();
    });
    return result.wasInterrupted() ? FailureOr<Value>(failure())
                                   : FailureOr<Value>(arguments);
  };
  auto recordPriorityInputs =
      [&](APInt inputs, APInt arguments, Operation *source = nullptr,
          Value liveArguments = Value{}, Value extraReferences = Value{},
          Value extraArguments = Value{}) -> LogicalResult {
    if (hasFunctionPriority) {
      uint32_t maskCapture = 0;
      if (source) {
        auto live = livePriorityInventory(source);
        if (failed(live))
          return failure();
        if (liveArguments)
          live->arguments = liveArguments;
        live->references = unionGuardInputs(
            live->references,
            extraReferences
                ? extraReferences
                : constantAssignment(inputs & ~priorityInputs(source)));
        live->arguments = unionGuardInputs(
            live->arguments,
            extraArguments
                ? extraArguments
                : constantAssignment(arguments & ~priorityArguments(source)));
        live = applyPriorityGuards(source, *live);
        if (failed(live))
          return failure();
        Value mask = live->references;
        Value argumentMask = live->arguments;
        APInt constant, constantArguments;
        if (!matchPattern(mask, m_ConstantInt(&constant)) ||
            constant.zextOrTrunc(assignmentWidth) != inputs ||
            !matchPattern(argumentMask, m_ConstantInt(&constantArguments)) ||
            constantArguments.zextOrTrunc(assignmentWidth) != arguments) {
          maskCapture = static_cast<uint32_t>(programCaptures.size() + 1);
          programCaptures.push_back(mask);
          programCaptures.push_back(argumentMask);
          hasDynamicGuardInputs = true;
        }
      }
      if (source)
        prioritySourceInstructions[source] = programInstructions.size() - 1;
      priorityInputRecords.push_back(
          {static_cast<uint32_t>(programInstructions.size() - 1),
           std::move(inputs), std::move(arguments), maskCapture});
    }
    return success();
  };
  // Only references inside the soft expression count. An enclosing
  // implication/if guard does not make its variables targets of disable soft
  // (18.5.13.2, lrm-2023.txt:35930–35933,35952). Record the selected bits
  // rather than the whole variable, including when a state index selects
  // an element (lrm-2023.txt:34399–34400).
  struct SoftReference {
    uint64_t offset;
    uint64_t width;
    SymbolRefAttr symbol;
    Operation *selection = nullptr;
  };
  auto isStateSelectedReference = [&](Operation *source) {
    return !sim::has<sim::metadata::RandomFunctionState>(source) &&
           !sim::has<sim::metadata::RandomVariable>(source) &&
           !sim::has<sim::metadata::RandomVariableBitOffset>(source) &&
           selectedStorage(source);
  };
  auto collectSoftReferences = [&](Operation *expression) {
    SmallVector<SoftReference> references;
    std::function<WalkResult(Operation *)> collect;
    collect = [&](Operation *nested) -> WalkResult {
      if (isStateSelectedReference(nested)) {
        references.push_back({0, 0, {}, nested});
        // Address expressions are still direct references in a preference.
        // Walk the indices without recording the storage base again.
        for (Operation *path = nested; isStateSelectedReference(path);) {
          auto operands = getChildren(path);
          for (Operation *operand : ArrayRef(operands).drop_front())
            operand->walk<WalkOrder::PreOrder>(collect);
          path = operands.front();
        }
        return WalkResult::skip();
      }
      if (auto inputs = sim::get<sim::metadata::RandomGuardInputs>(nested)) {
        APInt mask = inputs.getValue().zextOrTrunc(assignmentWidth);
        while (!mask.isZero()) {
          unsigned offset = mask.countTrailingZeros();
          unsigned width = mask.lshr(offset).countTrailingOnes();
          references.push_back({offset, width, {}});
          mask.clearBits(offset, offset + width);
        }
        // The retained input inventory also carries direct non-rand symbol
        // references used by disable soft. Expanded body reads are marked
        // indirect separately below.
        return WalkResult::advance();
      }
      // Reads introduced by expanding a constraint function's body are
      // indirect references, not references written in the soft expression.
      if (sim::has<sim::metadata::RandomFunctionState>(nested))
        return WalkResult::skip();
      if (auto offset =
              sim::get<sim::metadata::RandomVariableBitOffset>(nested)) {
        auto type = queryNormalizedSemanticType(nested);
        auto width =
            succeeded(type) ? getRandomPropertyWidth(*type) : std::nullopt;
        if (width) {
          references.push_back({offset.getValue().getZExtValue(), *width, {}});
          return WalkResult::skip();
        }
      }
      if (auto variable = sim::get<sim::metadata::RandomVariable>(nested)) {
        uint64_t index = variable.getValue().getZExtValue();
        if (index < planned.size()) {
          uint64_t offset = propertyOffsets[index];
          references.push_back({offset, planned[index].width, {}});
          return WalkResult::skip();
        }
      }
      if (auto symbol =
              nested->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
        references.push_back({0, 0, symbol});
      return WalkResult::advance();
    };
    expression->walk<WalkOrder::PreOrder>(collect);
    return references;
  };
  llvm::DenseMap<std::pair<unsigned, unsigned>, Value> aliasObjects;
  if (!softDisables.empty())
    for (const AliasEquality &alias : aliasEqualities)
      aliasObjects[{alias.leftProperty, alias.rightProperty}] =
          alias.sameObject;
  llvm::DenseMap<std::pair<unsigned, unsigned>, Value> softAliasMatches;
  auto nonNullSoftAlias = [&](std::pair<unsigned, unsigned> key,
                              Value identity) -> Value {
    Value &same = softAliasMatches[key];
    if (!same) {
      Value nonNull = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne,
          planned[key.first].nestedObjectID, constant64(0));
      same = guardAnd(identity, nonNull);
    }
    return same;
  };
  auto aliasReferenceMatch = [&](const SoftReference &target,
                                 const SoftReference &reference) -> Value {
    if (target.symbol || reference.symbol || !target.width ||
        !reference.width || aliasObjects.empty() ||
        target.offset >= assignmentWidth || reference.offset >= assignmentWidth)
      return {};
    auto propertyAt = [&](uint64_t offset) -> unsigned {
      return llvm::upper_bound(propertyOffsets, offset) -
             propertyOffsets.begin() - 1;
    };
    unsigned targetProperty = propertyAt(target.offset);
    uint64_t targetBase = propertyOffsets[targetProperty];
    uint64_t targetEnd = target.offset + target.width - targetBase;
    // A disable target denotes one variable or a selected path within it.
    if (targetEnd > planned[targetProperty].width)
      return {};
    Value matches;
    uint64_t referenceEnd = reference.offset + reference.width;
    for (unsigned index = propertyAt(reference.offset);
         index < planned.size() && propertyOffsets[index] < referenceEnd;
         ++index) {
      uint64_t base = propertyOffsets[index];
      uint64_t begin = std::max(reference.offset, base) - base;
      uint64_t end = std::min(referenceEnd, base + planned[index].width) - base;
      if (target.offset - targetBase >= end || begin >= targetEnd)
        continue;
      std::pair<unsigned, unsigned> key = std::minmax(targetProperty, index);
      auto identity = aliasObjects.find(key);
      if (identity == aliasObjects.end())
        continue;
      Value same = nonNullSoftAlias(key, identity->second);
      matches = matches ? guardOr(matches, same) : same;
    }
    return matches;
  };
  llvm::DenseMap<Operation *, Value> softSelectionMasks;
  auto softReferenceMask =
      [&](const SoftReference &reference) -> FailureOr<Value> {
    if (!reference.selection)
      return constantAssignment(
          APInt::getBitsSet(assignmentWidth, reference.offset,
                            reference.offset + reference.width));
    if (Value known = softSelectionMasks.lookup(reference.selection))
      return known;
    auto selected = selectedStorageInputs(reference.selection);
    if (succeeded(selected))
      softSelectionMasks[reference.selection] = *selected;
    return selected;
  };
  auto dynamicSoftReferenceMatch =
      [&](const SoftReference &target,
          const SoftReference &reference) -> FailureOr<Value> {
    if (target.symbol || reference.symbol)
      return Value{};
    auto targetMask = softReferenceMask(target);
    auto referenceMask = softReferenceMask(reference);
    if (failed(targetMask) || failed(referenceMask))
      return failure();
    auto overlaps = [&](Value left, Value right) -> Value {
      Value bits = arith::AndIOp::create(builder, location, left, right);
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                   bits, zeroAssignment);
    };
    auto localMask = [&](Value bits, unsigned property) -> Value {
      if (unsigned offset = propertyOffsets[property])
        bits = arith::ShRUIOp::create(builder, location, bits,
                                      constantAssignment64(offset));
      return arith::AndIOp::create(
          builder, location, bits,
          constantAssignment(
              APInt::getLowBitsSet(assignmentWidth, planned[property].width)));
    };
    Value matches = overlaps(*targetMask, *referenceMask);
    for (const AliasEquality &alias : aliasEqualities) {
      unsigned left = alias.leftProperty, right = alias.rightProperty;
      Value targetLeftMask = localMask(*targetMask, left);
      Value referenceRightMask = localMask(*referenceMask, right);
      Value leftToRight = overlaps(targetLeftMask, referenceRightMask);
      Value targetRightMask = localMask(*targetMask, right);
      Value referenceLeftMask = localMask(*referenceMask, left);
      Value rightToLeft = overlaps(targetRightMask, referenceLeftMask);
      Value shared = guardOr(leftToRight, rightToLeft);
      matches = guardOr(
          matches,
          guardAnd(nonNullSoftAlias(std::minmax(left, right), alias.sameObject),
                   shared));
    }
    return matches;
  };
  llvm::DenseMap<Operation *, SmallVector<SoftReference>> softReferences;
  if (!softDisables.empty())
    for (auto [soft, order] : softDeclarationOrder)
      softReferences[soft] = collectSoftReferences(soft);
  // Pairs of selections that only an iteration of a foreach can compare.
  llvm::DenseMap<std::pair<Operation *, const SoftDisable *>,
                 SmallVector<std::pair<SoftReference, SoftReference>>>
      rowMatches;
  auto isInForeach = [](Operation *soft) {
    return static_cast<bool>(
        soft->getParentOfType<semantic::SVForeachConstraintOp>());
  };
  for (const SoftDisable &disable : softDisables) {
    // Whether it applies depends on the elements of the array.
    if (isInForeach(disable.source) && !softDeclarationOrder.empty()) {
      emitError(getSemanticLocation(disable.source))
          << "disable soft in a foreach constraint over a dynamic array, queue "
             "or associative array is not supported yet";
      return failure();
    }
    SmallVector<Operation *> targets = getChildren(disable.source);
    if (targets.size() != 1) {
      emitError(getSemanticLocation(disable.source))
          << "disable soft requires one variable target";
      return failure();
    }
    SmallVector<SoftReference> targetReferences;
    if (isStateSelectedReference(targets.front()))
      targetReferences.push_back({0, 0, {}, targets.front()});
    else
      targetReferences = collectSoftReferences(targets.front());
    if (targetReferences.size() != 1) {
      emitError(getSemanticLocation(disable.source))
          << "disable soft requires a direct variable or fixed storage "
             "selection";
      return failure();
    }
    const SoftReference &target = targetReferences.front();
    for (auto [soft, order] : softDeclarationOrder) {
      if (order >= disable.declarationOrder)
        continue;
      Value conditionalMatch;
      bool direct = false;
      SmallVector<std::pair<SoftReference, SoftReference>> inRow;
      for (const SoftReference &reference : softReferences[soft]) {
        if (reference.selection && isInForeach(soft) &&
            !hasRuntimeForeachConstraint) {
          inRow.push_back({target, reference});
          continue;
        }
        if (target.selection || reference.selection) {
          auto match = dynamicSoftReferenceMatch(target, reference);
          if (failed(match))
            return failure();
          if (*match)
            conditionalMatch =
                conditionalMatch ? guardOr(conditionalMatch, *match) : *match;
          continue;
        }
        bool overlaps = [&]() {
          if (target.symbol || reference.symbol)
            return target.symbol && target.symbol == reference.symbol;
          return target.offset < reference.offset + reference.width &&
                 reference.offset < target.offset + target.width;
        }();
        if (overlaps) {
          direct = true;
          break;
        }
        if (Value match = aliasReferenceMatch(target, reference))
          conditionalMatch =
              conditionalMatch ? guardOr(conditionalMatch, match) : match;
      }
      if (direct) {
        softDisablers[soft].push_back({&disable, {}});
      } else if (!inRow.empty()) {
        SoftDisabler disabler{&disable, conditionalMatch};
        disabler.matchesInRow = true;
        softDisablers[soft].push_back(disabler);
        rowMatches[{soft, &disable}] = std::move(inRow);
      } else if (conditionalMatch) {
        uint32_t capture = static_cast<uint32_t>(programCaptures.size());
        programCaptures.push_back(
            arith::ExtUIOp::create(builder, location, i64, conditionalMatch));
        SoftDisabler disabler{&disable, conditionalMatch};
        disabler.matchCapture = capture;
        softDisablers[soft].push_back(disabler);
      }
    }
  }

  auto emitSoftDisablers = [&](Operation *soft) -> LogicalResult {
    for (const SoftDisabler &disabler : softDisablers.lookup(soft)) {
      const SoftDisable *disable = disabler.declaration;
      if (disable->block == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1)
        emitLiteral(true);
      else
        instruction(TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, false,
                    disable->block);
      if (disabler.matchesInRow) {
        // Values of this iteration do not dominate what follows it.
        auto savedMasks = softSelectionMasks;
        auto savedAliases = softAliasMatches;
        Value matches = disabler.referenceMatch;
        for (auto &[target, reference] : rowMatches[{soft, disable}]) {
          auto match = dynamicSoftReferenceMatch(target, reference);
          if (failed(match))
            return failure();
          if (*match)
            matches = matches ? guardOr(matches, *match) : *match;
        }
        softSelectionMasks = std::move(savedMasks);
        softAliasMatches = std::move(savedAliases);
        uint32_t word;
        if (failed(captureRowValue(matches ? matches : guardConstant(false), 1,
                                   false, word)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      } else if (disabler.referenceMatch) {
        instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false,
                    disabler.matchCapture);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
      for (auto [guard, positive] : disable->guards) {
        if (failed(emitProgramExpression(guard)))
          return failure();
        if (!positive)
          instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
      instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
    }
    return success();
  };
  struct SizeConstraintUse {
    Operation *source;
    Operation *root;
    uint32_t block;
    APInt inputs;
    SmallVector<std::pair<Operation *, bool>> guards;
  };
  SmallVector<SizeConstraintUse> hardSizeUses, softSizeUses;
  SmallVector<std::pair<Operation *, uint32_t>> sizeItems;
  APInt allSizeBits = APInt::getZero(assignmentWidth);
  for (auto [index, property] : llvm::enumerate(planned))
    if (property.isContainerSize)
      allSizeBits |= propertyMasks[index];
  auto recordSizeUse = [&](SmallVectorImpl<SizeConstraintUse> &uses,
                           Operation *source, Operation *root, uint32_t block) {
    SizeConstraintUse use{source, root, block, priorityInputs(source), {}};
    for (Operation *child = source; child != root;) {
      Operation *parent = child->getParentOp();
      if (isa<semantic::SVConditionalConstraintOp,
              semantic::SVImplicationConstraintOp>(parent)) {
        auto branches = getChildren(parent);
        use.guards.push_back({branches.front(), child == branches[1]});
        use.inputs |= priorityInputs(branches.front());
      }
      child = parent;
    }
    if (!(use.inputs & allSizeBits).isZero())
      uses.push_back(std::move(use));
  };
  // Whether `expression` reads one of the variables in `size` whichever object
  // its state selects, as in arr[n].data.size().
  std::function<bool(Operation *, const APInt &)> alwaysReads =
      [&](Operation *expression, const APInt &size) {
        if ((priorityInputs(expression) & size).isZero())
          return false;
        SmallVector<Operation *> operands = getChildren(expression);
        auto reads = [&](Operation *operand) {
          return alwaysReads(operand, size);
        };
        if (auto conditional =
                dyn_cast<semantic::SVConditionalExpressionOp>(expression);
            conditional && operands.size() == 3 &&
            priorityInputs(operands.front()).isZero())
          return reads(operands[1]) && reads(operands[2]);
        return llvm::any_of(operands, reads) ||
               llvm::none_of(operands, [&](Operation *operand) {
                 return !(priorityInputs(operand) & size).isZero();
               });
      };
  // A part of a Boolean expression that must be true or false, as `positive`
  // says, for the expression to be so. With a guard, that is only the case
  // where the guard is `guardValue`.
  struct SizeOperand {
    Operation *expression;
    bool positive;
    Operation *guard = nullptr;
    bool guardValue = false;
  };
  // The parts of `expression` that read a variable in `size`, or none if it is
  // not an operator that one operand can decide. In !en || data.size() == 4 the
  // first operand guards the second one, as in en -> data.size() == 4.
  auto sizeOperands = [&](Operation *expression, bool positive,
                          const APInt &size) {
    SmallVector<SizeOperand, 2> parts;
    auto reads = [&](Operation *operand) {
      return !(priorityInputs(operand) & size).isZero();
    };
    SmallVector<Operation *> operands = getChildren(expression);
    if (isa<semantic::SVConversionExpressionOp>(expression) &&
        operands.size() == 1) {
      parts.push_back({operands.front(), positive});
    } else if (auto unary =
                   dyn_cast<semantic::SVUnaryExpressionOp>(expression)) {
      if (unary.getOperatorKind() == semantic::SVUnaryOperator::LogicalNot &&
          operands.size() == 1)
        parts.push_back({operands.front(), !positive});
    } else if (auto conditional =
                   dyn_cast<semantic::SVConditionalExpressionOp>(expression)) {
      if (operands.size() == 3 && conditional.getConditionCount() == 1 &&
          conditional.getConditionPatternFlags().size() == 1 &&
          conditional.getConditionPatternFlags().front() == 0 &&
          !sim::has<sim::metadata::RandomObjectIndexBit>(operands.front()) &&
          !reads(operands.front()))
        for (bool value : {true, false})
          if (Operation *branch = operands[value ? 1 : 2]; reads(branch))
            parts.push_back({branch, positive, operands.front(), value});
    } else if (auto binary =
                   dyn_cast<semantic::SVBinaryExpressionOp>(expression);
               binary && operands.size() == 2) {
      semantic::SVBinaryOperator kind = binary.getOperatorKind();
      bool implication = kind == semantic::SVBinaryOperator::LogicalImplication;
      bool conjunction = kind == semantic::SVBinaryOperator::LogicalAnd;
      if (!implication && !conjunction &&
          kind != semantic::SVBinaryOperator::LogicalOr)
        return parts;
      bool alternatives = positive != conjunction;
      for (unsigned index : {0, 1}) {
        if (!reads(operands[index]))
          continue;
        SizeOperand part{operands[index],
                         positive != (implication && index == 0)};
        if (alternatives && !reads(operands[1 - index])) {
          part.guard = operands[1 - index];
          part.guardValue = conjunction || (implication && index == 1);
        }
        parts.push_back(part);
      }
    }
    return parts;
  };
  // Whether `expression`, which must be true or false, restricts a variable in
  // `size` whatever the operands without one are worth.
  std::function<bool(Operation *, bool, const APInt &)> alwaysRestricts =
      [&](Operation *expression, bool positive, const APInt &size) {
        SmallVector<SizeOperand, 2> parts =
            sizeOperands(expression, positive, size);
        if (parts.empty())
          return alwaysReads(expression, size);
        auto restricts = [&](const SizeOperand &part) {
          return alwaysRestricts(part.expression, part.positive, size);
        };
        // Only a conditional expression has two guarded parts.
        if (parts.front().guard)
          return parts.size() == 2 && llvm::all_of(parts, restricts);
        return llvm::any_of(parts, restricts);
      };
  // Whether the hard constraint `source` does.
  auto alwaysRestrictsHard = [&](Operation *source, const APInt &size) {
    SmallVector<Operation *> operands = getChildren(source);
    return operands.size() == 1
               ? alwaysRestricts(operands.front(), /*positive=*/true, size)
               : alwaysReads(source, size);
  };
  // Whether a hard constraint in `item` that applies whatever its guards are
  // worth reads one of the variables in `size`.
  std::function<bool(Operation *, const APInt &)> alwaysConstrains =
      [&](Operation *item, const APInt &size) {
        if (auto expression =
                dyn_cast<semantic::SVExpressionConstraintOp>(item))
          return !expression.getIsSoft() && alwaysRestrictsHard(item, size);
        SmallVector<Operation *> operands = getChildren(item);
        auto constrains = [&](Operation *operand) {
          return alwaysConstrains(operand, size);
        };
        if (isa<semantic::SVConstraintListOp>(item))
          return llvm::any_of(operands, constrains);
        if (isa<semantic::SVConditionalConstraintOp,
                semantic::SVImplicationConstraintOp>(item))
          return !(priorityInputs(operands.front()) & size).isZero()
                     ? llvm::any_of(llvm::drop_begin(operands), constrains)
                     : operands.size() == 3 &&
                           llvm::all_of(llvm::drop_begin(operands), constrains);
        return !(priorityInputs(item) & size).isZero();
      };
  // Whether one of the enabled constraint blocks constrains the size in
  // `size` under every guard. A size that no enabled block mentions is not a
  // random variable of the call.
  auto alwaysResizes = [&](const APInt &size) {
    llvm::SmallDenseMap<uint32_t, bool> blocks;
    for (const auto *uses : {&hardSizeUses, &softSizeUses})
      for (const SizeConstraintUse &use : *uses)
        if (!(use.inputs & size).isZero())
          blocks.try_emplace(use.block, false);
    for (auto [item, block] : sizeItems)
      if (auto found = blocks.find(block);
          found != blocks.end() && !found->second)
        found->second = alwaysConstrains(item, size);
    return blocks.lookup(TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1) ||
           llvm::all_of(blocks, [](auto entry) { return entry.second; });
  };
  if (constraintTemplate) {
    for (auto [index, root] : llvm::enumerate(children)) {
      if (!isReceiverChild(index) && isa<semantic::SVConstraintListOp>(root)) {
        emitError(getSemanticLocation(root))
            << "randomize call mixes a reusable template with cloned "
               "constraints";
        return failure();
      }
    }
    for (Operation &templateOperation : constraintTemplate.getBody().front()) {
      if (auto hard =
              dyn_cast<sim::SimRandomHardConstraintOp>(templateOperation)) {
        if (failed(emitTemplateValue(hard.getPredicate())))
          return failure();
        instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false, hard.getBlock());
        emittedHard = true;
      } else if (auto soft = dyn_cast<sim::SimRandomSoftConstraintOp>(
                     templateOperation)) {
        if (failed(emitTemplateValue(soft.getPredicate())))
          return failure();
        instruction(TALOS_RT_RANDOM_END_SOFT_V1, 1, false, soft.getBlock(),
                    soft.getPriority());
        emittedSoft = true;
      }
    }
  }
  Value creationValid = guardConstant(true);
  for (auto [index, root] : llvm::enumerate(children)) {
    if (isReceiverChild(index))
      continue;
    uint32_t constraintBlock = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
    if (auto block = sim::get<sim::metadata::RandomConstraintBlock>(root)) {
      APInt value = block.getValue();
      if (value.isNegative() || value.getActiveBits() > 64 ||
          value.getZExtValue() >= constraintCount) {
        emitError(getSemanticLocation(root))
            << "random constraint block index is malformed";
        return failure();
      }
      constraintBlock = static_cast<uint32_t>(value.getZExtValue());
    }
    SmallVector<Operation *> items = isa<semantic::SVConstraintListOp>(root)
                                         ? getChildren(root)
                                         : SmallVector<Operation *>{root};
    for (Operation *item : items) {
      if (failed(rejectInvalidReads(item, constraintBlock)))
        return failure();
      creationBlock = constraintBlock;
      FailureOr<Value> valid = constraintCreationValid(item);
      if (failed(valid))
        return failure();
      if (!matchPattern(*valid, m_One())) {
        Value enabled = isBlockEnabled(constraintBlock);
        creationValid =
            guardAnd(creationValid, guardOr(guardNot(enabled), *valid));
      }
      // The errors of a stage only count where its functions are called.
      if (hasFunctionPriority && !matchPattern(*valid, m_One())) {
        creationChecks.push_back({*valid, constraintBlock});
        uint32_t capture = static_cast<uint32_t>(programCaptures.size());
        programCaptures.push_back(
            arith::ExtUIOp::create(builder, location, i64, *valid));
        instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false, capture);
        instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false, constraintBlock);
        if (hasNativeFunctionStages) {
          auto arguments = liveFunctionArguments(item);
          if (failed(arguments) ||
              failed(recordPriorityInputs(priorityInputs(item),
                                          priorityArguments(item), item,
                                          *arguments)))
            return failure();
        } else if (failed(
                       recordPriorityInputs(APInt::getZero(assignmentWidth),
                                            APInt::getZero(assignmentWidth))))
          return failure();
        emittedHard = true;
      }
      bool hasHard = false;
      SmallVector<Operation *> hardConstraints;
      SmallVector<semantic::SVExpressionConstraintOp> softConstraints;
      item->walk([&](Operation *nested) {
        if (auto expression =
                dyn_cast<semantic::SVExpressionConstraintOp>(nested)) {
          if (expression.getIsSoft()) {
            softConstraints.push_back(expression);
            auto operands = getChildren(nested);
            if (operands.size() == 1 && arithmeticValidity(operands.front())) {
              hasHard = true;
              hardConstraints.push_back(nested);
            }
          } else {
            hasHard = true;
            hardConstraints.push_back(nested);
          }
        } else if (isa<semantic::SVUniquenessConstraintOp>(nested)) {
          hasHard = true;
          hardConstraints.push_back(nested);
        } else if (isa<semantic::SVImplicationConstraintOp,
                       semantic::SVConditionalConstraintOp>(nested)) {
          auto operands = getChildren(nested);
          if (!operands.empty() && arithmeticValidity(operands.front())) {
            hasHard = true;
            hardConstraints.push_back(nested);
          }
        } else if (isa<semantic::SVForeachConstraintOp>(nested)) {
          // An iteration that is an error fails also with soft constraints
          // only (18.5.12).
          hasHard |= !hasRuntimeForeachConstraint;
        }
      });
      if (!allSizeBits.isZero()) {
        sizeItems.push_back({item, constraintBlock});
        for (Operation *hard : hardConstraints) {
          if (auto expression =
                  dyn_cast<semantic::SVExpressionConstraintOp>(hard);
              expression && expression.getIsSoft())
            continue;
          recordSizeUse(hardSizeUses, hard, item, constraintBlock);
        }
        for (semantic::SVExpressionConstraintOp soft : softConstraints)
          recordSizeUse(softSizeUses, soft, item, constraintBlock);
      }
      if (hasHard) {
        // Preserve each atomic source constraint inside a conditional set.
        // Its inherited guards remain in the emitted predicate and input mask.
        if (!hasFunctionPriority)
          hardConstraints = {item};
        for (Operation *hard : hardConstraints) {
          priorityHardTarget = hasFunctionPriority ? hard : nullptr;
          activeProgramConstraintBlock = constraintBlock;
          if (failed(emitProgramConstraint(item, /*softTarget=*/nullptr)))
            return failure();
          instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false, constraintBlock);
          if (failed(recordPriorityInputs(priorityInputs(hard),
                                          priorityArguments(hard), hard)))
            return failure();
        }
        priorityHardTarget = nullptr;
        emittedHard = true;
      }
      for (semantic::SVExpressionConstraintOp soft : softConstraints) {
        bool containsDist = false;
        soft->walk([&](semantic::SVDistExpressionOp) { containsDist = true; });
        if (containsDist && !rawDistWeights) {
          emitError(getSemanticLocation(soft))
              << "soft dist constraints are not executable yet";
          return failure();
        }
        activeProgramConstraintBlock = constraintBlock;
        if (isInForeach(soft) && !hasRuntimeForeachConstraint) {
          if (failed(emitForeachSoftRows(item, soft, constraintBlock, [&] {
                return emitSoftDisablers(soft);
              })))
            return failure();
          emittedSoft = true;
          continue;
        }
        activeSoftDistSource = soft;
        if (failed(emitProgramConstraint(item, soft)) ||
            failed(emitSoftDisablers(soft)))
          return failure();
        instruction(TALOS_RT_RANDOM_END_SOFT_V1, 1, false, constraintBlock,
                    softPriorities.lookup(soft));
        APInt inputs = priorityInputs(soft);
        APInt arguments = priorityArguments(soft);
        Value extraReferences = constantAssignment64(0);
        Value extraArguments = constantAssignment64(0);
        for (const SoftDisabler &disabler : softDisablers.lookup(soft)) {
          inputs |= priorityInputs(disabler.declaration->source);
          arguments |= priorityArguments(disabler.declaration->source);
          auto live = livePriorityInventory(disabler.declaration->source);
          if (failed(live))
            return failure();
          live = applyPriorityGuards(disabler.declaration->source, *live, true);
          if (failed(live))
            return failure();
          extraReferences = unionGuardInputs(extraReferences, live->references);
          extraArguments = unionGuardInputs(extraArguments, live->arguments);
        }
        if (failed(recordPriorityInputs(std::move(inputs), std::move(arguments),
                                        soft, Value{}, extraReferences,
                                        extraArguments)))
          return failure();
        emittedSoft = true;
        activeSoftDistSource = nullptr;
      }
    }
  }
  // One test for all constraints together. The solver takes it as one more.
  if (!matchPattern(creationValid, m_One())) {
    if (failed(reportSymbolErrors(creationValid)))
      return failure();
    if (!hasFunctionPriority) {
      creationChecks.push_back(
          {creationValid, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1});
      uint32_t capture = static_cast<uint32_t>(programCaptures.size());
      programCaptures.push_back(
          arith::ExtUIOp::create(builder, location, i64, creationValid));
      instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false, capture);
      instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false,
                  TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
      emittedHard = true;
    }
  }
  for (auto [index, property] : llvm::enumerate(planned)) {
    if (!property.isContainerSize ||
        (llvm::none_of(softSizeUses,
                       [&, &index = index](const SizeConstraintUse &use) {
                         return !(use.inputs & propertyMasks[index]).isZero();
                       }) &&
         alwaysResizes(propertyMasks[index])))
      continue;
    discardAwareSizes.insert(index);
    // A candidate can resize this container if a hard size constraint
    // participates, which one under a false guard does not, or if an applicable
    // soft size constraint is true. If an applicable soft constraint was
    // discarded for inconsistency, no legal candidate can make it true: the
    // solver retains every feasible preference in priority order. The otherwise
    // free size remains the live size (18.4 and 18.5.13,
    // lrm-2023.txt:34421–34426,35919–35933).
    uint32_t currentSizeCapture = programCaptures.size();
    Value currentSize =
        arith::ExtUIOp::create(builder, location, i64, property.currentValue);
    programCaptures.push_back(currentSize);
    instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, property.width, false,
                propertyOffsets[index]);
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, property.width, false,
                currentSizeCapture);
    instruction(TALOS_RT_RANDOM_EQ_V1, property.width);
    APInt references = propertyMasks[index];
    APInt arguments = APInt::getZero(assignmentWidth);
    // Push whether `expression`, which must be true or false, restricts a
    // variable in `size`.
    std::function<LogicalResult(Operation *, bool, const APInt &)>
        emitRestricts = [&](Operation *expression, bool positive,
                            const APInt &size) -> LogicalResult {
      if (alwaysRestricts(expression, positive, size)) {
        emitLiteral(true);
        return success();
      }
      SmallVector<SizeOperand, 2> parts =
          sizeOperands(expression, positive, size);
      if (!parts.empty()) {
        emitLiteral(false);
        for (const SizeOperand &part : parts) {
          if (failed(emitRestricts(part.expression, part.positive, size)))
            return failure();
          if (part.guard) {
            if (failed(emitProgramExpression(part.guard)))
              return failure();
            if (!part.guardValue)
              instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
            instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
          }
          instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
        }
        return success();
      }
      auto live = safeConstraintValue(expression);
      if (failed(live))
        return failure();
      Value sizeBits = constantAssignment(size);
      Value inputs =
          arith::AndIOp::create(builder, location, live->inputs, sizeBits);
      Value zero = constantAssignment64(0);
      Value reads = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, inputs, zero);
      uint32_t capture = programCaptures.size();
      programCaptures.push_back(
          arith::ExtUIOp::create(builder, location, i64, reads));
      instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false, capture);
      return success();
    };
    auto emitResizePredicate = [&, &index = index](const SizeConstraintUse &use,
                                                   bool soft) -> LogicalResult {
      if ((use.inputs & propertyMasks[index]).isZero())
        return success();
      auto readsSize = [&](std::pair<Operation *, bool> guard) {
        return !(priorityInputs(guard.first) & propertyMasks[index]).isZero();
      };
      bool sizeInGuard = llvm::any_of(use.guards, readsSize);
      auto operands = getChildren(use.source);
      // Only a guard reads the size, as in data.size() != 4 -> !en, which
      // restricts it where the guarded constraint does not hold.
      bool onlyGuardReads =
          !soft && llvm::none_of(operands, [&](Operation *operand) {
            return !(priorityInputs(operand) & propertyMasks[index]).isZero();
          });
      if (soft) {
        if (operands.size() != 1 ||
            isa<semantic::SVDistExpressionOp>(operands.front()))
          return emitError(getSemanticLocation(use.source))
                 << "soft container size requires a Boolean preference";
        // A soft predicate depending on size through its guard can be
        // satisfied by choosing that guard's false branch.
        LogicalResult emitted =
            sizeInGuard ? emitProgramConstraint(use.root, use.source)
                        : emitProgramExpression(operands.front());
        if (failed(emitted))
          return failure();
        for (const SoftDisabler &disabler : softDisablers.lookup(use.source)) {
          references |= priorityInputs(disabler.declaration->source);
          arguments |= priorityArguments(disabler.declaration->source);
        }
        emitLiteral(false);
        if (failed(emitSoftDisablers(use.source)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      } else if (onlyGuardReads) {
        bool plain = operands.size() == 1 &&
                     !isa<semantic::SVDistExpressionOp>(operands.front());
        for (Operation *item = use.source; plain && item != use.root;) {
          item = item->getParentOp();
          plain = isa<semantic::SVConstraintListOp,
                      semantic::SVConditionalConstraintOp,
                      semantic::SVImplicationConstraintOp>(item);
        }
        if (plain) {
          if (failed(emitProgramExpression(operands.front())))
            return failure();
          instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
        } else {
          emitLiteral(true);
        }
      } else if (operands.size() == 1 &&
                 !alwaysRestrictsHard(use.source, propertyMasks[index])) {
        if (failed(emitRestricts(operands.front(), /*positive=*/true,
                                 propertyMasks[index])))
          return failure();
      } else {
        emitLiteral(true);
      }
      if (use.block != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1) {
        instruction(TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, false,
                    use.block);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
      references |= priorityInputs(use.source);
      arguments |= priorityArguments(use.source);
      for (auto [guard, positive] : llvm::reverse(use.guards)) {
        references |= priorityInputs(guard);
        arguments |= priorityArguments(guard);
        // The full soft predicate already incorporated its guards above.
        if (soft && sizeInGuard)
          continue;
        // A hard guard that reads the size restricts it too, as a size can make
        // the guard false.
        if (!(priorityInputs(guard) & propertyMasks[index]).isZero()) {
          if (onlyGuardReads && llvm::count_if(use.guards, readsSize) == 1) {
            if (failed(emitRestricts(guard, /*positive=*/!positive,
                                     propertyMasks[index])))
              return failure();
            instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
          }
          continue;
        }
        if (failed(emitProgramExpression(guard)))
          return failure();
        if (!positive)
          instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
      instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
      return success();
    };
    for (const SizeConstraintUse &use : hardSizeUses)
      if (failed(emitResizePredicate(use, false)))
        return failure();
    for (const SizeConstraintUse &use : softSizeUses)
      if (failed(emitResizePredicate(use, true)))
        return failure();
    instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
    if (failed(
            recordPriorityInputs(std::move(references), std::move(arguments))))
      return failure();
    emittedHard = true;
  }
  if (hasFunctionPriority)
    for (const SoftDisable &disable : softDisables) {
      APInt arguments = priorityArguments(disable.source);
      if (arguments.isZero())
        continue;
      // A disable has no predicate of its own, but function calls in its
      // guards still order variables in this block. Give those edges a
      // neutral source row rather than borrowing an affected soft row.
      emitLiteral(true);
      instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false, disable.block);
      if (failed(recordPriorityInputs(priorityInputs(disable.source),
                                      std::move(arguments), disable.source)))
        return failure();
      emittedHard = true;
    }
  llvm::DenseMap<std::tuple<Operation *, unsigned, unsigned, unsigned>,
                 unsigned>
      conditionalOrderIds;
  auto orderGroupKey = [&](const SolveBeforeEdge &edge) {
    const auto &paths = priorityPaths.find(edge.source)->second;
    return std::make_tuple(edge.source, paths[edge.beforePath].context,
                           paths[edge.afterPath].context,
                           edge.projectArguments ? edge.beforePath : UINT_MAX);
  };
  for (const SolveBeforeEdge &edge : solveBeforeEdges) {
    if (!hasConditionalPaths(edge))
      continue;
    const auto &paths = priorityPaths.find(edge.source)->second;
    unsigned before = paths[edge.beforePath].context;
    unsigned after = paths[edge.afterPath].context;
    auto [found, inserted] = conditionalOrderIds.try_emplace(
        orderGroupKey(edge), conditionalOrderGroups.size());
    if (inserted)
      conditionalOrderGroups.push_back(
          {edge.source, before, after, edge.beforeMask,
           edge.beforeMask | edge.afterMask,
           edge.projectArguments ? paths[edge.beforePath].call : 0});
    else {
      auto &group = conditionalOrderGroups[found->second];
      group.before |= edge.beforeMask;
      group.references |= edge.beforeMask | edge.afterMask;
    }
  }
  for (ConditionalOrderGroup &group : conditionalOrderGroups) {
    auto before = contextEnabled(group.beforeContext);
    auto after = contextEnabled(group.afterContext);
    if (failed(before) || failed(after))
      return failure();
    Value enabled = guardAnd(*before, *after);
    auto live = applyPriorityGuards(
        group.source, LivePriorityInput{constantAssignment(group.references),
                                        constantAssignment(group.before)});
    if (failed(live))
      return failure();
    if (group.argumentCall) {
      auto arguments = liveCallArguments(group.source, group.argumentCall);
      if (failed(arguments))
        return failure();
      // Only this call's currently selected actuals can consume a target.
      // Other calls retain their owned dependencies. Restrict after applying
      // inherited guards so their extra references cannot restore the bits.
      Value blocked = arith::AndIOp::create(
          builder, location, *arguments,
          constantAssignment(group.references & ~group.before));
      Value keep = arith::XOrIOp::create(
          builder, location, blocked,
          constantAssignment(APInt::getAllOnes(assignmentWidth)));
      live->references =
          arith::AndIOp::create(builder, location, live->references, keep);
      live->arguments =
          arith::AndIOp::create(builder, location, live->arguments, keep);
    }
    live->references = selectGuardInputs(enabled, live->references);
    live->arguments = selectGuardInputs(enabled, live->arguments);
    emitLiteral(true);
    uint32_t block = priorityGuardInventories.find(group.source)->second.block;
    instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false, block);
    uint32_t capture = programCaptures.size() + 1;
    programCaptures.push_back(live->references);
    programCaptures.push_back(live->arguments);
    priorityInputRecords.push_back(
        {static_cast<uint32_t>(programInstructions.size() - 1),
         priorityInputs(group.source), priorityArguments(group.source),
         capture});
    if (programInstructions.size() > (UINT32_MAX >> 1)) {
      emitError(location) << "constraint function branch source index exceeds "
                             "its 31-bit encoding";
      return failure();
    }
    group.origin = programInstructions.size();
    hasDynamicGuardInputs = true;
    emittedHard = true;
  }
  for (SolveBeforeEdge &edge : solveBeforeEdges)
    if (hasConditionalPaths(edge)) {
      auto key = orderGroupKey(edge);
      edge.origin =
          conditionalOrderGroups[conditionalOrderIds.lookup(key)].origin;
    }
  for (const RealPropertyLeaf &leaf : realPropertyLeaves) {
    instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, leaf.width, false,
                leaf.offset);
    instruction(TALOS_RT_RANDOM_REAL_RANK_VALID_V1, 1);
    instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
    if (failed(
            recordPriorityInputs(APInt::getBitsSet(assignmentWidth, leaf.offset,
                                                   leaf.offset + leaf.width),
                                 APInt::getZero(assignmentWidth))))
      return failure();
    emittedHard = true;
  }
  // A random argument is solved first through every path to the same
  // field (18.5.8, 18.5.11). The static inventory bounds the live masks,
  // so extend both. Transfer only the selected bit positions, and only
  // from the original mask: every pair already has an identity test.
  llvm::SmallDenseSet<unsigned> splitAliases;
  if (hasFunctionPriority && !aliasEqualities.empty()) {
    auto includeAliases = [&](APInt &bits, Value live = {}) {
      APInt original = bits;
      Value expanded = live;
      auto transfer = [&](unsigned from, unsigned to, Value active) {
        APInt source = original & propertyMasks[from];
        if (source.isZero())
          return;
        unsigned offset = propertyOffsets[from];
        unsigned target = propertyOffsets[to];
        bits |= source.lshr(offset).shl(target);
        if (!live)
          return;
        Value sourceMask = constantAssignment(source);
        Value part = arith::AndIOp::create(builder, location, live, sourceMask);
        if (offset < target) {
          Value shift = constantAssignment64(target - offset);
          part = arith::ShLIOp::create(builder, location, part, shift);
        } else {
          Value shift = constantAssignment64(offset - target);
          part = arith::ShRUIOp::create(builder, location, part, shift);
        }
        Value gated = selectGuardInputs(active, part);
        expanded = unionGuardInputs(expanded, gated);
      };
      for (const AliasEquality &alias : aliasEqualities) {
        transfer(alias.leftProperty, alias.rightProperty, alias.active);
        transfer(alias.rightProperty, alias.leftProperty, alias.active);
      }
      return expanded;
    };
    for (auto &record : priorityInputRecords) {
      if (record.arguments.isZero())
        continue;
      // An equality spanning two stages would be deferred to the
      // later stage. Split it wherever calls can select only part of
      // the argument, including selections decided at run time.
      for (const AliasEquality &alias : aliasEqualities) {
        for (unsigned index : {alias.leftProperty, alias.rightProperty}) {
          APInt selected = record.arguments & propertyMasks[index];
          if (!selected.isZero() &&
              (record.maskCapture || selected != propertyMasks[index])) {
            splitAliases.insert(alias.leftProperty);
            splitAliases.insert(alias.rightProperty);
          }
        }
      }
      Value references = record.maskCapture
                             ? programCaptures[record.maskCapture - 1]
                             : constantAssignment(record.references);
      Value arguments = record.maskCapture
                            ? programCaptures[record.maskCapture]
                            : constantAssignment(record.arguments);
      Value expanded = includeAliases(record.arguments, arguments);
      if (expanded == arguments)
        continue;
      record.references |= record.arguments;
      // Guarded calls already own a pair. The wide decoder infers capture
      // widths from uses, so replacing the pair must not orphan either slot.
      if (!record.maskCapture) {
        record.maskCapture = programCaptures.size() + 1;
        programCaptures.resize(programCaptures.size() + 2);
        hasDynamicGuardInputs = true;
      }
      programCaptures[record.maskCapture - 1] =
          unionGuardInputs(references, expanded);
      programCaptures[record.maskCapture] = expanded;
    }
    for (auto &edge : solveBeforeEdges) {
      if (!edge.functionPriority)
        continue;
      includeAliases(edge.beforeMask);
      if (!(edge.beforeMask & edge.afterMask).isZero())
        return emitError(location)
               << "constraint function orders a field before itself if two "
                  "handles name the same object";
    }
  }
  // A statically distinct path can reach the same active random object. The
  // flattened solver gives each occurrence its own bit slice, so identify the
  // owner at runtime and make corresponding fields equal exactly when both
  // paths are active aliases. This preserves the one-variable-per-object rule
  // from IEEE 1800 while leaving non-aliased paths independent.
  for (const AliasEquality &alias : aliasEqualities) {
    uint32_t capture = static_cast<uint32_t>(programCaptures.size());
    programCaptures.push_back(
        arith::ExtUIOp::create(builder, location, i64, alias.active));
    unsigned width = splitAliases.contains(alias.leftProperty) ||
                             splitAliases.contains(alias.rightProperty)
                         ? 1
                         : alias.width;
    // An inactive alias cannot couple two independent packed draws.
    // All rows of a split equality use the same pair of live masks.
    uint32_t aliasMasks = 0;
    if (width < alias.width) {
      aliasMasks = programCaptures.size() + 1;
      Value both = constantAssignment(propertyMasks[alias.leftProperty] |
                                      propertyMasks[alias.rightProperty]);
      programCaptures.push_back(selectGuardInputs(alias.active, both));
      programCaptures.push_back(zeroAssignment);
      hasDynamicGuardInputs = true;
    }
    for (unsigned bit = 0; bit < alias.width; bit += width) {
      instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false, capture);
      instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, width, false,
                  alias.leftOffset + bit);
      instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, width, false,
                  alias.rightOffset + bit);
      instruction(TALOS_RT_RANDOM_EQ_V1, 1);
      instruction(TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1);
      instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false,
                  TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
      if (hasFunctionPriority) {
        APInt field = APInt::getLowBitsSet(assignmentWidth, width);
        APInt references = field.shl(alias.leftOffset + bit) |
                           field.shl(alias.rightOffset + bit);
        if (failed(recordPriorityInputs(references,
                                        APInt::getZero(assignmentWidth))))
          return failure();
        priorityInputRecords.back().maskCapture = aliasMasks;
      }
    }
    emittedHard = true;
  }
  if (!emittedHard) {
    emitLiteral(true);
    instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false,
                TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
    if (failed(recordPriorityInputs(APInt::getZero(assignmentWidth),
                                    APInt::getZero(assignmentWidth))))
      return failure();
  }
  if (!rawDistWeights && !distPlans.empty() && hasSolveBefore) {
    emitError(location)
        << "dist combined with solve before is not executable yet";
    return failure();
  }
  for (auto [index, plan] : llvm::enumerate(distPlans))
    for (const DistPlan &other : ArrayRef(distPlans).drop_front(index + 1))
      if (!rawDistWeights &&
          plan.target.offset < other.target.offset + other.target.width &&
          other.target.offset < plan.target.offset + plan.target.width) {
        emitError(getSemanticLocation(other.source))
            << "multiple active dist constraints over overlapping values are "
               "not executable yet";
        return failure();
      }
  // A distribution record names its soft priority in a 16-bit field.
  for (const DistPlan &plan : distPlans)
    if (rawDistWeights && plan.softSource &&
        softPriorities.lookup(plan.softSource) >= UINT16_MAX) {
      emitError(getSemanticLocation(plan.source))
          << "soft dist priority exceeds the 16-bit distribution record field";
      return failure();
    }
  if (rawDistWeights && !distPlans.empty() && hasFunctionPriority) {
    emitError(location)
        << "dist across independent constraint function priority stages is "
           "not executable yet";
    return failure();
  }
  if (rawDistWeights) {
    // IEEE 1800-2023 18.5.9: overlapping ordering endpoints are solved
    // together, and only classes containing a before endpoint are ranked
    // ahead of others. Every other bit shares the final layer with unordered
    // variables, for any subset of mode-enabled edges.
    struct OrderClass {
      APInt bits;
      bool ranked;
    };
    SmallVector<OrderClass> orderClasses;
    auto addOrderClass = [&](APInt bits, bool ranked) {
      for (size_t index = 0; index != orderClasses.size();) {
        if (!orderClasses[index].bits.intersects(bits)) {
          ++index;
          continue;
        }
        bits |= orderClasses[index].bits;
        ranked |= orderClasses[index].ranked;
        orderClasses.erase(orderClasses.begin() + index);
      }
      orderClasses.push_back({std::move(bits), ranked});
    };
    for (const SolveBeforeEdge &edge : solveBeforeEdges) {
      addOrderClass(edge.beforeMask, true);
      addOrderClass(edge.afterMask, false);
    }
    APInt rankedBits = APInt::getZero(assignmentWidth);
    for (const OrderClass &orderClass : orderClasses)
      if (orderClass.ranked)
        rankedBits |= orderClass.bits;
    auto distributionTarget = [&](const DistPlan &plan) -> APInt {
      return plan.target.exported
                 ? priorityInputs(plan.target.value)
                 : APInt::getBitsSet(assignmentWidth, plan.target.offset,
                                     plan.target.offset + plan.target.width);
    };
    APInt weightedBits = APInt::getZero(assignmentWidth);
    for (const DistPlan &plan : distPlans)
      weightedBits |= distributionTarget(plan);
    const APInt unweightedCompanions = ~weightedBits;
    for (auto [group, plan] : llvm::enumerate(distPlans)) {
      APInt target = distributionTarget(plan);
      if (plan.target.exported)
        for (auto [index, property] : llvm::enumerate(planned))
          if (property.isRandC && !(target & propertyMasks[index]).isZero()) {
            emitError(getSemanticLocation(plan.source))
                << "dist cannot weight a randc property";
            return failure();
          }
      // Removing a mode-controlled edge must not split the distributed field
      // into independently normalized pieces.
      if (target.intersects(rankedBits))
        for (const SolveBeforeEdge &edge : solveBeforeEdges)
          for (const APInt *endpoint : {&edge.beforeMask, &edge.afterMask}) {
            APInt overlap = *endpoint & target;
            if (!overlap.isZero() && overlap != target) {
              emitError(getSemanticLocation(plan.source))
                  << "dist target split by selected solve before paths "
                     "requires a conditional weight measure across those "
                     "paths";
              return failure();
            }
          }
      APInt predecessors = target;
      for (;;) {
        APInt previous = predecessors;
        for (const SolveBeforeEdge &edge : solveBeforeEdges)
          if ((edge.constraintBlock == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
               edge.constraintBlock == plan.constraintBlock) &&
              !(edge.afterMask & predecessors).isZero())
            predecessors |= edge.beforeMask;
        if (predecessors == previous)
          break;
      }
      predecessors &= ~target;
      // A guard or weight may depend on an unweighted companion variable
      // in the same layer. Its marginal and the conditional distribution
      // are sampled separately (lrm-2023.txt:34794–34809,35075–35082,
      // 35304–35310).
      APInt conditioning = predecessors;
      if (!target.intersects(rankedBits))
        conditioning |= unweightedCompanions;
      for (const DistRangePlan &range : plan.ranges)
        if (auto bound = expressionBounds.find(range.lower);
            (range.intervalFlags & TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL) &&
            bound != expressionBounds.end())
          for (Operation *endpoint :
               {bound->second.interval.first, bound->second.interval.last})
            if (!(priorityInputs(endpoint) & ~conditioning).isZero()) {
              emitError(getSemanticLocation(endpoint))
                  << "dist bound reads a distributed variable or a variable "
                     "ordered outside the target's solve layer";
              return failure();
            }
      for (const DistRangePlan &range : plan.ranges)
        if (range.weightCapture < expressionWeightSources.size() &&
            expressionWeightSources[range.weightCapture] &&
            !(priorityInputs(expressionWeightSources[range.weightCapture]) &
              ~(conditioning | target))
                 .isZero()) {
          emitError(
              getSemanticLocation(expressionWeightSources[range.weightCapture]))
              << "dist weight reads a variable weighted by another "
                 "distribution or ordered outside the target's solve layer";
          return failure();
        }
      auto emitGuard = [&](Operation *guard, bool positive) -> LogicalResult {
        if (!(priorityInputs(guard) & ~conditioning).isZero()) {
          emitError(getSemanticLocation(guard))
              << "dist activation reads a distributed variable or a variable "
                 "ordered outside the target's solve layer";
          return failure();
        }
        if (failed(emitProgramExpression(guard)))
          return failure();
        if (!positive)
          instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        return success();
      };
      emitLiteral(true);
      for (Operation *child = plan.source, *parent = child->getParentOp();
           parent; child = parent, parent = parent->getParentOp()) {
        if (!isa<semantic::SVImplicationConstraintOp,
                 semantic::SVConditionalConstraintOp>(parent))
          continue;
        SmallVector<Operation *> branches = getChildren(parent);
        if (isa<semantic::SVImplicationConstraintOp>(parent)) {
          if (failed(emitGuard(branches.front(), true)))
            return failure();
        } else if (isa<semantic::SVConditionalConstraintOp>(parent)) {
          if (failed(emitGuard(branches.front(), child == branches[1])))
            return failure();
        }
      }
      if (plan.softSource)
        for (const SoftDisabler &disabler :
             softDisablers.lookup(plan.softSource)) {
          const SoftDisable *disable = disabler.declaration;
          if (disable->block == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1)
            emitLiteral(true);
          else
            instruction(TALOS_RT_RANDOM_PUSH_CONSTRAINT_ENABLED_V1, 1, false,
                        disable->block);
          if (disabler.referenceMatch) {
            instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false,
                        disabler.matchCapture);
            instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
          }
          for (auto [guard, positive] : disable->guards)
            if (failed(emitGuard(guard, positive)))
              return failure();
          instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
          instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        }
      instruction(TALOS_RT_RANDOM_END_DIST_GUARD_V1, 1, false, group);
      if (plan.target.exported) {
        if (failed(emitProgramExpression(plan.target.value)))
          return failure();
        instruction(TALOS_RT_RANDOM_CAST_V1, plan.target.width,
                    plan.target.isSigned);
        for (unsigned bit = 0; bit != plan.target.width; ++bit)
          instruction(TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1, plan.target.width,
                      false, group, bit);
      }
    }
    for (uint32_t capture = 0; capture < programCaptures.size(); ++capture) {
      if (expressionBounds.contains(capture)) {
        if (failed(emitBoundValue(capture)))
          return failure();
        for (unsigned bit = 0; bit != 64; ++bit)
          instruction(TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1, 64, false, capture,
                      bit);
        continue;
      }
      if (!hasExpressionWeight(capture))
        continue;
      Value value = programCaptures[capture];
      if (failed(emitWeightValue(capture, value)))
        return failure();
      unsigned width = cast<IntegerType>(value.getType()).getWidth();
      for (unsigned bit = 0; bit != width; ++bit)
        instruction(TALOS_RT_RANDOM_END_DIST_WEIGHT_BIT_V1, width, false,
                    capture, bit);
    }
  }
  return success();
}

} // namespace talos::simlowering
