//===- PrepareCoverageCoverpoint.cpp - Coverpoint coverage ----------------===//
//
// CoveragePreparation's coverpoints: their expressions, automatic enumeration
// bins, explicit bins with their value sets or transition programs, and the
// transition programs' rows.
//
//===----------------------------------------------------------------------===//

#include "CoveragePreparation.h"

#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "Detail.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mlir;

namespace talos {

void CoveragePreparation::prepareCoverpoint(
    ir::SVCoverpointSymbolOp coverpoint) {
  const uint64_t itemID = functionalItemIDs.lookup(coverpoint);
  if (!itemID) {
    coverpoint.emitError("coverpoint has no typed functional item identity");
    signalPassFailure();
    return;
  }
  const auto itemHierarchy = functionalItemHierarchies.find(coverpoint);
  if (itemHierarchy == functionalItemHierarchies.end()) {
    coverpoint.emitError(
        "coverpoint has no canonical functional item hierarchy");
    signalPassFailure();
    return;
  }
  const StringRef pointHierarchy = itemHierarchy->second;
  SmallVector<Operation *> pointChildren = simlowering::getChildren(coverpoint);
  const unsigned pointExpressionCount = coverpoint.getHasIff() ? 2 : 1;
  if (pointChildren.size() < pointExpressionCount ||
      failed(addFunctionalExpression(
          pointChildren.front(), itemID,
          coverage::FunctionalExpressionOwnerKind::Item,
          coverage::FunctionalExpressionRole::CoverpointSample,
          coverage::FunctionalExpressionEvaluationPhase::Sample, 0, 0)) ||
      (coverpoint.getHasIff() &&
       failed(addFunctionalExpression(
           pointChildren[1], itemID,
           coverage::FunctionalExpressionOwnerKind::Item,
           coverage::FunctionalExpressionRole::CoverpointIff,
           coverage::FunctionalExpressionEvaluationPhase::Sample, 0, 0,
           coverage::FunctionalExpressionResultKind::Boolean)))) {
    coverpoint.emitError(
        "cannot build the typed functional sample expression plan");
    signalPassFailure();
    return;
  }
  for (Operation *child : pointChildren) {
    auto option = dyn_cast<ir::SVCoverageOptionOp>(child);
    if (!option)
      continue;
    if (failed(addFunctionalOption(
            option, itemID,
            coverage::FunctionalConfigurationOptionOwnerKind::Item,
            ir::SVCoverageOptionOwnerKind::Coverpoint))) {
      signalPassFailure();
      return;
    }
  }
  FailureOr<Type> normalizedPointType =
      simlowering::getNormalizedSemanticType(pointChildren.front());
  const bool pointIsReal = succeeded(normalizedPointType) &&
                           isa<Float32Type, Float64Type>(*normalizedPointType);
  uint64_t pointWidth = 0;
  if (succeeded(normalizedPointType))
    if (std::optional<unsigned> width =
            sim::getPackedWidth(*normalizedPointType))
      pointWidth = *width;
  auto pointSourceType =
      pointChildren.front()->getAttrOfType<TypeAttr>("semantic_type");
  Operation *pointSourceExpression = pointChildren.front();
  while (!coverpoint.getHasExplicitType() && pointSourceType &&
         !isa<ir::EnumType>(pointSourceType.getValue())) {
    auto conversion =
        dyn_cast<ir::SVConversionExpressionOp>(pointSourceExpression);
    auto implicit =
        pointSourceExpression->getAttrOfType<BoolAttr>("is_implicit");
    SmallVector<Operation *> conversionChildren =
        simlowering::getChildren(pointSourceExpression);
    if (!conversion || !implicit || !implicit.getValue() ||
        conversionChildren.size() != 1)
      break;
    pointSourceExpression = conversionChildren.front();
    pointSourceType =
        pointSourceExpression->getAttrOfType<TypeAttr>("semantic_type");
  }
  const bool pointIsSigned =
      pointSourceType &&
      simlowering::isSignedSemanticType(pointSourceType.getValue());
  uint32_t binOrdinal = 0;
  const bool hasNamedCoverageBin =
      llvm::any_of(pointChildren, [](Operation *candidate) {
        auto bin = dyn_cast<ir::SVCoverageBinSymbolOp>(candidate);
        return bin && bin.getBinsKind() == ir::SVCoverageBinKind::Bins;
      });
  if (!hasNamedCoverageBin && pointSourceType &&
      isa<ir::EnumType>(pointSourceType.getValue())) {
    const uint64_t pointBitWidth = pointWidth;
    auto declaration = enumDeclarations.find(
        enumIdentity(pointSourceExpression, pointSourceType.getValue()));
    if (!pointBitWidth || pointBitWidth > UINT32_MAX ||
        declaration == enumDeclarations.end()) {
      coverpoint.emitError("automatic enum bins require an integral enum "
                           "declaration inventory");
      signalPassFailure();
      return;
    }
    bool hasEnumerator = false;
    for (auto enumerator : declaration->second) {
      hasEnumerator = true;
      StringRef enumeratorName = simlowering::getDebugName(enumerator);
      auto spelling = enumerator->getAttrOfType<StringAttr>("constant_value");
      FailureOr<simlowering::ParsedConstant> parsed =
          spelling ? simlowering::parseSVInteger(
                         spelling.getValue(), pointBitWidth,
                         simlowering::getSemanticLocation(enumerator))
                   : FailureOr<simlowering::ParsedConstant>(failure());
      if (enumeratorName.empty() || failed(parsed)) {
        enumerator.emitError(
            "automatic enum bin has malformed declaration data");
        signalPassFailure();
        return;
      }
      const std::string binName = (Twine("auto[") + enumeratorName + "]").str();
      const std::string hierarchy =
          (Twine(pointHierarchy) + "." + binName).str();
      const uint64_t binID = stableFunctionalEntityID(
          "functional.enum-automatic-bin", itemID, enumerator);
      auto [binOwner, insertedBin] =
          binOwners.try_emplace(binID, enumerator.getOperation());
      if (!insertedBin) {
        enumerator.emitError(
            "functional coverage automatic enum bin ID collision")
            << " with " << binOwner->second->getLoc();
        signalPassFailure();
        return;
      }
      const uint64_t valueSetID = stableFunctionalEntityID(
          "functional.enum-automatic-value-set", binID, enumerator);
      auto [valueSetOwner, insertedValueSet] =
          valueSetOwners.try_emplace(valueSetID, enumerator.getOperation());
      if (!insertedValueSet) {
        enumerator.emitError("functional coverage automatic enum value-set ID "
                             "collision")
            << " with " << valueSetOwner->second->getLoc();
        signalPassFailure();
        return;
      }
      schema.functionalBins.push_back(
          {binID, itemID, binName, coverage::FunctionalBinKind::State,
           coverage::FunctionalBinAutomatic, 1, binOrdinal, hierarchy});
      PendingValueSet pending;
      pending.set.id = valueSetID;
      pending.set.item = itemID;
      pending.set.bitWidth = pointBitWidth;
      pending.set.signedness = pointIsSigned
                                   ? coverage::CoverageSignedness::Signed
                                   : coverage::CoverageSignedness::Unsigned;
      // Section 19.5.3 names one bin for every enum member, but
      // automatic bins only consider two-state values. Preserve an
      // X/Z member as a zero-atom bin; resolution marks it empty.
      if (parsed->unknown.isZero()) {
        coverage::FunctionalValueAtom atom;
        atom.valueSet = valueSetID;
        atom.limbCount = (pointBitWidth + 63) / 64;
        atom.kind = coverage::FunctionalValueAtomKind::IntegralValue;
        atom.flags = coverage::FunctionalValueAtomLowerInclusive |
                     coverage::FunctionalValueAtomUpperInclusive;
        for (uint32_t limbOrdinal = 0; limbOrdinal != atom.limbCount;
             ++limbOrdinal) {
          uint64_t bitOffset64 = uint64_t{limbOrdinal} * 64;
          unsigned bitOffset = static_cast<unsigned>(bitOffset64);
          unsigned width = static_cast<unsigned>(
              std::min<uint64_t>(64, pointBitWidth - bitOffset64));
          uint64_t value =
              parsed->value.extractBitsAsZExtValue(width, bitOffset);
          pending.limbs.push_back(
              {valueSetID, 0, limbOrdinal, value, 0, value, 0, 0});
        }
        pending.atoms.push_back(atom);
      }
      pendingValueSets.push_back(std::move(pending));
      schema.functionalBinPlans.push_back({binID, valueSetID});
      if (failed(inventoryFunctionalBinSource(coverpoint, binID, hierarchy))) {
        signalPassFailure();
        return;
      }
      ++binOrdinal;
    }
    if (!hasEnumerator) {
      coverpoint.emitError(
          "automatic enum bins require at least one enumerator");
      signalPassFailure();
      return;
    }
  }
  for (Operation *candidate : pointChildren) {
    auto bin = dyn_cast<ir::SVCoverageBinSymbolOp>(candidate);
    if (!bin)
      continue;
    const std::string binName = reportName(simlowering::getDebugName(bin),
                                           simlowering::getHierarchyName(bin));
    const std::string hierarchy = (Twine(pointHierarchy) + "." + binName).str();
    const uint64_t binID =
        stableFunctionalEntityID("functional.bin", itemID, bin);
    auto [binOwner, insertedBin] =
        binOwners.try_emplace(binID, bin.getOperation());
    if (!insertedBin) {
      bin.emitError("functional coverage bin ID collision")
          << " with " << binOwner->second->getLoc();
      signalPassFailure();
      return;
    }
    FailureOr<simlowering::CoverageBinChildren> binChildren =
        simlowering::decodeCoverageBinChildren(bin);
    if (failed(binChildren)) {
      bin.emitError("cannot build the typed functional bin expression plan");
      signalPassFailure();
      return;
    }
    uint32_t binFlags = 0;
    if (bin.getIsDefault() && !bin.getIsDefaultSequence())
      binFlags |= coverage::FunctionalBinDefault;
    if (bin.getIsDefaultSequence())
      binFlags |= coverage::FunctionalBinDefaultSequence;
    if (bin.getBinsKind() == ir::SVCoverageBinKind::IgnoreBins)
      binFlags |= coverage::FunctionalBinIgnore;
    if (bin.getBinsKind() == ir::SVCoverageBinKind::IllegalBins)
      binFlags |= coverage::FunctionalBinIllegal;
    if (bin.getIsWildcard())
      binFlags |= coverage::FunctionalBinWildcard;
    const bool transition =
        bin.getTransitionSetCount() != 0 || bin.getIsDefaultSequence();
    schema.functionalBins.push_back(
        {binID, itemID, binName,
         transition ? coverage::FunctionalBinKind::Transition
                    : coverage::FunctionalBinKind::State,
         binFlags, 1, binOrdinal, hierarchy});
    if (binChildren->iff &&
        failed(addFunctionalExpression(
            binChildren->iff, binID,
            coverage::FunctionalExpressionOwnerKind::Bin,
            coverage::FunctionalExpressionRole::BinIff,
            coverage::FunctionalExpressionEvaluationPhase::Sample, 0, 0,
            coverage::FunctionalExpressionResultKind::Boolean))) {
      bin.emitError("cannot inventory the functional bin iff");
      signalPassFailure();
      return;
    }

    uint64_t valueSetID = 0;
    if (transition) {
      const bool defaultSequence = bin.getIsDefaultSequence();
      if (pointIsReal ||
          (defaultSequence && !binChildren->transitions.empty()) ||
          (!defaultSequence && binChildren->transitions.empty())) {
        bin.emitError("transition bins require an integral "
                      "coverpoint and default sequence must not "
                      "contain explicit sequences");
        signalPassFailure();
        return;
      }
      PendingTransitionProgram transitionProgram;
      transitionProgram.program.bin = binID;
      transitionProgram.program.item = itemID;
      for (auto [alternativeOrdinal, transitionSet] :
           llvm::enumerate(binChildren->transitions)) {
        if (alternativeOrdinal > UINT32_MAX || transitionSet.ranges.empty() ||
            transitionSet.ranges.size() > UINT32_MAX) {
          bin.emitError("transition sequence exceeds the v1 limits");
          signalPassFailure();
          return;
        }
        PendingTransitionAlternative transitionAlternative;
        transitionAlternative.alternative.bin = binID;
        transitionAlternative.alternative.ordinal =
            static_cast<uint32_t>(alternativeOrdinal);
        for (auto [stepOrdinal, transitionRange] :
             llvm::enumerate(transitionSet.ranges)) {
          const bool consecutive =
              transitionRange.repeatKind ==
              ir::SVCoverageTransitionRepeatKind::Consecutive;
          const bool gotoRepetition = transitionRange.repeatKind ==
                                      ir::SVCoverageTransitionRepeatKind::GoTo;
          const bool nonconsecutive =
              transitionRange.repeatKind ==
              ir::SVCoverageTransitionRepeatKind::Nonconsecutive;
          if (stepOrdinal > UINT32_MAX || transitionRange.items.empty() ||
              (transitionRange.repeatKind !=
                   ir::SVCoverageTransitionRepeatKind::None &&
               !consecutive && !gotoRepetition && !nonconsecutive)) {
            bin.emitError("this transition step is outside the "
                          "bounded-repetition v1 slice");
            signalPassFailure();
            return;
          }
          const std::string valueSetKind =
              (Twine("functional.transition-step-value-set.") +
               Twine(alternativeOrdinal) + "." + Twine(stepOrdinal))
                  .str();
          const uint64_t stepValueSetID = stableFunctionalEntityID(
              valueSetKind, binID, transitionRange.items.front());
          auto [valueSetOwner, insertedValueSet] = valueSetOwners.try_emplace(
              stepValueSetID, transitionRange.items.front());
          if (!stepValueSetID || !insertedValueSet) {
            auto diagnostic =
                bin.emitError("functional transition value-set ID collision");
            if (!insertedValueSet)
              diagnostic << " with " << valueSetOwner->second->getLoc();
            signalPassFailure();
            return;
          }
          PendingValueSet pending;
          pending.set.id = stepValueSetID;
          pending.set.item = itemID;
          pending.set.bitWidth = pointWidth;
          pending.set.kind = coverage::FunctionalValueSetKind::Integral;
          pending.set.signedness = pointIsSigned
                                       ? coverage::CoverageSignedness::Signed
                                       : coverage::CoverageSignedness::Unsigned;
          pending.set.flags = coverage::FunctionalValueSetNeedsResolution;
          for (auto [atomOrdinal, value] :
               llvm::enumerate(transitionRange.items)) {
            SmallVector<Operation *> endpoints =
                simlowering::getChildren(value);
            Operation *lower = endpoints.empty() ? value : endpoints.front();
            Operation *upper =
                endpoints.size() == 2 ? endpoints.back() : nullptr;
            auto peelEffectiveTypeCast = [&](Operation *expression) {
              auto conversion =
                  dyn_cast<ir::SVConversionExpressionOp>(expression);
              BoolAttr implicit =
                  expression->getAttrOfType<BoolAttr>("is_implicit");
              if (!conversion || !implicit || !implicit.getValue())
                return expression;
              FailureOr<Type> normalized =
                  simlowering::getNormalizedSemanticType(expression);
              std::optional<unsigned> width =
                  succeeded(normalized) ? sim::getPackedWidth(*normalized)
                                        : std::nullopt;
              SmallVector<Operation *> children =
                  simlowering::getChildren(conversion);
              return width && *width == pointWidth && children.size() == 1
                         ? children.front()
                         : expression;
            };
            lower = peelEffectiveTypeCast(lower);
            if (upper)
              upper = peelEffectiveTypeCast(upper);
            const bool lowerUnbounded = simlowering::isUnboundedEndpoint(lower);
            const bool upperUnbounded =
                upper && simlowering::isUnboundedEndpoint(upper);
            if ((lowerUnbounded || upperUnbounded) &&
                (!upper || (lowerUnbounded && upperUnbounded))) {
              bin.emitError("transition open range must have exactly "
                            "one bounded endpoint");
              signalPassFailure();
              return;
            }
            coverage::FunctionalValueAtom atom;
            atom.valueSet = stepValueSetID;
            atom.ordinal = atomOrdinal;
            atom.kind = upper
                            ? coverage::FunctionalValueAtomKind::IntegralRange
                            : coverage::FunctionalValueAtomKind::IntegralValue;
            atom.flags = coverage::FunctionalValueAtomLowerInclusive |
                         coverage::FunctionalValueAtomUpperInclusive;
            if (lowerUnbounded)
              atom.flags |= coverage::FunctionalValueAtomLowerUnbounded;
            if (upperUnbounded)
              atom.flags |= coverage::FunctionalValueAtomUpperUnbounded;
            if (!lowerUnbounded) {
              if (failed(addFunctionalExpression(
                      lower, stepValueSetID,
                      coverage::FunctionalExpressionOwnerKind::ValueSet,
                      upper ? coverage::FunctionalExpressionRole::ValueAtomLower
                            : coverage::FunctionalExpressionRole::
                                  ValueAtomSingleton,
                      coverage::FunctionalExpressionEvaluationPhase::
                          Constructor,
                      atomOrdinal, 0))) {
                bin.emitError("cannot inventory a transition value");
                signalPassFailure();
                return;
              }
              atom.lowerExpression =
                  cov::get<cov::FunctionalExpressionId>(lower)
                      .getValue()
                      .getZExtValue();
            }
            if (upper && !upperUnbounded) {
              if (failed(addFunctionalExpression(
                      upper, stepValueSetID,
                      coverage::FunctionalExpressionOwnerKind::ValueSet,
                      coverage::FunctionalExpressionRole::ValueAtomUpper,
                      coverage::FunctionalExpressionEvaluationPhase::
                          Constructor,
                      atomOrdinal, 0))) {
                bin.emitError("cannot inventory a transition range bound");
                signalPassFailure();
                return;
              }
              atom.upperExpression =
                  cov::get<cov::FunctionalExpressionId>(upper)
                      .getValue()
                      .getZExtValue();
            }
            pending.atoms.push_back(atom);
          }
          pendingValueSets.push_back(std::move(pending));
          coverage::TransitionStep step;
          step.bin = binID;
          step.valueSet = stepValueSetID;
          step.alternativeOrdinal = static_cast<uint32_t>(alternativeOrdinal);
          step.ordinal = static_cast<uint32_t>(stepOrdinal);
          if (consecutive || gotoRepetition || nonconsecutive) {
            if (!transitionRange.repeatFrom) {
              bin.emitError("transition repetition has no lower "
                            "bound");
              signalPassFailure();
              return;
            }
            step.repetition =
                consecutive ? coverage::TransitionRepetitionKind::Consecutive
                : gotoRepetition
                    ? coverage::TransitionRepetitionKind::Goto
                    : coverage::TransitionRepetitionKind::Nonconsecutive;
            step.flags = coverage::TransitionStepNeedsResolution;
            if (failed(addFunctionalExpression(
                    transitionRange.repeatFrom, binID,
                    coverage::FunctionalExpressionOwnerKind::Bin,
                    coverage::FunctionalExpressionRole::RepeatLower,
                    coverage::FunctionalExpressionEvaluationPhase::Constructor,
                    alternativeOrdinal, stepOrdinal))) {
              bin.emitError("cannot inventory a transition repeat "
                            "lower bound");
              signalPassFailure();
              return;
            }
            step.lowerExpression = cov::get<cov::FunctionalExpressionId>(
                                       transitionRange.repeatFrom)
                                       .getValue()
                                       .getZExtValue();
            if (transitionRange.repeatTo) {
              if (failed(addFunctionalExpression(
                      transitionRange.repeatTo, binID,
                      coverage::FunctionalExpressionOwnerKind::Bin,
                      coverage::FunctionalExpressionRole::RepeatUpper,
                      coverage::FunctionalExpressionEvaluationPhase::
                          Constructor,
                      alternativeOrdinal, stepOrdinal))) {
                bin.emitError("cannot inventory a transition repeat "
                              "upper bound");
                signalPassFailure();
                return;
              }
              step.upperExpression = cov::get<cov::FunctionalExpressionId>(
                                         transitionRange.repeatTo)
                                         .getValue()
                                         .getZExtValue();
            }
          }
          transitionAlternative.steps.push_back(step);
        }
        transitionAlternative.alternative.terminalValueSet =
            transitionAlternative.steps.back().valueSet;
        transitionProgram.alternatives.push_back(
            std::move(transitionAlternative));
      }
      pendingTransitionPrograms.push_back(std::move(transitionProgram));
    }
    if (!transition && !bin.getIsDefault()) {
      // Materialize the optional before validating and recording it.
      // Besides making the postcondition explicit, this avoids a
      // false maybe-uninitialized warning from some GCC versions
      // when the optional is dereferenced below the early return.
      const uint64_t pointBitWidth = pointIsReal ? 64 : pointWidth;
      if (!pointBitWidth || pointBitWidth > UINT32_MAX) {
        bin.emitError("functional bin does not have a supported "
                      "coverpoint width");
        signalPassFailure();
        return;
      }
      valueSetID = stableFunctionalEntityID("functional.value-set", binID, bin);
      auto [valueSetOwner, insertedValueSet] =
          valueSetOwners.try_emplace(valueSetID, bin.getOperation());
      if (!insertedValueSet) {
        bin.emitError("functional coverage value-set ID collision")
            << " with " << valueSetOwner->second->getLoc();
        signalPassFailure();
        return;
      }
      PendingValueSet pending;
      pending.set.id = valueSetID;
      pending.set.item = itemID;
      pending.set.bitWidth = static_cast<uint32_t>(pointBitWidth);
      pending.set.kind = pointIsReal
                             ? coverage::FunctionalValueSetKind::Real
                             : coverage::FunctionalValueSetKind::Integral;
      pending.set.signedness =
          pointIsReal     ? coverage::CoverageSignedness::NotApplicable
          : pointIsSigned ? coverage::CoverageSignedness::Signed
                          : coverage::CoverageSignedness::Unsigned;
      pending.set.flags = coverage::FunctionalValueSetNeedsResolution;
      if (binChildren->with) {
        auto candidates = cov::get<cov::WithCandidateValues>(binChildren->with);
        auto iteratorPath = cov::get<cov::WithIteratorPath>(binChildren->with);
        if (!candidates || !iteratorPath || candidates.empty() ||
            candidates.size() > coverage::MaxFunctionalWithCandidates) {
          bin.emitError("functional bin with predicate has no "
                        "validated finite candidate plan");
          signalPassFailure();
          return;
        }
        SmallVector<int64_t> expressionIDs;
        SmallVector<int64_t> resultOrdinals;
        expressionIDs.reserve(candidates.size());
        resultOrdinals.reserve(candidates.size());
        const coverage::Digest semanticDigest =
            functionalSemanticDigest(binChildren->with);
        for (auto [candidateOrdinal, candidate] : llvm::enumerate(candidates)) {
          auto integer = dyn_cast<IntegerAttr>(candidate);
          auto integerType = integer ? dyn_cast<IntegerType>(integer.getType())
                                     : IntegerType{};
          if (!integerType || integerType.getWidth() != pointBitWidth ||
              candidateOrdinal > UINT32_MAX) {
            bin.emitError("functional bin with predicate has a "
                          "malformed candidate value");
            signalPassFailure();
            return;
          }
          const uint32_t ownerOrdinal = static_cast<uint32_t>(candidateOrdinal);
          const uint64_t expressionID = stableFunctionalExpressionID(
              binID, coverage::FunctionalExpressionOwnerKind::Bin,
              coverage::FunctionalExpressionRole::BinWith, ownerOrdinal, 0,
              binChildren->with, semanticDigest, prefixMaps);
          auto [previous, inserted] =
              expressionOwners.try_emplace(expressionID, binChildren->with);
          if (!inserted) {
            binChildren->with->emitError(
                "functional coverage expression ID collision with ")
                << previous->second->getLoc();
            signalPassFailure();
            return;
          }

          coverage::FunctionalExpression descriptor;
          descriptor.id = expressionID;
          descriptor.owner = binID;
          descriptor.ownerKind = coverage::FunctionalExpressionOwnerKind::Bin;
          descriptor.role = coverage::FunctionalExpressionRole::BinWith;
          descriptor.resultKind =
              coverage::FunctionalExpressionResultKind::Boolean;
          descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
          descriptor.semanticDigest = semanticDigest;
          descriptor.ownerOrdinal = ownerOrdinal;
          descriptor.ownerSubordinal = 0;
          descriptor.evaluationPhase =
              coverage::FunctionalExpressionEvaluationPhase::Constructor;
          descriptor.resultOrdinal = constructorResultOrdinal++;
          schema.functionalExpressions.push_back(descriptor);
          expressionIDs.push_back(static_cast<int64_t>(expressionID));
          resultOrdinals.push_back(descriptor.resultOrdinal);
        }
        cov::set<cov::WithExpressionIds>(
            binChildren->with,
            DenseI64ArrayAttr::get(&getContext(), expressionIDs));
        cov::set<cov::WithExpressionOrdinals>(
            binChildren->with,
            DenseI64ArrayAttr::get(&getContext(), resultOrdinals));

        // A BinWith root represents a candidate batch in the sole
        // v1 contract. Never leave a misleading singular
        // FunctionalExpression descriptor on that operation.
        cov::remove<cov::FunctionalExpressionId>(binChildren->with);
        cov::remove<cov::FunctionalExpressionOrdinal>(binChildren->with);
        cov::remove<cov::FunctionalExpressionKind>(binChildren->with);
        cov::remove<cov::FunctionalExpressionBitWidth>(binChildren->with);
        cov::remove<cov::FunctionalExpressionSignedness>(binChildren->with);
        cov::remove<cov::FunctionalExpressionPhase>(binChildren->with);
        cov::remove<cov::FunctionalExpressionRole>(binChildren->with);
      }
      if (binChildren->setCoverage) {
        if (failed(addFunctionalExpression(
                binChildren->setCoverage, valueSetID,
                coverage::FunctionalExpressionOwnerKind::ValueSet,
                coverage::FunctionalExpressionRole::BinSet,
                coverage::FunctionalExpressionEvaluationPhase::Constructor, 0,
                0, coverage::FunctionalExpressionResultKind::Set))) {
          bin.emitError("cannot inventory the functional bin set");
          signalPassFailure();
          return;
        }
        pending.set.setExpression =
            cov::get<cov::FunctionalExpressionId>(binChildren->setCoverage)
                .getValue()
                .getZExtValue();
      } else {
        for (auto [atomOrdinal, value] : llvm::enumerate(binChildren->values)) {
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
            bin.emitError("functional bin open range must have "
                          "exactly one bounded endpoint");
            signalPassFailure();
            return;
          }
          lower = peelFunctionalValueCast(
              lower, pointBitWidth,
              succeeded(normalizedPointType) ? *normalizedPointType : Type{});
          if (upper)
            upper = peelFunctionalValueCast(
                upper, pointBitWidth,
                succeeded(normalizedPointType) ? *normalizedPointType : Type{});
          coverage::FunctionalValueAtom atom;
          atom.valueSet = valueSetID;
          atom.ordinal = atomOrdinal;
          atom.kind =
              pointIsReal ? coverage::FunctionalValueAtomKind::RealInterval
              : upper     ? coverage::FunctionalValueAtomKind::IntegralRange
                          : coverage::FunctionalValueAtomKind::IntegralValue;
          atom.flags = coverage::FunctionalValueAtomLowerInclusive |
                       coverage::FunctionalValueAtomUpperInclusive;
          if (pointIsReal && valueRange) {
            atom.flags |= coverage::FunctionalValueAtomRealRange;
            if (valueRange.getRangeKind() ==
                ir::SVValueRangeKind::AbsoluteTolerance)
              atom.flags |= coverage::FunctionalValueAtomAbsoluteTolerance;
            else if (valueRange.getRangeKind() ==
                     ir::SVValueRangeKind::RelativeTolerance)
              atom.flags |= coverage::FunctionalValueAtomRelativeTolerance;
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
              bin.emitError("cannot inventory a functional bin value");
              signalPassFailure();
              return;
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
              bin.emitError("cannot inventory a functional bin range bound");
              signalPassFailure();
              return;
            }
            atom.upperExpression = cov::get<cov::FunctionalExpressionId>(upper)
                                       .getValue()
                                       .getZExtValue();
          }
          pending.atoms.push_back(atom);
        }
      }
      pendingValueSets.push_back(std::move(pending));
    }
    uint64_t iffExpressionID = 0;
    if (binChildren->iff)
      iffExpressionID = cov::get<cov::FunctionalExpressionId>(binChildren->iff)
                            .getValue()
                            .getZExtValue();
    coverage::FunctionalBinPlan plan;
    plan.bin = binID;
    plan.valueSet = valueSetID;
    plan.iffExpression = iffExpressionID;
    if (bin.getIsArray()) {
      if (binChildren->numberOfBins) {
        if (failed(addFunctionalExpression(
                binChildren->numberOfBins, binID,
                coverage::FunctionalExpressionOwnerKind::Bin,
                coverage::FunctionalExpressionRole::ArrayCardinality,
                coverage::FunctionalExpressionEvaluationPhase::Constructor, 0,
                0))) {
          bin.emitError("cannot inventory the functional bin-array count");
          signalPassFailure();
          return;
        }
        plan.cardinalityExpression =
            cov::get<cov::FunctionalExpressionId>(binChildren->numberOfBins)
                .getValue()
                .getZExtValue();
        plan.arrayMode = coverage::FunctionalBinArrayMode::Fixed;
        plan.distribution = coverage::FunctionalBinDistributionKind::Uniform;
      } else {
        plan.arrayMode = coverage::FunctionalBinArrayMode::Unsized;
        plan.distribution = coverage::FunctionalBinDistributionKind::PerValue;
      }
    }
    schema.functionalBinPlans.push_back(plan);

    if (failed(inventoryFunctionalBinSource(bin, binID, hierarchy))) {
      signalPassFailure();
      return;
    }
    ++binOrdinal;
  }
}

void CoveragePreparation::appendTransitionPrograms() {
  sortCoverageRecords(pendingTransitionPrograms, [](const auto &entry) {
    return coverageOrderKey(entry.program.bin);
  });
  for (PendingTransitionProgram &pending : pendingTransitionPrograms) {
    if (schema.transitionAlternatives.size() > UINT32_MAX ||
        pending.alternatives.size() >
            UINT32_MAX - schema.transitionAlternatives.size()) {
      module.emitError("transition alternative inventory exceeds the v1 "
                       "limits");
      signalPassFailure();
      return;
    }
    pending.program.firstAlternative = schema.transitionAlternatives.size();
    pending.program.alternativeCount = pending.alternatives.size();
    for (PendingTransitionAlternative &alternative : pending.alternatives) {
      if (schema.transitionSteps.size() > UINT32_MAX ||
          alternative.steps.size() >
              UINT32_MAX - schema.transitionSteps.size()) {
        module.emitError("transition step inventory exceeds the v1 limits");
        signalPassFailure();
        return;
      }
      alternative.alternative.firstStep = schema.transitionSteps.size();
      alternative.alternative.stepCount = alternative.steps.size();
      schema.transitionAlternatives.push_back(alternative.alternative);
      llvm::append_range(schema.transitionSteps, alternative.steps);
    }
    schema.transitionPrograms.push_back(pending.program);
  }
}

} // namespace talos
