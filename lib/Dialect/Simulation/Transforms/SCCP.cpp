//===- SCCP.cpp - Threaded interprocedural simulation SCCP ---------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/FoldUtils.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <set>
#include <vector>

using namespace mlir;
using namespace mlir::dataflow;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMSCCPPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

namespace sim = ::talos::sim;

using BoundaryFact = ConstantValue;

/// SCCP's uninitialized value is the optimistic bottom boundary fact and its
/// initialized null attribute is the pessimistic unknown fact. Keeping MLIR's
/// lattice value intact also preserves the dialect that must materialize an
/// exact constant.
static BoundaryFact getUnknownFact() {
  return BoundaryFact::getUnknownConstant();
}

static bool mergeFact(BoundaryFact &destination,
                      const BoundaryFact &contribution) {
  BoundaryFact joined = BoundaryFact::join(destination, contribution);
  if (joined == destination)
    return false;
  destination = joined;
  return true;
}

/// A non-interprocedural SCCP analysis whose only deviation from MLIR's stock
/// transfer functions is the boundary state supplied by the design scheduler.
class BoundarySparseConstantPropagation : public SparseConstantPropagation {
public:
  BoundarySparseConstantPropagation(DataFlowSolver &solver,
                                    DenseMap<Value, BoundaryFact> boundarySeeds)
      : SparseConstantPropagation(solver),
        boundarySeeds(std::move(boundarySeeds)) {}

  void setToEntryState(Lattice<ConstantValue> *lattice) override {
    auto found = boundarySeeds.find(lattice->getAnchor());
    if (found == boundarySeeds.end()) {
      SparseConstantPropagation::setToEntryState(lattice);
      return;
    }

    // An uninitialized seed deliberately remains at bottom. The design-level
    // fixed point will either discover a contribution or turn it into unknown
    // before the final rewriting solve.
    if (found->second.isUninitialized())
      return;
    propagateIfChanged(lattice, lattice->join(found->second));
  }

private:
  DenseMap<Value, BoundaryFact> boundarySeeds;
};

enum class BoundarySiteKind { Call, Spawn, Return };

struct BoundarySite {
  Operation *operation = nullptr;
  BoundarySiteKind kind = BoundarySiteKind::Return;
  std::optional<unsigned> callee;
};

struct FunctionInfo {
  sim::SimFuncOp function;
  std::string symbol;
  unsigned irOrder = 0;
  SmallVector<BoundaryFact> arguments;
  SmallVector<BoundaryFact> results;
  SmallVector<BoundarySite> sites;
  SmallVector<unsigned> callers;
  bool canUseNetFacts = true;
};

struct SiteObservation {
  bool executable = false;
  SmallVector<BoundaryFact> operands;
};

struct DriveObservation {
  uint64_t net = 0;
  BoundaryFact value;
};

struct FunctionObservation {
  SmallVector<SiteObservation> sites;
  SmallVector<DriveObservation> drives;
  DenseMap<Value, ConstantValue> constants;
};

static void addNetSeeds(sim::SimFuncOp function,
                        const analysis::HandleFacts &provenance,
                        const DenseMap<uint64_t, BoundaryFact> &netFacts,
                        DenseMap<Value, BoundaryFact> &seeds) {
  if (netFacts.empty())
    return;
  function.walk([&](sim::SimNetReadOp read) {
    auto found = provenance.find(read.getNet());
    if (found == provenance.end() || !found->second.descriptor ||
        found->second.dynamic || found->second.low != 0 ||
        found->second.width != found->second.rootWidth)
      return;
    auto fact = netFacts.find(*found->second.descriptor);
    if (fact != netFacts.end())
      seeds.try_emplace(read.getResult(), fact->second);
  });
}

SmallVector<Value> getBoundaryOperands(Operation *operation) {
  if (auto task = dyn_cast<sim::SimClassVirtualTaskCallOp>(operation)) {
    auto caller = task->getParentOfType<sim::SimFuncOp>();
    SmallVector<Value> operands;
    if (caller && !caller.getBody().empty() &&
        !caller.getBody().front().getArguments().empty())
      operands.push_back(caller.getBody().front().getArgument(0));
    operands.push_back(task.getReceiver());
    llvm::append_range(operands, task.getArguments());
    return operands;
  }
  if (auto task = dyn_cast<sim::SimTaskCallOp>(operation))
    return SmallVector<Value>(task.getArguments());
  return SmallVector<Value>(operation->getOperands());
}

static bool isExecutable(DataFlowSolver &solver, Operation *operation) {
  const auto *state = solver.lookupState<Executable>(
      solver.getProgramPointBefore(operation->getBlock()));
  return state && state->isLive();
}

static BoundaryFact getFact(DataFlowSolver &solver, Value value) {
  const auto *lattice = solver.lookupState<Lattice<ConstantValue>>(value);
  if (!lattice)
    return BoundaryFact::getUninitialized();
  return lattice->getValue();
}

// A packed struct or array passed by value has exactly the bits of its
// scalar view (1800-2023 7.2.1, 7.4.1, 13.5.1). The view itself is not a
// ConstantLike op. Carry both planes across a call so a large immutable
// configuration need not be copied into each callee's native frame.
static BoundaryFact getBoundaryFact(DataFlowSolver &solver, Value value) {
  auto view = value.getDefiningOp<sim::SimPackedUnflattenOp>();
  if (!view ||
      sim::getPackedWidth(view.getInput().getType()).value_or(0) <= 256)
    return getFact(solver, value);
  BoundaryFact bits = getFact(solver, view.getInput());
  if (bits.isUninitialized() || !bits.getConstantValue())
    return bits;
  Attribute payload = bits.getConstantValue();
  if (auto integer = dyn_cast<IntegerAttr>(payload)) {
    auto zero = IntegerAttr::get(integer.getType(), 0);
    payload = ArrayAttr::get(value.getContext(), {integer, zero});
  } else if (!isa<ArrayAttr>(payload)) {
    return getFact(solver, value);
  }
  auto frozen = sim::FrozenConstantAttr::get(value.getContext(),
                                             value.getType(), payload, false);
  return BoundaryFact(frozen, view->getDialect());
}

static void addBoundarySeeds(ArrayRef<FunctionInfo> functions,
                             unsigned functionIndex,
                             DenseMap<Value, BoundaryFact> &seeds) {
  const FunctionInfo &info = functions[functionIndex];
  sim::SimFuncOp function = info.function;
  for (auto [argument, fact] :
       llvm::zip_equal(function.getArguments(), info.arguments))
    seeds.try_emplace(argument, fact);

  for (const BoundarySite &site : info.sites) {
    if (auto call = dyn_cast<sim::SimCallOp>(site.operation)) {
      if (!site.callee) {
        for (Value result : call.getResults())
          seeds.try_emplace(result, getUnknownFact());
        continue;
      }
      for (auto [result, fact] :
           llvm::zip_equal(call.getResults(), functions[*site.callee].results))
        seeds.try_emplace(result, fact);
      continue;
    }
    if (auto spawn = dyn_cast<sim::SimSpawnOp>(site.operation))
      seeds.try_emplace(spawn.getProcess(), getUnknownFact());
  }
}

static LogicalResult
analyzeFunction(ArrayRef<FunctionInfo> functions, unsigned functionIndex,
                const analysis::HandleFacts *provenance,
                const DenseMap<uint64_t, BoundaryFact> &netFacts,
                bool collectDrives, FunctionObservation &observation) {
  const FunctionInfo &info = functions[functionIndex];
  sim::SimFuncOp function = info.function;
  if (function.isExternal())
    return success();

  DenseMap<Value, BoundaryFact> seeds;
  addBoundarySeeds(functions, functionIndex, seeds);
  if (info.canUseNetFacts && provenance && !netFacts.empty())
    addNetSeeds(function, *provenance, netFacts, seeds);

  DataFlowConfig config;
  config.setInterprocedural(false);
  auto solver = std::make_unique<DataFlowSolver>(config);
  solver->load<DeadCodeAnalysis>();
  solver->load<BoundarySparseConstantPropagation>(std::move(seeds));
  if (failed(solver->initializeAndRun(function)))
    return failure();

  observation.sites.resize(info.sites.size());
  for (auto [site, result] : llvm::zip(info.sites, observation.sites)) {
    if (!isExecutable(*solver, site.operation))
      continue;
    result.executable = true;
    if (isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(
            site.operation)) {
      for (Value operand : getBoundaryOperands(site.operation))
        result.operands.push_back(getBoundaryFact(*solver, operand));
    } else if (auto spawn = dyn_cast<sim::SimSpawnOp>(site.operation)) {
      for (Value operand : spawn.getOperands())
        result.operands.push_back(getBoundaryFact(*solver, operand));
    } else {
      auto returnOp = cast<sim::SimReturnOp>(site.operation);
      for (Value operand : returnOp.getOperands())
        result.operands.push_back(getBoundaryFact(*solver, operand));
    }
  }

  if (collectDrives && provenance) {
    function.walk([&](Operation *operation) {
      if (!isa<sim::SimDriverDriveOp, sim::SimDriverDriveChangedOp>(
              operation) ||
          !isExecutable(*solver, operation))
        return;
      Value driver;
      Value value;
      if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation)) {
        driver = drive.getDriver();
        value = drive.getValue();
      } else {
        auto changedDrive = cast<sim::SimDriverDriveChangedOp>(operation);
        driver = changedDrive.getDriver();
        value = changedDrive.getValue();
      }
      auto found = provenance->find(driver);
      if (found == provenance->end() || !found->second.descriptor ||
          found->second.dynamic || found->second.low != 0 ||
          found->second.width != found->second.rootWidth)
        return;
      observation.drives.push_back(
          {*found->second.descriptor, getFact(*solver, value)});
    });
  }
  // Keep the rewrite facts, not the complete solver. Thousands of live
  // solvers retain thousands of storage-uniquer thread-local caches; creating
  // another solver then scans those caches to remove expired entries. This
  // becomes quadratic when an entire design is analyzed on one thread.
  auto recordConstant = [&](Value value) {
    const auto *lattice = solver->lookupState<Lattice<ConstantValue>>(value);
    if (lattice && !lattice->getValue().isUninitialized() &&
        lattice->getValue().getConstantValue())
      observation.constants.try_emplace(value, lattice->getValue());
  };
  function.walk([&](Operation *operation) {
    for (Value result : operation->getResults())
      recordConstant(result);
    for (Region &region : operation->getRegions())
      for (Block &block : region)
        for (BlockArgument argument : block.getArguments())
          recordConstant(argument);
  });
  return success();
}

/// Replace constants and newly dead operations using the same rewrite order as
/// MLIR's SCCP pass. Each invocation owns its builder and folder and touches
/// only one isolated function body.
static void rewriteFunction(const DenseMap<Value, ConstantValue> &constants,
                            sim::SimFuncOp function) {
  SmallVector<Block *> worklist;
  auto addToWorklist = [&](MutableArrayRef<Region> regions) {
    for (Region &region : regions)
      for (Block &block : llvm::reverse(region))
        worklist.push_back(&block);
  };

  OperationFolder folder(function.getContext());
  OpBuilder builder(function.getContext());
  auto materialize = [&](ConstantValue fact, Value value) -> Value {
    if (auto packed =
            dyn_cast<sim::FrozenConstantAttr>(fact.getConstantValue())) {
      if (packed.getType() != value.getType())
        return {};
      auto result =
          sim::materializeFrozenConstant(builder, value.getLoc(), packed);
      return succeeded(result) ? *result : Value{};
    }
    return folder.getOrCreateConstant(builder.getInsertionBlock(),
                                      fact.getConstantDialect(),
                                      fact.getConstantValue(), value.getType());
  };
  addToWorklist(function->getRegions());
  while (!worklist.empty()) {
    Block *block = worklist.pop_back_val();
    for (Operation &operation : llvm::make_early_inc_range(*block)) {
      builder.setInsertionPoint(&operation);
      bool replacedAll = operation.getNumResults() != 0;
      for (Value result : operation.getResults()) {
        auto fact = constants.find(result);
        if (fact == constants.end()) {
          replacedAll = false;
          continue;
        }
        Value constant = materialize(fact->second, result);
        if (!constant) {
          replacedAll = false;
          continue;
        }
        result.replaceAllUsesWith(constant);
      }
      if (replacedAll && wouldOpBeTriviallyDead(&operation)) {
        operation.erase();
        continue;
      }
      // Nested isolated operations own independent SSA and symbol boundaries.
      // They are not part of the enclosing simulation code unit and may be
      // rewritten by a separately scheduled pass.
      if (operation.hasTrait<OpTrait::IsIsolatedFromAbove>())
        continue;
      addToWorklist(operation.getRegions());
    }

    builder.setInsertionPointToStart(block);
    for (BlockArgument argument : block->getArguments()) {
      auto fact = constants.find(argument);
      if (fact == constants.end())
        continue;
      Value constant = materialize(fact->second, argument);
      if (constant)
        argument.replaceAllUsesWith(constant);
    }
  }
}

class TalosSimSCCPPass : public impl::TalosSimSCCPPassBase<TalosSimSCCPPass> {
public:
  using Base::Base;
  void runOnOperation() override;
};

void TalosSimSCCPPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  const auto &classDispatch = getAnalysis<analysis::ClassDispatchAnalysis>();
  SmallVector<FunctionInfo, 0> functions;
  llvm::StringMap<unsigned> symbolToFunction;

  for (sim::SimFuncOp function : design.getBody().getOps<sim::SimFuncOp>()) {
    unsigned index = functions.size();
    StringRef symbol = function.getSymName();
    if (!symbolToFunction.try_emplace(symbol, index).second) {
      function.emitError() << "duplicate simulation function symbol " << symbol;
      return signalPassFailure();
    }
    FunctionInfo &info = functions.emplace_back();
    info.function = function;
    info.symbol = symbol.str();
    info.irOrder = index;
    info.arguments.resize(function.getFunctionType().getNumInputs());
    info.results.resize(function.getFunctionType().getNumResults());
  }

  // Index boundary operations in stable IR order and resolve every direct edge
  // before workers begin. No worker consults a mutable symbol table cache.
  using DispatchKey = std::pair<uint64_t, uint64_t>;
  DenseMap<Operation *,
           DenseMap<DispatchKey, SmallVector<sim::SimClassMethodDeclOp>>>
      compatibleTaskImplementations;
  for (auto indexedInfo : llvm::enumerate(functions)) {
    unsigned functionIndex = indexedInfo.index();
    FunctionInfo &info = indexedInfo.value();
    if (info.function.isExternal())
      continue;
    info.function.walk<WalkOrder::PreOrder>([&](Operation *operation) {
      if (operation != info.function.getOperation() &&
          operation->hasTrait<OpTrait::IsIsolatedFromAbove>())
        return WalkResult::skip();
      if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        auto found = symbolToFunction.find(call.getCallee());
        std::optional<unsigned> callee;
        if (found != symbolToFunction.end())
          callee = found->second;
        info.sites.push_back({operation, BoundarySiteKind::Call, callee});
        if (callee)
          functions[*callee].callers.push_back(functionIndex);
        return WalkResult::advance();
      }
      if (auto task = dyn_cast<sim::SimTaskCallOp>(operation)) {
        auto found = symbolToFunction.find(task.getCallee());
        std::optional<unsigned> callee;
        if (found != symbolToFunction.end())
          callee = found->second;
        info.sites.push_back({operation, BoundarySiteKind::Call, callee});
        if (callee)
          functions[*callee].callers.push_back(functionIndex);
        return WalkResult::advance();
      }
      if (auto task = dyn_cast<sim::SimClassVirtualTaskCallOp>(operation)) {
        auto staticType =
            cast<sim::ClassHandleType>(task.getReceiver().getType());
        sim::SimClassDeclOp staticClass = classDispatch.lookup(staticType);
        auto key = std::make_pair(task.getSlot(), task.getSignatureId());
        auto &byDispatch =
            compatibleTaskImplementations[staticClass.getOperation()];
        auto implementations = byDispatch.find(key);
        if (implementations == byDispatch.end())
          implementations =
              byDispatch
                  .try_emplace(key, classDispatch.compatibleImplementations(
                                        staticClass, task.getSlot(),
                                        task.getSignatureId(), /*isTask=*/true))
                  .first;
        for (sim::SimClassMethodDeclOp method : implementations->second) {
          auto found = symbolToFunction.find(*method.getImplementation());
          std::optional<unsigned> callee;
          if (found != symbolToFunction.end())
            callee = found->second;
          info.sites.push_back({operation, BoundarySiteKind::Call, callee});
          if (callee)
            functions[*callee].callers.push_back(functionIndex);
        }
        return WalkResult::advance();
      }
      if (auto spawn = dyn_cast<sim::SimSpawnOp>(operation)) {
        auto found = symbolToFunction.find(spawn.getCallee());
        std::optional<unsigned> callee;
        if (found != symbolToFunction.end())
          callee = found->second;
        info.sites.push_back({operation, BoundarySiteKind::Spawn, callee});
        return WalkResult::advance();
      }
      if (isa<sim::SimReturnOp>(operation))
        info.sites.push_back(
            {operation, BoundarySiteKind::Return, std::nullopt});
      return WalkResult::advance();
    });
  }
  for (FunctionInfo &info : functions) {
    llvm::sort(info.callers);
    info.callers.erase(std::unique(info.callers.begin(), info.callers.end()),
                       info.callers.end());
  }

  // Build the symbol user map once. Asking for one function's uses at a time
  // rescans the whole design per function, which is quadratic in the number of
  // code units and dominates this pass on class-heavy designs. The user map
  // collects every symbol's users in a single walk instead.
  SymbolTableCollection symbolTables;
  analysis::SymbolUsers symbolUsers;
  // Without every use in view, any function may have a non-call use.
  bool usesKnown = succeeded(symbolUsers.build(symbolTables, design));

  SmallVector<char> hasNonCallUse(functions.size(), !usesKnown);
  for (auto [index, info] : llvm::enumerate(functions)) {
    // The user map keys on the symbol, not on the individual reference, so a
    // call-shaped user counts as a call only when the reference that names
    // this function is the callee itself.
    StringRef name = info.function.getSymName();
    auto namesThis = [&](FlatSymbolRefAttr reference) {
      return reference && reference.getValue() == name;
    };
    for (Operation *user : symbolUsers.getUsers(info.function)) {
      if (auto call = dyn_cast<sim::SimCallOp>(user);
          call && namesThis(call.getCalleeAttr()))
        continue;
      if (auto task = dyn_cast<sim::SimTaskCallOp>(user);
          task && namesThis(task.getCalleeAttr()))
        continue;
      if (auto spawn = dyn_cast<sim::SimSpawnOp>(user);
          spawn && namesThis(spawn.getCalleeAttr()))
        continue;
      if (auto method = dyn_cast<sim::SimClassMethodDeclOp>(user);
          method && method.getIsTask() &&
          namesThis(method.getImplementationAttr()))
        continue;
      hasNonCallUse[index] = true;
      break;
    }
  }

  // Entry points can be invoked beyond the indexed direct edges. External
  // declarations and non-call symbol uses additionally obscure their results.
  for (auto [index, info] : llvm::enumerate(functions)) {
    if (SymbolTable::getSymbolVisibility(info.function) !=
        SymbolTable::Visibility::Private)
      for (BoundaryFact &argument : info.arguments)
        argument = getUnknownFact();
    if (info.function.isExternal() || hasNonCallUse[index]) {
      for (BoundaryFact &argument : info.arguments)
        argument = getUnknownFact();
      for (BoundaryFact &result : info.results)
        result = getUnknownFact();
    }
  }

  SmallVector<unsigned> deterministicOrder;
  deterministicOrder.reserve(functions.size());
  for (unsigned index = 0; index < functions.size(); ++index)
    deterministicOrder.push_back(index);
  llvm::sort(deterministicOrder, [&](unsigned lhs, unsigned rhs) {
    if (functions[lhs].symbol != functions[rhs].symbol)
      return functions[lhs].symbol < functions[rhs].symbol;
    return functions[lhs].irOrder < functions[rhs].irOrder;
  });

  SmallVector<unsigned> deterministicRanks(functions.size());
  for (auto [rank, index] : llvm::enumerate(deterministicOrder))
    deterministicRanks[index] = static_cast<unsigned>(rank);
  std::set<std::pair<unsigned, unsigned>> dirty;
  auto markDirty = [&](unsigned index) {
    dirty.emplace(deterministicRanks[index], index);
  };
  for (unsigned index : deterministicOrder)
    markDirty(index);
  std::vector<DenseMap<Value, ConstantValue>> finalConstants(functions.size());
  auto runBoundaryFixedPoint = [&]() -> LogicalResult {
    while (!dirty.empty()) {
      SmallVector<unsigned> wave;
      wave.reserve(dirty.size());
      for (auto [rank, index] : dirty) {
        (void)rank;
        wave.push_back(index);
      }
      dirty.clear();

      std::vector<std::unique_ptr<FunctionObservation>> observations(
          functions.size());
      if (failed(failableParallelForEach(
              design.getContext(), wave, [&](unsigned functionIndex) {
                auto observation = std::make_unique<FunctionObservation>();
                static const DenseMap<uint64_t, BoundaryFact> noNetFacts;
                if (failed(analyzeFunction(functions, functionIndex,
                                           /*provenance=*/nullptr, noNetFacts,
                                           /*collectDrives=*/false,
                                           *observation)))
                  return failure();
                observations[functionIndex] = std::move(observation);
                return success();
              })))
        return failure();

      // Merge only after the wave has joined. Symbol order followed by each
      // function's IR order makes the fixed point and diagnostics
      // deterministic.
      for (unsigned functionIndex : deterministicOrder) {
        if (!observations[functionIndex])
          continue;
        FunctionInfo &info = functions[functionIndex];
        for (auto [site, observation] :
             llvm::zip_equal(info.sites, observations[functionIndex]->sites)) {
          if (!observation.executable)
            continue;
          if (site.kind == BoundarySiteKind::Return) {
            bool changed = false;
            for (auto [result, contribution] :
                 llvm::zip_equal(info.results, observation.operands))
              changed |= mergeFact(result, contribution);
            if (changed)
              for (unsigned caller : info.callers)
                markDirty(caller);
            continue;
          }
          if (!site.callee)
            continue;
          FunctionInfo &callee = functions[*site.callee];
          bool changed = false;
          for (auto [argument, contribution] :
               llvm::zip_equal(callee.arguments, observation.operands))
            changed |= mergeFact(argument, contribution);
          if (changed)
            markDirty(*site.callee);
        }
        finalConstants[functionIndex] =
            std::move(observations[functionIndex]->constants);
      }
    }
    return success();
  };
  if (failed(runBoundaryFixedPoint()))
    return signalPassFailure();

  // A bottom that survived the global fixed point has no executable boundary
  // contribution. Make it explicitly unknown before the final local solve so
  // all rewrites are based on initialized, conservative facts.
  bool initializedBoundary = false;
  for (auto [index, info] : llvm::enumerate(functions)) {
    for (BoundaryFact &argument : info.arguments)
      if (argument.isUninitialized()) {
        initializedBoundary = true;
        argument = getUnknownFact();
        markDirty(index);
      }
    for (BoundaryFact &result : info.results)
      if (result.isUninitialized()) {
        initializedBoundary = true;
        result = getUnknownFact();
        for (unsigned caller : info.callers)
          markDirty(caller);
      }
  }
  if (initializedBoundary) {
    // Facts derived while a recursive or unreachable boundary was bottom may
    // themselves be over-specialized. Re-run the interprocedural fixed point
    // from functions that consume an initialized argument or result; ordinary
    // caller/callee propagation expands this dependency closure as needed.
    if (failed(runBoundaryFixedPoint()))
      return signalPassFailure();
  }

  // Root-called functions may read before a drive in the root. Exclude that
  // closure from lifetime net facts; spawned processes start after the prefix
  // whose initialization is proved below.
  SmallVector<unsigned> initializerClosure;
  for (unsigned index = 0; index < functions.size(); ++index)
    if (functions[index].function.getEntryKind() ==
        sim::EntryKind::RootInitializer)
      initializerClosure.push_back(index);
  while (!initializerClosure.empty()) {
    FunctionInfo &info = functions[initializerClosure.pop_back_val()];
    if (!info.canUseNetFacts)
      continue;
    info.canUseNetFacts = false;
    for (const BoundarySite &site : info.sites)
      if (site.kind == BoundarySiteKind::Call && site.callee)
        initializerClosure.push_back(*site.callee);
  }

  // Resolved nets are ordinary scheduler state, so most reads are not SCCP
  // boundaries.  A narrow exception is a non-externally-writable, full-width
  // connected component with exactly one full-width driver and one exact value
  // at every executable drive site, initialized before any process can read.
  // IEEE 1800-2023 4.9.1 does not make a constant continuous assignment a
  // declaration initializer: its first update can occur after an early read.
  // Seeding proven initialized reads lets local SCCP
  // erase configuration-disabled RTL before compute-graph fusion. Writable VPI
  // and language overrides deliberately disable this specialization, and
  // so does a resolution kind that contributes a driver of its own: IEEE
  // 1800-2023 6.6.6 gives a supply net supply strength, 6.6.4 gives tri0 and
  // tri1 a pull, and 28.16.2 lets a trireg resolve retained charge, none of
  // which the component's one `driver.decl` accounts for.
  DenseMap<uint64_t, BoundaryFact> netFacts;
  std::atomic<uint64_t> derivedProvenance{0};
  std::optional<schedule::ComputeVPIMode> vpiMode =
      schedule::symbolizeComputeVPIMode(vpi);
  if (!vpiMode) {
    design.emitOpError("VPI mode must be off, read, or full");
    return signalPassFailure();
  }
  if (!analysis::SimulationVPIAnalysis::forMode(*vpiMode).allowsWrite()) {
    struct NetInfo {
      Type type;
      uint64_t width = 0;
      bool externallyWritable = false;
      // Whether the resolution kind's implicit contribution is high impedance,
      // which 28.12 resolves away against any one explicit driver. Wired logic
      // (wand/wor) qualifies too: 28.12.4 only decides equal-strength
      // conflicts, which one driver cannot raise.
      bool implicitlyHighImpedance = true;
    };
    DenseMap<uint64_t, NetInfo> nets;
    DenseMap<uint64_t, SmallVector<uint64_t>> connections;
    DenseMap<uint64_t, unsigned> driverCounts;
    DenseMap<uint64_t, bool> hasFullDriver;
    DenseSet<uint64_t> invalid;

    for (Operation &operation : design.getBody().front()) {
      if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
        std::optional<uint64_t> width = sim::getProvenanceSpan(net.getType());
        if (!width)
          continue;
        bool externallyWritable =
            net.getObservability() &&
            *net.getObservability() ==
                schedule::ComputeObservabilityKind::ExternallyWritable;
        bool implicitlyHighImpedance = true;
        switch (net.getResolutionKind()) {
        case sim::NetResolutionKind::Tri0:
        case sim::NetResolutionKind::Tri1:
        case sim::NetResolutionKind::Supply0:
        case sim::NetResolutionKind::Supply1:
        case sim::NetResolutionKind::TriReg:
          implicitlyHighImpedance = false;
          break;
        case sim::NetResolutionKind::Wire:
        case sim::NetResolutionKind::Tri:
        case sim::NetResolutionKind::UWire:
        case sim::NetResolutionKind::WAnd:
        case sim::NetResolutionKind::WOr:
          break;
        }
        nets[net.getId()] = {net.getType(), *width, externallyWritable,
                             implicitlyHighImpedance};
        // The resolver of a user-defined nettype need not return its sole
        // driver's payload (LRM 6.6.7). This proof models built-in resolution.
        if (net.getNettypeAttr())
          invalid.insert(net.getId());
        connections[net.getId()];
        continue;
      }
      if (auto driver = dyn_cast<sim::SimDriverDeclOp>(operation)) {
        ++driverCounts[driver.getNetId()];
        // LRM 6.3.2: a high-Z strength can resolve a known 0/1 payload to Z.
        // Exact payload observations do not model that strength conversion.
        if (driver.getStrength0() == sim::Strength::HighZ ||
            driver.getStrength1() == sim::Strength::HighZ)
          invalid.insert(driver.getNetId());
        auto net = nets.find(driver.getNetId());
        std::optional<uint64_t> width =
            sim::getProvenanceSpan(driver.getType());
        uint64_t low = driver.getDrivenLowAttr()
                           ? driver.getDrivenLowAttr().getValue().getZExtValue()
                           : 0;
        uint64_t drivenWidth =
            driver.getDrivenWidthAttr()
                ? driver.getDrivenWidthAttr().getValue().getZExtValue()
                : width.value_or(0);
        hasFullDriver[driver.getNetId()] =
            net != nets.end() && width &&
            driver.getType() == net->second.type && low == 0 &&
            drivenWidth == net->second.width;
      }
    }
    for (sim::SimNetConnectDeclOp connection :
         design.getBody().front().getOps<sim::SimNetConnectDeclOp>()) {
      uint64_t lhs = connection.getLhsNetId();
      uint64_t rhs = connection.getRhsNetId();
      connections[lhs].push_back(rhs);
      connections[rhs].push_back(lhs);
      auto lhsInfo = nets.find(lhs);
      auto rhsInfo = nets.find(rhs);
      if (lhsInfo == nets.end() || rhsInfo == nets.end() ||
          lhsInfo->second.type != rhsInfo->second.type ||
          connection.getLhsOffset() != 0 || connection.getRhsOffset() != 0 ||
          connection.getWidth() != lhsInfo->second.width ||
          connection.getWidth() != rhsInfo->second.width ||
          connection.getRhsReversed()) {
        invalid.insert(lhs);
        invalid.insert(rhs);
      }
    }

    bool hasUnmodeledNetWrite = nets.empty();
    if (!hasUnmodeledNetWrite) {
      design.walk([&](Operation *operation) {
        if (isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                sim::SimReleaseOverrideOp>(operation)) {
          hasUnmodeledNetWrite = true;
          return WalkResult::interrupt();
        }
        return WalkResult::advance();
      });
    }

    // Derive handle provenance only for functions that participate in net
    // reads or net writes, and cache each function's facts across waves since
    // SCCP does not mutate IR until the final rewrite.
    std::optional<analysis::HandleDataflowAnalysis> provenance;
    std::vector<std::optional<analysis::HandleFacts>> cachedProvenance(
        functions.size());
    auto getProvenance = [&](unsigned index) -> const analysis::HandleFacts & {
      if (!cachedProvenance[index]) {
        cachedProvenance[index] = provenance->derive(functions[index].function);
        derivedProvenance.fetch_add(1, std::memory_order_relaxed);
      }
      return *cachedProvenance[index];
    };

    DenseSet<uint64_t> initializedNets;
    if (!hasUnmodeledNetWrite) {
      provenance.emplace(design);
      // Every writer must participate in the proof, including partial,
      // delayed, and indirect drives that the constant-drive observations
      // cannot model.
      for (unsigned index = 0; index != functions.size(); ++index) {
        if (hasUnmodeledNetWrite)
          break;
        FunctionInfo &info = functions[index];
        if (info.function.isExternal())
          continue;
        info.function.walk([&](Operation *operation) {
          if (hasUnmodeledNetWrite)
            return WalkResult::interrupt();
          auto effects = dyn_cast<MemoryEffectOpInterface>(operation);
          if (!effects)
            return WalkResult::advance();
          SmallVector<MemoryEffects::EffectInstance> instances;
          effects.getEffects(instances);
          if (!llvm::any_of(instances, [](const auto &effect) {
                return isa<MemoryEffects::Write>(effect.getEffect()) &&
                       isa<sim::NetResource>(effect.getResource());
              }))
            return WalkResult::advance();
          if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
            auto callee = symbolTables.lookupSymbolIn<sim::SimFuncOp>(
                design, call.getCalleeAttr().getAttr());
            hasUnmodeledNetWrite |= !callee || callee.isExternal();
            return hasUnmodeledNetWrite ? WalkResult::interrupt()
                                        : WalkResult::advance();
          }
          if (auto call = dyn_cast<sim::SimTaskCallOp>(operation)) {
            auto callee = symbolTables.lookupSymbolIn<sim::SimFuncOp>(
                design, call.getCalleeAttr().getAttr());
            hasUnmodeledNetWrite |= !callee || callee.isExternal();
            return hasUnmodeledNetWrite ? WalkResult::interrupt()
                                        : WalkResult::advance();
          }
          bool foundTarget = false;
          for (Value operand : operation->getOperands()) {
            if (!isa<sim::NetType, sim::DriverType>(operand.getType()))
              continue;
            foundTarget = true;
            const analysis::HandleFacts &spans = getProvenance(index);
            auto span = spans.find(operand);
            if (span == spans.end() || !span->second.descriptor) {
              hasUnmodeledNetWrite = true;
              continue;
            }
            if (!isa<sim::SimDriverDriveOp, sim::SimDriverDriveChangedOp>(
                    operation) ||
                span->second.dynamic || span->second.low != 0 ||
                span->second.width != span->second.rootWidth)
              invalid.insert(*span->second.descriptor);
          }
          hasUnmodeledNetWrite |= !foundTarget;
          return hasUnmodeledNetWrite ? WalkResult::interrupt()
                                      : WalkResult::advance();
        });
      }
    }

    if (!hasUnmodeledNetWrite) {
      std::optional<unsigned> rootIndex;
      unsigned roots = 0;
      for (unsigned index = 0; index != functions.size(); ++index)
        if (functions[index].function.getEntryKind() ==
            sim::EntryKind::RootInitializer) {
          ++roots;
          if (functions[index].callers.empty())
            rootIndex = index;
        }
      if (roots == 1 && rootIndex &&
          functions[*rootIndex].function.getBody().hasOneBlock()) {
        for (Operation &operation :
             functions[*rootIndex].function.getBody().front()) {
          Value driver;
          if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation))
            driver = drive.getDriver();
          else if (auto drive =
                       dyn_cast<sim::SimDriverDriveChangedOp>(operation))
            driver = drive.getDriver();
          else if ((isMemoryEffectFree(&operation) &&
                    operation.getNumRegions() == 0) ||
                   isa<sim::SimRefStoreOp, sim::SimRefLoadOp,
                       sim::SimNetReadOp>(operation))
            continue;
          else
            break;
          const analysis::HandleFacts &rootProvenance =
              getProvenance(*rootIndex);
          auto span = rootProvenance.find(driver);
          if (span != rootProvenance.end() && span->second.descriptor &&
              !span->second.dynamic && span->second.low == 0 &&
              span->second.width == span->second.rootWidth)
            initializedNets.insert(*span->second.descriptor);
        }
      }
    }

    DenseMap<uint64_t, SmallVector<uint64_t>> components;
    DenseMap<uint64_t, uint64_t> representatives;
    DenseSet<uint64_t> visited;
    if (!hasUnmodeledNetWrite) {
      for (auto [root, unused] : connections) {
        if (!visited.insert(root).second)
          continue;
        SmallVector<uint64_t> members{root};
        uint64_t representative = root;
        bool eligible = true;
        unsigned drivers = 0;
        bool fullDriver = false;
        bool initialized = false;
        for (size_t index = 0; index != members.size(); ++index) {
          uint64_t member = members[index];
          representative = std::min(representative, member);
          auto info = nets.find(member);
          eligible &= info != nets.end() && !info->second.externallyWritable &&
                      info->second.implicitlyHighImpedance &&
                      !invalid.contains(member);
          drivers += driverCounts.lookup(member);
          fullDriver |= hasFullDriver.lookup(member);
          initialized |= initializedNets.contains(member);
          for (uint64_t neighbor : connections.lookup(member))
            if (visited.insert(neighbor).second)
              members.push_back(neighbor);
        }
        eligible &= drivers == 1 && fullDriver && initialized;
        if (!eligible)
          continue;
        components[representative] = members;
        for (uint64_t member : members)
          representatives[member] = representative;
      }
    }

    SmallVector<char> functionHasNetRead(functions.size(), 0);
    SmallVector<char> functionHasDriverDrive(functions.size(), 0);
    if (!components.empty()) {
      for (unsigned index = 0; index != functions.size(); ++index) {
        FunctionInfo &info = functions[index];
        if (info.function.isExternal())
          continue;
        info.function.walk([&](Operation *operation) {
          if (isa<sim::SimNetReadOp>(operation))
            functionHasNetRead[index] = 1;
          else if (isa<sim::SimDriverDriveOp, sim::SimDriverDriveChangedOp>(
                       operation))
            functionHasDriverDrive[index] = 1;
          return (functionHasNetRead[index] && functionHasDriverDrive[index])
                     ? WalkResult::interrupt()
                     : WalkResult::advance();
        });
      }
    }

    // Exact constants can expose another exact constant one net downstream.
    // Grow the facts monotonically until a wave discovers nothing new.
    while (!components.empty()) {
      std::vector<std::unique_ptr<FunctionObservation>> observations(
          functions.size());
      if (failed(failableParallelForEach(
              design.getContext(), deterministicOrder, [&](unsigned index) {
                bool needsNetReads = functions[index].canUseNetFacts &&
                                     !netFacts.empty() &&
                                     functionHasNetRead[index];
                bool needsDrives = functionHasDriverDrive[index];
                if (!needsNetReads && !needsDrives)
                  return success();
                auto observation = std::make_unique<FunctionObservation>();
                const analysis::HandleFacts &functionProvenance =
                    getProvenance(index);
                if (failed(analyzeFunction(functions, index,
                                           &functionProvenance, netFacts,
                                           needsDrives, *observation)))
                  return failure();
                observations[index] = std::move(observation);
                return success();
              }))) {
        signalPassFailure();
        return;
      }

      DenseMap<uint64_t, BoundaryFact> componentFacts;
      DenseSet<uint64_t> observedComponents;
      for (const auto &observation : observations) {
        if (!observation)
          continue;
        for (const DriveObservation &drive : observation->drives) {
          auto representative = representatives.find(drive.net);
          if (representative == representatives.end())
            continue;
          observedComponents.insert(representative->second);
          auto [fact, inserted] =
              componentFacts.try_emplace(representative->second, drive.value);
          if (!inserted)
            mergeFact(fact->second, drive.value);
        }
      }

      bool changed = false;
      for (auto [representative, members] : components) {
        auto fact = componentFacts.find(representative);
        if (fact == componentFacts.end() ||
            !observedComponents.contains(representative) ||
            fact->second.isUninitialized() || !fact->second.getConstantValue())
          continue;
        for (uint64_t member : members)
          changed |= netFacts.try_emplace(member, fact->second).second;
      }
      for (unsigned index : deterministicOrder)
        if (observations[index])
          finalConstants[index] = std::move(observations[index]->constants);
      if (!changed)
        break;
    }
  }
  if (native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))
    llvm::errs() << "talos sim sccp: provenance="
                 << derivedProvenance.load(std::memory_order_relaxed) << '\n';

  if (failed(failableParallelForEach(
          design.getContext(), deterministicOrder, [&](unsigned index) {
            if (functions[index].function.isExternal())
              return success();
            rewriteFunction(finalConstants[index], functions[index].function);
            return success();
          }))) {
    signalPassFailure();
    return;
  }
  markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
}

} // namespace
} // namespace talos
