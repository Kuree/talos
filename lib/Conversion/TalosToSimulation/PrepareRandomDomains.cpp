//===- PrepareRandomDomains.cpp - Finite random domains -------------------===//
//
// The finite value domains of rand and randc properties, bounded random sizes,
// and the fields of random structures, as the randomize() contracts record
// them.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareRandomIteration.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

static APInt widthMask(uint64_t width) {
  return width ? APInt::getAllOnes(static_cast<unsigned>(width)) : APInt(1, 0);
}

} // namespace

Operation *DesignPreparation::getRandomStructureField(Type type,
                                                      unsigned ordinal) {
  if (!indexedRandomStructureFields) {
    // Index declarations once, lazily: scalar and array-only designs do not
    // need field references for reconstructed qualified structure actuals.
    semanticRoot->walk([&](semantic::SVFieldSymbolOp field) {
      auto owner =
          dyn_cast<semantic::SVUnpackedStructTypeOp>(field->getParentOp());
      auto index = field->getAttrOfType<IntegerAttr>("field_index");
      if (owner && index && !index.getValue().isNegative() &&
          index.getValue().getActiveBits() <= 32)
        randomStructureFields.try_emplace(
            std::make_pair(owner.getSemanticType(),
                           static_cast<unsigned>(index.getInt())),
            field);
    });
    indexedRandomStructureFields = true;
  }
  return randomStructureFields.lookup({type, ordinal});
}

// A random property's finite domains, or null when every value is allowed.
ArrayAttr DesignPreparation::randomDomains(ArrayRef<RandomSubdomain> domains) {
  if (domains.empty())
    return {};
  SmallVector<Attribute> result;
  for (const RandomSubdomain &domain : domains) {
    unsigned patternWidth = std::max<uint64_t>(64, domain.width);
    Type patternType = builder.getIntegerType(patternWidth);
    SmallVector<Attribute> patterns;
    for (const RandomDomainPattern &pattern : domain.patterns)
      patterns.push_back(sim::RandomPatternAttr::get(
          context,
          builder.getIntegerAttr(patternType,
                                 pattern.mask.zextOrTrunc(patternWidth)),
          builder.getIntegerAttr(patternType,
                                 pattern.value.zextOrTrunc(patternWidth))));
    result.push_back(sim::RandomDomainAttr::get(
        context, domain.offset, domain.width, builder.getArrayAttr(patterns)));
  }
  return builder.getArrayAttr(result);
}

auto DesignPreparation::buildWholeDomain(Type type, Location location)
    -> FailureOr<SmallVector<RandomDomainPattern>> {
  std::optional<uint64_t> width = getSemanticBitstreamWidth(type);
  if (!width || *width == 0 || *width > UINT32_MAX)
    return failure();
  if (auto enumeration = dyn_cast<semantic::EnumType>(type)) {
    if (ambiguousFrozenEnumDomains.contains(enumeration)) {
      emitError(location)
          << "random enum domain has conflicting source type identities";
      return failure();
    }
    auto found = enumValues.find(enumeration);
    if (found == enumValues.end()) {
      auto declaration = enumDeclarations.find(enumeration);
      auto frozen = frozenEnumDomains.find(enumeration);
      if ((declaration == enumDeclarations.end() &&
           frozen == frozenEnumDomains.end()) ||
          *width == 0) {
        emitError(location)
            << "random enum domain has no declaration inventory";
        return failure();
      }
      SmallVector<APInt> values;
      SmallVector<std::pair<Attribute, Location>> enumerators;
      if (frozen != frozenEnumDomains.end()) {
        for (Attribute value : frozen->second)
          enumerators.emplace_back(value, location);
      } else {
        for (Operation *child : getChildren(declaration->second)) {
          if (isa<semantic::SVEnumValueSymbolOp>(child))
            enumerators.emplace_back(child->getAttr("constant_value"),
                                     getSemanticLocation(child));
        }
      }
      for (auto [attribute, valueLocation] : enumerators) {
        auto spelling = dyn_cast_or_null<StringAttr>(attribute);
        FailureOr<ParsedConstant> parsed =
            spelling
                ? parseSVInteger(spelling.getValue(), *width, valueLocation)
                : FailureOr<ParsedConstant>(failure());
        if (failed(parsed) || !parsed->unknown.isZero()) {
          emitError(valueLocation)
              << "random enum values must be fixed two-state constants";
          return failure();
        }
        APInt bits = parsed->value;
        if (!llvm::is_contained(values, bits))
          values.push_back(bits);
      }
      if (values.empty()) {
        emitError(location) << "random enum domain has no values";
        return failure();
      }
      llvm::sort(values,
                 [](const APInt &a, const APInt &b) { return a.ult(b); });
      found = enumValues.try_emplace(enumeration, std::move(values)).first;
    }
    SmallVector<RandomDomainPattern> patterns;
    APInt mask = widthMask(*width);
    for (const APInt &value : found->second)
      patterns.push_back({mask, value});
    return patterns;
  }
  auto combine = [&](SmallVector<RandomDomainPattern> &result,
                     ArrayRef<RandomDomainPattern> nested,
                     uint64_t offset) -> LogicalResult {
    if (nested.size() != 0 &&
        result.size() > maxRandomDomainPatterns / nested.size()) {
      emitError(location) << "random finite-domain expansion exceeds "
                          << maxRandomDomainPatterns << " patterns";
      return failure();
    }
    SmallVector<RandomDomainPattern> combined;
    combined.reserve(result.size() * nested.size());
    for (const RandomDomainPattern &outer : result)
      for (const RandomDomainPattern &inner : nested)
        combined.push_back(
            {outer.mask | (inner.mask.zextOrTrunc(*width).shl(offset)),
             outer.value | (inner.value.zextOrTrunc(*width).shl(offset))});
    result = std::move(combined);
    return success();
  };
  auto arrayDomain =
      [&](Type elementType,
          uint64_t count) -> FailureOr<SmallVector<RandomDomainPattern>> {
    std::optional<uint64_t> elementWidth =
        getSemanticBitstreamWidth(elementType);
    FailureOr<SmallVector<RandomDomainPattern>> element =
        buildWholeDomain(elementType, location);
    if (!elementWidth || *elementWidth == 0 || failed(element))
      return failure();
    SmallVector<RandomDomainPattern> result{
        {APInt(*width, 0), APInt(*width, 0)}};
    for (uint64_t index = 0; index != count; ++index)
      if (failed(combine(result, *element, index * *elementWidth)))
        return failure();
    return result;
  };
  if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
    std::optional<uint64_t> elementWidth =
        getSemanticBitstreamWidth(array.getElementType());
    if (!elementWidth || *elementWidth == 0 || *width % *elementWidth != 0)
      return failure();
    return arrayDomain(array.getElementType(), *width / *elementWidth);
  }
  if (auto array = dyn_cast<semantic::PackedArrayType>(type))
    return arrayDomain(array.getElementType(), array.getSize());
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
    if (!aggregate.getIsPacked())
      return failure();
    // IEEE 1800-2023 18.4 treats packed structs and untagged unions as
    // integral variables. In particular, an enum member does not restrict
    // their random domain to its enumerators. Only a standalone enum (or
    // an array of enums) has that finite semantic domain.
    if (!aggregate.getIsTagged())
      return SmallVector<RandomDomainPattern>{
          {APInt(*width, 0), APInt(*width, 0)}};
    if (aggregate.getIsUnion()) {
      uint64_t tagBits = aggregate.getTagBits();
      if (tagBits == 0 || tagBits > *width)
        return failure();
      uint64_t payloadWidth = *width - tagBits;
      SmallVector<RandomDomainPattern> result;
      for (Attribute fieldAttr : aggregate.getFields()) {
        auto field = dyn_cast<DictionaryAttr>(fieldAttr);
        auto typeAttr = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
        auto ordinal =
            field ? field.getAs<IntegerAttr>("ordinal") : IntegerAttr{};
        if (!typeAttr || !ordinal || ordinal.getValue().isNegative() ||
            ordinal.getValue().getActiveBits() > 64)
          return failure();
        uint64_t fieldOrdinal = ordinal.getValue().getZExtValue();
        if (APInt(64, fieldOrdinal).getActiveBits() > tagBits)
          return failure();
        Type fieldType = typeAttr.getValue();
        uint64_t fieldWidth = 0;
        SmallVector<RandomDomainPattern> fieldPatterns{
            {APInt(*width, 0), APInt(*width, 0)}};
        if (!isa<semantic::VoidType>(fieldType)) {
          std::optional<uint64_t> packedWidth =
              getSemanticBitstreamWidth(fieldType);
          FailureOr<SmallVector<RandomDomainPattern>> nested =
              buildWholeDomain(fieldType, location);
          if (!packedWidth || *packedWidth > payloadWidth || failed(nested))
            return failure();
          fieldWidth = *packedWidth;
          fieldPatterns = std::move(*nested);
        }
        APInt paddingMask = widthMask(payloadWidth).zextOrTrunc(*width) &
                            ~widthMask(fieldWidth).zextOrTrunc(*width);
        APInt tagMask =
            widthMask(tagBits).zextOrTrunc(*width).shl(payloadWidth);
        APInt tagValue = APInt(*width, fieldOrdinal).shl(payloadWidth);
        for (const RandomDomainPattern &pattern : fieldPatterns) {
          result.push_back(
              {pattern.mask.zextOrTrunc(*width) | paddingMask | tagMask,
               pattern.value.zextOrTrunc(*width) | tagValue});
          if (result.size() > maxRandomDomainPatterns) {
            emitError(location) << "random finite-domain expansion exceeds "
                                << maxRandomDomainPatterns << " patterns";
            return failure();
          }
        }
      }
      return result;
    }
    return SmallVector<RandomDomainPattern>{
        {APInt(*width, 0), APInt(*width, 0)}};
  }
  return SmallVector<RandomDomainPattern>{{APInt(*width, 0), APInt(*width, 0)}};
}

LogicalResult DesignPreparation::collectRandomSubdomains(
    Type type, uint64_t baseOffset, SmallVectorImpl<RandomSubdomain> &result,
    Location location) {
  std::optional<uint64_t> width = getSemanticBitstreamWidth(type);
  if (!width || *width == 0 || *width > UINT32_MAX ||
      baseOffset > UINT32_MAX - *width)
    return failure();
  if (isa<semantic::EnumType>(type)) {
    FailureOr<SmallVector<RandomDomainPattern>> patterns =
        buildWholeDomain(type, location);
    if (failed(patterns))
      return failure();
    result.push_back({baseOffset, *width, std::move(*patterns)});
    return success();
  }
  if (isa<semantic::RangedPackedArrayType, semantic::RangedUnpackedArrayType>(
          type)) {
    Type elementType =
        isa<semantic::RangedPackedArrayType>(type)
            ? cast<semantic::RangedPackedArrayType>(type).getElementType()
            : cast<semantic::RangedUnpackedArrayType>(type).getElementType();
    std::optional<uint64_t> elementWidth =
        getSemanticBitstreamWidth(elementType);
    if (!elementWidth || *elementWidth == 0 || *width % *elementWidth != 0)
      return failure();
    for (uint64_t index = 0; index != *width / *elementWidth; ++index)
      if (failed(collectRandomSubdomains(elementType,
                                         baseOffset + index * *elementWidth,
                                         result, location)))
        return failure();
    return success();
  }
  if (isa<semantic::PackedArrayType, semantic::UnpackedArrayType>(type)) {
    Type elementType =
        isa<semantic::PackedArrayType>(type)
            ? cast<semantic::PackedArrayType>(type).getElementType()
            : cast<semantic::UnpackedArrayType>(type).getElementType();
    uint64_t count = isa<semantic::PackedArrayType>(type)
                         ? cast<semantic::PackedArrayType>(type).getSize()
                         : cast<semantic::UnpackedArrayType>(type).getSize();
    std::optional<uint64_t> elementWidth =
        getSemanticBitstreamWidth(elementType);
    if (!elementWidth || *elementWidth == 0)
      return failure();
    for (uint64_t index = 0; index != count; ++index)
      if (failed(collectRandomSubdomains(elementType,
                                         baseOffset + index * *elementWidth,
                                         result, location)))
        return failure();
    return success();
  }
  if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
    if (!aggregate.getIsPacked())
      return failure();
    if (aggregate.getIsUnion() && aggregate.getIsTagged()) {
      FailureOr<SmallVector<RandomDomainPattern>> patterns =
          buildWholeDomain(type, location);
      if (failed(patterns))
        return failure();
      result.push_back({baseOffset, *width, std::move(*patterns)});
      return success();
    }
    // A packed aggregate's full bit representation is a legal rand/randc
    // value, including unnamed encodings of any nested enum members.
    return success();
  }
  return success();
}

std::optional<APSInt> DesignPreparation::getBoundedRandomSize(
    ArrayRef<Operation *> activeRoots,
    llvm::function_ref<bool(Operation *)> isSizeOperand,
    llvm::function_ref<std::optional<StringRef>(Operation *)>
        referencedConstant) {
  auto evaluateConstant = [&](Operation *expression) {
    return evaluateRandomConstantOperand(expression, referencedConstant);
  };
  // Refine named integral leaves with always-active constant bounds, then
  // propagate their intervals through typed header arithmetic. Every
  // intermediate must preserve its mathematical interval; possible wrap
  // uses the whole result type instead of an unsound small shadow.
  auto variableBounds =
      [&](Operation *reference) -> std::optional<RandomIntegralBounds> {
    auto variable =
        reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto type = reference->getAttrOfType<TypeAttr>("semantic_type");
    std::optional<uint64_t> width =
        type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
    if (!variable || !width || *width == 0 || *width > 64)
      return std::nullopt;
    bool isSigned = isSignedSemanticType(type.getValue());
    RandomIntegralBounds bounds{
        APSInt(isSigned
                   ? APInt::getSignedMinValue(*width).sext(randomConstantWidth)
                   : APInt(randomConstantWidth, 0),
               false),
        APSInt(isSigned
                   ? APInt::getSignedMaxValue(*width).sext(randomConstantWidth)
                   : APInt::getMaxValue(*width).zext(randomConstantWidth),
               false)};
    auto isVariable = [&](Operation *candidate) {
      candidate = peelValuePreservingConversions(candidate);
      auto referenced =
          isa<semantic::SVNamedValueExpressionOp>(candidate)
              ? candidate->getAttrOfType<SymbolRefAttr>("referenced_symbol")
              : SymbolRefAttr{};
      return referenced &&
             referenced.getLeafReference() == variable.getLeafReference();
    };
    for (Operation *root : activeRoots) {
      if (auto upper = getRandomUpperBound(root, isVariable, evaluateConstant);
          upper && *upper < bounds.upper)
        bounds.upper = *upper;
      if (auto lower = getRandomLowerBound(root, isVariable, evaluateConstant);
          lower && *lower > bounds.lower)
        bounds.lower = *lower;
    }
    return bounds.lower <= bounds.upper
               ? std::optional<RandomIntegralBounds>(bounds)
               : std::nullopt;
  };
  auto upperBound = [&](Operation *operand) -> std::optional<APSInt> {
    auto bounds = evaluateRandomOperandBounds(operand, variableBounds,
                                              referencedConstant);
    return bounds ? std::optional<APSInt>(bounds->upper) : std::nullopt;
  };
  std::optional<APSInt> bound;
  for (Operation *root : activeRoots)
    if (std::optional<APSInt> rootBound =
            getRandomUpperBound(root, isSizeOperand, upperBound);
        rootBound && (!bound || *rootBound < *bound))
      bound = rootBound;
  return bound;
}

} // namespace talos::simlowering
