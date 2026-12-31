//===- PrepareReleases.cpp - What the release of a variable evaluates -----===//
//
// The release of a variable reestablishes the assignment that drives it and
// evaluates that assignment again (IEEE 1800-2023 10.6.2). A second evaluation
// shows only if it may give another value than the last one. For each
// assignment of which that is so, this declares the storage through which a
// release makes its process run.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareTopology.h"

#include "talos/Analysis/SourcePurityAnalysis.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

static SymbolRefAttr getReferencedVariable(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  return {};
}

static std::optional<StringRef> getVariablePath(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedPath();
  return std::nullopt;
}

} // namespace

void DesignPreparation::prepareReleases() {
  Type i64 = builder.getI64Type();
  auto declareStorage = [&](std::string path, StringRef label,
                            Operation *source) -> uint64_t {
    while (descriptors.count(path))
      path += '$';
    DescriptorInfo storage{DescriptorInfo::Kind::Storage, nextStorageId++,
                           getScopeId(source), i64,
                           sim::NetResolutionKind::Wire};
    storage.rootType = i64;
    descriptors[path] = storage;
    auto declaration = sim::SimStorageDeclOp::create(
        builder, getSemanticLocation(source), storage.id, storage.scopeId, i64,
        sim::Lifetime::Design, builder.getStringAttr(path),
        builder.getStringAttr(label), schedule::ComputeObservabilityKindAttr{},
        sim::VPITypeSemanticsAttr{});
    sim::mark<sim::metadata::InternalState>(declaration);
    return storage.id;
  };
  auto addEpoch = [&](Operation *op, uint64_t epoch) {
    SmallVector<int64_t> epochs;
    if (auto earlier = sim::get<sim::metadata::ReleaseEpochStorage>(op))
      llvm::append_range(epochs, earlier.asArrayRef());
    if (!llvm::is_contained(epochs, static_cast<int64_t>(epoch)))
      epochs.push_back(epoch);
    sim::set<sim::metadata::ReleaseEpochStorage>(
        op, builder.getDenseI64ArrayAttr(epochs));
  };

  struct ReleasedVariable {
    // The operand of each release that names the variable.
    SmallVector<Operation *> releases;
    // The epochs that a release advances.
    SmallVector<uint64_t> epochs;
    // Holds the epoch of the procedural assign that is active, or 0.
    std::optional<uint64_t> owner;
    // The offset and width of each part that is evaluated without a delay.
    SmallVector<int64_t> reevaluatedBits;
  };
  llvm::StringMap<ReleasedVariable> released;
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp release) {
    if (release.getIsRelease())
      release.walk([&](Operation *value) {
        std::optional<StringRef> path = getVariablePath(value);
        if (!path)
          return;
        auto variable = descriptors.find(*path);
        if (variable != descriptors.end() &&
            variable->second.kind == DescriptorInfo::Kind::Storage)
          released[*path].releases.push_back(value);
      });
  });
  if (released.empty() && !enableVPITimingWrites)
    return;
  auto findReleased = [&](StringRef path) -> ReleasedVariable * {
    // vpi_put_value may release any variable (IEEE 1800-2023 38.34).
    if (enableVPITimingWrites)
      if (auto storage = descriptors.find(path);
          storage != descriptors.end() &&
          storage->second.kind == DescriptorInfo::Kind::Storage)
        released.try_emplace(path);
    auto found = released.find(path);
    return found == released.end() ? nullptr : &found->second;
  };

  // `bits` is empty for a part whose place is not known here.
  using BitWindow = std::optional<std::pair<uint64_t, uint64_t>>;
  auto addDriver = [&](StringRef path, Operation *driver, bool delayed,
                       BitWindow bits) {
    ReleasedVariable *variable = findReleased(path);
    if (!variable)
      return;
    if (variable->epochs.empty())
      variable->epochs.push_back(declareStorage(
          (path + ".$release_epoch").str(), "__talos_release_epoch", driver));
    addEpoch(driver, variable->epochs.front());
    if (!delayed && bits)
      variable->reevaluatedBits.append({static_cast<int64_t>(bits->first),
                                        static_cast<int64_t>(bits->second)});
  };
  auto getWholeVariable = [&](StringRef path) -> BitWindow {
    auto variable = descriptors.find(path);
    if (variable == descriptors.end())
      return std::nullopt;
    auto width = sim::getElementStorageSpan(variable->second.type);
    return width ? BitWindow({0, *width}) : std::nullopt;
  };
  // Visits each variable that the assignment target `target` names.
  auto addTargets = [&](Operation *target, Operation *driver, bool delayed) {
    target->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      if (!path)
        return;
      BitWindow bits = getWholeVariable(*path);
      for (Operation *selected = value; selected != target;) {
        Operation *select = selected->getParentOp();
        if (!isa<semantic::SVMemberAccessExpressionOp,
                 semantic::SVElementSelectExpressionOp,
                 semantic::SVRangeSelectExpressionOp>(select))
          break;
        // An index is read, not driven.
        if (getChildren(select).front() != selected)
          return;
        BitWindow window = getStaticSelectWindow(select);
        bits = bits && window
                   ? BitWindow({bits->first + window->first, window->second})
                   : std::nullopt;
        selected = select;
      }
      addDriver(*path, driver, delayed, bits);
    });
  };

  // A process that evaluates a continuous assignment or a port connection
  // waits only for the operands of its expression, that of a procedural assign
  // also for what the called functions read.
  analysis::SourcePurityAnalysis purity([&](SymbolRefAttr ref) -> Operation * {
    return ref ? semanticSymbols.lookup(ref.getLeafReference().getValue())
               : nullptr;
  });
  auto allowExternalRead = [&](bool waitsForCallees) {
    return [&, waitsForCallees](Operation *reference, Operation *declaration,
                                bool inCallee) {
      // A call may write the variables of another subroutine. The place of an
      // object that a handle selects, and the contents of a container, are not
      // known here.
      if ((inCallee && !waitsForCallees) ||
          declaration->getParentOfType<semantic::SVSubroutineSymbolOp>())
        return false;
      std::optional<StringRef> path = getVariablePath(reference);
      StringRef resolvedPath = path ? *path : getHierarchyName(declaration);
      if (resolvedPath.empty())
        return false;
      auto found = descriptors.find(resolvedPath);
      if (found == descriptors.end() ||
          (found->second.kind != DescriptorInfo::Kind::Storage &&
           found->second.kind != DescriptorInfo::Kind::Net) ||
          !sim::getSampledValueWidth(found->second.type).has_value())
        return false;
      SmallVector<sim::ManagedHandleSlot> managedSlots;
      if (!sim::getManagedHandleSlots(found->second.type, managedSlots))
        return false;
      return llvm::all_of(managedSlots, [](const sim::ManagedHandleSlot &slot) {
        return slot.kindMask ==
               static_cast<uint32_t>(sim::ManagedHandleKind::String);
      });
    };
  };
  auto continuousRead = allowExternalRead(/*waitsForCallees=*/false);
  auto proceduralRead = allowExternalRead(/*waitsForCallees=*/true);
  auto mayDiffer = [&](Operation *expression, bool waitsForCallees) {
    const bool calls = expression
                           ->walk([](semantic::SVCallExpressionOp) {
                             return WalkResult::interrupt();
                           })
                           .wasInterrupted();
    if (!calls)
      return false;
    return !purity.isPureExpression(
        expression,
        waitsForCallees
            ? analysis::SourcePurityAnalysis::ExternalReadPredicate(
                  proceduralRead)
            : analysis::SourcePurityAnalysis::ExternalReadPredicate(
                  continuousRead));
  };

  semanticRoot.walk([&](semantic::SVContinuousAssignSymbolOp driver) {
    auto delays = driver->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
    const bool delayed =
        getRuntimePropagationDelay(driver) ||
        (delays && llvm::any_of(delays.asArrayRef(),
                                [](int64_t delay) { return delay != 0; }));
    driver.walk([&](semantic::SVAssignmentExpressionOp assignment) {
      SmallVector<Operation *> sides = getChildren(assignment);
      if (assignment->getParentOp() == driver && sides.size() == 2 &&
          mayDiffer(sides[1], /*waitsForCallees=*/false))
        addTargets(sides[0], assignment, delayed);
    });
  });
  for (semantic::SVPortConnectionOp connection : portAliases.connections) {
    const bool input =
        connection.getDirection() == semantic::SVArgumentDirection::In;
    if (!input &&
        connection.getDirection() != semantic::SVArgumentDirection::Out)
      continue;
    Region &source = input ? connection.getActual() : connection.getInternal();
    Region &target = input ? connection.getInternal() : connection.getActual();
    if (source.empty() ||
        llvm::none_of(source.front(), [&](Operation &expression) {
          return mayDiffer(&expression, /*waitsForCallees=*/false);
        }))
      continue;
    if (!target.empty() && !target.front().empty()) {
      for (Operation &expression : target.front())
        addTargets(&expression, connection, /*delayed=*/false);
    } else if (auto path = connection.getInternalPath(); path && input) {
      addDriver(*path, connection, /*delayed=*/false, getWholeVariable(*path));
    }
  }

  // Of the procedural assigns of a variable, only the active one may run again
  // (10.6.1). Each has its own epoch, and the variable's owner storage tells
  // which one a release advances.
  struct AssignedVariable {
    // Each place where a procedural assign or a deassign names the variable.
    SmallVector<Operation *> names;
    bool evaluatedAgain = false;
  };
  llvm::MapVector<StringRef, AssignedVariable> assigned;
  semanticRoot.walk([&](semantic::SVProceduralAssignStatementOp assign) {
    SmallVector<Operation *> children = getChildren(assign);
    if (assign.getIsForce() || children.size() != 1 ||
        !isa<semantic::SVAssignmentExpressionOp>(children.front()))
      return;
    SmallVector<Operation *> sides = getChildren(children.front());
    if (sides.size() != 2)
      return;
    const bool evaluatedAgain = mayDiffer(sides[1], /*waitsForCallees=*/true);
    std::optional<uint64_t> epoch;
    sides[0]->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      ReleasedVariable *variable = path ? findReleased(*path) : nullptr;
      if (!variable)
        return;
      AssignedVariable &names = assigned[*path];
      names.names.push_back(value);
      if (!evaluatedAgain)
        return;
      names.evaluatedAgain = true;
      if (!epoch) {
        epoch = declareStorage((*path + ".$release_epoch").str(),
                               "__talos_release_epoch", assign);
        addEpoch(assign, *epoch);
      }
      variable->epochs.push_back(*epoch);
    });
  });
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp deassign) {
    if (!deassign.getIsRelease())
      deassign.walk([&](Operation *value) {
        if (std::optional<StringRef> path = getVariablePath(value))
          if (auto found = assigned.find(*path); found != assigned.end())
            found->second.names.push_back(value);
      });
  });
  for (auto &[path, variable] : assigned) {
    if (!variable.evaluatedAgain)
      continue;
    uint64_t owner =
        declareStorage((path + ".$release_owner").str(),
                       "__talos_release_owner", variable.names.front());
    released.find(path)->second.owner = owner;
    for (Operation *name : variable.names)
      sim::set<sim::metadata::ReleaseOwnerStorage>(
          name, builder.getI64IntegerAttr(owner));
  }

  llvm::DenseMap<uint64_t, const ReleasedVariable *> storages;
  auto describeRelease = [&](Operation *op, const ReleasedVariable &variable) {
    for (uint64_t epoch : variable.epochs)
      addEpoch(op, epoch);
    if (variable.owner)
      sim::set<sim::metadata::ReleaseOwnerStorage>(
          op, builder.getI64IntegerAttr(*variable.owner));
    if (!variable.reevaluatedBits.empty())
      sim::set<sim::metadata::ReleaseReevaluatedBits>(
          op, builder.getDenseI64ArrayAttr(variable.reevaluatedBits));
  };
  for (auto &[path, variable] : released) {
    if (variable.epochs.empty())
      continue;
    for (Operation *release : variable.releases)
      describeRelease(release, variable);
    if (enableVPITimingWrites)
      storages[descriptors.find(path)->second.id] = &variable;
  }
  if (!storages.empty())
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (const ReleasedVariable *variable = storages.lookup(storage.getId()))
        describeRelease(storage, *variable);
}

static bool countSampleLeaves(Type type, unsigned &remaining) {
  if (!type)
    return false;
  if (sim::getPackedWidth(type) || isa<FloatType>(type)) {
    if (remaining == 0)
      return false;
    --remaining;
    return true;
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return false;
  uint64_t count = sim::getAggregateNumElements(type);
  if (count == 0 || count > remaining)
    return false;
  for (uint64_t ordinal = 0; ordinal != count; ++ordinal)
    if (!countSampleLeaves(sim::getAggregateElementType(type, ordinal),
                           remaining))
      return false;
  return true;
}

static bool isSupportedSampledExternalType(Type type, bool isNet) {
  if (!type)
    return false;
  if (isNet)
    return sim::getPackedWidth(type).has_value() || isa<FloatType>(type);
  if (isa<sim::StringType>(type))
    return true;
  unsigned remaining = 64;
  return countSampleLeaves(type, remaining);
}

static bool isConstantTrueExpression(Operation *expression) {
  if (!expression)
    return false;
  auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
  if (!semanticType)
    return false;
  if (std::optional<uint64_t> width =
          getSemanticPackedWidth(semanticType.getValue())) {
    if (*width == 0 || *width > std::numeric_limits<unsigned>::max())
      return false;
    std::optional<StringRef> spelling = getConstantSpelling(expression);
    if (!spelling)
      return false;
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(*spelling, static_cast<unsigned>(*width),
                       getSemanticLocation(expression));
    return succeeded(parsed) && !(parsed->value & ~parsed->unknown).isZero();
  }
  if (isa<semantic::RealType, semantic::ShortRealType, semantic::RealtimeType>(
          semanticType.getValue())) {
    std::optional<StringRef> spelling = getConstantSpelling(expression);
    if (!spelling)
      return false;
    double value = 0.0;
    return !spelling->getAsDouble(value) && value != 0.0;
  }
  return false;
}

void DesignPreparation::markRepeatableCalls() {
  // Collect all storage descriptor IDs written by any code unit other than the
  // variable's own static declaration initializer.
  llvm::DenseSet<uint64_t> writtenStorageIDs;
  for (const auto &[unitSource, paths] : preparedCaptures.writtenDescriptors) {
    bool isVarInit =
        isa<semantic::SVVariableSymbolOp, semantic::SVClassPropertySymbolOp>(
            unitSource);
    StringRef initPath = isVarInit ? getHierarchyName(unitSource) : StringRef{};
    for (const auto &entry : paths) {
      StringRef path = entry.getKey();
      if (isVarInit && path == initPath)
        continue;
      auto found = descriptors.find(path);
      if (found != descriptors.end() &&
          found->second.kind == DescriptorInfo::Kind::Storage)
        writtenStorageIDs.insert(found->second.id);
    }
  }
  bool hasVirtualInterfaceWrites = false;
  for (const auto &[unitSource, members] :
       preparedCaptures.virtualInterfacePartWrittenMembers)
    if (!members.empty())
      hasVirtualInterfaceWrites = true;
  for (const auto &[unitSource, members] :
       preparedCaptures.virtualInterfaceWholeWrittenMembers)
    if (!members.empty())
      hasVirtualInterfaceWrites = true;
  auto isInWrittenInterface = [&](Operation *decl) {
    if (!hasVirtualInterfaceWrites || !decl)
      return false;
    auto body = decl->getParentOfType<semantic::SVInstanceBodySymbolOp>();
    if (!body)
      return false;
    auto instance =
        dyn_cast_or_null<semantic::SVInstanceSymbolOp>(body->getParentOp());
    if (!instance)
      return false;
    auto ref = instance.getReferencedSymbolAttr();
    auto def = ref ? dyn_cast_or_null<semantic::SVDefinitionSymbolOp>(
                         semanticSymbols.lookup(
                             ref.getLeafReference().getValue()))
                   : semantic::SVDefinitionSymbolOp{};
    return def &&
           def.getDefinitionKind() == semantic::SVDefinitionKind::Interface;
  };

  analysis::SourcePurityAnalysis purity(
      [&](SymbolRefAttr ref) -> Operation * {
        return ref ? semanticSymbols.lookup(ref.getLeafReference().getValue())
                   : nullptr;
      });
  MLIRContext *context = builder.getContext();

  semanticRoot.walk([&](semantic::SVCallExpressionOp history) {
    StringRef name = history.getCalleeName();
    SmallVector<Operation *> arguments = getChildren(history);
    if (!history.getIsSystemCall() || arguments.empty() ||
        name == "$sampled" ||
        (!isSampledValueFunction(name) && !isGlobalSampledFunction(name)))
      return;

    // Mark pure-read user calls in the sampled operand.
    arguments.front()->walk([&](semantic::SVCallExpressionOp call) {
      if (call.getIsSystemCall() || call.getIsBuiltinMethod())
        return;
      SmallVector<Operation *, 4> externalReads;
      if (!purity.getCallExternalReads(call, externalReads))
        return;
      SmallVector<Attribute, 4> writableEntries;
      for (Operation *decl : externalReads) {
        if (!decl || decl->getParentOfType<semantic::SVSubroutineSymbolOp>())
          return;
        auto variable = dyn_cast<semantic::SVVariableSymbolOp>(decl);
        auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(decl);
        auto net = dyn_cast<semantic::SVNetSymbolOp>(decl);
        if (!net &&
            (!variable ||
             variable.getLifetime() != semantic::SVVariableLifetime::Static) &&
            (!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static))
          return;
        StringRef path = getHierarchyName(decl);
        auto found = descriptors.find(path);
        if (found == descriptors.end())
          return;
        const DescriptorInfo &desc = found->second;
        bool isNet = desc.kind == DescriptorInfo::Kind::Net;
        if (!isNet && !isContextResolvableStorage(desc))
          return;
        if (!isSupportedSampledExternalType(desc.type, isNet))
          return;
        bool writable = isNet || enableVPITimingWrites ||
                        writtenStorageIDs.contains(desc.id) ||
                        isInWrittenInterface(decl);
        if (!writable)
          continue;
        SmallVector<NamedAttribute, 6> fields;
        fields.push_back(builder.getNamedAttr(
            "id", builder.getI64IntegerAttr(desc.id)));
        fields.push_back(
            builder.getNamedAttr("is_net", builder.getBoolAttr(isNet)));
        fields.push_back(
            builder.getNamedAttr("type", TypeAttr::get(desc.type)));
        if (!isNet) {
          if (auto snap = sampleDefaultSnapshots.find(decl);
              snap != sampleDefaultSnapshots.end()) {
            fields.push_back(builder.getNamedAttr(
                "default_snapshot", builder.getI64IntegerAttr(snap->second)));
          } else {
            SmallVector<Operation *> init = getChildren(decl);
            if (init.size() == 1) {
              if (auto spelling = getConstantSpelling(init.front()))
                fields.push_back(builder.getNamedAttr(
                    "default_constant", builder.getStringAttr(*spelling)));
              else
                fields.push_back(builder.getNamedAttr(
                    "default_dynamic", builder.getUnitAttr()));
            }
          }
        }
        writableEntries.push_back(DictionaryAttr::get(context, fields));
      }
      sim::mark<sim::metadata::RepeatableCall>(call);
      if (!writableEntries.empty())
        sim::set<sim::metadata::SampledExternalReads>(
            call, builder.getArrayAttr(writableEntries));
    });

    // Mark $past gates that are provably always true (or unwritten in SV).
    if (name == "$past" && history.getArgumentCount() >= 3 &&
        arguments.size() >= 3 &&
        !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[2])) {
      Operation *gate = arguments[2];
      if (isConstantTrueExpression(gate)) {
        sim::mark<sim::metadata::AlwaysTrueGate>(gate);
      } else if (SymbolRefAttr ref = getReferencedVariable(gate)) {
        if (!sim::has<sim::metadata::ClassField>(gate) &&
            !gate->hasAttr(clockingAccessDirectionAttrName) &&
            !gate->hasAttr("talos.current_sampled_value")) {
          Operation *decl =
              semanticSymbols.lookup(ref.getLeafReference().getValue());
          auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(decl);
          auto property =
              dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(decl);
          bool isStaticVar =
              (variable && variable.getLifetime() ==
                               semantic::SVVariableLifetime::Static) ||
              (property && property.getLifetime() ==
                               semantic::SVVariableLifetime::Static);
          if (isStaticVar) {
            auto found = descriptors.find(getHierarchyName(decl));
            SmallVector<Operation *> init = getChildren(decl);
            if (found != descriptors.end() &&
                isContextResolvableStorage(found->second) &&
                !writtenStorageIDs.contains(found->second.id) &&
                !isInWrittenInterface(decl) && init.size() == 1 &&
                isConstantTrueExpression(init.front())) {
              if (!enableVPITimingWrites)
                sim::mark<sim::metadata::AlwaysTrueGate>(gate);
              else
                sim::mark<sim::metadata::UnwrittenTrueGate>(gate);
            }
          }
        }
      }
    }
  });
}

} // namespace talos::simlowering
