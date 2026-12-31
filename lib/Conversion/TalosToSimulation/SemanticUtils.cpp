//===- SemanticUtils.cpp - Shared semantic-to-simulation helpers --------===//

#include "Detail.h"
#include "PrepareTopology.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/SaveAndRestore.h"
#include "llvm/Support/raw_ostream.h"

#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <string>

using namespace mlir;

namespace talos::simlowering {

static bool areEquivalentDirectClockAddresses(Operation *left,
                                              Operation *right) {
  if (!left || !right || left->getName() != right->getName())
    return false;

  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(left)) {
    auto lhs = left->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto rhs = right->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    return lhs && rhs && lhs == rhs;
  }

  if (isa<semantic::SVMemberAccessExpressionOp>(left)) {
    auto member = [](Operation *operation) -> StringAttr {
      if (auto clockMember = operation->getAttrOfType<StringAttr>(
              "virtual_interface_clock_member"))
        return clockMember;
      return operation->getAttrOfType<StringAttr>("member_name");
    };
    if (!member(left) || member(left) != member(right))
      return false;
    SmallVector<Operation *> lhsChildren = getChildren(left);
    SmallVector<Operation *> rhsChildren = getChildren(right);
    return !lhsChildren.empty() && !rhsChildren.empty() &&
           areEquivalentDirectClockAddresses(lhsChildren.front(),
                                             rhsChildren.front());
  }

  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(left)) {
    SmallVector<Operation *> lhsChildren = getChildren(left);
    SmallVector<Operation *> rhsChildren = getChildren(right);
    if (lhsChildren.size() != rhsChildren.size() || lhsChildren.empty() ||
        !areEquivalentDirectClockAddresses(lhsChildren.front(),
                                           rhsChildren.front()))
      return false;
    for (auto [lhs, rhs] :
         llvm::zip_equal(ArrayRef<Operation *>(lhsChildren).drop_front(),
                         ArrayRef<Operation *>(rhsChildren).drop_front())) {
      std::optional<StringRef> lhsConstant = getElaboratedConstantSpelling(lhs);
      std::optional<StringRef> rhsConstant = getElaboratedConstantSpelling(rhs);
      if (!lhsConstant || !rhsConstant || *lhsConstant != *rhsConstant)
        return false;
    }
    return true;
  }

  return false;
}

static bool areEquivalentClockConditions(Operation *left, Operation *right) {
  if (areEquivalentDirectClockAddresses(left, right))
    return true;
  if (!left || !right || left->getName() != right->getName())
    return false;
  if (std::optional<StringRef> lhs = getConstantSpelling(left)) {
    std::optional<StringRef> rhs = getConstantSpelling(right);
    return rhs && *lhs == *rhs;
  }
  if (!isa<semantic::SVBinaryExpressionOp, semantic::SVUnaryExpressionOp,
           semantic::SVConversionExpressionOp>(left))
    return false;
  if (left->getAttr("operator_kind") != right->getAttr("operator_kind") ||
      left->getAttr(zeroExtendsAttrName) != right->getAttr(zeroExtendsAttrName))
    return false;
  if (left->getAttr("semantic_type") != right->getAttr("semantic_type"))
    return false;
  SmallVector<Operation *> lhsChildren = getChildren(left);
  SmallVector<Operation *> rhsChildren = getChildren(right);
  if (lhsChildren.size() != rhsChildren.size() || lhsChildren.empty())
    return false;
  for (auto [lhs, rhs] : llvm::zip_equal(lhsChildren, rhsChildren))
    if (!areEquivalentClockConditions(lhs, rhs))
      return false;
  return true;
}

bool areEquivalentDirectClocks(Operation *left, Operation *right) {
  if (left && left == right)
    return true;
  auto lhs = dyn_cast_or_null<semantic::SVSignalEventControlOp>(left);
  auto rhs = dyn_cast_or_null<semantic::SVSignalEventControlOp>(right);
  if (!lhs || !rhs || lhs.getHasIff() != rhs.getHasIff())
    return false;
  SmallVector<Operation *> lhsChildren = getChildren(lhs);
  SmallVector<Operation *> rhsChildren = getChildren(rhs);
  size_t expectedChildren = lhs.getHasIff() ? 2 : 1;
  if (lhsChildren.size() != expectedChildren ||
      rhsChildren.size() != expectedChildren)
    return false;
  // A clocking input carries the event of its block as well, which is not the
  // event that a change of the input is (IEEE 1800-2023 14.13).
  if (readsUnsnapshottedClockingSource(lhsChildren.front()) ||
      readsUnsnapshottedClockingSource(rhsChildren.front()))
    return lhs.getEdgeKind() == rhs.getEdgeKind() &&
           areEquivalentDirectClockAddresses(lhsChildren.front(),
                                             rhsChildren.front()) &&
           (!lhs.getHasIff() || areEquivalentClockConditions(
                                    lhsChildren.back(), rhsChildren.back()));
  auto effectiveEdge = [](semantic::SVSignalEventControlOp event,
                          Operation *expression) {
    if (auto edge = expression->getAttrOfType<semantic::EdgeKindAttr>(
            "virtual_interface_clock_event_edge"))
      return edge.getValue();
    if (auto edge = expression->getAttrOfType<semantic::EdgeKindAttr>(
            clockingEventEdgeAttrName))
      return edge.getValue();
    return event.getEdgeKind();
  };
  if (effectiveEdge(lhs, lhsChildren.front()) !=
          effectiveEdge(rhs, rhsChildren.front()) ||
      (lhs.getHasIff() &&
       !areEquivalentClockConditions(lhsChildren.back(), rhsChildren.back())))
    return false;
  auto qualifiedClockingDescriptor = [](Operation *expression) {
    return expression->hasAttr(clockingEventHasIffAttrName) ||
           expression->hasAttr(clockingEventMonitorRequiredAttrName) ||
           expression->hasAttr(clockingEventListAttrName) ||
           expression->hasAttr("virtual_interface_clock_event_has_iff") ||
           expression->hasAttr("virtual_interface_clock_event_monitor") ||
           expression->hasAttr("virtual_interface_clock_event_list");
  };
  bool lhsQualified = qualifiedClockingDescriptor(lhsChildren.front());
  bool rhsQualified = qualifiedClockingDescriptor(rhsChildren.front());
  if (lhsQualified || rhsQualified) {
    if (lhsQualified != rhsQualified)
      return false;
    auto lhsBlock =
        lhsChildren.front()->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto rhsBlock =
        rhsChildren.front()->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    if (!lhsBlock || !rhsBlock || lhsBlock != rhsBlock)
      return false;
    if (isa<semantic::SVMemberAccessExpressionOp>(lhsChildren.front()) ||
        isa<semantic::SVMemberAccessExpressionOp>(rhsChildren.front()))
      return areEquivalentDirectClockAddresses(lhsChildren.front(),
                                               rhsChildren.front());
    return true;
  }
  auto lhsClockingSymbol = lhsChildren.front()->getAttrOfType<SymbolRefAttr>(
      clockingEventSymbolAttrName);
  auto rhsClockingSymbol = rhsChildren.front()->getAttrOfType<SymbolRefAttr>(
      clockingEventSymbolAttrName);
  if (lhsClockingSymbol || rhsClockingSymbol) {
    // A virtual clocking-block member may carry both its statically selected
    // event symbol and a dynamic receiver. The symbol identifies the member,
    // not the interface instance selected at runtime, so it must not bypass
    // structural receiver comparison.
    if (isa<semantic::SVMemberAccessExpressionOp>(lhsChildren.front()) ||
        isa<semantic::SVMemberAccessExpressionOp>(rhsChildren.front()))
      return areEquivalentDirectClockAddresses(lhsChildren.front(),
                                               rhsChildren.front());
    auto identity = [](Operation *expression,
                       SymbolRefAttr clockingSymbol) -> SymbolRefAttr {
      if (clockingSymbol)
        return clockingSymbol;
      if (isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(expression))
        return expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      return {};
    };
    auto lhsIdentity = identity(lhsChildren.front(), lhsClockingSymbol);
    auto rhsIdentity = identity(rhsChildren.front(), rhsClockingSymbol);
    return lhsIdentity && rhsIdentity && lhsIdentity == rhsIdentity;
  }
  return areEquivalentDirectClockAddresses(lhsChildren.front(),
                                           rhsChildren.front());
}

StringAttr getSimulationClassSymbol(SymbolRefAttr semanticClass) {
  std::string name = "__talos_class_";
  StringRef leaf = semanticClass.getLeafReference();
  name.reserve(name.size() + leaf.size());
  for (char character : leaf)
    name.push_back(
        std::isalnum(static_cast<unsigned char>(character)) ? character : '_');
  return StringAttr::get(semanticClass.getContext(), name);
}

StringAttr getSimulationCovergroupSymbol(SymbolRefAttr semanticCovergroup) {
  auto semanticName = [](StringRef component) {
    if (component.starts_with("s")) {
      StringRef suffix = component.drop_front();
      size_t digits = suffix.find_first_not_of("0123456789");
      if (digits != StringRef::npos && suffix[digits] == '.')
        component = suffix.drop_front(digits + 1);
    }
    return component;
  };
  // The path names definitions, not instances: only the frontend's symbol
  // numbers tell apart the groups of two instances of one module, and a group
  // is a type of its own in each.
  std::string identity;
  llvm::raw_string_ostream(identity) << semanticCovergroup;
  std::string name = "__talos_covergroup_";
  StringRef leaf = semanticName(semanticCovergroup.getLeafReference());
  for (char character : leaf)
    name.push_back(
        std::isalnum(static_cast<unsigned char>(character)) ? character : '_');
  name.push_back('_');
  name.append(llvm::utohexstr(stableCodeUnitID(identity)));
  return StringAttr::get(semanticCovergroup.getContext(), name);
}

StringAttr
getSimulationVirtualInterfaceTypespecSymbol(SymbolRefAttr semanticInterface,
                                            StringAttr modport) {
  std::string identity;
  llvm::raw_string_ostream stream(identity);
  stream << semanticInterface;

  // Encode every byte instead of sanitizing punctuation so distinct nested
  // symbol paths cannot collapse onto the same flat Simulation symbol.
  std::string name = "__talos_vpi_interface_typespec_";
  auto appendHex = [&](StringRef text) {
    for (unsigned char byte : text) {
      name.push_back(llvm::hexdigit(byte >> 4));
      name.push_back(llvm::hexdigit(byte & 0xf));
    }
  };
  appendHex(identity);
  name += "_modport_";
  appendHex(modport ? modport.getValue() : StringRef{});
  return StringAttr::get(semanticInterface.getContext(), name);
}

bool isSemanticOp(Operation *op) {
  return op->hasTrait<OpTrait::SemanticASTNode>();
}

bool isCodeUnit(Operation *op) {
  return isa<
      semantic::SVProceduralBlockSymbolOp, semantic::SVContinuousAssignSymbolOp,
      semantic::SVPrimitiveInstanceSymbolOp, semantic::SVSubroutineSymbolOp>(
      op);
}

std::optional<bool> getCompileTimeOnlyDecision(Operation *op) {
  if (isa<semantic::SVClassTypeOp, semantic::SVCovergroupTypeOp>(op))
    return false;
  auto instance = dyn_cast<semantic::SVInstanceSymbolOp>(op);
  if (instance && instance.getIsVirtualInterfaceTypeInstance().value_or(false))
    return true;
  if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(op))
    if (auto marker =
            body->getAttrOfType<BoolAttr>("is_virtual_interface_type_instance");
        marker && marker.getValue())
      return true;
  return std::nullopt;
}

bool isCompileTimeOnlyInstanceMember(Operation *op) {
  for (Operation *cursor = op; cursor; cursor = cursor->getParentOp())
    if (std::optional<bool> decided = getCompileTimeOnlyDecision(cursor))
      return *decided;
  return false;
}

Location getSemanticLocation(Operation *op) {
  if (auto typeAttr = op->getAttrOfType<TypeAttr>("source_range")) {
    if (auto range = dyn_cast<semantic::SourceRangeType>(typeAttr.getValue()))
      return FileLineColLoc::get(op->getContext(), range.getStartFile(),
                                 range.getStartLine(), range.getStartColumn());
  }
  if (auto file = op->getAttrOfType<StringAttr>("source_file"))
    return FileLineColLoc::get(op->getContext(), file.getValue(), 1, 1);
  return op->getLoc();
}

bool isAssertionLabel(semantic::SVBlockStatementOp block) {
  auto label = sim::get<sim::metadata::VpiAssertionLabel>(block);
  return !label || label.getValue();
}

Operation *getSequenceEndClock(Operation *sequence, Operation *clock) {
  while (true) {
    if (isa<semantic::SVClockingAssertionExprOp>(sequence)) {
      if (sequence->hasAttr("clock_ends_at_parenthesis"))
        return clock;
      SmallVector<Operation *> children = getChildren(sequence);
      clock = children.front();
      sequence = children.back();
    } else if (isa<semantic::SVSequenceConcatExprOp>(sequence)) {
      // Only the last element can have a clock without parentheses.
      sequence = getChildren(sequence).back();
    } else {
      return clock;
    }
  }
}

SmallVector<Operation *> getChildren(Operation *op) {
  SmallVector<Operation *> children;
  if (op->getNumRegions() && !op->getRegion(0).empty())
    for (Operation &child : op->getRegion(0).front())
      children.push_back(&child);
  return children;
}

bool isConstantString(Operation *expression) {
  if (isa<semantic::SVStringLiteralOp>(expression) ||
      getElaboratedConstantSpelling(expression))
    return true;
  return isa<semantic::SVConversionExpressionOp,
             semantic::SVConcatenationExpressionOp,
             semantic::SVReplicationExpressionOp>(expression) &&
         llvm::all_of(getChildren(expression), isConstantString);
}

static bool readsContainer(Operation *expression, bool sampling) {
  auto getType = [](Operation *operation) -> Type {
    if (!operation->hasAttr("semantic_type"))
      return {};
    FailureOr<Type> type = queryNormalizedSemanticType(operation);
    return succeeded(type) ? *type : Type{};
  };
  Type type = getType(expression);
  if (!type || (!sim::getPackedWidth(type) && !isa<FloatType>(type)))
    return false;
  std::function<bool(Operation *)> reaches = [&](Operation *operation) {
    for (Operation *child : getChildren(operation)) {
      Type childType = getType(child);
      // An associative lookup can warn on a missing key. Perform it only
      // when the expression is evaluated, on the sampled copy (7.8.6).
      if (sampling && isa_and_nonnull<sim::AssocArrayType>(childType))
        continue;
      if (isa_and_nonnull<sim::StringType>(childType) &&
          isConstantString(child))
        continue;
      if (isa_and_nonnull<sim::QueueType, sim::DynamicArrayType,
                          sim::AssocArrayType, sim::StringType>(childType))
        return true;
      if (isa_and_nonnull<sim::UnpackedArrayType, sim::UnpackedStructType,
                          sim::UnpackedUnionType>(childType) &&
          reaches(child))
        return true;
    }
    return false;
  };
  if (!reaches(expression))
    return false;
  // A selection with a current operand cannot be sampled as a unit.
  // Sample the container and ordinary index operands separately, then
  // evaluate calls and current properties at the point of use (16.5.1).
  if (!sampling)
    return true;
  auto needsEvaluation = [](Operation *op) {
    if (isConstCast(op) || op->hasAttr("talos.current_sampled_value"))
      return WalkResult::interrupt();
    // A sampler starts before the first statement. Only the actual access
    // may check a virtual interface for null (25.9). Sample the receiver
    // and its member separately, as for a fixed array.
    if (auto type = op->getAttrOfType<TypeAttr>("semantic_type");
        type && isa<semantic::VirtualInterfaceType>(type.getValue()))
      return WalkResult::interrupt();
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
      if ((!call.getIsSystemCall() && !call.getIsBuiltinMethod()) ||
          llvm::is_contained(
              {"triggered", "matched", "$time", "$stime", "$realtime"},
              call.getCalleeName()))
        return WalkResult::interrupt();
    return WalkResult::advance();
  };
  return !expression->walk(needsEvaluation).wasInterrupted();
}

bool readsDynamicContainerValue(Operation *expression) {
  return readsContainer(expression, /*sampling=*/true);
}

bool readsDynamicContainerValueWithin(Operation *expression) {
  return expression
      ->walk([](Operation *nested) {
        return readsContainer(nested, /*sampling=*/false)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

bool readsUnsnapshottedClockingSource(Operation *expression) {
  return readsDynamicContainerValueWithin(expression) ||
         expression
             ->walk([](Operation *nested) {
               return nested->hasAttr(clockingVariableAttrName) ||
                              nested->hasAttr("virtual_interface_clocking")
                          ? WalkResult::interrupt()
                          : WalkResult::advance();
             })
             .wasInterrupted();
}

FailureOr<CoverageBinChildren>
decodeCoverageBinChildren(semantic::SVCoverageBinSymbolOp bin) {
  auto malformed = [&](const Twine &detail) -> FailureOr<CoverageBinChildren> {
    emitError(getSemanticLocation(bin))
        << "malformed coverage-bin child inventory: " << detail;
    return failure();
  };
  ArrayRef<int64_t> roles = bin.getChildRoles();
  ArrayRef<int64_t> setRanges = bin.getTransitionSetRangeCounts();
  ArrayRef<int64_t> rangeItems = bin.getTransitionRangeItemCounts();
  ArrayRef<int64_t> repeatKinds = bin.getTransitionRangeRepeatKinds();
  ArrayRef<int64_t> hasRepeatFrom = bin.getTransitionRangeHasRepeatFrom();
  ArrayRef<int64_t> hasRepeatTo = bin.getTransitionRangeHasRepeatTo();

  SmallVector<Operation *> children = getChildren(bin);
  if (roles.size() != children.size())
    return malformed("child_roles size does not match the region");

  ArrayRef<int64_t> setRangeValues = setRanges;
  ArrayRef<int64_t> rangeItemValues = rangeItems;
  ArrayRef<int64_t> repeatKindValues = repeatKinds;
  ArrayRef<int64_t> hasRepeatFromValues = hasRepeatFrom;
  ArrayRef<int64_t> hasRepeatToValues = hasRepeatTo;
  if (setRangeValues.size() !=
      static_cast<uint64_t>(bin.getTransitionSetCount()))
    return malformed("transition-set count does not match its layout");

  size_t rangeCount = 0;
  for (int64_t count : setRangeValues) {
    if (count <= 0 || rangeCount > rangeItemValues.size() ||
        static_cast<uint64_t>(count) > rangeItemValues.size() - rangeCount)
      return malformed("transition range count is out of bounds");
    rangeCount += static_cast<size_t>(count);
  }
  if (rangeCount != rangeItemValues.size() ||
      repeatKindValues.size() != rangeCount ||
      hasRepeatFromValues.size() != rangeCount ||
      hasRepeatToValues.size() != rangeCount)
    return malformed("transition-range arrays have inconsistent sizes");

  CoverageBinChildren result;
  size_t childIndex = 0;
  auto consume = [&](semantic::SVCoverageBinChildRole expected,
                     Operation *&destination) -> LogicalResult {
    if (childIndex >= children.size() ||
        roles[childIndex] != static_cast<int64_t>(expected))
      return failure();
    destination = children[childIndex++];
    return success();
  };
  if (bin.getHasIff() &&
      failed(consume(semantic::SVCoverageBinChildRole::Iff, result.iff)))
    return malformed("iff expression has no matching child role");
  if (bin.getHasNumberOfBins() &&
      failed(consume(semantic::SVCoverageBinChildRole::NumberOfBins,
                     result.numberOfBins)))
    return malformed("bin-count expression has no matching child role");
  if (bin.getHasSetCoverage() &&
      failed(consume(semantic::SVCoverageBinChildRole::SetCoverage,
                     result.setCoverage)))
    return malformed("set expression has no matching child role");
  if (bin.getHasWith() &&
      failed(consume(semantic::SVCoverageBinChildRole::With, result.with)))
    return malformed("with expression has no matching child role");
  if (childIndex < children.size() &&
      roles[childIndex] ==
          static_cast<int64_t>(semantic::SVCoverageBinChildRole::CrossSelect))
    result.crossSelect = children[childIndex++];

  int64_t valueCount = bin.getValueCount();
  if (valueCount < 0 || static_cast<uint64_t>(valueCount) > children.size())
    return malformed("value_count is out of bounds");
  result.values.reserve(static_cast<size_t>(valueCount));
  for (int64_t index = 0; index < valueCount; ++index) {
    Operation *value = nullptr;
    if (failed(consume(semantic::SVCoverageBinChildRole::Value, value)))
      return malformed("state value has no matching child role");
    result.values.push_back(value);
  }

  result.transitions.reserve(setRangeValues.size());
  size_t rangeIndex = 0;
  for (int64_t rangesInSet : setRangeValues) {
    CoverageTransitionSetChildren set;
    set.ranges.reserve(static_cast<size_t>(rangesInSet));
    for (int64_t ordinal = 0; ordinal < rangesInSet; ++ordinal, ++rangeIndex) {
      int64_t itemCount = rangeItemValues[rangeIndex];
      int64_t repeatKind = repeatKindValues[rangeIndex];
      int64_t hasFrom = hasRepeatFromValues[rangeIndex];
      int64_t hasTo = hasRepeatToValues[rangeIndex];
      if (itemCount <= 0 ||
          static_cast<uint64_t>(itemCount) > children.size() - childIndex)
        return malformed("transition item count is out of bounds");
      if (repeatKind < 0 || repeatKind > 3 || (hasFrom != 0 && hasFrom != 1) ||
          (hasTo != 0 && hasTo != 1) || hasTo > hasFrom ||
          ((repeatKind == 0) != (hasFrom == 0)))
        return malformed("transition repetition metadata is invalid");
      CoverageTransitionRangeChildren range;
      range.repeatKind =
          static_cast<semantic::SVCoverageTransitionRepeatKind>(repeatKind);
      range.items.reserve(static_cast<size_t>(itemCount));
      for (int64_t item = 0; item < itemCount; ++item) {
        Operation *expression = nullptr;
        if (failed(consume(semantic::SVCoverageBinChildRole::TransitionItem,
                           expression)))
          return malformed("transition item has no matching child role");
        range.items.push_back(expression);
      }
      if (hasFrom &&
          failed(consume(semantic::SVCoverageBinChildRole::TransitionRepeatFrom,
                         range.repeatFrom)))
        return malformed("transition lower bound has no matching child role");
      if (hasTo &&
          failed(consume(semantic::SVCoverageBinChildRole::TransitionRepeatTo,
                         range.repeatTo)))
        return malformed("transition upper bound has no matching child role");
      set.ranges.push_back(std::move(range));
    }
    result.transitions.push_back(std::move(set));
  }
  if (childIndex != children.size())
    return malformed("unexpected or out-of-order child role");
  return result;
}

SmallVector<Operation *> getNetInitializerExpressions(Operation *op) {
  SmallVector<Operation *> expressions;
  for (Operation *child : getChildren(op))
    if (!isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(child))
      expressions.push_back(child);
  return expressions;
}

Operation *getRuntimePropagationDelay(Operation *op) {
  if (!sim::has<sim::metadata::RuntimePropagationUnitDelay>(op))
    return nullptr;
  for (Operation *child : getChildren(op))
    if (isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(child))
      return child;
  return nullptr;
}

Operation *getRuntimeNetDelay(Operation *op) {
  auto net = dyn_cast<semantic::SVNetSymbolOp>(op);
  if (!net)
    return nullptr;
  Operation *delay = getRuntimePropagationDelay(net);
  if (!delay || getNetInitializerExpressions(net).empty())
    return delay;
  // IEEE 1800-2023 28.16.2 (lrm-2023.txt:56614–56620,56645–56651):
  // a trireg's third value is net charge decay even with an initializer.
  return net.getNetKind() == semantic::SVNetKind::TriReg &&
                 getChildren(delay).size() == 3
             ? delay
             : nullptr;
}

Type getComparedBitsType(Type type) {
  if (Type image = sim::getDenseAggregateBitsType(type))
    return image;
  // In the storage layout of native code each member fills whole bytes, so a
  // structure of many small members can have a long image and few bits.
  if (!isa<sim::UnpackedStructType>(type))
    return {};
  auto plan = sim::getFixedBitStreamPlan(type);
  const uint64_t width = plan ? (*plan)[3] : 0;
  if (!width || width > sim::maximumScalarAggregateBits)
    return {};
  if (sim::containsFourStateLeaf(type))
    return sim::LogicType::get(type.getContext(), width);
  return IntegerType::get(type.getContext(), width);
}

bool hasFixedBitLayout(Type type) {
  if (sim::getPackedWidth(type) || isa<Float32Type, Float64Type>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return hasFixedBitLayout(array.getElementType());
  if (!isa<sim::UnpackedStructType>(type))
    return false;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (!hasFixedBitLayout(sim::getAggregateElementType(type, index)))
      return false;
  return true;
}

bool writesHandleStorage(Operation *target) {
  SmallVector<Operation *> children = getChildren(target);
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp,
          semantic::SVStreamingConcatenationExpressionOp>(target))
    return llvm::any_of(children, writesHandleStorage);
  if (!children.empty() &&
      !isa<semantic::SVNamedValueExpressionOp,
           semantic::SVHierarchicalValueExpressionOp>(target))
    return writesHandleStorage(children.front());
  FailureOr<Type> type = queryNormalizedSemanticType(target);
  return failed(type) || !hasFixedBitLayout(*type);
}

bool storageDecidesTruth(Operation *expression) {
  // IEEE 1800-2017 12.4 reads a condition as a comparison against zero, and
  // only a packed integral value answers that from its stored bits. A handle
  // compares against null, whose representation need not be all-zero, and a
  // real compares as a float, which -0.0 and NaN both get wrong when read as
  // bits.
  FailureOr<Type> type = queryNormalizedSemanticType(expression);
  return succeeded(type) && bool(sim::getPackedScalarType(*type));
}

Operation *stripImplicitConversions(Operation *operation) {
  while (auto conversion =
             dyn_cast_or_null<semantic::SVConversionExpressionOp>(operation)) {
    auto implicit = conversion->getAttrOfType<BoolAttr>("is_implicit");
    if (!implicit || !implicit.getValue())
      break;
    SmallVector<Operation *> children = getChildren(conversion);
    if (children.size() != 1)
      break;
    operation = children.front();
  }
  return operation;
}

bool isQueueSlice(Operation *range) {
  auto select = dyn_cast_or_null<semantic::SVRangeSelectExpressionOp>(range);
  if (!select ||
      select.getSelectionKind() != semantic::SVRangeSelectionKind::Simple)
    return false;
  SmallVector<Operation *> children = getChildren(range);
  Operation *base = children.empty() ? nullptr : children.front();
  auto type =
      base ? base->getAttrOfType<TypeAttr>("semantic_type") : TypeAttr{};
  return type && isa<semantic::QueueType>(type.getValue());
}

bool isIndexOperand(Operation *op) {
  if (!op)
    return false;
  Operation *parent = op->getParentOp();
  if (!parent)
    return false;
  if (getSelectIndex(parent) == op ||
      (isQueueSlice(parent) && op->getPrevNode()))
    return true;
  auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(parent);
  if (!call || !call.getIsSystemCall())
    return false;
  SmallVector<Operation *> children = getChildren(call);
  if (children.size() < 2)
    return false;
  auto type = children.front()->getAttrOfType<TypeAttr>("semantic_type");
  if (!type)
    return false;
  StringRef name = call.getCalleeName();
  if (isa<semantic::AssocArrayType>(type.getValue()))
    return op == children[1] && (name == "exists" || name == "delete");
  if (isa<semantic::QueueType>(type.getValue()))
    return op == children[1] && (name == "delete" || name == "insert");
  if (isa<semantic::StringType>(type.getValue())) {
    if (name == "getc" || name == "putc")
      return op == children[1];
    if (name == "substr")
      return op == children[1] || (children.size() > 2 && op == children[2]);
  }
  return false;
}

Operation *peelImplicitIndexSource(Operation *node) {
  Operation *inner = stripImplicitConversions(node);
  if (!inner || inner == node)
    return node;
  if (hasConstantInvalidIndex(inner) ||
      inner->hasAttr(observableIndexCallAttrName))
    return inner;
  FailureOr<Type> sourceType = queryNormalizedSemanticType(inner);
  if (succeeded(sourceType) && sim::containsFourStateLeaf(*sourceType))
    return inner;
  return node;
}

bool hasConstantInvalidIndex(Operation *index) {
  if (!index)
    return false;
  if (index->hasAttr(constantInvalidIndexAttrName))
    return true;
  Operation *written = stripImplicitConversions(index);
  return written && written != index &&
         written->hasAttr(constantInvalidIndexAttrName);
}

std::optional<StringRef> getConstantSpelling(Operation *operation) {
  if (hasConstantInvalidIndex(operation))
    return "1'bx";
  if (auto literal = dyn_cast<semantic::SVIntegerLiteralOp>(operation))
    return literal.getConstantValue();
  if (auto literal = dyn_cast<semantic::SVRealLiteralOp>(operation))
    return literal.getConstantValue();
  if (auto literal =
          dyn_cast<semantic::SVUnbasedUnsizedIntegerLiteralOp>(operation))
    return literal.getConstantValue();
  if (auto constant = sim::get<sim::metadata::ConstantValue>(operation))
    return constant.getValue();
  if (auto constant = sim::get<sim::metadata::StaticNetConstant>(operation))
    return constant.getValue();
  // Elaboration folded this expression to a constant. A bound or a count
  // written as parameter arithmetic is as constant as a literal is. This comes
  // last so that a spelling any earlier pass established still wins.
  if (auto folded =
          operation->getAttrOfType<StringAttr>(foldedConstantAttrName))
    return folded.getValue();
  return std::nullopt;
}

std::optional<StringRef> getElaboratedConstantSpelling(Operation *operation) {
  if (hasConstantInvalidIndex(operation))
    return "1'bx";
  if (auto constant =
          operation->getAttrOfType<StringAttr>(elaboratedConstantAttrName))
    return constant.getValue();
  return getConstantSpelling(operation);
}

bool isSignedExpression(Operation *expression) {
  if (auto isSigned = expression->getAttrOfType<BoolAttr>("is_signed"))
    return isSigned.getValue();
  auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
  return type && isSignedSemanticType(type.getValue());
}

bool extendsSign(Operation *conversion) {
  SmallVector<Operation *> operands = getChildren(conversion);
  return operands.size() == 1 && isSignedExpression(operands.front()) &&
         !conversion->hasAttr(zeroExtendsAttrName);
}

bool hasSignedElements(Operation *expression) {
  auto attribute = expression->getAttrOfType<TypeAttr>("semantic_type");
  return attribute && hasSignedElements(attribute.getValue());
}

bool hasSignedElements(Type type) {
  bool array = false;
  while (type) {
    Type element =
        llvm::TypeSwitch<Type, Type>(type)
            .Case<semantic::RangedUnpackedArrayType,
                  semantic::UnpackedArrayType, semantic::DynArrayType,
                  semantic::QueueType, semantic::AssocArrayType>(
                [](auto collection) { return collection.getElementType(); })
            .Default(Type{});
    if (!element)
      break;
    array = true;
    type = element;
  }
  return array && isSignedSemanticType(type);
}

namespace {
/// Self-determined packed width of a semantic expression, if it has one.
std::optional<unsigned> packedSemanticWidth(Operation *expression) {
  // A value range (IEEE 1800-2023 11.4.13) or a zero-size replication
  // (11.4.12.1) is typed void and has no bits. Answer without asking the
  // normalizer, which reports void as an unsupported type.
  if (auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
      semanticType && isa<semantic::VoidType>(semanticType.getValue()))
    return std::nullopt;
  FailureOr<Type> type = queryNormalizedSemanticType(expression);
  if (failed(type))
    return std::nullopt;
  Type scalar = sim::getPackedScalarType(*type);
  std::optional<unsigned> width =
      scalar ? sim::getPackedWidth(scalar) : std::nullopt;
  if (!width || *width == 0)
    return std::nullopt;
  return width;
}

/// A replication whose count folded to zero: IEEE 1800-2023 11.4.12.1 gives it
/// a size of zero and ignores it inside the enclosing concatenation.
bool isZeroSizeReplication(Operation *operation) {
  if (!isa<semantic::SVReplicationExpressionOp>(operation))
    return false;
  auto semanticType = operation->getAttrOfType<TypeAttr>("semantic_type");
  return semanticType && isa<semantic::VoidType>(semanticType.getValue());
}

/// Extend or truncate every plane; a signed operand replicates its most
/// significant bit, X/Z and run-time bits included (IEEE 1800-2023 11.6.1).
TwoStatePattern resizePattern(const TwoStatePattern &bits, unsigned width,
                              bool isSigned) {
  auto resize = [&](const APInt &plane) {
    return isSigned ? plane.sextOrTrunc(width) : plane.zextOrTrunc(width);
  };
  return {resize(bits.value), resize(bits.unknown), resize(bits.dynamic)};
}

using PatternResult = FailureOr<std::optional<TwoStatePattern>>;

PatternResult patternBits(Operation *operation, unsigned width);

/// IEEE 1800-2023 11.4.12: the bits of a concatenation or replication are its
/// operands' bits, the first operand most significant, at the expression's
/// self-determined width.
PatternResult composeSourceBits(Operation *operation) {
  std::optional<unsigned> resultWidth = packedSemanticWidth(operation);
  if (!resultWidth)
    return std::optional<TwoStatePattern>{};
  auto operandBits = [](Operation *operand) -> PatternResult {
    std::optional<unsigned> width = packedSemanticWidth(operand);
    if (!width)
      return std::optional<TwoStatePattern>{};
    return patternBits(operand, *width);
  };
  SmallVector<Operation *> children = getChildren(operation);
  SmallVector<TwoStatePattern> pieces;
  if (isa<semantic::SVConcatenationExpressionOp>(operation)) {
    for (Operation *child : children) {
      if (isZeroSizeReplication(child))
        continue;
      PatternResult bits = operandBits(child);
      if (failed(bits) || !*bits)
        return bits;
      pieces.push_back(std::move(**bits));
    }
  } else {
    if (children.size() != 2)
      return std::optional<TwoStatePattern>{};
    std::optional<StringRef> countSpelling =
        getElaboratedConstantSpelling(children.front());
    if (!countSpelling)
      return std::optional<TwoStatePattern>{};
    FailureOr<ParsedConstant> count = parseSVInteger(
        *countSpelling, 64, getSemanticLocation(children.front()));
    if (failed(count))
      return failure();
    PatternResult bits = operandBits(children[1]);
    if (failed(bits) || !*bits)
      return bits;
    if (!count->unknown.isZero() ||
        count->value != *resultWidth / (**bits).value.getBitWidth())
      return std::optional<TwoStatePattern>{};
    pieces.append(count->value.getZExtValue(), **bits);
  }
  unsigned width = 0;
  for (const TwoStatePattern &piece : pieces)
    width += piece.value.getBitWidth();
  if (width != *resultWidth)
    return std::optional<TwoStatePattern>{};
  TwoStatePattern result{APInt(width, 0), APInt(width, 0), APInt(width, 0)};
  unsigned low = width;
  for (const TwoStatePattern &piece : pieces) {
    low -= piece.value.getBitWidth();
    result.value.insertBits(piece.value, low);
    result.unknown.insertBits(piece.unknown, low);
    result.dynamic.insertBits(piece.dynamic, low);
  }
  return std::optional<TwoStatePattern>{std::move(result)};
}

/// The pattern bits of `operation` extended or truncated to `width`.
PatternResult patternBits(Operation *operation, unsigned width) {
  auto spelled = [&](StringRef spelling) -> PatternResult {
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(spelling, width, getSemanticLocation(operation));
    if (failed(parsed))
      return failure();
    return std::optional<TwoStatePattern>{
        TwoStatePattern{parsed->value, parsed->unknown, APInt(width, 0)}};
  };
  // The frontend records these only for integral constants.
  if (auto pattern = operation->getAttrOfType<StringAttr>("two_state_pattern"))
    return spelled(pattern.getValue());
  if (auto constant =
          operation->getAttrOfType<StringAttr>(elaboratedConstantAttrName))
    return spelled(constant.getValue());
  auto isComposite = [](Operation *expression) {
    return isa<semantic::SVConcatenationExpressionOp,
               semantic::SVReplicationExpressionOp,
               semantic::SVConversionExpressionOp>(expression);
  };
  if (auto conversion = dyn_cast<semantic::SVConversionExpressionOp>(operation)) {
    SmallVector<Operation *> children = getChildren(conversion);
    if (children.size() != 1)
      return std::optional<TwoStatePattern>{};
    Operation *operand = children.front();
    std::optional<unsigned> ownWidth = packedSemanticWidth(conversion);
    std::optional<unsigned> operandWidth = packedSemanticWidth(operand);
    // A literal operand keeps its own spelling, so its 5.7.1 extension rule
    // applies at the comparison width. A narrower type drops its high bits.
    if (!isComposite(operand) &&
        !(ownWidth && operandWidth && *ownWidth < *operandWidth))
      return patternBits(operand, width);
    if (!ownWidth || !operandWidth)
      return std::optional<TwoStatePattern>{};
    PatternResult bits = patternBits(operand, *operandWidth);
    if (failed(bits) || !*bits)
      return bits;
    // Resize exactly as the value of the conversion is resized (IEEE 1800-2023
    // 6.24.1, 11.8.2).
    return std::optional<TwoStatePattern>{resizePattern(
        resizePattern(**bits, *ownWidth, extendsSign(conversion)), width,
        /*isSigned=*/false)};
  }
  // Only packed integral operands carry pattern bits; a real, string or
  // unpacked operand takes the ordinary comparison.
  std::optional<unsigned> ownWidth = packedSemanticWidth(operation);
  if (!ownWidth)
    return std::optional<TwoStatePattern>{};
  if (isComposite(operation)) {
    // IEEE 1800-2023 11.8.1: a concatenation is unsigned.
    PatternResult bits = composeSourceBits(operation);
    if (failed(bits) || !*bits)
      return bits;
    return std::optional<TwoStatePattern>{
        resizePattern(**bits, width, /*isSigned=*/false)};
  }
  if (std::optional<StringRef> constant = getConstantSpelling(operation))
    return spelled(*constant);
  // Any other packed operand is evaluated at run time: under two-state
  // execution its bits are known but not constant.
  TwoStatePattern runtime{APInt(*ownWidth, 0), APInt(*ownWidth, 0),
                          APInt::getAllOnes(*ownWidth)};
  return std::optional<TwoStatePattern>{
      resizePattern(runtime, width, isSignedExpression(operation))};
}
} // namespace

FailureOr<std::optional<APInt>>
parseConstantIndex(Operation *index, StringRef spelling, Location location) {
  auto width = packedSemanticWidth(index);
  if (!width)
    return failure();
  auto parsed = parseSVInteger(spelling, *width, location);
  if (failed(parsed))
    return failure();
  if (!parsed->unknown.isZero())
    return std::optional<APInt>{};
  unsigned bits = std::max(64u, *width) + 2;
  return std::optional<APInt>(isSignedExpression(index)
                                  ? parsed->value.sext(bits)
                                  : parsed->value.zext(bits));
}

std::optional<unsigned> arrayOrdinal(Type type,
                                     const std::optional<APInt> &index) {
  if (!index || !index->isSignedIntN(64))
    return std::nullopt;
  return sim::getArrayElementOrdinal(type, index->getSExtValue());
}

bool hasObservableIndexCall(Operation *expr) {
  if (!expr)
    return false;
  return expr
      ->walk([](Operation *op) {
        return op->hasAttr(observableIndexCallAttrName)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

Operation *getSelectIndex(Operation *select) {
  if (!select)
    return nullptr;
  auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(select);
  if (range ? range.getSelectionKind() == semantic::SVRangeSelectionKind::Simple
            : !isa<semantic::SVElementSelectExpressionOp>(select))
    return nullptr;
  auto children = getChildren(select);
  return children.size() >= 2 ? children[1] : nullptr;
}

bool isFixedSelect(Operation *select) {
  SmallVector<Operation *> children = getChildren(select);
  if (isa<semantic::SVMemberAccessExpressionOp>(select))
    return children.size() == 1;
  if (isa<semantic::SVElementSelectExpressionOp>(select))
    return children.size() == 2 && getConstantSpelling(children[1]).has_value();
  if (auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(select)) {
    if (children.size() != 3)
      return false;
    if (range.getSelectionKind() == semantic::SVRangeSelectionKind::Simple)
      return getElaboratedConstantSpelling(children[1]).has_value() &&
             getElaboratedConstantSpelling(children[2]).has_value();
    return getConstantSpelling(children[1]).has_value();
  }
  return false;
}

std::optional<APInt> getConstantIndex(Operation *index) {
  auto spelling = getConstantSpelling(index);
  if (!spelling)
    return std::nullopt;
  auto value = parseConstantIndex(index, *spelling, getSemanticLocation(index));
  return succeeded(value) ? *value : std::nullopt;
}

static std::optional<APInt> elaboratedIndex(Operation *index) {
  auto spelling = getElaboratedConstantSpelling(index);
  if (!spelling)
    return std::nullopt;
  auto value = parseConstantIndex(index, *spelling, getSemanticLocation(index));
  return succeeded(value) ? *value : std::nullopt;
}

std::optional<unsigned> getConstantElement(Operation *op,
                                           sim::UnpackedArrayType array,
                                           Type resultType,
                                           IndexEvaluator evaluate) {
  SmallVector<Operation *> children = getChildren(op);
  auto index =
      getSelectIndex(op) ? evaluate(children[1]) : elaboratedIndex(children[1]);
  if (!index)
    return std::nullopt;
  unsigned count = 1;
  if (auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(op)) {
    auto slice = dyn_cast<sim::UnpackedArrayType>(resultType);
    if (!slice)
      return std::nullopt;
    count = sim::getAggregateNumElements(slice);
    // A slice keeps the order of its array: b[15 -: 8] is b[8:15] for an
    // ascending b (IEEE 1800-2023 11.5.1). An indexed slice that grows against
    // that order therefore starts at its far end.
    bool down = array.getLeft() >= array.getRight();
    auto kind = range.getSelectionKind();
    if (kind != semantic::SVRangeSelectionKind::Simple &&
        down == (kind == semantic::SVRangeSelectionKind::IndexedUp))
      *index += APInt(index->getBitWidth(),
                      down ? int64_t(count - 1) : -int64_t(count - 1), true);
  }
  auto first = arrayOrdinal(array, index);
  if (!first || !count || count > sim::getAggregateNumElements(array) - *first)
    return std::nullopt;
  return first;
}

APInt getLowerBound(const APInt &first, const APInt &second, bool descending) {
  unsigned bits = std::max(first.getBitWidth(), second.getBitWidth());
  APInt left = first.sextOrTrunc(bits), right = second.sextOrTrunc(bits);
  return (descending ? right.slt(left) : right.sgt(left)) ? right : left;
}

APInt getPackedSelectionLow(const APInt &index,
                            semantic::SVRangeSelectionKind kind,
                            int64_t sourceRight, bool descending,
                            unsigned elementWidth, unsigned resultWidth) {
  // Reserve a sign bit for the difference, then scale the element ordinal.
  unsigned bits =
      index.getBitWidth() + APInt(64, elementWidth - 1).getActiveBits();
  APInt boundary(bits, sourceRight, true);
  APInt extended = index.sextOrTrunc(bits);
  APInt ordinal = descending ? extended - boundary : boundary - extended;
  APInt low = ordinal * APInt(bits, elementWidth);
  if ((descending && kind == semantic::SVRangeSelectionKind::IndexedDown) ||
      (!descending && kind == semantic::SVRangeSelectionKind::IndexedUp))
    low -= APInt(bits, resultWidth - elementWidth);
  return low;
}

/// First bit in storage order, including offsets outside the array.
static std::optional<APInt> getSelectOffset(Operation *op, Type sourceType,
                                            Type resultType,
                                            IndexEvaluator evaluate) {
  SmallVector<Operation *> children = getChildren(op);
  auto resultWidth = sim::getElementStorageSpan(resultType);
  if (!resultWidth || *resultWidth > UINT_MAX)
    return std::nullopt;
  unsigned elementWidth = 1;
  int64_t right = 0;
  bool descending = true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(sourceType)) {
    // Unpacked storage starts at the left bound. Negative offsets
    // preserve the missing elements of a partial slice (7.4.5).
    right = array.getLeft();
    descending = array.getLeft() <= array.getRight();
    auto span = sim::getProvenanceSpan(array);
    auto count = sim::getAggregateNumElements(array);
    if (!span || !count || *span / count > UINT_MAX)
      return std::nullopt;
    elementWidth = *span / count;
  } else {
    if (!sim::getPackedWidth(sourceType))
      return std::nullopt;
    if (auto array = dyn_cast<sim::PackedArrayType>(sourceType))
      elementWidth = sim::getPackedWidth(array.getElementType()).value_or(0);
    if (auto type = children.front()->getAttrOfType<TypeAttr>("semantic_type"))
      if (auto layout = getSemanticSelectionLayout(type.getValue())) {
        right = layout->right;
        descending = layout->left >= right;
      }
  }
  if (!elementWidth)
    return std::nullopt;
  auto kind = semantic::SVRangeSelectionKind::Simple;
  auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(op);
  if (range)
    kind = range.getSelectionKind();
  auto index =
      getSelectIndex(op) ? evaluate(children[1]) : elaboratedIndex(children[1]);
  if (range && kind == semantic::SVRangeSelectionKind::Simple && index) {
    std::optional<APInt> end = elaboratedIndex(children[2]);
    index = end ? std::optional<APInt>(getLowerBound(*index, *end, descending))
                : std::nullopt;
  }
  if (!index)
    return std::nullopt;
  return getPackedSelectionLow(*index, kind, right, descending, elementWidth,
                               *resultWidth);
}

bool selectsPart(Operation *select) {
  SmallVector<Operation *> children = getChildren(select);
  if (children.empty())
    return false;
  if (!isa<semantic::SVMemberAccessExpressionOp>(select))
    return true;
  auto type = children.front()->getAttrOfType<TypeAttr>("semantic_type");
  if (!type || isa<semantic::VoidType>(type.getValue()))
    return false;
  FailureOr<Type> source = queryNormalizedSemanticType(children.front());
  return succeeded(source) &&
         isa<sim::PackedStructType, sim::PackedUnionType,
             sim::UnpackedStructType, sim::UnpackedUnionType>(*source);
}

Operation *getSelectedAggregate(Operation *expression) {
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVConversionExpressionOp>(expression)) {
    if (isModportAccess(expression)) {
      expression = getChildren(expression).back();
      continue;
    }
    if (isa<semantic::SVMemberAccessExpressionOp>(expression) &&
        !expression->hasAttr("field_ordinal"))
      return nullptr;
    auto children = getChildren(expression);
    if (children.empty())
      return nullptr;
    expression = children.front();
  }
  return isa<semantic::SVConcatenationExpressionOp,
             semantic::SVSimpleAssignmentPatternExpressionOp,
             semantic::SVReplicationExpressionOp>(expression)
             ? expression
             : nullptr;
}

// Neither a simple bound nor an indexed width is a run-time address (11.5.1).
static bool hasUnresolvedIndex(Operation *select, IndexEvaluator evaluate) {
  Operation *index = getSelectIndex(select);
  return index && !evaluate(index) && !getConstantSpelling(index);
}

SmallVector<BitPiece> mapExpressionBits(Operation *expression,
                                        IndexEvaluator evaluate, bool storage) {
  using Kind = BitPiece::Kind;
  SmallVector<BitPiece> pieces;
  auto span = [&](Operation *op) -> std::optional<uint64_t> {
    auto type = op->getAttrOfType<TypeAttr>("semantic_type");
    if (!type)
      return std::nullopt;
    if (isa<semantic::VoidType>(type.getValue()))
      return 0;
    auto normalized = queryNormalizedSemanticType(op);
    if (failed(normalized))
      return std::nullopt;
    if (!storage)
      if (auto width = sim::getPackedWidth(*normalized))
        return width;
    return sim::getElementStorageSpan(*normalized);
  };
  auto convertFrom = [&](size_t first) {
    for (BitPiece &piece : MutableArrayRef(pieces).drop_front(first))
      piece.toBits = true;
  };
  // Intersect at every level. In particular a select outside the range of
  // an intermediate value cannot reach adjacent bits of the original one.
  auto visit = [&](auto &&self, Operation *op, uint64_t low, uint64_t width,
                   uint64_t resultLow, Kind kind) -> void {
    auto leaf = [&] { pieces.push_back({op, low, width, resultLow, kind}); };
    // A path delay belongs to this particular operand of the connection
    // (30.5.3). Keep that address with its delay when capturing the write.
    if (!storage && op != expression &&
        sim::has<sim::metadata::PropagationDelays>(op))
      return leaf();
    if (sim::has<sim::metadata::InterconnectLeafPath>(op) ||
        isModportAccess(op))
      return leaf();
    if (isa<semantic::SVReplicationExpressionOp>(op)) {
      auto total = span(op);
      auto children = getChildren(op);
      if (!total || children.empty())
        return leaf();
      Operation *source = children.back();
      if (!width)
        return self(self, source, 0, 0, 0, kind);
      auto copy = span(source);
      if (!copy || !*copy || *total % *copy)
        return leaf();
      uint64_t first = low / *copy, last = (low + width - 1) / *copy;
      uint64_t begin = llvm::divideCeil(low, *copy);
      uint64_t end = (low + width) / *copy;
      // The bits of a copy that the select cuts, or of any one copy.
      bool whole = false;
      auto part = [&](uint64_t copyIndex) {
        BitPiece piece =
            selectBitsOf(source, copyIndex * *copy, *copy, low, width);
        uint64_t at = resultLow + piece.resultLow;
        if (whole)
          pieces.push_back({source, piece.low, piece.width, at, kind});
        else
          self(self, source, piece.low, piece.width, at, kind);
      };
      if (end <= begin + 1) {
        for (uint64_t n = last + 1; n-- > first;)
          part(n);
        return;
      }
      // Complete copies of one run of bits form a single piece. Copies of
      // several runs repeat the whole operand, of which every bit is read.
      // Only storage needs the runs one by one.
      size_t before = pieces.size();
      self(self, source, 0, *copy, 0, kind);
      SmallVector<BitPiece> runs(ArrayRef(pieces).drop_front(before));
      pieces.truncate(before);
      auto *run = llvm::find_if(
          runs, [](const BitPiece &piece) { return piece.width; });
      bool single = run != runs.end() && run->width * run->count == *copy;
      whole = !single && !storage;
      if (whole)
        runs.assign(1, {source, 0, *copy, 0, kind});
      if (end <= last)
        part(last);
      uint64_t copies = single || whole ? end - begin : 1;
      for (uint64_t n = end; n > begin; n -= copies)
        for (BitPiece piece : runs) {
          piece.resultLow += resultLow + (n - copies) * *copy - low;
          if (piece.width)
            piece.count *= copies;
          pieces.push_back(piece);
        }
      if (first < begin)
        part(first);
      return;
    }
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(op)) {
      auto total = span(op);
      auto children = getChildren(op);
      if (!total || children.empty())
        return leaf();
      Type pattern;
      if (isa<semantic::SVSimpleAssignmentPatternExpressionOp>(op)) {
        auto type = queryNormalizedSemanticType(op);
        if (failed(type))
          return leaf();
        pattern = *type;
      }
      bool unpacked = pattern && !sim::getPackedWidth(pattern);
      // A pattern with one operand can have the type of that element.
      bool aggregate = pattern && (unpacked || children.size() != 1);
      if (aggregate &&
          (!sim::isAggregateType(pattern) ||
           sim::getAggregateNumElements(pattern) != children.size()))
        return leaf();
      uint64_t start = *total;
      size_t before = pieces.size();
      for (auto [ordinal, child] : llvm::enumerate(children)) {
        Operation *operand = getPatternOperand(child);
        auto size = span(operand);
        if (unpacked) {
          // Unpacked storage starts with the first element.
          auto element =
              sim::getAggregateProvenanceSubelement(pattern, ordinal);
          if (!element || size != element->second) {
            pieces.truncate(before);
            return leaf();
          }
          start = element->first;
        } else if (!size || *size > start) {
          pieces.truncate(before);
          return leaf();
        } else {
          start -= *size;
        }
        size_t first = pieces.size();
        BitPiece piece = selectBitsOf(operand, start, *size, low, width);
        self(self, operand, piece.low, piece.width, resultLow + piece.resultLow,
             kind);
        // An element takes a value of its own type (10.9). The conversion of
        // an operand that is written stands only here.
        Type element = aggregate
                           ? sim::getAggregateElementType(pattern, ordinal)
                           : pattern;
        auto type = queryNormalizedSemanticType(operand);
        if (element && succeeded(type) && sim::getPackedWidth(element) &&
            !sim::containsFourStateLeaf(element) &&
            sim::containsFourStateLeaf(*type))
          convertFrom(first);
      }
      if (!unpacked && start) {
        pieces.truncate(before);
        return leaf();
      }
      return;
    }
    if (isa<semantic::SVConversionExpressionOp>(op)) {
      auto children = getChildren(op);
      if (children.size() == 1 && span(children.front()) == span(op)) {
        auto from = queryNormalizedSemanticType(children.front());
        auto to = queryNormalizedSemanticType(op);
        size_t before = pieces.size();
        self(self, children.front(), low, width, resultLow, kind);
        if (succeeded(from) && succeeded(to) &&
            sim::containsFourStateLeaf(*from) &&
            !sim::containsFourStateLeaf(*to))
          convertFrom(before);
        return;
      }
      return leaf();
    }
    if (!isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(op) ||
        !selectsPart(op))
      return leaf();
    auto children = getChildren(op);
    Operation *base = children.front();
    auto source = span(base);
    auto types = getSelectTypes(op);
    if (!source || !types)
      return leaf();
    if (auto u = dyn_cast<sim::PackedUnionType>(types->source);
        u && u.getIsTagged())
      return leaf();
    if (isa<semantic::SVMemberAccessExpressionOp>(op) ||
        !sim::getPackedWidth(types->source)) {
      bool toBits = false;
      if (auto window = getStaticSelectWindow(op, *types, evaluate, &toBits)) {
        // The member access of a variable converts the bits itself.
        if (toBits && !storage && !getSelectedAggregate(op))
          return leaf();
        size_t before = pieces.size();
        self(self, base, window->first + low, width, resultLow, kind);
        // Without storage, only a packed operand has bits to select.
        if (!storage &&
            llvm::any_of(
                ArrayRef(pieces).drop_front(before), [](const BitPiece &piece) {
                  if (!piece.width || !piece.operand)
                    return false;
                  auto type = queryNormalizedSemanticType(piece.operand);
                  return failed(type) || !sim::getPackedWidth(*type);
                })) {
          pieces.truncate(before);
          return leaf();
        }
        if (toBits)
          convertFrom(before);
        return;
      }
      if (isa<semantic::SVMemberAccessExpressionOp>(op) ||
          !isa<sim::UnpackedArrayType>(types->source))
        return leaf();
    }
    // An index with a run-time call has no value here, so a read keeps its
    // evaluation at the boundary of the value. For storage, continue into the
    // selectable base to get its reach.
    if (hasUnresolvedIndex(op, evaluate)) {
      if (storage)
        return self(self, base, 0, width ? *source : 0, 0, Kind::Unresolved);
      if (op == expression)
        kind = Kind::Unresolved;
      return leaf();
    }
    // A two-state operand has zeroes in its missing positions even
    // inside a four-state concatenation (11.5.1).
    auto missing = [&](uint64_t size, uint64_t offset) {
      if (size)
        pieces.push_back({nullptr, 0, size, resultLow + offset, Kind::Missing,
                          !sim::containsFourStateLeaf(types->result)});
    };
    auto start = getSelectOffset(op, types->source, types->result, evaluate);
    if (!start) {
      // An index with unknown bits selects nothing.
      missing(width, 0);
      return self(self, base, 0, 0, 0, kind);
    }
    *start += low;
    uint64_t below = start->isNegative() ? (-*start).getLimitedValue(width) : 0;
    uint64_t begin = below ? 0 : start->getLimitedValue(*source);
    uint64_t count = std::min(width - below, *source - begin);
    missing(width - below - count, below + count);
    self(self, base, begin, count, resultLow + below, kind);
    missing(below, 0);
  };
  if (auto width = span(expression))
    visit(visit, expression, 0, *width, 0, Kind::Mapped);
  return pieces;
}

bool resolvesBits(ArrayRef<BitPiece> pieces, Operation *expression) {
  return !pieces.empty() && llvm::none_of(pieces, [&](const BitPiece &piece) {
    return piece.kind == BitPiece::Kind::Unresolved ||
           piece.operand == expression;
  });
}

Operation *getMutatedReceiver(Operation *operation) {
  auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);
  // Array and string methods are system calls. The explicit built-in
  // marker is optional on a system call (7.12, 6.16).
  if (!call || (!call.getIsBuiltinMethod() && !call.getIsSystemCall()) ||
      !analysis::SourcePurityAnalysis::mutatesReceiver(call.getCalleeName()))
    return nullptr;
  SmallVector<Operation *> children = getChildren(call);
  if (children.empty())
    return nullptr;
  return call.getHasIteratorExpression() ? children.back()
                                         : children.front();
}

bool returnsElement(semantic::SVCallExpressionOp method) {
  return method.getCalleeName().starts_with("pop_");
}

std::optional<SelectTypes> getSelectTypes(Operation *op) {
  bool member = isa<semantic::SVMemberAccessExpressionOp>(op);
  bool element = isa<semantic::SVElementSelectExpressionOp>(op);
  if (!member && !element && !isa<semantic::SVRangeSelectExpressionOp>(op))
    return std::nullopt;
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != (member ? 1u : element ? 2u : 3u))
    return std::nullopt;
  // The coverpoint or cross g.cp of g.cp.option.weight is no storage and has no
  // simulation type to ask for.
  for (Operation *node : {children.front(), op}) {
    auto type = node->getAttrOfType<TypeAttr>("semantic_type");
    if (type && isa<semantic::VoidType>(type.getValue()))
      return std::nullopt;
  }
  FailureOr<Type> sourceType = queryNormalizedSemanticType(children.front());
  FailureOr<Type> resultType = queryNormalizedSemanticType(op);
  if (failed(sourceType) || failed(resultType))
    return std::nullopt;
  return SelectTypes{*sourceType, *resultType};
}

std::optional<std::pair<uint64_t, uint64_t>>
getStaticSelectWindow(Operation *op, IndexEvaluator evaluate, bool *toBits) {
  std::optional<SelectTypes> types = getSelectTypes(op);
  return types ? getStaticSelectWindow(op, *types, evaluate, toBits)
               : std::nullopt;
}

std::optional<std::pair<uint64_t, uint64_t>>
getStaticSelectWindow(Operation *op, const SelectTypes &types,
                      IndexEvaluator evaluate, bool *toBits) {
  auto [sourceType, resultType] = types;
  auto width = sim::getElementStorageSpan(resultType);
  if (!width)
    return std::nullopt;
  if (isa<semantic::SVMemberAccessExpressionOp>(op)) {
    auto ordinal = op->getAttrOfType<IntegerAttr>("field_ordinal");
    if (!ordinal || ordinal.getValue().isNegative() ||
        ordinal.getValue().getActiveBits() > 32)
      return std::nullopt;
    auto field = sim::getAggregateProvenanceSubelement(
        sourceType, ordinal.getValue().getZExtValue());
    if (!field)
      return std::nullopt;
    if (toBits && sim::getPackedWidth(sourceType) &&
        sim::containsFourStateLeaf(sourceType) &&
        !sim::containsFourStateLeaf(resultType))
      *toBits = true;
    return std::pair{field->first, *width};
  }
  if (auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(op);
    if (children.size() != 3)
      return std::nullopt;
    if (range.getSelectionKind() == semantic::SVRangeSelectionKind::Simple) {
      if (!getElaboratedConstantSpelling(children[1]) ||
          !getElaboratedConstantSpelling(children[2]))
        return std::nullopt;
    } else if (!evaluate(children[1])) {
      return std::nullopt;
    }
  } else if (!llvm::all_of(llvm::drop_begin(getChildren(op)), evaluate)) {
    return std::nullopt;
  }
  if (auto array = dyn_cast<sim::UnpackedArrayType>(sourceType)) {
    auto first = getConstantElement(op, array, resultType, evaluate);
    if (!first)
      return std::nullopt;
    auto selected = sim::getAggregateProvenanceSubelement(array, *first);
    if (!selected)
      return std::nullopt;
    return std::pair{selected->first, *width};
  }
  auto low = getSelectOffset(op, sourceType, resultType, evaluate);
  auto sourceWidth = sim::getPackedWidth(sourceType);
  if (!low || !sourceWidth || *width > *sourceWidth || low->isNegative() ||
      low->ugt(*sourceWidth - *width))
    return std::nullopt;
  return std::pair{low->getZExtValue(), *width};
}

bool canHoldEvents(Type type) {
  if (Type element = sim::getContainerElement(type))
    return canHoldEvents(element);
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return canHoldEvents(array.getElementType());
  if (!isa<sim::UnpackedStructType>(type))
    return holdsEvent(type);
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (canHoldEvents(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

Type getHeldContainer(Type type, uint64_t offset,
                      SmallVectorImpl<int64_t> &path) {
  while (!sim::getContainerElement(type)) {
    if (!isa<sim::UnpackedStructType, sim::UnpackedArrayType>(type))
      return {};
    unsigned index = 0, count = sim::getAggregateNumElements(type);
    if (auto stride = sim::getArrayElementStorageStride(type);
        stride && *stride)
      index = std::min<uint64_t>(offset / *stride, count);
    std::optional<std::pair<uint64_t, uint64_t>> part;
    for (; index < count; ++index) {
      part = sim::getAggregateProvenanceSubelement(type, index);
      if (!part || offset - part->first < part->second)
        break;
    }
    if (index == count || !part)
      return {};
    path.push_back(index);
    offset -= part->first;
    type = sim::getAggregateElementType(type, index);
  }
  return offset ? Type() : type;
}

/// The bit vector of a constant packed integral expression, or nullopt if the
/// value cannot be established with certainty (IEEE 1800-2023 11.4.12).
static std::optional<APInt> getConstantPackedBits(Operation *expression) {
  std::optional<unsigned> width = packedSemanticWidth(expression);
  if (!width || !*width || *width > 4096 * 8)
    return std::nullopt;
  if (isa<semantic::SVStringLiteralOp>(expression)) {
    auto text = expression->getAttrOfType<StringAttr>("constant_value");
    if (!text)
      return std::nullopt;
    StringRef bytes = text.getValue();
    if (bytes.empty())
      return APInt::getZero(*width);
    if (bytes.size() * 8 != *width)
      return std::nullopt;
    APInt result(*width, 0);
    for (unsigned char ch : bytes) {
      result <<= 8;
      result |= ch;
    }
    return result;
  }
  if (std::optional<StringRef> spelling = getConstantSpelling(expression)) {
    auto value =
        parseSVInteger(*spelling, *width, getSemanticLocation(expression));
    if (failed(value) || !value->unknown.isZero())
      return std::nullopt;
    return value->value;
  }
  SmallVector<Operation *> children = getChildren(expression);
  if (isa<semantic::SVConcatenationExpressionOp>(expression)) {
    APInt result(*width, 0);
    unsigned total = 0;
    for (Operation *child : children) {
      auto part = getConstantPackedBits(child);
      if (!part || total + part->getBitWidth() > *width)
        return std::nullopt;
      if (total)
        result <<= part->getBitWidth();
      result |= part->zextOrTrunc(*width);
      total += part->getBitWidth();
    }
    return total == *width ? std::optional(result) : std::nullopt;
  }
  if (isa<semantic::SVReplicationExpressionOp>(expression)) {
    if (children.size() != 2)
      return std::nullopt;
    auto count = getConstantIndex(children.front());
    if (!count || count->isZero() || count->ugt(4096 * 8))
      return std::nullopt;
    auto part = getConstantPackedBits(children.back());
    if (!part)
      return std::nullopt;
    uint64_t copies = count->getZExtValue();
    unsigned partWidth = part->getBitWidth();
    if (copies * uint64_t(partWidth) != *width)
      return std::nullopt;
    APInt result(*width, 0);
    APInt wide = part->zextOrTrunc(*width);
    for (uint64_t i = 0; i < copies; ++i) {
      if (i)
        result <<= partWidth;
      result |= wide;
    }
    return result;
  }
  if (isa<semantic::SVConversionExpressionOp>(expression) &&
      children.size() == 1) {
    auto inner = getConstantPackedBits(children.front());
    if (!inner)
      return std::nullopt;
    if (inner->getBitWidth() >= *width)
      return inner->trunc(*width);
    auto signedAttr = children.front()->getAttrOfType<BoolAttr>("is_signed");
    if (!signedAttr)
      return std::nullopt;
    return signedAttr.getValue() ? inner->sext(*width) : inner->zext(*width);
  }
  return std::nullopt;
}

/// The bytes of a constant string or of a packed value that converts to one.
/// Integral concatenations and replications form their packed value before
/// converting to bytes; the conversion leaves out zero bytes (5.9, 6.16,
/// 11.4.12).
static std::optional<std::string> getConstantBytes(Operation *expression) {
  auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
  if (!type)
    return std::nullopt;
  if (isa<semantic::SVStringLiteralOp>(expression)) {
    auto text = expression->getAttrOfType<StringAttr>("constant_value");
    return text ? std::optional(text.str()) : std::nullopt;
  }
  const bool isString = isa<semantic::StringType>(type.getValue());
  SmallVector<Operation *> children = getChildren(expression);
  if (isString) {
    if (isa<semantic::SVConcatenationExpressionOp>(expression)) {
      std::string bytes;
      for (Operation *child : children) {
        auto part = getConstantBytes(child);
        if (!part)
          return std::nullopt;
        bytes += *part;
      }
      return bytes;
    }
    if (isa<semantic::SVReplicationExpressionOp>(expression)) {
      auto count = children.size() == 2 ? getConstantIndex(children.front())
                                        : std::nullopt;
      auto part = count ? getConstantBytes(children.back()) : std::nullopt;
      if (!part || count->ugt(4096) ||
          (!part->empty() && count->getZExtValue() > 4096 / part->size()))
        return std::nullopt;
      std::string bytes;
      for (uint64_t copy = count->getZExtValue(); copy; --copy)
        bytes += *part;
      return bytes;
    }
    if (isa<semantic::SVConversionExpressionOp>(expression))
      return children.size() == 1 ? getConstantBytes(children.front())
                                  : std::nullopt;
    // A parameter has its text.
    auto text = sim::get<sim::metadata::ConstantValue>(expression);
    return text ? std::optional(text.str()) : std::nullopt;
  }
  std::optional<APInt> bits = getConstantPackedBits(expression);
  if (!bits)
    return std::nullopt;
  std::string bytes;
  for (unsigned byte = llvm::divideCeil(bits->getBitWidth(), 8); byte--;)
    bytes.push_back(
        static_cast<char>(bits->lshr(8 * byte).zextOrTrunc(8).getZExtValue()));
  return bytes;
}

/// Whether the spelled value of `index` has X or Z bits.
static bool isUnknownIndex(Operation *index) {
  std::optional<StringRef> spelling = getConstantSpelling(index);
  std::optional<unsigned> width = packedSemanticWidth(index);
  if (!spelling || !width)
    return false;
  auto value = parseSVInteger(*spelling, *width, getSemanticLocation(index));
  return succeeded(value) && !value->unknown.isZero();
}

/// The key of the element that `index` selects in a queue, dynamic or
/// associative array of type `array`, or null if the index is not constant.
/// `nothing` is set if no array of this type can have such an element.
static Attribute getElementKey(Operation *index, Type array, bool &nothing) {
  MLIRContext *context = index->getContext();
  auto assoc = dyn_cast<sim::AssocArrayType>(array);
  if (!assoc) {
    std::optional<APInt> value = getConstantIndex(index);
    if (!value && !isUnknownIndex(index))
      return {};
    if (!value || value->isNegative() || !value->isSignedIntN(64)) {
      nothing = true;
      return UnitAttr::get(context);
    }
    return IntegerAttr::get(IntegerType::get(context, 64),
                            value->sextOrTrunc(64));
  }
  Type keyType = assoc.getKeyType();
  if (isa<sim::StringType>(keyType)) {
    std::optional<std::string> text = getConstantBytes(index);
    if (!text)
      return {};
    llvm::erase(*text, '\0');
    return StringAttr::get(context, *text);
  }
  // An index with X or Z bits is invalid even if the conversion to the index
  // type would drop them (7.8.4, 7.8.6).
  auto implicit = index->getAttrOfType<BoolAttr>("is_implicit");
  if (isUnknownIndex(index) ||
      (isa<semantic::SVConversionExpressionOp>(index) && implicit &&
       implicit.getValue() && getChildren(index).size() == 1 &&
       isUnknownIndex(getChildren(index).front())))
    return UnitAttr::get(context);
  std::optional<APInt> value = getConstantIndex(index);
  std::optional<unsigned> width = assoc.getWildcardIndex()
                                      ? packedSemanticWidth(index)
                                      : sim::getPackedWidth(keyType);
  if (!value || !width || !*width)
    return {};
  // A wildcard index keeps its own width and is unsigned (7.8.1).
  return IntegerAttr::get(IntegerType::get(context, *width),
                          value->sextOrTrunc(*width));
}

/// The part of a fixed value that a select with constant bounds names, where
/// some of it can lie outside of the value. The width is 0 if all of it does.
static std::optional<std::pair<uint64_t, uint64_t>>
clipSelectWindow(Operation *select, const SelectTypes &types) {
  if (isa<semantic::SVMemberAccessExpressionOp>(select) ||
      !(isa<sim::UnpackedArrayType>(types.source) ||
        sim::getPackedWidth(types.source)))
    return std::nullopt;
  // Simple bounds are elaborated, and the result type already gives the
  // width. Only the address can be a run-time expression (11.5.1).
  if (Operation *index = getSelectIndex(select); index && isUnknownIndex(index))
    return std::pair<uint64_t, uint64_t>();
  std::optional<APInt> low =
      getSelectOffset(select, types.source, types.result, getConstantIndex);
  std::optional<uint64_t> width = sim::getElementStorageSpan(types.result);
  std::optional<uint64_t> span = sim::getElementStorageSpan(types.source);
  if (!low || !width || !span)
    return std::nullopt;
  unsigned bits = std::max(low->getBitWidth(), 64u) + 2;
  APInt begin = low->sext(bits), end = begin + APInt(bits, *width);
  begin = llvm::APIntOps::smax(begin, APInt(bits, 0));
  end = llvm::APIntOps::smin(end, APInt(bits, *span));
  if (end.sle(begin))
    return std::pair<uint64_t, uint64_t>();
  return std::pair(begin.getZExtValue(), (end - begin).getZExtValue());
}

VariableRead nameVariableRead(Operation *select, Operation *name,
                              Operation **prefix) {
  VariableRead read;
  if (prefix)
    *prefix = name;
  SmallVector<Operation *> selects;
  for (; select != name; select = getChildren(select).front())
    selects.push_back(select);
  if (selects.empty())
    return read;
  auto typeOf = [](Operation *op) {
    auto type = op->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || isa<semantic::VoidType, semantic::ClassHandleType,
                     semantic::VirtualInterfaceType>(type.getValue()))
      return Type();
    FailureOr<Type> normalized = queryNormalizedSemanticType(op);
    return succeeded(normalized) ? *normalized : Type();
  };
  // A tagged union is read with its tag, so an array in it is no part that can
  // be found alone (11.9).
  bool inUnion = false;
  Type source = typeOf(name);
  for (Operation *part : llvm::reverse(selects)) {
    if (!source)
      break;
    SmallVector<Operation *> children = getChildren(part);
    Type result;
    if (sim::getContainerElement(source)) {
      if (inUnion || children.size() != 2 ||
          !isa<semantic::SVElementSelectExpressionOp>(part))
        break;
      Attribute key = getElementKey(children[1], source, read.nothing);
      if (!key)
        break;
      read.parts.back().width = 64;
      read.keys.push_back(key);
      read.parts.push_back({0, UINT64_MAX});
      result = part == selects.front() ? Type() : typeOf(part);
    } else {
      auto type = part->getAttrOfType<TypeAttr>("semantic_type");
      if (!type || isa<semantic::VoidType>(type.getValue()) ||
          children.size() !=
              (isa<semantic::SVMemberAccessExpressionOp>(part)    ? 1u
               : isa<semantic::SVElementSelectExpressionOp>(part) ? 2u
                                                                  : 3u))
        break;
      FailureOr<Type> selected = queryNormalizedSemanticType(part);
      if (failed(selected))
        break;
      SelectTypes types{source, *selected};
      SensitivityRead &last = read.parts.back();
      std::optional<uint64_t> span = last.width == UINT64_MAX
                                         ? sim::getProvenanceSpan(source)
                                         : std::optional(last.width);
      bool toBits = false;
      auto window =
          getStaticSelectWindow(part, types, getConstantIndex, &toBits);
      if (!window && (!read.keys.empty() ||
                      isa<semantic::SVRangeSelectExpressionOp>(part)))
        window = clipSelectWindow(part, types);
      if (!window || !span || window->first > *span ||
          window->second > *span - window->first)
        break;
      last.offset += window->first;
      last.width = window->second;
      last.toBits |= toBits;
      read.nothing |= window->second == 0;
      inUnion |= isa<sim::UnpackedUnionType>(source);
      if (!isa<semantic::ClassHandleType, semantic::VirtualInterfaceType>(
              type.getValue()))
        result = *selected;
    }
    source = result;
    if (prefix)
      *prefix = part;
  }
  return read;
}

sim::VariableReadAttr encodeVariableRead(MLIRContext *context,
                                         const VariableRead &read) {
  SmallVector<int64_t> parts;
  for (const SensitivityRead &part : read.parts) {
    int64_t width = part.width == UINT64_MAX
                        ? std::numeric_limits<int64_t>::max()
                        : static_cast<int64_t>(part.width);
    llvm::append_values(parts, static_cast<int64_t>(part.offset),
                        part.toBits ? -width : width);
  }
  return sim::VariableReadAttr::get(
      context, DenseI64ArrayAttr::get(context, parts),
      read.keys.empty() ? ArrayAttr() : ArrayAttr::get(context, read.keys));
}

static SensitivityRead decodePart(int64_t offset, int64_t width) {
  SensitivityRead part = SensitivityRead::decode(offset, width);
  if (part.width == static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
    part.width = UINT64_MAX;
  return part;
}

VariableRead decodeVariableRead(sim::VariableReadAttr attribute) {
  VariableRead read;
  read.parts.clear();
  ArrayRef<int64_t> parts = attribute.getParts();
  for (size_t part = 0; part < parts.size(); part += 2)
    read.parts.push_back(decodePart(parts[part], parts[part + 1]));
  if (ArrayAttr keys = attribute.getKeys())
    read.keys.assign(keys.begin(), keys.end());
  return read;
}

FailureOr<std::optional<TwoStatePattern>>
getTwoStatePattern(Operation *operation, unsigned width) {
  PatternResult bits = patternBits(operation, width);
  if (failed(bits) || !*bits || (**bits).unknown.isZero())
    return failed(bits) ? PatternResult(failure())
                        : PatternResult(std::optional<TwoStatePattern>{});
  return bits;
}

void copyConstantSymbolValue(Operation *reference, Operation *symbol) {
  if (auto constant = symbol->getAttrOfType<StringAttr>("constant_value"))
    sim::set<sim::metadata::ConstantValue>(reference, constant);
  if (auto pattern = symbol->getAttrOfType<StringAttr>("two_state_pattern"))
    reference->setAttr("two_state_pattern", pattern);
}

std::optional<unsigned> getUnsizedUnknownFillWidth(Operation *operation) {
  auto literal = dyn_cast<semantic::SVIntegerLiteralOp>(operation);
  if (!literal)
    return std::nullopt;
  auto declaredUnsized =
      operation->getAttrOfType<BoolAttr>("is_declared_unsized");
  if (!declaredUnsized || !declaredUnsized.getValue())
    return std::nullopt;
  FailureOr<Type> type = queryNormalizedSemanticType(operation);
  if (failed(type))
    return std::nullopt;
  Type scalar = sim::getPackedScalarType(*type);
  std::optional<unsigned> width =
      scalar ? sim::getPackedWidth(scalar) : std::nullopt;
  if (!width)
    return std::nullopt;
  FailureOr<ParsedConstant> parsed = parseSVInteger(
      literal.getConstantValue(), *width, getSemanticLocation(operation));
  if (failed(parsed) || !parsed->unknown.isSignBitSet())
    return std::nullopt;
  return width;
}

std::optional<int64_t> getTypeReferenceIdentity(Operation *operation) {
  if (!isa<semantic::SVTypeReferenceExpressionOp>(operation))
    return std::nullopt;
  auto identity =
      operation->getAttrOfType<IntegerAttr>(typeReferenceIdentityAttrName);
  if (!identity)
    return std::nullopt;
  return identity.getInt();
}

Attribute foldConstantValue(Value value) {
  llvm::DenseMap<Value, Attribute> constants;
  llvm::DenseSet<Value> active;
  std::function<Attribute(Value)> foldValue = [&](Value current) -> Attribute {
    if (auto found = constants.find(current); found != constants.end())
      return found->second;
    if (!active.insert(current).second)
      return {};

    auto finish = [&](Attribute result) {
      active.erase(current);
      if (result)
        constants.try_emplace(current, result);
      return result;
    };

    Attribute direct;
    if (matchPattern(current, m_Constant(&direct)))
      return finish(direct);

    auto result = dyn_cast<OpResult>(current);
    if (!result)
      return finish({});
    Operation *producer = result.getOwner();
    SmallVector<Attribute> operands;
    operands.reserve(producer->getNumOperands());
    for (Value operand : producer->getOperands()) {
      Attribute constant = foldValue(operand);
      if (!constant)
        return finish({});
      operands.push_back(constant);
    }

    SmallVector<OpFoldResult> folded;
    if (failed(producer->fold(operands, folded)) ||
        folded.size() != producer->getNumResults())
      return finish({});
    OpFoldResult replacement = folded[result.getResultNumber()];
    if (!replacement)
      return finish({});
    if (auto attribute = dyn_cast<Attribute>(replacement))
      return finish(attribute);
    Value replacementValue = cast<Value>(replacement);
    if (replacementValue == current)
      return finish({});
    return finish(foldValue(replacementValue));
  };
  return foldValue(value);
}

std::optional<bool> foldConstantTruth(Value value) {
  auto integer = dyn_cast_or_null<IntegerAttr>(foldConstantValue(value));
  if (!integer)
    return std::nullopt;
  return !integer.getValue().isZero();
}

std::optional<StringRef> getStaticNamedPath(Operation *op) {
  if (auto named = dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto hier =
          dyn_cast_or_null<semantic::SVHierarchicalValueExpressionOp>(op))
    return hier.getReferencedPath();
  return std::nullopt;
}

std::optional<BindingReference> getBindingReference(Operation *node) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(node))
    return BindingReference{named.getReferencedPath(),
                            named.getReferencedSymbol()};
  if (auto hierarchical =
          dyn_cast<semantic::SVHierarchicalValueExpressionOp>(node))
    return BindingReference{hierarchical.getReferencedPath(),
                            hierarchical.getReferencedSymbol()};
  if (auto declaration = dyn_cast<semantic::SVVariableDeclStatementOp>(node))
    return BindingReference{declaration.getReferencedPath(),
                            declaration.getReferencedSymbol()};
  if (auto pattern = dyn_cast<semantic::SVVariablePatternOp>(node))
    return BindingReference{pattern.getReferencedPath(),
                            pattern.getReferencedSymbol()};
  if (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(node);
      member && sim::has<sim::metadata::StaticClassProperty>(member))
    return BindingReference{member.getReferencedPath(),
                            member.getReferencedSymbol()};
  if (auto instance = dyn_cast<semantic::SVAssertionInstanceExpressionOp>(node);
      instance && isa<semantic::SequenceType>(instance.getSemanticType()))
    return BindingReference{instance.getReferencedPath(),
                            instance.getReferencedSymbol()};
  if (node->hasAttr(clockingBlockEventAttrName)) {
    auto path = node->getAttrOfType<StringAttr>(clockingEventPathAttrName);
    auto symbol =
        node->getAttrOfType<SymbolRefAttr>(clockingEventSymbolAttrName);
    if (path && symbol)
      return BindingReference{path, symbol};
  }
  return std::nullopt;
}

ClockingVariablePaths getClockingVariablePaths(Operation *node) {
  auto path = node->getAttrOfType<StringAttr>("referenced_path");
  return {node->getAttrOfType<StringAttr>(clockingSourcePathAttrName),
          node->getAttrOfType<StringAttr>(clockingEventPathAttrName),
          node->getAttrOfType<StringAttr>(clockingEventRawPathAttrName),
          path ? getClockingSamplePath(path) : std::string{}};
}

/// A procedural event can subscribe to a fixed select, even if the runtime
/// value of its constant index is folded later. The two-state importer keeps
/// Slang's four-state value for elaboration uses only. Prove invariance from
/// the operands and let ordinary expression lowering calculate the index in
/// its execution domain (1800-2023 6.11.2, 9.4.2, 11.5.1).
static bool isInvariantSelectIndex(Operation *index) {
  if (index->hasAttr("sdf_annotated_specparam"))
    return false;
  if (index->hasAttr(observableIndexCallAttrName))
    return false;
  if (getConstantSpelling(index))
    return true;
  if (!index->hasAttr(elaboratedConstantAttrName))
    return false;
  if (!isa<semantic::SVBinaryExpressionOp, semantic::SVConditionalExpressionOp,
           semantic::SVConversionExpressionOp>(index))
    return false;
  auto children = getChildren(index);
  return !children.empty() && llvm::all_of(children, isInvariantSelectIndex);
}

static ObserverReads getClockingSlice(Operation *expression) {
  // IEEE 1800-2023 14.15 applies to selects of the sampled value. Stop at
  // the clockvar itself, before the receiver of a virtual interface access
  // or the source expression of an input.
  SmallVector<Operation *> indices;
  Operation *base = expression;
  while (!base->hasAttr(clockingVariableAttrName) &&
         !base->hasAttr("virtual_interface_clocking")) {
    auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(base);
    bool element = isa<semantic::SVElementSelectExpressionOp>(base);
    if (!range && !element && !isa<semantic::SVMemberAccessExpressionOp>(base))
      return {expression, {}};
    SmallVector<Operation *> children = getChildren(base);
    if (children.empty())
      return {expression, {}};
    if (Operation *index = getSelectIndex(base))
      indices.push_back(index);
    base = children.front();
  }
  std::reverse(indices.begin(), indices.end());
  return {base, std::move(indices)};
}

void prepareClockingIndices(Operation *primary) {
  // Copying parameter values into a code unit can expose more constants,
  // particularly in two-state mode. Both copies must use the same ABI.
  for (Operation *index : getClockingSlice(primary).indices)
    if (!isInvariantSelectIndex(index))
      sim::mark<sim::metadata::ClockingIndex>(index);
}

ObserverReads getObserverReads(Operation *expression) {
  auto reads = getClockingSlice(expression);
  llvm::erase_if(reads.indices, [](Operation *index) {
    return !sim::has<sim::metadata::ClockingIndex>(index);
  });
  if (reads.indices.empty())
    reads.root = expression;
  return reads;
}

bool isIncrementOrDecrement(semantic::SVUnaryOperator kind) {
  return kind == semantic::SVUnaryOperator::Preincrement ||
         kind == semantic::SVUnaryOperator::Postincrement ||
         kind == semantic::SVUnaryOperator::Predecrement ||
         kind == semantic::SVUnaryOperator::Postdecrement;
}

bool mayHaveEffect(Operation *expression) {
  return expression
      ->walk([](Operation *op) {
        // Even a call that only reads, such as $ftell, may see what another
        // expression changes. The time stays fixed.
        auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
        auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op);
        const bool effect =
            call    ? !call.getIsSystemCall() ||
                          !llvm::is_contained({"$time", "$stime", "$realtime"},
                                              call.getCalleeName())
            : unary ? isIncrementOrDecrement(unary.getOperatorKind())
                    : isa<semantic::SVAssignmentExpressionOp>(op);
        return effect ? WalkResult::interrupt() : WalkResult::advance();
      })
      .wasInterrupted();
}

Operation *getSelectChain(Operation *op, SmallVectorImpl<Operation *> &chain) {
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(op);
    if (children.empty())
      break;
    auto type = children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || isa<semantic::VirtualInterfaceType>(type.getValue()))
      break;
    chain.push_back(op);
    op = children.front();
  }
  return op;
}

SmallVector<Operation *> getEffectfulSelectors(Operation *expression) {
  SmallVector<Operation *> chain, selectors;
  Operation *base = getSelectChain(expression, chain);
  if (isa<semantic::SVMemberAccessExpressionOp>(base))
    selectors.push_back(getChildren(base).front());
  for (Operation *select : llvm::reverse(chain))
    if (Operation *index = getSelectIndex(select))
      selectors.push_back(index);
  llvm::erase_if(selectors,
                 [](Operation *operand) { return !mayHaveEffect(operand); });
  return selectors;
}

bool isConstCast(Operation *expression) {
  auto constant = expression->getAttrOfType<BoolAttr>("is_const_cast");
  return constant && constant.getValue();
}

bool isAddressableExpression(Operation *operation) {
  if (denotesClockingEvent(operation))
    return operation->hasAttr(clockingEventPathAttrName);
  // A clocking variable reads the value its clocking block sampled, not
  // storage (IEEE 1800-2023 14.13).
  if (operation->hasAttr(clockingVariableAttrName) ||
      operation->hasAttr("virtual_interface_clocking"))
    return false;
  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(operation))
    return true;
  if (isa<semantic::SVMemberAccessExpressionOp>(operation)) {
    SmallVector<Operation *> children = getChildren(operation);
    return !children.empty() && isAddressableExpression(children.front());
  }
  if (!isa<semantic::SVElementSelectExpressionOp,
           semantic::SVRangeSelectExpressionOp>(operation))
    return false;
  SmallVector<Operation *> children = getChildren(operation);
  size_t expected =
      isa<semantic::SVElementSelectExpressionOp>(operation) ? 2u : 3u;
  if (children.size() != expected || !isAddressableExpression(children.front()))
    return false;
  if (auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(operation)) {
    if (range.getSelectionKind() == semantic::SVRangeSelectionKind::Simple)
      return !children[1]->hasAttr("sdf_annotated_specparam") &&
             !children[2]->hasAttr("sdf_annotated_specparam") &&
             getElaboratedConstantSpelling(children[1]).has_value() &&
             getElaboratedConstantSpelling(children[2]).has_value();
    // Indexed part-select width is a mandatory constant expression (11.5.1).
    return isInvariantSelectIndex(children[1]);
  }
  return isInvariantSelectIndex(children[1]);
}

Operation *getTimingConditionOperand(Operation *operation, int32_t predicate) {
  auto peelImplicitConversions = [](Operation *operand) {
    while (auto conversion =
               dyn_cast_or_null<semantic::SVConversionExpressionOp>(operand)) {
      BoolAttr isImplicit = conversion->getAttrOfType<BoolAttr>("is_implicit");
      if (isImplicit && !isImplicit.getValue())
        break;
      SmallVector<Operation *> children = getChildren(conversion);
      if (children.size() != 1)
        break;
      operand = children.front();
    }
    return operand;
  };

  operation = peelImplicitConversions(operation);
  if (!operation || predicate == 0 || isAddressableExpression(operation))
    return operation;
  SmallVector<Operation *> children = getChildren(operation);
  if (children.empty())
    return operation;
  // IEEE 1800-2017 31.7 restricts the frozen outer forms to `~` and a
  // comparison with scalar 0/1. Their first child is the expression whose
  // LSB is sampled; the outer operator is represented by `predicate`.
  return peelImplicitConversions(children.front());
}

bool isUnboundedEndpoint(Operation *operation) {
  while (isa<semantic::SVConversionExpressionOp>(operation)) {
    SmallVector<Operation *> children = getChildren(operation);
    if (children.size() != 1)
      return false;
    operation = children.front();
  }
  if (isa<semantic::SVUnboundedLiteralOp>(operation))
    return true;
  auto semanticType = operation->getAttrOfType<TypeAttr>("semantic_type");
  return semanticType && isa<semantic::UnboundedType>(semanticType.getValue());
}

bool containsEventHandle(Type type) {
  AttrTypeWalker walker;
  walker.addWalk([](semantic::EventType) { return WalkResult::interrupt(); });
  // What a handle refers to is no part of the value.
  walker.addWalk([](semantic::ClassHandleType) { return WalkResult::skip(); });
  return walker.walk(type).wasInterrupted();
}

bool containsUnboundedLiteral(Operation *operation) {
  bool found = false;
  operation->walk([&](semantic::SVUnboundedLiteralOp) {
    found = true;
    return WalkResult::interrupt();
  });
  return found;
}

uint64_t stableCodeUnitID(StringRef key) {
  uint64_t hash = talos_stable_hash(key.data(), key.size());
  hash &= static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
  return hash == 0 ? 1 : hash;
}

std::string functionalSemanticIdentity(Operation *operation) {
  std::string identity;
  llvm::raw_string_ostream stream(identity);
  stream << operation->getName() << '|';
  StringRef hierarchy = getHierarchyName(operation);
  StringRef name = getDebugName(operation);
  stream << hierarchy << '|' << name << '|';
  auto appendAttribute = [&](StringRef key) {
    if (Attribute attribute = operation->getAttr(key)) {
      stream << key << '=';
      attribute.print(stream);
      stream << '|';
    }
  };
  bool hasCanonicalSource = operation->hasAttr("source_range");
  appendAttribute("source_range");
  appendAttribute("original_source_range");
  if (auto frames =
          operation->getAttrOfType<ArrayAttr>("macro_expansion_stack")) {
    for (Attribute value : frames) {
      auto frame = dyn_cast<DictionaryAttr>(value);
      if (!frame)
        continue;
      for (StringRef key : {"name", "definition", "invocation"})
        if (Attribute attribute = frame.get(key)) {
          stream << "macro." << key << '=';
          attribute.print(stream);
          stream << '|';
        }
    }
  }
  if (!hasCanonicalSource)
    if (auto location = operation->getLoc()->findInstanceOf<FileLineColLoc>())
      stream << "loc=" << location.getFilename() << ':' << location.getLine()
             << ':' << location.getColumn() << '|';
  return identity;
}

uint64_t stableFunctionalTypeID(semantic::SVCovergroupTypeOp covergroup) {
  uint64_t id = stableCodeUnitID((Twine("functional.type|") +
                                  functionalSemanticIdentity(covergroup))
                                     .str()) &
                static_cast<uint64_t>(INT64_MAX);
  return id ? id : uint64_t{1};
}

bool isStaticallyAllocatedOverrideTarget(Value value) {
  while (value) {
    if (auto extract = value.getDefiningOp<sim::SimRefExtractOp>()) {
      value = extract.getInput();
      continue;
    }
    if (auto extract = value.getDefiningOp<sim::SimNetExtractOp>()) {
      value = extract.getInput();
      continue;
    }
    if (value.getDefiningOp<sim::SimRefAllocOp>())
      return false;
    if (auto argument = dyn_cast<BlockArgument>(value)) {
      auto function =
          dyn_cast_or_null<sim::SimFuncOp>(argument.getOwner()->getParentOp());
      return function &&
             !function.getArgAttr(
                 argument.getArgNumber(),
                 sim::metadata::AutomaticReferenceCapture::getNameStr());
    }
    return true;
  }
  return false;
}

static std::optional<uint64_t> getRangeExtent(int64_t left, int64_t right) {
  uint64_t lhs = static_cast<uint64_t>(left);
  uint64_t rhs = static_cast<uint64_t>(right);
  uint64_t distance = left >= right ? lhs - rhs : rhs - lhs;
  if (distance == std::numeric_limits<uint64_t>::max())
    return std::nullopt;
  return distance + 1;
}

static std::optional<uint64_t>
checkedArrayWidth(std::optional<uint64_t> elementWidth, uint64_t count) {
  if (!elementWidth ||
      (count && *elementWidth > std::numeric_limits<uint64_t>::max() / count))
    return std::nullopt;
  return *elementWidth * count;
}

std::optional<uint64_t> getSemanticBitstreamWidth(Type type) {
  if (auto integral = dyn_cast<semantic::IntegralType>(type))
    return integral.getWidth();
  if (auto integer = dyn_cast<IntegerType>(type))
    return integer.getWidth();
  if (auto logic = dyn_cast<semantic::LogicType>(type))
    return logic.getWidth();
  if (isa<semantic::TimeType>(type))
    return 64;
  if (isa<semantic::RealType, semantic::RealtimeType>(type) || type.isF64())
    return 64;
  if (isa<semantic::ShortRealType>(type) || type.isF32())
    return 32;
  if (auto enumeration = dyn_cast<semantic::EnumType>(type))
    return getSemanticBitstreamWidth(enumeration.getBaseType());

  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
    auto count = getRangeExtent(array.getLeft(), array.getRight());
    return count
               ? checkedArrayWidth(
                     getSemanticBitstreamWidth(array.getElementType()), *count)
               : std::nullopt;
  }
  if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
    auto count = getRangeExtent(array.getLeft(), array.getRight());
    return count
               ? checkedArrayWidth(
                     getSemanticBitstreamWidth(array.getElementType()), *count)
               : std::nullopt;
  }
  if (auto array = dyn_cast<semantic::PackedArrayType>(type))
    return checkedArrayWidth(getSemanticBitstreamWidth(array.getElementType()),
                             array.getSize());
  if (auto array = dyn_cast<semantic::UnpackedArrayType>(type))
    return checkedArrayWidth(getSemanticBitstreamWidth(array.getElementType()),
                             array.getSize());

  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
    // Packed aggregates are necessarily fixed-size, and the elaborator's
    // width includes tagged-union discriminants and padding.  For unpacked
    // aggregates, however, Slang reports zero for a dynamically sized field.
    // Recurse through the source inventory so callers can distinguish an
    // actual zero-width type from a value-dependent bitstream.
    if (aggregate.getIsPacked())
      return aggregate.getBitstreamWidth();
    for (Attribute fieldAttr : aggregate.getFields()) {
      auto field = dyn_cast<DictionaryAttr>(fieldAttr);
      auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
      if (!fieldType)
        return std::nullopt;
      if (isa<semantic::VoidType>(fieldType.getValue()))
        continue;
      if (!getSemanticBitstreamWidth(fieldType.getValue()))
        return std::nullopt;
    }
    // Preserve the elaborator's exact fixed layout, including tags and
    // padding, once recursion has established that every field is fixed.
    return aggregate.getBitstreamWidth();
  }

  auto dictionaryWidth = [&](DictionaryAttr fields,
                             bool isUnion) -> std::optional<uint64_t> {
    uint64_t width = 0;
    for (NamedAttribute field : fields) {
      auto fieldType = dyn_cast<TypeAttr>(field.getValue());
      std::optional<uint64_t> fieldWidth =
          fieldType ? getSemanticBitstreamWidth(fieldType.getValue())
                    : std::nullopt;
      if (!fieldWidth)
        return std::nullopt;
      if (isUnion) {
        width = std::max(width, *fieldWidth);
      } else {
        if (width > std::numeric_limits<uint64_t>::max() - *fieldWidth)
          return std::nullopt;
        width += *fieldWidth;
      }
    }
    return width;
  };
  if (auto structure = dyn_cast<semantic::PackedStructType>(type))
    return dictionaryWidth(structure.getFields(), false);
  if (auto structure = dyn_cast<semantic::UnpackedStructType>(type))
    return dictionaryWidth(structure.getFields(), false);
  if (auto unionType = dyn_cast<semantic::PackedUnionType>(type))
    return dictionaryWidth(unionType.getFields(), true);
  if (auto unionType = dyn_cast<semantic::UnpackedUnionType>(type))
    return dictionaryWidth(unionType.getFields(), true);
  return std::nullopt;
}

SmallVector<SemanticDimension> getSemanticDimensions(Type type) {
  SmallVector<SemanticDimension> dimensions;
  auto appendFixed = [&](bool unpacked, int64_t left, int64_t right) {
    dimensions.push_back(
        {SemanticDimensionKind::Fixed, unpacked, left, right, {}});
  };
  auto appendRuntime = [&](SemanticDimensionKind kind, bool unpacked,
                           Type indexType = {}) {
    dimensions.push_back({kind, unpacked, 0, 0, indexType});
  };

  while (type) {
    if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
      appendFixed(false, array.getLeft(), array.getRight());
      type = array.getElementType();
      continue;
    }
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
      appendFixed(true, array.getLeft(), array.getRight());
      type = array.getElementType();
      continue;
    }
    if (auto array = dyn_cast<semantic::PackedArrayType>(type)) {
      appendFixed(false, static_cast<int64_t>(array.getSize()) - 1, 0);
      type = array.getElementType();
      continue;
    }
    if (auto array = dyn_cast<semantic::UnpackedArrayType>(type)) {
      appendFixed(true, static_cast<int64_t>(array.getSize()) - 1, 0);
      type = array.getElementType();
      continue;
    }
    if (auto array = dyn_cast<semantic::DynArrayType>(type)) {
      appendRuntime(SemanticDimensionKind::DynamicArray, true);
      type = array.getElementType();
      continue;
    }
    if (auto queue = dyn_cast<semantic::QueueType>(type)) {
      appendRuntime(SemanticDimensionKind::Queue, true);
      type = queue.getElementType();
      continue;
    }
    if (auto array = dyn_cast<semantic::AssocArrayType>(type)) {
      appendRuntime(SemanticDimensionKind::AssociativeArray, true,
                    array.getKeyType());
      type = array.getElementType();
      continue;
    }
    if (auto array = dyn_cast<semantic::OpenArrayType>(type)) {
      appendRuntime(SemanticDimensionKind::OpenArray, !array.getIsPacked());
      type = array.getElementType();
      continue;
    }
    if (isa<semantic::StringType>(type)) {
      appendRuntime(SemanticDimensionKind::String, false);
      break;
    }
    if (auto enumeration = dyn_cast<semantic::EnumType>(type)) {
      std::optional<uint64_t> width =
          getSemanticBitstreamWidth(enumeration.getBaseType());
      if (width && *width)
        appendFixed(false, static_cast<int64_t>(*width - 1), 0);
      break;
    }
    if (auto integral = dyn_cast<semantic::IntegralType>(type)) {
      // Scalar bit / logic / reg types have no dimensions. An explicit
      // one-element packed range is represented by RangedPackedArrayType and
      // therefore remains distinguishable here.
      switch (integral.getFlavor()) {
      case semantic::SVIntegralFlavor::Bit:
      case semantic::SVIntegralFlavor::Logic:
      case semantic::SVIntegralFlavor::Reg:
        break;
      default:
        appendFixed(false, integral.getLeft(), integral.getRight());
        break;
      }
      break;
    }
    if (isa<semantic::TimeType>(type)) {
      appendFixed(false, 63, 0);
      break;
    }
    if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
      if (aggregate.getIsPacked() && aggregate.getBitWidth())
        appendFixed(false, static_cast<int64_t>(aggregate.getBitWidth() - 1),
                    0);
      break;
    }
    if (auto structure = dyn_cast<semantic::PackedStructType>(type)) {
      std::optional<uint64_t> width = getSemanticBitstreamWidth(structure);
      if (width && *width)
        appendFixed(false, static_cast<int64_t>(*width - 1), 0);
      break;
    }
    if (auto unionType = dyn_cast<semantic::PackedUnionType>(type)) {
      std::optional<uint64_t> width = getSemanticBitstreamWidth(unionType);
      if (width && *width)
        appendFixed(false, static_cast<int64_t>(*width - 1), 0);
      break;
    }
    if (auto integer = dyn_cast<IntegerType>(type)) {
      if (integer.getWidth() > 1)
        appendFixed(false, integer.getWidth() - 1, 0);
      break;
    }
    if (auto logic = dyn_cast<semantic::LogicType>(type)) {
      if (logic.getWidth() > 1)
        appendFixed(false, logic.getWidth() - 1, 0);
      break;
    }
    break;
  }
  return dimensions;
}

std::optional<SemanticSelectionLayout> getSemanticSelectionLayout(Type type) {
  if (auto enumeration = dyn_cast<semantic::EnumType>(type))
    type = enumeration.getBaseType();
  if (isa<semantic::TimeType>(type))
    return SemanticSelectionLayout{63, 0, 1};
  std::optional<uint64_t> width = getSemanticBitstreamWidth(type);
  if (!width || *width == 0 || *width > std::numeric_limits<unsigned>::max())
    return std::nullopt;
  int64_t left, right;
  if (auto integral = dyn_cast<semantic::IntegralType>(type)) {
    left = integral.getLeft();
    right = integral.getRight();
  } else {
    auto dimensions = getSemanticDimensions(type);
    if (dimensions.empty() && getSemanticPackedWidth(type)) {
      left = *width - 1;
      right = 0;
    } else if (dimensions.empty() || !dimensions.front().isFixed()) {
      return std::nullopt;
    } else {
      left = dimensions.front().left;
      right = dimensions.front().right;
    }
  }
  auto count = getRangeExtent(left, right);
  if (!count || *count == 0 || *count > *width || *width % *count != 0)
    return std::nullopt;
  return SemanticSelectionLayout{left, right,
                                 static_cast<unsigned>(*width / *count)};
}

std::optional<uint64_t> getSemanticPackedWidth(Type type) {
  if (auto integral = dyn_cast<semantic::IntegralType>(type))
    return integral.getWidth();
  if (auto integer = dyn_cast<IntegerType>(type))
    return integer.getWidth();
  if (auto logic = dyn_cast<semantic::LogicType>(type))
    return logic.getWidth();
  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
    auto count = getRangeExtent(array.getLeft(), array.getRight());
    return count ? checkedArrayWidth(
                       getSemanticPackedWidth(array.getElementType()), *count)
                 : std::nullopt;
  }
  if (auto array = dyn_cast<semantic::PackedArrayType>(type)) {
    return checkedArrayWidth(getSemanticPackedWidth(array.getElementType()),
                             array.getSize());
  }
  if (auto enumeration = dyn_cast<semantic::EnumType>(type))
    return getSemanticPackedWidth(enumeration.getBaseType());
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type))
    return aggregate.getIsPacked()
               ? std::optional<uint64_t>(aggregate.getBitWidth())
               : std::nullopt;
  auto dictionaryWidth = [&](DictionaryAttr fields,
                             bool isUnion) -> std::optional<uint64_t> {
    uint64_t width = 0;
    for (NamedAttribute field : fields) {
      auto fieldType = dyn_cast<TypeAttr>(field.getValue());
      std::optional<uint64_t> fieldWidth =
          fieldType ? getSemanticPackedWidth(fieldType.getValue())
                    : std::nullopt;
      if (!fieldWidth)
        return std::nullopt;
      if (isUnion) {
        width = std::max(width, *fieldWidth);
      } else {
        if (width > std::numeric_limits<uint64_t>::max() - *fieldWidth)
          return std::nullopt;
        width += *fieldWidth;
      }
    }
    return width;
  };
  if (auto structure = dyn_cast<semantic::PackedStructType>(type))
    return dictionaryWidth(structure.getFields(), false);
  if (auto unionType = dyn_cast<semantic::PackedUnionType>(type))
    return dictionaryWidth(unionType.getFields(), true);
  return std::nullopt;
}

bool isFourStateSemanticType(Type type) {
  if (auto integral = dyn_cast<semantic::IntegralType>(type))
    return integral.getIsFourState();
  if (isa<semantic::LogicType, semantic::TimeType>(type))
    return true;
  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type))
    return isFourStateSemanticType(array.getElementType());
  if (auto array = dyn_cast<semantic::PackedArrayType>(type))
    return isFourStateSemanticType(array.getElementType());
  if (auto enumeration = dyn_cast<semantic::EnumType>(type))
    return isFourStateSemanticType(enumeration.getBaseType());
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type))
    return aggregate.getIsPacked() && aggregate.getIsFourState();
  auto dictionaryIsFourState = [&](DictionaryAttr fields) {
    return llvm::any_of(fields, [&](NamedAttribute field) {
      auto fieldType = dyn_cast<TypeAttr>(field.getValue());
      return fieldType && isFourStateSemanticType(fieldType.getValue());
    });
  };
  if (auto structure = dyn_cast<semantic::PackedStructType>(type))
    return dictionaryIsFourState(structure.getFields());
  if (auto unionType = dyn_cast<semantic::PackedUnionType>(type))
    return dictionaryIsFourState(unionType.getFields());
  return false;
}

bool isSignedSemanticType(Type type) {
  if (auto integral = dyn_cast<semantic::IntegralType>(type))
    return integral.getIsSigned();
  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type))
    return isSignedSemanticType(array.getElementType());
  if (auto enumeration = dyn_cast<semantic::EnumType>(type))
    return isSignedSemanticType(enumeration.getBaseType());
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type))
    return aggregate.getIsPacked() && aggregate.getIsSigned();
  return false;
}

static FailureOr<Type> normalizeType(Type type, Location location,
                                     bool allowRealScalar = true);

static StringRef sourceSymbolName(StringRef symbol) {
  size_t separator = symbol.find('.');
  return separator == StringRef::npos ? symbol
                                      : symbol.drop_front(separator + 1);
}

static bool isStandardClassHandle(semantic::ClassHandleType handle,
                                  StringRef className) {
  SymbolRefAttr name = handle.getClassName();
  return name.getNestedReferences().size() == 1 &&
         sourceSymbolName(name.getRootReference().getValue()) == "std" &&
         sourceSymbolName(name.getLeafReference().getValue()) == className;
}

thread_local const SemanticTypeIndex *ScopedSemanticTypeIndex::current =
    nullptr;
using TypeNormalizationCache = DenseMap<std::pair<Type, unsigned>, Type>;
// Only index construction writes this cache. Workers borrow the frozen index.
static thread_local TypeNormalizationCache *buildingNormalizationCache =
    nullptr;

ScopedSemanticTypeIndex::ScopedSemanticTypeIndex(const SemanticTypeIndex &index)
    : previous(current) {
  current = &index;
}
ScopedSemanticTypeIndex::~ScopedSemanticTypeIndex() { current = previous; }

StringAttr ScopedSemanticTypeIndex::getDataLayout(Operation *scope) {
  if (current)
    return current->getDataLayout();
  auto module = dyn_cast<ModuleOp>(scope);
  if (!module)
    module = scope->getParentOfType<ModuleOp>();
  return module ? module->getAttrOfType<StringAttr>("llvm.data_layout")
                : StringAttr{};
}

const SemanticTypeIndex::Mailbox *
ScopedSemanticTypeIndex::lookupMailbox(Type type) {
  return current ? current->lookupMailbox(type) : nullptr;
}
std::optional<Type>
ScopedSemanticTypeIndex::lookupNormalizedType(Type type, bool allowRealScalar) {
  return current ? current->lookupNormalizedType(type, allowRealScalar)
                 : std::nullopt;
}
std::optional<Type>
SemanticTypeIndex::lookupNormalizedType(Type type, bool allowRealScalar) const {
  auto found = normalizedTypes.find({type, allowRealScalar});
  return found == normalizedTypes.end() ? std::nullopt
                                        : std::optional<Type>(found->second);
}
const SemanticTypeIndex::Mailbox *
SemanticTypeIndex::lookupMailbox(Type type) const {
  auto found = mailboxes.find(type);
  return found == mailboxes.end() ? nullptr : &found->second;
}
SemanticTypeIndex::SemanticTypeIndex(Operation *module)
    : dataLayout(module->getAttrOfType<StringAttr>("llvm.data_layout")) {
  module->walk(
      [&](semantic::SVClassTypeOp candidate) { addMailbox(candidate); });
  prepareMailboxes(module);
}

SemanticTypeIndex::SemanticTypeIndex(
    Operation *module, ArrayRef<semantic::SVClassTypeOp> classTypes)
    : dataLayout(module->getAttrOfType<StringAttr>("llvm.data_layout")) {
  for (semantic::SVClassTypeOp candidate : classTypes)
    addMailbox(candidate);
  prepareMailboxes(module);
}

void SemanticTypeIndex::addMailbox(semantic::SVClassTypeOp candidate) {
  auto handle =
      dyn_cast<semantic::ClassHandleType>(candidate.getSemanticType());
  if (!handle || !isStandardClassHandle(handle, "mailbox"))
    return;
  Type element;
  for (Operation *child : getChildren(candidate)) {
    if (auto parameter = dyn_cast<semantic::SVTypeParameterSymbolOp>(child)) {
      if (element)
        return;
      element = parameter.getSemanticType().value_or(Type{});
    }
  }
  if (!element)
    return;
  StringRef name = getHierarchyName(candidate);
  uint64_t specialization = stableCodeUnitID(name);
  mailboxes.try_emplace(
      handle,
      Mailbox{element, {}, getSemanticLocation(candidate), specialization});
}

void SemanticTypeIndex::prepareMailboxes(Operation *module) {
  // Notes whether preparing reports an error, and passes every diagnostic on.
  ScopedDiagnosticHandler errors(module->getContext(), [&](Diagnostic &report) {
    reportedError |= report.getSeverity() == DiagnosticSeverity::Error;
    return failure();
  });
  ScopedSemanticTypeIndex scope(*this);
  llvm::SaveAndRestore<TypeNormalizationCache *> cacheScope(
      buildingNormalizationCache, &normalizedTypes);
  DenseSet<Type> visitedTypes, activeMailboxes;
  std::function<void(Type)> prepareMailbox = [&](Type handle) {
    auto &mailbox = mailboxes.find(handle)->second;
    if (mailbox.normalized)
      return;
    if (!activeMailboxes.insert(handle).second) {
      emitError(mailbox.location) << "cyclic mailbox message specialization";
      return;
    }
    // Visit shared source types once, preparing nested mailbox identities
    // before their containing message layout. Class handles remain leaves.
    mailbox.element.walk<WalkOrder::PreOrder>([&](Type nested) -> WalkResult {
      if (mailboxes.count(nested)) {
        prepareMailbox(nested);
        return WalkResult::skip();
      }
      return visitedTypes.insert(nested).second ? WalkResult::advance()
                                                : WalkResult::skip();
    });
    auto normalized =
        normalizeSemanticType(mailbox.element, mailbox.location, module);
    if (succeeded(normalized))
      mailbox.normalized = sim::MailboxType::get(
          module->getContext(), *normalized, mailbox.specialization);
    activeMailboxes.erase(handle);
  };
  for (auto &[handle, mailbox] : mailboxes)
    prepareMailbox(handle);
}

static FailureOr<Type> getMailboxElementType(Operation *owner,
                                             semantic::ClassHandleType handle,
                                             Location location) {
  if (const auto *mailbox = ScopedSemanticTypeIndex::lookupMailbox(handle))
    return mailbox->element;
  emitError(location)
      << "mailbox specialization has no indexed semantic class definition";
  return failure();
}

FailureOr<sim::VPITypeSemanticsAttr>
makeVPITypeSemantics(Type type, Location location, ArrayAttr typedefLayers,
                     Operation *semanticOwner) {
  MLIRContext *context = type.getContext();
  struct Details {
    SymbolRefAttr symbol;
    StringAttr modport;
    BoolAttr isTagged;
    BoolAttr isSoft;
    IntegerAttr bitWidth;
    IntegerAttr selectableWidth;
    IntegerAttr bitstreamWidth;
    IntegerAttr tagBits;
    IntegerAttr queueBound;
    BoolAttr wildcardIndex;
    DenseI64ArrayAttr childOrdinals;
    DenseI64ArrayAttr childPackedOffsets;
    DenseI64ArrayAttr childRandTypes;
    ArrayAttr typedefAliases;
    BoolAttr projected;
  };
  auto integerAttr = [&](uint64_t value) {
    return IntegerAttr::get(IntegerType::get(context, 64), APInt(64, value));
  };
  auto make = [&](sim::VPITypeKind kind, bool isSigned, bool isFourState,
                  StringAttr name = {}, ArrayRef<int64_t> range = {},
                  ArrayRef<Attribute> children = {},
                  ArrayRef<Attribute> childNames = {}, Details details = {}) {
    return sim::VPITypeSemanticsAttr::get(
        context, kind, isSigned, isFourState, name, details.symbol,
        details.modport, DenseI64ArrayAttr::get(context, range),
        ArrayAttr::get(context, children), ArrayAttr::get(context, childNames),
        details.isTagged, details.isSoft, details.bitWidth,
        details.selectableWidth, details.bitstreamWidth, details.tagBits,
        details.queueBound, details.wildcardIndex, details.childOrdinals,
        details.childPackedOffsets, details.childRandTypes,
        details.typedefAliases, details.projected);
  };
  std::function<FailureOr<sim::VPITypeSemanticsAttr>(Type)> lower =
      [&](Type current) -> FailureOr<sim::VPITypeSemanticsAttr> {
    if (auto integral = dyn_cast<semantic::IntegralType>(current)) {
      sim::VPITypeKind kind = sim::VPITypeKind::Unknown;
      switch (integral.getFlavor()) {
      case semantic::SVIntegralFlavor::Generic:
        kind = sim::VPITypeKind::GenericIntegral;
        break;
      case semantic::SVIntegralFlavor::Bit:
        kind = sim::VPITypeKind::Bit;
        break;
      case semantic::SVIntegralFlavor::Logic:
        kind = sim::VPITypeKind::Logic;
        break;
      case semantic::SVIntegralFlavor::Reg:
        kind = sim::VPITypeKind::Reg;
        break;
      case semantic::SVIntegralFlavor::Byte:
        kind = sim::VPITypeKind::Byte;
        break;
      case semantic::SVIntegralFlavor::ShortInt:
        kind = sim::VPITypeKind::ShortInt;
        break;
      case semantic::SVIntegralFlavor::Int:
        kind = sim::VPITypeKind::Int;
        break;
      case semantic::SVIntegralFlavor::LongInt:
        kind = sim::VPITypeKind::LongInt;
        break;
      case semantic::SVIntegralFlavor::Integer:
        kind = sim::VPITypeKind::Integer;
        break;
      case semantic::SVIntegralFlavor::Time:
        kind = sim::VPITypeKind::Time;
        break;
      }
      const int64_t sourceRange[] = {integral.getLeft(), integral.getRight()};
      // Reflection describes the declaration, independently of --two-state's
      // executable domain. A projected leaf records that its integer backing
      // is intentional; packed arrays and records derive both properties
      // recursively from their declared leaves below.
      bool sourceFourState =
          integral.getIsFourState() || kind == sim::VPITypeKind::Logic ||
          kind == sim::VPITypeKind::Reg || kind == sim::VPITypeKind::Integer ||
          kind == sim::VPITypeKind::Time;
      Details details;
      if (sourceFourState && !integral.getIsFourState())
        details.projected = BoolAttr::get(context, true);
      return make(kind, integral.getIsSigned(), sourceFourState, {},
                  sourceRange, {}, {}, details);
    }
    if (auto logic = dyn_cast<semantic::LogicType>(current)) {
      const int64_t sourceRange[] = {static_cast<int64_t>(logic.getWidth()) - 1,
                                     0};
      return make(sim::VPITypeKind::Logic, false, true, {}, sourceRange);
    }
    if (auto enumeration = dyn_cast<semantic::EnumType>(current)) {
      FailureOr<sim::VPITypeSemanticsAttr> base =
          lower(enumeration.getBaseType());
      if (failed(base))
        return failure();
      Attribute child = *base;
      Details details;
      details.projected = base->getProjected();
      return make(sim::VPITypeKind::Enum, base->getIsSigned(),
                  base->getIsFourState(), enumeration.getName(), {}, child, {},
                  details);
    }
    auto fixedArray =
        [&](sim::VPITypeKind kind, Type element, int64_t left,
            int64_t right) -> FailureOr<sim::VPITypeSemanticsAttr> {
      FailureOr<sim::VPITypeSemanticsAttr> child = lower(element);
      if (failed(child))
        return failure();
      Attribute childAttr = *child;
      const int64_t sourceRange[] = {left, right};
      const bool packed = kind == sim::VPITypeKind::PackedArray;
      Details details;
      details.projected = child->getProjected();
      return make(kind, packed && child->getIsSigned(), child->getIsFourState(),
                  {}, sourceRange, childAttr, {}, details);
    };
    if (auto array = dyn_cast<semantic::RangedPackedArrayType>(current))
      return fixedArray(sim::VPITypeKind::PackedArray, array.getElementType(),
                        array.getLeft(), array.getRight());
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(current))
      return fixedArray(sim::VPITypeKind::UnpackedArray, array.getElementType(),
                        array.getLeft(), array.getRight());
    if (auto array = dyn_cast<semantic::PackedArrayType>(current))
      return fixedArray(sim::VPITypeKind::PackedArray, array.getElementType(),
                        static_cast<int64_t>(array.getSize()) - 1, 0);
    if (auto array = dyn_cast<semantic::UnpackedArrayType>(current))
      return fixedArray(sim::VPITypeKind::UnpackedArray, array.getElementType(),
                        static_cast<int64_t>(array.getSize()) - 1, 0);

    auto aggregate =
        [&](sim::VPITypeKind kind, StringAttr name, bool isSigned,
            bool isFourState, ArrayAttr fields, bool sourceInventory,
            Details details = {}) -> FailureOr<sim::VPITypeSemanticsAttr> {
      SmallVector<Attribute> children;
      SmallVector<Attribute> names;
      SmallVector<int64_t> ordinals;
      SmallVector<int64_t> packedOffsets;
      SmallVector<int64_t> randTypes;
      children.reserve(fields.size());
      names.reserve(fields.size());
      ordinals.reserve(fields.size());
      packedOffsets.reserve(fields.size());
      randTypes.reserve(fields.size());
      for (Attribute fieldAttr : fields) {
        StringAttr fieldName;
        Type fieldType;
        Attribute rawName;
        IntegerAttr ordinal;
        IntegerAttr packedOffset;
        IntegerAttr randMode;
        if (sourceInventory) {
          auto field = dyn_cast<DictionaryAttr>(fieldAttr);
          rawName = field ? field.get("name") : Attribute{};
          Attribute rawType = field ? field.get("type") : Attribute{};
          fieldName = dyn_cast_or_null<StringAttr>(rawName);
          auto typeAttr = dyn_cast_or_null<TypeAttr>(rawType);
          fieldType = typeAttr ? typeAttr.getValue() : Type{};
          ordinal = field ? field.getAs<IntegerAttr>("ordinal") : IntegerAttr{};
          packedOffset =
              field ? field.getAs<IntegerAttr>("packed_offset") : IntegerAttr{};
          randMode =
              field ? field.getAs<IntegerAttr>("rand_mode") : IntegerAttr{};
          if (!randMode)
            randMode = integerAttr(0);
        } else if (auto field = dyn_cast<sim::FieldAttr>(fieldAttr)) {
          fieldName = field.getName();
          fieldType = field.getType();
          ordinal = integerAttr(field.getOrdinal());
          packedOffset = integerAttr(field.getPackedOffset());
          randMode = integerAttr(0);
        }
        if (!fieldName || !fieldType || !ordinal || !packedOffset ||
            !randMode || ordinal.getValue().isNegative() ||
            packedOffset.getValue().isNegative() ||
            randMode.getValue().isNegative() ||
            randMode.getValue().getZExtValue() > 2) {
          emitError(location) << "malformed aggregate field in VPI semantic "
                                 "type inventory";
          return failure();
        }
        FailureOr<sim::VPITypeSemanticsAttr> child = lower(fieldType);
        if (failed(child))
          return failure();
        names.push_back(fieldName);
        children.push_back(*child);
        isFourState |= child->getIsFourState();
        if (child->getProjected() && child->getProjected().getValue())
          details.projected = child->getProjected();
        ordinals.push_back(ordinal.getValue().getSExtValue());
        packedOffsets.push_back(packedOffset.getValue().getSExtValue());
        // Slang/Talos use 0/1/2 for none/rand/randc; VPI uses 1/2/3.
        randTypes.push_back(randMode.getValue().getSExtValue() + 1);
      }
      details.childOrdinals = DenseI64ArrayAttr::get(context, ordinals);
      details.childPackedOffsets =
          DenseI64ArrayAttr::get(context, packedOffsets);
      details.childRandTypes = DenseI64ArrayAttr::get(context, randTypes);
      return make(kind, isSigned, isFourState, name, {}, children, names,
                  details);
    };
    if (auto record = dyn_cast<semantic::SourceAggregateType>(current)) {
      sim::VPITypeKind kind =
          record.getIsPacked()
              ? (record.getIsUnion() ? sim::VPITypeKind::PackedUnion
                                     : sim::VPITypeKind::PackedStruct)
              : (record.getIsUnion() ? sim::VPITypeKind::UnpackedUnion
                                     : sim::VPITypeKind::UnpackedStruct);
      Details details;
      details.isTagged = BoolAttr::get(context, record.getIsTagged());
      details.isSoft = BoolAttr::get(context, record.getIsSoft());
      details.bitWidth = integerAttr(record.getBitWidth());
      details.selectableWidth = integerAttr(record.getSelectableWidth());
      details.bitstreamWidth = integerAttr(record.getBitstreamWidth());
      details.tagBits = integerAttr(record.getTagBits());
      return aggregate(kind, record.getName(), record.getIsSigned(),
                       record.getIsFourState(), record.getFields(), true,
                       details);
    }
    if (isa<semantic::PackedStructType, semantic::UnpackedStructType,
            semantic::PackedUnionType, semantic::UnpackedUnionType>(current)) {
      emitError(location)
          << "legacy dictionary aggregate has no declaration-order VPI "
             "inventory";
      return failure();
    }

    auto oneChild = [&](sim::VPITypeKind kind, Type element) {
      FailureOr<sim::VPITypeSemanticsAttr> child = lower(element);
      if (failed(child))
        return FailureOr<sim::VPITypeSemanticsAttr>(failure());
      Attribute childAttr = *child;
      return FailureOr<sim::VPITypeSemanticsAttr>(
          make(kind, false, false, {}, {}, childAttr));
    };
    if (auto array = dyn_cast<semantic::DynArrayType>(current))
      return oneChild(sim::VPITypeKind::DynamicArray, array.getElementType());
    if (auto queue = dyn_cast<semantic::QueueType>(current)) {
      FailureOr<sim::VPITypeSemanticsAttr> child =
          lower(queue.getElementType());
      if (failed(child))
        return failure();
      Details details;
      details.queueBound = integerAttr(queue.getBound());
      Attribute childAttr = *child;
      return make(sim::VPITypeKind::Queue, false, false, {}, {}, childAttr, {},
                  details);
    }
    if (auto array = dyn_cast<semantic::OpenArrayType>(current))
      return oneChild(array.getIsPacked() ? sim::VPITypeKind::PackedOpenArray
                                          : sim::VPITypeKind::UnpackedOpenArray,
                      array.getElementType());
    if (auto array = dyn_cast<semantic::AssocArrayType>(current)) {
      FailureOr<sim::VPITypeSemanticsAttr> key = lower(array.getKeyType());
      FailureOr<sim::VPITypeSemanticsAttr> element =
          lower(array.getElementType());
      if (failed(key) || failed(element))
        return failure();
      Attribute children[] = {*key, *element};
      Details details;
      details.wildcardIndex = BoolAttr::get(context, array.getWildcardIndex());
      return make(sim::VPITypeKind::AssocArray, false, false, {}, {}, children,
                  {}, details);
    }
    if (auto handle = dyn_cast<semantic::ClassHandleType>(current)) {
      SymbolRefAttr className = handle.getClassName();
      if (className.getNestedReferences().size() == 1 &&
          sourceSymbolName(className.getRootReference().getValue()) == "std") {
        StringRef leaf =
            sourceSymbolName(className.getLeafReference().getValue());
        if (leaf == "process")
          return make(sim::VPITypeKind::Process, false, false);
        if (leaf == "semaphore")
          return make(sim::VPITypeKind::Semaphore, false, false);
        if (leaf == "mailbox") {
          FailureOr<Type> element =
              getMailboxElementType(semanticOwner, handle, location);
          if (failed(element))
            return failure();
          FailureOr<sim::VPITypeSemanticsAttr> child = lower(*element);
          if (failed(child))
            return failure();
          Attribute childAttr = *child;
          return make(sim::VPITypeKind::Mailbox, false, false, {}, {},
                      childAttr);
        }
      }
      Details details;
      details.symbol = FlatSymbolRefAttr::get(
          getSimulationClassSymbol(handle.getClassName()));
      return make(sim::VPITypeKind::Class, false, false, {}, {}, {}, {},
                  details);
    }
    if (isa<semantic::ProcessType>(current))
      return make(sim::VPITypeKind::Process, false, false);
    if (auto handle = dyn_cast<semantic::CovergroupHandleType>(current)) {
      Details details;
      details.symbol = FlatSymbolRefAttr::get(
          getSimulationCovergroupSymbol(handle.getCovergroupName()));
      return make(sim::VPITypeKind::Covergroup, false, false, {}, {}, {}, {},
                  details);
    }
    if (auto mailbox = dyn_cast<semantic::MailboxType>(current))
      return oneChild(sim::VPITypeKind::Mailbox, mailbox.getElementType());
    if (isa<semantic::SemaphoreType>(current))
      return make(sim::VPITypeKind::Semaphore, false, false);
    if (auto interface = dyn_cast<semantic::VirtualInterfaceType>(current)) {
      Details details;
      details.modport = interface.getModport();
      details.symbol =
          FlatSymbolRefAttr::get(getSimulationVirtualInterfaceTypespecSymbol(
              interface.getInterfaceName(), interface.getModport()));
      // The virtual-interface specialization key is deliberately opaque in
      // executable Simulation IR, not a resolvable symbol (see
      // SimVirtualInterfaceType). Retain the exact printed semantic identity
      // in the same string form used by its normalized executable type.
      std::string identity;
      llvm::raw_string_ostream stream(identity);
      stream << interface.getInterfaceName();
      return make(sim::VPITypeKind::VirtualInterface, false, false,
                  StringAttr::get(context, identity), {}, {}, {}, details);
    }
    if (isa<semantic::TimeType>(current)) {
      const int64_t sourceRange[] = {63, 0};
      return make(sim::VPITypeKind::Time, false, true, {}, sourceRange);
    }
    if (isa<semantic::ShortRealType>(current))
      return make(sim::VPITypeKind::ShortReal, false, false);
    if (isa<semantic::RealType>(current))
      return make(sim::VPITypeKind::Real, false, false);
    if (isa<semantic::RealtimeType>(current))
      return make(sim::VPITypeKind::Realtime, false, false);
    if (isa<semantic::StringType>(current))
      return make(sim::VPITypeKind::String, false, false);
    if (isa<semantic::ChandleType>(current))
      return make(sim::VPITypeKind::Chandle, false, false);
    if (isa<semantic::EventType>(current))
      return make(sim::VPITypeKind::Event, false, false);
    if (isa<semantic::VoidType>(current))
      return make(sim::VPITypeKind::Void, false, false);
    if (isa<semantic::UntypedType>(current))
      return make(sim::VPITypeKind::Untyped, false, false);
    if (isa<semantic::SequenceType>(current))
      return make(sim::VPITypeKind::Sequence, false, false);
    if (isa<semantic::PropertyType>(current))
      return make(sim::VPITypeKind::Property, false, false);
    if (auto logic = dyn_cast<sim::LogicType>(current)) {
      const int64_t sourceRange[] = {static_cast<int64_t>(logic.getWidth()) - 1,
                                     0};
      return make(sim::VPITypeKind::Logic, false, true, {}, sourceRange);
    }
    if (auto array = dyn_cast<sim::PackedArrayType>(current))
      return fixedArray(sim::VPITypeKind::PackedArray, array.getElementType(),
                        array.getLeft(), array.getRight());
    if (auto array = dyn_cast<sim::UnpackedArrayType>(current))
      return fixedArray(sim::VPITypeKind::UnpackedArray, array.getElementType(),
                        array.getLeft(), array.getRight());
    auto normalizedAggregateDetails = [&](bool packed, bool tagged,
                                          uint64_t tagBits) {
      Details details;
      details.isTagged = BoolAttr::get(context, tagged);
      details.isSoft = BoolAttr::get(context, false);
      uint64_t packedWidth = sim::getPackedWidth(current).value_or(0);
      uint64_t provenanceWidth =
          sim::getProvenanceSpan(current).value_or(packedWidth);
      details.bitWidth = integerAttr(packed ? packedWidth : 0);
      details.selectableWidth = integerAttr(provenanceWidth);
      details.bitstreamWidth = integerAttr(provenanceWidth);
      details.tagBits = integerAttr(tagBits);
      return details;
    };
    if (auto record = dyn_cast<sim::PackedStructType>(current))
      return aggregate(sim::VPITypeKind::PackedStruct, {}, false, false,
                       record.getFields(), false,
                       normalizedAggregateDetails(true, false, 0));
    if (auto record = dyn_cast<sim::UnpackedStructType>(current))
      return aggregate(sim::VPITypeKind::UnpackedStruct, {}, false, false,
                       record.getFields(), false,
                       normalizedAggregateDetails(false, false, 0));
    if (auto unionType = dyn_cast<sim::PackedUnionType>(current))
      return aggregate(sim::VPITypeKind::PackedUnion, {}, false, false,
                       unionType.getFields(), false,
                       normalizedAggregateDetails(true, unionType.getIsTagged(),
                                                  unionType.getTagBits()));
    if (auto unionType = dyn_cast<sim::UnpackedUnionType>(current))
      return aggregate(
          sim::VPITypeKind::UnpackedUnion, {}, false, false,
          unionType.getFields(), false,
          normalizedAggregateDetails(false, unionType.getIsTagged(), 0));
    if (auto array = dyn_cast<sim::DynamicArrayType>(current))
      return oneChild(sim::VPITypeKind::DynamicArray, array.getElementType());
    if (auto queue = dyn_cast<sim::QueueType>(current)) {
      FailureOr<sim::VPITypeSemanticsAttr> child =
          lower(queue.getElementType());
      if (failed(child))
        return failure();
      Details details;
      details.queueBound = integerAttr(queue.getBound());
      Attribute childAttr = *child;
      return make(sim::VPITypeKind::Queue, false, false, {}, {}, childAttr, {},
                  details);
    }
    if (auto array = dyn_cast<sim::DPIOpenArrayType>(current))
      return oneChild(array.getIsPacked() ? sim::VPITypeKind::PackedOpenArray
                                          : sim::VPITypeKind::UnpackedOpenArray,
                      array.getElementType());
    if (auto array = dyn_cast<sim::AssocArrayType>(current)) {
      FailureOr<sim::VPITypeSemanticsAttr> key = lower(array.getKeyType());
      FailureOr<sim::VPITypeSemanticsAttr> element =
          lower(array.getElementType());
      if (failed(key) || failed(element))
        return failure();
      Attribute children[] = {*key, *element};
      Details details;
      details.wildcardIndex = BoolAttr::get(context, array.getWildcardIndex());
      return make(sim::VPITypeKind::AssocArray, false, false, {}, {}, children,
                  {}, details);
    }
    if (auto handle = dyn_cast<sim::ClassHandleType>(current)) {
      Details details;
      details.symbol = handle.getClassName();
      return make(sim::VPITypeKind::Class, false, false, {}, {}, {}, {},
                  details);
    }
    if (isa<sim::ProcessType>(current))
      return make(sim::VPITypeKind::Process, false, false);
    if (auto handle = dyn_cast<sim::CovergroupHandleType>(current)) {
      Details details;
      details.symbol = handle.getCovergroupName();
      return make(sim::VPITypeKind::Covergroup, false, false, {}, {}, {}, {},
                  details);
    }
    if (auto mailbox = dyn_cast<sim::MailboxType>(current))
      return oneChild(sim::VPITypeKind::Mailbox, mailbox.getElementType());
    if (isa<sim::SemaphoreType>(current))
      return make(sim::VPITypeKind::Semaphore, false, false);
    if (auto interface = dyn_cast<sim::VirtualInterfaceType>(current)) {
      Details details;
      details.modport = interface.getModport();
      return make(sim::VPITypeKind::VirtualInterface, false, false,
                  interface.getInterfaceName(), {}, {}, {}, details);
    }
    if (isa<sim::TimeType>(current)) {
      const int64_t sourceRange[] = {63, 0};
      return make(sim::VPITypeKind::Time, false, true, {}, sourceRange);
    }
    if (isa<sim::StringType>(current))
      return make(sim::VPITypeKind::String, false, false);
    if (isa<sim::ChandleType>(current))
      return make(sim::VPITypeKind::Chandle, false, false);
    if (isa<sim::EventType>(current))
      return make(sim::VPITypeKind::Event, false, false);
    if (auto integer = dyn_cast<IntegerType>(current)) {
      const int64_t sourceRange[] = {
          static_cast<int64_t>(integer.getWidth()) - 1, 0};
      return make(sim::VPITypeKind::GenericIntegral, false, false, {},
                  sourceRange);
    }
    if (current.isF32())
      return make(sim::VPITypeKind::ShortReal, false, false);
    if (current.isF64())
      return make(sim::VPITypeKind::Real, false, false);
    emitError(location) << "unsupported VPI semantic type inventory "
                        << current;
    return failure();
  };
  FailureOr<sim::VPITypeSemanticsAttr> root = lower(type);
  if (failed(root) || !typedefLayers)
    return root;

  struct TypedefLayer {
    SmallVector<int64_t> path;
    ArrayAttr aliases;
    bool consumed = false;
  };
  SmallVector<TypedefLayer> layers;
  layers.reserve(typedefLayers.size());
  for (Attribute rawLayer : typedefLayers) {
    auto layer = dyn_cast<DictionaryAttr>(rawLayer);
    auto path =
        layer ? layer.getAs<DenseI64ArrayAttr>("path") : DenseI64ArrayAttr{};
    auto aliases = layer ? layer.getAs<ArrayAttr>("aliases") : ArrayAttr{};
    if (!path || !aliases || aliases.empty() ||
        llvm::any_of(path.asArrayRef(),
                     [](int64_t value) { return value < 0; }) ||
        llvm::any_of(aliases, [](Attribute alias) {
          return !isa<SymbolRefAttr>(alias);
        })) {
      emitError(location) << "malformed VPI typedef-layer inventory";
      return failure();
    }
    layers.push_back({SmallVector<int64_t>(path.asArrayRef()), aliases});
  }

  SmallVector<int64_t, 8> path;
  std::function<FailureOr<sim::VPITypeSemanticsAttr>(sim::VPITypeSemanticsAttr)>
      apply = [&](sim::VPITypeSemanticsAttr current)
      -> FailureOr<sim::VPITypeSemanticsAttr> {
    ArrayAttr aliases = current.getTypedefAliases();
    for (TypedefLayer &layer : layers) {
      if (ArrayRef<int64_t>(layer.path) != ArrayRef<int64_t>(path))
        continue;
      if (layer.consumed || aliases) {
        emitError(location) << "duplicate VPI typedef-layer path";
        return failure();
      }
      layer.consumed = true;
      aliases = layer.aliases;
    }
    SmallVector<Attribute> children;
    children.reserve(current.getChildren().size());
    for (auto [index, childAttr] : llvm::enumerate(current.getChildren())) {
      path.push_back(static_cast<int64_t>(index));
      FailureOr<sim::VPITypeSemanticsAttr> child =
          apply(cast<sim::VPITypeSemanticsAttr>(childAttr));
      path.pop_back();
      if (failed(child))
        return failure();
      children.push_back(*child);
    }
    return sim::VPITypeSemanticsAttr::get(
        context, current.getKind(), current.getIsSigned(),
        current.getIsFourState(), current.getName(), current.getSymbol(),
        current.getModport(), current.getRange(),
        ArrayAttr::get(context, children), current.getChildNames(),
        current.getIsTagged(), current.getIsSoft(), current.getBitWidth(),
        current.getSelectableWidth(), current.getBitstreamWidth(),
        current.getTagBits(), current.getQueueBound(),
        current.getWildcardIndex(), current.getChildOrdinals(),
        current.getChildPackedOffsets(), current.getChildRandTypes(), aliases,
        current.getProjected());
  };
  FailureOr<sim::VPITypeSemanticsAttr> result = apply(*root);
  if (failed(result))
    return failure();
  if (llvm::any_of(layers,
                   [](const TypedefLayer &layer) { return !layer.consumed; })) {
    emitError(location)
        << "VPI typedef-layer path does not select a semantic child";
    return failure();
  }
  return result;
}

static FailureOr<ArrayAttr> normalizeSourceFields(ArrayAttr fields,
                                                  Location location,
                                                  bool allowVoidFields,
                                                  bool allowRealFields) {
  SmallVector<Attribute> normalized;
  normalized.reserve(fields.size());
  for (Attribute attribute : fields) {
    auto field = dyn_cast<DictionaryAttr>(attribute);
    auto name = field ? field.getAs<StringAttr>("name") : StringAttr{};
    auto typeAttr = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
    auto ordinal = field ? field.getAs<IntegerAttr>("ordinal") : IntegerAttr{};
    auto offset =
        field ? field.getAs<IntegerAttr>("packed_offset") : IntegerAttr{};
    if (!name || !typeAttr || !ordinal || !offset ||
        ordinal.getValue().isNegative() || offset.getValue().isNegative()) {
      emitError(location) << "malformed source aggregate field inventory";
      return failure();
    }
    FailureOr<Type> fieldType =
        allowVoidFields && isa<semantic::VoidType>(typeAttr.getValue())
            ? FailureOr<Type>(IntegerType::get(fields.getContext(), 1))
            : normalizeType(typeAttr.getValue(), location, allowRealFields);
    if (failed(fieldType))
      return failure();
    Attribute initializer;
    if (auto spelling = field.getAs<StringAttr>("initializer")) {
      // The frontend escapes a string in a member default's aggregate.
      FailureOr<sim::FrozenConstantAttr> frozen = freezeConstantSpelling(
          *fieldType, typeAttr.getValue(), spelling.getValue(), location,
          /*escapedStrings=*/true);
      if (failed(frozen))
        return failure();
      initializer = *frozen;
    }
    normalized.push_back(sim::FieldAttr::get(
        fields.getContext(), name, *fieldType,
        static_cast<uint32_t>(ordinal.getValue().getZExtValue()),
        offset.getValue().getZExtValue(), initializer));
  }
  return ArrayAttr::get(fields.getContext(), normalized);
}

static FailureOr<ArrayAttr> normalizeDictionaryFields(DictionaryAttr fields,
                                                      bool packed, bool isUnion,
                                                      Location location) {
  SmallVector<Type> types;
  SmallVector<StringAttr> names;
  for (NamedAttribute field : fields) {
    auto typeAttr = dyn_cast<TypeAttr>(field.getValue());
    if (!typeAttr) {
      emitError(location) << "aggregate field dictionary contains a non-type";
      return failure();
    }
    FailureOr<Type> type = normalizeType(typeAttr.getValue(), location,
                                         /*allowRealScalar=*/!packed);
    if (failed(type))
      return failure();
    names.push_back(field.getName());
    types.push_back(*type);
  }
  SmallVector<uint64_t> offsets(types.size(), 0);
  if (packed && !isUnion) {
    uint64_t offset = 0;
    for (size_t index = types.size(); index != 0; --index) {
      std::optional<unsigned> width = sim::getPackedWidth(types[index - 1]);
      if (!width || *width > std::numeric_limits<uint64_t>::max() - offset) {
        emitError(location) << "packed aggregate field width overflows";
        return failure();
      }
      offsets[index - 1] = offset;
      offset += *width;
    }
  }
  SmallVector<Attribute> normalized;
  for (auto [index, type] : llvm::enumerate(types))
    normalized.push_back(sim::FieldAttr::get(fields.getContext(), names[index],
                                             type, index, offsets[index]));
  return ArrayAttr::get(fields.getContext(), normalized);
}

static FailureOr<Type> normalizeTypeUncached(Type type, Location location,
                                             bool allowRealScalar);
static FailureOr<Type> normalizeType(Type type, Location location,
                                     bool allowRealScalar) {
  if (auto normalized =
          ScopedSemanticTypeIndex::lookupNormalizedType(type, allowRealScalar))
    return *normalized ? FailureOr<Type>(*normalized)
                       : FailureOr<Type>(failure());
  // A null entry records failure and also stops malformed recursive types.
  if (buildingNormalizationCache)
    buildingNormalizationCache->try_emplace({type, allowRealScalar}, Type{});
  auto normalized = normalizeTypeUncached(type, location, allowRealScalar);
  if (buildingNormalizationCache && succeeded(normalized))
    (*buildingNormalizationCache)[{type, allowRealScalar}] = *normalized;
  return normalized;
}
static FailureOr<Type> normalizeTypeUncached(Type type, Location location,
                                             bool allowRealScalar) {
  MLIRContext *context = type.getContext();
  if (const auto *mailbox = ScopedSemanticTypeIndex::lookupMailbox(type)) {
    if (mailbox->normalized)
      return mailbox->normalized;
    emitError(location) << "mailbox message type is cyclic or unresolved";
    return failure();
  }
  if (auto classHandle = dyn_cast<semantic::ClassHandleType>(type)) {
    SymbolRefAttr className = classHandle.getClassName();
    auto sourceName = [](StringRef symbol) {
      size_t separator = symbol.find('.');
      return separator == StringRef::npos ? symbol
                                          : symbol.drop_front(separator + 1);
    };
    if (className.getNestedReferences().size() == 1 &&
        sourceName(className.getRootReference().getValue()) == "std" &&
        sourceName(className.getLeafReference().getValue()) == "process")
      return sim::ProcessType::get(context);
    if (className.getNestedReferences().size() == 1 &&
        sourceName(className.getRootReference().getValue()) == "std" &&
        sourceName(className.getLeafReference().getValue()) == "semaphore")
      return sim::SemaphoreType::get(context);
    return sim::ClassHandleType::get(
        context, FlatSymbolRefAttr::get(
                     getSimulationClassSymbol(classHandle.getClassName())));
  }
  if (auto integer = dyn_cast<IntegerType>(type)) {
    if (!integer.isSignless()) {
      emitError(location) << "signed or unsigned builtin integer survived "
                             "semantic normalization";
      return failure();
    }
    return type;
  }
  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/false);
    if (failed(element))
      return failure();
    return sim::PackedArrayType::get(context, *element, array.getLeft(),
                                     array.getRight());
  }
  if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/true);
    if (failed(element))
      return failure();
    return sim::UnpackedArrayType::get(context, *element, array.getLeft(),
                                       array.getRight());
  }
  if (auto array = dyn_cast<semantic::PackedArrayType>(type)) {
    if (array.getSize() == 0) {
      emitError(location) << "fixed array size is outside the supported range";
      return failure();
    }
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/false);
    if (failed(element))
      return failure();
    return sim::PackedArrayType::get(context, *element, array.getSize() - 1, 0);
  }
  if (auto array = dyn_cast<semantic::UnpackedArrayType>(type)) {
    if (array.getSize() == 0) {
      emitError(location) << "fixed array size is outside the supported range";
      return failure();
    }
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/true);
    if (failed(element))
      return failure();
    return sim::UnpackedArrayType::get(context, *element, array.getSize() - 1,
                                       0);
  }
  if (auto array = dyn_cast<semantic::DynArrayType>(type)) {
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/true);
    if (failed(element))
      return failure();
    return sim::DynamicArrayType::get(context, *element);
  }
  if (auto array = dyn_cast<semantic::OpenArrayType>(type)) {
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/true);
    if (failed(element))
      return failure();
    return sim::DPIOpenArrayType::get(context, *element, array.getIsPacked());
  }
  if (auto queue = dyn_cast<semantic::QueueType>(type)) {
    FailureOr<Type> element = normalizeType(queue.getElementType(), location,
                                            /*allowRealScalar=*/true);
    if (failed(element))
      return failure();
    return sim::QueueType::get(context, *element, queue.getBound());
  }
  if (auto array = dyn_cast<semantic::AssocArrayType>(type)) {
    FailureOr<Type> key = normalizeType(array.getKeyType(), location,
                                        /*allowRealScalar=*/false);
    FailureOr<Type> element = normalizeType(array.getElementType(), location,
                                            /*allowRealScalar=*/true);
    if (failed(key) || failed(element))
      return failure();
    // An integral key indexes on its value, not on its declared packed shape:
    // `bit [63:0]` and `logic [63:0]` denote the same lookup domain as their
    // 64-bit scalar. Packed aggregates therefore collapse to that scalar so a
    // vector-typed key stays a normalized integral key. Non-packed keys
    // (string, class handle, process) have no scalar and pass through.
    Type keyType = *key;
    if (Type scalar = sim::getPackedScalarType(keyType))
      keyType = scalar;
    return sim::AssocArrayType::get(context, keyType, *element,
                                    isSignedSemanticType(array.getKeyType()),
                                    array.getWildcardIndex());
  }
  if (auto enumeration = dyn_cast<semantic::EnumType>(type);
      enumeration && isa<semantic::TimeType>(enumeration.getBaseType()))
    return normalizeType(enumeration.getBaseType(), location, allowRealScalar);
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
    FailureOr<ArrayAttr> fields =
        normalizeSourceFields(aggregate.getFields(), location,
                              aggregate.getIsUnion() && aggregate.getIsTagged(),
                              !aggregate.getIsPacked());
    if (failed(fields))
      return failure();
    if (aggregate.getIsPacked() && aggregate.getIsUnion())
      return sim::PackedUnionType::get(
          context, *fields, aggregate.getIsTagged(), aggregate.getTagBits());
    if (aggregate.getIsPacked())
      return sim::PackedStructType::get(context, *fields);
    if (aggregate.getIsUnion())
      return sim::UnpackedUnionType::get(context, *fields,
                                         aggregate.getIsTagged(), 0);
    return sim::UnpackedStructType::get(context, *fields);
  }
  if (auto structure = dyn_cast<semantic::PackedStructType>(type)) {
    FailureOr<ArrayAttr> fields =
        normalizeDictionaryFields(structure.getFields(), true, false, location);
    return failed(fields)
               ? FailureOr<Type>(failure())
               : FailureOr<Type>(sim::PackedStructType::get(context, *fields));
  }
  if (auto structure = dyn_cast<semantic::UnpackedStructType>(type)) {
    FailureOr<ArrayAttr> fields = normalizeDictionaryFields(
        structure.getFields(), false, false, location);
    return failed(fields) ? FailureOr<Type>(failure())
                          : FailureOr<Type>(
                                sim::UnpackedStructType::get(context, *fields));
  }
  if (auto unionType = dyn_cast<semantic::PackedUnionType>(type)) {
    FailureOr<ArrayAttr> fields =
        normalizeDictionaryFields(unionType.getFields(), true, true, location);
    return failed(fields) ? FailureOr<Type>(failure())
                          : FailureOr<Type>(sim::PackedUnionType::get(
                                context, *fields, false, 0));
  }
  if (auto unionType = dyn_cast<semantic::UnpackedUnionType>(type)) {
    FailureOr<ArrayAttr> fields =
        normalizeDictionaryFields(unionType.getFields(), false, true, location);
    return failed(fields) ? FailureOr<Type>(failure())
                          : FailureOr<Type>(sim::UnpackedUnionType::get(
                                context, *fields, false, 0));
  }
  if (auto width = getSemanticPackedWidth(type)) {
    if (*width == 0 || *width > std::numeric_limits<unsigned>::max()) {
      emitError(location) << "packed type has unsupported width " << *width;
      return failure();
    }
    if (isFourStateSemanticType(type))
      return sim::LogicType::get(context, static_cast<unsigned>(*width));
    return IntegerType::get(context, static_cast<unsigned>(*width));
  }
  // `time` is a four-state 64-bit unsigned integer, not a two-state one
  // (IEEE 1800-2017 Table 6-8), so an uninitialized one reads as x and its
  // arithmetic propagates unknown bits like any other four-state value.
  if (isa<semantic::TimeType>(type))
    return sim::LogicType::get(context, 64);
  if (isa<semantic::RealType, semantic::RealtimeType>(type)) {
    if (!allowRealScalar) {
      emitError(location)
          << "real and realtime are supported only as scalar variables";
      return failure();
    }
    return Float64Type::get(context);
  }
  if (isa<semantic::ShortRealType>(type)) {
    if (!allowRealScalar) {
      emitError(location) << "shortreal is not permitted in this packed type";
      return failure();
    }
    return Float32Type::get(context);
  }
  if (isa<semantic::EventType>(type))
    return sim::EventType::get(context);
  if (isa<semantic::ProcessType>(type))
    return sim::ProcessType::get(context);
  if (isa<semantic::ChandleType>(type))
    return sim::ChandleType::get(context);
  if (auto covergroup = dyn_cast<semantic::CovergroupHandleType>(type))
    return sim::CovergroupHandleType::get(
        context, SymbolRefAttr::get(context, getSimulationCovergroupSymbol(
                                                 covergroup.getCovergroupName())
                                                 .getValue()));
  if (auto interface = dyn_cast<semantic::VirtualInterfaceType>(type)) {
    std::string identity;
    llvm::raw_string_ostream stream(identity);
    stream << interface.getInterfaceName();
    return sim::VirtualInterfaceType::get(
        context, StringAttr::get(context, identity), interface.getModport());
  }
  if (isa<semantic::StringType>(type))
    return sim::StringType::get(context);
  if (isa<semantic::UntypedType>(type))
    return sim::BoxType::get(context);
  if (type.isF64() || type.isF32())
    return type;
  if (isa<sim::LogicType, sim::TimeType, sim::ContextType, sim::RefType,
          sim::NetType, sim::DriverType, sim::EventType, sim::ProcessType,
          sim::ClassHandleType, sim::VirtualInterfaceType, sim::ChandleType,
          sim::StringType, sim::DynamicArrayType, sim::QueueType,
          sim::MailboxType, sim::BoxType, sim::SemaphoreType,
          sim::AssocArrayType, sim::ManagedRefType>(type) ||
      sim::isAggregateType(type))
    return type;

  emitError(location) << "unsupported semantic type in the first simulation "
                         "slice: "
                      << type;
  return failure();
}

FailureOr<Type> getNormalizedSemanticType(Operation *op) {
  auto typeAttr = op->getAttrOfType<TypeAttr>("semantic_type");
  if (!typeAttr) {
    op->emitError(
        "semantic node requires semantic_type for simulation lowering");
    return failure();
  }
  Type semanticType = typeAttr.getValue();
  if (auto handle = dyn_cast<semantic::ClassHandleType>(semanticType)) {
    if (isStandardClassHandle(handle, "mailbox")) {
      if (const auto *mailbox = ScopedSemanticTypeIndex::lookupMailbox(handle))
        if (mailbox->normalized)
          return mailbox->normalized;
      emitError(getSemanticLocation(op))
          << "mailbox specialization has no indexed normalized type";
      return failure();
    }
  }
  return normalizeSemanticType(semanticType, getSemanticLocation(op), op);
}

FailureOr<Type> queryNormalizedSemanticType(Operation *op) {
  auto type = op->getAttrOfType<TypeAttr>("semantic_type");
  if (type &&
      isa<semantic::VoidType, semantic::UnboundedType, semantic::NullType,
          semantic::TypeReferenceType, semantic::SequenceType,
          semantic::PropertyType, semantic::SourceRangeType,
          semantic::SubroutineType>(type.getValue()))
    return failure();
  return getNormalizedSemanticType(op);
}

FailureOr<Type> normalizeSemanticType(Type type, Location location,
                                      Operation *scope) {
  FailureOr<Type> normalized = normalizeType(type, location);
  if (failed(normalized))
    return failure();
  return analysis::encodeNativeStorageLayout(
      *normalized, scope, ScopedSemanticTypeIndex::getDataLayout(scope));
}

FailureOr<DPIABIKind> getDPIABIKind(Type type, Location location) {
  FailureOr<DPIABIType> classified = classifyDPIABIType(type, location);
  if (failed(classified))
    return failure();
  return classified->kind;
}

} // namespace talos::simlowering

namespace talos {

FailureOr<DPIABIType> classifyDPIABIType(Type type, Location location) {
  using namespace simlowering;
  namespace semantic = ::talos::ir;
  // A formal is an open array when any packed or unpacked dimension is
  // unsized. The open dimension can be nested below sized dimensions, but the
  // whole formal is still passed as one svOpenArrayHandle.
  std::function<Type(Type)> findOpenElement = [&](Type current) -> Type {
    if (auto array = dyn_cast<semantic::OpenArrayType>(current)) {
      current = array.getElementType();
      while (true) {
        Type next =
            llvm::TypeSwitch<Type, Type>(current)
                .Case<semantic::RangedPackedArrayType,
                      semantic::RangedUnpackedArrayType,
                      semantic::PackedArrayType, semantic::UnpackedArrayType,
                      semantic::OpenArrayType>(
                    [](auto nested) { return nested.getElementType(); })
                .Default([](Type) { return Type{}; });
        if (!next)
          return current;
        current = next;
      }
    }
    if (auto array = dyn_cast<semantic::RangedPackedArrayType>(current))
      return findOpenElement(array.getElementType());
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(current))
      return findOpenElement(array.getElementType());
    if (auto array = dyn_cast<semantic::PackedArrayType>(current))
      return findOpenElement(array.getElementType());
    if (auto array = dyn_cast<semantic::UnpackedArrayType>(current))
      return findOpenElement(array.getElementType());
    if (auto array = dyn_cast<sim::DPIOpenArrayType>(current))
      return array.getElementType();
    if (auto array = dyn_cast<sim::PackedArrayType>(current))
      return findOpenElement(array.getElementType());
    if (auto array = dyn_cast<sim::UnpackedArrayType>(current))
      return findOpenElement(array.getElementType());
    return {};
  };
  if (Type element = findOpenElement(type)) {
    FailureOr<DPIABIType> classified = classifyDPIABIType(element, location);
    if (failed(classified))
      return failure();
    return DPIABIType{DPIABIKind::OpenArray, classified->width,
                      classified->fourState, false};
  }
  if (isa<semantic::DynArrayType, semantic::QueueType, semantic::AssocArrayType,
          sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(type)) {
    emitError(location)
        << "DPI-C dynamic-array, queue, and associative-array marshalling is "
           "unsupported";
    return failure();
  }
  if (auto enumeration = dyn_cast<semantic::EnumType>(type))
    return classifyDPIABIType(enumeration.getBaseType(), location);
  if (isa<semantic::StringType, sim::StringType>(type))
    return DPIABIType{DPIABIKind::String, 64, false, false};
  if (isa<semantic::ChandleType, sim::ChandleType>(type))
    return DPIABIType{DPIABIKind::Chandle, 64, false, false};
  if (isa<semantic::ShortRealType>(type) || type.isF32())
    return DPIABIType{DPIABIKind::ShortReal, 32, false, false};
  if (isa<semantic::RealType, semantic::RealtimeType>(type) || type.isF64())
    return DPIABIType{DPIABIKind::Real, 64, false, false};
  if (isa<semantic::TimeType>(type))
    return DPIABIType{DPIABIKind::LogicVector, 64, true, false};
  auto integral = dyn_cast<semantic::IntegralType>(type);
  if (integral) {
    std::optional<DPIABIKind> kind;
    switch (integral.getFlavor()) {
    case semantic::SVIntegralFlavor::Bit:
      kind = integral.getWidth() == 1 ? DPIABIKind::Bit : DPIABIKind::BitVector;
      break;
    case semantic::SVIntegralFlavor::Logic:
    case semantic::SVIntegralFlavor::Reg:
      kind = integral.getWidth() == 1 ? DPIABIKind::Logic
                                      : DPIABIKind::LogicVector;
      break;
    case semantic::SVIntegralFlavor::Byte:
      kind = DPIABIKind::Byte;
      break;
    case semantic::SVIntegralFlavor::ShortInt:
      kind = DPIABIKind::ShortInt;
      break;
    case semantic::SVIntegralFlavor::Int:
      kind = DPIABIKind::Int;
      break;
    case semantic::SVIntegralFlavor::LongInt:
      kind = DPIABIKind::LongInt;
      break;
    case semantic::SVIntegralFlavor::Generic:
      kind = integral.getIsFourState() ? DPIABIKind::LogicVector
                                       : DPIABIKind::BitVector;
      break;
    case semantic::SVIntegralFlavor::Integer:
    case semantic::SVIntegralFlavor::Time:
      kind = DPIABIKind::LogicVector;
      break;
    }
    if (integral.getWidth() == 0 ||
        integral.getWidth() > std::numeric_limits<uint32_t>::max()) {
      emitError(location) << "DPI packed width is outside the supported range";
      return failure();
    }
    if (!kind) {
      emitError(location) << "unknown DPI integral type category";
      return failure();
    }
    return DPIABIType{*kind, static_cast<uint32_t>(integral.getWidth()),
                      integral.getIsFourState(), integral.getIsSigned()};
  }

  bool unpackedArray =
      isa<semantic::RangedUnpackedArrayType, semantic::UnpackedArrayType,
          sim::UnpackedArrayType>(type);
  bool unpackedStruct =
      isa<semantic::UnpackedStructType, sim::UnpackedStructType>(type);
  bool unpackedUnion =
      isa<semantic::UnpackedUnionType, sim::UnpackedUnionType>(type);
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
    unpackedStruct = !aggregate.getIsPacked() && !aggregate.getIsUnion();
    unpackedUnion = !aggregate.getIsPacked() && aggregate.getIsUnion();
  }
  if (unpackedUnion) {
    emitError(location)
        << "DPI-C permits unions in formal aggregate types only when packed";
    return failure();
  }
  if (unpackedArray || unpackedStruct) {
    std::optional<uint64_t> width;
    bool normalizedAggregate =
        isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type);
    if (normalizedAggregate)
      width = sim::getProvenanceSpan(type);
    bool aggregateFourState = false;
    uint64_t semanticWidth = 0;
    auto validateChild = [&](Type child, uint64_t count = 1) -> LogicalResult {
      FailureOr<DPIABIType> childABI = classifyDPIABIType(child, location);
      if (failed(childABI))
        return failure();
      aggregateFourState |= childABI->fourState;
      if (!normalizedAggregate) {
        if (count != 0 && childABI->width > UINT64_MAX / count)
          return failure();
        uint64_t contribution = uint64_t{childABI->width} * count;
        if (semanticWidth > UINT64_MAX - contribution)
          return failure();
        semanticWidth += contribution;
      }
      return success();
    };
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
      std::optional<uint64_t> count =
          getRangeExtent(array.getLeft(), array.getRight());
      if (!count || failed(validateChild(array.getElementType(), *count)))
        return failure();
    } else if (auto array = dyn_cast<semantic::UnpackedArrayType>(type)) {
      if (failed(validateChild(array.getElementType(), array.getSize())))
        return failure();
    } else if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
      if (failed(validateChild(array.getElementType())))
        return failure();
    } else if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
      for (Attribute fieldAttr : aggregate.getFields()) {
        auto field = dyn_cast<DictionaryAttr>(fieldAttr);
        auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
        if (!fieldType || failed(validateChild(fieldType.getValue())))
          return failure();
      }
    } else if (auto structure = dyn_cast<semantic::UnpackedStructType>(type)) {
      for (NamedAttribute field : structure.getFields()) {
        auto fieldType = dyn_cast<TypeAttr>(field.getValue());
        if (!fieldType || failed(validateChild(fieldType.getValue())))
          return failure();
      }
    } else {
      for (Attribute fieldAttr :
           cast<sim::UnpackedStructType>(type).getFields()) {
        auto field = dyn_cast<sim::FieldAttr>(fieldAttr);
        if (!field || failed(validateChild(field.getType())))
          return failure();
      }
    }
    if (!normalizedAggregate)
      width = semanticWidth;
    if (!width || *width == 0 ||
        *width > std::numeric_limits<uint32_t>::max()) {
      emitError(location)
          << "DPI sized aggregate has no bounded transport representation";
      return failure();
    }
    return DPIABIType{DPIABIKind::UnpackedAggregate,
                      static_cast<uint32_t>(*width), aggregateFourState, false};
  }

  std::optional<uint64_t> width = getSemanticPackedWidth(type);
  bool packedAggregate =
      isa<semantic::RangedPackedArrayType, semantic::PackedArrayType,
          semantic::PackedStructType, semantic::PackedUnionType>(type);
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type))
    packedAggregate = aggregate.getIsPacked();
  if (!packedAggregate || !width || *width == 0 ||
      *width > std::numeric_limits<uint32_t>::max()) {
    emitError(location)
        << "DPI-C supports only string, chandle, scalar predefined "
           "integers, scalar bit/logic, enums, and fixed packed integral "
           "values";
    return failure();
  }
  bool fourState = isFourStateSemanticType(type);
  // The C representation follows the declared bit/logic flavor even when
  // --two-state projects executable storage to integers. Transport's domain
  // remains independent: a logic-vector C argument can marshal integer data.
  bool logicABI = fourState;
  auto includeLeaf = [&](Type child) -> LogicalResult {
    FailureOr<DPIABIType> abi = classifyDPIABIType(child, location);
    if (failed(abi))
      return failure();
    logicABI |=
        abi->kind == DPIABIKind::Logic || abi->kind == DPIABIKind::LogicVector;
    return success();
  };
  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
    if (failed(includeLeaf(array.getElementType())))
      return failure();
  } else if (auto array = dyn_cast<semantic::PackedArrayType>(type)) {
    if (failed(includeLeaf(array.getElementType())))
      return failure();
  } else if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
    for (Attribute attr : aggregate.getFields()) {
      auto field = dyn_cast<DictionaryAttr>(attr);
      auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
      if (!fieldType || failed(includeLeaf(fieldType.getValue())))
        return failure();
    }
  } else {
    DictionaryAttr fields =
        isa<semantic::PackedStructType>(type)
            ? cast<semantic::PackedStructType>(type).getFields()
            : cast<semantic::PackedUnionType>(type).getFields();
    for (NamedAttribute field : fields) {
      auto fieldType = dyn_cast<TypeAttr>(field.getValue());
      if (!fieldType || failed(includeLeaf(fieldType.getValue())))
        return failure();
    }
  }
  return DPIABIType{logicABI ? DPIABIKind::LogicVector : DPIABIKind::BitVector,
                    static_cast<uint32_t>(*width), fourState,
                    simlowering::isSignedSemanticType(type)};
}

FailureOr<dpi::AggregateABIAttr>
simlowering::makeDPIAggregateABI(Type semanticType, Type normalizedType,
                                 Location location, Builder &builder,
                                 bool compactTransport) {
  namespace semantic = ::talos::ir;
  struct Node {
    bool array = false;
    bool descending = false;
    uint64_t count = 0;
    Type element;
    SmallVector<Type> fields;
  };
  struct Shape {
    uint64_t size = 0;
    uint64_t alignment = 1;
  };
  auto alignTo = [](uint64_t value,
                    uint64_t alignment) -> std::optional<uint64_t> {
    if (alignment == 0 || (alignment & (alignment - 1)) != 0 ||
        value > UINT64_MAX - alignment + 1)
      return std::nullopt;
    return (value + alignment - 1) & ~(alignment - 1);
  };
  auto node = [](Type type) -> FailureOr<Node> {
    Node result;
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
      int64_t left = array.getLeft(), right = array.getRight();
      uint64_t distance =
          left >= right
              ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
              : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
      if (distance == UINT64_MAX)
        return failure();
      result.array = true;
      result.descending = left > right;
      result.count = distance + 1;
      result.element = array.getElementType();
    } else if (auto array = dyn_cast<semantic::UnpackedArrayType>(type)) {
      if (array.getSize() == 0)
        return failure();
      result.array = true;
      result.count = array.getSize();
      result.element = array.getElementType();
    } else if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
      if (aggregate.getIsPacked())
        return result;
      if (aggregate.getIsUnion())
        return failure();
      for (Attribute attribute : aggregate.getFields()) {
        auto field = dyn_cast<DictionaryAttr>(attribute);
        auto typeAttr = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
        if (!typeAttr)
          return failure();
        result.fields.push_back(typeAttr.getValue());
      }
    } else if (auto structure = dyn_cast<semantic::UnpackedStructType>(type)) {
      for (NamedAttribute field : structure.getFields()) {
        auto typeAttr = dyn_cast<TypeAttr>(field.getValue());
        if (!typeAttr)
          return failure();
        result.fields.push_back(typeAttr.getValue());
      }
    }
    return result;
  };
  auto leafShape = [&](Type type) -> FailureOr<Shape> {
    FailureOr<DPIABIType> abi = classifyDPIABIType(type, location);
    if (failed(abi) || abi->kind == DPIABIKind::OpenArray ||
        abi->kind == DPIABIKind::UnpackedAggregate)
      return failure();
    switch (abi->kind) {
    case DPIABIKind::Bit:
    case DPIABIKind::Logic:
    case DPIABIKind::Byte:
      return Shape{1, 1};
    case DPIABIKind::ShortInt:
      return Shape{2, 2};
    case DPIABIKind::Int:
    case DPIABIKind::ShortReal:
      return Shape{4, 4};
    case DPIABIKind::LongInt:
    case DPIABIKind::Real:
    case DPIABIKind::String:
    case DPIABIKind::Chandle:
      return Shape{8, 8};
    case DPIABIKind::BitVector:
      return Shape{((uint64_t{abi->width} + 31) / 32) * 4, 4};
    case DPIABIKind::LogicVector:
      return Shape{((uint64_t{abi->width} + 31) / 32) * 8, 4};
    case DPIABIKind::OpenArray:
    case DPIABIKind::UnpackedAggregate:
      return failure();
    }
    return failure();
  };
  DenseMap<Type, std::optional<Shape>> shapeCache;
  std::function<FailureOr<Shape>(Type)> shape =
      [&](Type type) -> FailureOr<Shape> {
    auto [cached, inserted] = shapeCache.try_emplace(type, std::nullopt);
    if (!inserted) {
      if (cached->second)
        return *cached->second;
      return failure();
    }
    auto finish = [&](Shape result) -> FailureOr<Shape> {
      shapeCache[type] = result;
      return result;
    };
    FailureOr<Node> current = node(type);
    if (failed(current))
      return failure();
    if (current->array) {
      FailureOr<Shape> element = shape(current->element);
      if (failed(element) || element->size > UINT64_MAX / current->count)
        return failure();
      return finish(Shape{element->size * current->count, element->alignment});
    }
    if (current->fields.empty()) {
      FailureOr<Shape> leaf = leafShape(type);
      if (failed(leaf))
        return failure();
      return finish(*leaf);
    }
    Shape result;
    for (Type fieldType : current->fields) {
      FailureOr<Shape> field = shape(fieldType);
      if (failed(field))
        return failure();
      std::optional<uint64_t> offset = alignTo(result.size, field->alignment);
      if (!offset || field->size > UINT64_MAX - *offset)
        return failure();
      result.size = *offset + field->size;
      result.alignment = std::max(result.alignment, field->alignment);
    }
    std::optional<uint64_t> final = alignTo(result.size, result.alignment);
    if (!final)
      return failure();
    result.size = *final;
    return finish(result);
  };
  DenseMap<Type, std::optional<uint64_t>> compactWidthCache;
  std::function<std::optional<uint64_t>(Type)> compactWidth =
      [&](Type type) -> std::optional<uint64_t> {
    auto [cached, inserted] = compactWidthCache.try_emplace(type, std::nullopt);
    if (!inserted)
      return cached->second;
    auto finish = [&](uint64_t result) -> std::optional<uint64_t> {
      compactWidthCache[type] = result;
      return result;
    };
    FailureOr<Node> current = node(type);
    if (failed(current))
      return std::nullopt;
    if (current->array) {
      std::optional<uint64_t> element = compactWidth(current->element);
      if (!element || *element > UINT64_MAX / current->count)
        return std::nullopt;
      return finish(*element * current->count);
    }
    if (!current->fields.empty()) {
      uint64_t total = 0;
      for (Type field : current->fields) {
        std::optional<uint64_t> width = compactWidth(field);
        if (!width || *width > UINT64_MAX - total)
          return std::nullopt;
        total += *width;
      }
      return finish(total);
    }
    FailureOr<DPIABIType> abi = classifyDPIABIType(type, location);
    return succeeded(abi) ? finish(abi->width) : std::nullopt;
  };
  FailureOr<Shape> cShape = shape(semanticType);
  if (failed(cShape) || cShape->size == 0 || cShape->size > INT64_MAX ||
      cShape->alignment > UINT32_MAX)
    return emitError(location)
               << "DPI aggregate C layout is not representable for "
               << semanticType,
           failure();
  SmallVector<int64_t> records;
  uint64_t stringCount = 0;
  std::function<LogicalResult(Type, Type, uint64_t, uint64_t)> emit =
      [&](Type source, Type normalized, uint64_t bitBase,
          uint64_t byteBase) -> LogicalResult {
    FailureOr<Node> current = node(source);
    if (failed(current))
      return failure();
    if (current->array || !current->fields.empty()) {
      uint64_t count = current->array ? current->count : current->fields.size();
      if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(normalized) ||
          sim::getAggregateNumElements(normalized) != count)
        return failure();
      if (current->array) {
        FailureOr<Shape> elementShape = shape(current->element);
        std::optional<uint64_t> compactElement =
            compactTransport ? compactWidth(current->element) : std::nullopt;
        uint64_t firstOrdinal = current->descending ? count - 1 : 0;
        auto locationOf = [&](uint64_t ordinal)
            -> std::optional<std::pair<uint64_t, uint64_t>> {
          if (!compactTransport)
            return sim::getAggregateProvenanceSubelement(
                normalized, static_cast<unsigned>(ordinal));
          if (!compactElement || ordinal >= count ||
              count - 1 - ordinal > UINT64_MAX / *compactElement)
            return std::nullopt;
          return std::pair<uint64_t, uint64_t>{
              (count - 1 - ordinal) * *compactElement, *compactElement};
        };
        auto first = locationOf(firstOrdinal);
        auto second =
            count > 1 ? locationOf(current->descending ? firstOrdinal - 1 : 1)
                      : std::optional<std::pair<uint64_t, uint64_t>>{};
        if (failed(elementShape) || !first)
          return failure();
        int64_t stride = second ? static_cast<int64_t>(second->first) -
                                      static_cast<int64_t>(first->first)
                                : static_cast<int64_t>(first->second);
        size_t repeat = records.size();
        records.append({1, static_cast<int64_t>(bitBase + first->first),
                        static_cast<int64_t>(byteBase),
                        static_cast<int64_t>(count), stride,
                        static_cast<int64_t>(elementShape->size), 0, 0});
        size_t bodyStart = records.size();
        uint64_t stringsBefore = stringCount;
        if (failed(emit(current->element,
                        sim::getAggregateElementType(
                            normalized, static_cast<unsigned>(firstOrdinal)),
                        0, 0)))
          return failure();
        uint64_t bodyRecords = (records.size() - bodyStart) / 8;
        uint64_t bodyStrings = stringCount - stringsBefore;
        if (bodyRecords == 0 || bodyRecords > INT64_MAX ||
            (bodyStrings && count > (UINT64_MAX - stringsBefore) / bodyStrings))
          return failure();
        stringCount = stringsBefore + bodyStrings * count;
        records[repeat + 7] = static_cast<int64_t>(bodyRecords);
        return success();
      }
      uint64_t cursor = 0;
      std::optional<uint64_t> compactCursor =
          compactTransport ? compactWidth(source) : std::nullopt;
      if (compactTransport && !compactCursor)
        return failure();
      for (auto [ordinal, field] : llvm::enumerate(current->fields)) {
        FailureOr<Shape> fieldShape = shape(field);
        auto provenance = sim::getAggregateProvenanceSubelement(
            normalized, static_cast<unsigned>(ordinal));
        std::optional<uint64_t> fieldBits =
            compactTransport ? compactWidth(field) : std::nullopt;
        if (failed(fieldShape) || !provenance ||
            (compactTransport && (!fieldBits || *fieldBits > *compactCursor)))
          return failure();
        if (compactTransport)
          *compactCursor -= *fieldBits;
        std::optional<uint64_t> offset = alignTo(cursor, fieldShape->alignment);
        if (!offset ||
            failed(emit(field,
                        sim::getAggregateElementType(normalized, ordinal),
                        bitBase + (compactTransport ? *compactCursor
                                                    : provenance->first),
                        byteBase + *offset)))
          return failure();
        cursor = *offset + fieldShape->size;
      }
      return success();
    }
    FailureOr<DPIABIType> abi = classifyDPIABIType(source, location);
    if (failed(abi) || abi->kind == DPIABIKind::OpenArray ||
        abi->kind == DPIABIKind::UnpackedAggregate || bitBase > INT64_MAX ||
        byteBase > INT64_MAX)
      return failure();
    if (abi->kind == DPIABIKind::String) {
      if (stringCount == UINT64_MAX)
        return failure();
      ++stringCount;
    }
    records.append(
        {0, static_cast<int64_t>(bitBase), static_cast<int64_t>(byteBase),
         static_cast<int64_t>(abi->kind), static_cast<int64_t>(abi->width),
         sim::containsFourStateLeaf(normalized) ? 1 : 0, abi->isSigned ? 1 : 0,
         0});
    return success();
  };
  if (failed(emit(semanticType, normalizedType, 0, 0)))
    return emitError(location) << "cannot construct DPI aggregate leaf layout",
           failure();
  return dpi::AggregateABIAttr::get(builder.getContext(), cShape->size,
                                    static_cast<uint32_t>(cShape->alignment),
                                    stringCount,
                                    builder.getDenseI64ArrayAttr(records));
}

StringRef getDPICTypeSpelling(const DPIABIType &type) {
  switch (type.kind) {
  case DPIABIKind::Bit:
    return "svBit";
  case DPIABIKind::Logic:
    return "svLogic";
  case DPIABIKind::Byte:
    return type.isSigned ? "int8_t" : "uint8_t";
  case DPIABIKind::ShortInt:
    return type.isSigned ? "int16_t" : "uint16_t";
  case DPIABIKind::Int:
    return type.isSigned ? "int32_t" : "uint32_t";
  case DPIABIKind::LongInt:
    return type.isSigned ? "int64_t" : "uint64_t";
  case DPIABIKind::BitVector:
    return "svBitVecVal";
  case DPIABIKind::LogicVector:
    return "svLogicVecVal";
  case DPIABIKind::String:
    return "const char *";
  case DPIABIKind::Chandle:
    return "void *";
  case DPIABIKind::ShortReal:
    return "float";
  case DPIABIKind::Real:
    return "double";
  case DPIABIKind::OpenArray:
    return "svOpenArrayHandle";
  case DPIABIKind::UnpackedAggregate:
    llvm_unreachable("unpacked aggregate spelling requires a generated type");
  }
  llvm_unreachable("unknown DPI ABI kind");
}

} // namespace talos

namespace talos::simlowering {

StringRef getHierarchyName(Operation *op) {
  if (auto name = op->getAttrOfType<StringAttr>("hierarchical_name"))
    return name.getValue();
  if (auto name = op->getAttrOfType<StringAttr>("name"))
    return name.getValue();
  return {};
}

StringRef getDisplayHierarchyName(Operation *op) {
  if (auto name = op->getAttrOfType<StringAttr>("display_hierarchical_name"))
    return name.getValue();
  return getHierarchyName(op);
}

StringAttr getSystemScopeDisplayPath(semantic::SVCallExpressionOp op) {
  if (StringAttr display = op.getSystemScopeDisplayPathAttr())
    return display;
  return op.getSystemScopePathAttr();
}

StringRef getDebugName(Operation *op) {
  if (auto name = op->getAttrOfType<StringAttr>("name"))
    return name.getValue();
  return {};
}

/// The plans, one per class or contained object that the call may find, among
/// the children of a randomize() call that selects one of them.
static SmallVector<semantic::SVCallExpressionOp>
getRandomizeAlternatives(semantic::SVCallExpressionOp call) {
  SmallVector<semantic::SVCallExpressionOp> alternatives;
  if (sim::has<sim::metadata::RandomizeDispatch>(call) ||
      sim::has<sim::metadata::RandomizeNestedDispatch>(call))
    for (Operation *child : getChildren(call))
      if (auto alternative = dyn_cast<semantic::SVCallExpressionOp>(child);
          alternative &&
          (sim::has<sim::metadata::Randomize>(alternative) ||
           sim::has<sim::metadata::RandomizeNestedDispatch>(alternative)) &&
          (sim::has<sim::metadata::RandomizePlanClass>(alternative) ||
           sim::has<sim::metadata::RandomizeNestedPlans>(alternative)))
        alternatives.push_back(alternative);
  return alternatives;
}

SmallVector<semantic::SVCallExpressionOp>
getRandomizePlans(semantic::SVCallExpressionOp randomize) {
  SmallVector<semantic::SVCallExpressionOp> plans{randomize};
  for (size_t index = 0; index < plans.size();) {
    SmallVector<semantic::SVCallExpressionOp> alternatives =
        getRandomizeAlternatives(plans[index]);
    if (alternatives.empty()) {
      ++index;
      continue;
    }
    plans.erase(plans.begin() + index);
    plans.append(alternatives);
  }
  return plans;
}

bool isRandomizeAlternative(semantic::SVCallExpressionOp call) {
  auto parent = call->getParentOfType<semantic::SVCallExpressionOp>();
  return parent && llvm::is_contained(getRandomizeAlternatives(parent), call);
}

StringRef getInstanceMemberPath(Operation *op) {
  auto body = op->getParentOfType<semantic::SVInstanceBodySymbolOp>();
  // The path that the source shows: declarations that share it, such as those
  // of two generate blocks of which one is instantiated, have private ones.
  // Each name in it is spelled as IEEE 1800-2023 5.6.1 has it, an escaped one
  // with its backslash and its space, so that the member \f.b of the interface
  // is not the variable b of its subroutine f.
  StringRef path = getDisplayHierarchyName(op);
  if (body && path.consume_front(getDisplayHierarchyName(body)) &&
      path.consume_front(".") && !path.empty())
    return path;
  return getDebugName(op);
}

semantic::SVInstanceBodySymbolOp getInterfaceMemberOwner(Operation *op) {
  Operation *parent = op->getParentOp();
  while (isa_and_nonnull<semantic::SVGenerateBlockSymbolOp,
                         semantic::SVGenerateBlockArraySymbolOp>(parent))
    parent = parent->getParentOp();
  auto body = dyn_cast_or_null<semantic::SVInstanceBodySymbolOp>(parent);
  return body && body->hasAttr("virtual_interface_identity") &&
                 !isCompileTimeOnlyInstanceMember(body)
             ? body
             : semantic::SVInstanceBodySymbolOp{};
}

semantic::SVInstanceBodySymbolOp getInterfaceLocalOwner(Operation *op) {
  Operation *outer = op;
  while (
      isa_and_nonnull<semantic::SVSubroutineSymbolOp,
                      semantic::SVStatementBlockSymbolOp>(outer->getParentOp()))
    outer = outer->getParentOp();
  return outer == op ? semantic::SVInstanceBodySymbolOp{}
                     : getInterfaceMemberOwner(outer);
}

StringRef getVirtualInterfaceCalleeMember(semantic::SVCallExpressionOp call) {
  if (auto member =
          call->getAttrOfType<StringAttr>("virtual_interface_callee_member"))
    return member.getValue();
  return call.getCalleeName();
}

FailureOr<ParsedConstant> parseSVInteger(StringRef spelling, unsigned width,
                                         Location location) {
  if (width == 0) {
    emitError(location) << "cannot parse an integer literal at zero width";
    return failure();
  }
  std::string clean;
  clean.reserve(spelling.size());
  for (char c : spelling)
    if (c != '_')
      clean.push_back(static_cast<char>(std::tolower(c)));
  StringRef text(clean);
  bool negative = false;
  if (text.consume_front("-"))
    negative = true;
  else
    text.consume_front("+");
  size_t quote = text.find('\'');
  unsigned radix = 10;
  unsigned literalWidth = width;
  bool explicitlySized = false;
  bool basedSigned = false;
  StringRef digits = text;
  if (quote != StringRef::npos) {
    StringRef size = text.take_front(quote);
    if (!size.empty()) {
      uint64_t parsedSize = 0;
      if (size.getAsInteger(10, parsedSize) || parsedSize == 0 ||
          parsedSize > std::numeric_limits<unsigned>::max()) {
        emitError(location) << "invalid size in SystemVerilog integer literal '"
                            << spelling << "'";
        return failure();
      }
      literalWidth = static_cast<unsigned>(parsedSize);
      explicitlySized = true;
    }
    StringRef suffix = text.drop_front(quote + 1);
    basedSigned = suffix.consume_front("s");
    if (suffix.empty()) {
      emitError(location) << "invalid SystemVerilog integer literal '"
                          << spelling << "'";
      return failure();
    }
    switch (suffix.front()) {
    case 'b':
      radix = 2;
      break;
    case 'o':
      radix = 8;
      break;
    case 'd':
      radix = 10;
      break;
    case 'h':
      radix = 16;
      break;
    default:
      emitError(location) << "unsupported literal base in '" << spelling << "'";
      return failure();
    }
    digits = suffix.drop_front();
  }
  if (digits.empty()) {
    emitError(location) << "invalid SystemVerilog integer literal '" << spelling
                        << "'";
    return failure();
  }

  bool signedLiteral = quote == StringRef::npos || basedSigned;
  bool hasUnknown =
      digits.contains('x') || digits.contains('z') || digits.contains('?');

  // Validate the digit string before using it to derive an unsized literal's
  // width. IEEE 1800-2017 5.7.1 permits exactly one x, z, or ? digit in a
  // decimal based literal; nondecimal based literals admit those digits in
  // any position.
  if (radix == 10 && hasUnknown) {
    if (quote == StringRef::npos || digits.size() != 1 ||
        (digits.front() != 'x' && digits.front() != 'z' &&
         digits.front() != '?')) {
      emitError(location) << "invalid decimal X/Z integer literal '" << spelling
                          << "'";
      return failure();
    }
  } else {
    for (char c : digits) {
      if (c == 'x' || c == 'z' || c == '?')
        continue;
      unsigned digit = llvm::hexDigitValue(c);
      if (digit == static_cast<unsigned>(-1) || digit >= radix) {
        emitError(location)
            << "invalid digit in integer literal '" << spelling << "'";
        return failure();
      }
    }
  }

  // A based number without a size is self-determined and at least 32 bits
  // wide. For binary/octal/hexadecimal spellings, every nonleading digit
  // contributes a complete digit group while the leading known digit
  // contributes only its significant bits. A leading X/Z contributes no
  // significant bits but retains every following group. This is the rule
  // used by the source frontend and follows 5.7.1's minimum-width and
  // leading-padding requirements.
  bool unsizedBased = quote == 0;
  if (unsizedBased) {
    uint64_t requiredWidth = 0;
    if (radix == 10) {
      if (!hasUnknown) {
        requiredWidth = APInt::getSufficientBitsNeeded(digits, radix);
        // An unsized signed decimal based literal needs a separate sign bit;
        // unlike a nondecimal digit string, its token denotes a magnitude.
        if (basedSigned)
          ++requiredWidth;
        requiredWidth = std::min<uint64_t>(
            requiredWidth, std::numeric_limits<unsigned>::max());
      }
    } else {
      unsigned group = radix == 2 ? 1 : radix == 8 ? 3 : 4;
      SmallVector<char> normalizedDigits;
      normalizedDigits.reserve(digits.size());
      for (char c : digits) {
        bool unknown = c == 'x' || c == 'z' || c == '?';
        unsigned digit = unknown ? 0 : llvm::hexDigitValue(c);
        if (!unknown && digit == 0 && normalizedDigits.size() == 1 &&
            normalizedDigits.front() == '0')
          continue;
        if (!unknown && digit != 0 && normalizedDigits.size() == 1 &&
            normalizedDigits.front() == '0')
          normalizedDigits.clear();
        normalizedDigits.push_back(c);
      }
      if (normalizedDigits.empty())
        normalizedDigits.push_back('0');

      uint64_t trailingDigits = normalizedDigits.size() - 1;
      uint64_t maximum = std::numeric_limits<unsigned>::max();
      requiredWidth =
          trailingDigits > maximum / group ? maximum : trailingDigits * group;
      char leading = normalizedDigits.front();
      if (leading != 'x' && leading != 'z' && leading != '?') {
        unsigned digit = llvm::hexDigitValue(leading);
        unsigned leadingWidth = APInt(4, digit).getActiveBits();
        requiredWidth =
            std::min<uint64_t>(maximum, requiredWidth + leadingWidth);
      }
    }
    literalWidth = static_cast<unsigned>(std::max<uint64_t>(32, requiredWidth));
  }

  // Unary minus is applied to the declared or self-determined literal before
  // its result is resized for the caller. Therefore an X/Z bit that survives
  // literal-width truncation poisons the entire arithmetic result even when
  // that bit would sit above the requested result width. Determine this from
  // digit positions rather than allocating a potentially enormous declared
  // width. Conversely, an unknown group wholly above the literal width is
  // discarded before the operator and cannot affect the result.
  if (negative && hasUnknown) {
    bool operandHasUnknown = radix == 10;
    if (radix != 10) {
      unsigned group = radix == 2 ? 1 : radix == 8 ? 3 : 4;
      uint64_t bit = 0;
      for (char c : llvm::reverse(digits)) {
        if (bit >= literalWidth)
          break;
        if (c == 'x' || c == 'z' || c == '?') {
          operandHasUnknown = true;
          break;
        }
        bit += group;
      }
    }
    if (operandHasUnknown)
      return ParsedConstant{APInt(width, 0), APInt::getAllOnes(width)};
  }

  auto resize = [&](APInt value, APInt unknown) -> ParsedConstant {
    // 5.7.1 gives an unsized unsigned literal whose high bit is X/Z the same
    // X/Z fill through its wider expression context. Extending both planes
    // from that bit preserves X versus Z.
    bool fillUnsizedUnknown =
        unsizedBased && unknown.isSignBitSet() && width > unknown.getBitWidth();
    if (signedLiteral || fillUnsizedUnknown)
      return {value.sextOrTrunc(width), unknown.sextOrTrunc(width)};
    return {value.zextOrTrunc(width), unknown.zextOrTrunc(width)};
  };

  // If a declared size is wider than the requested result, only its low
  // `width` bits can survive. Materializing no more than those bits avoids an
  // allocation proportional to an otherwise valid but enormous size token.
  unsigned materializedWidth = std::min(literalWidth, width);
  APInt value(materializedWidth, 0), unknown(materializedWidth, 0);
  if (!hasUnknown) {
    // APInt's string constructor requires a width that can hold the literal,
    // and wraps silently in a no-assert build otherwise. Parse at the width
    // the digits need, then apply the explicitly declared size. IEEE
    // 1800-2017 5.7.1 requires excess high bits of a sized literal to be
    // discarded; only an unsized spelling that contradicts its semantic width
    // remains malformed IR.
    unsigned needed = APInt::getSufficientBitsNeeded(digits, radix);
    unsigned parseWidth = std::max(needed, materializedWidth);
    APInt parsed(parseWidth, digits, radix);
    bool fits = explicitlySized || parsed.getActiveBits() <= literalWidth;
    if (negative && quote == StringRef::npos) {
      APInt signedLimit(parseWidth, 1);
      signedLimit <<= literalWidth - 1;
      fits = parsed.ule(signedLimit);
    }
    if (!fits) {
      emitError(location) << "integer literal '" << spelling
                          << "' does not fit " << "in " << literalWidth
                          << " bits";
      return failure();
    }
    parsed = parsed.trunc(materializedWidth);
    if (negative)
      parsed.negate();
    return resize(parsed, unknown);
  }
  if (radix == 10) {
    unknown.setAllBits();
    if (digits.front() == 'z' || digits.front() == '?')
      value.setAllBits();
    return resize(value, unknown);
  }
  unsigned group = radix == 2 ? 1 : radix == 8 ? 3 : 4;
  unsigned bit = 0;
  for (char c : llvm::reverse(digits)) {
    if (bit >= materializedWidth)
      break;
    if (c == 'x' || c == 'z' || c == '?') {
      for (unsigned i = 0; i < group && bit + i < materializedWidth; ++i) {
        unknown.setBit(bit + i);
        if (c == 'z' || c == '?')
          value.setBit(bit + i);
      }
    } else {
      unsigned digit = llvm::hexDigitValue(c);
      for (unsigned i = 0; i < group && bit + i < materializedWidth; ++i)
        if (digit & (1u << i))
          value.setBit(bit + i);
    }
    bit += group;
  }

  // When the written digits do not fill the declared size, 5.7.1 requires
  // the leftmost x or z digit to fill all remaining high bits. Known leading
  // digits retain the ordinary zero extension.
  char leading = digits.front();
  if (bit < materializedWidth &&
      (leading == 'x' || leading == 'z' || leading == '?')) {
    for (unsigned i = bit; i < materializedWidth; ++i) {
      unknown.setBit(i);
      if (leading == 'z' || leading == '?')
        value.setBit(i);
    }
  }
  if (negative)
    value.negate();
  return resize(value, unknown);
}

/// Splits the spelling of an aggregate constant's elements, `a,[b,c],"d"`, at
/// its top-level commas; brackets and commas in a string are its own
/// characters. A string opens at a `"` that starts an element. When
/// `escaped`, a `\` escapes the character after it, and the next other `"`
/// closes the string. Otherwise the elaborated spelling quotes a string
/// without escaping it, and the string closes at the `"` that a separator, a
/// `]`, or the end follows. Returns false for unbalanced brackets or quotes.
static bool splitConstantElements(StringRef text,
                                  SmallVectorImpl<StringRef> &elements,
                                  bool escaped) {
  unsigned depth = 0;
  size_t begin = 0;
  bool quoted = false;
  bool elementStart = true;
  for (size_t index = 0; index != text.size(); ++index) {
    char character = text[index];
    if (quoted) {
      if (escaped && character == '\\') {
        ++index;
        continue;
      }
      if (character != '"')
        continue;
      StringRef rest = text.drop_front(index + 1).ltrim();
      quoted = !escaped &&
               !(rest.empty() || rest.front() == ',' || rest.front() == ']');
      continue;
    }
    if (character == ' ')
      continue;
    if (character == '"' && elementStart) {
      quoted = true;
      elementStart = false;
      continue;
    }
    elementStart = character == '[' || character == ',';
    if (character == '[') {
      ++depth;
    } else if (character == ']') {
      if (depth == 0)
        return false;
      --depth;
    } else if (character == ',' && depth == 0) {
      elements.push_back(text.slice(begin, index));
      begin = index + 1;
    }
  }
  elements.push_back(text.drop_front(begin));
  return depth == 0 && !quoted;
}

/// The characters of a string that an aggregate constant's spelling quotes.
static StringRef unquoteConstantString(StringRef spelling) {
  StringRef trimmed = spelling.trim();
  if (trimmed.size() >= 2 && trimmed.front() == '"' && trimmed.back() == '"')
    return trimmed.drop_front().drop_back();
  return spelling;
}

/// The characters of a string that an aggregate constant's spelling quotes
/// with `\` escapes, or nothing for another spelling.
static std::optional<std::string> unescapeConstantString(StringRef spelling) {
  StringRef trimmed = spelling.trim();
  if (trimmed.size() < 2 || !trimmed.consume_front("\"") ||
      !trimmed.consume_back("\""))
    return std::nullopt;
  std::string characters;
  characters.reserve(trimmed.size());
  for (size_t index = 0; index != trimmed.size(); ++index) {
    if (trimmed[index] == '\\' && ++index == trimmed.size())
      return std::nullopt;
    characters += trimmed[index];
  }
  return characters;
}

FailureOr<sim::FrozenConstantAttr>
freezeConstantSpelling(Type normalized, Type source, StringRef spelling,
                       Location location, bool escapedStrings) {
  Builder builder(normalized.getContext());
  std::function<FailureOr<sim::FrozenConstantAttr>(Type, Type, StringRef)>
      freeze;
  // An element or member of an aggregate. A string one is quoted, with
  // escapes when `escapedStrings`.
  auto freezeElement =
      [&](Type normalizedType, Type sourceType,
          StringRef text) -> FailureOr<sim::FrozenConstantAttr> {
    if (!escapedStrings || !isa<sim::StringType>(normalizedType))
      return freeze(normalizedType, sourceType, text);
    std::optional<std::string> characters = unescapeConstantString(text);
    if (!characters) {
      emitError(location) << "malformed string constant '" << text << "'";
      return failure();
    }
    return sim::FrozenConstantAttr::get(builder.getContext(), normalizedType,
                                        builder.getStringAttr(*characters),
                                        /*isSigned=*/false);
  };
  freeze = [&](Type normalizedType, Type sourceType,
               StringRef text) -> FailureOr<sim::FrozenConstantAttr> {
    Attribute payload;
    if (isa<sim::EventType, sim::ClassHandleType>(normalizedType)) {
      if (text.trim() != "null") {
        emitError(location) << "invalid handle constant '" << text << "'";
        return failure();
      }
      payload = builder.getUnitAttr();
    } else if (isa<sim::StringType>(normalizedType)) {
      // IEEE 1800-2017 5.9 makes a string literal's value exactly the
      // characters it encloses, so its spelling is taken as written -- padding
      // is part of the value, not layout around it.
      payload = builder.getStringAttr(text);
    } else if (isa<FloatType>(normalizedType)) {
      double value = 0.0;
      StringRef spelling = text.trim();
      if (spelling.getAsDouble(value)) {
        emitError(location) << "invalid real constant '" << spelling << "'";
        return failure();
      }
      payload = builder.getFloatAttr(normalizedType, value);
    } else if (Type element = sim::getContainerElement(normalizedType)) {
      Type sourceElement, sourceKey;
      if (auto queue = dyn_cast<semantic::QueueType>(sourceType))
        sourceElement = queue.getElementType();
      else if (auto array = dyn_cast<semantic::DynArrayType>(sourceType))
        sourceElement = array.getElementType();
      else if (auto map = dyn_cast<semantic::AssocArrayType>(sourceType)) {
        sourceElement = map.getElementType();
        sourceKey = map.getKeyType();
      }
      SmallVector<StringRef> items;
      text = text.trim();
      if (!sourceElement || !text.consume_front("[") ||
          !text.consume_back("]") ||
          (!text.empty() &&
           !splitConstantElements(text, items, escapedStrings))) {
        emitError(location) << "malformed container constant";
        return failure();
      }
      auto map = dyn_cast<sim::AssocArrayType>(normalizedType);
      SmallVector<Attribute> values;
      for (auto [index, item] : llvm::enumerate(items)) {
        bool key = map && index % 2 == 0 && index + 1 < items.size();
        auto child = freezeElement(key ? map.getKeyType() : element,
                                   key ? sourceKey : sourceElement, item);
        if (failed(child))
          return failure();
        values.push_back(*child);
      }
      payload = builder.getArrayAttr(values);
    } else if (auto array = dyn_cast<sim::UnpackedArrayType>(normalizedType)) {
      text = text.trim();
      Type sourceElementType;
      if (auto source = dyn_cast<semantic::RangedUnpackedArrayType>(sourceType))
        sourceElementType = source.getElementType();
      else if (auto source = dyn_cast<semantic::UnpackedArrayType>(sourceType))
        sourceElementType = source.getElementType();
      if (!sourceElementType || !text.consume_front("[") ||
          !text.consume_back("]")) {
        emitError(location)
            << "malformed unpacked-array constant '" << text << "'";
        return failure();
      }
      unsigned count = sim::getAggregateNumElements(array);
      SmallVector<StringRef> elementSpellings;
      if (isa<sim::StringType>(array.getElementType()) && !escapedStrings) {
        // The elaborated spelling wraps each string element in quotes, so a
        // comma inside a string is not a separator: `["a,b", "c"]` has two
        // elements, not three. Walk the quotes instead -- an element opens at
        // its `"` and closes at the `"` that a separator, or the end of the
        // array, follows.
        StringRef remaining = text;
        for (unsigned element = 0; element != count; ++element) {
          bool last = element + 1 == count;
          size_t end = StringRef::npos;
          if (remaining.consume_front("\"")) {
            if (last) {
              end = remaining.rfind('"');
              if (end != StringRef::npos && end + 1 != remaining.size())
                end = StringRef::npos;
            } else {
              for (size_t quote = remaining.find('"'); quote != StringRef::npos;
                   quote = remaining.find('"', quote + 1))
                if (remaining.drop_front(quote + 1).ltrim().starts_with(",")) {
                  end = quote;
                  break;
                }
            }
          }
          if (end == StringRef::npos) {
            elementSpellings.clear();
            break;
          }
          elementSpellings.push_back(remaining.take_front(end));
          remaining = remaining.drop_front(end + 1);
          if (!last)
            remaining = remaining.ltrim().drop_front(1).ltrim();
        }
        if (!remaining.empty())
          elementSpellings.clear();
      } else if (!splitConstantElements(text, elementSpellings,
                                        escapedStrings)) {
        emitError(location)
            << "malformed unpacked-array constant '" << text << "'";
        return failure();
      }
      if (elementSpellings.size() != count) {
        emitError(location)
            << "unpacked-array constant has " << elementSpellings.size()
            << " elements; expected " << count;
        return failure();
      }
      SmallVector<Attribute> elements;
      elements.reserve(count);
      for (StringRef elementSpelling : elementSpellings) {
        FailureOr<sim::FrozenConstantAttr> element = freezeElement(
            array.getElementType(), sourceElementType, elementSpelling);
        if (failed(element))
          return failure();
        elements.push_back(*element);
      }
      payload = builder.getArrayAttr(elements);
    } else if (auto record =
                   dyn_cast<sim::UnpackedStructType>(normalizedType)) {
      // A struct value spells its members like array elements, `[m0,m1]`.
      auto source = dyn_cast<semantic::SourceAggregateType>(sourceType);
      ArrayAttr fields = record.getFields();
      text = text.trim();
      if (!source || source.getFields().size() != fields.size() ||
          !text.consume_front("[") || !text.consume_back("]")) {
        emitError(location)
            << "malformed unpacked-struct constant '" << text << "'";
        return failure();
      }
      SmallVector<StringRef> memberSpellings;
      if (!splitConstantElements(text, memberSpellings, escapedStrings) ||
          memberSpellings.size() != fields.size()) {
        emitError(location)
            << "malformed unpacked-struct constant '" << text << "'";
        return failure();
      }
      SmallVector<Attribute> members;
      members.reserve(fields.size());
      for (auto [fieldAttr, sourceField, memberSpelling] :
           llvm::zip(fields, source.getFields(), memberSpellings)) {
        auto sourceTypeAttr =
            cast<DictionaryAttr>(sourceField).getAs<TypeAttr>("type");
        Type memberType = cast<sim::FieldAttr>(fieldAttr).getType();
        FailureOr<sim::FrozenConstantAttr> member = freezeElement(
            memberType, sourceTypeAttr ? sourceTypeAttr.getValue() : Type{},
            isa<sim::StringType>(memberType) && !escapedStrings
                ? unquoteConstantString(memberSpelling)
                : memberSpelling);
        if (failed(member))
          return failure();
        members.push_back(*member);
      }
      payload = builder.getArrayAttr(members);
    } else {
      Type scalar = sim::getPackedScalarType(normalizedType);
      std::optional<unsigned> width =
          scalar ? sim::getPackedWidth(scalar) : std::nullopt;
      if (!scalar || !width) {
        emitError(location)
            << "elaborated constant has unsupported normalized type "
            << normalizedType;
        return failure();
      }
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(text.trim(), *width, location);
      if (failed(parsed))
        return failure();
      if (isa<IntegerType>(scalar)) {
        parsed->value &= ~parsed->unknown;
        parsed->unknown.clearAllBits();
      }
      auto planeType = builder.getIntegerType(*width);
      payload = builder.getArrayAttr(
          {builder.getIntegerAttr(planeType, parsed->value),
           builder.getIntegerAttr(planeType, parsed->unknown)});
    }
    return sim::FrozenConstantAttr::get(builder.getContext(), normalizedType,
                                        payload,
                                        isSignedSemanticType(sourceType));
  };
  return freeze(normalized, source, spelling);
}

FailureOr<sim::FrozenConstantAttr> freezeSemanticConstant(Operation *symbol) {
  Location location = getSemanticLocation(symbol);
  FailureOr<Type> normalized = getNormalizedSemanticType(symbol);
  if (failed(normalized))
    return failure();
  auto semanticType = symbol->getAttrOfType<TypeAttr>("semantic_type");
  auto spelling = symbol->getAttrOfType<StringAttr>("constant_value");
  if (!semanticType || !spelling) {
    symbol->emitError(
        "constant symbol requires semantic_type and constant_value");
    return failure();
  }
  return freezeConstantSpelling(*normalized, semanticType.getValue(),
                                spelling.getValue(), location);
}

bool holdsEvent(Type type) {
  if (isa<sim::EventType>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return holdsEvent(array.getElementType());
  // IEEE 1800-2023 7.3: an unpacked union starts as its first member. An
  // uninitialized tagged union is undefined (11.9).
  if (auto choice = dyn_cast<sim::UnpackedUnionType>(type))
    return !choice.getIsTagged() && sim::getAggregateNumElements(type) != 0 &&
           holdsEvent(sim::getAggregateElementType(type, 0));
  if (!isa<sim::UnpackedStructType>(type))
    return false;
  // A member that declares a default holds what it declares: a null event.
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (!analysis::hasDeclaredMemberDefault(type, index) &&
        holdsEvent(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

void markPreparedInitializer(Value value) {
  // A default value may take several operations, such as the events created
  // in an aggregate default; it uses no other values.
  UnitAttr marker = UnitAttr::get(value.getContext());
  SmallVector<Operation *> pending{value.getDefiningOp()};
  while (!pending.empty()) {
    Operation *operation = pending.pop_back_val();
    if (!operation || sim::has<sim::metadata::PreparedInitializer>(operation))
      continue;
    sim::set<sim::metadata::PreparedInitializer>(operation, marker);
    // The writes that populate a fresh container have no SSA results.
    if (isa<sim::SimContainerCreateOp, sim::SimAssocCreateOp>(operation))
      for (Operation *user : operation->getUsers())
        if (isa<sim::SimContainerWriteOp, sim::SimAssocWriteOp,
                sim::SimAssocSetDefaultOp>(user))
          pending.push_back(user);
    for (Value operand : operation->getOperands())
      pending.push_back(operand.getDefiningOp());
  }
}

bool isHandleType(Type type) {
  return isa<sim::ProcessType, sim::ClassHandleType, sim::CovergroupHandleType,
             sim::EventType, sim::VirtualInterfaceType, sim::ChandleType,
             sim::SemaphoreType, sim::MailboxType>(type);
}

Value createNullValue(OpBuilder &builder, Location location, Type type) {
  if (isa<sim::ProcessType>(type))
    return sim::SimProcessNullOp::create(builder, location);
  if (isa<sim::ClassHandleType>(type))
    return sim::SimClassNullOp::create(builder, location, type);
  if (isa<sim::CovergroupHandleType>(type))
    return sim::SimCovergroupNullOp::create(builder, location, type);
  if (isa<sim::EventType>(type))
    return sim::SimEventNullOp::create(builder, location, type);
  if (isa<sim::VirtualInterfaceType>(type))
    return sim::SimVirtualInterfaceNullOp::create(builder, location, type);
  if (isa<sim::ChandleType>(type))
    return sim::SimChandleNullOp::create(builder, location);
  if (isa<sim::SemaphoreType, sim::MailboxType>(type))
    return sim::SimManagedNullOp::create(builder, location, type);
  return {};
}

bool isFourStateUnionPart(Operation *node) {
  while (isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp,
                         semantic::SVMemberAccessExpressionOp>(node)) {
    SmallVector<Operation *> children = getChildren(node);
    if (children.empty())
      return false;
    if (isa<semantic::SVMemberAccessExpressionOp>(node))
      if (FailureOr<Type> parent =
              queryNormalizedSemanticType(children.front());
          succeeded(parent))
        if (auto choice = dyn_cast<sim::UnpackedUnionType>(*parent);
            choice && !choice.getIsTagged() &&
            sim::containsFourStateLeaf(choice))
          return true;
    node = children.front();
  }
  return false;
}

bool hasTwoStateBits(Type type) {
  if (Type scalar = sim::getPackedScalarType(type))
    return isa<IntegerType>(scalar);
  if (isa<FloatType>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return hasTwoStateBits(array.getElementType());
  // The members of a nested union with 4-state members share its storage.
  if (isa<sim::UnpackedUnionType>(type) && sim::containsFourStateLeaf(type))
    return false;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (hasTwoStateBits(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

bool holdsEveryBitState(Type type) {
  if (Type scalar = sim::getPackedScalarType(type))
    return isa<sim::LogicType>(scalar);
  std::optional<uint64_t> span = sim::getProvenanceSpan(type);
  unsigned count = sim::getAggregateNumElements(type);
  if (!span || count == 0)
    return false;
  auto elementSpan = [&](unsigned index) {
    Type element = sim::getAggregateElementType(type, index);
    return holdsEveryBitState(element) ? sim::getProvenanceSpan(element)
                                       : std::nullopt;
  };
  if (isa<sim::UnpackedArrayType>(type)) {
    std::optional<uint64_t> element = elementSpan(0);
    return element && *element * count == *span;
  }
  bool shared = isa<sim::UnpackedUnionType>(type);
  uint64_t covered = 0;
  for (unsigned index = 0; index != count; ++index) {
    std::optional<uint64_t> element = elementSpan(index);
    // One member that covers a union holds the state of all its bits.
    if (shared && element == span)
      return true;
    if (!shared && !element)
      return false;
    covered += element.value_or(0);
  }
  return !shared && covered == *span;
}

bool holdsContainerDefault(Type type) {
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return holdsContainerDefault(array.getElementType());
  if (auto record = dyn_cast<sim::UnpackedStructType>(type))
    return llvm::any_of(record.getFields(), [](Attribute attribute) {
      auto field = cast<sim::FieldAttr>(attribute);
      return field.getInitializer()
                 ? sim::containsSequentialContainer(field.getType())
                 : holdsContainerDefault(field.getType());
    });
  return false;
}

/// IEEE 1800-2023 7.2.2: unlike a string, a container is mutable. Construct
/// each declared value separately, including the elements of a fixed array.
/// A missing entry has null events even where a variable has fresh ones.
static Value createContainerDefaults(OpBuilder &builder, Location location,
                                     Type type, bool missing) {
  auto record = dyn_cast<sim::UnpackedStructType>(type);
  SmallVector<Value> elements;
  for (unsigned i = 0, count = sim::getAggregateNumElements(type); i < count;
       ++i) {
    Type member = sim::getAggregateElementType(type, i);
    if (record) {
      auto field = cast<sim::FieldAttr>(record.getFields()[i]);
      if (auto init = dyn_cast_or_null<sim::FrozenConstantAttr>(
              field.getInitializer())) {
        auto value = sim::materializeFrozenConstant(builder, location, init);
        if (failed(value)) {
          emitError(location)
              << "cannot create default for member '" << field.getName() << "'";
          return {};
        }
        elements.push_back(*value);
        continue;
      }
    }
    Value value = missing ? createMissingElement(builder, location, member)
                          : createDefaultValue(builder, location, member);
    if (!value)
      return {};
    elements.push_back(value);
  }
  return sim::SimAggregateConstructOp::create(builder, location, type,
                                              elements);
}

Value createMissingElement(OpBuilder &builder, Location location, Type type) {
  if (isa<sim::EventType>(type))
    return sim::SimEventNullOp::create(builder, location, type);
  if (!sim::isAggregateType(type))
    return createDefaultValue(builder, location, type);
  if (holdsContainerDefault(type))
    return createContainerDefaults(builder, location, type, /*missing=*/true);
  Value missing = sim::SimAggregateDefaultOp::create(builder, location, type);
  if (!analysis::holdsStringDefault(type))
    return missing;
  return sim::SimAggregateCreateStringsOp::create(builder, location, type,
                                                  missing);
}

Value createDefaultValue(OpBuilder &builder, Location location, Type type) {
  if (isa<sim::ProcessType>(type))
    return sim::SimProcessNullOp::create(builder, location);
  if (isa<sim::ClassHandleType>(type))
    return sim::SimClassNullOp::create(builder, location, type);
  if (isa<sim::CovergroupHandleType>(type))
    return sim::SimCovergroupNullOp::create(builder, location, type);
  if (isa<sim::VirtualInterfaceType>(type))
    return sim::SimVirtualInterfaceNullOp::create(builder, location, type);
  if (isa<sim::ChandleType>(type))
    return sim::SimChandleNullOp::create(builder, location);
  if (isa<sim::EventType>(type))
    return sim::SimEventCreateOp::create(builder, location, type);
  if (sim::isManagedHandleType(type))
    return sim::SimManagedNullOp::create(builder, location, type);
  if (sim::isAggregateType(type)) {
    if (holdsContainerDefault(type))
      return createContainerDefaults(builder, location, type,
                                     /*missing=*/false);
    Value aggregate =
        sim::SimAggregateDefaultOp::create(builder, location, type);
    // IEEE 1800-2023 6.17: an event variable declared without an initial
    // value is initialized to a new synchronization object, so each event an
    // unpacked array or struct holds is one of its own. One operation creates
    // them all, however many there are.
    if (holdsEvent(type))
      aggregate = sim::SimAggregateCreateEventsOp::create(builder, location,
                                                          type, aggregate);
    // 7.2.2: a string member's declared default is a string, which a
    // managed handle holds, so it is not part of the default's bits.
    if (analysis::holdsStringDefault(type))
      aggregate = sim::SimAggregateCreateStringsOp::create(builder, location,
                                                           type, aggregate);
    return aggregate;
  }
  if (auto logic = dyn_cast<sim::LogicType>(type)) {
    auto planeType = IntegerType::get(type.getContext(), logic.getWidth());
    return sim::SimLogicConstantOp::create(
        builder, location, logic,
        builder.getIntegerAttr(planeType, APInt(logic.getWidth(), 0)),
        builder.getIntegerAttr(planeType, APInt::getAllOnes(logic.getWidth())));
  }
  if (auto integer = dyn_cast<IntegerType>(type))
    return arith::ConstantOp::create(builder, location, integer,
                                     builder.getIntegerAttr(integer, 0));
  if (isa<FloatType>(type))
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getFloatAttr(type, 0.0));
  return {};
}

void forEachCalleeCapture(Operation *call,
                          function_ref<void(StringRef)> visit) {
  auto visitAll = [&](ArrayAttr captures) {
    for (auto path : captures.getAsRange<StringAttr>())
      visit(path.getValue());
  };
  if (auto captures = sim::get<sim::metadata::CalleeCaptures>(call))
    visitAll(captures);
  if (auto callees = sim::get<sim::metadata::VirtualInterfaceCallees>(call))
    for (auto callee : callees.getAsRange<sim::VirtualInterfaceCalleeAttr>())
      visitAll(callee.getCaptures());
}

FailureOr<Value> bindSignalCapture(OpBuilder &builder, Location location,
                                   Type type, DictionaryAttr attrs,
                                   Value context) {
  auto descriptor =
      attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr());
  auto rootType =
      attrs.getAs<TypeAttr>(sim::metadata::DescriptorRootType::getNameStr());
  MLIRContext *mlirContext = builder.getContext();
  if (auto driverType = dyn_cast<sim::DriverType>(type)) {
    Type elementType =
        rootType ? rootType.getValue() : driverType.getElementType();
    Value driver = sim::SimContextDriverOp::create(
        builder, location, sim::DriverType::get(mlirContext, elementType),
        context, descriptor);
    if (auto indices = attrs.getAs<DenseI64ArrayAttr>(
            sim::metadata::DescriptorIndices::getNameStr())) {
      auto aggregateType = attrs.getAs<TypeAttr>(
          sim::metadata::DescriptorAggregateType::getNameStr());
      if (!aggregateType)
        return emitError(location)
                   << "aggregate driver view capture has no result type",
               failure();
      driver = sim::SimDriverSubelementOp::create(
          builder, location,
          sim::DriverType::get(mlirContext, aggregateType.getValue()), driver,
          indices);
    }
    if (driver.getType() == type)
      return driver;
    auto packedLow = attrs.getAs<IntegerAttr>(
        sim::metadata::DescriptorPackedLow::getNameStr());
    if (!packedLow)
      return emitError(location)
                 << "packed driver view capture is missing its bit offset",
             failure();
    return sim::SimDriverExtractOp::create(builder, location, driverType,
                                           driver, packedLow)
        .getResult();
  }
  if (isa<sim::NetType>(type)) {
    Type elementType = rootType ? rootType.getValue()
                                : cast<sim::NetType>(type).getElementType();
    Value net = sim::SimContextNetOp::create(
        builder, location, sim::NetType::get(mlirContext, elementType), context,
        descriptor);
    auto extract = [&](Type viewType, uint64_t lowBit) {
      net = sim::SimNetExtractOp::create(
          builder, location, sim::NetType::get(mlirContext, viewType), net,
          builder.getI64IntegerAttr(lowBit));
      elementType = viewType;
    };
    if (auto indices = attrs.getAs<DenseI64ArrayAttr>(
            sim::metadata::DescriptorIndices::getNameStr()))
      for (int64_t index : indices.asArrayRef()) {
        auto subelement =
            sim::getAggregateProvenanceSubelement(elementType, index);
        Type viewType = sim::getAggregateElementType(elementType, index);
        if (!subelement || !viewType)
          return emitError(location) << "net view capture has no such element",
                 failure();
        extract(viewType, subelement->first);
      }
    if (net.getType() == type)
      return net;
    auto packedLow = attrs.getAs<IntegerAttr>(
        sim::metadata::DescriptorPackedLow::getNameStr());
    if (!packedLow)
      return emitError(location)
                 << "packed net view capture is missing its bit offset",
             failure();
    extract(cast<sim::NetType>(type).getElementType(),
            packedLow.getValue().getZExtValue());
    return net;
  }
  Value storage =
      sim::SimContextStorageOp::create(
          builder, location,
          rootType ? Type(sim::RefType::get(mlirContext, rootType.getValue()))
                   : type,
          context, descriptor)
          .getResult();
  if (!rootType)
    return storage;
  if (!attrs.getAs<IntegerAttr>(sim::metadata::DescriptorLow::getNameStr()))
    return emitError(location)
               << "view capture is missing its descriptor offset",
           failure();
  if (auto indices = attrs.getAs<DenseI64ArrayAttr>(
          sim::metadata::DescriptorIndices::getNameStr())) {
    auto aggregateType = attrs.getAs<TypeAttr>(
        sim::metadata::DescriptorAggregateType::getNameStr());
    if (!aggregateType)
      return emitError(location)
                 << "aggregate view capture is missing its result type",
             failure();
    storage = sim::SimRefSubelementOp::create(
                  builder, location,
                  sim::RefType::get(mlirContext, aggregateType.getValue()),
                  storage, indices)
                  .getResult();
  }
  if (storage.getType() == type)
    return storage;
  auto packedLow = attrs.getAs<IntegerAttr>(
      sim::metadata::DescriptorPackedLow::getNameStr());
  if (!packedLow)
    return emitError(location)
               << "packed view capture is missing its bit offset",
           failure();
  return sim::SimRefExtractOp::create(builder, location, type, storage,
                                      packedLow)
      .getResult();
}

DictionaryAttr captureMetadata(OpBuilder &builder, sim::CaptureKind kind,
                               std::optional<uint64_t> descriptorId) {
  SmallVector<NamedAttribute> values;
  values.push_back(sim::named<sim::metadata::CaptureKind>(
      sim::CaptureKindAttr::get(builder.getContext(), kind)));
  if (descriptorId)
    values.push_back(sim::named<sim::metadata::DescriptorId>(
        builder.getI64IntegerAttr(*descriptorId)));
  return builder.getDictionaryAttr(values);
}

bool isOutputCall(semantic::SVCallExpressionOp call) {
  return call.getIsSystemCall() &&
         llvm::StringSwitch<bool>(call.getCalleeName())
             .Cases({"$strobe",   "$strobeb",   "$strobeo",   "$strobeh",
                     "$fstrobe",  "$fstrobeb",  "$fstrobeo",  "$fstrobeh",
                     "$monitor",  "$monitorb",  "$monitoro",  "$monitorh",
                     "$fmonitor", "$fmonitorb", "$fmonitoro", "$fmonitorh",
                     "$display",  "$displayb",  "$displayo",  "$displayh",
                     "$write",    "$writeb",    "$writeo",    "$writeh",
                     "$fdisplay", "$fdisplayb", "$fdisplayo", "$fdisplayh",
                     "$fwrite",   "$fwriteb",   "$fwriteo",   "$fwriteh",
                     "$info",     "$warning",   "$error",     "$fatal",
                     "$swrite",   "$swriteb",   "$swriteo",   "$swriteh",
                     "$sformat",  "$sformatf",  "$psprintf"},
                    true)
             .Default(false);
}

semantic::SVStringLiteralOp getOutputLiteral(Operation *child) {
  // A cast is an expression, also one of a literal.
  Operation *spelling = child;
  while (isa<semantic::SVConversionExpressionOp>(spelling)) {
    BoolAttr implicit = spelling->getAttrOfType<BoolAttr>("is_implicit");
    SmallVector<Operation *> convertedChildren = getChildren(spelling);
    if (!implicit || !implicit.getValue() || convertedChildren.size() != 1)
      break;
    spelling = convertedChildren.front();
  }
  return dyn_cast<semantic::SVStringLiteralOp>(spelling);
}

bool parseOutputConversions(StringRef format, SmallVectorImpl<char> &result,
                            SmallVectorImpl<OutputSpecifier> *specifiers) {
  auto parseUnsigned = [&](size_t &position) -> bool {
    uint64_t value = 0;
    size_t start = position;
    while (position < format.size() &&
           std::isdigit(static_cast<unsigned char>(format[position]))) {
      value = value * 10 + static_cast<unsigned>(format[position] - '0');
      if (value > std::numeric_limits<uint32_t>::max())
        return false;
      ++position;
    }
    return position != start;
  };
  for (size_t position = 0; position < format.size();) {
    if (format[position++] != '%')
      continue;
    if (position < format.size() && format[position] == '%') {
      ++position;
      continue;
    }
    size_t begin = position - 1;
    bool left = false;
    bool zero = false;
    while (position < format.size()) {
      if (format[position] == '-' && !left) {
        left = true;
        ++position;
      } else if (format[position] == '0' && !zero) {
        zero = true;
        ++position;
      } else {
        break;
      }
    }
    bool width = false;
    if (position < format.size() &&
        std::isdigit(static_cast<unsigned char>(format[position]))) {
      if (!parseUnsigned(position))
        return false;
      width = true;
    }
    bool precision = false;
    if (position < format.size() && format[position] == '.') {
      ++position;
      precision = true;
      if (position < format.size() &&
          std::isdigit(static_cast<unsigned char>(format[position])) &&
          !parseUnsigned(position))
        return false;
    }
    if (position == format.size())
      return false;
    char specifier = format[position++];
    char spec =
        static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
    bool integer =
        spec == 'b' || spec == 'o' || spec == 'd' || spec == 'h' || spec == 'x';
    bool floating = spec == 'e' || spec == 'f' || spec == 'g';
    bool widthAllowed = integer || floating || spec == 's' || spec == 't';
    bool nonConsuming = spec == 'm' || spec == 'l';
    bool recognized = widthAllowed || nonConsuming || spec == 'c' ||
                      spec == 'v' || spec == 'u' || spec == 'z' || spec == 'p';
    if (!recognized || ((width || left) && !widthAllowed && spec != 'p') ||
        (precision && !floating))
      return false;
    if (!nonConsuming)
      result.push_back(spec);
    if (specifiers)
      specifiers->push_back({begin, position, spec});
  }
  return true;
}

SmallVector<StrengthField> getStrengthFields(StringRef format,
                                             size_t operands) {
  SmallVector<char> conversions;
  SmallVector<OutputSpecifier> specifiers;
  (void)parseOutputConversions(format, conversions, &specifiers);
  SmallVector<StrengthField> fields;
  bool open = false;
  size_t operand = 0;
  for (const OutputSpecifier &specifier : specifiers) {
    if (operand == operands)
      break;
    switch (specifier.letter) {
    case 'v':
      if (open &&
          format.slice(fields.back().end, specifier.begin).contains('\0'))
        open = false;
      if (!open)
        fields.push_back({specifier.begin, 0, operand, 0});
      open = true;
      fields.back().end = specifier.end;
      fields.back().count = operand + 1 - fields.back().operand;
      break;
    case 'm': // The scope (IEEE 1800-2023 21.2.1.5) and the library cell.
    case 'l':
      open = false;
      continue;
    case 't': // The current $timeformat (20.4.3).
    case 'c': // Bytes of any value. A string cannot hold a zero (6.16).
    case 'u':
    case 'z':
      open = false;
      break;
    default:
      break;
    }
    ++operand;
  }
  return fields;
}

} // namespace talos::simlowering
