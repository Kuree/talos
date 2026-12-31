//===- HighZMasks.cpp - The high-impedance bits of two-state drivers ------===//

#include "HighZMasks.h"

#include "CaseChecks.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/Twine.h"

using namespace mlir;

namespace talos::simlowering {

/// The most operations that all masks together may have. A function with many
/// branches is not followed beyond it.
static constexpr uint64_t maxOperations = 1u << 18;

static std::optional<StringRef> getReferencedPath(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedPath();
  return std::nullopt;
}

static Type getSemanticType(Operation *op) {
  auto type = op->getAttrOfType<TypeAttr>("semantic_type");
  return type ? type.getValue() : Type{};
}

static std::optional<unsigned> getWidth(Operation *expression) {
  Type semanticType = getSemanticType(expression);
  if (!semanticType || isa<semantic::VoidType>(semanticType))
    return std::nullopt;
  FailureOr<Type> type = queryNormalizedSemanticType(expression);
  Type scalar = succeeded(type) ? sim::getPackedScalarType(*type) : Type{};
  return scalar ? sim::getPackedWidth(scalar) : std::nullopt;
}

/// Whether the declared type has four states (IEEE 1800-2023 6.11). Without
/// --two-state a value of it could hold z.
static bool isDeclaredFourState(Type type) {
  if (auto integral = dyn_cast_or_null<semantic::IntegralType>(type)) {
    using Flavor = semantic::SVIntegralFlavor;
    switch (integral.getFlavor()) {
    case Flavor::Bit:
    case Flavor::ShortInt:
    case Flavor::Int:
    case Flavor::LongInt:
    case Flavor::Byte:
      return false;
    default:
      return true;
    }
  }
  if (auto array = dyn_cast_or_null<semantic::RangedPackedArrayType>(type))
    return isDeclaredFourState(array.getElementType());
  return static_cast<bool>(type);
}

static bool hasHighZ(StringRef spelling) {
  return spelling.find_first_of("zZ?") != StringRef::npos;
}

/// Whether evaluating the expression changes a variable.
static bool writesVariables(Operation *expression) {
  return expression
      ->walk([](Operation *op) {
        if (isa<semantic::SVAssignmentExpressionOp>(op))
          return WalkResult::interrupt();
        if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op)) {
          using Unary = semantic::SVUnaryOperator;
          Unary kind = unary.getOperatorKind();
          if (kind == Unary::Preincrement || kind == Unary::Predecrement ||
              kind == Unary::Postincrement || kind == Unary::Postdecrement)
            return WalkResult::interrupt();
        }
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
          if (call.getHasOutputArguments())
            return WalkResult::interrupt();
        return WalkResult::advance();
      })
      .wasInterrupted();
}

static bool containsReturn(Operation *statement) {
  return statement
      ->walk(
          [](semantic::SVReturnStatementOp) { return WalkResult::interrupt(); })
      .wasInterrupted();
}

HighZMasks::HighZMasks(semantic::SVRootSymbolOp semanticRoot,
                       const SmallVectorImpl<Operation *> &sourceUnits,
                       const llvm::StringMap<Operation *> &symbols,
                       const llvm::StringMap<DescriptorInfo> &descriptors,
                       const PreparedPortAliases &ports,
                       DeclareStorage declareStorage)
    : semanticRoot(semanticRoot), sourceUnits(sourceUnits), symbols(symbols),
      descriptors(descriptors), ports(ports),
      declareStorage(std::move(declareStorage)),
      purity(
          [&symbols](SymbolRefAttr reference) {
            return symbols.lookup(reference.getLeafReference().getValue());
          },
          caseCannotReport),
      builder(semanticRoot.getContext()) {
  twoStates =
      native::has<native::TwoState>(semanticRoot->getParentOfType<ModuleOp>());
  if (!twoStates)
    return;
  needed = semanticRoot
               ->walk([](Operation *op) {
                 auto pattern =
                     op->getAttrOfType<StringAttr>("two_state_pattern");
                 return pattern && hasHighZ(pattern.getValue())
                            ? WalkResult::interrupt()
                            : WalkResult::advance();
               })
               .wasInterrupted();
  builder.setInsertionPointToEnd(&scratch.emplaceBlock());
}

//===----------------------------------------------------------------------===//
// Building blocks
//===----------------------------------------------------------------------===//

Operation *HighZMasks::copy(Operation *operation) {
  operation->walk([&](Operation *) { ++created; });
  return builder.clone(*operation);
}

template <typename OpTy>
OpTy HighZMasks::create(Operation *source, Type type,
                        ArrayRef<NamedAttribute> attributes,
                        ArrayRef<Operation *> children) {
  ++created;
  NamedAttrList attrs(attributes);
  for (StringRef name : {"node_id", "source_file", "source_line",
                         "source_column", "source_range"})
    if (Attribute value = source->getAttr(name))
      attrs.set(name, value);
  attrs.set("semantic_type", TypeAttr::get(type));
  auto op = OpTy::create(builder, source->getLoc(), TypeRange{}, ValueRange{},
                         attrs.getAttrs());
  Block &body = op->getRegion(0).emplaceBlock();
  for (Operation *child : children)
    child->moveBefore(&body, body.end());
  return op;
}

Operation *HighZMasks::rebuild(Operation *shape,
                               ArrayRef<Operation *> children) {
  ++created;
  Operation *op = shape->cloneWithoutRegions();
  builder.insert(op);
  // These hold the value of the original.
  op->removeAttr("two_state_pattern");
  op->removeAttr(elaboratedConstantAttrName);
  op->removeAttr(foldedConstantAttrName);
  Block &body = op->getRegion(0).emplaceBlock();
  for (Operation *child : children)
    child->moveBefore(&body, body.end());
  return op;
}

Operation *HighZMasks::constant(Operation *source, Type type,
                                const APInt &value) {
  llvm::SmallString<64> digits;
  value.toStringUnsigned(digits, 2);
  auto spelling =
      builder.getStringAttr(Twine(value.getBitWidth()) + "'b" + digits.str());
  return create<semantic::SVIntegerLiteralOp>(
      source, type, builder.getNamedAttr("constant_value", spelling), {});
}

Operation *HighZMasks::orZero(Operation *mask, Operation *source) {
  if (mask)
    return mask;
  return constant(source, getSemanticType(source),
                  APInt::getZero(getWidth(source).value_or(1)));
}

Operation *HighZMasks::select(Operation *condition, Operation *yes,
                              Operation *no) {
  return create<semantic::SVConditionalExpressionOp>(
      yes, getSemanticType(yes),
      {builder.getNamedAttr("condition_count", builder.getI64IntegerAttr(1)),
       builder.getNamedAttr("condition_pattern_flags",
                            builder.getDenseI64ArrayAttr({0}))},
      {condition, yes, no});
}

Operation *HighZMasks::extractBits(Operation *whole, uint64_t low,
                                   uint64_t width) {
  auto array = cast<semantic::RangedPackedArrayType>(getSemanticType(whole));
  int64_t step = array.getLeft() >= array.getRight() ? 1 : -1;
  int64_t right = array.getRight() + step * int64_t(low);
  int64_t left = right + step * int64_t(width - 1);
  Type index = semantic::IntegralType::get(
      builder.getContext(), 32, /*isSigned=*/true, /*isFourState=*/false, 31, 0,
      semantic::SVIntegralFlavor::Int);
  auto bound = [&](int64_t value) -> Operation * {
    return create<semantic::SVIntegerLiteralOp>(
        whole, index,
        {builder.getNamedAttr("constant_value",
                              builder.getStringAttr(Twine(value))),
         builder.getNamedAttr("is_signed", builder.getBoolAttr(true))},
        {});
  };
  Operation *first = bound(left);
  Operation *last = bound(right);
  return create<semantic::SVRangeSelectExpressionOp>(
      whole,
      semantic::RangedPackedArrayType::get(builder.getContext(),
                                           array.getElementType(), left, right),
      builder.getNamedAttr(
          "selection_kind",
          semantic::SVRangeSelectionKindAttr::get(
              builder.getContext(), semantic::SVRangeSelectionKind::Simple)),
      {whole, first, last});
}

Operation *HighZMasks::insertBits(Operation *whole, Operation *part,
                                  uint64_t low, uint64_t width) {
  uint64_t total = *getWidth(whole);
  Type type = getSemanticType(whole);
  SmallVector<Operation *> parts;
  if (low + width != total)
    parts.push_back(extractBits(copy(whole), low + width, total - low - width));
  parts.push_back(part);
  if (low != 0)
    parts.push_back(extractBits(copy(whole), 0, low));
  return create<semantic::SVConcatenationExpressionOp>(whole, type, {}, parts);
}

//===----------------------------------------------------------------------===//
// What spells a z
//===----------------------------------------------------------------------===//

void HighZMasks::lose(const Twine &source) {
  if (lost.empty())
    lost = source.str();
}

bool HighZMasks::spellsHighZ(Operation *root) {
  llvm::DenseSet<Operation *> visited;
  return spellsHighZ(root, visited);
}

bool HighZMasks::spellsHighZ(Operation *root,
                             llvm::DenseSet<Operation *> &visited) {
  if (!visited.insert(root).second)
    return false;
  return root
      ->walk([&](Operation *op) {
        if (auto pattern = op->getAttrOfType<StringAttr>("two_state_pattern"))
          if (hasHighZ(pattern.getValue()))
            return WalkResult::interrupt();
        SymbolRefAttr reference;
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
          reference = call.getReferencedSymbolAttr();
        else if (getReferencedPath(op))
          reference = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        Operation *symbol =
            reference ? symbols.lookup(reference.getLeafReference().getValue())
                      : nullptr;
        if (isa_and_nonnull<semantic::SVSubroutineSymbolOp,
                            semantic::SVParameterSymbolOp>(symbol) &&
            spellsHighZ(symbol, visited))
          return WalkResult::interrupt();
        return WalkResult::advance();
      })
      .wasInterrupted();
}

StringRef HighZMasks::getNetName(StringRef path) const {
  llvm::StringSet<> visited;
  while (true) {
    auto alias = ports.aliases.find(path);
    if (alias == ports.aliases.end() || !visited.insert(path).second)
      return path;
    path = alias->second;
  }
}

/// The variable or net that a target names, through its selects.
static Operation *getTargetRoot(Operation *target) {
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(target)) {
    SmallVector<Operation *> children = getChildren(target);
    if (children.empty())
      break;
    target = children.front();
  }
  return target;
}

void HighZMasks::indexSignals() {
  if (std::exchange(indexed, true))
    return;
  auto addTarget = [&](Operation *target, Operation *unit) {
    bool whole = getReferencedPath(target).has_value();
    target->walk([&](Operation *op) {
      if (std::optional<StringRef> path = getReferencedPath(op))
        signalDrivers[getNetName(*path)].push_back({unit, whole});
    });
  };
  for (Operation *unit : sourceUnits) {
    if (auto net = dyn_cast<semantic::SVNetSymbolOp>(unit)) {
      signalDrivers[getNetName(getHierarchyName(net))].push_back({unit, true});
      continue;
    }
    if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit)) {
      if (connection.getDirection() == semantic::SVArgumentDirection::In) {
        if (Operation *internal = getSingleRegionRoot(connection.getInternal()))
          addTarget(internal, unit);
        else if (auto path = connection.getInternalPath())
          signalDrivers[getNetName(*path)].push_back({unit, true});
        continue;
      }
      if (auto assignment =
              dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(
                  getSingleRegionRoot(connection.getActual())))
        addTarget(getChildren(assignment).front(), unit);
      continue;
    }
    if (isa<semantic::SVContinuousAssignSymbolOp,
            semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
      for (Operation *root : getChildren(unit))
        if (isa<semantic::SVAssignmentExpressionOp>(root))
          addTarget(getChildren(root).front(), unit);
      continue;
    }
    unit->walk([&](Operation *op) {
      if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(op)) {
        SmallVector<Operation *> children = getChildren(assignment);
        size_t target = assignment.getHasTimingControl() ? 1 : 0;
        if (children.size() < target + 2)
          return;
        bool force = false;
        if (auto parent = dyn_cast<semantic::SVProceduralAssignStatementOp>(
                assignment->getParentOp()))
          force = parent.getIsForce();
        if (!force && !spellsHighZ(children[target + 1]))
          return;
        getTargetRoot(children[target])->walk([&](Operation *reference) {
          if (std::optional<StringRef> path = getReferencedPath(reference))
            (force ? forced : processHighZ).insert(getNetName(*path));
        });
      }
    });
  }
}

//===----------------------------------------------------------------------===//
// Masks of expressions
//===----------------------------------------------------------------------===//

Operation *HighZMasks::evaluate(Operation *expression, Call *call) {
  Operation *result = copy(expression);
  if (!call)
    return result;
  SmallVector<std::pair<Operation *, Operation *>> variables;
  bool known = true;
  result->walk([&](Operation *op) {
    std::optional<StringRef> path = getReferencedPath(op);
    if (!path)
      return;
    auto local = call->locals.find(*path);
    if (local != call->locals.end()) {
      known &= local->second.value != nullptr;
      variables.push_back({op, local->second.value});
      return;
    }
    auto reference = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    Operation *symbol =
        reference ? symbols.lookup(reference.getLeafReference().getValue())
                  : nullptr;
    if (symbol && !isa<semantic::SVParameterSymbolOp>(symbol) &&
        call->function->isProperAncestor(symbol))
      known = false;
  });
  if (!known)
    return nullptr;
  for (auto [reference, value] : variables) {
    Operation *replacement = copy(value);
    if (reference == result)
      return replacement;
    replacement->moveBefore(reference);
    reference->erase();
  }
  return result;
}

Operation *HighZMasks::getMask(Operation *expression, Call *call) {
  if (created > maxOperations) {
    lose("this expression");
    return nullptr;
  }
  std::optional<unsigned> width = getWidth(expression);
  Type type = getSemanticType(expression);
  if (!width || *width == 0 || !isDeclaredFourState(type))
    return nullptr;
  auto spelled = [&](StringRef spelling) -> Operation * {
    if (!hasHighZ(spelling))
      return nullptr;
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(spelling, *width, getSemanticLocation(expression));
    if (failed(parsed))
      return nullptr;
    APInt bits = parsed->unknown & parsed->value;
    return bits.isZero() ? nullptr : constant(expression, type, bits);
  };
  if (auto pattern = expression->getAttrOfType<StringAttr>("two_state_pattern"))
    return spelled(pattern.getValue());
  if (auto constant =
          expression->getAttrOfType<StringAttr>(elaboratedConstantAttrName))
    return spelled(constant.getValue());

  SmallVector<Operation *> children = getChildren(expression);
  // The mask of an operation that only moves bits is the same operation on the
  // mask of its operand. The other operands choose what it moves.
  auto moveBits = [&]() -> Operation * {
    Operation *mask = getMask(children.front(), call);
    if (!mask)
      return nullptr;
    SmallVector<Operation *> operands{mask};
    for (Operation *operand : ArrayRef(children).drop_front()) {
      Operation *value = evaluate(operand, call);
      if (!value) {
        lose("this expression");
        return nullptr;
      }
      operands.push_back(value);
    }
    return rebuild(expression, operands);
  };
  auto combine = [&](ArrayRef<Operation *> elements) -> Operation * {
    SmallVector<Operation *> operands;
    bool any = false;
    for (Operation *element : elements) {
      // A replication by zero has no bits (11.4.12.1).
      if (!getWidth(element)) {
        operands.push_back(copy(element));
        continue;
      }
      Operation *mask = getMask(element, call);
      any |= mask != nullptr;
      operands.push_back(orZero(mask, element));
    }
    return any ? rebuild(expression, operands) : nullptr;
  };

  if (auto conditional =
          dyn_cast<semantic::SVConditionalExpressionOp>(expression)) {
    size_t conditions = conditional.getConditionCount();
    if (children.size() != conditions + 2)
      return nullptr;
    Operation *yes = getMask(children[conditions], call);
    Operation *no = getMask(children[conditions + 1], call);
    if (!yes && !no)
      return nullptr;
    SmallVector<Operation *> operands;
    bool patterns = llvm::any_of(conditional.getConditionPatternFlags(),
                                 [](int64_t flag) { return flag != 0; });
    for (Operation *condition : ArrayRef(children).take_front(conditions)) {
      Operation *value = patterns ? nullptr : evaluate(condition, call);
      if (!value) {
        lose("this expression");
        return nullptr;
      }
      operands.push_back(value);
    }
    operands.push_back(orZero(yes, children[conditions]));
    operands.push_back(orZero(no, children[conditions + 1]));
    return rebuild(expression, operands);
  }
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp>(expression))
    return combine(children);
  if (auto pattern =
          dyn_cast<semantic::SVStructuredAssignmentPatternExpressionOp>(
              expression)) {
    // The index setters are pairs of a key and a value, after the others.
    uint64_t firstKey =
        pattern.getMemberSetterCount() + pattern.getTypeSetterCount();
    uint64_t lastKey = firstKey + 2 * pattern.getIndexSetterCount();
    SmallVector<Operation *> operands;
    bool any = false;
    for (auto [index, setter] : llvm::enumerate(children)) {
      if (index >= firstKey && index < lastKey && (index - firstKey) % 2 == 0) {
        operands.push_back(copy(setter));
        continue;
      }
      Operation *mask = getMask(setter, call);
      any |= mask != nullptr;
      operands.push_back(orZero(mask, setter));
    }
    return any ? rebuild(expression, operands) : nullptr;
  }
  if (isa<semantic::SVReplicationExpressionOp,
          semantic::SVReplicatedAssignmentPatternExpressionOp>(expression)) {
    Operation *mask =
        children.size() == 2 ? getMask(children[1], call) : nullptr;
    return mask ? rebuild(expression, {copy(children[0]), mask}) : nullptr;
  }
  if (isa<semantic::SVConversionExpressionOp,
          semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(expression) &&
      !children.empty())
    return moveBits();
  if (isa<semantic::SVMemberAccessExpressionOp>(expression) &&
      expression->hasAttr("field_ordinal") && children.size() == 1)
    return moveBits();
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression)) {
    using Binary = semantic::SVBinaryOperator;
    switch (binary.getOperatorKind()) {
    case Binary::LogicalShiftLeft:
    case Binary::LogicalShiftRight:
    case Binary::ArithmeticShiftLeft:
    case Binary::ArithmeticShiftRight:
      return moveBits();
    default:
      // Any other operator gives x for z.
      return nullptr;
    }
  }
  if (isa<semantic::SVEmptyArgumentExpressionOp>(expression))
    return placeholderMask ? copy(placeholderMask) : nullptr;
  if (auto callExpression = dyn_cast<semantic::SVCallExpressionOp>(expression))
    return getCallMask(callExpression, call);
  if (std::optional<StringRef> path = getReferencedPath(expression)) {
    if (call) {
      auto local = call->locals.find(*path);
      if (local != call->locals.end()) {
        if (!local->second.known)
          lose("this expression");
        return local->second.mask ? copy(local->second.mask) : nullptr;
      }
    }
    return getSignalMask(expression, *path);
  }
  if (isa<semantic::SVStreamingConcatenationExpressionOp,
          semantic::SVMinTypMaxExpressionOp,
          semantic::SVAssignmentExpressionOp>(expression) &&
      spellsHighZ(expression))
    lose("this expression");
  return nullptr;
}

Operation *HighZMasks::getSignalMask(Operation *reference, StringRef path) {
  auto symbolRef = reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  if (symbolRef)
    if (auto parameter = dyn_cast_or_null<semantic::SVParameterSymbolOp>(
            symbols.lookup(symbolRef.getLeafReference().getValue()))) {
      auto pattern = parameter->getAttrOfType<StringAttr>("two_state_pattern");
      std::optional<unsigned> width = getWidth(reference);
      if (!pattern || !hasHighZ(pattern.getValue()) || !width)
        return nullptr;
      FailureOr<ParsedConstant> parsed = parseSVInteger(
          pattern.getValue(), *width, getSemanticLocation(reference));
      if (failed(parsed))
        return nullptr;
      return constant(reference, getSemanticType(reference),
                      parsed->unknown & parsed->value);
    }

  auto descriptor = descriptors.find(path);
  if (descriptor == descriptors.end())
    return nullptr;
  indexSignals();
  StringRef name = getNetName(path);
  auto losePath = [&] { lose("'" + Twine(path) + "'"); };
  if (processHighZ.contains(name)) {
    losePath();
    return nullptr;
  }
  // A net that pulls or charges its bits never has a z.
  if (descriptor->second.kind == DescriptorInfo::Kind::Net) {
    using Kind = sim::NetResolutionKind;
    Kind kind = descriptor->second.netKind;
    if (kind != Kind::Wire && kind != Kind::Tri && kind != Kind::UWire &&
        kind != Kind::WAnd && kind != Kind::WOr)
      return nullptr;
  }
  auto drivers = signalDrivers.find(name);
  if (drivers == signalDrivers.end())
    return nullptr;
  SmallVector<int64_t> indices;
  bool followed = !forced.contains(name) && !descriptor->second.delayedNet &&
                  !(descriptor->second.kind == DescriptorInfo::Kind::Net &&
                    joinedNets.contains(descriptor->second.id));
  for (const SignalDriver &driver : drivers->second) {
    // The output of a gate that can release its net has no mask.
    if (isa<semantic::SVPrimitiveInstanceSymbolOp>(driver.unit)) {
      auto gate = driver.unit->getAttrOfType<StringAttr>("primitive_name");
      if (!gate)
        return nullptr;
      StringRef gateName = gate.getValue();
      if (!gateName.contains("if") && !gateName.contains("mos") &&
          !gateName.contains("tran"))
        return nullptr;
      followed = false;
      continue;
    }
    std::string savedLost = std::exchange(lost, {});
    Operation *savedPlaceholder = std::exchange(placeholderMask, nullptr);
    DriverMask &mask = getDriverMask(driver.unit);
    placeholderMask = savedPlaceholder;
    lost = std::move(savedLost);
    // The signal drives itself.
    if (mask.pending) {
      losePath();
      return nullptr;
    }
    // A bit that one driver never releases is never z.
    if (!mask.mask && mask.lost.empty() && driver.whole)
      return nullptr;
    auto delays = driver.unit->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
    bool delayed =
        getRuntimePropagationDelay(driver.unit) ||
        (delays && llvm::any_of(delays.asArrayRef(),
                                [](int64_t delay) { return delay != 0; }));
    if (!mask.lost.empty() || !driver.whole || delayed)
      followed = false;
    if (mask.mask)
      indices.push_back(driverIndices.lookup(driver.unit));
  }
  if (!followed) {
    if (!indices.empty() ||
        llvm::any_of(drivers->second, [&](const SignalDriver &driver) {
          return isa<semantic::SVPrimitiveInstanceSymbolOp>(driver.unit) ||
                 !getDriverMask(driver.unit).lost.empty();
        }))
      losePath();
    return nullptr;
  }
  if (indices.empty())
    return nullptr;
  return create<semantic::SVHighZReferenceExpressionOp>(
      reference, getSemanticType(reference),
      builder.getNamedAttr("masks", builder.getDenseI64ArrayAttr(indices)), {});
}

//===----------------------------------------------------------------------===//
// Functions
//===----------------------------------------------------------------------===//

Operation *HighZMasks::getCallMask(semantic::SVCallExpressionOp expression,
                                   Call *call) {
  SmallVector<Operation *> arguments = getChildren(expression);
  if (expression.getIsSystemCall()) {
    StringRef name = expression.getCalleeName();
    if ((name != "$signed" && name != "$unsigned") || arguments.size() != 1)
      return nullptr;
    Operation *mask = getMask(arguments.front(), call);
    return mask ? rebuild(expression, mask) : nullptr;
  }
  SymbolRefAttr reference = expression.getReferencedSymbolAttr();
  auto callee =
      reference ? dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
                      symbols.lookup(reference.getLeafReference().getValue()))
                : semantic::SVSubroutineSymbolOp{};
  auto loseCall = [&]() -> Operation * {
    if (callee && spellsHighZ(callee))
      lose("function '" + Twine(expression.getCalleeName()) + "'");
    return nullptr;
  };
  if (!callee || callee.getIsDpiImport().value_or(false))
    return nullptr;
  Call next;
  next.function = callee;
  SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
  SmallVector<Operation *> work;
  for (Operation *child : getChildren(callee)) {
    if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
      formals.push_back(formal);
    else if (!isa<SymbolOpInterface>(child))
      work.push_back(child);
  }
  if (expression.getHasThisClass() || expression.getHasOutputArguments() ||
      callee->getParentOfType<semantic::SVClassTypeOp>() ||
      formals.size() != arguments.size() || writesVariables(expression) ||
      llvm::is_contained(activeFunctions, callee.getOperation()))
    return loseCall();
  std::string savedLost = std::exchange(lost, {});
  bool argumentMasks = false;
  for (auto [formal, argument] : llvm::zip_equal(formals, arguments)) {
    if (formal.getDirection() != semantic::SVArgumentDirection::In) {
      lost = std::move(savedLost);
      return loseCall();
    }
    Local &local = next.locals[getHierarchyName(formal)];
    local.value = evaluate(argument, call);
    local.mask = getMask(argument, call);
    local.known = true;
    argumentMasks |= local.mask != nullptr;
  }
  std::string argumentLost = std::exchange(lost, std::move(savedLost));
  if (!argumentLost.empty())
    lose(argumentLost);
  if (!argumentMasks && !spellsHighZ(callee))
    return nullptr;
  callee.walk([&](semantic::SVVariableSymbolOp variable) {
    Local &local = next.locals[getHierarchyName(variable)];
    // A static variable has the value of the last call until it is assigned
    // (13.4.2).
    if (variable.getLifetime() == semantic::SVVariableLifetime::Static)
      return;
    local.known = true;
    if (std::optional<unsigned> width = getWidth(variable); width && *width)
      local.value =
          constant(variable, getSemanticType(variable), APInt::getZero(*width));
  });
  std::reverse(work.begin(), work.end());
  activeFunctions.push_back(callee);
  Operation *result = nullptr;
  savedLost = std::exchange(lost, {});
  bool followed = follow(std::move(work), std::move(next), result);
  bool complete = followed && lost.empty();
  lost = std::move(savedLost);
  activeFunctions.pop_back();
  if (!complete)
    lose("function '" + Twine(expression.getCalleeName()) + "'");
  return followed ? result : nullptr;
}

bool HighZMasks::getBranches(Operation *statement, Call &call,
                             SmallVectorImpl<Branch> &branches) {
  if (auto conditional =
          dyn_cast<semantic::SVConditionalStatementOp>(statement)) {
    SmallVector<Operation *> children = getChildren(conditional);
    bool hasElse = conditional.getHasElse();
    if (conditional.getConditionCount() != 1 ||
        llvm::any_of(conditional.getConditionPatternFlags(),
                     [](int64_t flag) { return flag != 0; }) ||
        children.size() != (hasElse ? 3u : 2u) || writesVariables(children[0]))
      return false;
    Operation *condition = evaluate(children[0], &call);
    if (!condition)
      return false;
    branches.push_back({condition, children[1]});
    branches.push_back({nullptr, hasElse ? children[2] : nullptr});
    return true;
  }
  auto selection = dyn_cast<semantic::SVCaseStatementOp>(statement);
  std::optional<semantic::CaseLayout> layout =
      selection ? selection.getLayout() : std::nullopt;
  if (!layout || writesVariables(layout->selector()))
    return false;
  using Condition = semantic::SVCaseCondition;
  using Binary = semantic::SVBinaryOperator;
  Condition kind = selection.getConditionKind();
  if (kind == Condition::Inside)
    return false;
  Type bit = semantic::IntegralType::get(
      builder.getContext(), 1, /*isSigned=*/false, /*isFourState=*/false, 0, 0,
      semantic::SVIntegralFlavor::Bit);
  auto combine = [&](Binary op, Operation *left, Operation *right) {
    return create<semantic::SVBinaryExpressionOp>(
        left, bit,
        builder.getNamedAttr(
            "operator_kind",
            semantic::SVBinaryOperatorAttr::get(builder.getContext(), op)),
        {left, right});
  };
  for (uint64_t item = 0; item != layout->itemCount(); ++item) {
    Operation *matches = nullptr;
    for (Operation *label : layout->labels(item)) {
      Operation *left = evaluate(layout->selector(), &call);
      Operation *right = evaluate(label, &call);
      if (!left || !right || writesVariables(label))
        return false;
      Binary compare = Binary::CaseEquality;
      if (kind != Condition::Normal) {
        // casez has only the z bits as wildcards (12.5.1), ==? also the x ones.
        bool unknown = false;
        label->walk([&](Operation *op) {
          if (auto pattern = op->getAttrOfType<StringAttr>("two_state_pattern"))
            unknown |=
                pattern.getValue().find_first_of("xX") != StringRef::npos;
        });
        if (unknown && kind == Condition::WildcardJustZ)
          return false;
        compare = Binary::WildcardEquality;
      }
      Operation *equal = combine(compare, left, right);
      matches = matches ? combine(Binary::LogicalOr, matches, equal) : equal;
    }
    if (!matches)
      return false;
    branches.push_back({matches, layout->body(item)});
  }
  branches.push_back({nullptr, layout->defaultBody()});
  return true;
}

bool HighZMasks::follow(SmallVector<Operation *> work, Call call,
                        Operation *&result) {
  if (created > maxOperations)
    return false;
  while (!work.empty()) {
    Operation *statement = work.pop_back_val();
    if (auto block = dyn_cast<semantic::SVBlockStatementOp>(statement);
        block &&
        block.getBlockKind() != semantic::SVStatementBlockKind::Sequential)
      return false;
    if (isa<semantic::SVStatementListOp, semantic::SVBlockStatementOp>(
            statement)) {
      for (Operation *child : llvm::reverse(getChildren(statement)))
        if (!isa<SymbolOpInterface>(child))
          work.push_back(child);
      continue;
    }
    if (isa<semantic::SVReturnStatementOp>(statement)) {
      SmallVector<Operation *> children = getChildren(statement);
      if (children.size() != 1 || writesVariables(children.front()))
        return false;
      result = getMask(children.front(), &call);
      return true;
    }
    if (!containsReturn(statement)) {
      if (!execute(statement, call))
        return false;
      continue;
    }
    SmallVector<Branch> branches;
    if (!getBranches(statement, call, branches))
      return false;
    SmallVector<Operation *> results;
    Operation *shape = nullptr;
    for (const Branch &branch : branches) {
      SmallVector<Operation *> rest(work);
      if (branch.body)
        rest.push_back(branch.body);
      Operation *mask = nullptr;
      if (!follow(std::move(rest), call, mask))
        return false;
      if (mask)
        shape = mask;
      results.push_back(mask);
    }
    if (!shape)
      return true;
    result = results.back() ? results.back() : orZero(nullptr, shape);
    for (size_t index = branches.size() - 1; index-- != 0;) {
      Operation *mask =
          results[index] ? results[index] : orZero(nullptr, shape);
      // The shape was built for one of the branches and may be in use.
      result = select(branches[index].condition, mask, result);
    }
    return true;
  }
  auto path = call.function.getReturnVariablePath();
  auto variable = path ? call.locals.find(*path) : call.locals.end();
  if (variable == call.locals.end() || !variable->second.known)
    return false;
  if (variable->second.mask)
    result = copy(variable->second.mask);
  return true;
}

bool HighZMasks::execute(Operation *statement, Call &call) {
  if (created > maxOperations)
    return false;
  if (isa<semantic::SVEmptyStatementOp>(statement))
    return true;
  if (auto block = dyn_cast<semantic::SVBlockStatementOp>(statement);
      block &&
      block.getBlockKind() != semantic::SVStatementBlockKind::Sequential)
    return false;
  if (isa<semantic::SVStatementListOp, semantic::SVBlockStatementOp>(statement))
    return llvm::all_of(getChildren(statement), [&](Operation *child) {
      return isa<SymbolOpInterface>(child) || execute(child, call);
    });
  if (auto declaration =
          dyn_cast<semantic::SVVariableDeclStatementOp>(statement)) {
    auto variable =
        dyn_cast_or_null<semantic::SVVariableSymbolOp>(symbols.lookup(
            declaration.getReferencedSymbol().getLeafReference().getValue()));
    if (!variable)
      return false;
    SmallVector<Operation *> initializer = getChildren(variable);
    if (variable.getLifetime() == semantic::SVVariableLifetime::Static ||
        initializer.empty())
      return true;
    if (initializer.size() != 1 || writesVariables(initializer.front()))
      return false;
    Local value;
    value.value = evaluate(initializer.front(), &call);
    value.mask = getMask(initializer.front(), &call);
    value.known = true;
    call.locals[getHierarchyName(variable)] = value;
    return true;
  }
  if (isa<semantic::SVExpressionStatementOp>(statement)) {
    SmallVector<Operation *> children = getChildren(statement);
    auto assignment =
        children.size() == 1
            ? dyn_cast<semantic::SVAssignmentExpressionOp>(children.front())
            : semantic::SVAssignmentExpressionOp{};
    return assignment && assign(assignment, call);
  }
  SmallVector<Branch> branches;
  if (!getBranches(statement, call, branches))
    return false;
  SmallVector<Call> ends;
  for (const Branch &branch : branches) {
    Call end = call;
    if (branch.body && !execute(branch.body, end))
      return false;
    ends.push_back(std::move(end));
  }
  for (auto &entry : call.locals) {
    Local merged = ends.back().locals[entry.getKey()];
    for (size_t index = branches.size() - 1; index-- != 0;) {
      Local branch = ends[index].locals[entry.getKey()];
      Operation *condition = branches[index].condition;
      merged.known &= branch.known;
      if (merged.value != branch.value)
        merged.value = merged.value && branch.value
                           ? select(copy(condition), copy(branch.value),
                                    copy(merged.value))
                           : nullptr;
      if (merged.mask != branch.mask) {
        Operation *shape = branch.mask ? branch.mask : merged.mask;
        Operation *yes =
            branch.mask ? copy(branch.mask) : orZero(nullptr, shape);
        Operation *no =
            merged.mask ? copy(merged.mask) : orZero(nullptr, shape);
        merged.mask = select(copy(condition), yes, no);
      }
    }
    entry.second = merged;
  }
  return true;
}

bool HighZMasks::assign(semantic::SVAssignmentExpressionOp assignment,
                        Call &call) {
  SmallVector<Operation *> children = getChildren(assignment);
  if (assignment.getAssignmentKind() != semantic::SVAssignmentKind::Blocking ||
      assignment.getHasTimingControl() || children.size() != 2 ||
      writesVariables(children[0]) || writesVariables(children[1]))
    return false;
  std::optional<StringRef> path =
      getReferencedPath(getTargetRoot(children.front()));
  auto variable = path ? call.locals.find(*path) : call.locals.end();
  if (variable == call.locals.end())
    return false;
  Local assigned;
  // An operator never gives a z, except a shift, which keeps those it had.
  if (!assignment.getOperatorKind()) {
    assigned.value = evaluate(children[1], &call);
    assigned.mask = getMask(children[1], &call);
  } else if (variable->second.mask || !variable->second.known) {
    return false;
  }
  assigned.known = true;
  if (getReferencedPath(children.front())) {
    variable->second = assigned;
    return true;
  }
  if (assignment.getOperatorKind())
    return false;

  // Part of a vector.
  Operation *base = getChildren(children.front()).front();
  auto array = dyn_cast<semantic::RangedPackedArrayType>(getSemanticType(base));
  std::optional<unsigned> width = getWidth(children.front());
  std::optional<unsigned> total = getWidth(base);
  if (!getReferencedPath(base) || !array || !width || !total ||
      !isa<semantic::IntegralType>(array.getElementType()) ||
      *total != uint64_t(std::max(array.getLeft(), array.getRight()) -
                         std::min(array.getLeft(), array.getRight())) +
                    1)
    return false;
  auto window = getStaticSelectWindow(children.front());
  if (!window || window->second != *width || window->first + *width > *total)
    return false;
  Local &whole = variable->second;
  if (!whole.known)
    return false;
  if (whole.value)
    whole.value = assigned.value ? insertBits(whole.value, assigned.value,
                                              window->first, *width)
                                 : nullptr;
  if (whole.mask || assigned.mask) {
    Operation *mask = whole.mask ? whole.mask : orZero(nullptr, base);
    whole.mask = insertBits(mask, orZero(assigned.mask, children.front()),
                            window->first, *width);
  }
  return true;
}

//===----------------------------------------------------------------------===//
// Drivers
//===----------------------------------------------------------------------===//

Operation *HighZMasks::getDriverValue(Operation *driver) {
  if (isa<semantic::SVNetSymbolOp>(driver)) {
    SmallVector<Operation *> values = getNetInitializerExpressions(driver);
    return values.size() == 1 ? values.front() : nullptr;
  }
  Operation *root = nullptr;
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(driver)) {
    root = getSingleRegionRoot(connection.getActual());
    if (connection.getDirection() == semantic::SVArgumentDirection::In)
      return root;
  } else if (isa<semantic::SVContinuousAssignSymbolOp>(driver)) {
    for (Operation *child : getChildren(driver))
      if (isa<semantic::SVAssignmentExpressionOp>(child))
        root = child;
  }
  auto assignment = dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(root);
  SmallVector<Operation *> children =
      assignment ? getChildren(assignment) : SmallVector<Operation *>{};
  return children.size() == 2 && !assignment.getHasTimingControl() ? children[1]
                                                                   : nullptr;
}

HighZMasks::DriverMask &HighZMasks::getDriverMask(Operation *driver) {
  auto [entry, inserted] = driverIndices.try_emplace(driver, masks.size());
  if (!inserted)
    return *masks[entry->second];
  masks.push_back(std::make_unique<DriverMask>());
  DriverMask &result = *masks.back();
  Operation *value = getDriverValue(driver);
  std::string savedLost = std::exchange(lost, {});
  Operation *savedPlaceholder = std::exchange(placeholderMask, nullptr);
  if (value) {
    if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(driver);
        connection &&
        connection.getDirection() == semantic::SVArgumentDirection::Out) {
      if (Operation *internal = getSingleRegionRoot(connection.getInternal()))
        placeholderMask = getMask(internal, nullptr);
      else if (auto path = connection.getInternalPath()) {
        Operation *hole = nullptr;
        value->walk(
            [&](semantic::SVEmptyArgumentExpressionOp empty) { hole = empty; });
        if (hole)
          placeholderMask = getSignalMask(hole, *path);
      }
    }
    result.mask = getMask(value, nullptr);
    // The mask evaluates conditions a second time.
    if (result.mask &&
        !purity.isPureExpression(result.mask, [&](Operation *reference,
                                                  Operation *declaration,
                                                  bool /*inCallee*/) {
          return canWaitForRead(reference, declaration, descriptors);
        })) {
      result.mask = nullptr;
      lose("this expression");
    }
  }
  placeholderMask = savedPlaceholder;
  result.lost = std::exchange(lost, std::move(savedLost));
  result.pending = false;
  return result;
}

bool HighZMasks::canBeHighZ(Operation *driver) {
  DriverMask &mask = getDriverMask(driver);
  return mask.mask || !mask.lost.empty();
}

bool HighZMasks::useMask(Operation *driver) {
  DriverMask &mask = getDriverMask(driver);
  if (!mask.lost.empty())
    emitWarning(getSemanticLocation(driver))
        << "with --two-state, a z from " << mask.lost
        << " drives this shared net to 0";
  mask.used = mask.mask != nullptr;
  return mask.used;
}

void HighZMasks::finish() {
  // A mask that is used reads those of the drivers that it names.
  SmallVector<unsigned> work;
  for (auto [index, mask] : llvm::enumerate(masks))
    if (mask->used)
      work.push_back(index);
  std::vector<bool> visited(masks.size());
  while (!work.empty()) {
    unsigned index = work.pop_back_val();
    if (visited[index])
      continue;
    visited[index] = true;
    masks[index]->mask->walk([&](semantic::SVHighZReferenceExpressionOp read) {
      for (int64_t source : read.getMasks()) {
        masks[source]->published = true;
        work.push_back(source);
      }
    });
  }
  SmallVector<int64_t> storages(masks.size(), -1);
  for (auto [driver, index] : driverIndices)
    if (masks[index]->published) {
      Operation *value = getDriverValue(driver);
      storages[index] =
          declareStorage(driver, builder.getIntegerType(*getWidth(value)));
    }
  for (auto [driver, index] : driverIndices) {
    if (!visited[index])
      continue;
    Operation *mask = masks[index]->mask;
    mask->walk([&](semantic::SVHighZReferenceExpressionOp read) {
      SmallVector<int64_t> ids;
      for (int64_t source : read.getMasks())
        ids.push_back(storages[source]);
      read.setMasks(ids);
    });
    Operation *value = getDriverValue(driver);
    SmallVector<NamedAttribute> attributes;
    if (storages[index] >= 0)
      attributes.push_back(builder.getNamedAttr(
          "mask_storage", builder.getI64IntegerAttr(storages[index])));
    auto holder = create<semantic::SVHighZValueExpressionOp>(
        value, getSemanticType(value), attributes, {});
    holder->moveBefore(value);
    Block &body = holder->getRegion(0).front();
    value->moveBefore(&body, body.end());
    mask->moveBefore(&body, body.end());
  }
}

} // namespace talos::simlowering
