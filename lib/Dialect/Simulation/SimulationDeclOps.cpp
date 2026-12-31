//===- SimulationDeclOps.cpp - Declaration op verifiers -------===//
//
// Verifiers for scope, storage, net, driver, covergroup, class, and reference
// declarations. The design-level structural verification is DesignVerifier's
// (SimulationDesignVerifier.h).
//
//===----------------------------------------------------------------------===//

#include "SimulationVerifiers.h"
#include "talos/Coverage/CoverageLimits.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/ElementWatchTable.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Interfaces/FunctionImplementation.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/Twine.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/ADT/bit.h"

#include <algorithm>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::sim {

LogicalResult detail::verifyDesignLevel(Operation *operation) {
  Operation *parent = operation->getParentOp();
  if (!parent || isa<ModuleOp, SimDesignOp>(parent))
    return success();
  return operation->emitOpError(
      "expects parent op 'builtin.module' or 'simulation.design'");
}

uint32_t effectiveScopeVPIKind(SimScopeDeclOp scope) {
  using VPIKind = reflection::VPIObjectKind;
  if (scope.getVpiKind())
    return *scope.getVpiKind();
  if (scope.getInterfaceType())
    return static_cast<uint16_t>(VPIKind::Interface);
  return scope.getId() == 0 ? 0 : static_cast<uint16_t>(VPIKind::Module);
}

static uint32_t effectiveCodeUnitVPIKind(SimCodeUnitDeclOp codeUnit) {
  using Kind = reflection::VPIObjectKind;
  // Inspect the marker directly so hidden-object classification remains
  // independent of the optional reflection metadata on this operation.
  if (codeUnit->hasAttr("internal"))
    return 0;
  switch (codeUnit.getCodeUnitKind()) {
  case EntryKind::Initial:
    return static_cast<uint16_t>(Kind::Initial);
  case EntryKind::Final:
    return static_cast<uint16_t>(Kind::Final);
  case EntryKind::Always:
  case EntryKind::AlwaysComb:
  case EntryKind::AlwaysFF:
  case EntryKind::AlwaysLatch:
    return static_cast<uint16_t>(Kind::Always);
  case EntryKind::Function:
    return static_cast<uint16_t>(Kind::Function);
  case EntryKind::Task:
    return static_cast<uint16_t>(Kind::Task);
  default:
    return 0;
  }
}

static LogicalResult verifyVPIProperties(Operation *operation,
                                         uint32_t exactKind,
                                         VPIPropertySetAttr properties) {
  if (!properties)
    return success();
  bool endLine = false, endColumn = false;
  uint16_t assertionFlags = 0;
  bool hasDeferredProperty = false, hasFinalProperty = false;
  bool clockingIO =
      exactKind == uint32_t(reflection::VPIObjectKind::ClockingIODecl);
  uint32_t clockingDirection = 0, sidesWithClockingEdges = 0;
  for (Attribute attribute : properties.getProperties()) {
    auto property = cast<VPIPropertyAttr>(attribute);
    uint32_t selector =
        static_cast<uint32_t>(property.getSelector().getValue().getZExtValue());
    if (selector == 15 || selector == 16)
      return operation->emitOpError()
             << "VPI definition file and line properties must use "
                "definition_loc as their canonical IR representation";
    if (selector == 624)
      return operation->emitOpError()
             << "vpiAlwaysType must use code_unit_kind as its canonical IR "
                "representation";
    const auto *descriptor = reflection::findVPIProperty(exactKind, selector);
    if (!descriptor)
      return operation->emitOpError()
             << "VPI property " << selector
             << " is not applicable to exact object kind " << exactKind;
    if (descriptor->realization !=
            reflection::VPIPropertyRealization::FixedImage &&
        descriptor->realization !=
            reflection::VPIPropertyRealization::DefinitionImage &&
        descriptor->realization !=
            reflection::VPIPropertyRealization::OptionalImage)
      return operation->emitOpError()
             << "VPI property " << selector << " is not a FixedImage property";
    if (exactKind == uint32_t(reflection::VPIObjectKind::Function) &&
        selector == 4 &&
        !cast<IntegerAttr>(property.getValue()).getValue().isZero())
      return operation->emitOpError(
          "fixed function Size is reserved for source-proven void returns");
    if (selector == 74 && cast<BoolAttr>(property.getValue()).getValue() !=
                              operation->hasAttr("is_protected"))
      return operation->emitOpError(
          "explicit vpiIsProtected value conflicts with is_protected");
    if (selector == 663 || selector == 664) {
      if (!cast<IntegerAttr>(property.getValue())
               .getValue()
               .isStrictlyPositive())
        return operation->emitOpError(
            "assertion end coordinates must be positive");
      endLine |= selector == 663;
      endColumn |= selector == 664;
    }
    if (reflection::isVPIAssertionFormal(exactKind) && selector == 20) {
      int64_t value = cast<IntegerAttr>(property.getValue()).getInt();
      if (!reflection::isVPIAssertionFormalDirection(exactKind, value))
        return operation->emitOpError(
            "direction is invalid for this assertion formal kind");
    }
    if (exactKind == uint32_t(reflection::VPIObjectKind::ClockingIODecl) &&
        selector == 2)
      return operation->emitOpError(
          "clocking IO name is supplied by its local identifier");
    if (clockingIO && selector == 20) {
      int64_t direction = cast<IntegerAttr>(property.getValue()).getInt();
      if (!reflection::isVPIClockingIODirection(direction))
        return operation->emitOpError(
            "clocking IO direction must be input, output or inout");
      clockingDirection = direction;
    }
    if (reflection::concurrentAssertionPropertyBits(selector).known &&
        !isa<SimVPIObjectAnchorOp>(operation))
      return operation->emitOpError(
          "concurrent assertion properties require a VPI object anchor");
    if (reflection::isVPIClockingEdgeProperty(selector)) {
      int64_t edge = cast<IntegerAttr>(property.getValue()).getInt();
      if (!reflection::isVPIClockingEdgeValue(edge))
        return operation->emitOpError("invalid clocking skew edge value");
      if (edge && clockingIO)
        sidesWithClockingEdges |= selector == 651 ? 1 : 2;
    }
    if (uint16_t flag = reflection::statementAssertionFlag(selector)) {
      int64_t value = cast<IntegerAttr>(property.getValue()).getInt();
      if (!isa<SimStatementDeclOp>(operation) || (value != 0 && value != 1))
        return operation->emitOpError(
            "assertion timing properties must be 0 or 1 on a statement");
      if (value)
        assertionFlags |= flag;
      hasDeferredProperty |= flag == reflection::statementAssertionDeferred;
      hasFinalProperty |= flag == reflection::statementAssertionFinal;
    }
  }
  if (sidesWithClockingEdges & ~clockingDirection)
    return operation->emitOpError(
        "clocking skew edge disagrees with IO direction");
  if (endLine && !endColumn)
    return operation->emitOpError("vpiEndLine requires vpiEndColumn");
  if (hasFinalProperty && !hasDeferredProperty)
    return operation->emitOpError("vpiIsFinal requires vpiIsDeferred");
  if ((assertionFlags & reflection::statementAssertionFinal) &&
      !(assertionFlags & reflection::statementAssertionDeferred))
    return operation->emitOpError("a final assertion must also be deferred");
  return success();
}

static LogicalResult verifyDefinitionLocation(Operation *operation,
                                              uint32_t exactKind,
                                              LocationAttr definitionLoc) {
  if (!definitionLoc)
    return success();
  if (!reflection::findVPIProperty(exactKind, 15) ||
      !reflection::findVPIProperty(exactKind, 16))
    return operation->emitOpError(
        "definition_loc is not applicable to this exact VPI object kind");
  auto file = dyn_cast<FileLineColLoc>(definitionLoc);
  if (!file || file.getFilename().empty() || file.getLine() == 0)
    return operation->emitOpError(
        "definition_loc requires a concrete source file and line");
  if (file.getFilename().getValue().contains('\0'))
    return operation->emitOpError(
        "definition_loc filename contains an embedded NUL");
  if (file.getLine() > INT32_MAX)
    return operation->emitOpError(
        "definition_loc line exceeds the VPI 32-bit integer range");
  return success();
}

static LogicalResult verifyFixedReflection(Operation *operation,
                                           uint32_t exactKind,
                                           VPIPropertySetAttr properties,
                                           LocationAttr definitionLoc) {
  if (Attribute attribute = operation->getAttr("vpi_properties");
      attribute && !isa<VPIPropertySetAttr>(attribute))
    return operation->emitOpError(
        "vpi_properties must be a #simulation.vpi_properties attribute");
  if (Attribute attribute = operation->getAttr("definition_loc");
      attribute && !isa<LocationAttr>(attribute))
    return operation->emitOpError(
        "definition_loc must be a location attribute");
  if (Attribute attribute = operation->getAttr("is_protected")) {
    if (!isa<UnitAttr>(attribute))
      return operation->emitOpError("is_protected must be a unit attribute");
    const auto *descriptor = reflection::findVPIProperty(exactKind, 74);
    if (!descriptor || descriptor->realization !=
                           reflection::VPIPropertyRealization::FixedImage)
      return operation->emitOpError(
          "is_protected is not applicable to this exact VPI object kind");
  }
  if (failed(verifyVPIProperties(operation, exactKind, properties)))
    return failure();
  return verifyDefinitionLocation(operation, exactKind, definitionLoc);
}

VPIPropertySetAttr reflectionProperties(Operation *operation) {
  return operation->getAttrOfType<VPIPropertySetAttr>("vpi_properties");
}

static LocationAttr reflectionDefinitionLoc(Operation *operation) {
  return operation->getAttrOfType<LocationAttr>("definition_loc");
}

bool hasNetSubtype(Operation *operation, int64_t expected) {
  VPIPropertySetAttr properties = reflectionProperties(operation);
  if (!properties)
    return false;
  for (Attribute attribute : properties.getProperties()) {
    auto property = cast<VPIPropertyAttr>(attribute);
    if (property.getSelector().getValue().getZExtValue() != 22)
      continue;
    auto value = dyn_cast<IntegerAttr>(property.getValue());
    return value && value.getValue().getSExtValue() == expected;
  }
  return false;
}

static bool isEntirelyFourState(Type type) {
  if (isa<LogicType>(type))
    return true;
  if (!isAggregateType(type))
    return false;
  for (unsigned index = 0, end = getAggregateNumElements(type); index != end;
       ++index)
    if (!isEntirelyFourState(getAggregateElementType(type, index)))
      return false;
  return true;
}

std::string getDPIScopeName(SimScopeDeclOp scope) {
  if (!scope.getId())
    return "$root";
  if (auto name = scope.getHierarchicalName(); name && !name->empty())
    return name->str();
  return ("scope." + Twine(scope.getId())).str();
}

LogicalResult SimScopeDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "scope ID")))
    return failure();
  if (getParentAttr() &&
      failed(verifyNonnegative(*this, getParentAttr(), "parent scope ID")))
    return failure();
  if (getParentAttr() && getParentAttr() == getIdAttr())
    return emitOpError("scope cannot be its own parent");
  if (auto definition = getDefinitionName(); definition) {
    if (definition->empty())
      return emitOpError("module definition name cannot be empty");
    if (getId() == 0)
      return emitOpError("root scope cannot carry a module definition name");
    if (effectiveScopeVPIKind(*this) !=
        static_cast<uint16_t>(reflection::VPIObjectKind::Module))
      return emitOpError(
          "only module scopes may carry a module definition name");
  }
  if (auto coverageID = getCoverageIdAttr();
      coverageID && coverageID.getValue().isZero())
    return emitOpError("coverage scope ID must be nonzero");
  StringAttr interfaceType = getInterfaceTypeAttr();
  if (interfaceType) {
    if (interfaceType.getValue().empty())
      return emitOpError("interface specialization key cannot be empty");
    if (getId() == 0)
      return emitOpError("root scope cannot be an interface instance");
  }
  if (IntegerAttr vpiKindAttr = getVpiKindAttr()) {
    if (failed(verifyNonnegative(*this, vpiKindAttr, "VPI object kind")))
      return failure();
    uint64_t value = getVpiKind().value();
    const auto *kind = reflection::findVPIObjectKind(value);
    if (value > UINT16_MAX || !kind ||
        kind->role != reflection::VPIObjectRole::Concrete ||
        (kind->families &
         reflection::vpiFamilyMask(reflection::VPIObjectFamily::Scope)) == 0)
      return emitOpError("VPI kind is not a concrete scope object");
    // `interface_type` is the optional virtual-interface specialization key,
    // not the source scope category. Every keyed scope must be an interface,
    // while an authored or legacy interface scope may legitimately lack a key
    // until virtual-interface binding metadata is available.
    if (interfaceType &&
        kind->value !=
            static_cast<uint32_t>(reflection::VPIObjectKind::Interface))
      return emitOpError(
          "interface scope metadata and intrinsic VPI kind disagree");
  }
  return verifyFixedReflection(*this, effectiveScopeVPIKind(*this),
                               reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimVPIDefinitionDeclOp::verify() {
  if (getDefinitionName().empty())
    return emitOpError("requires a nonempty source definition name");
  if (getDefinitionName().contains('\0'))
    return emitOpError("source definition name contains an embedded NUL");
  if (failed(verifyNonnegative(*this, getVpiKindAttr(), "VPI object kind")))
    return failure();
  using Kind = reflection::VPIObjectKind;
  switch (static_cast<Kind>(getVpiKind())) {
  case Kind::Module:
  case Kind::Interface:
  case Kind::Program:
    if (getPrimitiveTypeAttr())
      return emitOpError(
          "only primitive definitions may specify a primitive type");
    if (auto netType = getDefaultNetType())
      if (!reflection::findVPIIntegerPropertyValue(13, *netType))
        return emitOpError("invalid default net type for a definition");
    if (auto drive = getUnconnectedDrive())
      if (!reflection::findVPIIntegerPropertyValue(14, *drive))
        return emitOpError("invalid unconnected port drive for a definition");
    return verifyDefinitionLocation(*this, getVpiKind(),
                                    getDefinitionLocAttr());
  case Kind::UdpDefn:
    if (getDefaultNetTypeAttr() || getUnconnectedDriveAttr() ||
        getDefinitionLocAttr() ||
        !reflection::isVPIUdpPrimitive(getPrimitiveType().value_or(0)))
      return emitOpError("UDP definition requires its exact primitive kind");
    return success();
  case Kind::Gate:
  case Kind::Switch: {
    if (getDefaultNetTypeAttr() || getUnconnectedDriveAttr())
      return emitOpError("primitive definitions do not carry port directives");
    if (!getPrimitiveTypeAttr())
      return emitOpError("primitive definition requires a primitive type");
    const auto *primitive =
        reflection::findVPIBuiltinPrimitive(*getPrimitiveType());
    if (!primitive || primitive->objectKind != getVpiKind() ||
        primitive->sourceName != getDefinitionName())
      return emitOpError(
          "primitive type, object kind, and definition name must agree");
    if (getDefinitionLocAttr())
      return emitOpError(
          "built-in primitive definitions have no source definition location");
    return success();
  }
  default:
    return emitOpError("VPI definition kind must be a module, interface, "
                       "program, gate, or switch");
  }
}

LogicalResult SimVPIDefinitionBindingOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  auto source = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getSourceAttr());
  auto definition = symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionDeclOp>(
      *this, getDefinitionAttr());
  if (!source || !definition)
    return emitOpError("requires a primitive anchor and a shared definition");
  using Kind = reflection::VPIObjectKind;
  Kind sourceKind = static_cast<Kind>(source.getVpiKind());
  Kind definitionKind = static_cast<Kind>(definition.getVpiKind());
  bool matches =
      sourceKind == Kind::Udp || sourceKind == Kind::UdpDefn
          ? definitionKind == Kind::UdpDefn
          : (sourceKind == Kind::Gate || sourceKind == Kind::Switch) &&
                sourceKind == definitionKind;
  if (source.getBackingAttr() || !matches)
    return emitOpError(
        "primitive source and shared definition kinds must agree");
  return success();
}

LogicalResult SimVPIDefinitionMemberDeclOp::verify() {
  bool assignment = getVpiKind() == static_cast<uint32_t>(
                                        reflection::VPIObjectKind::ParamAssign);
  if (getMemberName().empty() != assignment)
    return emitOpError(assignment ? "parameter assignment must be unnamed"
                                  : "requires a nonempty member name");
  if (getMemberName().contains('\0'))
    return emitOpError("member name contains an embedded NUL");
  if (failed(verifyNonnegative(*this, getVpiKindAttr(), "VPI object kind")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "member ordinal")))
    return failure();
  using Kind = reflection::VPIObjectKind;
  Kind kind = static_cast<Kind>(getVpiKind());
  if (assignment) {
    if (getDirectionAttr() || getIsLocalParam() ||
        getHasExplicitParameterRange() || getUnavailableDefault() ||
        getHasOriginalDefault())
      return emitOpError("parameter assignment cannot carry declaration facts");
    if (getHasOriginalRhs() == getUnavailableRhs())
      return emitOpError(
          "parameter assignment requires exactly one RHS availability fact");
    if (getParamAssignDefault() &&
        (!getParamAssignByName() || !getUnavailableRhs()))
      return emitOpError(
          "empty named actual requires unavailable source-default RHS");
    return success();
  }
  if (getParamAssignByName() || getParamAssignType() ||
      getParamAssignDefault() || getUnavailableRhs() || getHasOriginalRhs())
    return emitOpError("assignment facts require a ParamAssign member");
  if (kind == Kind::IODecl) {
    if (!getDirectionAttr())
      return emitOpError("vpiIODecl member requires a direction");
    if (getIsLocalParamAttr() || getHasExplicitParameterRangeAttr() ||
        getUnavailableDefaultAttr() || getHasOriginalDefaultAttr())
      return emitOpError("IO declaration cannot carry parameter facts");
  } else if (kind == Kind::Parameter || kind == Kind::TypeParameter) {
    if (getDirectionAttr())
      return emitOpError("parameter declaration cannot carry an IO direction");
    if (getHasOriginalDefaultAttr() && getUnavailableDefaultAttr())
      return emitOpError("original default is exclusive with unavailability");
    if (kind == Kind::TypeParameter && getHasExplicitParameterRangeAttr())
      return emitOpError("type parameter cannot carry a value range");
  } else {
    return emitOpError("requires IODecl, Parameter, or TypeParameter kind");
  }
  return success();
}

LogicalResult SimVPIDefinitionMemberDeclOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  auto definition = symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionDeclOp>(
      *this, getDefinitionAttr());
  if (!definition)
    return emitOpError("references an unknown VPI definition");
  if (definition.getPrimitiveTypeAttr())
    return emitOpError("built-in primitive definitions cannot have members");
  using Kind = reflection::VPIObjectKind;
  if (getVpiKind() == uint32_t(Kind::ParamAssign) &&
      definition.getVpiKind() != uint32_t(Kind::Module) &&
      definition.getVpiKind() != uint32_t(Kind::Interface))
    return emitOpError("shared parameter assignments require a module or "
                       "interface definition");
  return success();
}

LogicalResult SimVPIDefinitionSpecializationDeclOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  auto definition = symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionDeclOp>(
      *this, getDefinitionAttr());
  if (!definition)
    return emitOpError("references an unknown VPI definition");
  if (definition.getPrimitiveTypeAttr())
    return emitOpError(
        "built-in primitive definitions cannot have specializations");
  return success();
}

LogicalResult SimVPIDefinitionMemberSpecializationOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  auto specialization =
      symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionSpecializationDeclOp>(
          *this, getSpecializationAttr());
  auto member =
      symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
          *this, getMemberAttr());
  if (!specialization)
    return emitOpError("references an unknown VPI definition specialization");
  if (!member)
    return emitOpError("references an unknown VPI definition member");
  if (specialization.getDefinitionAttr() != member.getDefinitionAttr())
    return emitOpError(
        "member and specialization reference different VPI definitions");
  if (member.getVpiKind() == uint32_t(reflection::VPIObjectKind::ParamAssign))
    return emitOpError(
        "parameter assignments have no effective specialization type");
  auto value = getImmutableValueAttr();
  bool parameter = member.getVpiKind() ==
                   static_cast<uint32_t>(reflection::VPIObjectKind::Parameter);
  if (static_cast<bool>(value) != parameter)
    return emitOpError("exactly value parameters require an immutable value");
  if (value) {
    if (!isVPIFrozenNumericType(value.getType()))
      return emitOpError("parameter requires an immutable numeric value");
    if (member.getHasExplicitParameterRangeAttr() &&
        getEffectiveType().getKind() != VPITypeKind::PackedArray)
      return emitOpError(
          "explicit parameter range requires a packed-array semantic root");
    if (value.getIsSigned() != getEffectiveType().getIsSigned())
      return emitOpError(
          "parameter value and effective type signedness differ");
    if (failed(verifyVPITypeSemantics([&] { return emitOpError(); },
                                      value.getType(), getEffectiveType())))
      return failure();
  }
  return success();
}

LogicalResult SimVPIDefinitionMemberInstanceBindingOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  if (!symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
          *this, getMemberAttr()))
    return emitOpError("references an unknown VPI definition member");
  return success();
}

LogicalResult SimVPIDefinitionMemberInstanceBindingOp::verify() {
  if (getExprTarget().getKind() == VPIObjectRefKind::Symbol)
    return emitOpError(
        "expression endpoint must be whole storage or a declared net");
  return verifyNonnegative(*this, getScopeIdAttr(), "scope ID");
}

LogicalResult SimVPIDefinitionMemberInstanceRelationOp::verify() {
  if (failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getSelectorAttr(), "VPI selector")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "ordinal")))
    return failure();
  if (getSelector() > UINT16_MAX)
    return emitOpError("VPI selector exceeds the reflection encoding");
  if (getOrdinal() > UINT32_MAX)
    return emitOpError("ordinal exceeds the reflection encoding");
  if (getMode() == VPIRelationMode::Handle && getOrdinal() != 0)
    return emitOpError("vpi_handle relation must use ordinal zero");
  return success();
}

LogicalResult SimVPIDefinitionMemberInstanceRelationOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  if (!symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
          *this, getMemberAttr()))
    return emitOpError("references an unknown VPI definition member");
  return success();
}

LogicalResult
SimScopeDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  FlatSymbolRefAttr reference = getVpiDefinitionAttr();
  FlatSymbolRefAttr specializationRef = getVpiSpecializationAttr();
  if (specializationRef && !reference)
    return emitOpError("VPI specialization requires a VPI definition");
  if (!reference)
    return success();
  if (!getParentAttr())
    return emitOpError("root scope cannot reference a VPI definition");
  auto definition = symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionDeclOp>(
      *this, reference);
  if (!definition)
    return emitOpError("references an unknown VPI definition");
  if (definition.getVpiKind() != effectiveScopeVPIKind(*this))
    return emitOpError("VPI definition kind disagrees with the scope kind");
  if (!specializationRef)
    return success();
  auto specialization =
      symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionSpecializationDeclOp>(
          *this, specializationRef);
  if (!specialization)
    return emitOpError("references an unknown VPI definition specialization");
  if (specialization.getDefinitionAttr() != reference)
    return emitOpError(
        "VPI specialization and scope reference different definitions");
  return success();
}

LogicalResult SimCodeUnitDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "code-unit ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")))
    return failure();
  if (getId() == 0)
    return emitOpError("code-unit ID must be nonzero");
  if (getHierarchicalName().empty())
    return emitOpError("requires a nonempty hierarchical name");
  if (auto source = getSourceProcess()) {
    if (source->empty())
      return emitOpError("source process name must be nonempty");
    if (getCodeUnitKind() != EntryKind::Initial &&
        getCodeUnitKind() != EntryKind::Final &&
        getCodeUnitKind() != EntryKind::Always &&
        getCodeUnitKind() != EntryKind::AlwaysComb &&
        getCodeUnitKind() != EntryKind::AlwaysFF &&
        getCodeUnitKind() != EntryKind::AlwaysLatch)
      return emitOpError("source process name requires a procedural code unit");
  }
  if (sim::has<sim::metadata::ComputedPortInput>(*this) &&
      getCodeUnitKind() != EntryKind::PortInput &&
      getCodeUnitKind() != EntryKind::PortInitialize)
    return emitOpError(
        "computed input metadata requires an input connection code unit");
  return verifyFixedReflection(*this, effectiveCodeUnitVPIKind(*this),
                               reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimStatementDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "statement ID")) ||
      (getCodeUnitIdAttr() &&
       failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID"))) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getVpiKindAttr(), "VPI object kind")) ||
      (getParentIdAttr() && failed(verifyNonnegative(*this, getParentIdAttr(),
                                                     "parent statement ID"))))
    return failure();
  if (getId() == 0)
    return emitOpError("statement ID must be nonzero");
  if (getCodeUnitId() && *getCodeUnitId() == 0)
    return emitOpError("code-unit ID must be nonzero");
  if (getParentIdAttr() && *getParentId() == getId())
    return emitOpError("cannot be its own parent");
  const auto *kind = reflection::findVPIObjectKind(getVpiKind());
  if (getVpiKind() > UINT16_MAX || !kind ||
      kind->role != reflection::VPIObjectRole::Concrete ||
      (kind->families &
       reflection::vpiFamilyMask(reflection::VPIObjectFamily::Statement)) == 0)
    return emitOpError("VPI kind is not a concrete statement object");
  bool scopeOwned =
      (kind->families &
       reflection::vpiFamilyMask(
           reflection::VPIObjectFamily::ScopeOwnedStatement)) != 0;
  if (scopeOwned == getCodeUnitId().has_value())
    return emitOpError(scopeOwned
                           ? "scope-owned statement must omit a code-unit ID"
                           : "behavioral statement requires a code-unit ID");
  bool named =
      kind && (kind->value == static_cast<uint32_t>(
                                  reflection::VPIObjectKind::NamedBegin) ||
               kind->value ==
                   static_cast<uint32_t>(reflection::VPIObjectKind::NamedFork));
  bool requiresScope =
      named || getVpiKind() == static_cast<uint16_t>(
                                   reflection::VPIObjectKind::ForeachStmt);
  bool loopScope =
      getIsScope() &&
      (getVpiKind() == static_cast<uint32_t>(reflection::VPIObjectKind::For) ||
       getVpiKind() ==
           static_cast<uint32_t>(reflection::VPIObjectKind::ForeachStmt));
  bool immediateAssertion = reflection::vpiObjectSetContains(
      reflection::VPIObjectSetID::ImmediateAssertionObjects, getVpiKind());
  if ((named && !getName()) ||
      (getName() &&
       ((!named && !loopScope && !immediateAssertion) || getName()->empty())))
    return emitOpError(named ? "named block requires a nonempty name"
                             : "only named blocks, loop scopes, or immediate "
                               "assertions may carry a name");
  bool mayBeScope =
      (kind->families &
       reflection::vpiFamilyMask(reflection::VPIObjectFamily::Scope)) != 0;
  if (getIsScope() && !mayBeScope)
    return emitOpError("only a scope-capable statement may be marked is_scope");
  if (requiresScope && !getIsScope())
    return emitOpError(
        "named begin/fork and foreach statements must be marked is_scope");
  return verifyFixedReflection(*this, getVpiKind(), reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimVPILocalDeclOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getIdAttr(), "local declaration ID")) ||
      failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "declaration ordinal")))
    return failure();
  if (!getId() || !getCodeUnitId())
    return emitOpError("local declaration and code-unit IDs must be nonzero");
  if (getStatementScopeIdAttr() &&
      (failed(verifyNonnegative(*this, getStatementScopeIdAttr(),
                                "statement scope ID")) ||
       !*getStatementScopeId()))
    return emitOpError("statement scope ID must be positive");
  if (getHierarchicalName().empty() || getDebugName().empty() ||
      getHierarchicalName().contains('\0') || getDebugName().contains('\0'))
    return emitOpError("requires nonempty source names without NUL bytes");
  auto emit = [&] { return emitOpError(); };
  if (failed(verifyElementType(emit, getValueType())) ||
      failed(verifyVPITypeSemantics(emit, getValueType(), getVpiType())))
    return failure();
  const uint32_t kind = vpiKindForClassMember(getVpiType());
  const auto *edge = reflection::findVPITraversal(
      static_cast<uint32_t>(reflection::VPIObjectKind::Frame),
      static_cast<uint32_t>(reflection::VPIRelationKind::AutomaticsRel),
      reflection::VPITraversalMode::Iterate);
  if (!edge || !reflection::vpiObjectSetContains(edge->targets, kind))
    return emitOpError("type is not a legal frame automatic declaration");
  if (auto properties = reflectionProperties(*this))
    for (Attribute attribute : properties.getProperties()) {
      auto property = cast<VPIPropertyAttr>(attribute);
      const uint64_t selector =
          property.getSelector().getValue().getZExtValue();
      if (selector == 2 && property.getValue() != getDebugNameAttr())
        return emitOpError(
            "vpiName must match the exact local declaration name");
      if (selector == 50 &&
          property.getValue() != BoolAttr::get(getContext(), true))
        return emitOpError("frame local declarations must be automatic");
    }
  return verifyFixedReflection(*this, kind, reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimVPICodeUnitScopeBindingOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")))
    return failure();
  if (!getCodeUnitId())
    return emitOpError("code-unit ID must be positive");
  return success();
}

LogicalResult SimVPIForeachDeclOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (getStatementIdAttr().getValue().isNegative() || !getStatementId())
    return emitOpError("foreach statement ID must be positive");
  if (getCollection().getKind() != VPIObjectRefKind::Storage &&
      getCollection().getKind() != VPIObjectRefKind::Symbol)
    return emitOpError("collection must name a whole fixed-array variable");
  if (getLoopVariables().empty() || getLoopVariables().size() > UINT32_MAX)
    return emitOpError("requires a bounded nonempty index list");
  for (Attribute index : getLoopVariables())
    if (!isa<UnitAttr, FlatSymbolRefAttr>(index))
      return emitOpError("index must be an exact local symbol or unit skip");
  return success();
}

LogicalResult
SimVPIForeachDeclOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (getCollection().getKind() == VPIObjectRefKind::Symbol &&
      !symbols.lookupNearestSymbolFrom<SimVPILocalDeclOp>(
          *this, getCollection().getSymbol()))
    return emitOpError(
        "symbolic collection must name an exact local declaration");
  for (Attribute index : getLoopVariables())
    if (auto reference = dyn_cast<FlatSymbolRefAttr>(index);
        reference &&
        !symbols.lookupNearestSymbolFrom<SimVPILocalDeclOp>(*this, reference))
      return emitOpError("index must name an exact local declaration");
  return success();
}

LogicalResult
SimVPICodeUnitScopeBindingOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto anchor = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getSourceAttr());
  using Kind = reflection::VPIObjectKind;
  if (!anchor || anchor.getBackingAttr() ||
      (anchor.getVpiKind() != static_cast<uint32_t>(Kind::Task) &&
       anchor.getVpiKind() != static_cast<uint32_t>(Kind::Function)))
    return emitOpError("source must name an unbacked task or function anchor");
  if (anchor.getDebugName().empty() || anchor.getDebugName().contains('\0'))
    return emitOpError("mapped source callable requires a nonempty exact name "
                       "without NUL bytes");
  return success();
}

LogicalResult SimVPIInitializerBindingOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")) ||
      failed(verifyNonnegative(*this, getStorageIdAttr(), "storage ID")))
    return failure();
  if (!getCodeUnitId())
    return emitOpError("code-unit ID must be positive");
  return success();
}

LogicalResult SimVPIStaticLocalBindingOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getStorageIdAttr(), "storage ID")) ||
      failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "source ordinal")))
    return failure();
  if (!getCodeUnitId())
    return emitOpError("code-unit ID must be positive");
  if (auto statement = getStatementScopeIdAttr();
      statement &&
      (statement.getValue().isNegative() || statement.getValue().isZero()))
    return emitOpError("statement scope ID must be positive");
  return success();
}

LogicalResult SimVPICallDeclOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getIdAttr(), "call-site ID")) ||
      failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getVpiKindAttr(), "VPI call kind")))
    return failure();
  if (!getId() || !getCodeUnitId())
    return emitOpError("call-site and code-unit IDs must be nonzero");
  for (auto [attribute, name] :
       {std::pair{getStatementIdAttr(), "statement ID"},
        std::pair{getEnclosingStatementIdAttr(), "enclosing statement ID"},
        std::pair{getCalleeCodeUnitIdAttr(), "callee code-unit ID"}})
    if (attribute) {
      if (failed(verifyNonnegative(*this, attribute, name)))
        return failure();
      if (attribute.getValue().isZero())
        return emitOpError() << name << " must be positive";
    }
  using Kind = reflection::VPIObjectKind;
  switch (static_cast<Kind>(getVpiKind())) {
  case Kind::FuncCall:
  case Kind::MethodFuncCall:
  case Kind::SysFuncCall:
  case Kind::TaskCall:
  case Kind::MethodTaskCall:
  case Kind::SysTaskCall:
    break;
  default:
    return emitOpError("kind must identify an exact task/function call");
  }
  if (getName().empty() || getName().contains('\0'))
    return emitOpError(
        "requires the nonempty source callee name without NUL bytes");
  if (getIsIndirect() &&
      getVpiKind() != static_cast<uint32_t>(Kind::TaskCall) &&
      getVpiKind() != static_cast<uint32_t>(Kind::FuncCall) &&
      getVpiKind() != static_cast<uint32_t>(Kind::MethodTaskCall) &&
      getVpiKind() != static_cast<uint32_t>(Kind::MethodFuncCall))
    return emitOpError(
        "only a user task/function call may use indirect dispatch");
  if ((getVpiKind() == static_cast<uint32_t>(Kind::SysFuncCall) ||
       getVpiKind() == static_cast<uint32_t>(Kind::SysTaskCall)) &&
      getCalleeCodeUnitIdAttr())
    return emitOpError("system call cannot name a source code-unit callee");
  if (getIsMatchItem() &&
      (getStatementId() || !reflection::isVPIMatchCall(getVpiKind())))
    return emitOpError("sequence match call requires an exact expression call");
  if (getUserTaskSlotAttr() &&
      (getVpiKind() != static_cast<uint32_t>(Kind::SysTaskCall) ||
       !getName().starts_with('$')))
    return emitOpError("user system task slot requires a system task call");
  if (bool(getTypeAttr()) != bool(getVpiTypeAttr()))
    return emitOpError("call result type requires its VPI type semantics");
  if (auto type = getType()) {
    if (getStatementId() || !reflection::isVPIFunctionCall(getVpiKind()))
      return emitOpError("only an expression function call has a result type");
    if (!type->isF64() &&
        (!getPackedScalarType(*type) || !getPackedWidth(*type).value_or(0)))
      return emitOpError("call result type must be packed integral or real");
  }
  return success();
}

LogicalResult SimVPIThreadOriginBindingOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")) ||
      failed(verifyNonnegative(*this, getStatementIdAttr(), "statement ID")))
    return failure();
  if (!getCodeUnitId() || !getStatementId())
    return emitOpError("code-unit and statement IDs must be nonzero");
  return success();
}

LogicalResult SimStatementSiteDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "statement-site ID")) ||
      failed(verifyNonnegative(*this, getStatementIdAttr(), "statement ID")) ||
      failed(verifyNonnegative(*this, getPhaseAttr(), "callback phase")))
    return failure();
  if (getId() == 0)
    return emitOpError("statement-site ID must be nonzero");
  if (getStatementId() == 0)
    return emitOpError("statement ID must be nonzero");
  if (getPhase() > UINT16_MAX)
    return emitOpError("callback phase exceeds the reflection encoding");
  return success();
}

LogicalResult SimVPIStatementRelationDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getSourceIdAttr(), "source ID")) ||
      failed(verifyNonnegative(*this, getSourceVpiKindAttr(),
                               "source VPI object kind")) ||
      failed(verifyNonnegative(*this, getSelectorAttr(), "VPI selector")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "ordinal")) ||
      failed(verifyNonnegative(*this, getModeMaskAttr(), "mode mask")) ||
      failed(verifyNonnegative(*this, getTargetStatementIdAttr(),
                               "target statement ID")))
    return failure();
  if (getTargetStatementId() == 0)
    return emitOpError("target statement ID must be nonzero");
  if (getSourceVpiKind() > UINT16_MAX)
    return emitOpError("source VPI kind exceeds the reflection encoding");
  if (getSelector() > UINT16_MAX)
    return emitOpError("VPI selector exceeds the reflection encoding");
  if (getOrdinal() > UINT32_MAX)
    return emitOpError("ordinal exceeds the reflection encoding");
  if (getModeMask() == 0 || (getModeMask() & ~uint32_t{3}) != 0)
    return emitOpError(
        "mode mask must contain only vpi_handle and/or vpi_iterate");
  const auto *source = reflection::findVPIObjectKind(getSourceVpiKind());
  if (!source || source->role != reflection::VPIObjectRole::Concrete)
    return emitOpError("source VPI kind is not a concrete object");
  return success();
}

LogicalResult SimVPIRelationDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getSelectorAttr(), "VPI selector")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "ordinal")))
    return failure();
  if (getSelector() > UINT16_MAX)
    return emitOpError("VPI selector exceeds the reflection encoding");
  if (getOrdinal() > UINT32_MAX)
    return emitOpError("ordinal exceeds the reflection encoding");
  if (getMode() == VPIRelationMode::Handle && getOrdinal() != 0)
    return emitOpError("vpi_handle relation must use ordinal zero");
  return success();
}

LogicalResult
SimVPIRelationDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  for (auto [reference, endpoint] :
       {std::pair(getSource(), StringRef("source")),
        std::pair(getTarget(), StringRef("target"))}) {
    if (reference.getKind() == VPIObjectRefKind::DefinitionMember) {
      if (failed(verifyVPIDefinitionMemberRef(
              *this, (*this)->getParentOfType<SimDesignOp>(), reference,
              symbolTable)))
        return failure();
      continue;
    }
    if (reference.getKind() != VPIObjectRefKind::Symbol)
      continue;
    Operation *declaration =
        symbolTable.lookupNearestSymbolFrom(*this, reference.getSymbol());
    if (!declaration)
      return emitOpError() << "references an unknown " << endpoint
                           << " VPI symbol " << reference.getSymbol();
    if (!isa<SimVPIObjectAnchorOp, SimVPITypespecDeclOp, SimVPINettypeDeclOp,
             SimVPIClassMemberDeclOp, SimVPIUnresolvedTypeAliasDeclOp,
             SimVPILexicalClassTypespecDeclOp, SimVPIClassExtendsDeclOp,
             SimVPIClassParameterAssignDeclOp, SimVPILocalDeclOp,
             SimVPIExpressionDeclOp, SimVPIDefinitionMemberDeclOp,
             SimVPICallDeclOp>(declaration))
      return emitOpError()
             << endpoint << " VPI symbol " << reference.getSymbol()
             << " must name an object anchor, typespec, or nettype";
  }
  if (getSource().getKind() == VPIObjectRefKind::Symbol &&
      getTarget().getKind() == VPIObjectRefKind::Symbol) {
    auto source = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
        *this, getSource().getSymbol());
    auto target = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
        *this, getTarget().getSymbol());
    using Kind = reflection::VPIObjectKind;
    if (source &&
        source.getVpiKind() == static_cast<uint32_t>(Kind::PrimTerm) &&
        getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::PrimitiveRel) &&
        (getMode() != VPIRelationMode::Handle || !target ||
         source.getParentAttr() != getTarget().getSymbol()))
      return emitOpError(
          "primitive terminal relation must name its exact owner");
    if (target &&
        target.getVpiKind() == static_cast<uint32_t>(Kind::PrimTerm) &&
        source &&
        (source.getVpiKind() == static_cast<uint32_t>(Kind::Gate) ||
         source.getVpiKind() == static_cast<uint32_t>(Kind::Switch) ||
         source.getVpiKind() == static_cast<uint32_t>(Kind::Udp)) &&
        getSelector() == static_cast<uint32_t>(Kind::PrimTerm) &&
        (getMode() != VPIRelationMode::Iterate ||
         target.getParentAttr() != getSource().getSymbol() ||
         getOrdinal() != target.getOwnerOrdinal()))
      return emitOpError(
          "primitive terminal inventory must preserve exact owner and index");
    using Relation = reflection::VPIRelationKind;
    uint32_t selector = getSelector();
    if (selector == uint32_t(Relation::ModPathInRel) ||
        selector == uint32_t(Relation::ModPathOutRel) ||
        selector == uint32_t(Relation::ModDataPathInRel)) {
      if (!source || source.getVpiKind() != uint32_t(Kind::ModPath) ||
          !target || target.getVpiKind() != uint32_t(Kind::PathTerm) ||
          target.getParentAttr() != getSource().getSymbol())
        return emitOpError(
            "specify terminal inventory requires its exact path");
    }
    if (selector == uint32_t(Kind::ModPath) && source &&
        source.getVpiKind() == uint32_t(Kind::PathTerm) &&
        (!target || source.getParentAttr() != getTarget().getSymbol()))
      return emitOpError("path term must refer to its exact owning path");
  }
  if (getSelector() ==
          static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel) &&
      getMode() == VPIRelationMode::Handle &&
      getSource().getKind() == VPIObjectRefKind::Symbol) {
    if (auto source = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
            *this, getSource().getSymbol());
        source && source.getUnavailableDefaultAttr())
      return emitOpError(
          "unavailable source default cannot have an Expr relation");
  }
  if (getSelector() ==
          static_cast<uint32_t>(reflection::VPIObjectKind::Typespec) &&
      getMode() == VPIRelationMode::Handle &&
      getSource().getKind() == VPIObjectRefKind::Symbol) {
    if (auto source = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
            *this, getSource().getSymbol());
        source && source.getUnresolvedTypeParameterAttr() &&
        getTarget() != getSource())
      return emitOpError(
          "unresolved type parameter cannot reference an effective typespec");
  }
  return success();
}

LogicalResult SimVPINetIdentityDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "VPI net identity ID")) ||
      failed(
          verifyNonnegative(*this, getBackingNetIdAttr(), "backing net ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")))
    return failure();
  if (getHierarchicalName().empty())
    return emitOpError("requires a nonempty source hierarchy name");
  auto emit = [&] { return emitOpError(); };
  if (failed(verifyElementType(emit, getType())))
    return failure();
  if (failed(verifyVPITypeSemantics(emit, getType(), getVpiType())))
    return failure();
  uint32_t kind = vpiKindForNet(getVpiTypeAttr());
  const auto *object = reflection::findVPIObjectKind(kind);
  if (!kind || !object || object->role != reflection::VPIObjectRole::Concrete)
    return emitOpError("source type has no concrete VPI net object");
  return verifyFixedReflection(*this, kind, reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimVPIObjectAnchorOp::verify() {
  if (failed(verifyNonnegative(*this, getInventoryIdAttr(),
                               "VPI anchor inventory ID")) ||
      failed(verifyNonnegative(*this, getVpiKindAttr(), "VPI object kind")) ||
      failed(verifyNonnegative(*this, getEnclosingScopeIdAttr(),
                               "enclosing scope ID")) ||
      failed(verifyNonnegative(*this, getOwnerOrdinalAttr(), "owner ordinal")))
    return failure();
  const auto *kind = reflection::findVPIObjectKind(getVpiKind());
  if (getVpiKind() > UINT16_MAX || !kind ||
      kind->role != reflection::VPIObjectRole::Concrete)
    return emitOpError("VPI kind is not a concrete object");
  using Kind = reflection::VPIObjectKind;
  Kind anchorKind = static_cast<Kind>(getVpiKind());
  auto statementOwner = get<metadata::VpiStatementOwner>(*this);
  if (statementOwner &&
      (anchorKind != Kind::PropertySpec || getParentAttr() ||
       getOwnerOrdinal() != 0 || !statementOwner.getType().isSignlessInteger(64) ||
       statementOwner.getValue().isNegative()))
    return emitOpError("statement ownership requires a single property "
                       "specification with a nonnegative statement ID");
  if (auto statementScope = get<metadata::VpiStatementScope>(*this);
      statementScope && ((anchorKind != Kind::NamedEvent &&
                          anchorKind != Kind::NamedEventArray) ||
                         !statementScope.getType().isSignlessInteger(64) ||
                         statementScope.getValue().isNegative()))
    return emitOpError("statement scope requires a named event with a "
                       "nonnegative statement ID");
  if (Attribute pathTiming = (*this)->getAttr("vpi_path_timing");
      pathTiming &&
      (anchorKind != Kind::ModPath || !isa<VPIPathTimingAttr>(pathTiming)))
    return emitOpError(
        "vpi_path_timing requires a module path and typed banks");
  // The dialect has checked each declared attribute's payload kind.
  auto limits = get<metadata::VpiTimingCheckLimits>(*this);
  auto timingPolicy = get<metadata::VpiTimingCheckWritePolicy>(*this);
  auto limitCorners = get<metadata::VpiTimingCheckLimitCorners>(*this);
  bool hasNotifier = has<metadata::VpiTimingCheckHasNotifier>(*this);
  if (anchorKind != Kind::Tchk &&
      (limits || limitCorners || hasNotifier || timingPolicy ||
       (*this)->hasAttr("vpi_timing_check_arguments_unavailable")))
    return emitOpError("timing-check limits and flags require a timing check");
  auto delays = get<metadata::VpiPrimitiveDelays>(*this);
  auto policy = get<metadata::VpiPrimitiveDelayWritePolicy>(*this);
  auto unit = get<metadata::VpiPrimitiveDelayCodeUnit>(*this);
  auto delayCorners = get<metadata::VpiPrimitiveDelayCorners>(*this);
  if (delays || policy || unit || delayCorners) {
    using namespace talos::reflection;
    if (anchorKind != Kind::Gate || !delays || delays.empty() ||
        delays.size() > 3 ||
        llvm::any_of(delays.asArrayRef(),
                     [](int64_t delay) { return delay < 0; }))
      return emitOpError("primitive delays require nonnegative gate timing");
    if (bool(policy) != bool(unit))
      return emitOpError(
          "primitive write policy requires an executable gate actor");
    if (policy &&
        (!policy.getType().isSignlessInteger(32) ||
         !(policy.getUInt() & timingCheckWritePhaseMask) ||
         (policy.getUInt() &
          ~(timingCheckWritePhaseMask | timingCheckWriteAllCorners)) ||
         !unit.getType().isSignlessInteger(64) || unit.getValue().isNegative()))
      return emitOpError("invalid primitive delay write policy");
    if (auto banks = delayCorners) {
      if (banks.size() != 1 + 3 * delays.size() || banks[0] < 0 ||
          banks[0] > 2 ||
          llvm::any_of(banks.asArrayRef().drop_front(),
                       [](int64_t x) { return x < 0; }) ||
          banks.asArrayRef().slice(1 + banks[0] * delays.size(),
                                   delays.size()) != delays.asArrayRef() ||
          (policy && ((policy.getUInt() & timingCheckWritePhaseMask) >>
                      timingCheckWritePhaseShift) != uint64_t(banks[0] + 1)))
        return emitOpError(
            "primitive delay corners disagree with the active bank");
    } else if (policy && (policy.getUInt() & timingCheckWriteAllCorners)) {
      return emitOpError(
          "alternate primitive delay writes require retained corners");
    }
  }
  const bool primitive = anchorKind == Kind::Gate ||
                         anchorKind == Kind::Switch || anchorKind == Kind::Udp;
  const bool udpDefinition = anchorKind == Kind::UdpDefn;
  const bool udpChild =
      anchorKind == Kind::TableEntry || anchorKind == Kind::Initial;
  auto udpRow = get<metadata::VpiUdpRow>(*this);
  if (bool(udpRow) != (anchorKind == Kind::TableEntry) ||
      (udpRow && (udpRow.empty() || udpRow.size() > INT32_MAX)))
    return emitOpError("UDP table entry requires its authored symbol row");
  if (udpDefinition || udpChild)
    if (!getHierarchicalName().empty() || !getDebugName().empty() ||
        getBackingAttr() || getVpiTypeAttr() || getImmutableValueAttr() ||
        getEnclosingScopeId() || bool(getParentAttr()) != udpChild)
      return emitOpError("invalid UDP definition or lexical child anchor");
  const bool sourceExpression =
      anchorKind == Kind::Constant || anchorKind == Kind::Operation;
  bool propertyOccurrence =
      anchorKind == Kind::PropertySpec || anchorKind == Kind::PropertyInst;
  const bool assertionFormal = reflection::isVPIAssertionFormal(getVpiKind());
  const bool assertionLocal = isVPIAssertionLocal(*this);
  if (anchorKind == Kind::Attribute) {
    if (!getHierarchicalName().empty() || getDebugName().empty() ||
        getDebugName().contains('\0') || getParentAttr() || getBackingAttr() ||
        !getVpiTypeAttr() || !getImmutableValueAttr() ||
        reflectionDefinitionLoc(*this))
      return emitOpError(
          "attribute requires a local name and typed immutable value");
    if (auto properties = reflectionProperties(*this))
      for (Attribute entry : properties.getProperties())
        if (cast<VPIPropertyAttr>(entry).getSelector().getInt() != 55)
          return emitOpError(
              "attribute name and definition location use the anchor");
  } else if (anchorKind == Kind::ClockingIODecl) {
    if (!getHierarchicalName().empty() || getDebugName().empty() ||
        !getParentAttr() || getBackingAttr())
      return emitOpError("clocking IO requires an exact owner and local name");
    auto properties = reflectionProperties(*this);
    if (!properties ||
        !llvm::any_of(properties.getProperties(), [](Attribute attr) {
          return cast<VPIPropertyAttr>(attr).getSelector().getInt() == 20;
        }))
      return emitOpError("clocking IO requires its source direction");
  } else if (assertionFormal || assertionLocal) {
    if (!getHierarchicalName().empty() || getDebugName().empty() ||
        !getParentAttr() || getBackingAttr())
      return emitOpError("assertion declaration member requires an exact owner "
                         "and local name");
  } else if (anchorKind == Kind::Tchk || anchorKind == Kind::TchkTerm) {
    if (!getHierarchicalName().empty() || !getDebugName().empty() ||
        !getParentAttr() || getBackingAttr() || getVpiTypeAttr() ||
        getImmutableValueAttr())
      return emitOpError(
          "timing-check inventory requires unnamed lexical ownership");
    auto properties = reflectionProperties(*this);
    if (!properties || properties.getProperties().size() != 1)
      return emitOpError("timing-check inventory requires its fixed property");
    auto property = cast<VPIPropertyAttr>(properties.getProperties()[0]);
    auto value = dyn_cast<IntegerAttr>(property.getValue());
    if (!value || !value.getType().isSignlessInteger(32))
      return emitOpError("timing-check property must be an i32");
    if (anchorKind == Kind::TchkTerm) {
      if (property.getSelector().getInt() != 36 ||
          value.getUInt() > reflection::timingCheckEdgeMask)
        return emitOpError("invalid timing-check terminal edge");
    } else {
      auto layout = reflection::vpiTimingCheckLayout(value.getUInt());
      if (property.getSelector().getInt() != 38 || !layout)
        return emitOpError("invalid timing-check type");
      if ((*this)->hasAttr("vpi_timing_check_arguments_unavailable") &&
          (!(*this)->hasAttrOfType<UnitAttr>(
               "vpi_timing_check_arguments_unavailable") ||
           hasNotifier))
        return emitOpError("invalid unavailable timing-check arguments");
      size_t count = layout->limits;
      if (limits && limits.asArrayRef().size() != count)
        return emitOpError(
            "effective timing-check limits have the wrong arity");
      if (auto bits = timingPolicy) {
        using namespace talos::reflection;
        if (!bits.getType().isSignlessInteger(32) || !limits ||
            !vpiTimingCheckSupportsWrite(value.getUInt()) ||
            !(bits.getUInt() & timingCheckWritePhaseMask) ||
            (bits.getUInt() &
             ~(timingCheckWritePhaseMask | timingCheckWriteAllCorners)) ||
            getInventoryId() > UINT32_MAX / 4 ||
            llvm::any_of(limits.asArrayRef(),
                         [](int64_t limit) { return limit < 0; }))
          return emitOpError("invalid executable timing-check write policy");
        if ((bits.getUInt() & timingCheckWriteAllCorners) && !limitCorners)
          return emitOpError(
              "alternate timing writes require retained corners");
      }
      if (auto corners = limitCorners) {
        auto values = corners.asArrayRef();
        if (!limits || values.size() != 1 + 3 * count)
          return emitOpError(
              "retained timing-check corners have the wrong arity");
        if (values[0] < 0 || values[0] > 2 ||
            values.slice(1 + values[0] * count, count) != limits.asArrayRef())
          return emitOpError(
              "retained timing-check corners disagree with the active bank");
        if (auto policy = timingPolicy) {
          using namespace talos::reflection;
          if (((policy.getUInt() & timingCheckWritePhaseMask) >>
               timingCheckWritePhaseShift) != uint64_t(values[0] + 1) ||
              ((policy.getUInt() & timingCheckWriteAllCorners) &&
               llvm::any_of(values.drop_front(),
                            [](int64_t limit) { return limit < 0; })))
            return emitOpError(
                "writable timing-check policy disagrees with the banks");
        }
      }
    }
  } else if (anchorKind == Kind::ModPath || anchorKind == Kind::PathTerm) {
    if (!getHierarchicalName().empty() || !getDebugName().empty() ||
        !getParentAttr() || getBackingAttr() || getVpiTypeAttr() ||
        getImmutableValueAttr())
      return emitOpError("specify path inventory requires an unnamed lexical "
                         "owner and no value storage");
    bool path = anchorKind == Kind::ModPath;
    unsigned requiredProperties = 0;
    if (auto properties = reflectionProperties(*this))
      for (Attribute entry : properties.getProperties()) {
        auto property = cast<VPIPropertyAttr>(entry);
        uint32_t selector = property.getSelector().getInt();
        uint64_t value;
        if (auto boolean = dyn_cast<BoolAttr>(property.getValue()))
          value = boolean.getValue();
        else if (auto integer = dyn_cast<IntegerAttr>(property.getValue()))
          value = integer.getUInt();
        else
          return emitOpError(
              "specify path property must be an integer or Boolean");
        if (!(path ? reflection::validModulePathProperty(selector, value)
                   : reflection::validPathTermProperty(selector, value)))
          return emitOpError("invalid specify path property");
        requiredProperties += selector != 71; // False ifnone may be omitted.
      }
    if (requiredProperties != (path ? 3u : 2u))
      return emitOpError("specify path inventory is missing fixed properties");
  } else if (anchorKind == Kind::IODecl || anchorKind == Kind::InterfaceTfDecl) {
    if (!getHierarchicalName().empty() || !getParentAttr() || getBackingAttr() ||
        (anchorKind == Kind::IODecl) == getDebugName().empty())
      return emitOpError("requires a lexical declaration with its public name only");
  } else if (anchorKind == Kind::DefParam) {
    if (!getHierarchicalName().empty() || !getDebugName().empty() ||
        !getParentAttr() || getBackingAttr())
      return emitOpError("defparam requires an unnamed lexical occurrence");
  } else if (sourceExpression || anchorKind == Kind::PrimTerm ||
             propertyOccurrence) {
    if (!getHierarchicalName().empty() || !getDebugName().empty() ||
        (!getParentAttr() && !statementOwner) || getBackingAttr())
      return emitOpError(
          propertyOccurrence
              ? "property requires unnamed immutable ownership"
              : "source expression or primitive terminal requires "
                "unnamed immutable ownership");
  } else if (getHierarchicalName().empty() && !udpDefinition && !udpChild) {
    // IEEE 1800-2023 28.3 and 37.35. A scalar primitive can be discovered
    // by its owner even when the source supplies no name.
    // IEEE 1800-2023 14.3 and 37.48 allow unnamed clocking declarations.
    const bool assertion = reflection::vpiObjectSetContains(
        reflection::VPIObjectSetID::ConcurrentAssertionObjects, getVpiKind());
    if ((!primitive && !assertion && anchorKind != Kind::ClockingBlock) ||
        !getDebugName().empty() || !getParentAttr() || getMemberIndicesAttr())
      return emitOpError("requires a nonempty source hierarchy name");
  }
  if (anchorKind == Kind::Parameter || anchorKind == Kind::SpecParam ||
      anchorKind == Kind::Task || anchorKind == Kind::Function)
    if (auto properties = reflectionProperties(*this))
      for (Attribute attribute : properties.getProperties()) {
        auto property = cast<VPIPropertyAttr>(attribute);
        if (property.getSelector().getValue().getZExtValue() == 2 &&
            property.getValue() != getDebugNameAttr())
          return emitOpError(
              "Name property must equal its exact declaration name");
      }
  if (getClassMethodAttr() && anchorKind != Kind::Task &&
      anchorKind != Kind::Function)
    return emitOpError("class_method requires a task or function anchor");
  if (getClassMethodAttr() && getDebugName().empty())
    return emitOpError("class_method requires a nonempty declaration name");
  if (anchorKind == Kind::Modport &&
      (!getParentAttr() || getDebugName().empty()))
    return emitOpError(
        "modport requires an interface parent and a nonempty declaration name");
  if (anchorKind == Kind::Constraint &&
      (!getParentAttr() || getDebugName().empty()))
    return emitOpError("constraint requires a named class-owned declaration");
  if (failed(verifyFixedReflection(*this, getVpiKind(),
                                   reflectionProperties(*this),
                                   reflectionDefinitionLoc(*this))))
    return failure();
  bool dataVariable = reflection::vpiObjectSetContains(
      reflection::VPIObjectSetID::DataVariableObjects, getVpiKind());
  switch (anchorKind) {
  case Kind::Module:
  case Kind::Interface:
  case Kind::Modport:
  case Kind::Program:
  case Kind::Package:
  case Kind::ClassDefn:
  case Kind::Extends:
  case Kind::Constraint:
  case Kind::Task:
  case Kind::Function:
  case Kind::ClockingBlock:
  case Kind::ClockingIODecl:
  case Kind::IODecl:
  case Kind::InterfaceTfDecl:
  case Kind::RefObj:
  case Kind::GenScope:
  case Kind::PropertyDecl:
  case Kind::PropertySpec:
  case Kind::PropertyInst:
  case Kind::PropFormalDecl:
  case Kind::SeqFormalDecl:
  case Kind::SequenceDecl:
  case Kind::LetDecl:
  case Kind::ModuleArray:
  case Kind::InterfaceArray:
  case Kind::ProgramArray:
  case Kind::GateArray:
  case Kind::SwitchArray:
  case Kind::UdpArray:
  case Kind::NamedEventArray:
  case Kind::GenScopeArray:
  case Kind::InterconnectArray:
  case Kind::InterconnectNet:
  case Kind::Gate:
  case Kind::Switch:
  case Kind::Udp:
  case Kind::UdpDefn:
  case Kind::TableEntry:
  case Kind::Initial:
  case Kind::PrimTerm:
  case Kind::ModPath:
  case Kind::PathTerm:
  case Kind::Tchk:
  case Kind::TchkTerm:
  case Kind::NamedEvent:
  case Kind::Parameter:
  case Kind::DefParam:
  case Kind::SpecParam:
  case Kind::Attribute:
  case Kind::TypeParameter:
  case Kind::Constant:
  case Kind::Operation:
  case Kind::Assert:
  case Kind::Assume:
  case Kind::Cover:
  case Kind::Restrict:
    break;
  default:
    if (assertionLocal ||
        (dataVariable && getBackingAttr() &&
         getBackingAttr().getKind() == VPIObjectBackingKind::Storage))
      break;
    return emitOpError("kind cannot be a persistent lexical source anchor");
  }
  if ((primitive || udpDefinition) != bool(getPrimitiveInputCountAttr()))
    return emitOpError(
        primitive ? "scalar primitive anchor requires an input count"
                  : "primitive_input_count requires a scalar primitive");
  if (getPrimitiveInputCount() && *getPrimitiveInputCount() > UINT32_MAX)
    return emitOpError("primitive input count exceeds the reflection encoding");
  if (getIsCompilationUnitAttr() &&
      getVpiKind() != static_cast<uint32_t>(reflection::VPIObjectKind::Package))
    return emitOpError("compilation-unit anchor must have vpiPackage kind");
  if (getIsCompilationUnitAttr())
    if (auto properties = reflectionProperties(*this))
      for (auto property :
           properties.getProperties().getAsRange<VPIPropertyAttr>())
        if (property.getSelector().getInt() == 13)
          return emitOpError(
              "compilation units have no single default net type");
  if (getIsCompilationUnitAttr() && getParentAttr())
    return emitOpError("compilation-unit anchor cannot have a lexical parent");
  if (getParentAttr() &&
      getParentAttr() == FlatSymbolRefAttr::get(getSymNameAttr()))
    return emitOpError("cannot be its own lexical parent");
  if (VPIObjectBackingAttr backing = getBackingAttr()) {
    switch (backing.getKind()) {
    case VPIObjectBackingKind::Scope:
      if (anchorKind != Kind::Module && anchorKind != Kind::Interface &&
          anchorKind != Kind::Program)
        return emitOpError(
            "scope backing requires a module, interface, or program anchor");
      break;
    case VPIObjectBackingKind::Class:
      if (anchorKind != Kind::ClassDefn)
        return emitOpError("class backing requires a class-definition anchor");
      break;
    case VPIObjectBackingKind::CodeUnit:
      if (anchorKind != Kind::Task && anchorKind != Kind::Function)
        return emitOpError(
            "code-unit backing requires a task or function anchor");
      break;
    case VPIObjectBackingKind::Storage:
      if (anchorKind != Kind::NamedEvent && !dataVariable)
        return emitOpError(
            "storage backing requires a named event or a data variable");
      break;
    case VPIObjectBackingKind::Net:
      if (anchorKind != Kind::InterconnectNet)
        return emitOpError("net backing requires an interconnect-net anchor");
      break;
    }
  } else {
    if (anchorKind == Kind::Module || anchorKind == Kind::Interface ||
        anchorKind == Kind::Program)
      return emitOpError(
          "module, interface, and program anchors require scope backing");
  }
  if (anchorKind == Kind::InterconnectNet &&
      (!getBackingAttr() ||
       getBackingAttr().getKind() != VPIObjectBackingKind::Net))
    return emitOpError("interconnect-net anchor requires a net backing");
  const bool hasVPIType = static_cast<bool>(getVpiTypeAttr());
  const bool hasImmutableValue = static_cast<bool>(getImmutableValueAttr());
  if (getUnresolvedValueParameterAttr() &&
      (anchorKind != Kind::Parameter || hasVPIType || hasImmutableValue ||
       getBackingAttr() || !getParentAttr()))
    return emitOpError("unresolved value parameter requires a lexical owner "
                       "and no effective payload");
  if (anchorKind == Kind::PrimTerm) {
    if (hasVPIType || hasImmutableValue || getOwnerOrdinal() > INT32_MAX)
      return emitOpError(
          "primitive terminal requires no payload and an encodable index");
    IntegerAttr direction;
    if (auto properties = reflectionProperties(*this))
      for (Attribute attribute : properties.getProperties()) {
        auto property = cast<VPIPropertyAttr>(attribute);
        uint64_t selector = property.getSelector().getValue().getZExtValue();
        if (selector == 20)
          direction = dyn_cast<IntegerAttr>(property.getValue());
      }
    if (!direction || direction.getInt() < 1 || direction.getInt() > 3)
      return emitOpError("primitive terminal requires exact input/output/inout "
                         "direction and owner index");
  }
  if (anchorKind == Kind::Constant && !hasImmutableValue)
    return emitOpError("source constant requires an exact immutable value");
  if (anchorKind == Kind::SpecParam &&
      (!hasImmutableValue || !getParentAttr() || getDebugName().empty()))
    return emitOpError(
        "specparam requires its name, instance, and exact elaborated value");
  if (anchorKind == Kind::Operation && (hasVPIType || hasImmutableValue))
    return emitOpError(
        "unbound source expression cannot carry an effective payload");
  if (anchorKind == Kind::Operation || anchorKind == Kind::Constant) {
    VPIPropertySetAttr properties = reflectionProperties(*this);
    IntegerAttr classification;
    if (properties)
      for (Attribute attribute : properties.getProperties()) {
        auto property = cast<VPIPropertyAttr>(attribute);
        if (property.getSelector().getValue().getZExtValue() ==
            (anchorKind == Kind::Operation ? 39 : 40))
          classification = dyn_cast<IntegerAttr>(property.getValue());
      }
    if (!classification || classification.getValue().isNegative())
      return emitOpError("source expression requires an exact operator or "
                         "constant classification");
    uint64_t value = classification.getValue().getZExtValue();
    if (anchorKind == Kind::Operation &&
        (value > UINT32_MAX || value == 67 ||
         !reflection::findVPISourceOperator(value)))
      return emitOpError(
          "source operation has an unsupported operator classification");
    if (anchorKind == Kind::Constant && value != 7)
      return emitOpError(
          "source packed constant requires integer constant classification");
  }
  if (getUnresolvedTypeParameterAttr() &&
      (anchorKind != Kind::TypeParameter || hasVPIType || hasImmutableValue ||
       getBackingAttr() || !getParentAttr()))
    return emitOpError("unresolved type parameter requires a lexical owner and "
                       "no effective payload");
  if (anchorKind == Kind::TypeParameter &&
      ((!hasVPIType && !getUnresolvedTypeParameterAttr()) || hasImmutableValue))
    return emitOpError(
        "type parameter requires a source type and no immutable value");
  if (getUnavailableDefaultAttr() &&
      ((anchorKind != Kind::Parameter && anchorKind != Kind::TypeParameter) ||
       getUnavailableDefaultAttr().getValue().empty()))
    return emitOpError("unavailable default requires a parameter and nonempty "
                       "original syntax");
  if (assertionFormal &&
      (hasImmutableValue ||
       (hasVPIType && getVpiTypeAttr().getKind() == VPITypeKind::Untyped)))
    return emitOpError("assertion formal requires a concrete typespec or no "
                       "typespec, without a value");
  if (assertionLocal) {
    auto typespec =
        hasVPIType ? vpiKindForTypespec(getVpiTypeAttr()) : std::nullopt;
    const auto *variable =
        typespec
            ? reflection::findVPIIndexedTypeResult(
                  reflection::VPIIndexedAccessKind::VariableElement, *typespec)
            : nullptr;
    if (!variable || variable->resultType != getVpiKind() || hasImmutableValue)
      return emitOpError("assertion local requires its exact declared type");
  }
  auto ioDirection = get<metadata::VpiIODirection>(*this);
  if (anchorKind == Kind::IODecl) {
    if (!ioDirection || !getParentAttr() || !hasVPIType || hasImmutableValue ||
        getBackingAttr())
      return emitOpError("IO declaration requires its owner, source type, "
                         "and direction");
  } else if (ioDirection) {
    return emitOpError("IO direction requires an IO declaration anchor");
  }
  if (anchorKind != Kind::TypeParameter && anchorKind != Kind::IODecl &&
      !assertionFormal && !assertionLocal && hasVPIType != hasImmutableValue)
    return emitOpError(
        "immutable source type and value must be present together");
  if (getHasExplicitParameterRangeAttr() && anchorKind != Kind::Parameter)
    return emitOpError(
        "explicit parameter range marker requires a parameter anchor");
  if (getHasExplicitParameterRangeAttr() && !hasImmutableValue)
    return emitOpError(
        "explicit parameter range marker requires immutable type and value");
  if (hasImmutableValue) {
    if (anchorKind != Kind::Parameter && anchorKind != Kind::SpecParam &&
        anchorKind != Kind::Constant && anchorKind != Kind::Attribute)
      return emitOpError("immutable value is supported only on parameters, "
                         "constants and attributes");
    FrozenConstantAttr value = getImmutableValueAttr();
    if (anchorKind == Kind::Constant) {
      auto type = getVpiTypeAttr();
      if (!type.getChildren().empty() ||
          (type.getTypedefAliases() && !type.getTypedefAliases().empty()))
        return emitOpError("source integer literal requires an unaliased "
                           "scalar integral type");
      switch (type.getKind()) {
      case VPITypeKind::GenericIntegral:
      case VPITypeKind::Bit:
      case VPITypeKind::Logic:
      case VPITypeKind::Reg:
      case VPITypeKind::Byte:
      case VPITypeKind::ShortInt:
      case VPITypeKind::Int:
      case VPITypeKind::LongInt:
      case VPITypeKind::Integer:
      case VPITypeKind::Time:
        break;
      default:
        return emitOpError("source integer literal requires an unaliased "
                           "scalar integral type");
      }
    }
    bool scalar =
        (anchorKind == Kind::Attribute || anchorKind == Kind::SpecParam) &&
        isa<FloatType, StringType>(value.getType());
    if (!scalar && !getPackedScalarType(value.getType()))
      return emitOpError("immutable parameter requires a fixed packed value");
    if (value.getIsSigned() != getVpiTypeAttr().getIsSigned())
      return emitOpError(
          "immutable parameter value and VPI type signedness must agree");
    auto emit = [&] { return emitOpError(); };
    if (failed(verifyVPITypeSemantics(emit, value.getType(), getVpiTypeAttr())))
      return failure();
    if (getHasExplicitParameterRangeAttr() &&
        getVpiTypeAttr().getKind() != VPITypeKind::PackedArray)
      return emitOpError(
          "explicit parameter range requires a packed-array semantic root");
  }
  if (anchorKind == Kind::InterconnectArray && !hasNetSubtype(*this, 16))
    return emitOpError("interconnect-array requires vpiInterconnect subtype");
  DenseI64ArrayAttr rangesAttr = getIndexRangesAttr();
  DenseI64ArrayAttr dimensionFlagsAttr = getIndexDimensionFlagsAttr();
  DenseI64ArrayAttr sparseAttr = getSparseIndicesAttr();
  ArrayRef<int64_t> ranges =
      rangesAttr ? rangesAttr.asArrayRef() : ArrayRef<int64_t>{};
  ArrayRef<int64_t> sparse =
      sparseAttr ? sparseAttr.asArrayRef() : ArrayRef<int64_t>{};
  bool fixedArray =
      anchorKind == Kind::ModuleArray || anchorKind == Kind::InterfaceArray ||
      anchorKind == Kind::ProgramArray || anchorKind == Kind::GateArray ||
      anchorKind == Kind::SwitchArray || anchorKind == Kind::UdpArray ||
      anchorKind == Kind::NamedEventArray ||
      anchorKind == Kind::InterconnectArray;
  if (rangesAttr && sparseAttr)
    return emitOpError("VPI array cannot be both fixed and sparse");
  if (rangesAttr && !fixedArray)
    return emitOpError("index_ranges is only valid on a fixed array anchor");
  if (rangesAttr && ranges.size() % 2 != 0)
    return emitOpError(
        "index_ranges requires left/right pairs on a fixed array anchor");
  if (fixedArray && (!rangesAttr || ranges.empty()))
    return emitOpError("fixed VPI array requires nonempty index_ranges");
  if (anchorKind == Kind::InterconnectArray && !dimensionFlagsAttr)
    return emitOpError("interconnect-array requires index dimension flags");
  if (anchorKind != Kind::InterconnectArray && dimensionFlagsAttr)
    return emitOpError(
        "index_dimension_flags is only valid on an interconnect-array anchor");
  if (dimensionFlagsAttr) {
    ArrayRef<int64_t> flags = dimensionFlagsAttr.asArrayRef();
    if (!rangesAttr || flags.size() * 2 != ranges.size())
      return emitOpError(
          "index_dimension_flags must have one entry per index range");
    if (llvm::any_of(flags,
                     [](int64_t flag) { return flag != 0 && flag != 1; }))
      return emitOpError("index dimension flags must be zero or one");
  }
  if (sparseAttr && dimensionFlagsAttr)
    return emitOpError("sparse VPI arrays cannot carry fixed-dimension flags");
  if (sparseAttr && anchorKind != Kind::GenScopeArray)
    return emitOpError(
        "sparse_indices is only valid on a generate-scope array anchor");
  if (anchorKind == Kind::GenScopeArray && !sparseAttr)
    return emitOpError("generate-scope array requires sparse_indices");
  if ((anchorKind == Kind::GateArray || anchorKind == Kind::SwitchArray ||
       anchorKind == Kind::UdpArray) &&
      ranges.size() != 2)
    return emitOpError("primitive VPI array must be one-dimensional");
  uint64_t elements = 1;
  for (size_t offset = 0; offset != ranges.size(); offset += 2) {
    uint64_t distance = ranges[offset] >= ranges[offset + 1]
                            ? static_cast<uint64_t>(ranges[offset]) -
                                  static_cast<uint64_t>(ranges[offset + 1])
                            : static_cast<uint64_t>(ranges[offset + 1]) -
                                  static_cast<uint64_t>(ranges[offset]);
    if (distance == UINT64_MAX || distance + 1 > UINT32_MAX ||
        elements > UINT32_MAX / (distance + 1))
      return emitOpError("fixed VPI array shape exceeds relation encoding");
    elements *= distance + 1;
  }
  llvm::DenseSet<int64_t> sparseSet;
  for (int64_t index : sparse)
    if (!sparseSet.insert(index).second)
      return emitOpError("sparse_indices contains a duplicate index");
  if (getMemberIndicesAttr() &&
      ((fixedArray && anchorKind != Kind::InterconnectArray) ||
       anchorKind == Kind::GenScopeArray))
    return emitOpError("array aggregates cannot carry member_indices");
  return success();
}

Operation *lookupVPILexicalOwner(Operation *from, FlatSymbolRefAttr reference,
                                 SymbolTableCollection &symbolTable) {
  Operation *owner = symbolTable.lookupNearestSymbolFrom(from, reference);
  if (isa_and_nonnull<SimVPIObjectAnchorOp, SimVPIClassParameterAssignDeclOp>(
          owner))
    return owner;
  auto typespec = dyn_cast_or_null<SimVPITypespecDeclOp>(owner);
  return typespec && (typespec.getOrigin() ==
                          VPITypespecOrigin::ClassSpecialization ||
                      typespec.getOrigin() == VPITypespecOrigin::BuiltinClass)
             ? owner
             : nullptr;
}

static uint32_t getVPILexicalOwnerKind(Operation *owner) {
  if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(owner))
    return anchor.getVpiKind();
  return static_cast<uint32_t>(isa<SimVPIClassParameterAssignDeclOp>(owner)
                                   ? reflection::VPIObjectKind::ParamAssign
                                   : reflection::VPIObjectKind::ClassTypespec);
}

static uint64_t getVPILexicalOwnerScope(Operation *owner) {
  if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(owner))
    return anchor.getEnclosingScopeId();
  if (auto assignment = dyn_cast<SimVPIClassParameterAssignDeclOp>(owner))
    return assignment.getScopeId();
  return cast<SimVPITypespecDeclOp>(owner).getScopeId();
}

LogicalResult
SimVPIObjectAnchorOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (FlatSymbolRefAttr parent = getParentAttr()) {
    Operation *owner = lookupVPILexicalOwner(*this, parent, symbolTable);
    if (!owner)
      return emitOpError("references an unknown VPI parent anchor");
    auto target = dyn_cast<SimVPIObjectAnchorOp>(owner);
    using Kind = reflection::VPIObjectKind;
    Kind childKind = static_cast<Kind>(getVpiKind());
    Kind parentKind = static_cast<Kind>(getVPILexicalOwnerKind(owner));
    const bool assertionLocal = isVPIAssertionLocal(*this);
    if ((childKind == Kind::Constant || childKind == Kind::Operation ||
         childKind == Kind::PrimTerm || childKind == Kind::PropertySpec ||
         childKind == Kind::PropertyInst || childKind == Kind::ClockingIODecl ||
         reflection::isVPIAssertionFormal(getVpiKind()) || assertionLocal) &&
        getEnclosingScopeId() != getVPILexicalOwnerScope(owner))
      return emitOpError("source expression scope must match its exact owner");
    if (getUnresolvedValueParameterAttr() && parentKind != Kind::ClassDefn)
      return emitOpError("unresolved value parameter requires a lexical class "
                         "definition owner");
    if (getUnresolvedTypeParameterAttr() && parentKind != Kind::ClassDefn)
      return emitOpError("unresolved type parameter requires a lexical class "
                         "definition owner");
    bool parentFixedArray =
        parentKind == Kind::ModuleArray || parentKind == Kind::InterfaceArray ||
        parentKind == Kind::ProgramArray || parentKind == Kind::GateArray ||
        parentKind == Kind::SwitchArray || parentKind == Kind::UdpArray ||
        parentKind == Kind::NamedEventArray ||
        parentKind == Kind::InterconnectArray;
    DenseI64ArrayAttr memberAttr = getMemberIndicesAttr();
    ArrayRef<int64_t> member =
        memberAttr ? memberAttr.asArrayRef() : ArrayRef<int64_t>{};
    if (parentFixedArray) {
      DenseI64ArrayAttr rangesAttr = target.getIndexRangesAttr();
      if (!rangesAttr)
        return emitOpError("fixed-array parent has no index_ranges");
      ArrayRef<int64_t> ranges = rangesAttr.asArrayRef();
      size_t expectedRank = ranges.size() / 2;
      if (member.size() != expectedRank)
        return emitOpError(
            "fixed-array child member_indices rank does not match parent");
      for (size_t dimension = 0; dimension != member.size(); ++dimension) {
        int64_t left = ranges[dimension * 2];
        int64_t right = ranges[dimension * 2 + 1];
        if (member[dimension] < std::min(left, right) ||
            member[dimension] > std::max(left, right))
          return emitOpError(
              "fixed-array child member index is outside parent range");
      }
    } else if (parentKind == Kind::GenScopeArray) {
      DenseI64ArrayAttr sparseAttr = target.getSparseIndicesAttr();
      if (!sparseAttr || member.size() != 1 ||
          !llvm::is_contained(sparseAttr.asArrayRef(), member.front()))
        return emitOpError(
            "generate-array child member index is absent from parent");
    } else if (memberAttr) {
      return emitOpError(
          "member_indices requires a fixed or generate array parent");
    }
    auto isDesignScope = [](Kind kind) {
      return kind == Kind::Module || kind == Kind::Interface ||
             kind == Kind::Program;
    };
    auto isDeclarationScope = [&](Kind kind) {
      return isDesignScope(kind) || kind == Kind::Package ||
             kind == Kind::ClassDefn || kind == Kind::ClassTypespec ||
             kind == Kind::Task || kind == Kind::Function ||
             kind == Kind::GenScope;
    };
    bool legal = false;
    switch (childKind) {
    case Kind::Constant:
    case Kind::Operation:
      legal = parentKind == Kind::Parameter || parentKind == Kind::Operation ||
              parentKind == Kind::ParamAssign;
      break;
    case Kind::Module:
    case Kind::Interface:
    case Kind::Program:
      legal = isDesignScope(parentKind) || parentKind == Kind::GenScope ||
              (childKind == Kind::Module && parentKind == Kind::ModuleArray) ||
              (childKind == Kind::Interface &&
               parentKind == Kind::InterfaceArray) ||
              (childKind == Kind::Program && parentKind == Kind::ProgramArray);
      break;
    case Kind::ClassDefn:
    case Kind::Task:
    case Kind::Function:
      legal = isDeclarationScope(parentKind);
      break;
    case Kind::Extends:
      legal = parentKind == Kind::ClassDefn;
      break;
    case Kind::Modport: {
      auto interface = dyn_cast<SimVPIObjectAnchorOp>(owner);
      legal =
          parentKind == Kind::Interface && interface &&
          interface.getBackingAttr() &&
          interface.getBackingAttr().getKind() == VPIObjectBackingKind::Scope &&
          interface.getBackingAttr().getId().getValue().getZExtValue() ==
              getEnclosingScopeId();
      break;
    }
    case Kind::Constraint:
      legal =
          parentKind == Kind::ClassDefn || parentKind == Kind::ClassTypespec;
      break;
    case Kind::PropFormalDecl:
      legal = parentKind == Kind::PropertyDecl;
      break;
    case Kind::SeqFormalDecl:
      legal = parentKind == Kind::SequenceDecl || parentKind == Kind::LetDecl;
      break;
    case Kind::PropertySpec:
    case Kind::PropertyInst:
      legal = isa<SimVPIObjectAnchorOp>(owner) &&
              (reflection::vpiObjectSetContains(
                   reflection::VPIObjectSetID::ConcurrentAssertionObjects,
                   uint32_t(parentKind)) ||
               (childKind == Kind::PropertySpec &&
                parentKind == Kind::PropertyDecl) ||
               (childKind == Kind::PropertyInst &&
                parentKind == Kind::PropertySpec));
      if (getOwnerOrdinal() != 0)
        return emitOpError("property occurrence requires the owner's singular "
                           "property slot");
      break;
    case Kind::PropertyDecl:
    case Kind::SequenceDecl:
    case Kind::LetDecl:
      legal =
          isDeclarationScope(parentKind) || parentKind == Kind::ClockingBlock;
      break;
    case Kind::Parameter:
    case Kind::TypeParameter:
      legal = isDeclarationScope(parentKind);
      break;
    case Kind::SpecParam:
      legal = (parentKind == Kind::Module || parentKind == Kind::Interface) &&
              getEnclosingScopeId() == getVPILexicalOwnerScope(owner);
      break;
    case Kind::DefParam:
      legal = (isDesignScope(parentKind) || parentKind == Kind::GenScope) &&
              getEnclosingScopeId() == getVPILexicalOwnerScope(owner);
      break;
    case Kind::ClockingBlock:
      legal = isDesignScope(parentKind) || parentKind == Kind::GenScope;
      break;
    case Kind::ClockingIODecl:
      legal = parentKind == Kind::ClockingBlock;
      break;
    case Kind::IODecl:
      legal = parentKind == Kind::Modport || parentKind == Kind::Task ||
              parentKind == Kind::Function || parentKind == Kind::UdpDefn;
      break;
    case Kind::TableEntry:
    case Kind::Initial:
      legal = parentKind == Kind::UdpDefn;
      break;
    case Kind::InterfaceTfDecl:
      legal = parentKind == Kind::Interface;
      break;
    case Kind::RefObj:
      legal = parentKind == Kind::IODecl;
      break;
    // IEEE 1800-2023 39.3.1: a named concurrent assertion belongs to the
    // module, interface, program or generate scope that declares it.
    case Kind::Assert:
    case Kind::Assume:
    case Kind::Cover:
    case Kind::Restrict:
      legal = isDesignScope(parentKind) || parentKind == Kind::GenScope;
      break;
    case Kind::GenScope:
      legal = isDesignScope(parentKind) || parentKind == Kind::GenScope ||
              parentKind == Kind::GenScopeArray;
      break;
    case Kind::GenScopeArray:
      // IEEE 1800-2023 37.85. The lexical owner and the enclosing scope
      // jointly represent the array's forward and reverse relations.
      legal = isDesignScope(parentKind) || parentKind == Kind::GenScope;
      if (legal && getEnclosingScopeId() != getVPILexicalOwnerScope(owner))
        return emitOpError("generate array scope must match its lexical owner");
      break;
    case Kind::PrimTerm:
      legal = parentKind == Kind::Gate || parentKind == Kind::Switch ||
              parentKind == Kind::Udp;
      break;
    case Kind::ModPath:
      legal = parentKind == Kind::Module || parentKind == Kind::Interface;
      if (legal &&
          (!target.getBackingAttr() ||
           target.getBackingAttr().getKind() != VPIObjectBackingKind::Scope ||
           getEnclosingScopeId() != target.getEnclosingScopeId()))
        return emitOpError("specify path scope must match the owning instance");
      break;
    case Kind::PathTerm:
      legal = parentKind == Kind::ModPath;
      if (legal && getEnclosingScopeId() != target.getEnclosingScopeId())
        return emitOpError("path term scope must match its module path");
      break;
    case Kind::Tchk:
      legal = parentKind == Kind::Module;
      if (legal &&
          (!target.getBackingAttr() ||
           target.getBackingAttr().getKind() != VPIObjectBackingKind::Scope ||
           getEnclosingScopeId() != target.getEnclosingScopeId()))
        return emitOpError("timing check scope must match the owning module");
      break;
    case Kind::TchkTerm:
      legal = parentKind == Kind::Tchk;
      if (legal && getEnclosingScopeId() != target.getEnclosingScopeId())
        return emitOpError("timing-check terminal scope must match its check");
      break;
    case Kind::Gate:
      legal = parentKind == Kind::GateArray || isDeclarationScope(parentKind);
      break;
    case Kind::Switch:
      legal = parentKind == Kind::SwitchArray || isDeclarationScope(parentKind);
      break;
    case Kind::Udp:
      legal = parentKind == Kind::UdpArray || isDeclarationScope(parentKind);
      break;
    case Kind::NamedEvent:
      legal =
          parentKind == Kind::NamedEventArray || isDeclarationScope(parentKind);
      break;
    case Kind::InterconnectNet:
      legal = parentKind == Kind::InterconnectArray ||
              isDeclarationScope(parentKind);
      break;
    case Kind::ModuleArray:
    case Kind::InterfaceArray:
    case Kind::ProgramArray:
    case Kind::GateArray:
    case Kind::SwitchArray:
    case Kind::UdpArray:
    case Kind::NamedEventArray:
      legal = isDeclarationScope(parentKind);
      break;
    case Kind::InterconnectArray:
      legal = isDeclarationScope(parentKind) ||
              parentKind == Kind::InterconnectArray;
      break;
    case Kind::Package:
      // Compilation units use the vpiPackage kind internally so that they
      // can own declarations without manufacturing a fake vpiModule.  A
      // source package may therefore be nested under that wrapper, but
      // packages cannot otherwise be nested.
      legal = parentKind == Kind::Package && target.getIsCompilationUnitAttr();
      break;
    default:
      if (!reflection::vpiObjectSetContains(
              reflection::VPIObjectSetID::DataVariableObjects, getVpiKind()))
        return emitOpError("kind cannot be a persistent lexical source anchor");
      if (assertionLocal) {
        legal = parentKind == Kind::PropertyDecl ||
                parentKind == Kind::SequenceDecl;
        break;
      }
      if ((parentKind != Kind::Package && parentKind != Kind::GenScope) ||
          getVPILexicalOwnerScope(owner) != getEnclosingScopeId())
        return emitOpError("variable storage anchor requires a package or "
                           "generate owner in its enclosing scope");
      legal = true;
      break;
    }
    if (!legal)
      return emitOpError("has an illegal lexical parent kind: child ")
             << getVpiKind() << ", parent " << getVPILexicalOwnerKind(owner);
  } else {
    using Kind = reflection::VPIObjectKind;
    Kind kind = static_cast<Kind>(getVpiKind());
    if (kind != Kind::Package && kind != Kind::Module &&
        kind != Kind::Interface && kind != Kind::Program &&
        kind != Kind::Attribute && kind != Kind::UdpDefn &&
        !get<metadata::VpiStatementOwner>(*this))
      return emitOpError("kind requires a lexical parent anchor");
    if (getMemberIndicesAttr())
      return emitOpError(
          "member_indices requires a fixed or generate array parent");
  }
  VPIObjectBackingAttr backing = getBackingAttr();
  if (backing && backing.getKind() == VPIObjectBackingKind::Class) {
    SimClassDeclOp target = symbolTable.lookupNearestSymbolFrom<SimClassDeclOp>(
        *this, backing.getSymbol());
    if (!target)
      return emitOpError("references an unknown backing class declaration");
  }
  if (auto methodRef =
          (*this)->getAttrOfType<FlatSymbolRefAttr>("class_method")) {
    auto method = symbolTable.lookupNearestSymbolFrom<SimClassMethodDeclOp>(
        *this, methodRef);
    if (!method)
      return emitOpError("references an unknown class method declaration");
    uint32_t expected = static_cast<uint32_t>(
        method.getIsTask() ? reflection::VPIObjectKind::Task
                           : reflection::VPIObjectKind::Function);
    if (getVpiKind() != expected)
      return emitOpError("kind does not match its class method declaration");
    Operation *owner =
        getParentAttr()
            ? lookupVPILexicalOwner(*this, getParentAttr(), symbolTable)
            : nullptr;
    if (auto typespec = dyn_cast_or_null<SimVPITypespecDeclOp>(owner))
      if (typespec.getTargetType().getSymbol() != method.getOwnerAttr())
        return emitOpError(
            "class method owner does not match its parent specialization");
  }
  return verifyFixedReflection(*this, getVpiKind(), reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimVPIBoxTypeDeclOp::verify() {
  if (getId() <= 0)
    return emitOpError("box type ID must be positive");
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("must be directly contained in a simulation design");
  auto emit = [&] { return emitOpError(); };
  if (!getElementDescriptor(getValueType()))
    return emitOpError("requires exact concrete value storage");
  return verifyVPITypeSemantics(emit, getValueType(), getVpiType());
}

LogicalResult
SimVPIBoxTypeDeclOp::verifySymbolUses(SymbolTableCollection &symbols) {
  SmallVector<VPITypeSemanticsAttr> pending{getVpiType()};
  DenseSet<Attribute> visited;
  while (!pending.empty()) {
    auto semantic = pending.pop_back_val();
    if (!visited.insert(semantic).second)
      continue;
    if (auto symbol = semantic.getSymbol();
        symbol && !symbols.lookupNearestSymbolFrom(*this, symbol))
      return emitOpError("references an unknown semantic type symbol ")
             << symbol;
    if (ArrayAttr aliases = semantic.getTypedefAliases())
      for (Attribute alias : aliases)
        if (!symbols.lookupNearestSymbolFrom<SimVPITypespecDeclOp>(
                *this, cast<SymbolRefAttr>(alias)))
          return emitOpError("references an unknown typedef symbol ") << alias;
    for (Attribute child : semantic.getChildren())
      pending.push_back(cast<VPITypeSemanticsAttr>(child));
  }
  return success();
}

LogicalResult
SimBoxBindTypeOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto descriptor = symbols.lookupNearestSymbolFrom<SimVPIBoxTypeDeclOp>(
      *this, getDescriptorAttr());
  if (!descriptor)
    return emitOpError("descriptor must name a VPI box type declaration");
  if (cast<DynamicArrayType>(getInput().getType()).getElementType() !=
      descriptor.getValueType())
    return emitOpError("input element type must exactly match the descriptor");
  return success();
}

static LogicalResult verifySourceClassInventory(Operation *op, IntegerAttr id,
                                                IntegerAttr scope) {
  if (!isa<SimDesignOp>(op->getParentOp()))
    return op->emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(op, id, "source inventory ID")) ||
      failed(verifyNonnegative(op, scope, "scope ID")))
    return failure();
  for (StringRef name :
       {"vpi_type", "target_type", "constant_value", "vpi_properties"})
    if (op->hasAttr(name))
      return op->emitOpError("source inheritance cannot carry an effective "
                             "type, value, or arbitrary properties");
  return success();
}

static LogicalResult verifySourceClassSyntax(Operation *op, StringAttr syntax) {
  if (syntax && (syntax.getValue().empty() || syntax.getValue().contains('\0')))
    return op->emitOpError("unavailable source syntax must be nonempty without "
                           "NUL bytes");
  return success();
}

static LogicalResult verifySourceClassOwner(Operation *op,
                                            FlatSymbolRefAttr reference,
                                            uint64_t scope,
                                            SymbolTableCollection &symbols) {
  auto owner =
      symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(op, reference);
  if (!owner || owner.getVpiKind() !=
                    static_cast<uint32_t>(reflection::VPIObjectKind::ClassDefn))
    return op->emitOpError("owner must be a lexical class definition");
  if (owner.getEnclosingScopeId() != scope)
    return op->emitOpError("scope ID must match the lexical class owner");
  return success();
}

LogicalResult SimVPILexicalClassTypespecDeclOp::verify() {
  if (failed(
          verifySourceClassInventory(*this, getIdAttr(), getScopeIdAttr())) ||
      failed(verifySourceClassSyntax(*this, getUnavailableParametersAttr())))
    return failure();
  if (getDebugName().empty() || getDebugName().contains('\0'))
    return emitOpError(
        "requires the exact source class name without NUL bytes");
  return success();
}

LogicalResult SimVPILexicalClassTypespecDeclOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  if (failed(
          verifySourceClassOwner(*this, getOwnerAttr(), getScopeId(), symbols)))
    return failure();
  auto definition = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getDefinitionAttr());
  if (!definition ||
      definition.getVpiKind() !=
          static_cast<uint32_t>(reflection::VPIObjectKind::ClassDefn))
    return emitOpError("definition must name a lexical class definition");
  if (getDebugName() != definition.getDebugName())
    return emitOpError("debug name must match the exact class declaration");
  if (getOwnerAttr() == getDefinitionAttr())
    return emitOpError("class cannot extend its own lexical definition");
  return success();
}

LogicalResult SimVPIClassExtendsDeclOp::verify() {
  if (failed(
          verifySourceClassInventory(*this, getIdAttr(), getScopeIdAttr())) ||
      failed(verifySourceClassSyntax(*this, getUnavailableBaseAttr())) ||
      failed(verifySourceClassSyntax(*this, getUnavailableArgumentsAttr())))
    return failure();
  if (bool(getBaseTypespecAttr()) == bool(getUnavailableBaseAttr()))
    return emitOpError(
        "requires exactly one base typespec or unavailable base");
  return success();
}

LogicalResult
SimVPIClassExtendsDeclOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (failed(
          verifySourceClassOwner(*this, getOwnerAttr(), getScopeId(), symbols)))
    return failure();
  if (auto reference = getBaseTypespecAttr()) {
    auto type =
        symbols.lookupNearestSymbolFrom<SimVPILexicalClassTypespecDeclOp>(
            *this, reference);
    if (!type || type.getOwnerAttr() != getOwnerAttr() ||
        type.getScopeId() != getScopeId())
      return emitOpError("base typespec must be the lexical type occurrence "
                         "owned by this class");
  }
  return success();
}

LogicalResult SimVPIClassParameterAssignDeclOp::verify() {
  if (failed(verifySourceClassInventory(*this, getIdAttr(), getScopeIdAttr())))
    return failure();
  if (failed(verifySourceClassSyntax(*this, getUnavailableRhsAttr())))
    return failure();
  if (getRhsAttr() && getUnavailableRhsAttr())
    return emitOpError(
        "explicit RHS and unavailable RHS are mutually exclusive");
  return verifyNonnegative(*this, getOrdinalAttr(),
                           "parameter assignment ordinal");
}

LogicalResult SimVPIClassParameterAssignDeclOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  auto owner =
      symbols.lookupNearestSymbolFrom<SimVPILexicalClassTypespecDeclOp>(
          *this, getOwnerAttr());
  if (!owner || owner.getScopeId() != getScopeId() ||
      owner.getUnavailableParametersAttr())
    return emitOpError(
        "owner must be a lexical class type with known formal assignments "
        "in the same scope");
  auto parameter = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getParameterAttr());
  using Kind = reflection::VPIObjectKind;
  if (!parameter ||
      (parameter.getVpiKind() != static_cast<uint32_t>(Kind::Parameter) &&
       parameter.getVpiKind() != static_cast<uint32_t>(Kind::TypeParameter)) ||
      parameter.getParentAttr() != owner.getDefinitionAttr())
    return emitOpError(
        "parameter must be declared in the exact base definition");
  if (auto properties = reflectionProperties(parameter))
    for (Attribute attribute : properties.getProperties()) {
      auto property = cast<VPIPropertyAttr>(attribute);
      if (property.getSelector().getValue().getZExtValue() == 70 &&
          cast<BoolAttr>(property.getValue()).getValue())
        return emitOpError(
            "local parameter cannot have a class actual assignment");
    }
  if (auto rhs = getRhsAttr()) {
    Operation *target = symbols.lookupNearestSymbolFrom(*this, rhs);
    auto anchor = dyn_cast_or_null<SimVPIObjectAnchorOp>(target);
    bool typeParameter =
        parameter.getVpiKind() == static_cast<uint32_t>(Kind::TypeParameter);
    if (auto concrete = dyn_cast_or_null<SimVPITypespecDeclOp>(target)) {
      if (!typeParameter ||
          concrete.getOrigin() != VPITypespecOrigin::SourceDefault ||
          concrete.getOwnerAttr() != FlatSymbolRefAttr::get(getSymNameAttr()) ||
          concrete.getScopeId() != getScopeId())
        return emitOpError(
            "type actual must preserve its exact owned source typespec");
    } else if (anchor &&
               anchor.getVpiKind() ==
                   static_cast<uint32_t>(typeParameter ? Kind::TypeParameter
                                                       : Kind::Parameter)) {
      if (anchor.getParentAttr() != owner.getOwnerAttr())
        return emitOpError(
            "actual reference must name a parameter in the derived class");
      if (auto properties = reflectionProperties(anchor))
        for (Attribute attribute : properties.getProperties()) {
          auto property = cast<VPIPropertyAttr>(attribute);
          if (property.getSelector().getValue().getZExtValue() == 70 &&
              cast<BoolAttr>(property.getValue()).getValue())
            return emitOpError(
                "actual reference cannot name a body local parameter");
        }
    } else if (!typeParameter && anchor &&
               (anchor.getVpiKind() == static_cast<uint32_t>(Kind::Constant) ||
                anchor.getVpiKind() ==
                    static_cast<uint32_t>(Kind::Operation)) &&
               anchor.getParentAttr() ==
                   FlatSymbolRefAttr::get(getSymNameAttr()) &&
               anchor.getOwnerOrdinal() == 0 &&
               anchor.getEnclosingScopeId() == getScopeId()) {
      // The design-level expression proof validates the entire occurrence tree.
    } else {
      return emitOpError(
          "explicit RHS must match the exact formal parameter kind");
    }
  }
  return success();
}

LogicalResult SimVPIUnresolvedTypeAliasDeclOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getIdAttr(), "typespec ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")))
    return failure();
  if (getDebugName().empty() || getHierarchicalName().empty() ||
      getDebugName().contains('\0') || getHierarchicalName().contains('\0'))
    return emitOpError(
        "requires nonempty source typedef names without NUL bytes");
  if ((*this)->hasAttr("vpi_type") || (*this)->hasAttr("target_type") ||
      (*this)->hasAttr("constant_value") || (*this)->hasAttr("vpi_properties"))
    return emitOpError("unresolved typedef cannot carry an effective type or "
                       "parameter payload");
  return success();
}

LogicalResult SimVPIUnresolvedTypeAliasDeclOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  auto owner = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getOwnerAttr());
  if (!owner || owner.getVpiKind() !=
                    static_cast<uint32_t>(reflection::VPIObjectKind::ClassDefn))
    return emitOpError("owner must be a lexical class definition");
  if (owner.getEnclosingScopeId() != getScopeId())
    return emitOpError("scope ID must match the lexical class owner");
  Operation *target = symbols.lookupNearestSymbolFrom(*this, getTargetAttr());
  FlatSymbolRefAttr targetOwner;
  if (auto parameter = dyn_cast_or_null<SimVPIObjectAnchorOp>(target)) {
    if (parameter.getVpiKind() !=
            static_cast<uint32_t>(reflection::VPIObjectKind::TypeParameter) ||
        !parameter.getUnresolvedTypeParameterAttr())
      return emitOpError(
          "target must be an unresolved type parameter or alias");
    targetOwner = parameter.getParentAttr();
  } else if (auto alias =
                 dyn_cast_or_null<SimVPIUnresolvedTypeAliasDeclOp>(target)) {
    targetOwner = alias.getOwnerAttr();
  } else {
    return emitOpError("target must be an unresolved type parameter or alias");
  }
  if (targetOwner != getOwnerAttr())
    return emitOpError("target must belong to the same lexical class");
  if (target == getOperation() ||
      target->getBlock() != getOperation()->getBlock() ||
      !target->isBeforeInBlock(getOperation()))
    return emitOpError("target must precede the typedef declaration");
  return success();
}

LogicalResult SimVPITypespecDeclOp::verify() {
  if (bool(getOwnerAttr()) == bool(getStatementScopeIdAttr()))
    return emitOpError(
        "requires exactly one symbolic or statement-scope owner");
  if (getStatementScopeIdAttr()) {
    if (failed(verifyNonnegative(*this, getStatementScopeIdAttr(),
                                 "statement-scope ID")))
      return failure();
    if (getOrigin() != VPITypespecOrigin::Typedef &&
        getOrigin() != VPITypespecOrigin::AnonymousEnum)
      return emitOpError("statement-scope ownership is only valid for typedef "
                         "and anonymous enum typespecs");
  }
  if (failed(verifyNonnegative(*this, getIdAttr(), "typespec ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      (getSourceTypeIdentityAttr() &&
       failed(verifyNonnegative(*this, getSourceTypeIdentityAttr(),
                                "source type identity"))))
    return failure();
  if (getOrigin() == VPITypespecOrigin::SourceDefault) {
    if (!getHierarchicalName().empty() || !getDebugName().empty())
      return emitOpError("source default typespec must be unnamed");
  } else if (getHierarchicalName().empty() || getDebugName().empty()) {
    return emitOpError("requires nonempty source names");
  }
  if (getOrigin() == VPITypespecOrigin::Interface) {
    if (getTargetType().getKind() != VPITypeKind::VirtualInterface)
      return emitOpError("interface typespec origin requires an interface");
    SymbolRefAttr symbol = getTargetType().getSymbol();
    if (!symbol || !symbol.getNestedReferences().empty() ||
        symbol.getRootReference() != getSymNameAttr())
      return emitOpError(
          "raw interface typespec identity must exactly reference itself");
    if (!getTargetType().getName() ||
        getTargetType().getName().getValue() != getHierarchicalName())
      return emitOpError(
          "raw interface hierarchy must equal its specialization identity");
  }
  if (getOrigin() == VPITypespecOrigin::ClassSpecialization &&
      (getTargetType().getKind() != VPITypeKind::Class ||
       !getTargetType().getSymbol() ||
       !getTargetType().getSymbol().getNestedReferences().empty() ||
       (getTargetType().getTypedefAliases() &&
        !getTargetType().getTypedefAliases().empty())))
    return emitOpError(
        "class-specialization origin requires an exact class symbol and no "
        "typedef aliases");
  if (getOrigin() == VPITypespecOrigin::BuiltinClass &&
      ((getTargetType().getKind() != VPITypeKind::Process &&
        getTargetType().getKind() != VPITypeKind::Semaphore &&
        getTargetType().getKind() != VPITypeKind::Mailbox) ||
       getTargetType().getSymbol() ||
       stripVPITypedefAliases(getTargetType()) != getTargetType()))
    return emitOpError(
        "builtin-class origin requires an unaliased process, semaphore, or "
        "mailbox type");
  if (TypeAttr message = getMessageTypeAttr()) {
    if (getOrigin() != VPITypespecOrigin::BuiltinClass ||
        getTargetType().getKind() != VPITypeKind::Mailbox)
      return emitOpError(
          "message_type requires a canonical builtin mailbox typespec");
    auto semantic =
        cast<VPITypeSemanticsAttr>(getTargetType().getChildren()[0]);
    if (failed(verifyVPITypeSemantics([&] { return emitOpError(); },
                                      message.getValue(), semantic)))
      return failure();
    if (!getElementDescriptor(message.getValue()))
      return emitOpError("message_type requires supported element storage");
    // The executable i1 representation of void is only a tagged-union layout
    // placeholder. It does not introduce a value into the message type.
    SmallVector<VPITypeSemanticsAttr> pending{semantic};
    llvm::DenseSet<Attribute> visited;
    if (semantic.getKind() == VPITypeKind::Void)
      return emitOpError("mailbox void storage requires a tagged union member");
    while (!pending.empty()) {
      auto parent = pending.pop_back_val();
      if (!visited.insert(parent).second)
        continue;
      for (Attribute attribute : parent.getChildren()) {
        auto child = cast<VPITypeSemanticsAttr>(attribute);
        if (child.getKind() == VPITypeKind::Void &&
            ((parent.getKind() != VPITypeKind::PackedUnion &&
              parent.getKind() != VPITypeKind::UnpackedUnion) ||
             !parent.getIsTagged().getValue()))
          return emitOpError(
              "mailbox void storage requires a tagged union member");
        pending.push_back(child);
      }
    }
  }
  if (getOrigin() == VPITypespecOrigin::AnonymousEnum &&
      (getTargetType().getKind() != VPITypeKind::Enum ||
       !getSourceTypeIdentityAttr()))
    return emitOpError(
        "anonymous-enum origin requires an enum typespec and exact source "
        "type identity");
  auto kind = vpiKindForTypespec(getTargetType());
  if (!kind)
    return emitOpError("declared data type has no concrete VPI typespec");
  return verifyFixedReflection(*this, *kind, reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult SimVPITerminalDriverBindingOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getLowDriverIdAttr(), "low driver ID")) ||
      failed(
          verifyNonnegative(*this, getBitOffsetAttr(), "driver bit offset")) ||
      (getHighDriverIdAttr() &&
       failed(
           verifyNonnegative(*this, getHighDriverIdAttr(), "high driver ID"))))
    return failure();
  if (getBitOffset() > UINT32_MAX)
    return emitOpError("driver bit offset exceeds the 32-bit reflection field");
  for (auto other : (*this)
                        ->getParentOp()
                        ->getRegion(0)
                        .getOps<SimVPITerminalDriverBindingOp>())
    if (other != *this && other.getTerminalAttr() == getTerminalAttr())
      return emitOpError("duplicates a primitive output binding");
  return success();
}

LogicalResult SimVPITerminalDriverBindingOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  auto terminal = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getTerminalAttr());
  using Kind = reflection::VPIObjectKind;
  if (!terminal || terminal->getParentOp() != (*this)->getParentOp() ||
      terminal.getVpiKind() != static_cast<uint32_t>(Kind::PrimTerm) ||
      !terminal.getParentAttr())
    return emitOpError(
        "terminal must name a primitive terminal in this design");
  auto primitive = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      terminal, terminal.getParentAttr());
  if (!primitive ||
      (primitive.getVpiKind() != static_cast<uint32_t>(Kind::Gate) &&
       primitive.getVpiKind() != static_cast<uint32_t>(Kind::Udp)))
    return emitOpError("requires a gate or UDP output terminal");
  bool output = false;
  if (auto properties = reflectionProperties(terminal))
    for (Attribute attribute : properties.getProperties()) {
      auto property = cast<VPIPropertyAttr>(attribute);
      if (property.getSelector().getValue().getZExtValue() == 20)
        if (auto direction = dyn_cast<IntegerAttr>(property.getValue()))
          output = direction.getValue().getZExtValue() == 2;
    }
  if (!output)
    return emitOpError("terminal must retain output direction");
  // The retained primitive subtype determines whether one logical output uses
  // an ordinary driver or the two complementary conditional-gate banks.
  uint32_t primitiveType = 0;
  if (primitive.getVpiKind() == static_cast<uint32_t>(Kind::Gate)) {
    if (auto properties = reflectionProperties(primitive))
      for (Attribute attribute : properties.getProperties()) {
        auto property = cast<VPIPropertyAttr>(attribute);
        if (property.getSelector().getValue().getZExtValue() == 33)
          if (auto value = dyn_cast<IntegerAttr>(property.getValue()))
            primitiveType = value.getValue().getZExtValue();
      }
    for (auto binding : (*this)
                            ->getParentOp()
                            ->getRegion(0)
                            .getOps<SimVPIDefinitionBindingOp>())
      if (binding.getSource() == primitive.getSymName()) {
        auto definition =
            symbols.lookupNearestSymbolFrom<SimVPIDefinitionDeclOp>(
                binding, binding.getDefinitionAttr());
        if (definition)
          primitiveType = definition.getPrimitiveType().value_or(0);
      }
    const auto *descriptor = reflection::findVPIBuiltinPrimitive(primitiveType);
    if (!descriptor ||
        descriptor->objectKind != static_cast<uint32_t>(Kind::Gate))
      return emitOpError("requires the exact retained gate primitive type");
  }
  bool conditional = primitiveType >= 9 && primitiveType <= 12;
  bool twoState = native::has<native::TwoState>(
      (*this)->getParentOfType<ModuleOp>());
  if (conditional ? (!getHighDriverId() && !twoState) : bool(getHighDriverId()))
    return emitOpError("driver bank count must match the primitive subtype");
  SimDriverDeclOp low, high;
  for (auto driver :
       (*this)->getParentOp()->getRegion(0).getOps<SimDriverDeclOp>()) {
    if (driver.getId() == getLowDriverId())
      low = driver;
    if (getHighDriverId() && driver.getId() == *getHighDriverId())
      high = driver;
  }
  auto valid = [&](SimDriverDeclOp driver) {
    if (!driver || driver.getLifetime() != Lifetime::Design ||
        driver.getScopeId() != terminal.getEnclosingScopeId())
      return false;
    uint64_t bit = getBitOffset();
    uint64_t begin = driver.getDrivenLow().value_or(0);
    if (auto width = driver.getDrivenWidth())
      if (bit < begin || bit - begin >= *width)
        return false;
    // The bit can lie in any member of an aggregate, but not in its padding.
    SmallVector<StorageView, 1> views;
    return planStorageViews(driver.getType(), bit, 1, /*limit=*/1, views) &&
           !views.empty();
  };
  if (!valid(low) || (getHighDriverId() && (!valid(high) || low == high)))
    return emitOpError("drivers must contain the selected bit in the "
                       "terminal's physical scope");
  auto lowBank = get<metadata::StrengthBank>(low);
  auto lowGroup = get<metadata::StrengthGroup>(low);
  if (!getHighDriverId()) {
    if (lowBank || lowGroup)
      return emitOpError(
          "a polarity bank requires its exact complementary driver");
  } else {
    auto highBank = get<metadata::StrengthBank>(high);
    auto highGroup = get<metadata::StrengthGroup>(high);
    if (!lowBank || !highBank || !lowGroup || !highGroup ||
        lowBank.getInt() != 0 || highBank.getInt() != 1 ||
        lowGroup != highGroup || low.getType() != high.getType() ||
        low.getNetId() != high.getNetId() ||
        low.getDrivenLow() != high.getDrivenLow() ||
        low.getDrivenWidth() != high.getDrivenWidth() ||
        low.getStrength1() != Strength::HighZ ||
        high.getStrength0() != Strength::HighZ)
      return emitOpError("drivers must be one exact low/high polarity pair");
  }
  return success();
}

LogicalResult SimVPIEventBindingOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (failed(verifyNonnegative(*this, getEventIdAttr(), "event ID")))
    return failure();
  for (auto other :
       (*this)->getParentOp()->getRegion(0).getOps<SimVPIEventBindingOp>())
    if (other != *this && other.getEventAttr() == getEventAttr())
      return emitOpError("duplicates a named-event binding");
  return success();
}

LogicalResult
SimVPIEventBindingOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto anchor = symbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
      *this, getEventAttr());
  if (!anchor || anchor->getParentOp() != (*this)->getParentOp() ||
      anchor.getVpiKind() !=
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::NamedEvent) ||
      anchor.getBackingAttr() || anchor.getVpiTypeAttr() ||
      anchor.getMemberIndicesAttr())
    return emitOpError("event must name an unbacked scalar named-event anchor "
                       "in the same design");
  return success();
}

LogicalResult SimVPIClassMemberDeclOp::verify() {
  if (failed(
          verifyNonnegative(*this, getIdAttr(), "VPI source inventory ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      (getStaticStorageAttr() &&
       failed(verifyNonnegative(*this, getStaticStorageAttr(),
                                "static storage ID"))) ||
      (getStaticEventAttr() &&
       failed(
           verifyNonnegative(*this, getStaticEventAttr(), "static event ID"))))
    return failure();
  if (getHierarchicalName().empty() || getDebugName().empty())
    return emitOpError("requires nonempty hierarchy and property names");
  if (getStaticStorageAttr() && getStaticEventAttr())
    return emitOpError(
        "static storage and event bindings are mutually exclusive");
  if (!getFieldAttr() && (getStaticStorageAttr() || getStaticEventAttr()))
    return emitOpError("a lexical property cannot have executable backing");
  // An unresolved type parameter has no generic public variable kind. Do not
  // manufacture a reg declaration from the storage helper's legacy fallback.
  if (!getFieldAttr() && (!vpiKindForTypespec(getVpiType()) ||
                          getVpiType().getKind() == VPITypeKind::Void ||
                          getVpiType().getKind() == VPITypeKind::Sequence ||
                          getVpiType().getKind() == VPITypeKind::Property))
    return emitOpError("class property requires a concrete declared type");
  if (auto properties = reflectionProperties(*this))
    for (Attribute attribute : properties.getProperties()) {
      auto property = cast<VPIPropertyAttr>(attribute);
      if (property.getSelector().getValue().getZExtValue() == 2 &&
          property.getValue() != getDebugNameAttr())
        return emitOpError(
            "vpiName must match the exact property declaration name");
    }
  return verifyFixedReflection(*this, vpiKindForClassMember(getVpiType()),
                               reflectionProperties(*this),
                               reflectionDefinitionLoc(*this));
}

LogicalResult
SimVPIClassMemberDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  auto field = getFieldAttr()
                   ? symbolTable.lookupNearestSymbolFrom<SimClassFieldDeclOp>(
                         *this, getFieldAttr())
                   : SimClassFieldDeclOp{};
  if (getFieldAttr() && !field)
    return emitOpError("references an unknown class field");
  Operation *owner = symbolTable.lookupNearestSymbolFrom(*this, getOwnerAttr());
  uint64_t ownerScope = UINT64_MAX;
  if (auto anchor = dyn_cast_or_null<SimVPIObjectAnchorOp>(owner)) {
    if (anchor.getVpiKind() !=
        static_cast<uint32_t>(reflection::VPIObjectKind::ClassDefn))
      return emitOpError("owner anchor must be a class definition");
    ownerScope = anchor.getEnclosingScopeId();
  } else if (auto typespec = dyn_cast_or_null<SimVPITypespecDeclOp>(owner)) {
    if (!field ||
        typespec.getOrigin() != VPITypespecOrigin::ClassSpecialization ||
        typespec.getTargetType().getSymbol() != field.getOwnerAttr())
      return emitOpError(
          "owner must be the field's canonical class specialization");
    ownerScope = typespec.getScopeId();
  } else {
    return emitOpError("owner must name a class definition or specialization");
  }
  if (ownerScope != getScopeId())
    return emitOpError("scope ID does not match the class owner");
  if (!field)
    return success();
  if (field.getIsStatic() !=
      static_cast<bool>(getStaticStorageAttr() || getStaticEventAttr()))
    return emitOpError(
        "static class fields require exactly one static backing");
  if (getStaticEventAttr() && getVpiType().getKind() != VPITypeKind::Event)
    return emitOpError("static event backing requires a scalar named event");
  return verifyVPITypeSemantics([&] { return emitOpError(); }, field.getType(),
                                getVpiType());
}

LogicalResult SimVPINettypeDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "nettype ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")))
    return failure();
  if (getHierarchicalName().empty() || getDebugName().empty())
    return emitOpError("requires nonempty source names");
  std::optional<uint32_t> kind = vpiKindForTypespec(getTargetType());
  if (!kind)
    return emitOpError("declared data type has no concrete VPI typespec");
  if (getDirectAliasAttr() == FlatSymbolRefAttr::get(getSymNameAttr()))
    return emitOpError("cannot directly alias itself");
  return verifyFixedReflection(
      *this, static_cast<uint16_t>(reflection::VPIObjectKind::NettypeDecl),
      reflectionProperties(*this), reflectionDefinitionLoc(*this));
}

LogicalResult
SimVPINettypeDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  Operation *owner = lookupVPILexicalOwner(*this, getOwnerAttr(), symbolTable);
  if (!owner)
    return emitOpError("nettype must be owned by a VPI anchor");
  if (getVPILexicalOwnerScope(owner) != getScopeId())
    return emitOpError("scope ID does not match the owner anchor");
  if (!reflection::findVPITraversal(
          getVPILexicalOwnerKind(owner),
          static_cast<uint32_t>(reflection::VPIRelationKind::NetTypedefRel),
          reflection::VPITraversalMode::Iterate))
    return emitOpError("owner kind does not support vpiNetTypedef traversal");
  if (FlatSymbolRefAttr alias = getDirectAliasAttr()) {
    SimVPINettypeDeclOp target =
        symbolTable.lookupNearestSymbolFrom<SimVPINettypeDeclOp>(*this, alias);
    if (!target)
      return emitOpError("references an unknown direct nettype alias");
    if (target.getTargetType() != getTargetType())
      return emitOpError(
          "direct nettype alias target has a different declared data type");
    if (target.getResolutionFunctionAttr() != getResolutionFunctionAttr())
      return emitOpError(
          "direct nettype alias must preserve the effective resolution "
          "function");
  }
  if (FlatSymbolRefAttr resolver = getResolutionFunctionAttr()) {
    SimVPIObjectAnchorOp target =
        symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(*this,
                                                                  resolver);
    if (!target ||
        target.getVpiKind() !=
            static_cast<uint32_t>(reflection::VPIObjectKind::Function))
      return emitOpError("resolution function must reference a function VPI "
                         "anchor");
  }
  return success();
}

static bool hasUserDefinedNetSubtype(Operation *operation) {
  return hasNetSubtype(operation, 14); // vpiNettypeNet
}

static bool matchesDeclaredNettype(VPITypeSemanticsAttr declaration,
                                   VPITypeSemanticsAttr nettype) {
  // IEEE 1800-2023 6.7.2 permits declaration-added unpacked dimensions on a
  // user-defined nettype. Stop as soon as the remaining semantic subtree is
  // the nettype's exact data type so a nettype whose data type is itself an
  // unpacked array is not stripped accidentally.
  while (declaration && declaration != nettype &&
         declaration.getKind() == VPITypeKind::UnpackedArray)
    declaration = cast<VPITypeSemanticsAttr>(declaration.getChildren()[0]);
  return declaration == nettype;
}

LogicalResult
SimVPINetIdentityDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  FlatSymbolRefAttr nettype = getNettypeAttr();
  if (!nettype)
    return success();
  SimVPINettypeDeclOp target =
      symbolTable.lookupNearestSymbolFrom<SimVPINettypeDeclOp>(*this, nettype);
  if (!target)
    return emitOpError("references an unknown user-defined nettype");
  if (!matchesDeclaredNettype(getVpiTypeAttr(), target.getTargetType()))
    return emitOpError(
        "VPI type semantics do not match the referenced nettype");
  if (!hasUserDefinedNetSubtype(*this))
    return emitOpError(
        "user-defined nettype reference requires vpiNettypeNet subtype");
  return success();
}

LogicalResult SimVPIEnumConstDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "enum-constant ID")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "enum ordinal")))
    return failure();
  if (getName().empty() || getName().contains('\0') || getValue().empty())
    return emitOpError("requires a nonempty NUL-free name and constant value");
  return verifyFixedReflection(
      *this, static_cast<uint16_t>(reflection::VPIObjectKind::EnumConst),
      reflectionProperties(*this), reflectionDefinitionLoc(*this));
}

LogicalResult
SimVPIEnumConstDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimVPITypespecDeclOp target =
      symbolTable.lookupNearestSymbolFrom<SimVPITypespecDeclOp>(
          *this, getEnumTypespecAttr());
  if (!target || target.getTargetType().getKind() != VPITypeKind::Enum)
    return emitOpError("references an unknown or non-enum typespec");
  if (auto value = getImmutableValueAttr()) {
    if (!getPackedScalarType(value.getType()) ||
        value.getIsSigned() != target.getTargetType().getIsSigned())
      return emitOpError(
          "immutable enum value must match its packed enum base");
    if (failed(verifyVPITypeSemantics([&] { return emitOpError(); },
                                      value.getType(), target.getTargetType())))
      return failure();
  }
  return success();
}

LogicalResult
SimVPITypespecDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (getStatementScopeIdAttr()) {
    auto design = (*this)->getParentOfType<SimDesignOp>();
    if (!design)
      return emitOpError("statement owner requires a simulation.design");
    for (auto statement : design.getOps<SimStatementDeclOp>()) {
      if (statement.getId() != *getStatementScopeId())
        continue;
      if (!statement.getCodeUnitId() || !statement.getIsScope().value_or(false))
        return emitOpError("owner must name a procedural statement scope");
      if (statement.getScopeId() != getScopeId())
        return emitOpError("scope ID does not match the statement owner");
      if (getOrigin() == VPITypespecOrigin::Typedef &&
          !reflection::findVPITraversal(statement.getVpiKind(), 725,
                                        reflection::VPITraversalMode::Iterate))
        return emitOpError("owner kind does not support vpiTypedef traversal");
      return success();
    }
    return emitOpError("references an unknown statement-scope owner");
  }
  Operation *owner = lookupVPILexicalOwner(*this, getOwnerAttr(), symbolTable);
  if (!owner)
    return emitOpError("typespec must be owned by a VPI anchor");
  if (getVPILexicalOwnerScope(owner) != getScopeId())
    return emitOpError("scope ID does not match the owner anchor");
  if (isa<SimVPIClassParameterAssignDeclOp>(owner) &&
      getOrigin() != VPITypespecOrigin::SourceDefault)
    return emitOpError("class actual owner requires source-default origin");
  if (getOrigin() == VPITypespecOrigin::SourceDefault) {
    auto parameter = dyn_cast<SimVPIObjectAnchorOp>(owner);
    auto assignment = dyn_cast<SimVPIClassParameterAssignDeclOp>(owner);
    if (assignment) {
      parameter = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
          assignment, assignment.getParameterAttr());
      if (assignment.getRhsAttr() != FlatSymbolRefAttr::get(getSymNameAttr()))
        return emitOpError(
            "source actual typespec must be its owner's exact RHS");
    }
    if (!parameter ||
        parameter.getVpiKind() !=
            static_cast<uint32_t>(reflection::VPIObjectKind::TypeParameter))
      return emitOpError(
          "source default requires a type parameter or type actual owner");
  }
  if (getOrigin() == VPITypespecOrigin::ClassSpecialization) {
    if (getVPILexicalOwnerKind(owner) !=
        static_cast<uint32_t>(reflection::VPIObjectKind::ClassDefn))
      return emitOpError(
          "class specialization requires a class-definition owner");
    if (!symbolTable.lookupNearestSymbolFrom<SimClassDeclOp>(
            *this, getTargetType().getSymbol()))
      return emitOpError("class specialization references an unknown class");
  }
  if (getOrigin() == VPITypespecOrigin::Typedef &&
      !reflection::findVPITraversal(getVPILexicalOwnerKind(owner), 725,
                                    reflection::VPITraversalMode::Iterate))
    return emitOpError("owner kind does not support vpiTypedef traversal");
  return success();
}

LogicalResult SimStorageDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "storage ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")))
    return failure();
  auto emit = [&] { return emitOpError(); };
  if (failed(verifyElementType(emit, getType())))
    return failure();
  if (getVpiType() &&
      failed(verifyVPITypeSemantics(emit, getType(), *getVpiType())))
    return failure();
  if (failed(verifyFixedReflection(
          *this, static_cast<uint16_t>(reflection::VPIObjectKind::Reg),
          reflectionProperties(*this), reflectionDefinitionLoc(*this))))
    return failure();
  FlatSymbolRefAttr delegated = get<metadata::VpiIdentityDelegated>(*this);
  if (!delegated)
    return success();
  VPITypeSemanticsAttr semantic = getVpiTypeAttr();
  bool sawArray = false;
  while (semantic && semantic.getKind() == VPITypeKind::UnpackedArray) {
    sawArray = true;
    semantic = cast<VPITypeSemanticsAttr>(semantic.getChildren()[0]);
  }
  if (!sawArray || !semantic || semantic.getKind() != VPITypeKind::Event ||
      !getHierarchicalName())
    return emitOpError(
        "delegated VPI identity requires named unpacked event-array storage");
  return success();
}

LogicalResult SimMosAttachDelaySourceOp::verify() {
  Type handle = getSource().getType();
  auto net = dyn_cast<NetType>(handle);
  auto ref = dyn_cast<RefType>(handle);
  Type type = net ? net.getElementType() : ref ? ref.getElementType() : Type{};
  if (!type || (!getPackedWidth(type) && !type.isF32() && !type.isF64()))
    return emitOpError("requires a packed or real delay source");
  if (getPassSwitchId() >= UINT32_MAX || !getScale() || !getQuantum() ||
      getScale() % getQuantum())
    return emitOpError("requires a valid switch and time scale");
  return success();
}

LogicalResult
SimNetAttachDelayEvaluatorOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (auto ids = sim::get<metadata::MosTopologyIds>(*this))
    if (ids.empty() || llvm::any_of(ids.asArrayRef(), [](int64_t id) {
          return id < 0 || id >= UINT32_MAX;
        }))
      return emitOpError("requires valid MOS switch IDs");
  auto evaluator = symbols.lookupNearestSymbolFrom<SimFuncOp>(
      getOperation(), getEvaluatorAttr());
  if (!evaluator || evaluator.getEntryKind() != EntryKind::Observer ||
      evaluator.getCodeUnitId() != getCodeUnitId() ||
      evaluator.getNumArguments() != 1 ||
      evaluator.getFunctionType().getNumResults() != 1 ||
      !evaluator.getFunctionType().getResult(0).isInteger(3 * 64))
    return emitOpError("requires a closed observer returning three delay ticks");
  return success();
}

LogicalResult SimNetDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "net ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")))
    return failure();
  // With two states the net holds a charge of 0 or 1.
  if (getResolutionKind() == NetResolutionKind::TriReg &&
      !isEntirelyFourState(getType()) &&
      !native::has<native::TwoState>(
          getOperation()->getParentOfType<ModuleOp>()))
    return emitOpError("trireg nets require an entirely four-state type");
  if (getResolutionKind() == NetResolutionKind::TriReg) {
    if (getChargeStrength() && *getChargeStrength() != Strength::Small &&
        *getChargeStrength() != Strength::Medium &&
        *getChargeStrength() != Strength::Large)
      return emitOpError(
          "trireg charge strength must be small, medium, or large");
  } else if (getChargeStrength()) {
    return emitOpError("only trireg nets may declare charge strength");
  }
  if (auto delays = getPropagationDelays()) {
    std::optional<uint64_t> width = getElementStorageSpan(getType());
    if (!width ||
        (delays->size() != 3 && delays->size() != uint64_t{*width} * 3))
      return emitOpError(
          "propagation delays must contain one uniform triple or one triple "
          "per net bit");
    for (size_t index = 0; index != delays->size(); index += 3) {
      bool absent = (*delays)[index] == -1 && (*delays)[index + 1] == -1 &&
                    (*delays)[index + 2] == -1;
      if (absent)
        continue;
      // IEEE 1800-2017 28.16.2 assigns -1 in the third slot to omitted
      // trireg charge decay. A collapsed alias can carry this normalized
      // triple while retaining its declared non-trireg resolution kind, so
      // the design verifier checks its effective scalar component kind.
      if ((*delays)[index] < 0 || (*delays)[index + 1] < 0 ||
          (*delays)[index + 2] < -1)
        return emitOpError(
            "each net-delay triple must have nonnegative rise/fall delays "
            "and a nonnegative or -1 third delay");
    }
  }
  auto emit = [&] { return emitOpError(); };
  if (failed(verifyElementType(emit, getType())))
    return failure();
  if (getVpiType() &&
      failed(verifyVPITypeSemantics(emit, getType(), *getVpiType())))
    return failure();
  return verifyFixedReflection(
      *this, static_cast<uint16_t>(reflection::VPIObjectKind::Net),
      reflectionProperties(*this), reflectionDefinitionLoc(*this));
}

LogicalResult
SimNetDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  FlatSymbolRefAttr nettype = getNettypeAttr();
  if (!nettype)
    return success();
  SimVPINettypeDeclOp target =
      symbolTable.lookupNearestSymbolFrom<SimVPINettypeDeclOp>(*this, nettype);
  if (!target)
    return emitOpError("references an unknown user-defined nettype");
  if (!getVpiTypeAttr())
    return emitOpError("user-defined nettype reference requires VPI type "
                       "semantics");
  if (!matchesDeclaredNettype(getVpiTypeAttr(), target.getTargetType()))
    return emitOpError(
        "VPI type semantics do not match the referenced nettype");
  if (!hasUserDefinedNetSubtype(*this) &&
      !hasNetSubtype(*this, 16)) // vpiInterconnect
    return emitOpError(
        "user-defined nettype reference requires vpiNettypeNet or "
        "vpiInterconnect subtype");
  return success();
}

LogicalResult SimNetConnectDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "connection ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getLhsNetIdAttr(), "left net ID")) ||
      failed(verifyNonnegative(*this, getLhsOffsetAttr(), "left offset")) ||
      failed(verifyNonnegative(*this, getRhsNetIdAttr(), "right net ID")) ||
      failed(verifyNonnegative(*this, getRhsOffsetAttr(), "right offset")) ||
      failed(verifyNonnegative(*this, getWidthAttr(), "width")))
    return failure();
  if (getWidth() == 0)
    return emitOpError("width must be positive");
  return success();
}

LogicalResult SimPassSwitchDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "pass-switch ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getLhsNetIdAttr(), "left net ID")) ||
      failed(verifyNonnegative(*this, getLhsOffsetAttr(), "left offset")) ||
      failed(verifyNonnegative(*this, getRhsNetIdAttr(), "right net ID")) ||
      failed(verifyNonnegative(*this, getRhsOffsetAttr(), "right offset")) ||
      failed(verifyNonnegative(*this, getWidthAttr(), "width")))
    return failure();
  if (getWidth() == 0)
    return emitOpError("width must be positive");
  if (Attribute resistive = (*this)->getAttr("resistive");
      resistive && !isa<BoolAttr>(resistive))
    return emitOpError("resistive attribute must be boolean");
  if (Attribute controlled = (*this)->getAttr("controlled");
      controlled && !isa<BoolAttr>(controlled))
    return emitOpError("controlled attribute must be boolean");
  if (Attribute directed = (*this)->getAttr("directed");
      directed && !isa<BoolAttr>(directed))
    return emitOpError("directed attribute must be boolean");
  if (Attribute delayed = (*this)->getAttr("delayed");
      delayed && !isa<BoolAttr>(delayed))
    return emitOpError("delayed attribute must be boolean");
  if (auto directed = (*this)->getAttrOfType<BoolAttr>("directed");
      directed && directed.getValue()) {
    auto controlled = (*this)->getAttrOfType<BoolAttr>("controlled");
    auto resistive = (*this)->getAttrOfType<BoolAttr>("resistive");
    if (resistive && resistive.getValue() &&
        (!controlled || !controlled.getValue()))
      return emitOpError(
          "directed resistive pass switch requires controlled = true");
  }
  if (auto delayed = (*this)->getAttrOfType<BoolAttr>("delayed");
      delayed && delayed.getValue()) {
    auto directed = (*this)->getAttrOfType<BoolAttr>("directed");
    auto controlled = (*this)->getAttrOfType<BoolAttr>("controlled");
    if (!directed || !directed.getValue() || !controlled ||
        !controlled.getValue())
      return emitOpError(
          "delayed pass switch requires directed = true and controlled = true");
  }
  if (Attribute group = (*this)->getAttr("control_group")) {
    auto integer = dyn_cast<IntegerAttr>(group);
    if (!integer || integer.getValue().isNegative())
      return emitOpError("control_group attribute must be nonnegative integer");
    auto controlled = (*this)->getAttrOfType<BoolAttr>("controlled");
    if (!controlled || !controlled.getValue())
      return emitOpError("control_group requires controlled = true");
  }
  return success();
}

LogicalResult SimDriverDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "driver ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getNetIdAttr(), "net ID")))
    return failure();
  if (static_cast<bool>(getDrivenLowAttr()) !=
      static_cast<bool>(getDrivenWidthAttr()))
    return emitOpError(
        "driven low and width must either both be present or both be absent");
  if (getDrivenLowAttr()) {
    if (failed(verifyNonnegative(*this, getDrivenLowAttr(), "driven low")) ||
        failed(verifyNonnegative(*this, getDrivenWidthAttr(), "driven width")))
      return failure();
    uint64_t low = getDrivenLowAttr().getValue().getZExtValue();
    uint64_t width = getDrivenWidthAttr().getValue().getZExtValue();
    // A driver on one element of an unpacked array of nets covers a run of the
    // array's storage, which is laid out by provenance span rather than packed
    // width. Both agree for a packed net.
    std::optional<uint64_t> typeWidth = getElementStorageSpan(getType());
    if (!typeWidth || low > *typeWidth || width > *typeWidth - low)
      return emitOpError("driven range exceeds the driver type");
  }
  return verifyElementType([&] { return emitOpError(); }, getType());
}

LogicalResult SimPortDeclOp::verify() {
  if (failed(verifyNonnegative(*this, getIdAttr(), "port ID")) ||
      failed(verifyNonnegative(*this, getScopeIdAttr(), "scope ID")) ||
      failed(verifyNonnegative(*this, getSourceIdAttr(), "source ID")) ||
      failed(verifyNonnegative(*this, getSourceLowAttr(), "source offset")) ||
      failed(verifyNonnegative(*this, getOrdinalAttr(), "port ordinal")))
    return failure();
  if (getHierarchicalName().empty())
    return emitOpError("requires a nonempty hierarchical name");
  if (getOrdinalAttr().getValue().getActiveBits() > 24)
    return emitOpError("port ordinal must be an unsigned 24-bit integer");
  auto emit = [&] { return emitOpError(); };
  if (failed(verifyElementType(emit, getType())))
    return failure();
  if (getVpiType() &&
      failed(verifyVPITypeSemantics(emit, getType(), *getVpiType())))
    return failure();
  return verifyFixedReflection(
      *this, static_cast<uint16_t>(reflection::VPIObjectKind::Port),
      reflectionProperties(*this), reflectionDefinitionLoc(*this));
}

static LogicalResult verifyCovergroupHandle(SymbolTableCollection &symbols,
                                            Operation *operation,
                                            CovergroupHandleType handle) {
  if (!symbols.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
          operation, handle.getCovergroupName()))
    return operation->emitOpError(
        "handle type references an unknown covergroup declaration");
  return success();
}

LogicalResult SimCovergroupDeclOp::verify() {
  return verifyPositive(*this, getSchemaTypeAttr(),
                        "covergroup schema type ID");
}

static bool covergroupDerivesFrom(SymbolTableCollection &symbolTable,
                                  Operation *from, SimCovergroupDeclOp derived,
                                  SimCovergroupDeclOp base) {
  llvm::SmallPtrSet<Operation *, 8> visited;
  while (derived && visited.insert(derived).second) {
    if (derived == base)
      return true;
    FlatSymbolRefAttr parent = derived.getBaseAttr();
    derived = parent ? symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
                           from, parent)
                     : SimCovergroupDeclOp{};
  }
  return false;
}

LogicalResult
SimCovergroupDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (!getBaseAttr())
    return success();
  SimCovergroupDeclOp base =
      symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(*this,
                                                               getBaseAttr());
  if (!base)
    return emitOpError("references an unknown base covergroup declaration");
  if (covergroupDerivesFrom(symbolTable, *this, base, *this))
    return emitOpError("base covergroup chain contains a cycle");
  return success();
}

LogicalResult
SimCovergroupNullOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getResult().getType());
}

LogicalResult
SimCovergroupCastOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimCovergroupDeclOp source =
      symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
          *this, getInput().getType().getCovergroupName());
  SimCovergroupDeclOp target =
      symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
          *this, getResult().getType().getCovergroupName());
  if (!source || !target)
    return emitOpError("references an unknown covergroup declaration");
  if (!covergroupDerivesFrom(symbolTable, *this, source, target) &&
      !covergroupDerivesFrom(symbolTable, *this, target, source))
    return emitOpError("cannot cast between unrelated covergroup types");
  return success();
}

LogicalResult
SimCovergroupEqualOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  for (CovergroupHandleType type : {getLhs().getType(), getRhs().getType()})
    if (!symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
            *this, type.getCovergroupName()))
      return emitOpError("references an unknown covergroup declaration");
  return success();
}

LogicalResult SimVirtualInterfaceBindOp::verify() {
  if (failed(verifyPositive(*this, getScopeIdAttr(), "interface scope ID")))
    return failure();
  SimDesignOp design = (*this)->getParentOfType<SimDesignOp>();
  if (!design)
    return emitOpError("requires an enclosing simulation design");
  // The design's region verifier checks scope references using its shared
  // inventory. Scanning every scope here would make B binds over S scopes B*S.
  return success();
}

LogicalResult SimVirtualInterfaceCastOp::verify() {
  if (getInput().getType().getInterfaceName() !=
      getResult().getType().getInterfaceName())
    return emitOpError("cannot change the interface specialization");
  StringRef source = getInput().getType().getModport().getValue();
  StringRef target = getResult().getType().getModport().getValue();
  if (!source.empty() && source != target)
    return emitOpError("cannot remove or change a selected modport");
  return success();
}

LogicalResult SimVirtualInterfaceEqualOp::verify() {
  if (getLhs().getType().getInterfaceName() !=
      getRhs().getType().getInterfaceName())
    return emitOpError("cannot compare different interface specializations");
  return success();
}

LogicalResult
SimCovergroupPrepareOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (!symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
          *this, getDeclarationAttr()))
    return emitOpError("references an unknown covergroup declaration");
  return success();
}

LogicalResult SimCovergroupPrepareOp::verify() {
  if (getExpressionIds().size() != getPayloads().size())
    return emitOpError("requires one FunctionalExpression ID per payload");
  llvm::DenseSet<int64_t> seen;
  for (int64_t id : getExpressionIds())
    if (id <= 0 || !seen.insert(id).second)
      return emitOpError("requires unique positive FunctionalExpression IDs");
  return success();
}

LogicalResult SimCovergroupCandidatesOp::verify() {
  auto queue = dyn_cast<QueueType>(getQueue().getType());
  if (!queue || queue.getBound() ||
      !isa<UnpackedStructType>(queue.getElementType()))
    return emitOpError("requires an unbounded CrossQueueType");
  if (!getSelector() || getSelectorAttr().getValue().isNegative() ||
      getMaximumAttr().getValue().isNegative() ||
      getMaximum() > coverage::MaxFunctionalCrossWithCandidates)
    return emitOpError("requires a positive selector and maximum in [0, ")
           << coverage::MaxFunctionalCrossWithCandidates << "]";
  return success();
}

LogicalResult SimCovergroupBindWithOp::verify() {
  auto queue = dyn_cast<QueueType>(getQueue().getType());
  if (!queue || queue.getBound() ||
      !isa<UnpackedStructType>(queue.getElementType()))
    return emitOpError("requires an unbounded CrossQueueType");
  if (!getSelector() || getSelectorAttr().getValue().isNegative())
    return emitOpError("requires a positive selector");
  return success();
}

LogicalResult
SimCovergroupCreateOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimCovergroupDeclOp declaration =
      symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
          *this, getDeclarationAttr());
  if (!declaration)
    return emitOpError("references an unknown covergroup declaration");
  auto expected = FlatSymbolRefAttr::get(declaration.getOperation());
  if (getResult().getType().getCovergroupName() != expected)
    return emitOpError("result type must name the selected declaration");
  ArrayRef<int64_t> formalIDs = getFormalIds();
  if (static_cast<uint64_t>(getArgumentCount()) > getPayloads().size())
    return emitOpError("constructor argument count exceeds the payload batch");
  size_t argumentCount = static_cast<size_t>(getArgumentCount());
  if (formalIDs.size() != argumentCount)
    return emitOpError() << "requires one FunctionalFormal ID for each "
                            "constructor argument; got "
                         << formalIDs.size() << " IDs and " << argumentCount
                         << " arguments";
  llvm::DenseSet<uint64_t> seenFormals;
  for (auto [index, id] : llvm::enumerate(formalIDs)) {
    if (id <= 0)
      return emitOpError() << "constructor FunctionalFormal ID " << index
                           << " must be a positive signed 64-bit value";
    if (!seenFormals.insert(static_cast<uint64_t>(id)).second)
      return emitOpError() << "constructor FunctionalFormal IDs must be "
                              "unique; ID "
                           << id << " is repeated";
  }
  ArrayRef<int64_t> ids = getExpressionIds();
  size_t valueCount = getPayloads().size() - argumentCount;
  if (ids.size() != valueCount)
    return emitOpError() << "requires one constructor FunctionalExpression "
                            "ID for each value; got "
                         << ids.size() << " IDs and " << valueCount
                         << " values";
  llvm::DenseSet<uint64_t> seen;
  for (auto [index, id] : llvm::enumerate(ids)) {
    if (id <= 0)
      return emitOpError() << "constructor FunctionalExpression ID " << index
                           << " must be a positive signed 64-bit value";
    if (!seen.insert(static_cast<uint64_t>(id)).second)
      return emitOpError()
             << "constructor FunctionalExpression IDs must be unique; ID " << id
             << " is repeated";
  }
  return success();
}

LogicalResult SimCoveragePointHitOp::verify() {
  bool assertion = getKind() == CoveragePointKind::Assertion;
  StringRef inventory = assertion ? "assertion-point" : "line-point";
  ModuleOp module = (*this)->getParentOfType<ModuleOp>();
  if (!module)
    return emitOpError("must be nested in a module with a ")
           << inventory << " inventory";
  auto count = assertion ? cov::get<cov::AssertionPointCount>(module)
                         : cov::get<cov::LinePointCount>(module);
  if (!count)
    return emitOpError("requires the module ")
           << inventory << " inventory attribute '"
           << (assertion ? cov::AssertionPointCount::getNameStr()
                         : cov::LinePointCount::getNameStr())
           << "'";
  if (!count.getType().isSignlessInteger(64))
    return emitOpError("requires a 64-bit module ")
           << inventory << " inventory";
  if (count.getValue().isNegative())
    return emitOpError("point index is outside the module inventory");
  // Assertion points follow the line points in the dense index space.
  uint64_t first = 0;
  if (auto lines = cov::get<cov::LinePointCount>(module);
      assertion && lines && !lines.getValue().isNegative())
    first = lines.getValue().getZExtValue();
  if (getPoint() < first ||
      getPoint() - first >= count.getValue().getZExtValue())
    return emitOpError("point index is outside the module inventory");
  return success();
}

LogicalResult SimCoverageKeepaliveOp::verify() {
  if (!isa_and_nonnull<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("must be directly nested in simulation.design");
  return success();
}

LogicalResult
SimCoverageKeepaliveOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (!symbolTable.lookupNearestSymbolFrom<SimFuncOp>(getOperation(),
                                                      getFunctionAttr()))
    return emitOpError("must reference a sibling simulation.func");
  return success();
}

static LogicalResult verifyCoverageScopeTarget(Operation *operation,
                                               IntegerAttr idAttr) {
  if (idAttr.getValue().isZero())
    return operation->emitOpError("coverage scope ID must be nonzero");
  auto design = operation->getParentOfType<SimDesignOp>();
  if (!design)
    return operation->emitOpError("must be nested in an simulation.design");
  uint64_t id = idAttr.getValue().getZExtValue();
  for (SimScopeDeclOp scope : design.getBody().front().getOps<SimScopeDeclOp>())
    if (scope.getCoverageId().value_or(0) == id)
      return success();
  return operation->emitOpError()
         << "references unknown coverage scope ID " << id;
}

LogicalResult
SimCoverageControlInstanceOp::verifySymbolUses(SymbolTableCollection &) {
  return verifyCoverageScopeTarget(getOperation(), getCoverageScopeIdAttr());
}

LogicalResult
SimCoverageQueryInstanceOp::verifySymbolUses(SymbolTableCollection &) {
  return verifyCoverageScopeTarget(getOperation(), getCoverageScopeIdAttr());
}

LogicalResult
SimCovergroupSampleEnabledOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult
SimCovergroupFormalReadOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupFormalReadOp::verify() {
  if (getFormalId() <= 0)
    return emitOpError(
        "FunctionalFormal ID must be a positive signed 64-bit value");
  Type result = getResult().getType();
  if (auto ref = dyn_cast<ArgumentRefType>(result))
    result = ref.getElementType();
  if (!getPackedWidth(result) && !isa<Float32Type, Float64Type>(result) &&
      !(isa<ArgumentRefType>(getResult().getType()) &&
        isAggregateType(result)) &&
      !isa<StringType, DynamicArrayType, QueueType, AssocArrayType,
           ClassHandleType, ChandleType, EventType, CovergroupHandleType,
           ProcessType, VirtualInterfaceType, SemaphoreType, MailboxType>(
          result))
    return emitOpError(
        "requires an integral, real, string, container, class, chandle, event, "
        "covergroup, process, virtual interface, semaphore, or mailbox formal "
        "value or "
        "argument reference");
  return success();
}

LogicalResult
SimCovergroupSampleOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupSampleOp::verify() {
  ArrayRef<int64_t> ids = getExpressionIds();
  if (ids.size() != getValues().size())
    return emitOpError() << "requires one FunctionalExpression ID for each "
                            "sample value; got "
                         << ids.size() << " IDs and " << getValues().size()
                         << " values";

  llvm::DenseSet<uint64_t> seen;
  for (auto [index, id] : llvm::enumerate(ids)) {
    if (id <= 0)
      return emitOpError() << "FunctionalExpression ID " << index
                           << " must be a positive signed 64-bit value";
    uint64_t stableID = static_cast<uint64_t>(id);
    if (!seen.insert(stableID).second)
      return emitOpError() << "FunctionalExpression IDs must be unique; ID "
                           << stableID << " is repeated";
  }
  for (auto [index, value] : llvm::enumerate(getValues())) {
    Type type = value.getType();
    if (!type.isSignlessIntOrIndex() || isa<IndexType>(type)) {
      if (isa<LogicType, StringType, DynamicArrayType, QueueType,
              AssocArrayType, ClassHandleType, ChandleType, EventType,
              CovergroupHandleType, ProcessType, VirtualInterfaceType,
              SemaphoreType, MailboxType>(type) ||
          (isa<ReferencePathType>(type) &&
           isAggregateType(cast<ReferencePathType>(type).getElementType()) &&
           !getPackedScalarType(
               cast<ReferencePathType>(type).getElementType())) ||
          isa<Float32Type, Float64Type>(type))
        continue;
      return emitOpError() << "sample value " << index
                           << " must have signless integer, !simulation.logic, "
                              "!simulation.string, container, class handle, "
                              "chandle, event, covergroup, process, virtual "
                              "interface, semaphore, mailbox, or "
                              "f32 or f64 type, but has "
                           << type;
    }
  }
  return success();
}

LogicalResult
SimCovergroupStartOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult
SimCovergroupStopOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult
SimCovergroupSetNameOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupSetIntegerOptionOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupSetIntegerOptionOp::verify() {
  if (getOption() != CovergroupInstanceOptionKind::Weight &&
      getOption() != CovergroupInstanceOptionKind::Goal &&
      getOption() != CovergroupInstanceOptionKind::AtLeast &&
      getOption() != CovergroupInstanceOptionKind::CrossNumPrintMissing)
    return emitOpError("requires an integral option kind");
  return success();
}

LogicalResult SimCovergroupGetIntegerOptionOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupGetIntegerOptionOp::verify() {
  if (getOption() == CovergroupInstanceOptionKind::Comment ||
      getOption() == CovergroupInstanceOptionKind::Name ||
      getOption() == CovergroupInstanceOptionKind::MergeInstances ||
      getOption() == CovergroupInstanceOptionKind::DistributeFirst ||
      (getItem() &&
       (getOption() == CovergroupInstanceOptionKind::PerInstance ||
        getOption() == CovergroupInstanceOptionKind::GetInstCoverage)))
    return emitOpError("requires an integral instance-option kind");
  return success();
}

LogicalResult SimCovergroupGetStringOptionOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupGetStringOptionOp::verify() {
  if (getOption() != CovergroupInstanceOptionKind::Comment &&
      (getOption() != CovergroupInstanceOptionKind::Name || getItem()))
    return emitOpError("requires a comment or group-name option kind");
  return success();
}

LogicalResult SimCovergroupSetStringOptionOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupSetStringOptionOp::verify() {
  if (getOption() != CovergroupInstanceOptionKind::Comment)
    return emitOpError("requires the comment option kind");
  return success();
}

LogicalResult SimCovergroupSetTypeIntegerOptionOp::verify() {
  if (!getTypeId() ||
      (getOption() != CovergroupInstanceOptionKind::Weight &&
       getOption() != CovergroupInstanceOptionKind::Goal &&
       getOption() != CovergroupInstanceOptionKind::MergeInstances &&
       getOption() != CovergroupInstanceOptionKind::DistributeFirst) ||
      (getItem() &&
       (getOption() == CovergroupInstanceOptionKind::MergeInstances ||
        getOption() == CovergroupInstanceOptionKind::DistributeFirst)))
    return emitOpError("requires a valid integral type-option owner and kind");
  return success();
}

LogicalResult SimCovergroupSetTypeStringOptionOp::verify() {
  if (!getTypeId() || getOption() != CovergroupInstanceOptionKind::Comment)
    return emitOpError("requires a valid comment type-option owner");
  return success();
}

static LogicalResult verifyOptionReference(Operation *op, Type result,
                                           CovergroupInstanceOptionKind kind,
                                           bool character) {
  bool string = kind == CovergroupInstanceOptionKind::Comment ||
                kind == CovergroupInstanceOptionKind::Name;
  Type element = cast<ReferencePathType>(result).getElementType();
  Type expected = string && !character
                      ? Type(StringType::get(op->getContext()))
                      : IntegerType::get(op->getContext(), character ? 8 : 64);
  if ((character && !string) || element != expected)
    return op->emitOpError("has an incompatible option path element type");
  return success();
}

LogicalResult SimCovergroupOptionReferenceOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult SimCovergroupOptionReferenceOp::verify() {
  using Kind = CovergroupInstanceOptionKind;
  if (getOption() != Kind::Weight && getOption() != Kind::Goal &&
      getOption() != Kind::AtLeast && getOption() != Kind::Comment &&
      getOption() != Kind::CrossNumPrintMissing &&
      (getOption() != Kind::Name || getItem()))
    return emitOpError("requires a mutable instance option kind and owner");
  return verifyOptionReference(*this, getResult().getType(), getOption(),
                               getCharacter());
}

LogicalResult SimCovergroupTypeOptionReferenceOp::verify() {
  using Kind = CovergroupInstanceOptionKind;
  if (!getTypeId() ||
      (getOption() != Kind::Weight && getOption() != Kind::Goal &&
       getOption() != Kind::Comment && getOption() != Kind::MergeInstances &&
       getOption() != Kind::DistributeFirst) ||
      (getItem() && (getOption() == Kind::MergeInstances ||
                     getOption() == Kind::DistributeFirst)))
    return emitOpError("requires a mutable type option kind and owner");
  Type storage =
      cast<ArgumentRefType>(getReference().getType()).getElementType();
  Type expected =
      getOption() == Kind::Comment
          ? Type(StringType::get((*this)->getContext()))
          : IntegerType::get((*this)->getContext(),
                             getOption() == Kind::MergeInstances ||
                                     getOption() == Kind::DistributeFirst
                                 ? 1
                                 : 32);
  if (storage != expected)
    return emitOpError("has an incompatible static option storage type");
  return verifyOptionReference(*this, getResult().getType(), getOption(),
                               getCharacter());
}

LogicalResult
SimCovergroupInstanceQueryOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyCovergroupHandle(symbols, *this, getHandle().getType());
}

LogicalResult
SimCovergroupTypeQueryOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (!symbolTable.lookupNearestSymbolFrom<SimCovergroupDeclOp>(
          *this, getDeclarationAttr()))
    return emitOpError("references an unknown covergroup declaration");
  return success();
}

// Cached variants for verifiers that run once per operation. The uncached
// SymbolTable lookups scan the enclosing design's block on every call, so an
// op-count-proportional number of calls costs design-size each and makes
// verification quadratic in the number of declarations.
static SimClassDeclOp lookupClass(SymbolTableCollection &symbolTable,
                                  Operation *operation, SymbolRefAttr symbol) {
  return symbol ? symbolTable.lookupNearestSymbolFrom<SimClassDeclOp>(operation,
                                                                      symbol)
                : SimClassDeclOp{};
}

static SimClassFieldDeclOp lookupClassField(SymbolTableCollection &symbolTable,
                                            Operation *operation,
                                            SymbolRefAttr symbol) {
  return symbol ? symbolTable.lookupNearestSymbolFrom<SimClassFieldDeclOp>(
                      operation, symbol)
                : SimClassFieldDeclOp{};
}

static bool classDerivesFrom(SymbolTableCollection &symbolTable,
                             SimClassDeclOp derived, SimClassDeclOp base) {
  llvm::SmallPtrSet<Operation *, 8> visited;
  for (SimClassDeclOp current = derived;
       current && visited.insert(current).second;) {
    if (current == base)
      return true;
    current = current.getBaseAttr()
                  ? lookupClass(symbolTable, current, current.getBaseAttr())
                  : SimClassDeclOp{};
  }
  return false;
}

LogicalResult SimClassDeclOp::verify() {
  if (failed(verifyPositive(*this, getIdAttr(), "class ID")))
    return failure();
  if (getIsInterface() && !getIsAbstract())
    return emitOpError("interface classes must be abstract");
  if (getIsInterface() && getBaseAttr())
    return emitOpError("interface classes cannot have a base class");
  if (getBuiltinBaseAttr() &&
      (getBaseAttr() || getWeakReferentAttr() || getIsInterface()))
    return emitOpError(
        "builtin base requires a root class without a weak referent");
  if (getBaseAttr() && getBase() == getSymName())
    return emitOpError("class cannot extend itself");
  if (ArrayAttr interfaces = getInterfacesAttr()) {
    SmallVector<StringRef> unique;
    for (Attribute attribute : interfaces) {
      auto interface = dyn_cast<FlatSymbolRefAttr>(attribute);
      if (!interface)
        return emitOpError(
            "implemented interface list must contain flat symbol references");
      if (llvm::is_contained(unique, interface.getValue()))
        return emitOpError("implemented interface list contains a duplicate");
      unique.push_back(interface.getValue());
    }
  }
  return success();
}

LogicalResult
SimClassDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (FlatSymbolRefAttr reference = getBuiltinBaseAttr()) {
    SimClassFieldDeclOp field = lookupClassField(symbolTable, *this, reference);
    if (!field || field.getOwner() != getSymName() || field.getIsStatic() ||
        field.getIsWeak() || !isa<MailboxType, SemaphoreType>(field.getType()))
      return emitOpError("builtin base must name an own strong instance "
                         "mailbox or semaphore field");
  }

  if (getWeakReferentAttr() &&
      !lookupClass(symbolTable, *this, getWeakReferentAttr()))
    return emitOpError("weak wrapper references an unknown referent class");
  if (FlatSymbolRefAttr reference = getImplicitConstructorAttr()) {
    auto constructor =
        symbolTable.lookupNearestSymbolFrom<SimFuncOp>(*this, reference);
    if (!constructor)
      return emitOpError("implicit constructor references an unknown function");
    if (constructor.getEntryKind() != EntryKind::Function)
      return emitOpError(
          "implicit constructor must reference a function code unit");
    Type receiverType = ClassHandleType::get(
        getContext(), FlatSymbolRefAttr::get(getContext(), getSymName()));
    if (constructor.getFunctionType().getNumInputs() < 2 ||
        constructor.getFunctionType().getInput(1) != receiverType ||
        constructor.getFunctionType().getNumResults() != 0)
      return emitOpError(
          "implicit constructor must reference a void constructor function "
          "for this class");
  }
  if (FlatSymbolRefAttr reference = get<metadata::RandomModeField>(*this)) {
    SimClassFieldDeclOp field = lookupClassField(symbolTable, *this, reference);
    if (getBaseAttr() || !field || field.getOwner() != getSymName() ||
        field.getIsStatic() || !field.getType().isInteger(64))
      return emitOpError(
          "random mode field must name an instance i64 field owned by the "
          "root class");
  }
  if (ArrayAttr references = getRandomVariableReferencesAttr()) {
    if (references.empty())
      return emitOpError(
          "random-variable reference inventory must be absent when empty");
    llvm::SmallDenseSet<Attribute> unique;
    for (Attribute attribute : references) {
      auto reference = cast<RandomVariableReferenceAttr>(attribute);
      if (!unique.insert(reference).second)
        return emitOpError(
            "random-variable reference inventory contains a duplicate");

      SimClassDeclOp current = *this;
      for (FlatSymbolRefAttr pathComponent : reference.getPath()) {
        SimClassFieldDeclOp field =
            lookupClassField(symbolTable, *this, pathComponent);
        SimClassDeclOp fieldOwner =
            field ? lookupClass(symbolTable, field, field.getOwnerAttr())
                  : SimClassDeclOp{};
        if (!field || !fieldOwner ||
            !classDerivesFrom(symbolTable, current, fieldOwner))
          return emitOpError()
                 << "random-variable reference path field " << pathComponent
                 << " is not visible from class " << current.getSymName();
        auto handle = dyn_cast<ClassHandleType>(field.getType());
        if (field.getIsStatic() || field.getIsWeak() || !handle ||
            !sim::has<sim::metadata::RandomObjectEdge>(field))
          return emitOpError()
                 << "random-variable reference path field " << pathComponent
                 << " must be a strong rand object edge";
        current = lookupClass(symbolTable, field, handle.getClassName());
        if (!current)
          return emitOpError() << "random-variable reference path field "
                               << pathComponent << " has an unknown class type";
      }

      SimClassFieldDeclOp target =
          lookupClassField(symbolTable, *this, reference.getTarget());
      SimClassDeclOp targetOwner =
          target ? lookupClass(symbolTable, target, target.getOwnerAttr())
                 : SimClassDeclOp{};
      if (!target || !targetOwner ||
          !classDerivesFrom(symbolTable, current, targetOwner))
        return emitOpError()
               << "random-variable reference target " << reference.getTarget()
               << " is not visible from class " << current.getSymName();
      if (target.getIsStatic() ||
          !sim::get<sim::metadata::RandomVariableKind>(target))
        return emitOpError()
               << "random-variable reference target " << reference.getTarget()
               << " must be a packed instance rand or randc field";
    }
  }
  if (FlatSymbolRefAttr reference = getRandomConstraintTemplateAttr()) {
    auto templateOp =
        symbolTable.lookupNearestSymbolFrom<SimRandomConstraintTemplateOp>(
            *this, reference);
    if (!templateOp)
      return emitOpError(
          "random constraint template references an unknown template");
    if (templateOp.getOwner() != getSymName())
      return emitOpError(
          "random constraint template must be owned by this class");
  }
  return success();
}

LogicalResult SimClassFieldDeclOp::verify() {
  if (getOffsetAttr() &&
      failed(verifyNonnegative(*this, getOffsetAttr(), "field offset")))
    return failure();
  if (getIsStatic() && getOffsetAttr())
    return emitOpError("static properties cannot have an instance offset");
  if (getIsWeak() && !isa<ClassHandleType>(getType()))
    return emitOpError("weak properties must have class-handle type");
  bool bitstreamMember = has<metadata::ClassBitstreamMember>(*this);
  MemberVisibilityAttr visibility =
      get<metadata::ClassBitstreamVisibility>(*this);
  if (bitstreamMember && getIsStatic())
    return emitOpError("static properties cannot be object bit-stream members");
  if (bitstreamMember != static_cast<bool>(visibility))
    return emitOpError(
        "class bit-stream member and visibility metadata must be paired");
  if (has<metadata::EmbeddedCovergroup>(*this) &&
      (getIsStatic() || !isa<CovergroupHandleType>(getType())))
    return emitOpError(
        "embedded covergroup requires an instance covergroup-handle field");
  // The simulation dialect verifies the payload kinds of this metadata.
  IntegerAttr modeIndex = get<metadata::RandomModeIndex>(*this);
  if (modeIndex && (modeIndex.getValue().isNegative() ||
                    modeIndex.getValue().getActiveBits() > 6))
    return emitOpError(
        "random mode index exceeds the 64-property executable boundary");
  if (has<metadata::RandomObjectEdge>(*this)) {
    if (!modeIndex || getIsStatic() || getIsWeak() ||
        !isa<ClassHandleType>(getType()))
      return emitOpError(
          "random object edge requires an indexed, strong instance "
          "class-handle field");
  }
  RandomVariableKindAttr variableKind =
      get<metadata::RandomVariableKind>(*this);
  BoolAttr isSigned = get<metadata::RandomVariableSigned>(*this);
  FlatSymbolRefAttr key = get<metadata::RandomCycleKeyField>(*this);
  FlatSymbolRefAttr position = get<metadata::RandomCyclePositionField>(*this);
  if (variableKind) {
    std::optional<unsigned> width = getPackedWidth(getType());
    if (!modeIndex || getIsStatic() || !width || *width == 0 ||
        has<metadata::RandomObjectEdge>(*this))
      return emitOpError(
          "random variable metadata requires an indexed, packed instance "
          "field distinct from an object edge");
    if (!isSigned)
      return emitOpError("random variable metadata requires signedness");
    bool isRandC = variableKind.getValue() == RandomVariableKind::RandC;
    if (isRandC != static_cast<bool>(key) ||
        isRandC != static_cast<bool>(position))
      return emitOpError(
          "randc variables require key and position fields; rand variables "
          "forbid them");
    // The randc state fields themselves are resolved in verifySymbolUses.
  } else if (isSigned || key || position) {
    return emitOpError(
        "random variable auxiliary metadata requires a variable kind");
  }
  if (!isNormalizedValueType(getType()))
    return emitOpError("property must have a normalized executable type");
  return success();
}

LogicalResult
SimClassFieldDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (!lookupClass(symbolTable, *this, getOwnerAttr()))
    return emitOpError("references an unknown owner class");
  // Structural verification already rejected a randc field that is missing
  // either state reference, so only a complete pair reaches a lookup here.
  FlatSymbolRefAttr key = get<metadata::RandomCycleKeyField>(*this);
  FlatSymbolRefAttr position = get<metadata::RandomCyclePositionField>(*this);
  if (!key || !position)
    return success();
  SimClassFieldDeclOp keyField = lookupClassField(symbolTable, *this, key);
  SimClassFieldDeclOp positionField =
      lookupClassField(symbolTable, *this, position);
  auto validStateField = [&](SimClassFieldDeclOp state) {
    return state && state.getOwner() == getOwner() && !state.getIsStatic() &&
           state.getType().isInteger(64);
  };
  if (!validStateField(keyField) || !validStateField(positionField) ||
      keyField == positionField || keyField == *this || positionField == *this)
    return emitOpError(
        "randc state must name distinct owned instance i64 fields");
  return success();
}

LogicalResult SimClassMethodDeclOp::verify() {
  auto functionType = dyn_cast<FunctionType>(getFunctionType());
  if (!functionType)
    return emitOpError("method signature must be a function type");
  if (functionType.getNumInputs() == 0 ||
      !isa<ContextType>(functionType.getInput(0)))
    return emitOpError("method signature must begin with context");
  if (!getIsStatic()) {
    if (functionType.getNumInputs() < 2)
      return emitOpError("instance method signature requires explicit this");
    auto thisType = dyn_cast<ClassHandleType>(functionType.getInput(1));
    // The owner attribute is the class's name, so this check needs no lookup.
    if (!thisType ||
        thisType.getClassName().getRootReference() != getOwnerAttr().getValue())
      return emitOpError("instance method this type must name its owner class");
  }
  if (getIsTask() && functionType.getNumResults() != 0)
    return emitOpError("task method cannot have value results");
  if (getIsPure() && !getIsVirtual())
    return emitOpError("pure methods must be virtual");
  if (getIsStatic() && getIsVirtual())
    return emitOpError("static methods cannot be virtual");
  if (getIsFinal() && !getIsVirtual())
    return emitOpError("final methods must be virtual");
  if (getIsVirtual() != static_cast<bool>(getSlotAttr()))
    return emitOpError(
        "virtual methods require a slot and nonvirtual methods forbid one");
  if (getSlotAttr()) {
    if (getSlotAttr().getValue().isNegative() ||
        getSlot() > interfaceDispatchSlot)
      return emitOpError("virtual-method slot exceeds the 32-bit dispatch ABI");
  }
  if (getIsVirtual() != static_cast<bool>(getSignatureIdAttr()) ||
      (getSignatureIdAttr() && getSignatureId() == 0))
    return emitOpError(
        "virtual methods require a nonzero signature ID and nonvirtual "
        "methods forbid one");
  if (getIsPure() == static_cast<bool>(getImplementationAttr()))
    return emitOpError(
        "pure methods forbid an implementation and concrete methods require "
        "one");
  return success();
}

LogicalResult
SimClassMethodDeclOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimClassDeclOp owner = lookupClass(symbolTable, *this, getOwnerAttr());
  if (!owner)
    return emitOpError("references an unknown owner class");
  if (getSlotAttr()) {
    if (owner.getIsInterface() && getSlot() != interfaceDispatchSlot)
      return emitOpError(
          "interface virtual methods require the interface dispatch slot");
    if (!owner.getIsInterface() && getSlot() == interfaceDispatchSlot)
      return emitOpError(
          "non-interface virtual methods cannot use the interface dispatch "
          "slot");
  }
  if (owner.getIsInterface() && getIsVirtual()) {
    if (!getInterfaceOrdinalAttr() ||
        getInterfaceOrdinalAttr().getValue().isNegative() ||
        getInterfaceOrdinal() > UINT32_MAX)
      return emitOpError(
          "interface virtual methods require a 32-bit interface ordinal");
  } else if (getInterfaceOrdinalAttr()) {
    return emitOpError(
        "only interface virtual methods may have an interface ordinal");
  }
  return success();
}

static SimStorageDeclOp lookupStorage(Operation *operation, uint64_t id) {
  SimDesignOp design = operation->getParentOfType<SimDesignOp>();
  if (!design)
    return {};
  for (Operation &candidate : design.getBody().front())
    if (auto storage = dyn_cast<SimStorageDeclOp>(candidate);
        storage && storage.getId() == id)
      return storage;
  return {};
}

static LogicalResult
verifyRandomValueReference(SymbolTableCollection &symbolTable,
                           SimRandomConstraintTemplateOp templateOp,
                           SimClassDeclOp owner,
                           RandomValueReferenceAttr reference) {
  auto verifyRange = [&](Type type, StringRef source) -> LogicalResult {
    std::optional<unsigned> packedWidth = getPackedWidth(type);
    if (!packedWidth || reference.getWidth() > *packedWidth ||
        reference.getLow() > *packedWidth - reference.getWidth())
      return templateOp.emitOpError()
             << source << " does not contain packed bit range ["
             << reference.getLow() << ", "
             << reference.getLow() + reference.getWidth() << ")";
    return success();
  };

  switch (reference.getKind()) {
  case RandomValueReferenceKind::ObjectField: {
    SimClassDeclOp current = owner;
    for (FlatSymbolRefAttr pathComponent : reference.getPath()) {
      SimClassFieldDeclOp field =
          lookupClassField(symbolTable, templateOp, pathComponent);
      SimClassDeclOp fieldOwner =
          field ? lookupClass(symbolTable, field, field.getOwnerAttr())
                : SimClassDeclOp{};
      if (!field || !fieldOwner ||
          !classDerivesFrom(symbolTable, current, fieldOwner))
        return templateOp.emitOpError()
               << "random-value path field " << pathComponent
               << " is not visible from class " << current.getSymName();
      auto handle = dyn_cast<ClassHandleType>(field.getType());
      if (field.getIsStatic() || field.getIsWeak() || !handle)
        return templateOp.emitOpError()
               << "random-value path field " << pathComponent
               << " must be a strong instance class handle";
      current = lookupClass(symbolTable, field, handle.getClassName());
      if (!current)
        return templateOp.emitOpError()
               << "random-value path field " << pathComponent
               << " has an unknown class type";
    }

    SimClassFieldDeclOp target =
        lookupClassField(symbolTable, templateOp, reference.getTarget());
    SimClassDeclOp targetOwner =
        target ? lookupClass(symbolTable, target, target.getOwnerAttr())
               : SimClassDeclOp{};
    if (!target || !targetOwner ||
        !classDerivesFrom(symbolTable, current, targetOwner))
      return templateOp.emitOpError()
             << "random-value target " << reference.getTarget()
             << " is not visible from class " << current.getSymName();
    if (target.getIsStatic())
      return templateOp.emitOpError()
             << "object-field random-value target " << reference.getTarget()
             << " must be an instance field";
    return verifyRange(target.getType(), "random-value target");
  }
  case RandomValueReferenceKind::Storage: {
    uint64_t id = reference.getStorage().getValue().getZExtValue();
    SimStorageDeclOp storage = lookupStorage(templateOp, id);
    if (!storage)
      return templateOp.emitOpError()
             << "random-value reference names unknown storage ID " << id;
    return verifyRange(storage.getType(), "random-value storage");
  }
  }
  llvm_unreachable("unknown random-value reference kind");
}

LogicalResult SimRandomConstraintTemplateOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  SimClassDeclOp owner = lookupClass(symbolTable, *this, getOwnerAttr());
  if (!owner)
    return emitOpError("references an unknown owner class");

  ArrayAttr references =
      (*this)->getAttrOfType<ArrayAttr>(getReferencesAttrName());
  if (references && references.empty())
    return emitOpError("random-value references must be absent when empty");
  llvm::SmallDenseSet<Attribute> uniqueReferences;
  if (references)
    for (Attribute attribute : references) {
      auto reference = cast<RandomValueReferenceAttr>(attribute);
      if (!uniqueReferences.insert(reference).second)
        return emitOpError("random-value references contain a duplicate");
      if (failed(
              verifyRandomValueReference(symbolTable, *this, owner, reference)))
        return failure();
    }

  ArrayAttr blocks =
      (*this)->getAttrOfType<ArrayAttr>(getConstraintBlocksAttrName());
  if (!blocks || blocks.empty())
    return emitOpError("requires at least one constraint-block reference");
  llvm::SmallDenseSet<Attribute> uniqueBlocks;
  for (Attribute attribute : blocks) {
    auto block = cast<RandomConstraintBlockReferenceAttr>(attribute);
    if (!uniqueBlocks.insert(block).second)
      return emitOpError("constraint-block references contain a duplicate");
    if (block.getKind() == RandomConstraintBlockReferenceKind::Storage) {
      uint64_t id = block.getStorage().getValue().getZExtValue();
      SimStorageDeclOp storage = lookupStorage(*this, id);
      if (!storage)
        return emitOpError()
               << "constraint-block reference names unknown storage ID " << id;
      if (!storage.getType().isInteger(64))
        return emitOpError()
               << "constraint-block storage ID " << id << " must be i64";
    }
  }

  if (getBody().empty())
    return emitOpError("requires one dataflow block");
  Block &body = getBody().front();
  if (body.getNumArguments() != 0)
    return emitOpError("dataflow block cannot have arguments");

  unsigned constraintCount = 0;
  llvm::SmallDenseSet<uint32_t> softPriorities;
  for (Operation &operation : body) {
    if (auto hard = dyn_cast<SimRandomHardConstraintOp>(operation)) {
      ++constraintCount;
      continue;
    }
    if (auto soft = dyn_cast<SimRandomSoftConstraintOp>(operation)) {
      ++constraintCount;
      if (!softPriorities.insert(soft.getPriority()).second)
        return soft.emitOpError("soft priority is duplicated in its template");
      continue;
    }
    if (isa<SimRandomConstraintValueOp>(operation))
      continue;
    if (operation.getNumRegions() != 0 || operation.getNumSuccessors() != 0 ||
        !isMemoryEffectFree(&operation))
      return operation.emitOpError(
          "random constraint template dataflow must be pure and regionless");
    if (llvm::any_of(operation.getOperandTypes(),
                     [](Type type) { return !type.isSignlessInteger(); }) ||
        llvm::any_of(operation.getResultTypes(),
                     [](Type type) { return !type.isSignlessInteger(); }))
      return operation.emitOpError(
          "random constraint template dataflow must use signless integers");
  }
  if (constraintCount == 0)
    return emitOpError("requires at least one hard or soft constraint");
  for (uint32_t priority = 0; priority < softPriorities.size(); ++priority)
    if (!softPriorities.contains(priority))
      return emitOpError(
          "soft priorities must be dense from zero in declaration order");
  return success();
}

LogicalResult SimRandomConstraintValueOp::verify() {
  auto templateOp = (*this)->getParentOfType<SimRandomConstraintTemplateOp>();
  if (!templateOp)
    return emitOpError("must be nested in a random constraint template");
  if (getIndexAttr().getValue().isNegative() ||
      getIndexAttr().getValue().getActiveBits() > 32)
    return emitOpError("reference index exceeds 32 bits");
  ArrayAttr references =
      templateOp->getAttrOfType<ArrayAttr>(templateOp.getReferencesAttrName());
  uint64_t index = getIndexAttr().getValue().getZExtValue();
  if (!references || index >= references.size())
    return emitOpError("reference index is outside the template inventory");
  auto reference = cast<RandomValueReferenceAttr>(references[index]);
  if (getResult().getType().getWidth() != reference.getWidth())
    return emitOpError("result width does not match the symbolic reference");
  return success();
}

static LogicalResult verifyRandomConstraintSink(Operation *operation,
                                                IntegerAttr block) {
  auto templateOp = operation->getParentOfType<SimRandomConstraintTemplateOp>();
  if (!templateOp)
    return operation->emitOpError(
        "must be nested in a random constraint template");
  ArrayAttr blocks = templateOp->getAttrOfType<ArrayAttr>(
      templateOp.getConstraintBlocksAttrName());
  if (!blocks || block.getValue().isNegative() ||
      block.getValue().getActiveBits() > 32 ||
      block.getValue().getZExtValue() >= blocks.size())
    return operation->emitOpError(
        "constraint-block index is outside the template inventory");
  return success();
}

LogicalResult SimRandomHardConstraintOp::verify() {
  return verifyRandomConstraintSink(*this, getBlockAttr());
}

LogicalResult SimRandomSoftConstraintOp::verify() {
  if (getPriorityAttr().getValue().isNegative() ||
      getPriorityAttr().getValue().getActiveBits() > 32)
    return emitOpError("soft priority exceeds 32 bits");
  return verifyRandomConstraintSink(*this, getBlockAttr());
}

LogicalResult
SimClassAllocOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  auto type = getResult().getType();
  SimClassDeclOp descriptor =
      lookupClass(symbolTable, *this, type.getClassName());
  if (!descriptor)
    return emitOpError("result type references an unknown class");
  if (descriptor.getIsAbstract() || descriptor.getIsInterface())
    return emitOpError("cannot allocate an abstract or interface class");
  return success();
}

LogicalResult SimClassCopyOp::verify() {
  if (getSource().getType() != getResult().getType())
    return emitOpError(
        "source and result must have the same static class type");
  return success();
}

LogicalResult SimClassSampledOp::verify() {
  if (getSource().getType() != getResult().getType())
    return emitOpError(
        "source and result must have the same static class type");
  return success();
}

LogicalResult
SimWeakCreateOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimClassDeclOp wrapper =
      lookupClass(symbolTable, *this, getResult().getType().getClassName());
  if (!wrapper || !wrapper.getWeakReferentAttr())
    return emitOpError("result must be a declared weak_reference wrapper");
  if (wrapper.getWeakReferentAttr() != getReferent().getType().getClassName())
    return emitOpError(
        "referent type does not match the weak_reference specialization");
  return success();
}

LogicalResult
SimWeakGetOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimClassDeclOp wrapper =
      lookupClass(symbolTable, *this, getWeak().getType().getClassName());
  if (!wrapper || !wrapper.getWeakReferentAttr())
    return emitOpError("operand must be a declared weak_reference wrapper");
  if (wrapper.getWeakReferentAttr() != getResult().getType().getClassName())
    return emitOpError(
        "result type does not match the weak_reference specialization");
  return success();
}

LogicalResult
SimWeakClearOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimClassDeclOp wrapper =
      lookupClass(symbolTable, *this, getWeak().getType().getClassName());
  if (!wrapper || !wrapper.getWeakReferentAttr())
    return emitOpError("operand must be a declared weak_reference wrapper");
  return success();
}

LogicalResult
SimClassBuiltinUpcastOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimClassDeclOp declaration =
      lookupClass(symbolTable, *this, getObject().getType().getClassName());
  llvm::SmallPtrSet<Operation *, 8> visited;
  while (declaration && visited.insert(declaration).second) {
    if (FlatSymbolRefAttr base = declaration.getBuiltinBaseAttr()) {
      SimClassFieldDeclOp field = lookupClassField(symbolTable, *this, base);
      if (!field || field.getType() != getResult().getType())
        return emitOpError(
            "result does not match the declared builtin base type");
      return success();
    }
    declaration =
        declaration.getBaseAttr()
            ? lookupClass(symbolTable, *this, declaration.getBaseAttr())
            : SimClassDeclOp{};
  }
  return emitOpError("operand class has no declared builtin base");
}

LogicalResult
SimClassIsInstanceOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (!lookupClass(symbolTable, *this, getTargetAttr()))
    return emitOpError("references an unknown target class");
  return success();
}

LogicalResult
SimClassCastOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  auto source = dyn_cast<ClassHandleType>(getObject().getType());
  auto target = getResult().getType();
  SimClassDeclOp targetClass =
      lookupClass(symbolTable, *this, target.getClassName());
  if (!targetClass)
    return emitOpError("cast references an unknown class");
  if (!source) {
    llvm::SmallPtrSet<Operation *, 8> visited;
    for (SimClassDeclOp ancestor = targetClass;
         ancestor && visited.insert(ancestor).second;
         ancestor = ancestor.getBaseAttr() ? lookupClass(symbolTable, *this,
                                                         ancestor.getBaseAttr())
                                           : SimClassDeclOp{}) {
      if (FlatSymbolRefAttr base = ancestor.getBuiltinBaseAttr()) {
        SimClassFieldDeclOp field = lookupClassField(symbolTable, *this, base);
        if (field && field.getType() == getObject().getType())
          return success();
        break;
      }
    }
    return emitOpError(
        "target class does not derive from the builtin source type");
  }
  SimClassDeclOp sourceClass =
      lookupClass(symbolTable, *this, source.getClassName());
  if (!sourceClass)
    return emitOpError("cast references an unknown class");
  bool targetInterface = targetClass.getIsInterface();
  bool sourceInterface = sourceClass.getIsInterface();
  if (!targetInterface && !sourceInterface &&
      !classDerivesFrom(symbolTable, sourceClass, targetClass) &&
      !classDerivesFrom(symbolTable, targetClass, sourceClass))
    return emitOpError("cast classes are unrelated");
  return success();
}

LogicalResult
SimClassFieldRefOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  SimClassFieldDeclOp field =
      lookupClassField(symbolTable, *this, getFieldAttr());
  if (!field)
    return emitOpError("references an unknown class property");
  if (field.getIsStatic())
    return emitOpError(
        "cannot form an instance reference to a static property");
  auto objectType = getObject().getType();
  SimClassDeclOp objectClass =
      lookupClass(symbolTable, *this, objectType.getClassName());
  SimClassDeclOp fieldOwner =
      lookupClass(symbolTable, *this, field.getOwnerAttr());
  if (!objectClass || !fieldOwner ||
      !classDerivesFrom(symbolTable, objectClass, fieldOwner))
    return emitOpError("property is not a member of the receiver class");
  auto resultType = getResult().getType();
  if (resultType.getElementType() != field.getType() ||
      resultType.getOwnerClass() != objectType.getClassName())
    return emitOpError("managed reference type does not match the property");
  return success();
}

LogicalResult SimObserverManagedReadOp::verify() {
  // An observer reports its reads, and so does a subroutine it calls; the
  // waiting process calls it too when it evaluates the condition first.
  if (!(*this)->getParentOfType<SimFuncOp>())
    return emitOpError("must be nested in a simulation function");
  return success();
}

bool SimManagedWatchOp::coversVariable(ValueRange watched, size_t index) {
  return isa<RefType>(watched[index].getType()) &&
         llvm::any_of(watched, [&](Value value) {
           auto watch = value.getDefiningOp<SimManagedWatchOp>();
           return watch && watch.getKind() == ManagedWatchKind::Element &&
                  watch.getInput() == watched[index];
         });
}

LogicalResult SimMonitorReadOp::verify() {
  Value source = getSource();
  const bool ring = getKind() == MonitorReadKind::Clocked ||
                    getKind() == MonitorReadKind::Past;
  if ((getKind() == MonitorReadKind::Time) != !source)
    return emitOpError("reads either a signal or the time");
  if (ring ? static_cast<int64_t>(getAge()) < 0 : getAge() != 0)
    return emitOpError("only a sample of a ring has an age");
  if (getKind() == MonitorReadKind::Random) {
    if (!isa<ProcessType>(source.getType()))
      return emitOpError("only a process has a random state");
    return success();
  }
  if (ring) {
    if (!source.getType().isSignlessInteger(64))
      return emitOpError("a sample ring has a 64-bit ID");
    return success();
  }
  if (getKind() == MonitorReadKind::Delayed && !isa<RefType>(source.getType()))
    return emitOpError("only a variable is read one time step later");
  if (source &&
      !(isa<RefType, NetType>(source.getType()) ||
        (getKind() == MonitorReadKind::Sampled &&
         source.getType().isSignlessInteger(64))))
    return emitOpError("source must be a variable, net, or sampled site ID");
  if (getKind() == MonitorReadKind::Strength && !isa<NetType>(source.getType()))
    return emitOpError("only a net has a strength");
  return success();
}

LogicalResult SimManagedWatchOp::verify() {
  Type input = getInput().getType();
  if (getElement().has_value() != (getKind() == ManagedWatchKind::Element))
    return emitOpError("only element watches name an element");
  switch (getKind()) {
  case ManagedWatchKind::Element: {
    auto reference = dyn_cast<RefType>(input);
    Type element =
        reference ? getContainerElement(reference.getElementType()) : Type();
    std::optional<unsigned> width =
        element ? getElementWatchWidth(element) : std::nullopt;
    if (!width)
      return emitOpError("element watches require a variable with an array of "
                         "packed values or reals");
    ArrayRef<int64_t> bits = *getElement();
    auto map = dyn_cast<AssocArrayType>(reference.getElementType());
    bool strings = map && isa<StringType>(map.getKeyType());
    if (bits.empty())
      return emitOpError("element watches require an index and its bits");
    StringRef last;
    uint64_t key = 0;
    int64_t low = -1;
    while (!bits.empty()) {
      if (bits.size() < 3 || bits[1] < 0 || bits[2] <= 0 || bits[1] > *width ||
          bits[2] > *width - bits[1])
        return emitOpError("element watches require an index and its bits");
      uint64_t next = bits[0];
      int64_t start = bits[1];
      bits = bits.drop_front(3);
      bool before = next < key, equal = next == key;
      if (strings) {
        if (next > bits.size() * sizeof(int64_t))
          return emitOpError("missing bytes of a string index");
        StringRef text(reinterpret_cast<const char *>(bits.data()), next);
        before = text < last;
        equal = text == last;
        last = text;
        bits = bits.drop_front(llvm::divideCeil(next, 8));
      }
      if (before || (equal && start < low))
        return emitOpError("expected array indices and bit ranges in order");
      key = next;
      low = start;
    }
    break;
  }
  case ManagedWatchKind::Field:
    if (!isa<ManagedRefType>(input))
      return emitOpError("field watches require a managed reference");
    break;
  case ManagedWatchKind::ContainerSize:
    if (!isa<DynamicArrayType, QueueType, AssocArrayType, MailboxType,
             SemaphoreType>(input))
      return emitOpError(
          "container-size watches require a dynamic, queue, or associative "
          "array, a mailbox or a semaphore handle");
    break;
  case ManagedWatchKind::Event:
    if (!isa<EventType>(input))
      return emitOpError("event watches require a named event");
    break;
  case ManagedWatchKind::ProcessState:
    if (!isa<ProcessType>(input))
      return emitOpError("process-state watches require a process");
    break;
  case ManagedWatchKind::Coverage:
    if (!matchPattern(getInput(), m_Zero()) || !input.isInteger(64))
      return emitOpError("coverage watches require the i64 constant zero");
    break;
  }
  return success();
}

LogicalResult SimManagedLoadOp::verify() {
  if (getReference().getType().getElementType() != getResult().getType())
    return emitOpError("result type must match the referenced element");
  return success();
}

LogicalResult SimManagedStoreOp::verify() {
  if (getReference().getType().getElementType() != getValue().getType())
    return emitOpError("value type must match the referenced element");
  return success();
}

LogicalResult SimManagedBitsDynStoreOp::verify() {
  Type element = getReference().getType().getElementType();
  std::optional<unsigned> fieldWidth = getPackedWidth(element);
  if (!fieldWidth || !isa<IntegerType>(getPackedScalarType(element)))
    return emitOpError("reference must select a two-state packed field");
  if (!getReplacement().getType().isSignless() ||
      getReplacement().getType().getWidth() > 64)
    return emitOpError(
        "replacement must be a signless integer no wider than 64 bits");
  if (getReplacement().getType().getWidth() > *fieldWidth)
    return emitOpError("replacement width exceeds the packed field width");
  if (!getLowBit().getType().isSignless())
    return emitOpError("low-bit index must be a signless integer");
  return success();
}

/// Check the path of an element access and that it ends at a `leaf`.
static LogicalResult verifyElementPath(Operation *op, Type type,
                                       ArrayRef<int64_t> path,
                                       ValueRange indices, Type leaf) {
  if (path.empty())
    return op->emitOpError("path must have a step");
  size_t dynamic = 0;
  for (int64_t step : path) {
    if (!isa<UnpackedArrayType, UnpackedStructType, UnpackedUnionType>(type))
      return op->emitOpError("path must select through unpacked aggregates");
    if (ShapedType::isDynamic(step)) {
      if (!isa<UnpackedArrayType>(type) || dynamic == indices.size())
        return op->emitOpError("each index operand must select an element of "
                               "an unpacked array");
      if (failed(verifyNormalizedIndex(op, indices[dynamic++].getType())))
        return failure();
      step = 0;
    }
    if (step < 0 || step >= static_cast<int64_t>(getAggregateNumElements(type)))
      return op->emitOpError("path step is out of range");
    type = getAggregateElementType(type, step);
  }
  if (dynamic != indices.size())
    return op->emitOpError("path must use every index operand");
  if (type != leaf)
    return op->emitOpError("value type must match the selected subelement");
  return success();
}

LogicalResult SimManagedElementLoadOp::verify() {
  return verifyElementPath(*this, getReference().getType().getElementType(),
                           getPath(), getIndices(), getResult().getType());
}

LogicalResult SimManagedElementStoreOp::verify() {
  return verifyElementPath(*this, getReference().getType().getElementType(),
                           getPath(), getIndices(), getValue().getType());
}

LogicalResult SimManagedNBAEnqueueOp::verify() {
  if (getDestination().getType().getElementType() != getValue().getType())
    return emitOpError("value type must match the referenced element");
  return success();
}

// Packed and real values, and unpacked structs, arrays and untagged unions of
// them, which a mask covers.
static bool hasFixedBitLayout(Type type) {
  if (getPackedWidth(type) || isa<Float32Type, Float64Type>(type))
    return true;
  if (auto array = dyn_cast<UnpackedArrayType>(type))
    return hasFixedBitLayout(array.getElementType());
  auto choice = dyn_cast<UnpackedUnionType>(type);
  if (!isa<UnpackedStructType>(type) && (!choice || choice.getIsTagged()))
    return false;
  for (unsigned index = 0, count = getAggregateNumElements(type);
       index != count; ++index)
    if (!hasFixedBitLayout(getAggregateElementType(type, index)))
      return false;
  return true;
}

LogicalResult SimManagedNBAEnqueueMaskedOp::verify() {
  Type element = TypeSwitch<Type, Type>(getDestination().getType())
                     .Case<ManagedRefType, ReferencePathType>(
                         [](auto type) { return type.getElementType(); })
                     .Default([](Type) { return Type{}; });
  if (element != getValue().getType())
    return emitOpError("value type must match the referenced element");
  if (getMask().getType() != getValue().getType() ||
      !hasFixedBitLayout(getValue().getType()))
    return emitOpError("mask must have the value's fixed-layout type");
  return success();
}

LogicalResult SimReferencePathNBAEnqueueOp::verify() {
  if (getDestination().getType().getElementType() != getValue().getType())
    return emitOpError("value type must match the referenced element");
  return success();
}

LogicalResult SimArgumentRefFromRefOp::verify() {
  if (!haveCompatibleArgumentRefLayout(getInput().getType().getElementType(),
                                       getResult().getType().getElementType()))
    return emitOpError(
        "input and result element types must have equivalent packed layouts");
  return success();
}

LogicalResult SimArgumentRefFromManagedOp::verify() {
  if (!haveCompatibleArgumentRefLayout(getInput().getType().getElementType(),
                                       getResult().getType().getElementType()))
    return emitOpError(
        "input and result element types must have equivalent packed layouts");
  return success();
}

LogicalResult SimArgumentRefRetypeOp::verify() {
  if (!haveCompatibleArgumentRefLayout(getInput().getType().getElementType(),
                                       getResult().getType().getElementType()))
    return emitOpError(
        "input and result element types must have equivalent packed layouts");
  return success();
}

LogicalResult SimReferencePathIndexOp::verify() {
  Type containerType = getContainer().getType();
  Type elementType;
  if (auto array = dyn_cast<DynamicArrayType>(containerType))
    elementType = array.getElementType();
  else if (auto queue = dyn_cast<QueueType>(containerType))
    elementType = queue.getElementType();
  else
    return emitOpError("container must be a dynamic array or queue");
  if (elementType != getResult().getType().getElementType())
    return emitOpError("result element must match the container element");
  if (getOwnerReference() &&
      getOwnerReference().getType().getElementType() != containerType)
    return emitOpError("owner reference must refer to the container type");
  return success();
}

LogicalResult SimReferencePathAssocOp::verify() {
  AssocArrayType array = getArray().getType();
  if (failed(verifyAssocLookupKey(getOperation(), array, getKey().getType())))
    return failure();
  if (array.getElementType() != getResult().getType().getElementType())
    return emitOpError("result element must match the associative element");
  if (getOwnerReference().getType().getElementType() != array)
    return emitOpError("owner reference must refer to the associative array");
  return success();
}

LogicalResult SimReferencePathStringCharacterOp::verify() {
  if (!getResult().getType().getElementType().isInteger(8))
    return emitOpError("result must refer to one eight-bit character");
  if (!isa<StringType>(getOwnerReference().getType().getElementType()))
    return emitOpError("owner reference must refer to a string");
  return success();
}

LogicalResult SimReferencePathAggregateElementOp::verify() {
  Type owner = getOwnerReference().getType().getElementType();
  Type element = getResult().getType().getElementType();
  if (auto width = getPackedWidth(owner)) {
    // A packed window uses bit offsets from the low end. Its index may
    // extend past either end of the owner (11.5.1).
    auto descriptor = getElementDescriptor(element);
    if (getLeft() || getRight() != *width - 1 || getElementSpan() != 1 ||
        !getPackedWidth(element) || !descriptor ||
        getElementKind() != descriptor->kind ||
        getElementFlags() != descriptor->flags ||
        getBitWidth() != descriptor->bitWidth ||
        getValueSize() != descriptor->valueSize || !getTraceOffsets().empty())
      return emitOpError("packed selection does not match the bit layout");
  } else {
    auto array = dyn_cast<UnpackedArrayType>(owner);
    if (!array)
      return emitOpError(
          "owner reference must refer to a fixed unpacked array");
    if (array.getElementType() != element)
      return emitOpError("result element must match the array element");
    if (static_cast<int64_t>(getLeft()) != array.getLeft() ||
        static_cast<int64_t>(getRight()) != array.getRight())
      return emitOpError("declared bounds do not match the owner array");
    std::optional<uint64_t> span = getArrayElementStorageStride(array);
    if (!span || getElementSpan() != *span || getElementSpan() == 0)
      return emitOpError("element span does not match the owner array layout");
  }
  if (getTypeId() == 0 || getValueSize() == 0 || getAlignment() == 0 ||
      getValueSize() % getAlignment() != 0)
    return emitOpError("element metadata is invalid");
  if (getTraceOffsets().size() != getTraceKinds().size())
    return emitOpError("trace offset and kind inventories must match");
  return success();
}

LogicalResult SimReferencePathAggregateSliceOp::verify() {
  if (!isAggregateType(getOwnerReference().getType().getElementType()))
    return emitOpError("owner reference must refer to a fixed aggregate");
  if (getValueSize() > UINT64_MAX / 8)
    return emitOpError("selected element size overflows the bit layout");
  uint64_t width = getBitWidth() ? getBitWidth() : getValueSize() * 8;
  if (!getOwnerBitWidth() || !getOwnerPlaneSize() ||
      getOwnerPlaneSize() > UINT64_MAX / 8 ||
      getOwnerBitWidth() > getOwnerPlaneSize() * 8 ||
      getBitOffset() > getOwnerBitWidth() ||
      width > getOwnerBitWidth() - getBitOffset())
    return emitOpError("selected bit window is outside the owner layout");
  if (!getTypeId() || !getValueSize() || !getAlignment() ||
      (getAlignment() & (getAlignment() - 1)) ||
      getValueSize() % getAlignment() != 0 || width > getValueSize() * 8 ||
      getTraceOffsets().size() != getTraceKinds().size())
    return emitOpError("selected element metadata is invalid");
  auto resultWidth = getPackedWidth(getResult().getType().getElementType());
  if (resultWidth && *resultWidth != width)
    return emitOpError("selected bit width must match the result element type");
  bool fourState = static_cast<uint32_t>(getElementFlags()) &
                   static_cast<uint32_t>(ElementFlags::FourState);
  if (fourState && !getOwnerFourState())
    return emitOpError("four-state selection requires an owner unknown plane");
  return success();
}

LogicalResult SimArgumentRefFromPathOp::verify() {
  if (!haveCompatibleArgumentRefLayout(getInput().getType().getElementType(),
                                       getResult().getType().getElementType()))
    return emitOpError(
        "input and result element types must have equivalent packed layouts");
  return success();
}

LogicalResult SimArgumentRefLoadOp::verify() {
  if (getReference().getType().getElementType() != getResult().getType())
    return emitOpError("result type must match the referenced element");
  return success();
}

LogicalResult SimArgumentRefStoreOp::verify() {
  if (getMask() && (getMask().getType() != getValue().getType() ||
                    !getPackedWidth(getValue().getType())))
    return emitOpError("mask must have the same packed type as the value");
  if (getReference().getType().getElementType() != getValue().getType())
    return emitOpError("value type must match the referenced element");
  return success();
}

LogicalResult SimClassRootBindOp::verify() {
  Type type = getObject().getType();
  SmallVector<ManagedHandleSlot, 2> slots;
  if (isa<ManagedRefType>(type))
    slots.push_back(
        {0, static_cast<uint32_t>(ManagedHandleKind::Class), false});
  else if (isa<ArgumentRefType>(type))
    slots.push_back(
        {0,
         static_cast<uint32_t>(ManagedHandleKind::Class) |
             static_cast<uint32_t>(ManagedHandleKind::ReferencePath),
         false});
  else if (!getManagedHandleSlots(type, slots))
    return emitOpError("rooted value has no fixed managed layout");
  auto selected = llvm::find_if(slots, [&](const ManagedHandleSlot &slot) {
    return slot.bitOffset == getBitOffset();
  });
  if (selected == slots.end())
    return emitOpError("bit offset does not select a managed handle");
  ManagedRootMode expectedMode = selected->conditional
                                     ? ManagedRootMode::Candidate
                                     : ManagedRootMode::Exact;
  if (getMode() != expectedMode || getKindMask() != selected->kindMask)
    return emitOpError("root mode or managed-kind mask disagrees with type");
  return success();
}

LogicalResult
SimClassDirectCallOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (failed(verifyVPICallSite(*this, symbolTable, false)))
    return failure();
  auto callee =
      symbolTable.lookupNearestSymbolFrom<SimFuncOp>(*this, getCalleeAttr());
  if (!callee)
    return emitOpError("references an unknown method implementation");
  if (callee.getEntryKind() != EntryKind::Function)
    return emitOpError("must reference a zero-time function implementation");
  FunctionType type = callee.getFunctionType();
  SmallVector<Type> inputs;
  inputs.push_back(getReceiver().getType());
  llvm::append_range(inputs, getArguments().getTypes());
  // Context is supplied by the containing executable function.
  if (type.getNumInputs() != inputs.size() + 1 ||
      !isa<ContextType>(type.getInput(0)) ||
      !llvm::equal(type.getInputs().drop_front(), inputs) ||
      !llvm::equal(type.getResults(), getResultTypes()))
    return emitOpError("operands or results do not match the method");
  return success();
}

LogicalResult SimClassDispatchTargetsOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  for (Attribute attribute : getTargets()) {
    auto reference = dyn_cast<SymbolRefAttr>(attribute);
    auto method =
        reference ? symbolTable.lookupNearestSymbolFrom<SimClassMethodDeclOp>(
                        *this, reference)
                  : SimClassMethodDeclOp{};
    if (!method || !method.getIsVirtual())
      return emitOpError("references an unknown non-virtual dispatch target");
  }
  return success();
}

LogicalResult
SimClassVirtualCallOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (failed(verifyVPICallSite(*this, symbolTable, false)))
    return failure();
  auto method = symbolTable.lookupNearestSymbolFrom<SimClassMethodDeclOp>(
      *this, getMethodAttr());
  if (!method || !method.getIsVirtual() || !method.getSlot() ||
      *method.getSlot() != getSlot())
    return emitOpError("references an unknown or incompatible virtual slot");
  if (getSignatureId() == 0 || !method.getSignatureIdAttr() ||
      *method.getSignatureId() != getSignatureId())
    return emitOpError("signature ID does not match the virtual method");
  auto type = cast<FunctionType>(method.getFunctionType());
  SmallVector<Type> inputs;
  inputs.push_back(getReceiver().getType());
  llvm::append_range(inputs, getArguments().getTypes());
  if (type.getNumInputs() != inputs.size() + 1 ||
      !llvm::equal(type.getInputs().drop_front(), inputs) ||
      !llvm::equal(type.getResults(), getResultTypes()))
    return emitOpError()
           << "operands or results do not match the method slot (expected "
           << type << ", got inputs " << TypeRange(inputs) << " and results "
           << getResultTypes() << ")";
  return success();
}

LogicalResult
SimVPIClassCallDispatchOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("must be directly contained in a simulation design");
  auto call =
      symbols.lookupNearestSymbolFrom<SimVPICallDeclOp>(*this, getCallAttr());
  if (!call || !call.getIsIndirect())
    return emitOpError("must name an indirect VPI call declaration");
  auto method = symbols.lookupNearestSymbolFrom<SimClassMethodDeclOp>(
      *this, getMethodAttr());
  if (!method || !method.getIsVirtual() || method.getIsStatic() ||
      !method.getSlot() || !method.getSignatureId() ||
      !*method.getSignatureId())
    return emitOpError("must name an exact virtual method slot and signature");
  auto receiver = cast<ClassHandleType>(getReceiverType());
  auto declaration = symbols.lookupNearestSymbolFrom<SimClassDeclOp>(
      *this, receiver.getClassName());
  if (!declaration)
    return emitOpError("receiver type must name a declared class");
  auto signature = cast<FunctionType>(method.getFunctionType());
  if (signature.getNumInputs() < 2 || signature.getInput(1) != receiver)
    return emitOpError("receiver type disagrees with the virtual method ABI");
  using Kind = reflection::VPIObjectKind;
  auto kind = static_cast<Kind>(call.getVpiKind());
  bool task = kind == Kind::TaskCall || kind == Kind::MethodTaskCall;
  if (method.getIsTask() != task ||
      (kind != Kind::FuncCall && kind != Kind::MethodFuncCall && !task))
    return emitOpError("method task/function kind disagrees with the call");
  return success();
}

} // namespace talos::sim
