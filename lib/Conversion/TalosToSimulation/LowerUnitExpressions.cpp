//===- LowerUnitExpressions.cpp - Lower values and selections ---------===//

#include "LowerUnit.h"
#include "PrepareTopology.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/ClockedSample.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {
namespace {

bool isTaggedUnionType(Type type) {
  if (auto packed = dyn_cast<sim::PackedUnionType>(type))
    return packed.getIsTagged();
  if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(type))
    return unpacked.getIsTagged();
  return false;
}

/// Whether the expression around `op` selects a part of its value.
bool isSelectedFrom(Operation *op) {
  Operation *parent = op->getParentOp();
  return isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp,
                         semantic::SVMemberAccessExpressionOp>(parent) &&
         getChildren(parent).front() == op;
}

bool isClockedSampleAggregate(Type type) {
  return isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type);
}

uint64_t clockedSampleLeafID(StringRef identity, uint64_t rootID,
                             ArrayRef<unsigned> path) {
  if (path.empty())
    return rootID;
  std::string key = (Twine("$clocked_sample_leaf|") + identity).str();
  for (unsigned ordinal : path)
    key += (Twine("|") + Twine(ordinal)).str();
  return stableCodeUnitID(key);
}

/// Whether an input skew with `skewEdge` samples at an edge of the clock at
/// which the clocking event, at `eventEdge` of it, need not occur. Every edge
/// includes that of the event.
bool isDistinctSkewEdge(semantic::EdgeKind skewEdge,
                        semantic::EdgeKind eventEdge) {
  return skewEdge != semantic::EdgeKind::Change &&
         skewEdge != semantic::EdgeKind::Both && skewEdge != eventEdge;
}

FailureOr<uint64_t> parseClockingInputSkew(Operation *op, StringRef delayName,
                                           StringRef delayIsRealName,
                                           StringRef timeUnitName,
                                           StringRef timePrecisionName,
                                           uint64_t designPrecisionFS,
                                           Location location) {
  auto spelling = op->getAttrOfType<StringAttr>(delayName);
  auto unit = op->getAttrOfType<IntegerAttr>(timeUnitName);
  auto precision = op->getAttrOfType<IntegerAttr>(timePrecisionName);
  if (!spelling || !unit || !precision || unit.getValue().isZero() ||
      precision.getValue().isZero())
    return emitError(location) << "clocking input has invalid numeric skew",
           failure();
  uint64_t unitFS = unit.getValue().getZExtValue();
  uint64_t precisionFS = precision.getValue().getZExtValue();
  auto isRealAttr = op->getAttrOfType<BoolAttr>(delayIsRealName);
  bool isReal = isRealAttr && isRealAttr.getValue();
  long double scaled = 0;
  if (isReal) {
    double amount = 0;
    if (spelling.getValue().getAsDouble(amount) || !std::isfinite(amount) ||
        amount < 0)
      return emitError(location)
                 << "clocking input skew is not finite and nonnegative",
             failure();
    scaled = std::round(amount * static_cast<long double>(unitFS) /
                        static_cast<long double>(precisionFS)) *
             precisionFS;
  } else {
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(spelling.getValue(), 64, location);
    if (failed(parsed))
      return failure();
    if (!parsed->unknown.isZero() || parsed->value.isNegative())
      return emitError(location)
                 << "clocking input skew is not a known nonnegative value",
             failure();
    scaled = static_cast<long double>(parsed->value.getZExtValue()) * unitFS;
  }
  // IEEE 1800-2017 14.4 counts a bare skew in the clocking scope's own time
  // units, which `scaled` has resolved to femtoseconds. Simulation delays are
  // counted in design-precision ticks.
  scaled /= static_cast<long double>(designPrecisionFS);
  // 2^64 is exactly representable even when long double has only 53 bits of
  // precision. UINT64_MAX would round up and let an overflowing cast through.
  if (scaled >= 0x1p64L)
    return emitError(location) << "clocking input skew exceeds simulation time",
           failure();
  return static_cast<uint64_t>(scaled);
}

} // namespace

bool UnitLowering::isClockedSampleLeafType(Type type) {
  return type &&
         (sim::getPackedWidth(type).has_value() || isa<FloatType>(type));
}

bool UnitLowering::isClockedSampleSupportedType(Type type, unsigned maxLeaves) {
  if (!type)
    return false;
  unsigned remaining = maxLeaves;
  return sim::countClockedSampleLeaves(type, remaining);
}

FailureOr<Value> UnitLowering::emitClockedSampleRead(
    OpBuilder &builder, Location location, Value context, Type type,
    StringRef identity, uint64_t rootID, uint64_t depth, uint64_t age,
    SmallVectorImpl<unsigned> &path, bool strictlyPrior) {
  if (sim::getPackedWidth(type) || sim::isManagedHistoryType(type))
    return sim::SimClockedSampleReadOp::create(
               builder, location, type, context,
               builder.getI64IntegerAttr(
                   clockedSampleLeafID(identity, rootID, path)),
               builder.getI64IntegerAttr(depth), builder.getI64IntegerAttr(age),
               strictlyPrior ? builder.getUnitAttr() : UnitAttr{})
        .getResult();
  // A real is kept as its bits.
  if (auto real = dyn_cast<FloatType>(type)) {
    FailureOr<Value> bits = emitClockedSampleRead(
        builder, location, context, builder.getIntegerType(real.getWidth()),
        identity, rootID, depth, age, path, strictlyPrior);
    if (failed(bits))
      return failure();
    return arith::BitcastOp::create(builder, location, type, *bits).getResult();
  }
  if (!isClockedSampleAggregate(type))
    return emitError(location)
               << "can't sample a clocking block input of this type",
           failure();

  SmallVector<Value> elements;
  unsigned count = sim::getAggregateNumElements(type);
  elements.reserve(count);
  for (unsigned ordinal = 0; ordinal != count; ++ordinal) {
    path.push_back(ordinal);
    FailureOr<Value> element = emitClockedSampleRead(
        builder, location, context, sim::getAggregateElementType(type, ordinal),
        identity, rootID, depth, age, path, strictlyPrior);
    path.pop_back();
    if (failed(element))
      return failure();
    elements.push_back(*element);
  }
  return sim::SimAggregateConstructOp::create(builder, location, type, elements)
      .getResult();
}

LogicalResult UnitLowering::emitClockedSampleUpdate(
    OpBuilder &builder, Location location, Value context, Value current,
    Value gate, StringRef identity, uint64_t rootID, uint64_t depth,
    SmallVectorImpl<unsigned> &path) {
  Type type = current.getType();
  if (sim::getPackedWidth(type) || sim::isManagedHistoryType(type)) {
    sim::SimClockedSampleUpdateOp::create(
        builder, location, context, current, gate,
        builder.getI64IntegerAttr(clockedSampleLeafID(identity, rootID, path)),
        builder.getI64IntegerAttr(depth));
    return success();
  }
  if (auto real = dyn_cast<FloatType>(type)) {
    Value bits = arith::BitcastOp::create(
        builder, location, builder.getIntegerType(real.getWidth()), current);
    return emitClockedSampleUpdate(builder, location, context, bits, gate,
                                   identity, rootID, depth, path);
  }
  if (!isClockedSampleAggregate(type))
    return emitError(location)
           << "can't sample a clocking block input of this type";

  for (unsigned ordinal = 0, count = sim::getAggregateNumElements(type);
       ordinal != count; ++ordinal) {
    Type elementType = sim::getAggregateElementType(type, ordinal);
    Value element = sim::SimAggregateExtractOp::create(
        builder, location, elementType, current, ordinal);
    path.push_back(ordinal);
    LogicalResult updated =
        emitClockedSampleUpdate(builder, location, context, element, gate,
                                identity, rootID, depth, path);
    path.pop_back();
    if (failed(updated))
      return failure();
  }
  return success();
}

FailureOr<Value> UnitLowering::emitPreponedSampleRead(OpBuilder &builder,
                                                      Location location,
                                                      Value context,
                                                      Value source, Type type) {
  // The snapshot of the time step holds the storage of a fixed-size value as
  // it is, with the handles of its strings. One read of the whole value also
  // keeps the overlapping members and the tag of a union.
  bool net = isa<sim::NetType>(source.getType());
  if (net || sim::getSampledValueWidth(type)) {
    Value sampled =
        sim::SimSampledReadOp::create(builder, location, type, context, source);
    markInsensitive(sampled.getDefiningOp());
    // At time zero a net has the sampled default of its data type (16.5.1),
    // even though the resolved value before its first drive can be Z.
    if (net && samplingFunctionOperand && sim::containsFourStateLeaf(type)) {
      Value initial = createDefaultValue(builder, location, type);
      if (!initial)
        return failure();
      Value now = sim::SimTimeNowOp::create(builder, location,
                                            builder.getI64Type(), context);
      Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
      Value first = arith::CmpIOp::create(builder, location,
                                          arith::CmpIPredicate::eq, now, zero);
      return arith::SelectOp::create(builder, location, first, initial, sampled)
          .getResult();
    }
    return sampled;
  }
  if (!isa<sim::RefType>(source.getType()))
    return emitError(location)
               << "can't sample a net of this type",
           failure();
  // The snapshot holds fixed-size values, handles, and dynamic containers
  // snapshotted at Preponed (IEEE 1800-2023 16.5.1). Other unsampleable
  // aggregate members (such as events or chandles) are rejected here.
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType,
          sim::UnpackedUnionType>(type))
    return emitError(location) << "can't sample a value of this type",
           failure();
  return sim::SimRefLoadOp::create(builder, location, type, source).getResult();
}

//===----------------------------------------------------------------------===//
// Expressions
//===----------------------------------------------------------------------===//

FailureOr<Value> UnitLowering::lowerStaticClockingVariable(Operation *op,
                                                           bool lvalue) {
  Location location = getSemanticLocation(op);
  auto direction = op->getAttrOfType<semantic::SVArgumentDirectionAttr>(
      clockingAccessDirectionAttrName);
  if (!direction) {
    emitError(location) << "clocking variable has no access direction";
    return failure();
  }
  if (lvalue) {
    emitError(location)
        << (direction.getValue() == semantic::SVArgumentDirection::In
                ? "cannot write an input clocking variable"
                : "clocking output requires clocking-drive lowering");
    return failure();
  }
  if (direction.getValue() == semantic::SVArgumentDirection::Out) {
    emitError(location) << "cannot read an output clocking variable";
    return failure();
  }
  SmallVector<Operation *> children = getChildren(op);
  size_t childIndex = 0;
  Value sourceObserver;
  bool dynamicSource = false;
  if (op->hasAttr("clocking_source_expression")) {
    if (children.empty()) {
      emitError(location) << "clocking input has no frozen source expression";
      return failure();
    }
    dynamicSource = readsUnsnapshottedClockingSource(children[childIndex]);
    FailureOr<Value> source = bindObserver(children[childIndex++]);
    if (failed(source))
      return failure();
    sourceObserver = *source;
  }
  Value primaryObserver;
  Value conditionObserver;
  if (op->hasAttr(clockingEventHasIffAttrName)) {
    if (children.size() != childIndex + 2) {
      emitError(location)
          << "clocking input with iff has no frozen clock and condition "
             "expressions";
      return failure();
    }
    FailureOr<Value> primary = bindObserver(children[childIndex++]);
    FailureOr<Value> condition = bindObserver(children[childIndex++]);
    if (failed(primary) || failed(condition))
      return failure();
    primaryObserver = *primary;
    conditionObserver = *condition;
  }
  if (children.size() != childIndex) {
    emitError(location) << "clocking input has unexpected frozen expressions";
    return failure();
  }
  auto sourcePath = op->getAttrOfType<StringAttr>(clockingSourcePathAttrName);
  auto clockPath = op->getAttrOfType<StringAttr>(clockingEventPathAttrName);
  auto eventEdge =
      op->getAttrOfType<semantic::EdgeKindAttr>(clockingEventEdgeAttrName);
  auto rawEventEdge =
      op->getAttrOfType<semantic::EdgeKindAttr>(clockingEventRawEdgeAttrName);
  auto skewEdge =
      op->getAttrOfType<semantic::EdgeKindAttr>(clockingInputSkewEdgeAttrName);
  if ((!sourcePath && !sourceObserver) || !clockPath || !eventEdge ||
      !skewEdge) {
    emitError(location)
        << "clocking input has no directly addressable source and clock";
    return failure();
  }
  bool oneStep = op->hasAttr(clockingInputSkewOneStepAttrName);
  bool edgeOnly = op->hasAttr(clockingInputSkewEdgeOnlyAttrName);
  auto delay = op->getAttrOfType<StringAttr>(clockingInputSkewDelayAttrName);
  bool zeroDelay = delay && delay.getValue() == "0";
  uint64_t skewTicks = 0;
  if (!oneStep && !edgeOnly && !zeroDelay) {
    FailureOr<uint64_t> designPrecisionFS =
        designTimePrecisionFemtoseconds(location);
    if (failed(designPrecisionFS))
      return failure();
    FailureOr<uint64_t> parsed = parseClockingInputSkew(
        op, clockingInputSkewDelayAttrName,
        clockingInputSkewDelayIsRealAttrName, clockingTimeUnitAttrName,
        clockingTimePrecisionAttrName, *designPrecisionFS, location);
    if (failed(parsed))
      return failure();
    skewTicks = *parsed;
  }
  bool distinctEdgeSkew = isDistinctSkewEdge(
      skewEdge.getValue(),
      rawEventEdge ? rawEventEdge.getValue() : eventEdge.getValue());
  StringAttr skewClockPath = clockPath;
  ClockSelection skewSelection;
  if (auto rawPath =
          op->getAttrOfType<StringAttr>(clockingEventRawPathAttrName)) {
    skewClockPath = rawPath;
    skewSelection = getClockSelection(op, clockingEventRawElementsAttrName,
                                      clockingEventRawBitAttrName);
  }
  // A process that also drives a net through a clocking output names its driver
  // as the target of an assignment. The sample is that of the net.
  auto lowerSignal = [&](StringRef path) -> FailureOr<Value> {
    if (Value net = values.lookup(path);
        net && isa<sim::NetType>(net.getType()))
      return net;
    return lowerReferencedValue(op, path, /*lvalue=*/true);
  };
  FailureOr<Value> source = sourcePath ? lowerSignal(sourcePath.getValue())
                                       : FailureOr<Value>(Value{});
  FailureOr<Value> clock = lowerSignal(clockPath.getValue());
  auto sourceDescriptor = sourcePath ? descriptorIDs.find(sourcePath.getValue())
                                     : descriptorIDs.end();
  auto clockDescriptor = descriptorIDs.find(clockPath.getValue());
  if (failed(source) || failed(clock))
    return failure();
  if ((!sourceObserver && sourceDescriptor == descriptorIDs.end()) ||
      clockDescriptor == descriptorIDs.end()) {
    emitError(location) << "clocking input has no frozen storage descriptor";
    return failure();
  }
  std::optional<ClockingSkewEdge> skewClock;
  if (distinctEdgeSkew) {
    FailureOr<Value> signal = lowerSignal(skewClockPath.getValue());
    if (failed(signal))
      return failure();
    auto descriptor = descriptorIDs.find(skewClockPath.getValue());
    if (descriptor == descriptorIDs.end())
      return emitError(location)
                 << "clocking input has no frozen storage descriptor",
             failure();
    skewClock = {*signal, descriptor->second,
                 static_cast<sim::EdgeKind>(skewEdge.getValue()),
                 skewSelection};
  }
  // Preparation gives a clocking input whose changes are observed a private
  // storage that mirrors its published sample (IEEE 1800-2023 14.13, 14.15);
  // sensitivity to the sampled value is sensitivity to that storage.
  Value publication;
  uint64_t publicationDescriptor = 0;
  if (auto path = op->getAttrOfType<StringAttr>("referenced_path")) {
    std::string samplePath = getClockingSamplePath(path.getValue());
    if (auto descriptor = descriptorIDs.find(samplePath);
        descriptor != descriptorIDs.end()) {
      FailureOr<Value> sample =
          lowerReferencedValue(op, samplePath, /*lvalue=*/true);
      if (failed(sample) || !isa<sim::RefType>((*sample).getType()))
        return emitError(location)
                   << "clocking input has no private sample storage",
               failure();
      publication = *sample;
      publicationDescriptor = descriptor->second;
      recordSensitivity(publication);
    }
  }
  FailureOr<Value> sample = lowerClockingInputSample(
      *source,
      sourceDescriptor == descriptorIDs.end() ? 0 : sourceDescriptor->second,
      *clock, clockDescriptor->second,
      static_cast<sim::EdgeKind>(eventEdge.getValue()), oneStep, skewTicks,
      location, sourceObserver, primaryObserver, conditionObserver, publication,
      publicationDescriptor, dynamicSource, skewClock);
  if (failed(sample) || !sourceObserver)
    return sample;
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  return convert(*sample, *resultType, /*sourceSigned=*/false, location,
                 isSignedNode(op));
}

// What a constraint of a random object inside `thisObject` reads of its own
// object: a property, `this`, or the result of a method called on it.
FailureOr<Value> UnitLowering::lowerNestedObjectValue(Operation *op,
                                                      bool lvalue) {
  auto objectField = sim::get<sim::metadata::RandomNestedStateField>(op);
  auto concreteTypeAttr =
      sim::get<sim::metadata::RandomNestedStateConcreteType>(op);
  auto storageTypeAttr =
      sim::get<sim::metadata::RandomNestedStateStorageType>(op);
  auto pathAttr = sim::get<sim::metadata::RandomNestedStatePath>(op);
  auto childField = sim::get<sim::metadata::ClassField>(op);
  auto parentType = thisObject
                        ? dyn_cast<sim::ClassHandleType>(thisObject.getType())
                        : sim::ClassHandleType{};
  auto concreteType =
      concreteTypeAttr
          ? dyn_cast<sim::ClassHandleType>(concreteTypeAttr.getValue())
          : sim::ClassHandleType{};
  auto storageType =
      storageTypeAttr
          ? dyn_cast<sim::ClassHandleType>(storageTypeAttr.getValue())
          : sim::ClassHandleType{};
  FailureOr<Type> elementType = getNormalizedSemanticType(op);
  if (lvalue || !parentType || !concreteType || !storageType ||
      failed(elementType)) {
    emitError(getSemanticLocation(op))
        << "nested randomization state capture is malformed";
    return failure();
  }
  Location location = getSemanticLocation(op);
  FailureOr<Value> loaded = loadRandomObject(
      thisObject,
      {objectField, sim::get<sim::metadata::RandomNestedStateElement>(op)},
      storageType, location);
  if (failed(loaded))
    return failure();
  Value object = *loaded;
  Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                 builder.getI1Type(), object);
  Block *missing = addBlock();
  Block *present = addBlock();
  Block *resume = addBlock();
  resume->addArgument(*elementType, location);
  // A null random child contributes neither variables nor constraints. Its
  // constraint-mode bits are disabled by lowerRandomize; provide a default
  // SSA capture here solely to keep eagerly materialized solver operands
  // null-safe.
  cf::CondBranchOp::create(builder, location, isNull, missing, ValueRange{},
                           present, ValueRange{});
  setCurrent(missing);
  Value defaultValue = createDefaultValue(builder, location, *elementType);
  if (!defaultValue)
    return failure();
  cf::BranchOp::create(builder, location, resume, ValueRange{defaultValue});
  setCurrent(present);
  if (object.getType() != concreteType)
    object =
        sim::SimClassCastOp::create(builder, location, concreteType, object);
  if (pathAttr) {
    for (auto step : pathAttr.getAsRange<sim::RandomObjectStepAttr>()) {
      sim::ClassHandleType pathConcreteType = step.getConcrete();
      if (!pathConcreteType) {
        emitError(location) << "nested randomization state path is malformed";
        return failure();
      }
      FailureOr<Value> nextObject = loadRandomObject(
          object, RandomObjectSlot(step), step.getStorage(), location);
      if (failed(nextObject))
        return failure();
      Value pathNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *nextObject);
      Block *nextPresent = addBlock();
      cf::CondBranchOp::create(builder, location, pathNull, missing,
                               ValueRange{}, nextPresent, ValueRange{});
      setCurrent(nextPresent);
      object = *nextObject;
      if (object.getType() != pathConcreteType)
        object = sim::SimClassCastOp::create(builder, location,
                                             pathConcreteType, object);
      concreteType = pathConcreteType;
    }
  }
  Value value;
  if (childField) {
    Type childReferenceType = sim::ManagedRefType::get(
        function.getContext(), *elementType, concreteType.getClassName());
    Value childReference = sim::SimClassFieldRefOp::create(
        builder, location, childReferenceType, object, childField);
    recordManagedRead(childReference, location);
    value = sim::SimManagedLoadOp::create(builder, location, *elementType,
                                          childReference);
  } else if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op)) {
    llvm::SaveAndRestore<Operation *> bindCall(nestedObjectCall, op);
    llvm::SaveAndRestore<Value> bindObject(nestedObject, object);
    FailureOr<Value> result = lowerCall(call);
    if (succeeded(result))
      result = convert(*result, *elementType, isSignedNode(op), location);
    if (failed(result))
      return failure();
    value = *result;
  } else {
    value = object;
    if (value.getType() != *elementType)
      value =
          sim::SimClassCastOp::create(builder, location, *elementType, value);
  }
  cf::BranchOp::create(builder, location, resume, ValueRange{value});
  setCurrent(resume);
  return resume->getArgument(0);
}

/// The value of a variable or net before the first tick of a history: the
/// initial value of its declaration, or else the default of its type (IEEE
/// 1800-2023 16.5.1, 16.9.3).
FailureOr<Value> UnitLowering::lowerSampleDefault(Operation *op) {
  if (auto snapshotID = sim::get<sim::metadata::SampleDefaultSnapshot>(op)) {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    Value snapshot = sim::SimContextStorageOp::create(
        builder, getSemanticLocation(op),
        sim::RefType::get(function.getContext(), *type),
        function.getBody().front().getArgument(0), snapshotID);
    return sim::SimRefLoadOp::create(builder, getSemanticLocation(op), *type,
                                     snapshot)
        .getResult();
  }
  if (sim::has<sim::metadata::SampleDefaultDynamic>(op))
    return emitError(getSemanticLocation(op))
               << "a sampled variable needs a constant initial value",
           failure();
  FailureOr<Type> type = getNormalizedSemanticType(op);
  if (failed(type))
    return failure();
  auto spelling = sim::get<sim::metadata::SampleDefaultConstant>(op);
  if (!spelling)
    return createDefaultValue(builder, getSemanticLocation(op), *type);
  Type scalarType = sim::getPackedScalarType(*type);
  auto width = sim::getPackedWidth(*type);
  if (!scalarType || !width)
    return emitError(getSemanticLocation(op))
               << "a sampled variable with an initial value needs an integral type",
           failure();
  auto parsed =
      parseSVInteger(spelling.getValue(), *width, getSemanticLocation(op));
  if (failed(parsed))
    return failure();
  Value value;
  if (auto integer = dyn_cast<IntegerType>(scalarType))
    value = arith::ConstantOp::create(
        builder, getSemanticLocation(op), integer,
        builder.getIntegerAttr(integer, parsed->value & ~parsed->unknown));
  else {
    auto planeType = builder.getIntegerType(*width);
    value = sim::SimLogicConstantOp::create(
        builder, getSemanticLocation(op), scalarType,
        builder.getIntegerAttr(planeType, parsed->value),
        builder.getIntegerAttr(planeType, parsed->unknown));
  }
  return convert(value, *type, isSignedNode(op), getSemanticLocation(op));
}

FailureOr<Value>
UnitLowering::lowerNamedValue(semantic::SVNamedValueExpressionOp op,
                              bool lvalue) {
  if (sampleAssertionDefaults && !lvalue &&
      !sim::has<sim::metadata::SampleDefaultCurrent>(op) &&
      !iteratorIndices.contains(op.getReferencedPath()) &&
      !getConstantSpelling(op))
    return lowerSampleDefault(op);
  if (sim::has<sim::metadata::RandomNestedStateField>(op))
    return lowerNestedObjectValue(op, lvalue);
  // Inside an inline constraint, thisObject is the randomized object. So it is
  // for the expression without a path that a comparison with that object uses.
  if ((enclosingThisObject || op.getReferencedPath().empty()) && thisObject &&
      !lvalue && op->hasAttr(randomizedObjectAttrName)) {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    if (thisObject.getType() == *type)
      return thisObject;
    return sim::SimClassCastOp::create(builder, getSemanticLocation(op), *type,
                                       thisObject)
        .getResult();
  }
  if (auto field = sim::get<sim::metadata::ClassField>(op)) {
    if (!thisObject) {
      emitError(getSemanticLocation(op))
          << "instance property reference has no this object";
      return failure();
    }
    // IEEE 1800-2017 18.7: inside an inline constraint, `this` is the
    // randomize() with object, but a name that class does not declare
    // resolves in the scope containing the call. Address whichever of the two
    // objects in scope actually owns the property.
    auto ownsClassProperty = [&](Value candidate) {
      auto handle = dyn_cast<sim::ClassHandleType>(candidate.getType());
      auto declaration =
          lookupNearestSymbolFrom<sim::SimClassFieldDeclOp>(function, field);
      if (!handle || !declaration)
        return false;
      llvm::SmallPtrSet<Operation *, 8> visited;
      auto current = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, handle.getClassName());
      while (current && visited.insert(current).second) {
        if (current.getSymNameAttr() == declaration.getOwnerAttr().getAttr())
          return true;
        if (!current.getBaseAttr())
          break;
        current = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            function, current.getBaseAttr());
      }
      return false;
    };
    Value object = thisObject;
    if (enclosingThisObject && !ownsClassProperty(thisObject) &&
        ownsClassProperty(enclosingThisObject))
      object = enclosingThisObject;
    FailureOr<Type> elementType = getNormalizedSemanticType(op);
    auto objectType = dyn_cast<sim::ClassHandleType>(object.getType());
    if (failed(elementType) || !objectType)
      return failure();
    Type storageType = *elementType;
    if (auto storage = cov::get<cov::FieldStorageType>(op))
      storageType = storage.getValue();
    Type referenceType = sim::ManagedRefType::get(
        function.getContext(), storageType, objectType.getClassName());
    Value reference = sim::SimClassFieldRefOp::create(
        builder, getSemanticLocation(op), referenceType, object, field);
    if (lvalue) {
      if (sensitiveImplicitEventWriteTarget && observesImplicitEvent())
        recordManagedRead(reference, getSemanticLocation(op));
      return reference;
    }
    recordManagedRead(reference, getSemanticLocation(op));
    Value loaded = sim::SimManagedLoadOp::create(
        builder, getSemanticLocation(op), storageType, reference);
    return convert(loaded, *elementType, false, getSemanticLocation(op));
  }
  return lowerReferencedValue(op, op.getReferencedPath(), lvalue);
}

bool UnitLowering::selectsSampledReferences(Operation *base) const {
  if (!sampleAssertionValues || clockedHistoryRead)
    return false;
  // A variable can supply a dynamic subreference. A built-in net can only
  // supply constant windows. Sample the net at its root, then evaluate
  // the entire selection chain (including dynamic indices) on that value.
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVElementSelectExpressionOp>(base)) {
    // The sample of a container element is a value.
    if (readsDynamicContainerValue(base))
      return false;
    auto children = getChildren(base);
    if (children.empty())
      break;
    base = children.front();
  }
  if (auto path = base->getAttrOfType<StringAttr>("referenced_path"))
    if (Value bound = values.lookup(path.getValue()))
      if (isa<sim::NetType>(bound.getType()))
        return false;
  return true;
}

bool UnitLowering::isBorrowedAggregate(Operation *base) {
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp>(base)) {
    SmallVector<Operation *> children = getChildren(base);
    if (children.empty())
      return false;
    base = children.front();
  }
  auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(base);
  if (!named)
    return false;
  StringRef path = named.getReferencedPath();
  if (coverageInputs.lookup(path).formal)
    return true;
  Value reference;
  if (auto node = named->getAttrOfType<IntegerAttr>("node_id"))
    reference = nodeLvalues.lookup(node.getValue().getZExtValue());
  if (!reference)
    reference = lvalues.lookup(path);
  return reference &&
         isa<sim::ManagedRefType, sim::ArgumentRefType, sim::ReferencePathType>(
             reference.getType());
}

bool UnitLowering::selectsContainerElement(Operation *base) {
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp>(base)) {
    SmallVector<Operation *> children = getChildren(base);
    if (children.empty())
      return false;
    if (isa<semantic::SVElementSelectExpressionOp>(base)) {
      FailureOr<Type> type = queryNormalizedSemanticType(children.front());
      if (succeeded(type) &&
          isa<sim::QueueType, sim::DynamicArrayType, sim::AssocArrayType>(
              *type))
        return true;
    }
    base = children.front();
  }
  return false;
}

FailureOr<Value>
UnitLowering::lowerReferencedValue(Operation *op, StringRef path, bool lvalue) {
  Location location = getSemanticLocation(op);
  Value value;
  if (auto symbol = op->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
    if (Value stack = randSequenceAliasBindings.lookup(symbol))
      value = readRandSequenceAlias(stack, location);
  auto input = coverageInputs.lookup(path);
  if (input.formal) {
    StringRef canonicalPath = getHierarchyName(input.formal);
    Value reference = lvalues.lookup(canonicalPath);
    if (!reference && lvalue) {
      Value snapshot = values.lookup(canonicalPath);
      if (!snapshot || !input.block) {
        emitError(location) << "coverage input has no bound snapshot: " << path;
        return failure();
      }
      // A first address use can occur inside a conditional expression. Place
      // the copy in the activation's binding block so it dominates every arm,
      // while loop iterations and separate calls still get independent copies.
      OpBuilder::InsertionGuard guard(builder);
      if (!input.block->empty() &&
          input.block->back().hasTrait<OpTrait::IsTerminator>())
        builder.setInsertionPoint(&input.block->back());
      else
        builder.setInsertionPointToEnd(input.block);
      if (Type element = getReferenceElementType(snapshot)) {
        auto loaded = loadReference(snapshot, location);
        if (failed(loaded))
          return failure();
        snapshot = *loaded;
      }
      if (sim::isAggregateType(snapshot.getType()) &&
          !sim::getPackedScalarType(snapshot.getType())) {
        auto captured = captureCoverageAggregate(snapshot, location);
        if (failed(captured))
          return failure();
        reference = *captured;
      } else {
        reference = sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), snapshot.getType()),
            snapshot);
      }
      lvalues[canonicalPath] = reference;
    }
    // A sample input is its own variable: helpers may modify that copy through
    // a ref. Subsequent value and alias reads must observe the same storage.
    if (reference)
      value = reference;
    else if (!lvalue)
      value = values.lookup(canonicalPath);
  }
  if (!value && lvalue)
    if (auto node = op->getAttrOfType<IntegerAttr>("node_id"))
      value = nodeLvalues.lookup(node.getValue().getZExtValue());
  if (!value)
    value = lvalue ? lvalues.lookup(path) : values.lookup(path);
  if (!value && lvalue) {
    Value event = values.lookup(path);
    if (event && isa<sim::EventType>(event.getType()))
      value = event;
  }
  // Explicit methods name their receiver `Class::method.this`, while an
  // implicit constructor's declaration initializers refer to Slang's
  // class-level `Class::this` symbol. Both denote the frozen receiver.
  if (!value && thisObject &&
      (path.ends_with(".this") || path.ends_with("::this")))
    value = thisObject;
  if (!value) {
    emitError(location) << "named value has no frozen unit-local binding: "
                        << path;
    return failure();
  }
  // IEEE 1800-2023 17.7.2: the sampled value of an active free checker variable
  // is its current value, through any selection of it too.
  if (sampleAssertionValues && op->hasAttr("talos.current_sampled_value"))
    currentValueReferences.insert(value);
  if (lvalue) {
    // IEEE 1800-2023 9.4.2.2 includes nets and variables appearing in
    // subroutine calls in `@*`, including write-only actuals and receivers.
    if (sensitiveImplicitEventWriteTarget && observesImplicitEvent() &&
        isa<sim::RefType, sim::ArgumentRefType, sim::NetType, sim::EventType>(
            value.getType()))
      recordSensitivity(value);
    return value;
  }

  // Only immutable process captures describe design sensitivity. An automatic
  // local is an implementation detail and must remain eligible for promotion
  // instead of escaping through a suspend operation.
  if (auto ref = dyn_cast<sim::RefType>(value.getType())) {
    if (sampleAssertionValues && isSampledReference(value)) {
      if (isa<sim::StringType>(ref.getElementType()) && !getSignalCapture(value))
        return emitError(location)
                   << "sampled strings require scalar static storage",
               failure();
      // Preserve an aggregate reference until selections have narrowed it to
      // packed storage, unless clocked history needs the whole fixed unpacked
      // aggregate for a dynamic selection (e.g., $past(a[i])).
      if (clockedHistoryRead &&
          (isClockedSampleSupportedType(ref.getElementType()) ||
           isa<sim::StringType>(ref.getElementType())))
        return lowerClockedHistoryOperand(op, location);
      // A selection takes the sample of the part that it selects.
      if (!sim::getPackedWidth(ref.getElementType()) &&
          !isa<FloatType, sim::StringType>(ref.getElementType())) {
        if (!isClockedSampleAggregate(ref.getElementType()))
          recordSensitivity(value);
        bool directHandle = isa<sim::ClassHandleType, sim::MailboxType,
                                sim::SemaphoreType>(ref.getElementType());
        if (directHandle && !clockedHistoryRead)
          return loadStorage(value, location);
        return (isClockedSampleAggregate(ref.getElementType()) ||
                isa<sim::QueueType, sim::DynamicArrayType, sim::AssocArrayType,
                    sim::UnpackedUnionType>(ref.getElementType())) &&
                       !clockedHistoryRead && !isSelectedFrom(op)
                   ? loadStorage(value, location)
                   : FailureOr<Value>(value);
      }
      // Static sampled values wake combinational readers only when their
      // sampled value changes, not on raw writes during the time step
      // (IEEE 1800-2023 9.2.2.2.1, 9.4.2, 10.3.2, 16.5.1).
      if (!getSignalCapture(value))
        recordSensitivity(value);
      Value context = function.getBody().front().getArgument(0);
      auto sampled = sim::SimSampledReadOp::create(
          builder, location, ref.getElementType(), context, value);
      markInsensitive(sampled);
      return sampled.getResult();
    }
    recordSensitivity(value);
    return sim::SimRefLoadOp::create(builder, location, ref.getElementType(),
                                     value)
        .getResult();
  }
  if (auto ref = dyn_cast<sim::ArgumentRefType>(value.getType())) {
    recordSensitivity(value);
    return sim::SimArgumentRefLoadOp::create(builder, location,
                                             ref.getElementType(), value)
        .getResult();
  }
  if (isa<sim::ReferencePathType>(value.getType()))
    return loadReference(value, location);
  if (auto net = dyn_cast<sim::NetType>(value.getType())) {
    if (sampleAssertionValues && isSampledReference(value)) {
      if (clockedHistoryRead)
        return lowerClockedHistoryOperand(op, location);
      if (!getSignalCapture(value) ||
          (!sim::getPackedWidth(net.getElementType()) &&
           !isa<FloatType>(net.getElementType())))
        recordSensitivity(value);
      return loadReference(value, location);
    }
    recordSensitivity(value);
    return loadReference(value, location);
  }
  if (isa<sim::DriverType>(value.getType())) {
    emitError(location) << "driver handle cannot be used as an rvalue";
    return failure();
  }
  return value;
}

FailureOr<Value> UnitLowering::lowerLiteral(Operation *op) {
  Location location = getSemanticLocation(op);
  FailureOr<Type> type = getNormalizedSemanticType(op);
  if (failed(type))
    return failure();
  Type scalarType = sim::getPackedScalarType(*type);
  if (!scalarType) {
    unsupported(op) << " (integer literal has an unpacked result type)";
    return failure();
  }
  std::optional<unsigned> width = sim::getPackedWidth(scalarType);
  std::optional<StringRef> spelling = getConstantSpelling(op);
  if (!width || !spelling) {
    unsupported(op) << " (integer literal representation)";
    return failure();
  }
  FailureOr<ParsedConstant> parsed =
      parseSVInteger(*spelling, *width, location);
  if (failed(parsed))
    return failure();
  Value value;
  if (auto integer = dyn_cast<IntegerType>(scalarType))
    value = arith::ConstantOp::create(
        builder, location, integer,
        builder.getIntegerAttr(integer, parsed->value & ~parsed->unknown));
  else {
    auto planeType = IntegerType::get(op->getContext(), *width);
    value = sim::SimLogicConstantOp::create(
        builder, location, scalarType,
        builder.getIntegerAttr(planeType, parsed->value),
        builder.getIntegerAttr(planeType, parsed->unknown));
  }
  return convert(value, *type, isSignedNode(op), location);
}

FailureOr<Value> lowerStringLiteralValue(OpBuilder &builder, Operation *op,
                                         Type type, Location location) {
  auto spelling = op->getAttrOfType<StringAttr>("constant_value");
  if (!spelling)
    return emitError(location) << "string literal has no byte payload",
           failure();
  if (isa<sim::StringType>(type)) {
    // IEEE 1800-2017 6.16: "A string variable shall not contain the special
    // character "\0"." The same literal keeps its zero bytes when it is used as
    // a packed value (5.9, below), so they are dropped only here, on the
    // conversion to the string type. This matches the packed-to-string runtime
    // conversion, which already omits zero-valued bytes.
    StringRef text = spelling.getValue();
    if (!text.contains('\0'))
      return sim::SimStringLiteralOp::create(builder, location, type, spelling)
          .getResult();
    std::string stripped;
    stripped.reserve(text.size());
    for (char byte : text)
      if (byte != '\0')
        stripped.push_back(byte);
    return sim::SimStringLiteralOp::create(builder, location, type, stripped)
        .getResult();
  }

  // IEEE 1800-2017 5.9: a string literal can be assigned to an unpacked array
  // of bytes, and if the size differs it is left justified. The array's first
  // element in left-to-right order therefore takes the literal's first
  // character, and any elements the literal does not reach stay zero.
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    Type elementType = array.getElementType();
    Type elementScalar = sim::getPackedScalarType(elementType);
    std::optional<unsigned> elementWidth =
        elementScalar ? sim::getPackedWidth(elementScalar) : std::nullopt;
    if (elementWidth && *elementWidth == 8) {
      StringRef text = spelling.getValue();
      auto planeType = IntegerType::get(type.getContext(), 8);
      SmallVector<Value> elements;
      for (unsigned ordinal = 0, count = sim::getAggregateNumElements(array);
           ordinal != count; ++ordinal) {
        APInt bits(
            8, ordinal < text.size() ? static_cast<uint8_t>(text[ordinal]) : 0);
        Value element;
        if (isa<IntegerType>(elementScalar))
          element = arith::ConstantOp::create(
              builder, location, elementScalar,
              builder.getIntegerAttr(elementScalar, bits));
        else
          element = sim::SimLogicConstantOp::create(
              builder, location, elementScalar,
              builder.getIntegerAttr(planeType, bits),
              builder.getIntegerAttr(planeType, APInt(8, 0)));
        if (elementScalar != elementType)
          element = sim::SimPackedUnflattenOp::create(builder, location,
                                                      elementType, element);
        elements.push_back(element);
      }
      return sim::SimAggregateConstructOp::create(builder, location, type,
                                                  elements)
          .getResult();
    }
  }

  Type scalar = sim::getPackedScalarType(type);
  std::optional<unsigned> width =
      scalar ? sim::getPackedWidth(scalar) : std::nullopt;
  if (!scalar || !width)
    return emitError(location)
               << "string literal has a non-packed, non-string result type",
           failure();
  APInt bits(*width, 0);
  for (uint8_t byte : spelling.getValue().bytes()) {
    bits <<= std::min<unsigned>(8, *width);
    bits |= APInt(*width, byte);
  }
  Value value;
  auto planeType = IntegerType::get(type.getContext(), *width);
  if (isa<IntegerType>(scalar))
    value = arith::ConstantOp::create(builder, location, scalar,
                                      builder.getIntegerAttr(scalar, bits));
  else
    value = sim::SimLogicConstantOp::create(
        builder, location, scalar, builder.getIntegerAttr(planeType, bits),
        builder.getIntegerAttr(planeType, APInt(*width, 0)));
  if (scalar != type)
    value = sim::SimPackedUnflattenOp::create(builder, location, type, value);
  return value;
}

/// Whether `op` is a replication whose count folded to zero. IEEE 1800-2017
/// 11.4.12.1 gives such a replication a size of zero, which the frontend
/// spells as a void-typed item of the enclosing concatenation.
static bool isZeroSizeReplication(Operation *op) {
  if (!isa<semantic::SVReplicationExpressionOp>(op))
    return false;
  auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
  return semanticType && isa<semantic::VoidType>(semanticType.getValue());
}

FailureOr<Value> UnitLowering::lowerConcatenation(Operation *op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  // IEEE 1800-2017 11.4.12.1: a replication with a zero replication constant
  // has a size of zero and is ignored, and such a replication may appear only
  // inside a concatenation. Its operand is still evaluated exactly once, so
  // the item is lowered for its effects -- ahead of the items that do
  // contribute, an order the clause leaves open -- and then dropped.
  if (llvm::any_of(children, isZeroSizeReplication)) {
    SmallVector<Operation *> contributing;
    for (Operation *child : children) {
      if (!isZeroSizeReplication(child)) {
        contributing.push_back(child);
        continue;
      }
      SmallVector<Operation *> replication = getChildren(child);
      if (replication.size() != 2) {
        unsupported(child) << " (replication arity)";
        return failure();
      }
      if (failed(lowerExpression(replication[1])))
        return failure();
    }
    children = std::move(contributing);
  }
  if (children.empty() &&
      !isa<sim::DynamicArrayType, sim::QueueType>(*resultType)) {
    unsupported(op) << " (empty concatenation)";
    return failure();
  }
  if (isa<sim::StringType>(*resultType)) {
    SmallVector<Value> inputs;
    for (Operation *child : children) {
      FailureOr<Value> input = lowerExpression(child);
      if (failed(input))
        return failure();
      FailureOr<Value> converted =
          convert(*input, *resultType, isSignedNode(child), location);
      if (failed(converted))
        return failure();
      inputs.push_back(*converted);
    }
    return sim::SimStringConcatOp::create(builder, location, *resultType,
                                          inputs)
        .getResult();
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(*resultType)) {
    Type elementType =
        isa<sim::DynamicArrayType>(*resultType)
            ? cast<sim::DynamicArrayType>(*resultType).getElementType()
            : cast<sim::QueueType>(*resultType).getElementType();
    struct Part {
      Operation *node;
      Value value;
      Value size;
      Type elementType;
      unsigned fixedSize;
    };
    auto i64Constant = [&](int64_t value) -> Value {
      return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                       builder.getI64IntegerAttr(value));
    };
    SmallVector<Part> parts;
    Value totalSize = i64Constant(0);
    Value one = i64Constant(1);
    for (Operation *child : children) {
      FailureOr<Value> input = lowerExpression(child);
      if (failed(input))
        return failure();
      Type inputType = (*input).getType();
      Part part{child, *input, one, {}, 0};
      if (inputType != elementType) {
        if (auto array = dyn_cast<sim::DynamicArrayType>(inputType)) {
          part.elementType = array.getElementType();
          part.size = sim::SimContainerSizeOp::create(
              builder, getSemanticLocation(child), builder.getI64Type(),
              *input);
        } else if (auto queue = dyn_cast<sim::QueueType>(inputType)) {
          part.elementType = queue.getElementType();
          part.size = sim::SimContainerSizeOp::create(
              builder, getSemanticLocation(child), builder.getI64Type(),
              *input);
        } else if (auto array = dyn_cast<sim::UnpackedArrayType>(inputType)) {
          part.elementType = array.getElementType();
          part.fixedSize = sim::getAggregateNumElements(array);
          part.size = i64Constant(static_cast<int64_t>(part.fixedSize));
        }
      }
      totalSize =
          arith::AddIOp::create(builder, location, totalSize, part.size);
      parts.push_back(part);
    }

    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(elementType, location);
    if (failed(descriptor))
      return failure();
    sim::ContainerKind containerKind = isa<sim::DynamicArrayType>(*resultType)
                                           ? sim::ContainerKind::DynamicArray
                                           : sim::ContainerKind::Queue;
    uint64_t bound = 0;
    if (auto queue = dyn_cast<sim::QueueType>(*resultType))
      bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
    Value allocationSize = containerKind == sim::ContainerKind::DynamicArray
                               ? totalSize
                               : i64Constant(0);
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, allocationSize, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds), containerKind,
        bound);

    Value outputIndex = i64Constant(0);
    for (const Part &part : parts) {
      if (!part.elementType) {
        FailureOr<Value> converted =
            convert(part.value, elementType, isSignedNode(part.node),
                    getSemanticLocation(part.node));
        if (failed(converted))
          return failure();
        sim::SimContainerWriteOp::create(builder,
                                         getSemanticLocation(part.node), result,
                                         outputIndex, *converted);
        outputIndex =
            arith::AddIOp::create(builder, location, outputIndex, one);
        continue;
      }
      if (part.fixedSize) {
        for (unsigned index = 0; index < part.fixedSize; ++index) {
          Value value = sim::SimAggregateExtractOp::create(
              builder, getSemanticLocation(part.node), part.elementType,
              part.value, index);
          FailureOr<Value> converted =
              convert(value, elementType, isSignedNode(part.node),
                      getSemanticLocation(part.node));
          if (failed(converted))
            return failure();
          sim::SimContainerWriteOp::create(builder,
                                           getSemanticLocation(part.node),
                                           result, outputIndex, *converted);
          outputIndex =
              arith::AddIOp::create(builder, location, outputIndex, one);
        }
        continue;
      }

      Block *header = addBlock();
      header->addArgument(builder.getI64Type(), location);
      header->addArgument(builder.getI64Type(), location);
      Block *body = addBlock();
      Block *exit = addBlock();
      exit->addArgument(builder.getI64Type(), location);
      Value zero = i64Constant(0);
      cf::BranchOp::create(builder, location, header,
                           ValueRange{zero, outputIndex});
      setCurrent(header);
      Value inputIndex = header->getArgument(0);
      Value destinationIndex = header->getArgument(1);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, inputIndex, part.size);
      cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                               exit, ValueRange{destinationIndex});
      setCurrent(body);
      Value value = sim::SimContainerReadOp::create(
          builder, getSemanticLocation(part.node), part.elementType, part.value,
          inputIndex);
      FailureOr<Value> converted =
          convert(value, elementType, isSignedNode(part.node),
                  getSemanticLocation(part.node));
      if (failed(converted))
        return failure();
      sim::SimContainerWriteOp::create(builder, getSemanticLocation(part.node),
                                       result, destinationIndex, *converted);
      Value nextInput =
          arith::AddIOp::create(builder, location, inputIndex, one);
      Value nextDestination =
          arith::AddIOp::create(builder, location, destinationIndex, one);
      cf::BranchOp::create(builder, location, header,
                           ValueRange{nextInput, nextDestination});
      setCurrent(exit);
      outputIndex = exit->getArgument(0);
    }
    return result;
  }
  if (auto arrayResult = dyn_cast<sim::UnpackedArrayType>(*resultType)) {
    // IEEE 1800-2017 10.10: each item contributes either one element or, when
    // it is itself an unpacked array of the element type, all of its elements
    // in the order they appear in the item. The clause also makes it an error
    // for the total to differ from a fixed-size target, so every count here is
    // known and the result can be built without a loop.
    Type elementType = arrayResult.getElementType();
    SmallVector<Value> elements;
    for (Operation *child : children) {
      FailureOr<Value> input = lowerExpression(child);
      if (failed(input))
        return failure();
      Location childLocation = getSemanticLocation(child);
      Type inputType = (*input).getType();
      if (isa<sim::DynamicArrayType, sim::QueueType>(inputType)) {
        // A dynamically sized item leaves the target's element count unknown
        // until the assignment runs, which 10.10 gives no defined outcome for.
        emitError(childLocation)
            << "unpacked array concatenation item with a run-time size cannot "
               "fill a fixed-size target";
        return failure();
      }
      // 10.10 spreads only an item that is itself an unpacked array; an item
      // whose own type is the element type stays one element even when that
      // element type is an array.
      auto item = dyn_cast<sim::UnpackedArrayType>(inputType);
      if (inputType == elementType)
        item = {};
      if (!item) {
        FailureOr<Value> converted =
            convert(*input, elementType, isSignedNode(child), childLocation);
        if (failed(converted))
          return failure();
        elements.push_back(*converted);
        continue;
      }
      unsigned count = sim::getAggregateNumElements(item);
      for (unsigned index = 0; index != count; ++index) {
        Value value = sim::SimAggregateExtractOp::create(
            builder, childLocation, sim::getAggregateElementType(item, index),
            *input, index);
        FailureOr<Value> converted =
            convert(value, elementType, isSignedNode(child), childLocation);
        if (failed(converted))
          return failure();
        elements.push_back(*converted);
      }
    }
    unsigned expected = sim::getAggregateNumElements(arrayResult);
    if (elements.size() != expected) {
      emitError(location) << "unpacked array concatenation composes "
                          << elements.size() << " elements for a target of "
                          << expected;
      return failure();
    }
    return sim::SimAggregateConstructOp::create(builder, location, *resultType,
                                                elements)
        .getResult();
  }
  Type scalarResultType = sim::getPackedScalarType(*resultType);
  if (!scalarResultType) {
    unsupported(op) << " (unpacked concatenation result)";
    return failure();
  }
  SmallVector<Value> inputs;
  for (Operation *child : children) {
    FailureOr<Value> input = lowerExpression(child);
    if (failed(input))
      return failure();
    FailureOr<Value> scalar = toPackedScalar(*input, location);
    if (failed(scalar))
      return failure();
    inputs.push_back(*scalar);
  }
  return joinBits(inputs, *resultType, location);
}

FailureOr<Value> UnitLowering::joinBits(ValueRange inputs, Type resultType,
                                        Location location) {
  Type scalarResultType = sim::getPackedScalarType(resultType);
  if (inputs.size() == 1)
    return convert(inputs.front(), resultType, false, location);
  if (auto resultLogic = dyn_cast<sim::LogicType>(scalarResultType)) {
    SmallVector<Value> logicInputs;
    for (Value input : inputs) {
      FailureOr<Value> logic = toLogic(input, location);
      if (failed(logic))
        return failure();
      logicInputs.push_back(*logic);
    }
    Value result = sim::SimLogicConcatOp::create(builder, location, resultLogic,
                                                 logicInputs);
    return convert(result, resultType, false, location);
  }
  auto resultInteger = dyn_cast<IntegerType>(scalarResultType);
  if (!resultInteger)
    return failure();
  Value combined =
      arith::ConstantOp::create(builder, location, resultInteger,
                                builder.getIntegerAttr(resultInteger, 0));
  unsigned trailingWidth = resultInteger.getWidth();
  for (Value input : inputs) {
    // Operands with four states may form a value with two (10.9).
    if (auto logic = dyn_cast<sim::LogicType>(input.getType())) {
      FailureOr<Value> bits =
          convert(input, builder.getIntegerType(logic.getWidth()),
                  /*sourceSigned=*/false, location);
      if (failed(bits))
        return failure();
      input = *bits;
    }
    auto inputInteger = dyn_cast<IntegerType>(input.getType());
    if (!inputInteger || inputInteger.getWidth() > trailingWidth)
      return failure();
    trailingWidth -= inputInteger.getWidth();
    FailureOr<Value> extended = convert(input, resultInteger, false, location);
    if (failed(extended))
      return failure();
    Value shifted = *extended;
    if (trailingWidth) {
      Value amount = arith::ConstantOp::create(
          builder, location, resultInteger,
          builder.getIntegerAttr(resultInteger, trailingWidth));
      shifted = arith::ShLIOp::create(builder, location, shifted, amount);
    }
    combined = arith::OrIOp::create(builder, location, combined, shifted);
  }
  return convert(combined, resultType, false, location);
}

bool UnitLowering::streamContainsFourState(Type type) const {
  // Class bit-stream plans may contain four-state properties even though the
  // opaque handle type itself has no packed scalar. Class export is therefore
  // conservatively four-state; selecting an integer intermediate here would
  // irreversibly coerce X/Z before a fixed aggregate target is imported.
  if (isa<sim::ClassHandleType>(type))
    return true;
  Type scalar = sim::getPackedScalarType(type);
  if (scalar && isa<sim::LogicType>(scalar))
    return true;
  if (auto array = dyn_cast<sim::DynamicArrayType>(type))
    return streamContainsFourState(array.getElementType());
  if (auto queue = dyn_cast<sim::QueueType>(type))
    return streamContainsFourState(queue.getElementType());
  if (auto associative = dyn_cast<sim::AssocArrayType>(type))
    return streamContainsFourState(associative.getElementType());
  if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
    if (unionType.getIsTagged() || sim::getAggregateNumElements(unionType) == 0)
      return false;
    return streamContainsFourState(sim::getAggregateElementType(unionType, 0));
  }
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    unsigned count = sim::getAggregateNumElements(type);
    for (unsigned ordinal = 0; ordinal < count; ++ordinal)
      if (streamContainsFourState(sim::getAggregateElementType(type, ordinal)))
        return true;
  }
  return false;
}

bool UnitLowering::streamNodeContainsFourState(Operation *node) const {
  if (auto streaming =
          dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(node)) {
    ArrayRef<int64_t> flags = streaming.getStreamWithFlags();
    SmallVector<Operation *> children = getChildren(streaming);
    size_t next = 0;
    for (int64_t flag : flags) {
      if (next >= children.size())
        return false;
      if (streamNodeContainsFourState(children[next++]))
        return true;
      if (flag != 0)
        ++next;
    }
    return false;
  }
  FailureOr<Type> type = queryNormalizedSemanticType(node);
  return succeeded(type) && streamContainsFourState(*type);
}

FailureOr<Value> UnitLowering::createBitStream(bool fourState,
                                               Location location) {
  Type bitType = fourState ? Type(sim::LogicType::get(function.getContext(), 1))
                           : Type(builder.getI1Type());
  Type streamType = sim::QueueType::get(function.getContext(), bitType, 0);
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(bitType, location);
  if (failed(descriptor))
    return failure();
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  return sim::SimContainerCreateOp::create(
             builder, location, streamType, zero, descriptor->typeID,
             descriptor->kind, descriptor->flags, descriptor->valueSize,
             descriptor->alignment, descriptor->bitWidth,
             builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
             builder.getDenseI32ArrayAttr(descriptor->traceKinds),
             sim::ContainerKind::Queue, UINT64_MAX)
      .getResult();
}

FailureOr<Value> UnitLowering::appendToBitStream(Value value, Value stream,
                                                 Value outputIndex,
                                                 bool fourState,
                                                 Location location,
                                                 bool allowHiddenRoot) {
  auto i64Constant = [&](uint64_t constant) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(constant));
  };
  Value zero = i64Constant(0);
  Value one = i64Constant(1);
  Type type = value.getType();
  // IEEE 1800-2023 11.4.14.1: a null class handle is skipped, and any other
  // streams the data members of its object.
  if (auto handle = dyn_cast<sim::ClassHandleType>(type)) {
    auto declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
        function, handle.getClassName());
    IntegerAttr width =
        declaration ? sim::get<sim::metadata::ClassBitstreamWidth>(declaration)
                    : IntegerAttr{};
    if (!width || width.getValue().isZero() ||
        width.getValue().getActiveBits() > 32)
      return emitError(location) << "streamed class " << handle.getClassName()
                                 << " has no fixed bit-stream width",
             failure();
    Value null = sim::SimClassNullOp::create(builder, location, handle);
    FailureOr<Value> isNull =
        conditionalEqual(value, null, handle, location, /*caseEquality=*/true);
    if (failed(isNull))
      return failure();
    Block *present = addBlock();
    Block *exit = addBlock();
    exit->addArgument(builder.getI64Type(), location);
    cf::CondBranchOp::create(builder, location, *isNull, exit,
                             ValueRange{outputIndex}, present, ValueRange{});
    setCurrent(present);
    Type packedType = sim::LogicType::get(function.getContext(),
                                          width.getValue().getZExtValue());
    FailureOr<Value> packed = convertRecursiveBitstream(
        value, packedType, packedType, location, allowHiddenRoot);
    if (failed(packed))
      return failure();
    FailureOr<Value> next =
        appendToBitStream(*packed, stream, outputIndex, fourState, location);
    if (failed(next))
      return failure();
    cf::BranchOp::create(builder, location, exit, ValueRange{*next});
    setCurrent(exit);
    return exit->getArgument(0);
  }
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    unsigned count = sim::getAggregateNumElements(type);
    for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
      Type elementType = sim::getAggregateElementType(type, ordinal);
      Value element = sim::SimAggregateExtractOp::create(
          builder, location, elementType, value, ordinal);
      FailureOr<Value> next =
          appendToBitStream(element, stream, outputIndex, fourState, location);
      if (failed(next))
        return failure();
      outputIndex = *next;
    }
    return outputIndex;
  }
  if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
    if (unionType.getIsTagged() || sim::getAggregateNumElements(unionType) == 0)
      return emitError(location)
                 << "streams cannot flatten an empty or tagged unpacked union",
             failure();
    Type elementType = sim::getAggregateElementType(unionType, 0);
    Value element = sim::SimUnionExtractOp::create(builder, location,
                                                   elementType, value, 0);
    return appendToBitStream(element, stream, outputIndex, fourState, location);
  }

  if (auto associative = dyn_cast<sim::AssocArrayType>(type)) {
    Value key = createDefaultValue(builder, location, associative.getKeyType());
    if (!key)
      return emitError(location)
                 << "cannot materialize a bit-stream associative key",
             failure();
    FailureOr<std::pair<Value, Value>> first =
        traverseAssoc(value, key, 1, true, location);
    if (failed(first))
      return failure();
    Block *header = addBlock();
    header->addArgument(associative.getKeyType(), location);
    header->addArgument(builder.getI1Type(), location);
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    exit->addArgument(builder.getI64Type(), location);
    cf::BranchOp::create(builder, location, header,
                         ValueRange{first->first, first->second, outputIndex});
    setCurrent(header);
    Value currentKey = header->getArgument(0);
    Value present = header->getArgument(1);
    Value currentOutput = header->getArgument(2);
    cf::CondBranchOp::create(builder, location, present, body, ValueRange{},
                             exit, ValueRange{currentOutput});
    setCurrent(body);
    Value element = sim::SimAssocReadOp::create(
        builder, location, associative.getElementType(), value, currentKey);
    FailureOr<Value> nextOutput =
        appendToBitStream(element, stream, currentOutput, fourState, location);
    if (failed(nextOutput))
      return failure();
    FailureOr<std::pair<Value, Value>> next =
        traverseAssoc(value, currentKey, 1, false, location);
    if (failed(next))
      return failure();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{next->first, next->second, *nextOutput});
    setCurrent(exit);
    return exit->getArgument(0);
  }

  Type elementType;
  bool string = isa<sim::StringType>(type);
  if (auto array = dyn_cast<sim::DynamicArrayType>(type))
    elementType = array.getElementType();
  else if (auto queue = dyn_cast<sim::QueueType>(type))
    elementType = queue.getElementType();
  else if (string)
    elementType = builder.getI8Type();
  if (elementType) {
    Value size = string ? Value(sim::SimStringLengthOp::create(
                              builder, location, builder.getI64Type(), value))
                        : Value(sim::SimContainerSizeOp::create(
                              builder, location, builder.getI64Type(), value));
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    exit->addArgument(builder.getI64Type(), location);
    cf::BranchOp::create(builder, location, header,
                         ValueRange{zero, outputIndex});
    setCurrent(header);
    Value inputIndex = header->getArgument(0);
    Value currentOutput = header->getArgument(1);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, inputIndex, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{currentOutput});
    setCurrent(body);
    Value element =
        string ? Value(sim::SimStringGetcOp::create(
                     builder, location, elementType, value, inputIndex))
               : Value(sim::SimContainerReadOp::create(
                     builder, location, elementType, value, inputIndex));
    FailureOr<Value> next =
        appendToBitStream(element, stream, currentOutput, fourState, location);
    if (failed(next))
      return failure();
    Value nextInput = arith::AddIOp::create(builder, location, inputIndex, one);
    cf::BranchOp::create(builder, location, header,
                         ValueRange{nextInput, *next});
    setCurrent(exit);
    return exit->getArgument(0);
  }

  FailureOr<Value> scalar = toPackedScalar(value, location);
  std::optional<unsigned> width = succeeded(scalar)
                                      ? sim::getPackedWidth((*scalar).getType())
                                      : std::nullopt;
  if (failed(scalar) || !width || *width == 0)
    return emitError(location)
               << "streaming operands must recursively contain bit-stream "
                  "values or sequential containers",
           failure();
  Type bitType = cast<sim::QueueType>(stream.getType()).getElementType();
  Block *header = addBlock();
  header->addArgument(builder.getI64Type(), location);
  header->addArgument(builder.getI64Type(), location);
  Block *body = addBlock();
  Block *exit = addBlock();
  exit->addArgument(builder.getI64Type(), location);
  cf::BranchOp::create(builder, location, header,
                       ValueRange{zero, outputIndex});
  setCurrent(header);
  Value ordinal = header->getArgument(0);
  Value currentOutput = header->getArgument(1);
  Value more =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                            ordinal, i64Constant(*width));
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{currentOutput});
  setCurrent(body);
  Value low = arith::SubIOp::create(builder, location, i64Constant(*width - 1),
                                    ordinal);
  Value bit;
  if (isa<sim::LogicType>((*scalar).getType())) {
    bit = sim::SimLogicDynExtractOp::create(builder, location, bitType, *scalar,
                                            low);
  } else {
    bit = sim::SimBitsDynExtractOp::create(builder, location,
                                           builder.getI1Type(), *scalar, low);
    if (fourState) {
      FailureOr<Value> logic = toLogic(bit, location);
      if (failed(logic))
        return failure();
      bit = *logic;
    }
  }
  sim::SimContainerWriteOp::create(builder, location, stream, currentOutput,
                                   bit);
  Value nextOrdinal = arith::AddIOp::create(builder, location, ordinal, one);
  Value nextOutput =
      arith::AddIOp::create(builder, location, currentOutput, one);
  cf::BranchOp::create(builder, location, header,
                       ValueRange{nextOrdinal, nextOutput});
  setCurrent(exit);
  return exit->getArgument(0);
}

FailureOr<Value> UnitLowering::reorderBitStream(Value stream, uint64_t slice,
                                                StreamOperation operation,
                                                Location location,
                                                Value limit) {
  if (slice == 0)
    return stream;
  auto streamType = dyn_cast<sim::QueueType>(stream.getType());
  if (!streamType)
    return emitError(location) << "internal bit stream is not a queue",
           failure();
  bool fourState = isa<sim::LogicType>(streamType.getElementType());
  FailureOr<Value> reordered = createBitStream(fourState, location);
  if (failed(reordered))
    return failure();
  auto i64Constant = [&](uint64_t constant) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(constant));
  };
  Value zero = i64Constant(0);
  Value one = i64Constant(1);
  // `limit` names how many of the stream's leading bits the reordering covers;
  // without one it covers the whole stream.
  // The unpack caller can provide a runtime prefix when its range is known
  // before the first write. Later ranges may depend on earlier unpacked values.
  Value totalWidth =
      limit ? limit
            : Value(sim::SimContainerSizeOp::create(
                  builder, location, builder.getI64Type(), stream));
  Value sliceValue = i64Constant(slice);
  Value fullBlocks =
      arith::DivUIOp::create(builder, location, totalWidth, sliceValue);
  Value fullBits =
      arith::MulIOp::create(builder, location, fullBlocks, sliceValue);
  // IEEE 1800-2023 11.4.14.2–11.4.14.3 (lines 18807–18810 and 18823–18827):
  // packing writes the short block last. Unpacking puts it first and reverses
  // the remaining full blocks, preserving the bit order within each block.
  bool unpack = operation == StreamOperation::Unpack;
  Value partialWidth;
  if (unpack)
    partialWidth =
        arith::SubIOp::create(builder, location, totalWidth, fullBits);

  Block *header = addBlock();
  header->addArgument(builder.getI64Type(), location);
  Block *body = addBlock();
  Block *full = addBlock();
  Block *partial = addBlock();
  Block *copy = addBlock();
  copy->addArgument(builder.getI64Type(), location);
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, header, ValueRange{zero});
  setCurrent(header);
  Value destination = header->getArgument(0);
  Value more = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ult, destination, totalWidth);
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{});
  setCurrent(body);
  Value inFull = arith::CmpIOp::create(
      builder, location,
      unpack ? arith::CmpIPredicate::uge : arith::CmpIPredicate::ult,
      destination, unpack ? partialWidth : fullBits);
  cf::CondBranchOp::create(builder, location, inFull, full, ValueRange{},
                           partial, ValueRange{});
  setCurrent(full);
  Value fullDestination = destination;
  if (unpack)
    fullDestination =
        arith::SubIOp::create(builder, location, destination, partialWidth);
  Value block =
      arith::DivUIOp::create(builder, location, fullDestination, sliceValue);
  Value within =
      arith::RemUIOp::create(builder, location, fullDestination, sliceValue);
  Value blockEnd = arith::MulIOp::create(
      builder, location, arith::AddIOp::create(builder, location, block, one),
      sliceValue);
  Value source = arith::AddIOp::create(
      builder, location,
      arith::SubIOp::create(builder, location, unpack ? fullBits : totalWidth,
                            blockEnd),
      within);
  cf::BranchOp::create(builder, location, copy, ValueRange{source});
  setCurrent(partial);
  Value partialSource;
  if (unpack)
    partialSource =
        arith::AddIOp::create(builder, location, destination, fullBits);
  else
    partialSource =
        arith::SubIOp::create(builder, location, destination, fullBits);
  cf::BranchOp::create(builder, location, copy, ValueRange{partialSource});
  setCurrent(copy);
  Value sourceIndex = copy->getArgument(0);
  Value bit = sim::SimContainerReadOp::create(
      builder, location, streamType.getElementType(), stream, sourceIndex);
  sim::SimContainerWriteOp::create(builder, location, *reordered, destination,
                                   bit);
  Value next = arith::AddIOp::create(builder, location, destination, one);
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  setCurrent(exit);
  return *reordered;
}

FailureOr<Value> UnitLowering::sliceStreamingContainer(Value container,
                                                       Operation *withRange,
                                                       Location location) {
  Type elementType;
  sim::UnpackedArrayType fixedArray;
  if (auto array = dyn_cast<sim::DynamicArrayType>(container.getType()))
    elementType = array.getElementType();
  else if (auto queue = dyn_cast<sim::QueueType>(container.getType()))
    elementType = queue.getElementType();
  else if ((fixedArray = dyn_cast<sim::UnpackedArrayType>(container.getType())))
    elementType = fixedArray.getElementType();
  if (!elementType)
    return emitError(location)
               << "streaming with requires a one-dimensional unpacked array",
           failure();
  SmallVector<Operation *> children = getChildren(withRange);
  bool elementRange = isa<semantic::SVElementSelectExpressionOp>(withRange);
  auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(withRange);
  if ((!elementRange && !range) || children.size() != (elementRange ? 2u : 3u))
    return emitError(location) << "malformed streaming with range", failure();
  auto lowerIndex = [&](Operation *node) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(node);
    if (failed(value))
      return failure();
    FailureOr<Value> scalar = toPackedScalar(*value, getSemanticLocation(node));
    if (failed(scalar))
      return failure();
    return convert(*scalar, builder.getI64Type(), isSignedNode(node),
                   getSemanticLocation(node));
  };
  FailureOr<Value> first = lowerIndex(children[1]);
  if (failed(first))
    return failure();
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value one = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(1));
  auto requireRuntime = [&](Value condition,
                            StringRef detail) -> LogicalResult {
    Block *accepted = addBlock();
    Block *rejected = addBlock();
    cf::CondBranchOp::create(builder, location, condition, accepted,
                             ValueRange{}, rejected, ValueRange{});
    setCurrent(rejected);
    if (failed(emitRuntimeFatal(location, detail)))
      return failure();
    setCurrent(accepted);
    return success();
  };
  if (!fixedArray) {
    Value firstNonnegative = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::sge, *first, zero);
    if (failed(
            requireRuntime(firstNonnegative,
                           "streaming with range has a negative first index")))
      return failure();
  }

  Value count = one;
  Value ascends;
  semantic::SVRangeSelectionKind kind =
      semantic::SVRangeSelectionKind::IndexedUp;
  if (range) {
    kind = range.getSelectionKind();
    FailureOr<Value> second = lowerIndex(children[2]);
    if (failed(second))
      return failure();
    if (kind == semantic::SVRangeSelectionKind::Simple) {
      if (!fixedArray) {
        Value secondNonnegative = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sge, *second, zero);
        if (failed(requireRuntime(
                secondNonnegative,
                "streaming with range has a negative second index")))
          return failure();
      }
      ascends = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::slt, *first, *second);
      Value high =
          arith::SelectOp::create(builder, location, ascends, *second, *first);
      Value low =
          arith::SelectOp::create(builder, location, ascends, *first, *second);
      count = arith::AddIOp::create(
          builder, location,
          arith::SubIOp::create(builder, location, high, low), one);
    } else {
      count = *second;
      Value positive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sgt, count, zero);
      if (failed(requireRuntime(
              positive,
              "streaming with indexed range has a nonpositive width")))
        return failure();
    }
  }

  Type resultType =
      sim::DynamicArrayType::get(function.getContext(), elementType);
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(elementType, location);
  if (failed(descriptor))
    return failure();
  Value result = sim::SimContainerCreateOp::create(
      builder, location, resultType, count, descriptor->typeID,
      descriptor->kind, descriptor->flags, descriptor->valueSize,
      descriptor->alignment, descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds),
      sim::ContainerKind::DynamicArray, 0);
  Value sourceSize;
  if (!fixedArray)
    sourceSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), container);
  Value defaultElement = createDefaultValue(builder, location, elementType);
  if (!defaultElement)
    return emitError(location)
               << "cannot create a nonexistent streaming array entry",
           failure();

  Block *header = addBlock();
  header->addArgument(builder.getI64Type(), location);
  Block *body = addBlock();
  Block *present = fixedArray ? nullptr : addBlock();
  Block *missing = fixedArray ? nullptr : addBlock();
  Block *resume = addBlock();
  resume->addArgument(elementType, location);
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, header, ValueRange{zero});
  setCurrent(header);
  Value ordinal = header->getArgument(0);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, ordinal, count);
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{});
  setCurrent(body);
  Value above = arith::AddIOp::create(builder, location, *first, ordinal);
  Value below = arith::SubIOp::create(builder, location, *first, ordinal);
  Value sourceIndex;
  switch (kind) {
  case semantic::SVRangeSelectionKind::Simple:
    sourceIndex =
        arith::SelectOp::create(builder, location, ascends, above, below);
    break;
  case semantic::SVRangeSelectionKind::IndexedUp:
    sourceIndex = above;
    break;
  case semantic::SVRangeSelectionKind::IndexedDown:
    sourceIndex = below;
    break;
  }
  if (fixedArray) {
    Value selected = defaultElement;
    unsigned sourceCount = sim::getAggregateNumElements(fixedArray);
    int64_t declaredIndex = fixedArray.getLeft();
    int64_t step = fixedArray.getLeft() <= fixedArray.getRight() ? 1 : -1;
    for (unsigned sourceOrdinal = 0; sourceOrdinal < sourceCount;
         ++sourceOrdinal) {
      Value index =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(declaredIndex));
      Value matches = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, sourceIndex, index);
      Block *matched = addBlock();
      Block *nextCandidate = addBlock();
      nextCandidate->addArgument(elementType, location);
      cf::CondBranchOp::create(builder, location, matches, matched,
                               ValueRange{}, nextCandidate,
                               ValueRange{selected});
      setCurrent(matched);
      Value element = sim::SimAggregateExtractOp::create(
          builder, location, elementType, container, sourceOrdinal);
      cf::BranchOp::create(builder, location, nextCandidate,
                           ValueRange{element});
      setCurrent(nextCandidate);
      selected = nextCandidate->getArgument(0);
      if (sourceOrdinal + 1 < sourceCount)
        declaredIndex += step;
    }
    cf::BranchOp::create(builder, location, resume, ValueRange{selected});
  } else {
    Value nonnegative = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::sge, sourceIndex, zero);
    Value inBounds = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, sourceIndex, sourceSize);
    Value valid =
        arith::AndIOp::create(builder, location, nonnegative, inBounds);
    cf::CondBranchOp::create(builder, location, valid, present, ValueRange{},
                             missing, ValueRange{});
    setCurrent(present);
    Value selected = sim::SimContainerReadOp::create(
        builder, location, elementType, container, sourceIndex);
    cf::BranchOp::create(builder, location, resume, ValueRange{selected});
    setCurrent(missing);
    cf::BranchOp::create(builder, location, resume, ValueRange{defaultElement});
  }
  setCurrent(resume);
  sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                   resume->getArgument(0));
  Value next = arith::AddIOp::create(builder, location, ordinal, one);
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  setCurrent(exit);
  return result;
}

FailureOr<Value> UnitLowering::materializeDynamicBitStreamTarget(
    Value stream, Value totalWidth, Type targetType, Location location,
    Value packedSource, Value sourceStart) {
  auto i64Constant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(value));
  };
  Value zero = i64Constant(0);
  Value one = i64Constant(1);
  if (!sourceStart)
    sourceStart = zero;
  Type bitType;
  std::optional<unsigned> packedSourceWidth;
  if (packedSource) {
    packedSourceWidth = sim::getPackedWidth(packedSource.getType());
    if (!packedSourceWidth || *packedSourceWidth == 0)
      return emitError(location) << "internal packed bit stream is invalid",
             failure();
    bitType = isa<sim::LogicType>(packedSource.getType())
                  ? Type(sim::LogicType::get(function.getContext(), 1))
                  : Type(builder.getI1Type());
  } else {
    auto streamType = dyn_cast<sim::QueueType>(stream.getType());
    if (!streamType)
      return emitError(location) << "internal bit stream is not a queue",
             failure();
    bitType = streamType.getElementType();
  }
  bool stringTarget = isa<sim::StringType>(targetType);
  Type targetElement =
      isa<sim::DynamicArrayType>(targetType)
          ? cast<sim::DynamicArrayType>(targetType).getElementType()
      : isa<sim::QueueType>(targetType)
          ? cast<sim::QueueType>(targetType).getElementType()
          : Type(builder.getI8Type());
  Type targetScalar = sim::getPackedScalarType(targetElement);
  std::optional<unsigned> targetWidth = sim::getPackedWidth(targetElement);
  std::optional<SmallVector<uint64_t>> targetPlan;
  if (!targetScalar || !targetWidth) {
    targetPlan = sim::getFixedBitStreamImportPlan(targetElement);
    if (targetPlan && (*targetPlan)[3] != 0 &&
        (*targetPlan)[3] <= std::numeric_limits<unsigned>::max()) {
      targetWidth = static_cast<unsigned>((*targetPlan)[3]);
      targetScalar =
          isa<sim::LogicType>(bitType)
              ? Type(sim::LogicType::get(function.getContext(), *targetWidth))
              : Type(IntegerType::get(function.getContext(), *targetWidth));
    }
  }
  if (!targetScalar || !targetWidth || *targetWidth == 0)
    return emitError(location)
               << "a dynamic stream target must have fixed-size bit-stream "
                  "elements",
           failure();
  Value elementWidth = i64Constant(*targetWidth);
  Value fullElements =
      arith::DivUIOp::create(builder, location, totalWidth, elementWidth);
  Value trailingBits =
      arith::RemUIOp::create(builder, location, totalWidth, elementWidth);
  Value hasTrailing = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, trailingBits, zero);
  Value trailingElement = arith::ExtUIOp::create(
      builder, location, builder.getI64Type(), hasTrailing);
  Value targetSize =
      arith::AddIOp::create(builder, location, fullElements, trailingElement);
  Value result;
  if (stringTarget) {
    result = sim::SimStringLiteralOp::create(builder, location, targetType, "");
  } else {
    FailureOr<ContainerElementDescriptor> targetDescriptor =
        describeContainerElement(targetElement, location);
    if (failed(targetDescriptor))
      return failure();
    sim::ContainerKind containerKind = isa<sim::DynamicArrayType>(targetType)
                                           ? sim::ContainerKind::DynamicArray
                                           : sim::ContainerKind::Queue;
    uint64_t bound = 0;
    if (auto queue = dyn_cast<sim::QueueType>(targetType))
      bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
    Value allocationSize =
        containerKind == sim::ContainerKind::DynamicArray ? targetSize : zero;
    result = sim::SimContainerCreateOp::create(
        builder, location, targetType, allocationSize, targetDescriptor->typeID,
        targetDescriptor->kind, targetDescriptor->flags,
        targetDescriptor->valueSize, targetDescriptor->alignment,
        targetDescriptor->bitWidth,
        builder.getDenseI64ArrayAttr(targetDescriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(targetDescriptor->traceKinds),
        containerKind, bound);
  }

  Block *elementHeader = addBlock();
  elementHeader->addArgument(builder.getI64Type(), location);
  if (stringTarget)
    elementHeader->addArgument(targetType, location);
  Block *elementBody = addBlock();
  Block *elementExit = addBlock();
  if (stringTarget)
    elementExit->addArgument(targetType, location);
  cf::BranchOp::create(builder, location, elementHeader,
                       stringTarget ? ValueRange{zero, result}
                                    : ValueRange{zero});
  setCurrent(elementHeader);
  Value elementIndex = elementHeader->getArgument(0);
  Value currentString = stringTarget ? elementHeader->getArgument(1) : Value{};
  Value moreElements = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ult, elementIndex, targetSize);
  cf::CondBranchOp::create(
      builder, location, moreElements, elementBody, ValueRange{}, elementExit,
      stringTarget ? ValueRange{currentString} : ValueRange{});
  setCurrent(elementBody);
  Value assembled;
  if (packedSource) {
    Value nextElement =
        arith::AddIOp::create(builder, location, elementIndex, one);
    Value consumed =
        arith::MulIOp::create(builder, location, nextElement, elementWidth);
    Value low = arith::SubIOp::create(
        builder, location,
        arith::SubIOp::create(builder, location,
                              i64Constant(*packedSourceWidth), sourceStart),
        consumed);
    Type windowType =
        isa<sim::LogicType>(packedSource.getType())
            ? Type(sim::LogicType::get(function.getContext(), *targetWidth))
            : Type(IntegerType::get(function.getContext(), *targetWidth));
    Value window = isa<sim::LogicType>(packedSource.getType())
                       ? Value(sim::SimLogicDynExtractOp::create(
                             builder, location, windowType, packedSource, low))
                       : Value(sim::SimBitsDynExtractOp::create(
                             builder, location, windowType, packedSource, low));
    FailureOr<Value> converted = convert(window, targetScalar, false, location);
    if (failed(converted))
      return failure();
    assembled = *converted;
  } else if (isa<sim::LogicType>(targetScalar)) {
    auto logicType = cast<sim::LogicType>(targetScalar);
    auto planeType = IntegerType::get(function.getContext(), *targetWidth);
    assembled = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, 0),
        builder.getIntegerAttr(planeType, 0));
  } else {
    assembled =
        arith::ConstantOp::create(builder, location, targetScalar,
                                  builder.getIntegerAttr(targetScalar, 0));
  }
  for (unsigned ordinal = 0; !packedSource && ordinal < *targetWidth;
       ++ordinal) {
    Value sourceIndex = arith::AddIOp::create(
        builder, location, sourceStart,
        arith::AddIOp::create(builder, location,
                              arith::MulIOp::create(builder, location,
                                                    elementIndex, elementWidth),
                              i64Constant(ordinal)));
    Block *present = addBlock();
    Block *resume = addBlock();
    resume->addArgument(targetScalar, location);
    Value inRange = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, sourceIndex, totalWidth);
    cf::CondBranchOp::create(builder, location, inRange, present, ValueRange{},
                             resume, ValueRange{assembled});
    setCurrent(present);
    Value bit;
    bit = sim::SimContainerReadOp::create(builder, location, bitType, stream,
                                          sourceIndex);
    Value inserted;
    unsigned low = *targetWidth - ordinal - 1;
    if (isa<sim::LogicType>(targetScalar)) {
      FailureOr<Value> logicBit = toLogic(bit, location);
      if (failed(logicBit))
        return failure();
      inserted = sim::SimLogicInsertOp::create(builder, location, targetScalar,
                                               assembled, *logicBit, low);
    } else {
      FailureOr<Value> bits =
          convert(bit, builder.getI1Type(), false, location);
      if (failed(bits))
        return failure();
      Value extended = *bits;
      if (extended.getType() != targetScalar)
        extended =
            arith::ExtUIOp::create(builder, location, targetScalar, *bits);
      if (low) {
        Value amount = arith::ConstantOp::create(
            builder, location, targetScalar,
            builder.getIntegerAttr(targetScalar, low));
        extended = arith::ShLIOp::create(builder, location, extended, amount);
      }
      inserted = arith::OrIOp::create(builder, location, assembled, extended);
    }
    cf::BranchOp::create(builder, location, resume, ValueRange{inserted});
    setCurrent(resume);
    assembled = resume->getArgument(0);
  }
  Value element = assembled;
  if (targetPlan) {
    SmallVector<int64_t> encoded;
    encoded.reserve(targetPlan->size());
    llvm::transform(*targetPlan, std::back_inserter(encoded),
                    [](uint64_t word) { return static_cast<int64_t>(word); });
    element = sim::SimAggregateImportBitstreamOp::create(
        builder, location, targetElement, assembled,
        builder.getDenseI64ArrayAttr(encoded));
  } else if (targetScalar != targetElement) {
    element = sim::SimPackedUnflattenOp::create(builder, location,
                                                targetElement, assembled);
  }
  Value nextElement =
      arith::AddIOp::create(builder, location, elementIndex, one);
  if (stringTarget) {
    Value item = sim::SimStringFromPackedOp::create(builder, location,
                                                    targetType, element);
    Value joined = sim::SimStringConcatOp::create(
        builder, location, targetType, ValueRange{currentString, item});
    cf::BranchOp::create(builder, location, elementHeader,
                         ValueRange{nextElement, joined});
  } else {
    sim::SimContainerWriteOp::create(builder, location, result, elementIndex,
                                     element);
    cf::BranchOp::create(builder, location, elementHeader,
                         ValueRange{nextElement});
  }
  setCurrent(elementExit);
  return stringTarget ? elementExit->getArgument(0) : result;
}

FailureOr<Value>
UnitLowering::lowerStreaming(semantic::SVStreamingConcatenationExpressionOp op,
                             Type assignmentType) {
  Location location = getSemanticLocation(op);
  ArrayRef<int64_t> withFlags = op.getStreamWithFlags();
  SmallVector<Operation *> inventory = getChildren(op);
  size_t withCount = llvm::count(withFlags, int64_t{1});
  if (op.getStreamCount() == 0 || withFlags.size() != op.getStreamCount() ||
      llvm::any_of(withFlags,
                   [](int64_t flag) { return flag != 0 && flag != 1; }) ||
      inventory.size() != op.getStreamCount() + withCount)
    return op.emitError("malformed streaming child inventory"), failure();
  SmallVector<std::pair<Operation *, Operation *>> children;
  size_t nextChild = 0;
  for (int64_t withFlag : withFlags) {
    Operation *child = inventory[nextChild++];
    Operation *withRange = withFlag ? inventory[nextChild++] : nullptr;
    children.emplace_back(child, withRange);
  }

  bool hasDynamicTarget =
      assignmentType &&
      isa<sim::DynamicArrayType, sim::QueueType, sim::StringType>(
          assignmentType);
  unsigned fixedTargetWidth =
      assignmentType && !hasDynamicTarget
          ? sim::getPackedWidth(assignmentType).value_or(0)
          : 0;
  // A null class handle streams nothing (11.4.14.1), so a stream with a
  // class operand has no fixed width.
  bool classOperand = llvm::any_of(children, [&](auto part) {
    FailureOr<Type> type = queryNormalizedSemanticType(part.first);
    return succeeded(type) && isa<sim::ClassHandleType>(*type);
  });
  if (!op.getIsFixedSize() || hasDynamicTarget || withCount != 0 ||
      classOperand) {
    if (assignmentType && !hasDynamicTarget && fixedTargetWidth == 0)
      return emitError(location)
                 << "a dynamically sized stream requires a bit-stream "
                    "assignment target",
             failure();

    auto i64Constant = [&](uint64_t value) -> Value {
      return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                       builder.getI64IntegerAttr(value));
    };
    Value zero = i64Constant(0);
    bool fourState = false;
    for (auto &part : children)
      fourState |= streamNodeContainsFourState(part.first);

    FailureOr<Value> generic = createBitStream(fourState, location);
    if (failed(generic))
      return failure();

    Value outputIndex = zero;
    for (auto [child, withRange] : children) {
      FailureOr<Value> value = lowerExpression(child);
      if (failed(value))
        return failure();
      Value streamedValue = *value;
      bool allowHiddenRoot =
          sim::has<sim::metadata::ClassBitstreamAllowHiddenRoot>(op);
      // A sole class operand without a fixed bit-stream width can still
      // target a fixed stream exactly: the target supplies the required
      // runtime width to the recursive exporter, and a null handle streams
      // nothing. Multiple such operands have no local width boundary and
      // retain the generic diagnostic.
      auto handle = dyn_cast<sim::ClassHandleType>(streamedValue.getType());
      auto declaration = handle ? lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                                      function, handle.getClassName())
                                : sim::SimClassDeclOp{};
      if (!hasDynamicTarget && fixedTargetWidth != 0 && children.size() == 1 &&
          !withRange && handle &&
          !(declaration &&
            sim::get<sim::metadata::ClassBitstreamWidth>(declaration))) {
        Location childLocation = getSemanticLocation(child);
        Value null =
            sim::SimClassNullOp::create(builder, childLocation, handle);
        FailureOr<Value> isNull = conditionalEqual(
            streamedValue, null, handle, childLocation, /*caseEquality=*/true);
        if (failed(isNull))
          return failure();
        Block *present = addBlock();
        Block *joined = addBlock();
        joined->addArgument(builder.getI64Type(), childLocation);
        cf::CondBranchOp::create(builder, childLocation, *isNull, joined,
                                 ValueRange{outputIndex}, present,
                                 ValueRange{});
        setCurrent(present);
        Type packedType =
            sim::LogicType::get(function.getContext(), fixedTargetWidth);
        FailureOr<Value> packed =
            convertRecursiveBitstream(streamedValue, packedType, packedType,
                                      childLocation, allowHiddenRoot);
        if (failed(packed))
          return failure();
        FailureOr<Value> next = appendToBitStream(
            *packed, *generic, outputIndex, fourState, childLocation);
        if (failed(next))
          return failure();
        cf::BranchOp::create(builder, childLocation, joined, ValueRange{*next});
        setCurrent(joined);
        outputIndex = joined->getArgument(0);
        continue;
      }
      if (withRange) {
        FailureOr<Value> selected = sliceStreamingContainer(
            streamedValue, withRange, getSemanticLocation(child));
        if (failed(selected))
          return failure();
        streamedValue = *selected;
      }
      FailureOr<Value> next =
          appendToBitStream(streamedValue, *generic, outputIndex, fourState,
                            getSemanticLocation(child), allowHiddenRoot);
      if (failed(next))
        return failure();
      outputIndex = *next;
    }
    Value totalWidth = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), *generic);

    FailureOr<Value> stream = reorderBitStream(*generic, op.getSliceSize(),
                                               StreamOperation::Pack, location);
    if (failed(stream))
      return failure();

    // A dynamic stream can itself be a stream_expression in an enclosing
    // streaming concatenation. Preserve the ordered bit queue as the internal
    // value in that case; the outer recursive flattener consumes it exactly as
    // any other sequential container.
    if (!assignmentType)
      return *stream;

    if (!hasDynamicTarget) {
      Value fits =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                                totalWidth, i64Constant(fixedTargetWidth));
      Block *accepted = addBlock();
      Block *rejected = addBlock();
      cf::CondBranchOp::create(builder, location, fits, accepted, ValueRange{},
                               rejected, ValueRange{});
      setCurrent(rejected);
      if (failed(emitRuntimeFatal(
              location,
              "streaming source has more bits than its fixed-size target")))
        return failure();
      setCurrent(accepted);
      return readBitStreamValue(*stream, zero, assignmentType, location);
    }

    return materializeDynamicBitStreamTarget(*stream, totalWidth,
                                             assignmentType, location);
  }

  SmallVector<Value> inputs;
  SmallVector<unsigned> widths;
  bool fourState = false;
  uint64_t totalWidth = 0;
  std::function<LogicalResult(Value, Location)> appendFixedValue;
  appendFixedValue = [&](Value value, Location valueLocation) -> LogicalResult {
    Type type = value.getType();
    if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
      unsigned count = sim::getAggregateNumElements(type);
      for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
        Type elementType = sim::getAggregateElementType(type, ordinal);
        Value element = sim::SimAggregateExtractOp::create(
            builder, valueLocation, elementType, value, ordinal);
        if (failed(appendFixedValue(element, valueLocation)))
          return failure();
      }
      return success();
    }
    if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
      if (unionType.getIsTagged() ||
          sim::getAggregateNumElements(unionType) == 0)
        return emitError(valueLocation)
                   << "fixed streams cannot flatten an empty or tagged "
                      "unpacked union",
               failure();
      Type elementType = sim::getAggregateElementType(unionType, 0);
      Value element = sim::SimUnionExtractOp::create(builder, valueLocation,
                                                     elementType, value, 0);
      return appendFixedValue(element, valueLocation);
    }
    FailureOr<Value> scalar = toPackedScalar(value, valueLocation);
    std::optional<unsigned> width =
        succeeded(scalar) ? sim::getPackedWidth((*scalar).getType())
                          : std::nullopt;
    if (failed(scalar) || !width || *width == 0)
      return emitError(valueLocation)
                 << "fixed streaming operands must recursively contain "
                    "nonempty bit-stream values",
             failure();
    if (totalWidth > std::numeric_limits<unsigned>::max() - *width)
      return emitError(location) << "fixed stream width is not representable",
             failure();
    totalWidth += *width;
    fourState |= isa<sim::LogicType>((*scalar).getType());
    inputs.push_back(*scalar);
    widths.push_back(*width);
    return success();
  };
  for (auto [child, withRange] : children) {
    (void)withRange;
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    if (isa<sim::ClassHandleType>((*value).getType())) {
      auto width = sim::get<sim::metadata::ClassBitstreamWidth>(child);
      if (!width || width.getValue().isZero() ||
          width.getValue().isNegative() ||
          width.getValue().getActiveBits() > 32)
        return emitError(getSemanticLocation(child))
                   << "fixed class streaming operand has no representable "
                      "bit-stream width",
               failure();
      uint64_t classWidth = width.getValue().getZExtValue();
      if (totalWidth > std::numeric_limits<unsigned>::max() - classWidth)
        return emitError(location) << "fixed stream width is not representable",
               failure();
      Type scalar = sim::LogicType::get(function.getContext(), classWidth);
      FailureOr<Value> packed = convertRecursiveBitstream(
          *value, scalar, scalar, getSemanticLocation(child),
          sim::has<sim::metadata::ClassBitstreamAllowHiddenRoot>(op));
      if (failed(packed))
        return failure();
      totalWidth += classWidth;
      fourState = true;
      inputs.push_back(*packed);
      widths.push_back(classWidth);
      continue;
    }
    if (failed(appendFixedValue(*value, getSemanticLocation(child))))
      return failure();
  }
  if (totalWidth != op.getBitstreamWidth())
    return op.emitError("fixed stream operand widths do not match metadata"),
           failure();

  Type streamScalar =
      fourState ? Type(sim::LogicType::get(function.getContext(), totalWidth))
                : Type(IntegerType::get(function.getContext(), totalWidth));
  Value generic;
  if (fourState) {
    SmallVector<Value> logicInputs;
    for (Value input : inputs) {
      FailureOr<Value> logic = toLogic(input, location);
      if (failed(logic))
        return failure();
      logicInputs.push_back(*logic);
    }
    generic = sim::SimLogicConcatOp::create(builder, location, streamScalar,
                                            logicInputs);
  } else {
    auto resultType = cast<IntegerType>(streamScalar);
    generic = arith::ConstantOp::create(builder, location, resultType,
                                        builder.getIntegerAttr(resultType, 0));
    unsigned trailing = totalWidth;
    for (auto [input, width] : llvm::zip_equal(inputs, widths)) {
      trailing -= width;
      FailureOr<Value> extended = convert(input, resultType, false, location);
      if (failed(extended))
        return failure();
      Value placed = *extended;
      if (trailing) {
        Value amount = arith::ConstantOp::create(
            builder, location, resultType,
            builder.getIntegerAttr(resultType, trailing));
        placed = arith::ShLIOp::create(builder, location, placed, amount);
      }
      generic = arith::OrIOp::create(builder, location, generic, placed);
    }
  }

  // Slang encodes >> as slice size zero. IEEE 1800-2023 11.4.14.2 says >>
  // preserves the generic stream, while << takes blocks from the right and
  // appends them left-to-right. The final partial block is therefore the most
  // significant block and is emitted last without padding.
  uint64_t slice = op.getSliceSize();
  Value reordered = generic;
  if (slice != 0 && totalWidth > slice) {
    SmallVector<Value> chunks;
    for (uint64_t low = 0; low < totalWidth; low += slice) {
      unsigned width = std::min<uint64_t>(slice, totalWidth - low);
      if (fourState) {
        chunks.push_back(sim::SimLogicExtractOp::create(
            builder, location,
            sim::LogicType::get(function.getContext(), width), generic, low));
      } else {
        auto fullType = cast<IntegerType>(streamScalar);
        Value shifted = generic;
        if (low) {
          Value amount =
              arith::ConstantOp::create(builder, location, fullType,
                                        builder.getIntegerAttr(fullType, low));
          shifted = arith::ShRUIOp::create(builder, location, generic, amount);
        }
        chunks.push_back(arith::TruncIOp::create(
            builder, location, IntegerType::get(function.getContext(), width),
            shifted));
      }
    }
    if (fourState) {
      reordered = sim::SimLogicConcatOp::create(builder, location, streamScalar,
                                                chunks);
    } else {
      auto fullType = cast<IntegerType>(streamScalar);
      reordered = arith::ConstantOp::create(
          builder, location, fullType, builder.getIntegerAttr(fullType, 0));
      unsigned trailing = totalWidth;
      for (Value chunk : chunks) {
        unsigned width = cast<IntegerType>(chunk.getType()).getWidth();
        trailing -= width;
        Value extended =
            arith::ExtUIOp::create(builder, location, fullType, chunk);
        if (trailing) {
          Value amount = arith::ConstantOp::create(
              builder, location, fullType,
              builder.getIntegerAttr(fullType, trailing));
          extended = arith::ShLIOp::create(builder, location, extended, amount);
        }
        reordered =
            arith::OrIOp::create(builder, location, reordered, extended);
      }
    }
  }

  if (!assignmentType)
    return reordered;
  Type targetScalar = sim::getPackedScalarType(assignmentType);
  std::optional<unsigned> targetWidth = sim::getPackedWidth(assignmentType);
  // IEEE 1800-2017 11.4.14 counts a fixed unpacked array or structure of
  // bit-stream types as a bit-stream type itself, so one may receive a stream.
  // It has no packed scalar of its own, so the stream is widened against its
  // bit-stream width and then laid into its leaves.
  std::optional<uint64_t> aggregateWidth;
  if (!targetScalar || !targetWidth) {
    aggregateWidth = fixedBitStreamWidth(assignmentType);
    if (!aggregateWidth ||
        *aggregateWidth > std::numeric_limits<unsigned>::max())
      return emitError(location)
                 << "a fixed streaming source requires a fixed bit-stream "
                    "assignment target",
             failure();
    targetWidth = static_cast<unsigned>(*aggregateWidth);
    targetScalar =
        isa<sim::LogicType>(reordered.getType())
            ? Type(sim::LogicType::get(function.getContext(), *targetWidth))
            : Type(IntegerType::get(function.getContext(), *targetWidth));
  }
  if (*targetWidth < totalWidth)
    return emitError(location)
               << "streaming assignment target is narrower than its source",
           failure();

  // 11.4.14 requires source streams to be left-aligned: widening adds zeros
  // on the right, unlike an ordinary integral assignment conversion.
  if (*targetWidth != totalWidth) {
    unsigned padding = *targetWidth - totalWidth;
    if (isa<sim::LogicType>(targetScalar)) {
      FailureOr<Value> logic = toLogic(reordered, location);
      if (failed(logic))
        return failure();
      Value zeros = sim::SimLogicConstantOp::create(
          builder, location,
          sim::LogicType::get(function.getContext(), padding),
          builder.getIntegerAttr(
              IntegerType::get(function.getContext(), padding), 0),
          builder.getIntegerAttr(
              IntegerType::get(function.getContext(), padding), 0));
      reordered = sim::SimLogicConcatOp::create(builder, location, targetScalar,
                                                ValueRange{*logic, zeros});
    } else {
      auto integerTarget = cast<IntegerType>(targetScalar);
      FailureOr<Value> extended =
          convert(reordered, integerTarget, false, location);
      if (failed(extended))
        return failure();
      Value amount = arith::ConstantOp::create(
          builder, location, integerTarget,
          builder.getIntegerAttr(integerTarget, padding));
      reordered = arith::ShLIOp::create(builder, location, *extended, amount);
    }
  } else if (reordered.getType() != targetScalar) {
    FailureOr<Value> converted =
        convert(reordered, targetScalar, false, location);
    if (failed(converted))
      return failure();
    reordered = *converted;
  }
  if (aggregateWidth) {
    std::optional<SmallVector<uint64_t>> plan =
        sim::getFixedBitStreamImportPlan(assignmentType);
    if (!plan)
      return emitError(location)
                 << "cannot construct a fixed bit-stream target plan",
             failure();
    SmallVector<int64_t> encoded;
    encoded.reserve(plan->size());
    llvm::transform(*plan, std::back_inserter(encoded),
                    [](uint64_t word) { return static_cast<int64_t>(word); });
    return sim::SimAggregateImportBitstreamOp::create(
               builder, location, assignmentType, reordered,
               builder.getDenseI64ArrayAttr(encoded))
        .getResult();
  }
  return convert(reordered, assignmentType, false, location);
}

FailureOr<Value> UnitLowering::lowerReplication(Operation *op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 2) {
    unsupported(op) << " (replication arity)";
    return failure();
  }
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  if (isa<sim::StringType>(*resultType)) {
    FailureOr<Value> count = lowerExpression(children.front());
    FailureOr<Value> input = lowerExpression(children[1]);
    if (failed(count) || failed(input))
      return failure();
    FailureOr<Value> count64 = convert(
        *count, builder.getI64Type(), isSignedNode(children.front()), location);
    FailureOr<Value> string =
        convert(*input, *resultType, isSignedNode(children[1]), location);
    if (failed(count64) || failed(string))
      return failure();
    return sim::SimStringRepeatOp::create(builder, location, *resultType,
                                          *string, *count64)
        .getResult();
  }
  std::optional<StringRef> spelling =
      getElaboratedConstantSpelling(children.front());
  if (!spelling) {
    unsupported(op) << " (nonconstant replication count)";
    return failure();
  }
  FailureOr<ParsedConstant> count = parseSVInteger(*spelling, 64, location);
  FailureOr<Value> input = lowerExpression(children[1]);
  if (failed(count) || failed(input) || failed(resultType))
    return failure();
  FailureOr<Value> scalarInput = toPackedScalar(*input, location);
  Type scalarResultType = sim::getPackedScalarType(*resultType);
  if (failed(scalarInput) || !scalarResultType) {
    if (succeeded(scalarInput))
      unsupported(op) << " (unpacked replication result)";
    return failure();
  }
  input = *scalarInput;
  if (!count->unknown.isZero() || count->value.isZero() ||
      count->value.isNegative()) {
    emitError(location) << "replication count must be a known positive value";
    return failure();
  }
  uint64_t repetitions = count->value.getZExtValue();
  if (auto resultLogic = dyn_cast<sim::LogicType>(scalarResultType)) {
    FailureOr<Value> logicInput = toLogic(*input, location);
    if (failed(logicInput))
      return failure();
    Value result = sim::SimLogicReplicateOp::create(
        builder, location, resultLogic, *logicInput,
        builder.getI64IntegerAttr(repetitions));
    return convert(result, *resultType, false, location);
  }
  // Use the same compact semantic operation for a two-state replication.
  // Expanding one shift/or pair per copy makes source such as
  // `{65536{dynamic_bit}}` consume compiler memory proportional to its value,
  // even though the expression itself has constant size. State-domain
  // analysis proves the temporary logic value two-state, so bytecode keeps a
  // one-plane register and native lowering only needs logarithmically many
  // operations.
  FailureOr<Value> logicInput = toLogic(*input, location);
  if (failed(logicInput))
    return failure();
  auto resultLogic = sim::LogicType::get(
      function.getContext(), cast<IntegerType>(scalarResultType).getWidth());
  Value result = sim::SimLogicReplicateOp::create(
      builder, location, resultLogic, *logicInput,
      builder.getI64IntegerAttr(repetitions));
  return convert(result, *resultType, false, location);
}

FailureOr<Value>
UnitLowering::lowerVirtualInterfaceSignal(Value interface, StringRef member,
                                          Location location,
                                          std::optional<uint64_t> scopeID) {
  ensureVirtualInterfaceInventory();
  auto interfaceType = dyn_cast<sim::VirtualInterfaceType>(interface.getType());
  if (!interfaceType || member.empty()) {
    emitError(location) << "virtual interface signal has no static member";
    return failure();
  }
  std::string key =
      (Twine(interfaceType.getInterfaceName().getValue()) + "\n" + member)
          .str();
  VirtualMemberTargets *targets = nullptr;
  bool isNet = false;
  bool isEvent = false;
  if (auto found = virtualInterfaceStorageMembers.find(key);
      found != virtualInterfaceStorageMembers.end())
    targets = &found->second;
  else if (auto found = virtualInterfaceNetMembers.find(key);
           found != virtualInterfaceNetMembers.end()) {
    targets = &found->second;
    isNet = true;
  } else if (auto found = virtualInterfaceEventMembers.find(key);
             found != virtualInterfaceEventMembers.end()) {
    targets = &found->second;
    isEvent = true;
  }
  // IEEE 1800-2023 25.9: without an elaborated instance the handle can only
  // be null. Only clock signals are selected without a known instance scope.
  if ((!targets || targets->empty()) && !scopeID &&
      !hasVirtualInterfaceInstance(interfaceType))
    return emitNullVirtualInterfaceAccess(
        sim::RefType::get(function.getContext(),
                          sim::LogicType::get(function.getContext(), 1)),
        location);
  if (!targets || targets->empty())
    return emitError(location) << "virtual interface signal '" << member
                               << "' has no elaborated descriptor",
           failure();
  llvm::sort(*targets);
  DenseMap<uint64_t, Value> *cache = isEvent ? &virtualInterfaceEventHandles
                                     : isNet ? &virtualInterfaceNetHandles
                                             : &virtualInterfaceStorageHandles;
  DenseMap<uint64_t, Type> *types =
      isNet ? &virtualInterfaceNetTypes : &virtualInterfaceStorageTypes;
  auto materialize = [&](uint64_t descriptorID) -> FailureOr<Value> {
    Value handle = cache->lookup(descriptorID);
    if (handle)
      return handle;
    Type elementType = isEvent ? Type{} : types->lookup(descriptorID);
    if (!isEvent && !elementType)
      return emitError(location)
                 << "virtual interface signal descriptor has no type",
             failure();
    Type handleType =
        isEvent ? Type(sim::EventType::get(function.getContext()))
        : isNet ? Type(sim::NetType::get(function.getContext(), elementType))
                : Type(sim::RefType::get(function.getContext(), elementType));
    OpBuilder entryBuilder(function.getContext());
    entryBuilder.setInsertionPointToStart(&function.getBody().front());
    Value context = function.getBody().front().getArgument(0);
    if (isEvent)
      handle = sim::SimContextEventOp::create(
          entryBuilder, location, handleType, context,
          entryBuilder.getI64IntegerAttr(descriptorID));
    else if (isNet)
      handle = sim::SimContextNetOp::create(
          entryBuilder, location, handleType, context,
          entryBuilder.getI64IntegerAttr(descriptorID));
    else
      return getVirtualInterfaceHandle(descriptorID, handleType, location);
    (*cache)[descriptorID] = handle;
    return handle;
  };
  if (scopeID) {
    auto target = llvm::find_if(
        *targets, [&](auto candidate) { return candidate.first == *scopeID; });
    if (target == targets->end())
      return emitError(location)
                 << "virtual interface signal '" << member
                 << "' has no descriptor in selected interface scope",
             failure();
    return materialize(target->second);
  }
  SmallVector<Value> handles;
  for (auto [targetScope, descriptorID] : *targets) {
    (void)targetScope;
    FailureOr<Value> handle = materialize(descriptorID);
    if (failed(handle))
      return failure();
    handles.push_back(*handle);
  }
  if (handles.empty())
    return failure();
  Type selectedType = handles.front().getType();
  for (Value handle : handles)
    if (handle.getType() != selectedType)
      return emitError(location)
                 << "virtual interface signal has inconsistent types across "
                    "interface instances",
             failure();
  Value scope = sim::SimVirtualInterfaceScopeOp::create(
      builder, location, builder.getI64Type(), interface);
  Block *merge = addBlock();
  merge->addArgument(selectedType, location);
  for (auto [index, target] : llvm::enumerate(*targets)) {
    Block *matched = addBlock();
    Block *next = addBlock();
    Value expected =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(target.first));
    Value equal = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, scope, expected);
    cf::CondBranchOp::create(builder, location, equal, matched, ValueRange{},
                             next, ValueRange{});
    setCurrent(matched);
    cf::BranchOp::create(builder, location, merge, ValueRange{handles[index]});
    setCurrent(next);
  }
  if (failed(emitRuntimeFatal(
          location,
          "virtual interface signal used a null or invalid interface handle.")))
    return failure();
  setCurrent(merge);
  return merge->getArgument(0);
}

FailureOr<Value> UnitLowering::lowerVirtualInterfaceClock(
    semantic::SVMemberAccessExpressionOp op, Value interface) {
  Location location = getSemanticLocation(op);
  auto interfaceType = dyn_cast<sim::VirtualInterfaceType>(interface.getType());
  auto clockMember =
      op->getAttrOfType<StringAttr>("virtual_interface_clock_member");
  if (!interfaceType || !clockMember) {
    emitError(location) << "clocking variable has no static clock member";
    return failure();
  }
  if (auto required =
          op->getAttrOfType<StringAttr>("virtual_interface_modport")) {
    StringRef selected = interfaceType.getModport().getValue();
    if (selected.empty() || selected != required.getValue()) {
      emitError(location) << "clocking block requires modport '"
                          << required.getValue() << "' but the handle selects '"
                          << selected << "'";
      return failure();
    }
  }
  return lowerVirtualInterfaceSignal(interface, clockMember.getValue(),
                                     location);
}

FailureOr<Value> UnitLowering::bindVirtualClockingObserver(
    Operation *expression, semantic::SVMemberAccessExpressionOp access,
    Value interface, Value selectedClock, std::optional<uint64_t> scopeID) {
  Location location = getSemanticLocation(expression);
  StringAttr clockingBlock =
      access->getAttrOfType<StringAttr>("virtual_interface_clocking_block");
  if (!clockingBlock &&
      access->hasAttr("virtual_interface_clocking_block_event"))
    clockingBlock = access->getAttrOfType<StringAttr>("member_name");
  StringRef accessPath = access.getReferencedPath();
  if (!clockingBlock || accessPath.empty())
    return emitError(location)
               << "virtual clocking observer has no static block identity",
           failure();
  std::string marker = (Twine(".") + clockingBlock.getValue()).str();
  size_t markerOffset = accessPath.rfind(marker);
  if (markerOffset == StringRef::npos &&
      access->hasAttr("virtual_interface_clocking"))
    markerOffset = accessPath.rfind('.');
  if (markerOffset == StringRef::npos)
    return emitError(location)
               << "virtual clocking observer path has no interface prefix",
           failure();
  StringRef interfacePath = accessPath.take_front(markerOffset);
  auto captures = sim::get<sim::metadata::ObserverCaptures>(expression);
  auto dependencies = sim::get<sim::metadata::ObserverDependencies>(expression);
  if (!captures || !dependencies)
    return emitError(location)
               << "virtual clocking expression has no observer inventory",
           failure();
  // The interface's own members include those of its generate blocks, but not
  // those of an instance in it.
  ensureVirtualInterfaceInventory();
  auto isInterfaceMember = [&](StringRef member) {
    std::string key =
        (Twine(cast<sim::VirtualInterfaceType>(interface.getType())
                   .getInterfaceName()
                   .getValue()) +
         "\n" + member)
            .str();
    return virtualInterfaceStorageMembers.contains(key) ||
           virtualInterfaceNetMembers.contains(key) ||
           virtualInterfaceEventMembers.contains(key);
  };
  llvm::StringMap<Value> overrides;
  auto resolve = [&](Attribute attribute) -> LogicalResult {
    auto path = dyn_cast<StringAttr>(attribute);
    if (!path)
      return emitError(location) << "virtual observer path is not a string";
    if (overrides.contains(path.getValue()))
      return success();
    StringRef relative = path.getValue();
    if (!relative.consume_front(interfacePath) || !relative.consume_front("."))
      return success();
    if (relative.empty() ||
        (relative.contains('.') && !isInterfaceMember(relative)))
      return emitError(location)
             << "virtual clocking observer requires a direct interface member, "
                "but captured '"
             << path.getValue() << "'";
    Value handle;
    auto clockMember =
        access->getAttrOfType<StringAttr>("virtual_interface_clock_member");
    if (selectedClock && clockMember && relative == clockMember.getValue())
      handle = selectedClock;
    else {
      FailureOr<Value> selected =
          lowerVirtualInterfaceSignal(interface, relative, location, scopeID);
      if (failed(selected))
        return failure();
      handle = *selected;
    }
    overrides[path.getValue()] = handle;
    return success();
  };
  for (Attribute path : captures)
    if (failed(resolve(path)))
      return failure();
  for (Attribute path : dependencies)
    if (failed(resolve(path)))
      return failure();
  return bindObserver(expression, ValueRange{},
                      /*includeStaticDependencies=*/true, &overrides);
}

FailureOr<UnitLowering::SampledDynamicSource>
UnitLowering::prepareSampledDynamicSampler(Operation *expression) {
  // IEEE 1800-2023 16.5.1: the value is sampled in Preponed, before any
  // region of the time step changes the container. A helper re-evaluates the
  // expression in Postponed of every time step in which it changes, so the
  // retained sample is always the value with which the next time step begins.
  Location location = getSemanticLocation(expression);
  FailureOr<Value> observer = [&]() -> FailureOr<Value> {
    llvm::SaveAndRestore<bool> current(sampleAssertionValues, false);
    return bindObserver(expression);
  }();
  if (failed(observer))
    return failure();
  auto binding = observer->getDefiningOp<sim::SimObserverBindOp>();
  if (!binding)
    return emitError(location) << "sampled dynamic value has no observer",
           failure();
  auto observerType = cast<sim::ObserverType>(binding.getType());
  Type type = observerType.getResultType();
  FlatSymbolRefAttr evaluator = binding.getEvaluatorAttr();
  IntegerAttr captureCount = binding.getCaptureCountAttr();
  SmallVector<Value> values(binding.getValues());
  SmallVector<DictionaryAttr> valueAttrs;
  for (Value value : values) {
    DictionaryAttr attrs;
    if (auto storage = value.getDefiningOp<sim::SimContextStorageOp>())
      attrs = captureMetadata(builder, sim::CaptureKind::Storage,
                              storage.getIdAttr().getValue().getZExtValue());
    else if (auto net = value.getDefiningOp<sim::SimContextNetOp>())
      attrs = captureMetadata(builder, sim::CaptureKind::Net,
                              net.getIdAttr().getValue().getZExtValue());
    else if (auto argument = dyn_cast<BlockArgument>(value);
             argument && argument.getOwner() == &function.getBody().front())
      attrs = function.getArgAttrDict(argument.getArgNumber());
    valueAttrs.push_back(attrs);
  }
  binding.erase();
  std::string key;
  FailureOr<uint64_t> site = getSampledDynamicSampler(
      location, observerType, evaluator, captureCount, values, valueAttrs, key);
  if (failed(site))
    return failure();
  return SampledDynamicSource{*site, std::move(key), type};
}

FailureOr<Value> UnitLowering::lowerSampledDynamicValue(Operation *expression) {
  Location location = getSemanticLocation(expression);
  FailureOr<SampledDynamicSource> source =
      prepareSampledDynamicSampler(expression);
  if (failed(source))
    return failure();
  SmallVector<unsigned> path;
  return emitClockedSampleRead(builder, location,
                               function.getBody().front().getArgument(0),
                               source->type, source->key, source->siteID, 1, 0,
                               path, /*strictlyPrior=*/true);
}

FailureOr<uint64_t> UnitLowering::getSampledDynamicSampler(
    Location location, sim::ObserverType observerType,
    FlatSymbolRefAttr evaluator, IntegerAttr captureCount,
    ArrayRef<Value> values, ArrayRef<DictionaryAttr> valueAttrs,
    std::string &key) {
  Type type = observerType.getResultType();
  key = (Twine("sampled-dynamic|") + evaluator.getValue()).str();
  for (DictionaryAttr attrs : valueAttrs) {
    auto kind = attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(
                            attrs.get(sim::metadata::CaptureKind::getNameStr()))
                      : sim::CaptureKindAttr{};
    auto descriptor = attrs ? attrs.getAs<IntegerAttr>(
                                  sim::metadata::DescriptorId::getNameStr())
                            : IntegerAttr{};
    if (!kind || !descriptor ||
        (kind.getValue() != sim::CaptureKind::Storage &&
         kind.getValue() != sim::CaptureKind::Net &&
         kind.getValue() != sim::CaptureKind::Event))
      return emitError(location)
                 << "a sampled dynamic container value requires statically "
                    "descriptor-bound signals",
             failure();
    key += (Twine("|") + Twine(static_cast<uint32_t>(kind.getValue())) + ":" +
            Twine(descriptor.getValue().getZExtValue()))
               .str();
  }
  uint64_t siteID = stableCodeUnitID(key);
  if (!alternateClockSamplePlans.contains(key)) {
    alternateClockSamplePlans[key] = {siteID, 1, type};
    MLIRContext *context = function.getContext();
    auto parentHierarchy = sim::get<sim::metadata::HierarchicalName>(function);
    StringRef parentName =
        parentHierarchy ? parentHierarchy.getValue() : function.getSymName();
    std::string symbol =
        (function.getSymName() + ".$sampled_value." + Twine(siteID)).str();
    std::string hierarchy =
        (Twine(parentName) + ".$sampled_value." + Twine(siteID)).str();
    OpBuilder outlineBuilder = getOutlineBuilder();
    SmallVector<Type> inputs{sim::ContextType::get(context)};
    SmallVector<DictionaryAttr> argumentAttrs{
        captureMetadata(outlineBuilder, sim::CaptureKind::Context)};
    for (auto [value, attrs] : llvm::zip_equal(values, valueAttrs)) {
      inputs.push_back(value.getType());
      argumentAttrs.push_back(attrs);
    }
    SmallVector<NamedAttribute> attributes{
        outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
        outlineBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        outlineBuilder.getNamedAttr("domain",
                                    sim::ExecutionDomainAttr::get(
                                        context, sim::ExecutionDomain::Design)),
        ::talos::schedule::named<::talos::schedule::Field::ClockedSamplePlan>(
            schedule::ClockedSamplePlanAttr::get(
                context, outlineBuilder.getStringAttr(key),
                outlineBuilder.getI64IntegerAttr(siteID),
                outlineBuilder.getStringAttr(hierarchy))),
        sim::named<sim::metadata::HierarchicalName>(
            outlineBuilder.getStringAttr(hierarchy))};
    sim::SimFuncOp sampler = sim::SimFuncOp::create(
        outlineBuilder, location, symbol,
        FunctionType::get(context, inputs, TypeRange{}), sim::EntryKind::Always,
        attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(sampler, SymbolTable::Visibility::Private);
    Block &entry = sampler.getBody().front();
    Block *wait = new Block();
    Block *changed = new Block();
    sampler.getBody().push_back(wait);
    sampler.getBody().push_back(changed);
    OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
    auto evaluate = [&](OpBuilder &evaluateBuilder) {
      SmallVector<Value> operands{entry.getArgument(0)};
      llvm::append_range(operands, entry.getArguments().drop_front().take_front(
                                       captureCount.getValue().getZExtValue()));
      return sim::SimCallOp::create(evaluateBuilder, location, TypeRange{type},
                                    evaluator, operands, ArrayAttr{},
                                    ArrayAttr{})
          .getResult(0);
    };
    auto update = [&](OpBuilder &updateBuilder,
                      bool initialize) -> LogicalResult {
      Value gate = arith::ConstantOp::create(updateBuilder, location,
                                             updateBuilder.getI1Type(),
                                             updateBuilder.getBoolAttr(true));
      Value value = evaluate(updateBuilder);
      SmallVector<unsigned> path;
      // The ring has two slots. At time zero a strictly-prior read skips
      // the entry stamped with time zero. Seed both slots with the declaration
      // value so this also works before the first Postponed update (16.5.1).
      if (initialize && failed(emitClockedSampleUpdate(
                            updateBuilder, location, entry.getArgument(0),
                            value, gate, key, siteID, 1, path)))
        return failure();
      return emitClockedSampleUpdate(updateBuilder, location,
                                     entry.getArgument(0), value, gate, key,
                                     siteID, 1, path);
    };
    if (failed(update(entryBuilder, /*initialize=*/true)))
      return failure();
    cf::BranchOp::create(entryBuilder, location, wait);
    // The computed wait record is sized from the binding at the suspension.
    // The evaluator reports the dynamic arrays it reads, as a wait condition
    // does, so the wait watches the elements of those it reads now and the
    // runtime watches them again at each evaluation (16.5.1, 9.4.2).
    OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
    sim::SimObserverReadsBeginOp::create(waitBuilder, location,
                                         entry.getArgument(0));
    Value current = evaluate(waitBuilder);
    SmallVector<Value> observed(entry.getArguments().drop_front());
    observed.push_back(sim::SimManagedWatchNullOp::create(waitBuilder, location));
    Value localObserver = sim::SimObserverBindOp::create(
        waitBuilder, location, observerType, evaluator, observed,
        captureCount);
    sim::SimSuspendObserveOp::create(
        waitBuilder, location, ValueRange{localObserver, current},
        0, ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Change)},
        ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(context, sim::EventRegion::Postponed),
        changed);
    OpBuilder changedBuilder = OpBuilder::atBlockEnd(changed);
    if (failed(update(changedBuilder, /*initialize=*/false)))
      return failure();
    cf::BranchOp::create(changedBuilder, location, wait);
    sim::mark<sim::metadata::Lowered>(sampler);
  }
  return siteID;
}

UnitLowering::ClockSelection
UnitLowering::getClockSelection(Operation *op, StringRef elementsName,
                                StringRef bitName) {
  ClockSelection selection;
  if (auto elements = op->getAttrOfType<DenseI64ArrayAttr>(elementsName))
    selection.elements.assign(elements.asArrayRef().begin(),
                              elements.asArrayRef().end());
  if (auto bit = op->getAttrOfType<IntegerAttr>(bitName))
    selection.bit = bit.getValue().getZExtValue();
  return selection;
}

Value UnitLowering::selectClock(OpBuilder &builder, Location location,
                                Value clock, const ClockSelection &selection) {
  if (selection.elements.empty() && !selection.bit)
    return clock;
  auto net = dyn_cast<sim::NetType>(clock.getType());
  Type type = net ? net.getElementType()
                  : cast<sim::RefType>(clock.getType()).getElementType();
  for (int64_t element : selection.elements)
    type = sim::getAggregateElementType(type, element);
  uint64_t width = selection.bit ? 1 : sim::getProvenanceSpan(type).value_or(1);
  return sim::createStorageView(
      builder, location, clock,
      {selection.elements, type, selection.bit.value_or(0), width});
}

FailureOr<Value> UnitLowering::lowerClockingInputSample(
    Value source, uint64_t sourceDescriptor, Value clock,
    uint64_t clockDescriptor, sim::EdgeKind edge, bool oneStep,
    uint64_t skewTicks, Location location, Value sourceObserver,
    Value primaryObserver, Value conditionObserver, Value publication,
    uint64_t publicationDescriptor, bool dynamicSource,
    std::optional<ClockingSkewEdge> skewEdge) {
  Type sourceType =
      sourceObserver
          ? cast<sim::ObserverType>(sourceObserver.getType()).getResultType()
          : getReferenceElementType(source);
  if (source)
    if (auto net = dyn_cast<sim::NetType>(source.getType()))
      sourceType = net.getElementType();
  if (!sourceType)
    return emitError(location) << "clocking input is not a readable signal",
           failure();
  if (skewEdge ? isa<sim::EventType>(skewEdge->clock.getType())
               : isa<sim::EventType>(clock.getType()) &&
                     edge != sim::EdgeKind::Change)
    return emitError(location)
               << "an edge-only input skew requires a single-signal "
                  "clocking event",
           failure();
  if (static_cast<bool>(primaryObserver) !=
      static_cast<bool>(conditionObserver))
    return emitError(location)
               << "clocking input requires both primary and iff observers",
           failure();

  auto clockKind =
      isa<sim::EventType>(clock.getType()) ? sim::CaptureKind::Event
      : isa<sim::NetType>(clock.getType()) ? sim::CaptureKind::Net
                                           : sim::CaptureKind::Storage;
  // The capture metadata of a signal, with the view of its descriptor that a
  // modport expression or a port connection may give it.
  auto signalAttrs = [&](Value value, sim::CaptureKind kind,
                         uint64_t descriptor) {
    if (auto argument = dyn_cast<BlockArgument>(value);
        argument && argument.getOwner() == &function.getBody().front())
      if (DictionaryAttr attrs =
              function.getArgAttrDict(argument.getArgNumber());
          attrs &&
          attrs.contains(sim::metadata::DescriptorRootType::getNameStr()))
        return attrs;
    return captureMetadata(builder, kind, descriptor);
  };
  DictionaryAttr sourceAttrs;
  if (source) {
    auto sourceKind = isa<sim::NetType>(source.getType())
                          ? sim::CaptureKind::Net
                          : sim::CaptureKind::Storage;
    sourceAttrs = signalAttrs(source, sourceKind, sourceDescriptor);
  }
  DictionaryAttr clockAttrs = signalAttrs(clock, clockKind, clockDescriptor);
  auto captureAttrs = [&](Value value) -> FailureOr<DictionaryAttr> {
    if (source && value == source)
      return sourceAttrs;
    if (value == clock)
      return clockAttrs;
    if (auto storage = value.getDefiningOp<sim::SimContextStorageOp>())
      return captureMetadata(builder, sim::CaptureKind::Storage,
                             storage.getIdAttr().getValue().getZExtValue());
    if (auto net = value.getDefiningOp<sim::SimContextNetOp>())
      return captureMetadata(builder, sim::CaptureKind::Net,
                             net.getIdAttr().getValue().getZExtValue());
    if (auto event = value.getDefiningOp<sim::SimContextEventOp>())
      return captureMetadata(builder, sim::CaptureKind::Event,
                             event.getIdAttr().getValue().getZExtValue());
    auto argument = dyn_cast<BlockArgument>(value);
    if (!argument || argument.getOwner() != &function.getBody().front())
      return failure();
    DictionaryAttr attrs = function.getArgAttrDict(argument.getArgNumber());
    auto kind = attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(
                            attrs.get(sim::metadata::CaptureKind::getNameStr()))
                      : sim::CaptureKindAttr{};
    IntegerAttr descriptor =
        attrs ? attrs.getAs<IntegerAttr>(
                    sim::metadata::DescriptorId::getNameStr())
              : IntegerAttr{};
    if (!kind || !descriptor ||
        (kind.getValue() != sim::CaptureKind::Storage &&
         kind.getValue() != sim::CaptureKind::Net &&
         kind.getValue() != sim::CaptureKind::Event))
      return failure();
    return attrs;
  };
  struct ObserverPlan {
    FlatSymbolRefAttr evaluator;
    sim::ObserverType type;
    IntegerAttr captureCount;
    SmallVector<Value> values;
    SmallVector<DictionaryAttr> valueAttrs;
    SmallVector<unsigned> argumentIndices;
    bool eventPrimary = false;
  };
  auto savePlan = [&](Value observer) -> FailureOr<ObserverPlan> {
    auto binding = observer.getDefiningOp<sim::SimObserverBindOp>();
    if (!binding)
      return failure();
    ObserverPlan plan{
        binding.getEvaluatorAttr(),
        cast<sim::ObserverType>(observer.getType()),
        binding.getCaptureCountAttr(),
        SmallVector<Value>(binding.getValues()),
        {},
        {},
        ::talos::schedule::has<observerEventPrimaryAttrName>(binding)};
    for (Value operand : plan.values) {
      FailureOr<DictionaryAttr> attrs = captureAttrs(operand);
      if (failed(attrs)) {
        emitError(location) << "clocking input expression requires statically "
                               "descriptor-bound signals";
        return failure();
      }
      plan.valueAttrs.push_back(*attrs);
    }
    binding.erase();
    return plan;
  };
  std::optional<ObserverPlan> sourcePlan;
  std::optional<ObserverPlan> primaryPlan;
  std::optional<ObserverPlan> conditionPlan;
  if (sourceObserver) {
    FailureOr<ObserverPlan> saved = savePlan(sourceObserver);
    if (failed(saved))
      return failure();
    sourcePlan = std::move(*saved);
  }
  if (primaryObserver) {
    FailureOr<ObserverPlan> primary = savePlan(primaryObserver);
    FailureOr<ObserverPlan> condition = savePlan(conditionObserver);
    if (failed(primary) || failed(condition))
      return failure();
    primaryPlan = std::move(*primary);
    conditionPlan = std::move(*condition);
  }

  auto captureKey = [&](DictionaryAttr attrs, Type type) {
    auto kind = cast<sim::CaptureKindAttr>(
        attrs.get(sim::metadata::CaptureKind::getNameStr()));
    auto descriptor =
        attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr());
    std::string key = (Twine(static_cast<uint32_t>(kind.getValue())) + ":" +
                       Twine(descriptor.getValue().getZExtValue()))
                          .str();
    // Two views of one descriptor are two signals.
    if (attrs.contains(sim::metadata::DescriptorRootType::getNameStr())) {
      llvm::raw_string_ostream stream(key);
      stream << ":" << type;
      for (StringRef name : {sim::metadata::DescriptorLow::getNameStr(),
                             sim::metadata::DescriptorIndices::getNameStr(),
                             sim::metadata::DescriptorPackedLow::getNameStr()})
        stream << ":" << attrs.get(name);
    }
    return key;
  };
  // A net and a variable of one descriptor are two signals.
  std::string sourceIdentity;
  if (source)
    sourceIdentity = captureKey(sourceAttrs, source.getType());
  if (sourcePlan) {
    sourceIdentity = sourcePlan->evaluator.getValue().str();
    for (auto [value, attrs] :
         llvm::zip_equal(sourcePlan->values, sourcePlan->valueAttrs))
      sourceIdentity += (Twine("|") + captureKey(attrs, value.getType())).str();
  }

  uint64_t delayedSiteID = 0;
  std::string delayKey;
  if (skewTicks) {
    delayKey = (function.getSymName() + "|clocking-input-delay|" +
                sourceIdentity + "|" + Twine(skewTicks))
                   .str();
    delayedSiteID = stableCodeUnitID(delayKey);
    if (!alternateClockSamplePlans.contains(delayKey)) {
      alternateClockSamplePlans[delayKey] = {delayedSiteID, 1, sourceType};
      MLIRContext *context = function.getContext();
      std::string monitorSymbol =
          (function.getSymName() + ".$clocking_input_delay." +
           Twine(delayedSiteID))
              .str();
      std::string monitorHierarchy =
          (function.getSymName() + ".$clocking_input_delay." +
           Twine(delayedSiteID))
              .str();
      std::string commitSymbol = monitorSymbol + ".commit";
      uint64_t commitID = stableCodeUnitID(commitSymbol);
      OpBuilder outlineBuilder = getOutlineBuilder();

      sim::SimCodeUnitDeclOp::create(
          outlineBuilder, location, commitID, uint64_t{0}, sim::EntryKind::Fork,
          outlineBuilder.getStringAttr(commitSymbol),
          outlineBuilder.getStringAttr("delayed clocking input sample"),
          outlineBuilder.getUnitAttr());
      SmallVector<DictionaryAttr> commitArgAttrs{
          captureMetadata(outlineBuilder, sim::CaptureKind::Context),
          captureMetadata(outlineBuilder, sim::CaptureKind::Value)};
      SmallVector<NamedAttribute> commitAttrs{
          outlineBuilder.getNamedAttr(
              "code_unit_id", outlineBuilder.getI64IntegerAttr(commitID)),
          outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
          outlineBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
          outlineBuilder.getNamedAttr(
              "domain", sim::ExecutionDomainAttr::get(
                            context, sim::ExecutionDomain::Design)),
          sim::named<sim::metadata::HierarchicalName>(
              outlineBuilder.getStringAttr(commitSymbol))};
      sim::SimFuncOp commit = sim::SimFuncOp::create(
          outlineBuilder, location, commitSymbol,
          FunctionType::get(
              context, TypeRange{sim::ContextType::get(context), sourceType},
              TypeRange{}),
          sim::EntryKind::Fork, commitAttrs, commitArgAttrs);
      SymbolTable::setSymbolVisibility(commit,
                                       SymbolTable::Visibility::Private);
      Block &commitEntry = commit.getBody().front();
      Block *publish = new Block();
      publish->addArgument(sourceType, location);
      commit.getBody().push_back(publish);
      OpBuilder commitBuilder = OpBuilder::atBlockEnd(&commitEntry);
      // A clocking event samples the value at the Postponed region of the
      // time step skew before it (IEEE 1800-2023 14.13): a change is seen by
      // the clocking events from skew after it on, so it is published at the
      // end of the time step before those.
      Value delay = sim::SimTimeConstantOp::create(
          commitBuilder, location, sim::TimeType::get(context),
          commitBuilder.getI64IntegerAttr(skewTicks - 1));
      sim::SimSuspendDelayOp::create(
          commitBuilder, location, delay, schedule::TimingSiteAttr{},
          ValueRange{commitEntry.getArgument(1)},
          schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr::get(context, sim::EventRegion::Postponed),
          publish);
      OpBuilder publishBuilder = OpBuilder::atBlockEnd(publish);
      Value publishGate = arith::ConstantOp::create(
          publishBuilder, location, publishBuilder.getI1Type(),
          publishBuilder.getBoolAttr(true));
      SmallVector<unsigned> publishPath;
      if (failed(emitClockedSampleUpdate(
              publishBuilder, location, commitEntry.getArgument(0),
              publish->getArgument(0), publishGate, delayKey, delayedSiteID, 1,
              publishPath)))
        return failure();
      sim::SimReturnOp::create(publishBuilder, location, ValueRange{});
      sim::mark<sim::metadata::Lowered>(commit);

      SmallVector<Type> monitorInputs{sim::ContextType::get(context)};
      SmallVector<DictionaryAttr> monitorArgAttrs{
          captureMetadata(outlineBuilder, sim::CaptureKind::Context)};
      SmallVector<std::pair<Value, unsigned>> monitorArguments;
      SmallVector<unsigned> sourceMonitorArgumentIndices;
      if (sourcePlan) {
        for (auto [operand, attrs] :
             llvm::zip(sourcePlan->values, sourcePlan->valueAttrs)) {
          auto existing = llvm::find_if(
              monitorArguments, [&, &operand = operand](const auto &entry) {
                return entry.first == operand;
              });
          if (existing != monitorArguments.end()) {
            sourceMonitorArgumentIndices.push_back(existing->second);
            continue;
          }
          sourceMonitorArgumentIndices.push_back(monitorInputs.size());
          monitorArguments.emplace_back(operand, monitorInputs.size());
          monitorInputs.push_back(operand.getType());
          monitorArgAttrs.push_back(attrs);
        }
      } else {
        monitorInputs.push_back(source.getType());
        monitorArgAttrs.push_back(sourceAttrs);
      }
      SmallVector<NamedAttribute> monitorAttrs{
          outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
          outlineBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
          outlineBuilder.getNamedAttr(
              "domain", sim::ExecutionDomainAttr::get(
                            context, sim::ExecutionDomain::Design)),
          ::talos::schedule::named<::talos::schedule::Field::ClockedSamplePlan>(
              schedule::ClockedSamplePlanAttr::get(
                  outlineBuilder.getContext(),
                  outlineBuilder.getStringAttr(delayKey),
                  outlineBuilder.getI64IntegerAttr(delayedSiteID),
                  outlineBuilder.getStringAttr(monitorHierarchy))),
          sim::named<sim::metadata::HierarchicalName>(
              outlineBuilder.getStringAttr(monitorHierarchy))};
      sim::SimFuncOp monitor = sim::SimFuncOp::create(
          outlineBuilder, location, monitorSymbol,
          FunctionType::get(context, monitorInputs, TypeRange{}),
          sim::EntryKind::Always, monitorAttrs, monitorArgAttrs);
      SymbolTable::setSymbolVisibility(monitor,
                                       SymbolTable::Visibility::Private);
      Block &monitorEntry = monitor.getBody().front();
      Block *wait = new Block();
      Block *changed = new Block();
      monitor.getBody().push_back(wait);
      monitor.getBody().push_back(changed);
      OpBuilder monitorBuilder = OpBuilder::atBlockEnd(&monitorEntry);
      auto evaluateSource = [&](OpBuilder &evaluateBuilder) -> Value {
        SmallVector<Value> operands{monitorEntry.getArgument(0)};
        unsigned captureCount =
            sourcePlan->captureCount.getValue().getZExtValue();
        for (unsigned index = 0; index != captureCount; ++index)
          operands.push_back(
              monitorEntry.getArgument(sourceMonitorArgumentIndices[index]));
        return sim::SimCallOp::create(
                   evaluateBuilder, location, TypeRange{sourceType},
                   sourcePlan->evaluator, operands, ArrayAttr{}, ArrayAttr{})
            .getResult(0);
      };
      // A clocking event earlier than the skew samples a time step before time
      // zero, for which IEEE 1800-2023 14.13 names no value: it is unknown, the
      // default value of the type, and not the initializer of the signal.
      Value initial = createDefaultValue(monitorBuilder, location, sourceType);
      if (!initial) {
        emitError(location)
            << "clocking input sampling does not support type " << sourceType;
        return failure();
      }
      Value initialGate = arith::ConstantOp::create(
          monitorBuilder, location, monitorBuilder.getI1Type(),
          monitorBuilder.getBoolAttr(true));
      SmallVector<unsigned> initialUpdatePath;
      if (failed(emitClockedSampleUpdate(
              monitorBuilder, location, monitorEntry.getArgument(0), initial,
              initialGate, delayKey, delayedSiteID, 1, initialUpdatePath)))
        return failure();
      // A change made before the monitor first waits, such as a continuous
      // assignment's at time zero, is in the value it reads now.
      cf::BranchOp::create(monitorBuilder, location, changed);
      OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
      if (sourcePlan) {
        // The computed wait record is sized from the binding at the
        // suspension. The evaluator reports the dynamic arrays it reads, so
        // the wait watches the elements of those it reads now.
        sim::SimObserverReadsBeginOp::create(waitBuilder, location,
                                             monitorEntry.getArgument(0));
        Value encounterValue = evaluateSource(waitBuilder);
        SmallVector<Value> observerOperands;
        observerOperands.reserve(sourceMonitorArgumentIndices.size() + 1);
        for (unsigned index : sourceMonitorArgumentIndices)
          observerOperands.push_back(monitorEntry.getArgument(index));
        observerOperands.push_back(
            sim::SimManagedWatchNullOp::create(waitBuilder, location));
        Value localSourceObserver = sim::SimObserverBindOp::create(
            waitBuilder, location, sourcePlan->type, sourcePlan->evaluator,
            observerOperands, sourcePlan->captureCount);
        sim::SimSuspendObserveOp::create(
            waitBuilder, location,
            ValueRange{localSourceObserver, encounterValue}, 0,
            ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Change)},
            ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
            sim::EventRegionAttr{}, changed);
      } else {
        sim::SimSuspendChangeOp::create(
            waitBuilder, location, monitorEntry.getArgument(1), ValueRange{},
            schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, changed);
      }
      OpBuilder changedBuilder = OpBuilder::atBlockEnd(changed);
      Value current;
      if (sourcePlan)
        current = evaluateSource(changedBuilder);
      else if (isa<sim::NetType>(source.getType()))
        current = sim::SimNetReadOp::create(
            changedBuilder, location, sourceType, monitorEntry.getArgument(1));
      else
        current = sim::SimRefLoadOp::create(
            changedBuilder, location, sourceType, monitorEntry.getArgument(1));
      sim::SimSpawnOp::create(changedBuilder, location, commit.getSymNameAttr(),
                              ValueRange{monitorEntry.getArgument(0), current},
                              ArrayAttr{}, ArrayAttr{});
      cf::BranchOp::create(changedBuilder, location, wait);
      sim::mark<sim::metadata::Lowered>(monitor);
    }
  }
  std::string samplingKey = oneStep ? "1step"
                            : skewTicks
                                ? (Twine("skew:") + Twine(skewTicks)).str()
                                : "zero";
  std::string key = (Twine("clocking-input|") + sourceIdentity + "|" +
                     captureKey(clockAttrs, clock.getType()) + "|" +
                     Twine(static_cast<uint32_t>(edge)) + "|" + samplingKey)
                        .str();
  DictionaryAttr skewClockAttrs;
  if (skewEdge) {
    skewClockAttrs = signalAttrs(skewEdge->clock,
                                 isa<sim::NetType>(skewEdge->clock.getType())
                                     ? sim::CaptureKind::Net
                                     : sim::CaptureKind::Storage,
                                 skewEdge->descriptor);
    key += (Twine("|skew edge:") +
            captureKey(skewClockAttrs, skewEdge->clock.getType()) + ":" +
            Twine(static_cast<uint32_t>(skewEdge->edge)))
               .str();
    for (int64_t element : skewEdge->selection.elements)
      key += (Twine("|element:") + Twine(element)).str();
    if (skewEdge->selection.bit)
      key += (Twine("|bit:") + Twine(*skewEdge->selection.bit)).str();
  }
  auto appendPlanKey = [&](StringRef name, const ObserverPlan &plan) {
    key += (Twine("|") + name + ":" + plan.evaluator.getValue()).str();
    for (auto [value, attrs] : llvm::zip_equal(plan.values, plan.valueAttrs))
      key += (Twine("|") + captureKey(attrs, value.getType())).str();
  };
  if (sourcePlan)
    appendPlanKey("source", *sourcePlan);
  if (primaryPlan) {
    appendPlanKey("primary", *primaryPlan);
    appendPlanKey("iff", *conditionPlan);
  }
  // A clocking input has one sampled value (IEEE 1800-2023 14.13). Every
  // read site of a published input shares the sampler that writes its
  // storage, even though each site outlines its own copy of a source or iff
  // expression, so no reader can observe a sibling sampler's stale value.
  if (publication)
    key =
        (Twine("clocking-input|publish:") + Twine(publicationDescriptor)).str();
  uint64_t siteID = stableCodeUnitID(key);
  if (!alternateClockSamplePlans.contains(key)) {
    alternateClockSamplePlans[key] = {siteID, 1, sourceType};
    MLIRContext *context = function.getContext();
    std::string symbol =
        (function.getSymName() + ".$clocking_input." + Twine(siteID)).str();
    auto parentHierarchy = sim::get<sim::metadata::HierarchicalName>(function);
    StringRef parentName =
        parentHierarchy ? parentHierarchy.getValue() : function.getSymName();
    std::string hierarchy =
        (Twine(parentName) + ".$clocking_input." + Twine(siteID)).str();
    OpBuilder outlineBuilder = getOutlineBuilder();
    SmallVector<Type> inputs{function.getArgumentTypes().front()};
    SmallVector<DictionaryAttr> argumentAttrs{
        captureMetadata(outlineBuilder, sim::CaptureKind::Context)};
    std::optional<unsigned> sourceIndex;
    SmallVector<std::pair<Value, unsigned>> observerArguments;
    if (source) {
      sourceIndex = inputs.size();
      observerArguments.emplace_back(source, *sourceIndex);
      inputs.push_back(source.getType());
      argumentAttrs.push_back(sourceAttrs);
    }
    unsigned clockIndex = inputs.size();
    observerArguments.emplace_back(clock, clockIndex);
    inputs.push_back(clock.getType());
    argumentAttrs.push_back(clockAttrs);
    unsigned skewClockIndex = clockIndex;
    if (skewEdge && skewEdge->clock != clock) {
      skewClockIndex = inputs.size();
      observerArguments.emplace_back(skewEdge->clock, skewClockIndex);
      inputs.push_back(skewEdge->clock.getType());
      argumentAttrs.push_back(skewClockAttrs);
    }
    auto appendObserverArguments = [&](ObserverPlan &plan) {
      for (auto [operand, attrs] : llvm::zip(plan.values, plan.valueAttrs)) {
        auto existing = llvm::find_if(
            observerArguments, [&, &operand = operand](const auto &entry) {
              return entry.first == operand;
            });
        if (existing != observerArguments.end()) {
          plan.argumentIndices.push_back(existing->second);
          continue;
        }
        plan.argumentIndices.push_back(inputs.size());
        observerArguments.emplace_back(operand, inputs.size());
        inputs.push_back(operand.getType());
        argumentAttrs.push_back(attrs);
      }
    };
    if (sourcePlan)
      appendObserverArguments(*sourcePlan);
    if (primaryPlan) {
      appendObserverArguments(*primaryPlan);
      appendObserverArguments(*conditionPlan);
    }
    // One of the processes of the input, with the arguments collected so far.
    auto createProcess = [&](const Twine &suffix,
                             StringRef processKey) -> sim::SimFuncOp {
      StringAttr processHierarchy =
          outlineBuilder.getStringAttr(hierarchy + suffix);
      SmallVector<NamedAttribute> attributes{
          outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
          outlineBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
          outlineBuilder.getNamedAttr(
              "domain", sim::ExecutionDomainAttr::get(
                            context, sim::ExecutionDomain::Design)),
          ::talos::schedule::named<::talos::schedule::Field::ClockedSamplePlan>(
              schedule::ClockedSamplePlanAttr::get(
                  context, outlineBuilder.getStringAttr(processKey),
                  outlineBuilder.getI64IntegerAttr(
                      stableCodeUnitID(processKey)),
                  processHierarchy)),
          sim::named<sim::metadata::HierarchicalName>(processHierarchy)};
      sim::SimFuncOp process = sim::SimFuncOp::create(
          outlineBuilder, location, (symbol + suffix).str(),
          FunctionType::get(context, inputs, TypeRange{}),
          sim::EntryKind::Always, attributes, argumentAttrs);
      SymbolTable::setSymbolVisibility(process,
                                       SymbolTable::Visibility::Private);
      return process;
    };
    sim::SimFuncOp sampler = createProcess("", key);
    Block &entry = sampler.getBody().front();
    Block *wait = new Block();
    Block *sample = new Block();
    sampler.getBody().push_back(wait);
    sampler.getBody().push_back(sample);
    auto evaluateSourceInSampler = [&](OpBuilder &evaluateBuilder,
                                       Block &entry) -> Value {
      SmallVector<Value> operands{entry.getArgument(0)};
      unsigned captureCount =
          sourcePlan->captureCount.getValue().getZExtValue();
      for (unsigned index :
           llvm::ArrayRef(sourcePlan->argumentIndices).take_front(captureCount))
        operands.push_back(entry.getArgument(index));
      return sim::SimCallOp::create(
                 evaluateBuilder, location, TypeRange{sourceType},
                 sourcePlan->evaluator, operands, ArrayAttr{}, ArrayAttr{})
          .getResult(0);
    };
    // Waits in `process` for the clocking event and resumes `target` in
    // `region`. The process has the arguments of the sampler.
    auto waitForClock = [&](sim::SimFuncOp process, Block *wait, Block *target,
                            sim::EventRegion region) -> LogicalResult {
      Block &entry = process.getBody().front();
      OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
      auto bind = [&](ObserverPlan &plan) {
        SmallVector<Value> operands;
        for (unsigned index : plan.argumentIndices)
          operands.push_back(entry.getArgument(index));
        auto binding = sim::SimObserverBindOp::create(
            entryBuilder, location, plan.type, plan.evaluator, operands,
            plan.captureCount);
        if (plan.eventPrimary)
          ::talos::schedule::set<observerEventPrimaryAttrName>(
              binding, entryBuilder.getUnitAttr());
        return binding.getResult();
      };
      Value localPrimaryObserver;
      Value localConditionObserver;
      if (primaryPlan) {
        localPrimaryObserver = bind(*primaryPlan);
        localConditionObserver = bind(*conditionPlan);
      }
      cf::BranchOp::create(entryBuilder, location, wait);
      OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
      Operation *suspend;
      if (localPrimaryObserver) {
        auto primaryType =
            cast<sim::ObserverType>(localPrimaryObserver.getType());
        Value initial;
        if (auto reference = dyn_cast<sim::RefType>(clock.getType()))
          initial = sim::SimRefLoadOp::create(waitBuilder, location,
                                              reference.getElementType(),
                                              entry.getArgument(clockIndex));
        else if (auto net = dyn_cast<sim::NetType>(clock.getType()))
          initial = sim::SimNetReadOp::create(waitBuilder, location,
                                              net.getElementType(),
                                              entry.getArgument(clockIndex));
        if (!initial)
          return emitError(location)
                     << "clocking input clock is not directly readable",
                 failure();
        if (initial.getType() != primaryType.getResultType())
          initial = sim::SimPackedFlattenOp::create(
              waitBuilder, location, primaryType.getResultType(), initial);
        suspend = sim::SimSuspendObserveOp::create(
                      waitBuilder, location,
                      ValueRange{localPrimaryObserver, initial,
                                 localConditionObserver},
                      1, ArrayRef<int32_t>{static_cast<int32_t>(edge)},
                      ArrayRef<int32_t>{0}, schedule::ContinuationSiteAttr{},
                      sim::EventRegionAttr{}, target)
                      .getOperation();
      } else if (isa<sim::EventType>(clock.getType())) {
        suspend = sim::SimSuspendEventOp::create(
                      waitBuilder, location, entry.getArgument(clockIndex),
                      ValueRange{}, schedule::ContinuationSiteAttr{},
                      sim::EventRegionAttr{}, target)
                      .getOperation();
      } else {
        suspend =
            sim::SimSuspendEdgeOp::create(
                waitBuilder, location, edge, entry.getArgument(clockIndex),
                ValueRange{}, schedule::ContinuationSiteAttr{},
                sim::EventRegionAttr{}, target)
                .getOperation();
      }
      suspend->setAttr("resume_region",
                       sim::EventRegionAttr::get(context, region));
      return success();
    };
    // Clocking inputs are latched in Observed. Clocking-block waiters resume
    // after every Observed sample, so both #1step and #0 sampling are complete
    // first.
    // The region may end with a #0 sample of an input of another clocking
    // block, which that block has updated by then.
    bool readsSamples =
        sourcePlan && dynamicSource && !oneStep && !skewTicks && !skewEdge;
    if (failed(waitForClock(sampler, wait, sample,
                            readsSamples ? sim::EventRegion::ObservedEnd
                                         : sim::EventRegion::Observed)))
      return failure();
    // The value that a sample taken in a process of the input has.
    auto sampleSource = [&](OpBuilder &sampleBuilder,
                            Block &entry) -> FailureOr<Value> {
      SmallVector<unsigned> path;
      if (skewTicks)
        return emitClockedSampleRead(sampleBuilder, location,
                                     entry.getArgument(0), sourceType, delayKey,
                                     delayedSiteID, 1, 0, path);
      if (sourcePlan && oneStep && dynamicSource) {
        // The source's value at the start of this time step (14.13).
        std::string helperKey;
        FailureOr<uint64_t> helper = getSampledDynamicSampler(
            location, sourcePlan->type, sourcePlan->evaluator,
            sourcePlan->captureCount, sourcePlan->values,
            sourcePlan->valueAttrs, helperKey);
        if (failed(helper))
          return failure();
        return emitClockedSampleRead(sampleBuilder, location,
                                     entry.getArgument(0), sourceType,
                                     helperKey, *helper, 1, 0, path);
      }
      if (sourcePlan)
        return evaluateSourceInSampler(sampleBuilder, entry);
      Value signal = entry.getArgument(*sourceIndex);
      if (oneStep)
        return emitPreponedSampleRead(sampleBuilder, location,
                                      entry.getArgument(0), signal, sourceType);
      if (isa<sim::NetType>(source.getType()))
        return sim::SimNetReadOp::create(sampleBuilder, location, sourceType,
                                         signal)
            .getResult();
      return sim::SimRefLoadOp::create(sampleBuilder, location, sourceType,
                                       signal)
          .getResult();
    };
    // Makes `value` the sample of the site `updateSite`.
    auto updateSample = [&](OpBuilder &sampleBuilder, Block &entry, Value value,
                            StringRef updateKey, uint64_t updateSite) {
      Value gate = arith::ConstantOp::create(sampleBuilder, location,
                                             sampleBuilder.getI1Type(),
                                             sampleBuilder.getBoolAttr(true));
      SmallVector<unsigned> path;
      return emitClockedSampleUpdate(sampleBuilder, location,
                                     entry.getArgument(0), value, gate,
                                     updateKey, updateSite, 1, path);
    };
    OpBuilder sampleBuilder = OpBuilder::atBlockEnd(sample);
    FailureOr<Value> sampled;
    if (skewEdge) {
      // A process of its own takes the sample at the edge that the skew names.
      // It can be read only from the clocking event on (IEEE 1800-2023 14.13).
      std::string edgeKey = key + "|edge";
      uint64_t edgeSiteID = stableCodeUnitID(edgeKey);
      sim::SimFuncOp edgeSampler = createProcess(".edge", edgeKey);
      // The clocking event may occur at this edge too.
      sim::mark<sim::metadata::ClockingEdgeSampler>(edgeSampler);
      Block &edgeEntry = edgeSampler.getBody().front();
      Block *edgeWait = new Block();
      Block *edgeSample = new Block();
      edgeSampler.getBody().push_back(edgeWait);
      edgeSampler.getBody().push_back(edgeSample);
      OpBuilder edgeBuilder = OpBuilder::atBlockEnd(&edgeEntry);
      cf::BranchOp::create(edgeBuilder, location, edgeWait);
      edgeBuilder.setInsertionPointToEnd(edgeWait);
      Value signal = selectClock(edgeBuilder, location,
                                 edgeEntry.getArgument(skewClockIndex),
                                 skewEdge->selection);
      auto suspend = sim::SimSuspendEdgeOp::create(
          edgeBuilder, location, skewEdge->edge, signal, ValueRange{},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, edgeSample);
      suspend->setAttr(
          "resume_region",
          sim::EventRegionAttr::get(context, sim::EventRegion::Observed));
      edgeBuilder.setInsertionPointToEnd(edgeSample);
      FailureOr<Value> atEdge = sampleSource(edgeBuilder, edgeEntry);
      if (failed(atEdge) || failed(updateSample(edgeBuilder, edgeEntry, *atEdge,
                                                edgeKey, edgeSiteID)))
        return failure();
      cf::BranchOp::create(edgeBuilder, location, edgeWait);
      sim::mark<sim::metadata::Lowered>(edgeSampler);
      SmallVector<unsigned> edgePath;
      sampled = emitClockedSampleRead(sampleBuilder, location,
                                      entry.getArgument(0), sourceType, edgeKey,
                                      edgeSiteID, 1, 0, edgePath);
    } else {
      sampled = sampleSource(sampleBuilder, entry);
    }
    if (failed(sampled) ||
        failed(updateSample(sampleBuilder, entry, *sampled, key, siteID)))
      return failure();
    cf::BranchOp::create(sampleBuilder, location, wait);
    sim::mark<sim::metadata::Lowered>(sampler);

    // The clocking event samples every input of the block (IEEE 1800-2023
    // 14.13), and each has a sampler of its own. What the change of one input
    // wakes must not find another with its previous sample, so a second process
    // publishes the sample at the end of the region. The sampler itself waits
    // for the clock again at once, because what a change wakes may cause the
    // next clocking event; a publisher that has yet to run then publishes that
    // later sample.
    if (publication) {
      unsigned publicationIndex = inputs.size();
      inputs.push_back(publication.getType());
      argumentAttrs.push_back(captureMetadata(
          outlineBuilder, sim::CaptureKind::Storage, publicationDescriptor));
      sim::SimFuncOp publisher = createProcess(".change", key + "|change");
      Block *publishWait = new Block();
      Block *publish = new Block();
      publisher.getBody().push_back(publishWait);
      publisher.getBody().push_back(publish);
      if (failed(waitForClock(publisher, publishWait, publish,
                              sim::EventRegion::ObservedEnd)))
        return failure();
      Block &publishEntry = publisher.getBody().front();
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToEnd(publish);
      SmallVector<unsigned> publishPath;
      FailureOr<Value> latest =
          emitClockedSampleRead(builder, location, publishEntry.getArgument(0),
                                sourceType, key, siteID, 1, 0, publishPath);
      if (failed(latest))
        return failure();
      Value published = publishEntry.getArgument(publicationIndex);
      FailureOr<Value> stored =
          convert(*latest, getReferenceElementType(published),
                  /*sourceSigned=*/false, location, /*targetSigned=*/false);
      if (failed(stored))
        return failure();
      sim::SimRefStoreOp::create(builder, location, *stored, published);
      cf::BranchOp::create(builder, location, publishWait);
      sim::mark<sim::metadata::Lowered>(publisher);
    }
  }
  SmallVector<unsigned> resultPath;
  return emitClockedSampleRead(builder, location,
                               function.getBody().front().getArgument(0),
                               sourceType, key, siteID, 1, 0, resultPath);
}

FailureOr<Value> UnitLowering::lowerVirtualInterfaceInstanceMember(
    Value interface, sim::VirtualInterfaceType selectedInterface,
    StringAttr member, Location location) {
  ensureVirtualInterfaceInventory();
  auto interfaceType = dyn_cast<sim::VirtualInterfaceType>(interface.getType());
  if (!interfaceType || !member) {
    emitError(location) << "virtual interface member has no static identity";
    return failure();
  }
  std::string key = (Twine(interfaceType.getInterfaceName().getValue()) + "\n" +
                     member.getValue() + "\n" +
                     selectedInterface.getInterfaceName().getValue())
                        .str();
  // IEEE 1800-2023 25.9: without an elaborated instance the handle can only
  // be null, so every access reaches the runtime null-handle error below.
  auto found = virtualInterfaceInstanceMembers.find(key);
  ArrayRef<std::pair<uint64_t, uint64_t>> targets;
  if (found != virtualInterfaceInstanceMembers.end())
    targets = found->second;
  else if (hasVirtualInterfaceInstance(interfaceType))
    return emitError(location)
               << "virtual interface member '" << member.getValue()
               << "' has no elaborated interface instance",
           failure();

  Value scope = sim::SimVirtualInterfaceScopeOp::create(
      builder, location, builder.getI64Type(), interface);
  Block *merge = addBlock();
  merge->addArgument(selectedInterface, location);
  for (auto [parentScopeID, childScopeID] : targets) {
    Block *matched = addBlock();
    Block *next = addBlock();
    Value expected =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(parentScopeID));
    Value equal = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, scope, expected);
    cf::CondBranchOp::create(builder, location, equal, matched, ValueRange{},
                             next, ValueRange{});
    setCurrent(matched);
    Value selected = sim::SimVirtualInterfaceBindOp::create(
        builder, location, selectedInterface,
        builder.getI64IntegerAttr(childScopeID));
    cf::BranchOp::create(builder, location, merge, ValueRange{selected});
    setCurrent(next);
  }
  if (failed(emitRuntimeFatal(
          location,
          "virtual interface member access used a null or invalid handle.")))
    return failure();
  setCurrent(merge);
  return merge->getArgument(0);
}

FailureOr<Value> UnitLowering::lowerVirtualInterfaceReceiverMembers(
    Operation *expression, Value interface, Location location) {
  auto members =
      sim::get<sim::metadata::VirtualInterfaceReceiverMembers>(expression);
  if (!members)
    return interface;
  for (auto projection :
       members.getAsRange<sim::VirtualInterfaceMemberAttr>()) {
    StringAttr member = projection.getMember();
    SymbolRefAttr identity = projection.getInterface();
    Type semanticType = semantic::VirtualInterfaceType::get(
        builder.getContext(), identity, builder.getStringAttr(""));
    FailureOr<Type> normalized =
        normalizeSemanticType(semanticType, location, function);
    auto selected = succeeded(normalized)
                        ? dyn_cast<sim::VirtualInterfaceType>(*normalized)
                        : sim::VirtualInterfaceType{};
    if (!selected)
      return failure();
    FailureOr<Value> projected = lowerVirtualInterfaceInstanceMember(
        interface, selected, member, location);
    if (failed(projected))
      return failure();
    interface = *projected;
  }
  return interface;
}

Value UnitLowering::getVirtualInterfaceHandle(uint64_t descriptorID,
                                              Type handleType,
                                              Location location) {
  DenseMap<uint64_t, Value> &handleCache =
      isa<sim::DriverType>(handleType) ? virtualInterfaceDriverHandles
      : isa<sim::NetType>(handleType)  ? virtualInterfaceNetHandles
                                       : virtualInterfaceStorageHandles;
  if (Value handle = handleCache.lookup(descriptorID))
    return handle;
  OpBuilder entryBuilder(function.getContext());
  if (auto view = virtualInterfacePortViews.find(descriptorID);
      view != virtualInterfacePortViews.end()) {
    auto [storage, indices] = view->second;
    Value root = getVirtualInterfaceHandle(
        storage,
        sim::RefType::get(function.getContext(),
                          snapshot.storageTypes.lookup(storage)),
        location);
    entryBuilder.setInsertionPointAfterValue(root);
    return handleCache[descriptorID] = sim::SimRefSubelementOp::create(
               entryBuilder, location, handleType, root,
               entryBuilder.getDenseI64ArrayAttr(indices));
  }
  Value &handle = handleCache[descriptorID];
  entryBuilder.setInsertionPointToStart(&function.getBody().front());
  Value context = function.getBody().front().getArgument(0);
  IntegerAttr descriptor = entryBuilder.getI64IntegerAttr(descriptorID);
  if (isa<sim::DriverType>(handleType))
    handle = sim::SimContextDriverOp::create(entryBuilder, location, handleType,
                                             context, descriptor);
  else if (isa<sim::NetType>(handleType))
    handle = sim::SimContextNetOp::create(entryBuilder, location, handleType,
                                          context, descriptor);
  else
    handle = sim::SimContextStorageOp::create(entryBuilder, location,
                                              handleType, context, descriptor);
  return handle;
}

LogicalResult
UnitLowering::dispatchInterface(Value handle, Block *valid,
                                ArrayRef<std::pair<uint64_t, uint64_t>> targets,
                                function_ref<ValueRange(unsigned)> arguments,
                                Location location, bool clocked,
                                InstanceProjection project) {
  Value scope = sim::SimVirtualInterfaceScopeOp::create(
      builder, location, builder.getI64Type(), handle);
  // Keep the short comparisons recognized by SpecializeWaits.
  if (!clocked && !project && targets.size() > 8) {
    Block *invalid = addBlock();
    SmallVector<APInt> cases;
    SmallVector<Block *> destinations(targets.size(), valid);
    SmallVector<ValueRange> operands;
    for (auto [index, target] : llvm::enumerate(targets)) {
      cases.emplace_back(64, target.first);
      operands.push_back(arguments(index));
    }
    cf::SwitchOp::create(builder, location, scope, invalid, ValueRange{}, cases,
                         destinations, operands);
    setCurrent(invalid);
  } else {
    for (auto [index, target] : llvm::enumerate(targets)) {
      Block *matched = addBlock();
      Block *next = addBlock();
      Value expected =
          arith::ConstantIntOp::create(builder, location, target.first, 64);
      Value equal = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, scope, expected);
      cf::CondBranchOp::create(builder, location, equal, matched, ValueRange{},
                               next, ValueRange{});
      setCurrent(matched);
      if (project) {
        FailureOr<Value> value = project(index, equal);
        if (failed(value))
          return failure();
        cf::BranchOp::create(builder, location, valid,
                             *value ? ValueRange{*value} : ValueRange{});
      } else {
        cf::BranchOp::create(builder, location, valid, arguments(index));
      }
      setCurrent(next);
    }
  }
  if (failed(emitRuntimeFatal(
          location,
          "virtual interface member access used a null or invalid handle.")))
    return failure();
  setCurrent(valid);
  return success();
}

LogicalResult UnitLowering::bindModport(Operation *access,
                                        ModportAccess &binding) {
  auto member = cast<semantic::SVMemberAccessExpressionOp>(access);
  auto handle = lowerVirtualInterfaceBase(member, /*resetReadWindow=*/true);
  if (failed(handle))
    return failure();
  binding.handle = *handle;
  Location location = getSemanticLocation(access);
  Block *valid = addBlock();
  // Select addresses together with the null check, before evaluating any
  // operands. Loads and calls remain inside their branches (11.3.5, 25.9).
  VirtualMemberTargets instances;
  SmallVector<SmallVector<Value, 4>> addresses;
  auto collect = [&](semantic::SVMemberAccessExpressionOp item) {
    auto children = getChildren(item);
    if (children.empty() ||
        !isa<semantic::SVEmptyArgumentExpressionOp>(children.front()))
      return WalkResult::advance();
    auto lookup = lookupVirtualInterfaceReadTargets(item);
    if (failed(lookup))
      return WalkResult::interrupt();
    auto [targets, type] = *lookup;
    if (!targets || targets->empty())
      return WalkResult::advance();
    VirtualMemberTargets ordered = *targets;
    llvm::sort(ordered);
    if (instances.empty()) {
      instances = ordered;
      addresses.resize(instances.size());
    }
    if (ordered.size() != instances.size())
      return WalkResult::interrupt();
    for (auto [i, target] : llvm::enumerate(ordered)) {
      if (instances[i].first != target.first)
        return WalkResult::interrupt();
      addresses[i].push_back(
          getVirtualInterfaceHandle(target.second, type, location));
    }
    binding.items[item] = valid->addArgument(type, location);
    return WalkResult::advance();
  };
  if (getChildren(access).back()->walk(collect).wasInterrupted())
    return emitError(location)
           << "modport items do not belong to the same interface";
  if (!instances.empty())
    return dispatchInterface(
        *handle, valid, instances,
        [&](unsigned i) { return ValueRange(addresses[i]); }, location);
  // A constant expression has no addresses but still uses the handle.
  Value null = sim::SimVirtualInterfaceNullOp::create(builder, location,
                                                      handle->getType());
  Value missing = sim::SimVirtualInterfaceEqualOp::create(
      builder, location, builder.getI1Type(), *handle, null);
  Block *invalid = addBlock();
  cf::CondBranchOp::create(builder, location, missing, invalid, ValueRange{},
                           valid, ValueRange{});
  setCurrent(invalid);
  if (failed(emitRuntimeFatal(
          location,
          "virtual interface member access used a null or invalid handle.")))
    return failure();
  setCurrent(valid);
  return success();
}

FailureOr<Value> UnitLowering::lowerVirtualInterfaceBase(
    semantic::SVMemberAccessExpressionOp op, bool resetReadWindow) {
  Operation *receiver = getChildren(op).front();
  if (modport && isa<semantic::SVEmptyArgumentExpressionOp>(receiver))
    return modport->handle;
  llvm::SaveAndRestore ownWindow(
      selectionRecordsReadWindow,
      resetReadWindow ? false : selectionRecordsReadWindow);
  return lowerExpression(receiver);
}

FailureOr<Value> UnitLowering::lowerVirtualInterfaceReceiver(
    semantic::SVMemberAccessExpressionOp op) {
  FailureOr<Value> receiver = lowerVirtualInterfaceBase(op);
  if (failed(receiver))
    return failure();
  return lowerVirtualInterfaceReceiverMembers(op, *receiver,
                                              getSemanticLocation(op));
}

FailureOr<std::pair<const UnitLowering::VirtualMemberTargets *, Type>>
UnitLowering::lookupVirtualInterfaceReadTargets(
    semantic::SVMemberAccessExpressionOp op) {
  // A clocking variable changes when its sampler publishes a new sample (IEEE
  // 1800-2023 14.13), and a clocking-block event is lowered to the selected
  // clock.
  std::pair<const VirtualMemberTargets *, Type> none{nullptr, Type{}};
  SmallVector<Operation *> children = getChildren(op);
  if (children.empty() || op->hasAttr("virtual_interface_clocking_block_event"))
    return none;
  // Any other receiver may name what has no value and no simulation type, such
  // as the coverpoint of g.cp.get_coverage().
  auto receiverType =
      children.front()->getAttrOfType<TypeAttr>("semantic_type");
  if (!receiverType ||
      !isa<semantic::VirtualInterfaceType>(receiverType.getValue()))
    return none;
  bool clocking = op->hasAttr("virtual_interface_clocking");
  auto block =
      op->getAttrOfType<StringAttr>("virtual_interface_clocking_block");
  FailureOr<Type> receiver = queryNormalizedSemanticType(children.front());
  auto interfaceType = succeeded(receiver)
                           ? dyn_cast<sim::VirtualInterfaceType>(*receiver)
                           : sim::VirtualInterfaceType{};
  StringAttr member = op->getAttrOfType<StringAttr>("member_name");
  FailureOr<Type> elementType = queryNormalizedSemanticType(op);
  if (!interfaceType || !member || failed(elementType) ||
      isa<sim::VirtualInterfaceType>(*elementType) || (clocking && !block))
    return none;
  if (auto members =
          sim::get<sim::metadata::VirtualInterfaceReceiverMembers>(op)) {
    for (auto projection :
         members.getAsRange<sim::VirtualInterfaceMemberAttr>()) {
      FailureOr<Type> selected = normalizeSemanticType(
          semantic::VirtualInterfaceType::get(builder.getContext(),
                                              projection.getInterface(),
                                              builder.getStringAttr("")),
          getSemanticLocation(op), function);
      if (failed(selected) || !isa<sim::VirtualInterfaceType>(*selected))
        return failure();
      interfaceType = cast<sim::VirtualInterfaceType>(*selected);
    }
  }
  ensureVirtualInterfaceInventory();
  std::string name =
      clocking ? getClockingSampleMember(block.getValue(), member.getValue())
               : member.getValue().str();
  std::string key =
      (Twine(interfaceType.getInterfaceName().getValue()) + "\n" + name).str();
  if (auto found = virtualInterfaceStorageMembers.find(key);
      found != virtualInterfaceStorageMembers.end())
    return std::pair<const VirtualMemberTargets *, Type>(
        &found->second, sim::RefType::get(function.getContext(), *elementType));
  if (auto found = virtualInterfaceNetMembers.find(key);
      found != virtualInterfaceNetMembers.end())
    return std::pair<const VirtualMemberTargets *, Type>(
        &found->second, sim::NetType::get(function.getContext(), *elementType));
  return none;
}

FailureOr<SmallVector<Value>> UnitLowering::getVirtualInterfaceReadTargets(
    semantic::SVMemberAccessExpressionOp op) {
  auto lookup = lookupVirtualInterfaceReadTargets(op);
  if (failed(lookup))
    return failure();
  SmallVector<Value> handles;
  auto [targets, handleType] = *lookup;
  if (!targets)
    return handles;
  for (auto [scopeID, descriptorID] : *targets) {
    (void)scopeID;
    Type actualHandleType = handleType;
    if (isa<sim::RefType>(handleType))
      if (Type storageType = virtualInterfaceStorageTypes.lookup(descriptorID))
        actualHandleType =
            sim::RefType::get(function.getContext(), storageType);
    handles.push_back(getVirtualInterfaceHandle(descriptorID, actualHandleType,
                                                getSemanticLocation(op)));
  }
  return handles;
}

std::optional<UnitLowering::InterfaceObject>
UnitLowering::matchVirtualInterfaceObject(Operation *op) {
  InterfaceObject path;
  while (isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                         semantic::SVMemberAccessExpressionOp>(op)) {
    auto children = getChildren(op);
    if (children.empty())
      break;
    if (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(op)) {
      if (member->hasAttr("virtual_interface_clocking"))
        break;
      auto lookup = lookupVirtualInterfaceReadTargets(member);
      if (failed(lookup))
        return std::nullopt;
      if (auto targets = lookup->first) {
        auto ref = dyn_cast<sim::RefType>(lookup->second);
        if (!ref || !llvm::any_of(*targets, [&](auto &target) {
              Type type = virtualInterfaceStorageTypes.lookup(target.second);
              return type && type != ref.getElementType();
            }))
          break;
        path.base = member;
        std::reverse(path.steps.begin(), path.steps.end());
        return path;
      }
    }
    path.steps.push_back(op);
    op = children.front();
  }
  return std::nullopt;
}

sim::SimClassFieldDeclOp UnitLowering::resolveConcreteClassField(
    FlatSymbolRefAttr concreteClass, FlatSymbolRefAttr prototypeClass,
    FlatSymbolRefAttr prototypeField) {
  auto protoFieldDecl = lookupNearestSymbolFrom<sim::SimClassFieldDeclOp>(
      function, prototypeField);
  if (!protoFieldDecl)
    return {};
  FlatSymbolRefAttr protoOwner = protoFieldDecl.getOwnerAttr();
  unsigned hops = 0;
  FlatSymbolRefAttr current = prototypeClass;
  while (current && current != protoOwner && hops < 64) {
    auto decl =
        lookupNearestSymbolFrom<sim::SimClassDeclOp>(function, current);
    if (!decl || !decl.getBaseAttr())
      return {};
    current = decl.getBaseAttr();
    ++hops;
  }
  if (current != protoOwner)
    return {};
  FlatSymbolRefAttr concreteOwner = concreteClass;
  for (unsigned step = 0; step != hops; ++step) {
    auto decl =
        lookupNearestSymbolFrom<sim::SimClassDeclOp>(function, concreteOwner);
    if (!decl || !decl.getBaseAttr())
      return {};
    concreteOwner = decl.getBaseAttr();
  }
  auto found = snapshot.classFieldsByOrdinal.find(
      {concreteOwner.getAttr(), protoFieldDecl.getOrdinal()});
  if (found == snapshot.classFieldsByOrdinal.end())
    return {};
  sim::SimClassFieldDeclOp concreteField = found->second;
  if (concreteField.getDebugName() != protoFieldDecl.getDebugName())
    return {};
  return concreteField;
}

std::optional<uint64_t> UnitLowering::resolveConcreteStaticClassStorage(
    uint64_t scopeID, FlatSymbolRefAttr concreteClass,
    FlatSymbolRefAttr prototypeClass, Operation *memberOp) {
  StringAttr memberName = memberOp->getAttrOfType<StringAttr>("member_name");
  StringAttr refPath = memberOp->getAttrOfType<StringAttr>("referenced_path");
  if (!memberName || !refPath)
    return std::nullopt;
  // Find which class along the prototype hierarchy declares this static field.
  unsigned hops = 0;
  FlatSymbolRefAttr protoOwner = prototypeClass;
  sim::SimClassFieldDeclOp prototypeField;
  while (protoOwner && hops < 64) {
    for (sim::SimClassFieldDeclOp field : snapshot.fields) {
      if (field.getOwnerAttr() == protoOwner && field.getIsStatic() &&
          field.getDebugName() == memberName.getValue()) {
        prototypeField = field;
        break;
      }
    }
    if (prototypeField)
      break;
    auto decl =
        lookupNearestSymbolFrom<sim::SimClassDeclOp>(function, protoOwner);
    if (!decl || !decl.getBaseAttr())
      break;
    protoOwner = decl.getBaseAttr();
    ++hops;
  }
  if (!prototypeField)
    return std::nullopt;
  FlatSymbolRefAttr concreteOwner = concreteClass;
  for (unsigned step = 0; step != hops; ++step) {
    auto decl =
        lookupNearestSymbolFrom<sim::SimClassDeclOp>(function, concreteOwner);
    if (!decl || !decl.getBaseAttr())
      return std::nullopt;
    concreteOwner = decl.getBaseAttr();
  }
  // A parameterized class has the same debug name in every specialization.
  // Use the elaborated field's storage binding when one is available.
  auto field = snapshot.classFieldsByOrdinal.find(
      {concreteOwner.getAttr(), prototypeField.getOrdinal()});
  if (field != snapshot.classFieldsByOrdinal.end()) {
    sim::SimClassFieldDeclOp concrete = field->second;
    auto binding = snapshot.staticFieldStorages.find(concrete.getSymNameAttr());
    if (binding != snapshot.staticFieldStorages.end() &&
        concrete.getDebugName() == memberName.getValue())
      return binding->second;
  }
  // A base class declared outside the interface shares one static storage.
  if (concreteOwner == protoOwner) {
    auto storage = snapshot.storagesByHierarchy.find(refPath);
    if (storage != snapshot.storagesByHierarchy.end())
      return storage->second;
    return std::nullopt;
  }
  StringAttr scopeHierarchy = snapshot.scopeHierarchies.lookup(scopeID);
  auto ownerDecl =
      lookupNearestSymbolFrom<sim::SimClassDeclOp>(function, concreteOwner);
  std::optional<StringRef> ownerName =
      ownerDecl ? ownerDecl.getDebugName() : std::nullopt;
  if (!scopeHierarchy || !ownerName)
    return std::nullopt;
  std::string candidate = (Twine(scopeHierarchy.getValue()) + "." + *ownerName +
                           "::" + memberName.getValue())
                              .str();
  auto storage = snapshot.storagesByHierarchy.find(
      StringAttr::get(function.getContext(), candidate));
  if (storage != snapshot.storagesByHierarchy.end())
    return storage->second;
  // Support classes nested inside generate blocks of an interface by matching
  // the suffix after the owner class name within the selected scope.
  StringRef prefix = scopeHierarchy.getValue();
  std::string suffix =
      ("." + ownerName->str() + "::" + memberName.getValue().str());
  for (const auto &entry : snapshot.storagesByHierarchy) {
    StringRef hierarchy = entry.first.getValue();
    if (hierarchy.starts_with(prefix) && hierarchy.ends_with(suffix))
      return entry.second;
  }
  return std::nullopt;
}

FailureOr<Value> UnitLowering::projectInterfaceObject(
    const InterfaceObject &path, Type resultType, bool write,
    function_ref<FailureOr<Value>(Value)> use) {
  auto base = path.base;
  Location location = getSemanticLocation(base);
  auto type = getNormalizedSemanticType(base);
  FailureOr<Value> receiver =
      lowerVirtualInterfaceBase(base, /*resetReadWindow=*/true);
  if (failed(type) || failed(receiver))
    return failure();
  // Static members have ordinary storage, even when the receiver classes
  // differ. Join the references before the use so an inherited property
  // shared by all instances has a single update (8.9, 8.13, 25.9).
  bool joinStatic =
      !path.steps.empty() &&
      sim::has<sim::metadata::StaticClassProperty>(path.steps.back());
  Type projectedType = resultType;
  if (joinStatic) {
    auto property = getNormalizedSemanticType(path.steps.back());
    if (failed(property))
      return failure();
    // A class handle or a container of them may itself be instance-specific.
    joinStatic = sim::getPackedWidth(*property) || isa<FloatType>(*property);
    if (joinStatic)
      projectedType = sim::RefType::get(function.getContext(), *property);
  }
  auto selectedField = lowerVirtualInterfaceMember(
      base, *receiver, *type, write && path.steps.empty(), projectedType,
      [&](uint64_t scope, Value current, Value) -> FailureOr<Value> {
        for (Operation *step : path.steps) {
          if (isa<semantic::SVElementSelectExpressionOp>(step)) {
            auto element = lowerSelection(step, false, current);
            if (failed(element))
              return failure();
            current = *element;
            continue;
          }
          Type actual = getReferenceElementType(current);
          if (!actual)
            actual = current.getType();
          auto handle = dyn_cast<sim::ClassHandleType>(actual);
          auto field = sim::get<sim::metadata::ClassField>(step);
          bool isStatic = sim::has<sim::metadata::StaticClassProperty>(step);
          if (field || isStatic) {
            auto prototype =
                queryNormalizedSemanticType(getChildren(step).front());
            if (!handle || failed(prototype) ||
                !isa<sim::ClassHandleType>(*prototype))
              return failure();
            auto concrete = FlatSymbolRefAttr::get(
                handle.getClassName().getLeafReference());
            auto proto =
                FlatSymbolRefAttr::get(cast<sim::ClassHandleType>(*prototype)
                                           .getClassName()
                                           .getLeafReference());
            if (isStatic) {
              auto id = resolveConcreteStaticClassStorage(scope, concrete,
                                                          proto, step);
              if (!id)
                return emitError(location)
                           << "static class property declared in an interface "
                              "is unavailable through this virtual interface",
                       failure();
              auto ref = sim::RefType::get(function.getContext(),
                                           snapshot.storageTypes.lookup(*id));
              // Reuse the ordinary capture when this is the very property
              // named in the source, including a shared inherited field.
              auto path = step->getAttrOfType<StringAttr>("referenced_path");
              Value storage;
              auto bound = snapshot.storagesByHierarchy.find(path);
              if (bound != snapshot.storagesByHierarchy.end() &&
                  bound->second == *id)
                storage = values.lookup(path.getValue());
              if (!storage || storage.getType() != ref)
                storage = getVirtualInterfaceHandle(*id, ref, location);
              current = storage;
              continue;
            }
            auto decl = resolveConcreteClassField(concrete, proto, field);
            if (!decl)
              return emitError(location)
                         << "class property declared in an interface is "
                            "unavailable through this virtual interface",
                     failure();
            if (getReferenceElementType(current)) {
              auto object = loadReference(current, location);
              if (failed(object))
                return failure();
              current = *object;
            }
            auto ref = sim::ManagedRefType::get(
                function.getContext(), decl.getType(), handle.getClassName());
            current = sim::SimClassFieldRefOp::create(
                builder, location, ref, current, decl.getSymNameAttr());
            continue;
          }
          auto ordinal = step->getAttrOfType<IntegerAttr>("field_ordinal");
          if (!ordinal || ordinal.getValue().getActiveBits() > 32)
            return failure();
          unsigned index = ordinal.getValue().getZExtValue();
          Type member = sim::getAggregateElementType(actual, index);
          if (!member)
            return failure();
          if (getReferenceElementType(current)) {
            auto loaded = loadReference(current, location);
            if (failed(loaded))
              return failure();
            current = *loaded;
          }
          current = readMember(current, index, member, location);
        }
        return joinStatic ? FailureOr<Value>(current) : use(current);
      });
  if (failed(selectedField) || !joinStatic)
    return selectedField;
  return use(*selectedField);
}

bool UnitLowering::hasVirtualInterfaceInstance(
    sim::VirtualInterfaceType handle) {
  ensureVirtualInterfaceInventory();
  return virtualInterfaceInstanceTypes.contains(
      handle.getInterfaceName().getValue());
}

FailureOr<Value>
UnitLowering::emitNullVirtualInterfaceAccess(Type type, Location location) {
  if (failed(emitRuntimeFatal(
          location,
          "virtual interface member access used a null or invalid handle.")))
    return failure();
  Block *unreachable = addBlock();
  setCurrent(unreachable);
  if (!type)
    return Value{};
  return unreachable->addArgument(type, location);
}

bool UnitLowering::selectsAmongVirtualInterfaceTargets(Operation *expression) {
  WalkResult result =
      expression->walk([&](semantic::SVMemberAccessExpressionOp member) {
        auto lookup = lookupVirtualInterfaceReadTargets(member);
        return failed(lookup) || (lookup->first && lookup->first->size() > 1)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      });
  return result.wasInterrupted();
}

/// Whether `operation` is `selection` or what it selects from.
static bool isSelectionBase(Operation *operation, Operation *selection) {
  for (Operation *node = selection; node;) {
    if (node == operation)
      return true;
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(node))
      return false;
    SmallVector<Operation *> children = getChildren(node);
    // An event observes the port expression in the selected instance.
    node = children.empty()        ? nullptr
           : isModportAccess(node) ? children.back()
                                   : children.front();
  }
  return false;
}

bool UnitLowering::isReferenceActualBase(Operation *operation) const {
  return isSelectionBase(operation, referenceActual);
}

FailureOr<Value> UnitLowering::lowerVirtualInterfaceMember(
    semantic::SVMemberAccessExpressionOp op, Value interface, Type elementType,
    bool lvalue, Type projectedType, InterfaceProjection project) {
  ensureVirtualInterfaceInventory();
  Location location = getSemanticLocation(op);
  auto interfaceType = dyn_cast<sim::VirtualInterfaceType>(interface.getType());
  StringAttr member = op->getAttrOfType<StringAttr>("member_name");
  if (!interfaceType || !member) {
    emitError(location) << "virtual interface member has no static identity";
    return failure();
  }
  FailureOr<Value> projected =
      lowerVirtualInterfaceReceiverMembers(op, interface, location);
  if (failed(projected))
    return failure();
  interface = *projected;
  interfaceType = cast<sim::VirtualInterfaceType>(interface.getType());
  StringAttr selectedMember = member;
  if (op->hasAttr("virtual_interface_clocking"))
    if (auto source = op->getAttrOfType<StringAttr>(
            lvalue && op->hasAttr("virtual_interface_clocking_output_member")
                ? "virtual_interface_clocking_output_member"
                : "virtual_interface_clocking_signal_member"))
      selectedMember = source;
  if (auto required =
          op->getAttrOfType<StringAttr>("virtual_interface_modport")) {
    StringRef selected = interfaceType.getModport().getValue();
    if (selected.empty() || selected != required.getValue()) {
      emitError(location) << "virtual interface member requires modport '"
                          << required.getValue() << "' but the handle selects '"
                          << selected << "'";
      return failure();
    }
  }
  if (auto direction = op->getAttrOfType<semantic::SVArgumentDirectionAttr>(
          "virtual_interface_access_direction")) {
    if (lvalue && direction.getValue() == semantic::SVArgumentDirection::In &&
        !isSelectionBase(op, watchedSelection)) {
      emitError(location) << "cannot write an input virtual-interface member";
      return failure();
    }
    if (!lvalue && op->hasAttr("virtual_interface_clocking") &&
        direction.getValue() == semantic::SVArgumentDirection::Out) {
      emitError(location) << "cannot read an output clocking variable";
      return failure();
    }
  }
  bool clockedRead = !lvalue && op->hasAttr("virtual_interface_clocking");
  bool compositeClockedRead =
      clockedRead &&
      op->hasAttr("virtual_interface_clocking_source_expression");
  bool clockedReadIff =
      clockedRead && op->hasAttr("virtual_interface_clock_event_has_iff");
  if (auto selectedInterface = dyn_cast<sim::VirtualInterfaceType>(elementType))
    // The receiver selections of a member that is an instance end with it.
    return interfaceType == selectedInterface &&
                   sim::has<sim::metadata::VirtualInterfaceReceiverMembers>(op)
               ? FailureOr<Value>(interface)
               : lowerVirtualInterfaceInstanceMember(
                     interface, selectedInterface, selectedMember, location);
  std::string key = (Twine(interfaceType.getInterfaceName().getValue()) + "\n" +
                     selectedMember.getValue())
                        .str();
  // IEEE 1800-2023 25.9: without an elaborated instance the handle can only
  // be null, so every access reaches the runtime null-handle error.
  VirtualMemberTargets noTargets;
  VirtualMemberTargets *targets = nullptr;
  Type selectedType;
  bool isNet = false;
  if (!compositeClockedRead) {
    if (auto found = virtualInterfaceStorageMembers.find(key);
        found != virtualInterfaceStorageMembers.end()) {
      targets = &found->second;
      selectedType = sim::RefType::get(function.getContext(), elementType);
    } else if (auto found = virtualInterfaceNetMembers.find(key);
               found != virtualInterfaceNetMembers.end()) {
      if (lvalue && op->hasAttr("virtual_interface_clocking")) {
        auto block =
            op->getAttrOfType<StringAttr>("virtual_interface_clocking_block");
        if (!block) {
          emitError(location)
              << "virtual clocking output has no stable identity";
          return failure();
        }
        std::string driverKey =
            (Twine(key) + "\n" + block.getValue() + "." + member.getValue())
                .str();
        auto drivers = virtualInterfaceDriverMembers.find(driverKey);
        if (drivers == virtualInterfaceDriverMembers.end()) {
          emitError(location)
              << "virtual clocking output net has no procedural driver";
          return failure();
        }
        targets = &drivers->second;
        selectedType = sim::DriverType::get(function.getContext(), elementType);
      } else {
        targets = &found->second;
        selectedType = sim::NetType::get(function.getContext(), elementType);
        isNet = true;
      }
    }
    if (!targets && hasVirtualInterfaceInstance(interfaceType))
      return emitError(location)
                 << "virtual interface member '" << selectedMember.getValue()
                 << "' has no elaborated descriptor",
             failure();
    if (!targets) {
      targets = &noTargets;
      selectedType = sim::RefType::get(function.getContext(), elementType);
    }
    llvm::sort(*targets);
  }
  SmallVector<Operation *> clockingChildren;
  if (clockedRead) {
    auto eventEdge = op->getAttrOfType<semantic::EdgeKindAttr>(
        "virtual_interface_clock_event_edge");
    if (!eventEdge) {
      emitError(location)
          << "clocking variable has no supported static clock event";
      return failure();
    }
    clockingChildren = getChildren(op);
    size_t expectedChildren = 1 + static_cast<size_t>(compositeClockedRead) +
                              (clockedReadIff ? 2 : 0);
    if (clockingChildren.size() != expectedChildren) {
      emitError(location)
          << "virtual clocking input has no frozen receiver, clock, and iff "
             "expressions";
      return failure();
    }
    bool oneStep = op->hasAttr("virtual_interface_clock_input_skew_one_step");
    bool edgeOnly = op->hasAttr("virtual_interface_clock_input_skew_edge_only");
    if (!oneStep && !edgeOnly) {
      auto delay = op->getAttrOfType<StringAttr>(
          "virtual_interface_clock_input_skew_delay");
      if (!delay)
        return emitError(location)
                   << "virtual clocking input has no frozen skew",
               failure();
    }
  }

  SmallVector<Value> staticTargets;
  if (targets)
    staticTargets.reserve(targets->size());
  // A member passed by ref is read by the subroutine, as a variable passed
  // by ref is (recordReferenceRead), and is no write of this process. Under
  // `@*`, a write-only call target also enters the implicit event expression
  // (IEEE 1800-2023 9.4.2.2).
  bool passedByReference =
      lvalue && (isReferenceActualBase(op) ||
                 (sensitiveImplicitEventWriteTarget &&
                  observesImplicitEvent()));
  // What the process writes through the handle; which part of the member it
  // writes is known where the select of it is stored (implicit sensitivity).
  bool writesSelection = lvalue && !passedByReference &&
                         isa<sim::RefType>(selectedType) && !clockedRead;
  // Preparation gives a clocking input whose changes are observed a private
  // storage in each instance that mirrors its published sample (IEEE 1800-2023
  // 14.13, 14.15); sensitivity to the input is sensitivity to that storage.
  DenseMap<uint64_t, std::pair<Value, uint64_t>> publications;
  auto recordRead = [&](Value selected) {
    if (!sensitivityExcluded && !infersProceduralSensitivity()) {
      virtualInterfaceReadSensitivity.insert(selected);
      // A select of the member with a static index has recorded the
      // part it reads (recordStaticReadWindow).
      if (!selectionRecordsReadWindow)
        sensitivityReadWindows[selected].push_back({0, UINT64_MAX});
    }
  };
  if (clockedRead) {
    if (auto block =
            op->getAttrOfType<StringAttr>("virtual_interface_clocking_block")) {
      std::string sampleKey =
          (Twine(interfaceType.getInterfaceName().getValue()) + "\n" +
           getClockingSampleMember(block.getValue(), member.getValue()))
              .str();
      if (auto found = virtualInterfaceStorageMembers.find(sampleKey);
          found != virtualInterfaceStorageMembers.end())
        for (auto [scopeID, descriptorID] : found->second) {
          Type sampleType = sim::RefType::get(
              function.getContext(),
              virtualInterfaceStorageTypes.lookup(descriptorID));
          Value publication =
              getVirtualInterfaceHandle(descriptorID, sampleType, location);
          publications[scopeID] = {publication, descriptorID};
          recordRead(publication);
        }
    }
  }
  if (!compositeClockedRead) {
    for (auto [scopeID, descriptorID] : *targets) {
      Type targetType = selectedType;
      if (isa<sim::RefType>(selectedType)) {
        Type actualType = virtualInterfaceStorageTypes.lookup(descriptorID);
        if (project && actualType)
          targetType = sim::RefType::get(function.getContext(), actualType);
        else if (actualType && actualType != elementType)
          return emitError(location)
                     << "cannot access class handle '"
                     << selectedMember.getValue()
                     << "' declared in an interface directly through a virtual "
                        "interface",
                 failure();
      }
      Value selected =
          getVirtualInterfaceHandle(descriptorID, targetType, location);
      staticTargets.push_back(selected);
      if (publications.contains(scopeID))
        continue;
      if (!lvalue || passedByReference) {
        recordRead(selected);
      } else if (!isNet && !writesSelection)
        virtualInterfaceWrittenSensitivity.insert(selected);
    }
  }

  SmallVector<Value> clockedSamples;
  if (clockedRead) {
    auto clockMember =
        op->getAttrOfType<StringAttr>("virtual_interface_clock_member");
    bool oneStep = op->hasAttr("virtual_interface_clock_input_skew_one_step");
    bool edgeOnly = op->hasAttr("virtual_interface_clock_input_skew_edge_only");
    auto eventEdge = op->getAttrOfType<semantic::EdgeKindAttr>(
        "virtual_interface_clock_event_edge");
    auto rawEventEdge = op->getAttrOfType<semantic::EdgeKindAttr>(
        "virtual_interface_clock_raw_event_edge");
    auto skewEdge = op->getAttrOfType<semantic::EdgeKindAttr>(
        "virtual_interface_clock_input_skew_edge");
    bool distinctEdgeSkew =
        skewEdge && isDistinctSkewEdge(skewEdge.getValue(),
                                       rawEventEdge ? rawEventEdge.getValue()
                                                    : eventEdge.getValue());
    // A signal or event of the interface that clocks the block.
    struct ClockMember {
      VirtualMemberTargets *targets = nullptr;
      bool isNet = false;
      bool isEvent = false;
    };
    auto findClock = [&](StringAttr name) -> FailureOr<ClockMember> {
      std::string key = (Twine(interfaceType.getInterfaceName().getValue()) +
                         "\n" + name.getValue())
                            .str();
      ClockMember clock;
      if (auto found = virtualInterfaceStorageMembers.find(key);
          found != virtualInterfaceStorageMembers.end())
        clock = {&found->second, false, false};
      else if (auto found = virtualInterfaceNetMembers.find(key);
               found != virtualInterfaceNetMembers.end())
        clock = {&found->second, true, false};
      else if (auto found = virtualInterfaceEventMembers.find(key);
               found != virtualInterfaceEventMembers.end())
        clock = {&found->second, false, true};
      else if (hasVirtualInterfaceInstance(interfaceType))
        return emitError(location)
                   << "virtual clocking input has no clock descriptor",
               failure();
      else
        clock.targets = &noTargets;
      llvm::sort(*clock.targets);
      return clock;
    };
    // The clock of the instance `scopeID`, and its descriptor.
    auto bindClock =
        [&](const ClockMember &clock,
            uint64_t scopeID) -> FailureOr<std::pair<Value, uint64_t>> {
      auto target = llvm::find_if(*clock.targets, [&](auto candidate) {
        return candidate.first == scopeID;
      });
      if (target == clock.targets->end())
        return emitError(location)
                   << "clocking input source and clock instances do not match",
               failure();
      uint64_t descriptor = target->second;
      if (virtualInterfacePortViews.contains(descriptor))
        return emitError(location)
                   << "a clocking block reached through a virtual interface "
                      "cannot have a clock port that connects to an element "
                      "or member of a variable",
               failure();
      DenseMap<uint64_t, Value> &cache =
          clock.isEvent ? virtualInterfaceEventHandles
          : clock.isNet ? virtualInterfaceNetHandles
                        : virtualInterfaceStorageHandles;
      Value handle = cache.lookup(descriptor);
      if (!handle) {
        MLIRContext *context = function.getContext();
        OpBuilder entryBuilder(context);
        entryBuilder.setInsertionPointToStart(&function.getBody().front());
        Value contextValue = function.getBody().front().getArgument(0);
        IntegerAttr id = entryBuilder.getI64IntegerAttr(descriptor);
        if (clock.isEvent)
          handle = sim::SimContextEventOp::create(entryBuilder, location,
                                                  sim::EventType::get(context),
                                                  contextValue, id);
        else if (clock.isNet)
          handle = sim::SimContextNetOp::create(
              entryBuilder, location,
              sim::NetType::get(context,
                                virtualInterfaceNetTypes.lookup(descriptor)),
              contextValue, id);
        else
          handle = sim::SimContextStorageOp::create(
              entryBuilder, location,
              sim::RefType::get(
                  context, virtualInterfaceStorageTypes.lookup(descriptor)),
              contextValue, id);
        cache[descriptor] = handle;
      }
      return std::pair{handle, descriptor};
    };
    FailureOr<ClockMember> eventClock = findClock(clockMember);
    if (failed(eventClock))
      return failure();
    FailureOr<ClockMember> skewClock = eventClock;
    ClockSelection skewSelection;
    if (auto rawMember =
            op->getAttrOfType<StringAttr>("virtual_interface_clock_raw_member");
        rawMember && distinctEdgeSkew) {
      skewClock = findClock(rawMember);
      if (failed(skewClock))
        return failure();
      skewSelection =
          getClockSelection(op, "virtual_interface_clock_raw_elements",
                            "virtual_interface_clock_raw_bit");
    }
    if (compositeClockedRead)
      targets = eventClock->targets;
    uint64_t skewTicks = 0;
    auto delay = op->getAttrOfType<StringAttr>(
        "virtual_interface_clock_input_skew_delay");
    if (!oneStep && !edgeOnly && delay && delay.getValue() != "0") {
      FailureOr<uint64_t> designPrecisionFS =
          designTimePrecisionFemtoseconds(location);
      if (failed(designPrecisionFS))
        return failure();
      FailureOr<uint64_t> parsed = parseClockingInputSkew(
          op, "virtual_interface_clock_input_skew_delay",
          "virtual_interface_clock_input_skew_delay_is_real",
          "virtual_interface_clock_time_unit_fs",
          "virtual_interface_clock_time_precision_fs", *designPrecisionFS,
          location);
      if (failed(parsed))
        return failure();
      skewTicks = *parsed;
    }
    for (auto [index, target] : llvm::enumerate(*targets)) {
      FailureOr<std::pair<Value, uint64_t>> clock =
          bindClock(*eventClock, target.first);
      if (failed(clock))
        return failure();
      auto [clockHandle, clockDescriptor] = *clock;
      std::optional<ClockingSkewEdge> skew;
      if (distinctEdgeSkew) {
        FailureOr<std::pair<Value, uint64_t>> signal =
            bindClock(*skewClock, target.first);
        if (failed(signal))
          return failure();
        skew = {signal->first, signal->second,
                static_cast<sim::EdgeKind>(skewEdge.getValue()), skewSelection};
      }
      Value sourceObserver;
      if (compositeClockedRead) {
        FailureOr<Value> bound = bindVirtualClockingObserver(
            clockingChildren[1], op, interface, clockHandle, target.first);
        if (failed(bound))
          return failure();
        sourceObserver = *bound;
      }
      Value primaryObserver;
      Value conditionObserver;
      if (clockedReadIff) {
        size_t expressionOffset = 1 + compositeClockedRead;
        FailureOr<Value> primary =
            bindVirtualClockingObserver(clockingChildren[expressionOffset], op,
                                        interface, clockHandle, target.first);
        FailureOr<Value> condition = bindVirtualClockingObserver(
            clockingChildren[expressionOffset + 1], op, interface, clockHandle,
            target.first);
        if (failed(primary) || failed(condition))
          return failure();
        primaryObserver = *primary;
        conditionObserver = *condition;
      }
      auto [publication, publicationDescriptor] =
          publications.lookup(target.first);
      FailureOr<Value> sample = lowerClockingInputSample(
          compositeClockedRead ? Value{} : staticTargets[index],
          compositeClockedRead ? 0 : target.second, clockHandle,
          clockDescriptor, static_cast<sim::EdgeKind>(eventEdge.getValue()),
          oneStep, skewTicks, location, sourceObserver, primaryObserver,
          conditionObserver, publication, publicationDescriptor,
          /*dynamicSource=*/compositeClockedRead, skew);
      if (failed(sample))
        return failure();
      Value converted = *sample;
      if (converted.getType() != elementType) {
        FailureOr<Value> value =
            convert(converted, elementType, /*sourceSigned=*/false, location,
                    isSignedNode(op));
        if (failed(value))
          return failure();
        converted = *value;
      }
      clockedSamples.push_back(converted);
    }
  }

  Value selected =
      modport && !project ? modport->items.lookup(op) : Value{};
  if (!selected) {
    Block *merge = addBlock();
    Type mergedType =
        project ? projectedType : (clockedRead ? elementType : selectedType);
    if (mergedType)
      selected = merge->addArgument(mergedType, location);
    auto arguments = [&](unsigned index) {
      return ValueRange(clockedRead ? clockedSamples : staticTargets)
          .slice(index, 1);
    };
    auto projected = [&](unsigned index, Value equal) {
      return project((*targets)[index].first, arguments(index).front(), equal);
    };
    InstanceProjection select;
    if (project)
      select = projected;
    if (failed(dispatchInterface(interface, merge, *targets, arguments,
                                 location, clockedRead, select)))
      return failure();
    if (!mergedType)
      return Value{};
  }
  if (clockedRead || project)
    return selected;
  if (lvalue) {
    if (writesSelection && !staticTargets.empty())
      virtualInterfaceWrittenSelections[selected] = staticTargets;
    return selected;
  }
  if (isNet)
    return sim::SimNetReadOp::create(builder, location, elementType, selected)
        .getResult();
  return sim::SimRefLoadOp::create(builder, location, elementType, selected)
      .getResult();
}

std::optional<UnitLowering::StaticReadWindow>
UnitLowering::getStaticReadWindow(Operation *op, bool nets) {
  if (getConstantSpelling(op))
    return std::nullopt;
  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(op)) {
    auto path = op->getAttrOfType<StringAttr>("referenced_path");
    if (!path || coverageInputs.lookup(path.getValue()).formal)
      return std::nullopt;
    Value reference = values.lookup(path.getValue());
    auto argument = dyn_cast_or_null<BlockArgument>(reference);
    if (!argument || argument.getOwner() != &function.getBody().front())
      return std::nullopt;
    // A hierarchical read, including one through a modport, can share the
    // load of the net even when the wait covers only part of it (9.2.2.2.1,
    // 25.5). A clocking input has its own sample (14.13).
    Type type = reference.getType();
    if (!isa<sim::RefType>(type) &&
        !(isa<sim::NetType>(type) &&
          (nets || isa<semantic::SVHierarchicalValueExpressionOp>(op)) &&
          !op->hasAttr(clockingVariableAttrName)))
      return std::nullopt;
    auto width = sim::getProvenanceSpan(type);
    if (width)
      return StaticReadWindow{reference, 0, *width};
    return std::nullopt;
  }
  bool member = isa<semantic::SVMemberAccessExpressionOp>(op);
  bool element = isa<semantic::SVElementSelectExpressionOp>(op);
  if (!member && !element && !isa<semantic::SVRangeSelectExpressionOp>(op))
    return std::nullopt;
  auto children = getChildren(op);
  if (children.size() != (member ? 1u : element ? 2u : 3u))
    return std::nullopt;
  // A member through a virtual interface handle is the member of whichever
  // instance the handle selects (IEEE 1800-2023 25.9), and a select of it
  // names the same part of each; its longest static prefix starts there
  // (11.5.3).
  if (auto receiverType =
          member ? children.front()->getAttrOfType<TypeAttr>("semantic_type")
                 : TypeAttr{};
      receiverType &&
      isa<semantic::VirtualInterfaceType>(receiverType.getValue())) {
    if (infersProceduralSensitivity())
      return std::nullopt;
    auto lookup = lookupVirtualInterfaceReadTargets(
        cast<semantic::SVMemberAccessExpressionOp>(op));
    if (failed(lookup) || !lookup->first ||
        !isa<sim::RefType, sim::NetType>(lookup->second))
      return std::nullopt;
    auto resultType = queryNormalizedSemanticType(op);
    if (failed(resultType))
      return std::nullopt;
    auto width = sim::getElementStorageSpan(*resultType);
    if (!width)
      return std::nullopt;
    return StaticReadWindow{Value{}, 0, *width, op};
  }
  auto base = getStaticReadWindow(children.front(), nets);
  if (!base)
    return std::nullopt;
  // A net member access also checks the current tag (11.9). Keep the
  // enclosing union in the wait even if the payload bits do not change.
  if (member && base->reference &&
      isa<sim::NetType>(base->reference.getType())) {
    auto source = queryNormalizedSemanticType(children.front());
    if (failed(source) || isTaggedUnionType(*source))
      return std::nullopt;
  }
  // A dynamic suffix leaves its base as the longest static prefix. The
  // ordinary recursive lowering records that base and the index reads.
  auto kind = function.getEntryKind();
  auto selected =
      kind == sim::EntryKind::AlwaysComb || kind == sim::EntryKind::AlwaysLatch
          ? getStaticPrefixWindow(op, &base->toBits)
          : getStaticSelectWindow(op, getConstantIndex, &base->toBits);
  if (!selected || selected->first > base->width ||
      selected->second > base->width - selected->first)
    return std::nullopt;
  return StaticReadWindow{base->reference, base->offset + selected->first,
                          selected->second, base->virtualMember, base->toBits};
}

uint64_t UnitLowering::getWatchedElementWidth(Type array) {
  Type element = sim::getContainerElement(array);
  std::optional<unsigned> width =
      element ? sim::getPackedWidth(element) : std::nullopt;
  if (!width ||
      (sim::containsFourStateLeaf(element) && hasTwoStateBits(element)))
    return 0;
  if (auto assoc = dyn_cast<sim::AssocArrayType>(array)) {
    std::optional<unsigned> key = sim::getPackedWidth(assoc.getKeyType());
    if (!key || *key > 64)
      return 0;
  }
  return *width;
}

bool UnitLowering::recordContainerElement(Operation *op) {
  if (!observedWrites || sensitivityExcluded || sampleAssertionValues ||
      sampleAssertionDefaults || !infersProceduralSensitivity())
    return false;
  // Find the select of the outermost array, and check that each select around
  // it has a known value (11.5.3).
  Operation *select = nullptr;
  Type array;
  bool runtimeIndex = false;
  for (Operation *part = op; isa<semantic::SVMemberAccessExpressionOp,
                                 semantic::SVElementSelectExpressionOp,
                                 semantic::SVRangeSelectExpressionOp>(part);
       part = getChildren(part).front()) {
    SmallVector<Operation *> children = getChildren(part);
    auto type = children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || isa<semantic::VoidType, semantic::ClassHandleType,
                     semantic::VirtualInterfaceType>(type.getValue()))
      return false;
    for (Operation *index : llvm::drop_begin(children)) {
      bool called = !getConstantSpelling(index) && getPrefixIndex(index);
      if (!called && !isConstantString(index))
        return false;
      runtimeIndex |= called;
    }
    if (isa<semantic::QueueType, semantic::DynArrayType,
            semantic::AssocArrayType>(type.getValue())) {
      if (!isa<semantic::SVElementSelectExpressionOp>(part))
        return false;
      FailureOr<Type> source = queryNormalizedSemanticType(children.front());
      if (failed(source))
        return false;
      select = part;
      array = *source;
    }
  }
  if (!select)
    return false;
  SmallVector<Operation *> children = getChildren(select);
  std::optional<StaticReadWindow> base =
      getStaticReadWindow(children.front(), /*nets=*/false);
  if (!base || !isa_and_nonnull<sim::RefType>(
                   base->reference ? base->reference.getType() : Type()))
    return false;
  ContainerElement element{base->reference, op};
  element.offset = base->offset;
  // The bits that the other selects name in a packed element.
  uint64_t low = 0, width = getWatchedElementWidth(array);
  bool toBits = false;
  for (Operation *part = op; part != select && width;
       part = getChildren(part).front()) {
    std::optional<std::pair<uint64_t, uint64_t>> window =
        getStaticPrefixWindow(part, &toBits);
    if (!window) {
      width = 0;
      break;
    }
    low += window->first;
    if (part == op)
      width = window->second;
  }
  std::optional<APInt> key = getPrefixIndex(children[1]);
  bool fits = key && (key->isSignedIntN(64) ||
                      (isa<sim::AssocArrayType>(array) && key->isIntN(64)));
  if (width && fits && !toBits) {
    element.key = static_cast<int64_t>(key->sextOrTrunc(64).getZExtValue());
    element.low = low;
    element.width = width;
  } else if (runtimeIndex) {
    // An evaluator would call the function again.
    return false;
  }
  containerElements.push_back(element);
  return true;
}

bool UnitLowering::recordStaticReadWindow(Operation *op) {
  if (selectionRecordsReadWindow || sensitivityExcluded ||
      sampleAssertionValues || sampleAssertionDefaults)
    return false;
  // A net selected by a run-time call needs a value load as well as its
  // own sensitivity window. Constant net views record their own reads.
  auto kind = function.getEntryKind();
  bool usePrefix =
      kind == sim::EntryKind::AlwaysComb || kind == sim::EntryKind::AlwaysLatch;
  auto window = getStaticReadWindow(
      op, observesImplicitEvent() || (usePrefix && hasRuntimePrefixIndex(op)));
  return window && recordReadWindow(*window);
}

LogicalResult UnitLowering::recordNamedRead(Operation *select, Operation *name,
                                            Value variable) {
  // An index that is not constant ends the longest static prefix (11.5.3).
  for (Operation *part = select;; part = getChildren(part).front()) {
    if (recordContainerElement(part))
      return success();
    if (recordStaticReadWindow(part))
      return success(succeeded(recordPrefixContainers(part)));
    if (part == name)
      break;
  }
  recordSensitivity(variable);
  return recordContainerContentsRead(variable, "reads",
                                     getSemanticLocation(select));
}

FailureOr<bool> UnitLowering::recordPrefixContainers(Operation *op,
                                                     bool lowered) {
  std::optional<StaticReadWindow> window;
  while (!(window = getStaticReadWindow(op, /*nets=*/false)) && isSelect(op))
    op = getChildren(op).front();
  if (!window || !window->reference)
    return false;
  auto type = op->getAttrOfType<TypeAttr>("semantic_type");
  if (lowered && type &&
      isa<semantic::QueueType, semantic::DynArrayType,
          semantic::AssocArrayType>(type.getValue()))
    return true;
  if (failed(recordContainerContentsRead(
          window->reference, "reads", getSemanticLocation(op),
          builder.getDenseI64ArrayAttr({static_cast<int64_t>(window->offset),
                                        static_cast<int64_t>(window->width)}))))
    return failure();
  return true;
}

bool UnitLowering::recordReadWindow(const StaticReadWindow &window) {
  if (window.virtualMember) {
    FailureOr<SmallVector<Value>> targets = getVirtualInterfaceReadTargets(
        cast<semantic::SVMemberAccessExpressionOp>(window.virtualMember));
    if (failed(targets))
      return false;
    for (Value target : *targets) {
      virtualInterfaceReadSensitivity.insert(target);
      sensitivityReadWindows[target].push_back(
          {window.offset, window.width, window.toBits});
    }
    return true;
  }
  llvm::SaveAndRestore recordsWindow(selectionRecordsReadWindow, true);
  recordSensitivity(window.reference);
  auto &reads = observesImplicitEvent() && implicitEventReads
                    ? *implicitEventReads
                    : sensitivityReadWindows;
  reads[window.reference].push_back(
      {window.offset, window.width, window.toBits});
  return true;
}

void UnitLowering::leaveOutElements(Operation *select) {
  SmallVector<Operation *> children = getChildren(select);
  if (children.empty() ||
      !isa<semantic::SVSimpleAssignmentPatternExpressionOp>(children.front()))
    return;
  auto selected = getSelectedElements(select, children.front());
  if (!selected)
    return;
  auto [first, count] = *selected;
  for (auto [ordinal, element] : llvm::enumerate(getChildren(children.front())))
    if (ordinal < first || ordinal >= first + count)
      leftOutElements.insert(getPatternOperand(element));
}

/// Read the pieces in expression order. Replication repeats a value, never
/// the evaluation that produced it (11.4.12.1).
FailureOr<Value> UnitLowering::readBitPieces(Operation *op) {
  Operation *aggregate = getSelectedAggregate(op);
  if (aggregate == op || sampleAssertionValues || sampleAssertionDefaults ||
      clockedHistoryRead ||
      (!aggregate && (!infersProceduralSensitivity() ||
                      isa<semantic::SVMemberAccessExpressionOp>(op))))
    return Value{};
  auto pieces = mapExpressionBits(op);
  if ((!aggregate && pieces.size() <= 1) || !resolvesBits(pieces, op))
    return Value{};
  auto type = getNormalizedSemanticType(op);
  if (failed(type))
    return failure();
  // The value of an unpacked select is no vector of bits.
  if (!sim::getPackedWidth(*type))
    return Value{};
  Location location = getSemanticLocation(op);
  llvm::SmallDenseMap<Operation *, SensitivityReads, 4> windows;
  for (const BitPiece &piece : pieces) {
    if (!piece.operand)
      continue;
    auto &reads = windows[piece.operand];
    SensitivityRead window{piece.low, piece.width, piece.toBits};
    if (piece.width && !llvm::is_contained(reads, window))
      reads.push_back(window);
  }
  llvm::SmallDenseMap<Operation *, Value, 4> evaluated;
  SmallVector<Value> inputs;
  auto integer = dyn_cast<IntegerType>(sim::getPackedScalarType(*type));
  Value combined;
  auto place = [&](Value bits, uint64_t low) {
    if (low) {
      auto amount = arith::ConstantIntOp::create(builder, location, low,
                                                 integer.getWidth());
      bits = arith::ShLIOp::create(builder, location, bits, amount);
    }
    combined =
        combined
            ? Value(arith::OrIOp::create(builder, location, combined, bits))
            : bits;
  };
  for (const BitPiece &piece : pieces) {
    if (!piece.operand) {
      if (integer)
        continue;
      Type missing = piece.toBits ? Type(builder.getIntegerType(piece.width))
                                  : bitType(*type, piece.width);
      inputs.push_back(createDefaultValue(builder, location, missing));
      continue;
    }
    auto [it, inserted] = evaluated.try_emplace(piece.operand);
    if (inserted) {
      auto input =
          readOperand(piece.operand, windows.find(piece.operand)->second);
      if (failed(input))
        return failure();
      it->second = *input;
    }
    if (!piece.width)
      continue;
    auto scalar = toPackedScalar(it->second, location);
    if (failed(scalar))
      return failure();
    it->second = *scalar;
    if (piece.count > 1) {
      Value part =
          extractScalarBits(it->second, piece.low, piece.width, location);
      auto bits = piece.toBits
                      ? convert(part, builder.getIntegerType(piece.width),
                                false, location)
                      : FailureOr<Value>(part);
      auto logic = succeeded(bits) ? toLogic(*bits, location)
                                   : FailureOr<Value>(failure());
      if (failed(logic))
        return failure();
      unsigned width = piece.width * piece.count;
      auto copies =
          convert(sim::SimLogicReplicateOp::create(
                      builder, location,
                      sim::LogicType::get(function.getContext(), width), *logic,
                      builder.getI64IntegerAttr(piece.count)),
                  bitType(*type, width), false, location);
      if (failed(copies))
        return failure();
      if (!integer) {
        inputs.push_back(*copies);
        continue;
      }
      auto placed = convert(*copies, integer, false, location);
      if (failed(placed))
        return failure();
      place(*placed, piece.resultLow);
      continue;
    }
    // Place two-state pieces directly in the result. A shift that
    // discards the high bits already masks that end of the piece.
    if (integer) {
      auto source = it->second;
      auto sourceWidth = *sim::getPackedWidth(source.getType());
      if (isa<IntegerType>(source.getType()) &&
          (piece.low + piece.width == sourceWidth ||
           piece.resultLow + piece.width == integer.getWidth())) {
        if (piece.low) {
          auto amount = arith::ConstantIntOp::create(builder, location,
                                                     piece.low, sourceWidth);
          source = arith::ShRUIOp::create(builder, location, source, amount);
        }
      } else {
        source = extractScalarBits(source, piece.low, piece.width, location);
      }
      auto part = convert(source, integer, false, location);
      if (failed(part))
        return failure();
      place(*part, piece.resultLow);
      continue;
    }
    Value part =
        extractScalarBits(it->second, piece.low, piece.width, location);
    if (piece.toBits) {
      auto bits =
          convert(part, builder.getIntegerType(piece.width), false, location);
      if (failed(bits))
        return failure();
      part = *bits;
    }
    inputs.push_back(part);
  }
  if (integer)
    return combined
               ? convert(combined, *type, false, location)
               : FailureOr<Value>(createDefaultValue(builder, location, *type));
  return joinBits(inputs, *type, location);
}

/// Record a window of the bits that `op` reads. Sets `netViews` if it is a
/// net, for which the sensitivity holds a view of these bits instead.
bool UnitLowering::recordOperandWindow(Operation *op,
                                       const StaticReadWindow &window,
                                       bool &netViews) {
  if (window.toBits || !window.reference ||
      !isa<sim::NetType>(window.reference.getType()))
    return recordReadWindow(window);
  Type stored = cast<sim::NetType>(window.reference.getType()).getElementType();
  SmallVector<sim::StorageView> views;
  if (!sim::planStorageViews(stored, window.offset, window.width, UINT_MAX,
                             views))
    return false;
  netViews = true;
  for (const auto &view : views) {
    Value selected = sim::createStorageView(builder, getSemanticLocation(op),
                                            window.reference, view);
    recordNetViewSensitivity(selected, window.reference);
  }
  return true;
}

FailureOr<Value> UnitLowering::readOperand(Operation *op,
                                           ArrayRef<SensitivityRead> reads) {
  if (reads.empty()) {
    llvm::SaveAndRestore excluded(sensitivityExcluded, true);
    return lowerExpression(op);
  }
  auto base = getStaticReadWindow(op, /*nets=*/true);
  // @* waits for the identifier of each contributing operand, unless the
  // operand converts on read (7.3.1, 9.4.2.2).
  if (!base || sensitivityExcluded || selectionRecordsReadWindow ||
      (observesImplicitEvent() && !base->toBits))
    return lowerExpression(op);
  if (reads.size() == 1 && reads.front().width == base->width &&
      !reads.front().toBits)
    return lowerExpression(op);
  bool netViews = false;
  for (const SensitivityRead &read : reads) {
    StaticReadWindow window = *base;
    window.offset += read.offset;
    window.width = read.width;
    window.toBits |= read.toBits;
    if (!recordOperandWindow(op, window, netViews))
      return lowerExpression(op);
  }
  llvm::SaveAndRestore excluded(sensitivityExcluded, netViews);
  llvm::SaveAndRestore recordsWindow(selectionRecordsReadWindow, true);
  return lowerExpression(op);
}

/// The element type of a view into a net holding `storage` that selects a
/// `selected` value. A 2-state member of a 4-state packed aggregate occupies
/// four-state bits and converts when read (IEEE 1800-2023 7.2.1), so its view
/// keeps the four-state domain and a read converts the value it loads.
static Type getNetViewElementType(Type storage, Type selected) {
  std::optional<unsigned> width = sim::getPackedWidth(selected);
  if (!width || !sim::getPackedWidth(storage) ||
      !sim::containsFourStateLeaf(storage) ||
      sim::containsFourStateLeaf(selected))
    return selected;
  return sim::LogicType::get(selected.getContext(), *width);
}

FailureOr<Value> UnitLowering::lowerStaticNetRead(Operation *op) {
  // Histories have their own sampling sites. For $sampled, preserve
  // static net views so publication compares just the selected bits
  // (IEEE 1800-2023 9.2.2.2.1, 16.5.1).
  if (clockedHistoryRead || sampleAssertionDefaults ||
      (sampleAssertionValues && !samplingFunctionOperand))
    return Value{};
  // IEEE 1800-2023 9.2.2.2.1, 11.5.3: the longest static prefix of a chain
  // of constant selects is all of it, so a combinational process watches only
  // the part it names. Each view names one field, element or packed window of
  // the one before; a tagged union member also reads the tag, and a slice of
  // an unpacked array has no view of its own.
  SmallVector<Operation *> chain;
  Operation *base = op;
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(base)) {
    SmallVector<Operation *> children = getChildren(base);
    bool member = isa<semantic::SVMemberAccessExpressionOp>(base);
    if (children.size() != (member ? 1u
                            : isa<semantic::SVElementSelectExpressionOp>(base)
                                ? 2u
                                : 3u) ||
        !llvm::all_of(ArrayRef(children).drop_front(), getConstantSpelling))
      return Value{};
    chain.push_back(base);
    base = children.front();
  }
  std::optional<StringRef> path;
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(base))
    path = named.getReferencedPath();
  // The current value of a hierarchical name reads the net itself, with the
  // selected bits as a window of its wait (getStaticReadWindow).
  else if (auto hierarchical =
               dyn_cast<semantic::SVHierarchicalValueExpressionOp>(base);
           hierarchical && sampleAssertionValues &&
           !base->hasAttr("talos.current_sampled_value"))
    path = hierarchical.getReferencedPath();
  if (!path || base->hasAttr(clockingVariableAttrName) || chain.empty() ||
      coverageInputs.lookup(*path).formal)
    return Value{};
  Value net = values.lookup(*path);
  if (!net || !isa<sim::NetType>(net.getType()))
    return Value{};
  FailureOr<Value> view = lowerNetView(
      net, llvm::to_vector(llvm::reverse(chain)), getSemanticLocation(op));
  if (failed(view) || !*view)
    return view;
  Location location = getSemanticLocation(op);
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  if (sampleAssertionValues && base->hasAttr("talos.current_sampled_value"))
    currentValueReferences.insert(net);
  if (!sampleAssertionValues || !isSampledReference(net)) {
    // A raw net view still holds X and Z. Use the same converted wait as
    // for variables when the member selected here reads those as zero.
    bool converted = false;
    if (!sensitivityExcluded && observesImplicitSensitivity() &&
        !sim::containsFourStateLeaf(*resultType) &&
        sim::containsFourStateLeaf(
            cast<sim::NetType>(view->getType()).getElementType()))
      if (auto window = getStaticReadWindow(op, /*nets=*/true))
        converted = window->toBits && recordReadWindow(*window);
    if (!converted)
      recordNetViewSensitivity(*view, net);
  }
  FailureOr<Value> loaded = loadReference(*view, location);
  if (failed(loaded) || (*loaded).getType() == *resultType)
    return loaded;
  return convert(*loaded, *resultType, false, location);
}

LogicalResult
UnitLowering::captureSelectOperands(Operation *op,
                                    SmallVectorImpl<Operation *> &captured) {
  for (Operation *operand : getEffectfulSelectors(op)) {
    if (expressionCaptures.contains(operand))
      continue;
    Value cell = keptValues.lookup(operand);
    // A comparison of the strength alone selects as the last one did
    // (evaluateMonitorArguments).
    Block *selected =
        cell ? branchIfSampled(getSemanticLocation(operand)) : nullptr;
    FailureOr<Value> value = lowerExpression(operand);
    if (failed(value))
      return failure();
    if (cell) {
      keepMonitorValue(operand, *value);
      cf::BranchOp::create(builder, getSemanticLocation(operand), selected);
      setCurrent(selected);
      value = lowerMonitorValue(operand);
    }
    expressionCaptures[operand] = *value;
    captured.push_back(operand);
  }
  return success();
}

FailureOr<Value> UnitLowering::lowerScalarNet(Operation *op, Value value) {
  if (value &&
      (sim::getPackedWidth(value.getType()) != 1u || sampleAssertionValues ||
       clockedHistoryRead || sampleAssertionDefaults))
    return Value{};
  SmallVector<Operation *> chain;
  Operation *base = getSelectChain(op, chain);
  if (value && chain.empty())
    return Value{};
  // The read of the value has recorded what a process is sensitive to.
  // $countdrivers reads no value, only the net.
  llvm::SaveAndRestore recorded(sensitivityExcluded,
                                sensitivityExcluded || value);
  FailureOr<Value> whole = lowerExpression(base, /*lvalue=*/!value);
  if (failed(whole))
    return failure();
  Value view = *whole;
  if (value) {
    auto read = view.getDefiningOp<sim::SimNetReadOp>();
    if (!read)
      return Value{};
    view = read.getNet();
  } else {
    if (!isa<sim::NetType>(view.getType()))
      return Value{};
    recordSensitivity(view);
  }
  Location location = getSemanticLocation(op);
  Value valid;
  for (Operation *select : llvm::reverse(chain)) {
    bool fixed = llvm::all_of(ArrayRef(getChildren(select)).drop_front(),
                              getConstantSpelling);
    FailureOr<Value> selected =
        fixed ? lowerNetView(view, select, location, /*taggedMembers=*/true)
              : lowerVariableNetView(view, select, valid, location);
    if (failed(selected))
      return failure();
    if (!*selected) {
      // A constant element or part outside of the net (7.4.5, 11.5.1).
      if (fixed &&
          (isa<semantic::SVElementSelectExpressionOp>(select) ||
           (isa<semantic::SVRangeSelectExpressionOp>(select) &&
            sim::getPackedWidth(
                cast<sim::NetType>(view.getType()).getElementType())))) {
        FailureOr<Type> type = getNormalizedSemanticType(op);
        if (failed(type))
          return failure();
        return sim::SimNetNullOp::create(
                   builder, location,
                   sim::NetType::get(function.getContext(), *type))
            .getResult();
      }
      return emitError(location)
                 << "this select of a net is not supported here",
             failure();
    }
    view = *selected;
  }
  if (!valid)
    return view;
  // An unknown index, or one out of range, selects no element (7.4.5, 11.5.1).
  Value missing = sim::SimNetNullOp::create(builder, location, view.getType());
  return arith::SelectOp::create(builder, location, valid, view, missing)
      .getResult();
}

FailureOr<Value> UnitLowering::lowerVariableNetView(Value net, Operation *op,
                                                    Value &valid,
                                                    Location location) {
  // A part-select of a scalar net selects one element too.
  Type source = cast<sim::NetType>(net.getType()).getElementType();
  Operation *base = getChildren(op).front();
  Operation *indexNode = getChildren(op)[1];
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  auto array = dyn_cast<sim::UnpackedArrayType>(source);
  uint64_t count = 0, stride = 0, first = 0;
  int64_t left = 0, right = 0;
  if (array) {
    if (isa<semantic::SVRangeSelectExpressionOp>(op))
      return Value{};
    left = array.getLeft();
    right = array.getRight();
    count = sim::getAggregateNumElements(array);
    auto start = sim::getAggregateProvenanceSubelement(array, 0);
    if (!start)
      return Value{};
    first = start->first;
    if (count > 1)
      stride = sim::getAggregateProvenanceSubelement(array, 1)->first - first;
  } else {
    auto type = base->getAttrOfType<TypeAttr>("semantic_type");
    auto layout =
        type ? getSemanticSelectionLayout(type.getValue()) : std::nullopt;
    auto width = sim::getPackedWidth(source);
    auto selected = sim::getPackedWidth(*resultType);
    if (!layout || !width || !selected || *selected == 0)
      return Value{};
    left = layout->left;
    right = layout->right;
    stride = *selected;
    count = *width / stride;
  }
  if (count == 0)
    return Value{};
  // Test the whole index: its low 64 bits alone can name an element.
  FailureOr<Value> index = lowerExpression(indexNode);
  if (failed(index))
    return failure();
  FailureOr<Value> wide =
      toArrayIndex(*index, isSignedNode(indexNode), location);
  if (failed(wide))
    return failure();
  auto [bits, known] = splitKnownBits(*wide, location);
  auto type = cast<IntegerType>(bits.getType());
  // The index is wider than 64 bits: sign-extend a negative bound.
  auto wideConstant = [&](int64_t number) -> Value {
    return arith::ConstantIntOp::create(
        builder, location, type,
        APInt(type.getWidth(), static_cast<uint64_t>(number), true));
  };
  // Element zero is the leftmost of an unpacked array and the rightmost of a
  // packed one.
  Value zero = wideConstant(array ? left : right);
  bool upwards = array ? left <= right : left >= right;
  Value ordinal = upwards
                      ? arith::SubIOp::create(builder, location, bits, zero)
                      : arith::SubIOp::create(builder, location, zero, bits);
  Value inside =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                            ordinal, wideConstant(static_cast<int64_t>(count)));
  inside = arith::AndIOp::create(builder, location, known, inside);
  valid =
      valid ? arith::AndIOp::create(builder, location, valid, inside) : inside;
  Value position =
      arith::TruncIOp::create(builder, location, builder.getI64Type(), ordinal);
  auto constant = [&](int64_t number) -> Value {
    return arith::ConstantIntOp::create(builder, location, number, 64);
  };
  // Halve the net until one element is left. The halves may overlap.
  Value view = net;
  while (count > 1) {
    uint64_t half = count - count / 2;
    // A packed view keeps the state domain of the net, including a
    // two-state net (IEEE 1800-2023 6.11.2, 11.5.1).
    Type halfType = array ? Type(sim::UnpackedArrayType::get(
                                function.getContext(), array.getElementType(),
                                0, static_cast<int64_t>(half) - 1))
                          : getNetViewElementType(
                                source, builder.getIntegerType(half * stride));
    // The part of an array keeps the storage layout of its elements.
    FailureOr<Type> encoded = analysis::encodeNativeStorageLayout(
        halfType, function, ScopedSemanticTypeIndex::getDataLayout(function));
    if (failed(encoded))
      return failure();
    Type viewType = sim::NetType::get(function.getContext(), *encoded);
    auto part = [&](uint64_t element) -> Value {
      return sim::SimNetExtractOp::create(
          builder, location, viewType, view,
          builder.getI64IntegerAttr(first + element * stride));
    };
    Value low = part(0);
    Value high = part(count - half);
    Value upper = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::uge, position, constant(half));
    Value moved = arith::SubIOp::create(builder, location, position,
                                        constant(count - half));
    position =
        arith::SelectOp::create(builder, location, upper, moved, position);
    Block *merge = addBlock();
    Value chosen = merge->addArgument(viewType, location);
    Value next = merge->addArgument(position.getType(), location);
    cf::CondBranchOp::create(builder, location, upper, merge,
                             ValueRange{high, position}, merge,
                             ValueRange{low, position});
    setCurrent(merge);
    view = chosen;
    position = next;
    count = half;
  }
  Type elementType = getNetViewElementType(
      cast<sim::NetType>(view.getType()).getElementType(), *resultType);
  return sim::SimNetExtractOp::create(
             builder, location,
             sim::NetType::get(function.getContext(), elementType), view,
             builder.getI64IntegerAttr(first))
      .getResult();
}

FailureOr<Value> UnitLowering::lowerNetView(Value net,
                                            ArrayRef<Operation *> selects,
                                            Location location,
                                            bool taggedMembers) {
  SmallVector<std::pair<Type, uint64_t>> views;
  Type source = cast<sim::NetType>(net.getType()).getElementType();
  for (Operation *select : selects) {
    FailureOr<Type> resultType = getNormalizedSemanticType(select);
    if (failed(resultType))
      return failure();
    std::optional<uint64_t> lowBit;
    if (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(select)) {
      auto ordinal = member->getAttrOfType<IntegerAttr>("field_ordinal");
      if (!ordinal || ordinal.getValue().isNegative() ||
          ordinal.getValue().getActiveBits() > 32 ||
          (isTaggedUnionType(source) && !taggedMembers))
        return Value{};
      unsigned field = ordinal.getValue().getZExtValue();
      if (field >= sim::getAggregateNumElements(source) ||
          sim::getAggregateElementType(source, field) != *resultType)
        return Value{};
      if (auto span = sim::getAggregateProvenanceSubelement(source, field))
        lowBit = span->first;
    } else if (auto array = dyn_cast<sim::UnpackedArrayType>(source)) {
      if (isa<semantic::SVElementSelectExpressionOp>(select))
        if (auto element = getConstantElement(select, array, *resultType);
            element &&
            sim::getAggregateElementType(array, *element) == *resultType)
          if (auto span =
                  sim::getAggregateProvenanceSubelement(array, *element))
            lowBit = span->first;
    } else if (sim::getPackedWidth(source) &&
               sim::getPackedWidth(*resultType)) {
      FailureOr<PackedSelectionAddress> address = lowerPackedSelectionAddress(
          select, source, *resultType, /*constantOnly=*/true);
      if (succeeded(address) && address->constant && !address->padding)
        lowBit = address->lowBit;
    }
    if (!lowBit)
      return Value{};
    views.push_back({*resultType, *lowBit});
    source = *resultType;
  }
  Value view = net;
  Type viewSource = cast<sim::NetType>(net.getType()).getElementType();
  for (auto [type, lowBit] : views) {
    // A 2-state member of a 4-state packed aggregate occupies four-state bits
    // and converts when read (IEEE 1800-2023 7.2.1), so its view keeps the
    // parent's domain.
    Type viewType = type;
    if (sim::getPackedWidth(viewSource) &&
        sim::containsFourStateLeaf(viewSource) &&
        !sim::containsFourStateLeaf(type))
      viewType = sim::LogicType::get(function.getContext(),
                                     *sim::getPackedWidth(type));
    view = sim::SimNetExtractOp::create(
        builder, location, sim::NetType::get(function.getContext(), viewType),
        view, builder.getI64IntegerAttr(lowBit));
    viewSource = viewType;
  }
  return view;
}

FailureOr<Value>
UnitLowering::lowerMember(semantic::SVMemberAccessExpressionOp op,
                          bool lvalue) {
  bool recordsWindow = !lvalue && recordStaticReadWindow(op);
  if (!lvalue && !recordsWindow) {
    auto selected = readBitPieces(op);
    if (failed(selected) || *selected)
      return selected;
    leaveOutElements(op);
  }
  llvm::SaveAndRestore recordsReadWindow(
      selectionRecordsReadWindow, selectionRecordsReadWindow || recordsWindow);
  Location location = getSemanticLocation(op);
  if (!lvalue) {
    FailureOr<std::optional<Value>> option = lowerCovergroupOptionRead(op);
    if (failed(option))
      return failure();
    if (*option)
      return **option;
  }
  if (sim::has<sim::metadata::ClassField>(op) ||
      sim::has<sim::metadata::StaticClassProperty>(op)) {
    if (auto path = matchVirtualInterfaceObject(op)) {
      auto type = getNormalizedSemanticType(op);
      if (failed(type))
        return failure();
      bool directStatic =
          lvalue && sim::has<sim::metadata::StaticClassProperty>(op) &&
          (sim::getPackedWidth(*type) || isa<FloatType>(*type));
      Type result =
          directStatic
              ? Type(sim::RefType::get(function.getContext(), *type))
          : lvalue
              ? Type(sim::ArgumentRefType::get(function.getContext(), *type))
              : *type;
      return projectInterfaceObject(
          *path, result, lvalue, [&](Value ref) -> FailureOr<Value> {
            Type actual = getReferenceElementType(ref);
            if (actual != *type && isa<sim::ClassHandleType>(actual))
              return emitError(location)
                         << "cannot access a class handle declared in an "
                            "interface directly through a virtual interface",
                     failure();
            if (lvalue) {
              if (sensitiveImplicitEventWriteTarget && observesImplicitEvent())
                recordManagedRead(ref, location);
              if (directStatic && isa<sim::RefType>(ref.getType()) &&
                  actual == *type)
                return ref;
              return toArgumentReference(ref, *type, location);
            }
            auto value = loadReference(ref, location);
            return succeeded(value) ? convert(*value, *type, false, location)
                                    : FailureOr<Value>(failure());
          });
    }
  }
  if (getConstantSpelling(op)) {
    if (lvalue) {
      emitError(location) << "constant member access is not an lvalue";
      return failure();
    }
    return lowerLiteral(op);
  }
  SmallVector<Operation *> children = getChildren(op);
  bool hasVirtualClockingIff =
      op->hasAttr("virtual_interface_clock_event_has_iff") &&
      (op->hasAttr("virtual_interface_clocking") ||
       op->hasAttr("virtual_interface_clocking_block_event"));
  size_t expectedChildren =
      1 +
      static_cast<size_t>(
          op->hasAttr("virtual_interface_clocking_source_expression")) +
      (hasVirtualClockingIff ? 2 : 0);
  if (children.size() != expectedChildren) {
    unsupported(op) << " (member access arity)";
    return failure();
  }
  if (sim::has<sim::metadata::StaticClassProperty>(op)) {
    // SystemVerilog permits static properties to be selected through an
    // object expression. Evaluate that expression for its side effects, but
    // address the class-wide design storage rather than the object layout.
    Operation *qualifier = children.front();
    if (sim::has<sim::metadata::TypeOptionItemQualifier>(op)) {
      auto itemChildren = getChildren(qualifier);
      if (!isa<semantic::SVMemberAccessExpressionOp>(qualifier) ||
          itemChildren.size() != 1)
        return emitError(location)
               << "static type option has no covergroup qualifier";
      qualifier = itemChildren.front();
    }
    if (failed(lowerExpression(qualifier)))
      return failure();
    return lowerReferencedValue(op, op.getReferencedPath(), lvalue);
  }
  if (auto field = sim::get<sim::metadata::ClassField>(op)) {
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    FailureOr<Value> object = lowerExpression(children.front());
    auto objectType = succeeded(object)
                          ? dyn_cast<sim::ClassHandleType>((*object).getType())
                          : sim::ClassHandleType{};
    if (failed(resultType) || failed(object) || !objectType)
      return failure();
    Type storageType = *resultType;
    if (auto storage = cov::get<cov::FieldStorageType>(op))
      storageType = storage.getValue();
    Type referenceType = sim::ManagedRefType::get(
        function.getContext(), storageType, objectType.getClassName());
    Value reference = sim::SimClassFieldRefOp::create(
        builder, location, referenceType, *object, field);
    if (lvalue) {
      if (sensitiveImplicitEventWriteTarget && observesImplicitEvent())
        recordManagedRead(reference, location);
      return reference;
    }
    FailureOr<Value> loaded = loadReference(reference, location);
    return succeeded(loaded) ? convert(*loaded, *resultType, false, location)
                             : FailureOr<Value>(failure());
  }
  FailureOr<Type> receiverType = queryNormalizedSemanticType(children.front());
  if (succeeded(receiverType) &&
      isa<sim::VirtualInterfaceType>(*receiverType)) {
    if (op->hasAttr("virtual_interface_clocking_block_event")) {
      FailureOr<Value> receiver = lowerVirtualInterfaceReceiver(op);
      return succeeded(receiver) ? lowerVirtualInterfaceClock(op, *receiver)
                                 : FailureOr<Value>(failure());
    }
    // The part recorded above is one of the member. The handle is a read of
    // its own, of the part of an array or structure that holds it and of what
    // selects that (IEEE 1800-2023 9.2.2.2.1, 11.5.3).
    FailureOr<Value> virtualInput =
        lowerVirtualInterfaceBase(op, /*resetReadWindow=*/true);
    if (failed(virtualInput))
      return failure();
    FailureOr<Type> virtualResultType = getNormalizedSemanticType(op);
    if (failed(virtualResultType))
      return failure();
    return lowerVirtualInterfaceMember(op, *virtualInput, *virtualResultType,
                                       lvalue);
  }
  if (!lvalue) {
    if (sampleAssertionValues && clockedHistoryRead &&
        extractStaticClockedSubelement(op))
      return lowerClockedHistoryOperand(op, location);
    FailureOr<Value> view = lowerStaticNetRead(op);
    if (failed(view) || *view)
      return view;
  }
  auto ordinalAttr = op->getAttrOfType<IntegerAttr>("field_ordinal");
  if (!ordinalAttr || ordinalAttr.getValue().isNegative() ||
      ordinalAttr.getValue().getActiveBits() > 32) {
    emitError(location) << "member access has no valid declaration ordinal";
    return failure();
  }
  unsigned ordinal = ordinalAttr.getValue().getZExtValue();
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  // Only a borrowed base is classified: normalizing an arbitrary receiver
  // would diagnose one without a value type, such as a coverpoint.
  bool structMember = false;
  if (isBorrowedAggregate(children.front()) &&
      !getConstantSpelling(children.front()) &&
      (lvalue || !selectsContainerElement(children.front()))) {
    FailureOr<Type> baseType = queryNormalizedSemanticType(children.front());
    structMember =
        succeeded(baseType) && isa<sim::UnpackedStructType>(*baseType);
  }
  FailureOr<Value> input = lowerExpression(
      children.front(),
      lvalue || selectsSampledReferences(children.front()) || structMember);
  if (failed(resultType) || failed(input))
    return failure();
  if (continuousProjection && lvalue && !*input)
    return Value{};
  Type inputValueType = (*input).getType();
  if (auto reference = dyn_cast<sim::RefType>(inputValueType)) {
    Type aggregateType = reference.getElementType();
    if (sim::getAggregateElementType(aggregateType, ordinal) != *resultType) {
      emitError(location) << "member ordinal does not match the aggregate type";
      return failure();
    }
    if (isTaggedUnionType(aggregateType)) {
      Value aggregate =
          sim::SimRefLoadOp::create(builder, location, aggregateType, *input);
      // A write through an invalid array index writes nothing (7.4.5).
      Value denotesStorage = lvalue && capturingWriteTarget
                                 ? referenceDenotesStorage(*input, location)
                                 : Value{};
      if (failed(guardTaggedUnionMember(aggregate, ordinal, location,
                                        denotesStorage)))
        return failure();
    }
    Type selected = sim::RefType::get(function.getContext(), *resultType);
    Value field = sim::SimRefSubelementOp::create(
        builder, location, selected, *input,
        builder.getDenseI64ArrayAttr({static_cast<int64_t>(ordinal)}));
    if (lvalue)
      return field;
    return loadReference(field, location);
  }
  if (isa<sim::ManagedRefType, sim::ArgumentRefType, sim::ReferencePathType>(
          inputValueType)) {
    Type aggregate = getReferenceElementType(*input);
    const auto *layout = loweringInputs.getAggregateMembers(aggregate);
    if (!layout || ordinal >= layout->members.size() ||
        sim::getAggregateElementType(aggregate, ordinal) != *resultType) {
      emitError(location)
          << "member reference has no matching fixed aggregate layout";
      return failure();
    }
    if (isTaggedUnionType(aggregate)) {
      auto loaded = loadReference(*input, location);
      // A write through an invalid index writes nothing (7.4.5, 7.8.6).
      Value denotesStorage = lvalue && capturingWriteTarget
                                 ? referenceDenotesStorage(*input, location)
                                 : Value{};
      if (failed(loaded) || failed(guardTaggedUnionMember(
                                *loaded, ordinal, location, denotesStorage)))
        return failure();
    }
    // A member or element read through a ref argument reads the actual
    // (IEEE 1800-2023 13.5.2), which an event control's observer watches.
    if (!lvalue)
      recordArgumentRead(*input);
    FailureOr<Value> path =
        createAggregateMemberPath(*input, aggregate, ordinal, location);
    if (failed(path))
      return failure();
    return lvalue ? path : loadReference(*path, location);
  }
  if (auto net = dyn_cast<sim::NetType>(inputValueType)) {
    if (isTaggedUnionType(net.getElementType())) {
      auto aggregate = loadReference(*input, location);
      if (failed(aggregate) ||
          failed(guardTaggedUnionMember(*aggregate, ordinal, location)))
        return failure();
    }
    auto field =
        sim::getAggregateProvenanceSubelement(net.getElementType(), ordinal);
    if (!field || sim::getAggregateElementType(net.getElementType(), ordinal) !=
                      *resultType)
      return emitError(location)
             << "member ordinal does not match the net type";
    Type viewType = getNetViewElementType(net.getElementType(), *resultType);
    Value selected = sim::SimNetExtractOp::create(
        builder, location, sim::NetType::get(function.getContext(), viewType),
        *input, builder.getI64IntegerAttr(field->first));
    if (lvalue)
      return selected;
    FailureOr<Value> loaded = loadReference(selected, location);
    if (failed(loaded) || viewType == *resultType)
      return loaded;
    return convert(*loaded, *resultType, false, location);
  }
  if (auto driver = dyn_cast<sim::DriverType>(inputValueType)) {
    if (sim::getAggregateElementType(driver.getElementType(), ordinal) !=
        *resultType) {
      emitError(location) << "member ordinal does not match the aggregate type";
      return failure();
    }
    Type selected = sim::DriverType::get(function.getContext(), *resultType);
    return sim::SimDriverSubelementOp::create(
               builder, location, selected, *input,
               builder.getDenseI64ArrayAttr({static_cast<int64_t>(ordinal)}))
        .getResult();
  }
  if (sim::getAggregateElementType(inputValueType, ordinal) != *resultType) {
    emitError(location) << "member access input is not a matching aggregate";
    return failure();
  }
  if (isa<sim::PackedUnionType, sim::UnpackedUnionType>(inputValueType)) {
    if (isTaggedUnionType(inputValueType) &&
        failed(guardTaggedUnionMember(*input, ordinal, location)))
      return failure();
    Value extracted = sim::SimUnionExtractOp::create(
        builder, location, *resultType, *input, ordinal);
    // An untagged union carries raw overlapping source bits. Validate a class
    // view before any field or direct-call operation can rely on its static
    // class type; unrelated live objects and arbitrary numeric words fail via
    // the ordinary checked-cast status path.
    if (!isTaggedUnionType(inputValueType) &&
        isa<sim::ClassHandleType>(*resultType))
      extracted = sim::SimClassCastOp::create(builder, location, *resultType,
                                              extracted);
    return extracted;
  }
  return readMember(*input, ordinal, *resultType, location);
}

LogicalResult UnitLowering::guardTaggedUnionMember(Value input,
                                                   unsigned ordinal,
                                                   Location location,
                                                   Value denotesStorage) {
  Value active = sim::SimUnionIsActiveOp::create(
      builder, location, builder.getI1Type(), input, ordinal);
  if (denotesStorage) {
    Value one = arith::ConstantOp::create(builder, location,
                                          builder.getI1Type(),
                                          builder.getBoolAttr(true));
    Value absent =
        arith::XOrIOp::create(builder, location, denotesStorage, one);
    active = arith::OrIOp::create(builder, location, active, absent);
  }
  Block *valid = addBlock();
  Block *invalid = addBlock();
  cf::CondBranchOp::create(builder, location, active, valid, ValueRange{},
                           invalid, ValueRange{});
  setCurrent(invalid);
  if (failed(emitRuntimeFatal(
          location, "tagged union member access selected an inactive member.")))
    return failure();
  setCurrent(valid);
  return success();
}

FailureOr<Value>
UnitLowering::lowerTaggedUnion(semantic::SVTaggedUnionExpressionOp op) {
  Location location = getSemanticLocation(op);
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  bool tagged = false;
  if (auto packed = dyn_cast<sim::PackedUnionType>(*resultType))
    tagged = packed.getIsTagged();
  else if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(*resultType))
    tagged = unpacked.getIsTagged();
  else {
    unsupported(op) << " (result is not a union)";
    return failure();
  }
  if (!tagged) {
    emitError(location) << "tagged union expression has an untagged result";
    return failure();
  }

  auto ordinalAttr = op->getAttrOfType<IntegerAttr>("field_ordinal");
  if (!ordinalAttr || ordinalAttr.getValue().isNegative() ||
      ordinalAttr.getValue().getActiveBits() > 32) {
    emitError(location)
        << "tagged union expression has no valid declaration ordinal";
    return failure();
  }
  unsigned ordinal = ordinalAttr.getValue().getZExtValue();
  Type fieldType = sim::getAggregateElementType(*resultType, ordinal);
  if (!fieldType) {
    emitError(location) << "tagged union member ordinal is out of range";
    return failure();
  }

  SmallVector<Operation *> children = getChildren(op);
  if (children.empty()) {
    Value placeholder = createDefaultValue(builder, location, fieldType);
    if (!placeholder) {
      emitError(location)
          << "void tagged-union member has no physical placeholder";
      return failure();
    }
    return sim::SimUnionConstructOp::create(builder, location, *resultType,
                                            placeholder, ordinal)
        .getResult();
  }
  if (children.size() != 1) {
    emitError(location) << "malformed tagged-union value inventory";
    return failure();
  }
  FailureOr<Value> value = lowerExpression(children.front());
  if (failed(value))
    return failure();
  FailureOr<Value> converted =
      convert(*value, fieldType, isSignedNode(children.front()), location);
  if (failed(converted))
    return failure();
  return sim::SimUnionConstructOp::create(builder, location, *resultType,
                                          *converted, ordinal)
      .getResult();
}

namespace {

// IEEE 1800-2017 6.11.1's simple bit vector type: one packed dimension of plain
// bits, which the integer atom types are equivalent to. A packed structure or a
// second packed dimension is not one.
bool isSimpleBitVectorType(Type type) {
  if (isa<sim::LogicType, IntegerType>(type))
    return true;
  auto packed = dyn_cast<sim::PackedArrayType>(type);
  if (!packed)
    return false;
  Type element = packed.getElementType();
  if (auto logic = dyn_cast<sim::LogicType>(element))
    return logic.getWidth() == 1;
  auto integer = dyn_cast<IntegerType>(element);
  return integer && integer.getWidth() == 1;
}

} // namespace

FailureOr<int64_t> UnitLowering::declaredIndexOrdinal(Type aggregate,
                                                      Operation *key) {
  int64_t left = 0;
  bool descending = false;
  if (auto packed = dyn_cast<sim::PackedArrayType>(aggregate)) {
    left = packed.getLeft();
    descending = packed.getLeft() >= packed.getRight();
  } else if (auto unpacked = dyn_cast<sim::UnpackedArrayType>(aggregate)) {
    left = unpacked.getLeft();
    descending = unpacked.getLeft() >= unpacked.getRight();
  } else {
    // 10.9.1 gives index keys to arrays; a struct is keyed by member name.
    emitError(getSemanticLocation(key))
        << "assignment-pattern index key requires an array target";
    return failure();
  }
  std::optional<StringRef> spelling = getElaboratedConstantSpelling(key);
  FailureOr<Type> keyType = queryNormalizedSemanticType(key);
  std::optional<unsigned> width =
      succeeded(keyType) ? sim::getPackedWidth(*keyType) : std::nullopt;
  FailureOr<ParsedConstant> parsed =
      spelling && width
          ? parseSVInteger(*spelling, *width, getSemanticLocation(key))
          : FailureOr<ParsedConstant>(failure());
  if (failed(parsed) || !parsed->unknown.isZero()) {
    emitError(getSemanticLocation(key))
        << "assignment-pattern index key is not a known constant";
    return failure();
  }
  // The key is written in the declared range, so it is read with the key
  // expression's own signedness before being offset from the left bound.
  APInt index = parsed->value;
  // One bit wider than either input so the subtraction below cannot wrap.
  unsigned working = std::max<unsigned>(index.getBitWidth(), 64) + 1;
  APInt bound(working, static_cast<uint64_t>(left), true);
  APInt selected =
      isSignedNode(key) ? index.sext(working) : index.zext(working);
  APInt ordinal = descending ? bound - selected : selected - bound;
  if (ordinal.isNegative() || ordinal.getActiveBits() > 63) {
    emitError(getSemanticLocation(key))
        << "assignment-pattern index key is outside the array's range";
    return failure();
  }
  return static_cast<int64_t>(ordinal.getZExtValue());
}

FailureOr<Value> UnitLowering::lowerPatternElement(Operation *node,
                                                   Type target) {
  Location location = getSemanticLocation(node);
  if (isa<semantic::SVNullLiteralOp>(node)) {
    if (Value null = createNullValue(builder, location, target))
      return null;
    emitError(location) << "null is not a value of type " << target;
    return failure();
  }
  FailureOr<Value> value = lowerExpression(node);
  if (failed(value))
    return failure();
  return convert(*value, target, isSignedNode(node), location);
}

FailureOr<Value> UnitLowering::lowerAssignmentPattern(Operation *op,
                                                       bool lvalue) {
  Location location = getSemanticLocation(op);
  // A target that no assignment writes, such as a ref argument.
  if (lvalue && isa<semantic::SVSimpleAssignmentPatternExpressionOp>(op) &&
      llvm::any_of(getChildren(op), [&](Operation *element) {
        return getCopyOutActual(element) != element;
      }))
    return emitError(location)
               << "this element of a modport expression can only be written by "
                  "an assignment, because its index is not constant",
           failure();
  // An inout argument reads the operands that it also writes.
  auto getElements = [&] {
    SmallVector<Operation *> elements = getChildren(op);
    for (Operation *&element : elements)
      element = getCopyOutActual(element);
    return elements;
  };
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  auto structured =
      dyn_cast<semantic::SVStructuredAssignmentPatternExpressionOp>(op);
  if (auto array = dyn_cast<sim::AssocArrayType>(*resultType)) {
    if (!structured) {
      emitError(location)
          << "associative assignment patterns require keyed setters";
      return failure();
    }
    if (structured.getMemberSetterCount() != 0 ||
        structured.getTypeSetterCount() != 0) {
      emitError(location)
          << "associative assignment pattern contains a non-index setter";
      return failure();
    }
    SmallVector<Operation *> children = getElements();
    uint64_t indexCount = structured.getIndexSetterCount();
    uint64_t expected =
        indexCount * 2 + (structured.getHasDefaultSetter() ? 1 : 0);
    if (children.size() != expected) {
      emitError(location)
          << "malformed associative assignment-pattern setter inventory";
      return failure();
    }
    FailureOr<Value> created = createAssocArray(array, location);
    if (failed(created))
      return failure();
    Value result = *created;
    for (uint64_t index = 0; index < indexCount; ++index) {
      Operation *keyNode = children[index * 2];
      Operation *valueNode = children[index * 2 + 1];
      FailureOr<Value> convertedKey =
          lowerAssocKey(keyNode, array, getSemanticLocation(keyNode));
      if (failed(convertedKey))
        return failure();
      FailureOr<Value> convertedValue =
          lowerPatternElement(valueNode, array.getElementType());
      if (failed(convertedValue))
        return failure();
      sim::SimAssocWriteOp::create(builder, getSemanticLocation(valueNode),
                                   result, *convertedKey, *convertedValue);
    }
    if (structured.getHasDefaultSetter()) {
      Operation *defaultNode = children.back();
      FailureOr<Value> converted =
          lowerPatternElement(defaultNode, array.getElementType());
      if (failed(converted))
        return failure();
      sim::SimAssocSetDefaultOp::create(
          builder, getSemanticLocation(defaultNode), result, *converted);
    }
    return result;
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(*resultType)) {
    Type elementType =
        isa<sim::DynamicArrayType>(*resultType)
            ? cast<sim::DynamicArrayType>(*resultType).getElementType()
            : cast<sim::QueueType>(*resultType).getElementType();
    SmallVector<Operation *> children = getElements();
    SmallVector<Value> elementValues;
    uint64_t compactRepetitions = 0;
    SmallVector<Value> compactItems;
    Value compactDefault;
    SmallVector<std::pair<uint64_t, Value>> compactIndexed;
    uint64_t resultElementCount = 0;
    auto lowerElement = [&](Operation *child) -> FailureOr<Value> {
      return lowerPatternElement(child, elementType);
    };
    if (structured) {
      if (structured.getMemberSetterCount() != 0 ||
          structured.getTypeSetterCount() != 0) {
        emitError(location)
            << "dynamic array or queue assignment pattern contains an "
               "illegal member or type setter";
        return failure();
      }
      uint64_t indexCount = structured.getIndexSetterCount();
      bool hasDefault = structured.getHasDefaultSetter();
      if (children.size() != indexCount * 2 + (hasDefault ? 1 : 0)) {
        emitError(location)
            << "malformed dynamic assignment-pattern setter inventory";
        return failure();
      }

      SmallVector<std::pair<uint64_t, Operation *>> indexed;
      llvm::SmallDenseSet<uint64_t, 8> seenIndices;
      indexed.reserve(indexCount);
      uint64_t size = 0;
      for (uint64_t setter = 0; setter != indexCount; ++setter) {
        Operation *key = children[setter * 2];
        Operation *value = children[setter * 2 + 1];
        std::optional<StringRef> spelling = getElaboratedConstantSpelling(key);
        FailureOr<Type> keyType = queryNormalizedSemanticType(key);
        std::optional<unsigned> width =
            succeeded(keyType) ? sim::getPackedWidth(*keyType) : std::nullopt;
        FailureOr<ParsedConstant> parsed =
            spelling && width
                ? parseSVInteger(*spelling, *width, getSemanticLocation(key))
                : FailureOr<ParsedConstant>(failure());
        if (failed(parsed) || !parsed->unknown.isZero() ||
            (isSignedNode(key) && parsed->value.isNegative()) ||
            parsed->value.getActiveBits() > 63) {
          emitError(getSemanticLocation(key))
              << "dynamic assignment-pattern index is not a known "
                 "nonnegative value";
          return failure();
        }
        uint64_t index = parsed->value.getZExtValue();
        if (index == std::numeric_limits<uint64_t>::max()) {
          emitError(getSemanticLocation(key))
              << "dynamic assignment-pattern size overflows";
          return failure();
        }
        if (!seenIndices.insert(index).second) {
          emitError(getSemanticLocation(key))
              << "assignment-pattern key sets the same element twice";
          return failure();
        }
        indexed.emplace_back(index, value);
        size = std::max(size, index + 1);
      }
      if (hasDefault) {
        compactIndexed.reserve(indexed.size());
        for (auto [index, child] : indexed) {
          FailureOr<Value> value = lowerElement(child);
          if (failed(value))
            return failure();
          compactIndexed.emplace_back(index, *value);
        }
        Operation *defaultNode = children.back();
        if (size != 0) {
          FailureOr<Value> value = lowerElement(defaultNode);
          if (failed(value))
            return failure();
          compactDefault = *value;
        }
        resultElementCount = size;
      } else {
        elementValues.resize(size);
        for (auto [index, child] : indexed) {
          if (elementValues[index]) {
            emitError(getSemanticLocation(child))
                << "assignment-pattern key sets the same element twice";
            return failure();
          }
          FailureOr<Value> value = lowerElement(child);
          if (failed(value))
            return failure();
          elementValues[index] = *value;
        }
        for (uint64_t index = 0; index != size; ++index)
          if (!elementValues[index]) {
            emitError(location) << "dynamic assignment pattern leaves element "
                                << index << " unset";
            return failure();
          }
      }
    } else if (isa<semantic::SVReplicatedAssignmentPatternExpressionOp>(op)) {
      if (children.size() < 2 ||
          !getElaboratedConstantSpelling(children.front())) {
        emitError(location)
            << "replicated assignment pattern requires a constant count";
        return failure();
      }
      FailureOr<Type> countType = queryNormalizedSemanticType(children.front());
      std::optional<unsigned> countWidth =
          succeeded(countType) ? sim::getPackedWidth(*countType) : std::nullopt;
      FailureOr<ParsedConstant> count =
          countWidth
              ? parseSVInteger(*getElaboratedConstantSpelling(children.front()),
                               *countWidth, location)
              : FailureOr<ParsedConstant>(failure());
      if (failed(count) || !count->unknown.isZero() ||
          count->value.getActiveBits() > 64) {
        emitError(location) << "invalid replicated assignment-pattern count";
        return failure();
      }
      uint64_t repetitions = count->value.getZExtValue();
      ArrayRef<Operation *> items = ArrayRef(children).drop_front();
      if (repetitions != 0 &&
          items.size() > std::numeric_limits<uint64_t>::max() / repetitions) {
        emitError(location) << "replicated assignment-pattern size overflows";
        return failure();
      }
      compactItems.reserve(items.size());
      for (Operation *item : items) {
        FailureOr<Value> value = lowerElement(item);
        if (failed(value))
          return failure();
        compactItems.push_back(*value);
      }
      compactRepetitions = repetitions;
      resultElementCount = repetitions * items.size();
    } else {
      elementValues.reserve(children.size());
      for (Operation *child : children) {
        FailureOr<Value> value = lowerElement(child);
        if (failed(value))
          return failure();
        elementValues.push_back(*value);
      }
    }
    if (resultElementCount == 0)
      resultElementCount = elementValues.size();
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(elementType, location);
    if (failed(descriptor))
      return failure();
    Value size = arith::ConstantOp::create(
        builder, location, builder.getI64Type(),
        builder.getI64IntegerAttr(resultElementCount));
    bool dynamicArray = isa<sim::DynamicArrayType>(*resultType);
    Value allocationSize =
        dynamicArray
            ? size
            : arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(0));
    uint64_t bound = 0;
    uint64_t retainedElementCount = resultElementCount;
    if (auto queue = dyn_cast<sim::QueueType>(*resultType)) {
      bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
      if (queue.getBound()) {
        uint64_t capacity = static_cast<uint64_t>(queue.getBound()) + 1;
        if (resultElementCount > capacity) {
          // IEEE 1800-2017 7.10.5 requires both truncation and a warning. Cap
          // construction itself as well, so a small bounded destination does
          // not pay for every discarded source element.
          emitRuntimeWarning(location,
                             "bounded queue assignment discarded elements");
          retainedElementCount = capacity;
        }
      }
    }
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, allocationSize, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        static_cast<sim::ContainerKind>(dynamicArray
                                            ? sim::ContainerKind::DynamicArray
                                            : sim::ContainerKind::Queue),
        bound);
    if (compactDefault) {
      Type i64 = builder.getI64Type();
      Value zero = arith::ConstantOp::create(builder, location, i64,
                                             builder.getI64IntegerAttr(0));
      Value one = arith::ConstantOp::create(builder, location, i64,
                                            builder.getI64IntegerAttr(1));
      Value limit = arith::ConstantOp::create(
          builder, location, i64,
          builder.getI64IntegerAttr(retainedElementCount));
      Block *header = addBlock();
      Value ordinal = header->addArgument(i64, location);
      Block *body = addBlock();
      Block *done = addBlock();
      cf::BranchOp::create(builder, location, header, ValueRange{zero});
      setCurrent(header);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, ordinal, limit);
      cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                               done, ValueRange{});
      setCurrent(body);
      sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                       compactDefault);
      Value next = arith::AddIOp::create(builder, location, ordinal, one);
      cf::BranchOp::create(builder, location, header, ValueRange{next});
      setCurrent(done);
      for (auto [index, value] : compactIndexed) {
        if (index >= retainedElementCount)
          continue;
        Value selected = arith::ConstantOp::create(
            builder, location, i64, builder.getI64IntegerAttr(index));
        sim::SimContainerWriteOp::create(builder, location, result, selected,
                                         value);
      }
      return result;
    }
    if (!compactItems.empty() && compactRepetitions != 0) {
      Type i64 = builder.getI64Type();
      Value zero = arith::ConstantOp::create(builder, location, i64,
                                             builder.getI64IntegerAttr(0));
      Value one = arith::ConstantOp::create(builder, location, i64,
                                            builder.getI64IntegerAttr(1));
      Value limit = arith::ConstantOp::create(
          builder, location, i64,
          builder.getI64IntegerAttr(retainedElementCount /
                                    compactItems.size()));
      Value stride = arith::ConstantOp::create(
          builder, location, i64,
          builder.getI64IntegerAttr(compactItems.size()));
      Block *header = addBlock();
      Value repetition = header->addArgument(i64, location);
      Block *body = addBlock();
      Block *done = addBlock();
      cf::BranchOp::create(builder, location, header, ValueRange{zero});
      setCurrent(header);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, repetition, limit);
      cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                               done, ValueRange{});
      setCurrent(body);
      Value base = arith::MulIOp::create(builder, location, repetition, stride);
      for (auto [index, value] : llvm::enumerate(compactItems)) {
        Value offset = arith::ConstantOp::create(
            builder, location, i64, builder.getI64IntegerAttr(index));
        Value ordinal = arith::AddIOp::create(builder, location, base, offset);
        sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                         value);
      }
      Value next = arith::AddIOp::create(builder, location, repetition, one);
      cf::BranchOp::create(builder, location, header, ValueRange{next});
      setCurrent(done);
      uint64_t fullRepetitions = retainedElementCount / compactItems.size();
      uint64_t remainder = retainedElementCount % compactItems.size();
      for (uint64_t index = 0; index != remainder; ++index) {
        Value ordinal = arith::ConstantOp::create(
            builder, location, i64,
            builder.getI64IntegerAttr(fullRepetitions * compactItems.size() +
                                      index));
        sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                         compactItems[index]);
      }
      return result;
    }
    for (auto [index, value] : llvm::enumerate(
             ArrayRef(elementValues)
                 .take_front(static_cast<size_t>(retainedElementCount)))) {
      Value ordinal =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(index));
      sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                       value);
    }
    return result;
  }
  if (isa<semantic::SVSimpleAssignmentPatternExpressionOp>(op) &&
      sim::getPackedWidth(*resultType)) {
    // The pattern of a selected element has the type of that element (10.9).
    SmallVector<Operation *> elements = getElements();
    FailureOr<Type> type = elements.size() == 1
                               ? getNormalizedSemanticType(elements.front())
                               : *resultType;
    if (failed(type))
      return failure();
    if (elements.size() == 1 &&
        sim::getPackedWidth(*type) == sim::getPackedWidth(*resultType))
      return lowerPatternElement(elements.front(), *resultType);
  }
  if (!sim::isAggregateType(*resultType)) {
    unsupported(op) << " (non-aggregate assignment pattern)";
    return failure();
  }
  SmallVector<Operation *> children = getElements();
  if (isa<sim::PackedUnionType, sim::UnpackedUnionType>(*resultType)) {
    if (children.size() != 1) {
      unsupported(op) << " (union assignment pattern arity)";
      return failure();
    }
    uint64_t ordinal = 0;
    if (structured && structured.getMemberSetterCount() == 1) {
      auto ordinals = structured.getMemberSetterOrdinals();
      if (!ordinals || ordinals->size() != 1 ||
          structured.getTypeSetterCount() != 0 ||
          structured.getIndexSetterCount() != 0 ||
          structured.getHasDefaultSetter()) {
        unsupported(op) << " (union assignment-pattern setters)";
        return failure();
      }
      int64_t selected = ordinals->front();
      if (selected < 0 || static_cast<uint64_t>(selected) >=
                              sim::getAggregateNumElements(*resultType)) {
        emitError(location) << "union assignment-pattern member ordinal is "
                               "out of range";
        return failure();
      }
      ordinal = static_cast<uint64_t>(selected);
    }
    FailureOr<Value> value = lowerExpression(children.front());
    Type fieldType = sim::getAggregateElementType(*resultType, ordinal);
    if (failed(value))
      return failure();
    FailureOr<Value> converted =
        convert(*value, fieldType, isSignedNode(children.front()), location);
    if (failed(converted))
      return failure();
    return sim::SimUnionConstructOp::create(builder, location, *resultType,
                                            *converted, ordinal)
        .getResult();
  }
  uint64_t elementCount = sim::getAggregateNumElements(*resultType);
  // Whether elements of `type` may share one value. A managed element owns its
  // object, so each one is built on its own.
  auto isShareable = [](Type type) {
    SmallVector<sim::ManagedHandleSlot> managedSlots;
    return sim::getManagedHandleSlots(type, managedSlots) &&
           managedSlots.empty();
  };
  auto constructAggregate = [&](Type type, ArrayRef<Value> elements) -> Value {
    // Preserve a homogeneous fixed-array pattern as one operation instead of
    // building a width-linear operand list and native OR chain. Managed and
    // direct floating-point elements retain aggregate.construct so ownership
    // and value representation remain explicit.
    if (!elements.empty() &&
        isa<sim::PackedArrayType, sim::UnpackedArrayType>(type) &&
        llvm::all_equal(elements)) {
      Type elementType = elements.front().getType();
      if (!isa<FloatType>(elementType) && isShareable(elementType))
        return sim::SimAggregateSplatOp::create(builder, location, type,
                                                elements.front());
    }
    return sim::SimAggregateConstructOp::create(builder, location, type,
                                                elements);
  };
  auto constructElements = [&](ArrayRef<Value> elements) -> FailureOr<Value> {
    return constructAggregate(*resultType, elements);
  };
  if (structured) {
    // IEEE 1800-2017 10.9.1 and 10.9.2 match a pattern's setters in a fixed
    // order: a member or index key claims its own element, a type key claims
    // what those left, and `default` covers the rest. Slang hands the setters
    // over in that order, spelling each index setter as its index expression
    // followed by its value.
    uint64_t memberSetters = structured.getMemberSetterCount();
    uint64_t typeSetters = structured.getTypeSetterCount();
    uint64_t indexSetters = structured.getIndexSetterCount();
    bool hasDefault = structured.getHasDefaultSetter();
    auto typeSetterTypes = structured.getTypeSetterTypes();
    if (typeSetters != 0 &&
        (!typeSetterTypes || typeSetterTypes->size() != typeSetters)) {
      emitError(location)
          << "assignment-pattern type setters have no elaborated types";
      return failure();
    }
    if (children.size() !=
        memberSetters + typeSetters + 2 * indexSetters + (hasDefault ? 1 : 0)) {
      emitError(location)
          << "assignment-pattern setters do not account for its operands";
      return failure();
    }
    auto ordinals = structured.getMemberSetterOrdinals();
    if (memberSetters != 0 &&
        (!ordinals || ordinals->size() != memberSetters)) {
      emitError(location) << "assignment-pattern member setters have no "
                             "elaborated ordinals";
      return failure();
    }

    SmallVector<Value> elements(elementCount);
    auto claim = [&](int64_t ordinal, Operation *child) -> LogicalResult {
      if (ordinal < 0 || static_cast<uint64_t>(ordinal) >= elementCount) {
        emitError(getSemanticLocation(child))
            << "assignment-pattern key is outside the target";
        return failure();
      }
      if (elements[ordinal]) {
        // 10.9.1 makes a repeated index an error, and a repeated member name
        // cannot elaborate to anything else either.
        emitError(getSemanticLocation(child))
            << "assignment-pattern key sets the same element twice";
        return failure();
      }
      FailureOr<Value> value = lowerExpression(child);
      if (failed(value))
        return failure();
      FailureOr<Value> converted =
          convert(*value, sim::getAggregateElementType(*resultType, ordinal),
                  isSignedNode(child), getSemanticLocation(child));
      if (failed(converted))
        return failure();
      elements[ordinal] = *converted;
      return success();
    };

    size_t cursor = 0;
    for (uint64_t setter = 0; setter != memberSetters; ++setter)
      if (failed(claim((*ordinals)[setter], children[cursor++])))
        return failure();

    struct LoweredTypeSetter {
      Type type;
      Value value;
      Operation *source;
    };
    SmallVector<LoweredTypeSetter> loweredTypeSetters;
    loweredTypeSetters.reserve(typeSetters);
    for (uint64_t setter = 0; setter != typeSetters; ++setter) {
      auto typeAttr = dyn_cast<TypeAttr>((*typeSetterTypes)[setter]);
      if (!typeAttr) {
        emitError(location) << "assignment-pattern type key is not a type";
        return failure();
      }
      FailureOr<Type> type =
          normalizeSemanticType(typeAttr.getValue(), location, function);
      Operation *source = children[cursor++];
      FailureOr<Value> value = lowerExpression(source);
      if (failed(type) || failed(value))
        return failure();
      loweredTypeSetters.push_back({*type, *value, source});
    }
    for (uint64_t setter = 0; setter != indexSetters; ++setter) {
      Operation *key = children[cursor++];
      Operation *value = children[cursor++];
      FailureOr<int64_t> ordinal = declaredIndexOrdinal(*resultType, key);
      if (failed(ordinal) || failed(claim(*ordinal, value)))
        return failure();
    }
    Operation *defaultNode = hasDefault ? children[cursor++] : nullptr;
    // A `default: null` setter has no type of its own: it is null of each
    // element type it applies to (10.9.2).
    bool nullDefault =
        defaultNode && isa<semantic::SVNullLiteralOp>(defaultNode);
    FailureOr<Value> defaultValue = defaultNode && !nullDefault
                                        ? lowerExpression(defaultNode)
                                        : FailureOr<Value>(failure());
    if (defaultNode && !nullDefault && failed(defaultValue))
      return failure();

    // IEEE 1800-2017 10.9.1 and 10.9.2: the last matching type key wins.
    // If neither a type key nor a directly applicable default matches, descend
    // through fixed arrays and structures and repeat the same selection. All
    // of this is resolved while lowering, so simulation sees only ordinary
    // aggregate construction.
    // An element type always selects the same setter, so its elements share one
    // value where they may.
    llvm::SmallDenseMap<Type, Value> sharedElements;
    std::function<FailureOr<Value>(Type)> createSetterElement;
    auto materializeSetterElement = [&](Type elementType) -> FailureOr<Value> {
      if (Value shared = sharedElements.lookup(elementType))
        return shared;
      FailureOr<Value> value = createSetterElement(elementType);
      if (succeeded(value) && isShareable(elementType))
        sharedElements[elementType] = *value;
      return value;
    };
    createSetterElement = [&](Type elementType) -> FailureOr<Value> {
      for (const LoweredTypeSetter &setter :
           llvm::reverse(loweredTypeSetters)) {
        if (setter.type != elementType)
          continue;
        return convert(setter.value, elementType, isSignedNode(setter.source),
                       getSemanticLocation(setter.source));
      }

      if (nullDefault)
        if (Value null = createNullValue(
                builder, getSemanticLocation(defaultNode), elementType))
          return null;
      bool directDefault = defaultNode && !nullDefault &&
                           (isSimpleBitVectorType(elementType) ||
                            defaultValue->getType() == elementType ||
                            !sim::isAggregateType(elementType));
      if (directDefault ||
          (defaultNode && !nullDefault &&
           isa<sim::PackedUnionType, sim::UnpackedUnionType>(elementType)))
        return convert(
            *defaultValue, elementType,
            isSignedNode(defaultNode) ||
                isa<semantic::SVUnbasedUnsizedIntegerLiteralOp>(defaultNode),
            getSemanticLocation(defaultNode));

      if (sim::isAggregateType(elementType)) {
        unsigned count = sim::getAggregateNumElements(elementType);
        SmallVector<Value> nested;
        nested.reserve(count);
        for (unsigned index = 0; index != count; ++index) {
          FailureOr<Value> value = materializeSetterElement(
              sim::getAggregateElementType(elementType, index));
          if (failed(value))
            return failure();
          nested.push_back(*value);
        }
        return constructAggregate(elementType, nested);
      }

      if (defaultNode && !nullDefault)
        return convert(*defaultValue, elementType, isSignedNode(defaultNode),
                       getSemanticLocation(defaultNode));
      if (nullDefault) {
        emitError(getSemanticLocation(defaultNode))
            << "null is not a value of type " << elementType;
        return failure();
      }
      emitError(location) << "assignment pattern leaves nested element of type "
                          << elementType << " unset";
      return failure();
    };

    // A few index setters replace elements of a large array of the default, so
    // that the operands do not grow with the array.
    if (defaultNode && indexSetters != 0 && elementCount > 256 &&
        indexSetters < elementCount / 64 &&
        isa<sim::UnpackedArrayType>(*resultType)) {
      Type elementType = sim::getAggregateElementType(*resultType, 0);
      if (!isa<FloatType>(elementType) && isShareable(elementType)) {
        FailureOr<Value> element = materializeSetterElement(elementType);
        if (failed(element))
          return failure();
        Value result = sim::SimAggregateSplatOp::create(builder, location,
                                                        *resultType, *element);
        for (auto [index, value] : llvm::enumerate(elements))
          if (value)
            result = sim::SimAggregateInsertOp::create(
                builder, location, *resultType, result, value, index);
        return result;
      }
    }

    for (uint64_t index = 0; index != elementCount; ++index) {
      if (elements[index])
        continue;
      FailureOr<Value> element = materializeSetterElement(
          sim::getAggregateElementType(*resultType, index));
      if (failed(element))
        return failure();
      elements[index] = *element;
    }
    for (uint64_t index = 0; index != elementCount; ++index)
      if (!elements[index]) {
        // 10.9.1 and 10.9.2 both close with "every element shall be covered".
        emitError(location)
            << "assignment pattern leaves element " << index << " unset";
        return failure();
      }
    return constructElements(elements);
  }
  if (isa<semantic::SVReplicatedAssignmentPatternExpressionOp>(op)) {
    if (children.size() < 2 ||
        !getElaboratedConstantSpelling(children.front())) {
      emitError(location)
          << "replicated assignment pattern requires a constant count";
      return failure();
    }
    FailureOr<Type> countType = queryNormalizedSemanticType(children.front());
    std::optional<unsigned> countWidth =
        succeeded(countType) ? sim::getPackedWidth(*countType) : std::nullopt;
    FailureOr<ParsedConstant> count =
        countWidth
            ? parseSVInteger(*getElaboratedConstantSpelling(children.front()),
                             *countWidth, location)
            : FailureOr<ParsedConstant>(failure());
    if (failed(count) || !count->unknown.isZero() ||
        count->value.getActiveBits() > 64) {
      emitError(location) << "invalid replicated assignment-pattern count";
      return failure();
    }
    uint64_t repetitions = count->value.getZExtValue();
    ArrayRef<Operation *> items = ArrayRef(children).drop_front();
    if (repetitions > elementCount || items.empty() ||
        repetitions != elementCount / items.size() ||
        elementCount % items.size() != 0) {
      emitError(location)
          << "replicated assignment-pattern inventory does not match target";
      return failure();
    }
    SmallVector<Value> itemValues;
    itemValues.reserve(items.size());
    for (Operation *item : items) {
      FailureOr<Value> value = lowerExpression(item);
      if (failed(value))
        return failure();
      itemValues.push_back(*value);
    }
    // IEEE 1800-2023 10.9.1: one replication covers a dimension.
    // Preserve its period through lowering. Convert each item once, as for
    // the expanded pattern, and keep managed elements separately owned.
    if (auto array = dyn_cast<sim::UnpackedArrayType>(*resultType);
        array && repetitions > 1 && isShareable(array.getElementType()) &&
        (items.size() > 1 || !isa<FloatType>(array.getElementType()))) {
      for (auto [i, item] : llvm::enumerate(items)) {
        auto value = convert(itemValues[i], array.getElementType(),
                             isSignedNode(item), getSemanticLocation(item));
        if (failed(value))
          return failure();
        itemValues[i] = *value;
      }
      Value pattern = itemValues.front();
      if (items.size() > 1) {
        Type group = sim::UnpackedArrayType::get(
            function.getContext(), array.getElementType(), 0, items.size() - 1);
        auto encoded = analysis::encodeNativeStorageLayout(group, function);
        if (failed(encoded))
          return failure();
        pattern = constructAggregate(*encoded, itemValues);
      }
      return sim::SimAggregateSplatOp::create(builder, location, array, pattern)
          .getResult();
    }
    SmallVector<Value> elements;
    elements.reserve(elementCount);
    for (uint64_t repetition = 0; repetition < repetitions; ++repetition)
      for (auto [itemIndex, item] : llvm::enumerate(items)) {
        uint64_t elementIndex = elements.size();
        Type elementType =
            sim::getAggregateElementType(*resultType, elementIndex);
        if (repetition != 0) {
          Value previous = elements[elementIndex - items.size()];
          if (previous.getType() == elementType && isShareable(elementType)) {
            elements.push_back(previous);
            continue;
          }
        }
        FailureOr<Value> converted =
            convert(itemValues[itemIndex], elementType, isSignedNode(item),
                    getSemanticLocation(item));
        if (failed(converted))
          return failure();
        elements.push_back(*converted);
      }
    return constructElements(elements);
  }
  if (children.size() != elementCount) {
    unsupported(op) << " (assignment pattern element inventory)";
    return failure();
  }
  SmallVector<Value> elements;
  for (auto [index, child] : llvm::enumerate(children)) {
    llvm::SaveAndRestore excluded(sensitivityExcluded,
                                  sensitivityExcluded ||
                                      leftOutElements.contains(child));
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    FailureOr<Value> converted =
        convert(*value, sim::getAggregateElementType(*resultType, index),
                isSignedNode(child), location);
    if (failed(converted))
      return failure();
    elements.push_back(*converted);
  }
  return constructElements(elements);
}

FailureOr<Value> UnitLowering::lowerNewArray(Operation *op) {
  Location location = getSemanticLocation(op);
  FailureOr<Type> resultType = queryNormalizedSemanticType(op);
  auto array = succeeded(resultType)
                   ? dyn_cast<sim::DynamicArrayType>(*resultType)
                   : sim::DynamicArrayType{};
  SmallVector<Operation *> children = getChildren(op);
  if (!array || children.empty() || children.size() > 2) {
    emitError(location)
        << "new dynamic array requires a size and at most one initializer";
    return failure();
  }
  FailureOr<Value> sizeValue = lowerExpression(children.front());
  if (failed(sizeValue))
    return failure();
  FailureOr<Value> scalarSize = toPackedScalar(*sizeValue, location);
  if (failed(scalarSize))
    return failure();
  FailureOr<Value> size = convert(*scalarSize, builder.getI64Type(),
                                  isSignedNode(children.front()), location);
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(array.getElementType(), location);
  if (failed(size) || failed(descriptor))
    return failure();
  Value result = sim::SimContainerCreateOp::create(
      builder, location, *resultType, *size, descriptor->typeID,
      descriptor->kind, descriptor->flags, descriptor->valueSize,
      descriptor->alignment, descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds),
      sim::ContainerKind::DynamicArray, 0);
  // Runs `body` for each index in [from, to).
  auto forEachIndex = [&](Value from, Value to,
                          llvm::function_ref<void(Value)> body) {
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *loop = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header, ValueRange{from});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, to);
    cf::CondBranchOp::create(builder, location, more, loop, ValueRange{}, exit,
                             ValueRange{});
    setCurrent(loop);
    body(index);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    Value next = arith::AddIOp::create(builder, location, index, one);
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    setCurrent(exit);
  };
  // IEEE 1800-2023 7.5.1: elements the initializer does not provide take the
  // default value of their type, which Table 6-7 makes a new event for each
  // event an element holds. The runtime image contains null events and
  // containers. Give each new element its own values after the copy. The
  // created array's own size bounds the loop, which a negative size leaves
  // empty.
  auto createDefaults = [&](Value from) {
    bool ownEvents = holdsEvent(array.getElementType());
    if (!ownEvents && !holdsContainerDefault(array.getElementType()))
      return;
    Value created = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), result);
    // Storing an element copies its containers, so that one default does for
    // all elements without events.
    Value shared;
    Block *done = nullptr;
    if (!ownEvents) {
      Value any = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, from, created);
      Block *fill = addBlock();
      done = addBlock();
      cf::CondBranchOp::create(builder, location, any, fill, ValueRange{}, done,
                               ValueRange{});
      setCurrent(fill);
      shared = createDefaultValue(builder, location, array.getElementType());
    }
    forEachIndex(from, created, [&](Value index) {
      Value element = shared ? shared
                             : createDefaultValue(builder, location,
                                                  array.getElementType());
      sim::SimContainerWriteOp::create(builder, location, result, index,
                                       element);
    });
    if (done) {
      cf::BranchOp::create(builder, location, done);
      setCurrent(done);
    }
  };
  if (children.size() == 1) {
    createDefaults(arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0)));
    return result;
  }

  FailureOr<Value> source = lowerExpression(children[1]);
  if (failed(source))
    return failure();
  FailureOr<Value> convertedSource =
      convert(*source, *resultType, isSignedNode(children[1]), location);
  if (failed(convertedSource))
    return failure();
  Value sourceSize = sim::SimContainerSizeOp::create(
      builder, location, builder.getI64Type(), *convertedSource);
  Value sourceShorter = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ult, sourceSize, *size);
  Value copySize = arith::SelectOp::create(builder, location, sourceShorter,
                                           sourceSize, *size);
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  forEachIndex(zero, copySize, [&](Value index) {
    Value element = sim::SimContainerReadOp::create(
        builder, location, array.getElementType(), *convertedSource, index);
    sim::SimContainerWriteOp::create(builder, location, result, index, element);
  });
  createDefaults(copySize);
  return result;
}

FailureOr<UnitLowering::PackedSelectionAddress>
UnitLowering::lowerPackedSelectionAddress(Operation *op, Type sourceValueType,
                                          Type resultType, bool constantOnly,
                                          bool clipWrite, bool pad,
                                          Operation *index) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  bool element = isa<semantic::SVElementSelectExpressionOp>(op);
  if (children.size() != (element ? 2u : 3u))
    return failure();
  if (index)
    children[1] = index;

  PackedSelectionAddress address;
  address.scalarResultType = sim::getPackedScalarType(resultType);
  if (!address.scalarResultType) {
    unsupported(op) << " (selection result type)";
    return failure();
  }
  std::optional<unsigned> resultWidth =
      sim::getPackedWidth(address.scalarResultType);
  if (!resultWidth) {
    unsupported(op) << " (selection result type)";
    return failure();
  }
  auto sourceTypeAttr =
      children.front()->getAttrOfType<TypeAttr>("semantic_type");
  auto sourceLayout =
      sourceTypeAttr ? getSemanticSelectionLayout(sourceTypeAttr.getValue())
                     : std::nullopt;
  int64_t sourceRight = sourceLayout ? sourceLayout->right : 0;
  bool descending = !sourceLayout || sourceLayout->left >= sourceRight;
  semantic::SVRangeSelectionKind selectionKind =
      element
          ? semantic::SVRangeSelectionKind::Simple
          : cast<semantic::SVRangeSelectExpressionOp>(op).getSelectionKind();

  std::optional<unsigned> sourceWidth = sim::getPackedWidth(sourceValueType);
  if (!sourceWidth) {
    unsupported(op) << " (selection input type)";
    return failure();
  }
  unsigned elementWidth = 1;
  if (auto array = dyn_cast<sim::PackedArrayType>(sourceValueType)) {
    std::optional<unsigned> width = sim::getPackedWidth(array.getElementType());
    if (!width || *width == 0) {
      unsupported(op) << " (selection element type)";
      return failure();
    }
    elementWidth = *width;
  }
  unsigned scaleBits = APInt(64, elementWidth - 1).getActiveBits();

  auto getIndexArithmeticType = [&](Type type) -> FailureOr<Type> {
    Type scalarType = sim::getPackedScalarType(type);
    if (!scalarType) {
      emitError(location) << "selection index is not a packed value: " << type;
      return failure();
    }
    std::optional<unsigned> width = sim::getPackedWidth(scalarType);
    if (!width ||
        *width > std::numeric_limits<unsigned>::max() - 2 - scaleBits) {
      emitError(location) << "selection index is too wide to normalize";
      return failure();
    }
    unsigned arithmeticWidth = std::max(*width, 64u) + 2 + scaleBits;
    if (isa<sim::LogicType>(scalarType))
      return sim::LogicType::get(function.getContext(), arithmeticWidth);
    if (isa<IntegerType>(scalarType))
      return IntegerType::get(function.getContext(), arithmeticWidth);
    emitError(location) << "selection index is not a packed value: " << type;
    return failure();
  };
  auto createKnownIndex = [&](Type type, const APInt &value) -> Value {
    unsigned width = *sim::getPackedWidth(type);
    APInt resized = value.sextOrTrunc(width);
    auto planeType = IntegerType::get(function.getContext(), width);
    if (isa<IntegerType>(type))
      return arith::ConstantOp::create(
          builder, location, type, builder.getIntegerAttr(planeType, resized));
    return sim::SimLogicConstantOp::create(
        builder, location, type, builder.getIntegerAttr(planeType, resized),
        builder.getIntegerAttr(planeType, 0));
  };
  auto widenIndex = [&](Value value, Operation *source) -> FailureOr<Value> {
    FailureOr<Value> scalar = toPackedScalar(value, location);
    if (failed(scalar))
      return failure();
    FailureOr<Type> arithmeticType =
        getIndexArithmeticType((*scalar).getType());
    if (failed(arithmeticType))
      return failure();
    return convert(*scalar, *arithmeticType, isSignedNode(source), location);
  };
  auto subtract = [&](Value lhs, Value rhs) -> Value {
    if (isa<IntegerType>(lhs.getType()))
      return arith::SubIOp::create(builder, location, lhs, rhs);
    return sim::SimLogicBinaryOp::create(builder, location, lhs.getType(),
                                         sim::BinaryKind::Sub, lhs, rhs);
  };
  auto add = [&](Value lhs, Value rhs) -> Value {
    if (isa<IntegerType>(lhs.getType()))
      return arith::AddIOp::create(builder, location, lhs, rhs);
    return sim::SimLogicBinaryOp::create(builder, location, lhs.getType(),
                                         sim::BinaryKind::Add, lhs, rhs);
  };
  auto multiply = [&](Value lhs, Value rhs) -> Value {
    if (isa<IntegerType>(lhs.getType()))
      return arith::MulIOp::create(builder, location, lhs, rhs);
    return sim::SimLogicBinaryOp::create(builder, location, lhs.getType(),
                                         sim::BinaryKind::Mul, lhs, rhs);
  };

  bool fixedBounds =
      !element && selectionKind == semantic::SVRangeSelectionKind::Simple;
  auto indexSpelling = [&](Operation *index) {
    return (fixedBounds || clipWrite) ? getElaboratedConstantSpelling(index)
                                      : getConstantSpelling(index);
  };
  if (auto spelling = indexSpelling(children[1])) {
    auto first = parseConstantIndex(children[1], *spelling, location);
    if (failed(first))
      return failure();
    std::optional<APInt> index = std::move(*first);
    if (fixedBounds) {
      auto end = indexSpelling(children[2]);
      if (!end) {
        unsupported(op) << " (mixed constant and dynamic selection bounds)";
        return failure();
      }
      auto second = parseConstantIndex(children[2], *end, location);
      if (failed(second))
        return failure();
      if (!index || !*second)
        index.reset();
      else
        *index = getLowerBound(*index, **second, descending);
    }
    std::optional<APInt> knownLow;
    if (index)
      knownLow = getPackedSelectionLow(*index, selectionKind, sourceRight,
                                       descending, elementWidth, *resultWidth);
    // Preserve the intersection before an out-of-range literal becomes a
    // dynamic index. IEEE 1800-2023 11.5.1, lines 19057-19061.
    if (clipWrite) {
      address.constant = true;
      if (knownLow && knownLow->slt(*sourceWidth) &&
          knownLow->sgt(-int64_t(*resultWidth))) {
        int64_t low = knownLow->getSExtValue();
        address.lowBit = std::max<int64_t>(0, low);
        address.sourceLow = std::max<int64_t>(0, -low);
        address.selectedWidth = std::min<uint64_t>(
            *sourceWidth - address.lowBit, *resultWidth - address.sourceLow);
      }
      return address;
    }
    bool inRange = knownLow && !knownLow->isNegative() &&
                   *resultWidth <= *sourceWidth &&
                   knownLow->ule(*sourceWidth - *resultWidth);
    if (inRange) {
      address.constant = true;
      address.lowBit = knownLow->getZExtValue();
    } else if (knownLow) {
      if (constantOnly)
        return address;
      auto firstIndexType = getNormalizedSemanticType(children[1]);
      if (failed(firstIndexType))
        return failure();
      FailureOr<Type> arithmeticType = getIndexArithmeticType(*firstIndexType);
      if (failed(arithmeticType))
        return failure();
      if (!knownLow->isSignedIntN(*sim::getPackedWidth(*arithmeticType)))
        *knownLow = APInt(knownLow->getBitWidth(), *sourceWidth);
      // Count the padding in here, so that the index is a constant.
      if (pad && *resultWidth > *sourceWidth) {
        address.padding = *resultWidth;
        *knownLow = knownLow->sext(knownLow->getBitWidth() + 1);
        *knownLow += address.padding;
      }
      address.dynamicLow = createKnownIndex(*arithmeticType, *knownLow);
    }
  }
  if (constantOnly && !address.constant)
    return address;
  if (!address.constant && !address.dynamicLow) {
    if (!element && selectionKind == semantic::SVRangeSelectionKind::Simple) {
      unsupported(op) << " (dynamic simple range selection)";
      return failure();
    }
    FailureOr<Value> index = lowerExpression(children[1]);
    if (failed(index))
      return failure();
    FailureOr<Value> widened = widenIndex(*index, children[1]);
    if (failed(widened))
      return failure();
    address.dynamicLow = *widened;
    unsigned arithmeticWidth =
        *sim::getPackedWidth(address.dynamicLow.getType());
    auto createKnownOffset = [&](int64_t value) -> Value {
      return createKnownIndex(
          address.dynamicLow.getType(),
          APInt(arithmeticWidth, static_cast<uint64_t>(value), true));
    };
    if (sourceRight != 0 || !descending) {
      Value boundary = createKnownOffset(sourceRight);
      address.dynamicLow = descending ? subtract(address.dynamicLow, boundary)
                                      : subtract(boundary, address.dynamicLow);
    }
    if (elementWidth > 1) {
      Value scale = createKnownOffset(elementWidth);
      address.dynamicLow = multiply(address.dynamicLow, scale);
    }
    bool baseNamesHighBit =
        (descending &&
         selectionKind == semantic::SVRangeSelectionKind::IndexedDown) ||
        (!descending &&
         selectionKind == semantic::SVRangeSelectionKind::IndexedUp);
    if (baseNamesHighBit && *resultWidth > elementWidth) {
      Value adjustment = createKnownOffset(*resultWidth - elementWidth);
      address.dynamicLow = subtract(address.dynamicLow, adjustment);
    }
  }
  // IEEE 1800-2023 11.5.1: a select wider than the value it addresses is
  // always partially out of range. Padding the value with that many
  // out-of-range bits on either side gives every position the select can name
  // a window inside the padded value, so the caller reads x out of the padding
  // and discards whatever a write leaves there.
  if (pad && *resultWidth > *sourceWidth && address.dynamicLow &&
      !address.padding) {
    address.padding = *resultWidth;
    unsigned arithmeticWidth =
        *sim::getPackedWidth(address.dynamicLow.getType());
    Value shift = createKnownIndex(address.dynamicLow.getType(),
                                   APInt(arithmeticWidth, address.padding));
    address.dynamicLow = add(address.dynamicLow, shift);
  }
  return address;
}

FailureOr<Value> UnitLowering::padSelectionWindow(Value scalar,
                                                  uint64_t padding,
                                                  Location location) {
  std::optional<unsigned> width = sim::getPackedWidth(scalar.getType());
  if (!width || padding > std::numeric_limits<unsigned>::max() / 2 ||
      *width > std::numeric_limits<unsigned>::max() - 2 * padding) {
    emitError(location) << "part-select window is too wide to pad";
    return failure();
  }
  auto paddedWidth = static_cast<unsigned>(*width + 2 * padding);
  auto planeType = IntegerType::get(function.getContext(), paddedWidth);
  auto lowBit = builder.getI64IntegerAttr(static_cast<int64_t>(padding));
  if (isa<sim::LogicType>(scalar.getType())) {
    // Every padding bit is out of range, which reads as x.
    Type paddedType = sim::LogicType::get(function.getContext(), paddedWidth);
    Value unknown = sim::SimLogicConstantOp::create(
        builder, location, paddedType, builder.getIntegerAttr(planeType, 0),
        builder.getIntegerAttr(planeType, APInt::getAllOnes(paddedWidth)));
    return sim::SimLogicInsertOp::create(builder, location, paddedType, unknown,
                                         scalar, lowBit)
        .getResult();
  }
  // A two-state value has no x, so an out-of-range read of one is zero.
  Value zero = arith::ConstantOp::create(builder, location, planeType,
                                         builder.getIntegerAttr(planeType, 0));
  Value low = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        lowBit);
  return sim::SimBitsDynInsertOp::create(builder, location, planeType, zero,
                                         scalar, low)
      .getResult();
}

FailureOr<Value> UnitLowering::unpadSelectionWindow(Value padded,
                                                    uint64_t padding,
                                                    Type scalarType,
                                                    Location location) {
  auto lowBit = builder.getI64IntegerAttr(static_cast<int64_t>(padding));
  if (auto logic = dyn_cast<sim::LogicType>(scalarType))
    return sim::SimLogicExtractOp::create(builder, location, logic, padded,
                                          lowBit)
        .getResult();
  auto integer = dyn_cast<IntegerType>(scalarType);
  auto paddedInteger = dyn_cast<IntegerType>(padded.getType());
  if (!integer || !paddedInteger) {
    emitError(location) << "part-select window is not a packed value";
    return failure();
  }
  Value amount = arith::ConstantOp::create(
      builder, location, paddedInteger,
      builder.getIntegerAttr(paddedInteger, static_cast<int64_t>(padding)));
  Value shifted = arith::ShRUIOp::create(builder, location, padded, amount);
  return arith::TruncIOp::create(builder, location, integer, shifted)
      .getResult();
}

FailureOr<SmallVector<Value>> UnitLowering::unpackedSliceIndices(
    semantic::SVRangeSelectExpressionOp range, ArrayRef<Operation *> bounds,
    sim::UnpackedArrayType source, unsigned count, Location location) {
  unsigned width = 65;
  for (auto *bound : bounds) {
    auto type = getNormalizedSemanticType(bound);
    if (failed(type) || !sim::getPackedWidth(*type))
      return failure();
    width = std::max(width, *sim::getPackedWidth(*type) + 2);
  }
  auto indexType = IntegerType::get(function.getContext(), width);
  // IEEE 1800-2023 7.4.6: a bound with an X or Z bit makes the slice invalid,
  // so that every element is read as the nonexistent-entry value and written
  // as no operation, as for a slice out of the array's range.
  Value known;
  auto lowerIndex = [&](Operation *index) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(index);
    if (failed(value))
      return failure();
    FailureOr<Value> scalar =
        toPackedScalar(*value, getSemanticLocation(index));
    if (failed(scalar))
      return failure();
    if (isa<sim::LogicType>((*scalar).getType())) {
      Value boundKnown = splitKnownBits(*scalar, location).second;
      known = known
                  ? arith::AndIOp::create(builder, location, known, boundKnown)
                        .getResult()
                  : boundKnown;
    }
    return convert(*scalar, indexType, isSignedNode(index),
                   getSemanticLocation(index));
  };
  FailureOr<Value> base = lowerIndex(bounds.front());
  if (failed(base))
    return failure();
  semantic::SVRangeSelectionKind kind = range.getSelectionKind();
  Value ascends;
  if (kind == semantic::SVRangeSelectionKind::Simple) {
    FailureOr<Value> second = lowerIndex(bounds.back());
    if (failed(second))
      return failure();
    ascends = arith::CmpIOp::create(builder, location,
                                    arith::CmpIPredicate::slt, *base, *second);
  }
  // IEEE 1800-2017 11.5.1: an indexed part-select grows up (`+:`) or down
  // (`-:`) from its base, and "the msb/lsb ordering of the part-select is the
  // same as the ordering of the vector being indexed" -- which 7.4.6 carries
  // over to slicing an unpacked array. So the result keeps the source array's
  // direction and its first element is the one with the leftmost declared
  // index: a simple range names that element itself, an indexed one names it
  // only when growing away from the base walks the source left to right.
  bool descending = source.getLeft() >= source.getRight();
  bool baseIsFirst = true;
  switch (kind) {
  case semantic::SVRangeSelectionKind::Simple:
    break;
  case semantic::SVRangeSelectionKind::IndexedUp:
    baseIsFirst = !descending;
    break;
  case semantic::SVRangeSelectionKind::IndexedDown:
    baseIsFirst = descending;
    break;
  }

  SmallVector<Value> indices;
  indices.reserve(count);
  for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
    unsigned distance = baseIsFirst ? ordinal : count - 1 - ordinal;
    Value offset =
        arith::ConstantOp::create(builder, location, indexType,
                                  builder.getIntegerAttr(indexType, distance));
    switch (kind) {
    case semantic::SVRangeSelectionKind::Simple:
      indices.push_back(arith::SelectOp::create(
          builder, location, ascends,
          arith::AddIOp::create(builder, location, *base, offset),
          arith::SubIOp::create(builder, location, *base, offset)));
      break;
    case semantic::SVRangeSelectionKind::IndexedUp:
      indices.push_back(
          arith::AddIOp::create(builder, location, *base, offset));
      break;
    case semantic::SVRangeSelectionKind::IndexedDown:
      indices.push_back(
          arith::SubIOp::create(builder, location, *base, offset));
      break;
    }
  }
  if (known) {
    Value outside = arith::ConstantOp::create(
        builder, location, indexType,
        builder.getIntegerAttr(
            indexType, std::max(source.getLeft(), source.getRight()) + 1));
    for (Value &index : indices)
      index = arith::SelectOp::create(builder, location, known, index, outside);
  }
  return indices;
}

FailureOr<UnitLowering::QueueSliceAddress>
UnitLowering::lowerQueueSliceAddress(semantic::SVRangeSelectExpressionOp range,
                                     ArrayRef<Operation *> bounds, Value queue,
                                     Location location) {
  if (bounds.size() != 2 ||
      range.getSelectionKind() != semantic::SVRangeSelectionKind::Simple)
    return failure();
  auto i64 = builder.getI64Type();
  auto constant = [&](int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, i64,
                                     builder.getI64IntegerAttr(value));
  };
  Value zero = constant(0);
  Value one = constant(1);
  Value size = sim::SimContainerSizeOp::create(builder, location, i64, queue);
  Value last = arith::SubIOp::create(builder, location, size, one);

  struct Bound {
    Value value;
    Value known;
  };
  auto lowerBound = [&](Operation *bound) -> FailureOr<Bound> {
    if (isUnboundedEndpoint(bound))
      return Bound{last, arith::ConstantOp::create(builder, location,
                                                   builder.getI1Type(),
                                                   builder.getBoolAttr(true))};
    Value previousPlaceholder = unboundedPlaceholder;
    unboundedPlaceholder = last;
    FailureOr<Value> value = lowerExpression(bound);
    unboundedPlaceholder = previousPlaceholder;
    if (failed(value))
      return failure();
    FailureOr<Value> scalar =
        toPackedScalar(*value, getSemanticLocation(bound));
    if (failed(scalar))
      return failure();
    auto [normalized, known] = splitKnownBits(*scalar, location);
    FailureOr<Value> converted = convertIndexToI64(
        normalized, isSignedNode(bound), getSemanticLocation(bound));
    if (failed(converted))
      return failure();
    return Bound{*converted, known};
  };

  FailureOr<Bound> first = lowerBound(bounds.front());
  FailureOr<Bound> second = lowerBound(bounds.back());
  if (failed(first) || failed(second))
    return failure();
  Value firstNegative = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::slt, first->value, zero);
  Value start = arith::SelectOp::create(builder, location, firstNegative, zero,
                                        first->value);
  Value secondAbove = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, second->value, last);
  Value finish = arith::SelectOp::create(builder, location, secondAbove, last,
                                         second->value);
  Value valid =
      arith::AndIOp::create(builder, location, first->known, second->known);
  Value nonempty = arith::CmpIOp::create(builder, location,
                                         arith::CmpIPredicate::ne, size, zero);
  valid = arith::AndIOp::create(builder, location, valid, nonempty);
  Value startInRange = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::slt, start, size);
  valid = arith::AndIOp::create(builder, location, valid, startInRange);
  Value ordered = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sle, start, finish);
  valid = arith::AndIOp::create(builder, location, valid, ordered);
  Value span = arith::AddIOp::create(
      builder, location,
      arith::SubIOp::create(builder, location, finish, start), one);
  Value count = arith::SelectOp::create(builder, location, valid, span, zero);
  return QueueSliceAddress{start, count, valid};
}

FailureOr<Value> UnitLowering::lowerSequentialContainerIndex(
    Operation *index, Type containerType, Value container, Location location) {
  Value previousPlaceholder = unboundedPlaceholder;
  llvm::scope_exit restorePlaceholder(
      [&] { unboundedPlaceholder = previousPlaceholder; });
  if (isa<sim::QueueType>(containerType) && containsUnboundedLiteral(index)) {
    Value size = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), container);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    unboundedPlaceholder = arith::SubIOp::create(builder, location, size, one);
  }
  if (isUnboundedEndpoint(index)) {
    if (!unboundedPlaceholder)
      return emitError(location)
                 << "unbounded index requires a queue container",
             failure();
    return unboundedPlaceholder;
  }
  FailureOr<Value> lowered = lowerExpression(index);
  if (failed(lowered))
    return failure();
  return toContainerIndex(*lowered, isSignedNode(index), location);
}

/// The longest static prefix of a select in always_comb and always_latch takes
/// the elaborated value of an index, also if a call in it runs with every
/// evaluation (9.2.2.2.1, 11.5.3). Record the bits that this value selects from
/// the operands of a concatenation. Returns false if the operands have to
/// record their own reads.
bool UnitLowering::recordPrefixOfRunTimeIndex(Operation *op) {
  auto kind = function.getEntryKind();
  if ((kind != sim::EntryKind::AlwaysComb &&
       kind != sim::EntryKind::AlwaysLatch) ||
      sensitivityExcluded || selectionRecordsReadWindow ||
      sampleAssertionValues || sampleAssertionDefaults || clockedHistoryRead ||
      !getSelectedAggregate(op) || !hasRuntimePrefixIndex(op))
    return false;
  SmallVector<std::pair<Operation *, StaticReadWindow>> windows;
  auto pieces = mapExpressionBits(op, getPrefixIndex);
  if (!resolvesBits(pieces, op))
    return false;
  for (const BitPiece &piece : pieces) {
    if (!piece.operand || !piece.width || getConstantSpelling(piece.operand))
      continue;
    auto window = getStaticReadWindow(piece.operand, /*nets=*/true);
    if (!window || window->virtualMember)
      return false;
    window->offset += piece.low;
    window->width = piece.width;
    window->toBits |= piece.toBits;
    windows.emplace_back(piece.operand, *window);
  }
  bool netViews = false;
  return llvm::all_of(windows, [&](const auto &entry) {
    return recordOperandWindow(entry.first, entry.second, netViews);
  });
}

FailureOr<Value> UnitLowering::lowerSelection(Operation *op, bool lvalue,
                                              Value selectedBase) {
  bool recordsWindow = !lvalue && recordStaticReadWindow(op);
  if (!lvalue && !recordsWindow) {
    auto selected = readBitPieces(op);
    if (failed(selected) || *selected)
      return selected;
    leaveOutElements(op);
  }
  llvm::SaveAndRestore excluded(
      sensitivityExcluded,
      sensitivityExcluded ||
          (!lvalue && !recordsWindow && recordPrefixOfRunTimeIndex(op)));
  llvm::SaveAndRestore recordsReadWindow(
      selectionRecordsReadWindow, selectionRecordsReadWindow || recordsWindow);
  Location location = getSemanticLocation(op);
  if (auto leafPath = sim::get<sim::metadata::InterconnectLeafPath>(op))
    return lowerReferencedValue(op, leafPath.getValue(), lvalue);
  if (!lvalue) {
    if (sampleAssertionValues && clockedHistoryRead &&
        extractStaticClockedSubelement(op))
      return lowerClockedHistoryOperand(op, location);
    FailureOr<Value> view = lowerStaticNetRead(op);
    if (failed(view) || *view)
      return view;
  }
  SmallVector<Operation *> children = getChildren(op);
  bool element = isa<semantic::SVElementSelectExpressionOp>(op);
  if (children.size() != (element ? 2u : 3u)) {
    unsupported(op) << " (selection arity)";
    return failure();
  }
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  // Borrowed fixed arrays are addressed in place below; ordinary storage and
  // nets keep reading the selected element from the aggregate value. So does
  // a read within an element of a queue, dynamic or associative array:
  // addressing that element in place first stores a container where none is,
  // and cannot when an enclosing index is invalid, where the read returns the
  // default value (IEEE 1800-2023 7.4.6).
  bool fixedArrayElement = false;
  if (element && isBorrowedAggregate(children.front()) &&
      !getConstantSpelling(children.front()) &&
      (lvalue || !selectsContainerElement(children.front()))) {
    FailureOr<Type> baseType = queryNormalizedSemanticType(children.front());
    fixedArrayElement =
        succeeded(baseType) && isa<sim::UnpackedArrayType>(*baseType);
  }
  // A constant select of a built-in net watches its selected window.
  Value selectedNet;
  if (!lvalue && !clockedHistoryRead && !sampleAssertionDefaults &&
      !fixedArrayElement &&
      isa<semantic::SVNamedValueExpressionOp>(children.front()) &&
      !children.front()->hasAttr(clockingVariableAttrName) &&
      llvm::all_of(ArrayRef(children).drop_front(), getConstantSpelling))
    if (auto path =
            children.front()->getAttrOfType<StringAttr>("referenced_path"))
      if (!coverageInputs.lookup(path.getValue()).formal)
        if (Value bound = values.lookup(path.getValue())) {
          if (auto net = dyn_cast<sim::NetType>(bound.getType());
              net && (!sampleAssertionValues ||
                      isa<sim::UnpackedArrayType>(net.getElementType())))
            selectedNet = bound;
        }
  FailureOr<Value> input;
  if (selectedBase) {
    // The element type can name a class local to the selected instance.
    Type container = getReferenceElementType(selectedBase);
    if (!container)
      container = selectedBase.getType();
    if (auto array = dyn_cast<sim::UnpackedArrayType>(container))
      resultType = array.getElementType();
    else if (auto array = dyn_cast<sim::DynamicArrayType>(container))
      resultType = array.getElementType();
    else if (auto queue = dyn_cast<sim::QueueType>(container))
      resultType = queue.getElementType();
    else if (auto assoc = dyn_cast<sim::AssocArrayType>(container))
      resultType = assoc.getElementType();
    else
      return emitError(location)
                 << "cannot index this member through a virtual interface",
             failure();
    input = selectedBase;
  } else if (Value captured =
                 lvalue ? capturedSelectionBases.lookup(op) : Value{}) {
    input = captured;
  } else {
    input = selectedNet
                ? FailureOr<Value>(selectedNet)
                : lowerExpression(
                      children.front(),
                      lvalue || selectsSampledReferences(children.front()) ||
                          fixedArrayElement);
  }
  if (failed(resultType) || failed(input))
    return failure();
  if (continuousProjection && lvalue && !*input)
    return Value{};

  Type sourceValueType = (*input).getType();
  if (Type elementType = getReferenceElementType(*input)) {
    sourceValueType = elementType;
    // Ordinary simulation references have first-class subreference
    // operations below. Managed, formal, and escaping references do not;
    // read their aggregate value before applying an rvalue selection.
    if (!lvalue && !isa<sim::RefType>((*input).getType()) &&
        !(fixedArrayElement && !sampleAssertionValues)) {
      input = loadReference(*input, location);
      if (failed(input))
        return failure();
    }
  } else if (auto net = dyn_cast<sim::NetType>(sourceValueType))
    sourceValueType = net.getElementType();
  else if (auto driver = dyn_cast<sim::DriverType>(sourceValueType))
    sourceValueType = driver.getElementType();

  // The provenance offset of a constant element of an array, if it names one.
  auto constantElementOffset =
      [&]() -> FailureOr<std::optional<std::pair<uint64_t, uint64_t>>> {
    auto index = parseConstantIndex(
        children[1], *getConstantSpelling(children[1]), location);
    if (failed(index))
      return failure();
    auto ordinal = arrayOrdinal(sourceValueType, *index);
    if (!ordinal ||
        sim::getAggregateElementType(sourceValueType, *ordinal) != *resultType)
      return std::optional<std::pair<uint64_t, uint64_t>>{};
    return sim::getAggregateProvenanceSubelement(sourceValueType, *ordinal);
  };
  if (selectedNet) {
    if (sampleAssertionValues &&
        children.front()->hasAttr("talos.current_sampled_value"))
      currentValueReferences.insert(selectedNet);
    std::optional<uint64_t> lowBit;
    if (element &&
        isa<sim::PackedArrayType, sim::UnpackedArrayType>(sourceValueType)) {
      auto offset = constantElementOffset();
      if (failed(offset))
        return failure();
      if (*offset)
        lowBit = (*offset)->first;
    } else if (sim::getPackedWidth(sourceValueType)) {
      FailureOr<PackedSelectionAddress> address =
          lowerPackedSelectionAddress(op, sourceValueType, *resultType);
      if (failed(address))
        return failure();
      if (address->constant && !address->padding)
        lowBit = address->lowBit;
    }
    if (lowBit) {
      Type viewType = getNetViewElementType(
          cast<sim::NetType>(selectedNet.getType()).getElementType(),
          *resultType);
      Value view = sim::SimNetExtractOp::create(
          builder, location, sim::NetType::get(function.getContext(), viewType),
          selectedNet, builder.getI64IntegerAttr(*lowBit));
      recordNetViewSensitivity(view, selectedNet);
      FailureOr<Value> loaded = loadReference(view, location);
      if (failed(loaded) || viewType == *resultType)
        return loaded;
      return convert(*loaded, *resultType, false, location);
    }
    // An unknown or out-of-range constant selects no stable window: read the
    // whole net and apply the ordinary value selection below.
    recordSensitivity(selectedNet);
    input = loadReference(selectedNet, location);
    if (failed(input))
      return failure();
  }

  // Select the physical window of a borrowed fixed array without loading or
  // replacing the entire aggregate for each field access. The path retains
  // the root alias and handles invalid indices using the array's defaults.
  // So does a reference to a fixed array inside a container element or a
  // class property, such as the ref, output or inout actual q[0][1] (13.5).
  if (element && (lvalue || !sampleAssertionValues) &&
      (isBorrowedAggregate(children.front()) ||
       (lvalue && isa<sim::ReferencePathType, sim::ManagedRefType>(
                      (*input).getType()))) &&
      isa<sim::ManagedRefType, sim::ArgumentRefType, sim::ReferencePathType>(
          (*input).getType())) {
    if (auto array = dyn_cast<sim::UnpackedArrayType>(sourceValueType)) {
      if (!lvalue)
        recordArgumentRead(*input);
      auto owner = toArgumentReference(*input, sourceValueType, location);
      auto descriptor =
          describeContainerElement(array.getElementType(), location);
      auto stride = sim::getArrayElementStorageStride(array);
      auto index = lowerExpression(children[1]);
      if (failed(owner) || failed(descriptor) || !stride || failed(index))
        return failure();
      auto normalized =
          toArrayIndex(*index, isSignedNode(children[1]), location);
      if (failed(normalized))
        return failure();
      // An index with an X or Z bit selects no element (IEEE 1800-2023
      // 7.4.6): compare its known bits, and only when it has no other.
      Value position = *normalized;
      Value known;
      if (auto logic = dyn_cast<sim::LogicType>(position.getType())) {
        auto bitsType = builder.getIntegerType(logic.getWidth());
        Value bits =
            sim::SimLogicToBitsOp::create(builder, location, bitsType, position);
        Value exact =
            sim::SimLogicFromBitsOp::create(builder, location, logic, bits);
        Value unknown = sim::SimLogicCaseDifferenceMaskOp::create(
            builder, location, bitsType, position, exact);
        known = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, unknown,
            arith::ConstantOp::create(builder, location, bitsType,
                                      builder.getIntegerAttr(bitsType, 0)));
        position = bits;
      }
      // Array-index normalization keeps an extra bit for unsigned indices.
      // Check the declared bounds before narrowing, so overflow cannot turn an
      // invalid index into a valid element of the borrowed array. The index
      // is wider than 64 bits: sign-extend the bounds, as a negative bound is
      // no index above 2^63.
      int64_t low = std::min(array.getLeft(), array.getRight());
      int64_t high = std::max(array.getLeft(), array.getRight());
      auto indexType = cast<IntegerType>(position.getType());
      auto bound = [&](int64_t value) -> Value {
        return arith::ConstantOp::create(
            builder, location, indexType,
            builder.getIntegerAttr(
                indexType, APInt(indexType.getWidth(),
                                 static_cast<uint64_t>(value), true)));
      };
      Value aboveLow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sge, position, bound(low));
      Value belowHigh = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sle, position, bound(high));
      Value valid =
          arith::AndIOp::create(builder, location, aboveLow, belowHigh);
      if (known)
        valid = arith::AndIOp::create(builder, location, valid, known);
      auto narrowed = convert(position, builder.getI64Type(), true, location);
      if (failed(narrowed))
        return failure();
      Value invalid = arith::ConstantIntOp::create(
          builder, location, low == INT64_MIN ? INT64_MAX : INT64_MIN, 64);
      Value pathIndex =
          arith::SelectOp::create(builder, location, valid, *narrowed, invalid);
      Value selected = sim::SimReferencePathAggregateElementOp::create(
          builder, location,
          sim::ReferencePathType::get(builder.getContext(), *resultType),
          function.getBody().front().getArgument(0), *owner, pathIndex,
          array.getLeft(), array.getRight(), *stride, descriptor->typeID,
          descriptor->kind, descriptor->flags, descriptor->valueSize,
          descriptor->alignment, descriptor->bitWidth,
          builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
          builder.getDenseI32ArrayAttr(descriptor->traceKinds));
      return lvalue ? FailureOr<Value>(selected)
                    : loadReference(selected, location);
    }
  }

  if (!element && isa<sim::QueueType>(sourceValueType) &&
      isa<sim::QueueType>(*resultType)) {
    if (lvalue) {
      unsupported(op) << " (queue slice lvalue)";
      return failure();
    }
    auto range = cast<semantic::SVRangeSelectExpressionOp>(op);
    if (range.getSelectionKind() != semantic::SVRangeSelectionKind::Simple) {
      unsupported(op) << " (indexed queue slice)";
      return failure();
    }
    Value container = *input;
    if (isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType,
            sim::ReferencePathType>(container.getType())) {
      FailureOr<Value> loaded = loadReference(container, location);
      if (failed(loaded))
        return failure();
      container = *loaded;
    }
    recordContainerSizeRead(container, location);
    FailureOr<QueueSliceAddress> address = lowerQueueSliceAddress(
        range, ArrayRef(children).drop_front(), container, location);
    if (failed(address))
      return failure();
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));

    auto resultQueue = cast<sim::QueueType>(*resultType);
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(resultQueue.getElementType(), location);
    if (failed(descriptor))
      return failure();
    uint64_t bound =
        resultQueue.getBound() ? resultQueue.getBound() : UINT64_MAX;
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, zero, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        sim::ContainerKind::Queue, bound);

    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header, ValueRange{zero});
    setCurrent(header);
    Value ordinal = header->getArgument(0);
    Value inRange = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, ordinal, address->count);
    cf::CondBranchOp::create(builder, location, inRange, body, ValueRange{},
                             exit, ValueRange{});
    setCurrent(body);
    Value index =
        arith::AddIOp::create(builder, location, address->start, ordinal);
    Type sourceElement = cast<sim::QueueType>(sourceValueType).getElementType();
    Value value = sim::SimContainerReadOp::create(
        builder, location, sourceElement, container, index);
    FailureOr<Value> converted =
        convert(value, resultQueue.getElementType(), false, location);
    if (failed(converted))
      return failure();
    sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                     *converted);
    Value next = arith::AddIOp::create(builder, location, ordinal, one);
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    setCurrent(exit);
    return result;
  }

  if (!element && isa<sim::UnpackedArrayType>(sourceValueType) &&
      isa<sim::UnpackedArrayType>(*resultType)) {
    if (lvalue) {
      unsupported(op) << " (unpacked array slice lvalue)";
      return failure();
    }
    auto range = cast<semantic::SVRangeSelectExpressionOp>(op);
    auto resultArray = cast<sim::UnpackedArrayType>(*resultType);
    Value aggregate = *input;
    if (isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType,
            sim::ReferencePathType>(aggregate.getType())) {
      FailureOr<Value> loaded = loadReference(aggregate, location);
      if (failed(loaded))
        return failure();
      aggregate = *loaded;
    }
    auto sourceArray = cast<sim::UnpackedArrayType>(sourceValueType);
    unsigned count = sim::getAggregateNumElements(resultArray);
    FailureOr<SmallVector<Value>> indices = unpackedSliceIndices(
        range, ArrayRef(children).drop_front(), sourceArray, count, location);
    if (failed(indices))
      return failure();
    SmallVector<Value> elements;
    elements.reserve(count);
    for (Value index : *indices) {
      Value elementValue = readArrayElement(
          aggregate, index, sourceArray.getElementType(), location);
      FailureOr<Value> converted =
          convert(elementValue, resultArray.getElementType(), false, location);
      if (failed(converted))
        return failure();
      elements.push_back(*converted);
    }
    return sim::SimAggregateConstructOp::create(builder, location, *resultType,
                                                elements)
        .getResult();
  }

  if (element) {
    if (auto array = dyn_cast<sim::AssocArrayType>(sourceValueType)) {
      Value container = *input;
      bool isReference =
          isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType,
              sim::ReferencePathType>(container.getType());
      Value invalidAssocKey;
      if (isReference) {
        // Selecting inside a missing entry for a reference creates the entry
        // with its defaults (IEEE 1800-2023 7.8.7, 7.9.11, 13.5.2).
        FailureOr<Value> loaded =
            lvalue
                ? loadOwningContainer(container, location, &invalidAssocKey)
                : loadReference(container, location);
        if (failed(loaded))
          return failure();
        container = *loaded;
      }
      auto site = sim::get<sim::metadata::AssocReadSite>(op);
      if (!lvalue && speculativeReadCounts) {
        // IEEE 1800-2023 7.8.6, 18.5.12: a read excluded by its guard neither
        // warns nor builds default containers; an included read warns on a
        // miss directly in one lookup.
        bool needsDefaults = holdsContainerDefault(*resultType);
        Block *readBlock = addBlock();
        Block *skipBlock = addBlock();
        Block *next = addBlock();
        Value entry = next->addArgument(*resultType, location);
        Value present =
            needsDefaults
                ? Value(next->addArgument(builder.getI1Type(), location))
                : Value{};
        cf::CondBranchOp::create(builder, location, speculativeReadCounts,
                                 readBlock, ValueRange{}, skipBlock,
                                 ValueRange{});
        setCurrent(skipBlock);
        Value dummy = sim::isAggregateType(*resultType)
                          ? Value(sim::SimAggregateDefaultOp::create(
                                builder, location, *resultType))
                          : isa<sim::EventType>(*resultType)
                                ? Value(sim::SimEventNullOp::create(
                                      builder, location, *resultType))
                                : createDefaultValue(builder, location,
                                                     *resultType);
        if (!dummy)
          return failure();
        if (needsDefaults) {
          Value skipDefault =
              arith::ConstantIntOp::create(builder, location, 1, 1);
          cf::BranchOp::create(builder, location, next,
                               ValueRange{dummy, skipDefault});
        } else {
          cf::BranchOp::create(builder, location, next, ValueRange{dummy});
        }
        setCurrent(readBlock);
        FailureOr<Value> convertedKey =
            lowerAssocKey(children[1], array, location);
        FailureOr<Value> materialized =
            succeeded(convertedKey) ? ensureAssocArray(container, location)
                                    : FailureOr<Value>(failure());
        if (failed(convertedKey) || failed(materialized))
          return failure();
        container = *materialized;
        recordContainerSizeRead(container, location);
        if (needsDefaults) {
          auto read = sim::SimAssocTryReadOp::create(
              builder, location, *resultType, builder.getI1Type(), container,
              *convertedKey, /*quiet=*/false);
          if (site)
            sim::set<sim::metadata::AssocReadSite>(read, site);
          cf::BranchOp::create(builder, location, next,
                               ValueRange{read.getValue(), read.getPresent()});
        } else {
          auto read = sim::SimAssocReadOp::create(
              builder, location, *resultType, container, *convertedKey,
              /*quiet=*/false);
          if (site)
            sim::set<sim::metadata::AssocReadSite>(read, site);
          cf::BranchOp::create(builder, location, next,
                               ValueRange{read.getResult()});
        }
        setCurrent(next);
        if (!needsDefaults)
          return entry;
        Value value = chooseStoredContainers(
            entry, [present]() { return present; },
            /*testsContainer=*/false, *resultType, {}, location);
        if (!value)
          return failure();
        return value;
      }
      FailureOr<Value> convertedKey =
          lowerAssocKey(children[1], array, location);
      FailureOr<Value> materialized =
          succeeded(convertedKey) ? ensureAssocArray(container, location)
                                  : FailureOr<Value>(failure());
      if (failed(convertedKey) || failed(materialized))
        return failure();
      if (lvalue) {
        if (!isReference)
          return emitError(location)
                     << "associative element lvalue has no owning storage",
                 failure();
        Value wasNull = sim::SimManagedIsNullOp::create(
            builder, location, builder.getI1Type(), container);
        Value shouldPublish = wasNull;
        if (invalidAssocKey) {
          Value trueConst = arith::ConstantOp::create(
              builder, location, builder.getI1Type(), builder.getBoolAttr(true));
          Value validAssocKey = arith::XOrIOp::create(
              builder, location, invalidAssocKey, trueConst);
          shouldPublish =
              arith::AndIOp::create(builder, location, wasNull, validAssocKey);
        }
        Block *publish = addBlock();
        Block *existing = addBlock();
        Block *ready = addBlock();
        ready->addArgument(sourceValueType, location);
        cf::CondBranchOp::create(builder, location, shouldPublish, publish,
                                 ValueRange{}, existing, ValueRange{});
        setCurrent(publish);
        if (failed(publishContainer(*input, *materialized, location)))
          return failure();
        FailureOr<Value> published = loadReference(*input, location);
        if (failed(published))
          return failure();
        Value stillNull = sim::SimManagedIsNullOp::create(
            builder, location, builder.getI1Type(), *published);
        cf::CondBranchOp::create(builder, location, stillNull, existing,
                                 ValueRange{}, ready, ValueRange{*published});
        setCurrent(existing);
        cf::BranchOp::create(builder, location, ready,
                             ValueRange{*materialized});
        setCurrent(ready);
        recordContainerSource(ready->getArgument(0), container);
        container = ready->getArgument(0);
        if (!lvalue && isa<sim::ArgumentRefType>((*input).getType()))
          recordSensitivity(*input);
        FailureOr<Value> owner =
            toArgumentReference(*input, sourceValueType, location);
        if (failed(owner))
          return failure();
        Type pathType =
            sim::ReferencePathType::get(function.getContext(), *resultType);
        return sim::SimReferencePathAssocOp::create(
                   builder, location, pathType,
                   function.getBody().front().getArgument(0), container,
                   *convertedKey, *owner)
            .getResult();
      }
      container = *materialized;
      recordContainerSizeRead(container, location);
      if (!holdsContainerDefault(*resultType)) {
        auto read = sim::SimAssocReadOp::create(builder, location, *resultType,
                                                container, *convertedKey,
                                                /*quiet=*/readsSpeculatively);
        if (site)
          sim::set<sim::metadata::AssocReadSite>(read, site);
        return read.getResult();
      }
      // IEEE 1800-2023 7.8.6, 7.9.11: try_read yields the entry or explicit
      // user default (suppressing X/Z key warnings when a default is set) and
      // reports whether one supplied the value. Construct fresh container
      // defaults only on a miss.
      auto read = sim::SimAssocTryReadOp::create(
          builder, location, *resultType, builder.getI1Type(), container,
          *convertedKey, /*quiet=*/readsSpeculatively);
      if (site)
        sim::set<sim::metadata::AssocReadSite>(read, site);
      Value value = chooseStoredContainers(
          read.getValue(), [present = read.getPresent()]() { return present; },
          /*testsContainer=*/false, *resultType, {}, location);
      if (!value)
        return failure();
      return value;
    }
  }

  if (element && isa<sim::DynamicArrayType, sim::QueueType>(sourceValueType)) {
    Value container = *input;
    bool isReference =
        isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType,
            sim::ReferencePathType>(container.getType());
    Value invalidAssocKey;
    if (isReference) {
      // As above. `$` in the index is the last element of the new entry's.
      FailureOr<Value> loaded =
          lvalue ? loadOwningContainer(container, location, &invalidAssocKey)
                 : loadReference(container, location);
      if (failed(loaded))
        return failure();
      container = *loaded;
    }
    FailureOr<Value> resolvedIndex = lowerSequentialContainerIndex(
        children[1], sourceValueType, container, location);
    if (failed(resolvedIndex))
      return failure();
    if (lvalue) {
      if (!isReference)
        return emitError(location)
                   << "container element lvalue has no owning storage",
               failure();
      FailureOr<Value> materialized =
          ensureSequentialContainer(container, location);
      if (failed(materialized))
        return failure();
      Value wasNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), container);
      Value shouldPublish = wasNull;
      if (invalidAssocKey) {
        Value trueConst = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(true));
        Value validAssocKey = arith::XOrIOp::create(
            builder, location, invalidAssocKey, trueConst);
        shouldPublish =
            arith::AndIOp::create(builder, location, wasNull, validAssocKey);
      }
      Block *publish = addBlock();
      Block *existing = addBlock();
      Block *ready = addBlock();
      ready->addArgument(sourceValueType, location);
      cf::CondBranchOp::create(builder, location, shouldPublish, publish,
                               ValueRange{}, existing, ValueRange{});
      setCurrent(publish);
      if (failed(publishContainer(*input, *materialized, location)))
        return failure();
      FailureOr<Value> published = loadReference(*input, location);
      if (failed(published))
        return failure();
      Value stillNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *published);
      cf::CondBranchOp::create(builder, location, stillNull, existing,
                               ValueRange{}, ready, ValueRange{*published});
      setCurrent(existing);
      cf::BranchOp::create(builder, location, ready,
                           ValueRange{*materialized});
      setCurrent(ready);
      Value owner = ready->getArgument(0);
      recordContainerSource(owner, container);
      Type pathType =
          sim::ReferencePathType::get(function.getContext(), *resultType);
      if (!lvalue && isa<sim::ArgumentRefType>((*input).getType()))
        recordSensitivity(*input);
      FailureOr<Value> ownerReference =
          toArgumentReference(*input, sourceValueType, location);
      if (failed(ownerReference))
        return failure();
      return sim::SimReferencePathIndexOp::create(
                 builder, location, pathType,
                 function.getBody().front().getArgument(0), owner,
                 *resolvedIndex, *ownerReference)
          .getResult();
    }
    recordContainerSizeRead(container, location);
    return readContainerElement(container, *resolvedIndex, *resultType,
                                location);
  }

  if (isa<sim::StringType>(sourceValueType)) {
    if (lvalue) {
      unsupported(op)
          << " (a string character select is not a legal ref actual under "
             "IEEE 1800-2017 13.5.2)";
      return failure();
    }
    if (!element) {
      unsupported(op) << " (string range selection)";
      return failure();
    }
    FailureOr<Value> index = lowerExpression(children[1]);
    if (failed(index))
      return failure();
    // A string index is the int argument of getc (6.16.3).
    FailureOr<Value> index64 =
        toIntegerArgumentIndex(*index, children[1], location);
    if (failed(index64))
      return failure();
    Value byte = sim::SimStringGetcOp::create(
        builder, location, builder.getI8Type(), *input, *index64);
    return convert(byte, *resultType, false, location);
  }

  // A built-in net is represented by one flat descriptor. IEEE 1800-2017
  // 11.5.1 makes a bit-select of a packed net one window of that descriptor;
  // the exact fixed unpacked-array element case below can likewise name its
  // flattened window. A select that only needs a value instead reads the whole
  // net and selects from the aggregate value it read.
  bool netAggregateSelect =
      element && isa<sim::NetType>((*input).getType()) &&
      isa<sim::PackedArrayType, sim::UnpackedArrayType>(sourceValueType);
  if (netAggregateSelect && !lvalue) {
    input = loadReference(*input, location);
    if (failed(input))
      return failure();
    netAggregateSelect = false;
  }

  // IEEE 1800-2017 10.6.2 permits force/release of a built-in net, and an
  // in-range constant selection of a fixed unpacked net array names one such
  // net element. Keep that identity as a direct view into the flattened net
  // descriptor. The executable handle must be static: an unknown,
  // out-of-range, or nonconstant unpacked index does not identify one stable
  // descriptor window.
  if (netAggregateSelect && isa<sim::UnpackedArrayType>(sourceValueType)) {
    std::optional<StringRef> spelling =
        getElaboratedConstantSpelling(children[1]);
    if (!spelling) {
      emitError(location)
          << "an addressable fixed net-array selection requires a constant "
             "index";
      return failure();
    }
    auto index = parseConstantIndex(children[1], *spelling, location);
    if (failed(index))
      return failure();
    if (!*index) {
      emitError(location)
          << "an addressable fixed net-array selection requires a known index";
      return failure();
    }
    auto ordinal = arrayOrdinal(sourceValueType, *index);
    if (!ordinal) {
      emitError(location)
          << "an addressable fixed net-array selection requires an in-range "
             "index";
      return failure();
    }
    auto subelement =
        sim::getAggregateProvenanceSubelement(sourceValueType, *ordinal);
    if (!subelement ||
        sim::getAggregateElementType(sourceValueType, *ordinal) !=
            *resultType ||
        subelement->first >
            static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
      emitError(location)
          << "fixed net-array element has no executable storage view";
      return failure();
    }
    Type selected = sim::NetType::get(function.getContext(), *resultType);
    return sim::SimNetExtractOp::create(
               builder, location, selected, *input,
               builder.getI64IntegerAttr(subelement->first))
        .getResult();
  }

  // Fixed packed and unpacked arrays remain first-class aggregates. Their
  // dynamic operation consumes a source index, while static views use a
  // declaration-order ordinal.
  if (element && !netAggregateSelect &&
      isa<sim::PackedArrayType, sim::UnpackedArrayType>(sourceValueType)) {
    std::optional<unsigned> ordinal;
    bool delayedArray = continuousProjection && lvalue &&
                        isa<sim::UnpackedArrayType>(sourceValueType);
    auto spelling = delayedArray ? getElaboratedConstantSpelling(children[1])
                                 : getConstantSpelling(children[1]);
    if (spelling) {
      auto index = parseConstantIndex(children[1], *spelling, location);
      if (failed(index))
        return failure();
      ordinal = arrayOrdinal(sourceValueType, *index);
      // A delayed update requires a real storage window. Represent an
      // invalid index as an empty lvalue through enclosing selections
      // (IEEE 1800-2023 7.4.5, lines 9652-9657).
      if (delayedArray && !ordinal)
        return Value{};
    }
    if (ordinal) {
      if (isa<sim::RefType>((*input).getType())) {
        Value selected = sim::SimRefSubelementOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), *resultType), *input,
            builder.getDenseI64ArrayAttr({static_cast<int64_t>(*ordinal)}));
        if (lvalue)
          return selected;
        return loadReference(selected, location);
      }
      if (auto driver = dyn_cast<sim::DriverType>((*input).getType()))
        return sim::SimDriverSubelementOp::create(
                   builder, location,
                   sim::DriverType::get(function.getContext(), *resultType),
                   *input,
                   builder.getDenseI64ArrayAttr(
                       {static_cast<int64_t>(*ordinal)}))
            .getResult();
      return readMember(*input, *ordinal, *resultType, location);
    }

    FailureOr<Value> index = lowerExpression(children[1]);
    if (failed(index))
      return failure();
    FailureOr<Value> widened =
        toArrayIndex(*index, isSignedNode(children[1]), location);
    if (failed(widened))
      return failure();
    // IEEE 1800-2017 16.5.1 recursively evaluates a sampled expression from
    // the sampled values of its arguments.  A dynamic packed subreference has
    // no static state range to snapshot, so sample the whole packed aggregate
    // first and apply the already-sampled index to that value.
    if (!lvalue && sampleAssertionValues &&
        isa<sim::RefType>((*input).getType()) &&
        sim::getPackedWidth(sourceValueType)) {
      FailureOr<Value> aggregate = loadReference(*input, location);
      if (failed(aggregate))
        return failure();
      return sim::SimArrayDynExtractOp::create(builder, location, *resultType,
                                               *aggregate, *widened)
          .getResult();
    }
    if (isa<sim::RefType>((*input).getType())) {
      Value selected = sim::SimRefArrayElementOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), *resultType), *input,
          *widened);
      if (lvalue)
        return selected;
      return loadReference(selected, location);
    }
    if (isa<sim::DriverType>((*input).getType()))
      return sim::SimDriverArrayElementOp::create(
                 builder, location,
                 sim::DriverType::get(function.getContext(), *resultType),
                 *input, *widened)
          .getResult();
    return readArrayElement(*input, *widened, *resultType, location);
  }

  // The nonblocking update of a synchronous drive writes only the bits inside
  // of the value, also when the part-select is wider (11.5.1, 14.16).
  bool overhangs = lvalue && loweringClockingTarget &&
                   isa<sim::RefType, sim::DriverType>((*input).getType());
  FailureOr<PackedSelectionAddress> address = lowerPackedSelectionAddress(
      op, sourceValueType, *resultType, /*constantOnly=*/false,
      /*clipWrite=*/false, /*pad=*/!overhangs);
  if (failed(address))
    return failure();
  Type scalarResultType = address->scalarResultType;
  bool constant = address->constant;
  uint64_t lowBit = address->lowBit;
  Value dynamicLow = address->dynamicLow;

  // A padded window lives in a value, so a select that needs one cannot also
  // hand back a view of the storage it came from.
  if (address->padding &&
      isa<sim::RefType, sim::NetType, sim::DriverType>((*input).getType())) {
    return emitError(location) << "this part-select is wider than the value it "
                                  "selects from; select only bits that exist",
           failure();
  }

  // As above, a dynamically addressed packed subreference cannot identify one
  // canonical sampled state range.  Snapshot the statically addressed base
  // and perform the dynamic extraction on its sampled value.
  if (!lvalue && sampleAssertionValues && !constant &&
      isa<sim::RefType, sim::NetType>((*input).getType())) {
    FailureOr<Value> sampled = loadReference(*input, location);
    if (failed(sampled))
      return failure();
    input = *sampled;
  }

  if (isa<sim::RefType>((*input).getType())) {
    Type selected = sim::RefType::get(function.getContext(), *resultType);
    Value reference;
    if (constant)
      reference =
          sim::SimRefExtractOp::create(builder, location, selected, *input,
                                       builder.getI64IntegerAttr(lowBit));
    else
      reference = sim::SimRefDynExtractOp::create(builder, location, selected,
                                                  *input, dynamicLow);
    if (lvalue)
      return reference;
    // Assertion sampling requests an addressable base even for an rvalue.
    // A constant slice still needs a sampled read, not an escaping lvalue.
    return loadReference(reference, location);
  }
  if (isa<sim::NetType>((*input).getType())) {
    if (!constant) {
      emitError(location)
          << "force and release cannot select bits outside of the net";
      return failure();
    }
    Type viewType = getNetViewElementType(
        cast<sim::NetType>((*input).getType()).getElementType(), *resultType);
    Value view = sim::SimNetExtractOp::create(
        builder, location, sim::NetType::get(function.getContext(), viewType),
        *input, builder.getI64IntegerAttr(lowBit));
    if (lvalue)
      return view;
    FailureOr<Value> loaded = loadReference(view, location);
    if (failed(loaded) || viewType == *resultType)
      return loaded;
    return convert(*loaded, *resultType, false, location);
  }
  if (isa<sim::DriverType>((*input).getType())) {
    Type selected = sim::DriverType::get(function.getContext(), *resultType);
    if (constant)
      return sim::SimDriverExtractOp::create(builder, location, selected,
                                             *input,
                                             builder.getI64IntegerAttr(lowBit))
          .getResult();
    return sim::SimDriverDynExtractOp::create(builder, location, selected,
                                              *input, dynamicLow)
        .getResult();
  }
  FailureOr<Value> scalarInput = toPackedScalar(*input, location);
  if (failed(scalarInput))
    return failure();
  input = *scalarInput;
  if (address->padding) {
    FailureOr<Value> padded =
        padSelectionWindow(*input, address->padding, location);
    if (failed(padded))
      return failure();
    input = *padded;
  }
  if (isa<sim::LogicType>((*input).getType())) {
    auto selected = cast<sim::LogicType>(scalarResultType);
    Value value;
    if (constant)
      value =
          sim::SimLogicExtractOp::create(builder, location, selected, *input,
                                         builder.getI64IntegerAttr(lowBit));
    else
      value = sim::SimLogicDynExtractOp::create(builder, location, selected,
                                                *input, dynamicLow);
    return convert(value, *resultType, false, location);
  }
  auto selected = cast<IntegerType>(scalarResultType);
  auto inputInteger = cast<IntegerType>((*input).getType());
  if (!constant) {
    Value value = sim::SimBitsDynExtractOp::create(builder, location, selected,
                                                   *input, dynamicLow);
    return convert(value, *resultType, false, location);
  }
  Value amount =
      arith::ConstantOp::create(builder, location, inputInteger,
                                builder.getIntegerAttr(inputInteger, lowBit));
  Value shifted = arith::ShRUIOp::create(builder, location, *input, amount);
  Value value = selected == inputInteger
                    ? shifted
                    : Value(arith::TruncIOp::create(builder, location, selected,
                                                    shifted));
  return convert(value, *resultType, false, location);
}

} // namespace talos::simlowering
