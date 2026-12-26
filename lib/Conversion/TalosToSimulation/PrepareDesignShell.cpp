//===- PrepareDesignShell.cpp - The design shell and its declarations -----===//
//
// Creates the simulation design and the declarations that every later phase
// refers to: covergroups, classes, scopes, port aliases, interconnect types,
// storage descriptors, the runtime SDF calls, random constraint templates,
// randc cycle state, the default-sample snapshots of static variables read by
// sampled-value calls, and deferred-assertion epochs.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareDeclarations.h"
#include "PrepareRandomFunctions.h"
#include "PrepareRandomTemplates.h"
#include "PrepareTopology.h"
#include "PrepareValidation.h"
#include "talos/Dialect/SAIF/SAIFOps.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"

#include <functional>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

void DesignPreparation::buildDesignShell() {
  OpBuilder moduleBuilder(module.getBodyRegion());
  moduleBuilder.setInsertionPointToEnd(module.getBody());
  design = sim::SimDesignOp::create(
      moduleBuilder, module.getLoc(), "design",
      moduleBuilder.getI64IntegerAttr(designPrecisionFs),
      schedule::ComputeGraphAttr{});
  design.getBody().push_back(new Block());
  builder.setInsertionPointToStart(&design.getBody().front());

  // Design images name reflected objects by their authored spelling. The
  // frontend records it on each declaration whose compiler path has private
  // components (ClassPath.h).
  {
    DenseMap<StringAttr, StringAttr> recorded;
    SmallVector<NamedAttribute> displayPaths;
    semanticRoot->walk([&](SymbolOpInterface symbol) {
      auto display =
          symbol->getAttrOfType<StringAttr>("display_hierarchical_name");
      if (!display)
        return;
      auto path = symbol->getAttrOfType<StringAttr>("hierarchical_name");
      if (!path) {
        symbol->emitError("authored hierarchical name without a compiler path");
        invalid = true;
        return;
      }
      auto [entry, inserted] = recorded.try_emplace(path, display);
      if (inserted)
        displayPaths.emplace_back(path, display);
      else if (entry->second != display) {
        symbol->emitError("compiler path '")
            << path.getValue() << "' has two authored spellings";
        invalid = true;
      }
    });
    if (invalid) {
      design.erase();
      signalPassFailure();
      return;
    }
    sim::addDisplayPaths(design, displayPaths);
  }

  if (failed(materializeCovergroupDeclarations(semanticRoot, builder))) {
    abort();
    return;
  }

  FailureOr<PreparedClassDeclarations> materializedClasses =
      materializeClassDeclarations(module, design, semanticRoot, builder,
                                   semanticSymbols);
  if (failed(materializedClasses)) {
    abort();
    return;
  }
  classes = std::move(*materializedClasses);

  // Coverpoint expressions are evaluated from their semantic declarations at
  // each manual sample site rather than cloned into a prepared code unit.
  // Freeze instance-property descriptors on those declarations now, while
  // the semantic symbol table and flattened class layout are both available.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk([&](Operation *nested) {
      SymbolRefAttr reference;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        reference = named.getReferencedSymbol();
      else if (auto member =
                   dyn_cast<semantic::SVMemberAccessExpressionOp>(nested))
        reference = member.getReferencedSymbol();
      if (!reference)
        return;
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property)) {
        sim::set<sim::metadata::ClassField>(nested, field);
        if (Type storageType =
                classes.covergroupFieldStorageTypes.lookup(property))
          cov::set<cov::FieldStorageType>(nested, TypeAttr::get(storageType));
      }
    });
  });

  FailureOr<PreparedScopeDeclarations> materializedScopes =
      materializeScopeDeclarations(semanticRoot, sourceUnits, designPrecisionFs,
                                   builder, semanticSymbols);
  if (failed(materializedScopes)) {
    abort();
    return;
  }
  scopes = std::move(*materializedScopes);

  FailureOr<PreparedPortAliases> analyzedPortAliases = analyzePortAliases(
      semanticRoot, semanticSymbols,
      optimizeInputNets && !cov::get<cov::Metrics>(module) &&
          !saif::has<saif::Output>(module),
      // The port has a variable of its own for VPI, which
      // vpi_put_value can write (IEEE 1800-2023 37.14, 37.17).
      !preserveVPIMethodBindings);
  if (failed(analyzedPortAliases)) {
    abort();
    return;
  }
  portAliases = std::move(*analyzedPortAliases);
  auto &portConnections = portAliases.connections;

  // IEEE 1800-2017 6.6.8: an untyped interconnect acquires its executable
  // data/net type exclusively from the net ports it connects, and distinct
  // elements of an unpacked interconnect array may acquire distinct types.
  // Solve those structural type constraints before descriptor allocation.
  // Scalar interconnects become ordinary typed nets; fixed heterogeneous
  // aggregates become one typed descriptor per leaf and never exist as a
  // typeless runtime object.
  {
    struct InterconnectLeaf {
      semantic::SVNetSymbolOp owner;
      SmallVector<int64_t> indices;
      std::string path;
      Type candidate;
      sim::VPITypeSemanticsAttr candidateVPIType;
      SymbolRefAttr candidateNettype;
      IntegerAttr candidateTypeIdentity;
      std::optional<Location> candidateLocation;
    };
    SmallVector<InterconnectLeaf> leaves;
    llvm::StringMap<SmallVector<unsigned>> leavesByRoot;
    llvm::StringMap<semantic::SVNetSymbolOp> interconnects;
    llvm::StringMap<semantic::SVNetSymbolOp> netsByPath;

    auto containsUntyped = [&](Type type) {
      while (true) {
        if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
          type = array.getElementType();
        else if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type))
          type = array.getElementType();
        else
          break;
      }
      return isa<semantic::UntypedType>(type);
    };
    auto leafPath = [](StringRef root, ArrayRef<int64_t> indices) {
      std::string result = root.str();
      for (int64_t index : indices)
        result += (Twine("[") + Twine(index) + "]").str();
      return result;
    };
    std::function<LogicalResult(semantic::SVNetSymbolOp, Type,
                                SmallVector<int64_t> &)>
        enumerateLeaves;
    enumerateLeaves = [&](semantic::SVNetSymbolOp net, Type type,
                          SmallVector<int64_t> &indices) -> LogicalResult {
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
        int64_t index = array.getLeft();
        while (true) {
          indices.push_back(index);
          if (failed(enumerateLeaves(net, array.getElementType(), indices)))
            return failure();
          indices.pop_back();
          if (index == array.getRight())
            break;
          if (array.getLeft() < array.getRight()) {
            if (index == std::numeric_limits<int64_t>::max())
              return failure();
            ++index;
          } else {
            if (index == std::numeric_limits<int64_t>::min())
              return failure();
            --index;
          }
        }
        return success();
      }
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
        int64_t index = array.getLeft();
        while (true) {
          indices.push_back(index);
          if (failed(enumerateLeaves(net, array.getElementType(), indices)))
            return failure();
          indices.pop_back();
          if (index == array.getRight())
            break;
          if (array.getLeft() < array.getRight()) {
            if (index == std::numeric_limits<int64_t>::max())
              return failure();
            ++index;
          } else {
            if (index == std::numeric_limits<int64_t>::min())
              return failure();
            --index;
          }
        }
        return success();
      }
      if (!isa<semantic::UntypedType>(type))
        return failure();
      StringRef root = getHierarchyName(net);
      unsigned id = leaves.size();
      InterconnectLeaf leaf;
      leaf.owner = net;
      leaf.indices = indices;
      leaf.path = leafPath(root, indices);
      leaves.push_back(std::move(leaf));
      leavesByRoot[root].push_back(id);
      return success();
    };

    semanticRoot->walk([&](semantic::SVNetSymbolOp net) {
      netsByPath[getHierarchyName(net)] = net;
      std::optional<Type> semanticType = net.getSemanticType();
      if (net.getNetKind() == semantic::SVNetKind::Interconnect &&
          semanticType && containsUntyped(*semanticType)) {
        StringRef path = getHierarchyName(net);
        interconnects[path] = net;
        SmallVector<int64_t> indices;
        if (failed(enumerateLeaves(net, *semanticType, indices))) {
          emitError(getSemanticLocation(net))
              << "interconnect has a non-fixed or malformed typeless shape";
          invalid = true;
        }
      }
    });

    SmallVector<unsigned> parents;
    parents.reserve(leaves.size());
    for (unsigned id = 0; id != leaves.size(); ++id)
      parents.push_back(id);
    std::function<unsigned(unsigned)> find = [&](unsigned id) -> unsigned {
      if (parents[id] == id)
        return id;
      return parents[id] = find(parents[id]);
    };
    auto join = [&](unsigned lhs, unsigned rhs) {
      lhs = find(lhs);
      rhs = find(rhs);
      if (lhs != rhs)
        parents[std::max(lhs, rhs)] = std::min(lhs, rhs);
    };
    auto parseKnownIndex =
        [&](Operation *expression) -> std::optional<int64_t> {
      std::optional<StringRef> spelling =
          getElaboratedConstantSpelling(expression);
      if (!spelling)
        return std::nullopt;
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(*spelling, 64, getSemanticLocation(expression));
      if (failed(parsed) || !parsed->unknown.isZero() ||
          !parsed->value.isSignedIntN(64))
        return std::nullopt;
      return parsed->value.getSExtValue();
    };
    struct InterconnectReference {
      std::string root;
      SmallVector<int64_t> indices;
    };
    std::function<std::optional<InterconnectReference>(Operation *)>
        getInterconnectReference;
    getInterconnectReference =
        [&](Operation *expression) -> std::optional<InterconnectReference> {
      if (!expression)
        return std::nullopt;
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                       expression))
        path = hierarchical.getReferencedPath();
      if (!path.empty() && leavesByRoot.contains(path))
        return InterconnectReference{path.str(), {}};
      SmallVector<Operation *> children = getChildren(expression);
      if (isa<semantic::SVConversionExpressionOp>(expression) &&
          children.size() == 1)
        return getInterconnectReference(children.front());
      if (!isa<semantic::SVElementSelectExpressionOp>(expression) ||
          children.size() != 2)
        return std::nullopt;
      std::optional<InterconnectReference> base =
          getInterconnectReference(children.front());
      std::optional<int64_t> index = parseKnownIndex(children[1]);
      if (!base || !index)
        return std::nullopt;
      base->indices.push_back(*index);
      return base;
    };
    auto referencedLeaves = [&](Operation *expression) {
      SmallVector<unsigned> result;
      std::optional<InterconnectReference> reference =
          getInterconnectReference(expression);
      if (!reference)
        return result;
      auto found = leavesByRoot.find(reference->root);
      if (found == leavesByRoot.end())
        return result;
      for (unsigned id : found->second)
        if (leaves[id].indices.size() >= reference->indices.size() &&
            llvm::equal(reference->indices,
                        ArrayRef(leaves[id].indices)
                            .take_front(reference->indices.size())))
          result.push_back(id);
      return result;
    };
    std::function<void(Type, size_t, SmallVectorImpl<Type> &)>
        flattenFormalType;
    flattenFormalType = [&](Type type, size_t dimensions,
                            SmallVectorImpl<Type> &result) {
      if (dimensions == 0) {
        result.push_back(type);
        return;
      }
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
        uint64_t count =
            array.getLeft() >= array.getRight()
                ? uint64_t(array.getLeft()) - uint64_t(array.getRight()) + 1
                : uint64_t(array.getRight()) - uint64_t(array.getLeft()) + 1;
        for (uint64_t index = 0; index != count; ++index)
          flattenFormalType(array.getElementType(), dimensions - 1, result);
        return;
      }
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
        uint64_t count =
            array.getLeft() >= array.getRight()
                ? uint64_t(array.getLeft()) - uint64_t(array.getRight()) + 1
                : uint64_t(array.getRight()) - uint64_t(array.getLeft()) + 1;
        for (uint64_t index = 0; index != count; ++index)
          flattenFormalType(array.getElementType(), dimensions - 1, result);
        return;
      }
    };
    auto assignCandidate = [&](unsigned id, Type candidate,
                               sim::VPITypeSemanticsAttr candidateVPIType,
                               SymbolRefAttr candidateNettype,
                               IntegerAttr candidateTypeIdentity,
                               Location location) {
      if (containsUntyped(candidate))
        return;
      if (!leaves[id].candidate) {
        leaves[id].candidate = candidate;
        leaves[id].candidateVPIType = candidateVPIType;
        leaves[id].candidateNettype = candidateNettype;
        leaves[id].candidateTypeIdentity = candidateTypeIdentity;
        leaves[id].candidateLocation = location;
        return;
      }
      FailureOr<Type> previous = normalizeSemanticType(
          leaves[id].candidate, *leaves[id].candidateLocation, module);
      FailureOr<Type> next = normalizeSemanticType(candidate, location, module);
      if (failed(previous) || failed(next) || *previous != *next) {
        emitError(location) << "interconnect leaf '" << leaves[id].path
                            << "' has incompatible connected net-port types";
        invalid = true;
        return;
      }
      auto conflict = [&](Attribute previous, Attribute next,
                          StringRef description) {
        if (previous && next && previous != next) {
          emitError(location) << "interconnect leaf '" << leaves[id].path
                              << "' has incompatible connected " << description;
          invalid = true;
          return true;
        }
        return false;
      };
      if (conflict(leaves[id].candidateVPIType, candidateVPIType,
                   "VPI types") ||
          conflict(leaves[id].candidateNettype, candidateNettype,
                   "nettype declarations") ||
          conflict(leaves[id].candidateTypeIdentity, candidateTypeIdentity,
                   "source type identities"))
        return;
      if (!leaves[id].candidateVPIType)
        leaves[id].candidateVPIType = candidateVPIType;
      if (!leaves[id].candidateNettype)
        leaves[id].candidateNettype = candidateNettype;
      if (!leaves[id].candidateTypeIdentity)
        leaves[id].candidateTypeIdentity = candidateTypeIdentity;
    };

    for (semantic::SVPortConnectionOp connection : portConnections) {
      Operation *actual = getPortActualLValue(connection);
      SmallVector<unsigned> actualLeaves = referencedLeaves(actual);
      StringRef internalPath =
          connection.getInternalPath().value_or(StringRef{});
      SmallVector<unsigned> internalLeaves;
      if (Operation *internal = getSingleRegionRoot(connection.getInternal()))
        internalLeaves = referencedLeaves(internal);
      else if (auto found = leavesByRoot.find(internalPath);
               found != leavesByRoot.end())
        internalLeaves = found->second;

      if (!actualLeaves.empty() && !internalLeaves.empty()) {
        if (actualLeaves.size() != internalLeaves.size()) {
          emitError(getSemanticLocation(connection))
              << "interconnect port association has incompatible fixed "
                 "leaf counts";
          invalid = true;
        } else {
          for (auto [actualLeaf, internalLeaf] :
               llvm::zip(actualLeaves, internalLeaves))
            join(actualLeaf, internalLeaf);
        }
      }

      if (!actualLeaves.empty()) {
        std::optional<InterconnectReference> actualReference =
            getInterconnectReference(actual);
        size_t dimensionsToPeel = 0;
        if (actualReference && !actualLeaves.empty() &&
            actualReference->indices.size() <=
                leaves[actualLeaves.front()].indices.size())
          dimensionsToPeel = leaves[actualLeaves.front()].indices.size() -
                             actualReference->indices.size();
        SmallVector<Type> formalLeaves;
        flattenFormalType(connection.getFormalType(), dimensionsToPeel,
                          formalLeaves);
        if (!llvm::any_of(formalLeaves, containsUntyped)) {
          FailureOr<sim::VPITypeSemanticsAttr> formalVPIType =
              makeVPITypeSemantics(connection.getFormalType(),
                                   getSemanticLocation(connection),
                                   connection->getAttrOfType<ArrayAttr>(
                                       vpiTypedefLayersAttrName),
                                   connection);
          if (failed(formalVPIType)) {
            invalid = true;
            continue;
          }
          sim::VPITypeSemanticsAttr leafVPIType = *formalVPIType;
          Type leafType = connection.getFormalType();
          bool malformedFormal = false;
          for (size_t dimension = 0; dimension != dimensionsToPeel;
               ++dimension) {
            if (!isa<semantic::RangedUnpackedArrayType,
                     semantic::RangedPackedArrayType>(leafType)) {
              malformedFormal = true;
              break;
            }
            if (leafVPIType.getChildren().size() != 1) {
              emitError(getSemanticLocation(connection))
                  << "interconnect formal has malformed VPI array semantics";
              invalid = true;
              malformedFormal = true;
              break;
            }
            leafVPIType =
                cast<sim::VPITypeSemanticsAttr>(leafVPIType.getChildren()[0]);
            if (auto array =
                    dyn_cast<semantic::RangedUnpackedArrayType>(leafType))
              leafType = array.getElementType();
            else
              leafType = cast<semantic::RangedPackedArrayType>(leafType)
                             .getElementType();
          }
          if (malformedFormal)
            continue;
          SymbolRefAttr formalNettype;
          IntegerAttr formalTypeIdentity;
          if (auto internalPath = connection.getInternalPath()) {
            auto found = netsByPath.find(*internalPath);
            if (found != netsByPath.end()) {
              formalNettype = found->second.getNettypeSymbolAttr();
              formalTypeIdentity = found->second->getAttrOfType<IntegerAttr>(
                  vpiSourceTypeIdentityAttrName);
            }
          }
          if (formalLeaves.size() != actualLeaves.size()) {
            emitError(getSemanticLocation(connection))
                << "interconnect port association has incompatible typed "
                   "leaf counts";
            invalid = true;
          } else {
            for (auto [actualLeaf, type] :
                 llvm::zip(actualLeaves, formalLeaves))
              assignCandidate(actualLeaf, type, leafVPIType, formalNettype,
                              formalTypeIdentity,
                              getSemanticLocation(connection));
          }
        }
      }
    }

    // Move every candidate to its connected-component root and reject
    // conflicting types before publishing the result back to individual
    // leaves.
    for (unsigned id = 0; id != leaves.size(); ++id) {
      unsigned root = find(id);
      if (id == root || !leaves[id].candidate)
        continue;
      assignCandidate(root, leaves[id].candidate, leaves[id].candidateVPIType,
                      leaves[id].candidateNettype,
                      leaves[id].candidateTypeIdentity,
                      *leaves[id].candidateLocation);
    }
    for (unsigned id = 0; id != leaves.size(); ++id) {
      unsigned root = find(id);
      if (!leaves[root].candidate) {
        emitError(getSemanticLocation(leaves[id].owner))
            << "interconnect leaf '" << leaves[id].path
            << "' has no typed net-port connection";
        invalid = true;
        continue;
      }
      leaves[id].candidate = leaves[root].candidate;
      leaves[id].candidateVPIType = leaves[root].candidateVPIType;
      leaves[id].candidateNettype = leaves[root].candidateNettype;
      leaves[id].candidateTypeIdentity = leaves[root].candidateTypeIdentity;
      leaves[id].candidateLocation = leaves[root].candidateLocation;
    }
    // Publishing below assumes every leaf acquired a type.
    if (invalid)
      return abort();

    // Scalar interconnects use the ordinary descriptor path. Aggregate
    // interconnects retain their typeless declaration shape and carry a
    // compact, declaration-ordered leaf inventory for topology lowering.
    for (auto &entry : interconnects) {
      semantic::SVNetSymbolOp net = entry.second;
      auto foundLeaves = leavesByRoot.find(entry.getKey());
      if (foundLeaves == leavesByRoot.end())
        continue;
      ArrayRef<unsigned> ids = foundLeaves->second;
      if (ids.size() == 1 && leaves[ids.front()].indices.empty()) {
        net->setAttr("semantic_type",
                     TypeAttr::get(leaves[ids.front()].candidate));
        sim::set<sim::metadata::InterconnectVpiType>(
            net, leaves[ids.front()].candidateVPIType);
        if (leaves[ids.front()].candidateNettype)
          sim::set<sim::metadata::InterconnectNettype>(
              net, leaves[ids.front()].candidateNettype);
        if (leaves[ids.front()].candidateTypeIdentity)
          net->setAttr(vpiSourceTypeIdentityAttrName,
                       leaves[ids.front()].candidateTypeIdentity);
        continue;
      }
      SmallVector<Attribute> definitions;
      definitions.reserve(ids.size());
      for (unsigned id : ids)
        definitions.push_back(sim::InterconnectLeafAttr::get(
            context, builder.getStringAttr(leaves[id].path),
            builder.getDenseI64ArrayAttr(leaves[id].indices),
            leaves[id].candidate, leaves[id].candidateVPIType,
            leaves[id].candidateNettype, leaves[id].candidateTypeIdentity));
      sim::set<sim::metadata::InterconnectLeaves>(
          net, builder.getArrayAttr(definitions));
    }

    // Freeze a direct descriptor identity and executable type on every fully
    // selected leaf expression. Unit capture and lowering can then bypass the
    // deliberately typeless aggregate root.
    semanticRoot->walk([&](semantic::SVElementSelectExpressionOp select) {
      SmallVector<unsigned> ids = referencedLeaves(select);
      if (ids.size() != 1 ||
          leaves[ids.front()].indices.size() !=
              getInterconnectReference(select)->indices.size())
        return;
      InterconnectLeaf &leaf = leaves[ids.front()];
      sim::set<sim::metadata::InterconnectLeafPath>(
          select, builder.getStringAttr(leaf.path));
      select->setAttr("semantic_type", TypeAttr::get(leaf.candidate));
    });
    for (semantic::SVPortConnectionOp connection : portConnections) {
      Operation *actual = getPortActualLValue(connection);
      SmallVector<unsigned> ids = referencedLeaves(actual);
      if (ids.size() != 1)
        continue;
      Type type = leaves[ids.front()].candidate;
      connection.getActual().walk([&](semantic::SVAssignmentExpressionOp op) {
        auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
        if (semanticType && isa<semantic::UntypedType>(semanticType.getValue()))
          op->setAttr("semantic_type", TypeAttr::get(type));
      });
    }
  }
  if (invalid)
    return abort();

  FailureOr<llvm::StringMap<DescriptorInfo>> preparedDescriptors =
      materializeDesignDescriptors(
          module, design, semanticRoot, portAliases, scopes, classes,
          designPrecisionFs, preserveVPIMethodBindings, preserveVPIBoxBindings,
          scopedDeclarations, assertions, primitiveTerminals, builder);
  if (failed(preparedDescriptors))
    return abort();
  descriptors = std::move(*preparedDescriptors);

  if (failed(materializeRandomConstraintTemplates(
          design, classes, semanticSymbols, descriptors)))
    return abort();

  // A static randc property shares one cycle across every object. Its source
  // value already has class-wide storage; materialize compiler-owned cycle
  // words and the managed domain beside it instead of per-instance fields.
  // These descriptors participate in the ordinary capture ABI, so native and
  // bytecode execution retain exactly the same persistent cycle state.
  for (const auto &entry : descriptors)
    if (entry.second.kind == DescriptorInfo::Kind::Storage) {
      if (entry.second.id == UINT64_MAX) {
        emitError(module.getLoc())
            << "static randc state exceeds the storage descriptor space";
        return abort();
      }
      nextStorageId = std::max(nextStorageId, entry.second.id + 1);
    }
  // Nonconstant declaration initializers must execute exactly once. Retain
  // their result only for variables reached by sampled-value expressions;
  // unrelated static state acquires no extra storage or initialization work.
  semanticRoot.walk([&](semantic::SVCallExpressionOp call) {
    if (call.getSdfRuntimeAttr())
      runtimeSDFCalls.push_back(call);
    StringRef name = call.getCalleeName();
    if (name != "$past" && name != "$rose" && name != "$fell" &&
        name != "$stable" && name != "$changed" &&
        !isGlobalPastSampledFunction(name))
      return;
    call.walk([&](semantic::SVNamedValueExpressionOp named) {
      auto symbol =
          semanticSymbols.find(named.getReferencedSymbol().getLeafReference());
      if (symbol == semanticSymbols.end() ||
          sampleDefaultSnapshots.count(symbol->second))
        return;
      Operation *source = symbol->second;
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(source);
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(source);
      if ((!variable ||
           variable.getLifetime() != semantic::SVVariableLifetime::Static) &&
          (!property ||
           property.getLifetime() != semantic::SVVariableLifetime::Static))
        return;
      auto initializer = getChildren(source);
      auto found = descriptors.find(getHierarchyName(source));
      if (found == descriptors.end() ||
          found->second.kind != DescriptorInfo::Kind::Storage)
        return;
      if (initializer.empty() ||
          (sim::getPackedWidth(found->second.type) && initializer.size() == 1 &&
           getConstantSpelling(initializer.front())))
        return;
      DescriptorInfo snapshot = found->second;
      if (nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(source))
            << "sample default storage exceeds descriptor space";
        invalid = true;
        return;
      }
      std::string path = (getHierarchyName(source) + ".$sample_default").str();
      if (descriptors.count(path)) {
        emitError(getSemanticLocation(source))
            << "sample default storage conflicts with design object";
        invalid = true;
        return;
      }
      snapshot.id = nextStorageId++;
      snapshot.vpiType = {};
      descriptors[path] = snapshot;
      sampleDefaultSnapshots[source] = snapshot.id;
      sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(source), snapshot.id, snapshot.scopeId,
          snapshot.type, sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_sample_default"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    });
  });
  if (invalid)
    return abort();
  // IEEE 1800-2023 16.4.1-16.4.2: pending deferred assertion reports belong
  // to the executing process, and its flush points discard them. A generated
  // schedule resumes a process without the runtime seeing it, so a procedure
  // with a deferred assertion advances a private epoch at each flush point;
  // a report matures only while the epoch it captured is current.
  // Unique, unique0 and priority violation reports follow the same queue and
  // flush points (12.4.2.1).
  // IEEE 1800-2023 4.4.2.9: $strobe and $monitor (21.2.2, 21.2.3) evaluate
  // their arguments in the Postponed region, which may not schedule an event
  // in an earlier region such as the Observed region where a pending
  // violation report matures. A subroutine they call reports its violations
  // when it detects them, also when another process calls it, since both
  // share its code.
  llvm::SmallPtrSet<Operation *, 8> postponedSubroutines;
  SmallVector<Operation *> postponedWork;
  auto addPostponedCallees = [&](Operation *root) {
    root->walk([&](semantic::SVCallExpressionOp call) {
      auto reference = call.getReferencedSymbol();
      auto symbol = reference
                        ? semanticSymbols.find(reference->getLeafReference())
                        : semanticSymbols.end();
      if (symbol != semanticSymbols.end() &&
          isa<semantic::SVSubroutineSymbolOp,
              semantic::SVSourceClassMethodSymbolOp>(symbol->second) &&
          postponedSubroutines.insert(symbol->second).second)
        postponedWork.push_back(symbol->second);
    });
  };
  semanticRoot.walk([&](semantic::SVCallExpressionOp call) {
    StringRef name = call.getCalleeName();
    if (call.getIsSystemCall() &&
        (name.starts_with("$strobe") || name.starts_with("$fstrobe") ||
         name.starts_with("$monitor") || name.starts_with("$fmonitor")))
      for (Operation *argument : getChildren(call))
        addPostponedCallees(argument);
  });
  while (!postponedWork.empty())
    addPostponedCallees(postponedWork.pop_back_val());

  bool defersReports = false;
  llvm::DenseMap<Operation *, uint64_t> deferredEpochs;
  semanticRoot.walk([&](Operation *statement) {
    if (invalid)
      return;
    auto immediate =
        dyn_cast<semantic::SVImmediateAssertionStatementOp>(statement);
    semantic::SVUniquePriorityCheck check =
        semantic::SVUniquePriorityCheck::None;
    if (auto conditional =
            dyn_cast<semantic::SVConditionalStatementOp>(statement))
      check = conditional.getCheckKind();
    else if (auto caseStatement =
                 dyn_cast<semantic::SVCaseStatementOp>(statement))
      check = caseStatement.getCheckKind();
    else if (auto pattern =
                 dyn_cast<semantic::SVPatternCaseStatementOp>(statement))
      check = pattern.getCheckKind();
    if (!(immediate && immediate.getIsDeferred()) &&
        check == semantic::SVUniquePriorityCheck::None)
      return;
    if (check != semantic::SVUniquePriorityCheck::None)
      for (Operation *owner = statement->getParentOp(); owner;
           owner = owner->getParentOp())
        if (postponedSubroutines.contains(owner)) {
          sim::set<sim::metadata::ImmediateViolationReport>(
              statement, builder.getUnitAttr());
          return;
        }
    defersReports = true;
    auto procedure =
        statement->getParentOfType<semantic::SVProceduralBlockSymbolOp>();
    auto node = procedure ? procedure->getAttrOfType<IntegerAttr>("node_id")
                          : IntegerAttr{};
    if (!node)
      return;
    auto [entry, inserted] = deferredEpochs.try_emplace(procedure, 0);
    if (inserted) {
      std::string path = (getHierarchyName(procedure) + ".$deferred_epoch_" +
                          Twine(node.getValue().getZExtValue()))
                             .str();
      if (descriptors.count(path) || nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(procedure))
            << "deferred assertion epoch has no unique storage";
        invalid = true;
        return;
      }
      Type type = builder.getI32Type();
      DescriptorInfo epoch{DescriptorInfo::Kind::Storage, nextStorageId++,
                           getScopeId(procedure), type,
                           sim::NetResolutionKind::Wire};
      epoch.rootType = type;
      descriptors[path] = epoch;
      entry->second = epoch.id;
      sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(procedure), epoch.id, epoch.scopeId,
          type, sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_deferred_epoch"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    }
    sim::set<sim::metadata::DeferredEpochStorage>(
        statement, builder.getI64IntegerAttr(entry->second));
  });
  if (invalid)
    return abort();
  if (defersReports)
    semanticRoot.walk([&](semantic::SVWaitStatementOp wait) {
      sim::set<sim::metadata::FlushesDeferredReports>(wait,
                                                      builder.getUnitAttr());
    });
  Type i64 = builder.getI64Type();
  // IEEE 1800-2023 16.14.6.4: a disable of a procedural concurrent assertion
  // clears its pending instances, and one of the outermost scope of a procedure
  // clears all of them. Any process may execute it, also after the procedure
  // has ended, so the disable advances an epoch in design storage; an instance
  // matures only while the epoch that it was queued with is current.
  llvm::StringMap<uint64_t> assertionEpochs;
  llvm::StringSet<> disabledPaths;
  semanticRoot.walk([&](semantic::SVDisableStatementOp disable) {
    if (auto path = disable.getTargetPathAttr())
      disabledPaths.insert(path.getValue());
  });
  if (!disabledPaths.empty())
    semanticRoot.walk(
        [&](semantic::SVConcurrentAssertionStatementOp assertion) {
          if (invalid || !assertion.getIsProcedural().value_or(false) ||
              assertion.getAssertionKind() == semantic::SVAssertionKind::Expect)
            return;
          for (Operation *parent = assertion->getParentOp(); parent;
               parent = parent->getParentOp()) {
            auto block = dyn_cast<semantic::SVBlockStatementOp>(parent);
            auto path = block ? block.getBlockPathAttr() : StringAttr{};
            if (!path || !disabledPaths.contains(path.getValue()))
              continue;
            Operation *owner = block->getParentOp();
            while (isa_and_nonnull<semantic::SVTimedStatementOp>(owner))
              owner = owner->getParentOp();
            bool label =
                assertion->getParentOp() == block && isAssertionLabel(block);
            if (!label &&
                !isa_and_nonnull<semantic::SVProceduralBlockSymbolOp>(owner))
              continue;
            // A disable in the block itself advances the queue of its
            // procedure.
            if (!label &&
                !sim::has<sim::metadata::ExternalControlTarget>(block))
              continue;
            auto [entry, inserted] =
                assertionEpochs.try_emplace(path.getValue(), 0);
            if (inserted) {
              std::string name = (path.getValue() + ".$assertion_epoch").str();
              if (descriptors.count(name) || nextStorageId == UINT64_MAX) {
                emitError(getSemanticLocation(block))
                    << "disabled assertion epoch has no unique storage";
                invalid = true;
                return;
              }
              DescriptorInfo epoch{DescriptorInfo::Kind::Storage,
                                   nextStorageId++, getScopeId(block), i64,
                                   sim::NetResolutionKind::Wire};
              epoch.rootType = i64;
              descriptors[name] = epoch;
              entry->second = epoch.id;
              sim::SimStorageDeclOp::create(
                  builder, getSemanticLocation(block), epoch.id, epoch.scopeId,
                  i64, sim::Lifetime::Design, builder.getStringAttr(name),
                  builder.getStringAttr("__talos_assertion_epoch"),
                  schedule::ComputeObservabilityKindAttr{},
                  sim::VPITypeSemanticsAttr{});
            }
            sim::set<sim::metadata::AssertionEpochStorage>(
                block, builder.getI64IntegerAttr(entry->second));
          }
        });
  if (invalid)
    return abort();
  if (!assertionEpochs.empty())
    semanticRoot.walk([&](semantic::SVDisableStatementOp disable) {
      auto path = disable.getTargetPathAttr();
      auto epoch =
          path ? assertionEpochs.find(path.getValue()) : assertionEpochs.end();
      if (epoch != assertionEpochs.end())
        sim::set<sim::metadata::AssertionEpochStorage>(
            disable, builder.getI64IntegerAttr(epoch->second));
    });
  // IEEE 1800-2023 10.6.2: the release of a variable that a continuous
  // assignment drives evaluates the assignment again. That shows only if its
  // value may change without an event, as that of a call may, such as $time.
  // The release then advances an epoch for which the assignment waits.
  auto addEpoch = [&](Operation *op, uint64_t epoch) {
    SmallVector<int64_t> epochs;
    if (auto earlier = sim::get<sim::metadata::ReleaseEpochStorage>(op))
      llvm::append_range(epochs, earlier.asArrayRef());
    if (!llvm::is_contained(epochs, static_cast<int64_t>(epoch)))
      epochs.push_back(epoch);
    sim::set<sim::metadata::ReleaseEpochStorage>(
        op, builder.getDenseI64ArrayAttr(epochs));
  };
  auto forEachVariable = [&](Operation *target,
                             llvm::function_ref<void(StringRef)> visit) {
    target->walk([&](Operation *value) {
      std::optional<StringRef> path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(value))
        path = named.getReferencedPath();
      else if (auto named =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(value))
        path = named.getReferencedPath();
      if (path)
        visit(*path);
    });
  };
  llvm::StringMap<SmallVector<Operation *>> releases;
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp release) {
    if (release.getIsRelease())
      forEachVariable(release, [&](StringRef path) {
        auto variable = descriptors.find(path);
        if (variable != descriptors.end() &&
            variable->second.kind == DescriptorInfo::Kind::Storage)
          releases[path].push_back(release);
      });
  });
  llvm::StringMap<uint64_t> releaseEpochs;
  if (!releases.empty())
    semanticRoot.walk([&](semantic::SVContinuousAssignSymbolOp driver) {
      driver.walk([&](semantic::SVAssignmentExpressionOp assignment) {
        SmallVector<Operation *> sides = getChildren(assignment);
        if (invalid || assignment->getParentOp() != driver ||
            sides.size() != 2 ||
            !sides[1]
                 ->walk([](semantic::SVCallExpressionOp) {
                   return WalkResult::interrupt();
                 })
                 .wasInterrupted())
          return;
        forEachVariable(sides[0], [&](StringRef path) {
          auto released = releases.find(path);
          if (invalid || released == releases.end())
            return;
          auto [entry, inserted] = releaseEpochs.try_emplace(path, 0);
          if (inserted) {
            std::string name = (path + ".$release_epoch").str();
            if (descriptors.count(name) || nextStorageId == UINT64_MAX) {
              emitError(getSemanticLocation(driver))
                  << "released variable has no unique epoch storage";
              invalid = true;
              return;
            }
            DescriptorInfo epoch{DescriptorInfo::Kind::Storage, nextStorageId++,
                                 getScopeId(driver), i64,
                                 sim::NetResolutionKind::Wire};
            epoch.rootType = i64;
            descriptors[name] = epoch;
            entry->second = epoch.id;
            sim::SimStorageDeclOp::create(
                builder, getSemanticLocation(driver), epoch.id, epoch.scopeId,
                i64, sim::Lifetime::Design, builder.getStringAttr(name),
                builder.getStringAttr("__talos_release_epoch"),
                schedule::ComputeObservabilityKindAttr{},
                sim::VPITypeSemanticsAttr{});
            for (Operation *release : released->second)
              addEpoch(release, epoch.id);
          }
          addEpoch(assignment, entry->second);
        });
      });
    });
  if (invalid)
    return abort();
  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *member : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
      if (!property ||
          property.getLifetime() != semantic::SVVariableLifetime::Static ||
          property.getRandMode() != semantic::SVRandMode::RandC)
        continue;
      StringRef propertyPath = getHierarchyName(property);
      auto source = descriptors.find(propertyPath);
      if (source == descriptors.end() ||
          source->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(property))
            << "static randc property has no class-wide storage descriptor";
        return abort();
      }
      if (nextStorageId > UINT64_MAX - 3) {
        emitError(getSemanticLocation(property))
            << "static randc state exceeds the storage descriptor space";
        return abort();
      }
      std::string keyPath = (propertyPath + ".$randc_key").str();
      std::string positionPath = (propertyPath + ".$randc_position").str();
      std::string domainPath = (propertyPath + ".$randc_domain").str();
      if (descriptors.count(keyPath) || descriptors.count(positionPath) ||
          descriptors.count(domainPath)) {
        emitError(getSemanticLocation(property))
            << "static randc state conflicts with an existing design object";
        return abort();
      }
      uint64_t scopeId = source->second.scopeId;
      Type valueType = source->second.type;
      auto addState = [&](StringRef path, StringRef debugName, Type type) {
        uint64_t id = nextStorageId++;
        DescriptorInfo descriptor{DescriptorInfo::Kind::Storage, id, scopeId,
                                  type, sim::NetResolutionKind::Wire};
        descriptor.rootType = type;
        descriptors[path] = descriptor;
        sim::SimStorageDeclOp::create(builder, getSemanticLocation(property),
                                      id, scopeId, type, sim::Lifetime::Design,
                                      builder.getStringAttr(path),
                                      builder.getStringAttr(debugName),
                                      schedule::ComputeObservabilityKindAttr{},
                                      sim::VPITypeSemanticsAttr{});
      };
      Type wordState = getRandomCyclicStateType(valueType, i64);
      addState(keyPath, "__talos_static_randc_key", wordState);
      addState(positionPath, "__talos_static_randc_position", wordState);
      addState(
          domainPath, "__talos_static_randc_domain",
          getRandomCyclicStateType(valueType, sim::StringType::get(context)));
      staticRandCStatePaths[property] = {
          std::move(keyPath), std::move(positionPath), std::move(domainPath)};
    }

  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *child : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(child);
      if (!property ||
          property.getLifetime() != semantic::SVVariableLifetime::Static)
        continue;
      auto members = sim::get<sim::metadata::RandomStructMembers>(property);
      if (!members)
        continue;
      auto source = descriptors.find(getHierarchyName(property));
      if (source == descriptors.end() ||
          source->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(property))
            << "static random structure has no class-wide storage descriptor";
        return abort();
      }
      uint64_t scopeId = source->second.scopeId;
      SmallVector<Attribute> updated;
      for (auto [index, member] :
           llvm::enumerate(members.getAsRange<sim::RandomStructMemberAttr>())) {
        sim::RandomCycleStateAttr cycle = member.getCycle();
        if (member.getIsRandC()) {
          Type valueType = member.getType();
          if (nextStorageId > UINT64_MAX - 3) {
            emitError(getSemanticLocation(property))
                << "static structure member cyclic state exceeds the storage "
                   "descriptor space";
            return abort();
          }
          auto addState = [&, &index = index](StringRef suffix,
                                              Type type) -> StringAttr {
            std::string path = (llvm::Twine(getHierarchyName(property)) +
                                ".$rand_member_" + llvm::Twine(index) + suffix)
                                   .str();
            uint64_t id = nextStorageId++;
            descriptors[path] = {DescriptorInfo::Kind::Storage, id, scopeId,
                                 type, sim::NetResolutionKind::Wire};
            descriptors[path].rootType = type;
            sim::SimStorageDeclOp::create(
                builder, getSemanticLocation(property), id, scopeId, type,
                sim::Lifetime::Design, builder.getStringAttr(path),
                builder.getStringAttr("__talos_static_member_randc_state"),
                schedule::ComputeObservabilityKindAttr{},
                sim::VPITypeSemanticsAttr{});
            return builder.getStringAttr(path);
          };
          Type wordState = getRandomCyclicStateType(valueType, i64);
          StringAttr key = addState("_key", wordState);
          StringAttr position = addState("_position", wordState);
          StringAttr domain = addState(
              "_domain", getRandomCyclicStateType(
                             valueType, sim::StringType::get(context)));
          cycle =
              sim::RandomCycleStateAttr::get(context, key, position, domain);
        }
        updated.push_back(sim::RandomStructMemberAttr::get(
            context, member.getPath(), member.getSemanticType(),
            member.getType(), member.getIsRandC(), member.getModeIndex(), cycle,
            member.getElementModeField(), member.getElementModeStorage()));
      }
      sim::set<sim::metadata::RandomStructMembers>(
          property, builder.getArrayAttr(updated));
    }
}

} // namespace talos::simlowering
