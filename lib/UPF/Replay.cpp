#include "Replay.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringSet.h"

namespace talos::upf_detail {
namespace {
struct InitialBlock {
  sim::SimSpawnOp startup;
  StringRef scope, name;
};

bool matchesInstance(StringRef selector, StringRef scope, bool transitive) {
  return transitive ? upf::isWithinPath(scope, selector) : scope == selector;
}

bool matches(ArrayAttr selectors, const InitialBlock &initial,
             bool transitive) {
  return llvm::any_of(selectors.getAsRange<upf::ReplaySelectorAttr>(),
                      [&](upf::ReplaySelectorAttr selection) {
                        if (auto process = selection.getProcess())
                          return process.getValue() == initial.name;
                        return matchesInstance(
                            selection.getInstance().getValue(), initial.scope,
                            transitive);
                      });
}
} // namespace

FailureOr<ReplayPlans> planReplays(sim::SimDesignOp design, sim::SimFuncOp root,
                                   ArrayRef<upf::UPFReplayOp> declarations,
                                   ArrayRef<upf::UPFDomainOp> domains) {
  ReplayPlans plans;
  if (declarations.empty())
    return plans;

  DenseMap<uint64_t, sim::SimCodeUnitDeclOp> units;
  DenseMap<uint64_t, StringRef> scopes;
  for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>())
    units.try_emplace(unit.getId(), unit);
  for (auto scope : design.getOps<sim::SimScopeDeclOp>())
    if (auto name = scope.getHierarchicalName())
      scopes.try_emplace(scope.getId(), *name);

  // The initial actors already have typed startup edges and captures.
  // Their SourceProcess property carries any labelled HDL block identity.
  SymbolTableCollection symbols;
  SmallVector<InitialBlock> initials;
  llvm::StringSet<> names;
  for (auto startup : root.getBody().front().getOps<sim::SimSpawnOp>()) {
    auto fn = symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
        startup, startup.getCalleeAttr());
    if (!fn || fn.getEntryKind() != sim::EntryKind::Initial ||
        !fn.getCodeUnitId())
      continue;
    auto unit = units.lookup(*fn.getCodeUnitId());
    if (!unit)
      return fn.emitError("initial block selected for UPF replay has no "
                          "executable inventory"),
             failure();
    StringRef path = scopes.lookup(unit.getScopeId());
    if (path.empty())
      return fn.emitError(
                 "initial block selected for UPF replay has no HDL scope"),
             failure();
    StringRef name = unit.getSourceProcess().value_or(StringRef{});
    if (!name.empty())
      names.insert(name);
    initials.push_back({startup, path, name});
  }

  struct Selection {
    upf::UPFDomainOp controller;
    bool model, explicitInstance;
  };
  DenseMap<Operation *, Selection> assigned;
  for (auto rule : declarations) {
    if (failed(rule.verifySymbolUses(symbols)))
      return failure();
    auto lookup = [&](FlatSymbolRefAttr ref) {
      return ref ? symbols.lookupNearestSymbolFrom<upf::UPFDomainOp>(rule, ref)
                 : upf::UPFDomainOp{};
    };
    auto domain = lookup(rule.getDomainAttr());
    auto explicitController = lookup(rule.getControllerAttr());
    auto elements = rule.getElementsAttr();
    for (ArrayAttr selectors : {elements, rule.getExcluded()}) {
      if (!selectors)
        continue;
      for (auto selector : selectors.getAsRange<upf::ReplaySelectorAttr>())
        if (auto process = selector.getProcess();
            process && !names.contains(process.getValue()))
          return rule.emitOpError(
                     "initial block has no executable startup edge: ")
                     << process,
                 failure();
    }

    for (auto initial : initials) {
      // IEEE 1801-2018 6.57 (upf.txt:12484-12494,12506-12509): a domain
      // constrains the selected instances, and exclusions are applied last.
      if ((domain && !domain.containsPath(initial.scope)) ||
          (elements && !matches(elements, initial, rule.getTransitive())) ||
          matches(rule.getExcluded(), initial, rule.getTransitive()))
        continue;
      auto found = llvm::find_if(domains, [&](upf::UPFDomainOp candidate) {
        return candidate.containsPath(initial.scope);
      });
      auto owner = found == domains.end() ? upf::UPFDomainOp{} : *found;
      auto controller = explicitController ? explicitController : owner;
      if (!controller)
        return rule.emitOpError(
                   "selected initial block has no controlling domain: ")
                   << initial.scope,
               failure();
      bool model = bool(rule.getModelAttr());
      bool explicitInstance =
          !model && elements &&
          llvm::any_of(elements.getAsRange<upf::ReplaySelectorAttr>(),
                       [&](auto selector) {
                         auto path = selector.getInstance();
                         return path &&
                                matchesInstance(path.getValue(), initial.scope,
                                                rule.getTransitive());
                       });
      auto [previous, inserted] = assigned.try_emplace(
          initial.startup, Selection{controller, model, explicitInstance});
      if (!inserted) {
        // IEEE 1801-2018 6.57 (upf.txt:12522-12523) disallows explicit
        // instance selection of a block covered by a model declaration.
        if ((previous->second.model && explicitInstance) ||
            (previous->second.explicitInstance && model))
          return rule.emitOpError("replay model and explicit instance "
                                  "selections overlap in ")
                     << initial.scope,
                 failure();
        if (previous->second.controller != controller)
          return rule.emitOpError("initial block has two controlling domains: ")
                     << initial.scope,
                 failure();
        previous->second.model |= model;
        previous->second.explicitInstance |= explicitInstance;
        continue;
      }
      plans[{controller, owner ? owner.getOperation() : nullptr}].push_back(
          initial.startup);
    }
  }
  return plans;
}

LogicalResult replayInitial(OpBuilder &builder, Location loc, Value context,
                            sim::SimFuncOp root, sim::SimSpawnOp startup) {
  IRMapping mapping;
  Value rootContext = root.getArgument(0);
  mapping.map(rootContext, context);
  SmallVector<Value> captures;
  for (Value value : startup.getOperands()) {
    if (!mapping.contains(value)) {
      auto *defining = value.getDefiningOp();
      // Persistent handles can be rebound to the new process context.
      // Constants are independent of a previous activation's local state.
      bool handle = defining &&
                    isa<sim::SimContextStorageOp, sim::SimContextNetOp,
                        sim::SimContextDriverOp>(defining) &&
                    llvm::all_of(defining->getOperands(), [&](Value operand) {
                      return operand == rootContext;
                    });
      if (!handle && !(defining && defining->hasTrait<OpTrait::ConstantLike>()))
        return startup.emitError(
            "UPF replay cannot rebind an initial-block capture");
      builder.clone(*defining, mapping);
    }
    captures.push_back(mapping.lookup(value));
  }
  sim::SimSpawnOp::create(builder, loc, startup.getCalleeAttr(), captures,
                          startup.getArgAttrsAttr(), startup.getResAttrsAttr());
  return success();
}
} // namespace talos::upf_detail
