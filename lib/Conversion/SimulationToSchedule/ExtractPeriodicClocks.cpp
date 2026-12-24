//===- ExtractPeriodicClocks.cpp - Normalize uniform delay processes
//-------===//

#include "talos/Analysis/ActivationControlFlow.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/ThreadObservationAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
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
};

// Preserve everything up to the first assignment of the regime, including its
// delay and any X-to-known edge (lrm-2023.txt:14756-14760, 18186-18196). From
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

void TalosSimExtractPeriodicClocksPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  bool readable = vpi == "read" && native::has<native::ReadableEvalState>(
                                       design->getParentOfType<ModuleOp>());
  if ((!readable && vpi != "off") || design.getComputeGraphAttr())
    return;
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
    if (function.isExternal() ||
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
  if (controlled)
    return;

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
    SmallVector<NamedAttribute> attrs{builder.getNamedAttr(
        "code_unit_id", builder.getI64IntegerAttr(codeUnit))};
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
    // Splitting the timing helper's RNG must not change the subsequent
    // source processes' initialization seeds (18.14.1).
    sim::SimRandomStateOp saved;
    if (readable)
      saved = sim::SimRandomStateOp::create(builder, loc,
                                            spawn.getOperands().front());
    sim::SimSpawnOp::create(builder, loc, tick.getSymNameAttr(),
                            ValueRange{spawn.getOperands().front(), ref},
                            ArrayAttr{}, ArrayAttr{});
    if (saved)
      sim::SimRandomSetStateOp::create(builder, loc,
                                       spawn.getOperands().front(),
                                       saved.getState(), saved.getIncrement());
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
}
} // namespace
} // namespace talos
