//===- SimulationCallGraph.cpp - Simulation call-graph analysis -----------===//

#include "talos/Analysis/SimulationCallGraph.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/GraphAlgorithms.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/STLExtras.h"

#include <memory>

using namespace mlir;

namespace talos::analysis {

bool isDPIExportEntry(sim::SimFuncOp function, bool includeBridge) {
  return dpi::has<dpi::Export>(function) ||
         (includeBridge && dpi::has<dpi::ExportBridge>(function));
}

ResolvedCallTargets resolveVirtualDispatchTargets(
    Value receiver, uint64_t slot, uint64_t signatureId, bool isTask,
    ClassDispatchAnalysis *dispatch,
    llvm::function_ref<sim::SimFuncOp(Operation *, FlatSymbolRefAttr)>
        lookupFunction,
    bool skipNullReceiver, bool checkMethodSignature, bool trackIncomplete) {
  ResolvedCallTargets result;
  if (skipNullReceiver && receiver.getDefiningOp<sim::SimClassNullOp>())
    return result;
  auto type = dyn_cast<sim::ClassHandleType>(receiver.getType());
  sim::SimClassDeclOp staticClass =
      dispatch && type ? dispatch->lookup(type) : sim::SimClassDeclOp();
  if (!staticClass) {
    result.unresolved = true;
    return result;
  }
  bool incomplete = false;
  for (sim::SimClassMethodDeclOp method : dispatch->compatibleImplementations(
           staticClass, slot, signatureId, isTask,
           trackIncomplete ? &incomplete : nullptr)) {
    if (checkMethodSignature &&
        (!method || method.getIsPure() || method.getIsTask() != isTask ||
         !method.getImplementation() ||
         method.getSignatureId() != signatureId)) {
      result.unresolved = true;
      continue;
    }
    FlatSymbolRefAttr symbol = method.getImplementationAttr();
    sim::SimFuncOp callee =
        symbol ? lookupFunction(method, symbol) : sim::SimFuncOp();
    if (!callee || callee.isExternal()) {
      result.unresolved = true;
      continue;
    }
    if (!llvm::is_contained(result.callees, callee))
      result.callees.push_back(callee);
  }
  if (trackIncomplete && incomplete)
    result.unresolved = true;
  if (!skipNullReceiver && result.callees.empty())
    result.unresolved = true;
  return result;
}

SimulationCallGraph::SimulationCallGraph(Operation *root) {
  build(root, /*designDispatch=*/nullptr);
}

SimulationCallGraph::SimulationCallGraph(sim::SimDesignOp design,
                                         AnalysisManager &am) {
  build(design, &am.getAnalysis<ClassDispatchAnalysis, sim::SimDesignOp>());
}

bool SimulationCallGraph::isInvalidated(
    const AnalysisManager::PreservedAnalyses &pa) const {
  return !pa.isPreserved<SimulationCallGraph>() ||
         !pa.isPreserved<ClassDispatchAnalysis>();
}

void SimulationCallGraph::build(Operation *root,
                                ClassDispatchAnalysis *designDispatch) {
  sim::forEachDesignOp(root, [&](sim::SimFuncOp function) {
    functionIndices[function.getOperation()] = functions.size();
    functions.push_back(function);
  });
  callSites.resize(functions.size());

  for (auto [index, function] : llvm::enumerate(functions))
    if (isDPIExportEntry(function))
      foreignEntries.push_back(index);

  SymbolTableCollection symbols;
  auto lookupFunction = [&](Operation *user,
                            FlatSymbolRefAttr symbol) -> sim::SimFuncOp {
    return symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(user, symbol);
  };
  auto indexOf = [&](sim::SimFuncOp callee) -> std::optional<unsigned> {
    if (!callee || callee.isExternal())
      return std::nullopt;
    auto found = functionIndices.find(callee.getOperation());
    if (found == functionIndices.end())
      return std::nullopt;
    return found->second;
  };

  sim::forEachDesignOp(root, [&](sim::SimClassMethodDeclOp method) {
    if (!method.getSignatureId() || !method.getImplementationAttr())
      return;
    auto design = method->getParentOfType<sim::SimDesignOp>();
    if (!design)
      return;
    if (std::optional<unsigned> idx =
            indexOf(lookupFunction(method, method.getImplementationAttr())))
      signatureFamilies[{design.getOperation(), *method.getSignatureId()}]
          .push_back(*idx);
  });

  DenseMap<Operation *, std::unique_ptr<ClassDispatchAnalysis>> ownedDispatches;
  auto dispatchFor = [&](Operation *op) -> ClassDispatchAnalysis * {
    auto design = op->getParentOfType<sim::SimDesignOp>();
    if (!design)
      return nullptr;
    if (designDispatch && design.getOperation() == root)
      return designDispatch;
    std::unique_ptr<ClassDispatchAnalysis> &entry = ownedDispatches[design];
    if (!entry)
      entry = std::make_unique<ClassDispatchAnalysis>(design);
    return entry.get();
  };

  auto resolveCall = [&](Operation *op) -> std::optional<CallSite> {
    CallSite site;
    site.operation = op;
    auto setDirect = [&](CallEdgeKind kind, FlatSymbolRefAttr symbol) {
      site.kind = kind;
      if (std::optional<unsigned> idx = indexOf(lookupFunction(op, symbol)))
        site.callees.push_back(*idx);
      else
        site.unresolved = true;
    };
    auto setVirtual = [&](CallEdgeKind kind, Value receiver, uint64_t slot,
                          uint64_t signatureId, bool isTask) {
      site.kind = kind;
      ResolvedCallTargets resolved = resolveVirtualDispatchTargets(
          receiver, slot, signatureId, isTask, dispatchFor(op), lookupFunction,
          /*skipNullReceiver=*/false,
          /*checkMethodSignature=*/false, /*trackIncomplete=*/false);
      site.unresolved = resolved.unresolved;
      for (sim::SimFuncOp callee : resolved.callees) {
        if (std::optional<unsigned> idx = indexOf(callee))
          site.callees.push_back(*idx);
        else
          site.unresolved = true;
      }
      if (site.unresolved)
        site.callees.clear();
    };
    if (auto call = dyn_cast<sim::SimCallOp>(op)) {
      setDirect(CallEdgeDirect, call.getCalleeAttr());
    } else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(op)) {
      setDirect(CallEdgeClassDirect, call.getCalleeAttr());
    } else if (auto call = dyn_cast<sim::SimTaskCallOp>(op)) {
      setDirect(CallEdgeTask, call.getCalleeAttr());
    } else if (auto spawn = dyn_cast<sim::SimSpawnOp>(op)) {
      setDirect(CallEdgeSpawn, spawn.getCalleeAttr());
    } else if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
      setVirtual(CallEdgeVirtual, call.getReceiver(), call.getSlot(),
                 call.getSignatureId(), /*isTask=*/false);
    } else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
      setVirtual(CallEdgeVirtualTask, call.getReceiver(), call.getSlot(),
                 call.getSignatureId(), /*isTask=*/true);
    } else if (auto call =
                   dyn_cast<schedule::NativeSynchronousClassCallOp>(op)) {
      setVirtual(CallEdgeVirtualTask, call.getReceiver(), call.getSlot(),
                 call.getSignatureId(), /*isTask=*/true);
    } else if (auto dpi = dyn_cast<sim::SimDPICallOp>(op)) {
      site.kind = CallEdgeDPI;
      if (dpi.getIsContext())
        site.callees.append(foreignEntries.begin(), foreignEntries.end());
    } else {
      return std::nullopt;
    }
    return site;
  };

  for (unsigned index = 0; index != functions.size(); ++index) {
    sim::SimFuncOp function = functions[index];
    if (function.isExternal())
      continue;
    function.getBody().walk([&](Operation *nested) {
      if (std::optional<CallSite> site = resolveCall(nested))
        callSites[index].push_back(std::move(*site));
    });
  }
}

std::optional<unsigned>
SimulationCallGraph::getFunctionIndex(Operation *function) const {
  auto found = functionIndices.find(function);
  if (found == functionIndices.end())
    return std::nullopt;
  return found->second;
}

ArrayRef<unsigned>
SimulationCallGraph::getSignatureFamily(sim::SimDesignOp design,
                                        uint64_t signatureId) const {
  auto found = signatureFamilies.find({design.getOperation(), signatureId});
  if (found == signatureFamilies.end())
    return {};
  return found->second;
}

SmallVector<Operation *>
SimulationCallGraph::getCallers(Operation *callee, unsigned edgeMask) const {
  SmallVector<Operation *> result;
  std::optional<unsigned> targetIndex = getFunctionIndex(callee);
  if (!targetIndex)
    return result;
  for (unsigned callerIdx = 0; callerIdx != callSites.size(); ++callerIdx) {
    for (const CallSite &site : callSites[callerIdx]) {
      if ((site.kind & edgeMask) == 0)
        continue;
      if (llvm::is_contained(site.callees, *targetIndex))
        result.push_back(site.operation);
    }
  }
  return result;
}

SmallVector<Operation *> SimulationCallGraph::getCallerClosure(
    ArrayRef<Operation *> seeds, unsigned edgeMask,
    DenseSet<Operation *> *visitedFunctions) const {
  DenseMap<unsigned, SmallVector<std::pair<unsigned, Operation *>>> reverse;
  for (unsigned callerIdx = 0; callerIdx != callSites.size(); ++callerIdx) {
    for (const CallSite &site : callSites[callerIdx]) {
      if ((site.kind & edgeMask) == 0)
        continue;
      for (unsigned calleeIdx : site.callees)
        reverse[calleeIdx].push_back({callerIdx, site.operation});
    }
  }
  DenseSet<unsigned> seen;
  SmallVector<unsigned> worklist;
  for (Operation *seed : seeds) {
    if (std::optional<unsigned> idx = getFunctionIndex(seed))
      if (seen.insert(*idx).second)
        worklist.push_back(*idx);
  }
  SmallVector<Operation *> reachingCalls;
  DenseSet<Operation *> seenCalls;
  while (!worklist.empty()) {
    unsigned current = worklist.pop_back_val();
    auto found = reverse.find(current);
    if (found == reverse.end())
      continue;
    for (auto [callerIdx, callOp] : found->second) {
      if (seenCalls.insert(callOp).second)
        reachingCalls.push_back(callOp);
      if (seen.insert(callerIdx).second)
        worklist.push_back(callerIdx);
    }
  }
  if (visitedFunctions)
    for (unsigned idx : seen) {
      sim::SimFuncOp fn = functions[idx];
      visitedFunctions->insert(fn.getOperation());
    }
  return reachingCalls;
}

SmallVector<SmallVector<unsigned>>
SimulationCallGraph::computeSCCs(unsigned edgeMask) const {
  SmallVector<unsigned> nodes;
  nodes.reserve(functions.size());
  DenseMap<unsigned, SmallVector<unsigned>> adjacency;
  for (unsigned index = 0; index != functions.size(); ++index) {
    nodes.push_back(index);
    SmallVector<unsigned> &edges = adjacency[index];
    for (const CallSite &site : callSites[index]) {
      if ((site.kind & edgeMask) == 0)
        continue;
      for (unsigned callee : site.callees)
        edges.push_back(callee);
    }
  }
  return computeStronglyConnectedComponents<unsigned>(nodes, adjacency);
}

bool SimulationCallGraph::inSameSCC(Operation *caller, Operation *callee,
                                    unsigned edgeMask) const {
  std::optional<unsigned> callerIdx = getFunctionIndex(caller);
  std::optional<unsigned> calleeIdx = getFunctionIndex(callee);
  if (!callerIdx || !calleeIdx)
    return false;
  if (*callerIdx == *calleeIdx)
    return true;
  for (const SmallVector<unsigned> &component : computeSCCs(edgeMask)) {
    if (llvm::is_contained(component, *callerIdx))
      return llvm::is_contained(component, *calleeIdx);
  }
  return false;
}

bool SimulationCallGraph::isRecursive(Operation *function,
                                      unsigned edgeMask) const {
  std::optional<unsigned> idx = getFunctionIndex(function);
  if (!idx)
    return false;
  for (const CallSite &site : callSites[*idx])
    if ((site.kind & edgeMask) != 0 && llvm::is_contained(site.callees, *idx))
      return true;
  for (const SmallVector<unsigned> &component : computeSCCs(edgeMask))
    if (component.size() > 1 && llvm::is_contained(component, *idx))
      return true;
  return false;
}

} // namespace talos::analysis
