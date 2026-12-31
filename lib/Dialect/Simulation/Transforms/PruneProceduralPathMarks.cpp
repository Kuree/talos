//===- PruneProceduralPathMarks.cpp - Keep only writer activation marks ---===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMPRUNEPROCEDURALPATHMARKSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

enum class RefRootKind { KnownDescriptor, FormalArg, LocalOrNonPath, Unknown };

struct RefRoot {
  RefRootKind kind = RefRootKind::Unknown;
  uint64_t id = 0;
};

/// Traces a `RefType` or `ArgumentRefType` value back to its root within `fn`
/// (a static descriptor ID, an unattributed formal parameter, a local
/// allocation, or an unknown source).
RefRoot resolveRefRoot(Value value, sim::SimFuncOp fn) {
  SmallPtrSet<Value, 8> visited;
  while (value && visited.insert(value).second) {
    if (auto op = value.getDefiningOp<sim::SimRefExtractOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimRefDynExtractOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimRefSubelementOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimRefArrayElementOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimArgumentRefFromRefOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimArgumentRefRetypeOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimArgumentRefFromPathOp>()) {
      value = op.getInput();
      continue;
    }
    if (auto op =
            value.getDefiningOp<sim::SimReferencePathAggregateElementOp>()) {
      value = op.getOwnerReference();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimReferencePathAggregateSliceOp>()) {
      value = op.getOwnerReference();
      continue;
    }
    if (auto op = value.getDefiningOp<sim::SimReferencePathIndexOp>()) {
      if (Value owner = op.getOwnerReference()) {
        value = owner;
        continue;
      }
      return {RefRootKind::LocalOrNonPath, 0};
    }
    if (auto op = value.getDefiningOp<sim::SimReferencePathAssocOp>()) {
      value = op.getOwnerReference();
      continue;
    }
    if (auto op =
            value.getDefiningOp<sim::SimReferencePathStringCharacterOp>()) {
      value = op.getOwnerReference();
      continue;
    }
    if (value.getDefiningOp<sim::SimRefAllocOp>() ||
        value.getDefiningOp<sim::SimArgumentRefFromManagedOp>() ||
        value.getDefiningOp<sim::SimClassFieldRefOp>())
      return {RefRootKind::LocalOrNonPath, 0};
    if (auto storage = value.getDefiningOp<sim::SimContextStorageOp>())
      return {RefRootKind::KnownDescriptor, storage.getId()};
    if (auto arg = dyn_cast<BlockArgument>(value)) {
      if (arg.getOwner() != &fn.getBody().front())
        return {RefRootKind::Unknown, 0};
      if (auto descriptor = fn.getArgAttrOfType<IntegerAttr>(
              arg.getArgNumber(), sim::metadata::DescriptorId::getNameStr()))
        return {RefRootKind::KnownDescriptor,
                descriptor.getValue().getZExtValue()};
      return {RefRootKind::FormalArg, arg.getArgNumber()};
    }
    break;
  }
  return {RefRootKind::Unknown, 0};
}

class TalosSimPruneProceduralPathMarksPass final
    : public impl::TalosSimPruneProceduralPathMarksPassBase<
          TalosSimPruneProceduralPathMarksPass> {
public:
  using Base = impl::TalosSimPruneProceduralPathMarksPassBase<
      TalosSimPruneProceduralPathMarksPass>;
  using Base::Base;

  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    DenseSet<uint64_t> pathDestIDs;
    SmallVector<sim::SimFuncOp> functions;
    SmallVector<sim::SimFuncOp> dpiExports;
    bool hasAnyMark = false;

    for (auto fn : design.getOps<sim::SimFuncOp>()) {
      functions.push_back(fn);
      if (dpi::has<dpi::Export>(fn))
        dpiExports.push_back(fn);
      if (fn.getEntryKind() == sim::EntryKind::RootInitializer) {
        fn.walk([&](sim::SimProceduralPathRegisterOp reg) {
          pathDestIDs.insert(reg.getSiteId());
        });
      }
      if (!hasAnyMark) {
        fn.walk([&](sim::SimProceduralPathMarkActivationOp) {
          hasAnyMark = true;
          return WalkResult::interrupt();
        });
      }
    }
    if (!hasAnyMark)
      return;

    // If no procedural specify path rules exist, no activation mark can apply.
    if (pathDestIDs.empty()) {
      for (sim::SimFuncOp fn : functions) {
        SmallVector<sim::SimProceduralPathMarkActivationOp> marks;
        fn.walk([&](sim::SimProceduralPathMarkActivationOp mark) {
          marks.push_back(mark);
        });
        for (auto mark : marks)
          mark.erase();
      }
      return;
    }

    SymbolTable table(design);
    analysis::ClassDispatchAnalysis *classes = nullptr;
    auto getClasses = [&]() -> analysis::ClassDispatchAnalysis & {
      if (!classes)
        classes = &getAnalysis<analysis::ClassDispatchAnalysis>();
      return *classes;
    };

    DenseSet<Operation *> writesPathDirect;
    DenseMap<Operation *, DenseSet<unsigned>> writtenRefFormals;

    auto recordWriteTarget = [&](sim::SimFuncOp fn, Value ref,
                                 uint64_t knownSiteID = 0) -> bool {
      if (knownSiteID != 0 && pathDestIDs.contains(knownSiteID))
        return writesPathDirect.insert(fn).second;
      RefRoot root = resolveRefRoot(ref, fn);
      switch (root.kind) {
      case RefRootKind::KnownDescriptor:
        if (pathDestIDs.contains(root.id))
          return writesPathDirect.insert(fn).second;
        return false;
      case RefRootKind::FormalArg:
        return writtenRefFormals[fn].insert(static_cast<unsigned>(root.id))
            .second;
      case RefRootKind::LocalOrNonPath:
        return false;
      case RefRootKind::Unknown:
        return writesPathDirect.insert(fn).second;
      }
      return false;
    };

    struct CallEdge {
      sim::SimFuncOp caller;
      Operation *site;
      SmallVector<sim::SimFuncOp, 2> callees;
      unsigned formalBaseOffset = 0;
      bool unresolved = false;
    };
    SmallVector<CallEdge> edges;
    bool hasImpureDPI = false;
    SmallVector<sim::SimFuncOp> impureDPICallers;

    auto resolveVirtualTargets = [&](auto call, bool isTask,
                                     SmallVectorImpl<sim::SimFuncOp> &out) {
      auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
      auto &dispatch = getClasses();
      for (auto method : dispatch.compatibleImplementations(
               dispatch.lookup(type), call.getSlot(), call.getSignatureId(),
               isTask)) {
        if (auto target =
                table.lookup<sim::SimFuncOp>(*method.getImplementation()))
          out.push_back(target);
      }
    };

    // Pass 1: seed direct writes and collect call/spawn edges.
    for (sim::SimFuncOp fn : functions) {
      if (fn.isExternal() || fn.getBody().empty())
        continue;
      fn.walk([&](Operation *op) {
        if (auto store = dyn_cast<sim::SimRefStoreProceduralPathOp>(op)) {
          recordWriteTarget(fn, store.getReference(), store.getSiteId());
          return;
        }
        if (auto store = dyn_cast<sim::SimArgumentRefStoreOp>(op)) {
          recordWriteTarget(fn, store.getReference());
          return;
        }
        if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
          recordWriteTarget(fn, store.getReference());
          return;
        }
        if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op)) {
          recordWriteTarget(fn, nba.getDestination());
          return;
        }
        if (auto call = dyn_cast<sim::SimCallOp>(op)) {
          auto target = table.lookup<sim::SimFuncOp>(call.getCallee());
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/0, !target};
          if (target)
            edge.callees.push_back(target);
          edges.push_back(std::move(edge));
          return;
        }
        if (auto call = dyn_cast<sim::SimTaskCallOp>(op)) {
          auto target = table.lookup<sim::SimFuncOp>(call.getCallee());
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/0, !target};
          if (target)
            edge.callees.push_back(target);
          edges.push_back(std::move(edge));
          return;
        }
        if (auto spawn = dyn_cast<sim::SimSpawnOp>(op)) {
          auto target = table.lookup<sim::SimFuncOp>(spawn.getCallee());
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/0, !target};
          if (target)
            edge.callees.push_back(target);
          edges.push_back(std::move(edge));
          return;
        }
        if (auto call = dyn_cast<sim::SimClassDirectCallOp>(op)) {
          auto target = table.lookup<sim::SimFuncOp>(call.getCallee());
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/2, !target};
          if (target)
            edge.callees.push_back(target);
          edges.push_back(std::move(edge));
          return;
        }
        if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/2, false};
          resolveVirtualTargets(call, /*isTask=*/false, edge.callees);
          edges.push_back(std::move(edge));
          return;
        }
        if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/2, false};
          resolveVirtualTargets(call, /*isTask=*/true, edge.callees);
          edges.push_back(std::move(edge));
          return;
        }
        if (auto dpiCall = dyn_cast<sim::SimDPICallOp>(op)) {
          if (!dpiCall.getIsPure()) {
            hasImpureDPI = true;
            impureDPICallers.push_back(fn);
          }
          return;
        }
        if (auto binding = dyn_cast<sim::SimObserverBindOp>(op)) {
          if (llvm::all_of(binding->getUsers(), [](Operation *user) {
                return isa<sim::SimCovergroupBlockEventRegisterOp,
                           sim::SimCovergroupClockEventRegisterOp,
                           sim::SimProceduralPathRegisterOp>(user);
              }))
            return;
          auto target = table.lookup<sim::SimFuncOp>(binding.getEvaluator());
          CallEdge edge{fn, op, {}, /*formalBaseOffset=*/1, !target};
          if (target)
            edge.callees.push_back(target);
          edges.push_back(std::move(edge));
        }
      });
    }

    auto getActualForFormal = [&](const CallEdge &edge,
                                  unsigned formalIdx) -> Value {
      if (auto call = dyn_cast<sim::SimCallOp>(edge.site))
        return formalIdx < call.getOperands().size()
                   ? call.getOperands()[formalIdx]
                   : Value{};
      if (auto call = dyn_cast<sim::SimTaskCallOp>(edge.site)) {
        auto args = call.getArguments();
        return formalIdx < args.size() ? args[formalIdx] : Value{};
      }
      if (auto spawn = dyn_cast<sim::SimSpawnOp>(edge.site))
        return formalIdx < spawn.getOperands().size()
                   ? spawn.getOperands()[formalIdx]
                   : Value{};
      if (auto call = dyn_cast<sim::SimClassDirectCallOp>(edge.site)) {
        if (formalIdx < edge.formalBaseOffset)
          return Value{};
        unsigned argIdx = formalIdx - edge.formalBaseOffset;
        return argIdx < call.getArguments().size()
                   ? call.getArguments()[argIdx]
                   : Value{};
      }
      if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(edge.site)) {
        if (formalIdx < edge.formalBaseOffset)
          return Value{};
        unsigned argIdx = formalIdx - edge.formalBaseOffset;
        return argIdx < call.getArguments().size()
                   ? call.getArguments()[argIdx]
                   : Value{};
      }
      if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(edge.site)) {
        if (formalIdx < edge.formalBaseOffset)
          return Value{};
        unsigned argIdx = formalIdx - edge.formalBaseOffset;
        auto args = call.getArguments();
        return argIdx < args.size() ? args[argIdx] : Value{};
      }
      if (auto bind = dyn_cast<sim::SimObserverBindOp>(edge.site)) {
        if (formalIdx < edge.formalBaseOffset)
          return Value{};
        unsigned argIdx = formalIdx - edge.formalBaseOffset;
        return argIdx < bind.getCaptures().size() ? bind.getCaptures()[argIdx]
                                                  : Value{};
      }
      return Value{};
    };

    // Pass 2: propagate direct writes and formal-ref writes to a fixpoint.
    bool changed = true;
    while (changed) {
      changed = false;
      for (const CallEdge &edge : edges) {
        if (edge.unresolved) {
          changed |= writesPathDirect.insert(edge.caller).second;
          continue;
        }
        for (sim::SimFuncOp callee : edge.callees) {
          if (callee.isExternal() || callee.getBody().empty()) {
            changed |= writesPathDirect.insert(edge.caller).second;
            continue;
          }
          if (writesPathDirect.contains(callee))
            changed |= writesPathDirect.insert(edge.caller).second;
          auto foundFormals = writtenRefFormals.find(callee);
          if (foundFormals == writtenRefFormals.end())
            continue;
          for (unsigned formalIdx : foundFormals->second) {
            Value actual = getActualForFormal(edge, formalIdx);
            if (!actual)
              changed |= writesPathDirect.insert(edge.caller).second;
            else
              changed |= recordWriteTarget(edge.caller, actual);
          }
        }
      }
      if (hasImpureDPI) {
        bool anyExportWritesPath =
            llvm::any_of(dpiExports, [&](sim::SimFuncOp exp) {
              return writesPathDirect.contains(exp) ||
                     !writtenRefFormals[exp].empty();
            });
        if (anyExportWritesPath)
          for (sim::SimFuncOp caller : impureDPICallers)
            changed |= writesPathDirect.insert(caller).second;
      }
    }

    // Pass 3: remove activation marks from processes that cannot write any
    // procedural specify-path output.
    for (sim::SimFuncOp fn : functions) {
      if (writesPathDirect.contains(fn))
        continue;
      SmallVector<sim::SimProceduralPathMarkActivationOp> marks;
      fn.walk([&](sim::SimProceduralPathMarkActivationOp mark) {
        marks.push_back(mark);
      });
      for (auto mark : marks)
        mark.erase();
    }
  }
};

} // namespace
} // namespace talos
