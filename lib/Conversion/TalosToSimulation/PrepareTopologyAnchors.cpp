//===- PrepareTopologyAnchors.cpp - Descriptor anchors --------------------===//
//
// The first phases of DesignDescriptorMaterializer: the definitions' kinds,
// the array shapes, the anchor sources and their kinds, the parameter payloads
// and inventory ids, the class symbols, and the VPI object anchor of every
// anchor source.
//
//===----------------------------------------------------------------------===//

#include "DesignDescriptorMaterializer.h"

#include "PrepareTopology.h"
#include "talos/Frontend/UPF.h"

#include "Detail.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

using namespace mlir;

namespace talos::simlowering {

DesignDescriptorMaterializer::VPIKind
DesignDescriptorMaterializer::primitiveKind(
    semantic::SVPrimitiveInstanceSymbolOp primitive) {
  if (primitive->hasAttr("udp_metadata"))
    return VPIKind::Udp;
  StringAttr primitiveName =
      primitive->getAttrOfType<StringAttr>("primitive_name");
  StringRef name = primitiveName ? primitiveName.getValue() : StringRef{};
  bool isSwitch = name == "nmos" || name == "pmos" || name == "cmos" ||
                  name == "rnmos" || name == "rpmos" || name == "rcmos" ||
                  name == "tran" || name == "rtran" || name == "tranif0" ||
                  name == "tranif1" || name == "rtranif0" || name == "rtranif1";
  return isSwitch ? VPIKind::Switch : VPIKind::Gate;
}

std::optional<DesignDescriptorMaterializer::VPIKind>
DesignDescriptorMaterializer::instanceLeafKind(Operation *leaf) {
  if (auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(leaf)) {
    switch (primitiveKind(primitive)) {
    case VPIKind::Gate:
      return VPIKind::GateArray;
    case VPIKind::Switch:
      return VPIKind::SwitchArray;
    case VPIKind::Udp:
      return VPIKind::UdpArray;
    default:
      llvm_unreachable("unexpected primitive VPI kind");
    }
  }
  auto instance = dyn_cast<semantic::SVInstanceSymbolOp>(leaf);
  if (!instance)
    return std::nullopt;
  if (auto reference = instance.getReferencedSymbolAttr()) {
    auto found = definitionKinds.find(reference.getLeafReference());
    if (found != definitionKinds.end()) {
      switch (found->second) {
      case semantic::SVDefinitionKind::Interface:
        return VPIKind::InterfaceArray;
      case semantic::SVDefinitionKind::Program:
        return VPIKind::ProgramArray;
      case semantic::SVDefinitionKind::Module:
        return VPIKind::ModuleArray;
      }
    }
  }
  for (Operation &child : instance.getBody().front()) {
    auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(&child);
    if (!body)
      continue;
    if (auto kind = body->getAttrOfType<IntegerAttr>("vpi_scope_kind")) {
      switch (static_cast<VPIKind>(kind.getValue().getZExtValue())) {
      case VPIKind::Interface:
        return VPIKind::InterfaceArray;
      case VPIKind::Program:
        return VPIKind::ProgramArray;
      default:
        return VPIKind::ModuleArray;
      }
    }
  }
  return VPIKind::ModuleArray;
}

void DesignDescriptorMaterializer::collectDefinitionKinds() {
  if (auto metrics = cov::get<cov::Metrics>(module))
    retainCoverageSourceTypes = llvm::any_of(metrics, [](Attribute metric) {
      auto name = dyn_cast<StringAttr>(metric);
      return name && name.getValue() == "toggle";
    });

  // Freeze every source object that can own the static reflection records
  // the later phases materialize.  The anchor symbol, rather than an erased
  // semantic node ID or a display path, is the canonical identity of the
  // object.
  module.walk([&](semantic::SVDefinitionSymbolOp definition) {
    definitionKinds.try_emplace(definition.getSymName(),
                                definition.getDefinitionKind());
    if (StringAttr name = definition->getAttrOfType<StringAttr>("name"))
      definitionNames.try_emplace(definition.getSymName(), name);
  });
}

void DesignDescriptorMaterializer::collectArrayShapes() {
  module.walk([&](semantic::SVInstanceArraySymbolOp array) {
    // Forwarded interface-array ports can reference a detached, elementless
    // Slang symbol stub. It describes the connection's type/shape, not a
    // second elaborated array with a runtime VPI identity. Real arrays live
    // in the elaborated hierarchy and must still satisfy the extent checks.
    if (isa<ModuleOp>(array->getParentOp()) && array.getBody().front().empty())
      return;
    if (isa_and_nonnull<semantic::SVInstanceArraySymbolOp>(
            array->getParentOp()))
      return;
    // Legacy hand-authored semantic IR predates exact source ranges. It can
    // still lower executable array values, but it cannot safely contribute a
    // relation-indexed VPI identity.
    if (!array.getArrayRangeAttr())
      return;
    SmallVector<int64_t> ranges;
    std::optional<VPIKind> leafKind;
    std::optional<unsigned> leafDepth;
    SmallVector<int64_t> path;
    SmallVector<std::pair<Operation *, SmallVector<int64_t>>> memberPlans;
    std::function<bool(semantic::SVInstanceArraySymbolOp, unsigned)> visit =
        [&](semantic::SVInstanceArraySymbolOp current,
            unsigned dimension) -> bool {
      DenseI64ArrayAttr rangeAttr = current.getArrayRangeAttr();
      if (!rangeAttr || rangeAttr.size() != 2) {
        emitError(getSemanticLocation(current))
            << "instance-array dimension requires an exact source range";
        return false;
      }
      ArrayRef<int64_t> range = rangeAttr.asArrayRef();
      if (ranges.size() == dimension * 2)
        llvm::append_range(ranges, range);
      else if (ranges[dimension * 2] != range[0] ||
               ranges[dimension * 2 + 1] != range[1]) {
        emitError(getSemanticLocation(current))
            << "instance-array branches have mismatched dimension ranges";
        return false;
      }
      uint64_t distance = range[0] >= range[1]
                              ? static_cast<uint64_t>(range[0]) -
                                    static_cast<uint64_t>(range[1])
                              : static_cast<uint64_t>(range[1]) -
                                    static_cast<uint64_t>(range[0]);
      if (distance == UINT64_MAX || distance + 1 > UINT32_MAX) {
        emitError(getSemanticLocation(current))
            << "instance-array dimension exceeds VPI relation encoding";
        return false;
      }
      uint64_t extent = distance + 1;
      SmallVector<Operation *> elements;
      for (Operation &child : current.getBody().front())
        if (isa<semantic::SVInstanceArraySymbolOp, semantic::SVInstanceSymbolOp,
                semantic::SVPrimitiveInstanceSymbolOp>(&child))
          elements.push_back(&child);
      if (elements.size() != extent) {
        emitError(getSemanticLocation(current))
            << "instance-array dimension has " << elements.size()
            << " elements but its source range requires " << extent;
        return false;
      }
      bool nested = isa<semantic::SVInstanceArraySymbolOp>(elements.front());
      for (Operation *element : elements)
        if (isa<semantic::SVInstanceArraySymbolOp>(element) != nested) {
          emitError(getSemanticLocation(current))
              << "instance-array dimension mixes nested arrays and leaves";
          return false;
        }
      int64_t lower = std::min(range[0], range[1]);
      for (auto [ordinal, element] : llvm::enumerate(elements)) {
        __int128 index = static_cast<__int128>(lower) + ordinal;
        if (index < INT64_MIN || index > INT64_MAX)
          return false;
        path.push_back(static_cast<int64_t>(index));
        if (nested) {
          if (!visit(cast<semantic::SVInstanceArraySymbolOp>(element),
                     dimension + 1))
            return false;
        } else {
          unsigned depth = dimension + 1;
          if (leafDepth && *leafDepth != depth) {
            emitError(getSemanticLocation(element))
                << "instance-array branches have mismatched terminal ranks";
            return false;
          }
          leafDepth = depth;
          std::optional<VPIKind> kind = instanceLeafKind(element);
          if (!kind) {
            emitError(getSemanticLocation(element))
                << "instance-array leaf has no supported VPI identity";
            return false;
          }
          if (leafKind && *leafKind != *kind) {
            emitError(getSemanticLocation(element))
                << "instance-array leaves have mixed VPI object kinds";
            return false;
          }
          leafKind = *kind;
          memberPlans.emplace_back(element, path);
        }
        path.pop_back();
      }
      return true;
    };
    if (!visit(array, 0) || !leafKind) {
      invalid = true;
      return;
    }
    if ((*leafKind == VPIKind::GateArray || *leafKind == VPIKind::SwitchArray ||
         *leafKind == VPIKind::UdpArray) &&
        ranges.size() != 2) {
      emitError(getSemanticLocation(array))
          << "primitive instance arrays must be one-dimensional";
      invalid = true;
      return;
    }
    fixedArrayKinds.try_emplace(array, *leafKind);
    fixedArrayRanges.try_emplace(array, std::move(ranges));
    for (auto &[element, indices] : memberPlans) {
      relationArrayMemberRoots[element] = array;
      relationArrayMemberIndices[element] = std::move(indices);
    }
  });
  module.walk([&](semantic::SVGenerateBlockArraySymbolOp array) {
    if (DenseI64ArrayAttr indices = array.getArrayIndicesAttr()) {
      SmallVector<Operation *> elements;
      for (Operation &child : array.getBody().front()) {
        if (isa<semantic::SVGenerateBlockSymbolOp>(&child)) {
          if (auto uninstantiated =
                  child.getAttrOfType<BoolAttr>("is_uninstantiated");
              uninstantiated && uninstantiated.getValue()) {
            emitError(getSemanticLocation(&child))
                << "generate-array contains an uninstantiated indexed "
                   "element";
            invalid = true;
            return;
          }
          elements.push_back(&child);
        }
      }
      if (elements.size() != static_cast<size_t>(indices.size())) {
        emitError(getSemanticLocation(array))
            << "generate-array source indices do not match its elements";
        invalid = true;
        return;
      }
      llvm::DenseSet<int64_t> uniqueIndices;
      for (int64_t index : indices.asArrayRef())
        if (!uniqueIndices.insert(index).second) {
          emitError(getSemanticLocation(array))
              << "generate-array source indices must be unique";
          invalid = true;
          return;
        }
      sparseArrayIndices.try_emplace(
          array, SmallVector<int64_t>(indices.asArrayRef()));
      for (auto [ordinal, element] : llvm::enumerate(elements)) {
        relationArrayMemberRoots[element] = array;
        relationArrayMemberIndices[element] = {indices.asArrayRef()[ordinal]};
      }
    }
  });
  module.walk([&](Operation *operation) {
    auto variable = dyn_cast<semantic::SVVariableSymbolOp>(operation);
    if (variable && getMergedFormalVariable(variable))
      return;
    if (!variable && !isStaticFormal(operation))
      return;
    // An automatic event or event array belongs to the frame of each
    // activation (IEEE 1800-2023 37.43), which lists it as a frame local. A
    // static anchor beside it would be a second declaration of the same event.
    if (variable &&
        variable.getLifetime() == semantic::SVVariableLifetime::Automatic)
      return;
    TypeAttr semanticType = operation->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType)
      return;
    Type current = semanticType.getValue();
    SmallVector<int64_t> ranges;
    for (;;) {
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(current)) {
        ranges.push_back(array.getLeft());
        ranges.push_back(array.getRight());
        current = array.getElementType();
        continue;
      }
      if (auto array = dyn_cast<semantic::UnpackedArrayType>(current)) {
        ranges.push_back(static_cast<int64_t>(array.getSize()) - 1);
        ranges.push_back(0);
        current = array.getElementType();
        continue;
      }
      break;
    }
    if (!isa<semantic::EventType>(current))
      return;
    if (ranges.empty())
      scalarNamedEvents.insert(operation);
    else
      namedEventArrayRanges.try_emplace(operation, std::move(ranges));
  });
}

bool DesignDescriptorMaterializer::isClockingDelay(Operation *source) {
  return isa<semantic::SVDelayControlOp, semantic::SVOneStepDelayControlOp>(
      source);
}

void DesignDescriptorMaterializer::retainClockingSkew(
    Operation *delay, sim::SimVPIObjectAnchorOp owner, bool input) {
  if (delay)
    clockingSkews.emplace_back(
        delay, owner,
        input ? reflection::VPIRelationKind::InputSkewRel
              : reflection::VPIRelationKind::OutputSkewRel);
}

void DesignDescriptorMaterializer::collectAnchorSources() {
  // IEEE 1800-2023 39.3.1: a named concurrent assertion is a VPI object of
  // its scope. Its name is the label of the statement block that wraps it.
  auto concurrentAssertionKind =
      [](semantic::SVAssertionKind kind) -> std::optional<VPIKind> {
    switch (kind) {
    case semantic::SVAssertionKind::Assert:
      return VPIKind::Assert;
    case semantic::SVAssertionKind::Assume:
      return VPIKind::Assume;
    case semantic::SVAssertionKind::CoverProperty:
    case semantic::SVAssertionKind::CoverSequence:
      return VPIKind::Cover;
    case semantic::SVAssertionKind::Restrict:
      return VPIKind::Restrict;
    case semantic::SVAssertionKind::Expect:
      return std::nullopt;
    }
    return std::nullopt;
  };
  SymbolTableCollection blockSymbols;
  llvm::DenseSet<Operation *> labeledAssertions;
  module.walk([&](Operation *operation) {
    if (isa<semantic::SVConcurrentAssertionStatementOp>(operation))
      if (auto id = sim::get<sim::metadata::VpiAssertionClock>(operation))
        assertionClocks.try_emplace(id, nullptr);
    auto block = dyn_cast<semantic::SVBlockStatementOp>(operation);
    if (!block)
      return;
    if (!isAssertionLabel(block))
      return;
    SmallVector<Operation *> children = getChildren(block);
    // A wrapper without a path has no name to give to the assertion.
    auto symbol = block.getBlockPathAttr() ? block.getBlockSymbolAttr()
                                           : SymbolRefAttr{};
    auto assertion = children.size() == 1
                         ? dyn_cast<semantic::SVConcurrentAssertionStatementOp>(
                               children.front())
                         : semantic::SVConcurrentAssertionStatementOp{};
    if (!symbol || !assertion)
      return;
    if (auto kind = concurrentAssertionKind(assertion.getAssertionKind())) {
      auto decl = blockSymbols.lookupSymbolIn<semantic::SVStatementBlockSymbolOp>(
          module, symbol);
      if (!decl) {
        block.emitOpError("assertion label has no statement block declaration");
        invalid = true;
        return;
      }
      labeledAssertionSources[decl] = {*kind, assertion};
      labeledAssertions.insert(assertion);
    }
  });
  auto sourceAnchorKind = [&](Operation *operation) -> std::optional<VPIKind> {
    if (auto assertion =
            dyn_cast<semantic::SVConcurrentAssertionStatementOp>(operation)) {
      if (labeledAssertions.contains(operation) ||
          isCompileTimeOnlyInstanceMember(operation))
        return std::nullopt;
      return concurrentAssertionKind(assertion.getAssertionKind());
    }
    if (auto assignment = dyn_cast<semantic::SVDefParamSymbolOp>(operation)) {
      if (preserveVPIMethodBindings && assignment.getTargetAttr() &&
          !isCompileTimeOnlyInstanceMember(assignment))
        return VPIKind::DefParam;
      return std::nullopt;
    }
    if (!isa<
            semantic::SVCompilationUnitSymbolOp, semantic::SVPackageSymbolOp,
            semantic::SVClassTypeOp, semantic::SVGenericClassDefSymbolOp,
            semantic::SVSourceClassDefinitionSymbolOp,
            semantic::SVSubroutineSymbolOp, semantic::SVMethodPrototypeSymbolOp,
            semantic::SVSourceClassMethodSymbolOp,
            semantic::SVSourceClassConstraintSymbolOp,
            semantic::SVConstraintBlockSymbolOp, semantic::SVPropertySymbolOp,
            semantic::SVSequenceSymbolOp, semantic::SVLetDeclSymbolOp,
            semantic::SVClockingBlockSymbolOp, semantic::SVClockVarSymbolOp,
            semantic::SVModportSymbolOp, semantic::SVModportPortSymbolOp,
            semantic::SVVariableSymbolOp, semantic::SVFormalArgumentSymbolOp,
            semantic::SVParameterSymbolOp, semantic::SVSpecparamSymbolOp,
            semantic::SVTypeParameterSymbolOp,
            semantic::SVSourceTypeParameterSymbolOp,
            semantic::SVSourceValueParameterSymbolOp,
            semantic::SVInstanceArraySymbolOp,
            semantic::SVGenerateBlockArraySymbolOp,
            semantic::SVPrimitiveInstanceSymbolOp,
            semantic::SVGenerateBlockSymbolOp, semantic::SVInstanceBodySymbolOp,
            semantic::SVStatementBlockSymbolOp>(operation))
      return std::nullopt;
    if (isa<semantic::SVStatementBlockSymbolOp>(operation)) {
      auto found = labeledAssertionSources.find(operation);
      return found == labeledAssertionSources.end()
                 ? std::nullopt
                 : std::optional(found->second.first);
    }
    // Slang materializes interface bodies solely to describe parameterized
    // virtual-interface types.  They have no run-time instance identity and
    // must not become traversable vpiInterface objects.  Their typespecs are
    // retained by emitInterfaceTypespecs and owned by the nearest persistent
    // lexical anchor.
    // The class specializations retained for an interface type need their
    // lexical class definition, just like nonparameterized classes.
    if (isCompileTimeOnlyInstanceMember(operation) &&
        !isa<semantic::SVGenericClassDefSymbolOp>(operation))
      return std::nullopt;
    if (isa<semantic::SVCompilationUnitSymbolOp, semantic::SVPackageSymbolOp>(
            operation))
      return VPIKind::Package;
    if (isa<semantic::SVSpecparamSymbolOp>(operation)) {
      auto *owner = operation->getParentOp();
      if (isa<semantic::SVSpecifyBlockSymbolOp>(owner))
        owner = owner->getParentOp();
      if (!preserveVPIMethodBindings ||
          !isa<semantic::SVInstanceBodySymbolOp>(owner))
        return std::nullopt;
      auto type = operation->getAttrOfType<TypeAttr>("semantic_type");
      if (!type ||
          !isa<semantic::IntegralType, semantic::LogicType,
               semantic::PackedArrayType, semantic::RangedPackedArrayType,
               semantic::EnumType, semantic::RealType, semantic::RealtimeType,
               semantic::ShortRealType, semantic::StringType>(type.getValue()))
        return std::nullopt;
      return VPIKind::SpecParam;
    }
    if (auto method =
            dyn_cast<semantic::SVSourceClassMethodSymbolOp>(operation))
      return method.getSubroutineKind() == semantic::SVSubroutineKind::Task
                 ? VPIKind::Task
                 : VPIKind::Function;
    if (isa<semantic::SVSourceClassConstraintSymbolOp>(operation))
      return VPIKind::Constraint;
    if (isa<semantic::SVSourceTypeParameterSymbolOp,
            semantic::SVSourceValueParameterSymbolOp>(operation)) {
      Operation *owner = operation->getParentOp();
      if (!isa_and_nonnull<semantic::SVGenericClassDefSymbolOp,
                           semantic::SVSourceClassDefinitionSymbolOp>(owner))
        return std::nullopt;
      if (auto package =
              dyn_cast<semantic::SVPackageSymbolOp>(owner->getParentOp());
          package && getDebugName(package) == "std" &&
          (getDebugName(owner) == "mailbox" ||
           getDebugName(owner) == "semaphore" ||
           getDebugName(owner) == "process"))
        return std::nullopt;
      return isa<semantic::SVSourceTypeParameterSymbolOp>(operation)
                 ? VPIKind::TypeParameter
                 : VPIKind::Parameter;
    }
    if (isa<semantic::SVParameterSymbolOp, semantic::SVTypeParameterSymbolOp>(
            operation)) {
      // Package, generate-scope, and class parameters are immutable
      // declarations. Class specializations retain their own resolved
      // type/value; a generic definition must not borrow one specialization's
      // parameter payload.
      Operation *owner = operation->getParentOp();
      while (
          owner &&
          !isa<semantic::SVCompilationUnitSymbolOp, semantic::SVPackageSymbolOp,
               semantic::SVClassTypeOp, semantic::SVGenerateBlockSymbolOp,
               semantic::SVInstanceBodySymbolOp>(owner))
        owner = owner->getParentOp();
      if (!isa_and_nonnull<semantic::SVCompilationUnitSymbolOp,
                           semantic::SVPackageSymbolOp, semantic::SVClassTypeOp,
                           semantic::SVGenerateBlockSymbolOp>(owner))
        return std::nullopt;
      // An implicit genvar localparam is already an ordinary ParameterSymbol
      // of its elaborated generate block (27.4). Preserve that exact scope;
      // an inactive branch must never hoist its declarations into the parent.
      for (Operation *ancestor = owner; ancestor;
           ancestor = ancestor->getParentOp())
        if (isa<semantic::SVGenerateBlockSymbolOp>(ancestor))
          if (auto uninstantiated =
                  ancestor->getAttrOfType<BoolAttr>("is_uninstantiated");
              uninstantiated && uninstantiated.getValue())
            return std::nullopt;
      if (auto classType = dyn_cast<semantic::SVClassTypeOp>(owner);
          classType && (classType.getIsUninstantiated() ||
                        !classes.symbols.count(classType)))
        return std::nullopt;
      if (isa<semantic::SVTypeParameterSymbolOp>(operation))
        return VPIKind::TypeParameter;
      if (auto value = operation->getAttrOfType<StringAttr>("constant_value");
          value && value.getValue() == "$")
        return std::nullopt;
      FailureOr<Type> normalized = queryNormalizedSemanticType(operation);
      if (failed(normalized) || !sim::getPackedScalarType(*normalized))
        return std::nullopt;
      return VPIKind::Parameter;
    }
    // Builtin classes have typespecs but no lexical class definitions
    // (37.32 detail 13). Match the standard package and its declarations,
    // using the same source identity as builtin type normalization.
    if (isa<semantic::SVGenericClassDefSymbolOp, semantic::SVClassTypeOp>(
            operation))
      if (auto package =
              dyn_cast<semantic::SVPackageSymbolOp>(operation->getParentOp());
          package && getDebugName(package) == "std") {
        StringRef name = getDebugName(operation);
        if (name == "semaphore" || name == "mailbox" || name == "process")
          return std::nullopt;
      }
    if (auto generic = dyn_cast<semantic::SVGenericClassDefSymbolOp>(operation))
      return generic.getLexicalDefinitionAttr()
                 ? std::nullopt
                 : std::optional(VPIKind::ClassDefn);
    if (isa<semantic::SVSourceClassDefinitionSymbolOp>(operation))
      return VPIKind::ClassDefn;
    if (auto classType = dyn_cast<semantic::SVClassTypeOp>(operation)) {
      // A generic declaration has one lexical class definition. Its
      // elaborated class types are specializations of that definition, not
      // additional source declarations (IEEE 1800-2023 37.32).
      if (isa<semantic::SVGenericClassDefSymbolOp>(classType->getParentOp()) ||
          classType.getLexicalDefinitionAttr() ||
          classType.getIsUninstantiated())
        return std::nullopt;
      return VPIKind::ClassDefn;
    }
    if (isa<semantic::SVConstraintBlockSymbolOp>(operation)) {
      // Only declarations directly owned by this class belong to its
      // constraint inventory. Inherited constraints are reached through
      // extends, and inline randomize constraints have no declaration here.
      auto owner = dyn_cast<semantic::SVClassTypeOp>(operation->getParentOp());
      if (!owner || owner.getIsUninstantiated() ||
          !classes.symbols.count(owner))
        return std::nullopt;
      return VPIKind::Constraint;
    }
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(operation)) {
      if (subroutine.getIsBuiltin().value_or(false) ||
          (preserveVPIMethodBindings &&
           subroutine.getIsInterfaceExtern().value_or(false)))
        return std::nullopt;
      return subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task
                 ? VPIKind::Task
                 : VPIKind::Function;
    }
    if (auto prototype =
            dyn_cast<semantic::SVMethodPrototypeSymbolOp>(operation))
      return preserveVPIMethodBindings &&
                     prototype.getIsInterfaceExtern().value_or(false) &&
                     isa<semantic::SVInstanceBodySymbolOp>(
                         prototype->getParentOp())
                 ? std::optional(VPIKind::InterfaceTfDecl)
                 : std::nullopt;
    if (isa<semantic::SVPropertySymbolOp>(operation))
      return VPIKind::PropertyDecl;
    if (isa<semantic::SVSequenceSymbolOp>(operation))
      return VPIKind::SequenceDecl;
    if (isa<semantic::SVLetDeclSymbolOp>(operation)) {
      if (!preserveVPIMethodBindings ||
          !isa<semantic::SVCompilationUnitSymbolOp, semantic::SVPackageSymbolOp,
               semantic::SVInstanceBodySymbolOp,
               semantic::SVGenerateBlockSymbolOp,
               semantic::SVSubroutineSymbolOp,
               semantic::SVClockingBlockSymbolOp>(operation->getParentOp()))
        return std::nullopt;
      return VPIKind::LetDecl;
    }
    if (isa<semantic::SVClockingBlockSymbolOp>(operation))
      return VPIKind::ClockingBlock;
    if (isa<semantic::SVClockVarSymbolOp>(operation))
      return preserveVPIMethodBindings ? std::optional(VPIKind::ClockingIODecl)
                                       : std::nullopt;
    if (isa<semantic::SVModportPortSymbolOp>(operation))
      return preserveVPIMethodBindings ? std::optional(VPIKind::IODecl)
                                       : std::nullopt;
    if (isa<semantic::SVModportSymbolOp>(operation))
      return VPIKind::Modport;
    if (isa<semantic::SVVariableSymbolOp, semantic::SVFormalArgumentSymbolOp>(
            operation)) {
      if (namedEventArrayRanges.count(operation))
        return VPIKind::NamedEventArray;
      return scalarNamedEvents.contains(operation)
                 ? std::optional(VPIKind::NamedEvent)
                 : std::nullopt;
    }
    if (auto array = dyn_cast<semantic::SVInstanceArraySymbolOp>(operation)) {
      if (!fixedArrayRanges.count(array))
        return std::nullopt;
      return fixedArrayKinds.lookup(array);
    }
    if (auto array =
            dyn_cast<semantic::SVGenerateBlockArraySymbolOp>(operation))
      return sparseArrayIndices.count(array)
                 ? std::optional(VPIKind::GenScopeArray)
                 : std::nullopt;
    if (auto primitive =
            dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(operation))
      return primitiveKind(primitive);
    if (auto generate =
            dyn_cast<semantic::SVGenerateBlockSymbolOp>(operation)) {
      if (auto uninstantiated =
              generate->getAttrOfType<BoolAttr>("is_uninstantiated");
          uninstantiated && uninstantiated.getValue())
        return std::nullopt;
      return VPIKind::GenScope;
    }
    if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(operation)) {
      if (auto kind = body->getAttrOfType<IntegerAttr>("vpi_scope_kind"))
        return static_cast<VPIKind>(kind.getValue().getZExtValue());
      if (body->hasAttr("virtual_interface_identity"))
        return VPIKind::Interface;
      if (auto instance = dyn_cast_or_null<semantic::SVInstanceSymbolOp>(
              body->getParentOp()))
        if (auto reference = instance.getReferencedSymbolAttr()) {
          auto found = definitionKinds.find(reference.getLeafReference());
          if (found != definitionKinds.end()) {
            switch (found->second) {
            case semantic::SVDefinitionKind::Module:
              return VPIKind::Module;
            case semantic::SVDefinitionKind::Interface:
              return VPIKind::Interface;
            case semantic::SVDefinitionKind::Program:
              return VPIKind::Program;
            }
          }
        }
      return VPIKind::Module;
    }
    return std::nullopt;
  };

  module.walk<WalkOrder::PreOrder>([&](Operation *operation) {
    if (isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            operation))
      if (auto id = operation->getAttrOfType<IntegerAttr>("node_id"))
        if (auto found = assertionClocks.find(id);
            found != assertionClocks.end())
          found->second = operation;
    if (preserveVPIMethodBindings) {
      if (auto imports =
              operation->getAttrOfType<ArrayAttr>("vpi_scope_imports"))
        importSources.emplace_back(operation, imports);
    }
    std::optional<VPIKind> kind = sourceAnchorKind(operation);
    if (!kind)
      return;
    anchorSources.push_back(operation);
    anchorKinds[operation] = *kind;
  });
}

LogicalResult DesignDescriptorMaterializer::prepareAnchorTables() {
  // Parameter payloads read only the frozen semantic inventory and construct
  // immutable attributes. Keep this work off the serial declaration path:
  // workers own separate result slots and never mutate IR or symbol tables.
  // The source-ordered loop below still assigns every VPI ordinal and symbol.
  parameterPayloads = SmallVector<ParameterPayload>(anchorSources.size());
  for (auto [index, source] : llvm::enumerate(anchorSources))
    if (isa<semantic::SVParameterSymbolOp, semantic::SVTypeParameterSymbolOp,
            semantic::SVSpecparamSymbolOp>(source))
      parameterIndices.push_back(index);
  if (failed(failableParallelForEach(
          module.getContext(), parameterIndices, [&](size_t index) {
            Operation *source = anchorSources[index];
            auto semanticType =
                source->getAttrOfType<TypeAttr>("semantic_type");
            if (!semanticType) {
              emitError(getSemanticLocation(source))
                  << "VPI parameter is missing semantic type metadata";
              return failure();
            }
            FailureOr<sim::VPITypeSemanticsAttr> converted =
                makeVPITypeSemantics(semanticType.getValue(),
                                     getSemanticLocation(source), {}, source);
            if (failed(converted))
              return failure();
            sim::FrozenConstantAttr value;
            if (isa<semantic::SVParameterSymbolOp,
                    semantic::SVSpecparamSymbolOp>(source)) {
              FailureOr<sim::FrozenConstantAttr> frozen =
                  freezeSemanticConstant(source);
              if (failed(frozen))
                return failure();
              value = *frozen;
            }
            parameterPayloads[index] = {*converted, value};
            return success();
          })))
    return failure();

  for (auto [inventoryId, source] : llvm::enumerate(anchorSources)) {
    std::string symbolName =
        "__talos_vpi_anchor_" + std::to_string(inventoryId);
    anchorSymbols[source] =
        FlatSymbolRefAttr::get(builder.getContext(), symbolName);
    anchorInventoryIds[source] = inventoryId;
  }
  return success();
}

void DesignDescriptorMaterializer::nameClassSymbols() {
  for (semantic::SVClassTypeOp classType : classes.sources) {
    StringAttr runtimeSymbol = classes.symbols.lookup(classType);
    classTypespecSymbols[classType] = FlatSymbolRefAttr::get(
        builder.getContext(),
        (runtimeSymbol.getValue() + "_vpi_typespec").str());
    Operation *definition = classType;
    if (auto reference = classType.getLexicalDefinitionAttr())
      definition = lexicalClassSymbols.lookupSymbolIn(module, reference);
    else if (isa<semantic::SVGenericClassDefSymbolOp>(classType->getParentOp()))
      definition = classType->getParentOp();
    classDefinitionSymbols[classType] = anchorSymbols.lookup(definition);
  }
}

void DesignDescriptorMaterializer::emitAnchorDeclarations() {
  for (auto [inventoryId, source] : llvm::enumerate(anchorSources)) {
    Operation *parent = source->getParentOp();
    while (parent && !anchorSymbols.count(parent) &&
           !classTypespecSymbols.count(parent))
      parent = parent->getParentOp();
    FlatSymbolRefAttr parentSymbol = anchorSymbols.lookup(parent);
    if (!parentSymbol)
      parentSymbol = classTypespecSymbols.lookup(parent);
    uint64_t ordinal = nextAnchorOrdinal[parent]++;
    uint64_t scopeId = scopes.lookup(source);

    sim::VPIObjectBackingAttr backing;
    if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(source);
        body && !isCompileTimeOnlyInstanceMember(body)) {
      backing = sim::VPIObjectBackingAttr::get(
          builder.getContext(), sim::VPIObjectBackingKind::Scope,
          builder.getI64IntegerAttr(scopeId), FlatSymbolRefAttr{});
      // Authored and legacy semantic IR may omit the frontend's explicit
      // vpi_scope_kind attribute. Once the definition has been resolved for
      // the source anchor, freeze that exact kind on the physical scope too so
      // backing verification does not have to infer identity from defaults.
      if (scopeId < scopes.declarations.size()) {
        sim::SimScopeDeclOp scope = scopes.declarations[scopeId];
        if (!scope.getVpiKindAttr())
          scope->setAttr("vpi_kind",
                         builder.getI32IntegerAttr(static_cast<uint32_t>(
                             anchorKinds.lookup(source))));
      }
    } else if (auto classType = dyn_cast<semantic::SVClassTypeOp>(source)) {
      auto classSymbol = classes.symbols.find(classType);
      if (classSymbol != classes.symbols.end())
        backing = sim::VPIObjectBackingAttr::get(
            builder.getContext(), sim::VPIObjectBackingKind::Class,
            IntegerAttr{}, FlatSymbolRefAttr::get(classSymbol->second));
    }

    StringRef hierarchy = getHierarchyName(source);
    VPIKind sourceKind = anchorKinds.lookup(source);
    bool aggregateArray = sourceKind == VPIKind::ModuleArray ||
                          sourceKind == VPIKind::InterfaceArray ||
                          sourceKind == VPIKind::ProgramArray ||
                          sourceKind == VPIKind::GateArray ||
                          sourceKind == VPIKind::SwitchArray ||
                          sourceKind == VPIKind::UdpArray ||
                          sourceKind == VPIKind::NamedEventArray ||
                          sourceKind == VPIKind::GenScopeArray;
    Operation *arrayRoot = nullptr;
    SmallVector<int64_t> memberIndices;
    if (!aggregateArray) {
      for (Operation *cursor = source; cursor; cursor = cursor->getParentOp()) {
        if (cursor != source && anchorSymbols.count(cursor))
          break;
        auto root = relationArrayMemberRoots.find(cursor);
        if (root == relationArrayMemberRoots.end())
          continue;
        arrayRoot = root->second;
        memberIndices = relationArrayMemberIndices.lookup(cursor);
        break;
      }
    }
    if (!memberIndices.empty())
      if (arrayRoot) {
        std::string indexedHierarchy = getHierarchyName(arrayRoot).str();
        for (int64_t index : memberIndices)
          indexedHierarchy += "[" + std::to_string(index) + "]";
        hierarchy = builder.getStringAttr(indexedHierarchy).getValue();
      }
    StringRef debugName = getDebugName(source);
    const bool unnamedPrimitive =
        isa<semantic::SVPrimitiveInstanceSymbolOp>(source) &&
        debugName.empty() && memberIndices.empty();
    // IEEE 1800-2023 28.3 allows a primitive without an instance name.
    // Slang's path for such a primitive is the enclosing scope's path.
    const bool unnamedAssertion =
        isa<semantic::SVConcurrentAssertionStatementOp>(source);
    const bool unnamedClocking =
        sourceKind == VPIKind::ClockingBlock && debugName.empty();
    // IO views carry a local source name (LRM 66727–66732). Interface
    // task/function declarations expose only access and implementation
    // relations (LRM 66408–66421).
    bool interfacePrototype = sourceKind == VPIKind::InterfaceTfDecl;
    if (interfacePrototype)
      debugName = {};
    const bool localDeclaration = sourceKind == VPIKind::ClockingIODecl ||
                                  sourceKind == VPIKind::IODecl ||
                                  interfacePrototype ||
                                  sourceKind == VPIKind::DefParam;
    if (unnamedPrimitive || unnamedAssertion || unnamedClocking ||
        localDeclaration)
      hierarchy = {};
    else if (hierarchy.empty() && parent)
      hierarchy = getHierarchyName(parent);
    if (hierarchy.empty() && !unnamedPrimitive && !unnamedAssertion &&
        !unnamedClocking && !localDeclaration) {
      emitError(getSemanticLocation(source))
          << "VPI source object is missing a hierarchy name";
      invalid = true;
      continue;
    }
    DenseI64ArrayAttr indexRanges;
    DenseI64ArrayAttr sparseIndices;
    if (auto found = fixedArrayRanges.find(source);
        found != fixedArrayRanges.end())
      indexRanges = builder.getDenseI64ArrayAttr(found->second);
    if (auto found = namedEventArrayRanges.find(source);
        found != namedEventArrayRanges.end())
      indexRanges = builder.getDenseI64ArrayAttr(found->second);
    if (auto found = sparseArrayIndices.find(source);
        found != sparseArrayIndices.end())
      sparseIndices = builder.getDenseI64ArrayAttr(found->second);
    IntegerAttr primitiveInputCount;
    sim::VPITypeSemanticsAttr anchorVPIType;
    sim::FrozenConstantAttr immutableValue;
    UnitAttr hasExplicitParameterRange;
    if (isa<semantic::SVPrimitiveInstanceSymbolOp>(source)) {
      SmallVector<Operation *> terminals = getChildren(source);
      auto primitive = cast<semantic::SVPrimitiveInstanceSymbolOp>(source);
      uint64_t count = 0;
      for (auto [index, terminal] : llvm::enumerate(terminals))
        count += primitiveTerminalDirection(primitive, index, terminal) == 1;
      primitiveInputCount = builder.getI64IntegerAttr(count);
    }
    if (isa<semantic::SVParameterSymbolOp, semantic::SVTypeParameterSymbolOp,
            semantic::SVSpecparamSymbolOp>(source)) {
      anchorVPIType = parameterPayloads[inventoryId].type;
      immutableValue = parameterPayloads[inventoryId].value;
      if (auto parameter = dyn_cast<semantic::SVParameterSymbolOp>(source))
        if (parameter.getHasExplicitRangeAttr())
          hasExplicitParameterRange = builder.getUnitAttr();
    }
    auto modportPort = dyn_cast<semantic::SVModportPortSymbolOp>(source);
    sim::SimVPIObjectAnchorOp anchor = sim::SimVPIObjectAnchorOp::create(
        builder, getSemanticLocation(source),
        anchorSymbols.lookup(source).getValue(), inventoryId,
        static_cast<uint32_t>(anchorKinds.lookup(source)), scopeId,
        parentSymbol, ordinal, builder.getStringAttr(hierarchy),
        builder.getStringAttr(debugName),
        isa<semantic::SVCompilationUnitSymbolOp>(source) ? builder.getUnitAttr()
                                                         : UnitAttr{},
        backing, indexRanges, DenseI64ArrayAttr{}, sparseIndices,
        memberIndices.empty() ? DenseI64ArrayAttr{}
                              : builder.getDenseI64ArrayAttr(memberIndices),
        primitiveInputCount, anchorVPIType, immutableValue,
        hasExplicitParameterRange,
        preserveVPIMethodBindings ? classes.methodSymbols.lookup(source)
                                  : FlatSymbolRefAttr{},
        UnitAttr{}, StringAttr{}, UnitAttr{});
    if (auto primitive =
            dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(source);
        primitive && !primitive->hasAttr("udp_metadata")) {
      auto name = primitive->getAttrOfType<StringAttr>("primitive_name");
      const auto *subtype = name ? reflection::findVPIBuiltinPrimitive(
                                       std::string_view(name.getValue()))
                                 : nullptr;
      if (!subtype || subtype->objectKind != anchor.getVpiKind()) {
        primitive.emitOpError("has no exact built-in VPI primitive definition");
        invalid = true;
        continue;
      }
      auto &definition = builtinPrimitiveDefinitions[name.getValue()];
      if (!definition) {
        std::string symbol =
            (Twine("__talos_vpi_primitive_definition_") + Twine(subtype->value))
                .str();
        auto declared = sim::SimVPIDefinitionDeclOp::create(
            builder, getSemanticLocation(source), symbol, subtype->objectKind,
            name.getValue(), LocationAttr{},
            builder.getI32IntegerAttr(subtype->value), IntegerAttr{},
            IntegerAttr{});
        definition = FlatSymbolRefAttr::get(declared);
      }
      sim::SimVPIDefinitionBindingOp::create(
          builder, getSemanticLocation(source), FlatSymbolRefAttr::get(anchor),
          definition);
    }
    if (isa<semantic::SVSourceTypeParameterSymbolOp>(source))
      anchor.setUnresolvedTypeParameterAttr(builder.getUnitAttr());
    if (isa<semantic::SVSourceValueParameterSymbolOp>(source))
      anchor.setUnresolvedValueParameterAttr(builder.getUnitAttr());
    if (isa<semantic::SVSourceTypeParameterSymbolOp,
            semantic::SVSourceValueParameterSymbolOp,
            semantic::SVTypeParameterSymbolOp, semantic::SVParameterSymbolOp>(
            source))
      addParameterView(source, anchor);
    anchorDeclarations[source] = anchor;
    if (auto assignment = dyn_cast<semantic::SVDefParamSymbolOp>(source))
      defparams.emplace_back(assignment, anchor);
    if (modportPort) {
      // The modport view owns its own IO name and direction (LRM 66400–66404,
      // 66727–66732 and 66745–66753).
      auto direction =
          modportPort->getAttrOfType<semantic::SVArgumentDirectionAttr>(
              "direction");
      if (!direction) {
        modportPort.emitOpError("has no source direction for VPI reflection");
        invalid = true;
        continue;
      }
      auto ioDirection = sim::VPIIODirection::Undefined;
      switch (direction.getValue()) {
      case semantic::SVArgumentDirection::In:
        ioDirection = sim::VPIIODirection::Input;
        break;
      case semantic::SVArgumentDirection::Out:
        ioDirection = sim::VPIIODirection::Output;
        break;
      case semantic::SVArgumentDirection::InOut:
        ioDirection = sim::VPIIODirection::InOut;
        break;
      case semantic::SVArgumentDirection::Ref:
        ioDirection = sim::VPIIODirection::Ref;
        break;
      }
      sim::set<sim::metadata::VpiIODirection>(
          anchor, sim::VPIIODirectionAttr::get(builder.getContext(), ioDirection));
      sim::SimVPIRelationDeclOp::create(
          builder, anchor.getLoc(),
          sim::VPIObjectRefAttr::get(builder.getContext(),
                                     FlatSymbolRefAttr::get(anchor)),
          uint32_t(VPIKind::Modport), sim::VPIRelationMode::Handle, 0,
          sim::VPIObjectRefAttr::get(
              builder.getContext(), anchorSymbols.lookup(parent)));
      if (Operation *expression = getSingleRegionRoot(modportPort.getBody()))
        modportExpressions.emplace_back(expression, anchor);
    }
    if (preserveVPIMethodBindings)
      if (auto clock = sim::get<sim::metadata::VpiDefaultClocking>(source))
        defaultClocks.push_back({anchor, clock});
    if (anchorVPIType)
      if (auto identity =
              source->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName))
        sim::set<sim::metadata::VpiSourceTypeIdentity>(anchor, identity);
    if (isa<semantic::SVPackageSymbolOp, semantic::SVCompilationUnitSymbolOp>(
            source))
      if (auto definitionLoc =
              getSemanticLocation(source)->findInstanceOf<FileLineColLoc>())
        anchor->setAttr("definition_loc", definitionLoc);
    sim::set<sim::metadata::VpiAnchor>(source, anchorSymbols.lookup(source));
    auto assertion =
        dyn_cast<semantic::SVConcurrentAssertionStatementOp>(source);
    if (isa<semantic::SVStatementBlockSymbolOp>(source))
      if (auto found = labeledAssertionSources.find(source);
          found != labeledAssertionSources.end())
        assertion = found->second.second;
    if (sim::VPIPropertySetAttr properties =
            identityProperties(source, sourceKind, assertion))
      anchor->setAttr("vpi_properties", properties);
    // Keep the exact assertion behind a label. The same anchor owns the
    // clock expression and action statements.
    if (auto property = dyn_cast<semantic::SVPropertySymbolOp>(source))
      assertions.propertyDeclarations.emplace_back(property, anchor);
    if (auto sequence = dyn_cast<semantic::SVSequenceSymbolOp>(source))
      assertions.sequenceDeclarations.emplace_back(sequence, anchor);
    if (auto let = dyn_cast<semantic::SVLetDeclSymbolOp>(source))
      assertions.letDeclarations.emplace_back(let, anchor);
    if (auto block = dyn_cast<semantic::SVClockingBlockSymbolOp>(source);
        preserveVPIMethodBindings && block) {
      if (block.getIsGlobal() &&
          isa<semantic::SVInstanceBodySymbolOp>(block->getParentOp()))
        if (auto owner = anchorDeclarations.lookup(block->getParentOp()))
          globalClocks.push_back({owner, anchor});
      SmallVector<Operation *, 2> delays;
      for (Operation *child : getChildren(source)) {
        if (isa<semantic::SVSignalEventControlOp,
                semantic::SVEventListControlOp>(child))
          clockingEvents.push_back({child, anchor});
        else if (isClockingDelay(child))
          delays.push_back(child);
      }
      if (!block.getIsGlobal()) {
        auto sides =
            block->getAttrOfType<IntegerAttr>("clocking_default_delay_sides");
        uint64_t mask = sides ? sides.getValue().getLimitedValue() : 0;
        if (mask > 3 ||
            delays.size() != ((mask & 1) != 0) + ((mask & 2) != 0)) {
          block.emitOpError(
              "default skew delay inventory does not match its directions");
          invalid = true;
        } else {
          // IEEE 1800-2023 14.3. An omitted skew uses #1step for input or
          // #0 for output. A written edge alone replaces the numeric skew.
          std::array<Operation *, 2> defaults{
              mask & 1                                        ? delays.front()
              : block->hasAttr("clocking_default_input_edge") ? nullptr
                                                              : source,
              mask & 2                                         ? delays.back()
              : block->hasAttr("clocking_default_output_edge") ? nullptr
                                                               : source};
          defaultClockingSkews.try_emplace(source, defaults);
          retainClockingSkew(defaults[0], anchor, true);
          retainClockingSkew(defaults[1], anchor, false);
        }
      }
    }
    if (auto io = dyn_cast<semantic::SVClockVarSymbolOp>(source);
        preserveVPIMethodBindings && io) {
      auto children = getChildren(source);
      // The bound signal expression precedes the authored skew controls.
      if (!children.empty() && !isClockingDelay(children.front())) {
        clockingExpressions.push_back({children.front(), anchor});
        children.erase(children.begin());
      }
      if (children.size() != unsigned(io.getHasInputDelay()) +
                                 unsigned(io.getHasOutputDelay()) ||
          !llvm::all_of(children, isClockingDelay)) {
        io.emitOpError(
            "clocking IO delay inventory does not match its directions");
        invalid = true;
        continue;
      }
      auto defaults = defaultClockingSkews.lookup(source->getParentOp());
      auto delay = [&](bool input) -> Operation * {
        bool hasDelay = input ? io.getHasInputDelay() : io.getHasOutputDelay();
        auto edge = input ? io.getInputEdge() : io.getOutputEdge();
        if (!hasDelay)
          return edge == semantic::EdgeKind::Change ? defaults[input ? 0 : 1]
                                                    : nullptr;
        return input ? children.front() : children.back();
      };
      if (io.getDirection() != semantic::SVArgumentDirection::Out)
        retainClockingSkew(delay(true), anchor, true);
      if (io.getDirection() != semantic::SVArgumentDirection::In)
        retainClockingSkew(delay(false), anchor, false);
    }
    if (assertion) {
      auto id = sim::get<sim::metadata::VpiAssertionClock>(assertion);
      if (assertion.getHasPassAction() || assertion.getHasFailAction())
        if (auto procedure =
                assertion
                    ->getParentOfType<semantic::SVProceduralBlockSymbolOp>())
          assertions.actionsByUnit[procedure].push_back(
              assertions.entries.size());
      assertions.entries.push_back(
          {assertion, anchor, id ? assertionClocks.lookup(id) : nullptr});
    }
  }
}

} // namespace talos::simlowering
