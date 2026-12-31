//===- LowerUnitArrayQuerySystemCalls.cpp - Lower array inquiries --------===//

#include "LowerUnit.h"

#include "talos/Dialect/ForeachLoopMetadata.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

#include "llvm/ADT/StringSwitch.h"

#include <algorithm>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

enum class ArrayQueryKind {
  Dimensions,
  UnpackedDimensions,
  Left,
  Right,
  Low,
  High,
  Increment,
  Size,
};

} // namespace

FailureOr<SmallVector<SemanticDimension>>
getArrayQueryDimensions(semantic::SVCallExpressionOp op, Type type) {
  SmallVector<SemanticDimension> dimensions = getSemanticDimensions(type);
  if (ArrayAttr frozen =
          op->getAttrOfType<ArrayAttr>(arrayQueryDimensionsAttrName)) {
    dimensions.clear();
    dimensions.reserve(frozen.size());
    for (Attribute attribute : frozen) {
      auto descriptor = dyn_cast<DictionaryAttr>(attribute);
      auto kindName =
          descriptor ? descriptor.getAs<StringAttr>("kind") : StringAttr{};
      auto unpacked =
          descriptor ? descriptor.getAs<BoolAttr>("unpacked") : BoolAttr{};
      std::optional<SemanticDimensionKind> kind =
          kindName ? llvm::StringSwitch<std::optional<SemanticDimensionKind>>(
                         kindName.getValue())
                         .Case("fixed", SemanticDimensionKind::Fixed)
                         .Case("string", SemanticDimensionKind::String)
                         .Case("dynamic", SemanticDimensionKind::DynamicArray)
                         .Case("queue", SemanticDimensionKind::Queue)
                         .Case("associative",
                               SemanticDimensionKind::AssociativeArray)
                         .Case("open", SemanticDimensionKind::OpenArray)
                         .Default(std::nullopt)
                   : std::nullopt;
      if (!descriptor || !kind || !unpacked) {
        op.emitOpError("has malformed typedef-expanded array-query "
                       "dimension metadata");
        return failure();
      }

      SemanticDimension dimension;
      dimension.kind = *kind;
      dimension.unpacked = unpacked.getValue();
      if (*kind == SemanticDimensionKind::Fixed) {
        auto left = descriptor.getAs<IntegerAttr>("left");
        auto right = descriptor.getAs<IntegerAttr>("right");
        if (!left || !right || !left.getValue().isSignedIntN(64) ||
            !right.getValue().isSignedIntN(64)) {
          op.emitOpError("has malformed fixed typedef-expanded array-query "
                         "dimension metadata");
          return failure();
        }
        dimension.left = left.getInt();
        dimension.right = right.getInt();
      }
      if (*kind == SemanticDimensionKind::AssociativeArray) {
        auto indexType = descriptor.getAs<TypeAttr>("index_type");
        if (!indexType) {
          op.emitOpError("has associative typedef-expanded array-query "
                         "dimension metadata without an index type");
          return failure();
        }
        dimension.indexType = indexType.getValue();
      }
      dimensions.push_back(dimension);
    }
  }
  // A scalar bit, logic or reg is equivalent to a simple bit vector of one bit
  // and so has one dimension (6.22.2, 20.7).
  if (dimensions.empty() && getSemanticPackedWidth(type) == 1u)
    dimensions.push_back(
        {SemanticDimensionKind::Fixed, /*unpacked=*/false, 0, 0, {}});
  return dimensions;
}

std::optional<APInt> evaluateFixedArrayQuery(StringRef name,
                                             const SemanticDimension &dimension) {
  if (!dimension.isFixed())
    return std::nullopt;
  int64_t left = dimension.left, right = dimension.right;
  if (name == "$size") {
    uint64_t distance = left >= right ? static_cast<uint64_t>(left) - right
                                      : static_cast<uint64_t>(right) - left;
    if (distance == std::numeric_limits<uint64_t>::max())
      return std::nullopt;
    return APInt(64, distance + 1).trunc(32);
  }
  auto value = llvm::StringSwitch<std::optional<int64_t>>(name)
                   .Case("$left", left)
                   .Case("$right", right)
                   .Case("$low", std::min(left, right))
                   .Case("$high", std::max(left, right))
                   .Case("$increment", left >= right ? 1 : -1)
                   .Default(std::nullopt);
  if (!value)
    return std::nullopt;
  return APInt(64, static_cast<uint64_t>(*value), /*isSigned=*/true).trunc(32);
}

static std::optional<APInt> evaluateConstantSizeQuery(Operation *op) {
  auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(op);
  if (!call || !call.getIsSystemCall() || call.getIsBuiltinMethod())
    return std::nullopt;
  StringRef name = call.getCalleeName();
  SmallVector<Operation *> args = getChildren(call);
  if (name == "$bits") {
    if (args.size() == 1)
      if (auto type = args.front()->getAttrOfType<TypeAttr>("semantic_type"))
        if (std::optional<uint64_t> width =
                getSemanticBitstreamWidth(type.getValue()))
          return APInt(32, *width);
    return std::nullopt;
  }
  bool isDimCount = name == "$dimensions" || name == "$unpacked_dimensions";
  bool isRangeQuery =
      !isDimCount &&
      llvm::StringSwitch<bool>(name)
          .Cases({"$size", "$left", "$right", "$low", "$high", "$increment"},
                 true)
          .Default(false);
  if (!isDimCount && !isRangeQuery)
    return std::nullopt;
  if (args.empty() || args.size() > (isDimCount ? 1u : 2u))
    return std::nullopt;
  auto type = args.front()->getAttrOfType<TypeAttr>("semantic_type");
  if (!type)
    return std::nullopt;
  FailureOr<SmallVector<SemanticDimension>> dimensions =
      getArrayQueryDimensions(call, type.getValue());
  if (failed(dimensions))
    return std::nullopt;
  if (isDimCount) {
    uint64_t count = dimensions->size();
    if (name == "$unpacked_dimensions") {
      count = 0;
      for (const SemanticDimension &dimension : *dimensions) {
        if (!dimension.unpacked)
          break;
        ++count;
      }
    }
    return APInt(32, count);
  }
  size_t index = 0;
  if (args.size() == 2) {
    std::optional<StringRef> spelling = getConstantSpelling(args[1]);
    if (!spelling)
      return std::nullopt;
    FailureOr<std::optional<APInt>> parsed =
        parseConstantIndex(args[1], *spelling, getSemanticLocation(args[1]));
    if (failed(parsed) || !*parsed || !(*parsed)->isSignedIntN(64))
      return std::nullopt;
    int64_t dim = (*parsed)->getSExtValue();
    if (dim < 1 || static_cast<uint64_t>(dim) > dimensions->size())
      return std::nullopt;
    index = static_cast<size_t>(dim - 1);
  }
  if (index >= dimensions->size())
    return std::nullopt;
  return evaluateFixedArrayQuery(name, (*dimensions)[index]);
}

bool isConstantSizeQueryCall(Operation *op) {
  auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(op);
  if (!call || !call.getIsSystemCall() || call.getIsBuiltinMethod())
    return false;
  StringRef name = call.getCalleeName();
  if (name != "$bits" &&
      !llvm::StringSwitch<bool>(name)
           .Cases({"$size", "$left", "$right", "$low", "$high", "$increment",
                   "$dimensions", "$unpacked_dimensions"},
                  true)
           .Default(false))
    return false;
  return getConstantSpelling(call).has_value() ||
         evaluateConstantSizeQuery(call).has_value();
}

FailureOr<Value>
UnitLowering::lowerArrayQuerySystemCall(semantic::SVCallExpressionOp op) {
  if (getConstantSpelling(op))
    return lowerLiteral(op);
  Location location = getSemanticLocation(op);
  if (std::optional<APInt> constantValue = evaluateConstantSizeQuery(op)) {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI32Type(),
        builder.getIntegerAttr(builder.getI32Type(), *constantValue));
    return convert(result, *type, true, location);
  }
  SmallVector<Operation *> children = getChildren(op);
  StringRef name = op.getCalleeName();
  std::optional<ArrayQueryKind> query =
      llvm::StringSwitch<std::optional<ArrayQueryKind>>(name)
          .Case("$dimensions", ArrayQueryKind::Dimensions)
          .Case("$unpacked_dimensions", ArrayQueryKind::UnpackedDimensions)
          .Case("$left", ArrayQueryKind::Left)
          .Case("$right", ArrayQueryKind::Right)
          .Case("$low", ArrayQueryKind::Low)
          .Case("$high", ArrayQueryKind::High)
          .Case("$increment", ArrayQueryKind::Increment)
          .Case("$size", ArrayQueryKind::Size)
          .Default(std::nullopt);
  auto i32 = builder.getI32Type();

  auto convertResult = [&](Value value) -> FailureOr<Value> {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    return convert(value, *type, true, location);
  };

  bool isDimensionCount = query == ArrayQueryKind::Dimensions ||
                          query == ArrayQueryKind::UnpackedDimensions;
  bool isRangeQuery = query && !isDimensionCount;
  if (isDimensionCount || isRangeQuery) {
    size_t maximumArguments = isDimensionCount ? 1 : 2;
    if (children.empty() || children.size() > maximumArguments) {
      emitError(location) << name << " requires "
                          << (isDimensionCount ? "exactly one argument"
                                               : "one or two arguments");
      return failure();
    }
    auto semanticType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType) {
      emitError(getSemanticLocation(children.front()))
          << name << " argument has no elaborated semantic type";
      return failure();
    }

    FailureOr<SmallVector<SemanticDimension>> queried =
        getArrayQueryDimensions(op, semanticType.getValue());
    if (failed(queried))
      return failure();
    SmallVector<SemanticDimension> dimensions = std::move(*queried);
    if (isDimensionCount) {
      uint64_t count = dimensions.size();
      if (query == ArrayQueryKind::UnpackedDimensions) {
        count = 0;
        for (const SemanticDimension &dimension : dimensions) {
          if (!dimension.unpacked)
            break;
          ++count;
        }
      }
      // Dimension inquiry functions are unevaluated and always return a
      // signed 32-bit integer. Match the specified modulo-2^32 conversion.
      Value result = arith::ConstantOp::create(
          builder, location, i32,
          builder.getIntegerAttr(i32, APInt(32, count)));
      return convertResult(result);
    }

    if (dimensions.empty()) {
      emitError(getSemanticLocation(children.front()))
          << name << " argument has no queryable dimension";
      return failure();
    }

    SmallVector<Value> values;
    ArrayRef<SemanticDimension> queriedDimensions = dimensions;
    if (children.size() == 1)
      queriedDimensions = queriedDimensions.take_front(1);
    values.reserve(queriedDimensions.size());
    for (auto [dimensionIndex, dimension] :
         llvm::enumerate(queriedDimensions)) {
      if (dimension.kind == SemanticDimensionKind::AssociativeArray &&
          dimensionIndex == 0) {
        FailureOr<Type> normalizedIndex =
            normalizeSemanticType(dimension.indexType, location, function);
        if (failed(normalizedIndex))
          return failure();
        if (isa<sim::StringType>(*normalizedIndex)) {
          emitError(getSemanticLocation(children.front()))
              << name << " is not defined for string-key associative arrays";
          return failure();
        }
        FailureOr<Value> container = lowerExpression(children.front());
        if (failed(container) ||
            !isa<sim::AssocArrayType>((*container).getType())) {
          emitError(getSemanticLocation(children.front()))
              << name << " requires an associative-array value";
          return failure();
        }
        auto associative = cast<sim::AssocArrayType>((*container).getType());
        // IEEE 1800-2023 20.7 (lrm-2023.txt:41455-41457, 41517-41526):
        // the associative dimension participates in the same dimension
        // selection as fixed and sequential dimensions.
        if (query == ArrayQueryKind::Size) {
          values.push_back(sim::SimContainerSizeOp::create(
              builder, location, builder.getI64Type(), *container));
          continue;
        }
        if (query == ArrayQueryKind::Left || query == ArrayQueryKind::Right ||
            query == ArrayQueryKind::Increment) {
          APInt bound(32, 0);
          if (query == ArrayQueryKind::Right) {
            auto width = sim::getPackedWidth(associative.getKeyType());
            if (!width) {
              emitError(location) << name << " requires an integral key type";
              return failure();
            }
            bound = (associative.getSignedKey()
                         ? APInt::getSignedMaxValue(*width)
                         : APInt::getMaxValue(*width))
                        .zextOrTrunc(32);
          } else if (query == ArrayQueryKind::Increment) {
            bound = APInt::getAllOnes(32);
          }
          values.push_back(arith::ConstantOp::create(
              builder, location, i32, builder.getIntegerAttr(i32, bound)));
          continue;
        }

        Value defaultKey =
            createDefaultValue(builder, location, associative.getKeyType());
        bool first = query == ArrayQueryKind::Low;
        FailureOr<std::pair<Value, Value>> traversed = traverseAssoc(
            *container, defaultKey, first ? 1 : -1, true, location);
        if (failed(traversed))
          return failure();
        FailureOr<Type> queryType = getNormalizedSemanticType(op);
        if (failed(queryType))
          return failure();
        FailureOr<Value> key =
            convert(traversed->first, *queryType, associative.getSignedKey(),
                    location, true);
        if (failed(key))
          return failure();
        Value empty;
        if (auto logic = dyn_cast<sim::LogicType>(*queryType)) {
          Type plane = builder.getIntegerType(logic.getWidth());
          empty = sim::SimLogicConstantOp::create(
              builder, location, logic,
              builder.getIntegerAttr(plane, APInt(logic.getWidth(), 0)),
              builder.getIntegerAttr(plane,
                                     APInt::getAllOnes(logic.getWidth())));
        } else {
          empty = createDefaultValue(builder, location, *queryType);
        }
        values.push_back(arith::SelectOp::create(
            builder, location, traversed->second, *key, empty));
        continue;
      }
      if ((dimension.kind == SemanticDimensionKind::DynamicArray ||
           dimension.kind == SemanticDimensionKind::Queue ||
           dimension.kind == SemanticDimensionKind::String) &&
          dimensionIndex == 0) {
        FailureOr<Value> object = lowerExpression(children.front());
        if (failed(object))
          return failure();
        Value runtimeSize;
        if (dimension.kind == SemanticDimensionKind::String) {
          if (!isa<sim::StringType>((*object).getType())) {
            emitError(getSemanticLocation(children.front()))
                << name << " requires a string value";
            return failure();
          }
          runtimeSize = sim::SimStringLengthOp::create(
              builder, location, builder.getI64Type(), *object);
        } else {
          if (!isa<sim::DynamicArrayType, sim::QueueType>(
                  (*object).getType())) {
            emitError(getSemanticLocation(children.front()))
                << name << " requires a sequential container value";
            return failure();
          }
          runtimeSize = sim::SimContainerSizeOp::create(
              builder, location, builder.getI64Type(), *object);
        }
        Value queried;
        if (query == ArrayQueryKind::Left || query == ArrayQueryKind::Low)
          queried = arith::ConstantOp::create(builder, location, i32,
                                              builder.getI32IntegerAttr(0));
        else if (query == ArrayQueryKind::Increment)
          queried = arith::ConstantOp::create(builder, location, i32,
                                              builder.getI32IntegerAttr(-1));
        else {
          if (query != ArrayQueryKind::Size) {
            Value one = arith::ConstantOp::create(builder, location,
                                                  builder.getI64Type(),
                                                  builder.getI64IntegerAttr(1));
            runtimeSize =
                arith::SubIOp::create(builder, location, runtimeSize, one);
          }
          queried =
              arith::TruncIOp::create(builder, location, i32, runtimeSize);
        }
        values.push_back(queried);
        continue;
      }
      std::optional<APInt> value = evaluateFixedArrayQuery(name, dimension);
      if (!value) {
        emitError(getSemanticLocation(children.front()))
            << name
            << " requires the runtime value of a dynamically sized object";
        return failure();
      }
      values.push_back(arith::ConstantOp::create(
          builder, location, i32, builder.getIntegerAttr(i32, *value)));
    }

    if (children.size() == 1) {
      return convertResult(values.front());
    }

    // The dimension selector is evaluated exactly once. Case equality against
    // each valid one-based index preserves X/Z: an unknown, non-positive, or
    // out-of-range selector falls through to the all-X result.
    FailureOr<Value> index = lowerExpression(children[1]);
    if (failed(index))
      return failure();
    FailureOr<Value> logicIndex =
        toLogic(*index, getSemanticLocation(children[1]));
    if (failed(logicIndex))
      return failure();
    auto indexType = cast<sim::LogicType>((*logicIndex).getType());
    unsigned indexWidth = indexType.getWidth();
    bool indexSigned = isSignedNode(children[1]);
    auto canRepresentPositive = [&](uint64_t value) {
      if (!indexWidth)
        return false;
      if (!indexSigned)
        return indexWidth >= 64 || value < (uint64_t(1) << indexWidth);
      if (indexWidth > 64)
        return true;
      if (indexWidth == 64)
        return value <=
               static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
      if (indexWidth == 1)
        return false;
      return value <= (uint64_t(1) << (indexWidth - 1)) - 1;
    };

    auto resultType = sim::LogicType::get(function.getContext(), 32);
    auto createLogicConstant = [&](sim::LogicType type, const APInt &value,
                                   const APInt &unknown) -> Value {
      auto planeType = builder.getIntegerType(type.getWidth());
      return sim::SimLogicConstantOp::create(
                 builder, location, type,
                 builder.getIntegerAttr(planeType, value),
                 builder.getIntegerAttr(planeType, unknown))
          .getResult();
    };
    Value result =
        createLogicConstant(resultType, APInt(32, 0), APInt::getAllOnes(32));
    for (auto [zeroBased, value] : llvm::enumerate(values)) {
      uint64_t oneBased = zeroBased + 1;
      if (!canRepresentPositive(oneBased))
        continue;
      Value expected = createLogicConstant(
          indexType, APInt(indexWidth, oneBased), APInt(indexWidth, 0));
      Value matches = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
          *logicIndex, expected);
      FailureOr<Value> queryResult = convert(value, resultType, true, location);
      if (failed(queryResult))
        return failure();
      result = arith::SelectOp::create(builder, location, matches, *queryResult,
                                       result);
    }
    return convertResult(result);
  }

  op.emitOpError("is not a supported array-query system call");
  return failure();
}

} // namespace talos::simlowering
