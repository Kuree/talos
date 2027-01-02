//===- ExtractPeriodicClocks.cpp - Normalize uniform delay processes
//-------===//

#include "SleepUnwrittenSamples.h"

#include "talos/Analysis/ActivationControlFlow.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/ThreadObservationAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Conversion/SimulationToSchedule/Utils.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/RegionUtils.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMEXTRACTPERIODICCLOCKSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {
/// How many operations the copies of the prefixes may add to one process and to
/// the design. A prefix without a loop adds none.
constexpr size_t maxProcessGrowth = 1u << 7;
constexpr size_t maxDesignGrowth = 1u << 12;

class TalosSimExtractPeriodicClocksPass final
    : public impl::TalosSimExtractPeriodicClocksPassBase<
          TalosSimExtractPeriodicClocksPass> {
public:
  using Base::Base;
  void runOnOperation() override;

private:
  void extractClocks(sim::SimDesignOp design, bool readable, bool writable);
};

// Preserve everything up to the first assignment of the regime, including its
// delay and any X-to-known edge (IEEE 1800-2023 9.4.2, 11.4.8). From
// there on, an exclusive variable alternates by inversion. A write from
// outside would break the equivalence, so the caller rules them out.
void normalizeClock(sim::SimFuncOp function, const analysis::ClockWave &wave) {
  sim::SimRefStoreOp first = wave.entry;
  Location loc = first.getLoc();
  Region &body = function.getBody();
  IRRewriter builder(function.getContext());
  // Lay the executed operations out in one line. Loops are unrolled, and each
  // branch goes where the abstract execution went.
  IRMapping mapping;
  Block *start = builder.createBlock(&body, body.end());
  auto mapArguments = [&](Block *target, OperandRange operands) {
    SmallVector<Value> values;
    for (Value operand : operands)
      values.push_back(mapping.lookupOrDefault(operand));
    mapping.map(target->getArguments(), values);
  };
  for (auto [op, successor] : wave.prefix) {
    if (auto branch = dyn_cast<cf::BranchOp>(op)) {
      mapArguments(branch.getDest(), branch.getDestOperands());
    } else if (auto branch = dyn_cast<cf::CondBranchOp>(op)) {
      if (successor == 0)
        mapArguments(branch.getTrueDest(), branch.getTrueDestOperands());
      else
        mapArguments(branch.getFalseDest(), branch.getFalseDestOperands());
    } else if (auto delay = dyn_cast<sim::SimSuspendDelayOp>(op)) {
      Block *resume = delay.getContinuation();
      SmallVector<Location> locations(resume->getNumArguments(), op->getLoc());
      OpBuilder::InsertPoint wait = builder.saveInsertionPoint();
      Block *next = builder.createBlock(&body, body.end(),
                                        resume->getArgumentTypes(), locations);
      builder.restoreInsertionPoint(wait);
      mapping.map(resume, next);
      builder.clone(*op, mapping);
      mapping.map(resume->getArguments(), next->getArguments());
      builder.setInsertionPointToEnd(next);
    } else {
      builder.clone(*op, mapping);
    }
  }

  Value reference = mapping.lookupOrDefault(wave.reference);
  Type type = first.getValue().getType();
  Block *prefixEnd = builder.getInsertionBlock();
  Block *wait = builder.createBlock(&body, body.end());
  Block *toggle = builder.createBlock(&body, body.end());
  builder.setInsertionPointToEnd(prefixEnd);
  cf::BranchOp::create(builder, loc, wait);
  builder.setInsertionPointToEnd(wait);
  Value delay = sim::SimTimeConstantOp::create(builder, loc, wave.highTime);
  if (wave.highTime != wave.lowTime) {
    Value low = sim::SimTimeConstantOp::create(builder, loc, wave.lowTime);
    Value level = sim::SimRefLoadOp::create(builder, loc, type, reference);
    if (!type.isInteger(1))
      level = sim::SimLogicIsTrueOp::create(builder, loc, level);
    delay = arith::SelectOp::create(builder, loc, level, delay, low);
  }
  sim::SimSuspendDelayOp::create(
      builder, loc, delay, schedule::TimingSiteAttr{}, ValueRange{},
      schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, toggle);
  builder.setInsertionPointToEnd(toggle);
  Value old = sim::SimRefLoadOp::create(builder, loc, type, reference);
  Value next;
  if (type.isInteger(1)) {
    Value one = arith::ConstantIntOp::create(builder, loc, 1, 1);
    next = arith::XOrIOp::create(builder, loc, old, one);
  } else {
    next = sim::SimLogicUnaryOp::create(builder, loc, type,
                                        sim::UnaryKind::BitNot, old);
  }
  sim::SimRefStoreOp::create(builder, loc, next, reference);
  cf::BranchOp::create(builder, loc, wait);

  // The arguments of the process stay with its entry block.
  Block *entry = &body.front();
  builder.splitBlock(entry, entry->begin());
  builder.setInsertionPointToEnd(entry);
  cf::BranchOp::create(builder, loc, start);
  (void)eraseUnreachableBlocks(builder, body);
  function.removeEffectSummaryAttr();
}

// Use the same physical writer analysis as native clock planning, before
// rewriting any body. When the first level is written at time zero, another
// initial store could still run after it, so require exclusivity there too.
// A first level that follows a delay only needs the later slots.
void normalizeClocks(
    sim::SimDesignOp design,
    ArrayRef<std::pair<sim::SimFuncOp, analysis::ClockWave>> candidates) {
  if (candidates.empty())
    return;
  ModuleOp module = design->getParentOfType<ModuleOp>();
  FailureOr<analysis::NativeStateLayoutAnalysis> layout;
  {
    // A failed optional layout proof leaves the original clock intact.
    // Backends that require a native layout diagnose it in their own pass.
    ScopedDiagnosticHandler quiet(design.getContext(),
                                  [](Diagnostic &) { return success(); });
    layout = analysis::NativeStateLayoutAnalysis::compute(module);
  }
  if (failed(layout))
    return;
  SmallVector<analysis::PeriodicClockSeed> seeds;
  SmallVector<const std::pair<sim::SimFuncOp, analysis::ClockWave> *> sources;
  for (const auto &candidate : candidates) {
    auto [function, wave] = candidate;
    auto clock = analysis::getPhysicalBit(function, wave.reference, *layout);
    if (!clock)
      continue;
    // The derivation took the other targets of the prefix for other variables.
    if (!llvm::all_of(wave.otherTargets, [&, function = function](Value ref) {
          auto low = analysis::getPhysicalBit(function, ref, *layout);
          auto width = sim::getPackedWidth(
              cast<sim::RefType>(ref.getType()).getElementType());
          return low && (low->first != clock->first ||
                         (width && (clock->second < low->second ||
                                    clock->second - low->second >= *width)));
        }))
      continue;
    seeds.push_back({*clock, function, wave.highTime + wave.lowTime});
    sources.push_back(&candidate);
  }
  if (seeds.empty())
    return;
  analysis::ClockInferenceAnalysis inference(module, *layout, seeds);
  for (auto [source, seed] : llvm::zip_equal(sources, seeds))
    if (source->second.dependsOnStartup
            ? inference.lookup(seed.bit).kind ==
                  analysis::ClockFact::Kind::Periodic
            : inference.getResult().exclusiveAfterStartup.contains(seed.bit))
      normalizeClock(source->first, source->second);
}

// IEEE 1800-2023 9.4.1-9.4.2: replace a positive constant delay only when
// each private clock edge resumes the source at that same simulation time.
// Cutting every delay edge must leave an acyclic CFG with no terminal paths.
// Thus every activation reaches its next delay, and the cadence cannot outlive
// the source process or run ahead of a source stuck in a zero-time loop.
bool hasUniformCadence(sim::SimFuncOp function,
                       SmallVectorImpl<sim::SimSuspendDelayOp> &delays) {
  uint64_t period = 0;
  bool hasClockWrite = false;
  DenseMap<Block *, unsigned> predecessors;
  for (Block &block : function.getBody()) {
    predecessors.try_emplace(&block, 0);
    for (Operation &operation : block) {
      if (operation.getNumRegions())
        return false;
      if (auto delay = dyn_cast<sim::SimSuspendDelayOp>(operation)) {
        auto constant =
            delay.getDelay().getDefiningOp<sim::SimTimeConstantOp>();
        if (!constant || !constant.getValue() ||
            (period && period != constant.getValue()) ||
            delay.getResumeRegionAttr() ||
            !delay.getContinuationOperands().empty() ||
            !delay.getContinuation()->hasOneUse())
          return false;
        period = constant.getValue();
        delays.push_back(delay);
        continue;
      }
      if (sim::isSuspensionOp(&operation))
        return false;
      if (isa<cf::BranchOp, cf::CondBranchOp>(operation))
        continue;
      Value written;
      if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
        written = store.getValue();
      } else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
        if (nba.getDelay() || nba.getClockingOutputAttr())
          return false;
        written = nba.getValue();
      } else if (!isa<sim::SimRefLoadOp, sim::SimNetReadOp>(operation) &&
                 (!isMemoryEffectFree(&operation) ||
                  operation.hasTrait<OpTrait::IsTerminator>())) {
        return false;
      }
      if (written) {
        auto logic = dyn_cast<sim::LogicType>(written.getType());
        hasClockWrite |=
            written.getType().isInteger(1) || (logic && logic.getWidth() == 1);
      }
    }
    if (!isa<sim::SimSuspendDelayOp>(block.getTerminator()))
      for (Block *successor : block.getSuccessors())
        ++predecessors[successor];
  }
  if (delays.empty() || !hasClockWrite)
    return false;
  SmallVector<Block *> ready;
  for (auto [block, count] : predecessors)
    if (!count)
      ready.push_back(block);
  unsigned visited = 0;
  while (!ready.empty()) {
    Block *block = ready.pop_back_val();
    ++visited;
    if (!isa<sim::SimSuspendDelayOp>(block->getTerminator()))
      for (Block *successor : block->getSuccessors())
        if (!--predecessors[successor])
          ready.push_back(successor);
  }
  return visited == predecessors.size();
}

/// Containers can be mutated in place through a loaded handle without a direct
/// store to the storage variable, so their Preponed snapshot cannot be
/// replaced with a plain load.
static bool holdsMutableContainers(Type type) {
  SmallVector<sim::ManagedHandleSlot, 2> slots;
  if (!sim::getManagedHandleSlots(type, slots))
    return true;
  return llvm::any_of(slots, [](const sim::ManagedHandleSlot &slot) {
    return (slot.kindMask &
            static_cast<uint32_t>(sim::ManagedHandleKind::Container)) != 0 &&
           slot.builtinKind == sim::ManagedBuiltinKind::None;
  });
}

// Replaces sampled reads that are guaranteed to match live storage with plain
// loads (IEEE 1800-2023 4.4.2.4, 16.5.1):
// 1. In a process woken at time-step entry (simulation.time_step.notify), any
//    variable with no blocking write later than time 0 still holds its
//    Preponed value.
// 2. Anywhere after root initialization, an unpacked aggregate in a static
//    variable with no writes at all (blocking, nonblocking, or opaque) always
//    holds its Preponed value, avoiding wide snapshot copies for unwritten
//    array/struct rows.
void readStepSamplesInPlace(sim::SimDesignOp design) {
  auto functions = design.getBody().front().getOps<sim::SimFuncOp>();
  sim::SimFuncOp root;
  DenseSet<uint64_t> steps;
  for (sim::SimFuncOp function : functions)
    if (function.getEntryKind() == sim::EntryKind::RootInitializer) {
      root = function;
      function.walk([&](sim::SimTimeStepNotifyOp notify) {
        if (auto step =
                notify.getStep().getDefiningOp<sim::SimContextStorageOp>())
          steps.insert(step.getId());
      });
    }

  SymbolTable symbols(design);
  DenseMap<StringAttr, unsigned> uses;
  if (auto all = SymbolTable::getSymbolUses(&design.getBody()))
    for (const SymbolTable::SymbolUse &use : *all)
      ++uses[use.getSymbolRef().getRootReference()];
  DenseSet<StringAttr> rootCalls, rootSpawns;
  if (root) {
    root.walk([&](Operation *op) {
      if (auto call = dyn_cast<sim::SimCallOp>(op))
        rootCalls.insert(call.getCalleeAttr().getAttr());
      else if (auto spawn = dyn_cast<sim::SimSpawnOp>(op))
        rootSpawns.insert(spawn.getCalleeAttr().getAttr());
    });
  }

  analysis::HandleDataflowAnalysis handles(design);
  auto getStorage = [](const analysis::HandleFacts &facts,
                       Value reference) -> std::optional<uint64_t> {
    auto fact = facts.find(reference);
    if (fact == facts.end() ||
        fact->second.resource != schedule::ComputeResourceKind::Storage)
      return std::nullopt;
    return fact->second.descriptor;
  };
  SmallVector<std::pair<sim::SimSampledReadOp, uint64_t>> stepReads;
  SmallVector<std::pair<sim::SimSampledReadOp, uint64_t>> unwrittenReads;
  DenseSet<uint64_t> stepSources;
  DenseSet<uint64_t> unwrittenSources;
  for (sim::SimFuncOp function : functions) {
    if (function.isExternal())
      continue;
    StringAttr name = function.getSymNameAttr();
    const bool isRootInit =
        function == root ||
        (uses.lookup(name) == 1 && rootCalls.contains(name));
    if (isRootInit)
      continue;
    bool hasSampledRead =
        function
            .walk([](sim::SimSampledReadOp) { return WalkResult::interrupt(); })
            .wasInterrupted();
    if (!hasSampledRead)
      continue;
    analysis::HandleFacts facts = handles.derive(function);
    bool isStepFirst =
        !steps.empty() &&
        sim::has<sim::metadata::ClockingEdgeSampler>(function) &&
        llvm::all_of(function.getBody(), [&](Block &block) {
          if (!sim::isSuspensionOp(block.getTerminator()))
            return true;
          auto wait = dyn_cast<sim::SimSuspendChangeOp>(block.getTerminator());
          auto step = wait ? getStorage(facts, wait.getWatched())
                           : std::optional<uint64_t>{};
          return step && steps.contains(*step);
        });
    function.walk([&](sim::SimSampledReadOp read) {
      if (!isa<sim::RefType>(read.getSource().getType()) ||
          holdsMutableContainers(read.getType()))
        return;
      if (std::optional<uint64_t> id = getStorage(facts, read.getSource())) {
        if (isStepFirst) {
          stepReads.push_back({read, *id});
          stepSources.insert(*id);
        }
        if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(
                read.getType())) {
          unwrittenReads.push_back({read, *id});
          unwrittenSources.insert(*id);
        }
      }
    });
  }
  if (stepReads.empty() && unwrittenReads.empty())
    return;

  // What only __talos_root calls runs before every process. A process that
  // only __talos_root creates runs up to its first wait at time 0.
  DenseMap<StringAttr, analysis::HandleFacts> calleeFacts;
  auto isRefLike = [](Type type) {
    return isa<sim::RefType, sim::ArgumentRefType, sim::ReferencePathType>(
        type);
  };
  for (sim::SimFuncOp function : functions) {
    if (stepSources.empty() && unwrittenSources.empty())
      break;
    StringAttr name = function.getSymNameAttr();
    const bool once = uses.lookup(name) == 1;
    if (function.isExternal() || function == root ||
        (once && rootCalls.contains(name)))
      continue;
    DenseSet<Block *> later;
    if (!stepSources.empty()) {
      SmallVector<Block *> pending;
      for (Block &block : function.getBody()) {
        if (!once || !rootSpawns.contains(name))
          pending.push_back(&block);
        else if (sim::isSuspensionOp(block.getTerminator()))
          llvm::append_range(pending, block.getSuccessors());
      }
      while (!pending.empty())
        if (Block *block = pending.pop_back_val(); later.insert(block).second)
          llvm::append_range(pending, block->getSuccessors());
    }

    analysis::HandleFacts facts = handles.derive(function);
    // A reference argument stands for what the callers pass, which counts as
    // written there.
    auto addWriteTo = [&](DenseSet<uint64_t> &target, Value reference) {
      if (target.empty())
        return;
      auto fact = facts.find(reference);
      if (fact == facts.end()) {
        target.clear();
      } else if (fact->second.descriptor) {
        target.erase(*fact->second.descriptor);
      } else if (fact->second.resource !=
                     schedule::ComputeResourceKind::Local &&
                 !fact->second.formal) {
        target.clear();
      }
    };
    auto addWrite = [&](Value reference, bool inLater, bool isNBA) {
      addWriteTo(unwrittenSources, reference);
      if (inLater && !isNBA)
        addWriteTo(stepSources, reference);
    };
    auto addArguments = [&](StringAttr calleeName, ValueRange operands,
                            unsigned firstArgument, bool inLater) {
      auto callee = symbols.lookup<sim::SimFuncOp>(calleeName);
      auto [formals, fresh] = calleeFacts.try_emplace(calleeName);
      if (fresh && callee && !callee.isExternal())
        formals->second = handles.derive(callee);
      for (auto [index, operand] : llvm::enumerate(operands)) {
        if (!isRefLike(operand.getType()))
          continue;
        const unsigned argument = index + firstArgument;
        if (callee && !callee.isExternal() &&
            argument < callee.getBody().front().getNumArguments() &&
            getStorage(formals->second,
                       callee.getBody().front().getArgument(argument)))
          continue;
        addWrite(operand, inLater, /*isNBA=*/false);
      }
    };
    function.walk([&](Operation *op) {
      if (stepSources.empty() && unwrittenSources.empty())
        return;
      const bool inLater =
          !stepSources.empty() &&
          later.contains(
              function.getBody().findAncestorBlockInRegion(*op->getBlock()));
      if (!inLater && unwrittenSources.empty())
        return;
      if (isa<sim::SimRefLoadOp, sim::SimSampledReadOp, sim::SimRefSubelementOp,
              sim::SimRefExtractOp, sim::SimRefArrayElementOp,
              sim::SimRefDynExtractOp, sim::SimSuspendChangeOp,
              sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
              sim::SimSuspendAnyOp, sim::SimSuspendObserveOp, cf::BranchOp,
              cf::CondBranchOp>(op))
        return;
      // Updates of nonblocking assignments follow the whole Active region
      // (4.4.2.4), so they invalidate arbitrary-region reads but not step-entry
      // reads.
      if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op))
        return addWrite(nba.getDestination(), inLater, /*isNBA=*/true);
      if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
        return addWrite(store.getReference(), inLater, /*isNBA=*/false);
      if (auto spawn = dyn_cast<sim::SimSpawnOp>(op))
        return addArguments(spawn.getCalleeAttr().getAttr(),
                            spawn.getOperands(), 0, inLater);
      if (auto call = dyn_cast<sim::SimCallOp>(op))
        return addArguments(call.getCalleeAttr().getAttr(), call.getOperands(),
                            0, inLater);
      if (auto bind = dyn_cast<sim::SimObserverBindOp>(op))
        return addArguments(bind.getEvaluatorAttr().getAttr(),
                            bind.getCaptures(), 1, inLater);
      for (Value operand : op->getOperands())
        if (isRefLike(operand.getType()))
          addWrite(operand, inLater, /*isNBA=*/false);
    });
  }

  DenseSet<Operation *> rewritten;
  auto replaceReads =
      [&](ArrayRef<std::pair<sim::SimSampledReadOp, uint64_t>> candidates,
          const DenseSet<uint64_t> &allowed) {
        for (auto [read, id] : candidates) {
          if (!allowed.contains(id) || !rewritten.insert(read).second)
            continue;
          auto function = read->getParentOfType<sim::SimFuncOp>();
          OpBuilder builder(read);
          Value value = sim::SimRefLoadOp::create(
              builder, read.getLoc(), read.getType(), read.getSource());
          read.replaceAllUsesWith(value);
          read.erase();
          function.removeEffectSummaryAttr();
        }
      };
  replaceReads(stepReads, stepSources);
  replaceReads(unwrittenReads, unwrittenSources);
}

void TalosSimExtractPeriodicClocksPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  bool readable = vpi == "read" && native::has<native::ReadableEvalState>(
                                       design->getParentOfType<ModuleOp>());
  // With --vpi=full a client can write any variable, a clock too, at any time
  // (IEEE 1800-2023 38.34). The clock processes then stay as they are, and
  // every sample is read from the snapshot of the time step.
  const bool writable = vpi == "full";
  if ((!readable && !writable && vpi != "off") || design.getComputeGraphAttr())
    return;
  extractClocks(design, readable, writable);
  if (writable)
    sleepUnwrittenSamples(design);
}

void TalosSimExtractPeriodicClocksPass::extractClocks(sim::SimDesignOp design,
                                                      bool readable,
                                                      bool writable) {
  // Copy forwarding may have removed the last reader of a history.
  // Eliminate it before converting it to NBA shift registers (4.3).
  if (vpi == "off" && design
                          .walk([](sim::SimTimeStepNotifyOp) {
                            return WalkResult::interrupt();
                          })
                          .wasInterrupted())
    simlowering::removeEffectFreeProcesses(design);
  bool controlled = false;
  DenseMap<StringAttr, SmallVector<sim::SimSpawnOp>> spawns;
  design.walk([&](Operation *operation) {
    controlled |=
        isa<sim::SimProcessControlOp, sim::SimControlDisableOp,
            sim::SimControlDisableSelectedOp, sim::SimDisableChildrenOp>(
            operation);
    if (auto spawn = dyn_cast<sim::SimSpawnOp>(operation))
      spawns[spawn.getCalleeAttr().getAttr()].push_back(spawn);
  });
  // A private cadence process has no source handle. Keep the original
  // delay topology when source threads can escape through a process object,
  // a waiting-process query, or a VPI call frame.
  if (readable && analysis::observesStartupWorkers(design))
    return;
  if (writable && !design
                       .walk([](sim::SimClockedSampleUpdateOp) {
                         return WalkResult::interrupt();
                       })
                       .wasInterrupted())
    return;
  uint64_t nextStorage = 0, nextCodeUnit = 1;
  DenseMap<uint64_t, uint64_t> scopes;
  for (auto declaration :
       design.getBody().front().getOps<sim::SimStorageDeclOp>())
    nextStorage = std::max(nextStorage, declaration.getId() + 1);
  for (auto declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
    scopes[declaration.getId()] = declaration.getScopeId();
  SymbolTable symbols(design);
  SmallVector<sim::SimFuncOp> functions(
      design.getBody().front().getOps<sim::SimFuncOp>());
  // A source that only its spawn names has one use.
  DenseMap<StringAttr, unsigned> uses;
  if (auto all = SymbolTable::getSymbolUses(&design.getBody()))
    for (const SymbolTable::SymbolUse &use : *all)
      ++uses[use.getSymbolRef().getRootReference()];
  struct Source {
    sim::SimFuncOp function;
    sim::SimSpawnOp spawn;
    uint64_t scope;
  };
  SmallVector<Source> sources;
  SmallVector<std::pair<sim::SimFuncOp, analysis::ClockWave>> waves;
  size_t growth = 0;
  std::optional<analysis::ControlActivationAnalysis> controls;
  for (sim::SimFuncOp function : functions) {
    if (writable || function.isExternal() ||
        (function.getEntryKind() != sim::EntryKind::Initial &&
         function.getEntryKind() != sim::EntryKind::Always) ||
        function.getDomain() != sim::ExecutionDomain::Design ||
        function.getHomeRegion() != sim::EventRegion::Active)
      continue;
    auto found = spawns.find(function.getSymNameAttr());
    if (found == spawns.end() || found->second.size() != 1)
      continue;
    sim::SimSpawnOp spawn = found->second.front();
    auto parent = spawn->getParentOfType<sim::SimFuncOp>();
    if (!parent || parent.getEntryKind() != sim::EntryKind::RootInitializer ||
        spawn->getBlock() != &parent.getBody().front() ||
        !spawn.getResult().use_empty())
      continue;
    Block &entry = function.getBody().front();
    if (!entry.getNumArguments() ||
        !isa<sim::ContextType>(entry.getArgument(0).getType()))
      continue;
    auto scope = scopes.find(function.getCodeUnitId().value_or(0));
    if (scope == scopes.end())
      continue;
    // In a testbench, a clock often stands in a named block. The block only
    // matters to a statement that disables it (IEEE 1800-2023 9.6.2).
    if (vpi == "off" &&
        !function.getBody().getOps<sim::SimControlEnterOp>().empty()) {
      if (!controls)
        controls.emplace(design);
      analysis::eraseUnobservableActivations(function, *controls);
    }
    // A source in the form of the generated loop stays as it is.
    if (analysis::matchPeriodicClock(function))
      continue;
    if (uses.lookup(function.getSymNameAttr()) != 1)
      continue;

    if (auto wave = analysis::deriveClockWave(function)) {
      size_t operations = 0;
      for (Block &block : function.getBody())
        operations += block.getOperations().size();
      size_t added = wave->prefix.size() - std::min(wave->prefix.size(),
                                                    operations);
      if (added <= maxProcessGrowth && added <= maxDesignGrowth - growth) {
        growth += added;
        waves.push_back({function, std::move(*wave)});
      }
    }
    sources.push_back({function, spawn, scope->second});
  }
  normalizeClocks(design, waves);
  // Another process that ends or suspends a clock acts on the clock itself,
  // but it would not reach a private timer (IEEE 1800-2023 9.6.2, 9.7).
  if (controlled && !writable)
    return readStepSamplesInPlace(design);

  for (auto [function, spawn, scope] : sources) {
    // A private timer serves the periodic work that is no clock by itself.
    SmallVector<sim::SimSuspendDelayOp> delays;
    if (analysis::matchPeriodicClock(function) ||
        !hasUniformCadence(function, delays))
      continue;
    Block &entry = function.getBody().front();
    Location loc = function.getLoc();
    OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
    Type bit = builder.getI1Type();
    Type referenceType = sim::RefType::get(design.getContext(), bit);
    uint64_t storage = nextStorage++;
    auto stateDeclaration = sim::SimStorageDeclOp::create(
        builder, loc, storage, scope, bit, sim::Lifetime::Design, StringAttr{},
        StringAttr{},
        schedule::ComputeObservabilityKindAttr::get(
            design.getContext(), schedule::ComputeObservabilityKind::Invisible),
        sim::VPITypeSemanticsAttr{});
    sim::set<sim::metadata::InternalState>(stateDeclaration,
                                           builder.getUnitAttr());
    while (scopes.contains(nextCodeUnit))
      ++nextCodeUnit;
    uint64_t codeUnit = nextCodeUnit++;
    std::string name = "__talos_periodic_tick_" + std::to_string(codeUnit);
    SmallVector<NamedAttribute> attrs{
        builder.getNamedAttr("code_unit_id",
                             builder.getI64IntegerAttr(codeUnit)),
        schedule::named<schedule::Field::DetachedRandom>(builder.getUnitAttr()),
        schedule::named<schedule::Field::NoRandomStream>(
            builder.getUnitAttr())};
    DictionaryAttr contextAttrs = builder.getDictionaryAttr(
        {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
            builder.getContext(), sim::CaptureKind::Context))});
    DictionaryAttr refAttrs = builder.getDictionaryAttr(
        {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
             builder.getContext(), sim::CaptureKind::Storage)),
         sim::named<sim::metadata::DescriptorId>(
             builder.getI64IntegerAttr(storage))});
    auto tick = sim::SimFuncOp::create(
        builder, loc, name,
        builder.getFunctionType({entry.getArgument(0).getType(), referenceType},
                                {}),
        sim::EntryKind::Always, attrs,
        ArrayRef<DictionaryAttr>{contextAttrs, refAttrs});
    symbols.insert(tick);
    SymbolTable::setSymbolVisibility(tick, SymbolTable::Visibility::Private);
    sim::SimCodeUnitDeclOp::create(
        builder, loc, codeUnit, scope, sim::EntryKind::Always,
        tick.getSymNameAttr(), StringAttr{}, builder.getUnitAttr());
    Block *tickEntry = &tick.getBody().front();
    auto *wait = new Block;
    auto *toggle = new Block;
    tick.getBody().push_back(wait);
    tick.getBody().push_back(toggle);
    builder.setInsertionPointToEnd(tickEntry);
    cf::BranchOp::create(builder, loc, wait);
    builder.setInsertionPointToEnd(wait);
    Value period = sim::SimTimeConstantOp::create(
        builder, loc,
        delays.front()
            .getDelay()
            .getDefiningOp<sim::SimTimeConstantOp>()
            .getValue());
    sim::SimSuspendDelayOp::create(
        builder, loc, period, delays.front().getTimingAttr(), ValueRange{},
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, toggle);
    builder.setInsertionPointToEnd(toggle);
    Value old =
        sim::SimRefLoadOp::create(builder, loc, bit, tickEntry->getArgument(1));
    Value one = arith::ConstantIntOp::create(builder, loc, 1, 1);
    Value next = arith::XOrIOp::create(builder, loc, old, one);
    sim::SimRefStoreOp::create(builder, loc, next, tickEntry->getArgument(1));
    cf::BranchOp::create(builder, loc, wait);

    // IEEE 1800-2023 4.5, 9.4.1: root initialization starts both actors at
    // the same simulation time. Source statements retain their order (4.6(a));
    // in particular, public clock NBAs still update in the NBA region (10.4.2).
    builder.setInsertionPoint(spawn);
    Value ref = sim::SimContextStorageOp::create(
        builder, loc, referenceType, spawn.getOperands().front(), storage);
    Value zero = arith::ConstantIntOp::create(builder, loc, 0, 1);
    sim::SimRefStoreOp::create(builder, loc, zero, ref);
    // A compiler-generated tick cannot draw or expose a process handle.
    // It consumes neither a source seed nor a stream number (18.14.1).
    sim::SimSpawnOp::create(builder, loc, tick.getSymNameAttr(),
                            ValueRange{spawn.getOperands().front(), ref},
                            ArrayAttr{}, ArrayAttr{});
    if (failed(function.insertArgument(entry.getNumArguments(), referenceType,
                                       refAttrs, loc))) {
      signalPassFailure();
      return;
    }
    Value watched = entry.getArguments().back();
    spawn.getOperandsMutable().append(ref);
    if (auto argAttrs = spawn.getArgAttrsAttr()) {
      SmallVector<Attribute> expanded(argAttrs.getValue());
      expanded.push_back(refAttrs);
      spawn.setArgAttrsAttr(builder.getArrayAttr(expanded));
    }
    for (auto delay : delays) {
      builder.setInsertionPoint(delay);
      auto wait = sim::SimSuspendEdgeOp::create(
          builder, delay.getLoc(), sim::EdgeKind::Both, watched, ValueRange{},
          delay.getSiteAttr(), sim::EventRegionAttr{}, delay.getContinuation());
      ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
          wait, builder.getUnitAttr());
      delay.erase();
    }
    ::talos::schedule::set<schedule::metadata::periodicControl>(
        function, builder.getUnitAttr());
    // The effect summary predates the new private subscription.
    function.removeEffectSummaryAttr();
  }

  // IEEE 1800-2023 16.5.1, 16.9.3: promote clocked samplers driven by a proven
  // periodic clock (which occurs at most once per time step, at the start of
  // the slot) into plain Active NBA shift registers so FuseClockedKernels and
  // the compiled periodic loop execute them as plain loop registers.
  auto promotePeriodicClockedSamplers = [&]() {
    ModuleOp module = design->getParentOfType<ModuleOp>();
    FailureOr<analysis::NativeStateLayoutAnalysis> layout;
    {
      ScopedDiagnosticHandler quiet(design.getContext(),
                                    [](Diagnostic &) { return success(); });
      layout = analysis::NativeStateLayoutAnalysis::compute(module);
    }
    if (failed(layout))
      return;

    SmallVector<analysis::PeriodicClockSeed> seeds;
    for (sim::SimFuncOp fn :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (auto pc = analysis::matchPeriodicClock(fn)) {
        if (auto bit =
                analysis::getPhysicalBit(fn, pc->store.getReference(), *layout))
          seeds.push_back(
              {*bit, fn.getOperation(), pc->highTime + pc->lowTime});
      }
    }
    if (seeds.empty())
      return;
    analysis::ClockInferenceAnalysis inference(module, *layout, seeds);

    auto resolveRootStorageID =
        [](Value v, sim::SimFuncOp fn) -> std::optional<uint64_t> {
      while (Operation *def = v.getDefiningOp()) {
        if (isa<sim::SimRefSubelementOp, sim::SimRefExtractOp,
                sim::SimRefArrayElementOp, sim::SimRefDynExtractOp>(def))
          v = def->getOperand(0);
        else
          break;
      }
      if (auto ctxStorage = v.getDefiningOp<sim::SimContextStorageOp>())
        return ctxStorage.getId();
      if (auto arg = dyn_cast<BlockArgument>(v)) {
        if (arg.getOwner() != &fn.getBody().front())
          return std::nullopt;
        DictionaryAttr attrs = fn.getArgAttrDict(arg.getArgNumber());
        auto kind = attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(attrs.get(
                                sim::metadata::CaptureKind::getNameStr()))
                          : sim::CaptureKindAttr{};
        auto desc = attrs ? attrs.getAs<IntegerAttr>(
                                sim::metadata::DescriptorId::getNameStr())
                          : IntegerAttr{};
        if (kind && desc && kind.getValue() == sim::CaptureKind::Storage)
          return desc.getValue().getZExtValue();
      }
      return std::nullopt;
    };

    auto isLocalAllocRef = [](Value v) -> bool {
      while (Operation *def = v.getDefiningOp()) {
        if (isa<sim::SimRefSubelementOp, sim::SimRefExtractOp,
                sim::SimRefArrayElementOp, sim::SimRefDynExtractOp>(def))
          v = def->getOperand(0);
        else
          return isa<sim::SimRefAllocOp>(def);
      }
      return false;
    };

    // Classify writes to every storage root. What __talos_root and the
    // functions that only it calls write, such as the initial values of static
    // variables, is written before any process runs (6.8).
    DenseSet<uint64_t> hasBlockingWrite;
    bool unknownBlockingWrite = writable;
    DenseSet<StringAttr> initializers;
    for (sim::SimFuncOp fn : design.getBody().front().getOps<sim::SimFuncOp>())
      if (fn.getEntryKind() == sim::EntryKind::RootInitializer)
        fn.walk([&](sim::SimCallOp call) {
          StringAttr callee = call.getCalleeAttr().getAttr();
          if (uses.lookup(callee) == 1)
            initializers.insert(callee);
        });
    for (sim::SimFuncOp fn :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (fn.isExternal() ||
          fn.getEntryKind() == sim::EntryKind::RootInitializer ||
          initializers.contains(fn.getSymNameAttr()))
        continue;
      fn.walk([&](Operation *op) {
        if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
          if (isLocalAllocRef(store.getReference()))
            return;
          if (auto id = resolveRootStorageID(store.getReference(), fn))
            hasBlockingWrite.insert(*id);
          else
            unknownBlockingWrite = true;
          return;
        }
        if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op)) {
          if (isLocalAllocRef(nba.getDestination()))
            return;
          if (!resolveRootStorageID(nba.getDestination(), fn))
            unknownBlockingWrite = true;
          return;
        }
        if (isa<sim::SimRefLoadOp, sim::SimSampledReadOp,
                sim::SimRefSubelementOp, sim::SimRefExtractOp,
                sim::SimRefArrayElementOp, sim::SimRefDynExtractOp,
                sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                sim::SimSuspendEdgeIffOp, sim::SimSuspendAnyOp,
                sim::SimSuspendObserveOp, sim::SimObserverBindOp,
                sim::SimSpawnOp, cf::BranchOp, cf::CondBranchOp>(op))
          return;
        if (auto call = dyn_cast<sim::SimCallOp>(op)) {
          if (auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
              callee && callee.getEntryKind() == sim::EntryKind::Observer)
            return;
        }
        for (Value operand : op->getOperands()) {
          if (isa<sim::RefType>(operand.getType())) {
            if (isLocalAllocRef(operand))
              continue;
            if (auto id = resolveRootStorageID(operand, fn))
              hasBlockingWrite.insert(*id);
            else
              unknownBlockingWrite = true;
          }
        }
      });
    }

    // Index all clocked sample reads by site ID across the design.
    DenseMap<uint64_t, SmallVector<sim::SimClockedSampleReadOp, 2>> readsByID;
    // The reports of the monitors that read each history (21.2.3).
    DenseMap<uint64_t, SmallVector<sim::SimMonitorReadOp, 1>> reportsByID;
    bool unknownReport = false;
    auto hasContext = [](Operation *op) {
      auto fn = op->getParentOfType<sim::SimFuncOp>();
      return fn && fn.getNumArguments() != 0 &&
             isa<sim::ContextType>(fn.getArgument(0).getType());
    };
    for (sim::SimFuncOp fn : design.getBody().front().getOps<sim::SimFuncOp>())
      fn.walk([&](Operation *op) {
        if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(op))
          readsByID[read.getId()].push_back(read);
        else if (auto report = dyn_cast<sim::SimMonitorReadOp>(op);
                 report && report.getKind() == sim::MonitorReadKind::Past &&
                 report.getSource().getType().isInteger(64)) {
          APInt id;
          if (matchPattern(report.getSource(), m_ConstantInt(&id)))
            reportsByID[id.getZExtValue()].push_back(report);
          else
            unknownReport = true;
        }
      });

    auto getShiftRegType = [](Type t) -> Type {
      if (auto real = dyn_cast<FloatType>(t))
        return IntegerType::get(t.getContext(), real.getWidth());
      if (sim::getPackedWidth(t))
        return t;
      return {};
    };

    auto isInlineablePureObserver = [&](auto &self, sim::SimFuncOp obsFn,
                                        unsigned depth) -> bool {
      if (!obsFn || obsFn.isExternal() || obsFn.getBody().empty() ||
          obsFn.getEntryKind() != sim::EntryKind::Observer || depth > 4)
        return false;
      auto ft = obsFn.getFunctionType();
      if (ft.getNumResults() != 1 || !ft.getResult(0).isInteger(1))
        return false;
      // Require an acyclic CFG (no back-edges).
      DenseSet<Block *> seen;
      for (Block &blk : obsFn.getBody()) {
        seen.insert(&blk);
        for (Operation &op : blk) {
          if (isa<cf::BranchOp, cf::CondBranchOp>(op)) {
            for (Block *succ : op.getSuccessors())
              if (seen.contains(succ))
                return false;
            continue;
          }
          if (isa<sim::SimReturnOp, sim::SimRefLoadOp, sim::SimNetReadOp,
                  sim::SimSampledReadOp>(op) ||
              isMemoryEffectFree(&op))
            continue;
          if (auto call = dyn_cast<sim::SimCallOp>(op)) {
            auto nested = symbols.lookup<sim::SimFuncOp>(call.getCallee());
            if (nested && self(self, nested, depth + 1))
              continue;
          }
          return false;
        }
      }
      return true;
    };

    auto inlinePureObserver = [&](auto &self, sim::SimFuncOp targetFn,
                                  sim::SimFuncOp obsFn, Value ctx,
                                  ValueRange captures, Block *&curBlock,
                                  Location loc) -> Value {
      IRMapping mapping;
      mapping.map(obsFn.getArgument(0), ctx);
      for (auto [idx, cap] : llvm::enumerate(captures))
        mapping.map(obsFn.getArgument(idx + 1), cap);

      auto inlineSingleBlock = [&](Block &srcBlock, Block *&dstBlock) -> Value {
        for (Operation &op : srcBlock) {
          if (auto ret = dyn_cast<sim::SimReturnOp>(op))
            return mapping.lookupOrDefault(ret.getOperand(0));
          if (auto call = dyn_cast<sim::SimCallOp>(op)) {
            auto nested = symbols.lookup<sim::SimFuncOp>(call.getCallee());
            SmallVector<Value> nestedCaps;
            for (Value arg : call.getOperands().drop_front())
              nestedCaps.push_back(mapping.lookupOrDefault(arg));
            Value res =
                self(self, targetFn, nested, ctx, nestedCaps, dstBlock, loc);
            mapping.map(call.getResult(0), res);
            continue;
          }
          OpBuilder b = OpBuilder::atBlockEnd(dstBlock);
          b.clone(op, mapping);
        }
        return {};
      };

      if (obsFn.getBody().getBlocks().size() == 1)
        return inlineSingleBlock(obsFn.getBody().front(), curBlock);

      SmallVector<Block *> clonedBlocks;
      for (Block &srcBlock : obsFn.getBody()) {
        Block *dst = new Block();
        for (BlockArgument arg : srcBlock.getArguments()) {
          if (&srcBlock == &obsFn.getBody().front())
            continue;
          BlockArgument newArg = dst->addArgument(arg.getType(), arg.getLoc());
          mapping.map(arg, newArg);
        }
        targetFn.getBody().push_back(dst);
        mapping.map(&srcBlock, dst);
        clonedBlocks.push_back(dst);
      }
      Block *joinBlock = new Block();
      joinBlock->addArgument(IntegerType::get(design.getContext(), 1), loc);
      targetFn.getBody().push_back(joinBlock);

      OpBuilder entryB = OpBuilder::atBlockEnd(curBlock);
      cf::BranchOp::create(entryB, loc, clonedBlocks.front());

      for (auto [srcBlock, dstBlock] :
           llvm::zip_equal(obsFn.getBody(), clonedBlocks)) {
        Block *cur = dstBlock;
        for (Operation &op : srcBlock) {
          if (auto ret = dyn_cast<sim::SimReturnOp>(op)) {
            OpBuilder b = OpBuilder::atBlockEnd(cur);
            cf::BranchOp::create(
                b, loc, joinBlock,
                ValueRange{mapping.lookupOrDefault(ret.getOperand(0))});
            continue;
          }
          if (auto call = dyn_cast<sim::SimCallOp>(op)) {
            auto nested = symbols.lookup<sim::SimFuncOp>(call.getCallee());
            SmallVector<Value> nestedCaps;
            for (Value arg : call.getOperands().drop_front())
              nestedCaps.push_back(mapping.lookupOrDefault(arg));
            Value res = self(self, targetFn, nested, ctx, nestedCaps, cur, loc);
            mapping.map(call.getResult(0), res);
            continue;
          }
          OpBuilder b = OpBuilder::atBlockEnd(cur);
          b.clone(op, mapping);
        }
      }
      curBlock = joinBlock;
      return joinBlock->getArgument(0);
    };

    // The clock edge that starts each run of a procedure in the Active region,
    // if the procedure waits for nothing else.
    auto getActiveClockEdge = [&](sim::SimFuncOp fn)
        -> std::optional<std::pair<analysis::ClockBit, sim::EdgeKind>> {
      auto kind = fn.getEntryKind();
      if (fn.isExternal() || fn.getHomeRegion() != sim::EventRegion::Active ||
          (kind != sim::EntryKind::Always && kind != sim::EntryKind::AlwaysFF))
        return std::nullopt;
      sim::SimSuspendEdgeOp wait;
      for (Block &block : fn.getBody()) {
        if (!sim::isSuspensionOp(block.getTerminator()))
          continue;
        if (wait ||
            !(wait = dyn_cast<sim::SimSuspendEdgeOp>(block.getTerminator())))
          return std::nullopt;
      }
      if (!wait || wait.getResumeRegion().value_or(sim::EventRegion::Active) !=
                       sim::EventRegion::Active)
        return std::nullopt;
      auto bit = analysis::getPhysicalBit(fn, wait.getWatched(), *layout);
      if (!bit)
        return std::nullopt;
      return std::pair{*bit, wait.getEdge()};
    };

    SmallVector<sim::SimFuncOp> allFuncs(
        design.getBody().front().getOps<sim::SimFuncOp>());

    for (sim::SimFuncOp sampler : allFuncs) {
      if (sampler.isExternal() || !sampler->hasAttr("internal") ||
          sampler.getEntryKind() != sim::EntryKind::Always ||
          sampler.getHomeRegion() != sim::EventRegion::Active ||
          sampler.getBody().empty())
        continue;
      auto spawnIt = spawns.find(sampler.getSymNameAttr());
      if (spawnIt == spawns.end() || spawnIt->second.size() != 1)
        continue;
      sim::SimSpawnOp samplerSpawn = spawnIt->second.front();
      auto spawnParent = samplerSpawn->getParentOfType<sim::SimFuncOp>();
      if (!spawnParent ||
          spawnParent.getEntryKind() != sim::EntryKind::RootInitializer ||
          !samplerSpawn.getResult().use_empty() ||
          uses.lookup(sampler.getSymNameAttr()) != 1)
        continue;

      SmallVector<sim::SimClockedSampleUpdateOp> updates;
      sampler.walk(
          [&](sim::SimClockedSampleUpdateOp u) { updates.push_back(u); });
      if (updates.empty())
        continue;

      SmallVector<Operation *> suspends;
      for (Block &blk : sampler.getBody())
        if (sim::isSuspensionOp(blk.getTerminator()))
          suspends.push_back(blk.getTerminator());
      if (suspends.size() != 1)
        continue;
      Operation *suspendOp = suspends.front();
      auto resumeAttr =
          suspendOp->getAttrOfType<sim::EventRegionAttr>("resume_region");
      if (!resumeAttr)
        continue;

      // A Postponed sampler on a proven periodic clock can use NBA
      // shift registers in the compiled loop.
      if (resumeAttr.getValue() != sim::EventRegion::Postponed ||
          sampler.getBody().getBlocks().size() != 3 || updates.size() > 16)
        continue;
      Block *waitBlock = suspendOp->getBlock();
      Block *sampleBlock = suspendOp->getSuccessor(0);
      auto sampleBranch = dyn_cast<cf::BranchOp>(sampleBlock->getTerminator());
      if (!sampleBranch || sampleBranch.getDest() != waitBlock ||
          !sampleBranch.getDestOperands().empty())
        continue;

      Value clkRef;
      sim::EdgeKind edge = sim::EdgeKind::Change;
      Value bareCondRef;
      sim::SimObserverBindOp condBind;
      SmallVector<FlatSymbolRefAttr, 2> evaluators;
      if (auto edgeOp = dyn_cast<sim::SimSuspendEdgeOp>(suspendOp)) {
        clkRef = edgeOp.getWatched();
        edge = edgeOp.getEdge();
      } else if (auto edgeIff = dyn_cast<sim::SimSuspendEdgeIffOp>(suspendOp)) {
        clkRef = edgeIff.getWatched();
        edge = edgeIff.getEdge();
        bareCondRef = edgeIff.getCondition();
      } else if (auto obs = dyn_cast<sim::SimSuspendObserveOp>(suspendOp)) {
        if (obs.getEdges().size() != 1 ||
            obs.getConditionIndices().size() != 1 ||
            obs.getConditionCount() > 1 || obs.getValues().size() < 2)
          continue;
        auto primaryBind =
            obs.getValues()[0].getDefiningOp<sim::SimObserverBindOp>();
        if (!primaryBind ||
            ::talos::schedule::has<::talos::schedule::Field::EventPrimary>(
                primaryBind) ||
            primaryBind.getCaptures().size() != 1)
          continue;
        auto primaryFn =
            symbols.lookup<sim::SimFuncOp>(primaryBind.getEvaluator());
        if (!primaryFn || primaryFn.isExternal() ||
            primaryFn.getBody().getBlocks().size() != 1)
          continue;
        Block &pBlk = primaryFn.getBody().front();
        if (pBlk.getOperations().size() != 2)
          continue;
        auto pLoad = dyn_cast<sim::SimRefLoadOp>(&pBlk.front());
        auto pRet = dyn_cast<sim::SimReturnOp>(pBlk.getTerminator());
        if (!pLoad || !pRet ||
            pLoad.getReference() != primaryFn.getArgument(1) ||
            pRet.getNumOperands() != 1 ||
            pRet.getOperand(0) != pLoad.getResult())
          continue;
        Type clkElem = cast<sim::RefType>(primaryFn.getArgument(1).getType())
                           .getElementType();
        auto clkLogic = dyn_cast<sim::LogicType>(clkElem);
        if (!clkElem.isInteger(1) && !(clkLogic && clkLogic.getWidth() == 1))
          continue;
        clkRef = primaryBind.getCaptures()[0];
        evaluators.push_back(primaryBind.getEvaluatorAttr());
        edge = static_cast<sim::EdgeKind>(obs.getEdges()[0]);
        if (obs.getConditionCount() == 1) {
          condBind =
              obs.getValues().back().getDefiningOp<sim::SimObserverBindOp>();
          if (!condBind)
            continue;
          auto condFn = symbols.lookup<sim::SimFuncOp>(condBind.getEvaluator());
          if (!isInlineablePureObserver(isInlineablePureObserver, condFn, 0))
            continue;
          evaluators.push_back(condBind.getEvaluatorAttr());
        }
      } else {
        continue;
      }

      if (!clkRef ||
          (edge != sim::EdgeKind::Posedge && edge != sim::EdgeKind::Negedge &&
           edge != sim::EdgeKind::Both && edge != sim::EdgeKind::Change))
        continue;
      auto clkBit = analysis::getPhysicalBit(sampler, clkRef, *layout);
      if (!clkBit ||
          inference.lookup(*clkBit).kind != analysis::ClockFact::Kind::Periodic)
        continue;

      // The rewrite replaces the wait and reads its gate behind it. So the
      // block of the wait may hold only what belongs to the wait: any other
      // read or write there would run in another region (4.4.2), and a value
      // that the wait passes on would be lost.
      auto belongsToWait = [&](Operation &op) {
        if (isa<sim::SimObserverBindOp>(op) || isMemoryEffectFree(&op))
          return true;
        auto call = dyn_cast<sim::SimCallOp>(op);
        return call && llvm::is_contained(evaluators, call.getCalleeAttr()) &&
               llvm::all_of(call->getUsers(),
                            [&](Operation *user) { return user == suspendOp; });
      };
      if (sampleBlock->getNumArguments() != 0 ||
          !llvm::all_of(waitBlock->without_terminator(), belongsToWait) ||
          llvm::any_of(updates, [&](sim::SimClockedSampleUpdateOp update) {
            return update->getBlock() != sampleBlock;
          }))
        continue;

      // Verify sampleBlock only contains pure/view ops, sampled_read,
      // clocked_sample_update, and its trailing branch to waitBlock.
      bool sampleClean = true;
      for (Operation &op : sampleBlock->without_terminator()) {
        // The loop takes the sample at the edge, so it must not read a current
        // value that the evaluation in the Postponed region reads.
        if (isa<sim::SimSampledReadOp, sim::SimClockedSampleUpdateOp>(op) ||
            isMemoryEffectFree(&op))
          continue;
        sampleClean = false;
        break;
      }
      if (!sampleClean)
        continue;

      // Verify all updates and all readers across the design are eligible. The
      // generic scheduler commits each register on its own, so there a long
      // shift costs more than the ring of the runtime.
      auto scheduler = schedule::get<schedule::Field::NativeScheduler>(
          design->getParentOfType<ModuleOp>());
      const uint64_t maxDepth =
          scheduler && scheduler.getValue() ==
                           schedule::NativeSchedulerMode::Generic
              ? 8
              : 16;
      bool allEligible = !unknownReport;
      DenseMap<uint64_t, std::pair<uint64_t, Type>> updateMeta;
      for (sim::SimClockedSampleUpdateOp u : updates) {
        uint64_t depth = u.getDepth();
        Type regType = getShiftRegType(u.getCurrent().getType());
        if (depth == 0 || depth > maxDepth || !regType) {
          allEligible = false;
          break;
        }
        auto [it, inserted] =
            updateMeta.try_emplace(u.getId(), std::pair{depth, regType});
        if (!inserted) {
          allEligible = false;
          break;
        }
        if (!llvm::all_of(reportsByID.lookup(u.getId()),
                          [&](sim::SimMonitorReadOp report) {
                            return report.getAge() < depth &&
                                   hasContext(report);
                          })) {
          allEligible = false;
          break;
        }
        for (sim::SimClockedSampleReadOp r : readsByID.lookup(u.getId())) {
          if (!r.getStrictlyPrior() || r.getAge() >= depth || !hasContext(r)) {
            allEligible = false;
            break;
          }
          Type readRegType = getShiftRegType(r.getResult().getType());
          if (readRegType != regType) {
            allEligible = false;
            break;
          }
        }
        if (!allEligible)
          break;
      }
      if (!allEligible)
        continue;

      // Allocate shift-register storages for each updated site ID.
      Location sloc = sampler.getLoc();
      OpBuilder declBuilder = OpBuilder::atBlockEnd(&design.getBody().front());
      DenseMap<uint64_t, SmallVector<uint64_t, 4>> shiftRegsByID;
      for (sim::SimClockedSampleUpdateOp u : updates) {
        uint64_t depth = u.getDepth();
        Type regType = updateMeta.at(u.getId()).second;
        auto &regs = shiftRegsByID[u.getId()];
        regs.reserve(depth);
        for (uint64_t k = 0; k != depth; ++k) {
          uint64_t regID = nextStorage++;
          auto decl = sim::SimStorageDeclOp::create(
              declBuilder, sloc, regID, uint64_t{0}, regType,
              sim::Lifetime::Design, StringAttr{}, StringAttr{},
              schedule::ComputeObservabilityKindAttr::get(
                  design.getContext(),
                  schedule::ComputeObservabilityKind::Invisible),
              sim::VPITypeSemanticsAttr{});
          sim::set<sim::metadata::InternalState>(decl,
                                                 declBuilder.getUnitAttr());
          regs.push_back(regID);
        }
      }

      // Rewrite waitBlock to plain Active SimSuspendEdgeOp(edge, clkRef). The
      // clock, the gate and its captures can be defined in that block, so its
      // other operations stay until the gate is built.
      SmallVector<Operation *> waitOps;
      for (Operation &op : waitBlock->without_terminator())
        waitOps.push_back(&op);
      {
        OpBuilder waitB = OpBuilder::atBlockEnd(waitBlock);
        sim::SimSuspendEdgeOp::create(waitB, sloc, edge, clkRef, ValueRange{},
                                      schedule::ContinuationSiteAttr{},
                                      sim::EventRegionAttr{}, sampleBlock);
      }
      suspendOp->erase();

      // If gated, split sampleBlock to evaluate the gate before updating.
      Block *doUpdateBlock = sampleBlock;
      Value samplerCtx = sampler.getArgument(0);
      if (bareCondRef || condBind) {
        doUpdateBlock = sampleBlock->splitBlock(sampleBlock->begin());
        Block *curCondBlock = sampleBlock;
        Value gateVal;
        if (bareCondRef) {
          OpBuilder b = OpBuilder::atBlockEnd(curCondBlock);
          Type condElem;
          Value loaded;
          if (auto net = dyn_cast<sim::NetType>(bareCondRef.getType())) {
            condElem = net.getElementType();
            loaded = sim::SimNetReadOp::create(b, sloc, condElem, bareCondRef);
          } else {
            condElem =
                cast<sim::RefType>(bareCondRef.getType()).getElementType();
            loaded = sim::SimRefLoadOp::create(b, sloc, condElem, bareCondRef);
          }
          if (condElem.isInteger(1)) {
            gateVal = loaded;
          } else if (auto intType = dyn_cast<IntegerType>(condElem)) {
            Value zero = arith::ConstantOp::create(
                b, sloc, intType, b.getIntegerAttr(intType, 0));
            gateVal = arith::CmpIOp::create(b, sloc, arith::CmpIPredicate::ne,
                                            loaded, zero);
          } else {
            gateVal = sim::SimLogicIsTrueOp::create(b, sloc, loaded);
          }
        } else {
          auto condFn = symbols.lookup<sim::SimFuncOp>(condBind.getEvaluator());
          gateVal = inlinePureObserver(inlinePureObserver, sampler, condFn,
                                       samplerCtx, condBind.getCaptures(),
                                       curCondBlock, sloc);
        }
        OpBuilder condB = OpBuilder::atBlockEnd(curCondBlock);
        cf::CondBranchOp::create(condB, sloc, gateVal, doUpdateBlock,
                                 ValueRange{}, waitBlock, ValueRange{});
      }
      for (Operation *op : llvm::reverse(waitOps))
        if (op->use_empty())
          op->erase();

      // Replace sampled reads of NBA-only / constant storages with plain loads.
      if (!unknownBlockingWrite) {
        SmallVector<sim::SimSampledReadOp> sampledReads;
        doUpdateBlock->walk(
            [&](sim::SimSampledReadOp sr) { sampledReads.push_back(sr); });
        for (sim::SimSampledReadOp sr : sampledReads) {
          if (!isa<sim::RefType>(sr.getSource().getType()) ||
              holdsMutableContainers(sr.getResult().getType()))
            continue;
          auto srcID = resolveRootStorageID(sr.getSource(), sampler);
          if (!srcID || hasBlockingWrite.contains(*srcID))
            continue;
          OpBuilder b(sr);
          Value load = sim::SimRefLoadOp::create(
              b, sr.getLoc(), sr.getResult().getType(), sr.getSource());
          sr.replaceAllUsesWith(load);
          sr.erase();
        }
      }

      // Helper: bind a newly allocated internal shift-register storage to a
      // function as an entry BlockArgument (appending to its root spawn so
      // ThreadSuspensionPass threads zero continuation operands and
      // FuseClockedKernels can fuse the sampler and readers), falling back to a
      // local SimContextStorageOp at the use point for non-process callees.
      auto bindStorageToFunc = [&](sim::SimFuncOp targetFn, uint64_t regID,
                                   Type regType,
                                   Operation *localInsertBefore) -> Value {
        Type refType = sim::RefType::get(design.getContext(), regType);
        auto spIt = spawns.find(targetFn.getSymNameAttr());
        if (spIt != spawns.end() && spIt->second.size() == 1 &&
            uses.lookup(targetFn.getSymNameAttr()) == 1) {
          sim::SimSpawnOp sp = spIt->second.front();
          auto spParent = sp->getParentOfType<sim::SimFuncOp>();
          if (spParent &&
              spParent.getEntryKind() == sim::EntryKind::RootInitializer) {
            OpBuilder spB(sp);
            DictionaryAttr refAttrs = spB.getDictionaryAttr(
                {sim::named<sim::metadata::CaptureKind>(
                     sim::CaptureKindAttr::get(design.getContext(),
                                               sim::CaptureKind::Storage)),
                 sim::named<sim::metadata::DescriptorId>(
                     spB.getI64IntegerAttr(regID))});
            Value rootRef = sim::SimContextStorageOp::create(
                spB, sp.getLoc(), refType, sp.getOperands().front(),
                spB.getI64IntegerAttr(regID));
            if (succeeded(targetFn.insertArgument(targetFn.getNumArguments(),
                                                  refType, refAttrs,
                                                  targetFn.getLoc()))) {
              sp.getOperandsMutable().append(rootRef);
              if (auto argAttrs = sp.getArgAttrsAttr()) {
                SmallVector<Attribute> expanded(argAttrs.getValue());
                expanded.push_back(refAttrs);
                sp.setArgAttrsAttr(spB.getArrayAttr(expanded));
              }
              return targetFn.getArguments().back();
            }
          }
        }
        OpBuilder localB(localInsertBefore);
        return sim::SimContextStorageOp::create(
            localB, localInsertBefore->getLoc(), refType,
            targetFn.getArgument(0), localB.getI64IntegerAttr(regID));
      };

      // Emit NBA shift-register updates for each SimClockedSampleUpdateOp.
      for (sim::SimClockedSampleUpdateOp u : updates) {
        const auto &regs = shiftRegsByID.at(u.getId());
        Type regType = updateMeta.at(u.getId()).second;
        SmallVector<Value, 4> regRefs;
        for (uint64_t regID : regs)
          regRefs.push_back(bindStorageToFunc(sampler, regID, regType, u));

        Value curVal = u.getCurrent();
        bool alwaysEnabled = false;
        if (auto c = u.getGate().getDefiningOp<arith::ConstantIntOp>())
          alwaysEnabled = c.value() != 0;

        Block *emitBlock = u->getBlock();
        Block *contBlock = nullptr;
        if (!alwaysEnabled) {
          contBlock = emitBlock->splitBlock(u->getNextNode());
          Block *pushBlock = new Block();
          sampler.getBody().push_back(pushBlock);
          OpBuilder brB(u);
          cf::CondBranchOp::create(brB, u.getLoc(), u.getGate(), pushBlock,
                                   ValueRange{}, contBlock, ValueRange{});
          emitBlock = pushBlock;
        }
        OpBuilder nbaB =
            alwaysEnabled ? OpBuilder(u) : OpBuilder::atBlockEnd(emitBlock);
        if (isa<FloatType>(curVal.getType()))
          curVal = arith::BitcastOp::create(nbaB, u.getLoc(), regType, curVal);
        // Emit all shift-stage reads before enqueueing NBAs so consecutive
        // sampled reads share one snapshot-plane lookup without intervening
        // NBA-queue calls.
        SmallVector<Value, 16> shiftedValues;
        shiftedValues.reserve(regRefs.size());
        shiftedValues.push_back(curVal);
        for (size_t k = 1; k < regRefs.size(); ++k) {
          // A client that writes the clock can make a second edge in a step.
          // Shifting the values from before the step counts it once (16.9.3).
          Value prev =
              writable
                  ? sim::SimSampledReadOp::create(nbaB, u.getLoc(), regType,
                                                  samplerCtx, regRefs[k - 1])
                        .getResult()
                  : sim::SimRefLoadOp::create(nbaB, u.getLoc(), regType,
                                              regRefs[k - 1])
                        .getResult();
          shiftedValues.push_back(prev);
        }
        for (size_t k = regRefs.size(); k-- > 0;)
          sim::SimNBAEnqueueOp::create(nbaB, u.getLoc(), shiftedValues[k],
                                       regRefs[k], Value{},
                                       schedule::NBASiteAttr{}, IntegerAttr{});
        if (contBlock)
          cf::BranchOp::create(nbaB, u.getLoc(), contBlock);
        u.erase();
      }
      sampler.removeEffectSummaryAttr();

      // Rewrite every reader of these site IDs across the design.
      auto isSameEdgePreNBAReader = [&](sim::SimFuncOp readerFn) {
        auto wake = writable ? std::nullopt : getActiveClockEdge(readerFn);
        return wake && wake->first == *clkBit && wake->second == edge;
      };

      DenseMap<std::pair<Operation *, uint64_t>, Value> readerRegRefs;
      DenseSet<Operation *> modifiedReaders;
      auto getRegRef = [&](Operation *user, uint64_t regID,
                           Type regType) -> Value {
        auto readerFn = user->getParentOfType<sim::SimFuncOp>();
        auto [it, inserted] =
            readerRegRefs.try_emplace({readerFn.getOperation(), regID});
        if (it->second)
          return it->second;
        Value bound = bindStorageToFunc(readerFn, regID, regType, user);
        if (inserted && isa<BlockArgument>(bound))
          it->second = bound;
        return bound;
      };
      for (const auto &[siteID, regs] : shiftRegsByID) {
        Type regType = updateMeta.at(siteID).second;
        // A register changes at the tick, and the past value that a monitor
        // reads in the next time step (16.9.3, 21.2.3).
        for (sim::SimMonitorReadOp report : reportsByID.lookup(siteID)) {
          Value regRef = getRegRef(report, regs[report.getAge()], regType);
          OpBuilder b(report);
          sim::SimMonitorReadOp::create(b, report.getLoc(),
                                        sim::MonitorReadKind::Delayed, regRef);
          modifiedReaders.insert(report->getParentOfType<sim::SimFuncOp>());
          report.erase();
        }
        for (sim::SimClockedSampleReadOp r : readsByID.lookup(siteID)) {
          auto readerFn = r->getParentOfType<sim::SimFuncOp>();
          Value regRef = getRegRef(r, regs[r.getAge()], regType);
          OpBuilder b(r);
          Value loaded;
          if (isSameEdgePreNBAReader(readerFn))
            loaded = sim::SimRefLoadOp::create(b, r.getLoc(), regType, regRef);
          else
            loaded = sim::SimSampledReadOp::create(
                b, r.getLoc(), regType, readerFn.getArgument(0), regRef);
          if (loaded.getType() != r.getResult().getType() &&
              isa<FloatType>(r.getResult().getType()))
            loaded = arith::BitcastOp::create(b, r.getLoc(),
                                              r.getResult().getType(), loaded);
          r.replaceAllUsesWith(loaded);
          r.erase();
          modifiedReaders.insert(readerFn.getOperation());
        }
      }
      for (Operation *readerOp : modifiedReaders)
        cast<sim::SimFuncOp>(readerOp).removeEffectSummaryAttr();
    }

    // IEEE 1800-2023 4.4.2.4, 16.5.1: a procedure that a periodic clock starts
    // runs before the first NBA region of the time step. What only nonblocking
    // assignments write still has its sampled value there.
    if (unknownBlockingWrite)
      return;
    for (sim::SimFuncOp fn : allFuncs) {
      SmallVector<sim::SimSampledReadOp> reads;
      auto wake = getActiveClockEdge(fn);
      if (!wake || inference.lookup(wake->first).kind !=
                       analysis::ClockFact::Kind::Periodic)
        continue;
      fn.walk([&](sim::SimSampledReadOp read) {
        if (!isa<sim::RefType>(read.getSource().getType()) ||
            holdsMutableContainers(read.getType()))
          return;
        auto id = resolveRootStorageID(read.getSource(), fn);
        if (id && !hasBlockingWrite.contains(*id))
          reads.push_back(read);
      });
      for (sim::SimSampledReadOp read : reads) {
        OpBuilder builder(read);
        Value load = sim::SimRefLoadOp::create(
            builder, read.getLoc(), read.getType(), read.getSource());
        read.replaceAllUsesWith(load);
        read.erase();
      }
      if (!reads.empty())
        fn.removeEffectSummaryAttr();
    }
  };
  promotePeriodicClockedSamplers();
  if (writable)
    return;
  // The promotion turns histories into variables that only nonblocking
  // assignments write.
  readStepSamplesInPlace(design);
}
} // namespace
} // namespace talos
