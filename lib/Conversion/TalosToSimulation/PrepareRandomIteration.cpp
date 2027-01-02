//===- PrepareRandomIteration.cpp - Frozen iterative constraints ----------===//

#include "PrepareRandomIteration.h"
#include "Detail.h"
#include "talos/Dialect/ForeachLoopMetadata.h"

#include "mlir/IR/IRMapping.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <string>

using namespace mlir;

namespace talos::simlowering {

/// Static foreach instances expanded into one randomize plan.
static constexpr uint64_t maxStaticForeachInstances =
    maxRandomContainerShadowElements;

LogicalResult
expandStaticRandomForeachConstraints(MutableArrayRef<Operation *> roots,
                                     Builder &builder) {
  struct Dimension {
    StringAttr symbol;
    int64_t left;
    int64_t right;
  };
  for (Operation *&root : roots) {
    WalkResult result = root->walk<
        WalkOrder::PostOrder>([&](semantic::SVForeachConstraintOp loop) {
      if (foreach_metadata::hasRuntimeDimension(loop.getLoopDimensions()))
        return WalkResult::advance();
      SmallVector<Operation *> children = getChildren(loop);
      if (children.size() != 2) {
        emitError(getSemanticLocation(loop))
            << "foreach constraint requires an array expression and body";
        return WalkResult::interrupt();
      }
      SmallVector<Dimension> dimensions;
      uint64_t count = 1;
      for (Attribute attribute : loop.getLoopDimensions()) {
        auto metadata = dyn_cast<DictionaryAttr>(attribute);
        auto iterator =
            metadata ? metadata.getAs<BoolAttr>(foreach_metadata::hasIterator)
                     : BoolAttr{};
        if (!iterator) {
          emitError(getSemanticLocation(loop))
              << "static foreach constraint metadata is malformed";
          return WalkResult::interrupt();
        }
        if (!iterator.getValue())
          continue;
        auto symbol =
            metadata.getAs<SymbolRefAttr>(foreach_metadata::iteratorSymbol);
        auto left = metadata.getAs<IntegerAttr>(foreach_metadata::left);
        auto right = metadata.getAs<IntegerAttr>(foreach_metadata::right);
        if (!symbol || !left || !right) {
          emitError(getSemanticLocation(loop))
              << "static foreach constraint requires iterator and range "
                 "metadata";
          return WalkResult::interrupt();
        }
        APInt distance = left.getValue().sext(65) - right.getValue().sext(65);
        if (distance.isNegative())
          distance = -distance;
        ++distance;
        if (distance.getActiveBits() > 32 ||
            distance.getZExtValue() > UINT32_MAX / count) {
          emitError(getSemanticLocation(loop))
              << "static foreach constraint exceeds the solver's 32-bit "
                 "instruction inventory";
          return WalkResult::interrupt();
        }
        count *= distance.getZExtValue();
        dimensions.push_back(
            {symbol.getLeafReference(), left.getInt(), right.getInt()});
      }
      // As for procedural foreach, omitting every iterator creates no body
      // instances. An empty conjunction is true.
      if (dimensions.empty())
        count = 0;
      // Each instance becomes part of the exact sampling plan, whose
      // construction and runtime counting grow faster than linearly in the
      // number of instances. Diagnose larger expansions instead of exhausting
      // compile or run time.
      if (count > maxStaticForeachInstances) {
        emitError(getSemanticLocation(loop))
            << "static foreach constraint expands to " << count
            << " instances; exact sampling plans support at most "
            << maxStaticForeachInstances;
        return WalkResult::interrupt();
      }

      NamedAttrList attributes(loop->getAttrs());
      attributes.erase("loop_dimensions");
      attributes.set("item_count", builder.getI64IntegerAttr(count));
      OperationState state(loop.getLoc(),
                           semantic::SVConstraintListOp::getOperationName());
      state.addAttributes(attributes);
      state.addRegion()->push_back(new Block());
      OpBuilder insertion(loop);
      Operation *expanded = insertion.create(state);
      Block &body = expanded->getRegion(0).front();
      llvm::DenseMap<StringAttr, int64_t> indices;
      std::function<void(unsigned)> emitDimension = [&](unsigned dimension) {
        if (dimension == dimensions.size()) {
          Operation *cloned = children.back()->clone();
          body.push_back(cloned);
          cloned->walk<WalkOrder::PostOrder>([&](Operation *expression) {
            if (!isa<semantic::SVNamedValueExpressionOp,
                     semantic::SVHierarchicalValueExpressionOp>(expression))
              return;
            auto symbol =
                expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            if (!symbol)
              return;
            auto index = indices.find(symbol.getLeafReference());
            if (index == indices.end())
              return;
            NamedAttrList literalAttributes(expression->getAttrs());
            literalAttributes.erase("referenced_symbol");
            literalAttributes.erase("referenced_path");
            literalAttributes.set(
                "constant_value",
                builder.getStringAttr(std::to_string(index->second)));
            OperationState literalState(
                expression->getLoc(),
                semantic::SVIntegerLiteralOp::getOperationName());
            literalState.addAttributes(literalAttributes);
            literalState.addRegion()->push_back(new Block());
            OpBuilder literalBuilder(expression);
            literalBuilder.create(literalState);
            expression->erase();
          });
          return;
        }
        const Dimension &range = dimensions[dimension];
        int64_t value = range.left;
        for (;;) {
          indices[range.symbol] = value;
          emitDimension(dimension + 1);
          // Stop before incrementing an endpoint, including INT64_MIN/MAX.
          if (value == range.right)
            break;
          value += range.left <= range.right ? 1 : -1;
        }
        indices.erase(range.symbol);
      };
      if (count != 0)
        emitDimension(0);
      if (root == loop.getOperation())
        root = expanded;
      loop->erase();
      return WalkResult::advance();
    });
    if (result.wasInterrupted())
      return failure();
  }
  return success();
}

static std::optional<semantic::SVBinaryOperator>
getArrayReductionJoiner(StringRef method) {
  return llvm::StringSwitch<std::optional<semantic::SVBinaryOperator>>(method)
      .Case("sum", semantic::SVBinaryOperator::Add)
      .Case("product", semantic::SVBinaryOperator::Multiply)
      .Case("and", semantic::SVBinaryOperator::BinaryAnd)
      .Case("or", semantic::SVBinaryOperator::BinaryOr)
      .Case("xor", semantic::SVBinaryOperator::BinaryXor)
      .Default(std::nullopt);
}

bool isRandomArrayReductionMethod(StringRef method) {
  return getArrayReductionJoiner(method).has_value();
}

/// A detached semantic node over `children`.
static Operation *create(StringRef name, Location location, Attribute nodeID,
                         ArrayRef<NamedAttribute> attributes,
                         ArrayRef<Operation *> children) {
  OperationState state(location, name);
  state.addAttribute("node_id", nodeID);
  state.addAttributes(attributes);
  Block *body = new Block();
  state.addRegion()->push_back(body);
  for (Operation *child : children)
    body->push_back(child);
  return Operation::create(state);
}

/// Expand the reductions over fixed arrays, or with `shadows`, only those over
/// the shadowed leading elements of a dynamic array or queue. `retired` then
/// receives the replaced calls. A clone of a reference is not itself in
/// `shadows`, so its select requires no validity of its own.
static LogicalResult expandRandomArrayReductions(
    MutableArrayRef<Operation *> roots,
    const llvm::DenseMap<Operation *, RandomContainerShadow> *shadows,
    SmallVectorImpl<OwningOpRef<Operation *>> *retired, Builder &builder) {
  MLIRContext *context = builder.getContext();
  for (Operation *&root : roots) {
    WalkResult result = root->walk<WalkOrder::PostOrder>(
        [&](semantic::SVCallExpressionOp call) {
          if (!call.getIsSystemCall())
            return WalkResult::advance();
          auto joiner = getArrayReductionJoiner(call.getCalleeName());
          SmallVector<Operation *> children = getChildren(call);
          bool hasWith = call.getHasIteratorExpression();
          if (!joiner || children.size() != (hasWith ? 2u : 1u))
            return WalkResult::advance();
          Operation *array = children.back();
          const RandomContainerShadow *shadow = nullptr;
          if (shadows) {
            auto found = shadows->find(array);
            if (found == shadows->end())
              return WalkResult::advance();
            shadow = &found->second;
          }
          auto arrayType = array->getAttrOfType<TypeAttr>("semantic_type");
          Type element;
          int64_t left = 0, right = 0;
          if (auto ranged = arrayType ? dyn_cast<semantic::RangedUnpackedArrayType>(
                                            arrayType.getValue())
                                      : nullptr) {
            element = ranged.getElementType();
            left = ranged.getLeft();
            right = ranged.getRight();
          } else if (auto sized =
                         arrayType ? dyn_cast<semantic::UnpackedArrayType>(
                                         arrayType.getValue())
                                   : nullptr) {
            element = sized.getElementType();
            right = static_cast<int64_t>(sized.getSize()) - 1;
          } else {
            return WalkResult::advance();
          }
          uint64_t extent = (left <= right ? right - left : left - right) + 1;
          if (extent > maxStaticForeachInstances) {
            emitError(getSemanticLocation(call))
                << "array reduction constraint exceeds the static expansion "
                   "limit of "
                << maxStaticForeachInstances << " elements";
            return WalkResult::interrupt();
          }
          Location location = call.getLoc();
          Attribute nodeID = call->getAttr("node_id");
          Type resultType = call->getAttrOfType<TypeAttr>("semantic_type")
                                .getValue();
          Attribute resultSigned = call->getAttr("is_signed");
          Type indexType = semantic::IntegralType::get(
              context, 32, true, false, 31, 0, semantic::SVIntegralFlavor::Int);
          auto createLiteral = [&](int64_t value, Type type) {
            return create(
                semantic::SVIntegerLiteralOp::getOperationName(), location,
                nodeID,
                {builder.getNamedAttr("semantic_type", TypeAttr::get(type)),
                 builder.getNamedAttr("is_signed", builder.getBoolAttr(true)),
                 builder.getNamedAttr(
                     "constant_value",
                     builder.getStringAttr(std::to_string(value)))},
                {});
          };
          auto createSelect = [&](int64_t index, Attribute isSigned) {
            return create(
                semantic::SVElementSelectExpressionOp::getOperationName(),
                location, nodeID,
                {builder.getNamedAttr("semantic_type", TypeAttr::get(element)),
                 builder.getNamedAttr("is_signed", isSigned)},
                {array->clone(), createLiteral(index, indexType)});
          };
          auto iterator = call->getAttrOfType<SymbolRefAttr>(
              "iterator_variable_symbol");
          // `item` is the element and `item.index` its index (7.12.4).
          auto createOperand = [&](int64_t index) -> Operation * {
            if (!hasWith)
              return createSelect(index, resultSigned);
            // The iterator may be the whole expression, so it needs a block.
            Block scratch;
            scratch.push_back(children.front()->clone());
            scratch.front().walk<WalkOrder::PostOrder>([&](Operation *nested) {
              Operation *replacement = nullptr;
              auto reads = [&](Operation *operand) {
                return isa<semantic::SVNamedValueExpressionOp>(operand) &&
                       operand->getAttrOfType<SymbolRefAttr>(
                           "referenced_symbol") == iterator;
              };
              auto parent = dyn_cast_or_null<semantic::SVCallExpressionOp>(
                  nested->getParentOp());
              if (parent && parent.getIsSystemCall() &&
                  parent.getCalleeName() == "index")
                return;
              if (reads(nested)) {
                replacement = createSelect(
                    index, nested->getAttr("is_signed")
                               ? nested->getAttr("is_signed")
                               : builder.getBoolAttr(false));
              } else if (auto method =
                             dyn_cast<semantic::SVCallExpressionOp>(nested);
                         method && method.getIsSystemCall() &&
                         method.getCalleeName() == "index") {
                SmallVector<Operation *> receiver = getChildren(method);
                if (!receiver.empty() && reads(receiver.front()))
                  replacement = createLiteral(
                      index,
                      nested->getAttrOfType<TypeAttr>("semantic_type")
                          .getValue());
              }
              if (!replacement)
                return;
              nested->getBlock()->getOperations().insert(nested->getIterator(),
                                                         replacement);
              nested->erase();
            });
            Operation *operand = &scratch.front();
            operand->remove();
            return operand;
          };
          // IEEE 1800-2023 18.5.7.2 joins the current elements: an element at
          // or beyond size() contributes the operator's identity.
          std::optional<uint64_t> width = getSemanticPackedWidth(resultType);
          if (shadow && !width) {
            emitError(getSemanticLocation(call))
                << "array reduction over a random dynamic array or queue "
                   "requires an integral result";
            return WalkResult::interrupt();
          }
          auto createIdentity = [&]() -> Operation * {
            std::string value = "0";
            if (*joiner == semantic::SVBinaryOperator::Multiply)
              value = "1";
            else if (*joiner == semantic::SVBinaryOperator::BinaryAnd)
              value = cast<BoolAttr>(resultSigned).getValue()
                          ? std::string("-1")
                          : llvm::toString(APInt::getAllOnes(*width), 10,
                                           /*Signed=*/false);
            Operation *literal = createLiteral(0, resultType);
            literal->setAttr("constant_value", builder.getStringAttr(value));
            literal->setAttr("is_signed", resultSigned);
            return literal;
          };
          auto guard = [&](int64_t index, Operation *operand) -> Operation * {
            if (!shadow)
              return operand;
            Type compareType = semantic::IntegralType::get(
                context, 32, false, false, 31, 0,
                semantic::SVIntegralFlavor::Int);
            auto convert = [&](Operation *value) {
              return create(
                  semantic::SVConversionExpressionOp::getOperationName(),
                  location, nodeID,
                  {builder.getNamedAttr("semantic_type",
                                        TypeAttr::get(compareType)),
                   builder.getNamedAttr("is_signed", builder.getBoolAttr(false)),
                   builder.getNamedAttr("is_implicit", builder.getBoolAttr(true))},
                  {value});
            };
            Type bitType = semantic::IntegralType::get(
                context, 1, false, false, 0, 0, semantic::SVIntegralFlavor::Bit);
            Operation *valid = create(
                semantic::SVBinaryExpressionOp::getOperationName(), location,
                nodeID,
                {builder.getNamedAttr("semantic_type", TypeAttr::get(bitType)),
                 builder.getNamedAttr("is_signed", builder.getBoolAttr(false)),
                 builder.getNamedAttr(
                     "operator_kind",
                     semantic::SVBinaryOperatorAttr::get(
                         context, semantic::SVBinaryOperator::LessThan))},
                {convert(createLiteral(index, indexType)),
                 convert(shadow->sizeCall->clone())});
            return create(
                semantic::SVConditionalExpressionOp::getOperationName(),
                location, nodeID,
                {builder.getNamedAttr("semantic_type",
                                      TypeAttr::get(resultType)),
                 builder.getNamedAttr("is_signed", resultSigned),
                 builder.getNamedAttr("condition_count",
                                      builder.getI64IntegerAttr(1)),
                 builder.getNamedAttr("condition_pattern_flags",
                                      builder.getDenseI64ArrayAttr({0}))},
                {valid, operand, createIdentity()});
          };
          Operation *joined = nullptr;
          int64_t index = left;
          for (;;) {
            Operation *operand = guard(index, createOperand(index));
            joined =
                joined
                    ? create(
                          semantic::SVBinaryExpressionOp::getOperationName(),
                          location, nodeID,
                          {builder.getNamedAttr("semantic_type",
                                                TypeAttr::get(resultType)),
                           builder.getNamedAttr("is_signed", resultSigned),
                           builder.getNamedAttr(
                               "operator_kind",
                               semantic::SVBinaryOperatorAttr::get(context,
                                                                   *joiner))},
                          {joined, operand})
                    : operand;
            if (index == right)
              break;
            index += left <= right ? 1 : -1;
          }
          call->getBlock()->getOperations().insert(call->getIterator(), joined);
          call->remove();
          if (retired)
            retired->emplace_back(call);
          else
            call->destroy();
          return WalkResult::advance();
        });
    if (result.wasInterrupted())
      return failure();
  }
  return success();
}

LogicalResult
expandStaticRandomArrayReductions(MutableArrayRef<Operation *> roots,
                                  Builder &builder) {
  return expandRandomArrayReductions(roots, nullptr, nullptr, builder);
}

LogicalResult
expandStaticRandomUniquenessConstraints(MutableArrayRef<Operation *> roots,
                                        Builder &builder) {
  struct Dimension {
    Type element;
    int64_t left;
    int64_t right;
  };
  auto dimension = [](Type type) -> std::optional<Dimension> {
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
      return Dimension{array.getElementType(), array.getLeft(),
                       array.getRight()};
    if (auto array = dyn_cast<semantic::UnpackedArrayType>(type))
      return Dimension{array.getElementType(), 0,
                       static_cast<int64_t>(array.getSize()) - 1};
    return std::nullopt;
  };
  for (Operation *&root : roots) {
    WalkResult result = root->walk<
        WalkOrder::PostOrder>([&](semantic::SVUniquenessConstraintOp unique) {
      SmallVector<Operation *> children = getChildren(unique);
      bool hasArray = false;
      uint64_t count = 0;
      for (Operation *child : children) {
        auto attribute = child->getAttrOfType<TypeAttr>("semantic_type");
        if (!attribute) {
          emitError(getSemanticLocation(child))
              << "uniqueness operand has no semantic type";
          return WalkResult::interrupt();
        }
        Type type = attribute.getValue();
        uint64_t leaves = 1;
        while (auto array = dimension(type)) {
          hasArray = true;
          uint64_t extent = 0;
          if (auto sized = dyn_cast<semantic::UnpackedArrayType>(type)) {
            extent = sized.getSize();
          } else {
            APInt distance(65, static_cast<uint64_t>(array->left), true);
            distance -= APInt(65, static_cast<uint64_t>(array->right), true);
            if (distance.isNegative())
              distance = -distance;
            ++distance;
            if (distance.getActiveBits() > 32) {
              emitError(getSemanticLocation(child))
                  << "fixed uniqueness array exceeds the solver's 32-bit "
                     "instruction inventory";
              return WalkResult::interrupt();
            }
            extent = distance.getZExtValue();
          }
          if (extent != 0 && leaves > UINT32_MAX / extent) {
            emitError(getSemanticLocation(child))
                << "fixed uniqueness array exceeds the solver's 32-bit "
                   "instruction inventory";
            return WalkResult::interrupt();
          }
          leaves *= extent;
          type = array->element;
        }
        if (leaves > UINT32_MAX - count) {
          emitError(getSemanticLocation(unique))
              << "fixed uniqueness group exceeds the solver's 32-bit "
                 "instruction inventory";
          return WalkResult::interrupt();
        }
        count += leaves;
      }
      if (!hasArray)
        return WalkResult::advance();
      if (count > 1 && count * (count - 1) / 2 > UINT32_MAX) {
        emitError(getSemanticLocation(unique))
            << "fixed uniqueness comparisons exceed the solver's 32-bit "
               "instruction inventory";
        return WalkResult::interrupt();
      }

      NamedAttrList attributes(unique->getAttrs());
      attributes.set("item_count", builder.getI64IntegerAttr(count));
      OperationState state(
          unique.getLoc(),
          semantic::SVUniquenessConstraintOp::getOperationName());
      state.addAttributes(attributes);
      state.addRegion()->push_back(new Block());
      OpBuilder insertion(unique);
      Operation *expanded = insertion.create(state);
      Block &body = expanded->getRegion(0).front();
      Type indexType =
          semantic::IntegralType::get(builder.getContext(), 64, true, false, 63,
                                      0, semantic::SVIntegralFlavor::LongInt);
      std::function<void(Operation *, Type)> emitLeaves =
          [&](Operation *expression, Type type) {
            auto array = dimension(type);
            if (!array) {
              body.push_back(expression->clone());
              return;
            }
            if (auto sized = dyn_cast<semantic::UnpackedArrayType>(type))
              if (sized.getSize() == 0)
                return;
            int64_t index = array->left;
            for (;;) {
              OperationState selection(
                  expression->getLoc(),
                  semantic::SVElementSelectExpressionOp::getOperationName());
              selection.addAttribute("node_id", unique->getAttr("node_id"));
              selection.addAttribute("semantic_type",
                                     TypeAttr::get(array->element));
              Block *selectionBody = new Block();
              selection.addRegion()->push_back(selectionBody);
              selectionBody->push_back(expression->clone());
              OperationState literal(
                  expression->getLoc(),
                  semantic::SVIntegerLiteralOp::getOperationName());
              literal.addAttribute("node_id", unique->getAttr("node_id"));
              literal.addAttribute("semantic_type", TypeAttr::get(indexType));
              literal.addAttribute(
                  "constant_value",
                  builder.getStringAttr(std::to_string(index)));
              literal.addRegion()->push_back(new Block());
              selectionBody->push_back(Operation::create(literal));
              Operation *selected = Operation::create(selection);
              auto destroy = llvm::scope_exit([&] { selected->destroy(); });
              emitLeaves(selected, array->element);
              if (index == array->right)
                break;
              index += array->left <= array->right ? 1 : -1;
            }
          };
      for (Operation *child : children)
        emitLeaves(child,
                   child->getAttrOfType<TypeAttr>("semantic_type").getValue());
      if (root == unique.getOperation())
        root = expanded;
      unique->erase();
      return WalkResult::advance();
    });
    if (result.wasInterrupted())
      return failure();
  }
  return success();
}

/// Spell a set membership as comparisons, which the solver evaluates for real
/// values and handles too (IEEE 1800-2023 11.4.13). Constraints have no side
/// effects, so each comparison can have its own left operand.
static Operation *expandMembership(Operation *inside, Builder &builder) {
  SmallVector<Operation *> children = getChildren(inside);
  // A comparison of real values or handles is never X.
  auto resultType = TypeAttr::get(
      semantic::IntegralType::get(builder.getContext(), 1, false, false, 0, 0,
                                  semantic::SVIntegralFlavor::Bit));
  auto combine = [&](semantic::SVBinaryOperator kind, Operation *lhs,
                     Operation *rhs) {
    OperationState state(inside->getLoc(),
                         semantic::SVBinaryExpressionOp::getOperationName());
    state.addAttributes(inside->getAttrs());
    state.attributes.erase("item_count");
    state.attributes.set("semantic_type", resultType);
    state.addAttribute("operator_kind", semantic::SVBinaryOperatorAttr::get(
                                            builder.getContext(), kind));
    Block *body = new Block();
    state.addRegion()->push_back(body);
    body->push_back(lhs);
    body->push_back(rhs);
    return Operation::create(state);
  };
  auto compare = [&](semantic::SVBinaryOperator kind, Operation *operand) {
    operand->remove();
    return combine(kind, children.front()->clone(), operand);
  };
  using Binary = semantic::SVBinaryOperator;
  Operation *result = nullptr;
  for (Operation *item : ArrayRef(children).drop_front()) {
    Operation *matches = nullptr;
    if (isa<semantic::SVValueRangeExpressionOp>(item)) {
      SmallVector<Operation *> bounds = getChildren(item);
      if (!isUnboundedEndpoint(bounds[0]))
        matches = compare(Binary::GreaterThanEqual, bounds[0]);
      if (!isUnboundedEndpoint(bounds[1])) {
        Operation *below = compare(Binary::LessThanEqual, bounds[1]);
        matches = matches ? combine(Binary::LogicalAnd, matches, below) : below;
      }
    } else {
      matches = compare(Binary::Equality, item);
    }
    result = result ? combine(Binary::LogicalOr, result, matches) : matches;
  }
  OperationState conversion(
      inside->getLoc(), semantic::SVConversionExpressionOp::getOperationName());
  conversion.addAttributes(inside->getAttrs());
  conversion.attributes.erase("item_count");
  conversion.addAttribute("is_implicit", builder.getBoolAttr(true));
  Block *body = new Block();
  conversion.addRegion()->push_back(body);
  body->push_back(result);
  return Operation::create(conversion);
}

std::optional<double>
evaluateRealConstant(Operation *expression,
                     ReferencedConstant referencedConstant) {
  auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
  if (!type)
    return std::nullopt;
  bool isShort = isa<semantic::ShortRealType>(type.getValue());
  auto round = [&](double value) {
    return isShort ? static_cast<double>(static_cast<float>(value)) : value;
  };
  auto isPacked = [](Operation *operand) {
    auto type = operand->getAttrOfType<TypeAttr>("semantic_type");
    return type && getSemanticPackedWidth(type.getValue());
  };
  SmallVector<Operation *> children = getChildren(expression);
  bool convertsInteger = isa<semantic::SVConversionExpressionOp>(expression) &&
                         children.size() == 1 && isPacked(children.front());
  if (isPacked(expression) || convertsInteger) {
    auto integer = evaluateRandomConstantOperand(
        convertsInteger ? children.front() : expression, referencedConstant);
    if (!integer)
      return std::nullopt;
    APFloat value(isShort ? APFloat::IEEEsingle() : APFloat::IEEEdouble());
    value.convertFromAPInt(*integer, integer->isSigned(),
                           APFloat::rmNearestTiesToEven);
    return isShort ? value.convertToFloat() : value.convertToDouble();
  }
  std::optional<StringRef> spelling = getConstantSpelling(expression);
  if (!spelling)
    spelling = referencedConstant(expression);
  if (spelling) {
    double value;
    return llvm::to_float(*spelling, value) ? std::optional(round(value))
                                            : std::nullopt;
  }
  if (!isa<semantic::SVConversionExpressionOp, semantic::SVUnaryExpressionOp,
           semantic::SVBinaryExpressionOp>(expression))
    return std::nullopt;
  SmallVector<double, 2> operands;
  for (Operation *child : children) {
    auto operand = evaluateRealConstant(child, referencedConstant);
    if (!operand)
      return std::nullopt;
    operands.push_back(*operand);
  }
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression)) {
    if (operands.size() != 2)
      return std::nullopt;
    switch (binary.getOperatorKind()) {
    case semantic::SVBinaryOperator::Add:
      return round(operands[0] + operands[1]);
    case semantic::SVBinaryOperator::Subtract:
      return round(operands[0] - operands[1]);
    case semantic::SVBinaryOperator::Multiply:
      return round(operands[0] * operands[1]);
    case semantic::SVBinaryOperator::Divide:
      return round(operands[0] / operands[1]);
    default:
      return std::nullopt;
    }
  }
  if (operands.size() != 1)
    return std::nullopt;
  if (isa<semantic::SVConversionExpressionOp>(expression))
    return round(operands[0]);
  auto unary = cast<semantic::SVUnaryExpressionOp>(expression);
  if (unary.getOperatorKind() == semantic::SVUnaryOperator::Minus)
    return -operands[0];
  if (unary.getOperatorKind() == semantic::SVUnaryOperator::Plus)
    return operands[0];
  return std::nullopt;
}

/// The bounds of an item of the distribution of a real value.
static std::optional<std::pair<double, double>>
evaluateRealDistItem(Operation *item, ReferencedConstant referencedConstant) {
  auto evaluate = [&](Operation *expression) {
    auto value = evaluateRealConstant(expression, referencedConstant);
    return value && !std::isnan(*value) ? value : std::nullopt;
  };
  auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(item);
  if (!range) {
    std::optional<double> value = evaluate(item);
    return value ? std::optional(std::pair(*value, *value)) : std::nullopt;
  }
  SmallVector<Operation *> bounds = getChildren(range);
  if (bounds.size() != 2)
    return std::nullopt;
  constexpr double infinity = std::numeric_limits<double>::infinity();
  std::optional<double> low =
      isUnboundedEndpoint(bounds[0]) ? -infinity : evaluate(bounds[0]);
  std::optional<double> high =
      isUnboundedEndpoint(bounds[1]) ? infinity : evaluate(bounds[1]);
  if (!low || !high)
    return std::nullopt;
  if (range.getRangeKind() == semantic::SVValueRangeKind::Simple)
    return std::pair(*low, *high);
  double step = *high;
  if (range.getRangeKind() == semantic::SVValueRangeKind::RelativeTolerance)
    step = *low * *high / 100;
  return std::pair(std::min(*low - step, *low + step),
                   std::max(*low - step, *low + step));
}

/// Whether a finite shortreal value is in the range from `low` to `high`.
static bool containsShortReal(double low, double high) {
  constexpr double largest = std::numeric_limits<float>::max();
  if (low > largest || high < -largest)
    return false;
  float first = static_cast<float>(std::max(low, -largest));
  if (first < low)
    first = std::nextafter(first, std::numeric_limits<float>::infinity());
  return first <= high;
}

/// The shortest decimal number that reads back as `value`.
static std::string spellReal(double value) {
  std::string text;
  for (int digits = 6; digits <= 17; ++digits) {
    text.clear();
    llvm::raw_string_ostream(text) << llvm::format("%.*g", digits, value);
    double read;
    if (llvm::to_float(text, read) && read == value)
      break;
  }
  return text;
}

/// Whether `expression` is a constant 0 of any width.
static bool isZeroConstant(Operation *expression,
                           ReferencedConstant referencedConstant) {
  // Widening a constant or changing its sign keeps a 0.
  auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
  std::optional<uint64_t> width =
      type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
  if (!width || *width == 0)
    return false;
  if (*width <= 64) {
    auto value = evaluateRandomConstantOperand(expression, referencedConstant);
    return value && value->isZero();
  }
  std::optional<StringRef> spelling = getConstantSpelling(expression);
  if (!spelling)
    spelling = referencedConstant(expression);
  if (spelling) {
    auto value = parseSVInteger(*spelling, static_cast<unsigned>(*width),
                                getSemanticLocation(expression));
    return succeeded(value) && value->unknown.isZero() && value->value.isZero();
  }
  SmallVector<Operation *> operands = getChildren(expression);
  return isa<semantic::SVConversionExpressionOp>(expression) &&
         operands.size() == 1 &&
         isZeroConstant(operands[0], referencedConstant);
}

/// Warn about an item that no value of the shortreal `value` can equal, as the
/// comparison converts the value to real (11.3.1).
static void warnUnreachableItem(Operation *value, Operation *item, double low,
                                double high,
                                llvm::DenseSet<Location> &warnedItems) {
  while (auto conversion =
             dyn_cast<semantic::SVConversionExpressionOp>(value)) {
    SmallVector<Operation *> children = getChildren(conversion);
    auto type = conversion->getAttrOfType<TypeAttr>("semantic_type");
    if (children.size() != 1 || !type ||
        !isa<semantic::RealType, semantic::RealtimeType>(type.getValue()))
      return;
    value = children.front();
  }
  auto type = value->getAttrOfType<TypeAttr>("semantic_type");
  if (!type || !isa<semantic::ShortRealType>(type.getValue()) || low > high ||
      containsShortReal(low, high) ||
      !warnedItems.insert(getSemanticLocation(item)).second)
    return;
  InFlightDiagnostic warning = emitWarning(getSemanticLocation(item));
  if (low != high) {
    warning << "this item of the distribution never occurs, as no shortreal "
               "value is from "
            << spellReal(low) << " to " << spellReal(high);
    return;
  }
  std::string text = spellReal(low);
  warning << "the item " << text
          << " of the distribution never occurs, as no shortreal value equals "
             "the real value "
          << text;
  if (std::abs(low) <= std::numeric_limits<float>::max())
    warning << "; shortreal'(" << text << ") is the nearest one";
}

LogicalResult indexRealDistributions(ArrayRef<Operation *> roots,
                                     ReferencedConstant referencedConstant,
                                     llvm::DenseSet<Location> &warnedItems,
                                     Builder &builder) {
  SmallVector<semantic::SVDistExpressionOp> distributions;
  for (Operation *root : roots)
    root->walk([&](semantic::SVDistExpressionOp dist) {
      auto type =
          getChildren(dist).front()->getAttrOfType<TypeAttr>("semantic_type");
      if (type && isa<semantic::RealType, semantic::ShortRealType,
                      semantic::RealtimeType>(type.getValue()))
        distributions.push_back(dist);
    });
  MLIRContext *context = builder.getContext();
  TypeAttr bitType = TypeAttr::get(semantic::IntegralType::get(
      context, 1, false, false, 0, 0, semantic::SVIntegralFlavor::Bit));
  for (semantic::SVDistExpressionOp dist : distributions) {
    // The solver weights the bits of the index, so it has no more of them than
    // the items and the value in no item need.
    unsigned indexWidth = llvm::Log2_64_Ceil(dist.getItemCount() + 2);
    TypeAttr indexType = TypeAttr::get(semantic::IntegralType::get(
        context, indexWidth, false, false, indexWidth - 1, 0,
        semantic::SVIntegralFlavor::Bit));
    auto make = [&](StringRef name, TypeAttr type,
                    SmallVector<NamedAttribute> attributes,
                    ArrayRef<Operation *> children) {
      attributes.push_back(builder.getNamedAttr("semantic_type", type));
      attributes.push_back(builder.getNamedAttr(
          "is_signed",
          builder.getBoolAttr(isSignedSemanticType(type.getValue()))));
      if (sim::has<sim::metadata::RandomFunctionExpression>(dist))
        attributes.push_back(builder.getNamedAttr(
            sim::metadata::RandomFunctionExpression::getNameStr(),
            builder.getUnitAttr()));
      return create(name, dist.getLoc(), dist->getAttr("node_id"), attributes,
                    children);
    };
    auto literal = [&](size_t index) {
      return make(semantic::SVIntegerLiteralOp::getOperationName(), indexType,
                  {builder.getNamedAttr("constant_value",
                                        builder.getStringAttr(Twine(index)))},
                  {});
    };
    SmallVector<Operation *> children = getChildren(dist);
    ArrayRef<int64_t> weighted = dist.getItemHasWeight();
    SmallVector<Operation *> items, weights;
    size_t next = 1;
    for (int64_t hasWeight : weighted) {
      if (next >= children.size())
        break;
      items.push_back(children[next]);
      weights.push_back(hasWeight && next + 1 < children.size()
                            ? children[next + 1]
                            : nullptr);
      next += hasWeight ? 2 : 1;
    }
    if (items.size() != weighted.size() || next > children.size()) {
      emitError(getSemanticLocation(dist))
          << "distribution expression has malformed metadata";
      return failure();
    }
    SmallVector<std::pair<double, double>> bounds;
    for (auto [index, item] : llvm::enumerate(items)) {
      if (isa<semantic::SVValueRangeExpressionOp>(item) &&
          (!weighted[index] || dist.getItemWeightKinds()[index] == 0)) {
        emitError(getSemanticLocation(item))
            << "a range of real values in a distribution requires a weight "
               "with the :/ operator";
        return failure();
      }
      auto itemBounds = evaluateRealDistItem(item, referencedConstant);
      // An item with the weight 0 is not meant to occur (18.5.3).
      if (itemBounds && !(weights[index] &&
                          isZeroConstant(weights[index], referencedConstant)))
        warnUnreachableItem(children.front(), item, itemBounds->first,
                            itemBounds->second, warnedItems);
      // One item takes every value, whatever its bounds are.
      if (items.size() == 1 && !dist.getHasDefaultWeight())
        break;
      if (!itemBounds) {
        emitError(getSemanticLocation(item))
            << "the items of the distribution of a real value must be "
               "constants";
        return failure();
      }
      if (itemBounds->first > itemBounds->second)
        continue; // It has no values.
      for (auto [low, high] : bounds)
        if (itemBounds->first <= high && low <= itemBounds->second) {
          emitError(getSemanticLocation(item))
              << "items of the distribution of a real value that overlap are "
                 "not supported yet";
          return failure();
        }
      bounds.push_back(*itemBounds);
    }
    // A value in no item has the index of the default item.
    Operation *index = literal(items.size());
    for (size_t position = items.size(); position-- != 0;) {
      Operation *contained = make(
          semantic::SVInsideExpressionOp::getOperationName(), bitType,
          {builder.getNamedAttr("item_count", builder.getI64IntegerAttr(1))},
          {children.front()->clone(), items[position]->clone()});
      index = make(semantic::SVConditionalExpressionOp::getOperationName(),
                   indexType,
                   {builder.getNamedAttr("condition_count",
                                         builder.getI64IntegerAttr(1)),
                    builder.getNamedAttr("condition_pattern_flags",
                                         builder.getDenseI64ArrayAttr({0}))},
                   {contained, literal(position), index});
    }
    auto replace = [](Operation *operand, Operation *replacement) {
      operand->getBlock()->getOperations().insert(operand->getIterator(),
                                                  replacement);
      operand->erase();
    };
    replace(children.front(), index);
    for (auto [position, item] : llvm::enumerate(items))
      replace(item, literal(position));
    if (dist.getHasDefaultWeight()) {
      // The default weight is that of all other values, as one item.
      int64_t count = items.size();
      SmallVector<int64_t> hasWeight(weighted);
      SmallVector<int64_t> kinds(dist.getItemWeightKinds());
      hasWeight.push_back(1);
      kinds.push_back(1);
      Block &body = dist->getRegion(0).front();
      body.getOperations().insert(children.back()->getIterator(),
                                  literal(count));
      dist->setAttr("item_count", builder.getI64IntegerAttr(count + 1));
      dist->setAttr("item_has_weight", builder.getDenseI64ArrayAttr(hasWeight));
      dist->setAttr("item_weight_kinds", builder.getDenseI64ArrayAttr(kinds));
      dist->setAttr("has_default_weight", builder.getBoolAttr(false));
    }
  }
  return success();
}

void resolveUnboundedDistBounds(ArrayRef<Operation *> roots, Builder &builder) {
  SmallVector<Operation *> bounds;
  for (Operation *root : roots)
    root->walk([&](semantic::SVDistExpressionOp dist) {
      for (Operation *item : getChildren(dist))
        if (isa<semantic::SVValueRangeExpressionOp>(item))
          llvm::copy_if(getChildren(item), std::back_inserter(bounds),
                        isUnboundedEndpoint);
    });
  for (Operation *bound : bounds) {
    Operation *range = bound->getParentOp();
    // The bounds are compared with the value after its context widens it, but
    // it has no more values than before.
    Operation *value = getChildren(range->getParentOp()).front();
    auto type = value->getAttrOfType<TypeAttr>("semantic_type");
    std::optional<uint64_t> width =
        type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
    while (width && isa<semantic::SVConversionExpressionOp>(value)) {
      SmallVector<Operation *> source = getChildren(value);
      auto sourceType =
          source.size() == 1
              ? source.front()->getAttrOfType<TypeAttr>("semantic_type")
              : TypeAttr{};
      std::optional<uint64_t> sourceWidth =
          sourceType ? getSemanticPackedWidth(sourceType.getValue())
                     : std::nullopt;
      if (!sourceWidth || *sourceWidth >= *width)
        break;
      value = source.front();
      type = sourceType;
      width = sourceWidth;
    }
    // Only an integral value has a distribution.
    if (!width || *width == 0)
      continue;
    bool isSigned = isSignedSemanticType(type.getValue());
    bool low = getChildren(range).front() == bound;
    APInt limit = low ? APInt::getMinValue(*width) : APInt::getMaxValue(*width);
    if (isSigned)
      limit = low ? APInt::getSignedMinValue(*width)
                  : APInt::getSignedMaxValue(*width);
    SmallString<32> spelling;
    limit.toStringUnsigned(spelling);
    OperationState state(bound->getLoc(),
                         semantic::SVIntegerLiteralOp::getOperationName());
    state.addAttribute("node_id", range->getAttr("node_id"));
    state.addAttribute("semantic_type",
                       TypeAttr::get(semantic::IntegralType::get(
                           builder.getContext(), *width, isSigned, false,
                           *width - 1, 0, semantic::SVIntegralFlavor::Bit)));
    state.addAttribute("is_signed", builder.getBoolAttr(isSigned));
    state.addAttribute("constant_value", builder.getStringAttr(spelling));
    if (sim::has<sim::metadata::RandomFunctionExpression>(range))
      state.addAttribute(sim::metadata::RandomFunctionExpression::getNameStr(),
                         builder.getUnitAttr());
    state.addRegion()->push_back(new Block());
    Operation *literal = Operation::create(state);
    bound->getBlock()->getOperations().insert(bound->getIterator(), literal);
    bound->erase();
  }
}

LogicalResult expandRandomToleranceRanges(ArrayRef<Operation *> roots,
                                          Builder &builder) {
  using Binary = semantic::SVBinaryOperator;
  SmallVector<semantic::SVValueRangeExpressionOp> ranges;
  for (Operation *root : roots)
    root->walk([&](semantic::SVValueRangeExpressionOp range) {
      if (range.getRangeKind() != semantic::SVValueRangeKind::Simple)
        ranges.push_back(range);
    });
  MLIRContext *context = builder.getContext();
  for (semantic::SVValueRangeExpressionOp range : ranges) {
    SmallVector<Operation *> operands = getChildren(range);
    auto centerType =
        operands.size() == 2
            ? operands[0]->getAttrOfType<TypeAttr>("semantic_type")
            : TypeAttr{};
    auto toleranceType =
        operands.size() == 2
            ? operands[1]->getAttrOfType<TypeAttr>("semantic_type")
            : TypeAttr{};
    if (!centerType || !toleranceType)
      return emitError(getSemanticLocation(range))
                 << "malformed tolerance range",
             failure();
    auto create = [&](StringRef name, TypeAttr type,
                      ArrayRef<NamedAttribute> attributes,
                      ArrayRef<Operation *> children) {
      OperationState state(range.getLoc(), name);
      state.addAttribute("node_id", range->getAttr("node_id"));
      state.addAttribute("semantic_type", type);
      state.addAttribute("is_signed", builder.getBoolAttr(isSignedSemanticType(
                                          type.getValue())));
      if (sim::has<sim::metadata::RandomFunctionExpression>(range))
        state.addAttribute(
            sim::metadata::RandomFunctionExpression::getNameStr(),
            builder.getUnitAttr());
      state.addAttributes(attributes);
      Block *body = new Block();
      state.addRegion()->push_back(body);
      for (Operation *child : children)
        body->push_back(child);
      return Operation::create(state);
    };
    auto binary = [&](Binary kind, TypeAttr type, Operation *lhs,
                      Operation *rhs) {
      return create(semantic::SVBinaryExpressionOp::getOperationName(), type,
                    {builder.getNamedAttr(
                        "operator_kind",
                        semantic::SVBinaryOperatorAttr::get(context, kind))},
                    {lhs, rhs});
    };
    auto convert = [&](TypeAttr type, Operation *value) {
      return create(
          semantic::SVConversionExpressionOp::getOperationName(), type,
          {builder.getNamedAttr("is_implicit", builder.getBoolAttr(true))},
          {value});
    };
    auto isReal = [](TypeAttr type) {
      return isa<semantic::RealType, semantic::ShortRealType,
                 semantic::RealtimeType>(type.getValue());
    };
    // A constant whole percentage of an integral center, if its product with
    // the center is so small that the truncated real quotient of 11.4.13 is
    // the integer one. The solver handles integer arithmetic on a random
    // center far better than real arithmetic.
    std::optional<int64_t> percentage;
    if (range.getRangeKind() == semantic::SVValueRangeKind::RelativeTolerance &&
        !isReal(centerType)) {
      std::optional<uint64_t> width =
          getSemanticPackedWidth(centerType.getValue());
      std::optional<StringRef> spelling = getConstantSpelling(operands[1]);
      double value;
      if (width && *width <= 36 && spelling &&
          llvm::to_float(*spelling, value) && std::abs(value) <= 1000 &&
          std::trunc(value) == value)
        percentage = static_cast<int64_t>(value);
    }
    auto step = [&]() -> Operation * {
      if (percentage) {
        TypeAttr wide = TypeAttr::get(
            semantic::IntegralType::get(context, 64, true, false, 63, 0,
                                        semantic::SVIntegralFlavor::LongInt));
        auto literal = [&](int64_t value) {
          return create(
              semantic::SVIntegerLiteralOp::getOperationName(), wide,
              {builder.getNamedAttr("constant_value",
                                    builder.getStringAttr(Twine(value)))},
              {});
        };
        int64_t divisor = std::gcd(*percentage, int64_t(100));
        Operation *amount = convert(wide, operands[0]->clone());
        if (*percentage != divisor)
          amount = binary(Binary::Multiply, wide, amount,
                          literal(*percentage / divisor));
        if (divisor != 100)
          amount = binary(Binary::Divide, wide, amount, literal(100 / divisor));
        return convert(centerType, amount);
      }
      Operation *amount = operands[1]->clone();
      TypeAttr amountType = toleranceType;
      if (range.getRangeKind() ==
          semantic::SVValueRangeKind::RelativeTolerance) {
        amountType = TypeAttr::get(semantic::RealType::get(context));
        Operation *hundred =
            create(semantic::SVRealLiteralOp::getOperationName(), amountType,
                   {builder.getNamedAttr("constant_value",
                                         builder.getStringAttr("100"))},
                   {});
        amount = binary(Binary::Divide, amountType,
                        binary(Binary::Multiply, amountType,
                               convert(amountType, operands[0]->clone()),
                               convert(amountType, amount)),
                        hundred);
      }
      if (!isReal(amountType) || isReal(centerType))
        return convert(centerType, amount);
      // $rtoi truncates; its result here has the type of the center.
      NamedAttrList attributes;
      attributes.set("callee_name", builder.getStringAttr("$rtoi"));
      attributes.set("argument_count", builder.getI64IntegerAttr(1));
      attributes.set("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
      attributes.set("constraint_restrictions", builder.getArrayAttr({}));
      attributes.set("subroutine_kind",
                     semantic::SVSubroutineKindAttr::get(
                         context, semantic::SVSubroutineKind::Function));
      attributes.set("is_system_call", builder.getBoolAttr(true));
      for (StringRef flag :
           {"has_this_class", "is_super_class", "has_output_arguments",
            "has_iterator_expression", "has_inline_constraints"})
        attributes.set(flag, builder.getBoolAttr(false));
      return create(semantic::SVCallExpressionOp::getOperationName(),
                    centerType, attributes.getAttrs(), {amount});
    };
    auto bound = [&](Binary kind) {
      return binary(kind, centerType, operands[0]->clone(), step());
    };
    TypeAttr bit = TypeAttr::get(semantic::IntegralType::get(
        context, 1, false, false, 0, 0, semantic::SVIntegralFlavor::Bit));
    auto ordered = [&](Binary whenAscending, Binary otherwise) {
      return create(semantic::SVConditionalExpressionOp::getOperationName(),
                    centerType,
                    {builder.getNamedAttr("condition_count",
                                          builder.getI64IntegerAttr(1)),
                     builder.getNamedAttr("condition_pattern_flags",
                                          builder.getDenseI64ArrayAttr({0}))},
                    {binary(Binary::LessThanEqual, bit, bound(Binary::Subtract),
                            bound(Binary::Add)),
                     bound(whenAscending), bound(otherwise)});
    };
    Operation *low = ordered(Binary::Subtract, Binary::Add);
    Operation *high = ordered(Binary::Add, Binary::Subtract);
    Block &body = range->getRegion(0).front();
    for (Operation *operand : operands)
      operand->erase();
    body.push_back(low);
    body.push_back(high);
    range.setRangeKind(semantic::SVValueRangeKind::Simple);
  }
  return success();
}

LogicalResult
expandStaticRandomInsideExpressions(MutableArrayRef<Operation *> roots,
                                    Builder &builder) {
  struct Dimension {
    Type element;
    int64_t left;
    int64_t right;
  };
  struct Member {
    Operation *expression;
    SmallVector<Dimension> dimensions;
    uint64_t leaves = 1;
  };
  Type indexType =
      semantic::IntegralType::get(builder.getContext(), 64, true, false, 63, 0,
                                  semantic::SVIntegralFlavor::LongInt);
  for (Operation *&root : roots) {
    WalkResult result = root->walk<
        WalkOrder::PostOrder>([&](semantic::SVInsideExpressionOp inside) {
      auto children = getChildren(inside);
      if (children.empty() || inside.getItemCount() != children.size() - 1) {
        emitError(getSemanticLocation(inside))
            << "malformed inside item inventory";
        return WalkResult::interrupt();
      }
      auto comparisonType =
          children.front()->getAttrOfType<TypeAttr>("semantic_type");
      bool realComparison =
          comparisonType &&
          (isRealSemanticType(comparisonType.getValue()) ||
           isa<semantic::ShortRealType>(comparisonType.getValue()));
      // One without members is the search for a random object.
      bool handleComparison =
          comparisonType && children.size() > 1 &&
          isa<semantic::ClassHandleType, semantic::VirtualInterfaceType,
              semantic::EventType, semantic::ChandleType, semantic::NullType>(
              comparisonType.getValue());
      SmallVector<Member> members;
      uint64_t count = 0;
      bool hasArray = false;
      for (Operation *child : ArrayRef(children).drop_front()) {
        Member member{child, {}, 1};
        auto attribute = child->getAttrOfType<TypeAttr>("semantic_type");
        Type type = attribute ? attribute.getValue() : Type{};
        for (;;) {
          Dimension dimension;
          uint64_t extent;
          if (auto array =
                  dyn_cast_or_null<semantic::RangedUnpackedArrayType>(type)) {
            dimension = {array.getElementType(), array.getLeft(),
                         array.getRight()};
            APInt distance(65, static_cast<uint64_t>(dimension.left), true);
            distance -= APInt(65, static_cast<uint64_t>(dimension.right), true);
            if (distance.isNegative())
              distance = -distance;
            ++distance;
            if (distance.getActiveBits() > 32) {
              emitError(getSemanticLocation(child))
                  << "fixed inside array exceeds the solver's 32-bit "
                     "instruction inventory";
              return WalkResult::interrupt();
            }
            extent = distance.getZExtValue();
          } else if (auto array =
                         dyn_cast_or_null<semantic::UnpackedArrayType>(type)) {
            dimension = {array.getElementType(), 0,
                         static_cast<int64_t>(array.getSize()) - 1};
            extent = array.getSize();
          } else {
            break;
          }
          hasArray = true;
          if (extent != 0 && member.leaves > UINT32_MAX / extent) {
            emitError(getSemanticLocation(child))
                << "fixed inside array exceeds the solver's 32-bit "
                   "instruction inventory";
            return WalkResult::interrupt();
          }
          member.leaves *= extent;
          member.dimensions.push_back(dimension);
          type = dimension.element;
        }
        if ((realComparison || handleComparison) &&
            isa_and_nonnull<semantic::DynArrayType, semantic::QueueType,
                            semantic::AssocArrayType>(type)) {
          emitError(getSemanticLocation(child))
              << "a dynamic array, queue or associative array is not supported "
                 "in a set with "
              << (realComparison ? "real operands" : "handles")
              << " in a constraint";
          return WalkResult::interrupt();
        }
        if (member.leaves > UINT32_MAX - count) {
          emitError(getSemanticLocation(inside))
              << "fixed inside set exceeds the solver's 32-bit "
                 "instruction inventory";
          return WalkResult::interrupt();
        }
        count += member.leaves;
        members.push_back(std::move(member));
      }
      if (!hasArray && !realComparison && !handleComparison)
        return WalkResult::advance();

      Operation *expanded = inside->cloneWithoutRegions();
      expanded->setAttr("item_count", builder.getI64IntegerAttr(count));
      expanded->getRegion(0).push_back(new Block());
      Block &body = expanded->getRegion(0).front();
      children.front()->moveBefore(&body, body.end());
      for (const Member &member : members) {
        if (member.dimensions.empty()) {
          member.expression->moveBefore(&body, body.end());
          continue;
        }
        SmallVector<int64_t> indices;
        for (const Dimension &dimension : member.dimensions)
          indices.push_back(dimension.left);
        for (uint64_t leaf = 0; leaf != member.leaves; ++leaf) {
          // Clone the base once per emitted leaf and wrap it by moving
          // each preceding selection. This costs the size of the lowered
          // leaf paths, including singleton dimensions, rather than
          // repeatedly cloning every prefix of a multidimensional path.
          Operation *selected = member.expression->clone();
          for (auto [dimension, index] :
               llvm::zip_equal(member.dimensions, indices)) {
            OperationState selection(
                member.expression->getLoc(),
                semantic::SVElementSelectExpressionOp::getOperationName());
            selection.addAttribute("node_id", inside->getAttr("node_id"));
            selection.addAttribute("semantic_type",
                                   TypeAttr::get(dimension.element));
            if (sim::has<sim::metadata::RandomFunctionExpression>(inside))
              selection.addAttribute(
                  sim::metadata::RandomFunctionExpression::getNameStr(),
                  builder.getUnitAttr());
            Block *selectionBody = new Block();
            selection.addRegion()->push_back(selectionBody);
            selectionBody->push_back(selected);
            OperationState literal(
                member.expression->getLoc(),
                semantic::SVIntegerLiteralOp::getOperationName());
            literal.addAttribute("node_id", inside->getAttr("node_id"));
            literal.addAttribute("semantic_type", TypeAttr::get(indexType));
            literal.addAttribute("constant_value",
                                 builder.getStringAttr(std::to_string(index)));
            literal.addRegion()->push_back(new Block());
            selectionBody->push_back(Operation::create(literal));
            selected = Operation::create(selection);
          }
          // A narrower element extends its sign if the type common to all
          // operands is signed, and a real operand makes all of them real
          // (11.8.2).
          Type element = member.dimensions.back().element;
          if (realComparison
                  ? element != comparisonType.getValue()
                  : comparisonType &&
                        isSignedSemanticType(comparisonType.getValue()) &&
                        getSemanticPackedWidth(element) <
                            getSemanticPackedWidth(comparisonType.getValue())) {
            OperationState conversion(
                member.expression->getLoc(),
                semantic::SVConversionExpressionOp::getOperationName());
            conversion.addAttribute("node_id", inside->getAttr("node_id"));
            conversion.addAttribute("semantic_type", comparisonType);
            conversion.addAttribute("is_implicit", builder.getBoolAttr(true));
            if (sim::has<sim::metadata::RandomFunctionExpression>(inside))
              conversion.addAttribute(
                  sim::metadata::RandomFunctionExpression::getNameStr(),
                  builder.getUnitAttr());
            Block *conversionBody = new Block();
            conversion.addRegion()->push_back(conversionBody);
            conversionBody->push_back(selected);
            selected = Operation::create(conversion);
          }
          body.push_back(selected);
          // Stop before incrementing the final endpoint, including
          // INT64_MIN/MAX. The next leaf follows declaration order.
          if (leaf + 1 == member.leaves)
            break;
          for (size_t index = indices.size(); index != 0;) {
            --index;
            const Dimension &dimension = member.dimensions[index];
            if (indices[index] != dimension.right) {
              indices[index] += dimension.left <= dimension.right ? 1 : -1;
              break;
            }
            indices[index] = dimension.left;
          }
        }
      }
      if (realComparison || handleComparison) {
        Operation *comparisons = expandMembership(expanded, builder);
        expanded->destroy();
        expanded = comparisons;
      }
      inside->getBlock()->getOperations().insert(inside->getIterator(),
                                                 expanded);
      if (root == inside.getOperation())
        root = expanded;
      inside->erase();
      return WalkResult::advance();
    });
    if (result.wasInterrupted())
      return failure();
  }
  return success();
}

std::optional<APSInt> evaluateRandomConstantOperand(
    Operation *expression,
    function_ref<std::optional<StringRef>(Operation *)> referencedConstant) {
  auto typeAttr = expression->getAttrOfType<TypeAttr>("semantic_type");
  std::optional<uint64_t> width =
      typeAttr ? getSemanticPackedWidth(typeAttr.getValue()) : std::nullopt;
  if (!width || *width == 0 || *width > 64)
    return std::nullopt;
  bool isSigned = isSignedSemanticType(typeAttr.getValue());
  auto representable = [&](const APInt &value) -> std::optional<APSInt> {
    if (isSigned ? !value.isSignedIntN(*width)
                 : value.isNegative() || value.getActiveBits() > *width)
      return std::nullopt;
    return APSInt(value, /*isUnsigned=*/false);
  };
  std::optional<StringRef> spelling = getConstantSpelling(expression);
  if (!spelling)
    spelling = referencedConstant(expression);
  if (spelling) {
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(*spelling, *width, getSemanticLocation(expression));
    if (failed(parsed) || !parsed->unknown.isZero())
      return std::nullopt;
    return representable(isSigned ? parsed->value.sext(randomConstantWidth)
                                  : parsed->value.zext(randomConstantWidth));
  }
  SmallVector<Operation *> operands = getChildren(expression);
  SmallVector<APSInt, 2> values;
  for (Operation *operand : operands) {
    std::optional<APSInt> value =
        evaluateRandomConstantOperand(operand, referencedConstant);
    if (!value)
      return std::nullopt;
    values.push_back(*value);
  }
  if (isa<semantic::SVConversionExpressionOp>(expression) && values.size() == 1)
    return representable(values.front());
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression);
      unary && values.size() == 1) {
    if (unary.getOperatorKind() == semantic::SVUnaryOperator::Plus)
      return representable(values.front());
    if (unary.getOperatorKind() == semantic::SVUnaryOperator::Minus)
      return representable(-values.front());
    return std::nullopt;
  }
  auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression);
  if (!binary || values.size() != 2)
    return std::nullopt;
  const APSInt &lhs = values[0], &rhs = values[1];
  using Binary = semantic::SVBinaryOperator;
  switch (binary.getOperatorKind()) {
  case Binary::Add:
    return representable(lhs + rhs);
  case Binary::Subtract:
    return representable(lhs - rhs);
  case Binary::Multiply:
    return representable(lhs * rhs);
  case Binary::Divide:
    return rhs.isZero() ? std::nullopt : representable(lhs.sdiv(rhs));
  case Binary::Mod:
    return rhs.isZero() ? std::nullopt : representable(lhs.srem(rhs));
  default:
    return std::nullopt;
  }
}

Operation *peelValuePreservingConversions(Operation *expression,
                                          bool nonnegative) {
  auto layout =
      [](Operation *operation) -> std::optional<std::pair<uint64_t, bool>> {
    auto type = operation->getAttrOfType<TypeAttr>("semantic_type");
    std::optional<uint64_t> width =
        type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
    if (!width)
      return std::nullopt;
    return std::make_pair(*width, isSignedSemanticType(type.getValue()));
  };
  SmallVector<Operation *> conversions;
  Operation *operand = expression;
  while (isa<semantic::SVConversionExpressionOp>(operand)) {
    SmallVector<Operation *> children = getChildren(operand);
    if (children.size() != 1)
      return expression;
    conversions.push_back(operand);
    operand = children.front();
  }
  Operation *source = operand;
  for (Operation *conversion : llvm::reverse(conversions)) {
    auto from = layout(source), to = layout(conversion);
    if (!from || !to || to->first < from->first)
      return expression;
    if (from->second != to->second &&
        !(to->second ? to->first > from->first : nonnegative))
      return expression;
    source = conversion;
  }
  return operand;
}

static std::optional<APSInt>
getRandomBound(Operation *constraint, function_ref<bool(Operation *)> isBounded,
               function_ref<std::optional<APSInt>(Operation *)> operandBound,
               bool upper) {
  auto lesser = [](std::optional<APSInt> lhs, std::optional<APSInt> rhs) {
    if (!lhs || !rhs)
      return lhs ? lhs : rhs;
    return std::optional<APSInt>(*lhs < *rhs ? *lhs : *rhs);
  };
  auto greater = [](std::optional<APSInt> lhs, std::optional<APSInt> rhs) {
    if (!lhs || !rhs)
      return std::optional<APSInt>();
    return std::optional<APSInt>(*lhs < *rhs ? *rhs : *lhs);
  };
  auto intersect = [&](std::optional<APSInt> lhs, std::optional<APSInt> rhs) {
    if (!lhs || !rhs)
      return lhs ? lhs : rhs;
    return upper ? lesser(lhs, rhs) : greater(lhs, rhs);
  };
  auto unite = [&](std::optional<APSInt> lhs, std::optional<APSInt> rhs) {
    if (!lhs || !rhs)
      return std::optional<APSInt>();
    return upper ? greater(lhs, rhs) : lesser(lhs, rhs);
  };
  std::function<std::optional<APSInt>(Operation *)> expressionBound =
      [&](Operation *expression) -> std::optional<APSInt> {
    SmallVector<Operation *> operands = getChildren(expression);
    if (auto inside = dyn_cast<semantic::SVInsideExpressionOp>(expression)) {
      if (operands.size() < 2 || !isBounded(operands.front()))
        return std::nullopt;
      std::optional<APSInt> bound;
      for (Operation *item : ArrayRef(operands).drop_front()) {
        std::optional<APSInt> value;
        if (auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(item)) {
          SmallVector<Operation *> limits = getChildren(range);
          if (range.getRangeKind() == semantic::SVValueRangeKind::Simple &&
              limits.size() == 2)
            value = operandBound(limits[upper ? 1 : 0]);
        } else {
          value = operandBound(item);
        }
        if (!value)
          return std::nullopt;
        bound = bound ? unite(bound, value) : value;
      }
      return bound;
    }
    auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression);
    if (!binary || operands.size() != 2)
      return std::nullopt;
    using Binary = semantic::SVBinaryOperator;
    Binary kind = binary.getOperatorKind();
    if (kind == Binary::LogicalAnd)
      return intersect(expressionBound(operands[0]),
                       expressionBound(operands[1]));
    if (kind == Binary::LogicalOr)
      return unite(expressionBound(operands[0]), expressionBound(operands[1]));
    // Orient the comparison as operand <op> bounded value.
    bool boundedFirst = isBounded(operands[0]);
    if (!boundedFirst && !isBounded(operands[1]))
      return std::nullopt;
    std::optional<APSInt> value = operandBound(operands[boundedFirst ? 1 : 0]);
    if (!value)
      return std::nullopt;
    if (!boundedFirst) {
      if (kind == Binary::GreaterThanEqual)
        kind = Binary::LessThanEqual;
      else if (kind == Binary::GreaterThan)
        kind = Binary::LessThan;
      else if (kind == Binary::LessThanEqual)
        kind = Binary::GreaterThanEqual;
      else if (kind == Binary::LessThan)
        kind = Binary::GreaterThan;
    }
    switch (kind) {
    case Binary::Equality:
    case Binary::CaseEquality:
      return value;
    case Binary::LessThanEqual:
      return upper ? value : std::nullopt;
    case Binary::GreaterThanEqual:
      return upper ? std::nullopt : value;
    case Binary::LessThan:
      return upper ? std::optional<APSInt>(APSInt(*value - 1, false))
                   : std::nullopt;
    case Binary::GreaterThan:
      return upper ? std::nullopt
                   : std::optional<APSInt>(APSInt(*value + 1, false));
    default:
      return std::nullopt;
    }
  };
  std::function<std::optional<APSInt>(Operation *)> constraintBound =
      [&](Operation *nested) -> std::optional<APSInt> {
    SmallVector<Operation *> children = getChildren(nested);
    if (auto expression = dyn_cast<semantic::SVExpressionConstraintOp>(nested))
      return !expression.getIsSoft() && children.size() == 1
                 ? expressionBound(children.front())
                 : std::nullopt;
    if (isa<semantic::SVConstraintListOp>(nested)) {
      std::optional<APSInt> bound;
      for (Operation *child : children)
        bound = intersect(bound, constraintBound(child));
      return bound;
    }
    // Each branch of an if-else constraint bounds the operand when it
    // applies.
    if (isa<semantic::SVConditionalConstraintOp>(nested) &&
        children.size() == 3)
      return unite(constraintBound(children[1]), constraintBound(children[2]));
    return std::nullopt;
  };
  return constraintBound(constraint);
}

std::optional<APSInt> getRandomUpperBound(
    Operation *constraint, function_ref<bool(Operation *)> isBounded,
    function_ref<std::optional<APSInt>(Operation *)> upperBound) {
  return getRandomBound(constraint, isBounded, upperBound, true);
}

std::optional<APSInt> getRandomLowerBound(
    Operation *constraint, function_ref<bool(Operation *)> isBounded,
    function_ref<std::optional<APSInt>(Operation *)> lowerBound) {
  return getRandomBound(constraint, isBounded, lowerBound, false);
}

std::optional<RandomIntegralBounds> evaluateRandomOperandBounds(
    Operation *expression,
    function_ref<std::optional<RandomIntegralBounds>(Operation *)>
        namedValueBounds,
    function_ref<std::optional<StringRef>(Operation *)> referencedConstant) {
  auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
  std::optional<uint64_t> width =
      type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
  if (!width || *width == 0 || *width > 64)
    return std::nullopt;
  bool isSigned = isSignedSemanticType(type.getValue());
  bool fourState = isFourStateSemanticType(type.getValue());
  RandomIntegralBounds full{
      APSInt(isSigned
                 ? APInt::getSignedMinValue(*width).sext(randomConstantWidth)
                 : APInt(randomConstantWidth, 0),
             false),
      APSInt(isSigned
                 ? APInt::getSignedMaxValue(*width).sext(randomConstantWidth)
                 : APInt::getMaxValue(*width).zext(randomConstantWidth),
             false),
      fourState};
  auto checked = [&](const APSInt &lower, const APSInt &upper,
                     bool mayBeUnknown =
                         false) -> std::optional<RandomIntegralBounds> {
    if (lower > upper)
      return std::nullopt;
    if (lower < full.lower || upper > full.upper) {
      RandomIntegralBounds result = full;
      result.mayBeUnknown = mayBeUnknown;
      return result;
    }
    return RandomIntegralBounds{lower, upper, mayBeUnknown};
  };
  if (getConstantSpelling(expression) || referencedConstant(expression)) {
    auto constant =
        evaluateRandomConstantOperand(expression, referencedConstant);
    return constant ? checked(*constant, *constant) : std::nullopt;
  }
  if (isa<semantic::SVNamedValueExpressionOp>(expression)) {
    auto bounds = namedValueBounds(expression);
    return bounds ? checked(bounds->lower, bounds->upper,
                            fourState || bounds->mayBeUnknown)
                  : std::nullopt;
  }
  SmallVector<Operation *> operands = getChildren(expression);
  auto evaluate = [&](Operation *operand) {
    return evaluateRandomOperandBounds(operand, namedValueBounds,
                                       referencedConstant);
  };
  if (isa<semantic::SVConversionExpressionOp>(expression) &&
      operands.size() == 1) {
    auto bounds = evaluate(operands.front());
    if (!bounds)
      return std::nullopt;
    // Partial unknown payloads may become known numbers outside the interval
    // after X/Z-to-zero conversion. Keep the complete destination domain.
    if (!fourState && bounds->mayBeUnknown)
      return full;
    return checked(bounds->lower, bounds->upper, bounds->mayBeUnknown);
  }
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression);
      unary && operands.size() == 1) {
    auto bounds = evaluate(operands.front());
    if (!bounds)
      return std::nullopt;
    if (!fourState && bounds->mayBeUnknown)
      return full;
    if (unary.getOperatorKind() == semantic::SVUnaryOperator::Plus)
      return checked(bounds->lower, bounds->upper, bounds->mayBeUnknown);
    if (unary.getOperatorKind() == semantic::SVUnaryOperator::Minus)
      return checked(-bounds->upper, -bounds->lower, bounds->mayBeUnknown);
    return full;
  }
  if (auto conditional =
          dyn_cast<semantic::SVConditionalExpressionOp>(expression);
      conditional && conditional.getConditionCount() == 1 &&
      operands.size() == 3) {
    auto predicateType =
        operands.front()->getAttrOfType<TypeAttr>("semantic_type");
    // An ambiguous predicate merges bits rather than choosing one arm. A
    // later two-state conversion clears the merged X/Z bits and can produce
    // values outside the numeric union: a two-state vector cast of X ? 5 : 6
    // yields 4.
    if (!predicateType || isFourStateSemanticType(predicateType.getValue()))
      return full;
    auto lhs = evaluate(operands[1]), rhs = evaluate(operands[2]);
    if (!lhs || !rhs)
      return std::nullopt;
    bool unknown = lhs->mayBeUnknown || rhs->mayBeUnknown;
    return !fourState && unknown
               ? std::optional<RandomIntegralBounds>(full)
               : checked(std::min(lhs->lower, rhs->lower),
                         std::max(lhs->upper, rhs->upper), unknown);
  }
  auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression);
  if (!binary || operands.size() != 2)
    return full;
  auto lhs = evaluate(operands[0]), rhs = evaluate(operands[1]);
  if (!lhs || !rhs)
    return std::nullopt;
  bool unknown = lhs->mayBeUnknown || rhs->mayBeUnknown;
  if (!fourState && unknown)
    return full;
  using Binary = semantic::SVBinaryOperator;
  switch (binary.getOperatorKind()) {
  case Binary::Add:
    return checked(lhs->lower + rhs->lower, lhs->upper + rhs->upper, unknown);
  case Binary::Subtract:
    return checked(lhs->lower - rhs->upper, lhs->upper - rhs->lower, unknown);
  case Binary::Multiply:
  case Binary::Divide: {
    bool divide = binary.getOperatorKind() == Binary::Divide;
    if (divide && rhs->lower <= 0 && rhs->upper >= 0)
      return std::nullopt;
    SmallVector<APSInt, 4> extremes;
    for (const APSInt &left : {lhs->lower, lhs->upper})
      for (const APSInt &right : {rhs->lower, rhs->upper})
        extremes.push_back(divide ? APSInt(left.sdiv(right), false)
                                  : left * right);
    auto limits = std::minmax_element(extremes.begin(), extremes.end());
    return checked(*limits.first, *limits.second, unknown);
  }
  case Binary::Mod: {
    if (rhs->lower <= 0 && rhs->upper >= 0)
      return std::nullopt;
    APSInt magnitude = std::max(APSInt(rhs->lower.abs(), false),
                                APSInt(rhs->upper.abs(), false));
    --magnitude;
    APSInt zero(APInt(randomConstantWidth, 0), false);
    return checked(
        lhs->lower < 0 ? std::max(lhs->lower, APSInt(-magnitude, false)) : zero,
        lhs->upper > 0 ? std::min(lhs->upper, magnitude) : zero, unknown);
  }
  case Binary::LogicalShiftLeft:
  case Binary::ArithmeticShiftLeft:
  case Binary::LogicalShiftRight:
  case Binary::ArithmeticShiftRight: {
    if (rhs->lower != rhs->upper || rhs->lower < 0)
      return full;
    if (rhs->upper >= *width)
      return full;
    unsigned shift = rhs->upper.getZExtValue();
    if (binary.getOperatorKind() == Binary::LogicalShiftLeft ||
        binary.getOperatorKind() == Binary::ArithmeticShiftLeft)
      return checked(APSInt(lhs->lower.shl(shift), false),
                     APSInt(lhs->upper.shl(shift), false), unknown);
    if (binary.getOperatorKind() == Binary::LogicalShiftRight &&
        lhs->lower.isNegative())
      return full;
    return checked(APSInt(lhs->lower.ashr(shift), false),
                   APSInt(lhs->upper.ashr(shift), false), unknown);
  }
  case Binary::BinaryAnd: {
    const RandomIntegralBounds *mask = rhs->lower == rhs->upper   ? &*rhs
                                       : lhs->lower == lhs->upper ? &*lhs
                                                                  : nullptr;
    if (mask && !mask->upper.isNegative())
      return checked(APSInt(APInt(randomConstantWidth, 0), false), mask->upper,
                     unknown);
    return full;
  }
  default:
    return full;
  }
}

namespace {

/// Requires that an element that a constraint reads exists, unless another
/// operand decides the constraint whatever the element is.
///
/// IEEE 1800-2023 18.5.12 makes an index out of bounds an evaluation error,
/// and its Figure 18-3 defines how `&&`, `||` and `!` combine one with other
/// values. That speaks of guards, which are evaluated before the solution. The
/// same rules decide here whether one candidate solution makes a constraint
/// TRUE, as the language does not define an index that is itself random.
class ElementReadGuard {
public:
  /// The condition under which the elements that a select reads exist, or null
  /// if the select needs none.
  using ReadCondition = function_ref<FailureOr<Operation *>(Operation *)>;

  ElementReadGuard(ReadCondition readCondition,
                   SmallVectorImpl<OwningOpRef<Operation *>> &retired,
                   Builder &builder)
      : readCondition(readCondition), retired(retired), builder(builder) {}

  /// Guard the constraints in `root`, which can become a list around it.
  LogicalResult guard(Operation *&root);

private:
  static bool isDeclarative(Operation *op) {
    return op->hasTrait<talos::ir::OpTrait::SemanticDeclarativeNode>();
  }
  static bool isBinary(Operation *op, semantic::SVBinaryOperator kind) {
    auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(op);
    return binary && binary.getOperatorKind() == kind;
  }
  static bool isConnective(Operation *op) {
    using Binary = semantic::SVBinaryOperator;
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op))
      return unary.getOperatorKind() == semantic::SVUnaryOperator::LogicalNot;
    return isBinary(op, Binary::LogicalAnd) ||
           isBinary(op, Binary::LogicalOr) ||
           isBinary(op, Binary::LogicalImplication);
  }
  static bool isSelect(Operation *op) {
    return isa<semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp>(op);
  }
  /// Whether `op` selects one of two operands by a condition.
  static bool isSelection(Operation *op) {
    auto conditional = dyn_cast<semantic::SVConditionalExpressionOp>(op);
    return conditional && conditional.getConditionCount() == 1 &&
           conditional.getConditionPatternFlags() == ArrayRef<int64_t>{0} &&
           getChildren(op).size() == 3;
  }

  SmallVector<NamedAttribute> bitAttributes() {
    Type type =
        semantic::IntegralType::get(builder.getContext(), 1, false, false, 0, 0,
                                    semantic::SVIntegralFlavor::Bit);
    return {builder.getNamedAttr("semantic_type", TypeAttr::get(type)),
            builder.getNamedAttr("is_signed", builder.getBoolAttr(false))};
  }
  Operation *binary(semantic::SVBinaryOperator kind, Operation *left,
                    Operation *right) {
    SmallVector<NamedAttribute> attributes = bitAttributes();
    attributes.push_back(builder.getNamedAttr(
        "operator_kind",
        semantic::SVBinaryOperatorAttr::get(builder.getContext(), kind)));
    return create(semantic::SVBinaryExpressionOp::getOperationName(),
                  left->getLoc(), left->getAttr("node_id"), attributes,
                  {left, right});
  }
  Operation *conjunction(Operation *left, Operation *right) {
    return binary(semantic::SVBinaryOperator::LogicalAnd, left, right);
  }
  Operation *disjunction(Operation *left, Operation *right) {
    return binary(semantic::SVBinaryOperator::LogicalOr, left, right);
  }
  Operation *negation(Operation *operand) {
    SmallVector<NamedAttribute> attributes = bitAttributes();
    attributes.push_back(builder.getNamedAttr(
        "operator_kind",
        semantic::SVUnaryOperatorAttr::get(
            builder.getContext(), semantic::SVUnaryOperator::LogicalNot)));
    return create(semantic::SVUnaryExpressionOp::getOperationName(),
                  operand->getLoc(), operand->getAttr("node_id"), attributes,
                  {operand});
  }
  Operation *constraint(Operation *condition, bool isSoft) {
    return create(
        semantic::SVExpressionConstraintOp::getOperationName(),
        condition->getLoc(), condition->getAttr("node_id"),
        {builder.getNamedAttr("is_soft", builder.getBoolAttr(isSoft))},
        {condition});
  }

  FailureOr<bool> needsCondition(Operation *expression);
  LogicalResult collect(Operation *expression,
                        SmallVectorImpl<Operation *> &conditions);
  FailureOr<Operation *> evaluatesTo(Operation *expression, bool value);
  LogicalResult require(Operation *expression,
                        SmallVectorImpl<Operation *> &conditions);
  void attach(Operation *&root, Operation *constraint,
              SmallVector<Operation *> conditions);

  ReadCondition readCondition;
  SmallVectorImpl<OwningOpRef<Operation *>> &retired;
  Builder &builder;
};

} // namespace

FailureOr<bool> ElementReadGuard::needsCondition(Operation *expression) {
  bool needed = false;
  WalkResult result = expression->walk([&](Operation *select) {
    if (!isSelect(select))
      return WalkResult::advance();
    FailureOr<Operation *> condition = readCondition(select);
    if (failed(condition))
      return WalkResult::interrupt();
    if (*condition) {
      needed = true;
      (*condition)->destroy();
    }
    return WalkResult::advance();
  });
  if (result.wasInterrupted())
    return failure();
  return needed;
}

/// Append the conditions under which `expression` has a value, those of an
/// operand before the one of the select that reads it.
LogicalResult
ElementReadGuard::collect(Operation *expression,
                          SmallVectorImpl<Operation *> &conditions) {
  if (isConnective(expression)) {
    FailureOr<bool> needed = needsCondition(expression);
    if (failed(needed) || !*needed)
      return needed;
    FailureOr<Operation *> holds = evaluatesTo(expression, true);
    if (failed(holds))
      return failure();
    FailureOr<Operation *> fails = evaluatesTo(expression, false);
    if (failed(fails)) {
      (*holds)->destroy();
      return failure();
    }
    conditions.push_back(disjunction(*holds, *fails));
    return success();
  }
  SmallVector<Operation *> operands = getChildren(expression);
  if (isSelection(expression)) {
    if (failed(collect(operands[0], conditions)))
      return failure();
    // Only the selected operand is evaluated (11.4.11).
    for (bool selected : {true, false}) {
      SmallVector<Operation *> armConditions;
      LogicalResult result = collect(operands[selected ? 1 : 2], armConditions);
      for (Operation *condition : armConditions) {
        Operation *skipped = operands[0]->clone();
        if (selected)
          skipped = negation(skipped);
        conditions.push_back(disjunction(skipped, condition));
      }
      if (failed(result))
        return failure();
    }
    return success();
  }
  for (Operation *operand : operands)
    if (failed(collect(operand, conditions)))
      return failure();
  if (!isSelect(expression))
    return success();
  FailureOr<Operation *> condition = readCondition(expression);
  if (failed(condition))
    return failure();
  if (*condition)
    conditions.push_back(*condition);
  return success();
}

/// An expression that is TRUE if `expression` evaluates to `value` without an
/// error, and FALSE otherwise.
FailureOr<Operation *> ElementReadGuard::evaluatesTo(Operation *expression,
                                                     bool value) {
  using Binary = semantic::SVBinaryOperator;
  if (isConnective(expression)) {
    SmallVector<Operation *> operands = getChildren(expression);
    if (operands.size() == 1)
      return evaluatesTo(operands[0], !value);
    // An implication is a disjunction with its first operand negated.
    bool isImplication = isBinary(expression, Binary::LogicalImplication);
    FailureOr<Operation *> left =
        evaluatesTo(operands[0], isImplication ? !value : value);
    if (failed(left))
      return failure();
    FailureOr<Operation *> right = evaluatesTo(operands[1], value);
    if (failed(right)) {
      (*left)->destroy();
      return failure();
    }
    bool isAnd = isBinary(expression, Binary::LogicalAnd);
    return isAnd == value ? conjunction(*left, *right)
                          : disjunction(*left, *right);
  }
  SmallVector<Operation *> conditions;
  if (failed(collect(expression, conditions))) {
    for (Operation *condition : conditions)
      condition->destroy();
    return failure();
  }
  Operation *result = expression->clone();
  if (!value)
    result = negation(result);
  for (Operation *condition : llvm::reverse(conditions))
    result = conjunction(condition, result);
  return result;
}

/// Append the conditions that a relation needs to hold. A part that can hold
/// without some of its reads is replaced instead.
LogicalResult
ElementReadGuard::require(Operation *expression,
                          SmallVectorImpl<Operation *> &conditions) {
  if (isBinary(expression, semantic::SVBinaryOperator::LogicalAnd)) {
    for (Operation *operand : getChildren(expression))
      if (failed(require(operand, conditions)))
        return failure();
    return success();
  }
  if (!isConnective(expression))
    return collect(expression, conditions);
  FailureOr<bool> needed = needsCondition(expression);
  if (failed(needed) || !*needed)
    return needed;
  FailureOr<Operation *> holds = evaluatesTo(expression, true);
  if (failed(holds))
    return failure();
  expression->getBlock()->getOperations().insert(expression->getIterator(),
                                                 *holds);
  expression->remove();
  retired.emplace_back(expression);
  return success();
}

/// Make `constraint` require `conditions`.
void ElementReadGuard::attach(Operation *&root, Operation *constraint,
                              SmallVector<Operation *> conditions) {
  // A soft constraint prefers valid reads instead of requiring them, so it
  // never forces an index or a size, and the call discards it if they cannot
  // be valid (18.5.13.1).
  auto expression = dyn_cast<semantic::SVExpressionConstraintOp>(constraint);
  bool isSoft = expression && expression.getIsSoft();
  bool isDistribution = expression && isa<semantic::SVDistExpressionOp>(
                                          getChildren(expression).front());
  if (isSoft && !isDistribution) {
    Operation *relation = getChildren(expression).front();
    relation->remove();
    for (Operation *condition : llvm::reverse(conditions))
      relation = conjunction(condition, relation);
    expression->getRegion(0).front().push_back(relation);
    return;
  }
  // A distribution must stay the whole expression. Next to a soft one, the
  // preference for valid reads is a soft constraint too. If the call discards
  // that one, the distribution weighs a value that nobody can see, or it is
  // discarded as well.
  SmallVector<Operation *> members;
  for (Operation *condition : conditions)
    members.push_back(this->constraint(condition, isSoft));
  Operation *list =
      create(semantic::SVConstraintListOp::getOperationName(),
             constraint->getLoc(), constraint->getAttr("node_id"),
             {builder.getNamedAttr(
                 "item_count", builder.getI64IntegerAttr(members.size() + 1))},
             members);
  constraint->getBlock()->getOperations().insert(constraint->getIterator(),
                                                 list);
  constraint->moveBefore(&list->getRegion(0).front(),
                         list->getRegion(0).front().end());
  if (root == constraint)
    root = list;
}

LogicalResult ElementReadGuard::guard(Operation *&root) {
  // Ordering constraints read no values.
  SmallVector<Operation *> constraints;
  root->walk([&](Operation *nested) {
    if (isDeclarative(nested) &&
        !isa<semantic::SVSolveBeforeConstraintOp,
             semantic::SVDisableSoftConstraintOp>(nested))
      constraints.push_back(nested);
  });
  for (Operation *constraint : constraints) {
    bool isExpression = isa<semantic::SVExpressionConstraintOp>(constraint);
    SmallVector<Operation *> conditions;
    for (Operation *operand : getChildren(constraint)) {
      if (isDeclarative(operand))
        continue;
      bool isRelation =
          isExpression && !isa<semantic::SVDistExpressionOp>(operand);
      if (failed(isRelation ? require(operand, conditions)
                            : collect(operand, conditions))) {
        for (Operation *condition : conditions)
          condition->destroy();
        return failure();
      }
    }
    if (!conditions.empty())
      attach(root, constraint, std::move(conditions));
  }
  return success();
}

/// Guard the element reads of one constraint of expandRandomContainerShadows.
/// `retired` receives the replaced operations.
static LogicalResult guardRandomContainerElements(
    Operation *&root,
    const llvm::DenseMap<Operation *, RandomContainerShadow> &shadows,
    SmallVectorImpl<OwningOpRef<Operation *>> &retired, Builder &builder) {
  MLIRContext *context = builder.getContext();
  Type bitType = semantic::IntegralType::get(context, 1, false, false, 0, 0,
                                             semantic::SVIntegralFlavor::Bit);
  // `index < size()` compared as unsigned, so that a negative index is
  // invalid too.
  auto createValidity = [&](Operation *index, Operation *sizeCall,
                            Attribute nodeID) -> FailureOr<Operation *> {
    Location location = index->getLoc();
    auto indexType = index->getAttrOfType<TypeAttr>("semantic_type");
    std::optional<uint64_t> indexWidth =
        indexType ? getSemanticPackedWidth(indexType.getValue()) : std::nullopt;
    if (!indexWidth || *indexWidth > 64) {
      emitError(getSemanticLocation(index))
          << "an element index of a random dynamic array or queue must be an "
             "integral value no wider than 64 bits";
      return failure();
    }
    unsigned width = *indexWidth <= 32 ? 32 : 64;
    Type compareType = semantic::IntegralType::get(
        context, width, false, false, width - 1, 0,
        width == 32 ? semantic::SVIntegralFlavor::Int
                    : semantic::SVIntegralFlavor::LongInt);
    auto convert = [&](Operation *operand) {
      return create(
          semantic::SVConversionExpressionOp::getOperationName(), location,
          nodeID,
          {builder.getNamedAttr("semantic_type", TypeAttr::get(compareType)),
           builder.getNamedAttr("is_signed", builder.getBoolAttr(false)),
           builder.getNamedAttr("is_implicit", builder.getBoolAttr(true))},
          {operand});
    };
    Operation *compare = create(
        semantic::SVBinaryExpressionOp::getOperationName(), location, nodeID,
        {builder.getNamedAttr("semantic_type", TypeAttr::get(bitType)),
         builder.getNamedAttr("is_signed", builder.getBoolAttr(false)),
         builder.getNamedAttr(
             "operator_kind",
             semantic::SVBinaryOperatorAttr::get(
                 context, semantic::SVBinaryOperator::LessThan))},
        {convert(index->clone()), convert(sizeCall->clone())});
    return compare;
  };
  // The constraint that creates each element read requires its validity.
  auto readCondition = [&](Operation *select) -> FailureOr<Operation *> {
    SmallVector<Operation *> children = getChildren(select);
    auto shadow =
        children.size() == 2 ? shadows.find(children.front()) : shadows.end();
    if (shadow == shadows.end())
      return static_cast<Operation *>(nullptr);
    return createValidity(children[1], shadow->second.sizeCall,
                          select->getAttr("node_id"));
  };
  if (failed(ElementReadGuard(readCondition, retired, builder).guard(root)))
    return failure();

  SmallVector<semantic::SVForeachConstraintOp> loops;
  SmallVector<semantic::SVUniquenessConstraintOp> uniques;
  root->walk([&](Operation *nested) {
    if (auto loop = dyn_cast<semantic::SVForeachConstraintOp>(nested)) {
      SmallVector<Operation *> children = getChildren(loop);
      if (!children.empty() && shadows.contains(children.front()))
        loops.push_back(loop);
    } else if (auto unique =
                   dyn_cast<semantic::SVUniquenessConstraintOp>(nested)) {
      if (llvm::any_of(getChildren(unique), [&](Operation *member) {
            return shadows.contains(member);
          }))
        uniques.push_back(unique);
    }
  });

  Type ordinalType = semantic::IntegralType::get(
      context, 32, true, false, 31, 0, semantic::SVIntegralFlavor::Int);
  auto createOrdinal = [&](uint64_t ordinal, Location location,
                           Attribute nodeID) {
    return create(
        semantic::SVIntegerLiteralOp::getOperationName(), location, nodeID,
        {builder.getNamedAttr("semantic_type", TypeAttr::get(ordinalType)),
         builder.getNamedAttr("is_signed", builder.getBoolAttr(true)),
         builder.getNamedAttr("constant_value",
                              builder.getStringAttr(std::to_string(ordinal)))},
        {});
  };

  // IEEE 1800-2023 18.5.4: the members of a uniqueness group are its
  // singular variables and the leaf elements of its arrays, so a container
  // contributes the elements below its size. The other members keep their
  // own group; each element must differ from them and from every other
  // element that exists.
  for (semantic::SVUniquenessConstraintOp unique : uniques) {
    Location location = unique.getLoc();
    Attribute nodeID = unique->getAttr("node_id");
    SmallVector<Operation *> members = getChildren(unique);
    SmallVector<Operation *> others;
    struct Element {
      Operation *reference;
      uint64_t ordinal;
    };
    SmallVector<Element> elements;
    for (Operation *member : members) {
      auto shadow = shadows.find(member);
      if (shadow == shadows.end()) {
        others.push_back(member);
        continue;
      }
      for (uint64_t ordinal = 0; ordinal != shadow->second.count; ++ordinal)
        elements.push_back({member, ordinal});
    }
    auto createElement = [&](const Element &element) {
      auto type = cast<semantic::RangedUnpackedArrayType>(
          element.reference->getAttrOfType<TypeAttr>("semantic_type")
              .getValue());
      return create(semantic::SVElementSelectExpressionOp::getOperationName(),
                    location, nodeID,
                    {builder.getNamedAttr(
                        "semantic_type", TypeAttr::get(type.getElementType()))},
                    {element.reference->clone(),
                     createOrdinal(element.ordinal, location, nodeID)});
    };
    auto createUnique = [&](ArrayRef<Operation *> group) {
      NamedAttrList attributes(unique->getAttrs());
      attributes.erase("node_id");
      attributes.set("item_count", builder.getI64IntegerAttr(group.size()));
      return create(semantic::SVUniquenessConstraintOp::getOperationName(),
                    location, nodeID, attributes.getAttrs(), group);
    };
    // `ordinal < size()` of an element, then `guard -> body`.
    auto guarded = [&](const Element &element,
                       Operation *body) -> FailureOr<Operation *> {
      FailureOr<Operation *> condition =
          createValidity(createOrdinal(element.ordinal, location, nodeID),
                         shadows.at(element.reference).sizeCall, nodeID);
      if (failed(condition)) {
        body->destroy();
        return failure();
      }
      return create(semantic::SVImplicationConstraintOp::getOperationName(),
                    location, nodeID, {}, {*condition, body});
    };
    SmallVector<Operation *> constraints;
    auto destroyConstraints = [&] {
      for (Operation *constraint : constraints)
        constraint->destroy();
    };
    if (!others.empty())
      constraints.push_back(createUnique(llvm::map_to_vector(
          others, [](Operation *other) { return other->clone(); })));
    for (auto [index, element] : llvm::enumerate(elements)) {
      if (!others.empty()) {
        SmallVector<Operation *> group{createElement(element)};
        for (Operation *other : others)
          group.push_back(other->clone());
        FailureOr<Operation *> constraint =
            guarded(element, createUnique(group));
        if (failed(constraint)) {
          destroyConstraints();
          return failure();
        }
        constraints.push_back(*constraint);
      }
      // A later element of the same container exists only if this one does.
      for (const Element &earlier : ArrayRef(elements).take_front(index)) {
        FailureOr<Operation *> constraint = guarded(
            element,
            createUnique({createElement(earlier), createElement(element)}));
        if (succeeded(constraint) && earlier.reference != element.reference)
          constraint = guarded(earlier, *constraint);
        if (failed(constraint)) {
          destroyConstraints();
          return failure();
        }
        constraints.push_back(*constraint);
      }
    }
    Operation *list = create(
        semantic::SVConstraintListOp::getOperationName(), location, nodeID,
        {builder.getNamedAttr("item_count",
                              builder.getI64IntegerAttr(constraints.size()))},
        constraints);
    unique->getBlock()->getOperations().insert(unique->getIterator(), list);
    if (root == unique.getOperation())
      root = list;
    unique->remove();
    retired.emplace_back(unique);
  }

  for (semantic::SVForeachConstraintOp loop : loops) {
    SmallVector<Operation *> children = getChildren(loop);
    const RandomContainerShadow &shadow = shadows.at(children.front());
    ArrayAttr dimensions = loop.getLoopDimensions();
    auto first = dimensions.empty() ? DictionaryAttr()
                                    : dyn_cast<DictionaryAttr>(dimensions[0]);
    if (!first || children.size() != 2) {
      emitError(getSemanticLocation(loop))
          << "foreach constraint metadata is malformed";
      return failure();
    }
    NamedAttrList range(first);
    range.set(foreach_metadata::hasStaticRange, builder.getBoolAttr(true));
    range.set(foreach_metadata::left, builder.getI64IntegerAttr(0));
    range.set(
        foreach_metadata::right,
        builder.getI64IntegerAttr(static_cast<int64_t>(shadow.count) - 1));
    SmallVector<Attribute> updated(dimensions.begin(), dimensions.end());
    updated[0] = range.getDictionary(context);
    loop.setLoopDimensionsAttr(builder.getArrayAttr(updated));
    auto iterator = first.getAs<BoolAttr>(foreach_metadata::hasIterator);
    if (!iterator || !iterator.getValue())
      continue;
    auto symbol = first.getAs<SymbolRefAttr>(foreach_metadata::iteratorSymbol);
    auto path = first.getAs<StringAttr>(foreach_metadata::iteratorPath);
    auto type = first.getAs<TypeAttr>(foreach_metadata::iteratorType);
    if (!symbol || !path || !type) {
      emitError(getSemanticLocation(loop))
          << "foreach constraint metadata is malformed";
      return failure();
    }
    Attribute nodeID = loop->getAttr("node_id");
    Operation *index =
        create(semantic::SVNamedValueExpressionOp::getOperationName(),
               loop.getLoc(), nodeID,
               {builder.getNamedAttr("semantic_type", type),
                builder.getNamedAttr(
                    "is_signed",
                    builder.getBoolAttr(isSignedSemanticType(type.getValue()))),
                builder.getNamedAttr("referenced_symbol", symbol),
                builder.getNamedAttr("referenced_path", path)},
               {});
    // The guard of an element instance is its index being below size().
    FailureOr<Operation *> condition =
        createValidity(index, shadow.sizeCall, nodeID);
    index->destroy();
    if (failed(condition))
      return failure();
    Operation *body = children.back();
    Operation *implication =
        create(semantic::SVImplicationConstraintOp::getOperationName(),
               loop.getLoc(), nodeID, {}, {});
    body->getBlock()->getOperations().insert(body->getIterator(), implication);
    Block &implicationBody = implication->getRegion(0).front();
    implicationBody.push_back(*condition);
    body->moveBefore(&implicationBody, implicationBody.end());
  }
  return success();
}

LogicalResult expandRandomContainerShadows(
    MutableArrayRef<Operation *> roots,
    const llvm::DenseMap<Operation *, RandomContainerShadow> &shadows,
    Builder &builder) {
  // `shadows` names operations by address, both the references and the size()
  // calls. Keep the replaced ones alive until its last use, so that no new
  // operation takes the address of one.
  SmallVector<OwningOpRef<Operation *>> retired;
  if (failed(expandRandomArrayReductions(roots, &shadows, &retired, builder)))
    return failure();
  for (Operation *&root : roots)
    if (failed(guardRandomContainerElements(root, shadows, retired, builder)))
      return failure();
  return success();
}

/// The declared bounds of a fixed unpacked array type.
static std::optional<std::pair<int64_t, int64_t>> getArrayBounds(Type type) {
  if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
    return std::make_pair(array.getLeft(), array.getRight());
  if (auto array = dyn_cast<semantic::UnpackedArrayType>(type))
    return std::make_pair(int64_t{0},
                          static_cast<int64_t>(array.getSize()) - 1);
  return std::nullopt;
}

LogicalResult
guardRandomArrayIndices(MutableArrayRef<Operation *> roots,
                        function_ref<bool(Operation *)> isShadowReference,
                        function_ref<bool(Operation *)> isRandomRead,
                        Builder &builder) {
  MLIRContext *context = builder.getContext();
  auto readCondition = [&](Operation *select) -> FailureOr<Operation *> {
    Operation *none = nullptr;
    SmallVector<Operation *> children = getChildren(select);
    auto slice = dyn_cast<semantic::SVRangeSelectExpressionOp>(select);
    auto arrayType = children.size() == (slice ? 3u : 2u)
                         ? children[0]->getAttrOfType<TypeAttr>("semantic_type")
                         : TypeAttr{};
    auto bounds =
        arrayType ? getArrayBounds(arrayType.getValue()) : std::nullopt;
    if (!bounds || isShadowReference(children[0]))
      return none;
    Operation *index = children[1];
    WalkResult random = index->walk([&](Operation *node) {
      return isRandomRead(node) ? WalkResult::interrupt()
                                : WalkResult::advance();
    });
    auto type = index->getAttrOfType<TypeAttr>("semantic_type");
    std::optional<uint64_t> width =
        type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
    if (!random.wasInterrupted() || !width)
      return none;
    int64_t low = std::min(bounds->first, bounds->second);
    int64_t high = std::max(bounds->first, bounds->second);
    // The first index of a slice leaves room for its other elements.
    if (slice &&
        slice.getSelectionKind() != semantic::SVRangeSelectionKind::Simple) {
      std::optional<APSInt> count = evaluateRandomConstantOperand(
          children[2], [](Operation *) { return std::nullopt; });
      if (!count || *count < 1 || *count > high - low + 1)
        return none;
      int64_t others = count->getSExtValue() - 1;
      if (slice.getSelectionKind() == semantic::SVRangeSelectionKind::IndexedUp)
        high -= others;
      else
        low += others;
    }
    // An index that is never out of bounds needs no condition.
    auto range = evaluateRandomOperandBounds(
        index,
        [](Operation *) -> std::optional<RandomIntegralBounds> {
          return std::nullopt;
        },
        [](Operation *) -> std::optional<StringRef> { return std::nullopt; });
    bool checkLow = !range || range->lower < low;
    bool checkHigh = !range || range->upper > high;
    // The index and both bounds have the same value in this type.
    bool isInt = *width <= 32 && isSignedSemanticType(type.getValue()) &&
                 llvm::isInt<32>(low) && llvm::isInt<32>(high);
    unsigned compareWidth = isInt ? 32 : std::max<uint64_t>(64, *width) + 1;
    Type compareType = semantic::IntegralType::get(
        context, compareWidth, true, false, compareWidth - 1, 0,
        isInt ? semantic::SVIntegralFlavor::Int
              : semantic::SVIntegralFlavor::Bit);
    Type bitType = semantic::IntegralType::get(context, 1, false, false, 0, 0,
                                               semantic::SVIntegralFlavor::Bit);
    auto node = [&](StringRef name, Type nodeType, NamedAttribute attribute,
                    ArrayRef<Operation *> operands) {
      return create(
          name, select->getLoc(), select->getAttr("node_id"),
          {builder.getNamedAttr("semantic_type", TypeAttr::get(nodeType)),
           builder.getNamedAttr("is_signed",
                                builder.getBoolAttr(nodeType != bitType)),
           attribute},
          operands);
    };
    auto operation = [&](semantic::SVBinaryOperator kind, Operation *left,
                         Operation *right) {
      return node(semantic::SVBinaryExpressionOp::getOperationName(), bitType,
                  builder.getNamedAttr(
                      "operator_kind",
                      semantic::SVBinaryOperatorAttr::get(context, kind)),
                  {left, right});
    };
    auto compare = [&](semantic::SVBinaryOperator kind, int64_t bound) {
      Operation *left = node(
          semantic::SVConversionExpressionOp::getOperationName(), compareType,
          builder.getNamedAttr("is_implicit", builder.getBoolAttr(true)),
          {index->clone()});
      Operation *right = node(
          semantic::SVIntegerLiteralOp::getOperationName(), compareType,
          builder.getNamedAttr("constant_value",
                               builder.getStringAttr(std::to_string(bound))),
          {});
      return operation(kind, left, right);
    };
    using Binary = semantic::SVBinaryOperator;
    Operation *above =
        checkLow ? compare(Binary::GreaterThanEqual, low) : nullptr;
    Operation *below =
        checkHigh ? compare(Binary::LessThanEqual, high) : nullptr;
    if (above && below)
      return operation(Binary::LogicalAnd, above, below);
    return above ? above : below;
  };
  SmallVector<OwningOpRef<Operation *>> retired;
  ElementReadGuard guard(readCondition, retired, builder);
  for (Operation *&root : roots)
    if (failed(guard.guard(root)))
      return failure();
  return success();
}

static bool isPathExpression(Operation *op) {
  return isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(op);
}

bool isConstraintQuery(Operation *expression) {
  auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
  return call && call.getIsSystemCall() &&
         llvm::StringSwitch<bool>(call.getCalleeName())
             .Cases({"$bits", "$size", "$left", "$right", "$low", "$high",
                     "$increment", "$dimensions", "$unpacked_dimensions"},
                    true)
             .Default(false);
}

LogicalResult resolveConstraintQueries(Operation *root, Builder &builder) {
  SmallVector<semantic::SVCallExpressionOp> queries;
  root->walk<WalkOrder::PreOrder>([&](Operation *expression) {
    if (!isConstraintQuery(expression))
      return WalkResult::advance();
    // The operand is not evaluated (IEEE 1800-2023 20.6.2, 20.7).
    queries.push_back(cast<semantic::SVCallExpressionOp>(expression));
    return WalkResult::skip();
  });
  for (semantic::SVCallExpressionOp call : queries) {
    StringRef name = call.getCalleeName();
    SmallVector<Operation *> operands = getChildren(call);
    auto type =
        operands.empty()
            ? TypeAttr{}
            : operands.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!type)
      continue;
    auto literal = [&](StringRef value) {
      return create(
          semantic::SVIntegerLiteralOp::getOperationName(), call.getLoc(),
          call->getAttr("node_id"),
          {builder.getNamedAttr("semantic_type",
                                call->getAttr("semantic_type")),
           builder.getNamedAttr("is_signed", call->getAttr("is_signed")),
           builder.getNamedAttr("constant_value",
                                builder.getStringAttr(value))},
          {});
    };
    auto replace = [&](Operation *replacement) {
      call->getBlock()->getOperations().insert(call->getIterator(),
                                               replacement);
      call->erase();
    };
    if (auto value = call->getAttrOfType<StringAttr>(foldedConstantAttrName)) {
      replace(literal(value.getValue()));
      continue;
    }
    if (name == "$bits") {
      if (auto width = getSemanticBitstreamWidth(type.getValue());
          width && operands.size() == 1)
        replace(literal(std::to_string(*width)));
      continue;
    }
    auto dimensions = getArrayQueryDimensions(call, type.getValue());
    if (failed(dimensions))
      return failure();
    if (name == "$dimensions" || name == "$unpacked_dimensions") {
      size_t count =
          name == "$dimensions"
              ? dimensions->size()
              : llvm::find_if(*dimensions,
                              [](const SemanticDimension &dimension) {
                                return !dimension.unpacked;
                              }) -
                    dimensions->begin();
      replace(literal(std::to_string(count)));
      continue;
    }
    size_t index = 0;
    if (operands.size() == 2) {
      auto selected = evaluateRandomConstantOperand(
          operands[1], [](Operation *) { return std::nullopt; });
      if (!selected || *selected < 1 || *selected > dimensions->size())
        continue;
      index = selected->getZExtValue() - 1;
    }
    if (index >= dimensions->size())
      continue;
    const SemanticDimension &dimension = (*dimensions)[index];
    if (auto value = evaluateFixedArrayQuery(name, dimension)) {
      replace(literal(std::to_string(value->getSExtValue())));
      continue;
    }
    bool sequential = dimension.kind == SemanticDimensionKind::DynamicArray ||
                      dimension.kind == SemanticDimensionKind::Queue;
    if (index != 0 ||
        !(sequential ||
          (name == "$size" &&
           dimension.kind == SemanticDimensionKind::AssociativeArray)))
      continue;
    if (name == "$left" || name == "$low") {
      replace(literal("0"));
      continue;
    }
    if (name == "$increment") {
      replace(literal("-1"));
      continue;
    }
    if (operands.size() == 2) {
      operands[1]->erase();
      call.setArgumentCount(1);
      call.setDefaultedArguments(ArrayRef<int64_t>{0});
    }
    // The method returns an int, the system function an integer (20.7).
    NamedAttribute resultType =
        builder.getNamedAttr("semantic_type", call->getAttr("semantic_type"));
    NamedAttribute resultSign =
        builder.getNamedAttr("is_signed", call->getAttr("is_signed"));
    Operation *method = call->clone();
    auto size = cast<semantic::SVCallExpressionOp>(method);
    size.setCalleeName("size");
    size.setIsBuiltinMethod(true);
    size->setAttr("semantic_type",
                  TypeAttr::get(semantic::IntegralType::get(
                      builder.getContext(), 32, true, false, 31, 0,
                      semantic::SVIntegralFlavor::Int)));
    Operation *result =
        create(semantic::SVConversionExpressionOp::getOperationName(),
               call.getLoc(), call->getAttr("node_id"),
               {resultType, resultSign,
                builder.getNamedAttr("is_implicit", builder.getBoolAttr(true))},
               {method});
    if (name != "$size")
      result = create(
          semantic::SVBinaryExpressionOp::getOperationName(), call.getLoc(),
          call->getAttr("node_id"),
          {resultType, resultSign,
           builder.getNamedAttr("operator_kind",
                                semantic::SVBinaryOperatorAttr::get(
                                    builder.getContext(),
                                    semantic::SVBinaryOperator::Subtract))},
          {result, literal("1")});
    replace(result);
  }
  return success();
}

void replaceInvalidVariableUses(Operation *root,
                                function_ref<bool(Operation *)> isInvalid,
                                Builder &builder) {
  SmallVector<semantic::SVDisableSoftConstraintOp> disables;
  root->walk([&](semantic::SVDisableSoftConstraintOp disable) {
    if (disable != root && isInvalid(getChildren(disable).front()))
      disables.push_back(disable);
  });
  for (semantic::SVDisableSoftConstraintOp disable : disables) {
    disable->getBlock()->getOperations().insert(
        disable->getIterator(),
        create(semantic::SVConstraintListOp::getOperationName(),
               disable.getLoc(), disable->getAttr("node_id"), {}, {}));
    disable->erase();
  }
  SmallVector<semantic::SVDistExpressionOp> distributions;
  root->walk([&](semantic::SVDistExpressionOp dist) {
    WalkResult invalid = getChildren(dist).front()->walk([&](Operation *node) {
      return isInvalid(node) ? WalkResult::interrupt() : WalkResult::advance();
    });
    if (invalid.wasInterrupted())
      distributions.push_back(dist);
  });
  for (semantic::SVDistExpressionOp dist : distributions) {
    Operation *value = getChildren(dist).front();
    Operation *comparison = create(
        semantic::SVBinaryExpressionOp::getOperationName(), dist.getLoc(),
        dist->getAttr("node_id"),
        {builder.getNamedAttr("semantic_type", dist->getAttr("semantic_type")),
         builder.getNamedAttr("is_signed", builder.getBoolAttr(false)),
         builder.getNamedAttr(
             "operator_kind",
             semantic::SVBinaryOperatorAttr::get(
                 builder.getContext(), semantic::SVBinaryOperator::Equality))},
        {value->clone(), value->clone()});
    dist->getBlock()->getOperations().insert(dist->getIterator(), comparison);
    dist->erase();
  }
}

bool selectsMissingElement(
    Operation *member,
    function_ref<std::optional<APSInt>(Operation *)> evaluate) {
  for (Operation *node = member; isPathExpression(node);
       node = getChildren(node).front()) {
    if (node == member || !isa<semantic::SVElementSelectExpressionOp>(node))
      continue;
    SmallVector<Operation *> parts = getChildren(node);
    auto type = parts.front()->getAttrOfType<TypeAttr>("semantic_type");
    auto bounds = type ? getArrayBounds(type.getValue()) : std::nullopt;
    std::optional<APSInt> index =
        bounds && parts.size() == 2 ? evaluate(parts.back()) : std::nullopt;
    if (index && (*index < std::min(bounds->first, bounds->second) ||
                  *index > std::max(bounds->first, bounds->second)))
      return true;
  }
  return false;
}

LogicalResult expandRandomObjectSelections(
    Operation *root, function_ref<bool(Operation *)> isObjectArray,
    function_ref<bool(Operation *)> isRandomMember,
    function_ref<bool(Operation *)> isRandomRead,
    function_ref<std::optional<APSInt>(Operation *)> evaluate,
    Builder &builder) {
  MLIRContext *context = builder.getContext();
  Type indexType = semantic::IntegralType::get(context, 32, true, false, 31, 0,
                                               semantic::SVIntegralFlavor::Int);
  // The read of a member of an element that `select` picks, with every
  // selection inside that member.
  auto getMemberRead = [&](Operation *select) -> Operation * {
    Operation *read = select, *member = nullptr;
    for (Operation *parent = select->getParentOp();
         isPathExpression(parent) && getChildren(parent).front() == read;
         parent = read->getParentOp()) {
      read = parent;
      if (isa<semantic::SVMemberAccessExpressionOp>(read))
        member = isRandomMember(read) ? read : nullptr;
    }
    auto type = read->getAttrOfType<TypeAttr>("semantic_type");
    return member && type && getSemanticPackedWidth(type.getValue()) ? read
                                                                     : nullptr;
  };
  for (;;) {
    Operation *select = nullptr, *read = nullptr;
    root->walk([&](semantic::SVElementSelectExpressionOp candidate) {
      SmallVector<Operation *> parts = getChildren(candidate);
      Operation *base = parts.front();
      while (isa<semantic::SVElementSelectExpressionOp>(base))
        base = getChildren(base).front();
      if (parts.size() != 2 || !isObjectArray(base) || evaluate(parts.back()))
        return WalkResult::advance();
      select = candidate;
      read = getMemberRead(select);
      return read ? WalkResult::interrupt() : WalkResult::advance();
    });
    if (!read)
      return success();
    SmallVector<Operation *> parts = getChildren(select);
    Operation *index = parts.back();
    auto sourceType = index->getAttrOfType<TypeAttr>("semantic_type");
    auto arrayType = parts.front()->getAttrOfType<TypeAttr>("semantic_type");
    auto bounds =
        arrayType ? getArrayBounds(arrayType.getValue()) : std::nullopt;
    std::optional<uint64_t> indexWidth =
        sourceType ? getSemanticPackedWidth(sourceType.getValue())
                   : std::nullopt;
    if (!bounds || !indexWidth) {
      emitError(getSemanticLocation(select))
          << "the index of an array of random objects must be integral";
      return failure();
    }
    // The index of a constrained element is a constant, a loop variable or a
    // state variable (18.4).
    if (index
            ->walk([&](Operation *node) {
              return isRandomRead(node) ? WalkResult::interrupt()
                                        : WalkResult::advance();
            })
            .wasInterrupted()) {
      emitError(getSemanticLocation(select))
          << "the index of an array of random objects in a constraint cannot "
             "depend on a random variable";
      return failure();
    }
    Location location = read->getLoc();
    Attribute nodeID = read->getAttr("node_id");
    auto literal = [&](int64_t value) {
      return create(
          semantic::SVIntegerLiteralOp::getOperationName(), location, nodeID,
          {builder.getNamedAttr("semantic_type", TypeAttr::get(indexType)),
           builder.getNamedAttr("is_signed", builder.getBoolAttr(true)),
           builder.getNamedAttr("constant_value",
                                builder.getStringAttr(std::to_string(value)))},
          {});
    };
    auto readElement = [&](int64_t value) {
      IRMapping mapping;
      Operation *element = read->clone(mapping);
      SmallVector<Operation *> selected =
          getChildren(mapping.lookup(static_cast<Operation *>(select)));
      selected.back()->erase();
      selected.front()->getBlock()->push_back(literal(value));
      return element;
    };
    // Compare in a signed type that holds every index and every bound.
    bool fourState = isFourStateSemanticType(sourceType.getValue());
    unsigned width = std::max<uint64_t>(65, *indexWidth + 1);
    auto flavor = fourState ? semantic::SVIntegralFlavor::Logic
                            : semantic::SVIntegralFlavor::Bit;
    Type compareType = semantic::IntegralType::get(
        context, width, true, fourState, width - 1, 0, flavor);
    Type bitType =
        semantic::IntegralType::get(context, 1, false, fourState, 0, 0, flavor);
    auto convert = [&](Operation *value) {
      return create(
          semantic::SVConversionExpressionOp::getOperationName(), location,
          nodeID,
          {builder.getNamedAttr("semantic_type", TypeAttr::get(compareType)),
           builder.getNamedAttr("is_signed", builder.getBoolAttr(true)),
           builder.getNamedAttr("is_implicit", builder.getBoolAttr(true))},
          {value});
    };
    auto [low, high] = std::minmax(bounds->first, bounds->second);
    // No element has the last index, whose read is an evaluation error.
    Operation *selected = readElement(high + 1);
    for (int64_t value = high; value >= low; --value) {
      Operation *matches = create(
          semantic::SVBinaryExpressionOp::getOperationName(), location, nodeID,
          {builder.getNamedAttr("semantic_type", TypeAttr::get(bitType)),
           builder.getNamedAttr("is_signed", builder.getBoolAttr(false)),
           builder.getNamedAttr(
               "operator_kind",
               semantic::SVBinaryOperatorAttr::get(
                   context, semantic::SVBinaryOperator::Equality))},
          {convert(index->clone()), convert(literal(value))});
      selected = create(
          semantic::SVConditionalExpressionOp::getOperationName(), location,
          nodeID,
          {builder.getNamedAttr("semantic_type",
                                read->getAttr("semantic_type")),
           builder.getNamedAttr(
               "is_signed",
               builder.getBoolAttr(isSignedSemanticType(
                   read->getAttrOfType<TypeAttr>("semantic_type").getValue()))),
           builder.getNamedAttr("condition_count",
                                builder.getI64IntegerAttr(1)),
           builder.getNamedAttr("condition_pattern_flags",
                                builder.getDenseI64ArrayAttr({0}))},
          {matches, readElement(value), selected});
    }
    read->getBlock()->getOperations().insert(read->getIterator(), selected);
    read->erase();
  }
}

void selectRandomObject(Operation *read, Operation *member,
                        ArrayRef<ArrayAttr> paths,
                        function_ref<Operation *(size_t)> createObject,
                        Builder &builder) {
  MLIRContext *context = builder.getContext();
  Location location = read->getLoc();
  Attribute nodeID = read->getAttr("node_id");
  auto typed = [&](TypeAttr type, SmallVector<NamedAttribute> attributes = {}) {
    attributes.push_back(builder.getNamedAttr("semantic_type", type));
    attributes.push_back(builder.getNamedAttr(
        "is_signed",
        builder.getBoolAttr(isSignedSemanticType(type.getValue()))));
    return attributes;
  };
  TypeAttr readType = read->getAttrOfType<TypeAttr>("semantic_type");
  TypeAttr bitType = TypeAttr::get(semantic::IntegralType::get(
      context, 1, false, false, 0, 0, semantic::SVIntegralFlavor::Bit));
  auto readObject = [&](Attribute object) {
    IRMapping mapping;
    Operation *arm = read->clone(mapping);
    Operation *compared = mapping.lookup(member);
    compared->setAttr(comparedObjectAttrName, object);
    if (!isa<UnitAttr>(object))
      sim::remove<sim::metadata::RandomExcludedContainers>(compared);
    return arm;
  };
  SmallVector<Attribute> objects;
  for (size_t index = 0; index != paths.size(); ++index) {
    Operation *object = createObject(index);
    // Reads at different places share the evaluation of an object.
    NamedAttrList attributes(object->getAttrDictionary());
    attributes.set("node_id", builder.getI64IntegerAttr(0));
    objects.push_back(attributes.getDictionary(context));
    object->destroy();
  }
  ArrayAttr searched = builder.getArrayAttr(objects);
  // Whether the handle names one of the objects, or a bit of the position of
  // that object.
  auto findObject = [&](std::optional<unsigned> bit) {
    SmallVector<NamedAttribute> attributes{
        builder.getNamedAttr("item_count", builder.getI64IntegerAttr(0)),
        sim::named<sim::metadata::RandomObjectIndex>(searched)};
    if (bit)
      attributes.push_back(sim::named<sim::metadata::RandomObjectIndexBit>(
          builder.getI32IntegerAttr(*bit)));
    return create(semantic::SVInsideExpressionOp::getOperationName(), location,
                  nodeID, typed(bitType, std::move(attributes)),
                  {getChildren(member).front()->clone()});
  };
  auto select = [&](Operation *condition, Operation *yes, Operation *no) {
    return create(
        semantic::SVConditionalExpressionOp::getOperationName(), location,
        nodeID,
        typed(readType,
              {builder.getNamedAttr("condition_count",
                                    builder.getI64IntegerAttr(1)),
               builder.getNamedAttr("condition_pattern_flags",
                                    builder.getDenseI64ArrayAttr({0}))}),
        {condition, yes, no});
  };
  // Decide the bits of the position from the highest one, so that all reads
  // through a handle share a few conditions.
  std::function<Operation *(size_t, unsigned)> readAny =
      [&](size_t begin, unsigned bits) -> Operation * {
    if (bits == 0)
      return readObject(paths[begin]);
    size_t middle = begin + (size_t{1} << (bits - 1));
    Operation *low = readAny(begin, bits - 1);
    return middle < paths.size()
               ? select(findObject(bits - 1), readAny(middle, bits - 1), low)
               : low;
  };
  Operation *random = readAny(0, llvm::Log2_64_Ceil(paths.size()));
  if (paths.size() != 1)
    sim::mark<sim::metadata::RandomObjectRead>(random);
  Operation *selected = select(findObject(std::nullopt), random,
                               readObject(builder.getUnitAttr()));
  read->getBlock()->getOperations().insert(read->getIterator(), selected);
  read->erase();
}

void replaceInvalidRandomContainerReads(
    MutableArrayRef<Operation *> roots,
    function_ref<bool(Operation *)> isShadowReference,
    function_ref<std::optional<APSInt>(Operation *)> evaluate,
    Builder &builder) {
  SmallVector<Operation *> invalid;
  for (Operation *root : roots)
    root->walk([&](semantic::SVElementSelectExpressionOp select) {
      SmallVector<Operation *> children = getChildren(select);
      if (children.size() != 2 || !isShadowReference(children.front()))
        return;
      auto shadow = cast<semantic::RangedUnpackedArrayType>(
          children.front()
              ->getAttrOfType<TypeAttr>("semantic_type")
              .getValue());
      std::optional<APSInt> index = evaluate(children[1]);
      if (index && (index->isNegative() || *index > shadow.getRight()))
        invalid.push_back(select);
    });
  for (Operation *select : invalid) {
    NamedAttrList attributes;
    attributes.set("node_id", select->getAttr("node_id"));
    attributes.set("semantic_type", select->getAttr("semantic_type"));
    if (Attribute isSigned = select->getAttr("is_signed"))
      attributes.set("is_signed", isSigned);
    attributes.set("constant_value", builder.getStringAttr("0"));
    OperationState literal(select->getLoc(),
                           semantic::SVIntegerLiteralOp::getOperationName());
    literal.addAttributes(attributes);
    literal.addRegion()->push_back(new Block());
    OpBuilder insertion(select);
    insertion.create(literal);
    select->erase();
  }
}

} // namespace talos::simlowering
