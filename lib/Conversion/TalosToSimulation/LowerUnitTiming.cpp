//===- LowerUnitTiming.cpp - Lower timing and event controls -----------===//

#include "LowerUnit.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/ViewLikeInterface.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/Support/SaveAndRestore.h"

#include <cmath>
#include <functional>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

/// IEEE 1800-2023 9.4.2.4, 14.10, 14.11: a clocking block event and a sequence
/// end point occur in the Observed region, and a procedure waiting on either
/// executes after it -- a module process in the next Active iteration, a
/// program process in Reactive. The region is the running process's, so a
/// task resumes in its caller's. An assertion monitor sharing this lowering
/// keeps its Reactive resumption.
static bool isProcedureHome(sim::SimFuncOp function) {
  sim::EventRegion home = function.getHomeRegion();
  return home == sim::EventRegion::Active || home == sim::EventRegion::Reactive;
}

/// Whether `function` is a procedure itself, not a subroutine or a fork
/// child, so that it runs in its home region. Subroutine code runs in the
/// region of the thread that calls it, Reactive when a program calls a task
/// of a module (IEEE 1800-2023 24.3.1).
static bool isProcedure(sim::SimFuncOp function) {
  switch (function.getEntryKind()) {
  case sim::EntryKind::Initial:
  case sim::EntryKind::Always:
  case sim::EntryKind::AlwaysComb:
  case sim::EntryKind::AlwaysFF:
  case sim::EntryKind::AlwaysLatch:
    return true;
  default:
    return false;
  }
}

sim::EventRegionAttr getPostObservedResume(sim::SimFuncOp function) {
  return sim::EventRegionAttr::get(function.getContext(),
                                   isProcedureHome(function)
                                       ? sim::EventRegion::PostObserved
                                       : sim::EventRegion::Reactive);
}

/// The number of low bits of the variable or net `clock` that `edge` watches:
/// an edge is one of the least significant bit (IEEE 1800-2023 9.4.2), while a
/// change event watches the full storage of any variable or net, including real
/// and string values.
static std::optional<unsigned> getClockWidth(Value clock, sim::EdgeKind edge) {
  Type element;
  if (auto reference = dyn_cast<sim::RefType>(clock.getType()))
    element = reference.getElementType();
  else if (auto net = dyn_cast<sim::NetType>(clock.getType()))
    element = net.getElementType();
  if (!element)
    return std::nullopt;
  if (edge != sim::EdgeKind::Change)
    return sim::getPackedWidth(element).value_or(0) ? std::optional<unsigned>(1)
                                                    : std::nullopt;
  std::optional<unsigned> width =
      analysis::getSimulationStorageBitWidth(element);
  if (!width || *width == 0)
    return std::nullopt;
  return *width;
}

std::optional<UnitLowering::TrackedClock>
UnitLowering::getTrackedClock(Value clock, sim::EdgeKind edge,
                              StringAttr path) const {
  if (!clock || !path)
    return std::nullopt;
  std::optional<unsigned> width = getClockWidth(clock, edge);
  auto descriptor = descriptorIDs.find(path.getValue());
  if (!width || descriptor == descriptorIDs.end())
    return std::nullopt;
  return TrackedClock{{static_cast<int64_t>(descriptor->second)}, *width};
}

std::optional<UnitLowering::TrackedClock>
UnitLowering::getTrackedVirtualClock(Value clock, sim::EdgeKind edge,
                                     Operation *access,
                                     sim::VirtualInterfaceType interface) {
  auto member =
      access->getAttrOfType<StringAttr>("virtual_interface_clock_member");
  std::optional<unsigned> width = getClockWidth(clock, edge);
  if (!interface || !member || !width)
    return std::nullopt;
  ensureVirtualInterfaceInventory();
  std::string key = (Twine(interface.getInterfaceName().getValue()) + "\n" +
                     member.getValue())
                        .str();
  TrackedClock tracked{{}, *width};
  for (const auto *members :
       {&virtualInterfaceStorageMembers, &virtualInterfaceNetMembers})
    if (auto found = members->find(key); found != members->end()) {
      for (auto [scope, descriptor] : found->second) {
        (void)scope;
        if (virtualInterfacePortViews.contains(descriptor))
          return std::nullopt;
        tracked.descriptors.push_back(static_cast<int64_t>(descriptor));
      }
      return tracked;
    }
  return std::nullopt;
}

FailureOr<Value> UnitLowering::lowerDelayValue(Operation *control) {
  Location location = getSemanticLocation(control);
  SmallVector<Operation *> children = getChildren(control);
  if (!isa<semantic::SVDelayControlOp>(control) || children.size() != 1) {
    unsupported(control) << " (delay inventory)";
    return failure();
  }
  return lowerDelayExpression(children.front(), location);
}

FailureOr<Value> UnitLowering::lowerDelayExpression(Operation *expression,
                                                     Location location,
                                                     bool propagation) {
  // Only net and gate propagation clamps negatives. Variable assignments
  // use delay_control (LRM 15834-15836, 14730-14737).
  auto scaleAttr = sim::get<sim::metadata::DelayScale>(function);
  if (!scaleAttr || scaleAttr.getValue().isZero()) {
    function.emitError("code unit has no frozen delay scale");
    return failure();
  }

  uint64_t scale = scaleAttr.getValue().getZExtValue();
  auto time = sim::TimeType::get(function.getContext());
  auto asTime = [&](Value ticks) -> Value {
    return sim::SimTimeScaleOp::create(builder, location, time, ticks,
                                       builder.getI64IntegerAttr(1),
                                       builder.getBoolAttr(false));
  };
  auto constantTime = [&](uint64_t ticks) -> Value {
    auto value = builder.getI64IntegerAttr(ticks);
    // time.constant requires a nonnegative signed attribute. Keep bit 63
    // in an unsigned tick operand when the delay exceeds that range.
    if (ticks > INT64_MAX)
      return asTime(arith::ConstantOp::create(builder, location, value));
    return sim::SimTimeConstantOp::create(builder, location, time, value);
  };

  Operation *realLiteral = expression;
  bool negateRealLiteral = false;
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(realLiteral)) {
    SmallVector<Operation *> unaryChildren = getChildren(unary);
    if (unaryChildren.size() == 1 &&
        (unary.getOperatorKind() == semantic::SVUnaryOperator::Plus ||
         unary.getOperatorKind() == semantic::SVUnaryOperator::Minus) &&
        isa<semantic::SVRealLiteralOp, semantic::SVTimeLiteralOp>(
            unaryChildren.front())) {
      negateRealLiteral =
          unary.getOperatorKind() == semantic::SVUnaryOperator::Minus;
      realLiteral = unaryChildren.front();
    }
  }
  auto realConstantSpelling = [&]() -> std::optional<StringRef> {
    if (auto spelling =
            realLiteral->getAttrOfType<StringAttr>("constant_value");
        isa<semantic::SVRealLiteralOp, semantic::SVTimeLiteralOp>(realLiteral))
      return spelling ? std::optional<StringRef>(spelling.getValue())
                      : std::nullopt;
    auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || !isa<semantic::RealType, semantic::ShortRealType,
                      semantic::RealtimeType>(type.getValue()))
      return std::nullopt;
    return getConstantSpelling(expression);
  }();
  if (realConstantSpelling) {
    auto quantumAttr = sim::get<sim::metadata::DelayQuantum>(function);
    if (!quantumAttr) {
      function.emitError("code unit has incomplete real-delay metadata");
      return failure();
    }
    double amount = 0;
    if (realConstantSpelling->getAsDouble(amount) || !std::isfinite(amount)) {
      emitError(location) << "real delay literal is not finite";
      return failure();
    }
    if (negateRealLiteral)
      amount = -amount;
    if (propagation && amount < 0)
      amount = 0;
    uint64_t quantum = quantumAttr.getValue().getZExtValue();
    if (scale == 0 || quantum == 0 || scale % quantum != 0) {
      function.emitError("code unit has invalid real-delay scaling metadata");
      return failure();
    }
    return constantTime(amount < 0
                            ? UINT64_MAX
                            : timing::realDelayTicks(amount, scale, quantum));
  }

  if (auto spelling = getConstantSpelling(expression)) {
    auto parsed = parseConstantIndex(expression, *spelling, location);
    if (failed(parsed))
      return failure();
    if (!*parsed)
      return constantTime(0);
    const APInt &value = **parsed;
    // Only negative controls use the low time-sized bits (LRM 14730-14737).
    uint64_t amount = value.isNegative()
                          ? (propagation ? 0 : value.trunc(64).getZExtValue())
                          : value.getLimitedValue();
    return constantTime(timing::scaledDelayTicks(amount, scale));
  }

  FailureOr<Value> amount = lowerExpression(expression);
  if (failed(amount))
    return failure();
  if (isa<FloatType>((*amount).getType())) {
    auto quantumAttr = sim::get<sim::metadata::DelayQuantum>(function);
    if (!quantumAttr) {
      function.emitError("code unit has no frozen delay quantum");
      return failure();
    }
    FailureOr<Value> real =
        convert(*amount, builder.getF64Type(), false, location);
    if (failed(real))
      return failure();
    // A negative delay saturates like an unsigned two's-complement time.
    Value zero = arith::ConstantOp::create(builder, location,
                                           builder.getF64FloatAttr(0.0));
    Value infinity = arith::ConstantOp::create(
        builder, location,
        builder.getF64FloatAttr(std::numeric_limits<double>::infinity()));
    Value negative = arith::CmpFOp::create(
        builder, location, arith::CmpFPredicate::OLT, *real, zero);
    Value delay = arith::SelectOp::create(
        builder, location, negative, propagation ? zero : infinity, *real);
    return sim::SimTimeFromRealOp::create(
               builder, location, sim::TimeType::get(function.getContext()),
               delay, scaleAttr, quantumAttr)
        .getResult();
  }
  FailureOr<Value> scalar = toPackedScalar(*amount, location);
  if (failed(scalar))
    return failure();
  Value normalized = *scalar;
  if (isa<sim::LogicType>(normalized.getType())) {
    auto [bits, known] = splitKnownBits(normalized, location);
    Type bitsType = bits.getType();
    Value zero = arith::ConstantOp::create(builder, location, bitsType,
                                           builder.getIntegerAttr(bitsType, 0));
    normalized = arith::SelectOp::create(builder, location, known, bits, zero);
  }
  auto integer = dyn_cast<IntegerType>(normalized.getType());
  if (!integer || !integer.isSignless()) {
    emitError(location) << "dynamic delay is not an integral packed value";
    return failure();
  }
  bool signedInput = isSignedNode(expression);
  if (propagation && signedInput) {
    Value zero = arith::ConstantIntOp::create(builder, location, integer, 0);
    Value negative = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::slt, normalized, zero);
    normalized = arith::SelectOp::create(builder, location, negative, zero,
                                         normalized);
  }
  if (integer.getWidth() > 64) {
    Value maximum = arith::ConstantOp::create(
        builder, location, integer,
        builder.getIntegerAttr(integer, APInt(integer.getWidth(), UINT64_MAX)));
    auto predicate =
        signedInput ? arith::CmpIPredicate::sle : arith::CmpIPredicate::ule;
    Value fits = arith::CmpIOp::create(builder, location, predicate, normalized,
                                       maximum);
    normalized =
        arith::SelectOp::create(builder, location, fits, normalized, maximum);
  }
  auto amount64 =
      convert(normalized, builder.getI64Type(), signedInput, location);
  if (failed(amount64))
    return failure();
  if (scale == 1)
    return asTime(*amount64);

  // Saturate the product, including the remainder above the last whole unit.
  Value limit =
      arith::ConstantIntOp::create(builder, location, UINT64_MAX / scale, 64);
  Value fits = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ule, *amount64, limit);
  Value unit = arith::ConstantOp::create(builder, location, scaleAttr);
  Value product = arith::MulIOp::create(builder, location, *amount64, unit);
  Value maximum = arith::ConstantIntOp::create(builder, location, -1, 64);
  return asTime(
      arith::SelectOp::create(builder, location, fits, product, maximum));
}

FailureOr<std::array<Value, 3>>
UnitLowering::lowerRuntimePropagationDelays(unsigned limit, bool netDelay) {
  Location location = getSemanticLocation(runtimePropagationControl);
  SmallVector<Operation *> expressions = getChildren(runtimePropagationControl);
  if (expressions.empty() || expressions.size() > limit)
    return emitError(location) << "invalid runtime propagation-delay tuple";
  // IEEE 1800-2023 10.3.3 and 28.16 (lrm-2023.txt:15960–15982,
  // 56470–56491): delay expressions are read when a drive is evaluated.
  // A change to the delay itself does not activate the continuous driver.
  using Dependencies = decltype(observedDependencies);
  llvm::SaveAndRestore<Dependencies> dependencies(observedDependencies,
                                                    nullptr);
  auto unitMode =
      sim::get<sim::metadata::RuntimePropagationUnitDelay>(function);
  Value zero, precision;
  if (unitMode && unitMode.getValue()) {
    Type time = sim::TimeType::get(function.getContext());
    zero = sim::SimTimeConstantOp::create(
        builder, location, time, builder.getI64IntegerAttr(0));
    auto quantum = sim::get<sim::metadata::DelayQuantum>(function);
    precision =
        sim::SimTimeConstantOp::create(builder, location, time, quantum);
  }
  SmallVector<Value, 3> values;
  for (Operation *expression : expressions) {
    FailureOr<Value> ticks =
        lowerDelayExpression(expression, location, netDelay);
    if (failed(ticks))
      return failure();
    if (precision) {
      Value zeroDelay = sim::SimTimeIsZeroOp::create(builder, location, *ticks);
      *ticks = arith::SelectOp::create(builder, location, zeroDelay, zero,
                                      precision);
    }
    values.push_back(*ticks);
  }
  if (values.size() == 1)
    return std::array<Value, 3>{values[0], values[0], values[0]};
  if (values.size() == 2) {
    Value turnoff =
        sim::SimTimeMinOp::create(builder, location, values[0], values[1]);
    return std::array<Value, 3>{values[0], values[1], turnoff};
  }
  return std::array<Value, 3>{values[0], values[1], values[2]};
}

bool UnitLowering::maySelectOutsideValue(Operation *expression) {
  Operation *root = expression;
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(root)) {
    SmallVector<Operation *> children = getChildren(root);
    if (children.empty())
      return false;
    root = children.front();
  }
  // A net is viewed only at a fixed place.
  Value declaration;
  if (auto path = root->getAttrOfType<StringAttr>("referenced_path")) {
    declaration = values.lookup(path.getValue());
    if (!declaration)
      declaration = lvalues.lookup(path.getValue());
  }
  bool net = declaration && isa<sim::NetType>(declaration.getType());
  for (Operation *node = expression; node != root;
       node = getChildren(node).front()) {
    if (isa<semantic::SVMemberAccessExpressionOp>(node))
      continue;
    SmallVector<Operation *> children = getChildren(node);
    FailureOr<Type> source = queryNormalizedSemanticType(children.front());
    FailureOr<Type> selected = queryNormalizedSemanticType(node);
    if (failed(source) || failed(selected) || !sim::getPackedWidth(*source))
      continue;
    // An index whose value depends on the execution domain, as that of
    // 1'bx === 1'b0 ? 1 : 0, is one of the operands of its conditionals.
    SmallVector<Operation *> indices{children[1]};
    while (!indices.empty()) {
      Operation *index = indices.pop_back_val();
      SmallVector<Operation *> operands = getChildren(index);
      if (!net && !getConstantSpelling(index) && operands.size() == 3 &&
          isa<semantic::SVConditionalExpressionOp>(index)) {
        indices.append({operands[1], operands[2]});
        continue;
      }
      FailureOr<PackedSelectionAddress> address = lowerPackedSelectionAddress(
          node, *source, *selected, /*constantOnly=*/true,
          /*clipWrite=*/false, /*pad=*/true, index);
      if (failed(address) || !address->constant)
        return true;
    }
  }
  return false;
}

bool UnitLowering::hasConditionHandle(Operation *condition) {
  if (!isAddressableExpression(condition) ||
      !hasWatchableSignalHandle(condition))
    return false;
  // Any set bit makes a condition with a handle true, but in a real it can be
  // the sign of -0.0, which is false (IEEE 1800-2023 9.4.2.3, 12.4).
  FailureOr<Type> type = queryNormalizedSemanticType(condition);
  return succeeded(type) && !isa<FloatType>(*type);
}

bool UnitLowering::hasWatchableSignalHandle(Operation *expression) {
  // Bits of a select outside of the value read as x and are no storage (IEEE
  // 1800-2023 11.5.1), so a handle holds a packed select only where all of it
  // is known to lie inside. The observer evaluates any other select.
  if (maySelectOutsideValue(expression))
    return false;
  // Walk the addressable select chain down to the declaration it starts from,
  // noting whether any step selects out of an unpacked aggregate.
  bool unpackedStep = false;
  bool selectsWithinValue = false;
  Operation *node = expression;
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(node)) {
    SmallVector<Operation *> children = getChildren(node);
    if (children.empty())
      return true;
    FailureOr<Type> sourceType = queryNormalizedSemanticType(children.front());
    if (failed(sourceType))
      return true;
    // An element of a dynamically sized array, queue, or associative array
    // has no stable storage handle; its observer watches the container. Nor
    // has a character of a string (6.16).
    if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType,
            sim::StringType>(*sourceType))
      return false;
    // A virtual-interface member selects another instance's storage when the
    // interface handle changes (IEEE 1800-2023 25.9). Unless only one
    // instance can be selected, its observer watches the handle and every
    // storage the member can select.
    if (isa<sim::VirtualInterfaceType>(*sourceType) &&
        selectsAmongVirtualInterfaceTargets(node))
      return false;
    // A class property is object storage reached through a handle (8.4). The
    // property itself is watched as a managed field; a select within it has
    // no handle of its own, so its observer evaluates the selection.
    if (isa<sim::ClassHandleType>(*sourceType)) {
      if (selectsWithinValue)
        return false;
    } else {
      selectsWithinValue = true;
    }
    // A 2-state member of a 4-state packed aggregate reads as the conversion
    // of its bits (IEEE 1800-2023 7.2.1), so its edges and changes are those
    // of the converted value (9.4.2), not of the bits a handle would watch.
    if (isa<semantic::SVMemberAccessExpressionOp>(node) &&
        sim::getPackedWidth(*sourceType) &&
        sim::containsFourStateLeaf(*sourceType))
      if (FailureOr<Type> memberType = queryNormalizedSemanticType(node);
          succeeded(memberType) && !sim::containsFourStateLeaf(*memberType))
        return false;
    // So does a 2-state or real value anywhere below an untagged union with
    // 4-state members, which share its storage (6.11.2, 7.3). A real changes as
    // a number, so 0.0 and -0.0 are one value, but any union stores its bits.
    auto choice = dyn_cast<sim::UnpackedUnionType>(*sourceType);
    if (choice && !choice.getIsTagged())
      if (FailureOr<Type> watched = queryNormalizedSemanticType(expression);
          succeeded(watched) &&
          (isa<FloatType>(*watched) ||
           (sim::containsFourStateLeaf(choice) && hasTwoStateBits(*watched))))
        return false;
    if (!sim::getPackedWidth(*sourceType))
      unpackedStep = true;
    node = children.front();
  }
  // So has a select within a property a method names without this.
  if (selectsWithinValue && sim::get<sim::metadata::ClassField>(node))
    return false;
  // A formal passed by reference into a method names the caller's storage
  // through an argument reference (13.5.2), which a direct wait cannot watch.
  if (auto path = node->getAttrOfType<StringAttr>("referenced_path"))
    for (Value bound :
         {values.lookup(path.getValue()), lvalues.lookup(path.getValue())})
      if (bound && isa<sim::ArgumentRefType>(bound.getType()))
        return false;
  if (!unpackedStep)
    return true;
  // A net is viewed only through the packed windows of its storage, which is
  // all a step out of a packed aggregate needs. A step out of an unpacked one
  // has no such view, so its event has to be observed instead; storage
  // references keep subelement and array-element views for every aggregate and
  // stay directly watchable.
  auto path = node->getAttrOfType<StringAttr>("referenced_path");
  if (!path)
    return true;
  Value declaration = values.lookup(path.getValue());
  if (!declaration)
    declaration = lvalues.lookup(path.getValue());
  return !declaration || !isa<sim::NetType>(declaration.getType());
}

FailureOr<Value> UnitLowering::lowerWatchedHandle(Operation *expression,
                                                  bool lvalue) {
  // IEEE 1800-2023 9.4.2 detects an edge on the value of the expression an
  // event control names, and 6.6 makes a net's value the resolution of every
  // driver on it. A process that also drives the net -- through a clocking
  // block output, a continuous assignment, or a force -- resolves its name to
  // the driver it writes, which carries only its own contribution and no
  // resolved value to compare. The wait, and a select within it, takes the
  // net view of the same signal; the driver stays what the writes go through.
  Operation *root = expression;
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(root)) {
    SmallVector<Operation *> selected = getChildren(root);
    if (selected.empty())
      break;
    root = selected.front();
  }
  auto path = root->getAttrOfType<StringAttr>("referenced_path");
  Value net = path ? values.lookup(path.getValue()) : Value();
  Value driver = net && isa<sim::NetType>(net.getType())
                     ? lvalues.lookup(path.getValue())
                     : Value();
  llvm::SaveAndRestore watches(watchedSelection, expression);
  if (!driver || !isa<sim::DriverType>(driver.getType()))
    return lowerExpression(expression, lvalue);
  lvalues[path.getValue()] = net;
  FailureOr<Value> handle = lowerExpression(expression, lvalue);
  lvalues[path.getValue()] = driver;
  return handle;
}

sim::SimFuncOp
UnitLowering::outlineObserver(std::string identity, StringRef debugName,
                              TypeRange captures, Type resultType,
                              ObserverResult resultKind, Location location) {
  uint64_t codeUnitID = getOutlinedUseID(stableCodeUnitID(identity), identity);
  uint64_t scopeID = getCodeUnit().scopeID;

  OpBuilder outlineBuilder = getOutlineBuilder();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, location, codeUnitID, scopeID, sim::EntryKind::Observer,
      outlineBuilder.getStringAttr(identity),
      outlineBuilder.getStringAttr(debugName), outlineBuilder.getUnitAttr());
  MLIRContext *context = function.getContext();
  SmallVector<DictionaryAttr> argumentAttrs{
      captureMetadata(outlineBuilder, sim::CaptureKind::Context)};
  argumentAttrs.append(
      captures.size(),
      captureMetadata(outlineBuilder, sim::CaptureKind::Formal));
  SmallVector<Type> inputs{sim::ContextType::get(context)};
  llvm::append_range(inputs, captures);
  SmallVector<NamedAttribute> attributes{
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr("home_region", function.getHomeRegionAttr()),
      outlineBuilder.getNamedAttr("domain", function.getDomainAttr()),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(identity)),
      sim::named<sim::metadata::ObserverResult>(
          outlineBuilder.getI32IntegerAttr(static_cast<uint32_t>(resultKind))),
      ::talos::schedule::named<::talos::schedule::Field::ObserverWidth>(
          outlineBuilder.getI32IntegerAttr(
              isa<FloatType>(resultType)
                  ? resultType.getIntOrFloatBitWidth()
                  : sim::getPackedWidth(resultType).value_or(1))),
      ::talos::schedule::named<::talos::schedule::Field::ObserverFourState>(
          outlineBuilder.getBoolAttr(isa<sim::LogicType>(resultType)))};
  sim::SimFuncOp evaluator = sim::SimFuncOp::create(
      outlineBuilder, location, identity,
      FunctionType::get(context, inputs, TypeRange{resultType}),
      sim::EntryKind::Observer, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(evaluator, SymbolTable::Visibility::Private);
  return evaluator;
}

/// Outline an evaluator of `handle`, an event or the clock of a clocking block,
/// which no expression of the event control `source` spells.
FailureOr<Value> UnitLowering::bindHandlePrimary(Value handle, Type resultType,
                                                 ObserverResult resultKind,
                                                 Operation *source) {
  Location location = getSemanticLocation(source);
  auto nodeAttr = source->getAttrOfType<IntegerAttr>("node_id");
  if (!nodeAttr)
    return emitError(location)
               << "clocking event control is missing its node identity",
           failure();
  uint64_t node = nodeAttr.getValue().getZExtValue();
  std::string identity =
      (function.getSymName() + ".$clocking_event_primary." + Twine(node)).str();
  sim::SimFuncOp evaluator =
      outlineObserver(std::move(identity), "clocking event primary",
                      handle.getType(), resultType, resultKind, location);
  OpBuilder evaluatorBuilder =
      OpBuilder::atBlockEnd(&evaluator.getBody().front());
  Value argument = evaluator.getBody().front().getArgument(1);
  Value result;
  if (isa<sim::EventType>(handle.getType()))
    result = sim::SimEventTriggeredOp::create(evaluatorBuilder, location,
                                              resultType, argument);
  else if (auto net = dyn_cast<sim::NetType>(handle.getType()))
    result = sim::SimNetReadOp::create(evaluatorBuilder, location,
                                       net.getElementType(), argument);
  else
    result = sim::SimRefLoadOp::create(
        evaluatorBuilder, location,
        cast<sim::RefType>(handle.getType()).getElementType(), argument);
  if (result.getType() != resultType) {
    if (isa<sim::ClassHandleType>(result.getType()) && resultType.isInteger(64))
      result = sim::SimClassIdOp::create(evaluatorBuilder, location, resultType,
                                         result);
    else if (isa<sim::VirtualInterfaceType>(result.getType()) &&
             resultType.isInteger(64))
      result = sim::SimVirtualInterfaceScopeOp::create(
          evaluatorBuilder, location, resultType, result);
    else
      result = sim::SimPackedFlattenOp::create(evaluatorBuilder, location,
                                               resultType, result);
  }
  sim::SimReturnOp::create(evaluatorBuilder, location, ValueRange{result});
  sim::mark<sim::metadata::Lowered>(evaluator);

  return sim::SimObserverBindOp::create(
             builder, location,
             sim::ObserverType::get(function.getContext(), resultType),
             evaluator.getSymName(), ValueRange{handle, handle}, uint32_t{1})
      .getResult();
}

FailureOr<Value> UnitLowering::bindEventPrimary(Value event,
                                                Operation *source) {
  Location location = getSemanticLocation(source);
  if (!isa<sim::EventType>(event.getType()))
    return emitError(location)
               << "clocking event monitor did not select a named event",
           failure();
  FailureOr<Value> primary = bindHandlePrimary(event, builder.getI1Type(),
                                               ObserverResult::Event, source);
  if (succeeded(primary))
    ::talos::schedule::set<observerEventPrimaryAttrName>(
        (*primary).getDefiningOp(), builder.getUnitAttr());
  return primary;
}

FailureOr<std::pair<Value, Value>>
UnitLowering::bindClockPrimary(Value clock, Operation *source) {
  Location location = getSemanticLocation(source);
  if (isa<sim::EventType>(clock.getType())) {
    FailureOr<Value> primary = bindEventPrimary(clock, source);
    if (failed(primary))
      return failure();
    Value initial = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    return std::pair{*primary, initial};
  }
  FailureOr<Value> value = loadReference(clock, location);
  if (failed(value))
    return failure();
  Type valueType = (*value).getType();
  if (isa<sim::StringType>(valueType)) {
    auto nodeAttr = source->getAttrOfType<IntegerAttr>("node_id");
    if (!nodeAttr)
      return emitError(location)
                 << "clocking event control is missing its node identity",
             failure();
    MLIRContext *context = function.getContext();
    Type bitType = builder.getI1Type();
    Value initial = arith::ConstantOp::create(builder, location, bitType,
                                              builder.getBoolAttr(false));
    Value latest = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(context, valueType), *value);
    Value flipped = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(context, bitType), initial);
    std::string identity = (function.getSymName() + ".$clocking_event_primary." +
                            Twine(nodeAttr.getValue().getZExtValue()))
                               .str();
    sim::SimFuncOp evaluator = outlineObserver(
        std::move(identity), "clocking event primary",
        TypeRange{clock.getType(), latest.getType(), flipped.getType()},
        bitType, ObserverResult::Flips, location);
    OpBuilder evaluatorBuilder =
        OpBuilder::atBlockEnd(&evaluator.getBody().front());
    Block &body = evaluator.getBody().front();
    Value current = isa<sim::NetType>(clock.getType())
                        ? Value(sim::SimNetReadOp::create(
                              evaluatorBuilder, location, valueType,
                              body.getArgument(1)))
                        : Value(sim::SimRefLoadOp::create(
                              evaluatorBuilder, location, valueType,
                              body.getArgument(1)));
    Value previous = sim::SimRefLoadOp::create(evaluatorBuilder, location,
                                               valueType, body.getArgument(2));
    Value cmp = sim::SimStringCompareOp::create(
        evaluatorBuilder, location, evaluatorBuilder.getI32Type(), current,
        previous, evaluatorBuilder.getBoolAttr(false));
    Value zero = arith::ConstantOp::create(
        evaluatorBuilder, location, evaluatorBuilder.getI32Type(),
        evaluatorBuilder.getI32IntegerAttr(0));
    Value changed = arith::CmpIOp::create(
        evaluatorBuilder, location, arith::CmpIPredicate::ne, cmp, zero);
    Value bit = sim::SimRefLoadOp::create(evaluatorBuilder, location, bitType,
                                          body.getArgument(3));
    Value next = arith::XOrIOp::create(evaluatorBuilder, location, bit, changed);
    sim::SimRefStoreOp::create(evaluatorBuilder, location, current,
                               body.getArgument(2));
    sim::SimRefStoreOp::create(evaluatorBuilder, location, next,
                               body.getArgument(3));
    sim::SimReturnOp::create(evaluatorBuilder, location, ValueRange{next});
    sim::mark<sim::metadata::Lowered>(evaluator);
    Value primary =
        sim::SimObserverBindOp::create(
            builder, location, sim::ObserverType::get(context, bitType),
            evaluator.getSymName(), ValueRange{clock, latest, flipped, clock},
            uint32_t{3})
            .getResult();
    return std::pair{primary, initial};
  }
  FailureOr<Value> initial = failure();
  if (isa<FloatType>(valueType))
    initial = *value;
  else if (isa<sim::ClassHandleType>(valueType))
    initial = sim::SimClassIdOp::create(builder, location,
                                        builder.getI64Type(), *value)
                  .getResult();
  else if (isa<sim::VirtualInterfaceType>(valueType))
    initial = sim::SimVirtualInterfaceScopeOp::create(
                  builder, location, builder.getI64Type(), *value)
                  .getResult();
  else
    initial = toPackedScalar(*value, location);
  if (failed(initial))
    return failure();
  FailureOr<Value> primary = bindHandlePrimary(clock, (*initial).getType(),
                                               ObserverResult::Value, source);
  if (failed(primary))
    return failure();
  return std::pair{*primary, *initial};
}

LogicalResult UnitLowering::emitPendingBlockEventWait(
    Value clock, sim::EdgeKind edge, Operation *source,
    sim::EventRegionAttr region, Block *successor, ValueRange operands) {
  // The block event is certain to come in this time step. Only a process that
  // is suspended can miss it; without one, a wait for zero time that resumes
  // after it is enough, and the native schedule can own the process.
  if (!loweringInputs.suspendsProcesses) {
    Location location = getSemanticLocation(source);
    Value zero = sim::SimTimeConstantOp::create(
        builder, location, sim::TimeType::get(function.getContext()),
        builder.getI64IntegerAttr(0));
    sim::SimSuspendDelayOp::create(
        builder, location, zero, schedule::TimingSiteAttr{}, operands,
        schedule::ContinuationSiteAttr{},
        region ? region : getPostObservedResume(function), successor);
    return success();
  }
  FailureOr<std::pair<Value, Value>> primary = bindClockPrimary(clock, source);
  if (failed(primary))
    return failure();
  SmallVector<Value> values{primary->first, primary->second};
  llvm::append_range(values, operands);
  auto suspend = sim::SimSuspendObserveOp::create(
      builder, getSemanticLocation(source), values, 0,
      ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{-1},
      schedule::ContinuationSiteAttr{}, region, successor);
  ::talos::schedule::set<::talos::schedule::Field::BlockEventClauses>(
      suspend, builder.getDenseI32ArrayAttr({0}));
  ::talos::schedule::set<::talos::schedule::Field::BlockEventPending>(
      suspend, builder.getUnitAttr());
  return success();
}

LogicalResult UnitLowering::ClockingIndices::capture(Operation *expression) {
  llvm::SaveAndRestore<llvm::SetVector<Value> *> dependencies(
      unit.observedDependencies, nullptr);
  auto reads = getObserverReads(expression);
  for (Operation *index : reads.indices) {
    FailureOr<Value> value = unit.lowerSelectIndex(index);
    if (failed(value))
      return failure();
    Value capture = *value;
    if (expression->getParentOfType<semantic::SVCovergroupTypeOp>()) {
      auto box = unit.boxValue(capture, getSemanticLocation(index));
      if (failed(box))
        return failure();
      capture = *box;
    }
    unit.observerCaptureOverrides[getClockingIndexPath(captured.size())] =
        capture;
    bool inserted = unit.expressionCaptures.try_emplace(index, *value).second;
    captured.push_back(inserted ? index : nullptr);
  }
  return success();
}

UnitLowering::ClockingIndices::~ClockingIndices() {
  for (auto [ordinal, index] : llvm::enumerate(captured)) {
    unit.observerCaptureOverrides.erase(getClockingIndexPath(ordinal));
    if (index)
      unit.expressionCaptures.erase(index);
  }
}

// A static unqualified member change can wait on the storage itself.
// Directed edges and conditions still need their expression value (9.4.2).
std::optional<UnitLowering::StaticReadWindow>
UnitLowering::convertedChange(semantic::SVSignalEventControlOp event) {
  if (event.getHasIff() || event.getEdgeKind() != semantic::EdgeKind::Change)
    return std::nullopt;
  auto window = getStaticReadWindow(getChildren(event).front(), /*nets=*/true);
  if (!window || !window->reference || !window->toBits)
    return std::nullopt;
  return window;
}

LogicalResult UnitLowering::emitEventSuspend(Operation *control,
                                             Block *continuation,
                                             ValueRange continuationOperands) {
  Location location = getSemanticLocation(control);
  auto convertedView = [&](const StaticReadWindow &window) -> Value {
    Value ref = window.reference;
    auto net = dyn_cast<sim::NetType>(ref.getType());
    Type stored = net ? net.getElementType() : getReferenceElementType(ref);
    SmallVector<sim::StorageView> views;
    if (!sim::planStorageViews(stored, window.offset, window.width, 1, views) ||
        views.size() != 1)
      return {};
    return sim::createStorageView(builder, location, ref, views.front());
  };
  auto emitDirect = [&](Value watched, sim::EdgeKind edge, Block *successor,
                        ValueRange operands, sim::EventRegionAttr resume = {}) {
    if (isa<sim::EventType>(watched.getType()))
      sim::SimSuspendEventOp::create(builder, location, watched, operands,
                                     schedule::ContinuationSiteAttr{}, resume,
                                     successor);
    else if (edge == sim::EdgeKind::Change) {
      auto suspend = sim::SimSuspendChangeOp::create(
          builder, location, watched, operands,
          schedule::ContinuationSiteAttr{}, resume, successor);
      ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
          suspend, builder.getUnitAttr());
      if (watchesUnionRealBits(watched))
        ::talos::schedule::set<schedule::metadata::realBitsWait>(
            suspend, builder.getUnitAttr());
    } else {
      auto suspend = sim::SimSuspendEdgeOp::create(
          builder, location, edge, watched, operands,
          schedule::ContinuationSiteAttr{}, resume, successor);
      ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
          suspend, builder.getUnitAttr());
    }
  };
  // IEEE 1800-2023 9.4.2: an event expression may name a member through a
  // chain of class handles, as in h.inner.x. Writing a handle on the chain
  // selects another object's member, so the observer watches every handle the
  // chain loads as well as the member; each evaluation then re-arms the wait on
  // the objects it reached.
  auto watchManagedPath = [&](Value reference, Location watchLocation) {
    SmallVector<Value> watches;
    while (reference && isa<sim::ManagedRefType>(reference.getType())) {
      watches.push_back(sim::SimManagedWatchOp::create(
          builder, watchLocation,
          sim::ManagedWatchType::get(function.getContext()), reference,
          sim::ManagedWatchKind::Field));
      auto field = reference.getDefiningOp<sim::SimClassFieldRefOp>();
      if (!field)
        break;
      Value object = field.getObject();
      while (auto cast = object.getDefiningOp<sim::SimClassCastOp>())
        object = cast.getObject();
      auto load = object.getDefiningOp<sim::SimManagedLoadOp>();
      reference = load ? load.getReference() : Value{};
    }
    return watches;
  };
  // The value an observer compares with: a real as a number, a class handle as
  // the number of its object, anything else as its bits.
  auto getObservedScalar = [&](Value value,
                               Location valueLocation) -> FailureOr<Value> {
    if (isa<FloatType>(value.getType()))
      return value;
    if (isa<sim::ClassHandleType>(value.getType()))
      return sim::SimClassIdOp::create(builder, valueLocation,
                                       builder.getI64Type(), value)
          .getResult();
    return toPackedScalar(value, valueLocation);
  };
  // Where the process starts evaluating the event expressions.
  bool reports = false;
  Block *readsBlock = nullptr;
  Operation *readsAfter = nullptr;
  auto evaluateInitial =
      [&](Operation *expression,
          SmallVectorImpl<Value> &dynamicDependencies) -> FailureOr<Value> {
    // The event expression's reads belong to its own observer, never to an
    // enclosing implicit sensitivity.
    llvm::SetVector<Value> observed;
    FailureOr<Value> value = [&] {
      llvm::SaveAndRestore<llvm::SetVector<Value> *> dependencies(
          observedDependencies, &observed);
      return lowerExpression(expression);
    }();
    if (failed(value))
      return failure();
    if (isa<sim::EventType>((*value).getType())) {
      dynamicDependencies.push_back(*value);
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    // IEEE 1800-2023 9.4.2: a change to an object member, an aggregate
    // element, or the size of a dynamically sized array that the expression
    // reads reevaluates it, not only a change of the declaration's handle.
    Block *waitBlock = current;
    Operation *waitStart = waitBlock->empty() ? nullptr : &waitBlock->back();
    bool reportedWhereMade = false;
    SharedSelections selections(*this);
    for (Value dependency : observed) {
      if (!dependency.getDefiningOp<sim::SimManagedWatchOp>())
        continue;
      FailureOr<Value> watch = rematerializeManagedWatch(dependency);
      if (failed(watch) && readsBlock) {
        reportManagedWatchWhereMade(dependency, readsBlock, readsAfter);
        reports = true;
        reportedWhereMade = true;
        continue;
      }
      if (failed(watch))
        return emitError(location)
                   << "event expression dependency cannot be materialized at "
                      "its wait",
               failure();
      // Two reads of one dynamic array each watch it: wait on it once.
      if (llvm::none_of(dynamicDependencies, [&](Value earlier) {
            return computesSameValue(earlier, *watch, waitBlock, waitStart);
          }))
        dynamicDependencies.push_back(*watch);
    }
    if (reportedWhereMade &&
        llvm::none_of(dynamicDependencies, [](Value dependency) {
          return isa<sim::ManagedWatchType>(dependency.getType());
        }))
      dynamicDependencies.push_back(
          sim::SimManagedWatchNullOp::create(builder, location));
    if (observesDifference(expression))
      return value;
    return getObservedScalar(*value, getSemanticLocation(expression));
  };
  // The clocks and events of the clocking blocks among the events of a list.
  struct BlockMember {
    Value handle;
    sim::EdgeKind edge;
    // Whether the process resumes at the clocking block event.
    bool atBlockEvent;
  };
  llvm::SmallDenseMap<Operation *, BlockMember, 2> blockMembers;
  bool blockEventPending = false;
  auto emitObserved =
      [&](ArrayRef<semantic::SVSignalEventControlOp> events) -> LogicalResult {
    SmallVector<int32_t> blockClauses;
    SmallVector<Value> primaries;
    SmallVector<Value> initials;
    SmallVector<Value> conditions;
    SmallVector<int32_t> edges;
    SmallVector<int32_t> conditionIndices;
    SmallVector<Operation *> roots;
    for (semantic::SVSignalEventControlOp event : events)
      if (SmallVector<Operation *> children = getChildren(event);
          !children.empty())
        roots.push_back(children.front());
    readsBlock = current;
    readsAfter = current->empty() ? nullptr : &current->back();
    reports = beginCalleeReads(roots, location);
    for (semantic::SVSignalEventControlOp event : events) {
      SmallVector<Operation *> children = getChildren(event);
      size_t expected = event.getHasIff() ? 2 : 1;
      if (children.size() != expected) {
        unsupported(event) << " (event expression inventory)";
        return failure();
      }
      if (auto member = blockMembers.find(event);
          member != blockMembers.end()) {
        BlockMember block = member->second;
        FailureOr<std::pair<Value, Value>> primary =
            bindClockPrimary(block.handle, event);
        if (failed(primary))
          return failure();
        if (block.atBlockEvent)
          blockClauses.push_back(static_cast<int32_t>(primaries.size()));
        primaries.push_back(primary->first);
        initials.push_back(primary->second);
        edges.push_back(static_cast<int32_t>(block.edge));
        conditionIndices.push_back(-1);
        continue;
      }
      ClockingIndices indices{*this, {}};
      if (failed(indices.capture(children.front())))
        return failure();
      SmallVector<Value> dynamicDependencies;
      // A sequence endpoint is a named event (IEEE 1800-2023 9.4.2.4).
      FailureOr<Type> primaryType =
          isa<semantic::SVAssertionInstanceExpressionOp>(children.front())
              ? FailureOr<Type>(sim::EventType::get(function.getContext()))
              : queryNormalizedSemanticType(children.front());
      // A fixed real member in an event list or with iff watches only
      // its own storage. Re-evaluating a NaN on a sibling's update would
      // count a write that never reached this member (6.12, 9.4.2).
      Value fixedReal;
      if (succeeded(primaryType) && isa<FloatType>(*primaryType) &&
          isAddressableExpression(children.front()) &&
          hasWatchableSignalHandle(children.front())) {
        auto window = getStaticReadWindow(children.front());
        if (window && window->reference &&
            isa<sim::RefType>(window->reference.getType())) {
          auto handle = lowerWatchedHandle(children.front(), true);
          if (failed(handle))
            return failure();
          fixedReal = *handle;
        }
      }
      FailureOr<Value> initial =
          fixedReal ? loadReference(fixedReal, location)
                    : evaluateInitial(children.front(), dynamicDependencies);
      const bool eventPrimary = succeeded(primaryType) &&
                                isa<sim::EventType>(*primaryType) &&
                                dynamicDependencies.size() == 1;
      if (!eventPrimary)
        reserveCalleeReads(children.front(), dynamicDependencies);
      if (failed(initial))
        return failure();
      FailureOr<Value> primary = failure();
      if (fixedReal) {
        primary = bindHandlePrimary(fixedReal, *primaryType,
                                    ObserverResult::Value, event);
      } else if (eventPrimary) {
        primary = bindEventPrimary(dynamicDependencies.front(), event);
      } else if (observesDifference(children.front())) {
        primary = bindDifferenceObserver(children.front(), *initial,
                                         dynamicDependencies, location);
        initial =
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(false))
                .getResult();
      } else {
        primary = bindObserver(children.front(), dynamicDependencies,
                               /*includeStaticDependencies=*/true,
                               /*overrides=*/nullptr,
                               /*narrowStaticDependencies=*/true);
      }
      if (failed(primary))
        return failure();
      primaries.push_back(*primary);
      initials.push_back(*initial);
      auto edge = static_cast<int32_t>(event.getEdgeKind());
      if (succeeded(primaryType) && isa<sim::EventType>(*primaryType))
        edge = static_cast<int32_t>(sim::EdgeKind::Change);
      edges.push_back(edge);
      if (!event.getHasIff()) {
        conditionIndices.push_back(-1);
        continue;
      }
      FailureOr<Value> condition = bindObserver(children[1]);
      if (failed(condition))
        return failure();
      conditionIndices.push_back(static_cast<int32_t>(conditions.size()));
      conditions.push_back(*condition);
    }
    SmallVector<Value> values(primaries);
    llvm::append_range(values, initials);
    llvm::append_range(values, conditions);
    llvm::append_range(values, continuationOperands);
    auto suspend = sim::SimSuspendObserveOp::create(
        builder, location, values, static_cast<uint32_t>(conditions.size()),
        edges, conditionIndices, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr{}, continuation);
    if (reports)
      sim::mark<sim::metadata::ReportsManagedReads>(suspend);
    // IEEE 1800-2023 9.4.2, 9.7: what the expression of a later member calls
    // may suspend the process, as process::resume() does. No process frame
    // holds an evaluator, so make those before such a call where the process
    // waits, of the values they had.
    auto bindAtWait = [&](Value value) {
      auto binding = value.getDefiningOp<sim::SimObserverBindOp>();
      if (!binding || !binding->hasOneUse())
        return;
      bool mayStop = binding->getBlock() != suspend->getBlock();
      for (Operation *next = binding->getNextNode();
           !mayStop && next != suspend.getOperation();
           next = next->getNextNode())
        mayStop =
            hasUnknownEffects(next) || hasEffect<MemoryEffects::Write>(next);
      if (mayStop)
        binding->moveBefore(suspend);
    };
    for (auto [primary, condition] :
         llvm::zip_equal(primaries, conditionIndices)) {
      bindAtWait(primary);
      if (condition >= 0)
        bindAtWait(conditions[condition]);
    }
    if (!blockClauses.empty()) {
      ::talos::schedule::set<::talos::schedule::Field::BlockEventClauses>(
          suspend, builder.getDenseI32ArrayAttr(blockClauses));
      if (blockEventPending)
        ::talos::schedule::set<::talos::schedule::Field::BlockEventPending>(
            suspend, builder.getUnitAttr());
    }
    return success();
  };

  if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(control)) {
    SmallVector<Operation *> children = getChildren(event);
    size_t expected = event.getHasIff() ? 2 : 1;
    if (children.size() != expected) {
      unsupported(event) << " (event expression inventory)";
      return failure();
    }
    {
      FailureOr<Value> sequenceEndpoint =
          lowerSequenceEndpoint(children.front());
      if (failed(sequenceEndpoint))
        return failure();
      if (Value endpoint = *sequenceEndpoint) {
        sim::EventRegionAttr resume = getPostObservedResume(function);
        if (!event.getHasIff()) {
          emitDirect(endpoint, sim::EdgeKind::Change, continuation,
                     continuationOperands, resume);
          return success();
        }
        // IEEE 1800-2023 9.4.2.3: the event occurs at an endpoint at which
        // the iff condition is true; the condition adds no sensitivity.
        auto addCarrier = [&] {
          Block *block = addBlock();
          for (Value operand : continuationOperands)
            block->addArgument(operand.getType(), location);
          return block;
        };
        Block *wait = addCarrier();
        Block *check = addCarrier();
        cf::BranchOp::create(builder, location, wait, continuationOperands);
        setCurrent(wait);
        emitDirect(endpoint, sim::EdgeKind::Change, check, wait->getArguments(),
                   resume);
        setCurrent(check);
        FailureOr<Value> condition = [&]() -> FailureOr<Value> {
          llvm::SaveAndRestore<llvm::SetVector<Value> *> dependencies(
              observedDependencies, nullptr);
          llvm::SaveAndRestore<bool> excluded(sensitivityExcluded, true);
          FailureOr<Value> value = lowerExpression(children[1]);
          if (failed(value))
            return failure();
          return truthValue(*value, location);
        }();
        if (failed(condition))
          return failure();
        cf::CondBranchOp::create(builder, location, *condition, continuation,
                                 check->getArguments(), wait,
                                 check->getArguments());
        return success();
      }
    }
    bool virtualClockingBlockEvent =
        children.front()->hasAttr("virtual_interface_clocking_block_event");
    bool staticClockingBlockEvent =
        denotesClockingEvent(children.front());
    bool clockingBlockEvent =
        virtualClockingBlockEvent || staticClockingBlockEvent;
    // IEEE 1800-2023 14.14, 16.5.2: $global_clock names the event expression
    // of the effective global clocking declaration, a clocking event like any
    // other, not that block's clocking block event (14.10). A procedure that
    // waits on it resumes as one waiting on that expression does, in its own
    // region, and the wait is an occurrence of that edge.
    auto globalClockCall =
        dyn_cast<semantic::SVCallExpressionOp>(children.front());
    bool globalClockEvent = staticClockingBlockEvent && globalClockCall &&
                            globalClockCall.getCalleeName() == "$global_clock" &&
                            isProcedureHome(function);
    auto clockingResume = [&] {
      return globalClockEvent ? sim::EventRegionAttr{}
                              : getPostObservedResume(function);
    };
    auto recordClockingOccurrence = [&](Value clock, sim::EdgeKind edge) {
      clockingEventContinuations[continuation] =
          globalClockEvent ? ClockingOccurrence{clock, {}, edge, false}
                           : ClockingOccurrence{clock, {}, edge};
    };
    auto emitZeroWait = [&](Block *successor, ValueRange operands,
                            sim::EventRegionAttr region) {
      Value zero = sim::SimTimeConstantOp::create(
          builder, location, sim::TimeType::get(function.getContext()),
          builder.getI64IntegerAttr(0));
      sim::SimSuspendDelayOp::create(
          builder, location, zero, schedule::TimingSiteAttr{}, operands,
          schedule::ContinuationSiteAttr{}, region, successor);
    };
    // IEEE 1800-2023 9.4.2.3: the event occurs when the event expression
    // occurs with the iff condition true (lrm-2023.txt:14964-14967). Evaluate
    // the qualifier at the end of Observed after the block samples its inputs
    // and before its waiters run (14.10, 14.13, lines 23310-23329 and
    // 23484-23499). A successful wait runs its body in the following region
    // iteration, just like @(cb). `dispatch` branches to what its first
    // argument emits where the block event of this time step is still to come,
    // and else to what its second one does. `dispatchAgain` does so for a
    // process that resumes at any time.
    using BlockEventDispatch = llvm::function_ref<LogicalResult(
        llvm::function_ref<LogicalResult()>, llvm::function_ref<void()>)>;
    auto emitCheckedBlockEvent =
        [&](Value handle, sim::EdgeKind edge, BlockEventDispatch dispatch,
            BlockEventDispatch dispatchAgain) -> LogicalResult {
      auto addCarrier = [&] {
        Block *block = addBlock();
        for (Value operand : continuationOperands)
          block->addArgument(operand.getType(), location);
        return block;
      };
      auto checkRegion = sim::EventRegionAttr::get(
          function.getContext(), sim::EventRegion::ObservedEnd);
      Block *wait = addCarrier();
      Block *check = addCarrier();
      Block *enabled = addCarrier();
      if (failed(dispatch(
              [&] {
                return emitPendingBlockEventWait(handle, edge, event,
                                                 checkRegion, check,
                                                 continuationOperands);
              },
              [&] {
                cf::BranchOp::create(builder, location, wait,
                                     continuationOperands);
              })))
        return failure();
      setCurrent(wait);
      emitDirect(handle, edge, check, wait->getArguments(), checkRegion);
      setCurrent(check);
      FailureOr<Value> condition = [&]() -> FailureOr<Value> {
        llvm::SaveAndRestore<llvm::SetVector<Value> *> dependencies(
            observedDependencies, nullptr);
        llvm::SaveAndRestore<bool> excluded(sensitivityExcluded, true);
        FailureOr<Value> value = lowerExpression(children[1]);
        if (failed(value))
          return failure();
        return truthValue(*value, location);
      }();
      if (failed(condition))
        return failure();
      cf::CondBranchOp::create(builder, location, *condition, enabled,
                               check->getArguments(), wait,
                               check->getArguments());
      setCurrent(enabled);
      if (!loweringInputs.suspendsProcesses) {
        emitZeroWait(continuation, enabled->getArguments(), clockingResume());
      } else {
        // A process that is suspended before it resumes waits again (9.7), and
        // when it is resumed the next block event may be that of the time step.
        Block *resumed = addCarrier();
        Block *again = addCarrier();
        emitZeroWait(resumed, enabled->getArguments(), clockingResume());
        setCurrent(resumed);
        Value missed =
            sim::SimWaitOrderFailedOp::create(builder, location).getResult();
        cf::CondBranchOp::create(builder, location, missed, again,
                                 resumed->getArguments(), continuation,
                                 resumed->getArguments());
        setCurrent(again);
        if (failed(dispatchAgain(
                [&] {
                  return emitPendingBlockEventWait(handle, edge, event,
                                                   checkRegion, check,
                                                   again->getArguments());
                },
                [&] {
                  cf::BranchOp::create(builder, location, wait,
                                       again->getArguments());
                })))
          return failure();
      }
      recordClockingOccurrence(handle, edge);
      // The wait on the edge is the one an always repeats.
      setCurrent(wait);
      return success();
    };
    bool virtualClockingIff =
        children.front()->hasAttr("virtual_interface_clock_event_has_iff");
    bool staticClockingIff =
        children.front()->hasAttr(clockingEventHasIffAttrName);
    bool monitoredClockingEvent =
        children.front()->hasAttr(clockingEventMonitorRequiredAttrName) ||
        children.front()->hasAttr(clockingEventListAttrName) ||
        children.front()->hasAttr("virtual_interface_clock_event_monitor") ||
        children.front()->hasAttr("virtual_interface_clock_event_list");
    if (clockingBlockEvent && monitoredClockingEvent && event.getHasIff()) {
      FailureOr<Value> handle = failure();
      Value virtualInterface;
      auto virtualAccess =
          dyn_cast<semantic::SVMemberAccessExpressionOp>(children.front());
      if (virtualClockingBlockEvent) {
        SmallVector<Operation *> clockingChildren =
            virtualAccess ? getChildren(virtualAccess)
                          : SmallVector<Operation *>{};
        if (!virtualAccess || clockingChildren.size() != 1) {
          emitError(location)
              << "monitored virtual clocking event has no receiver";
          return failure();
        }
        FailureOr<Value> receiver =
            lowerVirtualInterfaceReceiver(virtualAccess);
        if (failed(receiver))
          return failure();
        virtualInterface = *receiver;
        handle = lowerVirtualInterfaceClock(virtualAccess, virtualInterface);
      } else {
        handle = lowerExpression(children.front());
      }
      if (failed(handle) || !isa<sim::EventType>((*handle).getType())) {
        if (succeeded(handle))
          emitError(location)
              << "monitored clocking event did not resolve to an event";
        return failure();
      }
      // The monitor of the block triggers its event before the samples of the
      // block are published.
      if (proceduralEventControl && !globalClockEvent) {
        auto waitForNext = [](llvm::function_ref<LogicalResult()>,
                              llvm::function_ref<void()> next) {
          next();
          return success();
        };
        return emitCheckedBlockEvent(*handle, sim::EdgeKind::Change,
                                     waitForNext, waitForNext);
      }
      FailureOr<Value> primary = bindEventPrimary(*handle, event);
      FailureOr<Value> condition =
          virtualClockingBlockEvent
              ? bindVirtualClockingObserver(children[1], virtualAccess,
                                            virtualInterface, *handle)
              : bindObserver(children[1]);
      if (failed(primary) || failed(condition))
        return failure();
      Value initial = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(false));
      SmallVector<Value> observerValues{*primary, initial, *condition};
      llvm::append_range(observerValues, continuationOperands);
      sim::SimSuspendObserveOp::create(
          builder, location, observerValues, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Change)},
          ArrayRef<int32_t>{0}, schedule::ContinuationSiteAttr{},
          clockingResume(), continuation);
      recordClockingOccurrence(*handle, sim::EdgeKind::Change);
      return success();
    }
    if (clockingBlockEvent && (virtualClockingIff || staticClockingIff) &&
        event.getHasIff()) {
      emitError(location)
          << "legacy clocking-block events with a declared iff cannot be "
             "combined with an additional event-control iff";
      return failure();
    }
    FailureOr<Type> watchedType =
        clockingBlockEvent
            ? FailureOr<Type>(sim::LogicType::get(function.getContext(), 1))
            : getNormalizedSemanticType(children.front());
    if (failed(watchedType))
      return failure();
    // IEEE 1800-2017 9.4.2 lets an event expression select an aggregate
    // element as long as the expression reduces to a singular value. One that
    // has no watchable handle is re-evaluated by an observer instead, which
    // reports a change in exactly that value.
    bool sampledClockingVariable =
        children.front()->hasAttr(clockingVariableAttrName) ||
        children.front()->hasAttr("virtual_interface_clocking");
    bool computed =
        !clockingBlockEvent &&
        (sampledClockingVariable || observesFlips(children.front()) ||
         !isAddressableExpression(children.front()) ||
         !hasWatchableSignalHandle(children.front()) ||
         (event.getHasIff() &&
          (!hasConditionHandle(children[1]) || isa<sim::EventType>(*watchedType))));
    // IEEE 1800-2023 15.5.5.1: a later assignment to the selected event
    // variable affects only subsequent waits. The selector is evaluated once
    // and the runtime subscribes to that event, including the null event.
    if (computed && !event.getHasIff() && !sampledClockingVariable &&
        isa<sim::EventType>(*watchedType)) {
      llvm::SaveAndRestore<llvm::SetVector<Value> *> dependencies(
          observedDependencies, nullptr);
      FailureOr<Value> selected = lowerExpression(children.front());
      if (failed(selected))
        return failure();
      emitDirect(*selected, sim::EdgeKind::Change, continuation,
                 continuationOperands);
      return success();
    }
    if (computed && !sampledClockingVariable)
      if (auto window = convertedChange(event))
        if (Value view = convertedView(*window)) {
          SmallVector<Value> values{view};
          llvm::append_range(values, continuationOperands);
          auto wait = sim::SimSuspendAnyOp::create(
              builder, location, values, ArrayRef<int32_t>{sim::changeToBits},
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
              continuation);
          ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
              wait, builder.getUnitAttr());
          return success();
        }
    if (computed)
      return emitObserved(ArrayRef<semantic::SVSignalEventControlOp>(event));
    FailureOr<Value> handle = failure();
    Value virtualInterface;
    auto virtualClockingAccess =
        dyn_cast<semantic::SVMemberAccessExpressionOp>(children.front());
    if (virtualClockingBlockEvent && virtualClockingAccess) {
      SmallVector<Operation *> clockingChildren =
          getChildren(virtualClockingAccess);
      size_t expectedClockingChildren = virtualClockingIff ? 3 : 1;
      if (clockingChildren.size() != expectedClockingChildren) {
        emitError(location)
            << "virtual clocking-block event has no frozen receiver and event "
               "expressions";
        return failure();
      }
      FailureOr<Value> receiver =
          lowerVirtualInterfaceReceiver(virtualClockingAccess);
      if (failed(receiver))
        return failure();
      virtualInterface = *receiver;
      handle =
          lowerVirtualInterfaceClock(virtualClockingAccess, virtualInterface);
    } else {
      handle = lowerWatchedHandle(children.front(),
                                  !isa<sim::EventType>(*watchedType));
    }
    if (failed(handle))
      return failure();
    auto edge = static_cast<sim::EdgeKind>(event.getEdgeKind());
    if (auto clockingEdge =
            children.front()->getAttrOfType<semantic::EdgeKindAttr>(
                "virtual_interface_clock_event_edge"))
      edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
    else if (auto clockingEdge =
                 children.front()->getAttrOfType<semantic::EdgeKindAttr>(
                     clockingEventEdgeAttrName))
      edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
    // IEEE 1800-2023 14.10, 15.5.2: a clocking block event is triggered in
    // the Observed region after the active region set of its clocking event,
    // and wakes a process that executed @(cb) before then. A module procedure
    // woken on every path by that clocking event itself runs before then, so
    // this time step's block event is still to come: it waits for that one,
    // not for the next edge, unless it is suspended across it (9.7). When every
    // path comes after the block event it waits for the next edge; otherwise
    // the runtime tells, as in a task, which may run in the Reactive region of
    // a program (24.3.1).
    bool waitsForBlockEvent = proceduralEventControl && clockingBlockEvent &&
                              !globalClockEvent && isProcedureHome(function) &&
                              !isa<sim::EventType>((*handle).getType());
    // Which instance a virtual interface selects is known only at run time.
    bool staticBlockEvent = waitsForBlockEvent && staticClockingBlockEvent;
    bool blockEventPending =
        staticBlockEvent && isProcedure(function) &&
        function.getHomeRegion() == sim::EventRegion::Active &&
        isWokenByClockingEventOnly(current, *handle, edge);
    auto trackBlockClock = [&] {
      return virtualInterface
                 ? getTrackedVirtualClock(*handle, edge, children.front(),
                                          dyn_cast<sim::VirtualInterfaceType>(
                                              virtualInterface.getType()))
                 : getTrackedClock(*handle, edge,
                                   children.front()->getAttrOfType<StringAttr>(
                                       clockingEventPathAttrName));
    };
    // Otherwise the runtime tells, also right after an event of the block: the
    // clock may have changed again since.
    std::optional<TrackedClock> trackedBlockClock;
    if (waitsForBlockEvent && !blockEventPending)
      trackedBlockClock = trackBlockClock();
    // Branch to the pending block event of this time step, waited for by
    // `waitPending`, or else to what `waitNext` emits.
    auto emitTrackedDispatch =
        [&](const std::optional<TrackedClock> &tracked,
            llvm::function_ref<LogicalResult()> waitPending,
            llvm::function_ref<void()> waitNext) -> LogicalResult {
      if (tracked) {
        Block *pendingBlock = addBlock();
        Block *nextBlock = addBlock();
        Value pending = sim::SimClockingBlockEventPendingOp::create(
            builder, location, *handle, edge, tracked->width,
            tracked->descriptors);
        cf::CondBranchOp::create(builder, location, pending, pendingBlock,
                                 ValueRange{}, nextBlock, ValueRange{});
        setCurrent(pendingBlock);
        if (failed(waitPending()))
          return failure();
        setCurrent(nextBlock);
      }
      waitNext();
      return success();
    };
    auto emitBlockEventDispatch =
        [&](llvm::function_ref<LogicalResult()> waitPending,
            llvm::function_ref<void()> waitNext) -> LogicalResult {
      if (blockEventPending)
        return waitPending();
      return emitTrackedDispatch(trackedBlockClock, waitPending, waitNext);
    };
    if (virtualClockingBlockEvent && virtualClockingIff) {
      SmallVector<Operation *> clockingChildren =
          getChildren(virtualClockingAccess);
      FailureOr<Value> initial = loadReference(*handle, location);
      FailureOr<Value> primary = bindVirtualClockingObserver(
          clockingChildren[1], virtualClockingAccess, virtualInterface,
          *handle);
      FailureOr<Value> condition = bindVirtualClockingObserver(
          clockingChildren[2], virtualClockingAccess, virtualInterface,
          *handle);
      if (failed(initial) || failed(primary) || failed(condition))
        return failure();
      FailureOr<Value> scalar = toPackedScalar(*initial, location);
      if (failed(scalar))
        return failure();
      SmallVector<Value> observerValues{*primary, *scalar, *condition};
      llvm::append_range(observerValues, continuationOperands);
      sim::SimSuspendObserveOp::create(
          builder, location, observerValues, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{0},
          schedule::ContinuationSiteAttr{}, getPostObservedResume(function),
          continuation);
      clockingEventContinuations[continuation] = {*handle, {}, edge};
      return success();
    }
    if (staticClockingBlockEvent && staticClockingIff) {
      SmallVector<Operation *> clockingChildren = getChildren(children.front());
      if (clockingChildren.size() != 2) {
        emitError(location)
            << "clocking-block event with iff has no frozen clock and "
               "condition expressions";
        return failure();
      }
      SmallVector<Value> dynamicDependencies;
      readsBlock = current;
      readsAfter = current->empty() ? nullptr : &current->back();
      reports = beginCalleeReads(clockingChildren[0], location);
      FailureOr<Value> initial =
          evaluateInitial(clockingChildren[0], dynamicDependencies);
      reserveCalleeReads(clockingChildren[0], dynamicDependencies);
      FailureOr<Value> primary =
          bindObserver(clockingChildren[0], dynamicDependencies,
                       /*includeStaticDependencies=*/true,
                       /*overrides=*/nullptr,
                       /*narrowStaticDependencies=*/true);
      FailureOr<Value> condition = bindObserver(clockingChildren[1]);
      if (failed(initial) || failed(primary) || failed(condition))
        return failure();
      SmallVector<Value> observerValues{*primary, *initial, *condition};
      llvm::append_range(observerValues, continuationOperands);
      auto suspend = sim::SimSuspendObserveOp::create(
          builder, location, observerValues, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{0},
          schedule::ContinuationSiteAttr{}, clockingResume(), continuation);
      if (reports)
        sim::mark<sim::metadata::ReportsManagedReads>(suspend);
      recordClockingOccurrence(*handle, edge);
      return success();
    }
    if (!event.getHasIff() && isa<sim::ManagedRefType>((*handle).getType())) {
      // IEEE 1800-2017 9.4.2 permits event controls on object members. A
      // managed reference cannot survive a suspension as an interior pointer,
      // so bind the already outlined value observer to the field's stable
      // mutation token. The observer compares the post-write value with this
      // initial value and therefore ignores equal-value writes as required.
      FailureOr<Value> initial = loadReference(*handle, location);
      if (failed(initial))
        return failure();
      bool difference = observesDifference(children.front());
      FailureOr<Value> scalar =
          difference
              ? FailureOr<Value>(arith::ConstantOp::create(
                                     builder, location, builder.getI1Type(),
                                     builder.getBoolAttr(false))
                                     .getResult())
          : isa<sim::ClassHandleType>((*initial).getType())
              ? FailureOr<Value>(sim::SimClassIdOp::create(builder, location,
                                                           builder.getI64Type(),
                                                           *initial)
                                     .getResult())
              : getObservedScalar(*initial,
                                  getSemanticLocation(children.front()));
      if (failed(scalar))
        return failure();
      SmallVector<Value> watches = watchManagedPath(*handle, location);
      FailureOr<Value> observer =
          difference
              ? bindDifferenceObserver(children.front(), *initial, watches,
                                       location)
              : bindObserver(children.front(), watches,
                             /*includeStaticDependencies=*/true,
                             /*overrides=*/nullptr,
                             /*narrowStaticDependencies=*/true);
      if (failed(observer))
        return failure();
      SmallVector<Value> values{*observer, *scalar};
      llvm::append_range(values, continuationOperands);
      sim::SimSuspendObserveOp::create(
          builder, location, values, 0,
          ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{-1},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          continuation);
      return success();
    }
    if (!event.getHasIff()) {
      sim::EventRegionAttr resume =
          clockingBlockEvent ? clockingResume() : sim::EventRegionAttr{};
      if (clockingBlockEvent) {
        if (failed(emitBlockEventDispatch(
                [&] {
                  return emitPendingBlockEventWait(
                      *handle, edge, event, sim::EventRegionAttr{},
                      continuation, continuationOperands);
                },
                [&] {
                  emitDirect(*handle, edge, continuation, continuationOperands,
                             resume);
                })))
          return failure();
      } else
        emitDirect(*handle, edge, continuation, continuationOperands, resume);
      if (clockingBlockEvent)
        recordClockingOccurrence(*handle, edge);
      else
        // IEEE 1800-2017 14.16 makes coincidence with the clocking event, not
        // the syntax used to wait for it, what decides when a synchronous
        // drive matures. Record the edge so a clocking block on this very
        // signal and edge recognizes its own occurrence here.
        clockingEventContinuations[continuation] = {*handle, {}, edge, false};
      return success();
    }

    if (proceduralEventControl && clockingBlockEvent && !globalClockEvent) {
      std::optional<TrackedClock> resumedBlockClock = trackedBlockClock;
      if (!resumedBlockClock && waitsForBlockEvent &&
          loweringInputs.suspendsProcesses)
        resumedBlockClock = trackBlockClock();
      return emitCheckedBlockEvent(
          *handle, edge, emitBlockEventDispatch,
          [&](llvm::function_ref<LogicalResult()> waitPending,
              llvm::function_ref<void()> waitNext) {
            return emitTrackedDispatch(resumedBlockClock, waitPending,
                                       waitNext);
          });
    }
    // The clock of an assertion: the block event follows the update of the
    // variables of the block (14.13), so a condition that no signal holds is
    // evaluated where the assertion resumes. The caller sets that region on the
    // wait that ends the current block.
    if (clockingBlockEvent && !globalClockEvent && current->empty() &&
        continuationOperands.empty() && (!hasConditionHandle(children[1]))) {
      Block *wait = current;
      Block *check = addBlock();
      emitDirect(*handle, edge, check, ValueRange{}, sim::EventRegionAttr{});
      setCurrent(check);
      FailureOr<Value> value = lowerExpression(children[1]);
      if (failed(value))
        return failure();
      FailureOr<Value> truth = truthValue(*value, location);
      if (failed(truth))
        return failure();
      cf::CondBranchOp::create(builder, location, *truth, continuation,
                               ValueRange{}, wait, ValueRange{});
      recordClockingOccurrence(*handle, edge);
      setCurrent(wait);
      return success();
    }
    // The clock of $global_clock has a handle, but its condition need not.
    if (globalClockEvent && (!hasConditionHandle(children[1]))) {
      FailureOr<std::pair<Value, Value>> primary =
          bindClockPrimary(*handle, event);
      if (failed(primary))
        return failure();
      FailureOr<Value> guard = bindObserver(children[1]);
      if (failed(guard))
        return failure();
      SmallVector<Value> values{primary->first, primary->second, *guard};
      llvm::append_range(values, continuationOperands);
      sim::SimSuspendObserveOp::create(
          builder, location, values, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{0},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          continuation);
      clockingEventContinuations[continuation] = {*handle, {}, edge, false};
      return success();
    }
    FailureOr<Value> condition = lowerWatchedHandle(children[1], true);
    if (failed(condition))
      return failure();
    if (isa<sim::ManagedRefType>((*handle).getType()) ||
        isa<sim::ManagedRefType>((*condition).getType())) {
      // Object fields are addressed by activation-safe managed references,
      // which cannot be retained as the interior pointers required by the
      // direct edge-iff wait.  Observe each field through its stable mutation
      // token instead.  The suspension still resumes only when the primary
      // expression has the requested edge and the iff observer is true;
      // changing the condition alone merely updates what the next edge sees.
      FailureOr<Value> initial = loadReference(*handle, location);
      if (failed(initial))
        return failure();
      FailureOr<Value> scalar =
          getObservedScalar(*initial, getSemanticLocation(children.front()));
      if (failed(scalar))
        return failure();
      auto bindManaged = [&](Operation *expression,
                             Value reference) -> FailureOr<Value> {
        if (!isa<sim::ManagedRefType>(reference.getType()))
          return bindObserver(expression);
        return bindObserver(
            expression,
            watchManagedPath(reference, getSemanticLocation(expression)));
      };
      FailureOr<Value> primary = bindManaged(children.front(), *handle);
      FailureOr<Value> guard = bindManaged(children[1], *condition);
      if (failed(primary) || failed(guard))
        return failure();
      SmallVector<Value> observerValues{*primary, *scalar, *guard};
      llvm::append_range(observerValues, continuationOperands);
      sim::SimSuspendObserveOp::create(
          builder, location, observerValues, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{0},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          continuation);
      return success();
    }
    if (!isa<sim::RefType, sim::NetType>((*handle).getType()) ||
        !isa<sim::RefType, sim::NetType>((*condition).getType())) {
      unsupported(event) << " (iff requires signal handles)";
      return failure();
    }
    auto suspend = sim::SimSuspendEdgeIffOp::create(
        builder, location, edge, *handle, *condition, continuationOperands,
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
    ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
        suspend, builder.getUnitAttr());
    // 9.4.2.3: the iff condition only gates the event. Resuming here is an
    // occurrence of the edge, as for the form without one (14.16).
    clockingEventContinuations[continuation] = {*handle, {}, edge, false};
    return success();
  }

  auto list = dyn_cast<semantic::SVEventListControlOp>(control);
  if (!list) {
    unsupported(control) << " (event timing control)";
    return failure();
  }
  SmallVector<semantic::SVSignalEventControlOp> events;
  FailureOr<bool> computed = classifyEventList(list, events);
  if (failed(computed))
    return failure();
  // IEEE 1800-2023 9.4.2.1, 14.10: a clocking block in the list stands for its
  // block event. The other events resume the process where they occur.
  Value pending;
  for (semantic::SVSignalEventControlOp event : events) {
    Operation *watched = getChildren(event).front();
    bool virtualBlock =
        watched->hasAttr("virtual_interface_clocking_block_event");
    if (!virtualBlock && !denotesClockingEvent(watched))
      continue;
    if (event.getHasIff())
      return emitError(getSemanticLocation(event))
                 << "an iff condition on a clocking block in an event list is "
                    "not supported",
             failure();
    auto call = dyn_cast<semantic::SVCallExpressionOp>(watched);
    bool globalClock = call && call.getCalleeName() == "$global_clock";
    FailureOr<Value> handle = failure();
    sim::VirtualInterfaceType interface;
    if (virtualBlock) {
      auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(watched);
      if (!access)
        return unsupported(event) << " (clocking block event)", failure();
      FailureOr<Value> receiver = lowerVirtualInterfaceReceiver(access);
      if (failed(receiver))
        return failure();
      interface = dyn_cast<sim::VirtualInterfaceType>((*receiver).getType());
      handle = lowerVirtualInterfaceClock(access, *receiver);
    } else {
      handle = lowerWatchedHandle(watched, /*lvalue=*/true);
    }
    if (failed(handle))
      return failure();
    if (!isa<sim::EventType, sim::RefType, sim::NetType>((*handle).getType()))
      return emitError(getSemanticLocation(event))
                 << "a clocking block in an event list has no clock that a "
                    "process can wait for",
             failure();
    auto edge = sim::EdgeKind::Change;
    if (!isa<sim::EventType>((*handle).getType()))
      if (auto clockingEdge = watched->getAttrOfType<semantic::EdgeKindAttr>(
              virtualBlock ? StringRef("virtual_interface_clock_event_edge")
                           : StringRef(clockingEventEdgeAttrName)))
        edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
    BlockMember member{*handle, edge,
                       proceduralEventControl && !globalClock &&
                           isProcedureHome(function)};
    blockMembers.try_emplace(event, member);
    // The block event of a clocking event that has already occurred in this
    // time step is still to come (14.10, 15.5.2).
    if (!member.atBlockEvent)
      continue;
    std::optional<TrackedClock> tracked =
        virtualBlock ? getTrackedVirtualClock(*handle, edge, watched, interface)
                     : getTrackedClock(*handle, edge,
                                       watched->getAttrOfType<StringAttr>(
                                           clockingEventPathAttrName));
    if (tracked) {
      Value occurred = sim::SimClockingBlockEventPendingOp::create(
          builder, location, *handle, edge, tracked->width,
          tracked->descriptors);
      pending = pending
                    ? arith::OrIOp::create(builder, location, pending, occurred)
                          .getResult()
                    : occurred;
    }
  }
  if (pending) {
    Block *pendingBlock = addBlock();
    Block *nextBlock = addBlock();
    cf::CondBranchOp::create(builder, location, pending, pendingBlock,
                             ValueRange{}, nextBlock, ValueRange{});
    // Each of the two waits resumes in a block of its own.
    Block *resumedBlock = addBlock();
    setCurrent(resumedBlock);
    cf::BranchOp::create(builder, location, continuation, continuationOperands);
    setCurrent(pendingBlock);
    {
      llvm::SaveAndRestore<bool> pendingWait(blockEventPending, true);
      llvm::SaveAndRestore<Block *> successor(continuation, resumedBlock);
      llvm::SaveAndRestore<ValueRange> operands(continuationOperands,
                                                ValueRange{});
      if (failed(emitObserved(events)))
        return failure();
    }
    setCurrent(nextBlock);
  }
  if (*computed)
    return emitObserved(events);

  SmallVector<Value> watched;
  SmallVector<int32_t> edges;
  for (semantic::SVSignalEventControlOp event : events) {
    Operation *expression = getChildren(event).front();
    if (auto window = convertedChange(event)) {
      Value view = convertedView(*window);
      if (!view)
        return emitObserved(events);
      watched.push_back(view);
      edges.push_back(sim::changeToBits);
      continue;
    }
    FailureOr<Value> handle = lowerWatchedHandle(expression, true);
    if (failed(handle))
      return failure();
    watched.push_back(*handle);
    edges.push_back(static_cast<int32_t>(event.getEdgeKind()));
  }
  if (watched.size() == 1 && edges.front() != sim::changeToBits) {
    emitDirect(watched.front(), static_cast<sim::EdgeKind>(edges.front()),
               continuation, continuationOperands);
    return success();
  }
  SmallVector<Value> values(watched);
  llvm::append_range(values, continuationOperands);
  auto suspend = sim::SimSuspendAnyOp::create(
      builder, location, values, builder.getDenseI32ArrayAttr(edges),
      schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
      suspend, builder.getUnitAttr());
  if (watchesUnionRealBits(watched))
    ::talos::schedule::set<schedule::metadata::realBitsWait>(
        suspend, builder.getUnitAttr());
  return success();
}

LogicalResult
UnitLowering::lowerClockingEventMonitor(ArrayRef<Operation *> roots) {
  auto path = sim::get<sim::metadata::ClockingEventMonitorPath>(function);
  // The delays of the default skews follow the event. The samples and drives of
  // the clocking block apply them.
  if (!path || roots.empty() ||
      !isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
          roots.front()) ||
      !llvm::all_of(roots.drop_front(), [](Operation *root) {
        return isa<semantic::SVDelayControlOp,
                   semantic::SVOneStepDelayControlOp>(root);
      }))
    return function.emitError(
        "clocking event monitor requires one frozen event control");
  Value event = values.lookup(path.getValue());
  if (!event || !isa<sim::EventType>(event.getType()))
    return function.emitError(
        "clocking event monitor has no bound event descriptor");

  Location location = getSemanticLocation(roots.front());
  Block *wait = addBlock();
  cf::BranchOp::create(builder, location, wait);
  setCurrent(wait);
  Block *trigger = addBlock();
  if (failed(emitEventSuspend(roots.front(), trigger)))
    return failure();
  // IEEE 1800-2023 14.10: the clocking block event is triggered in the
  // Observed region, after every process of the active region set that waits
  // for it this time step has done so (15.5.2). The monitor resumes there.
  auto observed = sim::EventRegionAttr::get(function.getContext(),
                                            sim::EventRegion::Observed);
  for (Block &block : function.getBody())
    if (!block.empty() && sim::isSuspensionOp(&block.back()))
      block.back().setAttr("resume_region", observed);
  setCurrent(trigger);
  sim::SimEventTriggerOp::create(builder, location, event, Value{},
                                 builder.getBoolAttr(false),
                                 schedule::EventSiteAttr{}, UnitAttr{});
  cf::BranchOp::create(builder, location, wait);
  return success();
}

FailureOr<bool> UnitLowering::classifyEventList(
    semantic::SVEventListControlOp list,
    SmallVectorImpl<semantic::SVSignalEventControlOp> &events) {
  bool computed = false;
  for (Operation *eventOp : getChildren(list)) {
    auto event = dyn_cast<semantic::SVSignalEventControlOp>(eventOp);
    if (!event) {
      unsupported(eventOp) << " (event-list member)";
      return failure();
    }
    SmallVector<Operation *> eventChildren = getChildren(event);
    size_t expected = event.getHasIff() ? 2 : 1;
    if (eventChildren.size() != expected) {
      unsupported(event) << " (event expression inventory)";
      return failure();
    }
    if (eventChildren.front()->hasAttr(
            "virtual_interface_clocking_block_event") ||
        denotesClockingEvent(eventChildren.front())) {
      computed = true;
      events.push_back(event);
      continue;
    }
    computed |=
        event.getHasIff() ||
        eventChildren.front()->hasAttr(clockingVariableAttrName) ||
        eventChildren.front()->hasAttr("virtual_interface_clocking") ||
        !isAddressableExpression(eventChildren.front()) ||
        (!hasWatchableSignalHandle(eventChildren.front()) &&
         !convertedChange(event)) ||
        readsInstanceProperty(eventChildren.front());
    FailureOr<Type> watchedType =
        isa<semantic::SVAssertionInstanceExpressionOp>(eventChildren.front())
            ? FailureOr<Type>(sim::EventType::get(function.getContext()))
            : getNormalizedSemanticType(eventChildren.front());
    if (failed(watchedType))
      return failure();
    computed |= isa<sim::EventType>(*watchedType);
    events.push_back(event);
  }
  if (events.empty()) {
    unsupported(list) << " (empty event list)";
    return failure();
  }
  return computed;
}

bool UnitLowering::readsInstanceProperty(Operation *expression) {
  for (Operation *node = expression;;) {
    if (sim::get<sim::metadata::ClassField>(node))
      return true;
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(node))
      return false;
    SmallVector<Operation *> steps = getChildren(node);
    if (steps.empty())
      return false;
    if (isa<semantic::SVMemberAccessExpressionOp>(node) &&
        !sim::has<sim::metadata::StaticClassProperty>(node))
      if (FailureOr<Type> source = queryNormalizedSemanticType(steps.front());
          succeeded(source) && isa<sim::ClassHandleType>(*source))
        return true;
    node = steps.front();
  }
}

bool UnitLowering::isCountedSignalEvent(
    semantic::SVSignalEventControlOp event) {
  SmallVector<Operation *> children = getChildren(event);
  if (event.getHasIff() || children.size() != 1)
    return false;
  Operation *watched = children.front();
  if (watched->hasAttr(clockingVariableAttrName) ||
      watched->hasAttr("virtual_interface_clocking") ||
      watched->hasAttr("virtual_interface_clocking_block_event") ||
      isa<semantic::SVAssertionInstanceExpressionOp>(watched) ||
      !isAddressableExpression(watched) || !hasWatchableSignalHandle(watched))
    return false;
  // A class property lives in a managed object, not in a signal the runtime
  // records occurrences of.
  ModuleOp module =
      designOp ? designOp->getParentOfType<ModuleOp>() : ModuleOp{};
  for (Operation *node = watched;;) {
    auto symbol = node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    if (symbol && module &&
        lookupNearestSymbolFrom<semantic::SVClassPropertySymbolOp>(module,
                                                                   symbol))
      return false;
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(node))
      break;
    SmallVector<Operation *> steps = getChildren(node);
    if (steps.empty())
      break;
    FailureOr<Type> source = queryNormalizedSemanticType(steps.front());
    if (failed(source) || isa<sim::ClassHandleType>(*source))
      return false;
    node = steps.front();
  }
  FailureOr<Type> type = queryNormalizedSemanticType(watched);
  return succeeded(type) && sim::getPackedScalarType(*type);
}

LogicalResult UnitLowering::emitCountedEventSuspend(
    Operation *control, ArrayRef<semantic::SVSignalEventControlOp> events,
    Value count, Location location, Block *continuation,
    ValueRange continuationOperands) {
  Type countType = builder.getI64Type();
  auto addCountBlock = [&] {
    Block *block = addBlock();
    block->addArgument(countType, location);
    for (Value operand : continuationOperands)
      block->addArgument(operand.getType(), location);
    return block;
  };
  Block *wait = addCountBlock();
  Block *drain = addCountBlock();
  Block *tally = addCountBlock();
  tally->addArgument(countType, location);
  Value zero = arith::ConstantOp::create(builder, location, countType,
                                         builder.getI64IntegerAttr(0));
  Value positive = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, count, zero);
  SmallVector<Value> initialWaitOperands{count};
  llvm::append_range(initialWaitOperands, continuationOperands);
  cf::CondBranchOp::create(builder, location, positive, wait,
                           initialWaitOperands, continuation,
                           continuationOperands);

  // The runtime records every occurrence of each event from this wait on,
  // including those before the process runs again (IEEE 1800-2023 9.4.5).
  setCurrent(wait);
  SmallVector<Value> values;
  SmallVector<int32_t> edges;
  for (semantic::SVSignalEventControlOp event : events) {
    FailureOr<Value> handle =
        lowerWatchedHandle(getChildren(event).front(), /*lvalue=*/true);
    if (failed(handle))
      return failure();
    if (!isa<sim::RefType, sim::NetType, sim::DriverType>(handle->getType()))
      return emitError(location)
                 << "cannot count the occurrences of a repeat event control "
                    "on "
                 << handle->getType(),
             failure();
    values.push_back(*handle);
    edges.push_back(static_cast<int32_t>(event.getEdgeKind()));
  }
  llvm::append_range(values, wait->getArguments());
  auto nodeAttr = control->getAttrOfType<IntegerAttr>("node_id");
  uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  uint32_t site = static_cast<uint32_t>(stableCodeUnitID(
      (function.getSymName() + ".$repeat_event." + Twine(node)).str()));
  if (site == 0)
    site = 1;
  sim::SimSuspendClockSetOp::create(
      builder, location, values, builder.getI32IntegerAttr(0),
      builder.getDenseI32ArrayAttr(edges),
      builder.getDenseI32ArrayAttr(SmallVector<int32_t>(events.size(), -1)),
      DenseI32ArrayAttr{}, builder.getI64IntegerAttr(site), UnitAttr{},
      builder.getUnitAttr(), schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr{}, drain);

  // Each cohort holds one bit for every event that occurred in it, once per
  // occurrence of that event.
  setCurrent(drain);
  Value context = function.getBody().front().getArgument(0);
  Value cohort = sim::SimClockOccurrenceConsumeOp::create(
      builder, location, countType, context, builder.getI64IntegerAttr(site));
  Value drainZero = arith::ConstantOp::create(builder, location, countType,
                                              builder.getI64IntegerAttr(0));
  Value recorded = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, cohort, drainZero);
  SmallVector<Value> tallyOperands(drain->getArguments());
  tallyOperands.push_back(cohort);
  cf::CondBranchOp::create(builder, location, recorded, tally, tallyOperands,
                           wait, drain->getArguments());

  setCurrent(tally);
  Value occurred =
      math::CtPopOp::create(builder, location, tally->getArguments().back());
  Value remaining =
      arith::SubIOp::create(builder, location, tally->getArgument(0), occurred);
  Value tallyZero = arith::ConstantOp::create(builder, location, countType,
                                              builder.getI64IntegerAttr(0));
  Value more = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, remaining, tallyZero);
  ValueRange carried = tally->getArguments().drop_front().drop_back();
  SmallVector<Value> nextDrainOperands{remaining};
  llvm::append_range(nextDrainOperands, carried);
  cf::CondBranchOp::create(builder, location, more, drain, nextDrainOperands,
                           continuation, carried);
  setCurrent(continuation);
  return success();
}

LogicalResult
UnitLowering::emitRepeatedEventSuspend(Operation *control, Block *continuation,
                                       ValueRange continuationOperands) {
  // `repeat (n) @(...)` is procedural code only.
  llvm::SaveAndRestore<bool> procedural(proceduralEventControl, true);
  Location location = getSemanticLocation(control);
  SmallVector<Operation *> children = getChildren(control);
  if (!isa<semantic::SVRepeatedEventControlOp>(control) ||
      children.size() != 2) {
    unsupported(control) << " (repeated-event inventory)";
    return failure();
  }
  FailureOr<Value> normalized = lowerRepeatedEventCount(control);
  if (failed(normalized))
    return failure();
  // IEEE 1800-2023 9.4.5: every occurrence of the events counts, several at
  // the same simulation time included, even of one signal. The runtime
  // records them when every event is a packed signal the wait watches;
  // otherwise each resumption counts once.
  SmallVector<semantic::SVSignalEventControlOp> events;
  if (auto list = dyn_cast<semantic::SVEventListControlOp>(children[1])) {
    FailureOr<bool> computed = classifyEventList(list, events);
    if (failed(computed))
      return failure();
    if (*computed)
      events.clear();
  } else if (auto event =
                 dyn_cast<semantic::SVSignalEventControlOp>(children[1])) {
    events.push_back(event);
  }
  if (!events.empty() && events.size() <= 64 &&
      llvm::all_of(events, [&](semantic::SVSignalEventControlOp event) {
        return isCountedSignalEvent(event);
      }))
    return emitCountedEventSuspend(control, events, *normalized, location,
                                   continuation, continuationOperands);
  Type countType = builder.getI64Type();
  Value zero = arith::ConstantOp::create(builder, location, countType,
                                         builder.getI64IntegerAttr(0));
  Value positive = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, *normalized, zero);
  Block *wait = addBlock();
  wait->addArgument(countType, location);
  for (Value operand : continuationOperands)
    wait->addArgument(operand.getType(), location);
  Block *resume = addBlock();
  resume->addArgument(countType, location);
  for (Value operand : continuationOperands)
    resume->addArgument(operand.getType(), location);
  SmallVector<Value> initialWaitOperands{*normalized};
  llvm::append_range(initialWaitOperands, continuationOperands);
  cf::CondBranchOp::create(builder, location, positive, wait,
                           initialWaitOperands, continuation,
                           continuationOperands);
  setCurrent(wait);
  if (failed(emitEventSuspend(children[1], resume, wait->getArguments())))
    return failure();
  setCurrent(resume);
  Value one = arith::ConstantOp::create(builder, location, countType,
                                        builder.getI64IntegerAttr(1));
  Value resumeZero = arith::ConstantOp::create(builder, location, countType,
                                               builder.getI64IntegerAttr(0));
  Value remaining =
      arith::SubIOp::create(builder, location, resume->getArgument(0), one);
  Value more = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, remaining, resumeZero);
  SmallVector<Value> nextWaitOperands{remaining};
  llvm::append_range(nextWaitOperands, resume->getArguments().drop_front());
  cf::CondBranchOp::create(builder, location, more, wait, nextWaitOperands,
                           continuation, resume->getArguments().drop_front());
  setCurrent(continuation);
  return success();
}

FailureOr<Value> UnitLowering::lowerRepeatedEventCount(Operation *control) {
  SmallVector<Operation *> children = getChildren(control);
  if (!isa<semantic::SVRepeatedEventControlOp>(control) ||
      children.size() != 2) {
    unsupported(control) << " (repeated-event inventory)";
    return failure();
  }
  return lowerRepeatCount(children[0]);
}

FailureOr<Value> UnitLowering::lowerRepeatCount(Operation *count) {
  // A negative count is also zero; every consumer only repeats while the
  // count is positive.
  Location location = getSemanticLocation(count);
  FailureOr<Value> value = lowerExpression(count);
  if (failed(value))
    return failure();
  Value bits = *value;
  Value known;
  if (sim::getPackedScalarType(bits.getType())) {
    FailureOr<Value> scalar = toPackedScalar(bits, location);
    if (failed(scalar))
      return failure();
    bits = *scalar;
    if (isa<sim::LogicType>(bits.getType()))
      std::tie(bits, known) = splitKnownBits(bits, location);
  }
  Type i64 = builder.getI64Type();
  FailureOr<Value> normalized =
      convert(bits, i64, isSignedNode(count), location);
  if (failed(normalized) || !known)
    return normalized;
  Value zero = arith::ConstantOp::create(builder, location, i64,
                                         builder.getI64IntegerAttr(0));
  return arith::SelectOp::create(builder, location, known, *normalized, zero)
      .getResult();
}

LogicalResult
UnitLowering::emitCycleDelaySuspend(semantic::SVCycleDelayControlOp control,
                                    Block *continuation,
                                    ValueRange continuationOperands) {
  Location location = getSemanticLocation(control);
  SmallVector<Operation *> children = getChildren(control);
  bool hasIff = control->hasAttr(clockingEventHasIffAttrName);
  size_t expectedChildren = hasIff ? 3 : 1;
  if (children.size() != expectedChildren) {
    unsupported(control) << " (cycle-delay inventory)";
    return failure();
  }
  auto clockPath =
      control->getAttrOfType<StringAttr>(clockingEventPathAttrName);
  auto eventEdge =
      control->getAttrOfType<semantic::EdgeKindAttr>(clockingEventEdgeAttrName);
  if (!clockPath || !eventEdge) {
    emitError(location)
        << "cycle delay has no supported default clocking event";
    return failure();
  }
  FailureOr<Value> clock =
      lowerReferencedValue(control, clockPath.getValue(), /*lvalue=*/true);
  if (failed(clock))
    return failure();
  auto clockingEdge = static_cast<sim::EdgeKind>(eventEdge.getValue());
  std::optional<Value> incomingOccurrence =
      getCurrentClockingOccurrence(current, *clock, clockingEdge, hasIff);

  Value primaryObserver;
  Value conditionObserver;

  auto emitClockWait = [&](OpBuilder &waitBuilder, Block *successor,
                           ValueRange operands) -> LogicalResult {
    sim::EventRegionAttr resume = getPostObservedResume(function);
    sim::EdgeKind edge = static_cast<sim::EdgeKind>(eventEdge.getValue());
    if (hasIff) {
      auto primaryType = cast<sim::ObserverType>(primaryObserver.getType());
      Value initial;
      if (auto reference = dyn_cast<sim::RefType>((*clock).getType()))
        initial = sim::SimRefLoadOp::create(waitBuilder, location,
                                            reference.getElementType(), *clock);
      else if (auto net = dyn_cast<sim::NetType>((*clock).getType()))
        initial = sim::SimNetReadOp::create(waitBuilder, location,
                                            net.getElementType(), *clock);
      if (!initial) {
        emitError(location) << "cycle-delay clock is not directly readable";
        return failure();
      }
      if (initial.getType() != primaryType.getResultType())
        initial = sim::SimPackedFlattenOp::create(
            waitBuilder, location, primaryType.getResultType(), initial);
      SmallVector<Value> values{primaryObserver, initial, conditionObserver};
      llvm::append_range(values, operands);
      sim::SimSuspendObserveOp::create(
          waitBuilder, location, values, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(edge)}, ArrayRef<int32_t>{0},
          schedule::ContinuationSiteAttr{}, resume, successor);
      return success();
    }
    if (isa<sim::EventType>((*clock).getType()))
      sim::SimSuspendEventOp::create(waitBuilder, location, *clock, operands,
                                     schedule::ContinuationSiteAttr{}, resume,
                                     successor);
    else if (edge == sim::EdgeKind::Change)
      sim::SimSuspendChangeOp::create(waitBuilder, location, *clock, operands,
                                      schedule::ContinuationSiteAttr{}, resume,
                                      successor);
    else
      sim::SimSuspendEdgeOp::create(waitBuilder, location, edge, *clock,
                                    operands, schedule::ContinuationSiteAttr{},
                                    resume, successor);
    return success();
  };

  FailureOr<Type> expressionType =
      queryNormalizedSemanticType(children.front());
  std::optional<unsigned> countWidth =
      succeeded(expressionType) ? sim::getPackedWidth(*expressionType)
                                : std::nullopt;
  if (failed(expressionType) || !countWidth || *countWidth == 0)
    return failure();

  std::optional<APInt> constantCount;
  if (std::optional<StringRef> spelling =
          getConstantSpelling(children.front())) {
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(*spelling, *countWidth, location);
    if (failed(parsed))
      return failure();
    if (!parsed->unknown.isZero() ||
        (isSignedNode(children.front()) && parsed->value.isNegative())) {
      constantCount = APInt(*countWidth, 0);
    } else {
      constantCount = parsed->value;
    }
  }

  // IEEE 1800-2023 14.11: a ##0 continues without suspension once the
  // clocking block event has occurred in this time step, and otherwise
  // suspends until it occurs. That event is triggered in the Observed region
  // (14.10). It has occurred when every path here comes from @(cb) or ##. A
  // module procedure woken on every path by the clocking event itself, such
  // as @(posedge clk), runs before that region: it waits for this time step's
  // clocking block event, for zero time, resuming after the region, unless the
  // runtime tells that an earlier one has occurred in this time step.
  // Otherwise the runtime tells: after a task call or a wait statement, in a
  // task, which runs in its caller's region, or in a program, whose clock may
  // be a design signal that has passed the Observed region already or one
  // the program drives itself (24.3.1). Without the clocking event in this
  // time step, the ##0 waits for the next one.
  bool unconditionalOccurrence = incomingOccurrence && !*incomingOccurrence;
  bool blockEventOccurred =
      unconditionalOccurrence &&
      getCurrentClockingOccurrence(current, *clock, clockingEdge,
                                   /*clockingBlockOnly=*/true);
  bool plainWake = !hasIff && isProcedure(function) &&
                   function.getHomeRegion() == sim::EventRegion::Active &&
                   isWokenByClockingEventOnly(current, *clock, clockingEdge);
  std::optional<TrackedClock> trackedClock =
      hasIff ? std::nullopt : getTrackedClock(*clock, clockingEdge, clockPath);
  // The monitor of a clocking event with iff or an event list triggers the
  // clocking block event itself, in the Observed region (14.10), so that
  // event has occurred in this time step when it has been triggered.
  bool monitoredBlockEvent =
      !hasIff && isa<sim::EventType>((*clock).getType()) &&
      control->hasAttr(clockingEventMonitorRequiredAttrName);
  bool zeroCount = constantCount && constantCount->isZero();
  if (zeroCount && blockEventOccurred) {
    // Preserve the occurrence rather than cross a boundary.
    timingBoundaryContinuations.erase(continuation);
    cf::BranchOp::create(builder, location, continuation, continuationOperands);
    return success();
  }
  if (hasIff) {
    FailureOr<Value> primary = bindObserver(children[1]);
    FailureOr<Value> condition = bindObserver(children[2]);
    if (failed(primary) || failed(condition))
      return failure();
    primaryObserver = *primary;
    conditionObserver = *condition;
  }
  // Wait at the end of `from` for this time step's clocking block event, which
  // is still to come in the Observed region.
  auto emitPendingWait = [&](Block *from, Block *successor,
                             ValueRange operands) -> LogicalResult {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToEnd(from);
    return emitPendingBlockEventWait(*clock, clockingEdge, control,
                                     sim::EventRegionAttr{}, successor,
                                     operands);
  };
  // Emit a ##0 at the end of `from`. Every path reaches the continuation
  // after the clocking block event of this time step.
  auto emitZeroCycle = [&](Block *from) -> LogicalResult {
    OpBuilder zeroBuilder = OpBuilder::atBlockEnd(from);
    if (blockEventOccurred) {
      cf::BranchOp::create(zeroBuilder, location, continuation,
                           continuationOperands);
      return success();
    }
    if (trackedClock) {
      // One event is enough: a second one that is still to come in this time
      // step does not suspend the process (14.11).
      Block *pendingBlock = addBlock();
      Value occurred = sim::SimClockingBlockEventOccurredOp::create(
          zeroBuilder, location, *clock, clockingEdge, trackedClock->width,
          trackedClock->descriptors);
      Block *settled = plainWake ? pendingBlock : addBlock();
      cf::CondBranchOp::create(zeroBuilder, location, occurred, continuation,
                               continuationOperands, settled, ValueRange{});
      if (failed(emitPendingWait(pendingBlock, continuation,
                                 continuationOperands)))
        return failure();
      if (plainWake)
        return success();
      Block *next = addBlock();
      OpBuilder settledBuilder = OpBuilder::atBlockEnd(settled);
      Value pending = sim::SimClockingBlockEventPendingOp::create(
          settledBuilder, location, *clock, clockingEdge, trackedClock->width,
          trackedClock->descriptors);
      cf::CondBranchOp::create(settledBuilder, location, pending, pendingBlock,
                               ValueRange{}, next, ValueRange{});
      OpBuilder nextBuilder = OpBuilder::atBlockEnd(next);
      return emitClockWait(nextBuilder, continuation, continuationOperands);
    }
    if (plainWake)
      return emitPendingWait(from, continuation, continuationOperands);
    if (monitoredBlockEvent) {
      Block *next = addBlock();
      Value occurred = sim::SimEventTriggeredOp::create(
          zeroBuilder, location, zeroBuilder.getI1Type(), *clock);
      cf::CondBranchOp::create(zeroBuilder, location, occurred, continuation,
                               continuationOperands, next, ValueRange{});
      OpBuilder nextBuilder = OpBuilder::atBlockEnd(next);
      return emitClockWait(nextBuilder, continuation, continuationOperands);
    }
    // A conditional occurrence continues only on the paths that arrived
    // through the clocking block event.
    Block *wait = from;
    if (incomingOccurrence && *incomingOccurrence) {
      wait = addBlock();
      cf::CondBranchOp::create(zeroBuilder, location, *incomingOccurrence,
                               continuation, continuationOperands, wait,
                               ValueRange{});
    }
    OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
    return emitClockWait(waitBuilder, continuation, continuationOperands);
  };
  // A ##N with N > 0 waits for N clocking block events (14.11). Each is one of
  // this time step while one is still to come in its Observed region, as for
  // @(cb) (14.10), which the runtime tells: the clock may have changed again
  // since the last event. Otherwise, or without a way to tell, it is the next
  // clocking event's.
  auto emitCycle = [&](OpBuilder &firstBuilder, Block *successor,
                       ValueRange operands) -> LogicalResult {
    if (!trackedClock)
      return emitClockWait(firstBuilder, successor, operands);
    Block *pendingBlock = addBlock();
    Block *next = addBlock();
    Value pending = sim::SimClockingBlockEventPendingOp::create(
        firstBuilder, location, *clock, clockingEdge, trackedClock->width,
        trackedClock->descriptors);
    cf::CondBranchOp::create(firstBuilder, location, pending, pendingBlock,
                             ValueRange{}, next, ValueRange{});
    if (failed(emitPendingWait(pendingBlock, successor, operands)))
      return failure();
    OpBuilder nextBuilder = OpBuilder::atBlockEnd(next);
    return emitClockWait(nextBuilder, successor, operands);
  };
  // A module procedure woken by the clocking event itself waits for the event
  // of this time step for zero time.
  auto emitFirstCycle = [&](OpBuilder &firstBuilder, Block *successor,
                            ValueRange operands) -> LogicalResult {
    if (plainWake)
      return emitPendingWait(firstBuilder.getInsertionBlock(), successor,
                             operands);
    return emitCycle(firstBuilder, successor, operands);
  };
  if (zeroCount) {
    if (failed(emitZeroCycle(current)))
      return failure();
    clockingEventContinuations[continuation] = {*clock, {}, clockingEdge};
    return success();
  }
  if (constantCount && constantCount->isOne()) {
    if (failed(emitFirstCycle(builder, continuation, continuationOperands)))
      return failure();
    clockingEventContinuations[continuation] = {*clock, {}, clockingEdge};
    return success();
  }

  Type countType = builder.getIntegerType(*countWidth);
  Value count;
  Value positive;
  if (constantCount) {
    count = arith::ConstantOp::create(
        builder, location, countType,
        builder.getIntegerAttr(countType, *constantCount));
  } else {
    FailureOr<Value> value = lowerExpression(children.front());
    FailureOr<Value> scalar = succeeded(value)
                                  ? toPackedScalar(*value, location)
                                  : FailureOr<Value>(failure());
    FailureOr<Value> normalized =
        succeeded(scalar) ? convert(*scalar, countType,
                                    isSignedNode(children.front()), location)
                          : FailureOr<Value>(failure());
    if (failed(normalized))
      return failure();
    count = *normalized;
    Value zero = arith::ConstantOp::create(
        builder, location, countType,
        builder.getIntegerAttr(countType, APInt(*countWidth, 0)));
    positive = arith::CmpIOp::create(builder, location,
                                     isSignedNode(children.front())
                                         ? arith::CmpIPredicate::sgt
                                         : arith::CmpIPredicate::ne,
                                     count, zero);
  }

  Block *wait = addBlock();
  wait->addArgument(countType, location);
  for (Value operand : continuationOperands)
    wait->addArgument(operand.getType(), location);
  Block *resume = addBlock();
  resume->addArgument(countType, location);
  for (Value operand : continuationOperands)
    resume->addArgument(operand.getType(), location);
  SmallVector<Value> initialWaitOperands{count};
  llvm::append_range(initialWaitOperands, continuationOperands);
  if (constantCount) {
    if (!plainWake)
      cf::BranchOp::create(builder, location, wait, initialWaitOperands);
    else if (failed(emitFirstCycle(builder, resume, initialWaitOperands)))
      return failure();
  } else {
    // A count of zero is a ##0 (14.11).
    Block *zeroCycle = addBlock();
    Block *firstCycle = plainWake ? addBlock() : wait;
    cf::CondBranchOp::create(builder, location, positive, firstCycle,
                             plainWake ? ValueRange{}
                                       : ValueRange(initialWaitOperands),
                             zeroCycle, ValueRange{});
    if (failed(emitZeroCycle(zeroCycle)))
      return failure();
    OpBuilder firstBuilder = OpBuilder::atBlockEnd(firstCycle);
    if (plainWake &&
        failed(emitFirstCycle(firstBuilder, resume, initialWaitOperands)))
      return failure();
  }

  OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
  if (failed(emitCycle(waitBuilder, resume, wait->getArguments())))
    return failure();
  OpBuilder resumeBuilder = OpBuilder::atBlockEnd(resume);
  Value one = arith::ConstantOp::create(
      resumeBuilder, location, countType,
      resumeBuilder.getIntegerAttr(countType, APInt(*countWidth, 1)));
  Value zero = arith::ConstantOp::create(
      resumeBuilder, location, countType,
      resumeBuilder.getIntegerAttr(countType, APInt(*countWidth, 0)));
  Value remaining = arith::SubIOp::create(resumeBuilder, location,
                                          resume->getArgument(0), one);
  Value more = arith::CmpIOp::create(resumeBuilder, location,
                                     arith::CmpIPredicate::ne, remaining, zero);
  SmallVector<Value> nextWaitOperands{remaining};
  llvm::append_range(nextWaitOperands, resume->getArguments().drop_front());
  ValueRange finalOperands = resume->getArguments().drop_front();
  cf::CondBranchOp::create(resumeBuilder, location, more, wait,
                           nextWaitOperands, continuation, finalOperands);
  clockingEventContinuations[continuation] = {*clock, {}, clockingEdge};
  return success();
}

FailureOr<Value> UnitLowering::readElementAt(Value container, int64_t index,
                                             Location location) {
  Type element = sim::getContainerElement(container.getType());
  Value offset = arith::ConstantIntOp::create(builder, location, index, 64);
  auto array = dyn_cast<sim::AssocArrayType>(container.getType());
  if (!array)
    return readContainerElement(container, offset, element, location);
  FailureOr<Value> key =
      convert(offset, array.getKeyType(), true, location, array.getSignedKey());
  if (failed(key))
    return failure();
  return loadAssocEntry(container, *key, element, location);
}

LogicalResult UnitLowering::emitMixedReadsWait(
    ArrayRef<Value> raw, ArrayRef<Value> converted, Block *continuation,
    Location location, SmallVectorImpl<Value> &observers,
    SmallVectorImpl<Value> &initials, bool reports) {
  auto observe = [&](Value read, bool toBits) {
    auto observed = observeArgument(read, location, nullptr, toBits);
    if (failed(observed))
      return failure();
    observers.push_back(observed->first);
    initials.push_back(observed->second);
    return success();
  };
  // A change wait can compare a whole span of converted bits directly. An
  // observer needs a packed value for each conversion (6.11.2, 7.3.1). Even
  // one read can cover an entire unpacked array, as in a[0].b for U a[1].
  auto observeBits = [&](auto &self, Value read, Type type) -> LogicalResult {
    if (sim::getPackedWidth(type))
      return observe(read, true);
    for (unsigned i = 0, n = sim::getAggregateNumElements(type); i < n; ++i) {
      Type child = sim::getAggregateElementType(type, i);
      sim::StorageView view{{i}, child, 0, *sim::getProvenanceSpan(child)};
      Value part = sim::createStorageView(builder, location, read, view);
      if (failed(self(self, part, child)))
        return failure();
    }
    return success();
  };
  auto netRoot = [](Value read) {
    while (auto extract = read.getDefiningOp<sim::SimNetExtractOp>())
      read = extract.getInput();
    return read;
  };
  llvm::SmallDenseSet<Value, 4> nets;
  for (Value read : converted) {
    auto net = dyn_cast<sim::NetType>(read.getType());
    if (net)
      nets.insert(netRoot(read));
    Type type = net ? net.getElementType() : getReferenceElementType(read);
    if (failed(observeBits(observeBits, read, type)))
      return failure();
  }
  // A net update can publish both selects together. Compare the raw
  // select too, so a change in the converted part alone cannot count
  // as a change of the raw part (9.4.2).
  SmallVector<Value> dependencies;
  for (Value read : raw) {
    if (read.getDefiningOp<sim::SimNetExtractOp>() &&
        nets.contains(netRoot(read))) {
      if (failed(observe(read, false)))
        return failure();
    } else {
      dependencies.push_back(read);
    }
  }
  emitReportedReadsWait(dependencies, continuation, reports, observers,
                        initials);
  return success();
}

FailureOr<std::pair<Value, Value>>
UnitLowering::observeArgument(Value reference, Location location,
                              const ContainerElement *select, bool toBits) {
  // A ref stays bound to its element (7.10.3). A static select follows
  // the index even after a queue shifts (11.5.3). Watch the owner so that
  // a replacement with the same element keeps future mutations visible.
  // `reads` gets the arrays that the element is found in. Their mutations
  // change it in place.
  auto read = [&](UnitLowering &unit, Value ref,
                  llvm::SetVector<Value> &reads) -> FailureOr<Value> {
    llvm::SaveAndRestore<llvm::SetVector<Value> *> recording(
        unit.observedDependencies, &reads);
    // The wait names the variable only for the observer.
    bool watched = unit.sensitivity.contains(ref);
    auto forget = llvm::scope_exit([&] {
      if (!watched)
        unit.sensitivity.remove(ref);
    });
    if (select && select->select) {
      Operation *root = select->select;
      while (!root->hasAttr("referenced_path") ||
             isa<semantic::SVMemberAccessExpressionOp>(root))
        root = getChildren(root).front();
      auto path = root->getAttrOfType<StringAttr>("referenced_path");
      Value &binding = unit.values[path.getValue()];
      Value bound = std::exchange(binding, ref);
      FailureOr<Value> value = unit.lowerExpression(select->select);
      unit.values[path.getValue()] = bound;
      return value;
    }
    auto value = unit.loadReference(ref, location);
    if (!select || failed(value))
      return value;
    unit.recordContainerSizeRead(*value, location);
    return unit.readElementAt(*value, select->key, location);
  };
  llvm::SetVector<Value> arrays;
  FailureOr<Value> latest = read(*this, reference, arrays);
  if (failed(latest))
    return failure();
  Type type = latest->getType();
  auto getScalar = [&](UnitLowering &unit, Value value) -> FailureOr<Value> {
    if (isa<sim::ClassHandleType>(type))
      return sim::SimClassIdOp::create(unit.builder, location,
                                       unit.builder.getI64Type(), value)
          .getResult();
    if (isa<FloatType>(type))
      return value;
    auto packed = unit.toPackedScalar(value, location);
    if (failed(packed) || !toBits || isa<IntegerType>(packed->getType()))
      return packed;
    auto bits = unit.builder.getIntegerType(*sim::getPackedWidth(type));
    return sim::SimLogicToBitsOp::create(unit.builder, location, bits, *packed)
        .getResult();
  };
  bool scalar =
      isa<FloatType, sim::ClassHandleType>(type) || sim::getPackedWidth(type);
  // The runtime compares a scalar with the value it had. The evaluator compares
  // any other value with a copy of the one it had.
  FailureOr<Value> initial = failure();
  SmallVector<Value> captures{reference};
  if (scalar) {
    initial = getScalar(*this, *latest);
  } else {
    bool boxed = getDisplayedValueType(type) != type;
    FailureOr<Value> copy = boxed ? boxValue(*latest, location)
                                  : cloneSequentialValue(*latest, location);
    if (failed(copy))
      return failure();
    captures.push_back(*copy);
    initial = Value(arith::ConstantIntOp::create(builder, location, 0, 1));
  }
  if (failed(initial))
    return failure();
  Type resultType = initial->getType();
  sim::SimFuncOp evaluator = outlineObserver(
      (function.getSymName() + ".$changed_argument").str(),
      "implicit event argument", ValueRange(captures).getTypes(), resultType,
      ObserverResult::Value, location);
  UnitLowering nested(evaluator, loweringInputs, designOp, {});
  Block &entry = evaluator.getBody().front();
  nested.setCurrent(&entry);
  llvm::SetVector<Value> nestedArrays;
  FailureOr<Value> now = read(nested, entry.getArgument(1), nestedArrays);
  if (failed(now))
    return failure();
  // Each evaluation reports the arrays that it reads now (9.4.2).
  for (Value array : nestedArrays)
    if (select && isa<sim::ManagedWatchType>(array.getType())) {
      OpBuilder::InsertionGuard guard(nested.builder);
      nested.builder.setInsertionPointAfterValue(array);
      sim::SimObserverManagedReadOp::create(nested.builder, location,
                                            entry.getArgument(0), array);
    }
  FailureOr<Value> result = failure();
  if (scalar) {
    result = getScalar(nested, *now);
  } else {
    Value earlier = entry.getArgument(2);
    if (earlier.getType() != type) {
      Value first =
          arith::ConstantIntOp::create(nested.builder, location, 0, 64);
      earlier = sim::SimContainerReadOp::create(nested.builder, location, type,
                                                earlier, first);
    }
    nested.comparesForChange = true;
    FailureOr<Value> same = nested.conditionalEqual(
        *now, earlier, type, location, /*caseEquality=*/true);
    if (failed(same))
      return failure();
    Value one = arith::ConstantIntOp::create(nested.builder, location, 1, 1);
    result =
        arith::XOrIOp::create(nested.builder, location, *same, one).getResult();
  }
  if (failed(result))
    return failure();
  sim::SimReturnOp::create(nested.builder, location, ValueRange{*result});
  sim::mark<sim::metadata::Lowered>(evaluator);
  auto captured = static_cast<uint32_t>(captures.size());
  captures.push_back(reference);
  for (Value array : arrays) {
    if (!select || !isa<sim::ManagedWatchType>(array.getType()))
      continue;
    FailureOr<Value> watch =
        dominatesCurrent(array) ? array : rematerializeImplicitWatch(array);
    if (failed(watch))
      return emitError(location)
             << "cannot wait for an element of this array here";
    captures.push_back(*watch);
  }
  Value observer = sim::SimObserverBindOp::create(
      builder, location,
      sim::ObserverType::get(builder.getContext(), resultType),
      evaluator.getSymName(), captures, captured);
  return std::pair(observer, *initial);
}

LogicalResult UnitLowering::lowerTiming(Operation *control,
                                        Operation *statement) {
  Location location = getSemanticLocation(control);
  SmallVector<Operation *> children = getChildren(control);
  auto lowerControlledStatement =
      [&](Operation *sampledClock) -> LogicalResult {
    Operation *savedClock = activeSampledClock;
    activeSampledClock = sampledClock;
    LogicalResult result = lowerStatement(statement);
    activeSampledClock = savedClock;
    return result;
  };

  if (isa<semantic::SVImplicitEventControlOp>(control)) {
    // Lower the statement before building its wait. Only identifiers in
    // the statement itself contribute, including call arguments (9.4.2.2).
    Block *waitBlock = current;
    Block *continuation = addBlock();
    setCurrent(continuation);
    llvm::SetVector<Value> dependencies;
    llvm::SetVector<Value> *saved = observedDependencies;
    llvm::DenseSet<Value> activationLocals;
    llvm::DenseSet<Value> *savedActivationLocals =
        implicitEventActivationLocals;
    llvm::SetVector<Value> *savedImplicitEventDependencies =
        implicitEventDependencies;
    observedDependencies = &dependencies;
    implicitEventActivationLocals = &activationLocals;
    implicitEventDependencies = &dependencies;
    EventReads reads;
    auto *outerReads = std::exchange(implicitEventReads, &reads);
    LogicalResult result = lowerControlledStatement(nullptr);
    observedDependencies = saved;
    implicitEventActivationLocals = savedActivationLocals;
    implicitEventDependencies = savedImplicitEventDependencies;
    implicitEventReads = outerReads;
    if (failed(result))
      return failure();
    // Variables of this activation do not exist at its outer control.
    // Enclosing automatics do, even inside a fork (6.21, 9.4.2.2).
    dependencies.remove_if([&](Value dependency) {
      return activationLocals.contains(dependency);
    });
    if (savedActivationLocals)
      savedActivationLocals->insert(activationLocals.begin(),
                                    activationLocals.end());
    // IEEE 1800-2017 9.4.2.2: an enclosing implicit event list covers every
    // read of the statement it controls, and this nested statement is part of
    // it. Only the identifiers of a nested event *expression* are excluded,
    // and an implicit list has none.
    if (saved)
      saved->insert_range(dependencies);
    if (outerReads)
      for (Value dependency : dependencies)
        (*outerReads)[dependency].append(reads[dependency]);
    Operation *source = outlinedControls.lookup(control);
    snapshot.warnOmittedRead(source ? source : control, "@*",
                             dependencies.empty());
    Block *statementEnd = current;
    if (dependencies.empty()) {
      // IEEE 1800-2017 9.4.2.2 derives the implicit event expression from
      // readable operands in the controlled statement.  If there are none,
      // the process has no event that can resume it.  Keep the continuation
      // in the CFG for ordinary structured lowering, but permanently suspend
      // instead of rejecting the legal (and intentionally inert) process.
      setCurrent(waitBlock);
      auto suspend = sim::SimSuspendForeverOp::create(
          builder, location, ValueRange{}, schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr{}, continuation);
      sim::mark<sim::metadata::ImplicitEventWait>(suspend);
      setCurrent(statementEnd);
      return success();
    }
    setCurrent(waitBlock);
    SmallVector<Value> waited;
    waited.reserve(dependencies.size());
    Operation *waitStart = waitBlock->empty() ? nullptr : &waitBlock->back();
    SmallVector<Value> observers, initials;
    SmallVector<Value> converted, eventHolders;
    for (Value dependency : dependencies) {
      // What recordHeldEvents adds is a value, and anything else is a watch, a
      // variable or a net.
      if (sim::getContainerElement(dependency.getType()) ||
          isa<sim::UnpackedStructType, sim::UnpackedArrayType>(
              dependency.getType())) {
        eventHolders.push_back(dependency);
        continue;
      }
      // We take @* to watch the whole named variable (9.4.2.2). When
      // a member converts on read (7.3.1), take each name as in an explicit
      // event list. A read of u.b[5] or u.raw[0] compares bit 5 after
      // conversion and bit 0 as stored. A raw read of all of u still covers
      // both.
      auto found = reads.find(dependency);
      if (found != reads.end() && !found->second.converted.empty() &&
          !found->second.readsWhole()) {
        auto net = dyn_cast<sim::NetType>(dependency.getType());
        Type type =
            net ? net.getElementType() : getReferenceElementType(dependency);
        auto addViews = [&](ReferenceWindows &ranges,
                            SmallVectorImpl<Value> &values) {
          llvm::sort(ranges);
          ranges.erase(std::unique(ranges.begin(), ranges.end()), ranges.end());
          SmallVector<sim::StorageView> parts;
          for (auto [offset, width] : ranges)
            if (!sim::planStorageViews(type, offset, width, UINT_MAX, parts))
              return failure();
          for (const auto &part : parts)
            values.push_back(
                sim::createStorageView(builder, location, dependency, part));
          return success();
        };
        // Every converted change also changes the raw bits (6.11.2).
        auto &windows = found->second;
        llvm::erase_if(windows.converted, [&](auto bits) {
          return llvm::any_of(windows.raw, [&](auto raw) {
            return raw.first <= bits.first && raw.second >= bits.second &&
                   bits.first - raw.first <= raw.second - bits.second;
          });
        });
        // With every converted bit also read raw, the ordinary whole-name
        // rule applies (9.4.2.2).
        if (windows.converted.empty()) {
          waited.push_back(dependency);
          continue;
        }
        if (failed(addViews(windows.raw, waited)) ||
            failed(addViews(windows.converted, converted)))
          return emitError(location) << "@* can't wait for this member";
        continue;
      }
      if (isa<sim::ArgumentRefType>(dependency.getType())) {
        if (!dominatesCurrent(dependency))
          return emitError(location) << "@* can't wait for this ref argument",
                 failure();
        auto observed = observeArgument(dependency, location);
        if (failed(observed))
          return failure();
        observers.push_back(observed->first);
        initials.push_back(observed->second);
        continue;
      }
      // Only a field of the task's own receiver needs a new reference at
      // the wait (8.11). Ordinary named dependencies already dominate it.
      if (!dependency.getDefiningOp<sim::SimManagedWatchOp>()) {
        waited.push_back(dependency);
        continue;
      }
      FailureOr<Value> watch = rematerializeImplicitWatch(dependency);
      if (failed(watch))
        return failure();
      if (llvm::none_of(waited, [&](Value earlier) {
            return computesSameValue(earlier, *watch, waitBlock, waitStart);
          }))
        waited.push_back(*watch);
    }
    if (failed(reportEventsAtWait(eventHolders, /*reporting=*/false)))
      return failure();
    if (!observers.empty() || !eventHolders.empty() ||
        llvm::any_of(waited, [](Value value) {
          auto watch = value.getDefiningOp<sim::SimManagedWatchOp>();
          return watch && watch.getKind() == sim::ManagedWatchKind::Event;
        })) {
      if (failed(emitMixedReadsWait(waited, converted, continuation, location,
                                    observers, initials,
                                    !eventHolders.empty())))
        return failure();
      setCurrent(statementEnd);
      return success();
    }
    SmallVector<int32_t> edges(waited.size(),
                               static_cast<int32_t>(sim::EdgeKind::Change));
    bool realBitsWait = watchesUnionRealBits(waited) ||
                        (watchesRealType(waited) && observesRealBits(statement));
    Operation *suspend = nullptr;
    llvm::append_range(waited, converted);
    edges.append(converted.size(), sim::changeToBits);
    if (waited.size() == 1 && converted.empty()) {
      suspend = sim::SimSuspendChangeOp::create(
          builder, location, waited.front(), ValueRange{},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          continuation);
    } else {
      suspend = sim::SimSuspendAnyOp::create(
          builder, location, waited, builder.getDenseI32ArrayAttr(edges),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          continuation);
    }
    sim::mark<sim::metadata::ImplicitEventWait>(suspend);
    ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
        suspend, builder.getUnitAttr());
    if (control == topLevelWildcardControl)
      ::talos::schedule::set<schedule::metadata::topLevelWildcardWait>(
          suspend, builder.getUnitAttr());
    if (realBitsWait)
      ::talos::schedule::set<schedule::metadata::realBitsWait>(
          suspend, builder.getUnitAttr());
    setCurrent(statementEnd);
    return success();
  }

  if (isa<semantic::SVRepeatedEventControlOp>(control)) {
    Block *continuation = addBlock();
    if (failed(emitRepeatedEventSuspend(control, continuation)))
      return failure();
    return lowerControlledStatement(nullptr);
  }

  Block *continuation = addBlock();
  // A new timing boundary ends any clocking occurrence inherited while this
  // continuation block was allocated. emitEventSuspend reattaches it only for
  // a virtual clocking-block event.
  timingBoundaryContinuations.insert(continuation);
  if (isa<semantic::SVDelayControlOp>(control)) {
    FailureOr<Value> delay = lowerDelayValue(control);
    if (failed(delay))
      return failure();
    sim::SimSuspendDelayOp::create(
        builder, location, *delay, schedule::TimingSiteAttr{}, ValueRange{},
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  } else if (isa<semantic::SVOneStepDelayControlOp>(control)) {
    if (!children.empty()) {
      unsupported(control) << " (#1step inventory)";
      return failure();
    }
    Value delay = sim::SimTimeConstantOp::create(
        builder, location, sim::TimeType::get(function.getContext()),
        builder.getI64IntegerAttr(1));
    sim::SimSuspendDelayOp::create(
        builder, location, delay, schedule::TimingSiteAttr{}, ValueRange{},
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  } else if (auto cycle = dyn_cast<semantic::SVCycleDelayControlOp>(control)) {
    if (failed(emitCycleDelaySuspend(cycle, continuation)))
      return failure();
  } else if (isa<semantic::SVSignalEventControlOp,
                 semantic::SVEventListControlOp>(control)) {
    llvm::SaveAndRestore<bool> procedural(proceduralEventControl, true);
    if (failed(emitEventSuspend(control, continuation)))
      return failure();
    if (control == topLevelAlwaysControl) {
      // A wait that rereads an iff condition after resuming (9.4.2.3) ends
      // in that check, whose only predecessor ends in the wait.
      Operation *wait = current->getTerminator();
      if (!sim::isSuspensionOp(wait))
        if (Block *suspended = current->getSinglePredecessor())
          wait = suspended->getTerminator();
      ::talos::schedule::set<schedule::metadata::repeatingAlwaysWait>(
          wait, builder.getUnitAttr());
    }
  } else {
    unsupported(control) << " (timing control)";
    return failure();
  }
  setCurrent(continuation);
  return lowerControlledStatement(
      isa<semantic::SVSignalEventControlOp>(control) ? control : nullptr);
}

/// The blocks from `entry` on that evaluate a condition; the last one still has
/// no terminator.
static llvm::SmallSetVector<Block *, 8> getEvaluation(Block *entry) {
  llvm::SmallSetVector<Block *, 8> blocks;
  blocks.insert(entry);
  for (size_t index = 0; index != blocks.size(); ++index)
    if (Block *block = blocks[index]; block->mightHaveTerminator())
      blocks.insert_range(block->getSuccessors());
  return blocks;
}

/// Whether it is proven that `blocks` read nothing but the storage and the nets
/// `watched`, and scratch storage of their own. The dependencies that lowering
/// an expression records are no proof: they leave out reads that the captures
/// of an observer have, such as the member that a virtual interface selects
/// (IEEE 1800-2023 25.9) or the actual behind a nested select of a ref argument
/// (13.5.2).
static bool readsOnlyWatched(const llvm::SmallSetVector<Block *, 8> &blocks,
                             ArrayRef<Value> watched,
                             const DenseMap<Value, Value> &containerSources) {
  // IEEE 1800-2023 9.4.3: replacing a container and mutating it in
  // place are different changes. Check the load of the holder separately
  // from each operation that reads the object it holds.
  auto watchesObject = [&](Value input, sim::ManagedWatchKind kind) {
    while (Value source = containerSources.lookup(input))
      input = source;
    return llvm::any_of(watched, [&](Value dependency) {
      auto watch = dependency.getDefiningOp<sim::SimManagedWatchOp>();
      return watch && watch.getKind() == kind && watch.getInput() == input;
    });
  };
  auto isScratch = [&](Value reference) {
    auto scratch = reference.getDefiningOp<sim::SimRefAllocOp>();
    return scratch && blocks.contains(scratch->getBlock());
  };
  auto isKnown = [&](Value reference, bool written) {
    while (!isScratch(reference) &&
           (written || !llvm::is_contained(watched, reference))) {
      auto view = reference.getDefiningOp<ViewLikeOpInterface>();
      if (!view)
        return false;
      reference = view.getViewSource();
    }
    return true;
  };
  auto mayReadOther = [&](Operation *operation) {
    if (isa<sim::SimContextStorageOp, sim::SimContextNetOp, sim::SimRefAllocOp>(
            operation))
      return false;
    // Any other use of the context may read the state of the simulation.
    if (llvm::any_of(operation->getOperandTypes(),
                     llvm::IsaPred<sim::ContextType>))
      return true;
    if (isa<sim::SimManagedWatchOp>(operation))
      return false;
    if (auto load = dyn_cast<sim::SimManagedLoadOp>(operation))
      return !watchesObject(load.getReference(), sim::ManagedWatchKind::Field);
    if (isa<sim::SimContainerSizeOp, sim::SimContainerReadOp,
            sim::SimAssocExistsOp, sim::SimAssocReadOp, sim::SimAssocTryReadOp>(
            operation))
      return !watchesObject(operation->getOperand(0),
                            sim::ManagedWatchKind::ContainerSize);
    // The comparison also reads the elements of nested containers.
    if (auto equal = dyn_cast<sim::SimContainerEqualOp>(operation))
      return sim::getContainerElement(
                 sim::getContainerElement(equal.getLeft().getType())) ||
             llvm::any_of(equal->getOperands(), [&](Value container) {
               return !watchesObject(container,
                                     sim::ManagedWatchKind::ContainerSize);
             });
    // The empty fallback of a read of an uninitialized associative
    // array has no other owner (7.8). The original holder is watched.
    if (isa<sim::SimAssocCreateOp>(operation))
      return false;
    if (isMemoryEffectFree(operation))
      return false;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
      return !isKnown(load.getReference(), /*written=*/false);
    if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
      return !isKnown(read.getNet(), /*written=*/false);
    if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
      return !isKnown(store.getReference(), /*written=*/true);
    return true;
  };
  return llvm::none_of(blocks, [&](Block *block) {
    return block
        ->walk([&](Operation *operation) {
          return mayReadOther(operation) ? WalkResult::interrupt()
                                         : WalkResult::advance();
        })
        .wasInterrupted();
  });
}

LogicalResult UnitLowering::lowerWait(semantic::SVWaitStatementOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 2) {
    unsupported(op) << " (wait inventory)";
    return failure();
  }

  Block *conditionBlock = addBlock();
  Block *suspendBlock = addBlock();
  Block *bodyBlock = addBlock();
  emitBranch(conditionBlock);
  setCurrent(conditionBlock);
  llvm::SetVector<Value> dependencies;
  llvm::SetVector<Value> *saved = observedDependencies;
  observedDependencies = &dependencies;
  // Only this copy of the condition precedes the wait. Its separate
  // observer must still refresh its managed reads on every test (9.4.3).
  if (!sim::has<sim::metadata::ReportsCalleeReads>(op))
    sim::remove<sim::metadata::ReportsManagedReads>(children[0]);
  bool reportsCallee = beginCalleeReads(children[0], location);
  FailureOr<Value> conditionValue = lowerExpression(children[0]);
  observedDependencies = saved;
  if (failed(conditionValue))
    return failure();
  FailureOr<Value> condition = truthValue(*conditionValue, location);
  if (failed(condition))
    return failure();

  // Match watches at their read sites. Rematerialization below rebuilds
  // the same paths at the decision, including the null checks, and can
  // introduce additional loads which are not part of the condition.
  const auto evaluated = getEvaluation(conditionBlock);
  bool covered = readsOnlyWatched(evaluated, dependencies.getArrayRef(),
                                  materializedContainerSources);
  // Short-circuit operators can place a managed read in a block which does
  // not dominate the suspension block.  Materialize each managed dependency
  // from the post-evaluation state at the condition merge.  Besides producing
  // valid SSA, this is required for expressions whose evaluation changes a
  // container-valued field: the waiter must observe the container which is
  // current when it actually suspends.
  SmallVector<Value> stableDependencies;
  stableDependencies.reserve(dependencies.size());
  Block *waitBlock = current;
  Operation *waitStart = waitBlock->empty() ? nullptr : &waitBlock->back();
  bool reportedWhereMade = false;
  SharedSelections selections(*this);
  for (Value dependency : dependencies) {
    FailureOr<Value> stable = rematerializeManagedWatch(dependency);
    if (failed(stable) && dependency.getDefiningOp<sim::SimManagedWatchOp>()) {
      reportManagedWatchWhereMade(dependency, conditionBlock, nullptr);
      reportedWhereMade = true;
      continue;
    }
    if (failed(stable))
      return emitError(location)
                 << "managed wait dependency cannot be materialized at the "
                    "stable condition point",
             failure();
    // Two reads of one dynamic array each watch it: wait on it once.
    if (llvm::none_of(stableDependencies, [&](Value earlier) {
          return computesSameValue(earlier, *stable, waitBlock, waitStart);
        }))
      stableDependencies.push_back(*stable);
  }
  // A condition that writes is evaluated for each change it depends on.
  // Built-in methods such as size() lower to their individual operations,
  // whose reads and effects are checked above. User calls may read more.
  bool calls = false, writes = false;
  children[0]->walk([&](Operation *expression) {
    auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression);
    auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
    calls |=
        (call && !call.getIsSystemCall()) ||
        isa<semantic::SVNewClassExpressionOp, semantic::SVNewArrayExpressionOp,
            semantic::SVNewCovergroupExpressionOp>(expression);
    writes |= isa<semantic::SVAssignmentExpressionOp>(expression) ||
              (unary && isIncrementOrDecrement(unary.getOperatorKind()));
  });
  // What a subroutine the condition calls reads is known when it runs, and the
  // observer of a condition that writes a variable depends on it as well.
  if (dependencies.empty() && !writes && !reportsCallee) {
    std::optional<bool> truth = foldConstantTruth(*condition);
    // Sampled values are no dependencies here, whether the condition reads them
    // or a subroutine that it calls: materializeSampledWakeups adds them to the
    // observer, and refuses a condition that reads nothing.
    if (!truth && !sim::has<sim::metadata::Observer>(children[0])) {
      unsupported(op)
          << " (computed wait condition has no readable dependency)";
      return failure();
    }
    if (truth) {
      emitBranch(*truth ? bodyBlock : suspendBlock);
      if (!*truth) {
        setCurrent(suspendBlock);
        sim::SimSuspendForeverOp::create(builder, location, ValueRange{},
                                         schedule::ContinuationSiteAttr{},
                                         sim::EventRegionAttr{}, bodyBlock);
      } else
        suspendBlock->erase();
      setCurrent(bodyBlock);
      return lowerStatement(children[1]);
    }
  }
  // IEEE 1800-2023 9.4, 9.4.3: the process tests the condition, waits for a
  // change of what it reads and tests it again when it runs, as in a while loop
  // around an event control.
  auto waitForChange = [&](ArrayRef<Value> watched) {
    auto decision =
        cf::CondBranchOp::create(builder, location, *condition, bodyBlock,
                                 ValueRange{}, suspendBlock, ValueRange{});
    setCurrent(suspendBlock);
    Operation *suspend;
    if (watched.size() == 1) {
      suspend = sim::SimSuspendChangeOp::create(
          builder, location, watched.front(), ValueRange{},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          conditionBlock);
    } else {
      SmallVector<int32_t> edges(watched.size(),
                                 static_cast<int32_t>(sim::EdgeKind::Change));
      suspend = sim::SimSuspendAnyOp::create(
          builder, location, watched, builder.getDenseI32ArrayAttr(edges),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
          conditionBlock);
    }
    ::talos::schedule::set<::talos::schedule::Field::ConditionWait>(
        suspend, builder.getUnitAttr());
    ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
        suspend, builder.getUnitAttr());
    if (watchesUnionRealBits(watched) ||
        (watchesRealType(watched) && observesRealBits(children[0])))
      ::talos::schedule::set<schedule::metadata::realBitsWait>(
          suspend, builder.getUnitAttr());
    conditionTests.push_back(
        {suspend, decision,
         sim::has<sim::metadata::FlushesDeferredReports>(op)});
    setCurrent(bodyBlock);
    return lowerStatement(children[1]);
  };
  // A virtual-interface member that can select several instances' storage
  // depends on the interface handle as well (IEEE 1800-2023 25.9), so one
  // storage cannot decide the condition.
  // Nor can a wait watch a ref argument of a method directly (13.5.2).
  // A select that reaches outside of its value is watched through what it
  // reads. An element of a container and a character of a string are no storage
  // of their own.
  if (reportedWhereMade || selectsAmongVirtualInterfaceTargets(children[0]) ||
      readsDynamicContainerValueWithin(children[0]) ||
      stableDependencies.size() != 1 ||
      isa<sim::ManagedWatchType, sim::ArgumentRefType>(
          stableDependencies.front().getType()) ||
      !isAddressableExpression(children[0]) ||
      maySelectOutsideValue(children[0]) || !storageDecidesTruth(children[0])) {
    // A reference made only on the right of a short-circuit operator
    // need not dominate the wait. Managed watches are rebuilt at the
    // decision, after all branches of the test have joined.
    auto knownAtWait = [&](Value dependency) {
      Block *made = dependency.getParentBlock();
      if (auto watch = dependency.getDefiningOp<sim::SimManagedWatchOp>())
        return watch.getKind() == sim::ManagedWatchKind::Field ||
               watch.getKind() == sim::ManagedWatchKind::ContainerSize;
      return isa<sim::RefType, sim::NetType>(dependency.getType()) &&
             (made == waitBlock || made == conditionBlock ||
              !evaluated.contains(made));
    };
    if (covered && !writes && !calls && !reportedWhereMade &&
        !stableDependencies.empty() &&
        !selectsAmongVirtualInterfaceTargets(children[0]) &&
        llvm::all_of(stableDependencies, knownAtWait))
      return waitForChange(stableDependencies);
    if (!sim::has<sim::metadata::Observer>(children[0])) {
      unsupported(op) << " (computed wait condition requires an observer)";
      return failure();
    }
    // A true condition continues without arming a wait (9.4.3). Only
    // this path still owns the reports when it reaches the body.
    Block *ready = bodyBlock;
    bool reports = reportedWhereMade || reportsCallee;
    if (reports) {
      ready = addBlock();
      OpBuilder done = OpBuilder::atBlockEnd(ready);
      sim::SimObserverReadsDiscardOp::create(done, location,
                                             function.getArgument(0));
      cf::BranchOp::create(done, location, bodyBlock);
    }
    cf::CondBranchOp::create(builder, location, *condition, ready, ValueRange{},
                             suspendBlock, ValueRange{});
    setCurrent(suspendBlock);
    SmallVector<Value> managedDependencies;
    for (Value dependency : stableDependencies)
      if (isa<sim::ManagedWatchType>(dependency.getType()))
        managedDependencies.push_back(dependency);
    reserveCalleeReads(children[0], managedDependencies);
    if (reportedWhereMade &&
        llvm::none_of(managedDependencies, [](Value dependency) {
          return isa<sim::ManagedWatchType>(dependency.getType());
        }))
      managedDependencies.push_back(
          sim::SimManagedWatchNullOp::create(builder, location));
    FailureOr<Value> observer = bindObserver(children[0], managedDependencies);
    if (failed(observer))
      return failure();
    SmallVector<Value> values{*observer, *condition};
    auto suspend = sim::SimSuspendObserveOp::create(
        builder, location, values, 0, ArrayRef<int32_t>{0},
        ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr{}, bodyBlock);
    if (reports)
      sim::mark<sim::metadata::ReportsManagedReads>(suspend);
    ::talos::schedule::set<::talos::schedule::Field::ConditionWait>(
        suspend, builder.getUnitAttr());
    setCurrent(bodyBlock);
    return lowerStatement(children[1]);
  }
  FailureOr<Value> watched = lowerWatchedHandle(children[0], /*lvalue=*/true);
  if (failed(watched))
    return failure();
  if (!isa<sim::RefType, sim::NetType>((*watched).getType())) {
    unsupported(op) << " (wait condition is not directly watchable)";
    return failure();
  }
  return waitForChange(*watched);
}

LogicalResult
UnitLowering::lowerEventTrigger(semantic::SVEventTriggerStatementOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  size_t expected = op.getHasTimingControl() ? 2 : 1;
  if (children.size() != expected) {
    unsupported(op) << " (event trigger inventory)";
    return failure();
  }
  if (op.getHasTimingControl() && !op.getIsNonblocking()) {
    emitError(location) << "a timed named-event trigger must be nonblocking";
    return failure();
  }
  FailureOr<Value> event = lowerExpression(children.front());
  if (failed(event))
    return failure();
  if (!isa<sim::EventType>((*event).getType())) {
    emitError(location) << "event trigger operand is not an event handle";
    return failure();
  }
  // IEEE 1800-2023 15.5.1: `->>` with an event control does not block; once
  // the control occurs, the event is triggered in the NBA region.
  if (op.getHasTimingControl() && !isa<semantic::SVDelayControlOp>(children[1]))
    return emitDeferredEventAction(
        op, children[1],
        {{*event, sim::CaptureKind::Formal, /*retainReference=*/false}},
        location, [&](UnitLowering &lowering, ValueRange arguments) {
          sim::SimEventTriggerOp::create(lowering.builder, location,
                                         arguments.front(), Value{},
                                         lowering.builder.getBoolAttr(true),
                                         schedule::EventSiteAttr{}, UnitAttr{});
          return success();
        });
  Value delay;
  if (op.getHasTimingControl()) {
    FailureOr<Value> loweredDelay = lowerDelayValue(children[1]);
    if (failed(loweredDelay))
      return failure();
    delay = *loweredDelay;
  }
  sim::SimEventTriggerOp::create(builder, location, *event, delay,
                                 builder.getBoolAttr(op.getIsNonblocking()),
                                 schedule::EventSiteAttr{}, UnitAttr{});
  return success();
}

} // namespace talos::simlowering
