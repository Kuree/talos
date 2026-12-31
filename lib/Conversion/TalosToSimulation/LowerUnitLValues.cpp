//===- LowerUnitLValues.cpp - Lower assignments and port lvalues ------===//

#include "LowerUnit.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/SaveAndRestore.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

// Whether a value of `type` is exactly the bits of its storage: it holds no
// handle, event or tag of a tagged unpacked union, which those bits leave out.
static bool holdsOnlyBits(Type type) {
  if (sim::getPackedWidth(type) || isa<Float32Type, Float64Type>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return holdsOnlyBits(array.getElementType());
  auto choice = dyn_cast<sim::UnpackedUnionType>(type);
  if (!isa<sim::UnpackedStructType>(type) && (!choice || choice.getIsTagged()))
    return false;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (!holdsOnlyBits(sim::getAggregateElementType(type, index)))
      return false;
  return true;
}

// An untagged union that views the storage of the unpacked type `type` as one
// packed value, its member 0. Null for a type without a fixed size.
static sim::UnpackedUnionType getStorageBitsViewType(Type type,
                                                     bool unknownBits = false) {
  std::optional<uint64_t> width = sim::getProvenanceSpan(type);
  if (!width || *width == 0 || *width > IntegerType::kMaxWidth)
    return {};
  MLIRContext *context = type.getContext();
  Builder builder(context);
  unsigned bitWidth = static_cast<unsigned>(*width);
  Type bits = unknownBits || sim::containsFourStateLeaf(type)
                  ? Type(sim::LogicType::get(context, bitWidth))
                  : Type(builder.getIntegerType(bitWidth));
  return sim::UnpackedUnionType::get(
      context,
      builder.getArrayAttr(
          {sim::FieldAttr::get(context, builder.getStringAttr("bits"), bits, 0,
                               0),
           sim::FieldAttr::get(context, builder.getStringAttr("value"), type, 1,
                               0)}),
      false, 0);
}

// The storage of the unpacked value `value` as one packed value.
static Value toStorageBits(OpBuilder &builder, Location location, Value value) {
  sim::UnpackedUnionType view = getStorageBitsViewType(value.getType());
  Value viewed =
      sim::SimUnionConstructOp::create(builder, location, view, value, 1);
  return sim::SimUnionExtractOp::create(
      builder, location, sim::getAggregateElementType(view, 0), viewed, 0);
}

// The value of the unpacked type `type` whose storage holds `bits`.
static Value fromStorageBits(OpBuilder &builder, Location location, Value bits,
                             Type type) {
  Value viewed = sim::SimUnionConstructOp::create(
      builder, location, getStorageBitsViewType(type), bits, 0);
  return sim::SimUnionExtractOp::create(builder, location, type, viewed, 1);
}

static bool isUserNetDriver(Value value) {
  while (value) {
    if (auto argument = dyn_cast<BlockArgument>(value)) {
      auto function =
          dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
      return function && static_cast<bool>(function.getArgAttr(
                             argument.getArgNumber(),
                             sim::metadata::UserNetDriver::getNameStr()));
    }
    Operation *definition = value.getDefiningOp();
    if (auto extract = dyn_cast_or_null<sim::SimDriverExtractOp>(definition))
      value = extract.getInput();
    else if (auto extract =
                 dyn_cast_or_null<sim::SimDriverDynExtractOp>(definition))
      value = extract.getInput();
    else if (auto subelement =
                 dyn_cast_or_null<sim::SimDriverSubelementOp>(definition))
      value = subelement.getInput();
    else if (auto element =
                 dyn_cast_or_null<sim::SimDriverArrayElementOp>(definition))
      value = element.getInput();
    else
      return false;
  }
  return false;
}

bool UnitLowering::drivesDelayedNet(Value driver) {
  while (driver) {
    Operation *definition = driver.getDefiningOp();
    if (auto extract = dyn_cast_or_null<sim::SimDriverExtractOp>(definition)) {
      driver = extract.getInput();
      continue;
    }
    if (auto extract =
            dyn_cast_or_null<sim::SimDriverDynExtractOp>(definition)) {
      driver = extract.getInput();
      continue;
    }
    if (auto subelement =
            dyn_cast_or_null<sim::SimDriverSubelementOp>(definition)) {
      driver = subelement.getInput();
      continue;
    }
    if (auto element =
            dyn_cast_or_null<sim::SimDriverArrayElementOp>(definition)) {
      driver = element.getInput();
      continue;
    }
    auto argument = dyn_cast<BlockArgument>(driver);
    return argument && static_cast<bool>(function.getArgAttrOfType<UnitAttr>(
                           argument.getArgNumber(),
                           sim::metadata::DelayedNet::getNameStr()));
  }
  return false;
}

namespace {

Operation *getSingleRegionRoot(Region &region) {
  if (region.empty() || region.front().empty())
    return nullptr;
  return &region.front().front();
}

/// Whether a dynamic container's element sits under this designator. IEEE
/// 1800-2017 7.5, 7.8, and 7.10 give queues, associative arrays, and dynamic
/// arrays storage the container itself owns, which it hands out only by value,
/// so naming a part of one needs a write that rebuilds the whole element.
bool isContainerElementSubvalue(Operation *expression) {
  SmallVector<Operation *> children = getChildren(expression);
  if (isa<semantic::SVElementSelectExpressionOp>(expression) &&
      children.size() == 2) {
    FailureOr<Type> baseType = queryNormalizedSemanticType(children.front());
    if (succeeded(baseType) &&
        isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
            *baseType))
      return true;
    return isContainerElementSubvalue(children.front());
  }
  if (isa<semantic::SVMemberAccessExpressionOp>(expression) &&
      children.size() == 1)
    return isContainerElementSubvalue(children.front());
  return false;
}

/// Whether a class property sits under this designator. IEEE 1800-2017 8.3
/// makes a property a variable of the object, so a part of one is as
/// assignable as a part of any other variable (7.2 for a structure member,
/// 7.4.6 for an array element). The object's storage is managed and exposes no
/// interior reference of its own, so the write rebuilds the whole property the
/// way a container element's does.
bool isClassPropertySubvalue(Operation *expression) {
  SmallVector<Operation *> children = getChildren(expression);
  // 8.11 lets a method of the owning class name a property without `this`,
  // which the frontend spells as a plain reference to the property rather
  // than as a member access. The storage it names is the same.
  if (isa<semantic::SVNamedValueExpressionOp>(expression))
    return sim::has<sim::metadata::ClassField>(expression);
  if (isa<semantic::SVMemberAccessExpressionOp>(expression) &&
      children.size() == 1) {
    if (sim::has<sim::metadata::ClassField>(expression))
      return true;
    return isClassPropertySubvalue(children.front());
  }
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(expression) &&
      !children.empty())
    return isClassPropertySubvalue(children.front());
  return false;
}

/// Peel the selects that SystemVerilog permits on the destination of a
/// clocking output drive and return the clocking-variable access at their
/// root. IEEE 1800-2023 14.16 allows any `select` of a clockvar, including
/// member selects of a structure. Other lvalue shapes are not clocking drives.
Operation *findClockingOutputRoot(Operation *destination) {
  while (true) {
    if (destination->hasAttr(clockingVariableAttrName))
      return destination;
    auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(destination);
    if (member && member->hasAttr("virtual_interface_clocking"))
      return destination;
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(destination))
      return nullptr;
    SmallVector<Operation *> children = getChildren(destination);
    if (children.empty())
      return nullptr;
    destination = children.front();
  }
}

bool isFourStatePacked(Type type) {
  Type scalar = type ? sim::getPackedScalarType(type) : Type{};
  return scalar && isa<sim::LogicType>(scalar);
}

/// Where the bits a two-state reference names lie in four-state packed
/// storage.
struct FourStateBits {
  /// The member view whose outermost packed aggregate is four-state.
  sim::SimRefSubelementOp member;
  /// How many of the member's indices select unpacked elements above it.
  size_t unpacked = 0;
  /// That aggregate's type, and the referenced bits' offset in it.
  Type aggregate;
  uint64_t low = 0;
  /// Whether a dynamic selection lies between the member and the reference.
  bool dynamic = false;
};

/// A two-state member of a four-state packed aggregate occupies four-state
/// bits, and a write stores known bits there (IEEE 1800-2023 7.2.1, 7.3.1).
/// Returns where the bits of a two-state reference lie when its storage is
/// four-state.
std::optional<FourStateBits> findFourStateBits(Value reference) {
  auto type = dyn_cast<sim::RefType>(reference.getType());
  if (!type || !sim::getPackedWidth(type.getElementType()) ||
      isFourStatePacked(type.getElementType()))
    return std::nullopt;
  FourStateBits bits;
  Value current = reference;
  while (Operation *view = current.getDefiningOp()) {
    if (auto extract = dyn_cast<sim::SimRefExtractOp>(view)) {
      bits.low += extract.getLowBit();
      current = extract.getInput();
      continue;
    }
    if (isa<sim::SimRefDynExtractOp, sim::SimRefArrayElementOp>(view)) {
      bits.dynamic = true;
      current = view->getOperand(0);
      continue;
    }
    auto member = dyn_cast<sim::SimRefSubelementOp>(view);
    if (!member)
      break;
    // The member's packed bits lie in the outermost packed aggregate on its
    // path; any unpacked ones above it hold that aggregate.
    ArrayRef<int64_t> indices = member.getIndices();
    Type parent = member.getInput().getType().getElementType();
    size_t unpacked = 0;
    for (; parent && !sim::getPackedWidth(parent) && unpacked < indices.size();
         ++unpacked)
      parent = sim::getAggregateElementType(parent, indices[unpacked]);
    if (!parent || unpacked == indices.size())
      return std::nullopt;
    Type selected = parent;
    for (int64_t index : indices.drop_front(unpacked)) {
      auto child = sim::getAggregateProvenanceSubelement(selected, index);
      if (!child)
        return std::nullopt;
      bits.low += child->first;
      selected = sim::getAggregateElementType(selected, index);
    }
    if (isFourStatePacked(parent)) {
      bits.member = member;
      bits.unpacked = unpacked;
      bits.aggregate = parent;
      return bits;
    }
    if (unpacked)
      return std::nullopt;
    current = member.getInput();
  }
  return std::nullopt;
}

/// Returns a view of the four-state bits a two-state reference names, a null
/// value when its storage is two-state, or failure when a dynamic selection
/// hides where the bits lie.
FailureOr<Value> viewFourStateBits(OpBuilder &builder, Location location,
                                   Value reference) {
  std::optional<FourStateBits> bits = findFourStateBits(reference);
  if (!bits)
    return Value{};
  if (bits->dynamic)
    return failure();
  MLIRContext *context = builder.getContext();
  Value base = bits->member.getInput();
  if (bits->unpacked)
    base = sim::SimRefSubelementOp::create(
        builder, location, sim::RefType::get(context, bits->aggregate), base,
        builder.getDenseI64ArrayAttr(
            bits->member.getIndices().take_front(bits->unpacked)));
  auto type = sim::LogicType::get(
      context, *sim::getPackedWidth(
                   cast<sim::RefType>(reference.getType()).getElementType()));
  return sim::SimRefExtractOp::create(builder, location,
                                      sim::RefType::get(context, type), base,
                                      builder.getI64IntegerAttr(bits->low))
      .getResult();
}

} // namespace

bool UnitLowering::isClippedDriver(const CapturedLValue &captured) {
  if (captured.kind != CapturedLValue::Kind::Reference)
    return false;
  if (!captured.reference)
    return true;
  auto driver = dyn_cast<sim::DriverType>(captured.reference.getType());
  return driver && sim::getPackedWidth(driver.getElementType()) !=
                       sim::getPackedWidth(captured.type);
}

FailureOr<UnitLowering::CapturedLValue>
UnitLowering::captureLValue(Operation *destination, Location location) {
  CapturedLValue captured;
  captured.semanticNode = destination;
  FailureOr<Type> destinationType = getNormalizedSemanticType(destination);
  if (failed(destinationType))
    return failure();
  if (auto storage = cov::get<cov::FieldStorageType>(destination))
    destinationType = storage.getValue();
  captured.type = *destinationType;

  if (isModportAccess(destination)) {
    ModportAccess binding;
    if (failed(bindModport(destination, binding)))
      return failure();
    llvm::SaveAndRestore active(modport, &binding);
    return captureLValue(getChildren(destination).back(), location);
  }
  Operation *aggregate = getSelectedAggregate(destination);

  if (auto field =
          dyn_cast<semantic::SVMemberAccessExpressionOp>(destination)) {
    auto coverage = captureCovergroupOption(field, location);
    if (failed(coverage))
      return failure();
    if (*coverage)
      return std::move(**coverage);
  }

  // Resolve the whole chain before asking for any references. A gate or
  // module instance can name just one bit of a wider part-select (28.3.6,
  // 23.3.3.5). There is no driver binding for the other operands.
  bool selectsOperands = aggregate && aggregate != destination;
  if (aggregate && sim::getPackedWidth(captured.type)) {
    auto pieces = mapExpressionBits(destination);
    if (resolvesBits(pieces, destination)) {
      captured.kind = CapturedLValue::Kind::Concatenation;
      for (const BitPiece &piece : pieces) {
        assert(piece.count == 1 && "a replication is no destination");
        if (!piece.width) {
          // Even an unselected operand can need an index evaluation or
          // a run-time check (11.3.5).
          if (piece.operand &&
              !isa<semantic::SVNamedValueExpressionOp,
                   semantic::SVHierarchicalValueExpressionOp>(piece.operand) &&
              !llvm::is_contained(
                  {sim::EntryKind::Continuous, sim::EntryKind::PortInitialize,
                   sim::EntryKind::PortInput, sim::EntryKind::PortOutput},
                  function.getEntryKind()) &&
              failed(captureLValue(piece.operand, location)))
            return failure();
          continue;
        }
        CapturedLValue part;
        if (!piece.operand) {
          part.kind = CapturedLValue::Kind::Missing;
          part.type = piece.toBits ? Type(builder.getIntegerType(piece.width))
                                   : bitType(captured.type, piece.width);
        } else {
          auto operand = captureLValue(piece.operand, location);
          if (failed(operand))
            return failure();
          part = captureBits(std::move(*operand), piece.low, piece.width,
                             location);
          if (piece.toBits)
            part = convertToBits(std::move(part));
        }
        part.resultLow = piece.resultLow;
        captured.children.push_back(std::move(part));
      }
      return captured;
    }
  }

  // An unpacked pattern assigns whole elements in declaration order (10.9).
  if (aggregate == destination) {
    if (sim::getPackedWidth(captured.type))
      return emitError(location) << "cannot assign to this packed expression",
             failure();
    captured.kind = CapturedLValue::Kind::AggregateSlice;
    for (Operation *element : getChildren(destination)) {
      Operation *operand = getCopyOutActual(element);
      auto target = captureLValue(operand, location);
      if (failed(target))
        return failure();
      Type type =
          sim::getAggregateElementType(captured.type, captured.children.size());
      if (type && sim::getPackedWidth(type) &&
          !sim::containsFourStateLeaf(type))
        target = convertToBits(std::move(*target));
      captured.children.push_back(std::move(*target));
    }
    if (captured.children.empty() ||
        captured.children.size() != sim::getAggregateNumElements(captured.type))
      return failure();
    return captured;
  }

  if (auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(destination)) {
    SmallVector<Operation *> selection = getChildren(destination);
    FailureOr<Type> baseType =
        selection.empty() ? FailureOr<Type>(failure())
                          : queryNormalizedSemanticType(selection.front());
    auto sourceArray = succeeded(baseType)
                           ? dyn_cast<sim::UnpackedArrayType>(*baseType)
                           : sim::UnpackedArrayType{};
    auto resultArray = dyn_cast<sim::UnpackedArrayType>(*destinationType);
    auto sourceQueue = succeeded(baseType) ? dyn_cast<sim::QueueType>(*baseType)
                                           : sim::QueueType{};
    auto resultQueue = dyn_cast<sim::QueueType>(*destinationType);
    if (selection.size() == 3 && sourceQueue && resultQueue) {
      if (range.getSelectionKind() != semantic::SVRangeSelectionKind::Simple) {
        emitError(location) << "queue slices require a simple range";
        return failure();
      }
      FailureOr<Value> base = lowerExpression(selection.front(), true);
      if (failed(base) || getReferenceElementType(*base) != sourceQueue) {
        emitError(location)
            << "queue slice destination has no owning reference";
        return failure();
      }
      FailureOr<Value> queue = loadReference(*base, location);
      FailureOr<QueueSliceAddress> address =
          succeeded(queue)
              ? lowerQueueSliceAddress(range, ArrayRef(selection).drop_front(),
                                       *queue, location)
              : FailureOr<QueueSliceAddress>(failure());
      if (failed(address))
        return failure();
      CapturedLValue baseCapture;
      baseCapture.semanticNode = selection.front();
      baseCapture.type = sourceQueue;
      baseCapture.reference = *base;
      captured.kind = CapturedLValue::Kind::ContainerSlice;
      captured.container = *queue;
      captured.index = address->start;
      captured.limit = address->count;
      captured.children.push_back(std::move(baseCapture));
      return captured;
    }
    if (selection.size() == 3 && sourceArray && resultArray &&
        selectsOperands) {
      FailureOr<CapturedLValue> base =
          captureLValue(selection.front(), location);
      unsigned count = sim::getAggregateNumElements(resultArray);
      FailureOr<SmallVector<Value>> indices =
          succeeded(base)
              ? unpackedSliceIndices(range, ArrayRef(selection).drop_front(),
                                     sourceArray, count, location)
              : FailureOr<SmallVector<Value>>(failure());
      if (failed(indices))
        return failure();
      captured.kind = CapturedLValue::Kind::AggregateSlice;
      for (auto [ordinal, index] : llvm::enumerate(*indices)) {
        CapturedLValue element;
        element.kind = CapturedLValue::Kind::AggregateDynamicElement;
        element.semanticNode = destination;
        element.type = sim::getAggregateElementType(resultArray, ordinal);
        element.index = index;
        element.children.push_back(*base);
        captured.children.push_back(std::move(element));
      }
      return captured;
    }
    if (selection.size() == 3 && sourceArray && resultArray) {
      FailureOr<Value> base = lowerExpression(selection.front(), true);
      if (failed(base))
        return failure();
      if (continuousProjection && !*base)
        return captured;
      bool reference = isa<sim::RefType>((*base).getType());
      bool driver = isa<sim::DriverType>((*base).getType());
      unsigned count = sim::getAggregateNumElements(resultArray);
      if ((continuousProjection || driver) && (reference || driver)) {
        if (auto spelling = getElaboratedConstantSpelling(selection[1])) {
          auto index = parseConstantIndex(selection[1], *spelling, location);
          if (failed(index))
            return failure();
          captured.kind = CapturedLValue::Kind::AggregateSlice;
          bool down = sourceArray.getLeft() >= sourceArray.getRight();
          auto kind = range.getSelectionKind();
          // Indexed slices keep the array's declaration order.
          if (*index && kind != semantic::SVRangeSelectionKind::Simple &&
              down == (kind == semantic::SVRangeSelectionKind::IndexedUp))
            **index +=
                APInt((**index).getBitWidth(),
                      down ? int64_t(count - 1) : -int64_t(count - 1), true);
          for (unsigned i = 0; i < count; ++i) {
            auto &element = captured.children.emplace_back();
            element.semanticNode = destination;
            element.type = sourceArray.getElementType();
            auto ordinal = arrayOrdinal(sourceArray, *index);
            if (*index) {
              if (down)
                --**index;
              else
                ++**index;
            }
            if (!ordinal)
              continue;
            auto path = builder.getDenseI64ArrayAttr({*ordinal});
            if (driver)
              element.reference = sim::SimDriverSubelementOp::create(
                  builder, location,
                  sim::DriverType::get(function.getContext(), element.type),
                  *base, path);
            else
              element.reference = sim::SimRefSubelementOp::create(
                  builder, location,
                  sim::RefType::get(function.getContext(), element.type), *base,
                  path);
          }
          return captured;
        }
      }
      // A constant slice names its elements statically, as a constant element
      // select does, so that only they count as written (IEEE 1800-2023
      // 9.2.2.2.1, 11.5.3).
      if (reference)
        if (auto first =
                getConstantElement(destination, sourceArray, resultArray)) {
          captured.kind = CapturedLValue::Kind::AggregateSlice;
          for (unsigned i = 0; i < count; ++i) {
            auto &element = captured.children.emplace_back();
            element.semanticNode = destination;
            element.type = sourceArray.getElementType();
            element.reference = sim::SimRefSubelementOp::create(
                builder, location,
                sim::RefType::get(function.getContext(), element.type), *base,
                builder.getDenseI64ArrayAttr({int64_t(*first + i)}));
          }
          return captured;
        }
      FailureOr<SmallVector<Value>> indices =
          unpackedSliceIndices(range, ArrayRef(selection).drop_front(),
                               sourceArray, count, location);
      if (failed(indices))
        return failure();

      captured.kind = CapturedLValue::Kind::AggregateSlice;
      if (!reference && !driver) {
        if (getReferenceElementType(*base) != sourceArray) {
          emitError(location)
              << "unpacked array slice destination has no owning reference";
          return failure();
        }
        CapturedLValue baseCapture;
        baseCapture.semanticNode = selection.front();
        baseCapture.type = sourceArray;
        baseCapture.reference = *base;
        captured.indices = std::move(*indices);
        captured.children.push_back(std::move(baseCapture));
        return captured;
      }
      captured.children.reserve(count);
      for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
        Value index = (*indices)[ordinal];
        Type elementType = sim::getAggregateElementType(resultArray, ordinal);
        CapturedLValue element;
        element.semanticNode = destination;
        element.type = elementType;
        if (reference)
          element.reference = sim::SimRefArrayElementOp::create(
              builder, location,
              sim::RefType::get(function.getContext(), elementType), *base,
              index);
        else
          element.reference = sim::SimDriverArrayElementOp::create(
              builder, location,
              sim::DriverType::get(function.getContext(), elementType), *base,
              index);
        captured.children.push_back(std::move(element));
      }
      return captured;
    }
  }

  if (selectsOperands &&
      isa<semantic::SVMemberAccessExpressionOp>(destination)) {
    Operation *aggregate = getChildren(destination).front();
    FailureOr<Type> baseType = getNormalizedSemanticType(aggregate);
    auto ordinal = destination->getAttrOfType<IntegerAttr>("field_ordinal");
    if (failed(baseType) || !ordinal)
      return failure();
    FailureOr<CapturedLValue> base = captureLValue(aggregate, location);
    if (failed(base))
      return failure();
    if (sim::getPackedWidth(*baseType)) {
      auto window = getStaticSelectWindow(destination);
      if (!window)
        return failure();
      captured.lowBit = window->first;
      return selectCapturedPart(std::move(captured), std::move(*base),
                                location);
    }
    captured.kind = CapturedLValue::Kind::AggregateElement;
    captured.ordinal = ordinal.getValue().getZExtValue();
    captured.children.push_back(std::move(*base));
    return captured;
  }

  if (isa<semantic::SVElementSelectExpressionOp>(destination)) {
    SmallVector<Operation *> selection = getChildren(destination);
    if (selection.size() == 2) {
      FailureOr<Type> baseType = getNormalizedSemanticType(selection.front());
      if (failed(baseType))
        return failure();
      if (isa<sim::DynamicArrayType, sim::QueueType>(*baseType)) {
        FailureOr<CapturedLValue> base =
            captureLValue(selection.front(), location);
        FailureOr<Value> container = succeeded(base)
                                         ? loadCapturedLValue(*base, location)
                                         : FailureOr<Value>(failure());
        FailureOr<Value> index =
            succeeded(container)
                ? lowerSequentialContainerIndex(selection[1], *baseType,
                                                *container, location)
                : FailureOr<Value>(failure());
        if (failed(base) || failed(container) || failed(index))
          return failure();
        captured.kind = CapturedLValue::Kind::ContainerElement;
        captured.container = *container;
        captured.index = *index;
        captured.children.push_back(std::move(*base));
        return captured;
      }
      if (auto array = dyn_cast<sim::AssocArrayType>(*baseType)) {
        FailureOr<CapturedLValue> base =
            captureLValue(selection.front(), location);
        FailureOr<Value> container = succeeded(base)
                                         ? loadCapturedLValue(*base, location)
                                         : FailureOr<Value>(failure());
        if (failed(base) || failed(container))
          return failure();
        // A wildcard key keeps its value as written for the validity check.
        bool wildcard = isa<sim::BoxType>(array.getKeyType());
        Value written;
        FailureOr<Value> convertedKey = failure();
        if (wildcard) {
          FailureOr<Value> key = lowerExpression(selection[1]);
          if (failed(key))
            return failure();
          written = *key;
          convertedKey =
              convert(written, array.getKeyType(), isSignedNode(selection[1]),
                      location, array.getSignedKey());
        } else {
          convertedKey = lowerAssocKey(selection[1], array, location);
        }
        if (failed(convertedKey))
          return failure();
        captured.kind = CapturedLValue::Kind::AssociativeElement;
        captured.container = *container;
        captured.index = *convertedKey;
        if (wildcard)
          captured.wildcardKey = written;
        captured.children.push_back(std::move(*base));
        return captured;
      }
      if (isa<sim::StringType>(*baseType)) {
        if (auto field = dyn_cast<semantic::SVMemberAccessExpressionOp>(
                selection.front())) {
          auto coverage = captureCovergroupOption(field, location);
          if (failed(coverage))
            return failure();
          if (*coverage) {
            // The int argument of putc (6.16.2).
            auto index = lowerExpression(selection[1]);
            auto normalized =
                succeeded(index)
                    ? toIntegerArgumentIndex(*index, selection[1], location)
                    : FailureOr<Value>(failure());
            if (failed(normalized))
              return failure();
            captured.kind = CapturedLValue::Kind::StringValueCharacter;
            captured.index = *normalized;
            captured.children.push_back(std::move(**coverage));
            return captured;
          }
        }
        // An operand of a modport expression that a variable index names is no
        // one reference: read that string, and write it back (25.5.4).
        if (selectsOperands) {
          FailureOr<CapturedLValue> string =
              captureLValue(selection.front(), location);
          FailureOr<Value> index = lowerExpression(selection[1]);
          if (failed(string) || failed(index))
            return failure();
          FailureOr<Value> position =
              toIntegerArgumentIndex(*index, selection[1], location);
          if (failed(position))
            return failure();
          captured.kind = CapturedLValue::Kind::StringValueCharacter;
          captured.index = *position;
          captured.children.push_back(std::move(*string));
          return captured;
        }
        FailureOr<Value> base = lowerExpression(selection.front(), true);
        FailureOr<Value> index = lowerExpression(selection[1]);
        if (failed(base) || failed(index))
          return failure();
        if (!*base ||
            !isa_and_nonnull<sim::StringType>(getReferenceElementType(*base)))
          return emitError(location)
                     << "a character of this string cannot be written in "
                        "place; assign the whole string instead",
                 failure();
        // str[j] = x is str.putc(j, x), whose index is an int (6.16.2).
        FailureOr<Value> index32 = convert(
            *index, builder.getI32Type(), isSignedNode(selection[1]), location);
        FailureOr<Value> index64 =
            succeeded(index32)
                ? convert(*index32, builder.getI64Type(), /*sourceSigned=*/true,
                          location)
                : FailureOr<Value>(failure());
        if (failed(index64))
          return failure();
        captured.kind = CapturedLValue::Kind::StringCharacter;
        captured.reference = *base;
        captured.index = *index64;
        return captured;
      }

      if (isa<sim::PackedArrayType, sim::UnpackedArrayType>(*baseType) &&
          getConstantSpelling(selection[1]).has_value() &&
          (isContainerElementSubvalue(selection.front()) ||
           isClassPropertySubvalue(selection.front()))) {
        auto index = parseConstantIndex(
            selection[1], *getConstantSpelling(selection[1]), location);
        if (failed(index))
          return failure();
        if (auto ordinal = arrayOrdinal(*baseType, *index)) {
          FailureOr<CapturedLValue> base =
              captureLValue(selection.front(), location);
          if (failed(base))
            return failure();
          captured.kind = CapturedLValue::Kind::AggregateElement;
          captured.ordinal = *ordinal;
          captured.children.push_back(std::move(*base));
          return captured;
        }
      }

      // IEEE 1800-2017 7.4.6 makes one element of an unpacked array an
      // assignment target whether or not the index is constant, and 8.3 makes
      // a class property a variable of the object. Managed storage exposes no
      // stable interior reference, so a variable index reads the whole array,
      // replaces the addressed element, and stores the array back -- the same
      // treatment the constant index above gets.
      if (isa<sim::UnpackedArrayType>(*baseType) &&
          sim::getAggregateElementType(*baseType, 0) == *destinationType &&
          (selectsOperands || isContainerElementSubvalue(selection.front()) ||
           isClassPropertySubvalue(selection.front()))) {
        FailureOr<CapturedLValue> base =
            captureLValue(selection.front(), location);
        FailureOr<Value> index = lowerExpression(selection[1]);
        if (failed(base) || failed(index))
          return failure();
        FailureOr<Value> normalized =
            toArrayIndex(*index, isSignedNode(selection[1]), location);
        if (failed(normalized))
          return failure();
        captured.kind = CapturedLValue::Kind::AggregateDynamicElement;
        captured.index = *normalized;
        captured.children.push_back(std::move(*base));
        return captured;
      }
    }
  }

  SmallVector<Operation *> memberChildren;
  bool virtualInterfaceMember = false;
  if (isa<semantic::SVMemberAccessExpressionOp>(destination)) {
    memberChildren = getChildren(destination);
    // Only classify the receiver: normalizing it would diagnose receivers that
    // have no value type, such as a coverpoint whose option is assigned.
    if (memberChildren.size() == 1)
      if (auto receiverType =
              memberChildren.front()->getAttrOfType<TypeAttr>("semantic_type"))
        virtualInterfaceMember =
            isa<semantic::VirtualInterfaceType, sim::VirtualInterfaceType>(
                receiverType.getValue());
  }
  if (isa<semantic::SVMemberAccessExpressionOp>(destination) &&
      !sim::has<sim::metadata::ClassField>(destination) &&
      !sim::has<sim::metadata::StaticClassProperty>(destination) &&
      !virtualInterfaceMember) {
    ArrayRef<Operation *> members = memberChildren;
    auto ordinalAttr = destination->getAttrOfType<IntegerAttr>("field_ordinal");
    if (members.size() != 1 || !ordinalAttr ||
        ordinalAttr.getValue().isNegative() ||
        ordinalAttr.getValue().getActiveBits() > 32)
      return failure();
    FailureOr<Type> memberBaseType = getNormalizedSemanticType(members.front());
    if (failed(memberBaseType))
      return failure();
    auto unpackedUnion = dyn_cast<sim::UnpackedUnionType>(*memberBaseType);
    // A field of a borrowed struct is written through its aggregate window.
    // Fields of owned storage and container elements keep the structured
    // read-modify-write below.
    if (isa<sim::UnpackedStructType>(*memberBaseType) &&
        isBorrowedAggregate(members.front())) {
      FailureOr<Value> reference = lowerExpression(destination, true);
      if (failed(reference) ||
          !isa<sim::RefType, sim::DriverType, sim::ManagedRefType,
               sim::ArgumentRefType, sim::ReferencePathType>(
              reference->getType()))
        return failure();
      captured.reference = *reference;
      return captured;
    }
    Value frozenReceiver;
    if (auto named =
            dyn_cast<semantic::SVNamedValueExpressionOp>(members.front())) {
      if (auto node = named->getAttrOfType<IntegerAttr>("node_id"))
        frozenReceiver = nodeLvalues.lookup(node.getValue().getZExtValue());
      if (!frozenReceiver)
        frozenReceiver = lvalues.lookup(named.getReferencedPath());
    }
    bool indirectReference =
        frozenReceiver &&
        isa<sim::ArgumentRefType, sim::ManagedRefType, sim::ReferencePathType>(
            frozenReceiver.getType());
    if (isContainerElementSubvalue(destination) ||
        isClassPropertySubvalue(destination) ||
        sim::isManagedHandleType(*destinationType) || indirectReference ||
        (sim::getPackedWidth(*memberBaseType) &&
         isBorrowedAggregate(members.front())) ||
        (unpackedUnion && !unpackedUnion.getIsTagged())) {
      FailureOr<CapturedLValue> base = captureLValue(members.front(), location);
      if (failed(base))
        return failure();
      Type baseType = base->type;
      unsigned ordinal = ordinalAttr.getValue().getZExtValue();
      // Every member of a packed union holds the union's low bits (IEEE
      // 1800-2023 7.3.1), so a write to one rewrites those bits of the union.
      if (isa<sim::PackedUnionType>(baseType)) {
        if (!sim::getPackedWidth(*destinationType))
          return emitError(location)
                     << "packed union member has no packed width",
                 failure();
        captured.kind = CapturedLValue::Kind::PackedValueSlice;
        captured.lowBit = 0;
        captured.children.push_back(std::move(*base));
        return captured;
      }
      if (sim::getAggregateElementType(baseType, ordinal) != *destinationType)
        return failure();
      captured.kind = CapturedLValue::Kind::AggregateElement;
      captured.ordinal = ordinal;
      captured.children.push_back(std::move(*base));
      return captured;
    }
  }

  // Managed fields, ref formals, and escaping container paths cannot expose a
  // stable interior reference across a safepoint. Capture their packed parent
  // and rebuild it on a blocking write. Ordinary references and drivers keep
  // using the first-class subreference operations in lowerSelection.
  Value capturedBase;
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(destination)) {
    SmallVector<Operation *> selection = getChildren(destination);
    if (!selection.empty()) {
      FailureOr<Type> baseType = queryNormalizedSemanticType(selection.front());
      if (succeeded(baseType) && sim::getPackedWidth(*baseType) &&
          sim::getPackedWidth(*destinationType)) {
        FailureOr<CapturedLValue> base =
            captureLValue(selection.front(), location);
        if (failed(base))
          return failure();
        bool driver =
            base->reference && isa<sim::DriverType>(base->reference.getType());
        bool view = base->kind == CapturedLValue::Kind::Reference &&
                    (!base->reference || driver ||
                     (continuousProjection &&
                      isa<sim::RefType>(base->reference.getType())));
        FailureOr<PackedSelectionAddress> address = PackedSelectionAddress{};
        if (view)
          address = lowerPackedSelectionAddress(
              destination, *baseType, *destinationType, /*constantOnly=*/true,
              /*clipWrite=*/true);
        if (failed(address))
          return failure();
        // A net has no driver for the bits outside of it, so a constant select
        // that reaches past the net drives only the bits inside (11.5.1).
        bool partial =
            address->constant && address->selectedWidth &&
            address->selectedWidth != *sim::getPackedWidth(*destinationType);
        if (view &&
            (continuousProjection || partial || isClippedDriver(*base))) {
          if (!address->constant) {
            emitError(location)
                << "delayed continuous assignment requires a constant select";
            return failure();
          }
          // Keep the original type for assignment conversion and concatenation
          // widths. Only the final store uses the narrower reference.
          if (!address->selectedWidth || !base->reference)
            return captured;
          auto reference = base->reference;
          Type storage =
              driver
                  ? cast<sim::DriverType>(reference.getType()).getElementType()
                  : getReferenceElementType(reference);
          uint64_t begin = std::max<uint64_t>(address->lowBit, base->sourceLow);
          uint64_t end = std::min<uint64_t>(
              address->lowBit + address->selectedWidth,
              uint64_t(base->sourceLow) + *sim::getPackedWidth(storage));
          if (begin >= end) {
            // A view past the end of the driver drives nothing.
            if (driver && !continuousProjection &&
                *sim::getPackedWidth(*destinationType) <=
                    *sim::getPackedWidth(storage)) {
              Value past = arith::ConstantIntOp::create(
                  builder, location, *sim::getPackedWidth(storage), 64);
              captured.reference = sim::SimDriverDynExtractOp::create(
                  builder, location,
                  sim::DriverType::get(function.getContext(), *destinationType),
                  reference, past);
            }
            return captured;
          }
          uint64_t offset = begin - base->sourceLow;
          unsigned width = end - begin;
          Type scalar = address->scalarResultType;
          Type part =
              width == *sim::getPackedWidth(*destinationType) ? *destinationType
              : isa<sim::LogicType>(scalar)
                  ? Type(sim::LogicType::get(function.getContext(), width))
                  : Type(builder.getIntegerType(width));
          captured.sourceLow = address->sourceLow + begin - address->lowBit;
          if (driver)
            captured.reference = sim::SimDriverExtractOp::create(
                builder, location,
                sim::DriverType::get(function.getContext(), part), reference,
                offset);
          else
            captured.reference = sim::SimRefExtractOp::create(
                builder, location,
                sim::RefType::get(function.getContext(), part), reference,
                offset);
          return captured;
        }
        // A select wider than the storage it names reaches outside it, so no
        // subreference describes it. IEEE 1800-2023 11.5.1 keeps only the bits
        // that are in range, which the read-modify-write path below does by
        // discarding the padding it wrote through.
        bool reachesOutsideStorage = *sim::getPackedWidth(*destinationType) >
                                     *sim::getPackedWidth(*baseType);
        bool hasDirectView =
            base->kind == CapturedLValue::Kind::Reference &&
            isa<sim::RefType, sim::DriverType>(base->reference.getType()) &&
            !(reachesOutsideStorage &&
              isa<sim::RefType>(base->reference.getType()));
        if (hasDirectView) {
          Operation *root = base->semanticNode;
          auto nodeID = root ? root->getAttrOfType<IntegerAttr>("node_id")
                             : IntegerAttr{};
          auto plan =
              nodeID
                  ? timingPathMaskedPlans.find(nodeID.getValue().getZExtValue())
                  : timingPathMaskedPlans.end();
          if (plan != timingPathMaskedPlans.end() &&
              plan->second.proceduralStorage)
            hasDirectView = false;
        }
        if (!hasDirectView) {
          FailureOr<PackedSelectionAddress> address =
              lowerPackedSelectionAddress(destination, *baseType,
                                          *destinationType);
          if (failed(address))
            return failure();
          captured.lowBit = address->lowBit;
          captured.index = address->dynamicLow;
          captured.padding = address->padding;
          return selectCapturedPart(std::move(captured), std::move(*base),
                                    location);
        }
        // Select from the base just captured: evaluating it again would call
        // a function in an index of it twice.
        capturedBase = base->reference;
      }
    }
  }

  if (capturedBase)
    capturedSelectionBases[destination] = capturedBase;
  FailureOr<Value> reference = lowerExpression(destination, true);
  if (capturedBase)
    capturedSelectionBases.erase(destination);
  if (failed(reference))
    return failure();
  if (continuousProjection && !*reference)
    return captured; // Empty constant selection, still consumes its RHS bits.
  Type elementType = getReferenceElementType(*reference);
  if (!elementType) {
    if (auto driver = dyn_cast<sim::DriverType>((*reference).getType()))
      elementType = driver.getElementType();
  }
  if (!elementType) {
    emitError(location)
        << "assignment destination is not a reference or driver";
    return failure();
  }
  captured.reference = *reference;
  captured.type = elementType;
  if (auto slice = (*reference).getDefiningOp<sim::SimRefDynExtractOp>()) {
    captured.kind = CapturedLValue::Kind::PackedDynamicSlice;
    captured.reference = slice.getInput();
    captured.index = slice.getLowBit();
  }
  return captured;
}

UnitLowering::PartSelectBounds
UnitLowering::testPartSelect(const CapturedLValue &selection, unsigned width,
                             Block *unknown, Location location) {
  // A dynamic packed reference cannot by itself carry its declaration
  // boundary when its stable handle is global, so an access through it needs
  // the whole selection inside of the value it selects from (IEEE 1800-2023
  // 11.5.1).
  unsigned baseWidth = *sim::getPackedWidth(
      cast<sim::RefType>(selection.reference.getType()).getElementType());
  assert(width != 0 && width <= baseWidth);
  PartSelectBounds bounds;
  bounds.last = baseWidth - width;
  Value known;
  std::tie(bounds.low, known) = splitKnownBits(selection.index, location);
  if (isa<sim::LogicType>(selection.index.getType())) {
    Block *dispatch = addBlock();
    cf::CondBranchOp::create(builder, location, known, dispatch, ValueRange{},
                             unknown, ValueRange{});
    setCurrent(dispatch);
  }
  Value nonnegative = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sge, bounds.low,
      createPartSelectIndex(bounds, 0, location));
  Value atMostLast = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sle, bounds.low,
      createPartSelectIndex(bounds, bounds.last, location));
  bounds.inside =
      arith::AndIOp::create(builder, location, nonnegative, atMostLast);
  return bounds;
}

Value UnitLowering::createPartSelectIndex(const PartSelectBounds &bounds,
                                          int64_t index, Location location) {
  auto type = cast<IntegerType>(bounds.low.getType());
  return arith::ConstantOp::create(
      builder, location, type,
      builder.getIntegerAttr(type, APInt(type.getWidth(),
                                         static_cast<uint64_t>(index),
                                         /*isSigned=*/true)));
}

std::pair<Value, Value>
UnitLowering::selectBoundaryWindow(const CapturedLValue &selection,
                                   const PartSelectBounds &bounds,
                                   unsigned width, Location location) {
  Type base = sim::getPackedScalarType(
      cast<sim::RefType>(selection.reference.getType()).getElementType());
  Type window = isa<sim::LogicType>(base)
                    ? Type(sim::LogicType::get(function.getContext(), width))
                    : Type(builder.getIntegerType(width));
  Value first = createPartSelectIndex(bounds, 0, location);
  Value last = createPartSelectIndex(bounds, bounds.last, location);
  Value below = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::slt, bounds.low, first);
  Value start = arith::SelectOp::create(builder, location, below, first, last);
  Value reference = sim::SimRefDynExtractOp::create(
      builder, location, sim::RefType::get(function.getContext(), window),
      selection.reference, start);
  Value offset = arith::SubIOp::create(builder, location, bounds.low, start);
  return {reference, offset};
}

FailureOr<Value> UnitLowering::loadPartSelect(const CapturedLValue &selection,
                                              Location location) {
  std::optional<unsigned> width = sim::getPackedWidth(selection.type);
  Type scalarType = sim::getPackedScalarType(selection.type);
  if (!width || !scalarType)
    return failure();
  Block *boundary = addBlock();
  PartSelectBounds bounds =
      testPartSelect(selection, *width, boundary, location);
  Block *inside = addBlock();
  Block *resume = addBlock();
  resume->addArgument(selection.type, location);
  cf::CondBranchOp::create(builder, location, bounds.inside, inside,
                           ValueRange{}, boundary, ValueRange{});

  setCurrent(inside);
  Value reference = sim::SimRefDynExtractOp::create(
      builder, location,
      sim::RefType::get(function.getContext(), selection.type),
      selection.reference, bounds.low);
  FailureOr<Value> loaded = loadReference(reference, location);
  if (failed(loaded))
    return failure();
  cf::BranchOp::create(builder, location, resume, ValueRange{*loaded});

  // The extraction gives the bits outside of the value, and every bit for an
  // unknown index, as X or 0.
  setCurrent(boundary);
  auto [window, offset] =
      selectBoundaryWindow(selection, bounds, *width, location);
  FailureOr<Value> bits = loadReference(window, location);
  if (failed(bits))
    return failure();
  Type extracted = (*bits).getType();
  if (auto indexType = dyn_cast<sim::LogicType>(selection.index.getType())) {
    // An index with X or Z minus a known number is unknown.
    Value start =
        arith::SubIOp::create(builder, location, bounds.low, offset);
    Value knownStart = sim::SimLogicFromBitsOp::create(builder, location,
                                                       indexType, start);
    offset = sim::SimLogicBinaryOp::create(builder, location, indexType,
                                           sim::BinaryKind::Sub,
                                           selection.index, knownStart);
  }
  Value clipped =
      isa<sim::LogicType>(extracted)
          ? Value(sim::SimLogicDynExtractOp::create(builder, location,
                                                    extracted, *bits, offset))
          : Value(sim::SimBitsDynExtractOp::create(builder, location, extracted,
                                                   *bits, offset));
  FailureOr<Value> converted =
      convert(clipped, selection.type, false, location);
  if (failed(converted))
    return failure();
  cf::BranchOp::create(builder, location, resume, ValueRange{*converted});
  setCurrent(resume);
  return Value(resume->getArgument(0));
}

/// The index of a part-select where it is a constant without X or Z.
static std::optional<int64_t> getConstantIndex(Value index) {
  APInt value;
  if (auto constant = index.getDefiningOp<sim::SimLogicConstantOp>()) {
    if (!constant.getUnknown().isZero())
      return std::nullopt;
    value = constant.getValue();
  } else if (!matchPattern(index, m_ConstantInt(&value))) {
    return std::nullopt;
  }
  if (value.getSignificantBits() > 32)
    return std::nullopt;
  return value.getSExtValue();
}

Value UnitLowering::extractScalarBits(Value scalar, uint64_t low,
                                      unsigned width, Location location) {
  if (low == 0 && width == sim::getPackedWidth(scalar.getType()))
    return scalar;
  if (isa<sim::LogicType>(scalar.getType()))
    return sim::SimLogicExtractOp::create(
        builder, location, sim::LogicType::get(function.getContext(), width),
        scalar, builder.getI64IntegerAttr(low));
  auto type = cast<IntegerType>(scalar.getType());
  if (low != 0) {
    Value amount = arith::ConstantOp::create(builder, location, type,
                                             builder.getIntegerAttr(type, low));
    scalar = arith::ShRUIOp::create(builder, location, scalar, amount);
  }
  return arith::TruncIOp::create(builder, location,
                                 builder.getIntegerType(width), scalar);
}

static Value viewUnknownStorageBits(OpBuilder &builder, Location location,
                                    Value reference, Type type);

LogicalResult UnitLowering::storePartSelect(const CapturedLValue &selection,
                                            Value value, Value scalar,
                                            Location location, Value delay) {
  unsigned width = *sim::getPackedWidth(selection.type);
  if (std::optional<int64_t> low = getConstantIndex(selection.index)) {
    // The bits inside are known: write them alone, without a load of others.
    int64_t baseWidth = *sim::getPackedWidth(
        cast<sim::RefType>(selection.reference.getType()).getElementType());
    int64_t first = std::max<int64_t>(*low, 0);
    int64_t end = std::min<int64_t>(*low + int64_t(width), baseWidth);
    if (first >= end)
      return success();
    Value part = extractScalarBits(scalar, first - *low, end - first, location);
    Type partType = part.getType();
    CapturedLValue target;
    target.semanticNode = selection.semanticNode;
    target.type = partType;
    target.reference = sim::SimRefExtractOp::create(
        builder, location, sim::RefType::get(function.getContext(), partType),
        selection.reference, builder.getI64IntegerAttr(first));
    return writeCapturedLValue(target, part, /*sourceSigned=*/false,
                               /*nonblocking=*/false, location, delay);
  }
  Block *resume = addBlock();
  PartSelectBounds bounds = testPartSelect(selection, width, resume, location);
  Block *inside = addBlock();
  Block *outside = addBlock();
  cf::CondBranchOp::create(builder, location, bounds.inside, inside,
                           ValueRange{}, outside, ValueRange{});
  auto store = [&](Type type, Value reference, Value stored) {
    CapturedLValue target;
    target.semanticNode = selection.semanticNode;
    target.type = type;
    target.reference = reference;
    if (failed(writeCapturedLValue(target, stored, /*sourceSigned=*/false,
                                   /*nonblocking=*/false, location, delay)))
      return failure();
    emitBranch(resume);
    return success();
  };

  setCurrent(inside);
  // Here the index has no X/Z bits, so its two-state value selects the same
  // bits. Selecting by it lets integer range analysis see the test above and
  // prove the reference contained.
  Value reference = sim::SimRefDynExtractOp::create(
      builder, location,
      sim::RefType::get(function.getContext(), selection.type),
      selection.reference, bounds.low);
  if (failed(store(selection.type, reference, value)))
    return failure();

  setCurrent(outside);
  if (width == 1) {
    emitBranch(resume);
    setCurrent(resume);
    return success();
  }
  // A selection that reaches over one end of the value replaces a part of the
  // first or last `width` bits. The other bits of these keep their value in
  // one store, so nothing that watches them sees a change.
  Value aboveFirst = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, bounds.low,
      createPartSelectIndex(bounds, -int64_t(width), location));
  Value belowLast = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::slt, bounds.low,
      createPartSelectIndex(bounds, int64_t(bounds.last) + width, location));
  Value overlaps =
      arith::AndIOp::create(builder, location, aboveFirst, belowLast);
  Block *boundary = addBlock();
  cf::CondBranchOp::create(builder, location, overlaps, boundary, ValueRange{},
                           resume, ValueRange{});
  setCurrent(boundary);
  auto [window, offset] =
      selectBoundaryWindow(selection, bounds, width, location);
  // The storage of 2-state bits can hold X and Z bits (6.11.2, 7.2.1, 7.3).
  // Those that the selection does not reach stay.
  if (Value storage = viewUnknownStorageBits(builder, location, window,
                                             getReferenceElementType(window)))
    window = storage;
  else if (findFourStateBits(window))
    window = sim::SimRefExtractOp::create(
        builder, location,
        sim::RefType::get(function.getContext(),
                          sim::LogicType::get(function.getContext(), width)),
        window, builder.getI64IntegerAttr(0));
  FailureOr<Value> bits = loadReference(window, location);
  if (failed(bits))
    return failure();
  Type windowType = (*bits).getType();
  Value updated;
  if (isa<sim::LogicType>(windowType)) {
    if (isa<IntegerType>(scalar.getType()))
      scalar = sim::SimLogicFromBitsOp::create(builder, location, windowType,
                                               scalar);
    updated = sim::SimLogicDynInsertOp::create(builder, location, windowType,
                                               *bits, scalar, offset);
  } else {
    updated = sim::SimBitsDynInsertOp::create(builder, location, windowType,
                                              *bits, scalar, offset);
  }
  if (failed(store(windowType, window, updated)))
    return failure();
  setCurrent(resume);
  return success();
}

FailureOr<Value>
UnitLowering::loadCapturedLValue(const CapturedLValue &destination,
                                 Location location) {
  switch (destination.kind) {
  case CapturedLValue::Kind::Missing:
    return createDefaultValue(builder, location, destination.type);
  case CapturedLValue::Kind::CovergroupOption:
    return loadCapturedCovergroupOption(destination, location);
  case CapturedLValue::Kind::StringValueCharacter: {
    auto string = loadCapturedLValue(destination.children.front(), location);
    if (failed(string))
      return failure();
    Value character = sim::SimStringGetcOp::create(
        builder, location, builder.getI8Type(), *string, destination.index);
    return convert(character, destination.type, false, location,
                   isSignedNode(destination.semanticNode));
  }
  case CapturedLValue::Kind::Reference:
    return loadReference(destination.reference, location);
  case CapturedLValue::Kind::PackedDynamicSlice:
    return loadPartSelect(destination, location);
  case CapturedLValue::Kind::PackedValueSlice: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> base =
        loadCapturedLValue(destination.children.front(), location);
    FailureOr<Value> scalar = succeeded(base) ? toPackedScalar(*base, location)
                                              : FailureOr<Value>(failure());
    Type resultScalarType = sim::getPackedScalarType(destination.type);
    if (failed(scalar) || !resultScalarType)
      return failure();
    if (destination.padding) {
      FailureOr<Value> padded =
          padSelectionWindow(*scalar, destination.padding, location);
      if (failed(padded))
        return failure();
      scalar = *padded;
    }
    // Bits of 4-state storage are read as 4-state bits, also for a 2-state
    // member of a packed union, and converted below.
    if (isa<sim::LogicType>((*scalar).getType()))
      resultScalarType = sim::LogicType::get(
          function.getContext(), *sim::getPackedWidth(resultScalarType));
    Value selected;
    if (destination.index) {
      if (isa<sim::LogicType>((*scalar).getType()))
        selected = sim::SimLogicDynExtractOp::create(
            builder, location, resultScalarType, *scalar, destination.index);
      else
        selected = sim::SimBitsDynExtractOp::create(
            builder, location, resultScalarType, *scalar, destination.index);
    } else if (isa<sim::LogicType>((*scalar).getType())) {
      selected = sim::SimLogicExtractOp::create(
          builder, location, resultScalarType, *scalar,
          builder.getI64IntegerAttr(destination.lowBit));
    } else {
      auto inputType = cast<IntegerType>((*scalar).getType());
      Value shifted = *scalar;
      if (destination.lowBit != 0) {
        Value amount = arith::ConstantOp::create(
            builder, location, inputType,
            builder.getIntegerAttr(inputType, destination.lowBit));
        shifted = arith::ShRUIOp::create(builder, location, shifted, amount);
      }
      auto resultType = cast<IntegerType>(resultScalarType);
      selected = resultType == inputType
                     ? shifted
                     : Value(arith::TruncIOp::create(builder, location,
                                                     resultType, shifted));
    }
    return convert(selected, destination.type, false, location,
                   isSignedNode(destination.semanticNode));
  }
  case CapturedLValue::Kind::ContainerElement: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> container =
        loadCapturedLValue(destination.children.front(), location);
    if (failed(container))
      return failure();
    if (!isa<sim::QueueType>((*container).getType()) ||
        !holdsEvent(destination.type))
      return readContainerElement(*container, destination.index,
                                  destination.type, location);
    // IEEE 1800-2023 6.17, 7.10.1: a write to the element after the last one
    // appends it, and each of its events is a new one. A read of it would give
    // null events.
    Value size = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), *container);
    Value exists = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, destination.index, size);
    Block *stored = addBlock();
    Block *missing = addBlock();
    Block *resume = addBlock();
    resume->addArgument(destination.type, location);
    cf::CondBranchOp::create(builder, location, exists, stored, ValueRange{},
                             missing, ValueRange{});
    setCurrent(stored);
    Value element = sim::SimContainerReadOp::create(
        builder, location, destination.type, *container, destination.index);
    cf::BranchOp::create(builder, location, resume, ValueRange{element});
    setCurrent(missing);
    Value created = createDefaultValue(builder, location, destination.type);
    if (!created)
      return failure();
    cf::BranchOp::create(builder, location, resume, ValueRange{created});
    setCurrent(resume);
    return resume->getArgument(0);
  }
  case CapturedLValue::Kind::ContainerSlice: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> queue =
        loadCapturedLValue(destination.children.front(), location);
    auto resultQueue = dyn_cast<sim::QueueType>(destination.type);
    if (failed(queue) || !resultQueue)
      return failure();
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(resultQueue.getElementType(), location);
    if (failed(descriptor))
      return failure();
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    uint64_t bound =
        resultQueue.getBound() ? resultQueue.getBound() : UINT64_MAX;
    Value result = sim::SimContainerCreateOp::create(
        builder, location, destination.type, zero, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        sim::ContainerKind::Queue, bound);
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *done = addBlock();
    cf::BranchOp::create(builder, location, header, ValueRange{zero});
    setCurrent(header);
    Value ordinal = header->getArgument(0);
    Value more =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                              ordinal, destination.limit);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, done,
                             ValueRange{});
    setCurrent(body);
    Value index =
        arith::AddIOp::create(builder, location, destination.index, ordinal);
    Value element = sim::SimContainerReadOp::create(
        builder, location, resultQueue.getElementType(), *queue, index);
    sim::SimContainerWriteOp::create(builder, location, result, ordinal,
                                     element);
    Value next = arith::AddIOp::create(builder, location, ordinal, one);
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    setCurrent(done);
    return result;
  }
  case CapturedLValue::Kind::AssociativeElement: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> container =
        loadCapturedLValue(destination.children.front(), location);
    if (failed(container))
      return failure();
    return loadAssocEntry(*container, destination.index, destination.type,
                          location);
  }
  case CapturedLValue::Kind::AggregateElement: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> aggregate =
        loadCapturedLValue(destination.children.front(), location);
    if (failed(aggregate) ||
        sim::getAggregateElementType((*aggregate).getType(),
                                     destination.ordinal) != destination.type)
      return failure();
    if (auto unionType =
            dyn_cast<sim::UnpackedUnionType>((*aggregate).getType())) {
      // A tagged union member is read only while it is active (11.9). A write
      // that loads it through an invalid index writes nothing (7.4.5).
      if (unionType.getIsTagged()) {
        FailureOr<Value> denotesStorage =
            writingCapturedLValue
                ? capturedLValueDenotesStorage(destination.children.front(),
                                               location)
                : FailureOr<Value>(Value{});
        if (failed(denotesStorage) ||
            failed(guardTaggedUnionMember(*aggregate, destination.ordinal,
                                          location, *denotesStorage)))
          return failure();
      }
      Value extracted = sim::SimUnionExtractOp::create(
          builder, location, destination.type, *aggregate, destination.ordinal);
      if (isa<sim::ClassHandleType>(destination.type))
        extracted = sim::SimClassCastOp::create(builder, location,
                                                destination.type, extracted);
      return extracted;
    }
    return readMember(*aggregate, destination.ordinal, destination.type,
                      location);
  }
  case CapturedLValue::Kind::AggregateDynamicElement: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> aggregate =
        loadCapturedLValue(destination.children.front(), location);
    if (failed(aggregate) || sim::getAggregateElementType(
                                 (*aggregate).getType(), 0) != destination.type)
      return failure();
    return readArrayElement(*aggregate, destination.index, destination.type,
                            location);
  }
  case CapturedLValue::Kind::AggregateSlice: {
    if (!destination.indices.empty()) {
      if (destination.children.size() != 1 ||
          destination.indices.size() !=
              sim::getAggregateNumElements(destination.type))
        return failure();
      FailureOr<Value> aggregate =
          loadCapturedLValue(destination.children.front(), location);
      auto source =
          succeeded(aggregate)
              ? dyn_cast<sim::UnpackedArrayType>((*aggregate).getType())
              : sim::UnpackedArrayType{};
      if (!source)
        return failure();
      SmallVector<Value> elements;
      elements.reserve(destination.indices.size());
      for (auto [ordinal, index] : llvm::enumerate(destination.indices)) {
        Value element = readArrayElement(*aggregate, index,
                                         source.getElementType(), location);
        FailureOr<Value> converted = convert(
            element, sim::getAggregateElementType(destination.type, ordinal),
            false, location);
        if (failed(converted))
          return failure();
        elements.push_back(*converted);
      }
      return sim::SimAggregateConstructOp::create(builder, location,
                                                  destination.type, elements)
          .getResult();
    }
    SmallVector<Value> elements;
    elements.reserve(destination.children.size());
    for (auto [ordinal, child] : llvm::enumerate(destination.children)) {
      FailureOr<Value> element = loadCapturedLValue(child, location);
      if (succeeded(element))
        element = convert(
            *element, sim::getAggregateElementType(destination.type, ordinal),
            /*sourceSigned=*/false, location);
      if (failed(element))
        return failure();
      elements.push_back(*element);
    }
    return sim::SimAggregateConstructOp::create(builder, location,
                                                destination.type, elements)
        .getResult();
  }
  case CapturedLValue::Kind::StringCharacter: {
    if (!destination.reference)
      return failure();
    FailureOr<Value> string = loadReference(destination.reference, location);
    if (failed(string))
      return failure();
    Value character = sim::SimStringGetcOp::create(
        builder, location, builder.getI8Type(), *string, destination.index);
    return convert(character, destination.type, false, location,
                   isSignedNode(destination.semanticNode));
  }
  case CapturedLValue::Kind::Concatenation: {
    Type scalarResultType = sim::getPackedScalarType(destination.type);
    if (!scalarResultType || destination.children.empty())
      return failure();
    SmallVector<Value> inputs;
    for (const CapturedLValue &child : destination.children) {
      FailureOr<Value> input = loadCapturedLValue(child, location);
      if (failed(input))
        return failure();
      FailureOr<Value> scalar = toPackedScalar(*input, location);
      if (failed(scalar))
        return failure();
      inputs.push_back(*scalar);
    }
    return joinBits(inputs, destination.type, location);
  }
  }
  llvm_unreachable("unknown captured lvalue kind");
}

bool UnitLowering::haveSameCapturedStorage(const CapturedLValue &lhs,
                                           const CapturedLValue &rhs) const {
  if (lhs.kind != rhs.kind)
    return false;
  switch (lhs.kind) {
  case CapturedLValue::Kind::Missing:
    return false;
  case CapturedLValue::Kind::Reference: {
    if (lhs.reference == rhs.reference)
      return true;
    auto lhsField = lhs.reference.getDefiningOp<sim::SimClassFieldRefOp>();
    auto rhsField = rhs.reference.getDefiningOp<sim::SimClassFieldRefOp>();
    return lhsField && rhsField &&
           lhsField.getObject() == rhsField.getObject() &&
           lhsField.getFieldAttr() == rhsField.getFieldAttr();
  }
  case CapturedLValue::Kind::PackedDynamicSlice:
  case CapturedLValue::Kind::PackedValueSlice:
    return false;
  case CapturedLValue::Kind::AggregateElement:
    return lhs.ordinal == rhs.ordinal && lhs.children.size() == 1 &&
           rhs.children.size() == 1 &&
           haveSameCapturedStorage(lhs.children.front(), rhs.children.front());
  case CapturedLValue::Kind::AggregateDynamicElement:
  case CapturedLValue::Kind::ContainerElement:
  case CapturedLValue::Kind::AssociativeElement: {
    if (lhs.children.size() != 1 || rhs.children.size() != 1 ||
        !haveSameCapturedStorage(lhs.children.front(), rhs.children.front()))
      return false;
    if (lhs.index == rhs.index)
      return true;
    Attribute lhsConstant;
    Attribute rhsConstant;
    return matchPattern(lhs.index, m_Constant(&lhsConstant)) &&
           matchPattern(rhs.index, m_Constant(&rhsConstant)) &&
           lhsConstant == rhsConstant;
  }
  case CapturedLValue::Kind::StringCharacter:
  case CapturedLValue::Kind::StringValueCharacter:
  case CapturedLValue::Kind::CovergroupOption:
  case CapturedLValue::Kind::AggregateSlice:
  case CapturedLValue::Kind::ContainerSlice:
  case CapturedLValue::Kind::Concatenation:
    return false;
  }
  llvm_unreachable("unknown captured lvalue kind");
}

void UnitLowering::propagatePreviousContainers(
    MutableArrayRef<CapturedLValue> leaves, size_t index) {
  auto hasCapturedContainer = [](const CapturedLValue &target,
                                 auto &&self) -> bool {
    if (target.kind == CapturedLValue::Kind::ContainerElement ||
        target.kind == CapturedLValue::Kind::ContainerSlice ||
        target.kind == CapturedLValue::Kind::AssociativeElement)
      return true;
    return llvm::any_of(target.children, [&](const CapturedLValue &child) {
      return self(child, self);
    });
  };
  // Logical coverage fields always reload their current owner value. They
  // need no pairwise copy-on-write container propagation.
  if (!hasCapturedContainer(leaves[index], hasCapturedContainer))
    return;
  for (const CapturedLValue &previous : leaves.take_front(index))
    propagateCapturedContainers(previous, leaves[index]);
}

void UnitLowering::propagateCapturedContainers(const CapturedLValue &source,
                                               CapturedLValue &destination) {
  // Concatenation leaves commit in source order. When two leaves target the
  // same captured container storage, feed the first leaf's rebuilt container
  // into the second so its write cannot restore the encounter-time snapshot
  // and discard the earlier update.
  if ((source.kind == CapturedLValue::Kind::ContainerElement ||
       source.kind == CapturedLValue::Kind::AssociativeElement) &&
      source.kind == destination.kind && source.children.size() == 1 &&
      destination.children.size() == 1 &&
      haveSameCapturedStorage(source.children.front(),
                              destination.children.front()))
    destination.container = source.container;
  for (CapturedLValue &child : destination.children)
    propagateCapturedContainers(source, child);
  for (const CapturedLValue &child : source.children)
    propagateCapturedContainers(child, destination);
}

FailureOr<Value>
UnitLowering::insertCapturedPackedSlice(const CapturedLValue &selection,
                                        Value base, Value replacement,
                                        Location location) {
  Type unpaddedType = base.getType();
  if (isa<sim::LogicType>(unpaddedType) &&
      isa<IntegerType>(replacement.getType()))
    replacement = sim::SimLogicFromBitsOp::create(
        builder, location,
        sim::LogicType::get(function.getContext(),
                            *sim::getPackedWidth(replacement.getType())),
        replacement);
  if (selection.padding) {
    FailureOr<Value> padded =
        padSelectionWindow(base, selection.padding, location);
    if (failed(padded))
      return failure();
    base = *padded;
  }
  // A select can be wider than an operand of the value that it names. The bits
  // above the operand are dropped again (11.5.1).
  Type windowType = base.getType();
  unsigned baseWidth = *sim::getPackedWidth(windowType);
  if (unsigned width = *sim::getPackedWidth(replacement.getType());
      width > baseWidth) {
    FailureOr<Value> wide =
        convert(base, bitType(windowType, width), false, location);
    if (failed(wide))
      return failure();
    base = *wide;
  }
  Value updated;
  if (selection.index) {
    if (isa<sim::LogicType>(base.getType()))
      updated =
          sim::SimLogicDynInsertOp::create(builder, location, base.getType(),
                                           base, replacement, selection.index);
    else
      updated =
          sim::SimBitsDynInsertOp::create(builder, location, base.getType(),
                                          base, replacement, selection.index);
  } else if (isa<sim::LogicType>(base.getType())) {
    updated = sim::SimLogicInsertOp::create(
        builder, location, base.getType(), base, replacement,
        builder.getI64IntegerAttr(selection.lowBit));
  } else {
    Value low =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(selection.lowBit));
    updated = sim::SimBitsDynInsertOp::create(builder, location, base.getType(),
                                              base, replacement, low);
  }
  updated = extractScalarBits(updated, 0, baseWidth, location);
  if (selection.padding)
    return unpadSelectionWindow(updated, selection.padding, unpaddedType,
                                location);
  return updated;
}

const UnitLowering::CapturedLValue *UnitLowering::getClassBackedSelectionRoot(
    const CapturedLValue &destination,
    SmallVectorImpl<const CapturedLValue *> &levels) {
  auto isManagedField = [](const CapturedLValue &node) {
    return node.kind == CapturedLValue::Kind::Reference &&
           isa<sim::ManagedRefType>(node.reference.getType());
  };
  const CapturedLValue *root = &destination;
  while (!isManagedField(*root)) {
    if (root->children.size() != 1)
      return nullptr;
    const CapturedLValue &parent = root->children.front();
    // A reference path names a member or element, so only bits below it need
    // a mask.
    if (isPropertyPart(*root))
      return root;
    bool selection = root->kind == CapturedLValue::Kind::PackedValueSlice &&
                     sim::getPackedWidth(parent.type);
    bool member = root->kind == CapturedLValue::Kind::AggregateElement &&
                  hasFixedBitLayout(parent.type);
    if (!selection && !member)
      return nullptr;
    levels.push_back(root);
    root = &parent;
  }
  return root;
}

static Value conjoin(OpBuilder &builder, Location location, Value left,
                     Value right) {
  if (!left || !right)
    return left ? left : right;
  return arith::AndIOp::create(builder, location, left, right);
}

Value UnitLowering::arrayIndexDenotesStorage(Value index, Type arrayType,
                                             Location location) {
  std::optional<std::pair<int64_t, int64_t>> range;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(arrayType))
    range = {array.getLeft(), array.getRight()};
  else if (auto array = dyn_cast<sim::PackedArrayType>(arrayType))
    range = {array.getLeft(), array.getRight()};
  if (!range || !index)
    return Value{};
  auto [left, right] = *range;
  auto [bits, known] = splitKnownBits(index, location);
  auto integer = dyn_cast<IntegerType>(bits.getType());
  if (!integer)
    return Value{};
  unsigned width = integer.getWidth();
  auto bound = [&](int64_t value) {
    return arith::ConstantOp::create(
        builder, location, integer,
        builder.getIntegerAttr(integer, APInt(width, value, true)));
  };
  Value low = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sge, bits,
      bound(std::min(left, right)));
  Value high = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::sle, bits,
                                     bound(std::max(left, right)));
  return conjoin(builder, location, known,
                 conjoin(builder, location, low, high));
}

Value UnitLowering::referenceDenotesStorage(Value reference,
                                            Location location) {
  Value valid;
  while (reference) {
    if (auto element = reference.getDefiningOp<sim::SimRefArrayElementOp>()) {
      auto input = cast<sim::RefType>(element.getInput().getType());
      valid = conjoin(builder, location, valid,
                      arrayIndexDenotesStorage(element.getIndex(),
                                               input.getElementType(),
                                               location));
      reference = element.getInput();
    } else if (auto member =
                   reference.getDefiningOp<sim::SimRefSubelementOp>()) {
      reference = member.getInput();
    } else if (auto path =
                   reference.getDefiningOp<sim::SimArgumentRefFromPathOp>()) {
      reference = path.getInput();
    } else if (auto slice = reference.getDefiningOp<
                            sim::SimReferencePathAggregateSliceOp>()) {
      reference = slice.getOwnerReference();
    } else if (auto element = reference.getDefiningOp<
                              sim::SimReferencePathAggregateElementOp>()) {
      // A fixed array element through a ref formal: its index is the
      // declared one, and an invalid index lies outside the bounds.
      Type i64 = builder.getI64Type();
      auto bound = [&](int64_t value) -> Value {
        return arith::ConstantOp::create(builder, location, i64,
                                         builder.getI64IntegerAttr(value));
      };
      int64_t low = std::min(element.getLeft(), element.getRight());
      int64_t high = std::max(element.getLeft(), element.getRight());
      Value index = element.getIndex();
      Value aboveLow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sge, index, bound(low));
      Value belowHigh = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sle, index, bound(high));
      valid = conjoin(builder, location, valid,
                      conjoin(builder, location, aboveLow, belowHigh));
      reference = element.getOwnerReference();
    } else if (auto element =
                   reference.getDefiningOp<sim::SimReferencePathIndexOp>()) {
      // A dynamic array index is below the size, and a queue index at most
      // the size, where a write appends (7.10.1); an unknown one is all ones
      // (toContainerIndex).
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), element.getContainer());
      valid = conjoin(builder, location, valid,
                      arith::CmpIOp::create(
                          builder, location,
                          isa<sim::QueueType>(element.getContainer().getType())
                              ? arith::CmpIPredicate::ule
                              : arith::CmpIPredicate::ult,
                          element.getIndex(), size));
      break;
    } else if (auto element =
                   reference.getDefiningOp<sim::SimReferencePathAssocOp>()) {
      // An associative array element is written for any key without x or z
      // bits (7.8.6).
      if (isa<sim::LogicType>(element.getKey().getType()))
        valid = conjoin(builder, location, valid,
                        splitKnownBits(element.getKey(), location).second);
      break;
    } else {
      break;
    }
  }
  return valid;
}

FailureOr<Value> UnitLowering::loadAssocEntry(Value array, Value key, Type type,
                                              Location location,
                                              bool knownMissing) {
  Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                 builder.getI1Type(), array);
  Block *missing = addBlock();
  Block *present = addBlock();
  Block *resume = addBlock();
  resume->addArgument(type, location);
  cf::CondBranchOp::create(builder, location, isNull, missing, ValueRange{},
                           present, ValueRange{});
  setCurrent(missing);
  Value defaultValue = createDefaultValue(builder, location, type);
  if (!defaultValue)
    return failure();
  cf::BranchOp::create(builder, location, resume, ValueRange{defaultValue});
  setCurrent(present);
  // IEEE 1800-2023 6.17, 7.8.6, 7.8.7, 7.9.11, 13.5.2: the write or
  // pass-by-ref allocates the entry, so it is not a read of a nonexistent one
  // (quiet). A nonexistent entry gets new events and declared member container
  // defaults unless the array has a user-specified default.
  if (holdsEvent(type) || holdsContainerDefault(type)) {
    if (knownMissing) {
      Value hasDefault = sim::SimAssocHasDefaultOp::create(
          builder, location, builder.getI1Type(), array);
      Block *readDefault = addBlock();
      cf::CondBranchOp::create(builder, location, hasDefault, readDefault,
                               ValueRange{}, missing, ValueRange{});
      setCurrent(readDefault);
      Value value = sim::SimAssocReadOp::create(builder, location, type, array,
                                                key, /*quiet=*/true);
      cf::BranchOp::create(builder, location, resume, ValueRange{value});
    } else {
      auto read = sim::SimAssocTryReadOp::create(
          builder, location, type, builder.getI1Type(), array, key,
          /*quiet=*/true);
      cf::CondBranchOp::create(builder, location, read.getPresent(), resume,
                               ValueRange{read.getValue()}, missing,
                               ValueRange{});
    }
  } else {
    Value value = sim::SimAssocReadOp::create(builder, location, type, array,
                                              key, /*quiet=*/true);
    cf::BranchOp::create(builder, location, resume, ValueRange{value});
  }
  setCurrent(resume);
  return Value(resume->getArgument(0));
}

FailureOr<Value>
UnitLowering::containerLValueUsesAssocDefault(const CapturedLValue &base,
                                              Location location) {
  SmallVector<const CapturedLValue *, 4> assocLevels;
  for (const CapturedLValue *level = &base;; level = &level->children.front()) {
    if (level->kind == CapturedLValue::Kind::AssociativeElement)
      assocLevels.push_back(level);
    if (level->children.size() != 1)
      break;
  }
  if (assocLevels.empty())
    return Value{};
  Type i1 = builder.getI1Type();
  Value trueConst =
      arith::ConstantOp::create(builder, location, i1, builder.getBoolAttr(true));
  Value falseConst = arith::ConstantOp::create(builder, location, i1,
                                               builder.getBoolAttr(false));
  Value usesDefault;
  for (const CapturedLValue *level : llvm::reverse(assocLevels)) {
    FailureOr<Value> array =
        loadCapturedLValue(level->children.front(), location);
    if (failed(array))
      return failure();
    // Both a user-specified default (7.9.11) and a struct-member container
    // default (7.2.2) materialize a non-null container when reading a missing
    // associative entry, so the write must clone and publish back to allocate
    // the entry (7.8.7).
    bool hasTypeDefault = holdsContainerDefault(level->type);
    Block *checkExists = addBlock();
    Block *done = addBlock();
    done->addArgument(i1, location);
    if (hasTypeDefault) {
      Value isNull =
          sim::SimManagedIsNullOp::create(builder, location, i1, *array);
      cf::CondBranchOp::create(builder, location, isNull, done,
                               ValueRange{trueConst}, checkExists,
                               ValueRange{});
    } else {
      Value hasDefault =
          sim::SimAssocHasDefaultOp::create(builder, location, i1, *array);
      cf::CondBranchOp::create(builder, location, hasDefault, checkExists,
                               ValueRange{}, done, ValueRange{falseConst});
    }
    setCurrent(checkExists);
    Value written = level->wildcardKey ? level->wildcardKey : level->index;
    if (written && isa_and_nonnull<sim::LogicType>(
                       sim::getPackedScalarType(written.getType()))) {
      FailureOr<Value> key = toPackedScalar(written, location);
      if (failed(key))
        return failure();
      Value known = splitKnownBits(*key, location).second;
      Block *knownKey = addBlock();
      cf::CondBranchOp::create(builder, location, known, knownKey, ValueRange{},
                               done, ValueRange{trueConst});
      setCurrent(knownKey);
    }
    Value exists = sim::SimAssocExistsOp::create(builder, location, i1, *array,
                                                 level->index);
    Value missing = arith::XOrIOp::create(builder, location, exists, trueConst);
    cf::BranchOp::create(builder, location, done, ValueRange{missing});
    setCurrent(done);
    Value levelUsesDefault = done->getArgument(0);
    usesDefault = usesDefault ? Value(arith::OrIOp::create(
                                    builder, location, usesDefault,
                                    levelUsesDefault))
                              : levelUsesDefault;
  }
  return usesDefault;
}

FailureOr<Value>
UnitLowering::capturedLValueDenotesStorage(const CapturedLValue &destination,
                                           Location location) {
  auto both = [&](Value left, Value right) {
    return conjoin(builder, location, left, right);
  };
  Value valid;
  const CapturedLValue *level = &destination;
  while (true) {
    switch (level->kind) {
    case CapturedLValue::Kind::Reference:
      return both(valid, referenceDenotesStorage(level->reference, location));
    case CapturedLValue::Kind::AggregateDynamicElement:
      if (level->children.size() != 1)
        return valid;
      valid = both(valid, arrayIndexDenotesStorage(
                              level->index, level->children.front().type,
                              location));
      break;
    case CapturedLValue::Kind::ContainerElement: {
      if (level->children.size() != 1)
        return valid;
      // A dynamic array index is below the size, and a queue index at most
      // the size, where a write appends (7.10.1); an unknown one is all ones
      // (toContainerIndex).
      FailureOr<Value> container =
          loadCapturedLValue(level->children.front(), location);
      if (failed(container))
        return failure();
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), *container);
      valid = both(valid, arith::CmpIOp::create(
                              builder, location,
                              isa<sim::QueueType>((*container).getType())
                                  ? arith::CmpIPredicate::ule
                                  : arith::CmpIPredicate::ult,
                              level->index, size));
      break;
    }
    case CapturedLValue::Kind::AssociativeElement: {
      if (level->children.size() != 1)
        return valid;
      // A write through a key with X or Z bits is ignored (7.8.6). A
      // wildcard key is checked as written, before it was boxed.
      Value written = level->wildcardKey ? level->wildcardKey : level->index;
      if (written && isa_and_nonnull<sim::LogicType>(
                         sim::getPackedScalarType(written.getType()))) {
        FailureOr<Value> key = toPackedScalar(written, location);
        if (failed(key))
          return failure();
        valid = both(valid, splitKnownBits(*key, location).second);
      }
      break;
    }
    case CapturedLValue::Kind::AggregateElement:
      if (level->children.size() != 1)
        return valid;
      break;
    default:
      return valid;
    }
    level = &level->children.front();
  }
}

bool UnitLowering::isClassBackedSelection(const CapturedLValue &destination) {
  SmallVector<const CapturedLValue *> levels;
  return hasFixedBitLayout(destination.type) &&
         getClassBackedSelectionRoot(destination, levels) && !levels.empty();
}

FailureOr<Value> UnitLowering::createFixedBitConstant(Type type, bool ones,
                                                      Location location) {
  if (Type scalar = sim::getPackedScalarType(type)) {
    unsigned width = *sim::getPackedWidth(scalar);
    APInt bits = ones ? APInt::getAllOnes(width) : APInt(width, 0);
    Value value;
    if (auto integer = dyn_cast<IntegerType>(scalar)) {
      value = arith::ConstantOp::create(builder, location, integer,
                                        builder.getIntegerAttr(integer, bits));
    } else if (auto logic = dyn_cast<sim::LogicType>(scalar)) {
      Type plane = builder.getIntegerType(width);
      value = sim::SimLogicConstantOp::create(
          builder, location, logic, builder.getIntegerAttr(plane, bits),
          builder.getIntegerAttr(plane, APInt(width, 0)));
    } else {
      return failure();
    }
    if (scalar == type)
      return value;
    return convert(value, type, false, location);
  }
  if (auto real = dyn_cast<FloatType>(type)) {
    unsigned width = real.getWidth();
    APFloat bits(real.getFloatSemantics(),
                 ones ? APInt::getAllOnes(width) : APInt(width, 0));
    return Value(arith::ConstantOp::create(builder, location, real,
                                           builder.getFloatAttr(real, bits)));
  }
  // A union has no element to build it from, and reals have no splat.
  auto array = dyn_cast<sim::UnpackedArrayType>(type);
  auto choice = dyn_cast<sim::UnpackedUnionType>(type);
  if ((choice && !choice.getIsTagged()) ||
      (array && isa<FloatType>(array.getElementType()))) {
    sim::UnpackedUnionType view = getStorageBitsViewType(type);
    FailureOr<Value> bits =
        view ? createFixedBitConstant(sim::getAggregateElementType(view, 0),
                                      ones, location)
             : FailureOr<Value>(failure());
    if (failed(bits))
      return failure();
    return fromStorageBits(builder, location, *bits, type);
  }
  if (array) {
    FailureOr<Value> element =
        createFixedBitConstant(array.getElementType(), ones, location);
    if (failed(element))
      return failure();
    return Value(
        sim::SimAggregateSplatOp::create(builder, location, type, *element));
  }
  if (!isa<sim::UnpackedStructType>(type))
    return failure();
  SmallVector<Value> elements;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index) {
    FailureOr<Value> element = createFixedBitConstant(
        sim::getAggregateElementType(type, index), ones, location);
    if (failed(element))
      return failure();
    elements.push_back(*element);
  }
  return Value(
      sim::SimAggregateConstructOp::create(builder, location, type, elements));
}

FailureOr<Value>
UnitLowering::createAggregateElementPath(const CapturedLValue &base,
                                         Value index, Location location) {
  if (base.kind != CapturedLValue::Kind::Reference)
    return failure();
  return createAggregateElementPath(base.reference, base.type, index, location);
}

FailureOr<Value> UnitLowering::createAggregateElementPath(Value reference,
                                                          Type arrayType,
                                                          Value index,
                                                          Location location) {
  auto array = dyn_cast<sim::UnpackedArrayType>(arrayType);
  if (!array)
    return failure();
  FailureOr<Value> owner = toArgumentReference(reference, array, location);
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(array.getElementType(), location);
  std::optional<uint64_t> span = sim::getArrayElementStorageStride(array);
  if (failed(owner) || failed(descriptor) || !span || *span == 0)
    return failure();
  FailureOr<Value> scalar = toPackedScalar(index, location);
  if (failed(scalar))
    return failure();
  auto [bits, known] = splitKnownBits(*scalar, location);
  FailureOr<Value> position =
      convertIndexToI64(bits, /*sourceSigned=*/true, location);
  if (failed(position))
    return failure();
  // An index with an x or z bit selects no element (IEEE 1800-2023 7.4.5):
  // name a position outside the array.
  if (isa<sim::LogicType>((*scalar).getType())) {
    int64_t lower = std::min(array.getLeft(), array.getRight());
    int64_t outside = lower == std::numeric_limits<int64_t>::min()
                          ? std::numeric_limits<int64_t>::max()
                          : std::numeric_limits<int64_t>::min();
    Value invalid =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(outside));
    position =
        arith::SelectOp::create(builder, location, known, *position, invalid)
            .getResult();
  }
  Type pathType = sim::ReferencePathType::get(function.getContext(),
                                              array.getElementType());
  return Value(sim::SimReferencePathAggregateElementOp::create(
      builder, location, pathType, function.getBody().front().getArgument(0),
      *owner, *position, array.getLeft(), array.getRight(), *span,
      descriptor->typeID, descriptor->kind, descriptor->flags,
      descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds)));
}

// The storage of the outermost untagged union with 4-state members that holds
// the 2-state storage `reference` names, or null.
static Value findFourStateUnionStorage(Value reference) {
  auto type = dyn_cast<sim::RefType>(reference.getType());
  if (!type || !hasTwoStateBits(type.getElementType()))
    return {};
  Value storage;
  while (Operation *view = reference.getDefiningOp()) {
    if (!isa<sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
             sim::SimRefExtractOp, sim::SimRefDynExtractOp>(view))
      break;
    reference = view->getOperand(0);
    if (auto member = dyn_cast<sim::SimRefSubelementOp>(view)) {
      Type parent = member.getInput().getType().getElementType();
      for (int64_t index : member.getIndices()) {
        auto choice = dyn_cast<sim::UnpackedUnionType>(parent);
        if (choice && !choice.getIsTagged() &&
            sim::containsFourStateLeaf(choice))
          storage = reference;
        parent = sim::getAggregateElementType(parent, index);
      }
    }
  }
  return storage;
}

LogicalResult UnitLowering::positionInParent(const CapturedLValue &level,
                                             Value &patch, Value &mask,
                                             Location location) {
  Type parentType = level.children.front().type;
  FailureOr<Value> zero = createFixedBitConstant(parentType, false, location);
  if (failed(zero))
    return failure();
  if (level.kind == CapturedLValue::Kind::PackedValueSlice) {
    FailureOr<Value> base = toPackedScalar(*zero, location);
    FailureOr<Value> patchBits = toPackedScalar(patch, location);
    FailureOr<Value> maskBits = toPackedScalar(mask, location);
    if (failed(base) || failed(patchBits) || failed(maskBits))
      return failure();
    FailureOr<Value> positioned =
        insertCapturedPackedSlice(level, *base, *patchBits, location);
    FailureOr<Value> positionedMask =
        insertCapturedPackedSlice(level, *base, *maskBits, location);
    if (failed(positioned) || failed(positionedMask))
      return failure();
    positioned = convert(*positioned, parentType, false, location);
    positionedMask = convert(*positionedMask, parentType, false, location);
    if (failed(positioned) || failed(positionedMask))
      return failure();
    patch = *positioned;
    mask = *positionedMask;
    return success();
  }
  auto position = [&](Value part) -> FailureOr<Value> {
    switch (level.kind) {
    case CapturedLValue::Kind::AggregateElement:
      return Value(sim::SimAggregateInsertOp::create(
          builder, location, parentType, *zero, part, level.ordinal));
    case CapturedLValue::Kind::AggregateDynamicElement:
      return Value(sim::SimArrayDynInsertOp::create(
          builder, location, parentType, *zero, part, level.index));
    case CapturedLValue::Kind::AggregateSlice: {
      Type elementType = sim::getAggregateElementType(parentType, 0);
      Value updated = *zero;
      for (auto [ordinal, index] : llvm::enumerate(level.indices)) {
        Value element = sim::SimAggregateExtractOp::create(
            builder, location,
            sim::getAggregateElementType(part.getType(), ordinal), part,
            ordinal);
        FailureOr<Value> converted =
            convert(element, elementType, false, location);
        if (failed(converted))
          return failure();
        updated = sim::SimArrayDynInsertOp::create(
            builder, location, parentType, updated, *converted, index);
      }
      return updated;
    }
    default:
      return failure();
    }
  };
  FailureOr<Value> positioned = position(patch);
  FailureOr<Value> positionedMask = position(mask);
  if (failed(positioned) || failed(positionedMask))
    return failure();
  patch = *positioned;
  mask = *positionedMask;
  return success();
}

// The 4-state bits of the 2-state storage `reference` names in an untagged
// union with 4-state members, or null.
static Value viewUnknownStorageBits(OpBuilder &builder, Location location,
                                    Value reference, Type type) {
  if (!reference || !isa<sim::RefType>(reference.getType()) ||
      !holdsOnlyBits(type) || sim::containsFourStateLeaf(type) ||
      !findFourStateUnionStorage(reference))
    return {};
  sim::UnpackedUnionType view =
      getStorageBitsViewType(type, /*unknownBits=*/true);
  if (!view)
    return {};
  MLIRContext *context = type.getContext();
  Value viewed = sim::SimRefExtractOp::create(
      builder, location, sim::RefType::get(context, view), reference,
      builder.getI64IntegerAttr(0));
  return sim::SimRefSubelementOp::create(
      builder, location,
      sim::RefType::get(context, sim::getAggregateElementType(view, 0)), viewed,
      builder.getDenseI64ArrayAttr({0}));
}

UnitLowering::CapturedLValue *UnitLowering::getUnknownBitsOwner(
    CapturedLValue &destination,
    SmallVectorImpl<const CapturedLValue *> &levels, CapturedLValue **base) {
  CapturedLValue *owner = nullptr;
  size_t count = 0;
  for (CapturedLValue *level = &destination; level->children.size() == 1;
       level = &level->children.front()) {
    Type parent = level->children.front().type;
    bool packed = static_cast<bool>(sim::getPackedWidth(parent));
    auto choice = dyn_cast<sim::UnpackedUnionType>(parent);
    bool selection = false;
    switch (level->kind) {
    case CapturedLValue::Kind::PackedValueSlice:
      selection = packed;
      break;
    case CapturedLValue::Kind::AggregateDynamicElement:
      selection = isa<sim::UnpackedArrayType>(parent);
      break;
    case CapturedLValue::Kind::AggregateSlice:
      selection =
          isa<sim::UnpackedArrayType>(parent) && !level->indices.empty();
      break;
    case CapturedLValue::Kind::AggregateElement:
      // A write to a member of a tagged union replaces its whole value.
      selection =
          choice
              ? !choice.getIsTagged()
              : packed || isa<sim::UnpackedStructType, sim::UnpackedArrayType>(
                              parent);
      break;
    default:
      break;
    }
    if (!selection)
      break;
    levels.push_back(level);
    if (base)
      *base = &level->children.front();
    // The target's own bits are all replaced; only a value read in between
    // drops the others.
    if (level != &destination && !holdsEveryBitState(level->type) &&
        holdsOnlyBits(parent) &&
        (packed ? isa<sim::LogicType>(sim::getPackedScalarType(parent))
                : choice && sim::containsFourStateLeaf(choice))) {
      owner = &level->children.front();
      count = levels.size();
    }
  }
  if (owner || !base)
    levels.truncate(count);
  return owner;
}

LogicalResult
UnitLowering::getBitPositionInOwner(ArrayRef<const CapturedLValue *> levels,
                                    std::optional<Value> &position,
                                    Location location) {
  // Look first: nothing is emitted for a target without one position, such as
  // a slice with an index per element, or bits that may leave their element.
  for (const CapturedLValue *level : levels) {
    Type parent = level->children.front().type;
    if (level->kind == CapturedLValue::Kind::PackedValueSlice
            ? level->index || level->padding || level->sourceLow
        : level->kind == CapturedLValue::Kind::AggregateDynamicElement
            ? !sim::getArrayElementStorageStride(
                  cast<sim::UnpackedArrayType>(parent))
            : level->kind != CapturedLValue::Kind::AggregateElement ||
                  !sim::getAggregateProvenanceSubelement(parent,
                                                         level->ordinal))
      return success();
  }
  Type i64 = builder.getI64Type();
  auto constant = [&](int64_t number) -> Value {
    return arith::ConstantOp::create(builder, location, i64,
                                     builder.getI64IntegerAttr(number));
  };
  uint64_t offset = 0;
  Value dynamic, valid;
  for (const CapturedLValue *level : levels) {
    Type parent = level->children.front().type;
    if (level->kind == CapturedLValue::Kind::PackedValueSlice) {
      offset += level->lowBit;
      continue;
    }
    if (level->kind == CapturedLValue::Kind::AggregateElement) {
      offset +=
          sim::getAggregateProvenanceSubelement(parent, level->ordinal)->first;
      continue;
    }
    auto array = cast<sim::UnpackedArrayType>(parent);
    FailureOr<Value> scalar = toPackedScalar(level->index, location);
    if (failed(scalar))
      return failure();
    auto [bits, known] = splitKnownBits(*scalar, location);
    FailureOr<Value> index =
        convertIndexToI64(bits, /*sourceSigned=*/true, location);
    if (failed(index))
      return failure();
    Value left = constant(array.getLeft());
    Value ordinal =
        array.getLeft() <= array.getRight()
            ? arith::SubIOp::create(builder, location, *index, left).getResult()
            : arith::SubIOp::create(builder, location, left, *index)
                  .getResult();
    Value inside = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, ordinal,
        constant(sim::getAggregateNumElements(array)));
    valid = conjoin(builder, location, valid,
                    conjoin(builder, location, known, inside));
    Value distance = arith::MulIOp::create(
        builder, location, ordinal,
        constant(*sim::getArrayElementStorageStride(array)));
    dynamic = dynamic
                  ? arith::AddIOp::create(builder, location, dynamic, distance)
                        .getResult()
                  : distance;
  }
  Value low = constant(offset);
  if (dynamic) {
    low = arith::AddIOp::create(builder, location, low, dynamic);
    // An index that is unknown or out of range writes nothing (7.4.5).
    low =
        arith::SelectOp::create(builder, location, valid, low,
                                constant(std::numeric_limits<int64_t>::min()));
  }
  position = low;
  return success();
}

LogicalResult
UnitLowering::mergeIntoUnknownBitsOwner(CapturedLValue &owner,
                                        ArrayRef<const CapturedLValue *> levels,
                                        Value value, Location location) {
  std::optional<Value> low;
  if (failed(getBitPositionInOwner(levels, low, location)))
    return failure();
  Value patch = value;
  FailureOr<Value> mask = Value{};
  if (!low) {
    mask = createFixedBitConstant(patch.getType(), true, location);
    if (failed(mask))
      return failure();
    for (const CapturedLValue *level : levels)
      if (failed(positionInParent(*level, patch, *mask, location)))
        return failure();
  }
  FailureOr<Value> current = loadCapturedLValue(owner, location);
  if (failed(current))
    return failure();
  bool packed = static_cast<bool>(sim::getPackedWidth(owner.type));
  auto toBits = [&](Value whole) -> FailureOr<Value> {
    return toLogic(sim::getPackedWidth(whole.getType())
                       ? whole
                       : toStorageBits(builder, location, whole),
                   location);
  };
  FailureOr<Value> currentBits = toBits(*current);
  if (failed(currentBits))
    return failure();
  Value merged;
  if (low) {
    FailureOr<Value> partBits = toBits(value);
    if (failed(partBits))
      return failure();
    merged = sim::SimLogicDynInsertOp::create(builder, location,
                                              currentBits->getType(),
                                              *currentBits, *partBits, *low);
  } else {
    FailureOr<Value> patchBits = toBits(patch);
    FailureOr<Value> maskBits = toBits(*mask);
    if (failed(patchBits) || failed(maskBits))
      return failure();
    merged = sim::SimLogicBitwiseMuxOp::create(builder, location, *maskBits,
                                               *patchBits, *currentBits);
  }
  FailureOr<Value> updated =
      packed ? convert(merged, owner.type, false, location,
                       isSignedNode(owner.semanticNode))
             : FailureOr<Value>(
                   fromStorageBits(builder, location, merged, owner.type));
  if (failed(updated))
    return failure();
  // Only the member below a variable is written (11.5.3).
  const CapturedLValue &top = *levels.back();
  if (owner.kind == CapturedLValue::Kind::Reference &&
      sim::isAggregateType(owner.type) &&
      top.kind == CapturedLValue::Kind::AggregateElement)
    memberWriteRecorded =
        recordImplicitMemberWrite(owner.reference, top.ordinal, false);
  return writeCapturedLValue(owner, *updated, false, false, location, {},
                             StoredValue::Owned);
}

LogicalResult UnitLowering::enqueueClassBackedSelectionNBA(
    CapturedLValue &destination, Value value, Location location, Value delay) {
  // IEEE 1800-2023 10.4.2: a nonblocking assignment updates only its selected
  // target when it commits. Class-backed storage has no interior reference, so
  // position the value and the bits it covers in the class property, or in the
  // member or element of it that holds them, and merge them at commit.
  SmallVector<const CapturedLValue *> levels;
  const CapturedLValue *root = getClassBackedSelectionRoot(destination, levels);
  if (!root || levels.empty())
    return failure();
  // A 2-state value has no place for the X and Z bits around the target, so
  // merge in the 4-state storage around it instead (6.11.2, 7.3).
  SmallVector<const CapturedLValue *> unknownLevels;
  const CapturedLValue *owner = getUnknownBitsOwner(destination, unknownLevels);
  if (owner && unknownLevels.size() > levels.size()) {
    root = owner;
    levels = std::move(unknownLevels);
  }

  Value patch = value;
  FailureOr<Value> mask =
      createFixedBitConstant(patch.getType(), true, location);
  if (failed(mask))
    return failure();
  for (const CapturedLValue *level : levels)
    if (failed(positionInParent(*level, patch, *mask, location)))
      return failure();

  Value target = root->reference;
  if (root->kind != CapturedLValue::Kind::Reference) {
    FailureOr<Value> path = nonblockingPropertyPartPath(*root, location);
    if (failed(path))
      return failure();
    target = *path;
  }
  sim::SimManagedNBAEnqueueMaskedOp::create(builder, location, patch, target,
                                            *mask, delay);
  return success();
}

FailureOr<Value> UnitLowering::createAggregateMemberPath(Value reference,
                                                         Type aggregate,
                                                         unsigned ordinal,
                                                         Location location) {
  const auto *layout = loweringInputs.getAggregateMembers(aggregate);
  if (!layout || ordinal >= layout->members.size())
    return failure();
  FailureOr<Value> owner = toArgumentReference(reference, aggregate, location);
  if (failed(owner))
    return failure();
  const auto &member = layout->members[ordinal];
  const auto &descriptor = *member.element;
  return Value(sim::SimReferencePathAggregateSliceOp::create(
      builder, location,
      sim::ReferencePathType::get(
          function.getContext(),
          sim::getAggregateElementType(aggregate, ordinal)),
      function.getBody().front().getArgument(0), *owner, member.bitOffset,
      layout->owner.bitWidth ? layout->owner.bitWidth
                             : layout->owner.valueSize * 8,
      layout->owner.valueSize,
      bool(static_cast<uint32_t>(layout->owner.flags) &
           static_cast<uint32_t>(sim::ElementFlags::FourState)),
      descriptor.typeID, descriptor.kind, descriptor.flags,
      descriptor.valueSize, descriptor.alignment, descriptor.bitWidth,
      builder.getDenseI64ArrayAttr(descriptor.traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor.traceKinds)));
}

bool UnitLowering::isPropertyPart(const CapturedLValue &captured) {
  for (const CapturedLValue *level = &captured;;
       level = &level->children.front()) {
    if (level->kind == CapturedLValue::Kind::Reference)
      return level != &captured &&
             isa<sim::ManagedRefType>(level->reference.getType());
    if (level->children.size() != 1)
      return false;
    Type parent = level->children.front().type;
    // The members of an untagged union share its storage.
    auto unionType = dyn_cast<sim::UnpackedUnionType>(parent);
    bool member = level->kind == CapturedLValue::Kind::AggregateElement &&
                  (isa<sim::UnpackedStructType>(parent) ||
                   (unionType && !unionType.getIsTagged())) &&
                  loweringInputs.getAggregateMembers(parent);
    bool element =
        (level->kind == CapturedLValue::Kind::AggregateElement ||
         level->kind == CapturedLValue::Kind::AggregateDynamicElement) &&
        isa<sim::UnpackedArrayType>(parent);
    if (!member && !element)
      return false;
  }
}

FailureOr<Value>
UnitLowering::nonblockingPropertyPartPath(const CapturedLValue &captured,
                                          Location location) {
  // Check the whole chain first, so that another target leaves no operation
  // behind.
  if (!isPropertyPart(captured))
    return failure();
  SmallVector<const CapturedLValue *> levels;
  for (const CapturedLValue *level = &captured;
       level->kind != CapturedLValue::Kind::Reference;
       level = &level->children.front())
    levels.push_back(level);
  Value path = levels.back()->children.front().reference;
  for (const CapturedLValue *level : llvm::reverse(levels)) {
    Type parent = level->children.front().type;
    FailureOr<Value> next;
    if (auto array = dyn_cast<sim::UnpackedArrayType>(parent)) {
      Value index = level->index;
      if (level->kind == CapturedLValue::Kind::AggregateElement) {
        int64_t sourceIndex = array.getLeft() <= array.getRight()
                                  ? array.getLeft() + level->ordinal
                                  : array.getLeft() - level->ordinal;
        index =
            arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                      builder.getI64IntegerAttr(sourceIndex));
      }
      next = createAggregateElementPath(path, array, index, location);
    } else {
      next = createAggregateMemberPath(path, parent, level->ordinal, location);
    }
    if (failed(next))
      return failure();
    path = *next;
  }
  return path;
}

static Value extractBitStreamWindow(OpBuilder &builder, Location location,
                                    Value packed, unsigned low, unsigned width);

// The storage reference of a member or element of a variable, reached through
// struct and untagged union members and fixed array elements at fixed
// positions, or null.
Value UnitLowering::nonblockingPartReference(const CapturedLValue &captured,
                                             Location location) {
  if (captured.kind == CapturedLValue::Kind::Reference)
    return isa<sim::RefType>(captured.reference.getType()) ? captured.reference
                                                           : Value{};
  if (captured.kind != CapturedLValue::Kind::AggregateElement ||
      captured.children.size() != 1 ||
      !isa<sim::UnpackedStructType, sim::UnpackedArrayType,
           sim::UnpackedUnionType>(captured.children.front().type))
    return {};
  // A tagged union is updated with its tag.
  if (auto choice =
          dyn_cast<sim::UnpackedUnionType>(captured.children.front().type);
      choice && choice.getIsTagged())
    return {};
  Value parent = nonblockingPartReference(captured.children.front(), location);
  if (!parent)
    return {};
  return sim::SimRefSubelementOp::create(
      builder, location, sim::RefType::get(builder.getContext(), captured.type),
      parent,
      builder.getDenseI64ArrayAttr({static_cast<int64_t>(captured.ordinal)}));
}

// IEEE 1800-2023 10.4.2: a nonblocking assignment evaluates its value when
// it executes and updates the target in the NBA region. The scheduler roots
// the managed handle of one update, so a struct or fixed array holding
// handles, such as a struct with a dynamic array member, is enqueued as one
// update per member or element, from that one value. They commit in order
// in the same NBA region, as the whole update would.
void UnitLowering::enqueueNonblockingStore(Value value, Value reference,
                                           Value delay, Location location) {
  Type type = value.getType();
  SmallVector<sim::ManagedHandleSlot> slots;
  if (!isa<sim::UnpackedStructType, sim::UnpackedArrayType>(type) ||
      !sim::getManagedHandleSlots(type, slots) || slots.empty()) {
    sim::SimNBAEnqueueOp::create(builder, location, value, reference, delay,
                                 schedule::NBASiteAttr{}, IntegerAttr{});
    return;
  }
  MLIRContext *context = builder.getContext();
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    // An array of any size takes one loop over its declared range.
    Type elementType = array.getElementType();
    Type i64 = builder.getI64Type();
    auto constant = [&](int64_t number) -> Value {
      return arith::ConstantOp::create(builder, location, i64,
                                       builder.getI64IntegerAttr(number));
    };
    Value last = constant(std::max(array.getLeft(), array.getRight()));
    Block *header = addBlock();
    header->addArgument(i64, location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(
        builder, location, header,
        ValueRange{constant(std::min(array.getLeft(), array.getRight()))});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::sle, index, last);
    cf::CondBranchOp::create(builder, location, more, body, exit);
    setCurrent(body);
    Value element = sim::SimArrayDynExtractOp::create(
        builder, location, elementType, value, index);
    Value elementReference = sim::SimRefArrayElementOp::create(
        builder, location, sim::RefType::get(context, elementType), reference,
        index);
    enqueueNonblockingStore(element, elementReference, delay, location);
    cf::BranchOp::create(
        builder, location, header,
        ValueRange{arith::AddIOp::create(builder, location, index, constant(1))
                       .getResult()});
    setCurrent(exit);
    return;
  }
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index) {
    Type elementType = sim::getAggregateElementType(type, index);
    Value element = sim::SimAggregateExtractOp::create(
        builder, location, elementType, value,
        builder.getI64IntegerAttr(index));
    Value elementReference = sim::SimRefSubelementOp::create(
        builder, location, sim::RefType::get(context, elementType), reference,
        builder.getDenseI64ArrayAttr({static_cast<int64_t>(index)}));
    enqueueNonblockingStore(element, elementReference, delay, location);
  }
}

Value UnitLowering::loadAssignedContainer(const CapturedLValue &destination,
                                          Location location) {
  Value reference = destination.reference;
  if (!isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
          destination.type) ||
      getReferenceElementType(reference) != destination.type)
    return {};
  if (isa<sim::ManagedRefType>(reference.getType()))
    return sim::SimManagedLoadOp::create(builder, location, destination.type,
                                         reference);
  // Nothing waits for an automatic variable of the activation.
  if (!isa<sim::RefType>(reference.getType()) ||
      getReferenceWindow(reference).root.getDefiningOp<sim::SimRefAllocOp>())
    return {};
  return sim::SimRefLoadOp::create(builder, location, destination.type,
                                   reference);
}

bool UnitLowering::isConcatenationSelection(const CapturedLValue &captured) {
  return captured.kind == CapturedLValue::Kind::PackedValueSlice &&
         captured.children.size() == 1 &&
         captured.children.front().kind == CapturedLValue::Kind::Concatenation;
}

Type UnitLowering::bitType(Type type, unsigned width) {
  if (isFourStatePacked(type))
    return sim::LogicType::get(function.getContext(), width);
  return builder.getIntegerType(width);
}

bool UnitLowering::replacesWholeOperands(const CapturedLValue &selection) {
  const CapturedLValue &concatenation = selection.children.front();
  if (isFourStatePacked(selection.type) !=
      isFourStatePacked(concatenation.type))
    return false;
  SmallVector<std::pair<uint64_t, ReferenceWindow>> windows;
  for (const CapturedLValue &operand : concatenation.children) {
    if (operand.kind != CapturedLValue::Kind::Reference || !operand.reference ||
        !isa<sim::RefType>(operand.reference.getType()) ||
        (isFourStatePacked(operand.type)
             ? !isFourStatePacked(concatenation.type)
             : findFourStateBits(operand.reference).has_value()))
      return false;
    // References to a variable have the same descriptor. Without one, two
    // references can name the same variable.
    ReferenceWindow window = getReferenceWindow(operand.reference);
    auto argument = dyn_cast<BlockArgument>(window.root);
    if (!argument || argument.getOwner() != &function.getBody().front())
      return false;
    auto descriptor = function.getArgAttrOfType<IntegerAttr>(
        argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
    if (!descriptor)
      return false;
    uint64_t id = descriptor.getValue().getZExtValue();
    for (const auto &[otherId, other] : windows)
      if (id == otherId && window.offset < other.offset + other.width &&
          other.offset < window.offset + window.width)
        return false;
    windows.emplace_back(id, window);
  }
  return true;
}

UnitLowering::CapturedLValue
UnitLowering::convertToBits(CapturedLValue operand) {
  if (!isFourStatePacked(operand.type))
    return operand;
  CapturedLValue bits;
  bits.kind = CapturedLValue::Kind::Concatenation;
  bits.semanticNode = operand.semanticNode;
  bits.type = builder.getIntegerType(*sim::getPackedWidth(operand.type));
  bits.children.push_back(std::move(operand));
  return bits;
}

UnitLowering::CapturedLValue UnitLowering::captureBits(CapturedLValue operand,
                                                       uint64_t low,
                                                       unsigned width,
                                                       Location location) {
  if (!low && sim::getPackedWidth(operand.type) == width)
    return operand;
  CapturedLValue part;
  part.semanticNode = operand.semanticNode;
  part.type = bitType(operand.type, width);
  if (operand.kind == CapturedLValue::Kind::Concatenation) {
    part.lowBit = low;
    return selectCapturedPart(std::move(part), std::move(operand), location);
  }
  if (operand.kind == CapturedLValue::Kind::Missing) {
    part.kind = operand.kind;
  } else if (isClippedDriver(operand)) {
    // Only the bits of the operand that its driver has are left.
    BitPiece piece{};
    if (operand.reference) {
      Type inside =
          cast<sim::DriverType>(operand.reference.getType()).getElementType();
      piece = selectBitsOf(operand.semanticNode, operand.sourceLow,
                           *sim::getPackedWidth(inside), low, width);
    }
    if (!piece.width) {
      part.kind = CapturedLValue::Kind::Missing;
      return part;
    }
    part.sourceLow = piece.resultLow;
    part.reference = sim::SimDriverExtractOp::create(
        builder, location,
        sim::DriverType::get(function.getContext(),
                             bitType(operand.type, piece.width)),
        operand.reference, piece.low);
  } else if (operand.kind == CapturedLValue::Kind::Reference &&
             operand.reference &&
             isa<sim::RefType>(operand.reference.getType())) {
    part.reference = sim::SimRefExtractOp::create(
        builder, location, sim::RefType::get(function.getContext(), part.type),
        operand.reference, builder.getI64IntegerAttr(low));
  } else if (operand.kind == CapturedLValue::Kind::Reference &&
             operand.reference &&
             isa<sim::DriverType>(operand.reference.getType())) {
    part.reference = sim::SimDriverExtractOp::create(
        builder, location,
        sim::DriverType::get(function.getContext(), part.type),
        operand.reference, low);
  } else {
    part.kind = CapturedLValue::Kind::PackedValueSlice;
    part.lowBit = low;
    part.children.push_back(std::move(operand));
  }
  return part;
}

UnitLowering::CapturedLValue
UnitLowering::selectCapturedPart(CapturedLValue selection, CapturedLValue base,
                                 Location location) {
  using Kind = CapturedLValue::Kind;
  selection.children.clear();
  if (!selection.index && !selection.padding &&
      base.kind == Kind::Concatenation) {
    selection.kind = Kind::Concatenation;
    for (CapturedLValue &operand : base.children) {
      BitPiece piece =
          selectBitsOf(operand.semanticNode, operand.resultLow,
                       *sim::getPackedWidth(operand.type), selection.lowBit,
                       *sim::getPackedWidth(selection.type));
      if (!piece.width)
        continue;
      CapturedLValue part =
          captureBits(std::move(operand), piece.low, piece.width, location);
      part.resultLow = piece.resultLow;
      selection.children.push_back(std::move(part));
    }
    selection.lowBit = 0;
  } else {
    selection.kind = Kind::PackedValueSlice;
    selection.children.push_back(std::move(base));
  }
  return selection;
}

const UnitLowering::CapturedLValue *
UnitLowering::findOperandIndex(const CapturedLValue &destination) {
  using Kind = CapturedLValue::Kind;
  for (const CapturedLValue *level = &destination;
       llvm::is_contained({Kind::PackedValueSlice, Kind::AggregateElement,
                           Kind::AggregateDynamicElement},
                          level->kind) &&
       level->children.size() == 1;
       level = &level->children.front()) {
    const CapturedLValue &base = level->children.front();
    if (level->kind == Kind::AggregateDynamicElement &&
        base.kind == Kind::AggregateSlice && base.indices.empty())
      return level;
    // The index names one element of a packed array, which can consist of
    // several operands. A write to the whole element needs no branch.
    if (level != &destination && isConcatenationSelection(*level) &&
        level->index && !level->padding &&
        isa_and_nonnull<semantic::SVElementSelectExpressionOp>(
            level->semanticNode) &&
        *sim::getPackedWidth(base.type) % *sim::getPackedWidth(level->type) ==
            0)
      return level;
  }
  return nullptr;
}

FailureOr<UnitLowering::CapturedLValue>
UnitLowering::selectOperand(const CapturedLValue &destination,
                            const CapturedLValue *level, unsigned ordinal,
                            Location location) {
  using Kind = CapturedLValue::Kind;
  if (&destination == level) {
    const CapturedLValue &pattern = level->children.front();
    if (isa<sim::UnpackedArrayType>(pattern.type)) {
      CapturedLValue operand = pattern.children[ordinal];
      operand.resultLow = 0;
      return operand;
    }
    unsigned width = *sim::getPackedWidth(level->type);
    CapturedLValue element =
        captureBits(pattern, uint64_t(ordinal) * width, width, location);
    if (element.children.size() == 1 &&
        element.children.front().type == level->type)
      return element.children.front();
    // Keep the type of the element, which can differ from that of its operands.
    element.semanticNode = level->semanticNode;
    element.type = level->type;
    return element;
  }
  FailureOr<CapturedLValue> base =
      selectOperand(destination.children.front(), level, ordinal, location);
  if (failed(base))
    return failure();
  CapturedLValue selected = destination;
  if (destination.kind == Kind::PackedValueSlice) {
    if (base->kind == Kind::Reference) {
      CapturedLValue whole;
      whole.kind = Kind::Concatenation;
      whole.semanticNode = base->semanticNode;
      whole.type = base->type;
      whole.children.push_back(std::move(*base));
      base = std::move(whole);
    }
    return selectCapturedPart(std::move(selected), std::move(*base), location);
  }
  if (base->kind == Kind::AggregateSlice && base->indices.empty() &&
      destination.kind == Kind::AggregateElement)
    return base->children[destination.ordinal];
  if (base->kind == Kind::Reference &&
      isa<sim::RefType>(base->reference.getType())) {
    auto type = sim::RefType::get(function.getContext(), destination.type);
    selected.children.clear();
    selected.kind = Kind::Reference;
    if (destination.kind == Kind::AggregateElement &&
        isa<sim::UnpackedStructType, sim::UnpackedArrayType>(base->type))
      selected.reference = sim::SimRefSubelementOp::create(
          builder, location, type, base->reference,
          builder.getDenseI64ArrayAttr({destination.ordinal}));
    else if (destination.kind == Kind::AggregateDynamicElement)
      selected.reference = sim::SimRefArrayElementOp::create(
          builder, location, type, base->reference, destination.index);
    if (selected.reference) {
      selected.index = {};
      return selected;
    }
  }
  selected = destination;
  selected.children.front() = std::move(*base);
  return selected;
}

LogicalResult UnitLowering::writeIndexedOperand(
    const CapturedLValue &destination, const CapturedLValue &level, Value value,
    bool sourceSigned, bool nonblocking, Location location, Value delay,
    StoredValue stored) {
  // The index, evaluated once, names the operand to write. An invalid index
  // names none (IEEE 1800-2023 7.4.5, 11.5.1).
  const CapturedLValue &pattern = level.children.front();
  auto [bits, known] = splitKnownBits(level.index, location);
  auto integer = cast<IntegerType>(bits.getType());
  auto array = dyn_cast<sim::UnpackedArrayType>(pattern.type);
  unsigned width = array ? 0 : *sim::getPackedWidth(level.type);
  unsigned count = array ? pattern.children.size()
                         : *sim::getPackedWidth(pattern.type) / width;
  Block *resume = addBlock();
  for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
    int64_t position;
    if (array)
      position = array.getLeft() >= array.getRight()
                     ? array.getLeft() - int64_t(ordinal)
                     : array.getLeft() + int64_t(ordinal);
    else
      position = int64_t(ordinal) * width;
    if (!array && !llvm::isUIntN(integer.getWidth(), position))
      continue;
    Value expected = arith::ConstantOp::create(
        builder, location, integer,
        builder.getIntegerAttr(integer, APInt(integer.getWidth(), position,
                                              /*isSigned=*/true,
                                              /*implicitTrunc=*/true)));
    Value matches = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, bits, expected);
    matches = conjoin(builder, location, known, matches);
    Block *write = addBlock();
    Block *next = addBlock();
    cf::CondBranchOp::create(builder, location, matches, write, ValueRange{},
                             next, ValueRange{});
    setCurrent(write);
    FailureOr<CapturedLValue> operand =
        selectOperand(destination, &level, ordinal, location);
    if (failed(operand) ||
        failed(writeCapturedLValue(*operand, value, sourceSigned, nonblocking,
                                   location, delay, stored)))
      return failure();
    cf::BranchOp::create(builder, location, resume, ValueRange{});
    setCurrent(next);
  }
  cf::BranchOp::create(builder, location, resume, ValueRange{});
  setCurrent(resume);
  return success();
}

bool UnitLowering::mayHoldUnknownBits(Operation *node) {
  if (!loweringInputs.unionsShareUnknownBits)
    return false;
  if (!node || isFourStateUnionPart(node))
    return true;
  while (true) {
    // A select through a virtual interface names the port of a modport.
    auto path = node->getAttrOfType<StringAttr>("referenced_path");
    if (path && loweringInputs.unknownBitReferences.contains(path))
      return true;
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(node))
      return !path;
    SmallVector<Operation *> children = getChildren(node);
    if (children.empty())
      return true;
    node = children.front();
  }
}

FailureOr<Value> UnitLowering::packedWritePath(const CapturedLValue &target,
                                               bool nonblocking,
                                               Location location) {
  using Kind = CapturedLValue::Kind;
  const CapturedLValue *base = &target;
  SmallVector<const CapturedLValue *, 4> parts;
  while ((base->kind == Kind::PackedValueSlice ||
          base->kind == Kind::AggregateElement) &&
         base->children.size() == 1 &&
         sim::getPackedWidth(base->children.front().type)) {
    parts.push_back(base);
    base = &base->children.front();
  }
  if (base->kind != Kind::Reference || !base->reference ||
      !isa<sim::ArgumentRefType, sim::ReferencePathType>(
          base->reference.getType()))
    return Value{};
  Value reference = base->reference;
  Type parent = getReferenceElementType(reference);
  if (!parent || !sim::getPackedWidth(parent))
    return Value{};
  if (nonblocking) {
    // The other bits keep the value that they have when the update is made
    // (IEEE 1800-2023 10.4.2). A path takes an update of the whole value.
    if (parts.empty()) {
      if (!isa<sim::ArgumentRefType>(reference.getType()))
        return Value{};
      parts.push_back(base);
    }
  } else if (parts.empty() || !hasTwoStateBits(parent) ||
             !mayHoldUnknownBits(base->semanticNode)) {
    // A blocking write can replace the whole value, unless that would clear
    // the X and Z bits under its 2-state bits (6.11.2, 7.3).
    return Value{};
  }
  auto constant = [&](int64_t number) -> Value {
    return arith::ConstantIntOp::create(builder, location, number, 64);
  };
  // Each path names bits of one packed value, so that a part-select over an end
  // of the value cannot reach what is next to it (11.5.1).
  for (const CapturedLValue *part : llvm::reverse(parts)) {
    FailureOr<Value> owner = toArgumentReference(reference, parent, location);
    auto descriptor = describeContainerElement(part->type, location);
    if (failed(owner) || failed(descriptor))
      return failure();
    Value low;
    if (part->index) {
      auto [bits, known] = splitKnownBits(part->index, location);
      FailureOr<Value> index =
          convertIndexToI64(bits, /*sourceSigned=*/true, location);
      if (failed(index))
        return failure();
      low = *index;
      if (part->padding)
        low = arith::SubIOp::create(builder, location, low,
                                    constant(part->padding));
      // An unknown index selects no bits.
      if (isa<sim::LogicType>(part->index.getType()))
        low = arith::SelectOp::create(
            builder, location, known, low,
            constant(std::numeric_limits<int64_t>::min()));
    } else if (part->kind == Kind::AggregateElement) {
      auto member =
          sim::getAggregateProvenanceSubelement(parent, part->ordinal);
      if (!member)
        return failure();
      low = constant(member->first);
    } else {
      low = constant(static_cast<int64_t>(part->lowBit) - part->padding);
    }
    reference = sim::SimReferencePathAggregateElementOp::create(
        builder, location,
        sim::ReferencePathType::get(builder.getContext(), part->type),
        function.getBody().front().getArgument(0), *owner, low, /*left=*/0,
        /*right=*/*sim::getPackedWidth(parent) - 1, /*elementSpan=*/1,
        descriptor->typeID, descriptor->kind, descriptor->flags,
        descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds));
    parent = part->type;
  }
  return reference;
}

Value UnitLowering::assignsPartNaN(const CapturedLValue &destination,
                                   Location location) {
  if (!assignedPart.realValue || assignedPart.target == &destination ||
      isa<FloatType>(destination.type))
    return {};
  Value isNaN = arith::CmpFOp::create(
      builder, location, arith::CmpFPredicate::UNE, assignedPart.realValue,
      assignedPart.realValue);
  return conjoin(builder, location, assignedPart.valid, isNaN);
}

LogicalResult UnitLowering::writeCapturedLValue(CapturedLValue &destination,
                                                Value value, bool sourceSigned,
                                                bool nonblocking,
                                                Location location, Value delay,
                                                StoredValue stored) {
  if (writesLowBank && !namesDriver(destination))
    return success();
  if (const CapturedLValue *level = findOperandIndex(destination))
    return writeIndexedOperand(destination, *level, value, sourceSigned,
                               nonblocking, location, delay, stored);
  auto nextAssignedPart = [&]() -> AssignedPart {
    if (assignedPart.target)
      return assignedPart;
    Value realValue;
    if (isa<FloatType>(destination.type) && isa<FloatType>(value.getType())) {
      Operation *def = value.getDefiningOp();
      Attribute constant;
      bool finiteConstant = matchPattern(value, m_Constant(&constant)) &&
                            isa<FloatAttr>(constant) &&
                            !cast<FloatAttr>(constant).getValue().isNaN();
      if (!finiteConstant &&
          (!def || !isa<arith::SIToFPOp, arith::UIToFPOp>(def)))
        realValue = value;
    }
    return AssignedPart{&destination, realValue, Value{}};
  };
  llvm::SaveAndRestore<AssignedPart> assigned(assignedPart, nextAssignedPart());
  llvm::SaveAndRestore<bool> writing(writingCapturedLValue, true);
  llvm::SaveAndRestore<bool> recorded(
      writtenBitsRecorded,
      writtenBitsRecorded || recordPartWrite(destination, nonblocking));
  if ((!nonblocking || observeNonblockingWrites) && !memberWriteRecorded)
    recordImplicitWrite(destination.reference, nonblocking);
  llvm::SaveAndRestore<bool> memberRecorded(memberWriteRecorded, false);
  // A ref can name a variable with pending transitions. Carry the bits
  // assigned through every enclosing packed view (11.5.1, 13.5.2). Reading
  // the visible value around a part would request changes to its neighbors.
  if (!nonblocking && snapshot.hasVariablePaths() &&
      destination.children.size() == 1 &&
      sim::getPackedWidth(destination.type)) {
    auto *root = &destination;
    while (root->children.size() == 1 &&
           (root->kind == CapturedLValue::Kind::PackedValueSlice ||
            root->kind == CapturedLValue::Kind::AggregateElement) &&
           sim::getPackedWidth(root->children.front().type))
      root = &root->children.front();
    if (root != &destination && root->kind == CapturedLValue::Kind::Reference &&
        isa<sim::ArgumentRefType, sim::ReferencePathType>(
            root->reference.getType())) {
      auto ref = toArgumentReference(root->reference, root->type, location);
      auto patch = convert(value, destination.type, sourceSigned, location,
                           isSignedNode(destination.semanticNode));
      auto mask = createFixedBitConstant(destination.type, true, location);
      if (failed(ref) || failed(patch) || failed(mask))
        return failure();
      for (auto *level = &destination; level != root;
           level = &level->children.front())
        if (failed(positionInParent(*level, *patch, *mask, location)))
          return failure();
      recordImplicitWrite(root->reference);
      sim::SimArgumentRefStoreOp::create(builder, location, *patch, *ref,
                                         *mask);
      return success();
    }
  }
  // IEEE 1800-2023 6.11.2, 7.3: a blocking write to a part of 2-state
  // storage that shares 4-state storage leaves the X and Z bits around it. The
  // cases below read the 2-state value around the part, which has lost them.
  if (!nonblocking && !continuousProjection && timingPathMaskedPlans.empty()) {
    SmallVector<const CapturedLValue *> levels;
    CapturedLValue *base = nullptr, bits;
    CapturedLValue *owner = getUnknownBitsOwner(destination, levels, &base);
    if (!owner && base && !sim::getPackedWidth(base->type))
      if (Value storage = viewUnknownStorageBits(builder, location,
                                                 base->reference, base->type)) {
        bits.semanticNode = base->semanticNode;
        bits.type = cast<sim::RefType>(storage.getType()).getElementType();
        bits.reference = storage;
        owner = &bits;
      }
    if (owner) {
      FailureOr<Value> converted =
          convert(value, destination.type, sourceSigned, location,
                  isSignedNode(destination.semanticNode));
      if (failed(converted))
        return failure();
      return mergeIntoUnknownBitsOwner(*owner, levels, *converted, location);
    }
  }
  if (!continuousProjection) {
    FailureOr<Value> path = packedWritePath(destination, nonblocking, location);
    if (failed(path))
      return failure();
    if (*path) {
      CapturedLValue part;
      part.semanticNode = destination.semanticNode;
      part.type = destination.type;
      part.reference = *path;
      return writeCapturedLValue(part, value, sourceSigned, nonblocking,
                                 location, delay, stored);
    }
  }
  switch (destination.kind) {
  case CapturedLValue::Kind::Missing:
    return success();
  case CapturedLValue::Kind::CovergroupOption:
    if (nonblocking) {
      auto converted = convert(value, destination.type, sourceSigned, location,
                               isSignedNode(destination.semanticNode));
      if (failed(converted))
        return failure();
      Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
      Value mask = zero;
      if (!isa<sim::StringType>(destination.type)) {
        auto width = sim::getPackedWidth(destination.type);
        if (!width || *width > 32)
          return failure();
        mask = arith::ConstantIntOp::create(builder, location,
                                            (uint64_t{1} << *width) - 1, 64);
        converted = convert(*converted, builder.getI64Type(), false, location);
        if (failed(converted))
          return failure();
      }
      return enqueueCapturedCovergroupOption(destination, *converted, mask,
                                             zero, false, location, delay);
    }
    return storeCapturedCovergroupOption(destination, value, sourceSigned,
                                         location);
  case CapturedLValue::Kind::StringValueCharacter: {
    if (nonblocking && destination.children.front().kind !=
                           CapturedLValue::Kind::CovergroupOption)
      return emitError(location)
                 << "a character of this string cannot be written in place; "
                    "assign the whole string instead",
             failure();
    if (nonblocking) {
      auto character =
          convert(value, builder.getI8Type(), sourceSigned, location);
      if (failed(character))
        return failure();
      Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
      return enqueueCapturedCovergroupOption(
          destination.children.front(), *character, zero, destination.index,
          true, location, delay);
    }
    auto string = loadCapturedLValue(destination.children.front(), location);
    auto character =
        convert(value, builder.getI8Type(), sourceSigned, location);
    if (failed(string) || failed(character))
      return failure();
    Value updated = sim::SimStringPutcOp::create(
        builder, location, sim::StringType::get(function.getContext()), *string,
        destination.index, *character);
    return writeCapturedLValue(destination.children.front(), updated, false,
                               false, location);
  }
  case CapturedLValue::Kind::Reference: {
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    // The value that the variable already has is no event (9.4.2).
    bool compared = stored != StoredValue::Owned;
    Value current;
    if (compared && !nonblocking && !continuousProjection)
      current = loadAssignedContainer(destination, location);
    Value published = *converted;
    if (current)
      published = sim::SimContainerCloneOp::create(
          builder, location, current.getType(), *converted, current,
          /*owned=*/stored == StoredValue::New);
    else if (stored == StoredValue::Borrowed)
      published = cloneSequentialValue(*converted, location);
    auto pathDelays = destination.semanticNode
                          ? sim::get<sim::metadata::PropagationDelays>(
                                destination.semanticNode)
                          : DenseI64ArrayAttr{};
    if (continuousProjection && pathDelays)
      continuousProjection->ignored.push_back(published);
    if (continuousProjection && !pathDelays) {
      Value target = destination.reference;
      Type type = destination.type;
      bool driver = target && isa<sim::DriverType>(target.getType());
      if (driver)
        type = cast<sim::DriverType>(target.getType()).getElementType();
      else if (target) {
        if (!isa<sim::RefType>(target.getType()))
          return emitError(location)
                 << "delayed assignment requires static storage";
        type = getReferenceElementType(target);
      }
      if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
        for (unsigned i = 0; i < sim::getAggregateNumElements(type); ++i) {
          CapturedLValue field;
          field.type = sim::getAggregateElementType(type, i);
          field.semanticNode = destination.semanticNode;
          auto path = builder.getDenseI64ArrayAttr({i});
          if (driver)
            field.reference = sim::SimDriverSubelementOp::create(
                builder, location,
                sim::DriverType::get(function.getContext(), field.type), target,
                path);
          else if (target)
            field.reference = sim::SimRefSubelementOp::create(
                builder, location,
                sim::RefType::get(function.getContext(), field.type), target,
                path);
          Value part = sim::SimAggregateExtractOp::create(
              builder, location, field.type, published, i);
          if (failed(writeCapturedLValue(field, part, false, false, location,
                                         {}, StoredValue::Owned)))
            return failure();
        }
        return success();
      }
      // The complete converted sample determines the deadline (LRM
      // 15988-15993).
      if (!target || type != published.getType())
        continuousProjection->ignored.push_back(published);
      if (!target)
        return success();
      if (type != published.getType()) {
        auto scalar = toPackedScalar(published, location);
        if (failed(scalar))
          return failure();
        published = extractBitStreamWindow(builder, location, *scalar,
                                           destination.sourceLow,
                                           *sim::getPackedWidth(type));
      }
      continuousProjection->stores.emplace_back(target, published);
      return success();
    }
    if (isClippedDriver(destination)) {
      if (!destination.reference)
        return success();
      Type inside = cast<sim::DriverType>(destination.reference.getType())
                        .getElementType();
      FailureOr<Value> scalar = toPackedScalar(published, location);
      if (failed(scalar))
        return failure();
      published = extractScalarBits(*scalar, destination.sourceLow,
                                    *sim::getPackedWidth(inside), location);
    }
    Type referenceType = destination.reference.getType();
    if (isa<sim::ManagedRefType>(referenceType)) {
      if (nonblocking)
        sim::SimManagedNBAEnqueueOp::create(builder, location, published,
                                            destination.reference, delay);
      else
        sim::SimManagedStoreOp::create(builder, location, published,
                                       destination.reference);
    } else if (isa<sim::RefType>(referenceType)) {
      if (std::optional<uint64_t> siteID =
              getProceduralTimingPathStorageID(destination.reference)) {
        sim::SimRefStoreProceduralPathOp::create(
            builder, location, destination.reference, published,
            nonblocking ? delay : Value{},
            builder.getI64IntegerAttr(*siteID),
            builder.getBoolAttr(nonblocking));
        return success();
      }
      TimingPathMaskedPlan *storagePlan = nullptr;
      Operation *root = destination.semanticNode;
      while (isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                             semantic::SVRangeSelectExpressionOp,
                             semantic::SVMemberAccessExpressionOp>(root)) {
        SmallVector<Operation *> children = getChildren(root);
        if (children.empty())
          break;
        root = children.front();
      }
      if (auto nodeID = root ? root->getAttrOfType<IntegerAttr>("node_id")
                             : IntegerAttr{}) {
        auto found =
            timingPathMaskedPlans.find(nodeID.getValue().getZExtValue());
        if (found != timingPathMaskedPlans.end() &&
            found->second.proceduralStorage) {
          storagePlan = &found->second;
          usedTimingPathMaskedPlans.insert(nodeID.getValue().getZExtValue());
        }
      }
      if (storagePlan) {
        std::optional<unsigned> width =
            sim::getPackedWidth(published.getType());
        auto maskType =
            dyn_cast<IntegerType>(storagePlan->coverageMask.getType());
        if (!width || !maskType || maskType.getWidth() != *width ||
            storagePlan->groups.empty() ||
            storagePlan->groups.size() > UINT32_MAX)
          return function.emitError("invalid procedural timing path plan");
        Value previous = sim::SimRefLoadOp::create(
            builder, location, published.getType(), destination.reference);
        auto logicType = sim::LogicType::get(function.getContext(), *width);
        auto toLogic = [&](Value scalar) -> FailureOr<Value> {
          if (!isa<IntegerType, sim::LogicType>(scalar.getType())) {
            FailureOr<Value> packed = toPackedScalar(scalar, location);
            if (failed(packed))
              return failure();
            scalar = *packed;
          }
          if (isa<sim::LogicType>(scalar.getType()))
            return scalar;
          return Value(sim::SimLogicFromBitsOp::create(builder, location,
                                                       logicType, scalar));
        };
        FailureOr<Value> previousLogic = toLogic(previous);
        FailureOr<Value> publishedLogic = toLogic(published);
        if (failed(previousLogic) || failed(publishedLogic))
          return function.emitError(
              "procedural timing path value is not a packed scalar");
        APInt zero = APInt::getZero(*width);
        APInt ones = APInt::getAllOnes(*width);
        Value zeroMask =
            arith::ConstantOp::create(builder, location, maskType,
                                      builder.getIntegerAttr(maskType, zero));
        Value onesMask =
            arith::ConstantOp::create(builder, location, maskType,
                                      builder.getIntegerAttr(maskType, ones));
        auto packPulseTransitions = [&](const std::array<Value, 12> &masks) {
          IntegerType packedType = builder.getIntegerType(*width * 12);
          if (llvm::all_equal(masks)) {
            APInt replicate = APInt::getZero(packedType.getWidth());
            for (unsigned transition = 0; transition != 12; ++transition)
              replicate.setBit(transition * *width);
            Value extended = arith::ExtUIOp::create(builder, location,
                                                    packedType, masks.front());
            Value factor = arith::ConstantOp::create(
                builder, location, packedType,
                builder.getIntegerAttr(packedType, replicate));
            return Value(
                arith::MulIOp::create(builder, location, extended, factor));
          }
          Value packed =
              arith::ConstantOp::create(builder, location, packedType,
                                        builder.getIntegerAttr(packedType, 0));
          for (auto [transition, mask] : llvm::enumerate(masks)) {
            Value extended =
                arith::ExtUIOp::create(builder, location, packedType, mask);
            if (transition != 0) {
              Value shift = arith::ConstantOp::create(
                  builder, location, packedType,
                  builder.getIntegerAttr(packedType, transition * *width));
              extended =
                  arith::ShLIOp::create(builder, location, extended, shift);
            }
            packed = arith::OrIOp::create(builder, location, packed, extended);
          }
          return packed;
        };
        auto remainingPathDelay = [&](const TimingPathDelayGroup &group) {
          if (!storagePlan->qualificationTime)
            return group.delay;
          Value now = sim::SimTimeNowOp::create(
              builder, location, builder.getI64Type(),
              function.getBody().front().getArgument(0));
          Value elapsed = arith::SubIOp::create(builder, location, now,
                                                storagePlan->qualificationTime);
          Value declared = arith::ConstantOp::create(
              builder, location, builder.getI64Type(),
              builder.getI64IntegerAttr(group.delayTicks));
          Value expired = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::uge, elapsed, declared);
          Value remaining =
              arith::SubIOp::create(builder, location, declared, elapsed);
          remaining = arith::SelectOp::create(
              builder, location, expired,
              arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(0)),
              remaining);
          // IEEE 1800-2017 30.4 and 30.5 measure a module-path delay from
          // the qualifying source transition. A procedural destination may
          // execute after an explicit delay, so schedule only the unelapsed
          // remainder instead of incorrectly adding both delays.
          return Value(sim::SimTimeScaleOp::create(
              builder, location, sim::TimeType::get(function.getContext()),
              remaining, builder.getI64IntegerAttr(1),
              builder.getBoolAttr(false)));
        };
        Value writeMask = proceduralTimingWriteMask.value_or(onesMask);
        auto consume = [&](Value changed) {
          Value consumed =
              arith::AndIOp::create(builder, location, changed, writeMask);
          Value retained =
              arith::XOrIOp::create(builder, location, consumed, onesMask);
          for (Value pendingRef : storagePlan->edgePending) {
            Value pending = sim::SimRefLoadOp::create(builder, location,
                                                      maskType, pendingRef);
            pending =
                arith::AndIOp::create(builder, location, pending, retained);
            sim::SimRefStoreOp::create(builder, location, pending, pendingRef);
          }
        };
        uint32_t groupCount = storagePlan->groups.size();
        if (storagePlan->transitionIndependent) {
          Value changed = sim::SimLogicCaseDifferenceMaskOp::create(
              builder, location, maskType, *previousLogic, *publishedLogic);
          consume(changed);
          for (auto [index, group] : llvm::enumerate(storagePlan->groups)) {
            Value active = group.masks.front();
            Value pulseTransitions = group.pulseControlled
                                         ? packPulseTransitions(group.masks)
                                         : Value{};
            Value delay = remainingPathDelay(group);
            sim::SimRefStoreInertialPathOp::create(
                builder, location, destination.reference, published, writeMask,
                storagePlan->coverageMask, active, active, active,
                pulseTransitions, delay, delay, delay,
                builder.getI64IntegerAttr(storagePlan->siteID),
                builder.getI32IntegerAttr(0),
                builder.getI32IntegerAttr(static_cast<uint32_t>(index)),
                builder.getI32IntegerAttr(groupCount),
                builder.getBoolAttr(nonblocking),
                builder.getI64IntegerAttr(
                    group.pulseControlled ? group.pulseReject : -1),
                builder.getI64IntegerAttr(
                    group.pulseControlled ? group.pulseError : -1),
                builder.getBoolAttr(group.pulseControlled &&
                                    group.pulseOnDetect),
                builder.getBoolAttr(group.pulseControlled &&
                                    group.pulseShowCancelled));
          }
          return success();
        }
        std::array<Value, 4> oldSymbols;
        std::array<Value, 4> newSymbols;
        for (unsigned symbol = 0; symbol != 3; ++symbol) {
          bool one = symbol == 1;
          bool unknown = symbol == 2;
          Value constant = sim::SimLogicConstantOp::create(
              builder, location, logicType,
              builder.getIntegerAttr(maskType, one ? ones : zero),
              builder.getIntegerAttr(maskType, unknown ? ones : zero));
          auto equalMask = [&](Value value) -> Value {
            Value difference = sim::SimLogicCaseDifferenceMaskOp::create(
                builder, location, maskType, value, constant);
            return arith::XOrIOp::create(builder, location, difference,
                                         onesMask);
          };
          oldSymbols[symbol] = equalMask(*previousLogic);
          newSymbols[symbol] = equalMask(*publishedLogic);
        }
        auto remaining = [&](const std::array<Value, 4> &symbols) {
          Value used =
              arith::OrIOp::create(builder, location, symbols[0], symbols[1]);
          used = arith::OrIOp::create(builder, location, used, symbols[2]);
          return Value(
              arith::XOrIOp::create(builder, location, used, onesMask));
        };
        oldSymbols[3] = remaining(oldSymbols);
        newSymbols[3] = remaining(newSymbols);
        constexpr std::array<unsigned, 12> from = {0, 1, 0, 3, 1, 3,
                                                   0, 2, 1, 2, 2, 3};
        constexpr std::array<unsigned, 12> to = {1, 0, 3, 1, 3, 0,
                                                 2, 1, 2, 0, 3, 2};
        std::array<Value, 12> transitions;
        Value changed = zeroMask;
        for (unsigned index = 0; index != 12; ++index) {
          transitions[index] =
              arith::AndIOp::create(builder, location, oldSymbols[from[index]],
                                    newSymbols[to[index]]);
          changed = arith::OrIOp::create(builder, location, changed,
                                         transitions[index]);
        }
        consume(changed);
        for (auto [index, group] : llvm::enumerate(storagePlan->groups)) {
          std::array<Value, 3> masks{zeroMask, zeroMask, zeroMask};
          auto add = [&, &group = group](unsigned bank, unsigned transition) {
            Value selected = arith::AndIOp::create(builder, location,
                                                   group.masks[transition],
                                                   transitions[transition]);
            masks[bank] =
                arith::OrIOp::create(builder, location, masks[bank], selected);
          };
          for (unsigned transition : {0u, 3u, 7u})
            add(0, transition);
          for (unsigned transition : {1u, 5u, 9u})
            add(1, transition);
          for (unsigned transition : {2u, 4u, 10u})
            add(2, transition);
          for (unsigned transition : {6u, 8u, 11u})
            add(0, transition);
          Value pulseTransitions = group.pulseControlled
                                       ? packPulseTransitions(group.masks)
                                       : Value{};
          Value delay = remainingPathDelay(group);
          sim::SimRefStoreInertialPathOp::create(
              builder, location, destination.reference, published, writeMask,
              storagePlan->coverageMask, masks[0], masks[1], masks[2],
              pulseTransitions, delay, delay, delay,
              builder.getI64IntegerAttr(storagePlan->siteID),
              builder.getI32IntegerAttr(0),
              builder.getI32IntegerAttr(static_cast<uint32_t>(index)),
              builder.getI32IntegerAttr(groupCount),
              builder.getBoolAttr(nonblocking),
              builder.getI64IntegerAttr(
                  group.pulseControlled ? group.pulseReject : -1),
              builder.getI64IntegerAttr(group.pulseControlled ? group.pulseError
                                                              : -1),
              builder.getBoolAttr(group.pulseControlled && group.pulseOnDetect),
              builder.getBoolAttr(group.pulseControlled &&
                                  group.pulseShowCancelled));
        }
        return success();
      }
      if (nonblocking)
        enqueueNonblockingStore(published, destination.reference, delay,
                                location);
      else {
        auto store = sim::SimRefStoreOp::create(builder, location, published,
                                                destination.reference);
        if (continuousStore)
          sim::mark<sim::metadata::ContinuousStore>(store);
      }
    } else if (isa<sim::ArgumentRefType>(referenceType)) {
      if (nonblocking) {
        emitError(location)
            << "nonblocking assignment to this ref argument is not supported";
        return failure();
      }
      sim::SimArgumentRefStoreOp::create(builder, location, published,
                                         destination.reference);
    } else if (isa<sim::ReferencePathType>(referenceType)) {
      if (nonblocking)
        sim::SimReferencePathNBAEnqueueOp::create(builder, location, published,
                                                  destination.reference, delay);
      else if (failed(storeReference(destination.reference, published, location,
                                     StoredValue::Owned)))
        return failure();
    } else if (isa<sim::DriverType>(referenceType)) {
      if (nonblocking) {
        emitError(location) << "nonblocking assignment cannot target a driver";
        return failure();
      }
      bool userRaw = isUserNetDriver(destination.reference);
      auto delays = pathDelays
                        ? pathDelays
                        : sim::get<sim::metadata::PropagationDelays>(function);
      TimingPathMaskedPlan *maskedPlan = nullptr;
      Operation *driverNode = destination.semanticNode;
      while (
          isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                          semantic::SVRangeSelectExpressionOp,
                          semantic::SVMemberAccessExpressionOp>(driverNode)) {
        SmallVector<Operation *> children = getChildren(driverNode);
        if (children.empty())
          break;
        driverNode = children.front();
      }
      if (auto nodeID = driverNode
                            ? driverNode->getAttrOfType<IntegerAttr>("node_id")
                            : IntegerAttr{}) {
        auto found =
            timingPathMaskedPlans.find(nodeID.getValue().getZExtValue());
        if (found != timingPathMaskedPlans.end()) {
          maskedPlan = &found->second;
          usedTimingPathMaskedPlans.insert(nodeID.getValue().getZExtValue());
        }
      }
      if (!maskedPlan && timingPathMaskedPlan)
        maskedPlan = &*timingPathMaskedPlan;
      if (maskedPlan) {
        auto codeUnitID = function->getAttrOfType<IntegerAttr>("code_unit_id");
        std::optional<unsigned> drivenWidth =
            sim::getPackedWidth(published.getType());
        auto maskType =
            dyn_cast<IntegerType>(maskedPlan->coverageMask.getType());
        if (!codeUnitID || !drivenWidth || !maskType ||
            maskType.getWidth() != *drivenWidth || maskedPlan->groups.empty() ||
            maskedPlan->groups.size() > UINT32_MAX ||
            nextInertialDriveComponent > UINT32_MAX)
          return function.emitError("invalid masked timing path drive plan");
        uint32_t component =
            static_cast<uint32_t>(nextInertialDriveComponent++);
        uint32_t groupCount = static_cast<uint32_t>(maskedPlan->groups.size());
        auto logicType =
            sim::LogicType::get(function.getContext(), *drivenWidth);
        auto toLogic = [&](Value value) -> FailureOr<Value> {
          if (!isa<IntegerType, sim::LogicType>(value.getType())) {
            FailureOr<Value> scalar = toPackedScalar(value, location);
            if (failed(scalar))
              return failure();
            value = *scalar;
          }
          if (isa<sim::LogicType>(value.getType()))
            return value;
          return Value(sim::SimLogicFromBitsOp::create(builder, location,
                                                       logicType, value));
        };
        // A two-state member can still be an undriven contribution to a
        // four-state net. Classify the transition before member conversion.
        Value previousLogic = sim::SimDriverReadOp::create(
            builder, location, logicType, destination.reference);
        FailureOr<Value> publishedLogic = toLogic(published);
        if (failed(publishedLogic))
          return function.emitError(
              "timing path driver value is not a packed scalar");
        APInt zero = APInt::getZero(*drivenWidth);
        APInt ones = APInt::getAllOnes(*drivenWidth);
        Value zeroMask =
            arith::ConstantOp::create(builder, location, maskType,
                                      builder.getIntegerAttr(maskType, zero));
        Value onesMask =
            arith::ConstantOp::create(builder, location, maskType,
                                      builder.getIntegerAttr(maskType, ones));
        auto packDriverPulseTransitions =
            [&](const std::array<Value, 12> &masks) {
              IntegerType packedType =
                  builder.getIntegerType(*drivenWidth * 12);
              if (llvm::all_equal(masks)) {
                APInt replicate = APInt::getZero(packedType.getWidth());
                for (unsigned transition = 0; transition != 12; ++transition)
                  replicate.setBit(transition * *drivenWidth);
                Value extended = arith::ExtUIOp::create(
                    builder, location, packedType, masks.front());
                Value factor = arith::ConstantOp::create(
                    builder, location, packedType,
                    builder.getIntegerAttr(packedType, replicate));
                return Value(
                    arith::MulIOp::create(builder, location, extended, factor));
              }
              Value packed = arith::ConstantOp::create(
                  builder, location, packedType,
                  builder.getIntegerAttr(packedType, 0));
              for (auto [transition, mask] : llvm::enumerate(masks)) {
                Value extended =
                    arith::ExtUIOp::create(builder, location, packedType, mask);
                if (transition != 0) {
                  Value shift = arith::ConstantOp::create(
                      builder, location, packedType,
                      builder.getIntegerAttr(packedType,
                                             transition * *drivenWidth));
                  extended =
                      arith::ShLIOp::create(builder, location, extended, shift);
                }
                packed =
                    arith::OrIOp::create(builder, location, packed, extended);
              }
              return packed;
            };
        auto consumeEdgePending = [&](Value consumed) {
          if (maskedPlan->edgePending.empty())
            return;
          Value retainedMask =
              arith::XOrIOp::create(builder, location, consumed, onesMask);
          for (Value pendingRef : maskedPlan->edgePending) {
            Value pending = sim::SimRefLoadOp::create(builder, location,
                                                      maskType, pendingRef);
            Value retained =
                arith::AndIOp::create(builder, location, pending, retainedMask);
            sim::SimRefStoreOp::create(builder, location, retained, pendingRef);
          }
        };
        if (maskedPlan->transitionIndependent) {
          Value consumed = sim::SimLogicCaseDifferenceMaskOp::create(
              builder, location, maskType, previousLogic, *publishedLogic);
          consumeEdgePending(consumed);
          for (auto [index, group] : llvm::enumerate(maskedPlan->groups)) {
            Value mask = group.masks.front();
            Value pulseTransitions =
                group.pulseControlled ? packDriverPulseTransitions(group.masks)
                                      : Value{};
            auto drive = sim::SimDriverDriveInertialPathOp::create(
                builder, location, destination.reference, published,
                maskedPlan->coverageMask, mask, mask, mask, pulseTransitions,
                group.delay, group.delay, group.delay, codeUnitID,
                builder.getI32IntegerAttr(component),
                builder.getI32IntegerAttr(static_cast<uint32_t>(index)),
                builder.getI32IntegerAttr(groupCount),
                builder.getBoolAttr(deferDriverResolution || userRaw),
                builder.getI64IntegerAttr(
                    group.pulseControlled ? group.pulseReject : -1),
                builder.getI64IntegerAttr(
                    group.pulseControlled ? group.pulseError : -1),
                builder.getBoolAttr(group.pulseControlled &&
                                    group.pulseOnDetect),
                builder.getBoolAttr(group.pulseControlled &&
                                    group.pulseShowCancelled));
            if (userRaw)
              sim::mark<sim::metadata::UserNetRawDrive>(drive);
          }
          return success();
        }
        std::array<Value, 12> transitionMasks;
        {
          // Edge-sensitive path qualification needs to consume only bits
          // which actually publish.  Ordinary paths deliberately avoid this
          // four-state transition expansion: the runtime already owns the
          // pending target and IEEE 1800-2017 30.7 requires that target when
          // classifying the trailing edge of a pulse.
          std::array<Value, 4> previousSymbols;
          std::array<Value, 4> publishedSymbols;
          for (unsigned symbol = 0; symbol != 3; ++symbol) {
            bool one = symbol == 1;
            bool unknown = symbol == 2;
            Value constant = sim::SimLogicConstantOp::create(
                builder, location, logicType,
                builder.getIntegerAttr(maskType, one ? ones : zero),
                builder.getIntegerAttr(maskType, unknown ? ones : zero));
            auto symbolMask = [&](Value value) -> Value {
              Value difference = sim::SimLogicCaseDifferenceMaskOp::create(
                  builder, location, maskType, value, constant);
              return arith::XOrIOp::create(builder, location, difference,
                                           onesMask);
            };
            previousSymbols[symbol] = symbolMask(previousLogic);
            publishedSymbols[symbol] = symbolMask(*publishedLogic);
          }
          auto remainingSymbol = [&](const std::array<Value, 4> &symbols) {
            Value used =
                arith::OrIOp::create(builder, location, symbols[0], symbols[1]);
            used = arith::OrIOp::create(builder, location, used, symbols[2]);
            return Value(
                arith::XOrIOp::create(builder, location, used, onesMask));
          };
          previousSymbols[3] = remainingSymbol(previousSymbols);
          publishedSymbols[3] = remainingSymbol(publishedSymbols);
          constexpr std::array<unsigned, 12> fromSymbols = {0, 1, 0, 3, 1, 3,
                                                            0, 2, 1, 2, 2, 3};
          constexpr std::array<unsigned, 12> toSymbols = {1, 0, 3, 1, 3, 0,
                                                          2, 1, 2, 0, 3, 2};
          Value consumed = zeroMask;
          for (unsigned transition = 0; transition != 12; ++transition) {
            transitionMasks[transition] = arith::AndIOp::create(
                builder, location, previousSymbols[fromSymbols[transition]],
                publishedSymbols[toSymbols[transition]]);
            consumed = arith::OrIOp::create(builder, location, consumed,
                                            transitionMasks[transition]);
          }
          consumeEdgePending(consumed);
        }
        for (auto [index, group] : llvm::enumerate(maskedPlan->groups)) {
          std::array<Value, 3> runtimeMasks{zeroMask, zeroMask, zeroMask};
          auto addTransition = [&, &group = group](unsigned bank,
                                                   unsigned transition) {
            Value selected = arith::AndIOp::create(builder, location,
                                                   group.masks[transition],
                                                   transitionMasks[transition]);
            runtimeMasks[bank] = arith::OrIOp::create(
                builder, location, runtimeMasks[bank], selected);
          };
          for (unsigned transition : {0u, 3u, 7u})
            addTransition(0, transition);
          for (unsigned transition : {1u, 5u, 9u})
            addTransition(1, transition);
          for (unsigned transition : {2u, 4u, 10u})
            addTransition(2, transition);
          // The runtime's X-target branch accepts any of its three masks and
          // selects the minimum candidate. Keep the exact X classes in one
          // bank because this group already represents one distinct delay.
          for (unsigned transition : {6u, 8u, 11u})
            addTransition(0, transition);
          Value pulseTransitions = group.pulseControlled
                                       ? packDriverPulseTransitions(group.masks)
                                       : Value{};
          auto drive = sim::SimDriverDriveInertialPathOp::create(
              builder, location, destination.reference, published,
              maskedPlan->coverageMask, runtimeMasks[0], runtimeMasks[1],
              runtimeMasks[2], pulseTransitions, group.delay, group.delay,
              group.delay, codeUnitID, builder.getI32IntegerAttr(component),
              builder.getI32IntegerAttr(static_cast<uint32_t>(index)),
              builder.getI32IntegerAttr(groupCount),
              builder.getBoolAttr(deferDriverResolution || userRaw),
              builder.getI64IntegerAttr(
                  group.pulseControlled ? group.pulseReject : -1),
              builder.getI64IntegerAttr(group.pulseControlled ? group.pulseError
                                                              : -1),
              builder.getBoolAttr(group.pulseControlled && group.pulseOnDetect),
              builder.getBoolAttr(group.pulseControlled &&
                                  group.pulseShowCancelled));
          if (userRaw)
            sim::mark<sim::metadata::UserNetRawDrive>(drive);
        }
        return success();
      }
      if (delays || timingPathDelays || runtimePropagationControl) {
        if (delays && (delays.empty() || delays.size() > 3))
          return function.emitError("invalid frozen propagation delays");
        auto timeConstant = [&](int64_t ticks) {
          return sim::SimTimeConstantOp::create(
              builder, location, sim::TimeType::get(function.getContext()),
              builder.getI64IntegerAttr(ticks));
        };
        auto codeUnitID = function->getAttrOfType<IntegerAttr>("code_unit_id");
        if (!codeUnitID)
          return function.emitError(
              "delayed drive has no stable code unit identity");
        std::optional<unsigned> drivenWidth =
            sim::getPackedWidth(published.getType());
        if (auto floating = dyn_cast<FloatType>(published.getType()))
          drivenWidth = floating.getWidth();
        if (!drivenWidth)
          return function.emitError(
              "delayed drive value has no fixed packed width");
        bool vectorDelay =
            !::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
                function) &&
            *drivenWidth != 1;
        if (nextInertialDriveComponent > UINT32_MAX)
          return function.emitError("too many delayed drive sites");
        Value riseDelay;
        Value fallDelay;
        Value turnoffDelay;
        auto delayCells = sim::get<sim::metadata::VpiDelayCells>(function);
        if (!delayCells)
          delayCells = sim::get<sim::metadata::SdfDelayCells>(function);
        if (timingPathDelays) {
          riseDelay = (*timingPathDelays)[0];
          fallDelay = (*timingPathDelays)[1];
          turnoffDelay = (*timingPathDelays)[2];
        } else if (runtimePropagationControl) {
          auto dynamic = lowerRuntimePropagationDelays();
          if (failed(dynamic))
            return failure();
          std::tie(riseDelay, fallDelay, turnoffDelay) =
              std::tuple((*dynamic)[0], (*dynamic)[1], (*dynamic)[2]);
        } else if (delayCells) {
          // Load the delays that runtime SDF or VPI can replace.
          auto loaded = loadPropagationDelayCells(delayCells, location);
          if (failed(loaded))
            return failure();
          std::tie(riseDelay, fallDelay, turnoffDelay) =
              std::tuple((*loaded)[0], (*loaded)[1], (*loaded)[2]);
        } else {
          auto [rise, fall, turnoff] = timing::expandGateDelays(
              delays.asArrayRef().data(), delays.size());
          riseDelay = timeConstant(rise);
          fallDelay = timeConstant(fall);
          turnoffDelay = timeConstant(turnoff);
        }
        auto drive = sim::SimDriverDriveInertialOp::create(
            builder, location, destination.reference, published, riseDelay,
            fallDelay, turnoffDelay, codeUnitID,
            builder.getI32IntegerAttr(
                static_cast<uint32_t>(nextInertialDriveComponent++)),
            builder.getBoolAttr(vectorDelay),
            builder.getBoolAttr(deferDriverResolution || userRaw));
        if (userRaw)
          sim::mark<sim::metadata::UserNetRawDrive>(drive);
        return success();
      }
      Operation *driveSite = nullptr;
      if (drivesDelayedNet(destination.reference)) {
        auto drive = sim::SimDriverDriveDelayedNetOp::create(
            builder, location, destination.reference, published,
            builder.getBoolAttr(deferDriverResolution || userRaw));
        if (userRaw)
          sim::mark<sim::metadata::UserNetRawDrive>(drive);
        driveSite = drive;
      } else {
        auto drive = sim::SimDriverDriveOp::create(
            builder, location, destination.reference, published);
        if (deferDriverResolution || userRaw)
          ::talos::schedule::set<::talos::schedule::Field::DeferNetResolution>(
              drive, builder.getUnitAttr());
        if (userRaw)
          sim::mark<sim::metadata::UserNetRawDrive>(drive);
        driveSite = drive;
      }
      if (gateOutputSite) {
        sim::set<sim::metadata::VpiDelaySite>(driveSite, gateOutputSite);
        ++gateOutputDrives;
      }
    } else {
      return failure();
    }
    return success();
  }
  case CapturedLValue::Kind::PackedDynamicSlice: {
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    FailureOr<Value> scalar = succeeded(converted)
                                  ? toPackedScalar(*converted, location)
                                  : FailureOr<Value>(failure());
    auto baseReference =
        dyn_cast<sim::RefType>(destination.reference.getType());
    std::optional<unsigned> baseWidth =
        baseReference ? sim::getPackedWidth(baseReference.getElementType())
                      : std::nullopt;
    std::optional<unsigned> resultWidth = sim::getPackedWidth(destination.type);
    if (failed(converted) || failed(scalar) || !baseWidth || !resultWidth)
      return failure();
    const unsigned baseBitWidth = baseWidth.value();
    const unsigned selectedBitWidth = resultWidth.value();
    if (selectedBitWidth == 0 || selectedBitWidth > baseBitWidth)
      return failure();

    // Preserve the exact input-view boundary for an NBA. Native lowering
    // clips this dynamic view once in the scheduler, and bytecode references
    // already carry the same begin/end bounds. This keeps generated IR
    // independent of the selection width while capturing both the index and
    // RHS at the point where the NBA is encountered.
    if (nonblocking || getProceduralTimingPathStorageID(destination.reference)) {
      CapturedLValue selected;
      selected.semanticNode = destination.semanticNode;
      selected.type = destination.type;
      selected.reference = sim::SimRefDynExtractOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), destination.type),
          destination.reference, destination.index);
      return writeCapturedLValue(selected, *converted, false, nonblocking,
                                 location, delay);
    }

    return storePartSelect(destination, *converted, *scalar, location, delay);
  }
  case CapturedLValue::Kind::PackedValueSlice: {
    if (destination.children.size() != 1)
      return failure();
    bool runtimeProceduralPath = false;
    {
      const CapturedLValue *root = &destination;
      while ((root->kind == CapturedLValue::Kind::PackedValueSlice ||
              root->kind == CapturedLValue::Kind::AggregateElement) &&
             !root->children.empty())
        root = &root->children.front();
      if (root->kind == CapturedLValue::Kind::Reference && root->reference)
        runtimeProceduralPath =
            getProceduralTimingPathStorageID(root->reference).has_value();
    }
    bool proceduralPath = false;
    if (!runtimeProceduralPath && !destination.children.empty()) {
      Operation *root = destination.children.front().semanticNode;
      auto nodeID =
          root ? root->getAttrOfType<IntegerAttr>("node_id") : IntegerAttr{};
      auto found =
          nodeID ? timingPathMaskedPlans.find(nodeID.getValue().getZExtValue())
                 : timingPathMaskedPlans.end();
      proceduralPath = found != timingPathMaskedPlans.end() &&
                       found->second.proceduralStorage;
    }
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    FailureOr<Value> replacement = toPackedScalar(*converted, location);
    if (failed(replacement))
      return failure();

    if (isConcatenationSelection(destination) &&
        (nonblocking || snapshot.hasVariablePaths() || !destination.index ||
         getConstantIndex(destination.index) ||
         !replacesWholeOperands(destination))) {
      // Write only the parts of the operands. The other bits keep the value
      // that they have when a nonblocking update is made (IEEE 1800-2023
      // 10.4.2) or that an earlier part gave them, because one variable can
      // stand in several places (11.5.1). They keep their x and z under a type
      // with two states (6.11.2), and always_comb still waits for them where a
      // constant select leaves them out (9.2.2.2.1, 11.5.3). Only if none of
      // this applies, one load and one store of the whole value do the same.
      for (const CapturedLValue &operand :
           destination.children.front().children) {
        if (operand.kind == CapturedLValue::Kind::Missing)
          continue;
        // The dynamic address counts from the low end of the entire
        // expression. Padding by resultLow makes it relative to this piece.
        CapturedLValue part;
        part.kind = CapturedLValue::Kind::PackedValueSlice;
        part.semanticNode = destination.semanticNode;
        part.type =
            bitType(operand.type, *sim::getPackedWidth(destination.type));
        part.index = destination.index;
        part.lowBit = destination.lowBit;
        part.padding = destination.padding + operand.resultLow;
        part.children.push_back(operand);
        if (failed(writeCapturedLValue(part, *replacement, false, nonblocking,
                                       location, delay)))
          return failure();
      }
      return success();
    }
    if (nonblocking && isClassBackedSelection(destination))
      return enqueueClassBackedSelectionNBA(destination, *converted, location,
                                            delay);
    if (nonblocking) {
      // Position both patch bits and their write mask through the captured
      // selection chain. No option read belongs to the enqueueing region:
      // untouched bits must come from the field when this NBA commits.
      SmallVector<const CapturedLValue *> selections;
      const CapturedLValue *root = &destination;
      while (root->kind == CapturedLValue::Kind::PackedValueSlice &&
             root->children.size() == 1) {
        selections.push_back(root);
        root = &root->children.front();
      }
      if (root->kind == CapturedLValue::Kind::CovergroupOption) {
        auto constant = [&](Type type, bool ones) -> FailureOr<Value> {
          auto width = sim::getPackedWidth(type);
          if (!width)
            return failure();
          APInt bits = ones ? APInt::getAllOnes(*width) : APInt(*width, 0);
          if (auto integer = dyn_cast<IntegerType>(type))
            return Value(arith::ConstantOp::create(
                builder, location, integer,
                builder.getIntegerAttr(integer, bits)));
          if (auto logic = dyn_cast<sim::LogicType>(type)) {
            Type plane = builder.getIntegerType(*width);
            return Value(sim::SimLogicConstantOp::create(
                builder, location, logic, builder.getIntegerAttr(plane, bits),
                builder.getIntegerAttr(plane, APInt(*width, 0))));
          }
          return failure();
        };
        FailureOr<Value> mask = constant((*replacement).getType(), true);
        if (failed(mask))
          return failure();
        Value patch = *replacement;
        for (const CapturedLValue *selection : selections) {
          FailureOr<Value> zero =
              constant(selection->children.front().type, false);
          if (failed(zero))
            return failure();
          FailureOr<Value> positioned =
              insertCapturedPackedSlice(*selection, *zero, patch, location);
          FailureOr<Value> positionedMask =
              insertCapturedPackedSlice(*selection, *zero, *mask, location);
          if (failed(positioned) || failed(positionedMask))
            return failure();
          patch = *positioned;
          mask = *positionedMask;
        }
        auto bits = convert(patch, builder.getI64Type(), false, location);
        auto positionedMask =
            convert(*mask, builder.getI64Type(), false, location);
        if (failed(bits) || failed(positionedMask))
          return failure();
        Value zero =
            arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                      builder.getI64IntegerAttr(0));
        return enqueueCapturedCovergroupOption(*root, *bits, *positionedMask,
                                               zero, false, location, delay);
      }
    }

    // The bits that a packed selection writes, as a reference into `base`. The
    // selection cannot reach outside the value that `base` refers to.
    auto selectBits = [&](const CapturedLValue &selection,
                          Value base) -> FailureOr<Value> {
      if (!selection.index && !selection.padding)
        return sim::SimRefExtractOp::create(
                   builder, location,
                   sim::RefType::get(function.getContext(), selection.type),
                   base, selection.lowBit)
            .getResult();
      Value low = selection.index;
      if (!low)
        low = arith::ConstantOp::create(
            builder, location, builder.getI64Type(),
            builder.getI64IntegerAttr(selection.lowBit));
      if (selection.padding) {
        if (auto integer = dyn_cast<IntegerType>(low.getType())) {
          Value padding = arith::ConstantOp::create(
              builder, location, integer,
              builder.getIntegerAttr(integer, selection.padding));
          low = arith::SubIOp::create(builder, location, low, padding);
        } else if (auto logic = dyn_cast<sim::LogicType>(low.getType())) {
          auto plane = builder.getIntegerType(logic.getWidth());
          Value padding = sim::SimLogicConstantOp::create(
              builder, location, logic,
              builder.getIntegerAttr(plane, selection.padding),
              builder.getIntegerAttr(plane, 0));
          low = sim::SimLogicBinaryOp::create(
              builder, location, logic, sim::BinaryKind::Sub, low, padding);
        } else {
          return failure();
        }
      }
      return sim::SimRefDynExtractOp::create(
                 builder, location,
                 sim::RefType::get(function.getContext(), selection.type), base,
                 low)
          .getResult();
    };
    // Reify a path of packed selections of a statically selected
    // fixed-aggregate path as an exact ordinary reference. Its element type is
    // the view boundary used by the bounded packed-slice NBA path, so an
    // overhang cannot reach an adjacent member.
    std::function<FailureOr<Value>(CapturedLValue &)> exactReference =
        [&](CapturedLValue &captured) -> FailureOr<Value> {
      if (captured.kind == CapturedLValue::Kind::Reference &&
          isa<sim::RefType>(captured.reference.getType()))
        return captured.reference;
      bool slice = captured.kind == CapturedLValue::Kind::PackedValueSlice;
      if ((!slice && captured.kind != CapturedLValue::Kind::AggregateElement) ||
          captured.children.size() != 1)
        return failure();
      if (auto choice =
              dyn_cast<sim::UnpackedUnionType>(captured.children.front().type);
          choice && choice.getIsTagged())
        return failure();
      FailureOr<Value> parent = exactReference(captured.children.front());
      if (failed(parent))
        return failure();
      if (slice)
        return selectBits(captured, *parent);
      if (sim::getAggregateElementType(captured.children.front().type,
                                       captured.ordinal) != captured.type)
        return failure();
      return sim::SimRefSubelementOp::create(
                 builder, location,
                 sim::RefType::get(function.getContext(), captured.type),
                 *parent,
                 builder.getDenseI64ArrayAttr(
                     {static_cast<int64_t>(captured.ordinal)}))
          .getResult();
    };
    FailureOr<Value> boundedBase =
        ((nonblocking && !proceduralPath) || runtimeProceduralPath)
            ? exactReference(destination.children.front())
            : FailureOr<Value>(failure());
    if (succeeded(boundedBase)) {
      FailureOr<Value> reference = selectBits(destination, *boundedBase);
      if (failed(reference))
        return failure();
      CapturedLValue selected;
      selected.semanticNode = destination.semanticNode;
      selected.type = destination.type;
      selected.reference = *reference;
      return writeCapturedLValue(selected, *converted, false, nonblocking,
                                 location, delay);
    }
    if (nonblocking && !proceduralPath) {
      emitError(location)
          << "nonblocking assignment to a bit-select or part-select of this "
             "variable is not supported";
      return failure();
    }
    CapturedLValue &base = destination.children.front();
    FailureOr<Value> baseValue = loadCapturedLValue(base, location);
    if (failed(baseValue))
      return failure();
    FailureOr<Value> baseScalar = toPackedScalar(*baseValue, location);
    if (failed(baseScalar))
      return failure();
    FailureOr<Value> updated = insertCapturedPackedSlice(
        destination, *baseScalar, *replacement, location);
    if (failed(updated))
      return failure();
    FailureOr<Value> rebuilt = convert(*updated, base.type, false, location,
                                       isSignedNode(base.semanticNode));
    if (failed(rebuilt))
      return failure();
    std::optional<Value> savedMask = proceduralTimingWriteMask;
    if (proceduralPath) {
      if (destination.index || destination.padding)
        return function.emitError(
            "procedural timing path requires an in-range fixed selection");
      std::optional<unsigned> baseWidth = sim::getPackedWidth(base.type);
      std::optional<unsigned> selectedWidth =
          sim::getPackedWidth(destination.type);
      if (!baseWidth || !selectedWidth || destination.lowBit >= *baseWidth ||
          *selectedWidth > *baseWidth - destination.lowBit)
        return function.emitError("invalid procedural timing path selection");
      auto maskType = builder.getIntegerType(*baseWidth);
      APInt bits = APInt::getBitsSet(*baseWidth, destination.lowBit,
                                     destination.lowBit + *selectedWidth);
      proceduralTimingWriteMask = arith::ConstantOp::create(
          builder, location, maskType, builder.getIntegerAttr(maskType, bits));
    }
    LogicalResult result = writeCapturedLValue(base, *rebuilt, false,
                                               nonblocking, location, delay);
    proceduralTimingWriteMask = savedMask;
    return result;
  }
  case CapturedLValue::Kind::ContainerElement: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    CapturedLValue &base = destination.children.front();
    if (nonblocking) {
      if (base.kind != CapturedLValue::Kind::Reference)
        return emitError(location) << "nonblocking assignment to an element of "
                                      "this array is not supported",
               failure();
      FailureOr<Value> owner = toArgumentReference(
          base.reference, destination.container.getType(), location);
      if (failed(owner))
        return failure();
      Type pathType =
          sim::ReferencePathType::get(function.getContext(), destination.type);
      Value path = sim::SimReferencePathIndexOp::create(
          builder, location, pathType,
          function.getBody().front().getArgument(0), destination.container,
          destination.index, *owner);
      sim::SimReferencePathNBAEnqueueOp::create(builder, location, *converted,
                                                path, delay);
      return success();
    }

    FailureOr<Value> currentContainer = loadCapturedLValue(base, location);
    if (failed(currentContainer))
      return failure();
    // An element that does not exist yet, such as an associative array entry
    // (IEEE 1800-2023 7.8.7), holds no array: write into an empty one. An
    // existing container is mutated in place so active references to its
    // elements stay alive (IEEE 1800-2023 7.10.3, 13.5.2), unless it was only
    // supplied by a missing associative entry's default (7.9.11).
    Value wasNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *currentContainer);
    FailureOr<Value> usesDefault =
        containerLValueUsesAssocDefault(base, location);
    if (failed(usesDefault))
      return failure();
    Value needsPublish =
        *usesDefault
            ? Value(arith::OrIOp::create(builder, location, wasNull,
                                         *usesDefault))
            : wasNull;
    FailureOr<Value> allocated =
        ensureSequentialContainer(*currentContainer, location);
    if (failed(allocated))
      return failure();
    Value mutableContainer = *allocated;
    bool queue = isa<sim::QueueType>((*currentContainer).getType());
    Block *write = addBlock();
    Block *publish = addBlock();
    publish->addArgument(mutableContainer.getType(), location);
    Block *resume = addBlock();
    resume->addArgument(mutableContainer.getType(), location);
    if (queue) {
      // The queue write intrinsic already owns the append, bound, and invalid
      // index decisions. Keeping them there avoids duplicating checks in every
      // caller and lets its exceptional branch issue the Clause 7.10 warning.
      cf::BranchOp::create(builder, location, write);
    } else {
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), mutableContainer);
      Value zero =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(0));
      Value nonnegative =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sge,
                                destination.index, zero);
      Value inRange =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                destination.index, size);
      Value valid =
          arith::AndIOp::create(builder, location, nonnegative, inRange);
      // Through member selects and elements of dynamic arrays, whose own
      // ignored write allocates the entry in turn. An element of a queue is
      // not followed: writing it back would append to the queue.
      auto inAssociativeEntry = [](const CapturedLValue &lvalue) {
        const CapturedLValue *at = &lvalue;
        while (!at->children.empty() &&
               (at->kind == CapturedLValue::Kind::AggregateElement ||
                (at->kind == CapturedLValue::Kind::ContainerElement &&
                 isa<sim::DynamicArrayType>(at->container.getType()))))
          at = &at->children.front();
        return at->kind == CapturedLValue::Kind::AssociativeElement;
      };
      if (!inAssociativeEntry(base)) {
        cf::CondBranchOp::create(builder, location, valid, write, ValueRange{},
                                 resume, ValueRange{mutableContainer});
      } else {
        // An index past the end writes nothing, but the associative array
        // entry the array is in is still the target of the assignment: one
        // that did not exist holds the empty or default array now (7.8.7).
        Block *ignored = addBlock();
        cf::CondBranchOp::create(builder, location, valid, write, ValueRange{},
                                 ignored, ValueRange{});
        setCurrent(ignored);
        if (*usesDefault) {
          Block *allocate = addBlock();
          cf::CondBranchOp::create(builder, location, needsPublish, allocate,
                                   ValueRange{}, resume,
                                   ValueRange{mutableContainer});
          setCurrent(allocate);
          Block *cloneDefault = addBlock();
          cf::CondBranchOp::create(builder, location, *usesDefault,
                                   cloneDefault, ValueRange{}, publish,
                                   ValueRange{mutableContainer});
          setCurrent(cloneDefault);
          Value cloned = cloneSequentialValue(mutableContainer, location);
          cf::BranchOp::create(builder, location, publish, ValueRange{cloned});
        } else {
          cf::CondBranchOp::create(builder, location, wasNull, publish,
                                   ValueRange{mutableContainer}, resume,
                                   ValueRange{mutableContainer});
        }
      }
    }
    setCurrent(write);
    Value ownerReference = containerOwnerReference(base);
    auto finishInPlaceWrite = [&]() {
      Value epoch = ownerReference
                        ? containerEpoch(ownerReference, *currentContainer,
                                         location)
                        : Value{};
      Value renewed = assignsPartNaN(destination, location);
      sim::SimContainerWriteOp::create(builder, location, mutableContainer,
                                       destination.index, *converted, renewed,
                                       /*owned=*/stored == StoredValue::Owned);
      if (epoch) {
        Block *notify = addBlock();
        cf::CondBranchOp::create(builder, location, wasNull, publish,
                                 ValueRange{mutableContainer}, notify,
                                 ValueRange{});
        setCurrent(notify);
        sim::SimContainerNotifyOwnerOp::create(builder, location,
                                               ownerReference,
                                               *currentContainer, epoch);
        cf::BranchOp::create(builder, location, resume,
                             ValueRange{mutableContainer});
      } else {
        cf::CondBranchOp::create(builder, location, wasNull, publish,
                                 ValueRange{mutableContainer}, resume,
                                 ValueRange{mutableContainer});
      }
    };
    if (*usesDefault) {
      Block *cloneBlock = addBlock();
      Block *inPlaceBlock = addBlock();
      cf::CondBranchOp::create(builder, location, *usesDefault, cloneBlock,
                               ValueRange{}, inPlaceBlock, ValueRange{});
      setCurrent(cloneBlock);
      Value cloned = cloneSequentialValue(mutableContainer, location);
      // Do not mark owned here: any nested container handles inside *converted
      // came from the associative default rather than from `cloned`.
      Value renewed = assignsPartNaN(destination, location);
      sim::SimContainerWriteOp::create(builder, location, cloned,
                                       destination.index, *converted, renewed,
                                       /*owned=*/false);
      cf::BranchOp::create(builder, location, publish, ValueRange{cloned});

      setCurrent(inPlaceBlock);
      finishInPlaceWrite();
    } else {
      finishInPlaceWrite();
    }
    setCurrent(publish);
    Value toPublish = publish->getArgument(0);
    {
      llvm::SaveAndRestore<AssignedPart> clearPart(assignedPart, {});
      if (failed(writeCapturedLValue(base, toPublish, false, false, location,
                                     Value{}, StoredValue::Owned)))
        return failure();
    }
    if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
      cf::BranchOp::create(builder, location, resume, ValueRange{toPublish});
    setCurrent(resume);
    destination.container = resume->getArgument(0);
    return success();
  }
  case CapturedLValue::Kind::ContainerSlice: {
    if (destination.children.size() != 1)
      return failure();
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    Value source = cloneSequentialValue(*converted, location);
    CapturedLValue &base = destination.children.front();
    FailureOr<Value> queue = loadCapturedLValue(base, location);
    if (failed(queue) || !isa<sim::QueueType>((*queue).getType()))
      return failure();
    Value sourceSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), source);
    Value sameSize =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              sourceSize, destination.limit);
    Block *matched = addBlock();
    Block *writeHeader = addBlock();
    writeHeader->addArgument(builder.getI64Type(), location);
    Block *writeBody = addBlock();
    Block *loopDone = addBlock();
    Block *mismatch = addBlock();
    Block *done = addBlock();
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    cf::CondBranchOp::create(builder, location, sameSize, matched, ValueRange{},
                             mismatch, ValueRange{});
    setCurrent(mismatch);
    // IEEE 1800-2017 7.6 requires a queue source assigned to a slice to have
    // exactly the slice's run-time element count. A mismatch reports an error
    // and performs no operation.
    sim::SimErrorOp::create(builder, location,
                            function.getBody().front().getArgument(0));
    cf::BranchOp::create(builder, location, done);
    setCurrent(matched);
    Value targetQueue = *queue;
    Value needsPublish, ownerReference, existingQueue, epoch, invalidAssocKey;
    if (!nonblocking) {
      bool hasAssocOwner = false;
      if (base.kind == CapturedLValue::Kind::Reference && base.reference) {
        if (failed(allocateReferencedEntry(base.reference, location,
                                           &hasAssocOwner, &invalidAssocKey)))
          return failure();
        if (hasAssocOwner) {
          FailureOr<Value> reloaded = loadCapturedLValue(base, location);
          if (failed(reloaded))
            return failure();
          targetQueue = *reloaded;
          if (invalidAssocKey) {
            Block *cloneDefault = addBlock();
            Block *isolated = addBlock();
            isolated->addArgument(targetQueue.getType(), location);
            cf::CondBranchOp::create(builder, location, invalidAssocKey,
                                     cloneDefault, ValueRange{}, isolated,
                                     ValueRange{targetQueue});
            setCurrent(cloneDefault);
            Value cloned = cloneSequentialValue(targetQueue, location);
            cf::BranchOp::create(builder, location, isolated,
                                 ValueRange{cloned});
            setCurrent(isolated);
            targetQueue = isolated->getArgument(0);
          }
        }
      }
      existingQueue = targetQueue;
      ownerReference = containerOwnerReference(base);
      if (ownerReference)
        epoch = containerEpoch(ownerReference, existingQueue, location);
      Value wasNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), targetQueue);
      FailureOr<Value> usesDefault =
          containerLValueUsesAssocDefault(base, location);
      if (failed(usesDefault))
        return failure();
      needsPublish =
          *usesDefault
              ? Value(arith::OrIOp::create(builder, location, wasNull,
                                           *usesDefault))
              : wasNull;
      if (invalidAssocKey) {
        Value trueConst = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(true));
        Value validAssocKey = arith::XOrIOp::create(
            builder, location, invalidAssocKey, trueConst);
        needsPublish =
            arith::AndIOp::create(builder, location, needsPublish, validAssocKey);
      }
      FailureOr<Value> allocated =
          ensureSequentialContainer(targetQueue, location);
      if (failed(allocated))
        return failure();
      targetQueue = *allocated;
      if (*usesDefault) {
        Block *cloneBlock = addBlock();
        Block *ready = addBlock();
        ready->addArgument(targetQueue.getType(), location);
        cf::CondBranchOp::create(builder, location, *usesDefault, cloneBlock,
                                 ValueRange{}, ready, ValueRange{targetQueue});
        setCurrent(cloneBlock);
        Value cloned = cloneSequentialValue(targetQueue, location);
        cf::BranchOp::create(builder, location, ready, ValueRange{cloned});
        setCurrent(ready);
        targetQueue = ready->getArgument(0);
      }
    }
    cf::BranchOp::create(builder, location, writeHeader, ValueRange{zero});
    setCurrent(writeHeader);
    Value ordinal = writeHeader->getArgument(0);
    Value more =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                              ordinal, destination.limit);
    cf::CondBranchOp::create(builder, location, more, writeBody, ValueRange{},
                             loopDone, ValueRange{});
    setCurrent(writeBody);
    Value index =
        arith::AddIOp::create(builder, location, destination.index, ordinal);
    Type elementType = cast<sim::QueueType>(destination.type).getElementType();
    Value element = sim::SimContainerReadOp::create(
        builder, location, elementType, source, ordinal);
    if (nonblocking) {
      FailureOr<Value> owner =
          toArgumentReference(base.reference, (*queue).getType(), location);
      if (failed(owner))
        return failure();
      Type pathType =
          sim::ReferencePathType::get(function.getContext(), elementType);
      Value path = sim::SimReferencePathIndexOp::create(
          builder, location, pathType,
          function.getBody().front().getArgument(0), *queue, index, *owner);
      sim::SimReferencePathNBAEnqueueOp::create(builder, location, element,
                                                path, delay);
    } else {
      sim::SimContainerWriteOp::create(builder, location, targetQueue, index,
                                       element);
    }
    Value next = arith::AddIOp::create(builder, location, ordinal, one);
    cf::BranchOp::create(builder, location, writeHeader, ValueRange{next});
    setCurrent(loopDone);
    if (needsPublish) {
      Block *publish = addBlock();
      Block *notify = epoch ? addBlock() : nullptr;
      if (notify && invalidAssocKey) {
        Block *checkValid = addBlock();
        cf::CondBranchOp::create(builder, location, needsPublish, publish,
                                 ValueRange{}, checkValid, ValueRange{});
        setCurrent(checkValid);
        cf::CondBranchOp::create(builder, location, invalidAssocKey, done,
                                 ValueRange{}, notify, ValueRange{});
      } else {
        cf::CondBranchOp::create(builder, location, needsPublish, publish,
                                 ValueRange{}, notify ? notify : done,
                                 ValueRange{});
      }
      if (notify) {
        setCurrent(notify);
        sim::SimContainerNotifyOwnerOp::create(
            builder, location, ownerReference, existingQueue, epoch);
        cf::BranchOp::create(builder, location, done);
      }
      setCurrent(publish);
      {
        llvm::SaveAndRestore<AssignedPart> clearPart(assignedPart, {});
        if (failed(writeCapturedLValue(base, targetQueue, false, false,
                                       location, Value{}, StoredValue::Owned)))
          return failure();
      }
      if (current->empty() ||
          !current->back().hasTrait<OpTrait::IsTerminator>())
        cf::BranchOp::create(builder, location, done);
    } else {
      cf::BranchOp::create(builder, location, done);
    }
    setCurrent(done);
    return success();
  }
  case CapturedLValue::Kind::AssociativeElement: {
    if (destination.children.size() != 1)
      return failure();
    if (nonblocking) {
      emitError(location)
          << "nonblocking assignment cannot target an associative element";
      return failure();
    }
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    CapturedLValue &base = destination.children.front();
    FailureOr<Value> currentContainer = loadCapturedLValue(base, location);
    if (failed(currentContainer))
      return failure();
    Value isNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *currentContainer);
    Block *create = addBlock();
    Block *existing = addBlock();
    Block *publish = addBlock();
    publish->addArgument((*currentContainer).getType(), location);
    Block *resume = addBlock();
    resume->addArgument((*currentContainer).getType(), location);
    cf::CondBranchOp::create(builder, location, isNull, create, ValueRange{},
                             existing, ValueRange{});
    setCurrent(create);
    auto arrayType = cast<sim::AssocArrayType>((*currentContainer).getType());
    FailureOr<Value> allocated = createAssocArray(arrayType, location);
    if (failed(allocated))
      return failure();
    sim::SimAssocWriteOp::create(builder, location, *allocated,
                                 destination.index, *converted,
                                 /*owned=*/false);
    cf::BranchOp::create(builder, location, publish, ValueRange{*allocated});

    setCurrent(existing);
    FailureOr<Value> usesDefault =
        containerLValueUsesAssocDefault(base, location);
    if (failed(usesDefault))
      return failure();
    Value ownerReference = containerOwnerReference(base);
    auto writeExistingInPlace = [&]() {
      Value epoch = ownerReference
                        ? containerEpoch(ownerReference, *currentContainer,
                                         location)
                        : Value{};
      Value renewed = assignsPartNaN(destination, location);
      sim::SimAssocWriteOp::create(builder, location, *currentContainer,
                                   destination.index, *converted, renewed,
                                   /*owned=*/stored == StoredValue::Owned);
      if (epoch)
        sim::SimContainerNotifyOwnerOp::create(builder, location,
                                               ownerReference,
                                               *currentContainer, epoch);
      cf::BranchOp::create(builder, location, resume,
                           ValueRange{*currentContainer});
    };
    if (*usesDefault) {
      Block *cloneBlock = addBlock();
      Block *inPlaceBlock = addBlock();
      cf::CondBranchOp::create(builder, location, *usesDefault, cloneBlock,
                               ValueRange{}, inPlaceBlock, ValueRange{});
      setCurrent(cloneBlock);
      Value cloned = sim::SimContainerCloneOp::create(
          builder, location, (*currentContainer).getType(), *currentContainer);
      // Do not mark owned here: any nested container handles inside *converted
      // came from the associative default rather than from `cloned`.
      Value renewed = assignsPartNaN(destination, location);
      sim::SimAssocWriteOp::create(builder, location, cloned, destination.index,
                                   *converted, renewed, /*owned=*/false);
      cf::BranchOp::create(builder, location, publish, ValueRange{cloned});

      setCurrent(inPlaceBlock);
      writeExistingInPlace();
    } else {
      writeExistingInPlace();
    }
    setCurrent(publish);
    Value toPublish = publish->getArgument(0);
    {
      llvm::SaveAndRestore<AssignedPart> clearPart(assignedPart, {});
      if (failed(writeCapturedLValue(base, toPublish, false, false, location,
                                     Value{}, StoredValue::Owned)))
        return failure();
    }
    if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
      cf::BranchOp::create(builder, location, resume, ValueRange{toPublish});
    setCurrent(resume);
    destination.container = resume->getArgument(0);
    return success();
  }
  case CapturedLValue::Kind::AggregateElement: {
    if (destination.children.size() != 1)
      return failure();
    CapturedLValue &base = destination.children.front();
    if (!nonblocking && base.kind == CapturedLValue::Kind::Reference &&
        isa<sim::RefType>(base.reference.getType()) &&
        !isa<sim::UnpackedUnionType>(base.type) &&
        !sim::containsSequentialContainer(destination.type) &&
        (!sim::isManagedHandleType(destination.type) ||
         isa<sim::StringType>(destination.type))) {
      // A fixed aggregate member backed by ordinary storage is itself a
      // writable variable. Preserve that subelement identity instead of
      // rebuilding and storing the whole aggregate: IEEE 1800-2017 10.3.2
      // permits separate continuous assignments to disjoint members, and a
      // direct store is also the compact path for procedural member writes.
      CapturedLValue selected;
      selected.kind = CapturedLValue::Kind::Reference;
      selected.semanticNode = destination.semanticNode;
      selected.type = destination.type;
      selected.reference = sim::SimRefSubelementOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), destination.type),
          base.reference,
          builder.getDenseI64ArrayAttr(
              {static_cast<int64_t>(destination.ordinal)}));
      return writeCapturedLValue(selected, value, sourceSigned, false, location,
                                 delay, stored);
    }
    if (nonblocking && base.kind == CapturedLValue::Kind::Reference) {
      if (auto array = dyn_cast<sim::UnpackedArrayType>(base.type)) {
        int64_t sourceIndex = array.getLeft() <= array.getRight()
                                  ? array.getLeft() + destination.ordinal
                                  : array.getLeft() - destination.ordinal;
        CapturedLValue selected;
        selected.kind = CapturedLValue::Kind::AggregateDynamicElement;
        selected.semanticNode = destination.semanticNode;
        selected.type = destination.type;
        selected.index =
            arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                      builder.getI64IntegerAttr(sourceIndex));
        selected.children.push_back(base);
        return writeCapturedLValue(selected, value, sourceSigned, true,
                                   location, delay, stored);
      }
    }
    if (nonblocking && isClassBackedSelection(destination)) {
      FailureOr<Value> member =
          convert(value, destination.type, sourceSigned, location,
                  isSignedNode(destination.semanticNode));
      if (failed(member))
        return failure();
      return enqueueClassBackedSelectionNBA(destination, *member, location,
                                            delay);
    }
    // IEEE 1800-2023 10.4.2: a nonblocking write updates only its target. A
    // member that holds a string or container is captured by value, so name
    // its storage here: rewriting the whole aggregate from the value read now
    // would revert a later write to another member.
    if (Value part = nonblocking
                         ? nonblockingPartReference(destination, location)
                         : Value{}) {
      FailureOr<Value> replacement =
          convert(value, destination.type, sourceSigned, location,
                  isSignedNode(destination.semanticNode));
      if (failed(replacement))
        return failure();
      if (stored == StoredValue::Borrowed)
        replacement = cloneSequentialValue(*replacement, location);
      // A block's implicit sensitivity leaves out what it writes (9.2.2.2.1).
      if (observeNonblockingWrites)
        recordImplicitWrite(part, nonblocking);
      enqueueNonblockingStore(*replacement, part, delay, location);
      return success();
    }
    // Inside a class property that holds a string or container, a reference
    // path names the member's storage.
    if (nonblocking) {
      FailureOr<Value> path =
          nonblockingPropertyPartPath(destination, location);
      if (succeeded(path)) {
        FailureOr<Value> replacement =
            convert(value, destination.type, sourceSigned, location,
                    isSignedNode(destination.semanticNode));
        if (failed(replacement))
          return failure();
        if (stored == StoredValue::Borrowed)
          replacement = cloneSequentialValue(*replacement, location);
        sim::SimReferencePathNBAEnqueueOp::create(builder, location,
                                                  *replacement, *path, delay);
        return success();
      }
    }
    // Elsewhere in a variable, the aggregate would be enqueued whole.
    const CapturedLValue *root = &base;
    while (root->kind != CapturedLValue::Kind::Reference &&
           root->children.size() == 1)
      root = &root->children.front();
    SmallVector<sim::ManagedHandleSlot> managedSlots;
    if (nonblocking && root->kind == CapturedLValue::Kind::Reference &&
        isa<sim::RefType>(root->reference.getType()) &&
        !isa<sim::UnpackedUnionType>(base.type) &&
        sim::getManagedHandleSlots(base.type, managedSlots) &&
        !managedSlots.empty())
      return emitError(location)
                 << "a nonblocking write to this member of an aggregate that "
                    "holds strings or containers is not supported",
             failure();
    FailureOr<Value> aggregate = loadCapturedLValue(base, location);
    FailureOr<Value> replacement =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(aggregate) || failed(replacement) ||
        sim::getAggregateElementType((*aggregate).getType(),
                                     destination.ordinal) != destination.type)
      return failure();
    if (stored == StoredValue::Borrowed)
      replacement = cloneSequentialValue(*replacement, location);
    Value updated;
    // A tagged union member is assigned only while it is active (11.9).
    if (auto unionType =
            dyn_cast<sim::UnpackedUnionType>((*aggregate).getType());
        unionType && unionType.getIsTagged()) {
      // Here a nonblocking write commits the whole union, tag included,
      // read now. Only a variable's own storage commits just the member, so
      // elsewhere a later blocking write to the union, or a re-tag, would be
      // lost (10.4.2, 11.9).
      const CapturedLValue *root = &base;
      while ((root->kind == CapturedLValue::Kind::AggregateElement ||
              root->kind == CapturedLValue::Kind::AggregateDynamicElement) &&
             root->children.size() == 1)
        root = &root->children.front();
      if (nonblocking && (root->kind != CapturedLValue::Kind::Reference ||
                          !isa<sim::RefType>(root->reference.getType())))
        return emitError(location)
                   << "a nonblocking write to a member of a tagged union is "
                      "supported only in a variable's own storage, since "
                      "here it would commit the whole union",
               failure();
      // A write through an invalid index writes nothing (7.4.5).
      FailureOr<Value> denotesStorage =
          capturedLValueDenotesStorage(base, location);
      if (failed(denotesStorage) ||
          failed(guardTaggedUnionMember(*aggregate, destination.ordinal,
                                        location, *denotesStorage)))
        return failure();
      updated = sim::SimUnionConstructOp::create(builder, location, unionType,
                                                 *replacement,
                                                 destination.ordinal);
    } else {
      updated = sim::SimAggregateInsertOp::create(
          builder, location, (*aggregate).getType(), *aggregate, *replacement,
          destination.ordinal);
    }
    // Storing the aggregate back writes only this member of the variable
    // (IEEE 1800-2023 11.5.3): a block that reads its other members still
    // watches them.
    if (base.kind == CapturedLValue::Kind::Reference &&
        (!nonblocking || observeNonblockingWrites))
      memberWriteRecorded = recordImplicitMemberWrite(
          base.reference, destination.ordinal, nonblocking);
    return writeCapturedLValue(base, updated, false, nonblocking, location,
                               delay, StoredValue::Owned);
  }
  case CapturedLValue::Kind::AggregateDynamicElement: {
    if (destination.children.size() != 1)
      return failure();
    CapturedLValue &base = destination.children.front();
    FailureOr<Value> replacement =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(replacement))
      return failure();
    if (stored == StoredValue::Borrowed)
      replacement = cloneSequentialValue(*replacement, location);
    if (nonblocking && base.kind == CapturedLValue::Kind::Reference) {
      FailureOr<Value> path =
          createAggregateElementPath(base, destination.index, location);
      if (failed(path))
        return failure();
      sim::SimReferencePathNBAEnqueueOp::create(builder, location, *replacement,
                                                *path, delay);
      return success();
    }
    // Below the first level of a class property, name the element's storage
    // too: updating the whole property from the value read now would revert a
    // later write to another part of it (IEEE 1800-2023 10.4.2).
    if (nonblocking) {
      FailureOr<Value> path =
          nonblockingPropertyPartPath(destination, location);
      if (succeeded(path)) {
        sim::SimReferencePathNBAEnqueueOp::create(builder, location,
                                                  *replacement, *path, delay);
        return success();
      }
    }
    FailureOr<Value> aggregate = loadCapturedLValue(base, location);
    if (failed(aggregate) || failed(replacement) ||
        sim::getAggregateElementType((*aggregate).getType(), 0) !=
            destination.type)
      return failure();
    Value updated = sim::SimArrayDynInsertOp::create(
        builder, location, (*aggregate).getType(), *aggregate, *replacement,
        destination.index);
    Value valid = assignedPart.valid;
    if (assignedPart.realValue)
      valid = conjoin(
          builder, location, valid,
          arrayIndexDenotesStorage(destination.index, base.type, location));
    llvm::SaveAndRestore<Value> guard(assignedPart.valid, valid);
    return writeCapturedLValue(base, updated, false, nonblocking, location,
                               delay, StoredValue::Owned);
  }
  case CapturedLValue::Kind::AggregateSlice: {
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    if (stored == StoredValue::Borrowed)
      converted = cloneSequentialValue(*converted, location);
    if (!destination.indices.empty()) {
      if (destination.children.size() != 1 ||
          destination.indices.size() !=
              sim::getAggregateNumElements(destination.type))
        return failure();
      CapturedLValue &base = destination.children.front();
      // A 2-state array in 4-state union storage reads its X and Z bits as
      // zeros, so writing it whole would clear them in the other elements.
      if (!nonblocking && base.kind == CapturedLValue::Kind::Reference &&
          hasTwoStateBits(base.type) && mayHoldUnknownBits(base.semanticNode)) {
        for (auto [ordinal, index] : llvm::enumerate(destination.indices)) {
          Value element = sim::SimAggregateExtractOp::create(
              builder, location,
              sim::getAggregateElementType(destination.type, ordinal),
              *converted, ordinal);
          FailureOr<Value> replacement =
              convert(element, sim::getAggregateElementType(base.type, 0),
                      false, location);
          FailureOr<Value> path =
              createAggregateElementPath(base, index, location);
          if (failed(replacement) || failed(path) ||
              failed(storeReference(*path, *replacement, location)))
            return failure();
        }
        return success();
      }
      FailureOr<Value> aggregate = loadCapturedLValue(base, location);
      auto source =
          succeeded(aggregate)
              ? dyn_cast<sim::UnpackedArrayType>((*aggregate).getType())
              : sim::UnpackedArrayType{};
      if (!source)
        return failure();
      if (nonblocking && base.kind == CapturedLValue::Kind::Reference) {
        for (auto [ordinal, index] : llvm::enumerate(destination.indices)) {
          Type elementType =
              sim::getAggregateElementType(destination.type, ordinal);
          Value element = sim::SimAggregateExtractOp::create(
              builder, location, elementType, *converted, ordinal);
          CapturedLValue selected;
          selected.kind = CapturedLValue::Kind::AggregateDynamicElement;
          selected.semanticNode = destination.semanticNode;
          selected.type = source.getElementType();
          selected.index = index;
          selected.children.push_back(base);
          if (failed(writeCapturedLValue(selected, element, false, true,
                                         location, delay, StoredValue::Owned)))
            return failure();
        }
        return success();
      }
      Value updated = *aggregate;
      for (auto [ordinal, index] : llvm::enumerate(destination.indices)) {
        Type elementType =
            sim::getAggregateElementType(destination.type, ordinal);
        Value element = sim::SimAggregateExtractOp::create(
            builder, location, elementType, *converted, ordinal);
        FailureOr<Value> replacement =
            convert(element, source.getElementType(), false, location);
        if (failed(replacement))
          return failure();
        updated = sim::SimArrayDynInsertOp::create(
            builder, location, source, updated, *replacement, index);
      }
      return writeCapturedLValue(base, updated, false, nonblocking, location,
                                 delay, StoredValue::Owned);
    }
    if (destination.children.size() !=
        sim::getAggregateNumElements(destination.type))
      return failure();
    for (auto [ordinal, child] : llvm::enumerate(destination.children)) {
      // A clipped net slice still consumes its original RHS positions.
      if (!continuousProjection &&
          child.kind == CapturedLValue::Kind::Reference && !child.reference)
        continue;
      propagatePreviousContainers(destination.children, ordinal);
      Type elementType =
          sim::getAggregateElementType(destination.type, ordinal);
      Value element = sim::SimAggregateExtractOp::create(
          builder, location, elementType, *converted, ordinal);
      // Each child is a target of its own.
      llvm::SaveAndRestore<AssignedPart> target(assignedPart, {});
      if (failed(writeCapturedLValue(child, element, false, nonblocking,
                                     location, delay, StoredValue::Owned)))
        return failure();
    }
    return success();
  }
  case CapturedLValue::Kind::StringCharacter: {
    if (!destination.reference) {
      return failure();
    }
    FailureOr<Value> string = loadReference(destination.reference, location);
    FailureOr<Value> character =
        convert(value, builder.getI8Type(), sourceSigned, location);
    if (failed(string) || failed(character))
      return failure();
    if (nonblocking) {
      FailureOr<Value> owner = toArgumentReference(
          destination.reference, sim::StringType::get(function.getContext()),
          location);
      if (failed(owner))
        return failure();
      Type pathType = sim::ReferencePathType::get(function.getContext(),
                                                  builder.getI8Type());
      Value path = sim::SimReferencePathStringCharacterOp::create(
          builder, location, pathType,
          function.getBody().front().getArgument(0), *string, destination.index,
          *owner);
      sim::SimReferencePathNBAEnqueueOp::create(builder, location, *character,
                                                path, delay);
      return success();
    }
    Value updated = sim::SimStringPutcOp::create(
        builder, location, sim::StringType::get(function.getContext()), *string,
        destination.index, *character);
    return storeReference(destination.reference, updated, location);
  }
  case CapturedLValue::Kind::Concatenation: {
    FailureOr<Value> converted =
        convert(value, destination.type, sourceSigned, location,
                isSignedNode(destination.semanticNode));
    if (failed(converted))
      return failure();
    FailureOr<Value> scalar = toPackedScalar(*converted, location);
    if (failed(scalar))
      return failure();
    for (auto [childIndex, child] : llvm::enumerate(destination.children)) {
      if (child.kind == CapturedLValue::Kind::Missing) {
        // A change of the bits outside also starts a new delay (10.3.3).
        if (continuousProjection)
          continuousProjection->ignored.push_back(
              extractScalarBits(*scalar, child.resultLow,
                                *sim::getPackedWidth(child.type), location));
        continue;
      }
      propagatePreviousContainers(destination.children, childIndex);
      Value part = extractScalarBits(
          *scalar, child.resultLow, *sim::getPackedWidth(child.type), location);
      if (failed(writeCapturedLValue(child, part, false, nonblocking, location,
                                     delay)))
        return failure();
    }
    return success();
  }
  }
  llvm_unreachable("unknown captured lvalue kind");
}

void UnitLowering::appendCapturedValues(const CapturedLValue &destination,
                                        SmallVectorImpl<Value> &values) {
  if (destination.kind == CapturedLValue::Kind::Reference ||
      destination.kind == CapturedLValue::Kind::PackedDynamicSlice ||
      destination.kind == CapturedLValue::Kind::StringCharacter)
    values.push_back(destination.reference);
  for (const CapturedLValue &child : destination.children)
    appendCapturedValues(child, values);
  if (destination.kind == CapturedLValue::Kind::CovergroupOption)
    values.push_back(destination.coverageGroup ? destination.reference
                                               : destination.container);
  if (destination.kind == CapturedLValue::Kind::StringValueCharacter)
    values.push_back(destination.index);
  if (destination.kind == CapturedLValue::Kind::ContainerElement ||
      destination.kind == CapturedLValue::Kind::AssociativeElement) {
    values.push_back(destination.container);
    values.push_back(destination.index);
    if (destination.wildcardKey)
      values.push_back(destination.wildcardKey);
  } else if (destination.kind == CapturedLValue::Kind::StringCharacter ||
             destination.kind == CapturedLValue::Kind::PackedDynamicSlice ||
             destination.kind ==
                 CapturedLValue::Kind::AggregateDynamicElement) {
    values.push_back(destination.index);
  } else if (destination.kind == CapturedLValue::Kind::PackedValueSlice &&
             destination.index) {
    values.push_back(destination.index);
  }
  if (destination.kind == CapturedLValue::Kind::ContainerSlice) {
    values.push_back(destination.container);
    values.push_back(destination.index);
    values.push_back(destination.limit);
  }
  if (destination.kind == CapturedLValue::Kind::AggregateSlice)
    llvm::append_range(values, destination.indices);
}

LogicalResult UnitLowering::replaceCapturedValues(CapturedLValue &destination,
                                                  ValueRange values,
                                                  unsigned &next) {
  if (destination.kind == CapturedLValue::Kind::Reference ||
      destination.kind == CapturedLValue::Kind::PackedDynamicSlice ||
      destination.kind == CapturedLValue::Kind::StringCharacter) {
    if (next >= values.size())
      return failure();
    destination.reference = values[next++];
  }
  for (CapturedLValue &child : destination.children) {
    if (failed(replaceCapturedValues(child, values, next)))
      return failure();
  }
  if (destination.kind == CapturedLValue::Kind::CovergroupOption ||
      destination.kind == CapturedLValue::Kind::StringValueCharacter) {
    if (next >= values.size())
      return failure();
    if (destination.kind == CapturedLValue::Kind::StringValueCharacter)
      destination.index = values[next++];
    else if (destination.coverageGroup)
      destination.reference = values[next++];
    else
      destination.container = values[next++];
  }
  if (destination.kind == CapturedLValue::Kind::ContainerElement ||
      destination.kind == CapturedLValue::Kind::AssociativeElement) {
    if (next > values.size() ||
        values.size() - next < (destination.wildcardKey ? 3u : 2u))
      return failure();
    destination.container = values[next++];
    destination.index = values[next++];
    if (destination.wildcardKey)
      destination.wildcardKey = values[next++];
  } else if (destination.kind == CapturedLValue::Kind::StringCharacter ||
             destination.kind == CapturedLValue::Kind::PackedDynamicSlice ||
             destination.kind ==
                 CapturedLValue::Kind::AggregateDynamicElement) {
    if (next >= values.size())
      return failure();
    destination.index = values[next++];
  } else if (destination.kind == CapturedLValue::Kind::PackedValueSlice &&
             destination.index) {
    if (next >= values.size())
      return failure();
    destination.index = values[next++];
  }
  if (destination.kind == CapturedLValue::Kind::AggregateSlice) {
    if (next > values.size() ||
        destination.indices.size() > values.size() - next)
      return failure();
    for (Value &index : destination.indices)
      index = values[next++];
  }
  if (destination.kind == CapturedLValue::Kind::ContainerSlice) {
    if (next > values.size() || values.size() - next < 3)
      return failure();
    destination.container = values[next++];
    destination.index = values[next++];
    destination.limit = values[next++];
  }
  return success();
}

FailureOr<UnitLowering::CapturedLValue>
UnitLowering::captureWriteTarget(Operation *destination, Location location) {
  // A plain write does not read its target (7.4.5); a compound or increment
  // write captures its target with captureLValue and reads it.
  llvm::SaveAndRestore<bool> capturing(capturingWriteTarget, true);
  return captureLValue(destination, location);
}

FailureOr<UnitLowering::CapturedLValue>
UnitLowering::captureUpdateTarget(Operation *update, Operation *destination,
                                  Value &oldValue, Location location) {
  // `@*` leaves out a variable that appears only as the target of `x += y` or
  // `x++`. As an operand, as in `z = x++`, the update appears where the outer
  // statement reads (IEEE 1800-2023 9.4.2.2).
  Operation *parent = update->getParentOp();
  bool operand = !isa_and_nonnull<semantic::SVExpressionStatementOp>(parent);
  // The initialization and the step of a for loop are assignments of their
  // own; its condition is an expression that is read (12.7.1).
  if (auto loop = dyn_cast_or_null<semantic::SVForLoopStatementOp>(parent))
    operand = loop.getHasCondition() &&
              getChildren(loop)[loop.getInitializerCount()] == update;
  llvm::SaveAndRestore<bool> updating(capturingUpdateTarget, true);
  llvm::SaveAndRestore<bool> sensitive(sensitiveImplicitEventWriteTarget,
                                       operand && observesImplicitEvent());
  FailureOr<CapturedLValue> captured = captureLValue(destination, location);
  if (failed(captured))
    return failure();
  FailureOr<Value> loaded = loadCapturedLValue(*captured, location);
  if (failed(loaded))
    return failure();
  oldValue = *loaded;
  return captured;
}

FailureOr<Value> UnitLowering::lowerWriteTarget(Operation *destination) {
  // Like captureWriteTarget, for a destination stored through directly in a
  // subroutine call. Under `@*`, variables appearing in the call enter the
  // implicit event expression (IEEE 1800-2023 9.4.2.2).
  llvm::SaveAndRestore<bool> sensitiveCallTarget(
      sensitiveImplicitEventWriteTarget, observesImplicitEvent());
  if (outputCopies && !hasReference(destination)) {
    // The call stores into a copy, which is written back when it has ended.
    Location location = getSemanticLocation(destination);
    FailureOr<CapturedLValue> target = [&] {
      llvm::SaveAndRestore<bool> excluded(
          sensitivityExcluded,
          sensitivityExcluded || !observesImplicitEvent());
      return captureLValue(destination, location);
    }();
    llvm::SaveAndRestore<bool> excluded(sensitivityExcluded, true);
    FailureOr<Value> value = succeeded(target)
                                 ? loadCapturedLValue(*target, location)
                                 : FailureOr<Value>(failure());
    if (failed(value))
      return failure();
    Value copy = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), (*value).getType()), *value);
    outputCopies->push_back({std::move(*target), copy});
    return copy;
  }
  llvm::SaveAndRestore<bool> capturing(capturingWriteTarget, true);
  return lowerExpression(destination, /*lvalue=*/true);
}

bool UnitLowering::hasReference(Operation *destination) {
  if (isModportAccess(destination))
    return hasReference(getChildren(destination).back());
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp>(destination))
    return false;
  bool selectsBits = false;
  Operation *node = destination;
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(node) &&
         !isModportAccess(node)) {
    SmallVector<Operation *> children = getChildren(node);
    if (children.empty())
      break;
    FailureOr<Type> source = queryNormalizedSemanticType(children.front());
    if (failed(source))
      return true;
    if (isa<sim::StringType>(*source))
      return false;
    if (sim::getPackedWidth(*source)) {
      selectsBits = true;
      // A reference to a part-select that can reach outside of the value it
      // selects from has the bounds of the whole variable, so a store through
      // it would write the bits next to that value (11.5.1).
      if (isa<semantic::SVRangeSelectExpressionOp>(node)) {
        FailureOr<Type> selected = queryNormalizedSemanticType(node);
        if (failed(selected))
          return true;
        FailureOr<PackedSelectionAddress> address = lowerPackedSelectionAddress(
            node, *source, *selected, /*constantOnly=*/true);
        if (failed(address) || !address->constant)
          return false;
      }
    } else if (selectsBits &&
               isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType,
                   sim::ClassHandleType>(*source))
      return false;
    node = children.front();
  }
  // A reference argument names no storage that has a view of some bits.
  if (selectsBits && isBorrowedAggregate(node))
    return false;
  if (isModportAccess(node))
    return hasReference(node);
  // The bits or the element of a modport expression belong to its operands
  // (25.5.4).
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp>(node))
    return false;
  // A method names a property without its object.
  return !selectsBits || !sim::get<sim::metadata::ClassField>(node);
}

Value UnitLowering::emitWasStored(Value copy) {
  Operation *allocation = copy.getDefiningOp();
  SmallVector<Operation *> stores;
  for (Operation *user : copy.getUsers()) {
    if (isa<sim::SimRefLoadOp>(user))
      continue;
    auto store = dyn_cast<sim::SimRefStoreOp>(user);
    if (!store || store.getReference() != copy ||
        store->getBlock() == allocation->getBlock() ||
        store->getBlock() == current)
      return {};
    stores.push_back(store);
  }
  Location location = allocation->getLoc();
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPoint(allocation);
  Value no = arith::ConstantIntOp::create(builder, location, 0, 1);
  Value yes = arith::ConstantIntOp::create(builder, location, 1, 1);
  Value flag = sim::SimRefAllocOp::create(
      builder, location,
      sim::RefType::get(function.getContext(), builder.getI1Type()), no);
  for (Operation *store : stores) {
    builder.setInsertionPointAfter(store);
    sim::SimRefStoreOp::create(builder, location, yes, flag);
  }
  builder.setInsertionPointToEnd(current);
  return sim::SimRefLoadOp::create(builder, location, builder.getI1Type(),
                                   flag);
}

FailureOr<Value>
UnitLowering::lowerSystemCall(semantic::SVCallExpressionOp op) {
  SmallVector<OutputCopy> copies;
  FailureOr<Value> result = [&] {
    llvm::SaveAndRestore<SmallVectorImpl<OutputCopy> *> collected(outputCopies,
                                                                  &copies);
    return lowerSystemCallBody(op);
  }();
  if (failed(result))
    return failure();
  Location location = getSemanticLocation(op);
  for (OutputCopy &copy : copies) {
    // A call that stored nothing must not write the old value back, which
    // would create an element that the destination names.
    Block *resume = nullptr;
    if (Value stored = emitWasStored(copy.reference)) {
      Block *store = addBlock();
      resume = addBlock();
      cf::CondBranchOp::create(builder, location, stored, store, resume);
      setCurrent(store);
    }
    FailureOr<Value> value = loadReference(copy.reference, location);
    if (failed(value) ||
        failed(writeCapturedLValue(copy.target, *value, /*sourceSigned=*/false,
                                   /*nonblocking=*/false, location)))
      return failure();
    if (resume) {
      emitBranch(resume);
      setCurrent(resume);
    }
  }
  return result;
}

LogicalResult UnitLowering::writeLValue(Operation *destination, Value value,
                                        bool sourceSigned, bool nonblocking,
                                        Location location, Value delay,
                                        StoredValue stored) {
  if (highZMask)
    return writeHighZDriver(
        [&] { return captureWriteTarget(destination, location); }, value,
        location);
  return withWriteTarget(
      destination, value, location, [&](CapturedLValue &captured, Value rhs) {
        if (captured.kind == CapturedLValue::Kind::Reference &&
            captured.reference)
          recordWholeContainerWrite(captured.reference, nonblocking);
        return writeCapturedLValue(captured, rhs, sourceSigned, nonblocking,
                                   location, delay, stored);
      });
}

LogicalResult UnitLowering::withWriteTarget(
    Operation *destination, Value value, Location location,
    function_ref<LogicalResult(CapturedLValue &, Value)> write) {
  auto store = [&](Value rhs) -> LogicalResult {
    auto captured = captureWriteTarget(destination, location);
    if (failed(captured))
      return failure();
    // A container selected through the interface holds the concrete
    // instance's class, even when the source spells the prototype.
    if (rhs.getDefiningOp<sim::SimClassNullOp>() && captured->container) {
      Type element = sim::getContainerElement(captured->container.getType());
      if (isa_and_nonnull<sim::ClassHandleType>(element) &&
          element != rhs.getType()) {
        captured->type = element;
        rhs = sim::SimClassNullOp::create(builder, location, element);
      }
    }
    return write(*captured, rhs);
  };
  // An NBA needs the concrete owning reference, including for a masked
  // update. Capture the rest of the lvalue in the selected branch (10.4.2).
  // A null assignment likewise takes its type from the concrete slot.
  bool null = static_cast<bool>(value.getDefiningOp<sim::SimClassNullOp>());
  Operation *field = destination;
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(field)) {
    if (isa<semantic::SVMemberAccessExpressionOp>(field) &&
        (sim::has<sim::metadata::ClassField>(field) ||
         sim::has<sim::metadata::StaticClassProperty>(field) || null)) {
      if (auto path = matchVirtualInterfaceObject(field)) {
        auto done = projectInterfaceObject(
            *path, Type{}, true, [&](Value reference) -> FailureOr<Value> {
              Value rhs = value;
              Type actual = getReferenceElementType(reference);
              if (field == destination && isa<sim::ClassHandleType>(actual) &&
                  actual != value.getType()) {
                if (!null)
                  return emitError(location)
                             << "cannot assign a class handle declared in an "
                                "interface through a virtual interface",
                         failure();
                rhs = sim::SimClassNullOp::create(builder, location, actual);
              }
              lvalueExpressionCaptures[field] = reference;
              auto status = store(rhs);
              lvalueExpressionCaptures.erase(field);
              if (failed(status))
                return failure();
              return Value{};
            });
        return success(succeeded(done));
      }
      break;
    }
    auto children = getChildren(field);
    if (children.empty())
      break;
    field = children.front();
  }
  return store(value);
}

FailureOr<Value> UnitLowering::lowerClockingOutputTarget(
    Operation *destination, Operation *clockingVariable, Value target) {
  if (destination == clockingVariable)
    return target;
  assert(!lvalueExpressionCaptures.contains(clockingVariable));
  lvalueExpressionCaptures[clockingVariable] = target;
  llvm::SaveAndRestore<bool> lowering(loweringClockingTarget, true);
  FailureOr<Value> selected = lowerExpression(destination, /*lvalue=*/true);
  lvalueExpressionCaptures.erase(clockingVariable);
  return selected;
}

LogicalResult
UnitLowering::collectClockingOutputParts(const CapturedLValue &target,
                                         uint64_t low, Location location,
                                         SmallVectorImpl<ClockingPart> &parts) {
  using Kind = CapturedLValue::Kind;
  std::optional<unsigned> width = sim::getPackedWidth(target.type);
  auto unsupportedTarget = [&] {
    return emitError(location)
           << "this expression cannot be a clocking output; use a signal, a "
              "constant select of one, or a concatenation of these";
  };
  if (!width)
    return unsupportedTarget();
  if (target.kind == Kind::Reference) {
    if (!target.reference)
      return success();
    Type element;
    if (auto driver = dyn_cast<sim::DriverType>(target.reference.getType()))
      element = driver.getElementType();
    else
      element = getReferenceElementType(target.reference);
    std::optional<unsigned> inside =
        element ? sim::getPackedWidth(element) : std::nullopt;
    if (!inside)
      return unsupportedTarget();
    parts.push_back({target.reference, inside == width ? target.type : element,
                     low + target.sourceLow, *inside});
    return success();
  }
  if (target.kind == Kind::Missing)
    return success();
  if (target.kind == Kind::Concatenation) {
    for (const CapturedLValue &child : target.children)
      if (failed(collectClockingOutputParts(child, low + child.resultLow,
                                            location, parts)))
        return failure();
    return success();
  }
  std::optional<int64_t> first = target.index
                                     ? getConstantIndex(target.index)
                                     : std::optional<int64_t>(target.lowBit);
  if (!first)
    return unsupportedTarget();
  // A constant select that reaches outside of a variable writes only the bits
  // inside (IEEE 1800-2023 11.5.1).
  Value variable = target.reference;
  if (target.kind == Kind::PackedValueSlice && target.children.size() == 1 &&
      target.children.front().kind == Kind::Reference)
    variable = target.children.front().reference;
  else if (target.kind != Kind::PackedDynamicSlice)
    return unsupportedTarget();
  if (!variable || !isa<sim::RefType>(variable.getType()))
    return unsupportedTarget();
  *first -= target.padding;
  Type element = getReferenceElementType(variable);
  int64_t begin = std::max<int64_t>(*first, 0);
  int64_t end =
      std::min<int64_t>(*first + *width, *sim::getPackedWidth(element));
  if (begin >= end)
    return success();
  Type type =
      isFourStatePacked(element)
          ? Type(sim::LogicType::get(function.getContext(), end - begin))
          : Type(builder.getIntegerType(end - begin));
  Value inside = sim::SimRefExtractOp::create(
      builder, location, sim::RefType::get(function.getContext(), type),
      variable, builder.getI64IntegerAttr(begin));
  parts.push_back({inside, type, low + begin - *first, unsigned(end - begin)});
  return success();
}

LogicalResult UnitLowering::driveClockingOutputParts(
    Operation *clockingVariable, const CapturedLValue &target,
    const std::optional<PackedSelectionAddress> &selection, Value clock,
    Value value, Location location, semantic::SVCycleDelayControlOp cycleDelay,
    Value edgeSkewClock) {
  unsigned component = 0;
  auto drive = [&](Value reference, Type type, Value part) -> LogicalResult {
    FailureOr<Value> converted = convert(part, type, false, location);
    if (failed(converted))
      return failure();
    return emitClockingOutputDrive(clockingVariable, reference, clock,
                                   *converted, /*virtualInterface=*/false,
                                   location, Value{}, edgeSkewClock, cycleDelay,
                                   ++component);
  };
  if (!selection && target.kind == CapturedLValue::Kind::Reference &&
      target.reference && !isClippedDriver(target)) {
    FailureOr<Value> converted = convert(value, target.type, false, location,
                                         isSignedNode(target.semanticNode));
    if (failed(converted))
      return failure();
    return drive(target.reference, target.type, *converted);
  }
  SmallVector<ClockingPart> parts;
  if (failed(collectClockingOutputParts(target, 0, location, parts)))
    return failure();
  if (!selection) {
    FailureOr<Value> converted = convert(value, target.type, false, location,
                                         isSignedNode(target.semanticNode));
    FailureOr<Value> scalar = succeeded(converted)
                                  ? toPackedScalar(*converted, location)
                                  : FailureOr<Value>(failure());
    if (failed(scalar))
      return failure();
    for (const ClockingPart &part : parts)
      if (failed(drive(
              part.reference, part.type,
              extractScalarBits(*scalar, part.low, part.width, location))))
        return failure();
    return success();
  }
  // Express the same select relative to each part. An NBA clips the view to
  // that part, preserving the corresponding bits of the value on both sides
  // of a concatenation boundary (IEEE 1800-2023 14.16, 11.5.1).
  MLIRContext *context = builder.getContext();
  unsigned width = *sim::getPackedWidth(selection->scalarResultType);
  for (const ClockingPart &part : parts) {
    Value low = selection->dynamicLow;
    if (selection->constant) {
      uint64_t start = selection->lowBit;
      if (start >= part.low + part.width || start + width <= part.low)
        continue;
      low = arith::ConstantIntOp::create(
          builder, location, int64_t(start) - int64_t(part.low), 64);
    } else if (part.low) {
      Type type = low.getType();
      Value delta = arith::ConstantIntOp::create(builder, location, part.low,
                                                 *sim::getPackedWidth(type));
      if (isa<sim::LogicType>(type)) {
        delta = sim::SimLogicFromBitsOp::create(builder, location, type, delta);
        low = sim::SimLogicBinaryOp::create(builder, location, type,
                                            sim::BinaryKind::Sub, low, delta);
      } else {
        low = arith::SubIOp::create(builder, location, low, delta);
      }
    }
    Type type = isFourStatePacked(part.type)
                    ? Type(sim::LogicType::get(context, width))
                    : Type(builder.getIntegerType(width));
    Value view;
    if (isa<sim::DriverType>(part.reference.getType()))
      view = sim::SimDriverDynExtractOp::create(
          builder, location, sim::DriverType::get(context, type),
          part.reference, low);
    else
      view = sim::SimRefDynExtractOp::create(builder, location,
                                             sim::RefType::get(context, type),
                                             part.reference, low);
    if (failed(drive(view, type, value)))
      return failure();
  }
  return success();
}

LogicalResult UnitLowering::lowerClockingOutputAssignment(
    semantic::SVMemberAccessExpressionOp clockingVariable,
    Operation *destination, Value value, Location location,
    semantic::SVCycleDelayControlOp cycleDelay) {
  SmallVector<Operation *> children = getChildren(clockingVariable);
  bool hasIff =
      clockingVariable->hasAttr("virtual_interface_clock_event_has_iff");
  if (clockingVariable->hasAttr(
          "virtual_interface_clocking_output_unaddressable"))
    return emitError(location)
           << "a clocking output driven through a virtual interface must name "
              "a signal of the interface or constant bits of one";
  // An inout whose signal is an expression carries it for its reads.
  size_t expectedChildren =
      (hasIff ? 3 : 1) + size_t(clockingVariable->hasAttr(
                             "virtual_interface_clocking_source_expression"));
  if (children.size() != expectedChildren)
    return emitError(location) << "clocking output has no interface receiver";
  FailureOr<Value> interface = lowerVirtualInterfaceBase(clockingVariable);
  FailureOr<Type> elementType = getNormalizedSemanticType(clockingVariable);
  if (failed(interface) || failed(elementType))
    return failure();
  // An output that names bits of a signal drives only those (14.16).
  auto outputType = clockingVariable->getAttrOfType<TypeAttr>(
      "virtual_interface_clocking_output_type");
  FailureOr<Type> signalType =
      outputType
          ? normalizeSemanticType(outputType.getValue(), location, function)
          : elementType;
  if (failed(signalType))
    return failure();
  FailureOr<Value> target = lowerVirtualInterfaceMember(
      clockingVariable, *interface, *signalType, /*lvalue=*/true);
  if (outputType && succeeded(target)) {
    IntegerAttr low = clockingVariable->getAttrOfType<IntegerAttr>(
        "virtual_interface_clocking_output_low");
    if (isa<sim::DriverType>(target->getType()))
      target = Value(sim::SimDriverExtractOp::create(
          builder, location,
          sim::DriverType::get(function.getContext(), *elementType), *target,
          low));
    else
      target = Value(sim::SimRefExtractOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), *elementType), *target,
          low));
  }
  // The clock is one of the instance that has the clocking block, which the
  // handle may reach through instances nested in its own.
  interface = lowerVirtualInterfaceReceiverMembers(clockingVariable, *interface,
                                                   location);
  if (failed(interface))
    return failure();
  FailureOr<Value> clock =
      lowerVirtualInterfaceClock(clockingVariable, *interface);
  if (failed(target) || failed(clock))
    return failure();
  target = lowerClockingOutputTarget(destination, clockingVariable, *target);
  if (failed(target))
    return failure();
  Value edgeSkewClock;
  if (auto rawMember = clockingVariable->getAttrOfType<StringAttr>(
          "virtual_interface_clock_raw_member")) {
    FailureOr<Value> raw =
        lowerVirtualInterfaceSignal(*interface, rawMember.getValue(), location);
    if (failed(raw))
      return failure();
    edgeSkewClock = *raw;
    edgeSkewClock =
        selectClock(builder, location, edgeSkewClock,
                    getClockSelection(clockingVariable,
                                      "virtual_interface_clock_raw_elements",
                                      "virtual_interface_clock_raw_bit"));
  }
  return emitClockingOutputDrive(clockingVariable, *target, *clock, value,
                                 /*virtualInterface=*/true, location,
                                 *interface, edgeSkewClock, cycleDelay);
}

semantic::SVClockVarSymbolOp
UnitLowering::getClockingOutputDeclaration(Operation *clockingVariable) {
  auto direction =
      clockingVariable->getAttrOfType<semantic::SVArgumentDirectionAttr>(
          clockingAccessDirectionAttrName);
  auto reference =
      clockingVariable->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  if (!clockingVariable->hasAttr(clockingVariableAttrName) ||
      clockingVariable->hasAttr(clockingSourcePathAttrName) || !reference ||
      !direction || direction.getValue() == semantic::SVArgumentDirection::In)
    return {};
  // An outlined body has no enclosing module.
  return loweringInputs.lookupNearestSymbolFrom<semantic::SVClockVarSymbolOp>(
      designOp->getParentOfType<ModuleOp>(), reference);
}

LogicalResult UnitLowering::lowerStaticClockingOutputAssignment(
    Operation *clockingVariable, Operation *destination, Value value,
    Location location, semantic::SVCycleDelayControlOp cycleDelay) {
  auto direction =
      clockingVariable->getAttrOfType<semantic::SVArgumentDirectionAttr>(
          clockingAccessDirectionAttrName);
  if (!direction || direction.getValue() == semantic::SVArgumentDirection::In)
    return emitError(location) << "cannot write an input clocking variable";
  auto sourcePath =
      clockingVariable->getAttrOfType<StringAttr>(clockingSourcePathAttrName);
  auto clockPath =
      clockingVariable->getAttrOfType<StringAttr>(clockingEventPathAttrName);
  if (!clockPath)
    return emitError(location) << "clocking output has no addressable clock";
  FailureOr<Value> target = failure();
  std::optional<CapturedLValue> expressionTarget;
  if (sourcePath) {
    target = lowerReferencedValue(clockingVariable, sourcePath.getValue(),
                                  /*lvalue=*/true);
  } else {
    semantic::SVClockVarSymbolOp declaration =
        getClockingOutputDeclaration(clockingVariable);
    SmallVector<Operation *> declarationChildren =
        declaration ? getChildren(declaration) : SmallVector<Operation *>{};
    Operation *outputExpression = nullptr;
    for (Operation *child : declarationChildren) {
      // A clockvar with an explicit skew retains the delay control beside its
      // output expression. Only semantic expressions carry a semantic type;
      // select that one lvalue without mistaking #0 for a second target.
      if (!child->getAttrOfType<TypeAttr>("semantic_type"))
        continue;
      if (outputExpression)
        return emitError(location)
               << "clocking output has multiple output expressions";
      outputExpression = child;
    }
    if (!outputExpression)
      return emitError(location)
             << "clocking output has no addressable output expression";
    FailureOr<CapturedLValue> captured =
        captureLValue(outputExpression, location);
    if (failed(captured))
      return failure();
    // A select of the clockvar selects within bits that have one reference.
    std::optional<unsigned> width = sim::getPackedWidth(captured->type);
    Type element;
    if (captured->kind == CapturedLValue::Kind::Reference &&
        captured->reference) {
      if (auto driver =
              dyn_cast<sim::DriverType>(captured->reference.getType()))
        element = driver.getElementType();
      else
        element = getReferenceElementType(captured->reference);
    }
    if (destination != clockingVariable && width && element &&
        sim::getPackedWidth(element) == width)
      target = captured->reference;
    else
      expressionTarget = std::move(*captured);
  }
  // A net output has a node-specific driver binding. Resolve the separate
  // event clock by path so that binding cannot substitute for the clock.
  Value clock = lvalues.lookup(clockPath.getValue());
  if (!clock) {
    Value event = values.lookup(clockPath.getValue());
    if (event && isa<sim::EventType>(event.getType()))
      clock = event;
  }
  if ((!expressionTarget && failed(target)) || !clock) {
    if (!clock)
      emitError(location) << "clocking output has no frozen clock binding: "
                          << clockPath.getValue();
    return failure();
  }
  std::optional<PackedSelectionAddress> selection;
  if (!expressionTarget) {
    target = lowerClockingOutputTarget(destination, clockingVariable, *target);
    if (failed(target))
      return failure();
  } else if (destination != clockingVariable) {
    // One select of the whole clocking variable; a select of a select is not
    // composed.
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(destination) ||
        getChildren(destination).front() != clockingVariable ||
        !sim::getPackedWidth(expressionTarget->type))
      return emitError(location)
             << "a selected clocking output requires a packed output lvalue";
    auto type = getNormalizedSemanticType(destination);
    if (failed(type))
      return failure();
    auto address = lowerPackedSelectionAddress(
        destination, expressionTarget->type, *type, /*constantOnly=*/false,
        /*clipWrite=*/false, /*pad=*/false);
    if (failed(address))
      return failure();
    selection = *address;
  }
  Value edgeSkewClock;
  if (auto rawPath = clockingVariable->getAttrOfType<StringAttr>(
          clockingEventRawPathAttrName)) {
    edgeSkewClock = lvalues.lookup(rawPath.getValue());
    if (!edgeSkewClock)
      edgeSkewClock = values.lookup(rawPath.getValue());
    if (!edgeSkewClock)
      return emitError(location)
             << "clocking output has no raw edge clock binding: "
             << rawPath.getValue();
    edgeSkewClock = selectClock(
        builder, location, edgeSkewClock,
        getClockSelection(clockingVariable, clockingEventRawElementsAttrName,
                          clockingEventRawBitAttrName));
  }
  if (expressionTarget) {
    Operation *cycleCountExpression = nullptr;
    if (cycleDelay) {
      SmallVector<Operation *> cycleChildren = getChildren(cycleDelay);
      if (!cycleChildren.empty()) {
        cycleCountExpression = cycleChildren.front();
        FailureOr<Value> count = lowerExpression(cycleCountExpression);
        if (failed(count))
          return failure();
        expressionCaptures[cycleCountExpression] = *count;
      }
    }
    LogicalResult result = driveClockingOutputParts(
        clockingVariable, *expressionTarget, selection, clock, value, location,
        cycleDelay, edgeSkewClock);
    if (cycleCountExpression)
      expressionCaptures.erase(cycleCountExpression);
    return result;
  }
  return emitClockingOutputDrive(clockingVariable, *target, clock, value,
                                 /*virtualInterface=*/false, location, Value{},
                                 edgeSkewClock, cycleDelay);
}

LogicalResult UnitLowering::emitClockingOutputDrive(
    Operation *destination, Value target, Value clock, Value value,
    bool virtualInterface, Location location, Value virtualInterfaceHandle,
    Value edgeSkewClock, semantic::SVCycleDelayControlOp cycleDelay,
    unsigned component) {
  auto targetRef = dyn_cast<sim::RefType>(target.getType());
  auto targetDriver = dyn_cast<sim::DriverType>(target.getType());
  if (!targetRef && !targetDriver)
    return emitError(location)
           << "clocking output target is not variable storage or a net driver";
  // The drive runs in its own process, which sees only the reference it is
  // given: give it the four-state bits and the known value to store there.
  if (targetRef) {
    FailureOr<Value> bits = viewFourStateBits(builder, location, target);
    if (failed(bits))
      return emitError(location)
             << "clocking output to a dynamically selected two-state part of "
                "four-state storage is not supported";
    if (*bits) {
      Type scalar = sim::getPackedScalarType(value.getType());
      if (!scalar)
        return emitError(location)
               << "clocking output value is not a packed value";
      if (scalar != value.getType())
        value =
            sim::SimPackedFlattenOp::create(builder, location, scalar, value);
      value = sim::SimLogicFromBitsOp::create(
          builder, location,
          cast<sim::RefType>(bits->getType()).getElementType(), value);
      target = *bits;
      targetRef = cast<sim::RefType>(target.getType());
    }
  }

  // A dynamic part-select is clipped to the value it selects from (IEEE
  // 1800-2023 11.5.1), which only its operation names. Give the process of the
  // drive that value and the index, and select there.
  SmallVector<Operation *> selections;
  Value selectedFrom = target;
  {
    SmallVector<Operation *> views;
    size_t count = 0;
    Value viewed = target;
    while (auto view = viewed.getDefiningOp<ViewLikeOpInterface>()) {
      views.push_back(view);
      viewed = view.getViewSource();
      if (isa<sim::SimRefDynExtractOp, sim::SimDriverDynExtractOp>(
              view.getOperation())) {
        count = views.size();
        selectedFrom = viewed;
      }
    }
    // The first selection comes first.
    selections.assign(views.rend() - count, views.rend());
  }

  StringRef eventEdgeName = virtualInterface
                                ? "virtual_interface_clock_event_edge"
                                : StringRef(clockingEventEdgeAttrName);
  StringRef eventIffName = virtualInterface
                               ? "virtual_interface_clock_event_has_iff"
                               : StringRef(clockingEventHasIffAttrName);
  StringRef eventMonitorName =
      virtualInterface ? "virtual_interface_clock_event_monitor"
                       : StringRef(clockingEventMonitorRequiredAttrName);
  StringRef rawEventEdgeName = virtualInterface
                                   ? "virtual_interface_clock_raw_event_edge"
                                   : StringRef(clockingEventRawEdgeAttrName);
  StringRef skewEdgeName = virtualInterface
                               ? "virtual_interface_clock_output_skew_edge"
                               : StringRef(clockingOutputSkewEdgeAttrName);
  StringRef skewOneStepName =
      virtualInterface ? "virtual_interface_clock_output_skew_one_step"
                       : StringRef(clockingOutputSkewOneStepAttrName);
  StringRef skewDelayName = virtualInterface
                                ? "virtual_interface_clock_output_skew_delay"
                                : StringRef(clockingOutputSkewDelayAttrName);
  StringRef skewDelayIsRealName =
      virtualInterface ? "virtual_interface_clock_output_skew_delay_is_real"
                       : StringRef(clockingOutputSkewDelayIsRealAttrName);
  StringRef timeUnitName = virtualInterface
                               ? "virtual_interface_clock_time_unit_fs"
                               : StringRef(clockingTimeUnitAttrName);
  StringRef timePrecisionName =
      virtualInterface ? "virtual_interface_clock_time_precision_fs"
                       : StringRef(clockingTimePrecisionAttrName);
  auto eventEdge =
      destination->getAttrOfType<semantic::EdgeKindAttr>(eventEdgeName);
  auto skewEdge =
      destination->getAttrOfType<semantic::EdgeKindAttr>(skewEdgeName);
  auto rawEventEdge =
      destination->getAttrOfType<semantic::EdgeKindAttr>(rawEventEdgeName);
  bool hasIff = destination->hasAttr(eventIffName);
  if (!eventEdge) {
    emitError(location) << "clocking output has no supported static event";
    return failure();
  }
  if (destination->hasAttr(skewOneStepName))
    return emitError(location) << "#1step is not a valid clocking output skew";
  semantic::EdgeKind selectedEdge =
      skewEdge && skewEdge.getValue() != semantic::EdgeKind::Change
          ? skewEdge.getValue()
          : eventEdge.getValue();
  semantic::EdgeKind baseSignalEdge =
      rawEventEdge ? rawEventEdge.getValue() : eventEdge.getValue();
  bool distinctEdgeSkew = skewEdge &&
                          skewEdge.getValue() != semantic::EdgeKind::Change &&
                          skewEdge.getValue() != baseSignalEdge;
  Value selectedEdgeClock = edgeSkewClock ? edgeSkewClock : clock;
  if (distinctEdgeSkew && isa<sim::EventType>(selectedEdgeClock.getType()))
    return emitError(location)
           << "an edge-only output skew requires a single-signal clocking "
              "event";
  if (hasIff && distinctEdgeSkew)
    return emitError(location)
           << "legacy clocking outputs with iff cannot use a distinct edge "
              "skew";
  sim::EdgeKind edge = static_cast<sim::EdgeKind>(selectedEdge);
  // The clocking block whose event resumed the process may belong to another
  // instance than the one a virtual interface selects, and each handle is read
  // when it is used, so only the runtime can tell whether they are the same.
  std::optional<Value> currentOccurrence =
      virtualInterface
          ? std::nullopt
          : getCurrentClockingOccurrence(
                current, clock, static_cast<sim::EdgeKind>(baseSignalEdge),
                hasIff);
  bool alwaysSynchronized = currentOccurrence && !*currentOccurrence;
  Value synchronizationPredicate =
      currentOccurrence ? *currentOccurrence : Value{};
  std::optional<unsigned> trackedClockWidth;
  SmallVector<int64_t> trackedClockDescriptors;
  bool trackRuntimeOccurrence = false;
  // IEEE 1800-2023 14.16 uses the current clocking event when a drive executes
  // anywhere in that event's time step; an output skew counts from it. Static
  // CFG provenance handles direct @(cb) continuations above. For an indirect
  // wakeup in the same slot, or a wakeup on the clocking event itself through a
  // virtual interface, whose clock is not known statically, register the clock
  // in the root initializer and let the outlined helper query its sparse
  // occurrence history before waiting. Through a virtual interface the clock is
  // the clock member of whichever instance the handle selects, so register
  // each.
  if (!currentOccurrence && !hasIff) {
    auto interfaceType = virtualInterfaceHandle
                             ? dyn_cast<sim::VirtualInterfaceType>(
                                   virtualInterfaceHandle.getType())
                             : sim::VirtualInterfaceType{};
    std::optional<TrackedClock> tracked =
        virtualInterface
            ? getTrackedVirtualClock(clock,
                                     static_cast<sim::EdgeKind>(baseSignalEdge),
                                     destination, interfaceType)
            : getTrackedClock(clock, static_cast<sim::EdgeKind>(baseSignalEdge),
                              destination->getAttrOfType<StringAttr>(
                                  clockingEventPathAttrName));
    if (tracked) {
      trackedClockWidth = tracked->width;
      trackedClockDescriptors = std::move(tracked->descriptors);
      trackRuntimeOccurrence = true;
    }
  }
  // The monitor of a clocking event with iff or an event list triggers the
  // clocking block event itself, in the Observed region (14.10). The helper
  // asks whether it has been triggered in this time step when it starts.
  // Through a virtual interface the helper receives the block event of the
  // instance the handle selects.
  bool monitoredOccurrence = !currentOccurrence && !hasIff &&
                             isa<sim::EventType>(clock.getType()) &&
                             destination->hasAttr(eventMonitorName);
  struct ObserverPlan {
    FlatSymbolRefAttr evaluator;
    sim::ObserverType type;
    IntegerAttr captureCount;
    SmallVector<Value> values;
    SmallVector<unsigned> argumentIndices;
    bool eventPrimary = false;
  };
  auto saveObserverPlan = [&](Value observer) -> ObserverPlan {
    auto binding = observer.getDefiningOp<sim::SimObserverBindOp>();
    assert(binding && "bound observer must be produced by observer.bind");
    ObserverPlan plan{
        binding.getEvaluatorAttr(),
        cast<sim::ObserverType>(observer.getType()),
        binding.getCaptureCountAttr(),
        SmallVector<Value>(binding.getValues()),
        {},
        ::talos::schedule::has<observerEventPrimaryAttrName>(binding)};
    binding.erase();
    return plan;
  };
  std::optional<ObserverPlan> primaryObserver;
  std::optional<ObserverPlan> conditionObserver;
  if (hasIff && (!alwaysSynchronized || cycleDelay)) {
    SmallVector<Operation *> children = getChildren(destination);
    size_t firstEvent =
        virtualInterface
            ? 1 + size_t(destination->hasAttr(
                      "virtual_interface_clocking_source_expression"))
            : 0;
    if (children.size() != firstEvent + 2)
      return emitError(location)
             << "clocking output with iff has no frozen clock and condition "
                "expressions";
    FailureOr<Value> primary = failure();
    FailureOr<Value> condition = failure();
    if (virtualInterface) {
      auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(destination);
      if (!access || !virtualInterfaceHandle)
        return emitError(location)
               << "virtual clocking output has no selected interface";
      primary = bindVirtualClockingObserver(children[firstEvent], access,
                                            virtualInterfaceHandle, clock);
      condition = bindVirtualClockingObserver(children[firstEvent + 1], access,
                                              virtualInterfaceHandle, clock);
    } else {
      primary = bindObserver(children[0]);
      condition = bindObserver(children[1]);
    }
    if (failed(primary) || failed(condition))
      return failure();
    primaryObserver = saveObserverPlan(*primary);
    conditionObserver = saveObserverPlan(*condition);
  }

  Value cycleClock;
  Value cycleCount;
  bool cycleCountSigned = false;
  semantic::EdgeKind cycleEdge = semantic::EdgeKind::Change;
  std::optional<ObserverPlan> cyclePrimaryObserver;
  std::optional<ObserverPlan> cycleConditionObserver;
  bool cycleMatchesOutput = false;
  if (cycleDelay) {
    // IEEE 1800-2023 14.16: the cycle delay of a synchronous drive counts
    // cycles of the target clockvar's own clocking block, never default
    // clocking, so it shares the output's clock, edge, and iff.
    SmallVector<Operation *> cycleChildren = getChildren(cycleDelay);
    if (cycleChildren.size() != 1)
      return emitError(location)
             << "clocking output cycle delay has no frozen count";
    FailureOr<Value> loweredCount = lowerExpression(cycleChildren.front());
    FailureOr<Value> scalarCount = succeeded(loweredCount)
                                       ? toPackedScalar(*loweredCount, location)
                                       : FailureOr<Value>(failure());
    std::optional<unsigned> countWidth =
        succeeded(scalarCount) ? sim::getPackedWidth((*scalarCount).getType())
                               : std::nullopt;
    if (failed(scalarCount) || !countWidth || *countWidth == 0)
      return failure();
    Type countType = builder.getIntegerType(*countWidth);
    FailureOr<Value> normalizedCount = convert(
        *scalarCount, countType, isSignedNode(cycleChildren.front()), location);
    if (failed(normalizedCount))
      return failure();
    cycleClock = clock;
    cycleCount = *normalizedCount;
    cycleCountSigned = isSignedNode(cycleChildren.front());
    cycleEdge = eventEdge.getValue();
    cyclePrimaryObserver = primaryObserver;
    cycleConditionObserver = conditionObserver;
    cycleMatchesOutput = true;
  }

  uint64_t delayTicks = 0;
  if (auto spelling = destination->getAttrOfType<StringAttr>(skewDelayName)) {
    auto unit = destination->getAttrOfType<IntegerAttr>(timeUnitName);
    auto precision = destination->getAttrOfType<IntegerAttr>(timePrecisionName);
    if (!unit || !precision || unit.getValue().isZero() ||
        precision.getValue().isZero()) {
      emitError(location) << "clocking output has invalid time scale";
      return failure();
    }
    uint64_t unitFS = unit.getValue().getZExtValue();
    uint64_t precisionFS = precision.getValue().getZExtValue();
    auto isRealAttr = destination->getAttrOfType<BoolAttr>(skewDelayIsRealName);
    bool isReal = isRealAttr && isRealAttr.getValue();
    long double scaled = 0;
    if (isReal) {
      double amount = 0;
      if (spelling.getValue().getAsDouble(amount) || !std::isfinite(amount) ||
          amount < 0) {
        emitError(location)
            << "clocking output skew is not finite and nonnegative";
        return failure();
      }
      scaled = std::round(amount * static_cast<long double>(unitFS) /
                          static_cast<long double>(precisionFS)) *
               precisionFS;
    } else {
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(spelling.getValue(), 64, location);
      if (failed(parsed))
        return failure();
      if (!parsed->unknown.isZero() || parsed->value.isNegative())
        scaled = 0;
      else
        scaled =
            static_cast<long double>(parsed->value.getZExtValue()) * unitFS;
    }
    // IEEE 1800-2017 14.4 counts a bare skew in the clocking scope's own time
    // units, which `scaled` has resolved to femtoseconds. Simulation delays are
    // counted in design-precision ticks.
    FailureOr<uint64_t> designPrecisionFS =
        designTimePrecisionFemtoseconds(location);
    if (failed(designPrecisionFS))
      return failure();
    scaled /= static_cast<long double>(*designPrecisionFS);
    // Use the exactly representable exclusive bound on every host ABI.
    if (scaled >= 0x1p64L) {
      emitError(location) << "clocking output skew exceeds simulation time";
      return failure();
    }
    delayTicks = static_cast<uint64_t>(scaled);
  }

  uint64_t node = destination->getAttrOfType<IntegerAttr>("node_id")
                      ? destination->getAttrOfType<IntegerAttr>("node_id")
                            .getValue()
                            .getZExtValue()
                      : 0;
  std::string identity =
      (function.getSymName() + ".$clocking_output." + Twine(node)).str();
  if (component)
    identity += (Twine(".") + Twine(component)).str();
  uint64_t codeUnitID = getOutlinedUseID(stableCodeUnitID(identity), identity);
  auto clockingOutputPath =
      destination->getAttrOfType<StringAttr>("referenced_path");
  if (!clockingOutputPath)
    return emitError(location)
           << "clocking output has no stable clock-variable identity";
  uint64_t clockingOutputID = stableCodeUnitID(
      (Twine("clocking-output-resolution|") + clockingOutputPath.getValue())
          .str());
  uint64_t scopeID = getCodeUnit().scopeID;

  OpBuilder outlineBuilder = getOutlineBuilder();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, location, codeUnitID, scopeID, sim::EntryKind::Fork,
      outlineBuilder.getStringAttr(identity),
      outlineBuilder.getStringAttr("clocking output drive"),
      outlineBuilder.getUnitAttr());
  MLIRContext *context = function.getContext();
  SmallVector<Type> inputs{function.getBody().front().getArgument(0).getType(),
                           selectedFrom.getType(), clock.getType(),
                           value.getType()};
  SmallVector<DictionaryAttr> argumentAttrs{
      captureMetadata(outlineBuilder, sim::CaptureKind::Context),
      captureMetadata(outlineBuilder, sim::CaptureKind::Formal),
      captureMetadata(outlineBuilder, sim::CaptureKind::Formal),
      captureMetadata(outlineBuilder, sim::CaptureKind::Value)};
  if (cycleDelay && !synchronizationPredicate)
    synchronizationPredicate =
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(alwaysSynchronized));
  std::optional<unsigned> synchronizationPredicateIndex;
  if (synchronizationPredicate) {
    synchronizationPredicateIndex = inputs.size();
    inputs.push_back(synchronizationPredicate.getType());
    argumentAttrs.push_back(
        captureMetadata(outlineBuilder, sim::CaptureKind::Value));
  }
  std::optional<unsigned> edgeSkewClockIndex;
  if (distinctEdgeSkew) {
    edgeSkewClockIndex = inputs.size();
    inputs.push_back(selectedEdgeClock.getType());
    argumentAttrs.push_back(
        captureMetadata(outlineBuilder, sim::CaptureKind::Formal));
  }
  std::optional<unsigned> cycleClockIndex;
  std::optional<unsigned> cycleCountIndex;
  if (cycleDelay) {
    cycleClockIndex = inputs.size();
    inputs.push_back(cycleClock.getType());
    argumentAttrs.push_back(
        captureMetadata(outlineBuilder, sim::CaptureKind::Formal));
    cycleCountIndex = inputs.size();
    inputs.push_back(cycleCount.getType());
    argumentAttrs.push_back(
        captureMetadata(outlineBuilder, sim::CaptureKind::Value));
  }
  SmallVector<std::pair<Value, unsigned>> observerArguments{{selectedFrom, 1},
                                                            {clock, 2}};
  if (cycleDelay)
    observerArguments.emplace_back(cycleClock, *cycleClockIndex);
  SmallVector<Value> observerSpawnOperands;
  auto appendObserverArguments = [&](ObserverPlan &plan) {
    for (Value operand : plan.values) {
      auto existing = llvm::find_if(observerArguments, [&](const auto &entry) {
        return entry.first == operand;
      });
      if (existing != observerArguments.end()) {
        plan.argumentIndices.push_back(existing->second);
        continue;
      }
      plan.argumentIndices.push_back(inputs.size());
      observerArguments.emplace_back(operand, inputs.size());
      observerSpawnOperands.push_back(operand);
      inputs.push_back(operand.getType());
      argumentAttrs.push_back(
          captureMetadata(outlineBuilder, sim::CaptureKind::Formal));
    }
  };
  if (primaryObserver) {
    appendObserverArguments(*primaryObserver);
    appendObserverArguments(*conditionObserver);
  }
  if (cyclePrimaryObserver) {
    appendObserverArguments(*cyclePrimaryObserver);
    appendObserverArguments(*cycleConditionObserver);
  }
  SmallVector<Value> selectionOperands;
  unsigned firstSelectionOperand = inputs.size();
  for (Operation *selection : selections) {
    Value viewed = cast<ViewLikeOpInterface>(selection).getViewSource();
    for (Value operand : selection->getOperands()) {
      if (operand == viewed)
        continue;
      selectionOperands.push_back(operand);
      inputs.push_back(operand.getType());
      argumentAttrs.push_back(
          captureMetadata(outlineBuilder, sim::CaptureKind::Value));
    }
  }
  // A synchronous drive is no subprocess of the thread that executes it
  // (IEEE 1800-2023 9.6, 14.16, 24.3): wait fork does not wait for it, and
  // neither a disable nor the end of its program cancels it.
  SmallVector<NamedAttribute> attributes{
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region",
          sim::EventRegionAttr::get(context, sim::EventRegion::Reactive)),
      outlineBuilder.getNamedAttr("domain", function.getDomainAttr()),
      ::talos::schedule::named<::talos::schedule::Field::DetachedControls>(
          outlineBuilder.getUnitAttr()),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(identity))};
  sim::SimFuncOp driver =
      sim::SimFuncOp::create(outlineBuilder, location, identity,
                             FunctionType::get(context, inputs, TypeRange{}),
                             sim::EntryKind::Fork, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(driver, SymbolTable::Visibility::Private);
  Block &entry = driver.getBody().front();
  Block *cycleWait = cycleDelay ? new Block() : nullptr;
  Block *cycleResume = cycleDelay ? new Block() : nullptr;
  Block *cycleZero = cycleDelay ? new Block() : nullptr;
  Block *wait = alwaysSynchronized && !cycleDelay ? nullptr : new Block();
  Block *edgeWait = distinctEdgeSkew ? new Block() : nullptr;
  Block *drive = new Block();
  if (cycleWait) {
    cycleWait->addArgument(cycleCount.getType(), location);
    cycleResume->addArgument(cycleCount.getType(), location);
    driver.getBody().push_back(cycleWait);
    driver.getBody().push_back(cycleResume);
    driver.getBody().push_back(cycleZero);
  }
  if (wait)
    driver.getBody().push_back(wait);
  if (edgeWait)
    driver.getBody().push_back(edgeWait);
  driver.getBody().push_back(drive);
  Block *afterOccurrence = edgeWait ? edgeWait : drive;
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  auto bindInDriver = [&](ObserverPlan &plan) {
    SmallVector<Value> operands;
    for (unsigned index : plan.argumentIndices)
      operands.push_back(entry.getArgument(index));
    auto binding = sim::SimObserverBindOp::create(entryBuilder, location,
                                                  plan.type, plan.evaluator,
                                                  operands, plan.captureCount);
    if (plan.eventPrimary)
      ::talos::schedule::set<observerEventPrimaryAttrName>(
          binding, entryBuilder.getUnitAttr());
    return binding.getResult();
  };
  Value localPrimaryObserver;
  Value localConditionObserver;
  if (primaryObserver) {
    localPrimaryObserver = bindInDriver(*primaryObserver);
    localConditionObserver = bindInDriver(*conditionObserver);
  }
  Value localCyclePrimaryObserver;
  Value localCycleConditionObserver;
  if (cyclePrimaryObserver) {
    localCyclePrimaryObserver = bindInDriver(*cyclePrimaryObserver);
    localCycleConditionObserver = bindInDriver(*cycleConditionObserver);
  }
  if (cycleDelay) {
    Value zero = arith::ConstantOp::create(
        entryBuilder, location, cycleCount.getType(),
        entryBuilder.getZeroAttr(cycleCount.getType()));
    Value positive = arith::CmpIOp::create(
        entryBuilder, location,
        cycleCountSigned ? arith::CmpIPredicate::sgt : arith::CmpIPredicate::ne,
        entry.getArgument(*cycleCountIndex), zero);
    cf::CondBranchOp::create(entryBuilder, location, positive, cycleWait,
                             ValueRange{entry.getArgument(*cycleCountIndex)},
                             cycleZero, ValueRange{});

    OpBuilder zeroBuilder = OpBuilder::atBlockEnd(cycleZero);
    // A ##0 on the right-hand side has no effect (14.11): the drive uses
    // this time step's clocking event as one without a cycle delay does.
    Value occurred = entry.getArgument(*synchronizationPredicateIndex);
    if (trackRuntimeOccurrence)
      occurred = sim::SimClockingOutputCurrentOp::create(
          zeroBuilder, location, entry.getArgument(2),
          static_cast<sim::EdgeKind>(baseSignalEdge), *trackedClockWidth,
          trackedClockDescriptors);
    else if (monitoredOccurrence)
      occurred = sim::SimEventTriggeredOp::create(
          zeroBuilder, location, zeroBuilder.getI1Type(), entry.getArgument(2));
    cf::CondBranchOp::create(zeroBuilder, location, occurred, afterOccurrence,
                             ValueRange{}, wait, ValueRange{});

    OpBuilder cycleWaitBuilder = OpBuilder::atBlockEnd(cycleWait);
    BlockArgument forwardedCount = cycleWait->getArgument(0);
    ValueRange forwarded(forwardedCount);
    sim::EventRegionAttr reactive =
        sim::EventRegionAttr::get(context, sim::EventRegion::Reactive);
    sim::EdgeKind delayedEdge = static_cast<sim::EdgeKind>(cycleEdge);
    if (localCyclePrimaryObserver) {
      auto primaryType =
          cast<sim::ObserverType>(localCyclePrimaryObserver.getType());
      Value initial;
      Type clockType = cycleClock.getType();
      if (auto reference = dyn_cast<sim::RefType>(clockType))
        initial = sim::SimRefLoadOp::create(
            cycleWaitBuilder, location, reference.getElementType(),
            entry.getArgument(*cycleClockIndex));
      else if (auto net = dyn_cast<sim::NetType>(clockType))
        initial = sim::SimNetReadOp::create(
            cycleWaitBuilder, location, net.getElementType(),
            entry.getArgument(*cycleClockIndex));
      if (!initial)
        return emitError(location)
               << "clocking output cycle-delay clock is not directly "
                  "readable";
      if (initial.getType() != primaryType.getResultType())
        initial = sim::SimPackedFlattenOp::create(
            cycleWaitBuilder, location, primaryType.getResultType(), initial);
      sim::SimSuspendObserveOp::create(
          cycleWaitBuilder, location,
          ValueRange{localCyclePrimaryObserver, initial,
                     localCycleConditionObserver, cycleWait->getArgument(0)},
          1, ArrayRef<int32_t>{static_cast<int32_t>(delayedEdge)},
          ArrayRef<int32_t>{0}, schedule::ContinuationSiteAttr{}, reactive,
          cycleResume);
    } else if (isa<sim::EventType>(cycleClock.getType())) {
      sim::SimSuspendEventOp::create(
          cycleWaitBuilder, location, entry.getArgument(*cycleClockIndex),
          forwarded, schedule::ContinuationSiteAttr{}, reactive, cycleResume);
    } else if (delayedEdge == sim::EdgeKind::Change) {
      sim::SimSuspendChangeOp::create(
          cycleWaitBuilder, location, entry.getArgument(*cycleClockIndex),
          forwarded, schedule::ContinuationSiteAttr{}, reactive, cycleResume);
    } else {
      sim::SimSuspendEdgeOp::create(cycleWaitBuilder, location, delayedEdge,
                                    entry.getArgument(*cycleClockIndex),
                                    forwarded, schedule::ContinuationSiteAttr{},
                                    reactive, cycleResume);
    }

    OpBuilder resumeBuilder = OpBuilder::atBlockEnd(cycleResume);
    Value one = arith::ConstantOp::create(
        resumeBuilder, location, cycleCount.getType(),
        resumeBuilder.getIntegerAttr(cycleCount.getType(), 1));
    Value remaining = arith::SubIOp::create(resumeBuilder, location,
                                            cycleResume->getArgument(0), one);
    Value more = arith::CmpIOp::create(
        resumeBuilder, location, arith::CmpIPredicate::ne, remaining, zero);
    Block *completedCycle = cycleMatchesOutput ? afterOccurrence : wait;
    cf::CondBranchOp::create(resumeBuilder, location, more, cycleWait,
                             ValueRange{remaining}, completedCycle,
                             ValueRange{});
  } else if (wait) {
    if (synchronizationPredicate)
      cf::CondBranchOp::create(
          entryBuilder, location,
          entry.getArgument(*synchronizationPredicateIndex), afterOccurrence,
          ValueRange{}, wait, ValueRange{});
    else if (trackRuntimeOccurrence) {
      Value current = sim::SimClockingOutputCurrentOp::create(
          entryBuilder, location, entry.getArgument(2),
          static_cast<sim::EdgeKind>(baseSignalEdge), *trackedClockWidth,
          trackedClockDescriptors);
      cf::CondBranchOp::create(entryBuilder, location, current, afterOccurrence,
                               wait);
    } else if (monitoredOccurrence) {
      Value triggered = sim::SimEventTriggeredOp::create(
          entryBuilder, location, entryBuilder.getI1Type(),
          entry.getArgument(2));
      cf::CondBranchOp::create(entryBuilder, location, triggered,
                               afterOccurrence, wait);
    } else
      cf::BranchOp::create(entryBuilder, location, wait);
  }
  if (wait) {
    OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
    sim::EdgeKind occurrenceEdge =
        static_cast<sim::EdgeKind>(eventEdge.getValue());
    if (localPrimaryObserver) {
      auto primaryType =
          cast<sim::ObserverType>(localPrimaryObserver.getType());
      Value initial;
      if (auto reference = dyn_cast<sim::RefType>(clock.getType()))
        initial = sim::SimRefLoadOp::create(waitBuilder, location,
                                            reference.getElementType(),
                                            entry.getArgument(2));
      else if (auto net = dyn_cast<sim::NetType>(clock.getType()))
        initial = sim::SimNetReadOp::create(
            waitBuilder, location, net.getElementType(), entry.getArgument(2));
      if (!initial)
        return emitError(location)
               << "clocking output clock is not directly readable";
      if (initial.getType() != primaryType.getResultType())
        initial = sim::SimPackedFlattenOp::create(
            waitBuilder, location, primaryType.getResultType(), initial);
      sim::SimSuspendObserveOp::create(
          waitBuilder, location,
          ValueRange{localPrimaryObserver, initial, localConditionObserver}, 1,
          ArrayRef<int32_t>{static_cast<int32_t>(occurrenceEdge)},
          ArrayRef<int32_t>{0}, schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr::get(context, sim::EventRegion::Reactive),
          afterOccurrence);
    } else if (isa<sim::EventType>(clock.getType())) {
      sim::SimSuspendEventOp::create(waitBuilder, location,
                                     entry.getArgument(2), ValueRange{},
                                     schedule::ContinuationSiteAttr{},
                                     sim::EventRegionAttr{}, afterOccurrence);
    } else if (occurrenceEdge == sim::EdgeKind::Change) {
      sim::SimSuspendChangeOp::create(waitBuilder, location,
                                      entry.getArgument(2), ValueRange{},
                                      schedule::ContinuationSiteAttr{},
                                      sim::EventRegionAttr{}, afterOccurrence);
    } else {
      sim::SimSuspendEdgeOp::create(waitBuilder, location, occurrenceEdge,
                                    entry.getArgument(2), ValueRange{},
                                    schedule::ContinuationSiteAttr{},
                                    sim::EventRegionAttr{}, afterOccurrence);
    }
  } else if (!cycleDelay) {
    // A drive issued by a continuation of @(clocking_block) belongs to that
    // clocking occurrence. Waiting here would silently move it one cycle.
    cf::BranchOp::create(entryBuilder, location, afterOccurrence);
  }
  if (edgeWait) {
    OpBuilder edgeBuilder = OpBuilder::atBlockEnd(edgeWait);
    sim::SimSuspendEdgeOp::create(
        edgeBuilder, location, edge, entry.getArgument(*edgeSkewClockIndex),
        ValueRange{}, schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
        drive);
  }
  OpBuilder driveBuilder = OpBuilder::atBlockEnd(drive);
  Value delay;
  if (delayTicks)
    delay = sim::SimTimeConstantOp::create(
        driveBuilder, location, sim::TimeType::get(context),
        driveBuilder.getI64IntegerAttr(delayTicks));
  IRMapping selected;
  selected.map(selectedFrom, entry.getArgument(1));
  for (auto [index, operand] : llvm::enumerate(selectionOperands))
    selected.map(operand, entry.getArgument(firstSelectionOperand + index));
  for (Operation *selection : selections)
    driveBuilder.clone(*selection, selected);
  sim::SimNBAEnqueueOp::create(
      driveBuilder, location, entry.getArgument(3), selected.lookup(target),
      delay, schedule::NBASiteAttr{},
      driveBuilder.getI64IntegerAttr(clockingOutputID));
  sim::SimReturnOp::create(driveBuilder, location, ValueRange{});
  sim::mark<sim::metadata::Lowered>(driver);
  Value processContext = function.getBody().front().getArgument(0);
  // IEEE 1800-2023 14.16, 10.4.2: the drive evaluates its right-hand side
  // when it executes; a queue or array value is a copy of the source then,
  // not a handle that later changes to the source would reach.
  SmallVector<Value> spawnInputs{processContext, selectedFrom, clock,
                                 cloneSequentialValue(value, location)};
  if (synchronizationPredicate)
    spawnInputs.push_back(synchronizationPredicate);
  if (distinctEdgeSkew)
    spawnInputs.push_back(selectedEdgeClock);
  if (cycleDelay) {
    spawnInputs.push_back(cycleClock);
    spawnInputs.push_back(cycleCount);
  }
  llvm::append_range(spawnInputs, observerSpawnOperands);
  llvm::append_range(spawnInputs, selectionOperands);
  sim::SimSpawnOp::create(builder, location, driver.getSymNameAttr(),
                          spawnInputs, ArrayAttr{}, ArrayAttr{});
  return success();
}

FailureOr<Value> UnitLowering::readBitStreamValue(Value stream, Value start,
                                                  Type type,
                                                  Location location) {
  Type scalarType = sim::getPackedScalarType(type);
  std::optional<unsigned> width = sim::getPackedWidth(type);
  auto streamType = dyn_cast<sim::QueueType>(stream.getType());
  if (!scalarType || !width || *width == 0 || !streamType)
    return emitError(location)
               << "streaming assignment target is not a nonempty packed value",
           failure();
  auto i64Constant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(value));
  };
  Value assembled;
  if (auto logicType = dyn_cast<sim::LogicType>(scalarType)) {
    Type planeType = IntegerType::get(function.getContext(), *width);
    assembled = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, 0),
        builder.getIntegerAttr(planeType, 0));
  } else {
    assembled = arith::ConstantOp::create(
        builder, location, scalarType, builder.getIntegerAttr(scalarType, 0));
  }
  for (unsigned ordinal = 0; ordinal < *width; ++ordinal) {
    Value sourceIndex =
        arith::AddIOp::create(builder, location, start, i64Constant(ordinal));
    Value bit = sim::SimContainerReadOp::create(
        builder, location, streamType.getElementType(), stream, sourceIndex);
    unsigned low = *width - ordinal - 1;
    if (isa<sim::LogicType>(scalarType)) {
      FailureOr<Value> logicBit = toLogic(bit, location);
      if (failed(logicBit))
        return failure();
      assembled = sim::SimLogicInsertOp::create(builder, location, scalarType,
                                                assembled, *logicBit, low);
      continue;
    }
    FailureOr<Value> knownBit =
        convert(bit, builder.getI1Type(), false, location);
    if (failed(knownBit))
      return failure();
    Value placed = *knownBit;
    if (placed.getType() != scalarType)
      placed = arith::ExtUIOp::create(builder, location, scalarType, *knownBit);
    if (low) {
      Value amount =
          arith::ConstantOp::create(builder, location, scalarType,
                                    builder.getIntegerAttr(scalarType, low));
      placed = arith::ShLIOp::create(builder, location, placed, amount);
    }
    assembled = arith::OrIOp::create(builder, location, assembled, placed);
  }
  if (scalarType == type)
    return assembled;
  return sim::SimPackedUnflattenOp::create(builder, location, type, assembled)
      .getResult();
}

// IEEE 1800-2017 11.4.14 makes the bit-stream of an unpacked array or
// structure the concatenation of its elements' bit-streams in left-to-right
// order, so a fixed aggregate of packed leaves has a width the compiler knows
// and a target position for every leaf.
std::optional<uint64_t> fixedBitStreamWidth(Type type) {
  if (sim::getPackedScalarType(type))
    if (std::optional<unsigned> packed = sim::getPackedWidth(type))
      return *packed ? std::optional<uint64_t>{*packed} : std::nullopt;
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return std::nullopt;
  unsigned count = sim::getAggregateNumElements(type);
  if (count == 0)
    return std::nullopt;
  uint64_t total = 0;
  for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
    std::optional<uint64_t> element =
        fixedBitStreamWidth(sim::getAggregateElementType(type, ordinal));
    if (!element || *element > std::numeric_limits<uint64_t>::max() - total)
      return std::nullopt;
    total += *element;
  }
  return total;
}

// Take one fixed-size target's worth of bits off the stream, advancing the
// cursor past what it consumed. An unpacked aggregate is filled element by
// element in the same left-to-right order appendToBitStream flattens it,
// which is what makes `{>>{a}} = {>>{a}}` the identity 11.4.14 describes.
FailureOr<Value> UnitLowering::readBitStreamTarget(Value stream, Value &cursor,
                                                   Type type,
                                                   Location location) {
  auto advance = [&](uint64_t width) {
    Value amount =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(width));
    cursor = arith::AddIOp::create(builder, location, cursor, amount);
  };
  if (sim::getPackedScalarType(type)) {
    std::optional<unsigned> width = sim::getPackedWidth(type);
    if (!width || *width == 0)
      return emitError(location)
                 << "streaming assignment target is not a nonempty packed "
                    "value",
             failure();
    FailureOr<Value> value = readBitStreamValue(stream, cursor, type, location);
    if (failed(value))
      return failure();
    advance(*width);
    return value;
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return emitError(location)
               << "streaming assignment targets must be packed values, fixed "
                  "unpacked aggregates of them, or sequential containers of "
                  "packed values",
           failure();
  SmallVector<Value> elements;
  unsigned count = sim::getAggregateNumElements(type);
  elements.reserve(count);
  for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
    FailureOr<Value> element = readBitStreamTarget(
        stream, cursor, sim::getAggregateElementType(type, ordinal), location);
    if (failed(element))
      return failure();
    elements.push_back(*element);
  }
  return sim::SimAggregateConstructOp::create(builder, location, type, elements)
      .getResult();
}

static Value extractBitStreamWindow(OpBuilder &builder, Location location,
                                    Value packed, unsigned low,
                                    unsigned width) {
  if (auto logic = dyn_cast<sim::LogicType>(packed.getType())) {
    if (low == 0 && width == logic.getWidth())
      return packed;
    return sim::SimLogicExtractOp::create(
        builder, location, sim::LogicType::get(builder.getContext(), width),
        packed, low);
  }
  auto fullType = cast<IntegerType>(packed.getType());
  if (low) {
    Value amount = arith::ConstantOp::create(
        builder, location, fullType, builder.getIntegerAttr(fullType, low));
    packed = arith::ShRUIOp::create(builder, location, packed, amount);
  }
  if (width == fullType.getWidth())
    return packed;
  return arith::TruncIOp::create(builder, location,
                                 builder.getIntegerType(width), packed);
}

// IEEE 1800-2023 11.4.14.2–11.4.14.3 (LRM lines 18807–18810 and
// 18823–18829): the input's trailing short block becomes the result's leading
// block. Each full block keeps its internal bit order.
static Value unpackPackedStream(OpBuilder &builder, Location location,
                                Value packed, unsigned width, unsigned slice) {
  constexpr unsigned groupLimit = 128;
  unsigned sourceWidth = *sim::getPackedWidth(packed.getType());
  unsigned sourceLow = sourceWidth - width;
  bool reorder = slice != 0 && width > slice;
  unsigned partial = reorder ? width % slice : 0;
  unsigned resultWidth = width <= groupLimit ? width : sourceWidth;

  if (isa<sim::LogicType>(packed.getType())) {
    if (!reorder && (sourceLow == 0 || width <= groupLimit))
      return extractBitStreamWindow(builder, location, packed, sourceLow,
                                    width);

    SmallVector<Value> blocks;
    // Preserve the original packed type if a narrowed prefix would introduce
    // a new wide type. Supply known zeros above the consumed prefix.
    for (unsigned padding = resultWidth - width; padding != 0;) {
      unsigned size = std::min(padding, groupLimit);
      auto zeroType = builder.getIntegerType(size);
      blocks.push_back(sim::SimLogicConstantOp::create(
          builder, location, sim::LogicType::get(builder.getContext(), size),
          builder.getIntegerAttr(zeroType, 0),
          builder.getIntegerAttr(zeroType, 0)));
      padding -= size;
    }
    auto appendWindow = [&](unsigned low, unsigned size) {
      while (size) {
        unsigned chunkWidth = std::min(size, groupLimit);
        size -= chunkWidth;
        blocks.push_back(extractBitStreamWindow(
            builder, location, packed, sourceLow + low + size, chunkWidth));
      }
    };
    if (reorder) {
      appendWindow(0, partial);
      for (unsigned low = partial; low < width; low += slice)
        appendWindow(low, slice);
    } else {
      appendWindow(0, width);
    }
    return sim::SimLogicConcatOp::create(
        builder, location,
        sim::LogicType::get(builder.getContext(), resultWidth), blocks);
  }

  if (!reorder)
    return extractBitStreamWindow(builder, location, packed, sourceLow,
                                  resultWidth);

  auto resultType = builder.getIntegerType(resultWidth);
  Value result = arith::ConstantOp::create(
      builder, location, resultType, builder.getIntegerAttr(resultType, 0));
  unsigned remaining = width;
  auto append = [&](Value chunk) {
    unsigned chunkWidth = cast<IntegerType>(chunk.getType()).getWidth();
    remaining -= chunkWidth;
    if (chunk.getType() != resultType)
      chunk = arith::ExtUIOp::create(builder, location, resultType, chunk);
    if (remaining) {
      Value amount = arith::ConstantOp::create(
          builder, location, resultType,
          builder.getIntegerAttr(resultType, remaining));
      chunk = arith::ShLIOp::create(builder, location, chunk, amount);
    }
    result = arith::OrIOp::create(builder, location, result, chunk);
  };

  // Limit newly constructed integer types to 128 bits. Assemble wide results
  // in the source type. Copy a block that exceeds the group limit from most to
  // least significant so that its internal bit order is preserved.
  auto appendWindow = [&](unsigned low, unsigned size) {
    while (size) {
      unsigned chunkWidth = std::min(size, groupLimit);
      size -= chunkWidth;
      append(extractBitStreamWindow(builder, location, packed,
                                    sourceLow + low + size, chunkWidth));
    }
  };
  appendWindow(0, partial);
  for (unsigned low = partial; low < width;) {
    if (slice > groupLimit) {
      appendWindow(low, slice);
      low += slice;
      continue;
    }

    // Power-of-two group sizes allow parallel block swaps inside each group.
    unsigned availableBlocks =
        std::min((width - low) / slice, groupLimit / slice);
    unsigned groupBlocks = 1U << llvm::Log2_32(availableBlocks);
    unsigned groupWidth = groupBlocks * slice;
    Value blocks = extractBitStreamWindow(builder, location, packed,
                                          sourceLow + low, groupWidth);
    auto groupType = cast<IntegerType>(blocks.getType());
    auto integerConstant = [&](const APInt &value) -> Value {
      return arith::ConstantOp::create(
          builder, location, groupType,
          builder.getIntegerAttr(groupType, value));
    };
    for (unsigned distance = slice; distance < groupWidth; distance *= 2) {
      APInt mask = APInt::getSplat(
          groupWidth, APInt::getLowBitsSet(2 * distance, distance));
      Value amount = integerConstant(APInt(groupWidth, distance));
      Value maskValue = integerConstant(mask);
      Value lower = arith::AndIOp::create(builder, location, blocks, maskValue);
      Value upper = arith::AndIOp::create(
          builder, location,
          arith::ShRUIOp::create(builder, location, blocks, amount), maskValue);
      blocks = arith::OrIOp::create(
          builder, location,
          arith::ShLIOp::create(builder, location, lower, amount), upper);
    }
    append(blocks);
    low += groupWidth;
  }
  return result;
}

FailureOr<Value> UnitLowering::unflattenBitStreamValue(Value packed,
                                                       uint64_t &highBit,
                                                       Type type,
                                                       Location location) {
  if (std::optional<SmallVector<uint64_t>> plan =
          sim::getFixedBitStreamImportPlan(type)) {
    uint64_t width = (*plan)[3];
    if (width == 0 || width > highBit ||
        width > std::numeric_limits<unsigned>::max())
      return emitError(location)
                 << "streaming assignment target has no bit-stream window",
             failure();
    highBit -= width;
    Value window =
        extractBitStreamWindow(builder, location, packed, highBit, width);
    SmallVector<int64_t> encoded;
    encoded.reserve(plan->size());
    llvm::transform(*plan, std::back_inserter(encoded),
                    [](uint64_t word) { return static_cast<int64_t>(word); });
    return sim::SimAggregateImportBitstreamOp::create(
               builder, location, type, window,
               builder.getDenseI64ArrayAttr(encoded))
        .getResult();
  }
  if (Type scalarType = sim::getPackedScalarType(type)) {
    std::optional<unsigned> width = sim::getPackedWidth(type);
    if (!width || *width == 0 || *width > highBit)
      return emitError(location)
                 << "streaming assignment target has no bit-stream window",
             failure();
    highBit -= *width;
    Value window =
        extractBitStreamWindow(builder, location, packed, highBit, *width);
    FailureOr<Value> converted = convert(window, scalarType, false, location);
    if (failed(converted))
      return failure();
    if (scalarType == type)
      return *converted;
    return sim::SimPackedUnflattenOp::create(builder, location, type,
                                             *converted)
        .getResult();
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return emitError(location)
               << "streaming assignment target is not a bit-stream type",
           failure();
  SmallVector<Value> elements;
  unsigned count = sim::getAggregateNumElements(type);
  elements.reserve(count);
  for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
    FailureOr<Value> element = unflattenBitStreamValue(
        packed, highBit, sim::getAggregateElementType(type, ordinal), location);
    if (failed(element))
      return failure();
    elements.push_back(*element);
  }
  return sim::SimAggregateConstructOp::create(builder, location, type, elements)
      .getResult();
}

FailureOr<SmallVector<Value>>
UnitLowering::suspendAssignmentValues(Operation *control, ValueRange values,
                                      Location location) {
  Block *continuation = addBlock();
  for (Value value : values)
    continuation->addArgument(value.getType(), location);
  if (isa<semantic::SVDelayControlOp>(control)) {
    FailureOr<Value> delay = lowerDelayValue(control);
    if (failed(delay))
      return failure();
    sim::SimSuspendDelayOp::create(
        builder, location, *delay, schedule::TimingSiteAttr{}, values,
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  } else if (isa<semantic::SVRepeatedEventControlOp>(control)) {
    if (failed(emitRepeatedEventSuspend(control, continuation, values)))
      return failure();
  } else {
    llvm::SaveAndRestore<bool> procedural(proceduralEventControl, true);
    if (failed(emitEventSuspend(control, continuation, values)))
      return failure();
  }
  setCurrent(continuation);
  return SmallVector<Value>(continuation->getArguments());
}

// A class member's symbol identifies the declaration, and its receiver
// identifies the value. A direct variable needs only the elaborated symbol.
static bool sameStreamingTarget(Operation *left, Operation *right) {
  auto symbol = left->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  if (!symbol ||
      symbol != right->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
    return false;
  if (isa<semantic::SVMemberAccessExpressionOp>(left) &&
      isa<semantic::SVMemberAccessExpressionOp>(right)) {
    auto leftChildren = getChildren(left);
    auto rightChildren = getChildren(right);
    return leftChildren.size() == 1 && rightChildren.size() == 1 &&
           sameStreamingTarget(leftChildren.front(), rightChildren.front());
  }
  return isa<semantic::SVNamedValueExpressionOp,
             semantic::SVHierarchicalValueExpressionOp>(left) &&
         isa<semantic::SVNamedValueExpressionOp,
             semantic::SVHierarchicalValueExpressionOp>(right);
}

/// The width of a nested streaming concatenation of targets of fixed size.
static std::optional<uint64_t>
nestedStreamWidth(semantic::SVStreamingConcatenationExpressionOp stream) {
  if (llvm::is_contained(stream.getStreamWithFlags(), int64_t{1}))
    return std::nullopt;
  uint64_t width = 0;
  for (Operation *target : getChildren(stream)) {
    std::optional<uint64_t> part;
    if (auto nested =
            dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(target)) {
      part = nestedStreamWidth(nested);
    } else if (FailureOr<Type> type = queryNormalizedSemanticType(target);
               succeeded(type)) {
      part = fixedBitStreamWidth(*type);
    }
    if (!part || *part > IntegerType::kMaxWidth - width)
      return std::nullopt;
    width += *part;
  }
  return width;
}

FailureOr<Value> UnitLowering::lowerStreamingAssignment(
    semantic::SVStreamingConcatenationExpressionOp destination, Value source,
    semantic::SVAssignmentExpressionOp assignment, Operation *control,
    bool nonblocking) {
  Location location = getSemanticLocation(destination);
  ArrayRef<int64_t> withFlags = destination.getStreamWithFlags();
  SmallVector<Operation *> inventory = getChildren(destination);
  size_t withCount = llvm::count(withFlags, int64_t{1});
  if (destination.getStreamCount() == 0 ||
      withFlags.size() != destination.getStreamCount() ||
      llvm::any_of(withFlags,
                   [](int64_t flag) { return flag != 0 && flag != 1; }) ||
      inventory.size() != destination.getStreamCount() + withCount)
    return destination.emitError("malformed streaming target inventory"),
           failure();
  bool eventControlledNBA =
      nonblocking && control && !isa<semantic::SVDelayControlOp>(control);
  Value nbaDelay;
  SmallVector<DeferredPayload> payload;
  SmallVector<std::function<LogicalResult(UnitLowering &, ValueRange)>>
      deferredWrites;
  auto snapshotAcrossControl = [&](Value snapshot) -> FailureOr<Value> {
    // IEEE 1800-2023 9.4.5 and 10.4 (LRM lines 15107–15124,
    // 16100–16105, 16149–16154): capture the source before waiting and
    // resolve a blocking destination at resumption. NBA destinations are
    // captured while the statement executes.
    if (!control)
      return snapshot;
    if (!nonblocking) {
      FailureOr<SmallVector<Value>> captured = suspendAssignmentValues(
          control, ValueRange{source, snapshot}, location);
      if (failed(captured))
        return failure();
      source = (*captured)[0];
      return (*captured)[1];
    }
    if (!eventControlledNBA) {
      FailureOr<Value> delay = lowerDelayValue(control);
      if (failed(delay))
        return failure();
      nbaDelay = *delay;
    }
    return snapshot;
  };
  using DeferredTargetAction = std::function<LogicalResult(
      UnitLowering &, CapturedLValue &, ValueRange)>;
  auto deferTarget = [&](CapturedLValue target, ValueRange values,
                         DeferredTargetAction action) {
    SmallVector<Value> captures;
    appendCapturedValues(target, captures);
    unsigned start = payload.size();
    unsigned count = captures.size();
    unsigned valueCount = values.size();
    for (Value capture : captures)
      payload.push_back({capture, sim::CaptureKind::Formal, true});
    for (Value value : values)
      payload.push_back({value, sim::CaptureKind::Value, false});
    deferredWrites.emplace_back(
        [target = std::move(target), start, count, valueCount,
         action = std::move(action)](UnitLowering &lowering,
                                     ValueRange arguments) {
          CapturedLValue destination = target;
          unsigned next = 0;
          if (failed(lowering.replaceCapturedValues(
                  destination, arguments.slice(start, count), next)) ||
              next != count)
            return failure();
          return action(lowering, destination,
                        arguments.slice(start + count, valueCount));
        });
  };
  std::function<LogicalResult(Operation *, Value, Location)> writeTarget =
      [&](Operation *target, Value value,
          Location targetLocation) -> LogicalResult {
    // A nested stream unpacks its part of this one (IEEE 1800-2023 11.4.14.3).
    if (auto nested =
            dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(target)) {
      uint64_t width = *sim::getPackedWidth(value.getType());
      Value stream =
          unpackPackedStream(builder, targetLocation, value, width,
                             std::min<uint64_t>(nested.getSliceSize(), width));
      uint64_t highBit = width;
      for (Operation *part : getChildren(nested)) {
        Location partLocation = getSemanticLocation(part);
        FailureOr<Type> type = failure();
        if (auto inner =
                dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(part))
          type = Type(sim::LogicType::get(
              function.getContext(),
              static_cast<unsigned>(*nestedStreamWidth(inner))));
        else
          type = getNormalizedSemanticType(part);
        if (failed(type))
          return failure();
        FailureOr<Value> selected =
            unflattenBitStreamValue(stream, highBit, *type, partLocation);
        if (failed(selected) ||
            failed(writeTarget(part, *selected, partLocation)))
          return failure();
      }
      return success();
    }
    if (!eventControlledNBA)
      return writeLValue(target, value, false, nonblocking, targetLocation,
                         nbaDelay);
    FailureOr<CapturedLValue> destination =
        captureWriteTarget(target, targetLocation);
    if (failed(destination))
      return failure();
    deferTarget(std::move(*destination), ValueRange{value},
                [targetLocation](UnitLowering &lowering,
                                 CapturedLValue &captured, ValueRange values) {
                  return lowering.writeCapturedLValue(
                      captured, values.front(), false, true, targetLocation);
                });
    return success();
  };
  auto finishUnpack = [&]() -> FailureOr<Value> {
    if (eventControlledNBA &&
        failed(emitDeferredEventAction(
            assignment, control, payload, location,
            [&](UnitLowering &lowering, ValueRange arguments) -> LogicalResult {
              for (auto &write : deferredWrites)
                if (failed(write(lowering, arguments)))
                  return failure();
              return success();
            })))
      return failure();
    return source;
  };
  SmallVector<std::pair<Operation *, Operation *>> targets;
  size_t nextChild = 0;
  for (int64_t withFlag : withFlags) {
    Operation *target = inventory[nextChild++];
    Operation *withRange = withFlag ? inventory[nextChild++] : nullptr;
    targets.emplace_back(target, withRange);
  }

  struct TargetInfo {
    Operation *node;
    Operation *withRange;
    Type type;
    Type elementType;
    std::optional<uint64_t> fixedWidth;
    uint64_t elementWidth;
  };
  SmallVector<TargetInfo> infos;
  uint64_t fixedWidth = 0;
  for (auto [target, withRange] : targets) {
    if (auto nested =
            dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(target)) {
      std::optional<uint64_t> width = nestedStreamWidth(nested);
      if (!width || *width == 0 || withRange)
        return emitError(getSemanticLocation(target))
                   << "a nested streaming assignment target must have a fixed "
                      "size and no with range",
               failure();
      fixedWidth += *width;
      infos.push_back({target, nullptr,
                       sim::LogicType::get(function.getContext(),
                                           static_cast<unsigned>(*width)),
                       Type{}, width, 0});
      continue;
    }
    FailureOr<Type> type = getNormalizedSemanticType(target);
    if (failed(type))
      return failure();
    Type elementType;
    std::optional<uint64_t> spanWidth;
    std::optional<uint64_t> elementWidth;
    if (auto array = dyn_cast<sim::DynamicArrayType>(*type))
      elementType = array.getElementType();
    else if (auto queue = dyn_cast<sim::QueueType>(*type))
      elementType = queue.getElementType();
    else if (withRange) {
      auto array = dyn_cast<sim::UnpackedArrayType>(*type);
      if (!array)
        return emitError(getSemanticLocation(target))
                   << "a streaming with range requires an unpacked array",
               failure();
      elementType = array.getElementType();
      elementWidth = fixedBitStreamWidth(elementType);
      FailureOr<Type> rangeType = getNormalizedSemanticType(withRange);
      if (failed(rangeType))
        return failure();
      spanWidth = fixedBitStreamWidth(*rangeType);
    } else {
      spanWidth = fixedBitStreamWidth(*type);
    }

    // IEEE 1800-2023 10.4.2 (LRM lines 16139–16140) excludes
    // nonblocking assignments to elements of dynamically sized arrays.
    if (nonblocking && withRange &&
        isa<sim::DynamicArrayType, sim::QueueType>(*type))
      return emitError(getSemanticLocation(withRange))
                 << "nonblocking streaming range selects a dynamically sized "
                    "array",
             failure();
    if (elementType && !isa<sim::UnpackedArrayType>(*type) &&
        sim::getPackedScalarType(elementType))
      elementWidth = sim::getPackedWidth(elementType);
    if ((elementType && (!elementWidth || *elementWidth == 0)) ||
        (!elementType && !spanWidth))
      return emitError(getSemanticLocation(target))
                 << "streaming assignment targets must be packed values, "
                    "fixed unpacked aggregates of them, or sequential "
                    "containers of packed values",
             failure();
    if (spanWidth) {
      if (fixedWidth > std::numeric_limits<uint64_t>::max() - *spanWidth)
        return emitError(location)
                   << "streaming assignment width is not representable",
               failure();
      fixedWidth += *spanWidth;
    }
    infos.push_back({target, withRange, *type, elementType, spanWidth,
                     elementWidth.value_or(0)});
  }

  bool everyTargetFixed = llvm::all_of(infos, [](const TargetInfo &info) {
    return info.fixedWidth.has_value();
  });
  bool hasRange = llvm::any_of(
      infos, [](const TargetInfo &info) { return info.withRange; });
  if (everyTargetFixed && fixedWidth > std::numeric_limits<unsigned>::max())
    return emitError(location)
               << "fixed streaming assignment width is not representable",
           failure();

  std::optional<unsigned> sourceWidth = sim::getPackedWidth(source.getType());
  if (everyTargetFixed && !hasRange &&
      sim::getPackedScalarType(source.getType()) && sourceWidth &&
      fixedWidth <= *sourceWidth) {
    FailureOr<Value> packed = toPackedScalar(source, location);
    if (failed(packed))
      return failure();
    // The consumed window is known at compile time. Keep it in packed form all
    // the way to the target instead of allocating one queue element per bit.
    unsigned slice = std::min<uint64_t>(destination.getSliceSize(), fixedWidth);
    FailureOr<Value> reordered = snapshotAcrossControl(
        unpackPackedStream(builder, location, *packed, fixedWidth, slice));
    if (failed(reordered))
      return failure();
    uint64_t highBit = fixedWidth;
    for (const TargetInfo &info : infos) {
      Location targetLocation = getSemanticLocation(info.node);
      FailureOr<Value> value = unflattenBitStreamValue(
          *reordered, highBit, info.type, targetLocation);
      if (failed(value) ||
          failed(writeTarget(info.node, *value, targetLocation)))
        return failure();
    }
    return finishUnpack();
  }

  bool fourState = streamContainsFourState(source.getType());
  FailureOr<Value> generic = createBitStream(fourState, location);
  if (failed(generic))
    return failure();
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value one = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(1));
  if (failed(appendToBitStream(source, *generic, zero, fourState, location)))
    return failure();
  // The private bit stream is a value snapshot, including when the original
  // source was a mutable array, queue, or object.
  generic = snapshotAcrossControl(*generic);
  if (failed(generic))
    return failure();
  Value sourceSize = sim::SimContainerSizeOp::create(
      builder, location, builder.getI64Type(), *generic);

  auto i64Constant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(value));
  };
  Block *tryNextPrefix = nullptr;
  auto requireRuntime = [&](Value condition,
                            StringRef detail) -> LogicalResult {
    if (tryNextPrefix) {
      Block *valid = addBlock();
      cf::CondBranchOp::create(builder, location, condition, valid,
                               ValueRange{}, tryNextPrefix, ValueRange{});
      setCurrent(valid);
      return success();
    }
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
  // IEEE 1800-2023 11.4.14.3 (LRM lines 18823–18828): reorder the
  // consumed source prefix, and report a source that cannot fill the targets.
  std::optional<uint64_t> prefixWidth;
  if (everyTargetFixed)
    prefixWidth = fixedWidth;
  else if (destination.getIsFixedSize() && destination.getBitstreamWidth())
    prefixWidth = destination.getBitstreamWidth();
  Value enough = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::uge, sourceSize,
      i64Constant(prefixWidth.value_or(fixedWidth)));
  if (failed(requireRuntime(enough,
                            "streaming assignment source has too few bits")))
    return failure();

  SmallVector<SmallVector<std::pair<Operation *, size_t>>> trialReads;
  bool dependentRange = false;
  if (!nonblocking && destination.getSliceSize() != 0 && !prefixWidth &&
      hasRange) {
    trialReads.resize(infos.size());
    for (size_t index = 0; index < infos.size(); ++index) {
      const TargetInfo &info = infos[index];
      auto collectReads = [&](Operation *root) {
        root->walk([&](Operation *value) {
          for (size_t prior = index; prior > 0; --prior)
            if (sameStreamingTarget(infos[prior - 1].node, value)) {
              trialReads[index].emplace_back(value, prior - 1);
              break;
            }
        });
      };
      if (!info.withRange)
        continue;
      auto operands = getChildren(info.withRange);
      if (operands.empty())
        return emitError(getSemanticLocation(info.withRange))
                   << "malformed streaming with range",
               failure();
      for (Operation *operand : ArrayRef(operands).drop_front())
        collectReads(operand);
      dependentRange |= !info.fixedWidth && !trialReads[index].empty();
      collectReads(info.node);
    }
  }

  Block *trial = nullptr;
  Value originalSourceSize = sourceSize;
  uint64_t prefixStep = 0;
  size_t variableTargets = 0;
  SmallVector<Value> trialValues;
  SmallVector<std::function<LogicalResult()>> publishTrial;
  if (dependentRange) {
    // IEEE 1800-2023 11.4.14.2–11.4.14.4 (lrm-2023.txt:18797–18810,
    // 18823–18828, 18886–18891): reverse the consumed left prefix and
    // evaluate each with range at its array using the earlier decoded values.
    // The LRM leaves the prefix choice open when those values depend on the
    // reversal. The user chose the smallest self-consistent consumed width.
    // Each candidate evaluates a with range once, so side effects can repeat.
    // Visit each possible width at most once, and publish only its match.
    for (const TargetInfo &info : infos)
      if (!info.fixedWidth) {
        prefixStep = std::gcd(prefixStep, info.elementWidth);
        ++variableTargets;
      }
    trialValues.resize(infos.size());
    trial = addBlock();
    trial->addArgument(builder.getI64Type(), location);
    tryNextPrefix = addBlock();
    Value smallest = i64Constant(fixedWidth);
    cf::BranchOp::create(builder, location, trial, ValueRange{smallest});
    setCurrent(trial);
    sourceSize = trial->getArgument(0);
  }

  auto publish = [&](size_t index, Value value, Location targetLocation) {
    Operation *node = infos[index].node;
    if (!trial)
      return writeTarget(node, value, targetLocation);
    trialValues[index] = value;
    publishTrial.emplace_back([&, node, value, targetLocation] {
      return writeTarget(node, value, targetLocation);
    });
    return success();
  };

  Value reordered;
  auto reorderPrefix = [&](Value limit) -> LogicalResult {
    FailureOr<Value> stream =
        reorderBitStream(*generic, destination.getSliceSize(),
                         StreamOperation::Unpack, location, limit);
    if (failed(stream))
      return failure();
    reordered = *stream;
    return success();
  };
  // A leading range can determine the runtime extent when the remaining
  // targets have fixed widths. Evaluating it at the first unpack preserves
  // the sequencing required by 11.4.14.4 (LRM lines 18885–18891).
  bool useLeadingRange =
      !trial && destination.getSliceSize() != 0 && !prefixWidth &&
      infos.front().withRange &&
      llvm::all_of(ArrayRef(infos).drop_front(), [](const TargetInfo &info) {
        return info.fixedWidth.has_value();
      });
  Value reorderWidth = trial ? sourceSize
                       : prefixWidth ? i64Constant(*prefixWidth) : Value{};
  if (!useLeadingRange && failed(reorderPrefix(reorderWidth)))
    return failure();

  Value fixedPacked;
  uint64_t fixedHighBit = fixedWidth;
  if (everyTargetFixed && !hasRange) {
    Type packedType =
        fourState ? Type(sim::LogicType::get(function.getContext(), fixedWidth))
                  : Type(IntegerType::get(function.getContext(), fixedWidth));
    fixedPacked = sim::SimContainerExportBitstreamOp::create(
        builder, location, packedType, reordered);
  }

  bool usedGreedy = false;
  uint64_t subsequentFixed = fixedWidth;
  Value cursor = zero;
  for (size_t targetIndex = 0; targetIndex < infos.size(); ++targetIndex) {
    TargetInfo &info = infos[targetIndex];
    subsequentFixed -= info.fixedWidth.value_or(0);
    SmallVector<std::pair<Operation *, Value>> previousCaptures;
    llvm::scope_exit restoreCaptures([&] {
      for (auto [expression, value] : llvm::reverse(previousCaptures)) {
        if (value)
          expressionCaptures[expression] = value;
        else
          expressionCaptures.erase(expression);
      }
    });
    if (trial) {
      variableTargets -= !info.fixedWidth;
      for (auto [expression, prior] : trialReads[targetIndex]) {
        previousCaptures.emplace_back(expression,
                                      expressionCaptures.lookup(expression));
        expressionCaptures[expression] = trialValues[prior];
      }
    }
    if (!info.elementType) {
      FailureOr<Value> value =
          fixedPacked
              ? unflattenBitStreamValue(fixedPacked, fixedHighBit, info.type,
                                        getSemanticLocation(info.node))
              : readBitStreamTarget(reordered, cursor, info.type,
                                    getSemanticLocation(info.node));
      if (failed(value) || failed(publish(targetIndex, *value,
                                           getSemanticLocation(info.node))))
        return failure();
      continue;
    }

    if (auto fixedArray = dyn_cast<sim::UnpackedArrayType>(info.type)) {
      // IEEE 1800-2023 11.4.14.4 (lines 18885–18896 and 18911–18912):
      // evaluate the range at this point in the unpack, update only the
      // selected elements, and report any portion outside the array.
      Location targetLocation = getSemanticLocation(info.withRange);
      auto range =
          dyn_cast<semantic::SVRangeSelectExpressionOp>(info.withRange);
      SmallVector<Operation *> children = getChildren(info.withRange);
      if (children.size() != (range ? 3u : 2u))
        return emitError(targetLocation) << "malformed streaming with range",
               failure();

      // Keep the sign of a source index and leave room for computing either
      // endpoint of an indexed range before checking it against the array.
      unsigned indexWidth = std::numeric_limits<uint64_t>::digits;
      for (auto *bound : ArrayRef(children).drop_front()) {
        auto type = getNormalizedSemanticType(bound);
        if (failed(type) || !sim::getPackedWidth(*type))
          return failure();
        indexWidth = std::max(indexWidth, *sim::getPackedWidth(*type));
      }
      indexWidth += 2;
      auto indexType = IntegerType::get(function.getContext(), indexWidth);
      auto makeIndex = [&](int64_t value) -> Value {
        return arith::ConstantOp::create(
            builder, targetLocation, indexType,
            builder.getIntegerAttr(indexType, APInt(indexWidth, value, true)));
      };
      auto lowerIndex = [&](Operation *index) -> FailureOr<Value> {
        FailureOr<Value> value = lowerExpression(index);
        if (failed(value))
          return failure();
        FailureOr<Value> scalar = toPackedScalar(*value, targetLocation);
        if (failed(scalar))
          return failure();
        return convert(*scalar, indexType, isSignedNode(index), targetLocation);
      };
      auto compare = [&](arith::CmpIPredicate predicate, Value lhs,
                         Value rhs) -> Value {
        return arith::CmpIOp::create(builder, targetLocation, predicate, lhs,
                                     rhs);
      };
      auto first = lowerIndex(children[1]);
      if (failed(first))
        return failure();
      Value left = *first;
      Value right = *first;
      Value indexOne = makeIndex(1);
      if (range) {
        auto second = lowerIndex(children[2]);
        if (failed(second))
          return failure();
        auto kind = range.getSelectionKind();
        if (kind == semantic::SVRangeSelectionKind::Simple) {
          right = *second;
        } else {
          if (failed(requireRuntime(
                  compare(arith::CmpIPredicate::sgt, *second, makeIndex(0)),
                  "streaming with indexed range has a nonpositive width")))
            return failure();
          Value distance =
              arith::SubIOp::create(builder, targetLocation, *second, indexOne);
          Value other = kind == semantic::SVRangeSelectionKind::IndexedUp
                            ? Value(arith::AddIOp::create(
                                  builder, targetLocation, *first, distance))
                            : Value(arith::SubIOp::create(
                                  builder, targetLocation, *first, distance));
          bool baseIsLeft =
              (kind == semantic::SVRangeSelectionKind::IndexedUp) ==
              (fixedArray.getLeft() <= fixedArray.getRight());
          left = baseIsLeft ? *first : other;
          right = baseIsLeft ? other : *first;
        }
      }

      Value lower =
          arith::MinSIOp::create(builder, targetLocation, left, right);
      Value upper =
          arith::MaxSIOp::create(builder, targetLocation, left, right);
      Value count = arith::AddIOp::create(
          builder, targetLocation,
          arith::SubIOp::create(builder, targetLocation, upper, lower),
          indexOne);
      Value neededForOtherTargets = arith::AddIOp::create(
          builder, targetLocation, cursor, i64Constant(subsequentFixed));
      Value available = arith::SubIOp::create(
          builder, targetLocation, sourceSize, neededForOtherTargets);
      Value elementWidth = i64Constant(info.elementWidth);
      Value maxElements = arith::DivUIOp::create(builder, targetLocation,
                                                 available, elementWidth);
      Value wideMax = arith::ExtUIOp::create(builder, targetLocation, indexType,
                                             maxElements);
      if (failed(requireRuntime(
              compare(arith::CmpIPredicate::ule, count, wideMax),
              "streaming with range consumes more bits than the source")))
        return failure();

      auto checkBounds = [&] {
        int64_t minIndex =
            std::min(fixedArray.getLeft(), fixedArray.getRight());
        int64_t maxIndex =
            std::max(fixedArray.getLeft(), fixedArray.getRight());
        Value lowerInBounds =
            compare(arith::CmpIPredicate::sge, lower, makeIndex(minIndex));
        Value upperInBounds =
            compare(arith::CmpIPredicate::sle, upper, makeIndex(maxIndex));
        Value inBounds = arith::AndIOp::create(builder, targetLocation,
                                               lowerInBounds, upperInBounds);
        return requireRuntime(
            inBounds, "streaming with fixed array range is out of bounds");
      };
      sim::EntryKind kind = function.getEntryKind();
      bool dependsOnReads = continuousStore ||
                            kind == sim::EntryKind::AlwaysComb ||
                            kind == sim::EntryKind::AlwaysLatch;
      if (continuousProjection ||
          (dependsOnReads && destination.getIsFixedSize())) {
        // The select is already an lvalue. Rebuilding its parent would
        // schedule stale writes to the unselected elements (LRM 18911-18912),
        // and a net has no storage to read them back from.
        auto type = getNormalizedSemanticType(info.withRange);
        if (failed(type) || failed(checkBounds()))
          return failure();
        auto value =
            readBitStreamTarget(reordered, cursor, *type, targetLocation);
        if (failed(value) ||
            failed(writeTarget(info.withRange, *value, targetLocation)))
          return failure();
        continue;
      }
      FailureOr<CapturedLValue> target =
          captureLValue(info.node, targetLocation);
      if (failed(target))
        return failure();
      Value original;
      if (!nonblocking) {
        FailureOr<Value> loaded =
            trial ? lowerExpression(info.node)
                  : loadCapturedLValue(*target, targetLocation);
        if (failed(loaded))
          return failure();
        original = *loaded;
      }
      Value ascends = compare(arith::CmpIPredicate::sle, left, right);
      Value narrowCount = arith::TruncIOp::create(builder, targetLocation,
                                                  builder.getI64Type(), count);
      if (!reordered) {
        Value selectedBits = arith::MulIOp::create(builder, targetLocation,
                                                   narrowCount, elementWidth);
        Value consumed = arith::AddIOp::create(
            builder, targetLocation, neededForOtherTargets, selectedBits);
        if (failed(reorderPrefix(consumed)))
          return failure();
      }
      Value rangeValues;
      if (nonblocking) {
        auto type =
            sim::DynamicArrayType::get(function.getContext(), info.elementType);
        FailureOr<ContainerElementDescriptor> descriptor =
            describeContainerElement(info.elementType, targetLocation);
        if (failed(descriptor))
          return failure();
        rangeValues = sim::SimContainerCreateOp::create(
            builder, targetLocation, type, narrowCount, descriptor->typeID,
            descriptor->kind, descriptor->flags, descriptor->valueSize,
            descriptor->alignment, descriptor->bitWidth,
            builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
            builder.getDenseI32ArrayAttr(descriptor->traceKinds),
            sim::ContainerKind::DynamicArray, 0);
      }
      Block *header = addBlock();
      header->addArgument(builder.getI64Type(), targetLocation);
      if (!nonblocking)
        header->addArgument(fixedArray, targetLocation);
      Block *body = addBlock();
      Block *exit = addBlock();
      SmallVector<Value> initial{zero};
      if (original)
        initial.push_back(original);
      cf::BranchOp::create(builder, targetLocation, header, initial);
      setCurrent(header);
      Value ordinal = header->getArgument(0);
      Value more = compare(arith::CmpIPredicate::ult, ordinal, narrowCount);
      cf::CondBranchOp::create(builder, targetLocation, more, body, exit);
      setCurrent(body);
      Value start =
          arith::AddIOp::create(builder, targetLocation, cursor,
                                arith::MulIOp::create(builder, targetLocation,
                                                      ordinal, elementWidth));
      FailureOr<Value> element = readBitStreamTarget(
          reordered, start, info.elementType, targetLocation);
      if (failed(element))
        return failure();
      Value updatedArray;
      if (nonblocking) {
        sim::SimContainerWriteOp::create(builder, targetLocation, rangeValues,
                                         ordinal, *element);
      } else {
        Value offset =
            arith::ExtUIOp::create(builder, targetLocation, indexType, ordinal);
        Value ascendingIndex =
            arith::AddIOp::create(builder, targetLocation, left, offset);
        Value descendingIndex =
            arith::SubIOp::create(builder, targetLocation, left, offset);
        Value index = arith::SelectOp::create(builder, targetLocation, ascends,
                                              ascendingIndex, descendingIndex);
        // Array insertion preserves the array at invalid indices
        // (7.4.5, LRM lines 9652–9656).
        updatedArray = sim::SimArrayDynInsertOp::create(
            builder, targetLocation, fixedArray, header->getArgument(1),
            *element, index);
      }
      Value next = arith::AddIOp::create(builder, targetLocation, ordinal, one);
      SmallVector<Value> nextArguments{next};
      if (updatedArray)
        nextArguments.push_back(updatedArray);
      cf::BranchOp::create(builder, targetLocation, header, nextArguments);
      setCurrent(exit);
      // Storing the whole array back would clear the X and Z bits that a union
      // keeps in the elements left out (11.4.14.4, 7.3).
      bool byElement = isFourStateUnionPart(info.node);
      if (eventControlledNBA) {
        deferTarget(
            std::move(*target), ValueRange{rangeValues, left, ascends},
            [targetLocation](UnitLowering &lowering, CapturedLValue &captured,
                             ValueRange values) {
              return lowering.emitStreamingRangeNBA(captured, values[0],
                                                    values[1], values[2], {},
                                                    targetLocation);
            });
      } else if (nonblocking) {
        if (failed(emitStreamingRangeNBA(*target, rangeValues, left, ascends,
                                         nbaDelay, targetLocation)))
          return failure();
      } else if (trial) {
        Value updated = header->getArgument(1);
        trialValues[targetIndex] = updated;
        publishTrial.emplace_back(
            [&, target = std::move(*target), updated, narrowCount, left,
             ascends, byElement, targetLocation]() mutable {
              if (byElement)
                return writeStreamingRange(target, updated, narrowCount, left,
                                           ascends, targetLocation);
              return writeCapturedLValue(target, updated, false, false,
                                         targetLocation);
            });
      } else if (failed(
                     byElement
                         ? writeStreamingRange(*target, header->getArgument(1),
                                               narrowCount, left, ascends,
                                               targetLocation)
                         : writeCapturedLValue(*target, header->getArgument(1),
                                               false, false, targetLocation))) {
        return failure();
      }
      if (failed(checkBounds()))
        return failure();
      cursor = arith::AddIOp::create(
          builder, targetLocation, cursor,
          arith::MulIOp::create(builder, targetLocation, narrowCount,
                                elementWidth));
      continue;
    }

    Value count = zero;
    Value rangeFirst = zero;
    Value rangeAscends;
    Value resizeSize;
    semantic::SVRangeSelectionKind rangeKind =
        semantic::SVRangeSelectionKind::IndexedUp;
    if (info.withRange) {
      SmallVector<Operation *> rangeChildren = getChildren(info.withRange);
      bool elementRange =
          isa<semantic::SVElementSelectExpressionOp>(info.withRange);
      auto range =
          dyn_cast<semantic::SVRangeSelectExpressionOp>(info.withRange);
      if ((!elementRange && !range) ||
          rangeChildren.size() != (elementRange ? 2u : 3u))
        return emitError(getSemanticLocation(info.withRange))
                   << "malformed streaming with range",
               failure();
      auto lowerRangeIndex = [&](Operation *index) -> FailureOr<Value> {
        FailureOr<Value> value = lowerExpression(index);
        if (failed(value))
          return failure();
        FailureOr<Value> scalar =
            toPackedScalar(*value, getSemanticLocation(index));
        if (failed(scalar))
          return failure();
        return convert(*scalar, builder.getI64Type(), isSignedNode(index),
                       getSemanticLocation(index));
      };
      FailureOr<Value> first = lowerRangeIndex(rangeChildren[1]);
      if (failed(first))
        return failure();
      rangeFirst = *first;
      Value firstNonnegative = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sge, rangeFirst, zero);
      if (failed(requireRuntime(
              firstNonnegative,
              "streaming with range has a negative first index")))
        return failure();
      if (elementRange) {
        count = one;
        resizeSize = arith::AddIOp::create(builder, location, rangeFirst, one);
      } else {
        rangeKind = range.getSelectionKind();
        FailureOr<Value> second = lowerRangeIndex(rangeChildren[2]);
        if (failed(second))
          return failure();
        if (rangeKind == semantic::SVRangeSelectionKind::Simple) {
          Value secondNonnegative = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::sge, *second, zero);
          if (failed(requireRuntime(
                  secondNonnegative,
                  "streaming with range has a negative second index")))
            return failure();
          rangeAscends = arith::CmpIOp::create(builder, location,
                                               arith::CmpIPredicate::slt,
                                               rangeFirst, *second);
          Value high = arith::SelectOp::create(builder, location, rangeAscends,
                                               *second, rangeFirst);
          Value low = arith::SelectOp::create(builder, location, rangeAscends,
                                              rangeFirst, *second);
          count = arith::AddIOp::create(
              builder, location,
              arith::SubIOp::create(builder, location, high, low), one);
          resizeSize = arith::AddIOp::create(builder, location, high, one);
        } else {
          count = *second;
          Value positive = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::sgt, count, zero);
          if (failed(requireRuntime(
                  positive,
                  "streaming with indexed range has a nonpositive width")))
            return failure();
          if (rangeKind == semantic::SVRangeSelectionKind::IndexedUp) {
            resizeSize =
                arith::AddIOp::create(builder, location, rangeFirst, count);
          } else {
            Value fits = arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::uge,
                arith::AddIOp::create(builder, location, rangeFirst, one),
                count);
            if (failed(requireRuntime(
                    fits,
                    "streaming with indexed-down range is out of bounds")))
              return failure();
            resizeSize =
                arith::AddIOp::create(builder, location, rangeFirst, one);
          }
        }
      }

      Value reserved = arith::AddIOp::create(builder, location, cursor,
                                             i64Constant(subsequentFixed));
      Value remaining =
          arith::SubIOp::create(builder, location, sourceSize, reserved);
      Value elementWidth = i64Constant(info.elementWidth);
      Value capacity =
          arith::DivUIOp::create(builder, location, remaining, elementWidth);
      Value available = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, count, capacity);
      if (failed(requireRuntime(
              available,
              "streaming with range consumes more bits than the source")))
        return failure();
      if (trial && variableTargets == 0) {
        Value claimed = arith::MulIOp::create(builder, location, count,
                                              elementWidth);
        Value exact = arith::CmpIOp::create(builder, location,
                                            arith::CmpIPredicate::eq, claimed,
                                            remaining);
        if (failed(requireRuntime(
                exact, "streaming assignment source has too few bits")))
          return failure();
      }
      if (!reordered) {
        Value selectedBits =
            arith::MulIOp::create(builder, location, count, elementWidth);
        Value consumed =
            arith::AddIOp::create(builder, location, reserved, selectedBits);
        if (failed(reorderPrefix(consumed)))
          return failure();
      }
    } else if (!usedGreedy) {
      Value remaining = arith::SubIOp::create(
          builder, location,
          arith::SubIOp::create(builder, location, sourceSize, cursor),
          i64Constant(subsequentFixed));
      Value elementWidth = i64Constant(info.elementWidth);
      Value residue =
          arith::RemUIOp::create(builder, location, remaining, elementWidth);
      Value divisible = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, residue, zero);
      if (failed(requireRuntime(
              divisible,
              "streaming assignment dynamic target has a partial element")))
        return failure();
      count =
          arith::DivUIOp::create(builder, location, remaining, elementWidth);
      usedGreedy = true;
    }

    Value previous;
    Value previousSize;
    if (info.withRange) {
      FailureOr<Value> current = lowerExpression(info.node);
      if (failed(current))
        return failure();
      previous = *current;
      previousSize = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), previous);
    }
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(info.elementType, location);
    if (failed(descriptor))
      return failure();
    sim::ContainerKind kind = isa<sim::DynamicArrayType>(info.type)
                                  ? sim::ContainerKind::DynamicArray
                                  : sim::ContainerKind::Queue;
    uint64_t bound = 0;
    if (auto queue = dyn_cast<sim::QueueType>(info.type))
      bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
    Value containerSize = count;
    if (info.withRange) {
      Value needsGrowth =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                previousSize, resizeSize);
      containerSize = arith::SelectOp::create(builder, location, needsGrowth,
                                              resizeSize, previousSize);
    }
    Value allocationSize =
        kind == sim::ContainerKind::DynamicArray ? containerSize : zero;
    Value container = sim::SimContainerCreateOp::create(
        builder, location, info.type, allocationSize, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds), kind, bound);

    if (info.withRange && kind == sim::ContainerKind::Queue) {
      Value defaultElement =
          createDefaultValue(builder, location, info.elementType);
      if (!defaultElement)
        return emitError(location)
                   << "cannot initialize a streaming with queue target",
               failure();
      Block *initializeHeader = addBlock();
      initializeHeader->addArgument(builder.getI64Type(), location);
      Block *initializeBody = addBlock();
      Block *initializeExit = addBlock();
      cf::BranchOp::create(builder, location, initializeHeader,
                           ValueRange{zero});
      setCurrent(initializeHeader);
      Value initializeIndex = initializeHeader->getArgument(0);
      Value initializeMore =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                initializeIndex, containerSize);
      cf::CondBranchOp::create(builder, location, initializeMore,
                               initializeBody, ValueRange{}, initializeExit,
                               ValueRange{});
      setCurrent(initializeBody);
      sim::SimContainerWriteOp::create(builder, location, container,
                                       initializeIndex, defaultElement);
      Value initializeNext =
          arith::AddIOp::create(builder, location, initializeIndex, one);
      cf::BranchOp::create(builder, location, initializeHeader,
                           ValueRange{initializeNext});
      setCurrent(initializeExit);
    }

    if (info.withRange) {
      Block *copyHeader = addBlock();
      copyHeader->addArgument(builder.getI64Type(), location);
      Block *copyBody = addBlock();
      Block *copyExit = addBlock();
      cf::BranchOp::create(builder, location, copyHeader, ValueRange{zero});
      setCurrent(copyHeader);
      Value copyIndex = copyHeader->getArgument(0);
      Value copyMore =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                copyIndex, previousSize);
      cf::CondBranchOp::create(builder, location, copyMore, copyBody,
                               ValueRange{}, copyExit, ValueRange{});
      setCurrent(copyBody);
      Value oldElement = sim::SimContainerReadOp::create(
          builder, location, info.elementType, previous, copyIndex);
      sim::SimContainerWriteOp::create(builder, location, container, copyIndex,
                                       oldElement);
      Value copyNext = arith::AddIOp::create(builder, location, copyIndex, one);
      cf::BranchOp::create(builder, location, copyHeader, ValueRange{copyNext});
      setCurrent(copyExit);
    }

    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header, ValueRange{zero});
    setCurrent(header);
    Value elementIndex = header->getArgument(0);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, elementIndex, count);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{});
    setCurrent(body);
    Value elementStart = arith::AddIOp::create(
        builder, location, cursor,
        arith::MulIOp::create(builder, location, elementIndex,
                              i64Constant(info.elementWidth)));
    FailureOr<Value> element =
        readBitStreamValue(reordered, elementStart, info.elementType,
                           getSemanticLocation(info.node));
    if (failed(element))
      return failure();
    Value destinationIndex = elementIndex;
    if (info.withRange) {
      Value above =
          arith::AddIOp::create(builder, location, rangeFirst, elementIndex);
      Value below =
          arith::SubIOp::create(builder, location, rangeFirst, elementIndex);
      switch (rangeKind) {
      case semantic::SVRangeSelectionKind::Simple:
        destinationIndex = arith::SelectOp::create(builder, location,
                                                   rangeAscends, above, below);
        break;
      case semantic::SVRangeSelectionKind::IndexedUp:
        destinationIndex = above;
        break;
      case semantic::SVRangeSelectionKind::IndexedDown:
        destinationIndex = below;
        break;
      }
    }
    sim::SimContainerWriteOp::create(builder, location, container,
                                     destinationIndex, *element);
    Value next = arith::AddIOp::create(builder, location, elementIndex, one);
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    setCurrent(exit);
    if (failed(publish(targetIndex, container, getSemanticLocation(info.node))))
      return failure();
    cursor =
        arith::AddIOp::create(builder, location, cursor,
                              arith::MulIOp::create(builder, location, count,
                                                    i64Constant(info.elementWidth)));
  }
  if (trial) {
    Block *selected = addBlock();
    Block *exhausted = addBlock();
    Value exact = arith::CmpIOp::create(builder, location,
                                        arith::CmpIPredicate::eq, cursor,
                                        sourceSize);
    cf::CondBranchOp::create(builder, location, exact, selected, ValueRange{},
                             tryNextPrefix, ValueRange{});
    setCurrent(tryNextPrefix);
    Value step = i64Constant(prefixStep);
    Value unused = arith::SubIOp::create(builder, location, originalSourceSize,
                                         sourceSize);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::uge, unused, step);
    Value nextWidth = arith::AddIOp::create(builder, location, sourceSize, step);
    cf::CondBranchOp::create(builder, location, more, trial,
                             ValueRange{nextWidth}, exhausted, ValueRange{});
    setCurrent(exhausted);
    if (failed(emitRuntimeFatal(
            location, "streaming assignment source has too few bits")))
      return failure();
    setCurrent(selected);
    for (auto &write : publishTrial)
      if (failed(write()))
        return failure();
  }
  return finishUnpack();
}

LogicalResult UnitLowering::writeStreamingRange(const CapturedLValue &target,
                                                Value updated, Value count,
                                                Value first, Value ascends,
                                                Location location) {
  Type indexType = first.getType();
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value one = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(1));
  Block *header = addBlock();
  header->addArgument(builder.getI64Type(), location);
  Block *body = addBlock();
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, header, ValueRange{zero});
  setCurrent(header);
  Value ordinal = header->getArgument(0);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, ordinal, count);
  cf::CondBranchOp::create(builder, location, more, body, exit);
  setCurrent(body);
  Value offset = arith::ExtUIOp::create(builder, location, indexType, ordinal);
  Value above = arith::AddIOp::create(builder, location, first, offset);
  Value below = arith::SubIOp::create(builder, location, first, offset);
  Value index =
      arith::SelectOp::create(builder, location, ascends, above, below);
  CapturedLValue element;
  element.kind = CapturedLValue::Kind::AggregateDynamicElement;
  element.semanticNode = target.semanticNode;
  element.type = cast<sim::UnpackedArrayType>(target.type).getElementType();
  element.index = index;
  element.children.push_back(target);
  Value value = sim::SimArrayDynExtractOp::create(builder, location,
                                                  element.type, updated, index);
  if (failed(writeCapturedLValue(element, value, false, false, location)))
    return failure();
  Value next = arith::AddIOp::create(builder, location, ordinal, one);
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  setCurrent(exit);
  return success();
}

LogicalResult UnitLowering::emitStreamingRangeNBA(const CapturedLValue &target,
                                                  Value values, Value first,
                                                  Value ascends, Value delay,
                                                  Location location) {
  // Name the array by its storage: each element must update only itself.
  if (!isClassBackedSelection(target) &&
      target.kind != CapturedLValue::Kind::Reference)
    if (Value part = nonblockingPartReference(target, location)) {
      CapturedLValue storage;
      storage.semanticNode = target.semanticNode;
      storage.type = target.type;
      storage.reference = part;
      return emitStreamingRangeNBA(storage, values, first, ascends, delay,
                                   location);
    }
  auto array = cast<sim::UnpackedArrayType>(target.type);
  auto indexType = cast<IntegerType>(first.getType());
  auto constantIndex = [&](int64_t index) -> Value {
    return arith::ConstantOp::create(
        builder, location, indexType,
        builder.getIntegerAttr(indexType,
                               APInt(indexType.getWidth(), index, true)));
  };
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value one = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(1));
  Value count = sim::SimContainerSizeOp::create(builder, location,
                                                builder.getI64Type(), values);
  Value lower = constantIndex(std::min(array.getLeft(), array.getRight()));
  Value upper = constantIndex(std::max(array.getLeft(), array.getRight()));
  Block *header = addBlock();
  header->addArgument(builder.getI64Type(), location);
  Block *body = addBlock();
  Block *write = addBlock();
  Block *step = addBlock();
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, header, ValueRange{zero});
  setCurrent(header);
  Value ordinal = header->getArgument(0);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, ordinal, count);
  cf::CondBranchOp::create(builder, location, more, body, exit);
  setCurrent(body);
  Value offset = arith::ExtUIOp::create(builder, location, indexType, ordinal);
  Value ascendingIndex =
      arith::AddIOp::create(builder, location, first, offset);
  Value descendingIndex =
      arith::SubIOp::create(builder, location, first, offset);
  Value index = arith::SelectOp::create(builder, location, ascends,
                                        ascendingIndex, descendingIndex);
  Value aboveMin = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sge, index, lower);
  Value belowMax = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sle, index, upper);
  Value inBounds = arith::AndIOp::create(builder, location, aboveMin, belowMax);
  cf::CondBranchOp::create(builder, location, inBounds, write, step);
  setCurrent(write);
  CapturedLValue element;
  element.kind = CapturedLValue::Kind::AggregateDynamicElement;
  element.semanticNode = target.semanticNode;
  element.type = array.getElementType();
  element.index = index;
  element.children.push_back(target);
  Value value = sim::SimContainerReadOp::create(builder, location, element.type,
                                                values, ordinal);
  if (isClassBackedSelection(element)) {
    if (failed(enqueueClassBackedSelectionNBA(element, value, location, delay)))
      return failure();
  } else if (failed(writeCapturedLValue(element, value, false, true, location,
                                        delay))) {
    return failure();
  }
  cf::BranchOp::create(builder, location, step);
  setCurrent(step);
  Value next = arith::AddIOp::create(builder, location, ordinal, one);
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  setCurrent(exit);
  return success();
}

LogicalResult UnitLowering::emitDeferredNBAEvent(
    semantic::SVAssignmentExpressionOp assignment, Operation *control,
    CapturedLValue target, Value value, Location location) {
  SmallVector<Value> targetValues;
  appendCapturedValues(target, targetValues);
  SmallVector<DeferredPayload> payload;
  for (Value captured : targetValues)
    payload.push_back({captured, sim::CaptureKind::Formal,
                       /*retainReference=*/true});
  payload.push_back({value, sim::CaptureKind::Value,
                     /*retainReference=*/false});
  return emitDeferredEventAction(
      assignment, control, payload, location,
      [&](UnitLowering &lowering, ValueRange arguments) -> LogicalResult {
        CapturedLValue captured = target;
        unsigned next = 0;
        if (failed(lowering.replaceCapturedValues(
                captured, arguments.drop_back(), next)) ||
            next != targetValues.size())
          return failure();
        return lowering.writeCapturedLValue(captured, arguments.back(), false,
                                            true, location);
      });
}

LogicalResult UnitLowering::emitDeferredEventAction(
    Operation *owner, Operation *control, ArrayRef<DeferredPayload> payload,
    Location location,
    function_ref<LogicalResult(UnitLowering &, ValueRange)> action) {
  return emitDetachedAction(owner, control, Value{}, payload, location, action,
                            /*process=*/nullptr);
}

FailureOr<Value> UnitLowering::emitDelayedAction(
    Operation *owner, Value delay, Operation *source,
    ArrayRef<DeferredPayload> payload, Location location,
    function_ref<LogicalResult(UnitLowering &, ValueRange)> action) {
  Value process;
  if (failed(emitDetachedAction(owner, source, delay, payload, location, action,
                                &process)))
    return failure();
  return process;
}

LogicalResult UnitLowering::emitDetachedAction(
    Operation *owner, Operation *control, Value delay,
    ArrayRef<DeferredPayload> payload, Location location,
    function_ref<LogicalResult(UnitLowering &, ValueRange)> action,
    Value *process) {
  auto design = designOp;
  if (!design)
    return function.emitError(
        "deferred event action requires a simulation design");

  SmallVector<Operation *> controlChildren = getChildren(control);
  bool repeated = !delay && isa<semantic::SVRepeatedEventControlOp>(control);
  if (repeated && controlChildren.size() != 2) {
    unsupported(control) << " (repeated-event inventory)";
    return failure();
  }

  // IEEE 1800-2017 10.4.2 evaluates the assignment operands when the
  // statement is encountered. In particular, the repeat count must not be
  // reread by the later scheduler-owned action.
  Value repeatCount;
  if (repeated) {
    FailureOr<Value> lowered = lowerRepeatedEventCount(control);
    if (failed(lowered))
      return failure();
    repeatCount = *lowered;
  }

  MLIRContext *context = function.getContext();
  SmallVector<Type> inputs;
  SmallVector<Value> captures;
  SmallVector<DictionaryAttr> argumentAttrs;
  SmallVector<Attribute> bindings;

  auto appendCapture = [&](Value capture, sim::CaptureKind kind,
                           bool retainReference) -> unsigned {
    unsigned argument = inputs.size();
    inputs.push_back(capture.getType());
    captures.push_back(capture);
    DictionaryAttr metadata;
    if (auto blockArgument = dyn_cast<BlockArgument>(capture);
        blockArgument &&
        blockArgument.getOwner() == &function.getBody().front())
      metadata = function.getArgAttrDict(blockArgument.getArgNumber());
    if (!metadata)
      metadata = captureMetadata(builder, kind);
    if (retainReference && !isStaticallyAllocatedOverrideTarget(capture)) {
      SmallVector<NamedAttribute> entries(metadata.begin(), metadata.end());
      if (!metadata.contains(
              sim::metadata::AutomaticReferenceCapture::getNameStr()))
        entries.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      metadata = builder.getDictionaryAttr(entries);
    }
    argumentAttrs.push_back(metadata);
    return argument;
  };

  Value processContext = function.getBody().front().getArgument(0);
  appendCapture(processContext, sim::CaptureKind::Context,
                /*retainReference=*/false);
  // A two-state member view of four-state packed storage does not show where
  // its bits lie, so the action gets the storage and rebuilds the view: its
  // writes then store known bits there (IEEE 1800-2023 7.2.1).
  struct PayloadArgument {
    unsigned argument = 0;
    SmallVector<Operation *> views;
  };
  SmallVector<PayloadArgument> payloadArguments;
  llvm::DenseMap<Value, unsigned> viewOperands;
  for (const DeferredPayload &entry : payload) {
    PayloadArgument &argument = payloadArguments.emplace_back();
    std::optional<FourStateBits> bits = findFourStateBits(entry.value);
    // So does a view of two-state storage in an untagged union (7.3).
    Value storage =
        bits ? bits->member.getInput() : findFourStateUnionStorage(entry.value);
    if (!storage) {
      argument.argument =
          appendCapture(entry.value, entry.kind, entry.retainReference);
      continue;
    }
    argument.argument =
        appendCapture(storage, entry.kind, entry.retainReference);
    for (Value view = entry.value; view != storage;
         view = view.getDefiningOp()->getOperand(0))
      argument.views.push_back(view.getDefiningOp());
    std::reverse(argument.views.begin(), argument.views.end());
    for (Operation *view : argument.views)
      for (Value index : llvm::drop_begin(view->getOperands()))
        if (!viewOperands.count(index))
          viewOperands[index] = appendCapture(index, sim::CaptureKind::Value,
                                              /*retainReference=*/false);
  }
  std::optional<unsigned> repeatArgument;
  if (repeatCount)
    repeatArgument = appendCapture(repeatCount, sim::CaptureKind::Value,
                                   /*retainReference=*/false);
  unsigned delayArgument = 0;
  if (delay)
    delayArgument = appendCapture(delay, sim::CaptureKind::Value,
                                  /*retainReference=*/false);

  // Preserve only the frozen bindings used by the event expression, or by the
  // action after a delay. Design
  // descriptors and constants need no spawn ABI slot; lexical values and
  // automatic references do.
  Operation *eventTree = repeated ? controlChildren[1] : control;
  OutlineBindings references(function, thisObject);
  llvm::StringSet<> eventPatternBindings;
  eventTree->walk([&](Operation *nested) {
    references.collect(nested);
    if (auto pattern = dyn_cast<semantic::SVVariablePatternOp>(nested))
      eventPatternBindings.insert(pattern.getReferencedPath());
  });

  ArrayAttr parentBindings = sim::get<sim::metadata::Bindings>(function);
  llvm::StringSet<> capturedPaths;
  std::optional<unsigned> outlinedThisArgument;
  if (references.usesThis && thisObject) {
    outlinedThisArgument = appendCapture(thisObject, sim::CaptureKind::Formal,
                                         /*retainReference=*/false);
    for (const auto &entry : references.thisPaths)
      if (capturedPaths.insert(entry.getKey()).second)
        bindings.push_back(sim::ArgumentBindingAttr::get(
            context, builder.getStringAttr(entry.getKey()),
            *outlinedThisArgument, sim::UnitArgumentKind::Direct,
            /*copyOut=*/false, IntegerAttr{}, /*copyIn=*/true));
  }
  auto addPathCapture = [&](StringRef path) {
    if (!capturedPaths.insert(path).second)
      return;
    Value capture = values.lookup(path);
    if (!capture)
      capture = lvalues.lookup(path);
    if (!capture)
      return;
    unsigned argument = appendCapture(capture, sim::CaptureKind::Formal,
                                      /*retainReference=*/true);
    bindings.push_back(sim::ArgumentBindingAttr::get(
        context, builder.getStringAttr(path), argument,
        sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
        /*copyIn=*/true));
  };
  if (parentBindings)
    for (Attribute attribute : parentBindings) {
      StringRef path = sim::getUnitBindingPath(attribute);
      if (path.empty() || !references.paths.contains(path))
        continue;
      if (auto local = dyn_cast<sim::LocalBindingAttr>(attribute);
          local && local.getPatternVariable() &&
          eventPatternBindings.contains(path)) {
        if (capturedPaths.insert(path).second)
          bindings.push_back(attribute);
        continue;
      }
      if (isa<sim::ConstantBindingAttr, sim::DescriptorBindingAttr>(
              attribute)) {
        if (capturedPaths.insert(path).second)
          bindings.push_back(attribute);
        continue;
      }
      addPathCapture(path);
    }
  SmallVector<StringRef> lexicalPaths;
  for (const auto &entry : references.paths)
    if (!capturedPaths.contains(entry.getKey()))
      lexicalPaths.push_back(entry.getKey());
  llvm::sort(lexicalPaths);
  for (StringRef path : lexicalPaths)
    addPathCapture(path);

  auto codeUnitIDAttr = sim::get<sim::metadata::NbaEventCodeUnitId>(owner);
  auto hierarchyAttr = sim::get<sim::metadata::NbaEventHierarchy>(owner);
  if (!codeUnitIDAttr || !codeUnitIDAttr.getValue().isStrictlyPositive() ||
      !hierarchyAttr)
    return emitError(location)
           << "deferred event action has no prepared code-unit identity";
  auto [scopeID, parentHierarchy] = getCodeUnit();
  uint64_t preparedID = codeUnitIDAttr.getValue().getZExtValue();
  std::string hierarchy =
      repeatedUse
          ? (Twine(parentHierarchy) + ".$nba_event." + Twine(preparedID)).str()
          : hierarchyAttr.getValue().str();
  uint64_t codeUnitID = getOutlinedUseID(preparedID, hierarchy);
  hierarchyAttr = builder.getStringAttr(hierarchy);

  std::string symbol =
      (function.getSymName() + ".$nba_event." + Twine(codeUnitID)).str();
  OpBuilder outlineBuilder = getOutlineBuilder();
  auto declaration = sim::SimCodeUnitDeclOp::create(
      outlineBuilder, location, codeUnitID, scopeID, sim::EntryKind::Fork,
      hierarchyAttr, outlineBuilder.getStringAttr("deferred NBA event"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(
          outlineBuilder.getArrayAttr(bindings)),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      ::talos::schedule::named<::talos::schedule::Field::DetachedControls>(
          outlineBuilder.getUnitAttr()),
      ::talos::schedule::named<::talos::schedule::Field::PrimeOnSpawn>(
          outlineBuilder.getUnitAttr()),
      sim::named<sim::metadata::HierarchicalName>(hierarchyAttr),
      sim::named<sim::metadata::NbaEventAction>(outlineBuilder.getUnitAttr()),
  };
  if (outlinedThisArgument)
    attributes.push_back(sim::named<sim::metadata::ThisArgument>(
        outlineBuilder.getI32IntegerAttr(*outlinedThisArgument)));
  const StringRef inheritedAttributes[] = {
      sim::metadata::DelayScale::getNameStr(),
      sim::metadata::DelayQuantum::getNameStr(), "home_region", "domain"};
  for (StringRef name : inheritedAttributes)
    if (Attribute attribute = function->getAttr(name))
      attributes.push_back(outlineBuilder.getNamedAttr(name, attribute));
  auto deferred =
      sim::SimFuncOp::create(outlineBuilder, location, symbol,
                             FunctionType::get(context, inputs, TypeRange{}),
                             sim::EntryKind::Fork, attributes, argumentAttrs);
  inheritProceduralRegion(deferred);
  SymbolTable::setSymbolVisibility(deferred, SymbolTable::Visibility::Private);

  Block &entry = deferred.getBody().front();
  OpBuilder bodyBuilder = OpBuilder::atBlockEnd(&entry);
  IRMapping mapping;
  Operation *clonedControl =
      delay ? nullptr : bodyBuilder.clone(*control, mapping);
  UnitLowering nested(deferred, loweringInputs, designOp, declaration);
  if (repeatArgument) {
    Operation *clonedCount = mapping.lookupOrNull(controlChildren[0]);
    if (!clonedCount) {
      deferred.erase();
      declaration.erase();
      return emitError(location)
             << "deferred repeat count is outside its timing control";
    }
    nested.expressionCaptures[clonedCount] = entry.getArgument(*repeatArgument);
  }
  Block *continuation = nested.addBlock();
  nested.proceduralEventControl = true;
  LogicalResult suspended = success();
  if (delay)
    sim::SimSuspendDelayOp::create(
        nested.builder, location, entry.getArgument(delayArgument),
        schedule::TimingSiteAttr{}, ValueRange{},
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  else
    suspended =
        repeated ? nested.emitRepeatedEventSuspend(clonedControl, continuation)
                 : nested.emitEventSuspend(clonedControl, continuation);
  if (failed(suspended)) {
    deferred.erase();
    declaration.erase();
    return failure();
  }
  nested.setCurrent(continuation);
  SmallVector<Value> actionArguments;
  for (const PayloadArgument &argument : payloadArguments) {
    Value value = entry.getArgument(argument.argument);
    for (Operation *view : argument.views) {
      IRMapping views;
      views.map(view->getOperand(0), value);
      for (Value index : llvm::drop_begin(view->getOperands()))
        views.map(index, entry.getArgument(viewOperands.lookup(index)));
      value = nested.builder.clone(*view, views)->getResult(0);
    }
    actionArguments.push_back(value);
  }
  if (failed(action(nested, actionArguments))) {
    deferred.erase();
    declaration.erase();
    return failure();
  }
  if (nested.current->empty() ||
      !nested.current->back().hasTrait<OpTrait::IsTerminator>())
    sim::SimReturnOp::create(nested.builder, location, ValueRange{});
  if (clonedControl)
    clonedControl->erase();
  nested.outlines.publish(deferred);
  sim::mark<sim::metadata::Lowered>(deferred);

  auto spawn = [&]() {
    Value spawned =
        sim::SimSpawnOp::create(builder, location, deferred.getSymNameAttr(),
                                captures, ArrayAttr{}, ArrayAttr{});
    if (process)
      *process = spawned;
  };
  if (!repeatCount) {
    spawn();
    return success();
  }

  // A nonpositive repeat count completes immediately. Enqueue it here, in
  // source order, instead of launching a child that could run after a later
  // nonblocking assignment from the same process.
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value positive = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::sgt, repeatCount, zero);
  Block *positiveBlock = addBlock();
  Block *immediateBlock = addBlock();
  Block *resume = addBlock();
  cf::CondBranchOp::create(builder, location, positive, positiveBlock,
                           ValueRange{}, immediateBlock, ValueRange{});
  setCurrent(positiveBlock);
  spawn();
  cf::BranchOp::create(builder, location, resume);
  setCurrent(immediateBlock);
  SmallVector<Value> payloadValues;
  for (const DeferredPayload &entry : payload)
    payloadValues.push_back(entry.value);
  if (failed(action(*this, payloadValues)))
    return failure();
  if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
    cf::BranchOp::create(builder, location, resume);
  setCurrent(resume);
  return success();
}

LogicalResult
UnitLowering::scheduleContinuousUpdate(ContinuousProjection &projection,
                                       Location location, bool netDelay) {
  auto &stores = projection.stores;
  if (stores.empty())
    return success();
  if (!function.getCodeUnitIdAttr() || nextInertialDriveComponent > UINT32_MAX)
    return function.emitError("invalid delayed continuous assignment site");

  // Coalesce adjacent slices of the same SSA reference. The runtime
  // groups remaining windows by storage, including distinct references
  // to the same array element and pieces split by a later VPI put.
  struct Slice {
    unsigned index;
    uint64_t low, width;
  };
  llvm::MapVector<Value, SmallVector<Slice>> groups;
  for (auto [i, pair] : llvm::enumerate(stores)) {
    auto part = pair.first.getDefiningOp<sim::SimRefExtractOp>();
    if (part)
      groups[part.getInput()].push_back(
          {unsigned(i), part.getLowBit(),
           *sim::getPackedWidth(pair.second.getType())});
  }
  for (auto &[base, slices] : groups) {
    llvm::sort(slices, [](Slice a, Slice b) { return a.low < b.low; });
    for (ArrayRef<Slice> rest(slices); !rest.empty();) {
      unsigned count = 1;
      auto first = rest.front();
      uint64_t end = first.low + first.width;
      while (count < rest.size() && rest[count].low == end)
        end += rest[count++].width;
      auto run = rest.take_front(count);
      rest = rest.drop_front(count);
      if (count == 1)
        continue;
      SmallVector<Value> parts;
      for (auto slice : llvm::reverse(run)) {
        auto &[target, value] = stores[slice.index];
        auto part = toLogic(value, location);
        if (failed(part))
          return failure();
        parts.push_back(*part);
        target = {};
      }
      uint64_t width = end - first.low;
      Type scalar = sim::getPackedScalarType(getReferenceElementType(base));
      Value view = createReadWindowView(base, scalar, first.low, width);
      Value combined = sim::SimLogicConcatOp::create(
          builder, location, sim::LogicType::get(function.getContext(), width),
          parts);
      auto converted =
          convert(combined, getReferenceElementType(view), false, location);
      if (failed(converted))
        return failure();
      stores[first.index] = {view, *converted};
    }
  }
  SmallVector<Value> targets, outputs;
  SmallVector<bool> rawDrivers;
  for (auto [target, value] : stores) {
    if (!target)
      continue;
    targets.push_back(target);
    outputs.push_back(value);
    rawDrivers.push_back(isa<sim::DriverType>(target.getType()) &&
                         isUserNetDriver(target));
  }
  auto delay = lowerSinglePropagationDelay(netDelay);
  if (failed(delay))
    return failure();
  sim::SimContinuousUpdateOp::create(
      builder, location, *delay, targets, outputs, projection.ignored,
      function.getCodeUnitIdAttr(),
      builder.getI32IntegerAttr(nextInertialDriveComponent++),
      builder.getDenseBoolArrayAttr(rawDrivers),
      builder.getBoolAttr(deferDriverResolution));
  return success();
}

FailureOr<Value> UnitLowering::lowerSinglePropagationDelay(bool netDelay) {
  if (runtimePropagationControl) {
    // Delay operands are sampled once per RHS activation. Neither direct
    // reads nor dependencies of a delay function contribute to the wait.
    llvm::SaveAndRestore<bool> exclude(sensitivityExcluded, true);
    // As for nets, this evaluates a delay function even if the runtime later
    // rejects the pulse.
    auto dynamic = lowerRuntimePropagationDelays(/*limit=*/1, netDelay);
    if (failed(dynamic))
      return failure();
    return dynamic->front();
  }
  auto delays = sim::get<sim::metadata::PropagationDelays>(function);
  if (!delays || delays.size() != 1)
    return function.emitError(
        "continuous variable assignment requires one delay");
  return sim::SimTimeConstantOp::create(
             builder, function.getLoc(),
             sim::TimeType::get(builder.getContext()),
             builder.getI64IntegerAttr(delays[0]))
      .getResult();
}

LogicalResult UnitLowering::emitDelayedContinuousAssignment(
    semantic::SVAssignmentExpressionOp assignment, Value value,
    function_ref<LogicalResult(UnitLowering &, Value)> update) {
  Location location = getSemanticLocation(assignment);
  Type type = value.getType();
  // The source of a dynamic array may change in place afterwards.
  value = cloneSequentialValue(value, location);
  // What this process keeps between two evaluations: the last value of the
  // right-hand side, the process that waits to assign it, and the value that
  // was assigned before.
  Value latest, assigned, pending;
  {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPoint(function.getBody().front().getTerminator());
    Value initial = createDefaultValue(builder, location, type);
    if (!initial)
      return emitError(location) << "a delayed continuous assignment of "
                                 << type << " is not supported";
    auto keep = [&](Value first) -> Value {
      return sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), first.getType()), first);
    };
    latest = keep(initial);
    assigned = keep(initial);
    pending = keep(sim::SimProcessNullOp::create(
        builder, location, sim::ProcessType::get(function.getContext())));
  }
  auto load = [&](Value storage) -> Value {
    return sim::SimRefLoadOp::create(builder, location,
                                     getReferenceElementType(storage), storage);
  };
  auto branch = [&](Value condition, Block *yes, Block *no) {
    cf::CondBranchOp::create(builder, location, condition, yes, ValueRange{},
                             no, ValueRange{});
  };
  auto equals = [&](Value other) {
    llvm::SaveAndRestore change(comparesForChange, true);
    return conditionalEqual(value, other, type, location,
                            /*caseEquality=*/true);
  };
  Block *again = addBlock(), *changed = addBlock(), *finished = addBlock();
  Block *replace = addBlock(), *compare = addBlock(), *schedule = addBlock();
  Block *done = addBlock();

  Value process = load(pending);
  Value none =
      sim::SimProcessNullOp::create(builder, location, process.getType());
  branch(sim::SimProcessEqualOp::create(builder, location, process, none),
         compare, again);

  // b) The same value leaves the scheduled assignment as it is.
  setCurrent(again);
  FailureOr<Value> same = equals(load(latest));
  if (failed(same))
    return failure();
  branch(*same, done, changed);

  setCurrent(changed);
  Value status = sim::SimProcessStatusOp::create(builder, location,
                                                 builder.getI32Type(), process);
  Value zero = arith::ConstantIntOp::create(builder, location, 0, 32);
  branch(arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                               status, zero),
         finished, replace);

  setCurrent(finished);
  sim::SimRefStoreOp::create(builder, location, load(latest), assigned);
  cf::BranchOp::create(builder, location, schedule);

  // Another value takes the place of the scheduled one.
  setCurrent(replace);
  sim::SimProcessControlOp::create(
      builder, location, sim::ProcessControlKind::Kill, process, ValueRange{},
      schedule::ContinuationSiteAttr{}, compare);

  // c) Nothing is scheduled where the target has the value already. A force
  // hides the value that was assigned, and a VPI deposit replaces it.
  setCurrent(compare);
  FailureOr<Value> unchanged = equals(load(assigned));
  if (failed(unchanged))
    return failure();
  Operation *target = getChildren(assignment).front();
  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp,
          semantic::SVElementSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(target)) {
    llvm::SaveAndRestore<bool> exclude(sensitivityExcluded, true);
    FailureOr<Value> visible = lowerExpression(target);
    if (failed(visible))
      return failure();
    FailureOr<Value> shown = equals(*visible);
    if (failed(shown))
      return failure();
    unchanged = arith::AndIOp::create(builder, location, *unchanged, *shown)
                    .getResult();
  }
  Block *keepTarget = addBlock();
  branch(*unchanged, keepTarget, schedule);
  setCurrent(keepTarget);
  sim::SimRefStoreOp::create(builder, location, value, latest);
  cf::BranchOp::create(builder, location, done);

  setCurrent(schedule);
  FailureOr<Value> delay = lowerSinglePropagationDelay(/*netDelay=*/false);
  if (failed(delay))
    return failure();
  FailureOr<Value> child = emitDelayedAction(
      assignment, *delay, target,
      {{value, sim::CaptureKind::Value, /*retainReference=*/false}}, location,
      [&](UnitLowering &lowering, ValueRange arguments) {
        lowering.continuousStore = true;
        return update(lowering, arguments.front());
      });
  if (failed(child))
    return failure();
  sim::SimRefStoreOp::create(builder, location, value, latest);
  sim::SimRefStoreOp::create(builder, location, *child, pending);
  cf::BranchOp::create(builder, location, done);
  setCurrent(done);
  return success();
}

FailureOr<Value>
UnitLowering::lowerAssignment(semantic::SVAssignmentExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  bool timed = op.getHasTimingControl();
  size_t expected = timed ? 3 : 2;
  if (children.size() != expected) {
    unsupported(op) << " (assignment child inventory)";
    return failure();
  }
  Operation *control = timed ? children[0] : nullptr;
  Operation *destination = children[timed ? 1 : 0];
  Operation *source = children[timed ? 2 : 1];
  bool compound = op.getOperatorKind().has_value();
  bool nonblocking =
      op.getAssignmentKind() == semantic::SVAssignmentKind::Nonblocking;
  if (compound && nonblocking) {
    emitError(location)
        << "nonblocking compound assignment is not valid SystemVerilog";
    return failure();
  }

  std::optional<CapturedLValue> captured;
  FailureOr<Value> rhs = failure();
  if (compound) {
    Value oldValue;
    FailureOr<CapturedLValue> destinationCapture =
        captureUpdateTarget(op, destination, oldValue, location);
    if (failed(destinationCapture))
      return failure();
    captured = std::move(*destinationCapture);

    // Slang represents the left operand of a compound assignment's explicit
    // binary subtree with an lvalue-reference placeholder. Resolve it to the
    // value loaded from the already captured destination, so every other
    // binary conversion rule remains shared with ordinary expressions.
    Value previousPlaceholder = lvalueReferencePlaceholder;
    lvalueReferencePlaceholder = oldValue;
    rhs = lowerExpression(source);
    lvalueReferencePlaceholder = previousPlaceholder;
  } else {
    rhs = lowerExpression(source);
  }
  if (failed(rhs))
    return failure();
  // Split targets with a single delay share a sample. A net with distinct
  // rise/fall/turn-off delays keeps the individual driver rules.
  bool variable = false, split = false;
  bool net = false;
  const bool holdsHandle = writesHandleStorage(destination);
  auto inspect = [&](auto &&self, Operation *node) -> void {
    if (auto path = node->getAttrOfType<StringAttr>("referenced_path"))
      if (Value base = values.lookup(path.getValue())) {
        if (auto ref = dyn_cast<sim::RefType>(base.getType())) {
          variable = true;
        } else {
          net = true;
        }
        return;
      }
    auto children = getChildren(node);
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp,
            semantic::SVStreamingConcatenationExpressionOp>(node)) {
      split = true;
      for (auto *child : children)
        self(self, child);
    } else if (!children.empty()) {
      if (isa<semantic::SVRangeSelectExpressionOp>(node)) {
        auto input = queryNormalizedSemanticType(children.front());
        auto result = queryNormalizedSemanticType(node);
        if (succeeded(input) && succeeded(result)) {
          split |= isa<sim::UnpackedArrayType>(*input);
          if (!split && sim::getPackedWidth(*input) &&
              sim::getPackedWidth(*result)) {
            auto window = lowerPackedSelectionAddress(node, *input, *result,
                                                      /*constantOnly=*/true,
                                                      /*clipWrite=*/true);
            split = succeeded(window) && window->constant &&
                    window->selectedWidth != *sim::getPackedWidth(*result);
          }
        }
      }
      self(self, children.front());
    }
  };
  auto delays = sim::get<sim::metadata::PropagationDelays>(function);
  if (op->getParentOp() == function &&
      function.getEntryKind() == sim::EntryKind::Continuous &&
      (runtimePropagationControl ||
       (delays && (delays.size() != 1 || delays[0] != 0))))
    inspect(inspect, destination);
  bool singleDelay = runtimePropagationControl
                         ? getChildren(runtimePropagationControl).size() == 1
                         : delays && delays.size() == 1;
  bool delayed = variable || (split && singleDelay);
  // The runtime schedules bits. Another process assigns anything else.
  auto assignLater = [&](Value result, auto write) -> FailureOr<Value> {
    if (net)
      return emitError(location)
                 << "a delayed continuous assignment to a net together with a "
                    "variable that isn't made of bits is not supported",
             failure();
    if (failed(emitDelayedContinuousAssignment(op, result, write)))
      return failure();
    return result;
  };
  auto schedule = [&](Value result, auto write) -> FailureOr<Value> {
    ContinuousProjection projection;
    {
      llvm::SaveAndRestore collect(continuousProjection, &projection);
      if (failed(write()))
        return failure();
    }
    if (failed(scheduleContinuousUpdate(projection, location,
                                        /*netDelay=*/!variable)))
      return failure();
    return result;
  };
  if (auto streaming = dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
          destination)) {
    if (compound)
      return emitError(location)
                 << "a streaming target requires a simple assignment",
             failure();
    auto write = [&] {
      return lowerStreamingAssignment(streaming, *rhs, op, control,
                                      nonblocking);
    };
    if (delayed && (holdsHandle ||
                    (!streaming.getIsFixedSize() &&
                     llvm::is_contained(streaming.getStreamWithFlags(), 1))))
      return assignLater(*rhs, [&](UnitLowering &lowering, Value value) {
        return lowering.lowerStreamingAssignment(streaming, value, op, nullptr,
                                                 /*nonblocking=*/false);
      });
    return delayed ? schedule(*rhs, write) : write();
  }
  FailureOr<Type> destinationType = getNormalizedSemanticType(destination);
  if (failed(destinationType))
    return failure();
  FailureOr<Value> value = convert(*rhs, *destinationType, isSignedNode(source),
                                   location, isSignedNode(destination));
  if (failed(value))
    return failure();
  Operation *clockingRoot = findClockingOutputRoot(destination);
  auto clockingMember =
      dyn_cast_or_null<semantic::SVMemberAccessExpressionOp>(clockingRoot);
  bool virtualClocking =
      clockingMember && clockingMember->hasAttr("virtual_interface_clocking");
  bool staticClocking =
      clockingRoot && clockingRoot->hasAttr(clockingVariableAttrName);
  if (virtualClocking || staticClocking) {
    semantic::SVCycleDelayControlOp cycle;
    if (timed) {
      cycle = dyn_cast<semantic::SVCycleDelayControlOp>(control);
      if (!cycle) {
        emitError(location)
            << "a clocking output assignment timing control must be a cycle "
               "delay";
        return failure();
      }
    }
    LogicalResult driven =
        virtualClocking
            ? lowerClockingOutputAssignment(clockingMember, destination, *value,
                                            location, cycle)
            : lowerStaticClockingOutputAssignment(clockingRoot, destination,
                                                  *value, location, cycle);
    if (failed(driven))
      return failure();
    return *value;
  }
  if (delayed && holdsHandle)
    return assignLater(*value, [&](UnitLowering &lowering, Value later) {
      return lowering.writeLValue(destination, later, false, false, location);
    });
  if (delayed)
    return schedule(*value, [&] {
      return writeLValue(destination, *value, false, false, location);
    });
  if (!timed) {
    // The variable takes over a value that is built here and that no other
    // part of the statement reads.
    bool built = isa<semantic::SVExpressionStatementOp>(op->getParentOp()) &&
                 holdsOwnSequentialContainers(*value, /*holders=*/0);
    LogicalResult written =
        compound
            ? writeCapturedLValue(*captured, *value, false, false, location)
            : writeLValue(destination, *value, false, nonblocking, location,
                          Value{},
                          built ? StoredValue::New : StoredValue::Borrowed);
    if (failed(written))
      return failure();
    return *value;
  }

  if (compound) {
    SmallVector<Value> continuationOperands;
    appendCapturedValues(*captured, continuationOperands);
    continuationOperands.push_back(*value);
    Block *continuation = addBlock();
    for (Value operand : continuationOperands)
      continuation->addArgument(operand.getType(), location);

    if (isa<semantic::SVDelayControlOp>(control)) {
      FailureOr<Value> delay = lowerDelayValue(control);
      if (failed(delay))
        return failure();
      sim::SimSuspendDelayOp::create(
          builder, location, *delay, schedule::TimingSiteAttr{},
          continuationOperands, schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr{}, continuation);
      setCurrent(continuation);
    } else if (isa<semantic::SVRepeatedEventControlOp>(control)) {
      if (failed(emitRepeatedEventSuspend(control, continuation,
                                          continuationOperands)))
        return failure();
    } else {
      llvm::SaveAndRestore<bool> procedural(proceduralEventControl, true);
      if (failed(emitEventSuspend(control, continuation, continuationOperands)))
        return failure();
      setCurrent(continuation);
    }

    unsigned next = 0;
    if (failed(replaceCapturedValues(*captured, continuation->getArguments(),
                                     next)))
      return failure();
    if (next >= continuation->getNumArguments())
      return failure();
    Value storedValue = continuation->getArgument(next);
    if (next + 1 != continuation->getNumArguments() ||
        failed(writeCapturedLValue(*captured, storedValue, false, false,
                                   location)))
      return failure();
    return storedValue;
  }

  if (isa<semantic::SVDelayControlOp>(control)) {
    FailureOr<Value> delay = lowerDelayValue(control);
    if (failed(delay))
      return failure();
    if (nonblocking) {
      // Both the RHS and destination handle are captured at encounter time.
      if (failed(
              writeLValue(destination, *value, false, true, location, *delay)))
        return failure();
      return *value;
    }

    // A blocking intra-assignment delay captures only the RHS. The destination
    // expression is intentionally resolved after resumption at commit time.
    Block *continuation = addBlock();
    continuation->addArgument((*value).getType(), location);
    sim::SimSuspendDelayOp::create(
        builder, location, *delay, schedule::TimingSiteAttr{},
        ValueRange{*value}, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr{}, continuation);
    setCurrent(continuation);
    Value capturedValue = continuation->getArgument(0);
    if (failed(writeLValue(destination, capturedValue, false, false, location)))
      return failure();
    return capturedValue;
  }

  if (nonblocking) {
    // The helper process that waits for the event control makes the update,
    // but it is this process's assignment: an always_comb or always_latch
    // does not watch what it writes (IEEE 1800-2023 9.2.2.2.1, 9.2.2.3).
    // Each part of a concatenation is written, as writeCapturedLValue records.
    auto recordWritten = [&](auto &&self,
                             const CapturedLValue &target) -> LogicalResult {
      recordImplicitWrite(target.reference, /*nonblocking=*/true);
      // A variable index can select any of the operands.
      if (findOperandIndex(target))
        return self(self, target.children.front());
      if (target.kind == CapturedLValue::Kind::Concatenation ||
          (target.kind == CapturedLValue::Kind::AggregateSlice &&
           target.indices.empty())) {
        for (const CapturedLValue &child : target.children)
          if (failed(self(self, child)))
            return failure();
      } else if (isConcatenationSelection(target)) {
        return self(self, target.children.front());
      }
      return success();
    };
    auto status = withWriteTarget(
        destination, *value, location,
        [&](CapturedLValue &captured, Value rhs) -> LogicalResult {
          if (observeNonblockingWrites && !memberWriteRecorded &&
              failed(recordWritten(recordWritten, captured)))
            return failure();
          return emitDeferredNBAEvent(op, control, std::move(captured), rhs,
                                      location);
        });
    if (failed(status))
      return failure();
    return *value;
  }

  // Event-controlled blocking assignments capture the RHS at encounter time,
  // suspend the caller, and resolve the destination only on commit.
  Block *continuation = addBlock();
  continuation->addArgument((*value).getType(), location);
  if (isa<semantic::SVRepeatedEventControlOp>(control)) {
    if (failed(emitRepeatedEventSuspend(control, continuation,
                                        ValueRange{*value})))
      return failure();
  } else {
    llvm::SaveAndRestore<bool> procedural(proceduralEventControl, true);
    if (failed(emitEventSuspend(control, continuation, ValueRange{*value})))
      return failure();
    setCurrent(continuation);
  }
  Value capturedValue = continuation->getArgument(0);
  if (failed(writeLValue(destination, capturedValue, false, false, location)))
    return failure();
  return capturedValue;
}

LogicalResult
UnitLowering::lowerPortConnection(semantic::SVPortConnectionOp op) {
  Location location = getSemanticLocation(op);
  Operation *internal = getSingleRegionRoot(op.getInternal());
  Operation *actual = getSingleRegionRoot(op.getActual());

  auto loadPath = [&](StringRef path) -> FailureOr<Value> {
    Value handle = values.lookup(path);
    if (!handle) {
      emitError(location) << "port endpoint has no frozen binding: " << path;
      return failure();
    }
    recordSensitivity(handle);
    if (auto reference = dyn_cast<sim::RefType>(handle.getType())) {
      Value value = sim::SimRefLoadOp::create(
          builder, location, reference.getElementType(), handle);
      // A dynamic array changes in place, which the variable does not show.
      if (failed(recordHeldContainersRead(value, location)))
        return failure();
      return value;
    }
    if (auto net = dyn_cast<sim::NetType>(handle.getType()))
      return sim::SimNetReadOp::create(builder, location, net.getElementType(),
                                       handle)
          .getResult();
    return handle;
  };
  auto endpoint = [&](StringRef path, Operation *expression,
                      bool lvalue) -> FailureOr<Value> {
    if (expression)
      return lowerExpression(expression, lvalue);
    if (lvalue) {
      Value value = lvalues.lookup(path);
      if (!value) {
        emitError(location) << "port endpoint has no lvalue binding: " << path;
        return failure();
      }
      return value;
    }
    return loadPath(path);
  };
  auto write = [&](Value destination, Value source,
                   bool sourceSigned) -> LogicalResult {
    if (highZMask)
      return writeHighZDriver(
          [&]() -> FailureOr<CapturedLValue> {
            CapturedLValue captured;
            captured.reference =
                lvalues.lookup(op.getInternalPath().value_or(StringRef{}));
            captured.type = cast<sim::DriverType>(captured.reference.getType())
                                .getElementType();
            return captured;
          },
          source, location);
    Type elementType;
    if (auto reference = dyn_cast<sim::RefType>(destination.getType()))
      elementType = reference.getElementType();
    else if (auto driver = dyn_cast<sim::DriverType>(destination.getType()))
      elementType = driver.getElementType();
    else {
      emitError(location)
          << "port connection sink is not variable storage or a net driver";
      return failure();
    }
    FailureOr<Value> converted =
        convert(source, elementType, sourceSigned, location);
    if (failed(converted))
      return failure();
    // The port has its own copy of a dynamic array. Sharing the array of the
    // actual, which changes in place, would hide the change from the module.
    converted = cloneSequentialValue(*converted, location);
    if (isa<sim::RefType>(destination.getType())) {
      auto store = sim::SimRefStoreOp::create(builder, location, *converted,
                                              destination);
      if (continuousStore)
        sim::mark<sim::metadata::ContinuousStore>(store);
    } else if (drivesDelayedNet(destination)) {
      bool userRaw = isUserNetDriver(destination);
      auto drive = sim::SimDriverDriveDelayedNetOp::create(
          builder, location, destination, *converted,
          builder.getBoolAttr(userRaw));
      if (userRaw)
        sim::mark<sim::metadata::UserNetRawDrive>(drive);
    } else {
      auto drive = sim::SimDriverDriveOp::create(builder, location, destination,
                                                 *converted);
      if (isUserNetDriver(destination)) {
        ::talos::schedule::set<::talos::schedule::Field::DeferNetResolution>(
            drive, builder.getUnitAttr());
        sim::mark<sim::metadata::UserNetRawDrive>(drive);
      }
    }
    return success();
  };

  if (!actual) {
    std::optional<bool> pull = op.getUnconnectedDriveValue();
    if (!pull || op.getDirection() != semantic::SVArgumentDirection::In)
      return success();
    FailureOr<Type> formalType =
        normalizeSemanticType(op.getFormalType(), location, function);
    if (failed(formalType))
      return failure();
    Type scalarType = sim::getPackedScalarType(*formalType);
    std::optional<unsigned> width = sim::getPackedWidth(scalarType);
    if (!scalarType || !width)
      return emitError(location)
                 << "`unconnected_drive requires a packed input port",
             failure();
    APInt bits = *pull ? APInt::getAllOnes(*width) : APInt(*width, 0);
    Value source;
    if (auto integer = dyn_cast<IntegerType>(scalarType))
      source = arith::ConstantOp::create(builder, location, integer,
                                         builder.getIntegerAttr(integer, bits));
    else {
      auto planeType = IntegerType::get(op->getContext(), *width);
      source = sim::SimLogicConstantOp::create(
          builder, location, scalarType,
          builder.getIntegerAttr(planeType, bits),
          builder.getIntegerAttr(planeType, APInt(*width, 0)));
    }
    if (source.getType() != *formalType)
      source = sim::SimPackedUnflattenOp::create(builder, location, *formalType,
                                                 source);
    if (internal)
      return writeLValue(internal, source, false, false, location);
    StringRef internalPath = op.getInternalPath().value_or(StringRef{});
    FailureOr<Value> destination = endpoint(internalPath, nullptr, true);
    if (failed(destination))
      return failure();
    return write(*destination, source, false);
  }

  StringRef internalPath = op.getInternalPath().value_or(StringRef{});
  if (op.getDirection() == semantic::SVArgumentDirection::In) {
    FailureOr<Value> source = lowerExpression(actual);
    if (failed(source))
      return failure();
    bool sourceSigned = actual->getAttrOfType<TypeAttr>("semantic_type") &&
                        isSignedNode(actual);
    // A non-ANSI formal can have an aggregate internal expression such as
    // `{high, low}`. Use the same evaluate-once write plan as assignments so
    // every leaf receives the correct slice of the converted actual.
    if (internal)
      return writeLValue(internal, *source, sourceSigned, false, location);
    FailureOr<Value> destination = endpoint(internalPath, nullptr, true);
    if (failed(destination))
      return failure();
    return write(*destination, *source, sourceSigned);
  }
  if (op.getDirection() != semantic::SVArgumentDirection::Out) {
    emitError(location) << "non-static ref or inout port reached unit lowering";
    return failure();
  }

  auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(actual);
  SmallVector<Operation *> children =
      assignment ? getChildren(assignment) : SmallVector<Operation *>{};
  if (!assignment || children.size() != 2) {
    emitError(location) << "malformed resolved output port expression";
    return failure();
  }
  FailureOr<Value> source = endpoint(internalPath, internal, false);
  if (failed(source))
    return failure();
  Value previousPlaceholder = expressionPlaceholder;
  expressionPlaceholder = *source;
  FailureOr<Value> converted = lowerExpression(children[1]);
  expressionPlaceholder = previousPlaceholder;
  if (failed(converted))
    return failure();
  if (loweringInputs.powerIntent)
    converted =
        upf::UPFPortValueOp::create(builder, location, converted->getType(),
                                    *converted, *function.getCodeUnitId())
            .getResult();
  // IEEE 1800-2017 10.8 and 23.3.3 make this output-port connection an
  // assignment-like continuous assignment. Preserve the ordinary assignment
  // dispatch for a Clause 11.4.14.3 streaming target: its semantic type is
  // intentionally void because the individual stream elements are the
  // lvalues.
  if (auto streaming =
          dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(children[0]))
    return lowerStreamingAssignment(streaming, *converted);
  return writeLValue(children[0], *converted, isSignedNode(children[1]), false,
                     location);
}

} // namespace talos::simlowering
