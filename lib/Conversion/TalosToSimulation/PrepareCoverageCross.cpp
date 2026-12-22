//===- PrepareCoverageCross.cpp - Cross coverage --------------------------===//
//
// CoveragePreparation's crosses: their targets, tuple layouts, explicit bins
// with their selectors and predicates, and the cross plans.
//
//===----------------------------------------------------------------------===//

#include "CoveragePreparation.h"

#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "Detail.h"
#include "LowerUnit.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mlir;

namespace talos {

namespace {

using CrossPredicateKey = std::pair<Operation *, Operation *>;

struct PlannedCrossPredicate {
  CrossPredicateKey key;
  Operation *expression = nullptr;
  coverage::CrossPredicateKind kind;
  SmallVector<Operation *> operands;
  SmallVector<CrossPredicateKey> operandKeys;
  uint32_t bitWidth = 0;
  coverage::CoverageSignedness signedness;
  uint32_t flags = 0, targetOrdinal = 0;
  uint32_t elementWidth = 0;
  int64_t indexBase = 0;
};

// Iterator-free subtrees are ordinary typed constructor expressions. The
// dependent part is a topological DAG; no recursive expansion or value-domain
// enumeration is needed to inventory it.
std::optional<SmallVector<PlannedCrossPredicate>>
planCrossPredicate(Operation *predicate, ArrayAttr targetPaths) {
  using Kind = coverage::CrossPredicateKind;
  llvm::StringMap<uint32_t> targets;
  for (auto [ordinal, path] : llvm::enumerate(targetPaths))
    targets.try_emplace(cast<StringAttr>(path).getValue(), ordinal);
  llvm::DenseMap<Operation *, bool> dependent;
  bool hasReplication = false, hasMembership = false;
  predicate->walk<WalkOrder::PostOrder>([&](Operation *op) {
    hasReplication |= isa<ir::SVReplicationExpressionOp>(op);
    hasMembership |= isa<ir::SVInsideExpressionOp>(op);
    if (auto binary = dyn_cast<ir::SVBinaryExpressionOp>(op))
      hasMembership |=
          binary.getOperatorKind() == ir::SVBinaryOperator::WildcardEquality ||
          binary.getOperatorKind() == ir::SVBinaryOperator::WildcardInequality;
    bool iterator = false;
    if (auto reference = dyn_cast<ir::SVNamedValueExpressionOp>(op))
      iterator = targets.contains(reference.getReferencedPath());
    for (Operation *child : simlowering::getChildren(op))
      iterator |= dependent.lookup(child);
    dependent[op] = iterator;
  });
  SmallVector<std::pair<CrossPredicateKey, bool>> pending{
      {{predicate, nullptr}, false}};
  SmallVector<PlannedCrossPredicate> result;
  llvm::DenseMap<CrossPredicateKey, PlannedCrossPredicate> plans;
  auto addPlan = [&](PlannedCrossPredicate plan) {
    for (Operation *operand : plan.operands)
      plan.operandKeys.emplace_back(operand, nullptr);
    plan.operands.clear();
    plans.try_emplace(plan.key, plan);
    pending.emplace_back(plan.key, true);
    for (CrossPredicateKey child : llvm::reverse(plan.operandKeys))
      pending.emplace_back(child, false);
  };
  while (!pending.empty()) {
    auto [key, ready] = pending.pop_back_val();
    Operation *op = key.first;
    if (ready) {
      result.push_back(plans.lookup(key));
      continue;
    }
    if (plans.contains(key))
      continue;
    // Membership clauses share the original selector expression. A separate
    // key identifies its Boolean comparison without cloning the source tree
    // or changing the type of the member expression used by the comparison.
    if (key.second) {
      PlannedCrossPredicate clause;
      clause.key = key;
      clause.expression = op;
      clause.bitWidth = 1;
      clause.signedness = coverage::CoverageSignedness::Unsigned;
      if (op->getParentOp() == key.second) {
        // The operand of a conversion that extends it with zeros: a cast reads
        // the bits of the signed operand as unsigned.
        auto type = op->getAttrOfType<TypeAttr>("semantic_type");
        auto width = type ? simlowering::getSemanticPackedWidth(type.getValue())
                          : std::nullopt;
        if (!width || *width == 0 || *width > UINT32_MAX)
          return std::nullopt;
        clause.kind = Kind::Cast;
        clause.bitWidth = static_cast<uint32_t>(*width);
        if (!simlowering::isFourStateSemanticType(type.getValue()))
          clause.flags |= coverage::CrossPredicateTwoState;
        clause.operands = {op};
        addPlan(std::move(clause));
        continue;
      }
      clause.operands.push_back(key.second);
      if (auto range = dyn_cast<ir::SVValueRangeExpressionOp>(op)) {
        auto bounds = simlowering::getChildren(op);
        if (bounds.size() != 2 ||
            range.getRangeKind() == ir::SVValueRangeKind::RelativeTolerance)
          return std::nullopt;
        clause.kind = Kind::InsideRange;
        if (range.getRangeKind() == ir::SVValueRangeKind::AbsoluteTolerance)
          clause.flags |= coverage::CrossPredicateAbsoluteTolerance;
        for (auto [index, bound] : llvm::enumerate(bounds)) {
          if (simlowering::isUnboundedEndpoint(bound)) {
            if (clause.flags & coverage::CrossPredicateAbsoluteTolerance)
              return std::nullopt;
            clause.flags |= index ? coverage::CrossPredicateUpperUnbounded
                                  : coverage::CrossPredicateLowerUnbounded;
          } else
            clause.operands.push_back(bound);
        }
      } else {
        clause.kind = Kind::WildcardEqual;
        clause.operands.push_back(op);
      }
      addPlan(std::move(clause));
      continue;
    }
    auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
    const bool zeroReplication = isa<ir::SVReplicationExpressionOp>(op) &&
                                 semanticType &&
                                 isa<ir::VoidType>(semanticType.getValue());
    FailureOr<Type> normalized =
        zeroReplication ? FailureOr<Type>(failure())
                        : simlowering::getNormalizedSemanticType(op);
    Type scalar =
        succeeded(normalized) ? sim::getPackedScalarType(*normalized) : Type{};
    std::optional<unsigned> width = zeroReplication ? std::optional<unsigned>(0)
                                    : scalar ? sim::getPackedWidth(scalar)
                                             : std::nullopt;
    if (!width || (!zeroReplication &&
                   (!*width || !isa<IntegerType, sim::LogicType>(scalar))))
      return std::nullopt;
    PlannedCrossPredicate plan;
    plan.key = key;
    plan.expression = op;
    plan.bitWidth = *width;
    plan.signedness = semanticType && simlowering::isSignedSemanticType(
                                          semanticType.getValue())
                          ? coverage::CoverageSignedness::Signed
                          : coverage::CoverageSignedness::Unsigned;
    plan.flags =
        !zeroReplication && semanticType &&
                !simlowering::isFourStateSemanticType(semanticType.getValue())
            ? coverage::CrossPredicateTwoState
            : 0;
    if (!dependent.lookup(op) && !zeroReplication) {
      plan.kind = Kind::Value;
    } else if (auto reference = dyn_cast<ir::SVNamedValueExpressionOp>(op)) {
      auto target = targets.find(reference.getReferencedPath());
      if (target == targets.end())
        return std::nullopt;
      plan.kind = Kind::Target;
      plan.targetOrdinal = target->second;
    } else {
      plan.operands = simlowering::getChildren(op);
      if (isa<ir::SVElementSelectExpressionOp, ir::SVRangeSelectExpressionOp>(
              op)) {
        const bool element = isa<ir::SVElementSelectExpressionOp>(op);
        if (plan.operands.size() != (element ? 2u : 3u))
          return std::nullopt;
        auto base = simlowering::getNormalizedSemanticType(plan.operands[0]);
        if (failed(base) || !sim::getPackedWidth(*base))
          return std::nullopt;
        plan.elementWidth = 1;
        if (auto array = dyn_cast<sim::PackedArrayType>(*base)) {
          auto width = sim::getPackedWidth(array.getElementType());
          if (!width || !*width)
            return std::nullopt;
          plan.elementWidth = *width;
        }
        auto type = plan.operands[0]->getAttrOfType<TypeAttr>("semantic_type");
        bool ascending = false;
        if (type) {
          if (auto range =
                  dyn_cast<ir::RangedPackedArrayType>(type.getValue())) {
            plan.indexBase = range.getRight();
            ascending = range.getLeft() < range.getRight();
          } else if (auto integer =
                         dyn_cast<ir::IntegralType>(type.getValue())) {
            plan.indexBase = integer.getRight();
            ascending = integer.getLeft() < integer.getRight();
          }
        }
        if (ascending)
          plan.flags |= coverage::CrossPredicateAscending;
        if (element) {
          plan.kind = Kind::ElementSelect;
        } else {
          auto selection =
              cast<ir::SVRangeSelectExpressionOp>(op).getSelectionKind();
          if (selection == ir::SVRangeSelectionKind::Simple)
            plan.operands[1] = plan.operands[2];
          else if ((ascending &&
                    selection == ir::SVRangeSelectionKind::IndexedUp) ||
                   (!ascending &&
                    selection == ir::SVRangeSelectionKind::IndexedDown))
            plan.flags |= coverage::CrossPredicateBaseNamesHigh;
          plan.operands.resize(2);
          plan.kind = Kind::RangeSelect;
        }
      } else if (auto inside = dyn_cast<ir::SVInsideExpressionOp>(op)) {
        if (inside.getItemCount() < 1 ||
            plan.operands.size() != uint64_t{1} + inside.getItemCount())
          return std::nullopt;
        plan.kind = Kind::Inside;
        Operation *subject = plan.operands.front();
        for (Operation *member : llvm::drop_begin(plan.operands))
          plan.operandKeys.emplace_back(member, subject);
        plan.operands.clear();
      } else if (auto conditional =
                     dyn_cast<ir::SVConditionalExpressionOp>(op)) {
        if (!conditional.getConditionCount() ||
            conditional.getConditionPatternFlags().size() !=
                conditional.getConditionCount() ||
            llvm::any_of(conditional.getConditionPatternFlags(),
                         [](int64_t flag) { return flag != 0; }) ||
            plan.operands.size() != conditional.getConditionCount() + 2)
          return std::nullopt;
        plan.kind = Kind::Conditional;
      } else if (isa<ir::SVReplicationExpressionOp>(op)) {
        if (plan.operands.size() != 2)
          return std::nullopt;
        auto spelling =
            simlowering::getElaboratedConstantSpelling(plan.operands[0]);
        auto countType =
            simlowering::getNormalizedSemanticType(plan.operands[0]);
        auto inputType =
            simlowering::getNormalizedSemanticType(plan.operands[1]);
        auto countWidth = succeeded(countType) ? sim::getPackedWidth(*countType)
                                               : std::nullopt;
        auto inputWidth = succeeded(inputType) ? sim::getPackedWidth(*inputType)
                                               : std::nullopt;
        if (!spelling || !countWidth || !*countWidth || !inputWidth ||
            !*inputWidth)
          return std::nullopt;
        auto count = simlowering::parseSVInteger(
            *spelling, *countWidth,
            simlowering::getSemanticLocation(plan.operands[0]));
        auto countSemanticType =
            plan.operands[0]->getAttrOfType<TypeAttr>("semantic_type");
        if (failed(count) || !count->unknown.isZero() ||
            count->value.getActiveBits() > 32 ||
            (countSemanticType &&
             simlowering::isSignedSemanticType(countSemanticType.getValue()) &&
             count->value.isNegative()) ||
            uint64_t{*inputWidth} * count->value.getZExtValue() !=
                plan.bitWidth)
          return std::nullopt;
        // The constant multiplier is encoded by the result/input widths.
        // Inventory the payload once, including when its result has size zero.
        plan.operands.erase(plan.operands.begin());
        plan.kind = Kind::Replicate;
      } else if (isa<ir::SVConcatenationExpressionOp>(op)) {
        if (plan.operands.empty())
          return std::nullopt;
        plan.kind = Kind::Concatenate;
      } else if (isa<ir::SVConversionExpressionOp>(op)) {
        if (plan.operands.size() != 1)
          return std::nullopt;
        plan.kind = Kind::Cast;
        auto inputType =
            plan.operands.front()->getAttrOfType<TypeAttr>("semantic_type");
        if (op->hasAttr(simlowering::zeroExtendsAttrName) && inputType &&
            simlowering::getSemanticPackedWidth(inputType.getValue()) !=
                plan.bitWidth) {
          plan.operandKeys.emplace_back(plan.operands.front(), op);
          plan.operands.clear();
        }
      } else if (auto unary = dyn_cast<ir::SVUnaryExpressionOp>(op)) {
        if (plan.operands.size() != 1)
          return std::nullopt;
        switch (unary.getOperatorKind()) {
        case ir::SVUnaryOperator::Plus:
          plan.kind = Kind::Cast;
          break;
        case ir::SVUnaryOperator::Minus:
          plan.kind = Kind::Negate;
          break;
        case ir::SVUnaryOperator::LogicalNot:
          plan.kind = Kind::LogicalNot;
          break;
        case ir::SVUnaryOperator::BitwiseNot:
          plan.kind = Kind::BitNot;
          break;
        case ir::SVUnaryOperator::BitwiseAnd:
          plan.kind = Kind::ReductionAnd;
          break;
        case ir::SVUnaryOperator::BitwiseOr:
          plan.kind = Kind::ReductionOr;
          break;
        case ir::SVUnaryOperator::BitwiseXor:
          plan.kind = Kind::ReductionXor;
          break;
        case ir::SVUnaryOperator::BitwiseNand:
          plan.kind = Kind::ReductionNand;
          break;
        case ir::SVUnaryOperator::BitwiseNor:
          plan.kind = Kind::ReductionNor;
          break;
        case ir::SVUnaryOperator::BitwiseXnor:
          plan.kind = Kind::ReductionXnor;
          break;
        default:
          return std::nullopt;
        }
      } else if (auto binary = dyn_cast<ir::SVBinaryExpressionOp>(op)) {
        if (plan.operands.size() != 2)
          return std::nullopt;
        switch (binary.getOperatorKind()) {
        case ir::SVBinaryOperator::Equality:
          plan.kind = Kind::Equal;
          break;
        case ir::SVBinaryOperator::Inequality:
          plan.kind = Kind::NotEqual;
          break;
        case ir::SVBinaryOperator::CaseEquality:
          plan.kind = Kind::CaseEqual;
          break;
        case ir::SVBinaryOperator::CaseInequality:
          plan.kind = Kind::CaseNotEqual;
          break;
        case ir::SVBinaryOperator::WildcardEquality:
          plan.kind = Kind::WildcardEqual;
          break;
        case ir::SVBinaryOperator::WildcardInequality:
          plan.kind = Kind::WildcardNotEqual;
          break;
        case ir::SVBinaryOperator::LessThan:
          plan.kind = Kind::Less;
          break;
        case ir::SVBinaryOperator::LessThanEqual:
          plan.kind = Kind::LessEqual;
          break;
        case ir::SVBinaryOperator::GreaterThan:
          plan.kind = Kind::Greater;
          break;
        case ir::SVBinaryOperator::GreaterThanEqual:
          plan.kind = Kind::GreaterEqual;
          break;
        case ir::SVBinaryOperator::LogicalAnd:
          plan.kind = Kind::LogicalAnd;
          break;
        case ir::SVBinaryOperator::LogicalOr:
          plan.kind = Kind::LogicalOr;
          break;
        case ir::SVBinaryOperator::BinaryAnd:
          plan.kind = Kind::BitAnd;
          break;
        case ir::SVBinaryOperator::BinaryOr:
          plan.kind = Kind::BitOr;
          break;
        case ir::SVBinaryOperator::BinaryXor:
          plan.kind = Kind::BitXor;
          break;
        case ir::SVBinaryOperator::BinaryXnor:
          plan.kind = Kind::BitXnor;
          break;
        case ir::SVBinaryOperator::Add:
          plan.kind = Kind::Add;
          break;
        case ir::SVBinaryOperator::Subtract:
          plan.kind = Kind::Subtract;
          break;
        case ir::SVBinaryOperator::LogicalShiftLeft:
          plan.kind = Kind::ShiftLeft;
          break;
        case ir::SVBinaryOperator::LogicalShiftRight:
          plan.kind = Kind::ShiftRight;
          break;
        case ir::SVBinaryOperator::ArithmeticShiftLeft:
          plan.kind = Kind::ArithmeticShiftLeft;
          break;
        case ir::SVBinaryOperator::ArithmeticShiftRight:
          plan.kind = Kind::ArithmeticShiftRight;
          break;
        default:
          return std::nullopt;
        }
      } else
        return std::nullopt;
    }
    addPlan(std::move(plan));
  }
  if (hasReplication || hasMembership ||
      llvm::any_of(result, [](const auto &entry) {
        return entry.kind == Kind::Conditional;
      })) {
    // Capturing operands eagerly must preserve conditional execution and
    // per-tuple effects in membership and replication, including a zero
    // multiplier.
    for (const auto &entry : result) {
      if (entry.kind != Kind::Value)
        continue;
      bool effects = false;
      entry.expression->walk([&](Operation *op) -> WalkResult {
        if (isa<ir::SVCallExpressionOp, ir::SVAssignmentExpressionOp>(op))
          effects = true;
        if (auto unary = dyn_cast<ir::SVUnaryExpressionOp>(op))
          effects |=
              unary.getOperatorKind() == ir::SVUnaryOperator::Preincrement ||
              unary.getOperatorKind() == ir::SVUnaryOperator::Postincrement ||
              unary.getOperatorKind() == ir::SVUnaryOperator::Predecrement ||
              unary.getOperatorKind() == ir::SVUnaryOperator::Postdecrement;
        return effects ? WalkResult::interrupt() : WalkResult::advance();
      });
      if (effects)
        return std::nullopt;
    }
  }
  return result;
}

} // namespace

void CoveragePreparation::prepareCross(ir::SVCoverCrossSymbolOp cross) {
  const uint64_t itemID = functionalItemIDs.lookup(cross);
  if (!itemID) {
    cross.emitError("cross has no typed functional item identity");
    signalPassFailure();
    return;
  }
  ArrayAttr effectiveTargets = cov::get<cov::EffectiveTargetSymbols>(cross);
  auto getEffectiveTarget = [&](size_t ordinal,
                                Attribute targetAttr) -> StringRef {
    if (effectiveTargets && ordinal < effectiveTargets.size())
      if (auto name = dyn_cast<StringAttr>(effectiveTargets[ordinal]))
        return name.getValue();
    if (auto target = dyn_cast<SymbolRefAttr>(targetAttr))
      return target.getLeafReference();
    return {};
  };
  SmallVector<Operation *> crossChildren = simlowering::getChildren(cross);
  uint64_t iffExpression = 0;
  if (cross.getHasIff()) {
    if (crossChildren.empty() ||
        failed(addFunctionalExpression(
            crossChildren.front(), itemID,
            coverage::FunctionalExpressionOwnerKind::Item,
            coverage::FunctionalExpressionRole::CrossIff,
            coverage::FunctionalExpressionEvaluationPhase::Sample, 0, 0,
            coverage::FunctionalExpressionResultKind::Boolean))) {
      cross.emitError("cannot build the typed cross iff expression plan");
      signalPassFailure();
      return;
    }
    iffExpression = cov::get<cov::FunctionalExpressionId>(crossChildren.front())
                        .getValue()
                        .getZExtValue();
  }
  for (Operation *crossChild : crossChildren) {
    auto option = dyn_cast<ir::SVCoverageOptionOp>(crossChild);
    if (!option)
      continue;
    if (failed(addFunctionalOption(
            option, itemID,
            coverage::FunctionalConfigurationOptionOwnerKind::Item,
            ir::SVCoverageOptionOwnerKind::Cross))) {
      signalPassFailure();
      return;
    }
  }

  PendingCrossPlan pending;
  pending.plan.item = itemID;
  pending.plan.retainAutoPolicy = coverage::CrossRetainAutoPolicy::Deferred;
  pending.plan.iffExpression = iffExpression;
  Builder builder(&getContext());
  SmallVector<Attribute> tupleFields;
  tupleFields.reserve(cross.getTargetSymbols().size());
  for (auto [ordinal, targetAttr] : llvm::enumerate(cross.getTargetSymbols())) {
    if (ordinal > UINT32_MAX) {
      cross.emitError("cross target inventory exceeds v1 limits");
      signalPassFailure();
      return;
    }
    StringRef effectiveTarget = getEffectiveTarget(ordinal, targetAttr);
    auto target = coverpointItemIDs.find(effectiveTarget);
    const uint64_t targetID =
        target == coverpointItemIDs.end() ? 0 : target->second;
    if (!targetID) {
      cross.emitError()
          << "cross target " << ordinal
          << " has no coverpoint item in the enclosing functional "
             "type";
      signalPassFailure();
      return;
    }
    auto targetOperation = coverpointOperations.find(effectiveTarget);
    auto point =
        targetOperation == coverpointOperations.end()
            ? ir::SVCoverpointSymbolOp{}
            : dyn_cast<ir::SVCoverpointSymbolOp>(targetOperation->second);
    FailureOr<Type> targetType =
        point ? simlowering::getNormalizedSemanticType(point)
              : FailureOr<Type>(failure());
    StringRef targetName =
        point ? simlowering::getDebugName(point) : StringRef{};
    if (failed(targetType) || targetName.empty()) {
      cross.emitError() << "cross target " << ordinal
                        << " has no canonical CrossValType field";
      signalPassFailure();
      return;
    }
    tupleFields.push_back(
        sim::FieldAttr::get(&getContext(), builder.getStringAttr(targetName),
                            *targetType, static_cast<uint32_t>(ordinal), 0));
    pending.targets.push_back(
        {itemID, targetID, static_cast<uint32_t>(ordinal)});
  }
  auto encodedTuple = analysis::encodeNativeStorageLayout(
      sim::UnpackedStructType::get(&getContext(),
                                   builder.getArrayAttr(tupleFields)),
      cross);
  if (failed(encodedTuple)) {
    signalPassFailure();
    return;
  }
  Type tupleType = *encodedTuple;
  FailureOr<simlowering::ContainerElementDescriptor> tupleDescriptor =
      simlowering::describeContainerElement(
          tupleType, simlowering::getSemanticLocation(cross));
  std::optional<uint64_t> tupleSpan = sim::getProvenanceSpan(tupleType);
  if (failed(tupleDescriptor) || !tupleSpan || !*tupleSpan ||
      tupleDescriptor->kind != sim::ElementKind::Aggregate ||
      tupleDescriptor->typeID == 0 ||
      tupleDescriptor->valueSize != (*tupleSpan + 7) / 8 ||
      tupleDescriptor->bitWidth != tupleDescriptor->valueSize * 8) {
    cross.emitError("cross has no canonical CrossValType container layout");
    signalPassFailure();
    return;
  }
  pending.plan.tupleElementType = tupleDescriptor->typeID;
  pending.plan.tupleProvenanceSpan = *tupleSpan;
  pending.plan.tupleFlags =
      sim::bitEnumContainsAny(tupleDescriptor->flags,
                              sim::ElementFlags::FourState)
          ? coverage::CrossTupleFourState
          : 0;
  for (auto [ordinal, target] : llvm::enumerate(pending.targets)) {
    Type fieldType = sim::getAggregateElementType(tupleType, ordinal);
    std::optional<std::pair<uint64_t, uint64_t>> fieldLayout =
        sim::getAggregateProvenanceSubelement(tupleType, ordinal);
    std::optional<unsigned> packedWidth = sim::getPackedWidth(fieldType);
    const bool real = isa<Float32Type, Float64Type>(fieldType);
    const uint32_t bitWidth = real ? cast<FloatType>(fieldType).getWidth()
                              : packedWidth && *packedWidth <= UINT32_MAX
                                  ? static_cast<uint32_t>(*packedWidth)
                                  : 0;
    StringRef effectiveTarget =
        getEffectiveTarget(ordinal, cross.getTargetSymbols()[ordinal]);
    auto targetOperation = coverpointOperations.find(effectiveTarget);
    auto point =
        targetOperation == coverpointOperations.end()
            ? ir::SVCoverpointSymbolOp{}
            : dyn_cast<ir::SVCoverpointSymbolOp>(targetOperation->second);
    SmallVector<Operation *> pointChildren =
        point ? simlowering::getChildren(point) : SmallVector<Operation *>{};
    Operation *sourceExpression =
        pointChildren.empty() ? nullptr : pointChildren.front();
    auto sourceType =
        sourceExpression
            ? sourceExpression->getAttrOfType<TypeAttr>("semantic_type")
            : TypeAttr{};
    while (point && !point.getHasExplicitType() && sourceType &&
           !isa<ir::EnumType>(sourceType.getValue())) {
      auto conversion =
          dyn_cast<ir::SVConversionExpressionOp>(sourceExpression);
      auto implicit = sourceExpression->getAttrOfType<BoolAttr>("is_implicit");
      SmallVector<Operation *> children =
          simlowering::getChildren(sourceExpression);
      if (!conversion || !implicit || !implicit.getValue() ||
          children.size() != 1)
        break;
      sourceExpression = children.front();
      sourceType = sourceExpression->getAttrOfType<TypeAttr>("semantic_type");
    }
    const bool isSigned =
        sourceType && simlowering::isSignedSemanticType(sourceType.getValue());
    const bool fourState =
        packedWidth && isa<sim::LogicType>(sim::getPackedScalarType(fieldType));
    const bool domainFourState =
        sourceType &&
        simlowering::isFourStateSemanticType(sourceType.getValue());
    if (!fieldLayout || !bitWidth || !point || fieldLayout->second < bitWidth ||
        fieldLayout->second > *tupleSpan ||
        fieldLayout->first > *tupleSpan - fieldLayout->second) {
      cross.emitError() << "cross target " << ordinal
                        << " has no canonical CrossValType provenance layout";
      signalPassFailure();
      return;
    }
    target.tupleBitOffset = fieldLayout->first;
    target.tupleBitWidth = bitWidth;
    target.tupleResultKind =
        real ? (fieldType.isF32()
                    ? coverage::FunctionalExpressionResultKind::ShortReal
                    : coverage::FunctionalExpressionResultKind::Real)
             : coverage::FunctionalExpressionResultKind::Integral;
    target.tupleSignedness = real ? coverage::CoverageSignedness::NotApplicable
                             : isSigned
                                 ? coverage::CoverageSignedness::Signed
                                 : coverage::CoverageSignedness::Unsigned;
    target.tupleFlags =
        (fourState ? coverage::CrossTupleFieldFourState : 0) |
        (domainFourState ? coverage::CrossTargetDomainFourState : 0);
  }
  uint32_t crossBinOrdinal = 0;
  uint32_t selectorOrdinal = 0;
  std::function<FailureOr<uint64_t>(Operation *)> emitCrossSelector;
  emitCrossSelector = [&](Operation *selector) -> FailureOr<uint64_t> {
    if (auto with =
            dyn_cast_or_null<ir::SVBinSelectWithFilterExprOp>(selector)) {
      SmallVector<Operation *> operands = simlowering::getChildren(with);
      if (operands.size() != size_t{2} + with.getHasMatches()) {
        with.emitError("cross selector with expression has malformed "
                       "children");
        return failure();
      }
      FailureOr<uint64_t> subject = emitCrossSelector(operands.front());
      if (failed(subject))
        return failure();
      const uint64_t selectorID =
          stableFunctionalEntityID("functional.cross-selector", itemID, with);
      auto [selectorOwner, insertedSelector] =
          selectorOwners.try_emplace(selectorID, with.getOperation());
      if (!insertedSelector) {
        with.emitError("functional cross selector ID collision")
            << " with " << selectorOwner->second->getLoc();
        return failure();
      }
      if (pending.selectors.size() >= UINT32_MAX ||
          pending.selectorOperands.size() >= UINT32_MAX) {
        with.emitError("functional cross selector inventory "
                       "exceeds v1 limits");
        return failure();
      }

      Operation *predicate = operands[1];
      auto scalarAttr = cov::get<cov::CrossWithScalar>(predicate);
      const bool scalarPredicate = scalarAttr && scalarAttr.getValue();
      auto targetPaths = cov::get<cov::CrossWithTargetPaths>(predicate);
      if (!targetPaths || targetPaths.size() != pending.targets.size())
        return predicate->emitError(
            "cross selector with has no validated iterator plan");
      auto program = scalarPredicate
                         ? std::nullopt
                         : planCrossPredicate(predicate, targetPaths);
      uint64_t predicateRoot = 0, withExpression = 0;
      if (program) {
        llvm::DenseMap<CrossPredicateKey, uint64_t> ids;
        uint32_t ordinal = 0;
        for (const auto &entry : *program) {
          const uint64_t id =
              stableID("functional.cross-predicate-node",
                       (Twine(selectorID) + "." + Twine(ordinal)).str());
          coverage::CrossPredicateNode node;
          node.id = id;
          node.selector = selectorID;
          node.kind = entry.kind;
          node.bitWidth = entry.bitWidth;
          node.signedness = entry.signedness;
          node.ordinal = ordinal++;
          node.flags = entry.flags;
          node.elementWidth = entry.elementWidth;
          node.indexBase = entry.indexBase;
          if (pending.predicateOperands.size() > UINT32_MAX ||
              entry.operandKeys.size() >
                  UINT32_MAX - pending.predicateOperands.size()) {
            entry.expression->emitError(
                "cross predicate operand inventory exceeds the "
                "format limits");
            return failure();
          }
          node.firstOperand = pending.predicateOperands.size();
          node.operandCount = entry.operandKeys.size();
          for (CrossPredicateKey operand : entry.operandKeys)
            pending.predicateOperands.push_back(ids.lookup(operand));
          if (entry.kind == coverage::CrossPredicateKind::Target)
            node.target = pending.targets[entry.targetOrdinal].target;
          if (entry.kind == coverage::CrossPredicateKind::Value) {
            if (failed(addFunctionalExpression(
                    entry.expression, selectorID,
                    coverage::FunctionalExpressionOwnerKind::Selector,
                    coverage::FunctionalExpressionRole::PredicateValue,
                    coverage::FunctionalExpressionEvaluationPhase::Constructor,
                    node.ordinal, 0)))
              return failure();
            node.expression =
                cov::get<cov::FunctionalExpressionId>(entry.expression)
                    .getValue()
                    .getZExtValue();
          }
          ids.try_emplace(entry.key, id);
          pending.predicates.push_back(node);
          predicateRoot = id;
        }
      } else {
        if (failed(addFunctionalExpression(
                predicate, selectorID,
                coverage::FunctionalExpressionOwnerKind::Selector,
                coverage::FunctionalExpressionRole::SelectorWith,
                coverage::FunctionalExpressionEvaluationPhase::Constructor, 0,
                0,
                scalarPredicate
                    ? coverage::FunctionalExpressionResultKind::Boolean
                    : coverage::FunctionalExpressionResultKind::TupleQueue)))
          return failure();
        withExpression = cov::get<cov::FunctionalExpressionId>(predicate)
                             .getValue()
                             .getZExtValue();
        if (!scalarPredicate) {
          cov::set<cov::CrossWithTupleType>(predicate,
                                            TypeAttr::get(tupleType));
          cov::set<cov::CrossWithSelectorId>(
              predicate, builder.getI64IntegerAttr(selectorID));
        }
      }
      coverage::CrossMatchesPolicy matchesPolicy =
          coverage::CrossMatchesPolicy::Count;
      uint64_t matchesCount = 1;
      uint64_t matchesExpression = 0;
      if (with.getHasMatches()) {
        Operation *matches = operands.back();
        matchesCount = 0;
        if (isa<ir::SVUnboundedLiteralOp>(matches)) {
          matchesPolicy = coverage::CrossMatchesPolicy::All;
        } else if (std::optional<StringRef> spelling =
                       simlowering::getConstantSpelling(matches)) {
          FailureOr<Type> normalized =
              simlowering::getNormalizedSemanticType(matches);
          std::optional<unsigned> width = succeeded(normalized)
                                              ? sim::getPackedWidth(*normalized)
                                              : std::nullopt;
          FailureOr<simlowering::ParsedConstant> parsed =
              width && *width
                  ? simlowering::parseSVInteger(
                        *spelling, *width,
                        simlowering::getSemanticLocation(matches))
                  : FailureOr<simlowering::ParsedConstant>(failure());
          auto signedAttr = matches->getAttrOfType<BoolAttr>("is_signed");
          auto semanticType = matches->getAttrOfType<TypeAttr>("semantic_type");
          const bool isSigned =
              signedAttr ? signedAttr.getValue()
                         : semanticType && simlowering::isSignedSemanticType(
                                               semanticType.getValue());
          if (failed(parsed) || !parsed->unknown.isZero() ||
              parsed->value.isZero() ||
              (isSigned && parsed->value.isNegative())) {
            matches->emitError("cross selector matches constant "
                               "must be a positive v1 integer");
            return failure();
          }
          if (parsed->value.getActiveBits() > 64) {
            if (failed(addFunctionalExpression(
                    matches, selectorID,
                    coverage::FunctionalExpressionOwnerKind::Selector,
                    coverage::FunctionalExpressionRole::SelectorMatches,
                    coverage::FunctionalExpressionEvaluationPhase::Constructor,
                    0, 0)))
              return failure();
            matchesExpression = cov::get<cov::FunctionalExpressionId>(matches)
                                    .getValue()
                                    .getZExtValue();
          } else
            matchesCount = parsed->value.getZExtValue();
        } else {
          if (failed(addFunctionalExpression(
                  matches, selectorID,
                  coverage::FunctionalExpressionOwnerKind::Selector,
                  coverage::FunctionalExpressionRole::SelectorMatches,
                  coverage::FunctionalExpressionEvaluationPhase::Constructor, 0,
                  0))) {
            matches->emitError("cannot inventory cross selector matches "
                               "expression");
            return failure();
          }
          matchesExpression = cov::get<cov::FunctionalExpressionId>(matches)
                                  .getValue()
                                  .getZExtValue();
        }
      }
      const uint32_t firstOperand = pending.selectorOperands.size();
      pending.selectorOperands.push_back({selectorID, *subject, 0});
      pending.selectors.push_back(
          {selectorID, itemID, 0, 0, 0, withExpression, 0, 0, matchesExpression,
           firstOperand, 1, coverage::CrossSelectorKind::With,
           selectorOrdinal++,
           scalarPredicate ? coverage::CrossSelectorScalarWith : 0,
           matchesPolicy, matchesCount, predicateRoot});
      return selectorID;
    }
    if (auto set = dyn_cast_or_null<ir::SVSetExprBinsSelectExprOp>(selector)) {
      SmallVector<Operation *> operands = simlowering::getChildren(set);
      if (operands.size() != size_t{1} + set.getHasMatches()) {
        set.emitError("cross_set_expression selector has malformed children");
        return failure();
      }
      const uint64_t selectorID =
          stableFunctionalEntityID("functional.cross-selector", itemID, set);
      auto [selectorOwner, insertedSelector] =
          selectorOwners.try_emplace(selectorID, set.getOperation());
      if (!insertedSelector) {
        set.emitError("functional cross selector ID collision")
            << " with " << selectorOwner->second->getLoc();
        return failure();
      }
      if (pending.selectors.size() >= UINT32_MAX ||
          pending.selectorOperands.size() > UINT32_MAX) {
        set.emitError("functional cross selector inventory exceeds "
                      "v1 limits");
        return failure();
      }

      Operation *construction = operands.front();
      if (failed(addFunctionalExpression(
              construction, selectorID,
              coverage::FunctionalExpressionOwnerKind::Selector,
              coverage::FunctionalExpressionRole::BinSet,
              coverage::FunctionalExpressionEvaluationPhase::Constructor, 0, 0,
              coverage::FunctionalExpressionResultKind::TupleQueue))) {
        construction->emitError("cannot inventory cross_set_expression");
        return failure();
      }
      const uint64_t constructionExpression =
          cov::get<cov::FunctionalExpressionId>(construction)
              .getValue()
              .getZExtValue();

      coverage::CrossMatchesPolicy matchesPolicy =
          coverage::CrossMatchesPolicy::Count;
      uint64_t matchesCount = 1;
      uint64_t matchesExpression = 0;
      if (set.getHasMatches()) {
        Operation *matches = operands.back();
        matchesCount = 0;
        if (isa<ir::SVUnboundedLiteralOp>(matches)) {
          matchesPolicy = coverage::CrossMatchesPolicy::All;
        } else if (std::optional<StringRef> spelling =
                       simlowering::getConstantSpelling(matches)) {
          FailureOr<Type> normalized =
              simlowering::getNormalizedSemanticType(matches);
          std::optional<unsigned> width = succeeded(normalized)
                                              ? sim::getPackedWidth(*normalized)
                                              : std::nullopt;
          FailureOr<simlowering::ParsedConstant> parsed =
              width && *width
                  ? simlowering::parseSVInteger(
                        *spelling, *width,
                        simlowering::getSemanticLocation(matches))
                  : FailureOr<simlowering::ParsedConstant>(failure());
          auto signedAttr = matches->getAttrOfType<BoolAttr>("is_signed");
          auto semanticType = matches->getAttrOfType<TypeAttr>("semantic_type");
          const bool isSigned =
              signedAttr ? signedAttr.getValue()
                         : semanticType && simlowering::isSignedSemanticType(
                                               semanticType.getValue());
          if (failed(parsed) || !parsed->unknown.isZero() ||
              parsed->value.isZero() ||
              (isSigned && parsed->value.isNegative())) {
            matches->emitError(
                "cross_set_expression matches constant must be a "
                "positive v1 integer");
            return failure();
          }
          if (parsed->value.getActiveBits() > 64) {
            if (failed(addFunctionalExpression(
                    matches, selectorID,
                    coverage::FunctionalExpressionOwnerKind::Selector,
                    coverage::FunctionalExpressionRole::SelectorMatches,
                    coverage::FunctionalExpressionEvaluationPhase::Constructor,
                    0, 0)))
              return failure();
            matchesExpression = cov::get<cov::FunctionalExpressionId>(matches)
                                    .getValue()
                                    .getZExtValue();
          } else
            matchesCount = parsed->value.getZExtValue();
        } else {
          if (failed(addFunctionalExpression(
                  matches, selectorID,
                  coverage::FunctionalExpressionOwnerKind::Selector,
                  coverage::FunctionalExpressionRole::SelectorMatches,
                  coverage::FunctionalExpressionEvaluationPhase::Constructor, 0,
                  0))) {
            matches->emitError("cannot inventory cross_set_expression matches "
                               "expression");
            return failure();
          }
          matchesExpression = cov::get<cov::FunctionalExpressionId>(matches)
                                  .getValue()
                                  .getZExtValue();
        }
      }

      pending.selectors.push_back(
          {selectorID, itemID, 0, 0, 0, 0, constructionExpression, 0,
           matchesExpression,
           static_cast<uint32_t>(pending.selectorOperands.size()), 0,
           coverage::CrossSelectorKind::Set, selectorOrdinal++, 0,
           matchesPolicy, matchesCount});
      return selectorID;
    }
    if (auto allTuples =
            dyn_cast_or_null<ir::SVCrossIdBinsSelectExprOp>(selector)) {
      if (!simlowering::getChildren(allTuples).empty()) {
        allTuples.emitError("enclosing-cross selector must be a leaf");
        return failure();
      }
      const uint64_t selectorID = stableFunctionalEntityID(
          "functional.cross-selector", itemID, allTuples);
      auto [selectorOwner, insertedSelector] =
          selectorOwners.try_emplace(selectorID, allTuples.getOperation());
      if (!insertedSelector) {
        allTuples.emitError("functional cross selector ID "
                            "collision")
            << " with " << selectorOwner->second->getLoc();
        return failure();
      }
      if (pending.selectors.size() >= UINT32_MAX ||
          pending.selectorOperands.size() > UINT32_MAX) {
        allTuples.emitError("functional cross selector inventory exceeds v1 "
                            "limits");
        return failure();
      }
      pending.selectors.push_back(
          {selectorID, itemID, 0, 0, 0, 0, 0, 0, 0,
           static_cast<uint32_t>(pending.selectorOperands.size()), 0,
           coverage::CrossSelectorKind::AllTuples, selectorOrdinal++, 0,
           coverage::CrossMatchesPolicy::None, 0});
      return selectorID;
    }
    if (auto condition =
            dyn_cast_or_null<ir::SVConditionBinsSelectExprOp>(selector)) {
      auto effectiveTarget = cov::get<cov::EffectiveTargetSymbol>(condition);
      StringRef targetSymbol =
          effectiveTarget ? effectiveTarget.getValue()
                          : condition.getTargetSymbol().getLeafReference();
      auto target = coverpointItemIDs.find(targetSymbol);
      auto targetOperation = coverpointOperations.find(targetSymbol);
      auto targetBin = coverpointBinTargets.find(targetSymbol);
      const uint64_t targetItemID =
          target != coverpointItemIDs.end()         ? target->second
          : targetBin != coverpointBinTargets.end() ? targetBin->second.item
                                                    : 0;
      Operation *targetCoverpoint =
          targetOperation != coverpointOperations.end()
              ? targetOperation->second
          : targetBin != coverpointBinTargets.end()
              ? targetBin->second.coverpoint
              : nullptr;
      const uint64_t targetBinID =
          targetBin != coverpointBinTargets.end() ? targetBin->second.bin : 0;
      if (!targetItemID || !targetCoverpoint) {
        condition.emitError("binsof target has no typed "
                            "coverpoint or coverpoint-bin "
                            "identity");
        return failure();
      }

      const uint64_t conditionID = stableFunctionalEntityID(
          "functional.cross-selector", itemID, condition);
      auto [selectorOwner, insertedSelector] =
          selectorOwners.try_emplace(conditionID, condition.getOperation());
      if (!insertedSelector) {
        condition.emitError("functional cross selector ID "
                            "collision")
            << " with " << selectorOwner->second->getLoc();
        return failure();
      }

      uint64_t valueSetID = 0;
      if (condition.getIntersectCount()) {
        SmallVector<Operation *> targetChildren =
            simlowering::getChildren(targetCoverpoint);
        FailureOr<Type> normalized =
            targetChildren.empty() ? FailureOr<Type>(failure())
                                   : simlowering::getNormalizedSemanticType(
                                         targetChildren.front());
        std::optional<unsigned> width = succeeded(normalized)
                                            ? sim::getPackedWidth(*normalized)
                                            : std::nullopt;
        const bool targetIsReal =
            succeeded(normalized) && isa<Float32Type, Float64Type>(*normalized);
        if (!targetIsReal && (!width || !*width || *width > UINT32_MAX)) {
          condition.emitError("binsof intersect target must have "
                              "an integral or real v1 type");
          return failure();
        }
        valueSetID = stableFunctionalEntityID(
            "functional.cross-selector-value-set", conditionID, condition);
        auto [valueSetOwner, insertedValueSet] =
            valueSetOwners.try_emplace(valueSetID, condition.getOperation());
        if (!insertedValueSet) {
          condition.emitError("functional cross selector "
                              "value-set ID collision")
              << " with " << valueSetOwner->second->getLoc();
          return failure();
        }
        PendingValueSet selected;
        selected.set.id = valueSetID;
        selected.set.item = targetItemID;
        selected.set.bitWidth = targetIsReal ? 64 : *width;
        selected.set.kind = targetIsReal
                                ? coverage::FunctionalValueSetKind::Real
                                : coverage::FunctionalValueSetKind::Integral;
        auto targetSourceType =
            targetChildren.front()->getAttrOfType<TypeAttr>("semantic_type");
        selected.set.signedness =
            targetIsReal ? coverage::CoverageSignedness::NotApplicable
            : targetSourceType && simlowering::isSignedSemanticType(
                                      targetSourceType.getValue())
                ? coverage::CoverageSignedness::Signed
                : coverage::CoverageSignedness::Unsigned;
        selected.set.flags = coverage::FunctionalValueSetNeedsResolution;
        SmallVector<Operation *> intersections =
            simlowering::getChildren(condition);
        if (intersections.size() != condition.getIntersectCount()) {
          condition.emitError("binsof intersect child count is "
                              "inconsistent");
          return failure();
        }
        for (auto [atomOrdinal, value] : llvm::enumerate(intersections)) {
          auto valueRange = dyn_cast<ir::SVValueRangeExpressionOp>(value);
          SmallVector<Operation *> endpoints =
              valueRange ? simlowering::getChildren(value)
                         : SmallVector<Operation *>{};
          Operation *lower = endpoints.empty() ? value : endpoints.front();
          Operation *upper = endpoints.size() == 2 ? endpoints.back() : nullptr;
          const bool lowerUnbounded = simlowering::isUnboundedEndpoint(lower);
          const bool upperUnbounded =
              upper && simlowering::isUnboundedEndpoint(upper);
          if ((lowerUnbounded || upperUnbounded) &&
              (!upper || (lowerUnbounded && upperUnbounded))) {
            condition.emitError("binsof intersect open range must have exactly "
                                "one bounded endpoint");
            return failure();
          }
          lower = peelFunctionalValueCast(lower, selected.set.bitWidth,
                                          *normalized);
          if (upper)
            upper = peelFunctionalValueCast(upper, selected.set.bitWidth,
                                            *normalized);
          coverage::FunctionalValueAtom atom;
          atom.valueSet = valueSetID;
          atom.ordinal = atomOrdinal;
          atom.kind =
              targetIsReal ? coverage::FunctionalValueAtomKind::RealInterval
              : upper      ? coverage::FunctionalValueAtomKind::IntegralRange
                           : coverage::FunctionalValueAtomKind::IntegralValue;
          atom.flags = coverage::FunctionalValueAtomLowerInclusive |
                       coverage::FunctionalValueAtomUpperInclusive;
          if (targetIsReal && upper) {
            atom.flags |= coverage::FunctionalValueAtomRealRange;
          }
          if (lowerUnbounded)
            atom.flags |= coverage::FunctionalValueAtomLowerUnbounded;
          if (upperUnbounded)
            atom.flags |= coverage::FunctionalValueAtomUpperUnbounded;
          if (!lowerUnbounded) {
            if (failed(addFunctionalExpression(
                    lower, valueSetID,
                    coverage::FunctionalExpressionOwnerKind::ValueSet,
                    upper ? coverage::FunctionalExpressionRole::ValueAtomLower
                          : coverage::FunctionalExpressionRole::
                                ValueAtomSingleton,
                    coverage::FunctionalExpressionEvaluationPhase::Constructor,
                    atomOrdinal, 0))) {
              condition.emitError("cannot inventory binsof intersect value");
              return failure();
            }
            atom.lowerExpression = cov::get<cov::FunctionalExpressionId>(lower)
                                       .getValue()
                                       .getZExtValue();
          }
          if (upper && !upperUnbounded) {
            if (failed(addFunctionalExpression(
                    upper, valueSetID,
                    coverage::FunctionalExpressionOwnerKind::ValueSet,
                    coverage::FunctionalExpressionRole::ValueAtomUpper,
                    coverage::FunctionalExpressionEvaluationPhase::Constructor,
                    atomOrdinal, 0))) {
              condition.emitError("cannot inventory binsof intersect range");
              return failure();
            }
            atom.upperExpression = cov::get<cov::FunctionalExpressionId>(upper)
                                       .getValue()
                                       .getZExtValue();
          }
          selected.atoms.push_back(atom);
        }
        pendingValueSets.push_back(std::move(selected));
      }

      if (pending.selectors.size() >= UINT32_MAX ||
          pending.selectorOperands.size() > UINT32_MAX) {
        condition.emitError("functional cross selector inventory exceeds v1 "
                            "limits");
        return failure();
      }
      pending.selectors.push_back(
          {conditionID, itemID, targetItemID, targetBinID, valueSetID, 0, 0, 0,
           0, static_cast<uint32_t>(pending.selectorOperands.size()), 0,
           coverage::CrossSelectorKind::Binsof, selectorOrdinal++, 0,
           coverage::CrossMatchesPolicy::None, 0});
      return conditionID;
    }

    if (auto negation =
            dyn_cast_or_null<ir::SVUnaryBinsSelectExprOp>(selector)) {
      SmallVector<Operation *> operands = simlowering::getChildren(negation);
      if (negation.getOperatorKind() !=
              ir::SVCoverageSelectUnaryOperator::Negation ||
          operands.size() != 1 ||
          !isa<ir::SVConditionBinsSelectExprOp>(operands.front())) {
        negation.emitError("expected negation of one binsof condition");
        return failure();
      }
      FailureOr<uint64_t> child = emitCrossSelector(operands[0]);
      if (failed(child))
        return failure();
      const uint64_t negationID = stableFunctionalEntityID(
          "functional.cross-selector", itemID, negation);
      auto [selectorOwner, insertedSelector] =
          selectorOwners.try_emplace(negationID, negation.getOperation());
      if (!insertedSelector) {
        negation.emitError("functional cross selector ID "
                           "collision")
            << " with " << selectorOwner->second->getLoc();
        return failure();
      }
      if (pending.selectors.size() >= UINT32_MAX ||
          pending.selectorOperands.size() >= UINT32_MAX) {
        negation.emitError("functional cross selector inventory exceeds v1 "
                           "limits");
        return failure();
      }
      const uint32_t firstOperand = pending.selectorOperands.size();
      pending.selectorOperands.push_back({negationID, *child, 0});
      pending.selectors.push_back(
          {negationID, itemID, 0, 0, 0, 0, 0, 0, 0, firstOperand, 1,
           coverage::CrossSelectorKind::Not, selectorOrdinal++, 0,
           coverage::CrossMatchesPolicy::None, 0});
      return negationID;
    }

    if (auto conjunction =
            dyn_cast_or_null<ir::SVBinaryBinsSelectExprOp>(selector)) {
      SmallVector<Operation *> operands = simlowering::getChildren(conjunction);
      const auto operatorKind = conjunction.getOperatorKind();
      if (!llvm::is_contained({ir::SVCoverageSelectBinaryOperator::And,
                               ir::SVCoverageSelectBinaryOperator::Or},
                              operatorKind) ||
          operands.size() != 2) {
        conjunction.emitError("expected a binary AND/OR cross selector");
        return failure();
      }
      FailureOr<uint64_t> left = emitCrossSelector(operands[0]);
      FailureOr<uint64_t> right = emitCrossSelector(operands[1]);
      if (failed(left) || failed(right))
        return failure();
      const uint64_t conjunctionID = stableFunctionalEntityID(
          "functional.cross-selector", itemID, conjunction);
      auto [selectorOwner, insertedSelector] =
          selectorOwners.try_emplace(conjunctionID, conjunction.getOperation());
      if (!insertedSelector) {
        conjunction.emitError("functional cross selector ID "
                              "collision")
            << " with " << selectorOwner->second->getLoc();
        return failure();
      }
      if (pending.selectors.size() >= UINT32_MAX ||
          pending.selectorOperands.size() > UINT32_MAX - 2) {
        conjunction.emitError("functional cross selector inventory exceeds v1 "
                              "limits");
        return failure();
      }
      const uint32_t firstOperand = pending.selectorOperands.size();
      pending.selectorOperands.push_back({conjunctionID, *left, 0});
      pending.selectorOperands.push_back({conjunctionID, *right, 1});
      pending.selectors.push_back(
          {conjunctionID, itemID, 0, 0, 0, 0, 0, 0, 0, firstOperand, 2,
           operatorKind == ir::SVCoverageSelectBinaryOperator::And
               ? coverage::CrossSelectorKind::And
               : coverage::CrossSelectorKind::Or,
           selectorOrdinal++, 0, coverage::CrossMatchesPolicy::None, 0});
      return conjunctionID;
    }

    if (selector)
      selector->emitError("unsupported explicit cross selector");
    return failure();
  };
  WalkResult crossBinResult = cross.walk([&](ir::SVCoverageBinSymbolOp bin)
                                             -> WalkResult {
    FailureOr<simlowering::CoverageBinChildren> children =
        simlowering::decodeCoverageBinChildren(bin);
    Operation *selector = succeeded(children) ? children->crossSelect : nullptr;
    if (failed(children) || !selector) {
      bin.emitError("explicit cross bin has no valid selector tree");
      return WalkResult::interrupt();
    }

    const std::string binName = reportName(simlowering::getDebugName(bin),
                                           simlowering::getHierarchyName(bin));
    const auto itemHierarchy = functionalItemHierarchies.find(cross);
    if (itemHierarchy == functionalItemHierarchies.end()) {
      cross.emitError("cross has no canonical functional item hierarchy");
      return WalkResult::interrupt();
    }
    const std::string hierarchy =
        (Twine(itemHierarchy->second) + "." + binName).str();
    const uint64_t binID =
        stableFunctionalEntityID("functional.cross-bin", itemID, bin);
    auto [binOwner, insertedBin] =
        binOwners.try_emplace(binID, bin.getOperation());
    if (!insertedBin) {
      bin.emitError("functional cross bin ID collision")
          << " with " << binOwner->second->getLoc();
      return WalkResult::interrupt();
    }
    if (children->iff &&
        failed(addFunctionalExpression(
            children->iff, binID, coverage::FunctionalExpressionOwnerKind::Bin,
            coverage::FunctionalExpressionRole::BinIff,
            coverage::FunctionalExpressionEvaluationPhase::Sample, 0, 0,
            coverage::FunctionalExpressionResultKind::Boolean))) {
      bin.emitError("cannot build the typed explicit cross-bin iff "
                    "expression plan");
      return WalkResult::interrupt();
    }

    uint32_t binFlags = 0;
    if (bin.getBinsKind() == ir::SVCoverageBinKind::IgnoreBins)
      binFlags |= coverage::FunctionalBinIgnore;
    if (bin.getBinsKind() == ir::SVCoverageBinKind::IllegalBins)
      binFlags |= coverage::FunctionalBinIllegal;
    schema.functionalBins.push_back(
        {binID, itemID, binName, coverage::FunctionalBinKind::Cross, binFlags,
         1, crossBinOrdinal++, hierarchy});
    if (failed(inventoryFunctionalBinSource(bin, binID, hierarchy))) {
      bin.emitError("cannot inventory explicit cross bin source");
      return WalkResult::interrupt();
    }
    FailureOr<uint64_t> rootSelectorID = emitCrossSelector(selector);
    if (failed(rootSelectorID))
      return WalkResult::interrupt();
    pending.bins.push_back({binID, itemID, *rootSelectorID, 0});
    return WalkResult::advance();
  });
  if (crossBinResult.wasInterrupted()) {
    signalPassFailure();
    return;
  }
  pendingCrossPlans.push_back(std::move(pending));
}

void CoveragePreparation::appendCrossPlans() {
  sortCoverageRecords(pendingCrossPlans, [](const auto &entry) {
    return coverageOrderKey(entry.plan.item);
  });
  for (PendingCrossPlan &pending : pendingCrossPlans) {
    if (schema.crossTargets.size() > UINT32_MAX ||
        pending.targets.size() > UINT32_MAX - schema.crossTargets.size() ||
        schema.crossBins.size() > UINT32_MAX ||
        pending.bins.size() > UINT32_MAX - schema.crossBins.size() ||
        schema.crossSelectorNodes.size() > UINT32_MAX ||
        pending.selectors.size() >
            UINT32_MAX - schema.crossSelectorNodes.size() ||
        schema.crossPredicateNodes.size() > UINT32_MAX ||
        pending.predicates.size() >
            UINT32_MAX - schema.crossPredicateNodes.size() ||
        schema.crossPredicateOperands.size() > UINT32_MAX ||
        pending.predicateOperands.size() >
            UINT32_MAX - schema.crossPredicateOperands.size() ||
        schema.crossSelectorOperands.size() > UINT32_MAX ||
        pending.selectorOperands.size() >
            UINT32_MAX - schema.crossSelectorOperands.size()) {
      module.emitError("cross target inventory exceeds the v1 limits");
      signalPassFailure();
      return;
    }
    pending.plan.firstTarget = schema.crossTargets.size();
    pending.plan.targetCount = pending.targets.size();
    pending.plan.firstBin = schema.crossBins.size();
    pending.plan.binCount = pending.bins.size();
    schema.crossPlans.push_back(pending.plan);
    llvm::append_range(schema.crossTargets, pending.targets);
    llvm::append_range(schema.crossBins, pending.bins);
    const uint32_t operandBase = schema.crossSelectorOperands.size();
    for (coverage::CrossSelectorNode &selector : pending.selectors)
      selector.firstOperand += operandBase;
    llvm::append_range(schema.crossSelectorNodes, pending.selectors);
    const uint32_t predicateOperandBase = schema.crossPredicateOperands.size();
    for (coverage::CrossPredicateNode &node : pending.predicates)
      node.firstOperand += predicateOperandBase;
    llvm::append_range(schema.crossPredicateNodes, pending.predicates);
    llvm::append_range(schema.crossPredicateOperands,
                       pending.predicateOperands);
    llvm::append_range(schema.crossSelectorOperands, pending.selectorOperands);
  }
}

} // namespace talos
