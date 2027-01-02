//===- ResolveCallerRegions.cpp - Procedural scheduling regions -----------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Interfaces/CallInterfaces.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMRESOLVECALLERREGIONSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
using CallEdges = DenseMap<Operation *, SmallVector<Operation *>>;

DenseSet<Operation *> reachableFrom(SmallVector<Operation *> pending,
                                    const CallEdges &edges) {
  DenseSet<Operation *> seen;
  while (!pending.empty()) {
    Operation *fn = pending.pop_back_val();
    if (!seen.insert(fn).second)
      continue;
    if (auto it = edges.find(fn); it != edges.end())
      llvm::append_range(pending, it->second);
  }
  return seen;
}

bool isDirectEnable(Operation *op) {
  return isa<sim::SimTaskCallOp, sim::SimCallOp, sim::SimClassDirectCallOp,
             sim::SimSpawnOp>(op);
}

// Ordinary instructions cannot enter an opaque subroutine without affecting
// external state. Frame binding and publication brackets describe observation
// by the runtime. They do not enable a subroutine on the issuing thread.
bool mayMakeUnknownCall(Operation *op) {
  if (isDirectEnable(op) ||
      isa<sim::SimDPICallOp, sim::SimVPIFrameBindOp,
          sim::SimPublicationBatchBeginOp, sim::SimPublicationBatchEndOp>(op))
    return false;
  if (isa<CallOpInterface>(op))
    return true;
  if (auto effects = dyn_cast<MemoryEffectOpInterface>(op)) {
    SmallVector<MemoryEffects::EffectInstance> external;
    effects.getEffectsOnResource(sim::ExternalResource::get(), external);
    return !external.empty();
  }
  return !op->hasTrait<OpTrait::HasRecursiveMemoryEffects>();
}

class TalosSimResolveCallerRegionsPass final
    : public impl::TalosSimResolveCallerRegionsPassBase<
          TalosSimResolveCallerRegionsPass> {
  void runOnOperation() override {
    // IEEE 1800-2023 24.3.1. Subroutine activations
    // and children implementing procedural statements inherit their thread's
    // region. An assertion action or postponed display has its own home.
    SmallVector<sim::SimFuncOp> relative;
    DenseSet<Operation *> fixed;
    SmallVector<Operation *> usesRegion;
    for (auto fn : getOperation().getOps<sim::SimFuncOp>()) {
      bool child = schedule::has<schedule::Field::InheritHome>(fn);
      if (fn.getDomain() == sim::ExecutionDomain::Program ||
          (!child && fn.getEntryKind() != sim::EntryKind::Task &&
           fn.getEntryKind() != sim::EntryKind::Function)) {
        fixed.insert(fn);
        continue;
      }
      relative.push_back(fn);
      if (child || fn.walk([](sim::SimNBAEnqueueOp) {
            return WalkResult::interrupt();
          }).wasInterrupted())
        usesRegion.push_back(fn);
    }
    if (usesRegion.empty()) {
      markAllAnalysesPreserved();
      return;
    }

    SymbolTableCollection symbols;
    analysis::SymbolUsers users;
    if (failed(users.build(symbols, getOperation()))) {
      getOperation().emitOpError(
          "cannot determine callers across an unknown symbol table");
      return signalPassFailure();
    }
    CallEdges children, parents;
    auto addEdge = [&](Operation *caller, Operation *callee) {
      children[caller].push_back(callee);
      parents[callee].push_back(caller);
    };
    SmallVector<Operation *> opaqueEntries, externalRoots, exports;
    SymbolTable &table = symbols.getSymbolTable(getOperation());
    for (auto fn : getOperation().getOps<sim::SimFuncOp>()) {
      auto kind = fn.getEntryKind();
      if (fixed.contains(fn) && kind != sim::EntryKind::Task &&
          kind != sim::EntryKind::Function)
        continue;
      if (!fn.isPrivate() || dpi::has<dpi::Export>(fn))
        opaqueEntries.push_back(fn);
      if (dpi::has<dpi::Export>(fn))
        exports.push_back(fn);
      for (Operation *user : users.getUsers(fn)) {
        auto caller = user->getParentOfType<sim::SimFuncOp>();
        if (isDirectEnable(user) && caller &&
            user->getAttrOfType<FlatSymbolRefAttr>("callee") ==
                FlatSymbolRefAttr::get(fn)) {
          addEdge(caller, fn);
          continue;
        }
        // A descriptor names an implementation but cannot itself invoke it.
        // Its actual call sites are resolved below. Keep the ABI entry intact.
        opaqueEntries.push_back(fn);
        if (isa<sim::SimClassMethodDeclOp, sim::SimClassDispatchTargetsOp>(user))
          continue;
        if (caller)
          addEdge(caller, fn);
        else
          externalRoots.push_back(fn);
      }
    }

    DenseSet<Operation *> unknownCallers;
    for (auto caller : getOperation().getOps<sim::SimFuncOp>()) {
      auto addVirtual = [&](auto call, bool task) {
        auto &dispatch = getAnalysis<analysis::ClassDispatchAnalysis>();
        auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
        for (auto method : dispatch.compatibleImplementations(
                 dispatch.lookup(type), call.getSlot(), call.getSignatureId(),
                 task))
          addEdge(caller, table.lookup(*method.getImplementation()));
      };
      caller.walk([&](Operation *op) {
        if (op == caller)
          return;
        if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op))
          addVirtual(call, false);
        else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op))
          addVirtual(call, true);
        else if (analysis::mayRunForeignDesignCode(op, /*contextOnly=*/true)) {
          auto import = dyn_cast<sim::SimDPICallOp>(op);
          for (Operation *entry : exports)
            if (!import || import.getIsTask() ||
                cast<sim::SimFuncOp>(entry).getEntryKind() ==
                    sim::EntryKind::Function)
              addEdge(caller, entry);
        } else if (mayMakeUnknownCall(op)) {
          unknownCallers.insert(caller);
        }
      });
    }
    // Share the conservative target set across unknown calls.
    if (!unknownCallers.empty()) {
      for (Operation *caller : unknownCallers)
        addEdge(caller, getOperation());
      for (auto target : relative) {
        addEdge(getOperation(), target);
        opaqueEntries.push_back(target);
      }
    }
    auto reachable = [&](sim::EventRegion region) {
      SmallVector<Operation *> pending;
      for (Operation *root : fixed) {
        auto fn = cast<sim::SimFuncOp>(root);
        if (fn.getHomeRegion() == region &&
            fn.getEntryKind() != sim::EntryKind::Task &&
            fn.getEntryKind() != sim::EntryKind::Function &&
            fn.getEntryKind() != sim::EntryKind::Observer)
          pending.push_back(root);
      }
      if (!pending.empty())
        llvm::append_range(pending, externalRoots);
      return reachableFrom(std::move(pending), children);
    };
    auto active = reachable(sim::EventRegion::Active);
    auto reactive = reachable(sim::EventRegion::Reactive);
    auto sensitive = reachableFrom(std::move(usesRegion), parents);
    SmallVector<sim::SimFuncOp> mixed;
    for (auto fn : relative) {
      bool fromActive = active.contains(fn);
      bool fromReactive = reactive.contains(fn);
      if (fromActive && fromReactive && sensitive.contains(fn)) {
        mixed.push_back(fn);
        schedule::set<schedule::Field::InheritHome>(
            fn, UnitAttr::get(&getContext()));
        // Forks have an observable thread origin. Instrumented source
        // activations and method-table entries likewise keep their identity.
        if (fn.getEntryKind() == sim::EntryKind::Fork ||
            sim::has<sim::metadata::VpiFrameInstrumentation>(fn) ||
            sim::has<sim::metadata::ClassMethod>(fn))
          opaqueEntries.push_back(fn);
        continue;
      }
      fn.setHomeRegion(fromReactive && !fromActive ? sim::EventRegion::Reactive
                                                  : sim::EventRegion::Active);
      schedule::remove<schedule::Field::InheritHome>(fn);
    }

    // Closed, mixed subroutines have two static implementations. An opaque
    // caller anywhere up the chain still needs the dynamic calling convention.
    if (mixed.empty()) {
      markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
      return;
    }
    DenseMap<uint64_t, sim::SimCodeUnitDeclOp> declarations;
    for (auto decl : getOperation().getOps<sim::SimCodeUnitDeclOp>())
      declarations[decl.getId()] = decl;
    for (auto fn : mixed)
      if (fn.isExternal() || !fn.getCodeUnitId() ||
          !declarations.contains(*fn.getCodeUnitId()))
        opaqueEntries.push_back(fn);

    auto dynamic = reachableFrom(std::move(opaqueEntries), children);
    DenseMap<StringAttr, sim::SimFuncOp> reactiveCopies;
    uint64_t nextID = 1;
    for (auto fn : mixed) {
      if (dynamic.contains(fn))
        continue;
      auto declaration = declarations.lookup(*fn.getCodeUnitId());
      while (declarations.contains(nextID))
        ++nextID;
      OpBuilder builder(fn);
      auto copy = cast<sim::SimFuncOp>(fn->clone());
      copy.setSymName((fn.getSymName() + ".__reactive").str());
      table.insert(copy, std::next(fn->getIterator()));
      copy.setCodeUnitIdAttr(builder.getI64IntegerAttr(nextID));
      sim::remove<sim::metadata::Bindings>(copy);
      sim::SimCodeUnitDeclOp::create(
          builder, fn.getLoc(), nextID++, declaration.getScopeId(),
          fn.getEntryKind(), declaration.getHierarchicalName(),
          builder.getStringAttr("reactive subroutine implementation"),
          builder.getUnitAttr());
      copy.setHomeRegion(sim::EventRegion::Reactive);
      fn.setHomeRegion(sim::EventRegion::Active);
      schedule::remove<schedule::Field::InheritHome>(copy);
      schedule::remove<schedule::Field::InheritHome>(fn);
      reactiveCopies[fn.getSymNameAttr()] = copy;
    }
    if (reactiveCopies.empty()) {
      markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
      return;
    }
    for (auto fn : getOperation().getOps<sim::SimFuncOp>()) {
      if (fn.getHomeRegion() != sim::EventRegion::Reactive)
        continue;
      fn.walk([&](Operation *op) {
        if (!isDirectEnable(op))
          return;
        auto ref = op->getAttrOfType<FlatSymbolRefAttr>("callee");
        if (auto copy = reactiveCopies.lookup(ref.getAttr())) {
          // Source call declarations still name the source subroutine. This
          // private implementation has a different executable identity.
          sim::remove<sim::metadata::VpiCallSite>(op);
          op->setAttr("callee", FlatSymbolRefAttr::get(copy));
        }
      });
    }
    markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }
};
} // namespace
} // namespace talos
