//===- SimulationVPI.cpp - Simulation VPI classification ----------------===//

#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/ErrorHandling.h"

#include <limits>

namespace talos::sim {
namespace {

VPITypeSemanticsAttr packedArrayElement(VPITypeSemanticsAttr type) {
  while (type && type.getKind() == VPITypeKind::PackedArray) {
    if (type.getChildren().size() != 1)
      return {};
    type = mlir::dyn_cast<VPITypeSemanticsAttr>(type.getChildren()[0]);
  }
  return type;
}

bool equivalentRefType(VPITypeSemanticsAttr left, VPITypeSemanticsAttr right) {
  if (!left || !right || left.getKind() != right.getKind() ||
      left.getIsSigned() != right.getIsSigned() ||
      left.getIsFourState() != right.getIsFourState() ||
      left.getName() != right.getName() ||
      left.getSymbol() != right.getSymbol() ||
      left.getModport() != right.getModport() ||
      left.getRange() != right.getRange() ||
      left.getChildNames() != right.getChildNames() ||
      left.getIsTagged() != right.getIsTagged() ||
      left.getIsSoft() != right.getIsSoft() ||
      left.getBitWidth() != right.getBitWidth() ||
      left.getSelectableWidth() != right.getSelectableWidth() ||
      left.getBitstreamWidth() != right.getBitstreamWidth() ||
      left.getTagBits() != right.getTagBits() ||
      left.getQueueBound() != right.getQueueBound() ||
      left.getWildcardIndex() != right.getWildcardIndex() ||
      left.getChildOrdinals() != right.getChildOrdinals() ||
      left.getChildPackedOffsets() != right.getChildPackedOffsets() ||
      left.getChildRandTypes() != right.getChildRandTypes() ||
      left.getChildren().size() != right.getChildren().size())
    return false;
  for (auto [leftChild, rightChild] :
       llvm::zip_equal(left.getChildren(), right.getChildren()))
    if (!equivalentRefType(mlir::cast<VPITypeSemanticsAttr>(leftChild),
                           mlir::cast<VPITypeSemanticsAttr>(rightChild)))
      return false;
  return true;
}

/// The packed types whose equivalence depends on their bits alone. A packed
/// enumeration is equivalent to itself only.
bool isPackedVectorKind(VPITypeKind kind) {
  switch (kind) {
  case VPITypeKind::Bit:
  case VPITypeKind::Logic:
  case VPITypeKind::Reg:
  case VPITypeKind::Byte:
  case VPITypeKind::ShortInt:
  case VPITypeKind::Int:
  case VPITypeKind::LongInt:
  case VPITypeKind::Integer:
  case VPITypeKind::Time:
  case VPITypeKind::PackedArray:
  case VPITypeKind::PackedStruct:
  case VPITypeKind::PackedUnion:
    return true;
  default:
    return false;
  }
}

} // namespace

bool vpiIteratorHasSharedDeclarationSlots(uint32_t sourceKind,
                                          uint32_t selector,
                                          uint32_t targetKind) {
  using Kind = reflection::VPIObjectKind;
  using Relation = reflection::VPIRelationKind;
  // An operation can read a parameter twice. An ordered wait likewise owns
  // one condition per source position (IEEE 1800-2023 15.5.4, 37.67).
  return (sourceKind == uint32_t(Kind::Operation) &&
          selector == uint32_t(Relation::OperandRel) &&
          targetKind == uint32_t(Kind::Parameter)) ||
         (sourceKind == uint32_t(Kind::OrderedWait) &&
          selector == uint32_t(Relation::ConditionRel) &&
          targetKind == uint32_t(Kind::NamedEvent));
}

bool isVPIVisibleCodeUnit(SimCodeUnitDeclOp codeUnit) {
  // A DPI import declaration is represented by a source-inventory anchor.
  // Its code unit is only the executable ABI thunk and must not become a
  // second VPI function/task with the same hierarchical name.
  return !codeUnit.getInternalAttr() && !dpi::has<dpi::Import>(codeUnit) &&
         isVPIVisibleEntryKind(codeUnit.getCodeUnitKind());
}

std::optional<EntryKind> vpiCallableSourceKind(SimCodeUnitDeclOp codeUnit) {
  if (!codeUnit)
    return std::nullopt;
  if (codeUnit.getCodeUnitKind() == EntryKind::Function &&
      dpi::has<dpi::Import>(codeUnit) && dpi::has<dpi::Task>(codeUnit))
    return EntryKind::Task;
  if (codeUnit.getCodeUnitKind() == EntryKind::Task ||
      codeUnit.getCodeUnitKind() == EntryKind::Function)
    return codeUnit.getCodeUnitKind();
  return std::nullopt;
}

std::optional<uint64_t> getVPIRangeWidth(mlir::DenseI64ArrayAttr range) {
  if (!range || range.size() != 2)
    return std::nullopt;
  llvm::APInt left(65, static_cast<uint64_t>(range[0]), true);
  llvm::APInt right(65, static_cast<uint64_t>(range[1]), true);
  llvm::APInt distance = left.sge(right) ? left - right : right - left;
  if (distance.getActiveBits() > 64 || distance.isAllOnes())
    return std::nullopt;
  return distance.getZExtValue() + 1;
}

std::optional<uint64_t> getVPIPackedWidth(VPITypeSemanticsAttr type) {
  switch (type.getKind()) {
  case VPITypeKind::Enum:
    return getVPIPackedWidth(
        mlir::cast<VPITypeSemanticsAttr>(type.getChildren()[0]));
  case VPITypeKind::PackedArray: {
    std::optional<uint64_t> extent = getVPIRangeWidth(type.getRange());
    std::optional<uint64_t> element = getVPIPackedWidth(
        mlir::cast<VPITypeSemanticsAttr>(type.getChildren()[0]));
    if (!extent || !element || *extent == 0 || *element == 0 ||
        *extent > std::numeric_limits<uint64_t>::max() / *element)
      return std::nullopt;
    return *extent * *element;
  }
  case VPITypeKind::PackedStruct:
  case VPITypeKind::PackedUnion:
    return type.getBitWidth().getValue().getZExtValue();
  default:
    return getVPIRangeWidth(type.getRange());
  }
}

bool areEquivalentVPIRefTypes(VPITypeSemanticsAttr left,
                              VPITypeSemanticsAttr right) {
  // IEEE 1800-2023 6.22.2: packed arrays, structures and unions and built-in
  // integral types with the same number of bits, states and sign.
  if (left && right && isPackedVectorKind(left.getKind()) &&
      isPackedVectorKind(right.getKind()) &&
      left.getIsSigned() == right.getIsSigned() &&
      left.getIsFourState() == right.getIsFourState()) {
    std::optional<uint64_t> width = getVPIPackedWidth(left);
    return width && width == getVPIPackedWidth(right);
  }
  return equivalentRefType(left, right);
}

VPITypeSemanticsAttr stripVPITypedefAliases(VPITypeSemanticsAttr type) {
  if (!type)
    return {};
  llvm::SmallVector<mlir::Attribute> children;
  bool changed = bool(type.getTypedefAliases());
  for (mlir::Attribute child : type.getChildren()) {
    auto canonical =
        stripVPITypedefAliases(mlir::cast<VPITypeSemanticsAttr>(child));
    changed |= canonical != child;
    children.push_back(canonical);
  }
  if (!changed)
    return type;
  return VPITypeSemanticsAttr::get(
      type.getContext(), type.getKind(), type.getIsSigned(),
      type.getIsFourState(), type.getName(), type.getSymbol(),
      type.getModport(), type.getRange(),
      mlir::ArrayAttr::get(type.getContext(), children), type.getChildNames(),
      type.getIsTagged(), type.getIsSoft(), type.getBitWidth(),
      type.getSelectableWidth(), type.getBitstreamWidth(), type.getTagBits(),
      type.getQueueBound(), type.getWildcardIndex(), type.getChildOrdinals(),
      type.getChildPackedOffsets(), type.getChildRandTypes(), mlir::ArrayAttr{},
      type.getProjected());
}

uint32_t vpiKindForCodeUnit(SimCodeUnitDeclOp codeUnit) {
  if (!isVPIVisibleCodeUnit(codeUnit))
    return 0;
  using VPIKind = reflection::VPIObjectKind;
  switch (codeUnit.getCodeUnitKind()) {
  case EntryKind::Initial:
    return static_cast<uint16_t>(VPIKind::Initial);
  case EntryKind::Final:
    return static_cast<uint16_t>(VPIKind::Final);
  case EntryKind::Always:
  case EntryKind::AlwaysComb:
  case EntryKind::AlwaysFF:
  case EntryKind::AlwaysLatch:
    return static_cast<uint16_t>(VPIKind::Always);
  case EntryKind::Function:
    return static_cast<uint16_t>(VPIKind::Function);
  case EntryKind::Task:
    return static_cast<uint16_t>(VPIKind::Task);
  default:
    return 0;
  }
}

uint32_t vpiKindForScope(SimScopeDeclOp scope) {
  return scope.getVpiKind().value_or(
      scope.getInterfaceType()
          ? static_cast<uint16_t>(reflection::VPIObjectKind::Interface)
          : (scope.getId() == 0
                 ? 0
                 : static_cast<uint16_t>(reflection::VPIObjectKind::Module)));
}

std::optional<uint64_t> vpiSourceInventoryID(mlir::Operation *op) {
  if (auto anchor = mlir::dyn_cast<SimVPIObjectAnchorOp>(op))
    return anchor.getInventoryId();
  if (auto member = mlir::dyn_cast<SimVPIClassMemberDeclOp>(op))
    return member.getId();
  if (auto clause = mlir::dyn_cast<SimVPIClassExtendsDeclOp>(op))
    return clause.getId();
  if (auto assignment = mlir::dyn_cast<SimVPIClassParameterAssignDeclOp>(op))
    return assignment.getId();
  return std::nullopt;
}

uint64_t nextVPISourceInventoryID(SimDesignOp design) {
  uint64_t next = 0;
  for (mlir::Operation &op : design.getBody().front())
    if (std::optional<uint64_t> id = vpiSourceInventoryID(&op))
      next = std::max(next, *id + 1);
  return next;
}

uint32_t vpiKindForClassMember(VPITypeSemanticsAttr type) {
  VPITypeSemanticsAttr element = type;
  bool array = false;
  while (element && element.getKind() == VPITypeKind::UnpackedArray) {
    array = true;
    if (element.getChildren().size() != 1)
      break;
    element = mlir::dyn_cast<VPITypeSemanticsAttr>(element.getChildren()[0]);
  }
  if (array && element && element.getKind() == VPITypeKind::Event)
    return static_cast<uint32_t>(reflection::VPIObjectKind::NamedEventArray);
  return vpiKindForStorage(type);
}

bool isVPIAssertionLocal(SimVPIObjectAnchorOp anchor) {
  return anchor && !anchor.getBackingAttr() &&
         reflection::vpiObjectSetContains(
             reflection::VPIObjectSetID::DataVariableObjects,
             anchor.getVpiKind());
}

VPITypeSemanticsAttr getVPIVarSelectElement(VPITypeSemanticsAttr array,
                                            size_t indices) {
  bool sequence = array && indices == 1 &&
                  (array.getKind() == VPITypeKind::DynamicArray ||
                   array.getKind() == VPITypeKind::Queue);
  for (; array && indices; --indices) {
    if ((!sequence && array.getKind() != VPITypeKind::UnpackedArray) ||
        array.getChildren().size() != 1)
      return {};
    array = cast<VPITypeSemanticsAttr>(array.getChildren()[0]);
  }
  return array;
}

uint32_t vpiKindForStorage(VPITypeSemanticsAttr type) {
  using Kind = VPITypeKind;
  using VPIKind = reflection::VPIObjectKind;
  if (!type)
    return static_cast<uint16_t>(VPIKind::Reg);
  switch (type.getKind()) {
  case Kind::Unknown:
    return static_cast<uint16_t>(VPIKind::Reg);
  case Kind::GenericIntegral:
    return static_cast<uint16_t>(type.getIsFourState() ? VPIKind::LogicVar
                                                       : VPIKind::BitVar);
  case Kind::Bit:
    return static_cast<uint16_t>(VPIKind::BitVar);
  case Kind::Logic:
    return static_cast<uint16_t>(VPIKind::LogicVar);
  case Kind::Reg:
    return static_cast<uint16_t>(VPIKind::Reg);
  case Kind::Byte:
    return static_cast<uint16_t>(VPIKind::ByteVar);
  case Kind::ShortInt:
    return static_cast<uint16_t>(VPIKind::ShortIntVar);
  case Kind::Int:
    return static_cast<uint16_t>(VPIKind::IntVar);
  case Kind::LongInt:
    return static_cast<uint16_t>(VPIKind::LongIntVar);
  case Kind::Integer:
    return static_cast<uint16_t>(VPIKind::IntegerVar);
  case Kind::Enum:
    return static_cast<uint16_t>(VPIKind::EnumVar);
  case Kind::Time:
    return static_cast<uint16_t>(VPIKind::TimeVar);
  case Kind::ShortReal:
    return static_cast<uint16_t>(VPIKind::ShortRealVar);
  case Kind::Real:
  case Kind::Realtime:
    return static_cast<uint16_t>(VPIKind::RealVar);
  case Kind::String:
    return static_cast<uint16_t>(VPIKind::StringVar);
  case Kind::Chandle:
    return static_cast<uint16_t>(VPIKind::ChandleVar);
  case Kind::PackedArray: {
    VPITypeSemanticsAttr element = packedArrayElement(type);
    if (!element)
      return static_cast<uint16_t>(VPIKind::Reg);
    switch (element.getKind()) {
    case Kind::Enum:
    case Kind::PackedStruct:
    case Kind::PackedUnion:
      return static_cast<uint16_t>(VPIKind::PackedArrayVar);
    default:
      return vpiKindForStorage(element);
    }
  }
  case Kind::UnpackedArray:
  case Kind::DynamicArray:
  case Kind::Queue:
  case Kind::AssocArray:
  case Kind::PackedOpenArray:
  case Kind::UnpackedOpenArray:
    return static_cast<uint16_t>(VPIKind::ArrayVar);
  case Kind::PackedStruct:
  case Kind::UnpackedStruct:
    return static_cast<uint16_t>(VPIKind::StructVar);
  case Kind::PackedUnion:
  case Kind::UnpackedUnion:
    return static_cast<uint16_t>(VPIKind::UnionVar);
  case Kind::Class:
  case Kind::Process:
  case Kind::Covergroup:
  case Kind::Mailbox:
  case Kind::Semaphore:
    return static_cast<uint16_t>(VPIKind::ClassVar);
  case Kind::VirtualInterface:
    return static_cast<uint16_t>(VPIKind::VirtualInterfaceVar);
  case Kind::Event:
    return static_cast<uint16_t>(VPIKind::NamedEvent);
  case Kind::Void:
  case Kind::Untyped:
  case Kind::Sequence:
  case Kind::Property:
    return static_cast<uint16_t>(VPIKind::Reg);
  }
  llvm_unreachable("unhandled VPI semantic type kind");
}

uint32_t vpiKindForNet(VPITypeSemanticsAttr type) {
  using Kind = VPITypeKind;
  using VPIKind = reflection::VPIObjectKind;
  if (!type)
    return static_cast<uint16_t>(VPIKind::Net);
  switch (type.getKind()) {
  case Kind::GenericIntegral:
    return static_cast<uint16_t>(type.getIsFourState() ? VPIKind::LogicNet
                                                       : VPIKind::BitNet);
  case Kind::Bit:
    return static_cast<uint16_t>(VPIKind::BitNet);
  case Kind::Logic:
  case Kind::Reg:
    return static_cast<uint16_t>(VPIKind::LogicNet);
  case Kind::Byte:
    return static_cast<uint16_t>(VPIKind::ByteNet);
  case Kind::ShortInt:
    return static_cast<uint16_t>(VPIKind::ShortIntNet);
  case Kind::Int:
    return static_cast<uint16_t>(VPIKind::IntNet);
  case Kind::LongInt:
    return static_cast<uint16_t>(VPIKind::LongIntNet);
  case Kind::Integer:
    return static_cast<uint16_t>(VPIKind::IntegerNet);
  case Kind::Enum:
    return static_cast<uint16_t>(VPIKind::EnumNet);
  case Kind::Time:
    return static_cast<uint16_t>(VPIKind::TimeNet);
  case Kind::ShortReal:
    return static_cast<uint16_t>(VPIKind::ShortRealNet);
  case Kind::Real:
  case Kind::Realtime:
    return static_cast<uint16_t>(VPIKind::RealNet);
  case Kind::PackedArray: {
    VPITypeSemanticsAttr element = packedArrayElement(type);
    if (!element)
      return static_cast<uint16_t>(VPIKind::Net);
    switch (element.getKind()) {
    case Kind::Enum:
    case Kind::PackedStruct:
    case Kind::PackedUnion:
      return static_cast<uint16_t>(VPIKind::PackedArrayNet);
    default:
      return vpiKindForNet(element);
    }
  }
  case Kind::UnpackedArray:
  case Kind::DynamicArray:
  case Kind::Queue:
  case Kind::AssocArray:
  case Kind::PackedOpenArray:
  case Kind::UnpackedOpenArray:
    return static_cast<uint16_t>(VPIKind::ArrayNet);
  case Kind::PackedStruct:
  case Kind::UnpackedStruct:
    return static_cast<uint16_t>(VPIKind::StructNet);
  case Kind::PackedUnion:
  case Kind::UnpackedUnion:
    return static_cast<uint16_t>(VPIKind::UnionNet);
  case Kind::Unknown:
  case Kind::String:
  case Kind::Chandle:
  case Kind::Class:
  case Kind::VirtualInterface:
  case Kind::Event:
  case Kind::Process:
  case Kind::Covergroup:
  case Kind::Mailbox:
  case Kind::Semaphore:
  case Kind::Void:
  case Kind::Untyped:
  case Kind::Sequence:
  case Kind::Property:
    return static_cast<uint16_t>(VPIKind::Net);
  }
  llvm_unreachable("unhandled VPI semantic type kind");
}

bool isVPIOriginalBuiltinTypeDefault(VPITypeSemanticsAttr type) {
  if (!type || type.getName() || type.getSymbol() || type.getModport() ||
      !type.getChildren().empty() ||
      (type.getTypedefAliases() && !type.getTypedefAliases().empty()))
    return false;
  switch (type.getKind()) {
  case VPITypeKind::Bit:
  case VPITypeKind::Logic:
  case VPITypeKind::Reg:
    return type.getRange().size() == 2 && type.getRange()[0] == 0 &&
           type.getRange()[1] == 0;
  case VPITypeKind::Byte:
  case VPITypeKind::ShortInt:
  case VPITypeKind::Int:
  case VPITypeKind::LongInt:
  case VPITypeKind::Integer:
  case VPITypeKind::Time:
  case VPITypeKind::ShortReal:
  case VPITypeKind::Real:
  case VPITypeKind::Realtime:
  case VPITypeKind::String:
  case VPITypeKind::Chandle:
  case VPITypeKind::Void:
    return true;
  default:
    return false;
  }
}

std::optional<uint32_t> vpiKindForTypespec(VPITypeSemanticsAttr type) {
  using Kind = VPITypeKind;
  using VPIKind = reflection::VPIObjectKind;
  switch (type.getKind()) {
  case Kind::LongInt:
    return static_cast<uint16_t>(VPIKind::LongIntTypespec);
  case Kind::ShortReal:
    return static_cast<uint16_t>(VPIKind::ShortRealTypespec);
  case Kind::Byte:
    return static_cast<uint16_t>(VPIKind::ByteTypespec);
  case Kind::ShortInt:
    return static_cast<uint16_t>(VPIKind::ShortIntTypespec);
  case Kind::Int:
    return static_cast<uint16_t>(VPIKind::IntTypespec);
  case Kind::Class:
  case Kind::Process:
  case Kind::Mailbox:
  case Kind::Semaphore:
    return static_cast<uint16_t>(VPIKind::ClassTypespec);
  case Kind::String:
    return static_cast<uint16_t>(VPIKind::StringTypespec);
  case Kind::Chandle:
    return static_cast<uint16_t>(VPIKind::ChandleTypespec);
  case Kind::Enum:
    return static_cast<uint16_t>(VPIKind::EnumTypespec);
  case Kind::Integer:
    return static_cast<uint16_t>(VPIKind::IntegerTypespec);
  case Kind::Time:
    return static_cast<uint16_t>(VPIKind::TimeTypespec);
  case Kind::Real:
  case Kind::Realtime:
    return static_cast<uint16_t>(VPIKind::RealTypespec);
  case Kind::PackedStruct:
  case Kind::UnpackedStruct:
    return static_cast<uint16_t>(VPIKind::StructTypespec);
  case Kind::PackedUnion:
  case Kind::UnpackedUnion:
    return static_cast<uint16_t>(VPIKind::UnionTypespec);
  case Kind::Bit:
    return static_cast<uint16_t>(VPIKind::BitTypespec);
  case Kind::GenericIntegral:
    return static_cast<uint16_t>(type.getIsFourState() ? VPIKind::LogicTypespec
                                                       : VPIKind::BitTypespec);
  case Kind::Logic:
  case Kind::Reg:
    return static_cast<uint16_t>(VPIKind::LogicTypespec);
  case Kind::UnpackedArray:
  case Kind::DynamicArray:
  case Kind::Queue:
  case Kind::AssocArray:
  case Kind::UnpackedOpenArray:
    return static_cast<uint16_t>(VPIKind::ArrayTypespec);
  case Kind::PackedArray: {
    VPITypeSemanticsAttr element = packedArrayElement(type);
    if (!element)
      return std::nullopt;
    if (element.getKind() == Kind::Enum ||
        element.getKind() == Kind::PackedStruct ||
        element.getKind() == Kind::PackedUnion)
      return static_cast<uint16_t>(VPIKind::PackedArrayTypespec);
    return vpiKindForTypespec(element);
  }
  case Kind::PackedOpenArray: {
    if (type.getChildren().size() != 1)
      return std::nullopt;
    auto element = mlir::dyn_cast<VPITypeSemanticsAttr>(type.getChildren()[0]);
    if (!element)
      return std::nullopt;
    if (element.getKind() == Kind::Enum ||
        element.getKind() == Kind::PackedStruct ||
        element.getKind() == Kind::PackedUnion)
      return static_cast<uint16_t>(VPIKind::PackedArrayTypespec);
    return vpiKindForTypespec(element);
  }
  case Kind::Void:
    return static_cast<uint16_t>(VPIKind::VoidTypespec);
  case Kind::Sequence:
    return static_cast<uint16_t>(VPIKind::SequenceTypespec);
  case Kind::Property:
    return static_cast<uint16_t>(VPIKind::PropertyTypespec);
  case Kind::Event:
    return static_cast<uint16_t>(VPIKind::EventTypespec);
  case Kind::VirtualInterface:
    return static_cast<uint16_t>(VPIKind::InterfaceTypespec);
  case Kind::Unknown:
  case Kind::Covergroup:
  case Kind::Untyped:
    return std::nullopt;
  }
  llvm_unreachable("unhandled VPI semantic typespec kind");
}

std::optional<VPIDelayCellOwner>
getVPIDelayCellOwner(SimVPIObjectAnchorOp anchor) {
  VPIDelayCellOwner owner;
  if (auto limits = sim::get<metadata::VpiTimingCheckLimits>(anchor);
      limits && sim::has<metadata::VpiTimingCheckWritePolicy>(anchor)) {
    // IEEE 1800-2023 31.2: one or two limits, in argument order.
    if (limits.empty() || limits.size() > 2 ||
        anchor.getInventoryId() > reflection::maxVPITimingCheckInventoryID)
      return std::nullopt;
    owner.kind = TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK;
    owner.identity =
        reflection::vpiTimingCheckObjectID(anchor.getInventoryId());
    owner.delays.assign(limits.asArrayRef().begin(), limits.asArrayRef().end());
    return owner;
  }
  auto delays = sim::get<metadata::VpiPrimitiveDelays>(anchor);
  auto actor = sim::get<metadata::VpiPrimitiveDelayCodeUnit>(anchor);
  if (!delays || !actor ||
      !sim::has<metadata::VpiPrimitiveDelayWritePolicy>(anchor) ||
      delays.empty() || delays.size() > 3)
    return std::nullopt;
  // The cells hold the rise, fall and turn-off delays (28.16) the inertial
  // driver takes.
  auto transitions =
      timing::expandGateDelays(delays.asArrayRef().data(), delays.size());
  owner.kind = TALOS_RT_VPI_DELAY_CELL_PRIMITIVE;
  owner.identity = actor.getValue().getZExtValue();
  owner.delays.assign(transitions.begin(), transitions.end());
  return owner;
}

mlir::FailureOr<VPIDelayCellTable> buildVPIDelayCellTable(SimDesignOp design) {
  struct Placed {
    uint64_t first;
    uint64_t count;
    VPIDelayCellOwner owner;
  };
  llvm::SmallVector<Placed> placed;
  VPIDelayCellTable table;
  for (auto anchor : design.getOps<SimVPIObjectAnchorOp>()) {
    auto cells = sim::get<metadata::VpiDelayCells>(anchor);
    if (!cells)
      continue;
    auto owner = getVPIDelayCellOwner(anchor);
    if (!owner)
      return anchor.emitOpError(
          "delay cells require a VPI-writable primitive or timing check");
    auto cellIDs = cells.asArrayRef();
    if (cellIDs.size() != owner->delays.size())
      return anchor.emitOpError("requires one delay cell per writable delay");
    placed.push_back({table.cells.size(), owner->delays.size(), *owner});
    for (int64_t cell : cellIDs)
      table.cells.push_back(static_cast<uint64_t>(cell));
  }
  llvm::sort(placed, [](const Placed &left, const Placed &right) {
    return std::make_pair(left.owner.kind, left.owner.identity) <
           std::make_pair(right.owner.kind, right.owner.identity);
  });
  for (auto [index, entry] : llvm::enumerate(placed)) {
    // The design verifier gives each anchor its own inventory ID (a timing
    // check's identity) and each writable gate its own actor (a primitive's
    // identity) before it builds this table.
    assert((!index || placed[index - 1].owner.kind != entry.owner.kind ||
            placed[index - 1].owner.identity != entry.owner.identity) &&
           "delay cells require one writable object per identity");
    static_assert(TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS == 4,
                  "owner records are {kind, identity, first, count}");
    llvm::append_range(table.owners,
                       llvm::ArrayRef<uint64_t>{entry.owner.kind,
                                                entry.owner.identity,
                                                entry.first, entry.count});
  }
  return table;
}

namespace {

/// The driver descriptor a drive's driver operand addresses: a captured
/// driver or a context driver, possibly narrowed by extracts and
/// subelements.
std::optional<uint64_t> driverDescriptor(mlir::Value value) {
  while (value) {
    if (auto argument = mlir::dyn_cast<mlir::BlockArgument>(value)) {
      auto function =
          mlir::dyn_cast<SimFuncOp>(argument.getOwner()->getParentOp());
      if (!function || argument.getOwner() != &function.getBody().front())
        return std::nullopt;
      auto descriptor = function.getArgAttrOfType<mlir::IntegerAttr>(
          argument.getArgNumber(), metadata::DescriptorId::getNameStr());
      auto kind = function.getArgAttrOfType<CaptureKindAttr>(
          argument.getArgNumber(), metadata::CaptureKind::getNameStr());
      if (!descriptor || !kind || kind.getValue() != CaptureKind::Driver ||
          descriptor.getValue().isNegative())
        return std::nullopt;
      return descriptor.getValue().getZExtValue();
    }
    mlir::Operation *definition = value.getDefiningOp();
    if (auto context = mlir::dyn_cast<SimContextDriverOp>(definition))
      return context.getId();
    if (auto extract = mlir::dyn_cast<SimDriverExtractOp>(definition))
      value = extract.getInput();
    else if (auto extract = mlir::dyn_cast<SimDriverDynExtractOp>(definition))
      value = extract.getInput();
    else if (auto subelement =
                 mlir::dyn_cast<SimDriverSubelementOp>(definition))
      value = subelement.getInput();
    else
      return std::nullopt;
  }
  return std::nullopt;
}

} // namespace

mlir::FailureOr<VPIGateSiteTable> buildVPIGateSiteTable(SimDesignOp design) {
  VPIGateSiteTable table;
  llvm::DenseMap<uint64_t, uint32_t> siteOfDriver;
  for (auto anchor : design.getOps<SimVPIObjectAnchorOp>()) {
    auto drivers = sim::get<metadata::VpiDelaySiteDrivers>(anchor);
    if (!drivers)
      continue;
    auto owner = getVPIDelayCellOwner(anchor);
    if (!owner || owner->kind != TALOS_RT_VPI_DELAY_CELL_PRIMITIVE ||
        sim::has<metadata::VpiDelayCells>(anchor))
      return anchor.emitOpError(
          "delay sites require a VPI-writable primitive without delay cells");
    auto driverSites = drivers.asArrayRef();
    if (driverSites.size() % 2 != 0)
      return anchor.emitOpError("requires {driver, component} delay sites");
    for (size_t index = 0; index != driverSites.size(); index += 2) {
      int64_t driver = driverSites[index], component = driverSites[index + 1];
      if (driver < 0 || component < 0 || component > UINT32_MAX ||
          table.sites.size() == UINT32_MAX ||
          !siteOfDriver.try_emplace(driver, table.sites.size()).second)
        return anchor.emitOpError("has an invalid or shared delay site");
      table.sites.push_back({static_cast<uint64_t>(driver), owner->identity,
                             static_cast<uint32_t>(component)});
    }
  }
  llvm::SmallVector<bool> reached(table.sites.size(), false);
  bool failed = false;
  for (auto function : design.getOps<SimFuncOp>()) {
    llvm::SmallVector<uint32_t, 2> driven;
    function.walk([&](mlir::Operation *drive) {
      if (!sim::has<metadata::VpiDelaySite>(drive))
        return;
      mlir::Value driver;
      if (auto plain = mlir::dyn_cast<SimDriverDriveOp>(drive))
        driver = plain.getDriver();
      else if (auto changed = mlir::dyn_cast<SimDriverDriveChangedOp>(drive))
        driver = changed.getDriver();
      else if (auto delayed = mlir::dyn_cast<SimDriverDriveDelayedNetOp>(drive))
        driver = delayed.getDriver();
      std::optional<uint64_t> descriptor =
          driver ? driverDescriptor(driver) : std::nullopt;
      auto site =
          descriptor ? siteOfDriver.find(*descriptor) : siteOfDriver.end();
      if (site == siteOfDriver.end()) {
        drive->emitOpError("VPI delay site drive does not resolve to a "
                           "writable gate's output driver");
        failed = true;
        return;
      }
      reached[site->second] = true;
      table.siteOfDrive[drive] = site->second;
      if (!llvm::is_contained(driven, site->second))
        driven.push_back(site->second);
    });
    for (uint32_t site : driven)
      table.drives.push_back({site, function});
  }
  if (failed)
    return mlir::failure();
  for (auto [site, covered] : llvm::zip(table.sites, reached))
    if (!covered)
      return design.emitOpError("VPI-writable gate output driver ")
             << site.driver << " has no drive marked with its delay site";
  return table;
}

llvm::DenseSet<uint64_t> collectVPIDelayCellStorages(SimDesignOp design) {
  llvm::DenseSet<uint64_t> storages;
  for (auto anchor : design.getOps<SimVPIObjectAnchorOp>())
    if (auto cells = get<metadata::VpiDelayCells>(anchor))
      storages.insert(cells.asArrayRef().begin(), cells.asArrayRef().end());
  return storages;
}

mlir::FailureOr<llvm::SmallVector<mlir::BlockArgument, 3>>
getVPIDelayCellArguments(SimFuncOp function) {
  return getDelayCellArguments(function,
                               get<metadata::VpiDelayCells>(function));
}

mlir::FailureOr<llvm::SmallVector<mlir::BlockArgument, 3>>
getDelayCellArguments(SimFuncOp function, mlir::DenseI64ArrayAttr cells) {
  llvm::SmallVector<mlir::BlockArgument, 3> arguments;
  if (!cells)
    return arguments;
  if (function.getBody().empty())
    return mlir::failure();
  mlir::Block &entry = function.getBody().front();
  for (int64_t cell : cells.asArrayRef()) {
    // Storage IDs are unique only among storages: a net or driver capture
    // may carry the same descriptor ID.
    auto captured = llvm::find_if(entry.getArguments(), [&](auto argument) {
      unsigned index = argument.getArgNumber();
      auto kind = function.getArgAttrOfType<CaptureKindAttr>(
          index, metadata::CaptureKind::getNameStr());
      auto id = function.getArgAttrOfType<mlir::IntegerAttr>(
          index, metadata::DescriptorId::getNameStr());
      return kind && kind.getValue() == CaptureKind::Storage && id &&
             id.getValue().getZExtValue() == static_cast<uint64_t>(cell);
    });
    if (captured == entry.args_end())
      return mlir::failure();
    arguments.push_back(*captured);
  }
  return arguments;
}

mlir::LogicalResult verifyVPIDelayCells(SimDesignOp design) {
  auto table = buildVPIDelayCellTable(design);
  if (mlir::failed(table))
    return mlir::failure();
  if (table->cells.empty())
    return mlir::success();
  llvm::DenseMap<uint64_t, SimStorageDeclOp> storages;
  for (auto storage : design.getOps<SimStorageDeclOp>())
    storages[storage.getId()] = storage;
  llvm::DenseMap<uint64_t, SimVPIObjectAnchorOp> cellOwners;
  for (auto anchor : design.getOps<SimVPIObjectAnchorOp>()) {
    auto cells = sim::get<metadata::VpiDelayCells>(anchor);
    if (!cells)
      continue;
    auto owner = getVPIDelayCellOwner(anchor);
    for (auto [cell, delay] : llvm::zip(cells.asArrayRef(), owner->delays)) {
      if (!cellOwners.try_emplace(cell, anchor).second)
        return anchor.emitOpError("shares a delay cell with another object");
      // An object VPI never writes loads exactly the delays it would have
      // compiled without VPI.
      auto storage = storages.lookup(cell);
      auto initial = storage ? sim::get<metadata::InitialValue>(storage)
                             : mlir::IntegerAttr{};
      if (!storage || storage.getLifetime() != Lifetime::Design ||
          !storage.getType().isInteger(64) || !initial ||
          initial.getValue().getSExtValue() != delay)
        return anchor.emitOpError(
            "delay cells must be design i64 storage starting at the delays");
    }
  }
  for (auto function : design.getOps<SimFuncOp>()) {
    auto cells = sim::get<metadata::VpiDelayCells>(function);
    if (!cells)
      continue;
    auto anchor = cellOwners.lookup(cells[0]);
    if (!anchor || sim::get<metadata::VpiDelayCells>(anchor) != cells)
      return function.emitOpError("reads delay cells no anchor owns");
    auto owner = getVPIDelayCellOwner(anchor);
    if (owner->kind == TALOS_RT_VPI_DELAY_CELL_PRIMITIVE &&
        function.getCodeUnitId() != owner->identity)
      return function.emitOpError(
          "reads the delay cells of another primitive's actor");
    if (owner->kind == TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK) {
      if (!sim::has<metadata::TimingCheckCoordinator>(function))
        return function.emitOpError(
            "reads a timing check's delay cells outside its coordinator");
      if (sim::get<metadata::VpiAnchor>(function) !=
          mlir::FlatSymbolRefAttr::get(anchor))
        return function.emitOpError(
            "reads the delay cells of another timing check");
    }
  }
  return mlir::success();
}

} // namespace talos::sim
