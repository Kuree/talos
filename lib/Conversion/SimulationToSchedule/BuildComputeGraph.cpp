//===- BuildComputeGraph.cpp - Attach the derived schedule ---------------===//
//
// The executable simulation CFG remains the source of truth. This pass runs
// the shared late analysis and writes its result onto the design as compiler
// metadata: descriptor-range summaries, fixed static sites, fragment ABI
// records, and the derived event-region graph.
//
//===----------------------------------------------------------------------===//

#include "talos/Conversion/SimulationToSchedule/ComputeGraph.h"
#include "talos/Conversion/SimulationToSchedule/Utils.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Conversion/SimulationToSchedule.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/VerifyPostponedChanges.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/SetVector.h"

#include <limits>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMBUILDCOMPUTEGRAPHPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

class TalosSimBuildComputeGraphPass
    : public impl::TalosSimBuildComputeGraphPassBase<
          TalosSimBuildComputeGraphPass> {
public:
  TalosSimBuildComputeGraphPass() = default;
  explicit TalosSimBuildComputeGraphPass(
      TalosSimBuildComputeGraphPassOptions options,
      bool reuseKnownCurrentGraph = false)
      : Base(std::move(options)),
        reuseKnownCurrentGraph(reuseKnownCurrentGraph) {}
  TalosSimBuildComputeGraphPass(const TalosSimBuildComputeGraphPass &other)
      : Base(other), reuseKnownCurrentGraph(other.reuseKnownCurrentGraph) {}
  void runOnOperation() override;

private:
  bool reuseKnownCurrentGraph = false;
};

static bool isProceduralProcess(sim::EntryKind kind) {
  return kind == sim::EntryKind::Initial || kind == sim::EntryKind::Final ||
         kind == sim::EntryKind::Always || kind == sim::EntryKind::AlwaysComb ||
         kind == sim::EntryKind::AlwaysFF ||
         kind == sim::EntryKind::AlwaysLatch || kind == sim::EntryKind::Fork;
}

// A dynamic selector can reach any bit of its last static parent. The
// handle analysis retains that interval (IEEE 1800-2023 6.5, 11.5.3).
static bool writesOverlap(schedule::ComputeEffectAttr lhs,
                          schedule::ComputeEffectAttr rhs) {
  constexpr uint64_t maximum = std::numeric_limits<uint64_t>::max();
  if (lhs.getLow() > maximum - lhs.getWidth() ||
      rhs.getLow() > maximum - rhs.getWidth())
    return true;
  return lhs.getLow() < rhs.getLow() + rhs.getWidth() &&
         rhs.getLow() < lhs.getLow() + lhs.getWidth();
}

struct DescriptorWrite {
  sim::SimFuncOp function;
  schedule::ComputeEffectAttr effect;
};

// The startup copy and the kernel run the same source assignment (6.5).
static bool isStartupCopy(sim::SimFuncOp copy, sim::SimFuncOp kernel) {
  auto owner = schedule::get<schedule::Field::EvalSourceOwner>(copy);
  auto members = schedule::get<schedule::Field::EvalSourceOwners>(kernel);
  return owner && members && llvm::is_contained(members, owner);
}

/// The first write in `candidates` from another process that reaches bits in
/// common with `write`. Callers pass the writes that precede `write`, so the
/// conflict is always reported on the later of the two.
static std::optional<DescriptorWrite>
findOverlap(ArrayRef<DescriptorWrite> candidates,
            const DescriptorWrite &write) {
  for (const DescriptorWrite &candidate : candidates)
    if (candidate.function != write.function &&
        writesOverlap(candidate.effect, write.effect) &&
        !isStartupCopy(candidate.function, write.function) &&
        !isStartupCopy(write.function, candidate.function))
      return candidate;
  return std::nullopt;
}

/// Whether a storage effect is the lvalue driven by a continuous assignment,
/// rather than a procedural side effect of a function invoked by its RHS.
/// Prepared code units identify their assignment targets with LValueOnly
/// bindings. Retain the conservative legacy behavior when transient binding
/// metadata is absent, which also keeps hand-authored validation IR useful.
static bool isContinuousTarget(sim::SimFuncOp function,
                               schedule::ComputeEffectAttr effect) {
  ArrayAttr bindings = sim::get<sim::metadata::Bindings>(function);
  if (!bindings)
    return true;
  for (Attribute attribute : bindings) {
    auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
    if (!binding || binding.getKind() != sim::UnitArgumentKind::LValueOnly ||
        binding.getArgument() >= function.getNumArguments())
      continue;
    auto descriptor = function.getArgAttrOfType<IntegerAttr>(
        binding.getArgument(), sim::metadata::DescriptorId::getNameStr());
    if (descriptor &&
        descriptor.getValue().getZExtValue() == effect.getDescriptor())
      return true;
  }
  return false;
}

static bool isStorageWrite(schedule::ComputeEffectAttr effect) {
  return effect.getResource() == schedule::ComputeResourceKind::Storage &&
         effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
         (effect.getEffect() == schedule::ComputeEffectKind::Write ||
          effect.getEffect() == schedule::ComputeEffectKind::NBA);
}

static LogicalResult
verifyVariableWriters(sim::SimDesignOp design,
                      const simlowering::ComputeGraphResult &derived) {
  llvm::MapVector<uint64_t, SmallVector<DescriptorWrite>> continuousWrites;
  llvm::MapVector<uint64_t, SmallVector<DescriptorWrite>> proceduralWrites;

  for (auto [operation, summary] : derived.effectSummaries) {
    auto function = cast<sim::SimFuncOp>(operation);
    // IEEE 1801 corruption is an implicit power effect, rather than an
    // additional HDL continuous/procedural assignment to the same variable.
    // Keep its effects in the graph; only HDL driver-legality checking skips
    // it.
    if (sim::has<sim::metadata::PowerMonitor>(function))
      continue;
    bool continuous = function.getEntryKind() == sim::EntryKind::Continuous;
    bool procedural = isProceduralProcess(function.getEntryKind());
    if (!continuous && !procedural)
      continue;
    // A scheduled assignment explicitly identifies its outputs. Its other
    // writes are side effects, even if a net binding has the same numeric ID.
    bool scheduled =
        continuous &&
        llvm::any_of(
            summary.getAsRange<schedule::ComputeEffectAttr>(), [](auto effect) {
              return effect.getDeferred() &&
                     (effect.getEffect() ==
                          schedule::ComputeEffectKind::Write ||
                      effect.getEffect() == schedule::ComputeEffectKind::Drive);
            });
    for (Attribute attribute : summary) {
      auto effect = cast<schedule::ComputeEffectAttr>(attribute);
      if (!isStorageWrite(effect))
        continue;
      if (scheduled ? !effect.getDeferred()
                    : continuous && !isContinuousTarget(function, effect))
        continue;
      auto &writes = continuous ? continuousWrites[effect.getDescriptor()]
                                : proceduralWrites[effect.getDescriptor()];
      writes.push_back({function, effect});
    }
  }

  llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> storageByID;
  for (sim::SimStorageDeclOp storage :
       design.getBody().front().getOps<sim::SimStorageDeclOp>())
    storageByID[storage.getId()] = storage;
  auto storageName = [&](uint64_t descriptor) {
    sim::SimStorageDeclOp storage = storageByID.lookup(descriptor);
    if (storage && storage.getHierarchicalName())
      return storage.getHierarchicalName()->str();
    return (Twine("storage descriptor ") + Twine(descriptor)).str();
  };

  // The ordinary scheduling summary merges adjacent writes, including
  // force/release. Only a potential conflict needs the exact assignment
  // ranges, with overrides excluded before ranges are merged.
  std::optional<llvm::MapVector<Operation *, ArrayAttr>> assignments;
  bool invalid = false;
  for (auto &[descriptor, continuous] : continuousWrites) {
    // A subroutine's own storage is written by whichever processes call it,
    // and those calls are not drivers of a design variable.
    if (sim::SimStorageDeclOp storage = storageByID.lookup(descriptor);
        storage && sim::has<sim::metadata::SubroutineStorage>(storage))
      continue;
    for (auto [index, write] : llvm::enumerate(continuous)) {
      std::optional<DescriptorWrite> earlier =
          findOverlap(ArrayRef(continuous).take_front(index), write);
      if (!earlier)
        continue;
      write.function.emitOpError()
          << "variable '" << storageName(descriptor)
          << "' is driven by multiple continuous assignments";
      earlier->function.emitRemark("first continuous assignment is here");
      invalid = true;
      break;
    }
    auto procedural = proceduralWrites.find(descriptor);
    if (procedural == proceduralWrites.end())
      continue;
    for (DescriptorWrite &write : procedural->second) {
      std::optional<DescriptorWrite> conflict = findOverlap(continuous, write);
      if (conflict && conflict->effect.getDeferred()) {
        if (!assignments)
          assignments = simlowering::deriveAssignmentEffects(design);
        auto summary = assignments->lookup(write.function.getOperation());
        conflict.reset();
        for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
          if (!isStorageWrite(effect) || effect.getDescriptor() != descriptor)
            continue;
          conflict = findOverlap(continuous, {write.function, effect});
          if (conflict)
            break;
        }
      }
      if (!conflict)
        continue;
      write.function.emitOpError()
          << "variable '" << storageName(descriptor)
          << "' is written by both continuous and procedural assignments";
      conflict->function.emitRemark("continuous assignment is here");
      invalid = true;
      break;
    }
  }
  return failure(invalid);
}

/// Generated eval bodies name the continuation they resume, and source owners
/// name continuations of their actors, by continuation site. A rebuild
/// numbers sites after the new graph's fragments, so carry each recorded name
/// to the new number of the same suspension. A name whose suspension is gone
/// still denotes the one remaining continuation of its actor, if there is one;
/// otherwise, and where suspensions sharing a name now have different numbers,
/// a source owner is dropped and an eval body names continuation -1, so
/// neither can name another wait of its actor.
static void renumberEvalContinuations(
    sim::SimDesignOp design,
    const llvm::MapVector<Operation *, schedule::ContinuationSiteAttr>
        &continuations) {
  using Key = std::pair<uint64_t, uint32_t>;
  // Nullopt where suspensions sharing a name now have different numbers.
  DenseMap<Key, std::optional<uint32_t>> renumbered;
  DenseMap<uint64_t, llvm::SmallSetVector<uint32_t, 2>> current;
  for (auto [operation, site] : continuations) {
    auto function = operation->getParentOfType<sim::SimFuncOp>();
    IntegerAttr codeUnit = function ? function.getCodeUnitIdAttr() : nullptr;
    if (!codeUnit)
      continue;
    current[codeUnit.getUInt()].insert(site.getId());
    if (schedule::ContinuationSiteAttr previous =
            simlowering::getContinuationSite(operation)) {
      auto [entry, inserted] = renumbered.try_emplace(
          Key{codeUnit.getUInt(), previous.getId()}, site.getId());
      if (!inserted && entry->second != site.getId())
        entry->second = std::nullopt;
    }
  }
  auto renumber = [&](uint64_t codeUnit,
                      uint32_t continuation) -> std::optional<uint32_t> {
    if (auto found = renumbered.find(Key{codeUnit, continuation});
        found != renumbered.end())
      return found->second;
    auto sites = current.find(codeUnit);
    // Not an actor of this graph: nothing can be confused with the name.
    if (sites == current.end())
      return continuation;
    if (sites->second.size() == 1)
      return sites->second.front();
    return std::nullopt;
  };

  MLIRContext *context = design.getContext();
  SymbolTable symbols(design);
  unsigned lost = 0;
  // The owner `attribute` names after the rebuild: itself, renumbered, or
  // none once its continuation is gone.
  auto renumberOwner = [&](Attribute attribute) -> Attribute {
    auto owner = dyn_cast<schedule::SourceOwnerAttr>(attribute);
    IntegerAttr codeUnit = owner ? owner.getCodeUnit() : nullptr;
    IntegerAttr continuation = owner ? owner.getContinuation() : nullptr;
    if (!codeUnit || !continuation || codeUnit.getInt() < 0 ||
        continuation.getInt() <= 0 ||
        continuation.getUInt() > std::numeric_limits<uint32_t>::max())
      return attribute;
    std::optional<uint32_t> next =
        renumber(codeUnit.getUInt(), continuation.getUInt());
    lost += !next;
    if (!next)
      return {};
    return schedule::SourceOwnerAttr::get(
        context, codeUnit, IntegerAttr::get(continuation.getType(), *next));
  };
  design.walk([&](Operation *operation) {
    if (auto owner = schedule::get<schedule::Field::EvalSourceOwner>(operation)) {
      if (Attribute next = renumberOwner(owner))
        schedule::set<schedule::Field::EvalSourceOwner>(
            operation, cast<schedule::SourceOwnerAttr>(next));
      else
        schedule::remove<schedule::Field::EvalSourceOwner>(operation);
    }
    auto function = dyn_cast<sim::SimFuncOp>(operation);
    ArrayAttr owners =
        function ? schedule::get<schedule::Field::EvalSourceOwners>(function)
                 : ArrayAttr{};
    if (!owners)
      return;
    SmallVector<Attribute> updated;
    for (Attribute attribute : owners)
      if (Attribute next = renumberOwner(attribute))
        updated.push_back(next);
    if (updated.empty())
      schedule::remove<schedule::Field::EvalSourceOwners>(function);
    else if (updated != owners.getValue())
      schedule::set<schedule::Field::EvalSourceOwners>(
          function, ArrayAttr::get(context, updated));
  });
  // An eval body resumes at a continuation of the actor that names it.
  auto renumberBody = [&](sim::SimFuncOp actor, FlatSymbolRefAttr name) {
    auto body = name ? symbols.lookup<sim::SimFuncOp>(name.getValue())
                     : sim::SimFuncOp{};
    IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
    IntegerAttr continuation =
        body ? schedule::get<schedule::Field::EvalContinuation>(body)
             : IntegerAttr{};
    if (!codeUnit || !continuation || continuation.getInt() <= 0 ||
        continuation.getUInt() > std::numeric_limits<uint32_t>::max())
      return;
    std::optional<uint32_t> next =
        renumber(codeUnit.getUInt(), continuation.getUInt());
    int64_t value = next ? int64_t(*next) : -1;
    lost += !next;
    if (value == continuation.getInt())
      return;
    schedule::set<schedule::Field::EvalContinuation>(
        body, IntegerAttr::get(continuation.getType(), value));
    // Its exits that rearm the wait name the same continuation.
    body.walk([&](sim::SimReturnOp exit) {
      IntegerAttr rearm =
          schedule::get<schedule::Field::EvalRearmContinuation>(exit);
      if (!rearm || rearm.getInt() != continuation.getInt())
        return;
      if (next)
        schedule::set<schedule::Field::EvalRearmContinuation>(
            exit, IntegerAttr::get(rearm.getType(), *next));
      else
        schedule::remove<schedule::Field::EvalRearmContinuation>(exit);
    });
  };
  for (auto actor : design.getBody().front().getOps<sim::SimFuncOp>()) {
    renumberBody(actor, schedule::get<schedule::Field::EvalBody>(actor));
    if (ArrayAttr bodies =
            schedule::get<schedule::Field::EvalHandoffBodies>(actor))
      for (Attribute body : bodies)
        renumberBody(actor, dyn_cast<FlatSymbolRefAttr>(body));
  }
  if (lost && native::has<native::DebugTiming>(
                  design->getParentOfType<ModuleOp>()))
    llvm::errs() << "talos eval continuations lost on rebuild: " << lost
                 << '\n';
}

void TalosSimBuildComputeGraphPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();

  simlowering::ComputeGraphOptions options;
  options.workers = workers;
  std::optional<schedule::ComputeVPIMode> vpiMode =
      schedule::symbolizeComputeVPIMode(vpi);
  if (!vpiMode) {
    design.emitOpError("VPI mode must be off, read, or full");
    return signalPassFailure();
  }
  options.vpi = *vpiMode;
  // Simulation IR can enter the compiler here (IEEE 1800-2023 4.4.2.9).
  if (failed(sim::verifyPostponedChanges(design)))
    return signalPassFailure();
  // Earlier passes may have removed a root's last stores (write-only state,
  // IEEE 1800-2023 4.3) and left processes that only read and wait. They are
  // no actors and no observers; erase them before describing the design, and
  // never reuse a graph that still names them.
  bool pruned = pruneEffectFree && *vpiMode == schedule::ComputeVPIMode::Off &&
                simlowering::removeEffectFreeProcesses(design) != 0;
  if (reuseKnownCurrentGraph && !pruned) {
    schedule::ComputeGraphAttr graph = schedule::getComputeGraph(design);
    if (graph && graph.getWorkers() == options.workers &&
        graph.getVpi() == options.vpi) {
      if (failed(simlowering::validateComputeGraphStructure(design, graph)))
        signalPassFailure();
      return;
    }
  }
  FailureOr<simlowering::ComputeGraphResult> derived =
      simlowering::deriveComputeGraph(design, options);
  if (failed(derived))
    return signalPassFailure();
  if (failed(verifyVariableWriters(design, *derived)))
    return signalPassFailure();

  for (auto [function, summary] : derived->effectSummaries)
    cast<sim::SimFuncOp>(function).setEffectSummaryAttr(summary);
  analysis::DPIEffectAnalysis::record(design);
  for (auto [function, abi] : derived->fragmentAbis)
    cast<sim::SimFuncOp>(function).setFragmentAbiAttr(abi);
  renumberEvalContinuations(design, derived->continuations);
  for (auto [operation, site] : derived->continuations)
    simlowering::setContinuationSite(operation, site);
  for (auto [operation, timing] : derived->timings)
    cast<sim::SimSuspendDelayOp>(operation).setTimingAttr(timing);
  for (auto [operation, site] : derived->nbaSites)
    cast<sim::SimNBAEnqueueOp>(operation).setSiteAttr(site);
  for (auto [operation, site] : derived->eventSites)
    cast<sim::SimEventTriggerOp>(operation).setSiteAttr(site);

  for (sim::SimStorageDeclOp storage :
       design.getBody().front().getOps<sim::SimStorageDeclOp>())
    storage.setObservability(derived->observabilityOf(storage));
  for (sim::SimNetDeclOp net :
       design.getBody().front().getOps<sim::SimNetDeclOp>())
    net.setObservability(derived->observabilityOf(net));

  design.setComputeGraphAttr(derived->graph);
}

} // namespace

std::unique_ptr<mlir::Pass> createTalosSimBuildCurrentComputeGraphPass(
    TalosSimBuildComputeGraphPassOptions options) {
  return std::make_unique<TalosSimBuildComputeGraphPass>(std::move(options),
                                                         true);
}
} // namespace talos
